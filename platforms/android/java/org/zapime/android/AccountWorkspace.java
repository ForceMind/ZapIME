// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.content.ContextWrapper;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.time.Instant;
import java.time.OffsetDateTime;
import java.util.Arrays;
import java.util.UUID;
import org.json.JSONObject;

/** A single durable active identity. The identity also determines the database, vault and queues.
 * Preparing a candidate does not change which workspace the keyboard or automatic sync sees.
 * Operations are serial on the sync control worker; explicit scoped contexts pin their workspace.
 */
final class AccountWorkspace {
    private static final String DIRECTORY = "zapime-accounts";
    private static final String INDEX = "active-v1.json";
    private static final Object MONITOR = new Object();
    private static volatile Runnable changeListener;
    // These listeners only repaint already open lists. A pull is not a
    // workspace switch and must never restart an editor or its composition.
    interface DataListener { void applied(File root); }
    private static final java.util.Set<DataListener> dataListeners = new java.util.HashSet<>();
    static void observeData(DataListener listener) { dataListeners.add(listener); }
    static void stopObservingData(DataListener listener) { dataListeners.remove(listener); }
    static void dataApplied(String root) {
        new Handler(Looper.getMainLooper()).post(() -> {
            File workspace = new File(root);
            for (DataListener listener : new java.util.ArrayList<>(dataListeners)) {
                if (dataListeners.contains(listener)) listener.applied(workspace);
            }
        });
    }
    private static volatile Snapshot cached;
    private static File cachedDirectory;

    private static final class Snapshot {
        final Selection active, legacy;
        Snapshot(Selection active, Selection legacy) {
            this.active = active;
            this.legacy = legacy;
        }
    }

    private static final class Selection {
        final String origin, key;
        final UUID account;
        final boolean legacyRoot, legacyVault;

        Selection(String origin, UUID account, boolean legacyRoot, boolean legacyVault) throws IOException {
            if (account == null || account.equals(new UUID(0, 0)) || legacyVault && !legacyRoot
                    || !SyncHttp.origin(origin).toString().equals(origin)) {
                throw new IOException("sync_workspace_identity");
            }
            this.origin = origin;
            this.account = account;
            this.legacyRoot = legacyRoot;
            this.legacyVault = legacyVault;
            key = hash("ZapIME/account-workspace/v1\n" + origin + "\n" + account);
        }

        boolean matches(SyncEnrollmentVault.Scope scope) {
            return origin.equals(scope.config.syncServer.toString()) && account.equals(scope.account);
        }

        JSONObject json() throws org.json.JSONException {
            return new JSONObject().put("origin", origin).put("account", account.toString())
                    .put("legacy_root", legacyRoot).put("legacy_vault", legacyVault);
        }

        static Selection parse(JSONObject json) throws Exception {
            if (json.length() != 4 || !(json.get("legacy_root") instanceof Boolean)
                    || !(json.get("legacy_vault") instanceof Boolean)) throw new IOException("sync_workspace_index");
            String raw = json.getString("account");
            UUID account = UUID.fromString(raw);
            if (!account.toString().equals(raw)) throw new IOException("sync_workspace_index");
            return new Selection(json.getString("origin"), account,
                    json.getBoolean("legacy_root"), json.getBoolean("legacy_vault"));
        }
    }

    /** The explicit legacy wrapper avoids resolving the currently active dynamic workspace. */
    private static final class Scoped extends ContextWrapper {
        final Selection selection;
        Scoped(Context base, Selection selection) {
            super(base);
            this.selection = selection;
        }
        @Override public Context getApplicationContext() { return this; }
    }

    private static Context base(Context context) {
        // Preserve the caller's storage context. The application context can point
        // at a different database and preferences than this transaction's guard.
        return context instanceof Scoped ? ((Scoped)context).getBaseContext() : context;
    }

    private static File directory(Context context) { return new File(base(context).getNoBackupFilesDir(), DIRECTORY); }

