// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.os.Looper;
import android.os.SystemClock;
import java.io.File;
import java.io.IOException;
import java.util.Arrays;
import java.util.UUID;
import org.json.JSONObject;

/** Explicit pull and review, then a separate user action to enqueue. No POST. */
final class SyncFirstPublish {
    private static void check(Context context,SyncConnection connection,SyncKeyRegistration.Selection expected,
            SyncHttp.Cancellation cancel,long start)throws IOException{
        cancel.check();
        if(SystemClock.elapsedRealtime()-start>=90000||
                !expected.local.same(SyncKeyRegistration.preparedLocal(context,connection,cancel)))
            throw new IOException("sync_review_changed");
        cancel.check();
    }
    static UUID run(Context context,SyncKeyRegistration.Selection expected,SyncHttp.Cancellation cancel,
            String choices,String ticket,int count)throws IOException{
        if(Looper.myLooper()==Looper.getMainLooper()||(choices==null)==(ticket==null)||count<1||count>16)
            throw new IOException("sync_selection");
        long start=SystemClock.elapsedRealtime();
        cancel.check();
        try(SyncConnection connection=SyncConnectionStore.load(context)){
            if(connection==null||!expected.account.equals(connection.account)||!expected.device.equals(connection.device)
                    ||!expected.server.equals(connection.server))throw new IOException("sync_connection_changed");
            check(context,connection,expected,cancel,start);
            SyncKeyRegistration.Result remote=SyncKeyRegistration.inspect(context,expected,cancel);
            check(context,connection,expected,cancel,start);
            if(!remote.matchesLocal||!expected.local.same(remote.local))throw new IOException("sync_review_changed");
            String root=new File(context.getFilesDir(),"zapime").getAbsolutePath(),account=expected.account.toString();
            byte[] material=SyncSecrets.load(context,expected.account);
            try{
                if(material==null)throw new IOException("sync_material_missing");
                check(context,connection,expected,cancel,start);
                if(ticket!=null){
                    JSONObject result=SyncTransfer.reply(NativeCore.confirmPublish(root,account,material,ticket,true),512);
                    SyncTransfer.fields(result,"queued");
                    if(SyncTransfer.number(result,"queued")!=count)throw new IOException("sync_review_changed");
                    return null;
                }
                for(int i=0;i<SyncRound.MAX_PULL_PAGES;i++){
                    JSONObject cursor=SyncTransfer.reply(NativeCore.syncPullCursor(root,account,material),512);
                    SyncTransfer.fields(cursor,"cursor");
                    long after=SyncTransfer.number(cursor,"cursor");
                    check(context,connection,expected,cancel,start);
                    byte[] response=connection.pull(after,SyncRound.PAGE_LIMIT,cancel);
                    try{
                        check(context,connection,expected,cancel,start);
                        JSONObject page=SyncTransfer.reply(NativeCore.reviewPublishPage(root,account,material,after,response,choices),1024);
                        SyncTransfer.fields(page,"cursor","ticket");
                        long next=SyncTransfer.number(page,"cursor");
                        check(context,connection,expected,cancel,start);
                        if(next<after)throw new IOException("sync_review_changed");
                        if(page.opt("ticket")==JSONObject.NULL){
                            if(next==after)throw new IOException("sync_review_changed");
                            continue;
                        }
                        Object proof=page.opt("ticket");
                        if(!(proof instanceof String))throw new IOException("sync_review_changed");
                        return SyncConnection.id((String)proof);
                    }finally{Arrays.fill(response,(byte)0);}
                }
                throw new IOException("sync_review_more");
            }finally{if(material!=null)Arrays.fill(material,(byte)0);}
        }
    }
    private SyncFirstPublish(){}
}
