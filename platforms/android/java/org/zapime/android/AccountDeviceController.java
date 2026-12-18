// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.time.OffsetDateTime;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONObject;

/** Device management requires the current account and a fresh browser proof
 * for revocation. It does not read or mutate personal data. */
final class AccountDeviceController {
    static final class Device {
        final UUID id;
        final String name,role;
        final boolean self,revoked;
        Device(UUID id,String name,String role,boolean self,boolean revoked) {
            this.id=id;this.name=name;this.role=role;this.self=self;this.revoked=revoked;
        }
        boolean removable(){return !self&&!revoked&&"member".equals(role);}
    }
    private static void check(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncConnection connection,SyncHttp.Cancellation cancel)throws IOException {
        cancel.check();
        if(!state.generation.equals(SyncConsentStore.load(context).generation)||connection==null
                || state.device==null || !state.matches(state.verifiedDeployment(config),connection.device)
                || !state.account.equals(connection.account)||!config.syncServer.equals(connection.server))
            throw new IOException("sync_connection_changed");
    }
    static List<Device> list(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            SyncHttp.Cancellation cancel)throws IOException {
        try(SyncConnection connection=SyncConnectionStore.load(context)){
            check(context,config,state,connection,cancel);
            byte[] body=connection.devices(cancel);
            try{
                JSONArray rows=new JSONObject(new String(body,StandardCharsets.UTF_8)).getJSONArray("devices");
                if(rows.length()>512)throw new IOException("device_response");
                List<Device> devices=new ArrayList<>();Set<UUID> seen=new HashSet<>();
                for(int i=0;i<rows.length();i++){
                    JSONObject row=rows.getJSONObject(i);UUID id=SyncConnection.id(row.getString("id"));
                    String name=row.getString("name"),role=row.getString("role");
                    if(!seen.add(id)||name.isEmpty()||name.length()>128||name.codePoints().anyMatch(c->c<32||c==127)
                            || !("owner".equals(role)||"member".equals(role)) || !row.has("revoked_at"))
                        throw new IOException("device_response");
                    OffsetDateTime.parse(row.getString("expires_at"));
                    boolean revoked=!row.isNull("revoked_at");
                    if(revoked)OffsetDateTime.parse(row.getString("revoked_at"));
                    devices.add(new Device(id,name,role,id.equals(connection.device),revoked));
                }
                check(context,config,state,connection,cancel);
                return devices;
            }catch(org.json.JSONException|java.time.DateTimeException invalid){throw new IOException("device_response");}
            finally{Arrays.fill(body,(byte)0);}
        }
    }
    static List<Device> revoke(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            AccountLoginProtocol.Exchange exchange,UUID target,SyncHttp.Cancellation cancel)throws IOException {
        byte[] reply=SyncHttp.exchangeLogin(exchange,cancel);
        try{
            return revokeWithProof(context,config,state,AccountLoginExchange.accessToken(reply),target,cancel);
        }finally{Arrays.fill(reply,(byte)0);}
    }

    static List<Device> revokeWithProof(Context context,AccountLoginProtocol.Config config,SyncConsentStore.State state,
            String proof,UUID target,SyncHttp.Cancellation cancel)throws IOException {
        try(SyncConnection connection=SyncConnectionStore.load(context)){
            check(context,config,state,connection,cancel);
            if(state.device.equals(target))throw new IOException("device_identity");
            boolean allowed=false;
            for(Device device:list(context,config,state,cancel))
                if(device.id.equals(target)&&device.removable())allowed=true;
            if(!allowed)throw new IOException("device_identity");
            check(context,config,state,connection,cancel);
            byte[] response=connection.revoke(proof,target,cancel);
            try{
                if(!new JSONObject(new String(response,StandardCharsets.UTF_8)).optBoolean("revoked"))
                    throw new IOException("device_response");
            }catch(org.json.JSONException invalid){throw new IOException("device_response");}
            finally{Arrays.fill(response,(byte)0);}
            check(context,config,state,connection,cancel);
        }
        return list(context,config,state,cancel);
    }
    private AccountDeviceController(){}
}
