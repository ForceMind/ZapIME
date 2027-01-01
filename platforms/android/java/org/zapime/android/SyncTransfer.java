// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.os.Looper;
import android.os.SystemClock;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;
import java.util.UUID;
import org.json.JSONObject;

/** Explicit manual and consent-gated foreground transport. Holds no database transaction across HTTPS,
 * never borrows an input session, and never persists an enabled/upload marker. */
final class SyncTransfer {
    private static final long ROUND_BUDGET_MS=90_000;
    private static final Set<String> RETENTION=new HashSet<>(Arrays.asList("saved","not_eligible","failed"));
    static final class RejectedPage extends IOException {
        final String retention;
        RejectedPage(String retention){super("sync_page_rejected");this.retention=retention;}
    }
    private static void fields(JSONObject object,String... expected)throws IOException {
        Set<String> actual=new HashSet<>();java.util.Iterator<String> keys=object.keys();while(keys.hasNext())actual.add(keys.next());
        if(!actual.equals(new HashSet<>(Arrays.asList(expected))))throw new IOException("sync_native_response");
    }
    private static JSONObject reply(String raw,int limit)throws IOException {
        if(raw==null||raw.length()==0||raw.length()>limit)throw new IOException("sync_native_response");
        try{
            JSONObject object=new JSONObject(raw);
            if(object.has("error")){
                if("sync_client_page_rejected".equals(object.optString("error"))){
                    fields(object,"error","cause","retention","retained_id","retention_error");
                    Object retained=object.get("retention"),cause=object.get("cause"),id=object.get("retained_id"),error=object.get("retention_error");
                    if(!(retained instanceof String)||!RETENTION.contains(retained)||!(cause instanceof String)||!((String)cause).matches("[a-z0-9_]{1,96}"))throw new IOException("sync_native_response");
                    if("saved".equals(retained)){
                        if(!(id instanceof String)||!((String)id).matches("[0-9a-f]{64}")||error!=JSONObject.NULL)throw new IOException("sync_native_response");
                    }else if("not_eligible".equals(retained)){
                        if(id!=JSONObject.NULL||error!=JSONObject.NULL)throw new IOException("sync_native_response");
                    }else if(id!=JSONObject.NULL||!(error instanceof String)||!((String)error).matches("[a-z0-9_]{1,96}"))throw new IOException("sync_native_response");
                    throw new RejectedPage((String)retained);
                }
                fields(object,"error");
                String code=object.optString("error");
                if("sync_client_record_too_large".equals(code)||"sync_operation_origin_unverified".equals(code)
                        || "sync_local_conflict".equals(code)){
                    throw new IOException(code);
                }
                throw new IOException("sync_native_rejected");
            }
            return object;
        }catch(IOException fixed){throw fixed;}
        catch(Exception malformed){throw new IOException("sync_native_response");}
    }
    private static long number(JSONObject object,String name)throws IOException {
        Object value=object.opt(name);
        if(!(value instanceof Integer)&&!(value instanceof Long))throw new IOException("sync_native_response");
        long number=((Number)value).longValue();if(number<0)throw new IOException("sync_native_response");return number;
    }
    private static int count(JSONObject object,String name)throws IOException {
        long value=number(object,name);if(value>SyncRound.PAGE_LIMIT)throw new IOException("sync_native_response");return (int)value;
    }
    static SyncRound.Result run(Context context,SyncKeyRegistration.Selection selected,SyncHttp.Cancellation cancellation)throws IOException {
        AccountLoginProtocol.Config deployment=NativeAccount.active(context);
        if(deployment!=null&&deployment.builtin())throw new IOException("sync_consent_requires_ready");
        return run(context,selected,cancellation,null,null,null);
    }
    static SyncRound.Result runAutomatic(Context context,AccountLoginProtocol.Config config,UUID generation,
            SyncHttp.Cancellation cancellation,Runnable sending)throws IOException {
        SyncConsentController.Assessment current=SyncConsentController.inspect(context,config,cancellation);
        if(current.status==SyncConsentController.Status.REVOKED)throw new SyncHttp.Failure("unauthorized");
        if(current.status!=SyncConsentController.Status.READY||!generation.equals(current.state.generation)){
            throw new IOException("sync_consent_requires_ready");
        }
        SyncConsentStore.State consent=current.state;
        if (config.builtin() && consent.selectedScopes == SyncConsentStore.LEGACY_SCOPE)
            throw new IOException("sync_consent_identity");
        SyncKeyRegistration.Selection selected=new SyncKeyRegistration.Selection(consent.account,consent.device,
                config.syncServer,consent.expectedKey);
        return run(context,selected,cancellation,config,consent,sending);
    }
    private static SyncRound.Result run(Context context,SyncKeyRegistration.Selection selected,SyncHttp.Cancellation cancellation,
            AccountLoginProtocol.Config config,SyncConsentStore.State consent,Runnable sending)throws IOException {
        if(Looper.myLooper()==Looper.getMainLooper())throw new IOException("sync_transfer_requires_worker");
        if(context==null||selected==null||selected.account==null||selected.account.equals(new UUID(0,0))||cancellation==null)throw new IOException("sync_transfer_invalid");
        final UUID expected=selected.account;
        cancellation.check();
        try(SyncConnection snapshot=SyncConnectionStore.load(context)){
            if(snapshot==null||!expected.equals(snapshot.account)||!snapshot.device.equals(selected.device)||!snapshot.server.equals(selected.server))throw new IOException("sync_connection_changed");
            final SyncKeyRegistration.Descriptor local=SyncKeyRegistration.preparedLocal(context,snapshot,cancellation);
            if(!local.same(selected.local))throw new IOException("sync_key_local_changed");
            final byte[] material=SyncSecrets.load(context,expected);
            try{
                if(material==null)throw new IOException("sync_material_missing");
                String descriptor=NativeCore.syncKeyDescriptor(expected.toString(),material);
                if(descriptor==null||descriptor.length()>1024||!local.same(SyncKeyRegistration.parseDescriptor(descriptor.getBytes(StandardCharsets.UTF_8))))throw new IOException("sync_key_local_changed");
                final String root=AccountWorkspace.activeRoot(context).getAbsolutePath(),account=expected.toString();
                final long began=SystemClock.elapsedRealtime();
                int[] scopes = consent != null && consent.selectedScopes != SyncConsentStore.LEGACY_SCOPE
                        ? new int[]{1,3,4,5} : new int[]{0};
                SyncRound.Result total = new SyncRound.Result();
                IOException localConflict = null;
                for (int kind : scopes) {
                    if (kind != 0 && (consent.selectedScopes & (1 << kind)) == 0) continue;
                    try {
                    total.merge(SyncRound.run(new SyncRound.Backend(){
                    public void check()throws IOException {
                        cancellation.check();if(SystemClock.elapsedRealtime()-began>=ROUND_BUDGET_MS)throw new IOException("sync_round_budget");
                        if(consent!=null)SyncConsentController.requireTransfer(context,consent,config,snapshot,local,cancellation);
                        if(!local.same(SyncKeyRegistration.preparedLocal(context,snapshot,cancellation)))throw new IOException("sync_key_local_changed");
                        if(consent!=null)SyncConsentController.requireTransfer(context,consent,config,snapshot,local,cancellation);
                    }
                    public void verifyIdentity()throws IOException {
                        check();SyncKeyRegistration.Result remote=SyncKeyRegistration.inspect(context,selected,cancellation);check();
                        if(!remote.matchesLocal||!local.same(remote.local))throw new SyncHttp.Failure("key_conflict");
                    }
                    public SyncRound.Page pull()throws IOException {
                        check();JSONObject cursor=reply(kind==0?NativeCore.syncPullCursor(root,account,material)
                                :NativeCore.scopedSyncCursor(root,account,material,kind),512);fields(cursor,"cursor");long after=number(cursor,"cursor");
                        check();byte[] response=null;
                        try{
                            try{response=kind==0?snapshot.pull(after,SyncRound.PAGE_LIMIT,cancellation)
                                    :snapshot.scopedPull(kind,after,SyncRound.PAGE_LIMIT,cancellation);}finally{check();}
                            // The JNI only returns head/cursor after the complete
                            // ciphertext page passed authentication and commit.
                            String nativePage=kind!=0?NativeCore.applyScopedSyncPage(root,account,material,kind,after,response)
                                    :consent==null?NativeCore.applySyncPage(root,account,material,after,response)
                                    :NativeCore.applyAutomaticSyncPage(root,account,material,after,response);
                            JSONObject applied=reply(nativePage,1024);
                            long reconciledRevision=0;
                            if(consent==null){
                                fields(applied,"cursor","head","applied","echoed","unchanged");
                            }else{
                                fields(applied,"cursor","head","applied","echoed","unchanged","acknowledged_revision");
                                reconciledRevision=number(applied,"acknowledged_revision");
                            }
                            SyncRound.Page page = new SyncRound.Page(number(applied,"cursor"),number(applied,"head"),count(applied,"applied"),count(applied,"echoed"),count(applied,"unchanged"),reconciledRevision,kind!=0);
                            // A later page may fail. The records committed on
                            // this page are already visible in the local store.
                            if (page.applied > 0) AccountWorkspace.dataApplied(root);
                            return page;
                        }finally{if(response!=null)Arrays.fill(response,(byte)0);}
                    }
                    public byte[] stage()throws IOException {
                        check();
                        String stagedReply=kind!=0?NativeCore.stageScopedSyncUpload(root,account,material,kind)
                                :consent==null?NativeCore.stageSyncUpload(root,account,material)
                                :NativeCore.stageAutomaticSyncUpload(root,account,material);
                        JSONObject staged=reply(stagedReply,110_000);
                        Object pending=staged.opt("pending");if(!(pending instanceof Boolean))throw new IOException("sync_native_response");
                        if(!(Boolean)pending){fields(staged,"pending");return null;}
                        fields(staged,"pending","wire");Object wire=staged.opt("wire");if(!(wire instanceof String))throw new IOException("sync_native_response");
                        byte[] frozen=((String)wire).getBytes(StandardCharsets.UTF_8);
                        if(frozen.length==0||frozen.length>100_000){Arrays.fill(frozen,(byte)0);throw new IOException("sync_native_response");}return frozen;
                    }
                    public long pushAndAcknowledge(byte[] frozen)throws IOException {
                        check();byte[] response=null;
                        try{
                            // stage() returned the actual persisted immutable
                            // bytes. No HTTP retry or JSON reserialization here.
                            if(sending!=null)sending.run();
                            try{response=snapshot.push(frozen,cancellation);}finally{check();}
                            String ackReply=consent==null?NativeCore.ackSyncUpload(root,account,snapshot.device.toString(),material,frozen,response)
                                    :NativeCore.ackAutomaticSyncUpload(root,account,snapshot.device.toString(),material,frozen,response);
                            JSONObject ack=reply(ackReply,512);
                            if(!Boolean.TRUE.equals(ack.opt("acknowledged")))throw new IOException("sync_native_response");
                            if(consent==null){fields(ack,"acknowledged");return 0;}
                            fields(ack,"acknowledged","server_revision");
                            long revision=number(ack,"server_revision");
                            if(revision==0)throw new IOException("sync_native_response");
                            return revision;
                        }finally{if(response!=null)Arrays.fill(response,(byte)0);}
                    }
                    }));
                    } catch (SyncRound.Failure failure) {
                        total.merge(failure.completed);
                        if (kind!=0 && "sync_local_conflict".equals(failure.getCause().getMessage())){
                            localConflict=(IOException)failure.getCause();
                            continue;
                        }
                        throw new SyncRound.Failure(total, (IOException)failure.getCause());
                    }
                }
                if(localConflict!=null)throw new SyncRound.Failure(total,localConflict);
                return total;
            }finally{if(material!=null)Arrays.fill(material,(byte)0);}
        }catch(IOException fixed){throw fixed;}
        catch(RuntimeException|LinkageError unavailable){throw new IOException("sync_transfer_unavailable");}
    }
    private SyncTransfer(){}
}
