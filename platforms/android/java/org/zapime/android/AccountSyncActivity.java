// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;
import java.io.IOException;
import java.text.DateFormat;
import java.util.Date;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.RejectedExecutionException;
import org.json.JSONObject;

public final class AccountSyncActivity extends Activity {
    private static final String DATA_SCOPE = "同步范围包括已有和以后新增或修改的个人词库、快捷短语、候选规则、永久收藏和手动保存的剪贴板。启用网页管理的服务器会托管新账户的同步密钥。服务端可用该密钥解密账户的同步资料，授权管理员可在后台查看已同步的词库和剪贴板。旧账户可另行选择迁移。";
    private static final String BUILTIN_DATA_SCOPE = "选择允许同步的资料。勾选后由服务器托管同步密钥，授权管理员可查看同步资料，操作留痕。自动学习和临时剪贴板保存在本机。";
    private static final int[] KINDS = {1,3,4,5};
    private static final class PendingLogin {
        final AccountLoginProtocol.Attempt attempt;
        final boolean requestSync;
        final int scopes;
        final UUID generation;
        final UUID expectedAccount;
        final SyncConsentStore.State revokeState;
        final UUID revokeTarget;

        PendingLogin(AccountLoginProtocol.Config config, boolean requestSync, int scopes, UUID generation, UUID expectedAccount) {
            this.attempt = new AccountLoginProtocol.Attempt(config, SystemClock.elapsedRealtime());
            this.requestSync = requestSync;
            this.scopes = scopes;
            this.generation = generation;
            this.expectedAccount = expectedAccount;
            this.revokeState=null;
            this.revokeTarget=null;
        }
        PendingLogin(AccountLoginProtocol.Config config,SyncConsentStore.State state,UUID target) {
            this.attempt=new AccountLoginProtocol.Attempt(config,SystemClock.elapsedRealtime(),true);
            this.requestSync=false;this.scopes=state.selectedScopes;this.generation=state.generation;
            this.expectedAccount=state.account;this.revokeState=state;this.revokeTarget=target;
        }
    }

    private AccountLoginProtocol.Config config;
    private PendingLogin pending;
    private SyncHttp.Cancellation exchange;
    private Button enable, login, cancel;
    private Button restoreKey, later, checkKey, loginAgain, signOut, consoleAccess;
    private Button reviewConflicts, reviewCopies, syncNow,deviceManagement,userCenter;
    private Button switchServer;
    private Switch syncEnabled;
    private LinearLayout loginCard,loginActions;
    private TextView status;
    private SyncConsentController.Assessment presented;
    private boolean readingStatus;
    private final CheckBox[] scopeChoices = new CheckBox[KINDS.length];
    private int draftScopes;
    private boolean dynamic;

