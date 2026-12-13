// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.IOException;
import java.util.UUID;

/** Local metadata by default; opening this Activity never starts transfer. */
public final class SyncInventoryActivity extends Activity {
    private final Handler main=new Handler(Looper.getMainLooper());
    private LinearLayout rows;
    private TextView status;
    private Button refresh,next,review,abort;
    private PublishReview choices=new PublishReview();
    private final java.util.List<android.widget.CheckBox> checks=new java.util.ArrayList<>();
    private android.app.AlertDialog dialog;
    private SyncKeyRegistration.Selection selection;
    private SyncHttp.Cancellation cancellation;
    private UUID nextAfter;
    private boolean active,busy,refreshOnResume;
    private int generation,pageNumber;
    private void clearReview(){
        if(dialog!=null){dialog.dismiss();dialog=null;}
        choices.cancel();choices=new PublishReview();checks.clear();
        abort.setVisibility(android.view.View.GONE);
    }
    private void finishReview(String text){
        clearReview();rows.removeAllViews();selection=null;nextAfter=null;
        busy=false;cancellation=null;status.setText(text+" 请从头刷新本机状态。");availability();
    }
    private void publish(boolean confirm){
        if(!active||busy||selection==null||choices.size()==0)return;
        final String wire,proof;
        try{
            wire=confirm?null:choices.seal();
            proof=confirm?choices.consume(true,android.os.SystemClock.elapsedRealtime()):null;
        }catch(IOException stale){finishReview("选择已失效，未提交。");return;}
        final SyncKeyRegistration.Selection expected=selection;
        final int count=choices.size(),generationAtStart=++generation;
        final SyncHttp.Cancellation request=new SyncHttp.Cancellation();
        cancellation=request;busy=true;availability();
        abort.setVisibility(confirm?android.view.View.GONE:android.view.View.VISIBLE);abort.setEnabled(true);
        status.setText(confirm?"正在复核账号并加入手动队列…":"核对服务器与密钥，最多拉取两页。不会发送所选资料。");
        try{SyncWorker.EXECUTOR.execute(()->{
            UUID ticket=null;String failure=null;
            try{ticket=SyncFirstPublish.run(getApplicationContext(),expected,request,wire,proof,count);}
            catch(IOException|RuntimeException|LinkageError error){
                failure=confirm?"未能确认排队结果，请核对本地状态后再操作。":
                    "sync_review_more".equals(error.getMessage())?"远端还有下一页，请刷新后重新选择并继续核对。":
                    "核对已取消或失败，请检查连接、密钥和记录冲突。未提交所选记录。";
            }
            final UUID ready=ticket;final String problem=failure;
            main.post(()->{
                if(!active||generationAtStart!=generation)return;
                cancellation=null;abort.setVisibility(android.view.View.GONE);
                if(problem!=null){finishReview(problem);return;}
                if(confirm){finishReview("已加入手动队列 "+count+" 条，尚未上传。请回到传输页核对全部待发操作并手动同步。");return;}
                try{request.check();choices.ready(ready,android.os.SystemClock.elapsedRealtime());}
                catch(IOException cancelled){finishReview("本次核对已失效。");return;}
                StringBuilder summary=new StringBuilder("服务器：").append(expected.server)
                    .append("\n账号：").append(expected.account).append("\n设备：").append(expected.device)
                    .append("\n密钥 ID：").append(expected.local.keyId)
                    .append("\n\n旧资料无法验证原账号。请确认这些记录属于当前账号。加入后需手动同步，可能暂停其后的自动待发操作。取消不会回滚已拉取的页面。\n");
                for(android.widget.CheckBox box:checks)if(box.isChecked())summary.append("\n").append(box.getTag());
                dialog=new android.app.AlertDialog.Builder(this).setTitle("首次发布 "+count+" 条记录？")
                    .setMessage(summary.toString()).setPositiveButton("确认加入手动队列",(d,w)->{busy=false;publish(true);})
                    .setNegativeButton("取消",(d,w)->finishReview("已取消，未排队。"))
                    .setOnCancelListener(d->finishReview("已取消，未排队。")).create();
                dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
                dialog.show();
            });
        });}catch(java.util.concurrent.RejectedExecutionException full){request.cancel();finishReview("后台任务繁忙，未提交。");}
    }

