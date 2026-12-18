// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import java.io.File;
import java.io.IOException;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONObject;

/** Only the currently consented workspace can read or select a local conflict. */
final class SyncConflictController {
    private static JSONObject reply(String raw) throws IOException {
        try {
            if (raw == null || raw.length() > 300_000) throw new IOException("sync_conflict_response");
            JSONObject value = new JSONObject(raw);
            if (value.has("error")) throw new IOException("sync_conflict_changed");
            return value;
        } catch (org.json.JSONException invalid) {
            throw new IOException("sync_conflict_response");
        }
    }

    private interface Action { JSONObject run(String root,String account,byte[] material) throws IOException; }

    private static JSONObject use(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel,Action action) throws IOException {
        if (!config.builtin() || state.expectedKey==null) throw new IOException("sync_consent_identity");
        try (SyncConnection connection=SyncConnectionStore.load(context)) {
            if (connection==null) throw new IOException("sync_connection_missing");
            SyncKeyRegistration.Descriptor local=SyncKeyRegistration.preparedLocal(context,connection,cancel);
            SyncConsentController.requireTransfer(context,state,config,connection,local,cancel);
            byte[] material=SyncSecrets.load(context,state.account);
            if (material==null)throw new IOException("sync_material_missing");
            try {
                String root=new File(context.getFilesDir(),"zapime").getAbsolutePath();
                JSONObject result=action.run(root,state.account.toString(),material);
                SyncConsentController.requireTransfer(context,state,config,connection,local,cancel);
                return result;
            } finally { Arrays.fill(material,(byte)0); }
        }
    }

    static JSONObject next(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel) throws IOException {
        return use(context,config,state,cancel,(root,account,material) -> {
            for (int kind:new int[]{1,3,4}) {
                if ((state.selectedScopes&(1<<kind))==0)continue;
                JSONObject value=reply(NativeCore.scopedSyncConflicts(root,account,material,kind));
                JSONArray rows=value.optJSONArray("conflicts");
                if (rows==null)throw new IOException("sync_conflict_response");
                if (rows.length()!=0)return rows.optJSONObject(0);
            }
            return null;
        });
    }
    static void choose(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel,JSONObject item,String choice) throws IOException {
        int kind=item.optInt("kind");
        if (kind!=1&&kind!=3&&kind!=4 || (state.selectedScopes&(1<<kind))==0)
            throw new IOException("sync_consent_identity");
        String token=item.optString("token");
        JSONObject value=use(context,config,state,cancel,(root,account,material)->
                reply(NativeCore.chooseScopedSyncConflict(root,account,material,token,choice)));
        if (!value.optBoolean("chosen"))throw new IOException("sync_conflict_changed");
    }
    static JSONObject copy(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel) throws IOException {
        return use(context,config,state,cancel,(root,account,material)->{
            JSONArray rows=reply(NativeCore.scopedSyncCopies(root,account,material)).optJSONArray("copies");
            if (rows==null)throw new IOException("sync_conflict_response");
            return rows.optJSONObject(0);
        });
    }
    static void assign(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel,String id,String code) throws IOException {
        JSONObject value=use(context,config,state,cancel,(root,account,material)->
                reply(NativeCore.assignScopedSyncCopy(root,account,material,id,code)));
        if (!value.optBoolean("assigned"))throw new IOException("sync_conflict_changed");
    }
    private SyncConflictController(){}
}
