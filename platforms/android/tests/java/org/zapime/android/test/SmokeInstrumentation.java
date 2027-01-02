// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android.test;
import android.app.*;
import android.os.*;
import android.content.*;
import android.accessibilityservice.AccessibilityServiceInfo;
import android.view.accessibility.*;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.KeyEvent;
import android.view.InputDevice;
import android.view.inputmethod.BaseInputConnection;
import android.text.Editable;
import java.io.*;

public final class SmokeInstrumentation extends Instrumentation {
    private UiAutomation automation;
    private String stage="launch";
    private boolean voiceOnly;
    private String upgradeMode;
    private boolean candidateOnly;
    private String candidateToken;
    private String configurationToken;
    private boolean voiceEmptyInsertVerified;
    private boolean ciDiagnostics;
    private final java.util.ArrayDeque<String> driverEvents=new java.util.ArrayDeque<>();
    private void noteDriver(String code){if(driverEvents.size()==64)driverEvents.removeFirst();driverEvents.addLast(SystemClock.uptimeMillis()+":"+code);}
    @Override public void onCreate(Bundle args) { super.onCreate(args);upgradeMode=args==null?null:args.getString("a0_mode");voiceOnly=args!=null&&"true".equals(args.getString("voice_only"));candidateOnly=args!=null&&"true".equals(args.getString("candidate_only"));candidateToken=args==null?null:args.getString("zapime_ci_candidate_ime");configurationToken=args==null?null:args.getString("zapime_ci_configuration_restart");String ci=args==null?null:args.getString("zapime_ci_diagnostics");ciDiagnostics=ci!=null&&ci.matches("[0-9]+-[0-9]+");start(); }
    private AccessibilityNodeInfo walk(AccessibilityNodeInfo node,String text) { return walk(node,text,false); }
    private AccessibilityNodeInfo walk(AccessibilityNodeInfo node,String text,boolean button) {
        if(node==null || !node.refresh())return null;
        if((!button || "android.widget.Button".contentEquals(node.getClassName()==null?"":node.getClassName())) && (text.contentEquals(node.getText()==null?"":node.getText()) || text.contentEquals(node.getContentDescription()==null?"":node.getContentDescription())))return node;
        for(int i=0;i<node.getChildCount();i++) { AccessibilityNodeInfo found=walk(node.getChild(i),text,button); if(found!=null)return found; }
        return null;
    }
    private AccessibilityNodeInfo find(String text) { return find(text,false); }
    private AccessibilityNodeInfo find(String text,boolean button) {
        for(AccessibilityWindowInfo window:automation.getWindows()) { AccessibilityNodeInfo found=walk(window.getRoot(),text,button); if(found!=null)return found; }
        return walk(automation.getRootInActiveWindow(),text,button);
    }
    private AccessibilityNodeInfo waitFor(String text) throws Exception { return waitFor(text,false); }
    private AccessibilityNodeInfo waitFor(String text,boolean button) throws Exception {
        for(int i=0;i<150;i++) {
            if(find("System UI isn't responding")!=null) { AccessibilityNodeInfo wait=find("Wait");if(wait!=null)wait.performAction(AccessibilityNodeInfo.ACTION_CLICK); }
            AccessibilityNodeInfo node=find(text,button); if(node!=null)return node; Thread.sleep(100);
        }
        throw new Exception("Missing UI node: "+text);
    }
    private void click(String text) throws Exception { click(text,!text.startsWith("probe-")); }
    private void click(String text,boolean button) throws Exception {
        for(int attempt=0;attempt<30;attempt++) {
            // 键盘/候选必须是真正的 Button，不能误点同文的编辑器内容或提示。
            AccessibilityNodeInfo node=waitFor(text,button);
            Rect bounds=new Rect();node.getBoundsInScreen(bounds);
            if(node.isVisibleToUser() && bounds.width()>0 && bounds.height()>0) {
                String control=text.equals("工具")?"tools":text.equals("返回键盘")?"tools_return":"other";
                noteDriver(control+"_touch_attempt");
                long now=SystemClock.uptimeMillis();
                MotionEvent down=MotionEvent.obtain(now,now,MotionEvent.ACTION_DOWN,bounds.centerX(),bounds.centerY(),0);
                MotionEvent up=MotionEvent.obtain(now,now+50,MotionEvent.ACTION_UP,bounds.centerX(),bounds.centerY(),0);
                down.setSource(InputDevice.SOURCE_TOUCHSCREEN);up.setSource(InputDevice.SOURCE_TOUCHSCREEN);
                boolean sent=automation.injectInputEvent(down,true) && automation.injectInputEvent(up,true);down.recycle();up.recycle();
                noteDriver(control+(sent?"_touch_sent":"_touch_rejected"));
                if(sent) { Thread.sleep(200);return; }
            } else if(node.performAction(AccessibilityNodeInfo.ACTION_CLICK)) {Thread.sleep(200);return;}
            // 候选更新会替换节点；重新获取，而不是点击已经脱离窗口的节点。
            Thread.sleep(100);
        }
        throw new Exception("UI click rejected: "+text);
    }
    private void requireEditor(String expected,String phase) throws Exception {
        stage=phase;
        // Accessibility getText() may expose an empty EditText's hint as text.
        // Read the independent Activity's real Editable for every assertion.
        for(int i=0;i<100;i++){if(expected.equals(editorState().text))return;Thread.sleep(100);}
        throw new Exception("Editor content assertion failed at "+phase+" expectedLength="+expected.length()+" actualLength="+editorState().text.length());
    }
    private static final class EditorState {
        String text, committed;
        boolean composing;
    }
    private EditorState editorState() throws Exception {
        final EditorState[] state=new EditorState[1];
        // Read our independent test Activity's real Editable atomically on its UI thread.
        // This observes the InputConnection result; it does not inject text or call the core.
        runOnMainSync(() -> {
            ProbeActivity activity=ProbeActivity.current.get();
            if(activity==null)return;
            Editable editable=activity.normal.getText();
            EditorState value=new EditorState(); value.text=editable.toString();
            int start=BaseInputConnection.getComposingSpanStart(editable);
            int end=BaseInputConnection.getComposingSpanEnd(editable);
            value.composing=start>=0 && end>=start;
            value.committed=value.composing?value.text.substring(0,start)+value.text.substring(end):value.text;
            state[0]=value;
        });
        if(state[0]==null)throw new Exception("Independent test editor unavailable");
        return state[0];
    }
    private void chooseCandidate(String text,String expected,String phase) throws Exception {
        stage=phase;
        String before=editorState().committed;
        for(int attempt=0;attempt<10;attempt++) {
            // A candidate refresh can move a different word under old screen coordinates.
            // Invoke this exact Button instead; detached or obsolete generations may reject.
            AccessibilityNodeInfo node=waitFor(text,true);
            if(node.performAction(AccessibilityNodeInfo.ACTION_CLICK)) {
                for(int i=0;i<20;i++) {
                    EditorState current=editorState();
                    if(!current.composing && current.text.equals(expected)) { requireEditor(expected,phase);return; }
                    if(!current.committed.equals(before))throw new Exception("Candidate changed editor unexpectedly at "+phase+" expectedLength="+expected.length()+" actualLength="+current.committed.length());
                    Thread.sleep(50);
                }
            }
            Thread.sleep(100);
        }
        requireEditor(expected,phase);
    }
    private AccessibilityNodeInfo scrollable(AccessibilityNodeInfo node) {
        if(node==null)return null;if(node.isScrollable())return node;
        for(int i=0;i<node.getChildCount();i++){AccessibilityNodeInfo found=scrollable(node.getChild(i));if(found!=null)return found;}return null;
    }
    private void reveal(String text) throws Exception {
        for(int i=0;i<12;i++){AccessibilityNodeInfo node=find(text);if(node!=null&&node.isVisibleToUser())return;
            AccessibilityNodeInfo scroll=scrollable(automation.getRootInActiveWindow());if(scroll!=null)scroll.performAction(AccessibilityNodeInfo.ACTION_SCROLL_FORWARD);Thread.sleep(200);}
        throw new Exception("Cannot reveal UI control: "+text);
    }
    private void touchAt(int action,long down,int x,int y) throws Exception {
        MotionEvent event=MotionEvent.obtain(down,SystemClock.uptimeMillis(),action,x,y,0);event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try{if(!automation.injectInputEvent(event,true))throw new Exception("Touch injection rejected");}finally{event.recycle();}
    }
    private Rect bounds(String label) throws Exception {Rect r=new Rect();waitFor(label,true).getBoundsInScreen(r);return r;}
    private void repeatAcceptance() throws Exception {
        stage="repeat_delete";setText("probe-normal","abcdefghijklmnopqrstuvwxyz");Thread.sleep(250);
        Rect r=bounds("⌫");long down=SystemClock.uptimeMillis();touchAt(MotionEvent.ACTION_DOWN,down,r.centerX(),r.centerY());Thread.sleep(700);touchAt(MotionEvent.ACTION_CANCEL,down,r.centerX(),r.centerY());Thread.sleep(250);
        String after=editorState().text;if(after.length()>23||!"abcdefghijklmnopqrstuvwxyz".startsWith(after))throw new Exception("Long delete did not repeat safely");Thread.sleep(500);requireEditor(after,"cancel_stops_delete");
        down=SystemClock.uptimeMillis();touchAt(MotionEvent.ACTION_DOWN,down,r.centerX(),r.centerY());touchAt(MotionEvent.ACTION_MOVE,down,0,0);Thread.sleep(250);String moved=editorState().text;Thread.sleep(600);requireEditor(moved,"move_out_stops_delete");touchAt(MotionEvent.ACTION_UP,down,0,0);
        setText("probe-normal","abc😀");Thread.sleep(200);click("⌫");requireEditor("abc","delete_whole_unicode");
        for(String cluster:new String[]{"❤️","👍🏽","🇨🇳","👨‍👩‍👧‍👦","e\u0301"}){setText("probe-normal","abc"+cluster);Thread.sleep(150);click("⌫");requireEditor("abc","delete_grapheme_"+cluster.codePointCount(0,cluster.length()));}
        stage="selected_delete";runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setSelection(0,a.normal.length());});click("⌫");requireEditor("","delete_selection");
        setText("probe-normal","focus safe text");Thread.sleep(200);down=SystemClock.uptimeMillis();touchAt(MotionEvent.ACTION_DOWN,down,r.centerX(),r.centerY());
        runOnMainSync(()->ProbeActivity.current.get().password.requestFocus());Thread.sleep(700);touchAt(MotionEvent.ACTION_CANCEL,down,r.centerX(),r.centerY());waitFor("隐私输入 · 不学习");click("a");Thread.sleep(600);
        final boolean[] safe={false};runOnMainSync(()->safe[0]=ProbeActivity.current.get().password.length()==1);if(!safe[0])throw new Exception("Delete repeated into next focused field");
        click("probe-normal");waitFor("⚡ 闪电 · 离线");
    }
    private void requireKeyColor(int expected) throws Exception {
        Rect r=bounds("九键 2");Bitmap bitmap=automation.takeScreenshot();if(bitmap==null)throw new Exception("Palette screenshot unavailable");
        try{int color=bitmap.getPixel(r.left+8,r.top+8);for(int shift:new int[]{0,8,16})if(Math.abs(((color>>shift)&255)-((expected>>shift)&255))>5)throw new Exception("Keyboard palette did not change");}finally{bitmap.recycle();}
    }
    private void nineKeySuggestionAcceptance() throws Exception {
        stage="nine_key_suggestions";
        for(char digit:"5468".toCharArray())click("九键 "+digit);
        waitFor("今天",true);
        if(find("妓女",true)!=null)throw new Exception("Unexpected grid suggestion");
        click("九键读音 ji");
        requireEditor("ji'ou","nine_key_filtered_reading");
        waitFor("奇偶",true);
        if(find("妓女",true)!=null)throw new Exception("Unexpected locked grid suggestion");
        click("空格");requireEditor("奇偶","nine_key_filtered_space");
        click("⌫");click("⌫");requireEditor("","nine_key_filtered_cleanup");
    }
    private void appearanceAcceptance(Intent probe) throws Exception {
        stage="appearance_settings";
        click("probe-open-settings",true);Thread.sleep(350);
        reveal("键盘与反馈设置");click("键盘与反馈设置");click("键盘主题 light",false);click("按键震动开关",false);waitFor("返回",true);click("返回");
        probe.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK);getContext().startActivity(probe);click("probe-normal");waitFor("⚡ 闪电 · 离线");click("切换九键");waitFor("九键 6",true);requireKeyColor(0xffffffff);screenshot("nine-key-light.png");
        nineKeySuggestionAcceptance();
        click("九键 6");click("九键 4");click("重输");requireEditor("","nine_key_retype");click("，");click("。");click("？");click("！");requireEditor("，。？！","punctuation_rail");
        click("表情");click("😀");requireEditor("，。？！😀","emoji_commit");click("⌫");requireEditor("，。？！","emoji_delete");click("❤️");requireEditor("，。？！❤️","heart_commit");click("⌫");requireEditor("，。？！","delete_heart_grapheme");click("返回");
        click("光标编辑");click("全选");click("复制");click("→");click("粘贴");requireEditor("，。？！，。？！","explicit_copy_paste");click("返回");
        click("probe-open-settings",true);Thread.sleep(300);reveal("键盘与反馈设置");click("键盘与反馈设置");click("键盘主题 dark",false);if(waitFor("按键震动开关").isChecked())throw new Exception("Haptic preference did not persist disabled");screenshot("feedback-settings.png");click("返回");
        getContext().startActivity(probe);click("probe-normal");waitFor("⚡ 闪电 · 离线");waitFor("九键 6",true);requireKeyColor(0xff4d4d50);screenshot("nine-key-dark.png");
        click("九键 6");click("九键 4");click("九键读音 ni");click("九键 4");click("九键 2");click("九键 6");waitFor("你好",true);screenshot("nine-key-dark-candidates.png");chooseCandidate("你好","你好","dark_theme_pinyin");
        click("切换全键");click("中/英");repeatAcceptance();
    }
    private void queryText(String expected) throws Exception {
        for(int i=0;i<100;i++){AccessibilityNodeInfo node=find("资料搜索内容");if(node!=null&&expected.contentEquals(node.getText()))return;Thread.sleep(100);}
        throw new Exception("Local search text assertion failed at "+stage);
    }
    private void rowAction(String row,String action) throws Exception {
        for(int i=0;i<30;i++){
            AccessibilityNodeInfo item=waitFor(row,true),parent=item.getParent();
            AccessibilityNodeInfo control=walk(parent,action,true);
            if(control!=null&&control.performAction(AccessibilityNodeInfo.ACTION_CLICK)){Thread.sleep(250);return;}
            Thread.sleep(100);
        }
        throw new Exception("Local row action rejected: "+action);
    }
    private void syntheticClipboard(String text,boolean sensitive) {
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();ClipData clip=ClipData.newPlainText("ZapIME synthetic test",text);PersistableBundle extras=new PersistableBundle();extras.putBoolean("android.content.extra.IS_SENSITIVE",sensitive);clip.getDescription().setExtras(extras);((ClipboardManager)a.getSystemService(Context.CLIPBOARD_SERVICE)).setPrimaryClip(clip);});
    }
    private void localDataAcceptance() throws Exception {
        stage="local_panel_insert";setText("probe-normal","");Thread.sleep(200);click("本机资料面板");click("快捷短语");waitFor("wx\nZapIME test snippet",true);screenshot("local-data.png");
        click("wx\nZapIME test snippet");requireEditor("ZapIME test snippet","local_snippet_insert");
        click("搜索");waitFor("搜索资料 · 本机");click("中/英");AccessibilityNodeInfo rapid=waitFor("w",true);for(int i=0;i<20;i++)rapid.performAction(AccessibilityNodeInfo.ACTION_CLICK);waitFor("清空搜索",true).performAction(AccessibilityNodeInfo.ACTION_CLICK);queryText("查找：");Thread.sleep(350);queryText("查找：");click("w");click("x");queryText("查找：wx");requireEditor("ZapIME test snippet","search_never_enters_editor");screenshot("local-search.png");
        click("完成搜索");waitFor("本机 · 共 1 条 · 搜索：wx");click("wx\nZapIME test snippet");requireEditor("ZapIME test snippetZapIME test snippet","searched_snippet_insert");
        stage="explicit_local_clipboard";syntheticClipboard("你好合成剪贴板",false);click("保存剪贴板");String clip="剪贴板\n你好合成剪贴板";waitFor(clip,true);waitFor("本机 · 共 1 条");screenshot("local-clipboard.png");
        rowAction(clip,"置顶");waitFor("取消置顶",true);rowAction(clip,"取消置顶");waitFor("置顶",true);rowAction(clip,"转为收藏");
        click("永久收藏");String favorite="你好合成剪贴板\n你好合成剪贴板";waitFor(favorite,true);screenshot("local-favorites.png");
        click("本机剪贴板");rowAction(clip,"删除");rowAction(clip,"确认删除");waitFor("本机 · 共 0 条");
        syntheticClipboard("sensitive synthetic clipboard",true);click("保存剪贴板");Thread.sleep(350);click("本机剪贴板");waitFor("本机 · 共 0 条");if(find("剪贴板\nsensitive synthetic clipboard",true)!=null)throw new Exception("Sensitive clipboard was saved");
        click("永久收藏");waitFor(favorite,true);click("搜索");waitFor("搜索资料 · 本机");
        for(char c:"nihao".toCharArray())click(String.valueOf(c));
        // Search candidates belong to an isolated, non-learning native session.
        boolean chosen=false;for(int i=0;i<20;i++){if(waitFor("你好",true).performAction(AccessibilityNodeInfo.ACTION_CLICK)){Thread.sleep(150);AccessibilityNodeInfo value=find("资料搜索内容");if(value!=null&&"查找：你好".contentEquals(value.getText())){chosen=true;break;}}}
        if(!chosen)throw new Exception("Chinese local search candidate was not committed");queryText("查找：你好");requireEditor("ZapIME test snippetZapIME test snippet","chinese_search_isolation");click("完成搜索");waitFor("本机 · 共 1 条 · 搜索：你好");click(favorite);String expected="ZapIME test snippetZapIME test snippet你好合成剪贴板";requireEditor(expected,"favorite_survives_clipboard_delete");
        stage="search_cancel_composition";click("搜索");waitFor("搜索资料 · 本机");click("清空搜索");click("n");click("i");click("取消搜索");waitFor("本机 · 共 1 条 · 搜索：你好");requireEditor(expected,"cancel_search_preserves_editor");
        stage="search_focus_isolation";click("搜索");waitFor("搜索资料 · 本机");click("n");click("i");
        final int[] passwordLength={0};runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();passwordLength[0]=a.password.length();a.password.requestFocus();});waitFor("隐私输入 · 不学习");Thread.sleep(400);
        final boolean[] isolated={false};runOnMainSync(()->isolated[0]=ProbeActivity.current.get().password.length()==passwordLength[0]);if(!isolated[0])throw new Exception("Search leaked into next editor");click("本机资料面板");Thread.sleep(200);if(find("全部资料",true)!=null)throw new Exception("Private editor exposed local records");
        click("probe-normal");waitFor("⚡ 闪电 · 离线");requireEditor(expected,"search_focus_preserves_editor");
        final int[] options={0};runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();options[0]=a.normal.getImeOptions();a.normal.setImeOptions(options[0]|android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});waitFor("隐私输入 · 不学习");click("本机资料面板");Thread.sleep(200);if(find("全部资料",true)!=null)throw new Exception("No-learning editor exposed local records");
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setImeOptions(options[0]);((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});waitFor("⚡ 闪电 · 离线");click("本机资料面板");click("永久收藏");waitFor(favorite,true);click("返回键盘");requireEditor(expected,"local_favorite_persists_after_restart");
    }
    private void screenshot(String name) throws Exception {
        Thread.sleep(250);Bitmap bitmap=automation.takeScreenshot();if(bitmap==null)throw new IOException("Screenshot unavailable: "+name);
        try(OutputStream out=new FileOutputStream(new File(getTargetContext().getExternalFilesDir(null),name))){if(!bitmap.compress(Bitmap.CompressFormat.PNG,100,out))throw new IOException("Screenshot write failed");}finally{bitmap.recycle();}
    }
    private void dumpNode(AccessibilityNodeInfo node,Writer out,int depth) throws IOException {
        if(node==null||depth>30||!node.refresh())return;Rect bounds=new Rect();node.getBoundsInScreen(bounds);
        out.write(depth+" | "+node.getClassName()+" | "+node.getText()+" | "+node.getContentDescription()+" | "+node.isVisibleToUser()+" | "+bounds+"\n");
        for(int i=0;i<node.getChildCount();i++)dumpNode(node.getChild(i),out,depth+1);
    }
    private void dumpHostLifecycle(){try(Writer out=new OutputStreamWriter(new FileOutputStream(new File(getTargetContext().getExternalFilesDir(null),"host-lifecycle.txt")),"UTF-8")){out.write(ProbeActivity.lifecycle());out.write("Driver fixed events:\n"+String.join("\n",driverEvents)+"\n");}catch(Exception ignored){}}
    private void dumpHierarchy(){try(Writer out=new OutputStreamWriter(new FileOutputStream(new File(getTargetContext().getExternalFilesDir(null),"hierarchy.txt")),"UTF-8")){for(AccessibilityWindowInfo window:automation.getWindows())dumpNode(window.getRoot(),out,0);}catch(Exception ignored){}dumpHostLifecycle();}
    private void dumpCiState(){
        if(!ciDiagnostics||automation==null)return;
        String[][] commands={{"ci-activity-top.txt","dumpsys -t 3 activity top"},{"ci-activity-state.txt","dumpsys -t 3 activity activities"},{"ci-window-state.txt","dumpsys -t 3 window windows"},{"ci-input-service.txt","dumpsys -t 3 activity service org.zapime.android/.ZapInputMethodService"},{"ci-system-runtime.txt","logcat -d -v threadtime -t 1200"}};
        for(String[] command:commands)try(InputStream in=new android.os.ParcelFileDescriptor.AutoCloseInputStream(automation.executeShellCommand(command[1]));OutputStream out=new FileOutputStream(new File(getTargetContext().getExternalFilesDir(null),command[0]))){byte[] buffer=new byte[4096];int total=0,count;while(total<256*1024&&(count=in.read(buffer,0,Math.min(buffer.length,256*1024-total)))!=-1){out.write(buffer,0,count);total+=count;}}catch(Exception ignored){}
    }
    private void setText(String label,String value) throws Exception {
        Bundle args=new Bundle();args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE,value);
        if(!waitFor(label).performAction(AccessibilityNodeInfo.ACTION_SET_TEXT,args))throw new Exception("Set text rejected");
    }
    private void waitListening()throws Exception{
        for(int i=0;i<900;i++){if(find("正在聆听 · 最长 60 秒")!=null)return;if(find("麦克风不可用，请检查权限或重试")!=null||find("系统已暂停麦克风，请检查权限或占用后重试")!=null||find("离线识别未完成，请检查模型或重试")!=null)throw new Exception("IME microphone or model unavailable");Thread.sleep(100);}throw new Exception("IME microphone start timeout");
    }
    private static final class ImeTarget {
        final int windowId;final Rect windowBounds,buttonBounds;final String label;
        final AccessibilityNodeInfo identity;
        ImeTarget(int id,Rect window,Rect button,String label,AccessibilityNodeInfo node){windowId=id;windowBounds=new Rect(window);buttonBounds=new Rect(button);this.label=label;identity=AccessibilityNodeInfo.obtain(node);}
        // A configuration rebuild can replace a Button at exactly the same
        // coordinates. Public node equality also checks the original target.
        boolean sameTarget(ImeTarget other){return other!=null&&windowId==other.windowId&&identity.equals(other.identity)&&windowBounds.equals(other.windowBounds)&&buttonBounds.equals(other.buttonBounds);}
        String fixedGeometry(){return "w="+windowId+" window="+windowBounds.toShortString()+" button="+buttonBounds.toShortString();}
    }
    // API28 does not resolve the API30-only IME Insets type on its path.
    private static final class ImeInsets {
        static boolean visible(android.view.View view){android.view.WindowInsets insets=view.getRootWindowInsets();return insets!=null&&insets.isVisible(android.view.WindowInsets.Type.ime());}
    }
    private ImeTarget imeTarget(String label){
        for(AccessibilityWindowInfo window:automation.getWindows())if(window.getType()==AccessibilityWindowInfo.TYPE_INPUT_METHOD){
            AccessibilityNodeInfo node=walk(window.getRoot(),label,true);if(node==null||!node.isVisibleToUser())continue;
            Rect frame=new Rect(),button=new Rect();window.getBoundsInScreen(frame);node.getBoundsInScreen(button);
            if(!frame.isEmpty()&&!button.isEmpty()&&frame.contains(button.centerX(),button.centerY()))return new ImeTarget(window.getId(),frame,button,label,node);
        }
        return null;
    }
    private boolean toolsPanelVisible(){
        ImeTarget back=imeTarget("返回键盘"),voiceEntry=imeTarget("离线语音");
        return back!=null&&voiceEntry!=null&&back.windowId==voiceEntry.windowId;
    }
    private ImeTarget stableImeTarget(String label,String fixedCode,boolean requireTools)throws Exception{
        // The voice path calls this only before the paused-editor fixture or
        // after its finally release. Tools acceptance uses the same boundary.
        // Accessibility idle alone is insufficient: IME resize can move a button
        // after its bounds were read but before injectInputEvent waits for surfaces.
        automation.waitForIdle(200,3000);
        long deadline=SystemClock.uptimeMillis()+8000,stableSince=-1;
        ImeTarget previous=null;ProbeActivity previousHost=null;int previousVersion=-1;
        String lastObservation=null;
        while(SystemClock.uptimeMillis()<deadline){
            final ProbeActivity[] host={null};final int[] counts={-1,-1};final boolean[] focused={false},served={false},visible={false};
            runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();host[0]=a;if(a!=null){counts[0]=a.activeImeAnimations;counts[1]=a.imeAnimationVersion;focused[0]=a.normal.hasFocus()&&a.normal.hasWindowFocus();served[0]=((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).isActive(a.normal);visible[0]=android.os.Build.VERSION.SDK_INT<30||ImeInsets.visible(a.normal);}});
            ImeTarget target=imeTarget(label);boolean panelReady=!requireTools||toolsPanelVisible();
            String observation=(target==null?"absent":target.fixedGeometry())+" animations="+counts[0]+" version="+counts[1]+" focused="+focused[0]+" served="+served[0]+" visible="+visible[0]+" panel="+panelReady;
            if(!observation.equals(lastObservation)){noteDriver(fixedCode+"_geometry "+observation);lastObservation=observation;}
            boolean ready=host[0]!=null&&focused[0]&&served[0]&&visible[0]&&counts[0]==0&&target!=null&&panelReady;
            long now=SystemClock.uptimeMillis();
            if(!ready||!target.sameTarget(previous)||host[0]!=previousHost||counts[1]!=previousVersion){stableSince=ready?now:-1;}
            else if(stableSince>=0&&now-stableSince>=300){
                // Reacquire after the stable interval; never inject stored old bounds.
                ImeTarget fresh=imeTarget(label);
                if(fresh!=null&&fresh.sameTarget(target)&&(!requireTools||toolsPanelVisible())){
                    noteDriver(fixedCode+"_geometry_stable "+fresh.fixedGeometry());return fresh;
                }
                stableSince=-1;
            }
            previous=target;previousHost=host[0];previousVersion=counts[1];Thread.sleep(50);
        }
        throw new Exception("IME geometry did not settle for "+fixedCode);
    }
    private void touchImeOnce(ImeTarget target,String fixedCode)throws Exception{
        ImeTarget fresh=imeTarget(target.label);
        if(fresh==null||!fresh.sameTarget(target))throw new Exception("IME target changed before single touch for "+fixedCode);
        target=fresh;
        noteDriver(fixedCode+"_physical_down "+target.fixedGeometry());
        long downTime=SystemClock.uptimeMillis();boolean downSent,upSent;
        MotionEvent down=MotionEvent.obtain(downTime,downTime,MotionEvent.ACTION_DOWN,target.buttonBounds.centerX(),target.buttonBounds.centerY(),0);
        down.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try{downSent=automation.injectInputEvent(down,true);}finally{down.recycle();}
        Thread.sleep(50); // Real hold time, not a future timestamp on an immediate UP.
        MotionEvent up=MotionEvent.obtain(downTime,SystemClock.uptimeMillis(),MotionEvent.ACTION_UP,target.buttonBounds.centerX(),target.buttonBounds.centerY(),0);
        up.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try{upSent=automation.injectInputEvent(up,true);}finally{up.recycle();}
        noteDriver(fixedCode+"_physical_result down="+downSent+" up="+upSent);
        if(!downSent||!upSent)throw new Exception("IME physical touch was not accepted for "+fixedCode);
    }
    private void ensureToolsOpen()throws Exception{ensureToolsOpen("voice_tools");}
    private void ensureToolsOpen(String fixedCode)throws Exception{
        if(toolsPanelVisible()){
            stableImeTarget("离线语音",fixedCode+"_already_open",true);noteDriver(fixedCode+"_already_open_no_toggle");return;
        }
        ImeTarget tools=stableImeTarget("工具",fixedCode,false);
        // An already-open panel must not be toggled shut while layouts settle.
        if(toolsPanelVisible()){
            stableImeTarget("离线语音",fixedCode+"_already_open",true);noteDriver(fixedCode+"_already_open_no_toggle");return;
        }
        touchImeOnce(tools,fixedCode);
        stableImeTarget("离线语音",fixedCode+"_open_postcondition",true);
        noteDriver(fixedCode+"_open_postcondition_verified");
    }
    private void startDictation()throws Exception{
        ensureToolsOpen();touchImeOnce(stableImeTarget("离线语音","voice_entry",true),"voice_entry");waitListening();
    }
    private AccessibilityNodeInfo waitIme(String text,long timeout)throws Exception{
        long end=SystemClock.uptimeMillis()+timeout;
        do{for(AccessibilityWindowInfo window:automation.getWindows())if(window.getType()==AccessibilityWindowInfo.TYPE_INPUT_METHOD){AccessibilityNodeInfo node=walk(window.getRoot(),text,true);if(node!=null)return node;}Thread.sleep(20);}while(SystemClock.uptimeMillis()<end);
        throw new Exception("Missing IME-only control: "+text);
    }
    private void voiceAcceptance()throws Exception{
        Intent intent=new Intent();intent.setClassName("org.zapime.android.test","org.zapime.android.test.ProbeActivity");intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TASK);getContext().startActivity(intent);
        click("probe-normal");waitFor("⚡ 闪电 · 离线");setText("probe-normal","voice guard test");Thread.sleep(300);
        stage="voice slow-editor preparation";ensureToolsOpen();
        stage="voice slow-editor cancellation";ProbeActivity.contextEntered=new java.util.concurrent.CountDownLatch(1);ProbeActivity.contextRelease=new java.util.concurrent.CountDownLatch(1);ProbeActivity.delayNextContext.set(true);
        // In this deliberately paused App only, target IME accessibility actions
        // directly: global touch/active-window synchronization may wait on that
        // paused App and would measure the test driver instead of the IME.
        try{if(!waitIme("离线语音",900).performAction(AccessibilityNodeInfo.ACTION_CLICK))throw new Exception("IME voice action rejected");if(!ProbeActivity.contextEntered.await(5,java.util.concurrent.TimeUnit.SECONDS))throw new Exception("slow editor fixture not reached");long begin=SystemClock.uptimeMillis();if(!waitIme("取消",900).performAction(AccessibilityNodeInfo.ACTION_CLICK))throw new Exception("IME Cancel accessibility action rejected");waitIme("工具",900);if(SystemClock.uptimeMillis()-begin>=1800)throw new Exception("IME Cancel blocked on remote editor IPC");}
        finally{ProbeActivity.delayNextContext.set(false);ProbeActivity.contextRelease.countDown();}requireEditor("voice guard test","voice_slow_editor_cancel_preserves_text");
        stage="voice recording preview";startDictation();requireEditor("voice guard test","voice_preview_not_committed");screenshot("voice-recording.png");
        click("停止录音");for(int i=0;i<600;i++){if(find("没有识别到文字，可重新录音")!=null||find("识别完成 · 确认后插入")!=null)break;if(i==599)throw new Exception("voice stop timeout");Thread.sleep(100);}requireEditor("voice guard test","voice_stop_requires_confirmation");verifyEmptyVoiceCannotInsert();screenshot("voice-stopped.png");click("重新录音");waitListening();requireEditor("voice guard test","voice_retry_preserves_editor");click("取消");waitFor("工具",true);
        stage="voice selection guard";if(!waitFor("空格",true).performAction(AccessibilityNodeInfo.ACTION_LONG_CLICK))throw new Exception("voice long-space rejected");waitListening();requireEditor("voice guard test","voice_long_space_no_extra_space");runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setSelection(0);});waitFor("工具",true);if(find("确认插入",true)!=null)throw new Exception("stale voice retained after cursor move");requireEditor("voice guard test","voice_cursor_move_preserves_editor");
        stage="voice focus guard";startDictation();click("probe-password");waitFor("隐私输入 · 不学习");if(find("确认插入",true)!=null)throw new Exception("voice result crossed editor");requireEditor("voice guard test","voice_focus_preserves_editor");click("probe-normal");waitFor("⚡ 闪电 · 离线");
        stage="voice back cancellation";startDictation();long down=SystemClock.uptimeMillis();for(int action:new int[]{KeyEvent.ACTION_DOWN,KeyEvent.ACTION_UP})if(!automation.injectInputEvent(new KeyEvent(down,SystemClock.uptimeMillis(),action,KeyEvent.KEYCODE_BACK,0,0,android.view.KeyCharacterMap.VIRTUAL_KEYBOARD,0,KeyEvent.FLAG_FROM_SYSTEM,InputDevice.SOURCE_KEYBOARD),true))throw new Exception("Back injection rejected");waitFor("工具",true);requireEditor("voice guard test","voice_back_preserves_editor");
        stage="voice hide cancellation";startDictation();click("收起语音键盘");boolean hidden=false;for(int i=0;i<50;i++){boolean shown=false;for(AccessibilityWindowInfo window:automation.getWindows())if(window.getType()==AccessibilityWindowInfo.TYPE_INPUT_METHOD)shown=true;if(!shown){hidden=true;break;}Thread.sleep(100);}if(!hidden)throw new Exception("IME did not actually hide");click("probe-show-keyboard",true);waitFor("⚡ 闪电 · 离线");waitFor("工具",true);if(find("确认插入",true)!=null)throw new Exception("voice result survived keyboard hide");requireEditor("voice guard test","voice_hide_preserves_editor");startDictation();click("取消");waitFor("工具",true);
    }
    private void verifyEmptyVoiceCannotInsert()throws Exception{
        if(find("没有识别到文字，可重新录音")==null){noteDriver("voice_nonempty_confirmation_retained");return;}
        stage="voice empty result insertion guard";
        AccessibilityNodeInfo insert=waitIme("确认插入",2000);
        if(insert.isEnabled())throw new Exception("empty voice result enabled insertion");
        // Directed accessibility attempt at an already disabled control only;
        // ordinary recording entry/stop/retry continue through real touch.
        insert.performAction(AccessibilityNodeInfo.ACTION_CLICK);Thread.sleep(100);
        requireEditor("voice guard test","voice_empty_result_cannot_commit");
        if(find("没有识别到文字，可重新录音")==null)throw new Exception("empty voice action left the safe terminal state");
        voiceEmptyInsertVerified=true;
        noteDriver("voice_empty_insert_disabled_verified");
    }
    private void waitImeText(String text) throws Exception {
        for(int i=0;i<150;i++){
            for(AccessibilityWindowInfo window:automation.getWindows())
                if(window.getType()==AccessibilityWindowInfo.TYPE_INPUT_METHOD&&walk(window.getRoot(),text)!=null)return;
            Thread.sleep(100);
        }
        throw new Exception("Missing IME-only text: "+text);
    }
    private void awaitServedConnectionCommand(int previous) throws Exception {
        // Creation on the App thread precedes delivery to the IME. Observe its
        // real operation on the newest wrapper before checking retained text.
        for(int i=0;i<300;i++){
            // Some created wrappers may never become the served connection.
            // Require a real operation on a new wrapper, not on every created one.
            if(ProbeActivity.normalCommandConnection.get()>previous)return;
            Thread.sleep(50);
        }
        throw new Exception("No new served connection received an IME command; created="+ProbeActivity.normalConnections.get()+" commanded="+ProbeActivity.normalCommandConnection.get()+" previous="+previous);
    }
    private void restartNormalEditor() throws Exception {
        int previous=ProbeActivity.normalConnections.get();
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});
        awaitServedConnectionCommand(previous);
        automation.waitForIdle(200,3000);
    }
    private void toolsRestartAcceptance() throws Exception {
        stage="tools_open";ensureToolsOpen("restart_tools_open");waitFor("返回键盘",true);
        // Deterministic real App restart while the non-text panel is open.
        // No IME method or editor text is injected by the test.
        final ProbeActivity originalHost=ProbeActivity.current.get();
        if(originalHost==null)throw new Exception("Tools restart editor unavailable");
        stage="tools_empty_editor_restart";noteDriver("tools_restart_requested");restartNormalEditor();
        requireToolsPanelStable(originalHost);waitFor("⚡ 闪电 · 离线");requireEditor("","tools_restart_preserves_empty_editor");screenshot("tools.png");
        final int[] options={0};int previous=ProbeActivity.normalConnections.get();
        stage="tools_privacy_restart";
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();options[0]=a.normal.getImeOptions();a.normal.setImeOptions(options[0]|android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});
        awaitServedConnectionCommand(previous);waitFor("隐私输入 · 不学习");
        if(find("返回键盘",true)!=null)throw new Exception("Tools retained across changed privacy options");
        requireEditor("","tools_privacy_restart_preserves_editor");
        previous=ProbeActivity.normalConnections.get();
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setImeOptions(options[0]);((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});
        awaitServedConnectionCommand(previous);waitFor("⚡ 闪电 · 离线");
        stage="tools_close";ensureToolsOpen("restart_tools_reopen");waitFor("返回键盘",true);
        touchImeOnce(stableImeTarget("返回键盘","restart_tools_return",true),"restart_tools_return");waitFor("n",true);
        stableImeTarget("n","restart_tools_letters_postcondition",false);
    }
    private void requireToolsPanelStable(ProbeActivity originalHost) throws Exception {
        // A served App connection can be followed by RESET_NEW_CONFIGURATION.
        // Reuse the physical-entry observer's public Insets and fresh geometry;
        // a detached accessibility tree is missing proof, not a letter layout.
        // The total deadline never resets, and no action reopens the panel.
        ToolsPanelObservation proof=new ToolsPanelObservation(SystemClock.uptimeMillis());
        ImeTarget previousBack=null,previousVoice=null;int previousVersion=-1;
        String previousReason=null;
        while(true){
            final ProbeActivity[] host={null};final int[] counts={-1,-1};
            final boolean[] focused={false},served={false},visible={false};
            runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();host[0]=a;if(a!=null){counts[0]=a.activeImeAnimations;counts[1]=a.imeAnimationVersion;focused[0]=a.normal.hasFocus()&&a.normal.hasWindowFocus();served[0]=((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).isActive(a.normal);visible[0]=Build.VERSION.SDK_INT<30||ImeInsets.visible(a.normal);}});
            ImeTarget back=imeTarget("返回键盘"),voiceEntry=imeTarget("离线语音"),letters=imeTarget("n");
            // Accessibility traversal can span a configuration/animation change.
            // Bracket it with independent App-thread observations, so targets
            // read across that change cannot count as one stable sample.
            final ProbeActivity[] afterHost={null};final int[] afterCounts={-1,-1};
            final boolean[] afterFocused={false},afterServed={false},afterVisible={false};
            runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();afterHost[0]=a;if(a!=null){afterCounts[0]=a.activeImeAnimations;afterCounts[1]=a.imeAnimationVersion;afterFocused[0]=a.normal.hasFocus()&&a.normal.hasWindowFocus();afterServed[0]=((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).isActive(a.normal);afterVisible[0]=Build.VERSION.SDK_INT<30||ImeInsets.visible(a.normal);}});
            boolean original=host[0]==originalHost&&afterHost[0]==originalHost;
            boolean consistent=host[0]==afterHost[0]&&focused[0]==afterFocused[0]
                    &&served[0]==afterServed[0]&&visible[0]==afterVisible[0]
                    &&counts[0]==afterCounts[0]&&counts[1]==afterCounts[1];
            boolean panel=back!=null&&voiceEntry!=null&&back.windowId==voiceEntry.windowId
                    &&back.windowBounds.equals(voiceEntry.windowBounds);
            boolean ready=original&&consistent&&focused[0]&&served[0]&&visible[0]&&counts[0]==0&&panel;
            boolean same=ready&&back.sameTarget(previousBack)&&voiceEntry.sameTarget(previousVoice)
                    &&counts[1]==previousVersion;
            String reason=letters!=null?"wrong_panel":!original?"host_changed":!consistent?"inconsistent"
                    :!focused[0]||!served[0]||!visible[0]||counts[0]!=0?"host_unready"
                    :back==null||voiceEntry==null?"missing":!panel||!same?"inconsistent":"complete";
            if(!reason.equals(previousReason)){
                noteDriver("restart_tools_observation "+reason+" back="+(back!=null)+" voice="+(voiceEntry!=null)
                        +" letters="+(letters!=null)+" focused="+focused[0]+" served="+served[0]
                        +" visible="+visible[0]+" animations="+counts[0]+" version="+counts[1]
                        +" consistent="+consistent+" after_focused="+afterFocused[0]
                        +" after_served="+afterServed[0]+" after_visible="+afterVisible[0]
                        +" after_animations="+afterCounts[0]+" after_version="+afterCounts[1]);
                previousReason=reason;
            }
            long now=SystemClock.uptimeMillis();
            ToolsPanelObservation.Outcome result=proof.observe(now,original,letters!=null,ready,same);
            if(result==ToolsPanelObservation.Outcome.STABLE){
                noteDriver("restart_tools_stable samples="+proof.samples()+" interval_ms="+proof.stableMillis(now));return;
            }
            if(result!=ToolsPanelObservation.Outcome.WAITING)
                throw new Exception("Tools panel proof failed after served restart: "+result);
            previousBack=back;previousVoice=voiceEntry;previousVersion=counts[1];
            Thread.sleep(50);
        }
    }
    private void rejectChangedRestartContext() throws Exception {
        stage="restart_changed_context";
        setText("probe-normal","");restartNormalEditor();waitImeText("⚡ 闪电 · 离线");
        click("n");click("i");waitImeText("ni");requireEditor("ni",stage);
        // A real application replaces the same-length text while preserving the
        // exact composing geometry. Selection alone must not authorize reuse.
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();Editable text=a.normal.getText();text.replace(0,text.length(),"xx");BaseInputConnection.setComposingSpans(text);a.normal.setSelection(2);});
        restartNormalEditor();waitImeText("⚡ 闪电 · 离线");requireEditor("xx",stage);
        for(char c:"hao".toCharArray())click(String.valueOf(c));chooseCandidate("好","xx好","restart_changed_context_fresh_session");
        stage="marker_removed_without_restart";setText("probe-normal","");restartNormalEditor();waitImeText("⚡ 闪电 · 离线");
        click("n");click("i");waitImeText("ni");requireEditor("ni",stage);
        runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();BaseInputConnection.removeComposingSpans(a.normal.getText());((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).updateSelection(a.normal,2,2,-1,-1);});
        waitImeText("⚡ 闪电 · 离线");requireEditor("ni","marker_loss_preserves_app_text");
        for(char c:"hao".toCharArray())click(String.valueOf(c));chooseCandidate("好","ni好","marker_loss_resets_decoder_without_erasing_text");
        stage="composition_cursor_move";setText("probe-normal","");restartNormalEditor();waitImeText("⚡ 闪电 · 离线");
        click("n");click("i");waitImeText("ni");runOnMainSync(()->ProbeActivity.current.get().normal.setSelection(0));
        waitImeText("⚡ 闪电 · 离线");requireEditor("ni","cursor_move_preserves_old_text");
        for(char c:"hao".toCharArray())click(String.valueOf(c));chooseCandidate("好","好ni","cursor_move_inserts_at_new_position");
        setText("probe-normal","你好");restartNormalEditor();waitImeText("⚡ 闪电 · 离线");requireEditor("你好","restart_regression_cleanup");
    }
    private void restartComposition() throws Exception {
        stage="restart_composition_before";waitImeText("ni");requireEditor("ni",stage);
        restartNormalEditor();
        stage="restart_composition_retained";waitImeText("ni");requireEditor("ni",stage);
    }
    private void upgradeAcceptance() throws Exception {
        if(!ciDiagnostics)throw new Exception("Expected dedicated CI diagnostics");
        stage="A0_"+upgradeMode;
        if(upgradeMode.equals("previous")||upgradeMode.equals("setup")){
            Intent probe=new Intent(getTargetContext(),ProbeActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TASK);
            getContext().startActivity(probe);
            if(upgradeMode.equals("previous")){
                click("probe-normal");waitFor("⚡ 闪电 · 离线");
                click("切换九键");waitFor("九键 6",true);Thread.sleep(400);
                return;
            }
            click("probe-open-settings",true);
            waitFor("第 1 步 · 在系统设置中启用闪电输入法");
            if(waitFor("2  切换到闪电输入法",true).isEnabled())throw new Exception("Early picker");
            screenshot("upgrade-disabled.png");
            stage="A0_enabled";
            // No relaunch: the already visible main page has to react to the real setting.
            waitFor("第 2 步 · 选择闪电输入法作为当前键盘");
            if(!waitFor("2  切换到闪电输入法",true).isEnabled())throw new Exception("Picker disabled");
            screenshot("upgrade-enabled.png");
            stage="A0_selected";
            waitFor("准备好了，试试下方的输入框吧");
            String hint="输入 nihao 或九键 64426";
            reveal(hint);click(hint,false);
            waitFor("⚡ 闪电 · 离线");waitFor("九键 6",true);
            Thread.sleep(550);
            Rect field=new Rect(),bar=new Rect();
            AccessibilityNodeInfo editor=waitFor(hint);
            editor.getBoundsInScreen(field);
            waitFor("⚡ 闪电 · 离线").getBoundsInScreen(bar);
            if(!editor.isFocused()||field.isEmpty()||bar.isEmpty()||field.bottom>bar.top)
                throw new Exception("Trial obscured: "+field+" / "+bar);
            screenshot("trial-visible.png");
            for(char digit:"64426".toCharArray())click("九键 "+digit);
            waitFor("你好",true);waitFor("ni'hao");
            screenshot("trial-pinyin.png");
            click("你好",true);waitFor("⚡ 闪电 · 离线");
            if(!"android.widget.EditText".contentEquals(waitFor("你好").getClassName()))
                throw new Exception("Trial text not committed");
            click("收起键盘",true);
            stage="A0_auto_xasr";
            Thread.sleep(450);
            reveal("离线语音设置");
            waitFor("离线语音 · 内置语音包已就绪",true);
            click("离线语音 · 内置语音包已就绪",true);
            waitFor("离线语音已就绪");
            if(find("导入离线语音模型")!=null)throw new Exception("Manual import required");
        }else throw new Exception("Unknown upgrade probe");
        screenshot("upgrade-"+upgradeMode+".png");
    }
    @Override public void onStart() {
        Bundle result=new Bundle();
        try {
            automation=getUiAutomation(); AccessibilityServiceInfo info=automation.getServiceInfo(); info.flags|=AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS; automation.setServiceInfo(info);
            if(upgradeMode!=null){upgradeAcceptance();result.putString("stream","PASS A0 "+upgradeMode+"\n");finish(Activity.RESULT_OK,result);return;}
            if(configurationToken!=null){if(candidateOnly||voiceOnly)throw new Exception("Conflicting configuration probe modes");CandidateImeProbe.runConfigurationRestart(this,automation,configurationToken);result.putString("stream","PASS ZapIME configuration composition: actual framework restart, continuous independent editor, real touchscreen shi and exact candidate commit; no model or phone claim\n");finish(Activity.RESULT_OK,result);return;}
            if(candidateOnly){if(voiceOnly)throw new Exception("Conflicting candidate/voice modes");CandidateImeProbe.run(this,automation,candidateToken);result.putString("stream","PASS ZapIME system IME candidate enhancement: production default-on worker and model, touchscreen pinyin keys, scored counter increase and exact visible-candidate Editable commit; no phone latency claim\n");finish(Activity.RESULT_OK,result);return;}
            if(voiceOnly){voiceAcceptance();dumpHostLifecycle();result.putString("stream","PASS ZapIME voice UI: responsive cancel during paused editor IPC; actual emulator microphone preview/stop/retry without automatic insertion, long-space entry, cursor/focus/hide cancellation and unchanged independent Editable; empty_result_insert_checked="+voiceEmptyInsertVerified+"\n");finish(Activity.RESULT_OK,result);return;}
            Intent intent=new Intent(); intent.setClassName("org.zapime.android.test","org.zapime.android.test.ProbeActivity"); intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK); getContext().startActivity(intent);
            click("probe-normal"); waitFor("⚡ 闪电 · 离线");awaitServedConnectionCommand(0);screenshot("keyboard.png");toolsRestartAcceptance();
            for(char c:"ni".toCharArray())click(String.valueOf(c));
            if(Build.VERSION.SDK_INT>=30)restartComposition();
            for(char c:"hao".toCharArray())click(String.valueOf(c));
            waitFor("你好",true);screenshot("candidates.png");chooseCandidate("你好","你好","pinyin_commit");
            if(Build.VERSION.SDK_INT>=30)rejectChangedRestartContext();
            click("中/英"); for(char c:"qwe".toCharArray())click(String.valueOf(c)); requireEditor("你好qwe","english_append");
            click("⌫"); requireEditor("你好qw","backspace");
            click("⇧");click("a");requireEditor("你好qwA","shift_uppercase");click("⌫");
            click("123");click("1");click("2");click("3");requireEditor("你好qw123","number_panel");screenshot("numbers.png");click("⌫");click("⌫");click("⌫");click("返回");requireEditor("你好qw","number_return");
            click("probe-password"); waitFor("隐私输入 · 不学习"); click("a"); click("b");
            click("probe-normal"); waitFor("⚡ 闪电 · 离线");
            for(char c:"nihao".toCharArray())click(String.valueOf(c));chooseCandidate("你好","你好qw你好","focus_return");ensureToolsOpen("symbols_tools");touchImeOnce(stableImeTarget("符号","symbols_entry",true),"symbols_entry");click("？");requireEditor("你好qw你好？","symbol_panel");click("⌫");click("返回");requireEditor("你好qw你好","symbol_return");
            stage="saved_shortcut_ui";click("probe-open-settings",true);reveal("个人资料 · 离线管理与备份");screenshot("home.png");click("个人资料 · 离线管理与备份");
            setText("personal-code","wx");setText("personal-text","ZapIME test snippet");click("保存到本机");waitFor("wx\nZapIME test snippet");screenshot("personal.png");
            stage="shortcut_focus_return";intent.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK);getContext().startActivity(intent);click("probe-normal");waitFor("⚡ 闪电 · 离线");click("w");click("x");click("空格");requireEditor("ZapIME test snippet","saved_shortcut");
            stage="restart_selection";runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setSelection(0,a.normal.length());((android.view.inputmethod.InputMethodManager)a.getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(a.normal);});Thread.sleep(300);waitFor("⚡ 闪电 · 离线");requireEditor("ZapIME test snippet","restart_preserves_selected_text");runOnMainSync(()->{ProbeActivity a=ProbeActivity.current.get();a.normal.setSelection(a.normal.length());});
            stage="nine_key";click("切换九键");waitFor("九键 6",true);click("九键 6");click("九键 4");click("九键读音 ni");click("九键 4");click("九键 2");click("九键 6");waitFor("你好",true);requireEditor("ZapIME test snippetni'hao","t9_reading_in_editor");screenshot("nine-key.png");chooseCandidate("你好","ZapIME test snippet你好","nine_key_commit");
            click("九键 6");click("⌫");requireEditor("ZapIME test snippet你好","nine_key_backspace");
            click("中/英");click("q");requireEditor("ZapIME test snippet你好q","nine_to_english");click("⌫");click("中/英");waitFor("九键 9",true);click("九键 9");click("九键 9");click("空格");requireEditor("ZapIME test snippet你好ZapIME test snippet","nine_key_shortcut");
            click("123");click("1");requireEditor("ZapIME test snippet你好ZapIME test snippet1","nine_numeric_literal");click("⌫");click("返回");
            click("probe-password");waitFor("隐私输入 · 不学习");click("a");click("probe-normal");waitFor("⚡ 闪电 · 离线");waitFor("九键 6",true);click("切换全键");waitFor("q",true);
            appearanceAcceptance(intent);
            localDataAcceptance();
            screenshot("smoke.png");dumpHostLifecycle();result.putString("stream","PASS ZapIME native keyboard: API30+ same-editor restart continuity and changed-context rejection, offline pinyin, real commit, English, backspace, private field, focus isolation, shift, numeric/symbol panels, tools, saved shortcut UI, nine-key spelling/commit/backspace/shortcut/numeric/privacy and layout switching, QQ-reference light/dark palettes, settings, retype, rail punctuation, emoji, explicit clipboard actions, repeat/cancel/move/focus deletion, Unicode/grapheme and selected delete; local panel insert/search/pin/favorite/delete, sensitive clipboard rejection, isolated English/Chinese search and focus/restart/no-learning privacy\n"); finish(Activity.RESULT_OK,result);
        } catch(Throwable error) { if(configurationToken!=null){result.putString("stream","FAIL ZapIME configuration composition: "+error.getClass().getSimpleName()+"\n");finish(Activity.RESULT_CANCELED,result);return;}if(candidateOnly){result.putString("stream","FAIL ZapIME system IME candidate enhancement: "+error.getClass().getSimpleName()+"\n");finish(Activity.RESULT_CANCELED,result);return;}dumpHierarchy();try{screenshot("smoke.png");}catch(Exception ignored){}dumpCiState();result.putString("stream","FAIL ZapIME native keyboard at "+stage+": "+error.getClass().getSimpleName()+": "+error.getMessage()+"\n"); finish(Activity.RESULT_CANCELED,result); }
    }
}
