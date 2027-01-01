// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.ComponentName;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.PersistableBundle;
import android.os.SystemClock;
import java.io.IOException;
import java.util.HashMap;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.RejectedExecutionException;

/**
 * Android supplies execution time, never authority. A job carries only the
 * random consent generation. The active account, selected kinds, key and
 * frozen operations are read again by the regular serialized sync worker.
 */
public final class BackgroundSyncJob extends JobService {
    static final int PERIODIC = 7401, WAKE = 7402;
    private static final String GENERATION = "consent_generation";
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final Map<Integer, Attempt> active = new HashMap<>(); // main thread only
    private static long nextKeyboardCheck;
    private static volatile boolean switching;
    private static boolean refreshQueued, wakeRequested;

    private static final class Attempt {
        final JobParameters params;
        final SyncHttp.Cancellation cancel = new SyncHttp.Cancellation();
        Attempt(JobParameters params) { this.params = params; }
    }

    // Only called for a non-private editor. No text, editor identity, disk
    // access, or scheduler Binder call crosses the keyboard's input path.
    static void keyboardShown(Context app) {
        long now = SystemClock.elapsedRealtime();
        if (switching || now < nextKeyboardCheck) return;
        nextKeyboardCheck = now + 60_000;
        refresh(app, true);
    }

    static void invalidate(Context app, boolean changingSite) {
        switching = changingSite;
        nextKeyboardCheck = 0;
        for (Attempt attempt : active.values()) attempt.cancel.cancel();
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try { clear(app.getSystemService(JobScheduler.class)); }
                catch (RuntimeException unavailable) { /* The worker always rechecks consent. */ }
            });
        } catch (RejectedExecutionException busy) {
            // A stale job has no authority to sync under a later generation.
        }
    }

    static void switched(Context app) {
        switching = false;
        refresh(app, true);
    }

    static synchronized void refresh(Context app, boolean wake) {
        if (switching) return;
        wakeRequested |= wake;
        if (refreshQueued) return;
        refreshQueued = true;
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                final boolean requestWake;
                synchronized (BackgroundSyncJob.class) {
                    requestWake = wakeRequested;
                    wakeRequested = refreshQueued = false;
                }
                try {
                    JobScheduler jobs = app.getSystemService(JobScheduler.class);
                    if (jobs == null || switching) return;
                    Context workspace = AccountWorkspace.scoped(app);
                    SyncConsentStore.State consent = eligible(workspace);
                    if (consent == null) {
                        clear(jobs);
                        return;
                    }
                    String generation = consent.generation.toString();
                    ensure(app, jobs, PERIODIC, generation);
                    if (requestWake) ensure(app, jobs, WAKE, generation);
                    else {
                        JobInfo pending = jobs.getPendingJob(WAKE);
                        if (pending != null && !generation.equals(pending.getExtras().getString(GENERATION))) {
                            jobs.cancel(WAKE);
                        }
                    }
                } catch (IOException | RuntimeException unavailable) {
                    // No change to the durable outbox. The next authorized
                    // foreground, keyboard or edit event reconciles it again.
                }
            });
        } catch (RejectedExecutionException busy) {
            refreshQueued = false;
            // Never force the caller (including the input thread) to run I/O.
        }
    }

    private static void clear(JobScheduler jobs) {
        if (jobs == null) return;
        for (int id : new int[] { WAKE, PERIODIC }) {
            if (jobs.getPendingJob(id) != null) jobs.cancel(id);
        }
    }

    private static void ensure(Context app, JobScheduler jobs, int id, String generation) {
        JobInfo old = jobs.getPendingJob(id);
        // Replacing a job with its own ID would interrupt an in-flight upload.
        if (old != null && generation.equals(old.getExtras().getString(GENERATION))) return;
        PersistableBundle extras = new PersistableBundle();
        extras.putString(GENERATION, generation);
        JobInfo.Builder builder = new JobInfo.Builder(id, new ComponentName(app, BackgroundSyncJob.class))
                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).setExtras(extras)
                .setBackoffCriteria(30_000, JobInfo.BACKOFF_POLICY_EXPONENTIAL);
        if (id == PERIODIC) builder.setPeriodic(15 * 60_000L);
        else builder.setMinimumLatency(2_000);
        if (jobs.schedule(builder.build()) != JobScheduler.RESULT_SUCCESS) {
            throw new IllegalStateException("sync_scheduler_unavailable");
        }
    }

    private static SyncConsentStore.State eligible(Context workspace) throws IOException {
        AccountLoginProtocol.Config config = NativeAccount.active(workspace);
        if (config == null || !config.builtin() || switching) return null;
        SyncConsentStore.State state = SyncConsentStore.load(workspace);
        if (state.revoked || state.account == null || state.device == null || state.expectedKey == null
                || state.selectedScopes == SyncConsentStore.LEGACY_SCOPE
                || !SyncConsentStore.validScopes(state.selectedScopes)
                || SyncConsentController.isStopped(state.generation)) return null;
        AccountWorkspace.requireCurrent(workspace);
        state.verifiedDeployment(config);
        return state;
    }

    @Override public boolean onStartJob(JobParameters params) {
        int id = params.getJobId();
        if (switching || (id != WAKE && id != PERIODIC)) return false;
        final UUID expected;
        try { expected = UUID.fromString(params.getExtras().getString(GENERATION, "")); }
        catch (IllegalArgumentException invalid) { return false; }
        Attempt attempt = new Attempt(params);
        Attempt previous = active.put(id, attempt);
        if (previous != null) previous.cancel.cancel();
        try {
            SyncWorker.EXECUTOR.execute(() -> transfer(attempt, expected));
        } catch (RejectedExecutionException busy) {
            MAIN.post(() -> finish(attempt, true));
        }
        return true;
    }

    private void transfer(Attempt attempt, UUID expected) {
        boolean retry = false;
        try {
            attempt.cancel.check();
            Context workspace = AccountWorkspace.scoped(getApplicationContext());
            SyncConsentStore.State state = eligible(workspace);
            if (state == null || !expected.equals(state.generation)) {
                refresh(getApplicationContext(), false);
                return;
            }
            attempt.cancel.check();
            SyncRound.Result result = SyncTransfer.runAutomatic(workspace, NativeAccount.active(workspace),
                    expected, attempt.cancel, () -> {});
            retry = result.uploadBudgetReached || result.downloadBudgetReached;
        } catch (IOException | RuntimeException failure) {
            Throwable cause = failure instanceof SyncRound.Failure ? failure.getCause() : failure;
            String error = ForegroundSync.error(cause);
            retry = "network".equals(error);
            if ("device_revoked".equals(error)) refresh(getApplicationContext(), false);
        } finally {
            boolean reschedule = retry;
            MAIN.post(() -> finish(attempt, reschedule));
        }
    }

    private void finish(Attempt attempt, boolean retry) {
        if (active.remove(attempt.params.getJobId(), attempt)) jobFinished(attempt.params, retry);
    }

    @Override public boolean onStopJob(JobParameters params) {
        Attempt attempt = active.remove(params.getJobId());
        if (attempt == null) return false;
        attempt.cancel.cancel();
        // The OS owns the retry. A late completion cannot finish a newer job.
        return !switching;
    }
}
