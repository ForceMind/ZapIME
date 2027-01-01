// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;
import android.app.Activity;
import android.os.Bundle;
import android.content.Intent;
import android.content.ComponentName;
import android.database.ContentObserver;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.InputMethodInfo;
import android.provider.Settings;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;

public final class MainActivity extends Activity {
    private Button legacyConnection;
    private Button enable,choose;
    private TextView hint;
    private Button voice;
    private boolean preparingVoice;
    private static volatile boolean voiceVerified;
    private void prepareVoice(){
        if(preparingVoice||!VoiceModels.bundled(this))return;
        if(voiceVerified&&VoiceModels.installed(this)){
            voice.setText("离线语音 · 内置语音包已就绪");
            return;
        }
        preparingVoice=true;
        voice.setText("离线语音 · 正在准备内置语音包");
        android.content.Context app=getApplicationContext();
        VoiceWorker.EXECUTOR.execute(()->{
            boolean ready=false;
            try{VoiceModels.prepareBundled(app,Thread.currentThread()::isInterrupted);ready=true;}
            catch(Exception unavailable){/* The voice page offers a verified retry. */}
            final boolean ok=ready;
            runOnUiThread(()->{
                preparingVoice=false;
                voiceVerified=ok;
                if(!isDestroyed()&&!isFinishing())
                    voice.setText(ok?"离线语音 · 内置语音包已就绪":"离线语音 · 准备失败，点击重试");
            });
        });
    }
    private final Runnable recheck=this::refreshSteps;
    private final ContentObserver imeChanges=new ContentObserver(new android.os.Handler(android.os.Looper.getMainLooper())){
        @Override public void onChange(boolean selfChange){refreshAfterChange();}
    };
    private void refreshAfterChange(){
        if(enable==null)return;
        refreshSteps();
        // A settings notification can precede the IME manager's refreshed enabled list.
        enable.removeCallbacks(recheck);
        enable.postDelayed(recheck,350);
    }
    private void refreshSteps(){
        if(enable==null)return;
        ComponentName ime=new ComponentName(this,ZapInputMethodService.class);
        boolean enabled=false;
        for(InputMethodInfo item:getSystemService(InputMethodManager.class).getEnabledInputMethodList()){
            if(ime.equals(item.getComponent())){enabled=true;break;}
        }
        String current=Settings.Secure.getString(getContentResolver(),Settings.Secure.DEFAULT_INPUT_METHOD);
        boolean selected=enabled&&current!=null&&ime.equals(ComponentName.unflattenFromString(current));
        hint.setText(!enabled?"第 1 步 · 在系统设置中启用闪电输入法":!selected?
                "第 2 步 · 选择闪电输入法作为当前键盘":"准备好了，试试下方的输入框吧");
        step(enable,enabled?"已启用 · 管理键盘":"1  启用闪电输入法",!enabled);
        step(choose,selected?"已选用 · 切换键盘":"2  切换到闪电输入法",enabled&&!selected);
        choose.setEnabled(enabled);
        choose.setAlpha(enabled?1f:.48f);
    }
    private void step(Button b,String label,boolean current){
        b.setText(label);
        b.setBackgroundTintList(android.content.res.ColorStateList.valueOf(current?Ui.BLUE:Ui.BG));
        b.setTextColor(current?android.graphics.Color.WHITE:Ui.INK);
    }
    @Override public void onWindowFocusChanged(boolean focused){
        super.onWindowFocusChanged(focused);
        if(focused)refreshAfterChange();
    }
    @Override protected void onPause(){
        getContentResolver().unregisterContentObserver(imeChanges);
        enable.removeCallbacks(recheck);
        super.onPause();
    }
    @Override protected void onResume() {
        super.onResume();
        for(String key:new String[]{Settings.Secure.ENABLED_INPUT_METHODS,Settings.Secure.DEFAULT_INPUT_METHOD})
            getContentResolver().registerContentObserver(Settings.Secure.getUriFor(key),false,imeChanges);
        refreshAfterChange();
        AccountLoginProtocol.Config config = NativeAccount.active(this);
        if (legacyConnection != null) legacyConnection.setVisibility(
                config != null && config.builtin() ? android.view.View.GONE : android.view.View.VISIBLE);
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout page=Ui.page(this);
        TextView wordmark=Ui.text(this,"ZAPIME  /  闪电输入法",13,Ui.BLUE);wordmark.setLetterSpacing(0.08f);page.addView(wordmark);
        TextView title=Ui.text(this,"让输入，\n轻快一点。",34,Ui.INK);title.setTypeface(null,android.graphics.Typeface.BOLD);title.setPadding(0,Ui.dp(this,18),0,Ui.dp(this,8));page.addView(title);
        page.addView(Ui.text(this,"全键、九键拼音已内置，离线就能打字。",15,Ui.MUTED));
        LinearLayout setup=Ui.card(page);setup.addView(Ui.text(this,"开始使用",20,Ui.INK));
        hint=Ui.text(this,"",14,Ui.MUTED);hint.setPadding(0,Ui.dp(this,6),0,0);setup.addView(hint);
        enable=Ui.button(this,"",Ui.BLUE,true);enable.setOnClickListener(v->startActivity(new Intent(Settings.ACTION_INPUT_METHOD_SETTINGS)));Ui.addButton(setup,enable);
        choose=Ui.button(this,"",Ui.BG,false);choose.setOnClickListener(v->getSystemService(InputMethodManager.class).showInputMethodPicker());Ui.addButton(setup,choose);
        LinearLayout test=Ui.card(page);test.addView(Ui.text(this,"试着打个招呼",18,Ui.INK));
        EditText editor=new EditText(this);editor.setHint("输入 nihao 或九键 64426");editor.setMinLines(2);editor.setMaxLines(3);Ui.field(editor);test.addView(editor);
        LinearLayout data=Ui.card(page);data.addView(Ui.text(this,"我的资料",20,Ui.INK));data.addView(Ui.text(this,"词库、短语与收藏，保存在你手中。",14,Ui.MUTED));Button personal=Ui.button(this,"管理资料与备份  →",Ui.BG,false);personal.setContentDescription("个人资料 · 离线管理与备份");personal.setOnClickListener(v->startActivity(new Intent(this,PersonalDataActivity.class)));Ui.addButton(data,personal);
        Button keyboard=Ui.button(this,"键盘与反馈",Ui.BG,false);keyboard.setContentDescription("键盘与反馈设置");keyboard.setOnClickListener(v->startActivity(new Intent(this,KeyboardSettingsActivity.class)));Ui.addButton(page,keyboard);
        voice=Ui.button(this,"离线语音 · 可选语音包与权限",Ui.BG,false);voice.setOnClickListener(v->startActivity(new Intent(this,VoiceSettingsActivity.class)));Ui.addButton(page,voice);
        voice.setContentDescription("离线语音设置");
        prepareVoice();
        AccountLoginProtocol.Config syncConfig = NativeAccount.active(this);
        if (syncConfig != null) {
            ForegroundSync.install(getApplication(), syncConfig);
        }
        Button account = Ui.button(this, "账号与同步", Ui.BG, false);
        account.setOnClickListener(view -> startActivity(new Intent(this,
                NativeAccount.active(this) == null ? NativeAccountActivity.class : AccountSyncActivity.class)));
        Ui.addButton(page, account);
        boolean builtin=syncConfig!=null&&syncConfig.builtin();
        if(!builtin){legacyConnection=Ui.button(this,"服务器与设备连接",Ui.BG,false);legacyConnection.setOnClickListener(v->startActivity(new Intent(this,SyncActivity.class)));Ui.addButton(page,legacyConnection);}
        TextView note=Ui.text(this,"开发验证版 0.1.0-dev.4 · 拼音输入始终离线\n在账号与同步中选择需要同步的资料。",12,Ui.MUTED);note.setPadding(0,Ui.dp(this,20),0,Ui.dp(this,4));page.addView(note);
        Button legal = Ui.button(this,"",Ui.BG,false); legal.setText("开源许可与来源"); legal.setOnClickListener(v -> {
            try (java.io.InputStream in = getAssets().open("NOTICE.txt")) {
                java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream(); byte[] buffer = new byte[8192]; int count; while ((count = in.read(buffer)) != -1) bytes.write(buffer,0,count); String text = new String(bytes.toByteArray(), java.nio.charset.StandardCharsets.UTF_8);
                TextView view = new TextView(this); view.setText(text); view.setPadding(24,16,24,16); ScrollView scroll = new ScrollView(this); scroll.addView(view);
                new android.app.AlertDialog.Builder(this).setTitle("许可与来源").setView(scroll).setPositiveButton("关闭",null).show();
            } catch (Exception e) { new android.app.AlertDialog.Builder(this).setMessage("许可位于安装包 assets/licenses 中。").setPositiveButton("关闭",null).show(); }
        }); Ui.addButton(page,legal); Ui.showPage(this,page);
        ScrollView scroll=(ScrollView)page.getParent();
        Runnable reveal=()->{
            if(!editor.hasFocus())return;
            int gap=Ui.dp(this,12);
            int[] origin=new int[2],field=new int[2];
            scroll.getLocationInWindow(origin);
            editor.getLocationInWindow(field);
            int bottom=origin[1]+scroll.getHeight()-scroll.getPaddingBottom()-gap;
            int top=origin[1]+scroll.getPaddingTop()+gap;
            int overlap=field[1]+editor.getHeight()-bottom;
            if(overlap>0)scroll.scrollBy(0,overlap);
            else if(field[1]<top)scroll.scrollBy(0,field[1]-top);
        };
        editor.setOnFocusChangeListener((v,focused)->{if(focused)v.post(reveal);});
        scroll.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{if(b-t!=ob-ot)v.post(reveal);});
        // Android 15+ draws behind the IME and system bars. Older devices resize the window.
        if(android.os.Build.VERSION.SDK_INT>=35){
            scroll.setOnApplyWindowInsetsListener((v,insets)->{
                android.graphics.Insets safe=insets.getInsets(WindowInsets.Type.systemBars()
                        |WindowInsets.Type.displayCutout()|WindowInsets.Type.ime());
                v.setPadding(safe.left,safe.top,safe.right,safe.bottom);
                v.post(reveal);
                return insets;
            });
            scroll.requestApplyInsets();
        }
    }
}
