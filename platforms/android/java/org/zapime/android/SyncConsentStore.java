// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.os.Looper;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.UUID;

/** Durable, device-local sign-in and explicit sync consent. Holds public identities only. */
final class SyncConsentStore {
    private static final int VERSION = 1, NAMED_VERSION = 2, MAX_BYTES = 512;
    static final int LEGACY_SCOPE = 1, SELECTED_SCOPES = (1<<1)|(1<<3)|(1<<4)|(1<<5);
    static boolean validScopes(int scopes) {
        return scopes == LEGACY_SCOPE || scopes != 0 && (scopes & ~SELECTED_SCOPES) == 0;
    }
    private static final UUID SLOT = UUID.fromString("54ebda61-ba6c-437e-9462-e5fed5ce159a");
    private static final UUID REMEMBERED = UUID.fromString("a8d1379b-2ea3-4036-a3ba-ebb1fa04e7c5");
    private static final UUID NONE = new UUID(0, 0);

    static final class State {
        final UUID generation, account, device;
        final SyncKeyRegistration.Descriptor expectedKey;
        final int selectedScopes;
        final boolean revoked;
        final String displayName;
        private final String subjectFingerprint;
        private final byte[] binding;

        private State(UUID generation, UUID account, UUID device, String subjectFingerprint, byte[] binding,
                SyncKeyRegistration.Descriptor expectedKey, int selectedScopes) {
            this(generation,account,device,subjectFingerprint,binding,expectedKey,selectedScopes,false,null);
        }
        private State(UUID generation,UUID account,UUID device,String subjectFingerprint,byte[] binding,
                SyncKeyRegistration.Descriptor expectedKey,int selectedScopes,boolean revoked,String displayName) {
            this.generation = generation;
            this.account = account;
            this.device = device;
            this.subjectFingerprint = subjectFingerprint;
            this.binding = binding;
            this.expectedKey = expectedKey;
            this.selectedScopes = selectedScopes;
            this.revoked=revoked;
            this.displayName=displayName;
        }

        private static State signedOut(UUID generation) {
            return new State(generation, null, null, null, null, null,0);
        }

        boolean matches(SyncEnrollmentVault.Scope verified, UUID currentDevice) {
            return account != null && verified != null && account.equals(verified.account) && device != null
                    && device.equals(currentDevice) && MessageDigest.isEqual(binding, verified.binding());
        }

        SyncEnrollmentVault.Scope verifiedDeployment(AccountLoginProtocol.Config config) throws IOException {
            if (account == null) return null;
            SyncEnrollmentVault.Scope scope = new SyncEnrollmentVault.Scope(config, account, subjectFingerprint,displayName);
            if (!MessageDigest.isEqual(binding, scope.binding())) throw new IOException("sync_consent_deployment_changed");
            return scope;
        }

        // Callers must derive the supplied descriptor from the actual vault and bound workspace.
        boolean permits(SyncEnrollmentVault.Scope verified, UUID currentDevice, SyncKeyRegistration.Descriptor prepared) {
            return expectedKey != null && matches(verified, currentDevice) && expectedKey.same(prepared);
        }
    }

