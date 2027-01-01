// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.RejectedExecutionException;

/** One physically running foreground round at a time, carrying its durable consent generation. */
final class ForegroundSync implements Application.ActivityLifecycleCallbacks {
    private static volatile ForegroundSync instance;
    private final Application app;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Set<Activity> visible = Collections.newSetFromMap(new IdentityHashMap<>());
    private final ConnectivityManager connectivity;
    private ConnectivityManager.NetworkCallback callback;
    private Network network;
    private boolean connected, rerun, switching;
    private boolean sending;
    private SyncHttp.Cancellation running;
    private SyncConsentStore.State activeConsent;
    private Outcome last;
    private Outcome lastConfirmedWrite;
    private final Runnable periodic = new Runnable() {
        @Override public void run() {
            if (visible.isEmpty()) return;
            AccountLoginProtocol.Config config=NativeAccount.active(app);
            if(config!=null&&config.builtin())request(false);
            main.postDelayed(this,60_000);
        }
    };
    private final Runnable edited = () -> request(true);

    enum Phase { IDLE, OFFLINE, CHECKING, SENDING }

    static final class Outcome {
        final UUID generation;
        final SyncRound.Result result;
        final String error;
        final long completedAt;

        Outcome(UUID generation, SyncRound.Result result, String error) {
            this.generation = generation;
            this.result = result;
            this.error = error;
            completedAt = error == null && result != null && !result.uploadBudgetReached && !result.downloadBudgetReached
                    ? System.currentTimeMillis() : 0;
        }
    }

    static void install(Application app, AccountLoginProtocol.Config config) {
        if (instance == null) {
            instance = new ForegroundSync(app);
            app.registerActivityLifecycleCallbacks(instance);
        }
    }

    static void ready() {
        if (instance == null) return;
        BackgroundSyncJob.refresh(instance.app, instance.visible.isEmpty() || !instance.connected);
        instance.request(true);
    }

    static void dataChanged(Context context) {
        ForegroundSync active=instance;
        if(active==null){
            BackgroundSyncJob.refresh(context.getApplicationContext(),true);
            return;
        }
        active.main.post(()->{
            if(active.visible.isEmpty() || !active.connected){
                BackgroundSyncJob.refresh(active.app,true);
                return;
            }
            AccountLoginProtocol.Config config=NativeAccount.active(active.app);
            if(config==null||!config.builtin())return;
            active.main.removeCallbacks(active.edited);
            active.main.postDelayed(active.edited,1000);
        });
    }

    private static void pause() {
        if (instance == null) return;
        instance.rerun = false;
        if (instance.running != null) instance.running.cancel();
    }

    static void consentStopped() {
        pause();
        if (instance != null) BackgroundSyncJob.invalidate(instance.app, false);
    }

    /** Called on the main thread before submitting a switch to the control
     * worker. In-flight I/O ends on that worker before activation begins. */
    static void pauseSwitch() {
        if (instance == null) return;
        instance.switching = true;
        pause();
        BackgroundSyncJob.invalidate(instance.app, true);
    }

    static void resumeSwitch() {
        if (instance == null) return;
        instance.switching = false;
        instance.last = null;
        instance.lastConfirmedWrite = null;
        BackgroundSyncJob.switched(instance.app);
        instance.request(true);
    }

    static Outcome last(UUID generation) {
        if (instance == null || instance.last == null || !instance.last.generation.equals(generation)) return null;
        return instance.last;
    }

    static long lastConfirmedRevision(UUID generation) {
        Outcome previous = instance == null ? null : instance.lastConfirmedWrite;
        if (previous == null || !previous.generation.equals(generation)) return 0;
        return previous.result.confirmedRevision();
    }

    static SyncConsentStore.State activeConsent() {
        return instance == null ? null : instance.activeConsent;
    }

    static Phase phase(UUID generation) {
        if (instance == null || instance.visible.isEmpty()) return Phase.IDLE;
        if (!instance.connected) return Phase.OFFLINE;
        if (instance.activeConsent == null || !generation.equals(instance.activeConsent.generation)) return Phase.IDLE;
        return instance.sending ? Phase.SENDING : Phase.CHECKING;
    }

    private void refreshStatus() {
        for (Activity activity : new ArrayList<>(visible)) {
            if (activity instanceof AccountSyncActivity) ((AccountSyncActivity) activity).onAutomaticProgress();
        }
    }

    private ForegroundSync(Application app) {
        this.app = app;
        connectivity = app.getSystemService(ConnectivityManager.class);
    }

    @Override public void onActivityStarted(Activity activity) {
        if (activity instanceof AccountLoginCallbackActivity) return;
        if (visible.add(activity) && visible.size() == 1) {
            BackgroundSyncJob.refresh(app, false);
            watchNetwork();
            main.postDelayed(periodic,60_000);
        }
    }