    private interface AssessmentAction {
        SyncConsentController.Assessment run(SyncHttp.Cancellation cancel) throws IOException;
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        dynamic = AccountWorkspace.activeOrigin(this) != null;
        config = NativeAccount.active(this);
        if (config == null) {
            startActivity(new Intent(this, NativeAccountActivity.class));
            finish();
            return;
        }
        ForegroundSync.install(getApplication(), config);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        LinearLayout page = Ui.page(this);
        page.addView(Ui.text(this, "账号与同步", 28, Ui.INK));
        loginCard = Ui.card(page);
        loginCard.addView(Ui.text(this, "服务器 " + config.syncServer, 14, Ui.MUTED));
        loginCard.addView(Ui.text(this, config.builtin() ? "登录闪电账号" : "登录后自动准备加密同步", 20, Ui.INK));
        loginCard.addView(Ui.text(this, config.builtin() ? BUILTIN_DATA_SCOPE : DATA_SCOPE, 14, Ui.MUTED));
        if (config.builtin()) {
            if (state != null) draftScopes = state.getInt("selected_scopes") & SyncConsentStore.SELECTED_SCOPES;
            LinearLayout scopes = Ui.card(page);
            scopes.addView(Ui.text(this, "同步范围", 20, Ui.INK));
            String[] labels = {dynamic?"个人词库":"手动个人词","常用短语","收藏","云剪贴板"};
            for (int i=0;i<KINDS.length;i++) {
                final int bit = 1 << KINDS[i];
                CheckBox choice = new CheckBox(this);
                scopeChoices[i] = choice;
                choice.setText(labels[i]);
                choice.setChecked((draftScopes & bit)!=0);
                choice.setOnClickListener(view -> chooseCategory(bit));
                scopes.addView(choice);
            }
            if(!dynamic)scopeChoices[3].setVisibility(View.GONE);
        }
        loginActions=config.builtin()?Ui.card(page):loginCard;
        enable = Ui.button(this, dynamic ? "登录账号" : "登录并开启同步", Ui.BLUE, true);
        enable.setOnClickListener(view -> startLogin(true));
        Ui.addButton(loginActions, enable);
        login = Ui.button(this, "仅登录", Ui.BG, false);
        login.setOnClickListener(view -> startLogin(false));
        if(dynamic)login.setVisibility(View.GONE);
        Ui.addButton(loginActions, login);
        LinearLayout progress = Ui.card(page);
        status = Ui.text(this, "", 15, Ui.INK);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        progress.addView(status);
        syncEnabled = new Switch(this);
        syncEnabled.setText("加密同步");
        syncEnabled.setOnClickListener(view -> chooseSync());
        progress.addView(syncEnabled);
        syncNow=Ui.button(this,"立即同步",Ui.BLUE,true);
        syncNow.setOnClickListener(view -> ForegroundSync.ready());
        Ui.addButton(progress,syncNow);
        reviewConflicts=Ui.button(this,"查看冲突",Ui.BG,false);
        reviewConflicts.setOnClickListener(view -> openConflict(false));
        Ui.addButton(progress,reviewConflicts);
        reviewCopies=Ui.button(this,"查看本机冲突副本",Ui.BG,false);
        reviewCopies.setOnClickListener(view -> openConflict(true));
        Ui.addButton(progress,reviewCopies);
        deviceManagement=Ui.button(this,"设备管理",Ui.BG,false);
        deviceManagement.setOnClickListener(view->openDevices());
        Ui.addButton(progress,deviceManagement);
        userCenter=Ui.button(this,"用户中心",Ui.BG,false);
        userCenter.setOnClickListener(view->{
            try{
                Intent browser=new Intent(Intent.ACTION_VIEW,Uri.parse(config.syncServer+"/console/"));
                browser.addCategory(Intent.CATEGORY_BROWSABLE);startActivity(browser);
            }catch(ActivityNotFoundException unavailable){update("没有可用的浏览器。",false);}
        });
        Ui.addButton(progress,userCenter);
        switchServer = Ui.button(this, "切换服务器", Ui.BG, false);
        switchServer.setContentDescription("s7-switch");
        switchServer.setVisibility(dynamic ? View.VISIBLE : View.GONE);
        switchServer.setOnClickListener(view -> startActivity(new Intent(this, NativeAccountActivity.class)));
        Ui.addButton(progress, switchServer);
        restoreKey = Ui.button(this, "恢复同步密钥", Ui.BLUE, true);
        restoreKey.setOnClickListener(view -> {
            if (presented == null || presented.status != SyncConsentController.Status.WAITING_FOR_KEY) return;
            startActivity(new Intent(this, SyncPreparationActivity.class)
                    .putExtra(SyncPreparationActivity.CONSENT_GENERATION, presented.state.generation.toString()));
        });
        Ui.addButton(progress, restoreKey);
        later = Ui.button(this, "稍后处理", Ui.BG, false);
        later.setOnClickListener(view -> finish());
        Ui.addButton(progress, later);
        checkKey = Ui.button(this, "重试同步准备", Ui.BG, false);
        checkKey.setOnClickListener(view -> {
            if (presented == null || (presented.status != SyncConsentController.Status.KEY_UNREGISTERED
                    && presented.status != SyncConsentController.Status.PREPARATION_FAILED)) return;
            SyncConsentStore.State shown = presented.state;
            int selected = config.builtin() ? draftScopes : SyncConsentStore.LEGACY_SCOPE;
            if (selected != 0) work("正在准备同步", request -> SyncConsentController.enable(getApplicationContext(),
                    config, shown, request, () -> {}, selected));
        });
        Ui.addButton(progress, checkKey);
        consoleAccess = Ui.button(this, "启用网页资料管理", Ui.BG, false);
        consoleAccess.setOnClickListener(view -> confirmConsoleAccess());
        Ui.addButton(progress, consoleAccess);
        loginAgain = Ui.button(this, dynamic ? "重新登录并开启同步" : "登录并开启同步", Ui.BG, false);
        loginAgain.setOnClickListener(view -> startLogin(true));
        Ui.addButton(progress, loginAgain);
        signOut = Ui.button(this, "退出登录", Ui.BG, false);
        signOut.setOnClickListener(view -> {
            if(dynamic)new AlertDialog.Builder(this).setTitle("退出登录？")
                    .setMessage("停止服务器同步。本机资料和待发记录仍保留在当前账号下。")
                    .setNegativeButton("取消",null).setPositiveButton("退出登录",(d,b)->signOut()).show();
            else signOut();
        });
        Ui.addButton(progress, signOut);
        cancel = Ui.button(this, "取消登录", Ui.BG, false);
        cancel.setOnClickListener(view -> {
            cancelWork();
            presented = null;
            readStatus();
        });
        Ui.addButton(progress, cancel);
        Ui.showPage(this, page);

        Object retained = getLastNonConfigurationInstance();
        if (retained instanceof PendingLogin) {
            pending = (PendingLogin) retained;
            if (config.builtin()) draftScopes = pending.scopes;
        }
        update(pending == null ? "同步已关闭" : "请在浏览器中完成登录", pending != null);
        acceptIntent(getIntent());
    }

    @Override protected void onResume() {
        super.onResume();
        if (dynamic && config != null && !config.syncServer.toString().equals(AccountWorkspace.activeOrigin(this))) {
            recreate();
            return;
        }
        if (config != null && pending == null && exchange == null) {
            SyncConsentStore.State running = ForegroundSync.activeConsent();
            if (presented == null && running != null) {
                render(new SyncConsentController.Assessment(running, SyncConsentController.Status.CHECKING), null);
            }
            readStatus();
        }
    }

    private void readStatus() {
        readingStatus = true;
        work("正在核对本机同步状态", request -> SyncConsentController.inspect(getApplicationContext(), config, request));
    }