    private static Snapshot snapshot(Context context) {
        File directory = directory(context);
        synchronized (MONITOR) {
            if (cached != null && directory.equals(cachedDirectory)) return cached;
            try {
                File file = new File(directory, INDEX);
                Snapshot next;
                if (!file.exists()) {
                    next = new Snapshot(null, null);
                } else {
                    if (!file.isFile() || Files.isSymbolicLink(file.toPath()) || file.length() > 4096) {
                        throw new IOException("sync_workspace_index");
                    }
                    JSONObject data = new JSONObject(new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8));
                    if (data.length() != 2) throw new IOException("sync_workspace_index");
                    Selection active = Selection.parse(data.getJSONObject("active"));
                    Selection legacy = data.isNull("legacy") ? null : Selection.parse(data.getJSONObject("legacy"));
                    if ((legacy != null && !legacy.legacyRoot)
                            || active.legacyRoot && (legacy == null || !legacy.key.equals(active.key)
                                || legacy.legacyVault != active.legacyVault)) throw new IOException("sync_workspace_index");
                    next = new Snapshot(active, legacy);
                }
                cachedDirectory = directory;
                return cached = next;
            } catch (Exception invalid) {
                // A damaged pointer must not silently open another account or the legacy library.
                throw new IllegalStateException("sync_workspace_index", invalid);
            }
        }
    }

    static Context scoped(Context context) {
        if (context instanceof Scoped) return context;
        return new Scoped(base(context), snapshot(context).active);
    }

    private static Selection selection(Context context) {
        return context instanceof Scoped ? ((Scoped)context).selection : snapshot(context).active;
    }

    static String activeOrigin(Context context) {
        Selection selected = selection(context);
        return selected == null ? null : selected.origin;
    }

    static File activeRoot(Context context) {
        Selection selected = selection(context);
        File root = new File(base(context).getFilesDir(), "zapime");
        if (selected == null || selected.legacyRoot) return root;
        return new File(new File(base(context).getFilesDir(), DIRECTORY), selected.key);
    }

    static boolean dynamic(Context context) { return selection(context) != null; }

    static boolean current(Context context) {
        Selection pinned = selection(context), active = snapshot(base(context)).active;
        return pinned == null ? active == null : active != null && pinned.key.equals(active.key);
    }

    static void requireCurrent(Context context) throws IOException {
        if (!current(context)) throw new IOException("sync_workspace_changed");
    }

    static void requireAccount(Context context, UUID account) throws IOException {
        Selection selected = selection(context);
        if (selected != null && !selected.account.equals(account)) throw new IOException("sync_workspace_identity");
    }

    static void requireConnection(Context context, java.net.URI server, UUID account) throws IOException {
        requireAccount(context,account);
        Selection selected = selection(context);
        if(selected!=null && !selected.origin.equals(server.toString())) throw new IOException("sync_workspace_identity");
    }

    /** Existing S1–S6 wrapping aliases remain usable for the one verified migrated identity. */
    static String vaultNamespace(Context context, boolean consent) {
        Selection selected = selection(context);
        return selected == null || selected.legacyVault && !consent ? "" : selected.key + ".";
    }

    static File vaultDirectory(Context context, boolean consent) throws IOException {
        String namespace = vaultNamespace(context, consent);
        File root = base(context).getNoBackupFilesDir();
        if (namespace.isEmpty()) return root;
        File target = new File(new File(root, DIRECTORY), namespace.substring(0, namespace.length()-1));
        if ((!target.isDirectory() && !target.mkdirs()) || Files.isSymbolicLink(target.toPath())) {
            throw new IOException("sync_workspace_storage");
        }
        return target;
    }

    static SharedPreferences connectionPreferences(Context context) {
        String namespace = vaultNamespace(context, false);
        return base(context).getSharedPreferences(namespace.isEmpty() ? "sync_connection"
                : "sync_connection_" + namespace.substring(0, namespace.length()-1), Context.MODE_PRIVATE);
    }

    static void setChangeListener(Runnable listener) { changeListener = listener; }
    static void clearChangeListener(Runnable listener) {
        if (changeListener == listener) changeListener = null;
    }

    private static void commit(Context context, Selection selected, Selection legacy,
            SyncHttp.Cancellation cancel) throws IOException {
        File directory = directory(context);
        if ((!directory.isDirectory() && !directory.mkdirs()) || Files.isSymbolicLink(directory.toPath())) {
            throw new IOException("sync_workspace_storage");
        }
        File temporary = File.createTempFile("active-", ".tmp", directory);
        try {
            byte[] bytes = new JSONObject().put("active", selected.json())
                    .put("legacy", legacy == null ? JSONObject.NULL : legacy.json())
                    .toString().getBytes(StandardCharsets.UTF_8);
            try (FileOutputStream out = new FileOutputStream(temporary)) {
                out.write(bytes);
                out.getFD().sync();
            }
            synchronized (MONITOR) {
                // Atomic replacement is the single publication point. If it fails the
                // previous cached and on-disk selections stay usable.
                cancel.check();
                Files.move(temporary.toPath(), new File(directory, INDEX).toPath(),
                        StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                cachedDirectory = directory;
                cached = new Snapshot(selected, legacy);
            }
        } catch (org.json.JSONException invalid) {
            throw new IOException("sync_workspace_index");
        } finally {
            // The temporary file is either consumed by rename or remains disposable.
            temporary.delete();
        }
        Runnable listener = changeListener;
        if (listener != null) new Handler(Looper.getMainLooper()).post(() -> {
            if (changeListener == listener) listener.run();
        });
    }

    /** The old database may be reused only if it is unbound, or its server and
     * account have been proved by the existing protected connection/consent. */
    private static Selection candidate(Context context, Snapshot index, SyncEnrollmentVault.Scope scope)
            throws IOException {
        String origin = scope.config.syncServer.toString();
        if (index.active != null && index.active.matches(scope)) return index.active;
        if (index.legacy != null) {
            return index.legacy.matches(scope) ? index.legacy
                    : new Selection(origin, scope.account, false, false);
        }
        Context old = new Scoped(base(context), null);
        SyncConsentStore.State consent = SyncConsentStore.load(old);
        boolean consentMatches = false;
        if (scope.account.equals(consent.account)) {
            try {
                SyncEnrollmentVault.Scope verified = consent.verifiedDeployment(scope.config);
                consentMatches = verified != null && verified.subjectFingerprint.equals(scope.subjectFingerprint);
            } catch (IOException mismatch) { /* unrelated deployment */ }
        }
        try (SyncConnection connection = SyncConnectionStore.load(old)) {
            boolean connected = connection != null && connection.account.equals(scope.account)
                    && connection.server.equals(scope.config.syncServer);
            if (connected && (consent.account == null || consentMatches) || connection == null && consentMatches) {
                SyncDatabase.check(old, scope.account);
                return new Selection(origin, scope.account, true, true);
            }
            if (connection == null && consent.account == null && SyncDatabase.unbound(old)) {
                return new Selection(origin, scope.account, true, false);
            }
        }
        return new Selection(origin, scope.account, false, false);
    }

    static int pending(Context context) throws IOException {
        worker();
        Context active = scoped(context);
        SyncConsentStore.State consent = SyncConsentStore.load(active);
        if (consent.expectedKey == null || consent.selectedScopes == 0) return 0;
        String response = NativeCore.workspacePending(activeRoot(active).getAbsolutePath(), consent.selectedScopes);
        try {
            JSONObject data = new JSONObject(response);
            long count = data.getLong("pending");
            if (data.length() != 1 || count < 0 || count > Integer.MAX_VALUE) throw new IllegalArgumentException();
            return (int)count;
        } catch (Exception invalid) {
            throw new IOException("sync_workspace_pending");
        }
    }

    /** Called after successful HTTPS account lookup. No new device or vault material is created. */
    static SyncConsentStore.State activate(Context context, SyncEnrollmentVault.Scope scope, String token,
            SyncHttp.Cancellation cancel) throws IOException {
        worker();
        cancel.check();
        requireIdentity(scope, token, cancel);
        Snapshot previous = snapshot(context);
        Selection selected = candidate(context, previous, scope);
        Context target = new Scoped(base(context), selected);
        SyncConsentStore.State old = SyncConsentStore.remembered(target);
        if (old.account == null && selected.legacyVault) {
            old = SyncConsentStore.load(new Scoped(base(context), null));
        }
        UUID device = null;
        try (SyncConnection connection = SyncConnectionStore.load(target)) {
            if (connection != null) {
                requireConnection(scope, connection);
                try { device = verify(connection, cancel); }
                catch (SyncHttp.Failure failure) {
                    if (!"unauthorized".equals(failure.code) && !"forbidden".equals(failure.code)) throw failure;
                }
            }
        }
        ensureDatabase(target, scope.account);
        cancel.check();
        SyncConsentStore.State state = SyncConsentStore.enterVerified(target, scope, device, old);
        Selection legacy = selected.legacyRoot ? selected : previous.legacy;
        // Updating an already-selected identity requires no second disk publication.
        if (previous.active == null || !previous.active.key.equals(selected.key)) {
            cancel.check();
            commit(context, selected, legacy, cancel);
        }
        return state;
    }

    /** Explicit post-login permission path. Reuses existing enrollment and
     * replaces revoked devices only after fresh authentication. */
    static SyncConsentStore.State authorize(Context context, SyncEnrollmentVault.Scope scope, String token,
            SyncHttp.Cancellation cancel) throws IOException {
        worker();
        cancel.check();
        Selection selected = selection(context);
        if (selected == null || !selected.matches(scope)) throw new IOException("sync_workspace_identity");
        Context current = scoped(context);
        SyncConsentStore.State state = SyncConsentStore.load(current);
        requireIdentity(scope, token, cancel);
        if (!scope.account.equals(state.account)
                || !state.verifiedDeployment(scope.config).subjectFingerprint.equals(scope.subjectFingerprint)) {
            throw new IOException("sync_consent_identity");
        }
        ensureDatabase(current, scope.account);
        UUID device;
        try (SyncConnection saved = SyncConnectionStore.load(current)) {
            if (saved == null) {
                try (SyncEnrollmentVault.Pending pending = SyncEnrollmentVault.prepareAutomatic(current, scope);
                     SyncConnection verified = new SyncEnrollmentRequest(pending).authorize(token, cancel)) {
                    cancel.check();
                    SyncConnectionStore.promoteAutomatic(current, verified, cancel);
                    device = verified.device;
                }
            } else {
                requireConnection(scope, saved);
                try {
                    device = verify(saved, cancel);
                } catch (SyncHttp.Failure failure) {
                    if (!"unauthorized".equals(failure.code)) throw failure;
                    try (SyncEnrollmentVault.Pending replacement = SyncEnrollmentVault.prepareReplacement(current, scope, saved.device);
                         SyncConnection verified = new SyncEnrollmentRequest(replacement).authorize(token, cancel)) {
                        cancel.check();
                        SyncConnectionStore.promoteReplacement(current, saved, verified, cancel);
                        device = verified.device;
                    }
                }
            }
        }
        cancel.check();
        return SyncConsentStore.enterVerified(current, scope, device, state);
    }

    private static void requireIdentity(SyncEnrollmentVault.Scope scope, String token,
            SyncHttp.Cancellation cancel) throws IOException {
        byte[] response = SyncHttp.accountLogin(scope.config, token, cancel);
        try {
            SyncEnrollmentVault.Scope actual = AccountLoginExchange.parseIdentity(scope.config, response);
            if (!scope.account.equals(actual.account) || !scope.subjectFingerprint.equals(actual.subjectFingerprint)) {
                throw new IOException("sync_workspace_identity");
            }
        } finally { Arrays.fill(response, (byte)0); }
    }

    private static void requireConnection(SyncEnrollmentVault.Scope scope, SyncConnection saved) throws IOException {
        if (!scope.account.equals(saved.account) || !scope.config.syncServer.equals(saved.server)) {
            throw new IOException("sync_connection_identity");
        }
    }

    private static UUID verify(SyncConnection saved, SyncHttp.Cancellation cancel) throws IOException {
        byte[] reply = saved.inspect(cancel);
        try (SyncConnection verified = saved.verify(reply)) {
            cancel.check();
            if (!saved.matchesSnapshot(verified) || !Instant.now().isBefore(OffsetDateTime.parse(verified.expires).toInstant())) {
                throw new SyncHttp.Failure("unauthorized");
            }
            return verified.device;
        } finally { Arrays.fill(reply, (byte)0); }
    }

    private static void ensureDatabase(Context context, UUID account) throws IOException {
        SyncDatabase.check(context, account);
        if (!"{\"initialized\":true}".equals(NativeCore.ensureWorkspace(activeRoot(context).getAbsolutePath()))) {
            throw new IOException("sync_workspace_uninitialized");
        }
        SyncDatabase.check(context, account);
    }

    private static String hash(String identity) {
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(identity.getBytes(StandardCharsets.UTF_8));
            StringBuilder hex = new StringBuilder(64);
            for (byte b : digest) hex.append(Character.forDigit((b >>> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
            return hex.toString();
        } catch (java.security.NoSuchAlgorithmException impossible) { throw new AssertionError(impossible); }
    }

    private static void worker() throws IOException {
        if (Looper.myLooper() == Looper.getMainLooper()) throw new IOException("sync_workspace_requires_worker");
    }

    private AccountWorkspace() {}
}