    @Override public void onActivityStopped(Activity activity) {
        if (!visible.remove(activity) || !visible.isEmpty()) return;
        // Re-read the durable outbox, including a change whose debounce
        // timer or submitted transfer has not completed before leaving.
        BackgroundSyncJob.refresh(app, true);
        main.removeCallbacks(periodic);
        main.removeCallbacks(edited);
        pause();
        connected = false;
        network = null;
        ConnectivityManager.NetworkCallback previous = callback;
        callback = null;
        if (previous != null) {
            try {
                connectivity.unregisterNetworkCallback(previous);
            } catch (IllegalArgumentException alreadyGone) {
                // The system may remove a callback before this Activity stops.
            }
        }
    }

    private void watchNetwork() {
        if (connectivity == null) {
            connected = true;
            request(true);
            return;
        }
        ConnectivityManager.NetworkCallback next = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network available) {
                if (callback != this) return;
                network = available;
                connected = true;
                request(true);
                refreshStatus();
            }

            @Override public void onLost(Network lost) {
                if (callback != this || !lost.equals(network)) return;
                network = null;
                connected = false;
                pause();
                refreshStatus();
            }
        };
        callback = next;
        try {
            connectivity.registerDefaultNetworkCallback(next, main);
        } catch (RuntimeException unavailable) {
            callback = null;
            connected = true;
            request(true);
        }
    }

    private void request(boolean foregroundOrNetworkChanged) {
        if (switching || visible.isEmpty() || !connected) return;
        if (running != null) {
            rerun |= foregroundOrNetworkChanged;
            return;
        }
        SyncHttp.Cancellation cancel = new SyncHttp.Cancellation();
        running = cancel;
        try {
            SyncWorker.EXECUTOR.execute(() -> run(cancel));
        } catch (RejectedExecutionException busy) {
            running = null;
        }
    }

    private void run(SyncHttp.Cancellation cancel) {
        Outcome outcome = null;
        SyncConsentStore.State consent = null;
        try {
            cancel.check();
            AccountLoginProtocol.Config config = NativeAccount.active(app);
            if (config == null) return;
            consent = SyncConsentStore.load(app);
            if (consent.expectedKey != null && !SyncConsentController.isStopped(consent.generation)) {
                SyncConsentStore.State checked = consent;
                main.post(() -> {
                    if (running == cancel && !SyncConsentController.isStopped(checked.generation)) {
                        activeConsent = checked;
                        refreshStatus();
                    }
                });
                SyncRound.Result result = SyncTransfer.runAutomatic(app, config, consent.generation, cancel, () -> main.post(() -> {
                    if (running == cancel && !sending && !SyncConsentController.isStopped(checked.generation)) {
                        sending = true;
                        refreshStatus();
                    }
                }));
                outcome = new Outcome(consent.generation, result, null);
            }
        } catch (SyncRound.Failure incomplete) {
            if (consent != null) outcome = new Outcome(consent.generation, incomplete.completed, error(incomplete.getCause()));
        } catch (IOException | RuntimeException failed) {
            if (consent != null) outcome = new Outcome(consent.generation, null, error(failed));
        } finally {
            Outcome finished = outcome;
            main.post(() -> finish(cancel, finished));
        }
    }

    private void finish(SyncHttp.Cancellation cancel, Outcome outcome) {
        if (running != cancel) return;
        running = null;
        activeConsent = null;
        sending = false;
        boolean again = rerun;
        rerun = false;
        if (outcome != null && "device_revoked".equals(outcome.error)) BackgroundSyncJob.refresh(app, false);
        if (!switching && !visible.isEmpty() && outcome != null && !SyncConsentController.isStopped(outcome.generation)) {
            last = outcome;
            if (outcome.result != null && outcome.result.confirmedRevision() > lastConfirmedRevision(outcome.generation)) {
                lastConfirmedWrite = outcome;
            }
            for (Activity activity : new ArrayList<>(visible)) {
                if (activity instanceof AccountSyncActivity) ((AccountSyncActivity) activity).onAutomaticResult(outcome);
            }
        }
        if (again) request(false);
    }

    static String error(Throwable failure) {
        if (failure instanceof SyncTransfer.RejectedPage) return "page_rejected";
        if (failure instanceof SyncHttp.Failure) {
            String code = ((SyncHttp.Failure) failure).code;
            if ("network".equals(code) || "timeout".equals(code)) return "network";
            if ("unauthorized".equals(code) || "forbidden".equals(code)) return "device_revoked";
            if ("revision_conflict".equals(code)) return "revision_conflict";
        }
        if (failure != null && "sync_operation_origin_unverified".equals(failure.getMessage())) return "origin_unverified";
        if (failure != null && "sync_local_conflict".equals(failure.getMessage())) return "local_conflict";
        return "incomplete";
    }

    @Override public void onActivityCreated(Activity activity, Bundle state) {}
    @Override public void onActivityResumed(Activity activity) {}
    @Override public void onActivityPaused(Activity activity) {}
    @Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
    @Override public void onActivityDestroyed(Activity activity) {}
}