    private void chooseSync() {
        if (presented == null || (exchange != null && !readingStatus)) return;
        SyncConsentStore.State shown = presented.state;
        syncEnabled.setChecked(shown.expectedKey != null);
        if (shown.expectedKey != null) {
            if (readingStatus) cancelWork();
            pauseGeneration(shown.generation);
            work("正在保存关闭状态", request -> {
                request.check();
                SyncConsentStore.disable(getApplicationContext(), shown.generation);
                return SyncConsentController.inspect(getApplicationContext(), config, request);
            });
            return;
        }
        new AlertDialog.Builder(this).setTitle("开启加密同步")
                .setMessage("服务器 " + config.syncServer + "\n账号 " + shown.account + "\n设备 " + shown.device
                        + "\n\n" + DATA_SCOPE)
                .setNegativeButton("取消", null)
                .setPositiveButton("开启加密同步", (dialog, button) -> work("正在核对设备和密钥",
                        request -> SyncConsentController.enable(getApplicationContext(), config, shown, request)))
                .show();
    }

    private void chooseCategory(int bit) {
        if (pending != null || exchange != null) return;
        int chosen = draftScopes ^ bit;
        if (presented == null || presented.state.account == null) {
            draftScopes = chosen;
            update(status.getText().toString(),false);
            return;
        }
        SyncConsentStore.State shown = presented.state;
        if(shown.device==null||shown.revoked||presented.status==SyncConsentController.Status.REVOKED){
            draftScopes=chosen;
            update(status.getText().toString(),false);
            return;
        }
        if (dynamic && (chosen & bit)!=0) {
            new AlertDialog.Builder(this).setTitle("开启此类资料同步？")
                    .setMessage(BUILTIN_DATA_SCOPE)
                    .setNegativeButton("取消", (d,b) -> updateScopeButtons(false))
                    .setPositiveButton("开启同步", (d,b) -> saveCategory(shown, chosen)).show();
            updateScopeButtons(false);
            return;
        }
        saveCategory(shown, chosen);
    }

    private void saveCategory(SyncConsentStore.State shown, int chosen) {
        if (shown.expectedKey != null) {
            pauseGeneration(shown.generation);
            draftScopes = chosen;
            work("正在保存同步范围", request -> {
                SyncConsentStore.changeScopes(getApplicationContext(), shown.generation, chosen, request);
                return SyncConsentController.inspect(getApplicationContext(),config,request);
            });
        } else if (chosen != 0) {
            draftScopes = chosen;
            if (shown.device == null || presented.status == SyncConsentController.Status.REVOKED) startLogin(true);
            else work("正在核对设备和密钥", request -> SyncConsentController.enable(getApplicationContext(),config,
                    shown,request,() -> {},chosen));
        }
        updateScopeButtons(exchange!=null || pending!=null);
    }