    @Override public void onCreate(Bundle saved){
        super.onCreate(saved);getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        LinearLayout page=Ui.page(this);page.addView(Ui.text(this,"本地同步状态",28,Ui.INK));
        page.addView(Ui.text(this,"浏览时只读本机，不显示正文。勾选后点核对才会联网拉取，单独确认后加入手动待发队列。没有待发操作，不能证明资料已经备份到服务器。",14,Ui.MUTED));
        LinearLayout controls=Ui.card(page);status=Ui.text(this,"正在读取…",14,Ui.INK);status.setSaveEnabled(false);controls.addView(status);
        refresh=Ui.button(this,"从头刷新",Ui.BG,false);Ui.addButton(controls,refresh);refresh.setOnClickListener(v->load(null,1));
        next=Ui.button(this,"下一页",Ui.BLUE,true);Ui.addButton(controls,next);next.setOnClickListener(v->{if(nextAfter!=null)load(nextAfter,pageNumber+1);});
        review=Ui.button(this,"联网核对所选记录",Ui.BLUE,true);Ui.addButton(controls,review);
        review.setOnClickListener(v->publish(false));
        abort=Ui.button(this,"取消核对",Ui.BG,false);Ui.addButton(controls,abort);
        abort.setOnClickListener(v->{if(cancellation!=null)cancellation.cancel();abort.setEnabled(false);status.setText("正在取消，已接收的远端变更会保留。");});
        rows=new LinearLayout(this);rows.setOrientation(LinearLayout.VERTICAL);rows.setSaveEnabled(false);page.addView(rows);
        page.addView(Ui.text(this,"每页最多40条，包含删除标记，只保留当前页。各页来自独立读取；浏览期间若有编辑或新增，可从头刷新。\n\n“有服务端修订”只表示本机曾获知某个远端版本，不能保证当前内容已被确认或服务器仍保存它。“未找到同步记录”不代表远端不存在，更不是首次上传授权。旧资料来源未经账号验证，不能自动上传。请继续独立保存个人资料备份和密钥恢复文件。",12,Ui.MUTED));
        Ui.showPage(this,page);availability();
    }
    @Override public void onStart(){super.onStart();active=true;refreshOnResume=false;load(null,1);}
    @Override public void onResume(){super.onResume();if(refreshOnResume){active=true;refreshOnResume=false;load(null,1);}}
    @Override public void onPause(){invalidate();refreshOnResume=true;super.onPause();}
    @Override public void onStop(){invalidate();super.onStop();}
    private void invalidate(){active=false;clearReview();++generation;if(cancellation!=null)cancellation.cancel();cancellation=null;selection=null;nextAfter=null;pageNumber=0;busy=false;if(rows!=null)rows.removeAllViews();if(status!=null)status.setText("已离开本地预览；返回后重新读取。");availability();}
    private void availability(){if(refresh!=null){refresh.setEnabled(active&&!busy);next.setEnabled(active&&!busy&&nextAfter!=null);
            review.setEnabled(active&&!busy&&selection!=null&&choices.size()>0);
            review.setText("联网拉取并核对 · "+choices.size()+"/16");
            for(android.widget.CheckBox box:checks)box.setEnabled(active&&!busy);
        }}
    private void load(UUID after,int number){
        if(!active||busy)return;final SyncKeyRegistration.Selection expected=after==null?null:selection;
        if(after!=null&&expected==null)return;
        final int ticket=++generation;final SyncHttp.Cancellation request=new SyncHttp.Cancellation();cancellation=request;busy=true;
        // A failed or cancelled read must not leave a previous page looking current.
        clearReview();rows.removeAllViews();nextAfter=null;selection=null;status.setText("只读取本机状态；此次不联网…");availability();
        try{SyncWorker.EXECUTOR.execute(()->{
            SyncInventory.Result loaded=null;Exception failure=null;
            try{request.check();loaded=SyncInventory.load(getApplicationContext(),expected,after,request);request.check();}
            catch(Exception error){failure=error;}catch(LinkageError unavailable){failure=new IOException("sync_inventory_unavailable");}
            final SyncInventory.Result done=loaded;final Exception error=failure;
            main.post(()->{if(!active||ticket!=generation)return;cancellation=null;busy=false;
                if(error!=null||done==null){status.setText(message(error));}
                else{selection=done.selection;nextAfter=done.page.nextAfter;pageNumber=number;render(done.page);}
                availability();
            });
        });}catch(java.util.concurrent.RejectedExecutionException full){request.cancel();cancellation=null;busy=false;status.setText("同步后台任务仍在处理，请稍后重试。普通输入不受影响。");availability();}
    }
    private void render(SyncInventory.Page page){
        int pending=0,known=0,history=0,untracked=0;
        for(SyncInventory.Item item:page.items){
            if(item.state.equals("pending_local_operation"))pending++;else if(item.state.equals("server_version_known"))known++;else if(item.state.equals("local_operation_history"))history++;else untracked++;
            LinearLayout card=Ui.card(rows);TextView title=Ui.text(this,kind(item.kind)+(item.deleted?" · 已删除":"")+" · "+state(item.state),17,Ui.INK);title.setSaveEnabled(false);card.addView(title);
            String detail="记录："+item.id+"\n本地修订："+item.revision+"；本机已知服务修订："+(item.serverRevision==null?"无":item.serverRevision);
            if(item.pending)detail+="\n"+(item.currentPending?"当前完整版本有待发操作。":"存在待发操作，但不对应当前完整版本。");
            detail+="\n"+(item.currentHistory?"本机操作历史包含当前完整版本。":item.history?"本机操作历史未包含当前完整版本。":"未找到本机操作历史。");
            if(item.state.equals("untracked")&&!item.deleted){
                android.widget.CheckBox box=new android.widget.CheckBox(this);
                box.setTag(kind(item.kind)+" · "+item.id+" · 修订 "+item.revision);
                box.setSaveEnabled(false);box.setText("选入首次发布");box.setTextColor(Ui.INK);
                box.setOnClickListener(v->{
                    if(!choices.select(item.id,item.revision,true,box.isChecked())){
                        box.setChecked(false);
                        android.widget.Toast.makeText(this,"每次最多选择 16 条",android.widget.Toast.LENGTH_SHORT).show();
                    }
                    availability();
                });
                checks.add(box);card.addView(box);
            }
            TextView body=Ui.text(this,detail,12,Ui.MUTED);body.setSaveEnabled(false);card.addView(body);
        }
        status.setText("服务器："+selection.server+"\n账号："+selection.account+"\n第 "+pageNumber+" 页 · 本页 "+page.items.size()+" 条\n存在待发操作 "+pending+" · 有服务端修订 "+known+"\n仅本机操作历史 "+history+" · 未找到同步记录 "+untracked+(page.items.isEmpty()?"\n本页没有记录。":"")+"\n以上为本页互斥分类，非全库数量或云备份完成证明。"+(nextAfter==null?" 当前已到本次浏览末页。":""));
    }
    private static String kind(int value){return new String[]{"","词库","候选规则","快捷短语","永久收藏","剪贴板"}[value];}
    private static String state(String value){switch(value){case "pending_local_operation":return "存在待发操作";case "server_version_known":return "有服务端修订";case "local_operation_history":return "仅本机操作历史";default:return "未找到同步记录";}}
    private static String message(Exception failure){
        String code=failure==null?"":failure.getMessage();
        if("sync_connection_missing".equals(code))return "请先保存服务器与设备连接，并完成本机密钥准备，再查看本地状态。";
        if("sync_connection_changed".equals(code)||"sync_key_local_changed".equals(code))return "连接或密钥已变化，本次结果已丢弃。请从头刷新。";
        if("sync_key_requires_prepared".equals(code)||"sync_material_missing".equals(code))return "本机密钥或资料库尚未准备好，请到准备页面处理；本页不会创建、换绑或恢复材料。";
        if("sync_cancelled".equals(code))return "本次读取已取消。";
        return "未能完成本地读取，可能是资料库忙、查询达到预算或本机绑定不可用。没有上传或改动资料；可稍后从头刷新。";
    }
}
