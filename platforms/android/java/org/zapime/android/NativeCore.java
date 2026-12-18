// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;
final class NativeCore {
    static { System.loadLibrary("zapime_core"); }
    static native long open(String root, boolean privateMode);
    static native String request(long handle, String json);
    static native String queryPersonal(String root, String json);
    static native String syncProfile(String root);
    static native String workspacePending(String root, int scopes);
    static native String ensureWorkspace(String root);
    // Stateless sync-worker operations; never borrow a keyboard InputSession.
    static native byte[] newSyncMaterial(String account);
    static native String syncMaterialInfo(String account, byte[] material);
    static native String syncKeyDescriptor(String account, byte[] material);
    static native String syncWorkspaceStatus(String root, String account, byte[] material);
    static native String prepareSync(String root, String account, byte[] material);
    static native String stageSyncUpload(String root, String account, byte[] material);
    static native String stageAutomaticSyncUpload(String root, String account, byte[] material);
    static native String stageScopedSyncUpload(String root, String account, byte[] material, int kind);
    static native String ackSyncUpload(String root, String account, String device, byte[] material, byte[] expectedWire, byte[] response);
    static native String ackAutomaticSyncUpload(String root, String account, String device, byte[] material, byte[] expectedWire, byte[] response);
    static native String syncPullCursor(String root, String account, byte[] material);
    static native String scopedSyncCursor(String root, String account, byte[] material, int kind);
    static native String syncInventoryPage(String root, String account, byte[] material, String after, int limit);
    static native String applySyncPage(String root, String account, byte[] material, long after, byte[] response);
    static native String applyAutomaticSyncPage(String root, String account, byte[] material, long after, byte[] response);
    static native String applyScopedSyncPage(String root, String account, byte[] material, int kind, long after, byte[] response);
    static native String scopedSyncConflicts(String root,String account,byte[] material,int kind);
    static native String chooseScopedSyncConflict(String root,String account,byte[] material,String token,String choice);
    static native String scopedSyncCopies(String root,String account,byte[] material);
    static native String assignScopedSyncCopy(String root,String account,byte[] material,String id,String code);
    static native byte[] createSyncRecovery(String account, byte[] material, byte[] codeOut);
    static native byte[] restoreSyncRecovery(String account, byte[] code, byte[] encrypted);
    static native byte[] createLocalBackup(String root, byte[] codeOut);
    static native String restoreLocalBackup(String root, byte[] code, byte[] encrypted);
    static native void close(long handle);
}