    private void openConflict(boolean copy) {
        if (!config.builtin() || presented==null || presented.state.expectedKey==null
                || exchange!=null || pending!=null) return;
        SyncConsentStore.State shown=presented.state;
        SyncHttp.Cancellation request=new SyncHttp.Cancellation();
        exchange=request;
        update("正在核对本机待处理资料",true);
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try {
                    JSONObject item=copy?SyncConflictController.copy(getApplicationContext(),config,shown,request)
                            :SyncConflictController.next(getApplicationContext(),config,shown,request);
                    runOnUiThread(() -> {
                        if(exchange!=request||isDestroyed())return;
                        exchange=null;
                        render(presented,item==null?"没有可处理的本机记录":null);
                        if(item!=null) {
                            if(copy)showCopy(shown,item);
                            else showConflict(shown,item);
                        }
                    });
                } catch(IOException|RuntimeException failure) {
                    runOnUiThread(() -> {
                        if(exchange!=request||isDestroyed())return;
                        exchange=null;
                        render(presented,"无法核对当前版本。请重新同步。");
                    });
                }
            });
        } catch(RejectedExecutionException busy) {
            exchange=null;
            render(presented,"同步正忙，请稍后重试。");
        }
    }

    private static String conflictText(JSONObject record) {
        if(record==null)return "内容不可用";
        if(record.optBoolean("deleted"))return "已删除";
        JSONObject content=record.optJSONObject("content");
        if(content==null)return "内容不可用";
        String prefix=content.optString("code",content.optString("title"));
        return (prefix.isEmpty()?"":prefix+"\n")+content.optString("text");
    }

    private void showConflict(SyncConsentStore.State shown,JSONObject item) {
        JSONObject local=item.optJSONObject("local"),remote=item.optJSONObject("remote");
        if(local==null||remote==null)return;
        boolean both=!local.optBoolean("deleted")&&!remote.optBoolean("deleted");
        LinearLayout body=Ui.column(this);
        body.setPadding(Ui.dp(this,20),Ui.dp(this,12),Ui.dp(this,20),Ui.dp(this,12));
        body.addView(Ui.text(this,"本机 · 修订 "+local.optLong("revision")+"\n"+conflictText(local),16,Ui.INK));
        body.addView(Ui.text(this,"云端 · 修订 "+item.optLong("remote_revision")+"\n"+conflictText(remote),16,Ui.INK));
        RadioGroup options=new RadioGroup(this);
        String[] labels=both?new String[]{"保留两个版本","仅保留本机","仅保留云端"}:new String[]{"仅保留本机","仅保留云端"};
        String[] values=both?new String[]{"both","local","remote"}:new String[]{"local","remote"};
        for(int i=0;i<labels.length;i++){
            RadioButton button=new RadioButton(this);button.setId(i+1);button.setText(labels[i]);options.addView(button);
        }
        if(both)options.check(1);
        body.addView(options);
        ScrollView scroll=new ScrollView(this);scroll.addView(body);
        AlertDialog dialog=new AlertDialog.Builder(this).setTitle("保留哪个版本？").setView(scroll)
                .setNegativeButton("稍后处理",null).setPositiveButton("确认选择",null).create();
        dialog.setOnShowListener(ignored->dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view->{
            int selected=options.getCheckedRadioButtonId()-1;if(selected<0||selected>=values.length)return;
            String choice=values[selected];dialog.dismiss();
            Runnable confirm=()->work("正在保存冲突选择",request->{
                SyncConflictController.choose(getApplicationContext(),config,shown,request,item,choice);
                return SyncConsentController.inspect(getApplicationContext(),config,request);
            },"选择已保存。下次核对云端版本后处理。");
            if("both".equals(choice))confirm.run();
            else new AlertDialog.Builder(this).setTitle("确认覆盖或删除？")
                    .setMessage("仅当本机及云端版本仍与当前比较结果一致时执行。")
                    .setNegativeButton("取消",null).setPositiveButton("确认",(d,b)->confirm.run()).show();
        }));
        dialog.show();
    }

    private void showCopy(SyncConsentStore.State shown,JSONObject item) {
        JSONObject record=item.optJSONObject("record");if(record==null)return;
        JSONObject content=record.optJSONObject("content");if(content==null)return;
        boolean snippet="snippet".equals(content.optString("type"));
        LinearLayout body=Ui.column(this);
        body.setPadding(Ui.dp(this,20),Ui.dp(this,12),Ui.dp(this,20),Ui.dp(this,12));
        body.addView(Ui.text(this,conflictText(record),16,Ui.INK));
        AlertDialog.Builder builder=new AlertDialog.Builder(this).setTitle("保留的本机副本").setView(body)
                .setNegativeButton("稍后处理",null);
        if(snippet){
            EditText code=new EditText(this);code.setSingleLine(true);code.setHint("分配新的快捷码");Ui.field(code);body.addView(code);
            builder.setPositiveButton("保存快捷码",(d,b)->{
                String chosen=code.getText().toString();
                work("正在保存常用短语",request->{
                    SyncConflictController.assign(getApplicationContext(),config,shown,request,item.optString("id"),chosen);
                    return SyncConsentController.inspect(getApplicationContext(),config,request);
                },"已保存短语，按当前同步范围处理。");
            });
        }
        builder.show();
    }

    private void openDevices() {
        if(presented==null||presented.state.device==null||exchange!=null||pending!=null)return;
        SyncConsentStore.State shown=presented.state;
        SyncHttp.Cancellation request=new SyncHttp.Cancellation();exchange=request;
        update("正在核对设备授权",true);
        try{
            SyncWorker.EXECUTOR.execute(()->{
                try{
                    List<AccountDeviceController.Device> devices=AccountDeviceController.list(getApplicationContext(),config,shown,request);
                    runOnUiThread(()->{
                        if(exchange!=request||isDestroyed())return;
                        exchange=null;render(presented,null);showDevices(shown,devices);
                    });
                }catch(IOException|RuntimeException failed){
                    runOnUiThread(()->{
                        if(exchange!=request||isDestroyed())return;
                        exchange=null;render(presented,"暂时无法核对设备列表。");
                    });
                }
            });
        }catch(RejectedExecutionException busy){exchange=null;render(presented,"同步页面正忙，请稍后重试。");}
    }

    private void showDevices(SyncConsentStore.State shown,List<AccountDeviceController.Device> devices) {
        LinearLayout body=Ui.column(this);
        body.setPadding(Ui.dp(this,20),Ui.dp(this,12),Ui.dp(this,20),Ui.dp(this,12));
        ScrollView scroll=new ScrollView(this);scroll.addView(body);
        AlertDialog dialog=new AlertDialog.Builder(this).setTitle("设备管理").setView(scroll)
                .setNegativeButton("关闭",null).create();
        for(AccountDeviceController.Device device:devices){
            String status=device.self?"本机":device.revoked?"已撤销":device.role.equals("owner")?"管理设备":"已授权";
            body.addView(Ui.text(this,device.name+" · "+status+"\n"+device.id,14,Ui.INK));
            if(device.removable()){
                Button revoke=Ui.button(this,"撤销此设备",Ui.BG,false);
                revoke.setOnClickListener(view->{
                    dialog.dismiss();
                    new AlertDialog.Builder(this).setTitle("确认撤销设备？")
                            .setMessage(device.name+"\n"+device.id+"\n目标设备下次联网停止同步，本机资料仍保留。请重新验证本人。")
                            .setNegativeButton("取消",null).setPositiveButton("重新验证并撤销",(d,b)->startRevoke(shown,device.id)).show();
                });
                Ui.addButton(body,revoke);
            }
        }
        dialog.show();
    }

    private void startRevoke(SyncConsentStore.State shown,UUID target){
        if(presented==null||!shown.generation.equals(presented.state.generation)||exchange!=null||pending!=null)return;
        if(dynamic){
            authenticateRevocation(shown,target);
            return;
        }
        pending=new PendingLogin(config,shown,target);
        openPendingBrowser();
    }

    private void authenticateRevocation(SyncConsentStore.State shown, UUID target) {
        LinearLayout form = Ui.column(this);
        form.setPadding(Ui.dp(this,20),Ui.dp(this,12),Ui.dp(this,20),Ui.dp(this,12));
        form.addView(Ui.text(this,config.syncServer.toString(),15,Ui.INK));
        EditText username = new EditText(this);
        username.setSingleLine(true);
        username.setHint("用户名");
        username.setSaveEnabled(false);
        Ui.field(username);
        form.addView(username);
        EditText password = new EditText(this);
        password.setSingleLine(true);
        password.setHint("密码");
        password.setInputType(android.text.InputType.TYPE_CLASS_TEXT|android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD);
        password.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
        password.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        password.setSaveEnabled(false);
        Ui.field(password);
        form.addView(password);
        new AlertDialog.Builder(this).setTitle("验证并撤销设备").setView(form)
                .setNegativeButton("取消",(d,b)->password.getText().clear())
                .setPositiveButton("验证并撤销",(d,b)->{
                    String loginName=username.getText().toString().trim();
                    android.text.Editable value=password.getText();
                    char[] secret=new char[value.length()];
                    value.getChars(0,value.length(),secret,0);
                    value.clear();
                    if (exchange!=null||pending!=null||presented==null||
                            !shown.generation.equals(presented.state.generation)) {
                        java.util.Arrays.fill(secret,'\0');
                        return;
                    }
                    SyncHttp.Cancellation request=new SyncHttp.Cancellation();
                    exchange=request;
                    update("正在核对本人并撤销设备",true);
                    try {
                        SyncWorker.EXECUTOR.execute(()->{
                            try {
                                NativeAccount.Capability capability=NativeAccount.detect(config.syncServer.toString(), request);
                                NativeAccount.Proof verified=NativeAccount.login(capability,loginName,secret,request);
                                if(!shown.account.equals(verified.scope.account))throw new SyncHttp.Failure("identity");
                                List<AccountDeviceController.Device> devices=AccountDeviceController.revokeWithProof(
                                        getApplicationContext(),config,shown,verified.token,target,request);
                                SyncConsentController.Assessment updated=SyncConsentController.inspect(
                                        getApplicationContext(),config,request);
                                runOnUiThread(()->{
                                    if(exchange!=request||isDestroyed())return;
                                    exchange=null;
                                    render(updated,"已核对撤销结果");
                                    showDevices(updated.state,devices);
                                });
                            } catch(IOException|RuntimeException failure) {
                                runOnUiThread(()->{
                                    if(exchange!=request||isDestroyed())return;
                                    exchange=null;
                                    readStatus();
                                    new AlertDialog.Builder(this).setMessage(NativeAccountActivity.message(failure)
                                            +" 请先重新读取设备列表核对结果。").setPositiveButton("确定",null).show();
                                });
                            } finally {java.util.Arrays.fill(secret,'\0');}
                        });
                    } catch(RejectedExecutionException busy) {
                        java.util.Arrays.fill(secret,'\0');
                        exchange=null;
                        readStatus();
                    }
                }).show();
    }

    private void acceptRevoke(AccountLoginProtocol.Exchange accepted,SyncConsentStore.State shown,UUID target){
        SyncHttp.Cancellation request=new SyncHttp.Cancellation();exchange=request;
        update("正在核对本人并撤销设备",true);
        try{
            SyncWorker.EXECUTOR.execute(()->{
                try{
                    List<AccountDeviceController.Device> devices=AccountDeviceController.revoke(
                            getApplicationContext(),config,shown,accepted,target,request);
                    SyncConsentController.Assessment refreshed=SyncConsentController.inspect(getApplicationContext(),config,request);
                    runOnUiThread(()->{
                        if(exchange!=request||isDestroyed())return;exchange=null;
                        render(refreshed,"已核对撤销结果");showDevices(refreshed.state,devices);
                    });
                }catch(IOException|RuntimeException failed){
                    runOnUiThread(()->{
                        if(exchange!=request||isDestroyed())return;exchange=null;readStatus();
                        new AlertDialog.Builder(this).setMessage("撤销结果尚未确认，请先重新读取设备列表。")
                                .setPositiveButton("确定",null).show();
                    });
                }
            });
        }catch(RejectedExecutionException busy){exchange=null;readStatus();}
    }

    private void work(String progress, AssessmentAction action) {
        work(progress, action, null);
    }

    private void confirmConsoleAccess() {
        if (presented == null || !presented.consoleAvailable || presented.status != SyncConsentController.Status.READY) return;
        SyncConsentStore.State shown = presented.state;
        new AlertDialog.Builder(this).setTitle("启用网页资料管理？")
                .setMessage("服务器 " + config.syncServer + "\n账号 " + shown.account
                        + "\n\n确认后，服务器会加密保管此账户原有的同步密钥，并能解密该密钥保护的同步资料。你可在网页管理词库和云剪贴板，授权管理员也可查看这两类已同步资料。")
                .setNegativeButton("取消", null)
                .setPositiveButton("同意并启用", (dialog, button) -> work("正在核对账户并启用网页管理",
                        request -> SyncConsentController.migrateToConsole(getApplicationContext(), config, shown, request),
                        "网页资料管理已启用"))
                .show();
    }

    private void work(String progress, AssessmentAction action, String notice) {
        if (pending != null || exchange != null) return;
        SyncHttp.Cancellation request = new SyncHttp.Cancellation();
        exchange = request;
        update(progress, true);
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try {
                    SyncConsentController.Assessment result = action.run(request);
                    runOnUiThread(() -> {
                        if (exchange != request || isDestroyed()) return;
                        exchange = null;
                        readingStatus = false;
                        render(result, notice);
                        if (notice!=null && config.builtin() && result.status==SyncConsentController.Status.READY)
                            ForegroundSync.ready();
                    });
                } catch (IOException | RuntimeException failure) {
                    runOnUiThread(() -> {
                        if (exchange != request || isDestroyed()) return;
                        exchange = null;
                        boolean unavailable = readingStatus && failure instanceof SyncHttp.Failure
                                && ("network".equals(((SyncHttp.Failure) failure).code)
                                    || "timeout".equals(((SyncHttp.Failure) failure).code));
                        readingStatus = false;
                        update(unavailable ? "无法连接同步服务器。待发操作保留。"
                                : "暂时无法核对或保存同步状态，请返回后重试。", false);
                    });
                }
            });
        } catch (RejectedExecutionException busy) {
            exchange = null;
            readingStatus = false;
            update("同步页面正忙，状态尚未保存。请稍后重试。", false);
        }
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if(dynamic && !Intent.ACTION_VIEW.equals(intent.getAction())) {
            cancelWork();
            recreate();
            return;
        }
        acceptIntent(intent);
    }

    @Override public Object onRetainNonConfigurationInstance() {
        return pending;
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putInt("selected_scopes",draftScopes);
    }

    @Override protected void onDestroy() {
        if (isChangingConfigurations()) {
            if (exchange != null) exchange.cancel();
        } else {
            cancelWork();
        }
        super.onDestroy();
    }

    private void startLogin(boolean requestSync) {
        if (pending != null || exchange != null) return;
        if (dynamic) {
            Intent login = new Intent(this, NativeAccountActivity.class);
            login.putExtra(NativeAccountActivity.CURRENT_SERVER,true);
            if (requestSync && presented != null && presented.state.account != null) {
                if(draftScopes==0)return;
                login.putExtra(NativeAccountActivity.REAUTH_SCOPES,draftScopes);
                login.putExtra(NativeAccountActivity.REAUTH_ACCOUNT,presented.state.account.toString());
            }
            startActivity(login);
            return;
        }
        final int selection = !requestSync ? 0 : config.builtin() ? draftScopes : SyncConsentStore.LEGACY_SCOPE;
        if (requestSync && selection == 0) return;
        UUID expectedAccount = requestSync && presented != null ? presented.state.account : null;
        if (presented != null && presented.state.account != null) pauseGeneration(presented.state.generation);
        SyncHttp.Cancellation request = new SyncHttp.Cancellation();
        exchange = request;
        update("正在准备登录", true);
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try {
                    SyncConsentStore.State login = SyncConsentStore.beginLogin(getApplicationContext(), request);
                    runOnUiThread(() -> {
                        if (isDestroyed() || exchange != request) return;
                        exchange = null;
                        presented = null;
                        loginCard.setVisibility(View.VISIBLE);
                        loginActions.setVisibility(View.VISIBLE);
                        launchBrowser(requestSync, selection, login.generation, expectedAccount);
                    });
                } catch (IOException | RuntimeException failure) {
                    runOnUiThread(() -> {
                        if (isDestroyed() || exchange != request) return;
                        exchange = null;
                        update("无法保存本机登录状态，请重试。", false);
                    });
                }
            });
        } catch (RejectedExecutionException busy) {
            exchange = null;
            update("同步页面正忙，请稍后重试。", false);
        }
    }

    private void signOut() {
        if (presented == null || presented.state.account == null || pending != null
                || (exchange != null && !readingStatus)) return;
        UUID generation = presented.state.generation;
        if (readingStatus) cancelWork();
        pauseGeneration(generation);
        work("同步已暂停，正在退出登录", request -> {
            SyncConsentStore.State signedOut = SyncConsentStore.signOut(getApplicationContext(), generation, request);
            return new SyncConsentController.Assessment(signedOut, SyncConsentController.Status.SIGNED_OUT);
        });
    }

    private static void pauseGeneration(UUID generation) {
        SyncConsentController.stop(generation);
        ForegroundSync.consentStopped();
    }

    private void launchBrowser(boolean requestSync, int selection, UUID generation, UUID expectedAccount) {
        pending = new PendingLogin(config, requestSync, selection, generation, expectedAccount);
        openPendingBrowser();
    }

    private void openPendingBrowser() {
        try {
            Intent browser = new Intent(Intent.ACTION_VIEW, Uri.parse(pending.attempt.authorization().toString()));
            browser.addCategory(Intent.CATEGORY_BROWSABLE);
            update("请在浏览器中完成登录", true);
            startActivity(browser);
        } catch (ActivityNotFoundException unavailable) {
            cancelWork();
            update("没有可用的浏览器。同步已关闭。", false);
        }
    }

    private void acceptIntent(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction())) return;
        setIntent(new Intent(this, AccountSyncActivity.class));
        if (pending == null) return;
        final boolean requestSync = pending.requestSync;
        final int selectedScopes = pending.scopes;
        final UUID generation = pending.generation;
        final UUID expectedAccount = pending.expectedAccount;
        final SyncConsentStore.State revokeState=pending.revokeState;
        final UUID revokeTarget=pending.revokeTarget;
        final AccountLoginProtocol.Exchange accepted;
        try {
            accepted = pending.attempt.accept(intent.getDataString(), SystemClock.elapsedRealtime());
        } catch (SyncHttp.Failure failure) {
            if (!failure.code.equals("login_callback")) {
                cancelWork();
                update(failure.code.equals("login_denied") ? "登录已取消。同步已关闭。" : "登录已过期，请重试。", false);
            }
            return;
        }
        pending = null;
        if(revokeTarget!=null){acceptRevoke(accepted,revokeState,revokeTarget);return;}
        SyncHttp.Cancellation request = new SyncHttp.Cancellation();
        exchange = request;
        update(requestSync ? "正在准备同步" : "正在核对账号", true);
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try {
                    AccountLoginExchange.Identity identity = AccountLoginExchange.verify(getApplicationContext(), accepted,
                            generation, requestSync, expectedAccount, request);
                    SyncConsentStore.State stored = SyncConsentStore.completeLogin(getApplicationContext(), generation,
                            identity.enrollmentScope, identity.device, request);
                    SyncConsentController.Assessment result;
                    String notice = identity.deviceState;
                    try {
                        result = requestSync && identity.device != null
                                ? SyncConsentController.enable(getApplicationContext(), config, stored, request, () -> runOnUiThread(() -> {
                                    if (exchange == request && !isDestroyed()) update("正在初始化加密同步", true);
                                }), selectedScopes)
                                : SyncConsentController.inspect(getApplicationContext(), config, request);
                    } catch (IOException unavailable) {
                        request.check();
                        result = new SyncConsentController.Assessment(stored, SyncConsentController.Status.PREPARATION_FAILED);
                    }
                    final SyncConsentController.Assessment rendered = result;
                    final String message = notice;
                    runOnUiThread(() -> {
                        if (exchange != request || isDestroyed()) return;
                        exchange = null;
                        render(rendered, message);
                    });
                } catch (IOException | RuntimeException failed) {
                    runOnUiThread(() -> {
                        if (exchange != request || isDestroyed()) return;
                        exchange = null;
                        update(loginFailure(failed), false);
                    });
                }
            });
        } catch (RejectedExecutionException busy) {
            exchange = null;
            update("同步页面正忙，请稍后重试。", false);
        }
    }

    private void render(SyncConsentController.Assessment assessment, String notice) {
        boolean newlyReady = assessment.status == SyncConsentController.Status.READY
                && (presented == null || presented.status != SyncConsentController.Status.READY
                    || !assessment.state.generation.equals(presented.state.generation));
        presented = assessment;
        SyncConsentStore.State state = assessment.state;
        if (config.builtin() && (state.expectedKey != null || state.revoked)) draftScopes = state.selectedScopes;
        else if (config.builtin() && assessment.status == SyncConsentController.Status.OFF) draftScopes = 0;
        loginCard.setVisibility(state.account == null ? View.VISIBLE : View.GONE);
        loginActions.setVisibility(state.account == null ? View.VISIBLE : View.GONE);
        String message;
        switch (assessment.status) {
            case WAITING_FOR_DEVICE: message = config.builtin()?"已登录 · 未同步":"此设备尚未获授权\n同步已关闭"; break;
            case WAITING_FOR_KEY: message = "需要恢复同步密钥"; break;
            case CHECKING: message = "正在核对设备和密钥"; break;
            case PAUSED: message = "本机同步已暂停\n关闭状态尚未保存"; break;
            case WORKSPACE_REQUIRED: message = "本机资料库需要完成密钥准备\n同步已关闭"; break;
            case KEY_CONFLICT: message = "本机与服务器的密钥不一致\n同步已关闭"; break;
            case KEY_UNREGISTERED: message = "服务器尚未登记同步密钥\n同步已关闭"; break;
            case PREPARATION_FAILED: message = "同步准备未完成\n同步已关闭"; break;
            case REVOKED: message = "设备授权失效\n同步已关闭"; break;
            case READY:
                ForegroundSync.Outcome outcome = ForegroundSync.last(state.generation);
                switch (ForegroundSync.phase(state.generation)) {
                    case OFFLINE: message = "等待网络恢复"; break;
                    case CHECKING: message = "正在检查已有资料"; break;
                    case SENDING: message = "正在同步，等待服务器回执"; break;
                    default: message = outcome == null ? "设备和密钥已核对\n等待同步任务" : syncOutcome(outcome);
                }
                break;
            default: message = "同步已关闭";
        }
        String target = state.account == null ? "" : "已登录\n服务器 " + config.syncServer +
                "\n账号 " + (state.displayName==null?state.account:state.displayName) +
                (state.device == null ? "" : "\n设备 " + state.device) + "\n";
        update(target + message + (notice == null ? "" : "\n" + notice), false);
        if (newlyReady) ForegroundSync.ready();
    }

    void onAutomaticResult(ForegroundSync.Outcome outcome) {
        if (presented != null && exchange == null && presented.status == SyncConsentController.Status.READY
                && presented.state.generation.equals(outcome.generation)) {
            if("device_revoked".equals(outcome.error))readStatus();
            else render(presented,null);
        }
    }

    void onAutomaticProgress() {
        if (presented != null && exchange == null && presented.status == SyncConsentController.Status.READY) {
            render(presented, null);
        }
    }

    private static String syncOutcome(ForegroundSync.Outcome outcome) {
        SyncRound.Result result = outcome.result;
        String receipt = "";
        if (result != null && result.lastAcknowledgedRevision > 0
                && result.lastAcknowledgedRevision >= result.lastReconciledRevision) {
            receipt = "\n服务器已确认本次写入，修订号 " + result.lastAcknowledgedRevision;
        } else {
            long previous = ForegroundSync.lastConfirmedRevision(outcome.generation);
            if (previous > 0) receipt = "\n服务器最近确认写入，修订号 " + previous;
        }
        if ("origin_unverified".equals(outcome.error)) return "有待发资料的来源需要核对" + receipt;
        if ("local_conflict".equals(outcome.error)) return "有待处理的同步冲突，本机内容已保留" + receipt;
        if ("page_rejected".equals(outcome.error)) return "远端资料未通过核对，请检查密钥或冲突记录。本机资料已保留" + receipt;
        if ("revision_conflict".equals(outcome.error)) return "服务器资料已有更新，本机待发操作仍保留" + receipt;
        if ("device_revoked".equals(outcome.error)) return "设备授权需要重新核对" + receipt;
        if ("network".equals(outcome.error)) return "连接中断。待发操作和已冻结请求仍保留" + receipt;
        if (outcome.error != null) return "本轮同步未完成" + receipt;
        if (result.downloadBudgetReached || result.uploadBudgetReached) return "仍有待处理的同步任务" + receipt;
        return "本轮同步已检查\n完成时间 " + DateFormat.getDateTimeInstance().format(new Date(outcome.completedAt)) + receipt;
    }

    private void update(String message, boolean waiting) {
        status.setText(message);
        enable.setEnabled(!waiting && (dynamic || !config.builtin() || draftScopes!=0));
        login.setEnabled(!waiting);
        cancel.setVisibility(waiting ? View.VISIBLE : View.GONE);
        cancel.setText("取消");
        SyncConsentController.Status shown = presented == null ? null : presented.status;
        SyncConsentStore.State consent = presented == null ? null : presented.state;
        boolean hasDevice = consent != null && consent.device != null && shown != SyncConsentController.Status.REVOKED
                && shown != SyncConsentController.Status.WAITING_FOR_DEVICE;
        syncEnabled.setVisibility(hasDevice && !config.builtin() ? View.VISIBLE : View.GONE);
        syncEnabled.setEnabled(hasDevice && (!waiting || (readingStatus && consent.expectedKey != null)));
        syncEnabled.setChecked(consent != null && consent.expectedKey != null);
        restoreKey.setVisibility(!waiting && shown == SyncConsentController.Status.WAITING_FOR_KEY ? View.VISIBLE : View.GONE);
        later.setVisibility(!waiting && shown == SyncConsentController.Status.WAITING_FOR_KEY ? View.VISIBLE : View.GONE);
        checkKey.setVisibility(!waiting && (shown == SyncConsentController.Status.KEY_UNREGISTERED
                || shown == SyncConsentController.Status.PREPARATION_FAILED) ? View.VISIBLE : View.GONE);
        consoleAccess.setVisibility(!waiting && shown == SyncConsentController.Status.READY && presented.consoleAvailable
                ? View.VISIBLE : View.GONE);
        loginAgain.setVisibility(!waiting && (shown == SyncConsentController.Status.REVOKED
                || shown == SyncConsentController.Status.WAITING_FOR_DEVICE) ? View.VISIBLE : View.GONE);
        signOut.setVisibility(consent != null && consent.account != null ? View.VISIBLE : View.GONE);
        signOut.setEnabled(!waiting || readingStatus);
        boolean ready=shown==SyncConsentController.Status.READY;
        syncNow.setVisibility(config.builtin()&&ready?View.VISIBLE:View.GONE);
        syncNow.setEnabled(!waiting);
        reviewConflicts.setVisibility(config.builtin()&&ready?View.VISIBLE:View.GONE);
        reviewConflicts.setEnabled(!waiting);
        reviewCopies.setVisibility(config.builtin()&&ready?View.VISIBLE:View.GONE);
        reviewCopies.setEnabled(!waiting);
        deviceManagement.setVisibility(config.builtin()&&hasDevice?View.VISIBLE:View.GONE);
        deviceManagement.setEnabled(!waiting);
        userCenter.setVisibility(config.builtin()&&consent!=null&&consent.account!=null?View.VISIBLE:View.GONE);
        userCenter.setEnabled(!waiting);
        switchServer.setEnabled(!waiting);
        updateScopeButtons(waiting);
    }

    private void updateScopeButtons(boolean waiting) {
        if (!config.builtin()) return;
        for (int i=0;i<KINDS.length;i++) {
            scopeChoices[i].setChecked((draftScopes & (1<<KINDS[i]))!=0);
            scopeChoices[i].setEnabled(!waiting && exchange==null && pending==null);
        }
        loginAgain.setEnabled(!waiting && draftScopes!=0);
    }

    private void cancelWork() {
        if (pending != null) pending.attempt.cancel();
        if (exchange != null) exchange.cancel();
        pending = null;
        exchange = null;
        readingStatus = false;
    }

    private static String loginFailure(Exception failure) {
        if (failure instanceof SyncHttp.Failure) {
            switch (((SyncHttp.Failure) failure).code) {
                case "unauthorized":
                case "forbidden":
                    return "此服务器账号尚未获授权。同步已关闭。";
                case "tls":
                    return "无法验证登录或同步服务器的 HTTPS 证书。请核对服务器。";
                case "unsupported":
                    return "此服务器尚未启用账号登录。同步已关闭。";
            }
        }
        return "无法完成登录，请检查网络后重试。同步已关闭。";
    }
}
