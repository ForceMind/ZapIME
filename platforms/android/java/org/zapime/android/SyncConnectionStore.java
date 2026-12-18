// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;
import android.content.Context;
import android.os.Looper;
import java.io.IOException;
import java.util.*;

/** Only the account UUID index is plain; server and bearer credential live in their own vault. */
final class SyncConnectionStore {
    private static void worker()throws IOException{if(Looper.myLooper()==Looper.getMainLooper())throw new IOException("sync_connection_requires_worker");}
    private static UUID active(Context context)throws IOException {
        String raw=AccountWorkspace.connectionPreferences(context).getString("active_account",null);
        if(raw==null)return null;
        try{UUID id=UUID.fromString(raw);if(!id.toString().equals(raw)||id.equals(new UUID(0,0)))throw new IllegalArgumentException();return id;}
        catch(RuntimeException invalid){throw new IOException("sync_connection_index");}
    }
    static SyncConnection load(Context context)throws IOException {
        worker();context=AccountWorkspace.scoped(context);synchronized(SyncConnectionStore.class){
            UUID account=active(context);if(account==null)return null;
            byte[] bytes=SyncSecrets.loadConnection(context,account);if(bytes==null)throw new IOException("sync_connection_missing");
            try{SyncConnection result=SyncConnection.stored(bytes);try{if(!result.account.equals(account))throw new IOException("sync_connection_identity");AccountWorkspace.requireConnection(context,result.server,result.account);return result;}catch(IOException invalid){result.close();throw invalid;}}
            finally{Arrays.fill(bytes,(byte)0);}
        }
    }
    static void save(Context context,SyncConnection connection)throws IOException {
        worker();context=AccountWorkspace.scoped(context);synchronized(SyncConnectionStore.class){
            AccountWorkspace.requireConnection(context,connection.server,connection.account);SyncDatabase.check(context,connection.account);
            try(SyncConnection previous=load(context)){
                if(previous!=null&&(!previous.account.equals(connection.account)||!previous.server.equals(connection.server)))throw new IOException("sync_connection_switch");
            }
            byte[] bytes=connection.encode();
            try{SyncSecrets.saveConnection(context,connection.account,bytes);}
            finally{Arrays.fill(bytes,(byte)0);}
            activate(context,connection.account);
        }
    }
    static void promoteEnrollment(Context context,SyncConnection connection,SyncHttp.Cancellation cancel)throws IOException {
        worker();context=AccountWorkspace.scoped(context);
        cancel.check();
        synchronized(SyncConnectionStore.class){
            AccountWorkspace.requireConnection(context,connection.server,connection.account);SyncDatabase.check(context,connection.account);
            if(!connection.validEnrollmentSession())throw new IOException("sync_enrollment_session");
            try(SyncConnection previous=load(context)){
                if(previous!=null){
                    if(!previous.matchesSnapshot(connection))throw new IOException("sync_connection_exists");
                    cancel.check();
                    return;
                }
            }
            byte[] bytes=connection.encode();
            try{
                cancel.check();
                SyncSecrets.createConnection(context,connection.account,bytes);
            }finally{Arrays.fill(bytes,(byte)0);}
            // An interrupted activation leaves a create-only encrypted credential that can be read back on retry.
            cancel.check();
            if(!connection.validEnrollmentSession())throw new IOException("sync_enrollment_session");
            activate(context,connection.account);
            try(SyncConnection saved=load(context)){
                if(!connection.matchesSnapshot(saved))throw new IOException("sync_connection_commit");
            }
        }
    }
    static void promoteAutomatic(Context context,SyncConnection connection,SyncHttp.Cancellation cancel)throws IOException {
        worker();context=AccountWorkspace.scoped(context);
        synchronized(SyncConnectionStore.class){
            cancel.check();
            AccountWorkspace.requireConnection(context,connection.server,connection.account);SyncDatabase.check(context,connection.account);
            if(!connection.validEnrollmentSession())throw new IOException("sync_enrollment_session");
            boolean known=false;
            try(SyncConnection active=load(context)){
                if(active!=null){
                    if(!connection.sameDeviceCredential(active))throw new IOException("sync_connection_exists");
                    known=true;
                }
            }
            // A successful write can outlive an interrupted activation of the account index.
            byte[] previous=SyncSecrets.loadConnection(context,connection.account);
            try{
                if(previous!=null){
                    try(SyncConnection stored=SyncConnection.stored(previous)){
                        if(!connection.sameDeviceCredential(stored))throw new IOException("sync_connection_exists");
                        known=true;
                    }
                }
            }finally{if(previous!=null)Arrays.fill(previous,(byte)0);}
            byte[] bytes=connection.encode();
            try{
                cancel.check();
                if(known)SyncSecrets.saveConnection(context,connection.account,bytes);
                else SyncSecrets.createConnection(context,connection.account,bytes);
            }finally{Arrays.fill(bytes,(byte)0);}
            cancel.check();
            activate(context,connection.account);
            try(SyncConnection committed=load(context)){
                if(!connection.matchesSnapshot(committed))throw new IOException("sync_connection_commit");
            }
        }
    }
    static void promoteReplacement(Context context,SyncConnection revoked,SyncConnection replacement,
            SyncHttp.Cancellation cancel)throws IOException {
        worker();context=AccountWorkspace.scoped(context);
        synchronized(SyncConnectionStore.class){
            cancel.check();
            AccountWorkspace.requireConnection(context,replacement.server,replacement.account);SyncDatabase.check(context,replacement.account);
            if(!replacement.validEnrollmentSession() || !revoked.account.equals(replacement.account)
                    || !revoked.server.equals(replacement.server) || revoked.device.equals(replacement.device))
                throw new IOException("sync_enrollment_session");
            try(SyncConnection current=load(context)){
                if(current==null || !revoked.matchesSnapshot(current))throw new IOException("sync_connection_changed");
            }
            byte[] bytes=replacement.encode();
            try{cancel.check();SyncSecrets.saveConnection(context,replacement.account,bytes);}
            finally{Arrays.fill(bytes,(byte)0);}
            cancel.check();
            try(SyncConnection committed=load(context)){
                if(!replacement.matchesSnapshot(committed))throw new IOException("sync_connection_commit");
            }
        }
    }
    private static void activate(Context context,UUID account)throws IOException {
        if(!AccountWorkspace.connectionPreferences(context).edit().putString("active_account",account.toString()).commit()){
            throw new IOException("sync_connection_index");
        }
    }
    static void forget(Context context)throws IOException {
        worker();context=AccountWorkspace.scoped(context);synchronized(SyncConnectionStore.class){
            UUID account=active(context);if(account!=null)SyncSecrets.forgetConnection(context,account);
            if(!AccountWorkspace.connectionPreferences(context).edit().remove("active_account").commit())throw new IOException("sync_connection_index");
        }
    }
    private SyncConnectionStore(){}
}