    static State load(Context context) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            return loadLocked(context);
        }
    }

    /** Previous authorization is available only in this exact identity's slot. */
    static State remembered(Context context) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            Context workspace = AccountWorkspace.scoped(context);
            State current = loadLocked(workspace);
            return current.account != null ? current : loadLocked(workspace, REMEMBERED);
        }
    }

    static State enterVerified(Context context, SyncEnrollmentVault.Scope verified, UUID device,
            State previous) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            int scopes = 0;
            SyncKeyRegistration.Descriptor key = null;
            if (previous != null && verified.account.equals(previous.account)) {
                SyncEnrollmentVault.Scope deployment = previous.verifiedDeployment(verified.config);
                if (!verified.subjectFingerprint.equals(deployment.subjectFingerprint)) {
                    throw new IOException("sync_consent_identity");
                }
                scopes = previous.selectedScopes;
                if (!previous.revoked && previous.matches(verified, device)) key = previous.expectedKey;
            }
            return persist(context, new State(UUID.randomUUID(), verified.account, device,
                    verified.subjectFingerprint, verified.binding(), key, scopes, false, verified.displayName));
        }
    }

    /** Starting any new login discards the previous permission even if the browser is later cancelled. */
    static State beginLogin(Context context, SyncHttp.Cancellation cancel) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            loadLocked(context);
            cancel.check();
            return persist(context, State.signedOut(UUID.randomUUID()));
        }
    }

    static State completeLogin(Context context, UUID attempt, SyncEnrollmentVault.Scope verified, UUID device,
            SyncHttp.Cancellation cancel) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            State current = requireGeneration(context, attempt);
            if (current.account != null || verified == null || NONE.equals(device)) throw new IOException("sync_consent_identity");
            return persist(context, new State(UUID.randomUUID(), verified.account, device, verified.subjectFingerprint,
                    verified.binding(), null,0,false,verified.displayName));
        }
    }

    static void requireLoginAttempt(Context context, UUID attempt, SyncHttp.Cancellation cancel) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            if (requireGeneration(context, attempt).account != null) throw new IOException("sync_consent_changed");
        }
    }

    /** Consent locks the registered identity, including when local material still needs recovery. */
    static State enable(Context context, UUID generation, SyncEnrollmentVault.Scope verified, UUID device,
            SyncKeyRegistration.Result remote, SyncHttp.Cancellation cancel) throws IOException {
        return enable(context,generation,verified,device,remote,cancel,LEGACY_SCOPE);
    }

    static State enable(Context context, UUID generation, SyncEnrollmentVault.Scope verified, UUID device,
            SyncKeyRegistration.Result remote, SyncHttp.Cancellation cancel, int selectedScopes) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            State current = requireGeneration(context, generation);
            if (current.revoked || !current.matches(verified, device) || remote == null || !current.account.equals(remote.account)
                    || !"registered".equals(remote.state) || remote.descriptor == null
                    || !validScopes(selectedScopes) || (verified.config.builtin() && selectedScopes == LEGACY_SCOPE)) {
                throw new IOException("sync_consent_identity");
            }
            cancel.check();
            return persist(context, new State(UUID.randomUUID(), current.account, current.device,
                    current.subjectFingerprint, current.binding, remote.descriptor,selectedScopes,false,current.displayName));
        }
    }

    static State disable(Context context, UUID generation) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            State current = requireGeneration(context, generation);
            return persist(context, new State(UUID.randomUUID(), current.account, current.device,
                    current.subjectFingerprint, current.binding, null,0,false,current.displayName));
        }
    }

    static State revoke(Context context,UUID generation) throws IOException {
        worker();
        synchronized(SyncConsentStore.class){
            State current=requireGeneration(context,generation);
            if(current.account==null||current.device==null)throw new IOException("sync_consent_identity");
            return persist(context,new State(UUID.randomUUID(),current.account,current.device,
                    current.subjectFingerprint,current.binding,null,current.selectedScopes,true,current.displayName));
        }
    }

    static State changeScopes(Context context, UUID generation, int scopes, SyncHttp.Cancellation cancel) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            State current = requireGeneration(context, generation);
            if (current.expectedKey == null || current.selectedScopes == LEGACY_SCOPE
                    || (scopes != 0 && (!validScopes(scopes) || scopes == LEGACY_SCOPE))) {
                throw new IOException("sync_consent_identity");
            }
            return persist(context, new State(UUID.randomUUID(), current.account, current.device,
                    current.subjectFingerprint, current.binding, scopes == 0 ? null : current.expectedKey,scopes,false,current.displayName));
        }
    }

    static State signOut(Context context, UUID generation, SyncHttp.Cancellation cancel) throws IOException {
        worker();
        synchronized (SyncConsentStore.class) {
            cancel.check();
            State current = requireGeneration(context, generation);
            if (current.account == null) throw new IOException("sync_consent_identity");
            cancel.check();
            if (AccountWorkspace.dynamic(context)) persist(context, current, REMEMBERED);
            cancel.check();
            return persist(context, State.signedOut(UUID.randomUUID()));
        }
    }

    private static State requireGeneration(Context context, UUID generation) throws IOException {
        State current = loadLocked(context);
        if (!current.generation.equals(generation)) throw new IOException("sync_consent_changed");
        return current;
    }

    private static State persist(Context context, State state) throws IOException {
        return persist(context, state, SLOT);
    }

    private static State persist(Context context, State state, UUID slot) throws IOException {
        ByteArrayOutputStream wire = new ByteArrayOutputStream();
        try (DataOutputStream out = new DataOutputStream(wire)) {
            out.writeByte(state.displayName==null?VERSION:NAMED_VERSION);
            uuid(out, state.generation);
            out.writeByte(state.account == null ? 0 : state.revoked ? 3 : state.expectedKey != null ? 2
                    : state.selectedScopes == 0 ? 1 : 4);
            if (state.account != null) {
                uuid(out, state.account);
                uuid(out, state.device == null ? NONE : state.device);
                out.writeUTF(state.subjectFingerprint);
                out.write(state.binding);
                if(state.displayName!=null)out.writeUTF(state.displayName);
                if (state.expectedKey != null) {
                    byte[] descriptor = state.expectedKey.wire();
                    out.writeInt(state.selectedScopes);
                    out.writeShort(descriptor.length);
                    out.write(descriptor);
                } else if(state.revoked || state.selectedScopes != 0) {
                    out.writeInt(state.selectedScopes);
                }
            }
        }
        byte[] bytes = wire.toByteArray();
        try {
            // SyncSecrets verifies the committed plaintext before returning.
            SyncSecrets.saveSyncConsent(context, slot, bytes);
            return state;
        } finally {
            Arrays.fill(bytes, (byte) 0);
        }
    }

    private static State loadLocked(Context context) throws IOException {
        return loadLocked(context, SLOT);
    }

    private static State loadLocked(Context context, UUID slot) throws IOException {
        byte[] wire = SyncSecrets.loadSyncConsent(context, slot);
        if (wire == null) return State.signedOut(NONE);
        try (DataInputStream in = new DataInputStream(new ByteArrayInputStream(wire))) {
            if(wire.length>MAX_BYTES)throw invalid();
            int version=in.readUnsignedByte();
            if(version!=VERSION&&version!=NAMED_VERSION)throw invalid();
            UUID generation = uuid(in);
            if (NONE.equals(generation)) throw invalid();
            int mode = in.readUnsignedByte();
            State state;
            if (mode == 0) {
                if(version!=VERSION)throw invalid();
                state = State.signedOut(generation);
            } else if (mode == 1 || mode == 2 || mode == 3 || mode == 4) {
                UUID account = uuid(in), device = uuid(in);
                String subject = in.readUTF();
                if (NONE.equals(account) || !subject.matches("[0-9a-f]{64}")) throw invalid();
                byte[] binding = new byte[32];
                in.readFully(binding);
                String displayName=version==NAMED_VERSION?in.readUTF():null;
                if(displayName!=null&&!displayName.matches("[a-z0-9][a-z0-9._-]{2,63}"))throw invalid();
                SyncKeyRegistration.Descriptor key = null;
                int selectedScopes = 0;
                if (mode == 2) {
                    selectedScopes = in.readInt();
                    if (NONE.equals(device) || !validScopes(selectedScopes)) throw invalid();
                    int length = in.readUnsignedShort();
                    if (length == 0 || length > in.available()) throw invalid();
                    byte[] descriptor = new byte[length];
                    in.readFully(descriptor);
                    key = SyncKeyRegistration.parseDescriptor(descriptor);
                } else if(mode==3 || mode==4) {
                    selectedScopes=in.readInt();
                    if(mode==3 && NONE.equals(device)||selectedScopes!=0&&!validScopes(selectedScopes)
                            ||mode==4 && selectedScopes==0)throw invalid();
                }
                state = new State(generation, account, NONE.equals(device) ? null : device, subject, binding, key,selectedScopes,mode==3,displayName);
            } else {
                throw invalid();
            }
            if (in.read() != -1) throw invalid();
            return state;
        } catch (IOException | RuntimeException malformed) {
            throw invalid();
        } finally {
            Arrays.fill(wire, (byte) 0);
        }
    }

    private static void uuid(DataOutputStream out, UUID id) throws IOException {
        out.writeLong(id.getMostSignificantBits());
        out.writeLong(id.getLeastSignificantBits());
    }

    private static UUID uuid(DataInputStream in) throws IOException {
        return new UUID(in.readLong(), in.readLong());
    }

    private static IOException invalid() {
        return new IOException("sync_consent_format");
    }

    private static void worker() throws IOException {
        if (Looper.myLooper() == Looper.getMainLooper()) throw new IOException("sync_consent_requires_worker");
    }

    private SyncConsentStore() {}
}
