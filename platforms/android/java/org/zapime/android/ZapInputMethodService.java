// SPDX-License-Identifier: GPL-3.0-only
// Restart marker-loss handoff adapted from MSIME contributors, pinned
// 97d652a49cabb0887355b84186af2aa9032d3814; modified 2026-10-23.
// See third_party/NOTICE.txt and docs/LICENSE_AUDIT.md.
package org.zapime.android;
import android.inputmethodservice.InputMethodService;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.View;
import android.view.inputmethod.*;
import android.widget.*;
import android.graphics.Color;
import android.content.Intent;
import android.content.Context;
import android.view.Gravity;
import android.content.res.ColorStateList;
import android.graphics.drawable.RippleDrawable;
import java.io.*;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.*;

public final class ZapInputMethodService extends InputMethodService {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final ExecutorService reader = Executors.newSingleThreadExecutor();
    private volatile int dataQuerySerial;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final KeyboardTouch touches=new KeyboardTouch(this,main);
    private KeyboardTheme theme;
    private long handle, searchHandle, generation;
    private File editorWorkspace;
    private final Runnable workspaceChanged = this::workspaceChanged;
    private final AccountWorkspace.DataListener synced = this::refreshOpenPanel;
    private void refreshOpenPanel(File root) {
        if (ready && !privateSession && dataPanel != null && "data".equals(layer)
                && root.equals(editorWorkspace) && root.equals(AccountWorkspace.activeRoot(this))) {
            dataPanel.load();
        }
    }
    private LocalDataPanel dataPanel;
    private String dataKind="all", searchQuery="", searchBefore="";
    private boolean searchActive, searchReady, searchClosing, searchChinese=true;
    private TextView searchLabel;
    private int epoch;
    private boolean chinese = true, shift, sensitive, privateSession, ready, nineKey;
    private TextView status;
    private LinearLayout candidates, body, readingRail;
    private JSONArray readingChoices=new JSONArray();
    private String layer="letters";
    private String preedit = "";
    private final SelectionEchoTracker selectionEcho=new SelectionEchoTracker();
    private final CandidateRankingContext rankingContext=new CandidateRankingContext();
    private CandidateRankingWorker rankingWorker;
    private Runnable pendingRanking;
    private volatile long rankingInputRevision;
    private volatile long rankedInputRevision=-1;
    private boolean rankingEnabled=true,rankingEligible,rankingContextEligible,rankingVisible;
    private String rankingState="idle",firstCandidateId;
    private long shownCompositionRevision=-1;
    private JSONObject latestCandidateView;
    private int rankedSnapshots,rankingSubmitted;
    // Diagnostic counters only: never include candidate text or editor context.
    private int railBuilds,railRebinds,railRebindSkips;
    // No provider or enable control yet: the default session retains no text.
    private final EnglishLearningSession learning=new EnglishLearningSession();
    private String editorPackage;
    private EditorInfo editorInfoIdentity;
    private InputConnection editorConnection;
    private String editorAfterSnapshot,configurationContext;
    private static final class RestartTicket {
        final VerifiedRestart gate;final int epoch;final InputConnection connection;final EditorInfo info;
        Runnable timeout;boolean markerRestoring;VerifiedRestart.Release release;
        RestartTicket(VerifiedRestart gate,int epoch,InputConnection connection,EditorInfo info){this.gate=gate;this.epoch=epoch;this.connection=connection;this.info=info;}
    }
    private RestartTicket verifiedRestart,restoringRestart;
    private final VerifiedRestart.Visibility restartVisibility=new VerifiedRestart.Visibility();
    private int editorField,editorType,editorOptions;
    private Runnable pendingMarkerLoss;
    private static final class InputReply {final int epoch,units;final JSONObject value;final String fallback;final EnglishLearningSession.Ticket learningTicket;InputReply(int epoch,JSONObject value,String fallback,int units,EnglishLearningSession.Ticket learningTicket){this.epoch=epoch;this.value=value;this.fallback=fallback;this.units=units;this.learningTicket=learningTicket;}}
    private final java.util.ArrayDeque<InputReply> inputReplies=new java.util.ArrayDeque<>();
    private int replyUnits;
    private String restartDecision="none";
    private int inputStarts,inputRestarts,inputLifecycle;
    private final CompositionTrace compositionTrace=new CompositionTrace();
    private void traceComposition(CompositionTrace.Event event){compositionTrace.note(event,epoch,android.os.SystemClock.uptimeMillis());}
    private void traceReplyEpoch(CompositionTrace.ReplyPath path,int active){compositionTrace.noteRejectedEpoch(path,active,epoch,android.os.SystemClock.uptimeMillis());}
    private final java.util.ArrayDeque<String> panelEvents=new java.util.ArrayDeque<>();
    private void notePanel(String code){if(panelEvents.size()==16)panelEvents.removeFirst();panelEvents.addLast(android.os.SystemClock.uptimeMillis()+":"+code);}
    private VoiceCapture voice;
    private int voiceTicket,selectionVersion,voiceSelection,voiceCursor=-1,selectionStart=-1,selectionEnd=-1;
    private VoiceCommitTransaction voiceCommit;
    private InputConnection voiceTarget;
    private String voiceBefore,voiceAfter,voiceState="",voiceText="",voiceRawText="",voiceConciseText="";
    private boolean voiceUseConcise;
    private TextView voiceLabel,voicePreview;
    private ScrollView voiceScroll;
    private Button voiceStop,voiceInsert,voiceToggle;
    private boolean voiceBack;
    private int dp(int n) { return (int)(n * getResources().getDisplayMetrics().density); }

    @Override public void onCreate() {
        super.onCreate();
        AccountWorkspace.setChangeListener(workspaceChanged);
        AccountWorkspace.observeData(synced);
    }

    private void workspaceChanged() {
        File selected = AccountWorkspace.activeRoot(this);
        if (selected.equals(editorWorkspace)) return;
        EditorInfo info = getCurrentInputEditorInfo();
        InputConnection connection = getCurrentInputConnection();
        final int lifecycle=inputLifecycle;
        boolean current = info != null && info == editorInfoIdentity && connection != null && connection == editorConnection;
        cancelVerifiedRestart("fresh_workspace",false);
        invalidateRanking(true,false);
        rankingContext.suspend();
        cancelMarkerLoss();
        learning.suspend();
        cancelVoice(false);
        touches.cancel();
        if(current && selectionEcho.ownedCompositionEnd(preedit.length())>=0 && !preedit.isEmpty())
            connection.finishComposingText();
        if(lifecycle!=inputLifecycle) return;
        latestCandidateView=null;firstCandidateId=null;shownCompositionRevision=-1;
        inputReplies.clear();replyUnits=0;selectionEcho.invalidate();
        ++epoch;++dataQuerySerial;ready=false;preedit="";generation=0;
        dataPanel=null;searchActive=false;searchReady=false;searchClosing=false;
        if(current && info == getCurrentInputEditorInfo() && connection == getCurrentInputConnection()) {
            rebuildCore(info,false,selected);
        } else {
            editorWorkspace=null;
            worker.execute(()->{closeSearchCore();if(handle!=0){NativeCore.close(handle);handle=0;}});
        }
    }

    @Override public View onCreateInputView() {
        final boolean keepTools=canKeepTools(getCurrentInputEditorInfo());
        notePanel(keepTools?"view_keep_tools":"view_letters");
        learning.suspend();cancelVoice(false);touches.cancel();theme=KeyboardTheme.load(this);
        getWindow().getWindow().setNavigationBarColor(theme.deck);
        View decor=getWindow().getWindow().getDecorView();int flags=decor.getSystemUiVisibility();decor.setSystemUiVisibility(theme.dark?flags&~View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR:flags|View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        ++railBuilds;
        LinearLayout panel=Ui.column(this);panel.setPadding(dp(2),0,dp(2),dp(6));panel.setBackgroundColor(theme.deck);
        if(android.os.Build.VERSION.SDK_INT>=30){
            panel.setOnApplyWindowInsetsListener((view,insets)->{
                android.graphics.Insets bars=insets.getInsets(android.view.WindowInsets.Type.navigationBars());
                view.setPadding(dp(2)+bars.left,0,dp(2)+bars.right,Math.max(dp(6),bars.bottom));
                return insets;
            });
        }
        status=Ui.text(this,"",12,theme.muted);status.setGravity(Gravity.CENTER_VERTICAL);status.setBackgroundColor(theme.toolbar);status.setSingleLine(true);status.setEllipsize(android.text.TextUtils.TruncateAt.START);status.setPadding(dp(12),0,0,0);panel.addView(status,new LinearLayout.LayoutParams(-1,dp(22)));
        HorizontalScrollView scroll=new HorizontalScrollView(this);scroll.setFillViewport(true);scroll.setHorizontalScrollBarEnabled(false);scroll.setBackgroundColor(theme.toolbar);candidates=new LinearLayout(this);candidates.setGravity(Gravity.CENTER_VERTICAL);scroll.addView(candidates,new android.widget.FrameLayout.LayoutParams(-1,-1));panel.addView(scroll,new LinearLayout.LayoutParams(-1,dp(46)));
        nineKey=getSharedPreferences("keyboard",MODE_PRIVATE).getBoolean("nine_key",false);
        body=Ui.column(this);body.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);panel.addView(body);layer=keepTools?"tools":"letters";renderKeys();refreshStatus();idleToolbar();return panel;
    }
    private void refreshTheme() {
        if(body!=null&&theme.dark!=KeyboardTheme.load(this).dark){setInputView(onCreateInputView());try{send(new JSONObject().put("op","view"),null);}catch(JSONException ignored){}}
    }
    @Override public void onStartInputView(EditorInfo info,boolean restarting){
        super.onStartInputView(info,restarting);
        if(!privateSession && !restarting) BackgroundSyncJob.keyboardShown(getApplicationContext());
        refreshTheme();learning.beginEditor(EnglishLearningEligibility.allows(info,privateSession));resumeRanking(info);rebindCandidateRail(info);
    }
    /** Draw only a proven cached view after Android replaces our InputView. Never edit the app or core. */
    private void rebindCandidateRail(EditorInfo info) {
        JSONObject saved=latestCandidateView;
        if(info==null||info!=editorInfoIdentity||getCurrentInputConnection()!=editorConnection
                ||verifiedRestart!=null||restoringRestart!=null||pendingMarkerLoss!=null||!ready
                ||!sameEditor(info)||privateSession||!chinese||searchActive||searchClosing
                ||candidates==null||preedit.isEmpty()||saved==null
                ||!preedit.equals(NineKeyDisplay.composition(saved))||saved.optLong("generation",-1)!=generation
                ||saved.optJSONArray("candidates")==null) { ++railRebindSkips;return; }
        // renderResult changes only the IME view. Generation and exact preedit
        // match the current core reply; never replay a selection or text commit.
        renderResult(saved);++railRebinds;
    }
    @Override public void onConfigurationChanged(android.content.res.Configuration config){
        final String before=rankingContext.text();
        cancelVerifiedRestart("fresh_configuration_changed",true);invalidateRanking(true,false);learning.suspend();cancelVoice(true);touches.cancel();
        configurationContext=before;
        try{super.onConfigurationChanged(config);}finally{configurationContext=null;}
        refreshTheme();
    }
    @Override public void onFinishInputView(boolean finishingInput){cancelVerifiedRestart("fresh_hidden",true);suspendRanking();learning.suspend();cancelVoice(true);touches.cancel();super.onFinishInputView(finishingInput);}
    @Override public void onWindowShown(){restartVisibility.shown();super.onWindowShown();}
    @Override public void onWindowHidden(){restartVisibility.hidden();cancelVerifiedRestart("fresh_hidden",true);suspendRanking();learning.suspend();cancelVoice(true);touches.cancel();super.onWindowHidden();}
    @Override public void onUpdateSelection(int oldStart,int oldEnd,int start,int end,int candidatesStart,int candidatesEnd){
        super.onUpdateSelection(oldStart,oldEnd,start,end,candidatesStart,candidatesEnd);
        cancelMarkerLoss();
        if(verifiedRestart!=null||(restoringRestart!=null&&restoringRestart.markerRestoring)){updateVerifiedSelection(oldStart,oldEnd,start,end,candidatesStart,candidatesEnd);return;}
        // Some editors remove the marker before delivering restartInput. Keep
        // the exact owned range briefly so the new connection can verify it.
        if(candidatesStart==-1&&candidatesEnd==-1&&ready&&!privateSession&&!searchActive&&!preedit.isEmpty()
                &&selectionEcho.matchesRestartComposition(start,end,preedit.length())){
            invalidateRanking(true,false);
            learning.invalidate();
            traceComposition(CompositionTrace.Event.MARKER_WAIT);
            pendingMarkerLoss=()->{pendingMarkerLoss=null;traceComposition(CompositionTrace.Event.MARKER_APPLIED);updateSelectionState(oldStart,oldEnd,start,end,candidatesStart,candidatesEnd);drainInputReplies();};
            main.postDelayed(pendingMarkerLoss,100);return;
        }
        updateSelectionState(oldStart,oldEnd,start,end,candidatesStart,candidatesEnd);drainInputReplies();
    }
    private void cancelMarkerLoss(){if(pendingMarkerLoss!=null)main.removeCallbacks(pendingMarkerLoss);pendingMarkerLoss=null;}
    private void finishMarkerLoss(){Runnable pending=pendingMarkerLoss;cancelMarkerLoss();if(pending!=null){traceComposition(CompositionTrace.Event.MARKER_SETTLED_BEFORE_INPUT);pending.run();}}
    private void updateSelectionState(int oldStart,int oldEnd,int start,int end,int composingStart,int composingEnd){
        boolean duplicate=selectionEcho.matchesCurrentSelection(start,end,composingStart,composingEnd);
        boolean ownEcho=selectionEcho.acknowledge(start,end,composingStart,composingEnd);
        if(restoringRestart!=null&&!restoringRestart.markerRestoring&&!ownEcho&&!duplicate){
            selectionStart=start;selectionEnd=end;if(oldStart!=start||oldEnd!=end)++selectionVersion;
            cancelVerifiedRestart("fresh_selection_changed",true);return;
        }
        traceComposition(ownEcho?CompositionTrace.Event.SELECTION_ECHO:CompositionTrace.Event.SELECTION_EXTERNAL);
        if(!ownEcho)learning.invalidate();
        if(!ownEcho||(start==0&&end==0&&composingStart<0&&composingEnd<0)){
            // A cleared editor is a message boundary even if an old zero-length
            // selection echo happens to have the same numeric coordinates.
            invalidateRanking(true,false);rankingContext.rebase(rankingContextEligible&&rankingVisible&&!searchActive,start,end);
        }
        selectionStart=start;selectionEnd=end;
        if(oldStart!=start||oldEnd!=end){++selectionVersion;if(voiceTarget!=null)cancelVoice(true);}
        if(!ownEcho&&ready&&!privateSession&&!searchActive&&!preedit.isEmpty()
                &&!selectionEcho.matchesRestartComposition(start,end,preedit.length()))abandonComposition();
    }
    private void abandonComposition(){
        cancelVerifiedRestart("fresh_abandoned",false);
        traceComposition(CompositionTrace.Event.ABANDON_COMPOSITION);
        // The App owns the changed range now. Finish its marker in place,
        // reset the decoder, and never replace the new text/selection.
        invalidateRanking(true,false);learning.invalidate();cancelMarkerLoss();inputReplies.clear();replyUnits=0;touches.cancel();selectionEcho.invalidate();final int active=++epoch;
        preedit="";readingChoices=new JSONArray();renderReadingRail();idleToolbar();refreshStatus();
        InputConnection connection=getCurrentInputConnection();if(connection!=null)connection.finishComposingText();
        worker.execute(()->{try{if(handle==0)return;JSONObject reset=new JSONObject(NativeCore.request(handle,new JSONObject().put("op","reset").toString()));if(reset.has("error"))throw new IOException();
            main.post(()->{if(epoch!=active)return;generation=reset.optLong("generation");renderResult(reset);});
        }catch(Exception error){main.post(()->{if(epoch==active){ready=false;if(status!=null)status.setText("输入位置已变化，请重新打开键盘");}});}});
    }
    @Override public void dump(java.io.FileDescriptor fd,java.io.PrintWriter writer,String[] args){
        super.dump(fd,writer,args);
        writer.println("ZapIME lifecycle: starts="+inputStarts+" restarts="+inputRestarts+" decision="+restartDecision+" pendingMarkerLoss="+(pendingMarkerLoss!=null)+" heldReplies="+inputReplies.size());
        writer.println("ZapIME panel events (uptime-ms:fixed-code): "+panelEvents);
        writer.println("ZapIME composition trace (seq@uptime-ms:fixed-code:epoch): "+compositionTrace.snapshot());
        writer.println("ZapIME candidate ranking: enabled="+rankingEnabled+" eligible="+rankingEligible+" state="+rankingState+" scored="+rankedSnapshots+" inputRevision="+rankingInputRevision+" appliedRevision="+rankedInputRevision);
        writer.println("ZapIME candidate requests: submitted="+rankingSubmitted);
        writer.println("ZapIME candidate rail: builds="+railBuilds+" rebinds="+railRebinds+" skipped="+railRebindSkips
                +" available="+(latestCandidateView!=null)+" rows="+(candidates==null?-1:candidates.getChildCount())
                +" pendingProof="+(verifiedRestart!=null)+" restoring="+(restoringRestart!=null)+" inputVisible="+rankingVisible);
        // Counts/reason codes only. No input, context, package, key or token.
    }
    private void bind(Button button,Runnable action,boolean repeat){touches.bind(button,()->{if(!holdRestartAction(action,1,false))action.run();},repeat,()->getCurrentInputConnection()!=null);}
    private Button key(String label,String action,boolean special) {
        String hint="",icon="";
        if(action.startsWith("t9-")){hint=action.substring(3);label=new String[]{"","","ABC","DEF","GHI","JKL","MNO","PQRS","TUV","WXYZ"}[Integer.parseInt(hint)];}
        if(action.equals("分词")){hint="1";label="分词";}
        if(action.equals("符"))label="符号";
        if(action.equals("⌫"))icon="back";if(action.equals("⇧"))icon="shift";if(action.equals("↵"))icon="enter";if(action.equals("表情"))icon="emoji";if(action.equals("空格")&&chinese&&nineKey&&layer.equals("letters")&&!searchActive)icon="voice-space";
        Button b=new KeyCap(this,label,hint,icon,special,theme);b.setContentDescription(action.startsWith("t9-")?"九键 "+hint:action);
        if(action.equals("⇧")&&shift)b.setBackground(Ui.shape(this,theme.accent,7));
        bind(b,()->press(action),action.equals("⌫"));if(action.equals("空格")&&!searchActive){b.setOnLongClickListener(v->{startVoice();return true;});}return b;
    }
    private void place(LinearLayout row,Button key,float weight,int height){LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,dp(height),weight);p.setMargins(dp(2),dp(3),dp(2),dp(3));row.addView(key,p);}
    private void nineKeys() {
        LinearLayout upper=new LinearLayout(this);upper.setBaselineAligned(false);upper.setPadding(dp(2),dp(3),dp(2),0);
        ScrollView railScroll=new ScrollView(this);railScroll.setFillViewport(true);railScroll.setVerticalScrollBarEnabled(false);railScroll.setBackground(Ui.shape(this,theme.key,7));LinearLayout.LayoutParams rp=new LinearLayout.LayoutParams(0,dp(180),.82f);rp.setMargins(dp(2),dp(3),dp(2),dp(3));upper.addView(railScroll,rp);
        readingRail=Ui.column(this);railScroll.addView(readingRail);renderReadingRail();
        LinearLayout grid=Ui.column(this);upper.addView(grid,new LinearLayout.LayoutParams(0,dp(186),3.3f));
        String[][] actions={{"分词","t9-2","t9-3"},{"t9-4","t9-5","t9-6"},{"t9-7","t9-8","t9-9"}};
        for(String[] rowActions:actions){LinearLayout row=new LinearLayout(this);row.setBaselineAligned(false);for(String action:rowActions)place(row,key("",action,false),1,56);grid.addView(row,new LinearLayout.LayoutParams(-1,dp(62)));}
        LinearLayout right=Ui.column(this);upper.addView(right,new LinearLayout.LayoutParams(0,dp(186),.82f));for(String action:new String[]{"⌫","重输","表情"}){Button b=key(action,action,true);LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,dp(56));lp.setMargins(dp(2),dp(3),dp(2),dp(3));right.addView(b,lp);}body.addView(upper);
        LinearLayout bottom=new LinearLayout(this);bottom.setBaselineAligned(false);bottom.setPadding(dp(2),0,dp(2),0);for(String action:new String[]{"符","中/英","空格","123","↵"})place(bottom,key(action,action,!action.equals("空格")),action.equals("空格")?1.5f:.85f,48);body.addView(bottom,new LinearLayout.LayoutParams(-1,dp(54)));
    }
    private void renderReadingRail() {
        if(readingRail==null)return;readingRail.removeAllViews();
        if(readingChoices.length()>0){final long shownGeneration=generation,shownComposition=shownCompositionRevision;
            for(int i=0;i<readingChoices.length();i++){final int index=i;String spelling=readingChoices.optString(i);Button b=Ui.button(this,spelling,theme.key,false);b.setTextColor(theme.ink);b.setPadding(0,0,0,0);b.setTextSize(16);b.setSingleLine(true);b.setAutoSizeTextTypeUniformWithConfiguration(10,16,1,android.util.TypedValue.COMPLEX_UNIT_SP);b.setContentDescription("九键读音 "+spelling);readingRail.addView(b,new LinearLayout.LayoutParams(-1,dp(45)));bind(b,()->{try{JSONObject choice=new JSONObject().put("op","nine_spelling").put("index",index).put("generation",shownGeneration);if(shownComposition>=0)choice.put("composition_revision",shownComposition);send(choice,null);}catch(JSONException ignored){}},false);}
        }else{String[] punctuation={"，","。","？","！"};for(int i=0;i<punctuation.length;i++){String text=punctuation[i];Button b=key(text,text,false);b.setElevation(0);b.setBackground(new RippleDrawable(ColorStateList.valueOf(theme.ripple),Ui.shape(this,theme.key,7),null));readingRail.addView(b,new LinearLayout.LayoutParams(-1,dp(i<3?44:45)));if(i<3){View line=new View(this);line.setBackgroundColor(theme.stroke);LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,dp(1));lp.setMargins(dp(8),0,dp(8),0);readingRail.addView(line,lp);}}}
    }
    private void addRow(String keys,int indent) {
        boolean currentChinese=searchActive?searchChinese:chinese;
        LinearLayout row=new LinearLayout(this);row.setBaselineAligned(false);row.setGravity(Gravity.CENTER_VERTICAL);row.setPadding(dp(indent),0,dp(indent),0);
        for(String action:keys.split(" ")) {
            String label=action.equals("空格")?(currentChinese?"拼音 · 空格":"English"):action.equals("中/英")?(currentChinese?"中/英":"英/中"):action.equals("返回")?"ABC":action;
            if(action.startsWith("t9-")){int digit=Integer.parseInt(action.substring(3));label=new String[]{"","","ABC","DEF","GHI","JKL","MNO","PQRS","TUV","WXYZ"}[digit]+"\n"+digit;}
            if(action.equals("分词"))label="分词\n’";
            if(action.equals("空格")&&chinese&&nineKey&&layer.equals("letters")&&!searchActive)label="空格";
            if(action.length()==1&&Character.isLetter(action.charAt(0)))label=shift?action.toUpperCase(java.util.Locale.ROOT):action;
            boolean special=action.equals("⇧")||action.equals("⌫")||action.equals("↵")||action.equals("123")||action.equals("中/英")||action.equals("返回");
            Button b=key(label,action,special);if(action.startsWith("t9-")){b.setTextSize(17);b.setIncludeFontPadding(false);b.setGravity(Gravity.CENTER);b.setContentDescription("九键 "+action.substring(3));}float weight=chinese&&nineKey&&layer.equals("letters")&&!searchActive?1:action.equals("空格")?3.5f:action.equals("中/英")?1.6f:action.equals("123")?1.4f:action.equals("↵")?1.5f:layer.equals("letters")&&(action.equals("⇧")||action.equals("⌫"))?1.3f:1;
            LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,dp(46),weight);p.setMargins(dp(2),dp(3),dp(2),dp(3));row.addView(b,p);
        }body.addView(row,new LinearLayout.LayoutParams(-1,dp(52)));
    }
    private void renderKeys() {
        if(body==null)return;touches.cancel();readingRail=null;body.removeAllViews();
        searchLabel=null;
        if(layer.equals("voice")){buildVoicePanel();return;}
        if(layer.equals("data")){buildDataPanel();return;}
        if(searchActive){LinearLayout queryBar=new LinearLayout(this);queryBar.setGravity(Gravity.CENTER_VERTICAL);searchLabel=Ui.text(this,"",15,theme.ink);searchLabel.setSingleLine(true);searchLabel.setEllipsize(android.text.TextUtils.TruncateAt.END);searchLabel.setContentDescription("资料搜索内容");searchLabel.setPadding(dp(12),0,dp(8),0);queryBar.addView(searchLabel,new LinearLayout.LayoutParams(0,dp(44),1));for(boolean keep:new boolean[]{true,false}){Button control=Ui.button(this,keep?"完成":"取消",theme.special,false);control.setTextColor(theme.ink);control.setTextSize(13);control.setPadding(0,0,0,0);control.setContentDescription(keep?"完成搜索":"取消搜索");queryBar.addView(control,new LinearLayout.LayoutParams(dp(48),dp(44)));bind(control,()->finishDataSearch(keep),false);}body.addView(queryBar);refreshSearchLabel();}
        body.post(()->body.sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED));
        if(layer.equals("tools")) {
            LinearLayout tiles=new LinearLayout(this);tiles.setPadding(dp(8),dp(14),dp(8),0);
            String[] labels={"个人资料","离线语音","符号","输入设置"};String[] icons={"book","mic","keys","settings"};
            for(int i=0;i<labels.length;i++){final int index=i;Button b=Ui.button(this,labels[i],theme.key,false);b.setTextColor(theme.ink);b.setTextSize(13);b.setPadding(0,dp(16),0,dp(10));b.setCompoundDrawablesRelativeWithIntrinsicBounds(null,Ui.icon(this,icons[i],theme.accent),null,null);b.setCompoundDrawablePadding(dp(10));LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,dp(88),1);p.setMargins(dp(4),0,dp(4),0);tiles.addView(b,p);bind(b,()->{if(index==0)open(PersonalDataActivity.class);if(index==1)startVoice();if(index==2){layer="symbols";renderKeys();}if(index==3)open(KeyboardSettingsActivity.class);},false);}
            body.addView(tiles);TextView note=Ui.text(this,"资料保存在本机 · 长按候选可置顶",12,theme.muted);note.setGravity(Gravity.CENTER);body.addView(note,new LinearLayout.LayoutParams(-1,dp(46)));
            Button back=Ui.button(this,"返回键盘",theme.special,false);back.setTextColor(theme.ink);back.setContentDescription("返回键盘");back.setOnClickListener(v->{notePanel("tools_return");layer="letters";renderKeys();});LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(-1,dp(44));p.setMargins(dp(12),dp(8),dp(12),dp(8));body.addView(back,p);return;
        }
        if(layer.equals("emoji")){addRow("😀 😂 😊 😍 🥰 😎",2);addRow("👍 👏 🙏 💪 ❤️ 🎉",2);addRow("😭 😅 🤔 🙃 ✨ ✅",2);addRow("返回 ， 。 空格 ⌫ ↵",2);return;}
        if(layer.equals("edit")){addRow("← ↑ ↓ →",4);addRow("全选 复制 剪切 粘贴",4);addRow("， 。 ⌫ ↵",4);addRow("返回 空格",4);return;}
        if(layer.equals("numbers")){addRow("1 2 3 ⌫",20);addRow("4 5 6 +",20);addRow("7 8 9 -",20);addRow("返回 0 . ↵",20);return;}
        if(layer.equals("symbols")){addRow("， 。 ？ ！ ： ；",4);addRow("（ ） 【 】 《 》",4);addRow("@ # % & / ⌫",4);addRow("返回 ' , 空格 . ↵",4);return;}
        if(chinese&&nineKey&&!searchActive){nineKeys();return;}
        addRow("q w e r t y u i o p",0);addRow("a s d f g h j k l",14);addRow("⇧ z x c v b n m ⌫",0);addRow("123 中/英 , 空格 . ↵",0);
    }
    private void open(Class<?> activity){if(holdRestartAction(()->open(activity),1,false))return;startActivity(new Intent(this,activity).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));}
    private void idleToolbar(){
        firstCandidateId=null;
        if(candidates==null)return;candidates.removeAllViews();
        if(layer.equals("voice")){TextView hint=Ui.text(this,"离线语音 · 确认后插入",14,theme.muted);hint.setPadding(dp(12),0,0,0);hint.setGravity(Gravity.CENTER_VERTICAL);candidates.addView(hint,new LinearLayout.LayoutParams(0,dp(46),1));Button hide=Ui.button(this,"",theme.toolbar,false);hide.setContentDescription("收起语音键盘");hide.setCompoundDrawablesRelativeWithIntrinsicBounds(null,Ui.icon(this,"hide",theme.ink),null,null);candidates.addView(hide,new LinearLayout.LayoutParams(dp(52),dp(46)));bind(hide,()->{cancelVoice(true);requestHideSelf(0);},false);return;}
        if(searchActive){TextView hint=Ui.text(this,searchChinese?"中文搜索 · 仅本机":"English 搜索 · 仅本机",13,theme.muted);hint.setPadding(dp(12),0,0,0);hint.setGravity(Gravity.CENTER_VERTICAL);candidates.addView(hint,new LinearLayout.LayoutParams(0,dp(46),1));Button clear=Ui.button(this,"清空搜索",theme.toolbar,false);clear.setTextColor(theme.ink);clear.setTextSize(14);clear.setContentDescription("清空搜索");candidates.addView(clear,new LinearLayout.LayoutParams(dp(90),dp(46)));bind(clear,()->clearDataSearch(),false);return;}
        String[] labels={"工具","表情",nineKey?"切换全键":"切换九键","光标编辑","本机资料面板","收起键盘"};String[] icons={"bolt","emoji","keys","cursor","clipboard","hide"};
        for(int i=0;i<labels.length;i++){final int index=i;Button b=new KeyCap(this,"","",icons[i],false,theme,true);b.setContentDescription(labels[i]);candidates.addView(b,new LinearLayout.LayoutParams(0,dp(46),1));bind(b,()->{if(index==0){learning.invalidate();layer=layer.equals("tools")?"letters":"tools";notePanel(layer.equals("tools")?"tools_open":"tools_toggle_close");renderKeys();}if(index==1){layer="emoji";renderKeys();}if(index==2)switchKeyboard();if(index==3){learning.invalidate();layer="edit";renderKeys();}if(index==4)openDataPanel();if(index==5)requestHideSelf(0);},false);}
    }
    private void switchKeyboard(){if(holdRestartAction(this::switchKeyboard,1,false))return;if(sensitive||!ready)return;command("CommitRaw",null);nineKey=!nineKey;getSharedPreferences("keyboard",MODE_PRIVATE).edit().putBoolean("nine_key",nineKey).apply();chinese=true;shift=false;layer="letters";syncLayout();renderKeys();idleToolbar();}
    private void syncLayout(){try{send(new JSONObject().put("op","layout").put("name",chinese&&nineKey&&!searchActive?"nine_key":"qwerty"),null);}catch(JSONException ignored){}}
    private boolean holdRestartAction(Runnable action,int units,boolean reply){
        RestartTicket ticket=verifiedRestart;
        if(ticket==null){
            if(restoringRestart==null)return false;
            RestartTicket restoring=restoringRestart;
            if(reply||restoring.release==null||!restoring.release.holdNewOperation(action,units))cancelVerifiedRestart(reply?"fresh_late_reply":"fresh_queue_limit",true);
            return true;
        }
        if(!ticket.gate.hold(reply,action,units))cancelVerifiedRestart("fresh_queue_limit",true);
        return true;
    }
    private void deliverOldRestartAction(int active,Runnable action){
        if(epoch!=active)return;
        if(!holdRestartAction(()->{if(epoch==active)action.run();},1,true))action.run();
    }
    private boolean sameRestartEditor(RestartTicket ticket){
        return epoch==ticket.epoch&&getCurrentInputConnection()==ticket.connection&&getCurrentInputEditorInfo()==ticket.info
                &&editorInfoIdentity==ticket.info&&editorConnection==ticket.connection&&sameEditor(ticket.info)
                &&EnglishLearningEligibility.allows(ticket.info,privateSession);
    }
    private boolean restartScope(RestartTicket ticket){
        return restartVisibility.visible()&&sameRestartEditor(ticket)&&ready&&!searchActive&&!searchClosing&&chinese
                &&preedit.equals(ticket.gate.expected.preedit)
                &&selectionEcho.ownedCompositionEnd(preedit.length())==ticket.gate.expected.end
                &&selectionVersion==ticket.gate.selectionVersion;
    }
    private boolean reusePendingRestart(EditorInfo info){
        final RestartTicket ticket=verifiedRestart;
        // Keep the ticket/budget, but the observed notification invalidates an
        // older proof even if its physical read returned before its callback.
        // A consumed/restoring ticket may already be inside a setter or drain
        // and must continue to use the existing invalidation path instead.
        if(ticket==null||restoringRestart!=null||info!=ticket.info
                ||!ticket.gate.pending()||ticket.gate.expired()||privateSession
                ||!layer.equals("letters")||pendingMarkerLoss!=null||!inputReplies.isEmpty()
                ||!restartScope(ticket)||!ticket.gate.restartNotification())return false;
        restartDecision="fresh_pending_reused";
        traceComposition(CompositionTrace.Event.RESTART_FRESH_REUSED);
        if(!ticket.gate.readPending())requestVerifiedRestartRead(ticket);
        return true;
    }
    private void requestVerifiedRestartRead(RestartTicket ticket){
        if(verifiedRestart!=ticket)return;
        if(ticket.gate.expired()||!restartScope(ticket)){cancelVerifiedRestart("fresh_invalidated",true);return;}
        final int generation=ticket.gate.generation();
        if(!VerifiedRestart.submit(ticket.gate,()->RestartConnectionSnapshot.read(ticket.connection,ticket.gate.expected),task->main.post(task),valid->{
            if(verifiedRestart!=ticket)return;
            if(ticket.gate.expired()||!restartScope(ticket)){cancelVerifiedRestart("fresh_invalidated",true);return;}
            if(!ticket.gate.currentGeneration(generation)){
                // The old physical call has really returned. One bounded
                // follow-up may now prove the newest observed notification.
                requestVerifiedRestartRead(ticket);return;
            }
            if(!valid){cancelVerifiedRestart("fresh_mismatch",true);return;}
            ticket.gate.proof(generation);completeVerifiedRestart(ticket);
        }))cancelVerifiedRestart("fresh_read_unavailable",true);
    }
    private boolean beginVerifiedRestart(EditorInfo info,String before){
        InputConnection connection=getCurrentInputConnection();
        if(android.os.Build.VERSION.SDK_INT<31||!restartVisibility.visible()||!ready||!chinese||privateSession||searchActive||searchClosing
                ||!layer.equals("letters")||preedit.isEmpty()||preedit.length()>128||pendingMarkerLoss!=null||!inputReplies.isEmpty()
                ||!sameEditor(info)||info!=editorInfoIdentity||connection==null||connection!=editorConnection
                ||!EnglishLearningEligibility.allows(info,privateSession)||editorAfterSnapshot==null
                ||!(restartDecision.equals("selection_not_owned")||restartDecision.equals("initial_context_mismatch")))return false;
        int end=selectionEcho.ownedCompositionEnd(preedit.length());if(end<0)return false;
        final VerifiedRestart.Expected expected;
        try{expected=new VerifiedRestart.Expected(preedit,before,editorAfterSnapshot,end);}catch(IllegalArgumentException invalid){return false;}
        final RestartTicket ticket=new RestartTicket(new VerifiedRestart(expected,selectionVersion),epoch,connection,info);
        verifiedRestart=ticket;restartDecision="fresh_pending";traceComposition(CompositionTrace.Event.RESTART_FRESH_BEGIN);
        ticket.timeout=()->{if(verifiedRestart==ticket)cancelVerifiedRestart("fresh_timeout",true);};
        main.postDelayed(ticket.timeout,VerifiedRestart.BUDGET_MS);
        // All work already submitted to the engine must post its old replies
        // before this barrier. Those replies drain before any new held action.
        worker.execute(()->main.post(()->{if(verifiedRestart==ticket){ticket.gate.barrier();completeVerifiedRestart(ticket);}}));
        requestVerifiedRestartRead(ticket);
        return true;
    }
    private void updateVerifiedSelection(int oldStart,int oldEnd,int start,int end,int composingStart,int composingEnd){
        RestartTicket ticket=verifiedRestart!=null?verifiedRestart:restoringRestart;if(ticket==null)return;
        boolean own=selectionEcho.acknowledge(start,end,composingStart,composingEnd);
        boolean exact=start==end&&end==ticket.gate.expected.end&&composingStart==ticket.gate.expected.start()&&composingEnd==end;
        traceComposition(own?CompositionTrace.Event.SELECTION_ECHO:CompositionTrace.Event.SELECTION_EXTERNAL);
        selectionStart=start;selectionEnd=end;
        if(oldStart!=start||oldEnd!=end)++selectionVersion;
        if(!own&&!exact){cancelVerifiedRestart("fresh_selection_changed",true);return;}
        // Only a previously predicted echo or the exact still-owned range may
        // advance this handshake's version. Voice's independent guard is unchanged.
        ticket.gate.selectionVersion=selectionVersion;
    }
    private void restartPrompt(){if(status!=null){status.setText("输入位置无法核对，请重新输入");status.setContentDescription("输入位置无法核对，请重新输入");}}
    private void cancelVerifiedRestart(String reason,boolean abandon){
        RestartTicket ticket=verifiedRestart!=null?verifiedRestart:restoringRestart;if(ticket==null)return;
        verifiedRestart=null;restoringRestart=null;main.removeCallbacks(ticket.timeout);ticket.gate.reject();
        traceComposition(CompositionTrace.Event.RESTART_FRESH_REJECTED);restartDecision=reason;
        if(abandon&&epoch==ticket.epoch&&getCurrentInputConnection()==ticket.connection
                &&getCurrentInputEditorInfo()==ticket.info&&sameEditor(ticket.info)&&EnglishLearningEligibility.allows(ticket.info,privateSession)){
            try{abandonComposition();}catch(RuntimeException unavailable){ready=false;}restartDecision=reason;
            restartPrompt();
        }
    }
    private void completeVerifiedRestart(RestartTicket ticket){
        if(verifiedRestart!=ticket)return;
        if(ticket.gate.expired()||!restartScope(ticket)){cancelVerifiedRestart("fresh_invalidated",true);return;}
        if(!ticket.gate.ready())return;
        VerifiedRestart.Release release=ticket.gate.consume();if(release==null)return;
        verifiedRestart=null;restoringRestart=ticket;ticket.release=release;ticket.markerRestoring=true;main.removeCallbacks(ticket.timeout);
        boolean restored=false,began=false;
        try{began=ticket.connection.beginBatchEdit();if(began&&restoringRestart==ticket&&restartScope(ticket))restored=ticket.connection.setComposingRegion(ticket.gate.expected.start(),ticket.gate.expected.end);}
        catch(RuntimeException unavailable){restored=false;}
        finally{if(began)try{ticket.connection.endBatchEdit();}catch(RuntimeException unavailable){restored=false;}}
        // The setter can synchronously reenter focus/restart/finish callbacks.
        // The consumed ticket cannot be replayed or update a newer editor.
        if(!restored||restoringRestart!=ticket||!restartScope(ticket)){
            if(restoringRestart==ticket)cancelVerifiedRestart("fresh_region_rejected",true);return;
        }
        ticket.markerRestoring=false;restartDecision="fresh_verified";selectionStart=ticket.gate.expected.end;selectionEnd=selectionStart;
        traceComposition(CompositionTrace.Event.RESTART_FRESH_VALIDATED);
        beginRankingEditor(ticket.info,false);rankingContext.begin(rankingContextEligible,ticket.gate.expected.before,selectionStart,selectionEnd);
        if(!release.drainReplies(()->restoringRestart==ticket&&sameRestartEditor(ticket)))return;
        if(restoringRestart!=ticket)return;
        restoringRestart=null;
        for(Runnable operation:release.operations()){
            if(!sameRestartEditor(ticket))return;
            if(!holdRestartAction(operation,1,false))operation.run();
        }
        // A configuration-driven InputView recreation can leave the status/preedit
        // intact while showing only raw pinyin, even after the owned region is
        // freshly proved. Restore candidates by view binding, not by resending
        // keys, mutating the editor or replaying a stale model result.
        if(sameRestartEditor(ticket))rebindCandidateRail(ticket.info);
        if(sameRestartEditor(ticket)&&latestCandidateView!=null)scheduleRanking(latestCandidateView);
        refreshStatus();
    }
    private enum RestartRetention { REJECTED, RETAINED, INVALIDATED }
    private RestartRetention rejectRestart(String reason){restartDecision=reason;return RestartRetention.REJECTED;}
    private boolean inputStartCurrent(int active,int starts,int lifecycle,InputConnection connection,EditorInfo info){
        return epoch==active&&inputStarts==starts&&inputLifecycle==lifecycle
                &&getCurrentInputConnection()==connection&&getCurrentInputEditorInfo()==info;
    }
    private boolean restoreRestartRegion(InputConnection connection,int start,int end,java.util.function.BooleanSupplier current){
        boolean batchCalled=false,restored=false;
        try{
            if(!current.getAsBoolean())return false;
            connection.beginBatchEdit();batchCalled=true;
            if(!current.getAsBoolean())return false;
            restored=connection.setComposingRegion(start,end);
            if(!current.getAsBoolean())return false;
        }catch(RuntimeException unavailable){return false;}
        finally{
            // Always balance the original connection's completed begin call;
            // this cleanup cannot authorize writes or metadata in a newer frame.
            if(batchCalled)try{connection.endBatchEdit();}catch(RuntimeException unavailable){restored=false;}
        }
        return restored&&current.getAsBoolean();
    }
    private boolean sameEditor(EditorInfo info){return info!=null&&editorPackage!=null&&editorPackage.equals(info.packageName)&&editorField==info.fieldId&&editorType==info.inputType&&editorOptions==info.imeOptions;}
    private boolean canKeepTools(EditorInfo info){return layer.equals("tools")&&preedit.isEmpty()&&!privateSession&&!searchActive&&!searchClosing&&sameEditor(info);}
    private RestartRetention retainRestartedComposition(EditorInfo info) {
        if(android.os.Build.VERSION.SDK_INT<30)return rejectRestart("api_before_30");
        if(!ready||!chinese||privateSession||searchActive||searchClosing)return rejectRestart("inactive_or_private");
        if(preedit.isEmpty()||preedit.length()>128)return rejectRestart("no_bounded_composition");
        if(!sameEditor(info))return rejectRestart("editor_changed");
        if(!selectionEcho.matchesRestartComposition(info.initialSelStart,info.initialSelEnd,preedit.length()))return rejectRestart("selection_not_owned");
        // Preserve the original snapshot/owned-range admission before any setter.
        if(!InitialContext.matches(info,preedit))return rejectRestart("initial_context_mismatch");
        final InputConnection connection=getCurrentInputConnection();
        if(connection==null)return rejectRestart("region_rejected");
        final int active=epoch,starts=inputStarts,lifecycle=inputLifecycle,caret=info.initialSelEnd;
        final String expectedPreedit=preedit;
        final java.util.function.BooleanSupplier current=()->inputStartCurrent(active,starts,lifecycle,connection,info)
                &&ready&&chinese&&!privateSession&&!searchActive&&!searchClosing&&sameEditor(info)
                &&expectedPreedit.equals(preedit)&&pendingMarkerLoss==null
                &&selectionEcho.matchesRestartComposition(caret,caret,expectedPreedit.length());
        if(!restoreRestartRegion(connection,caret-expectedPreedit.length(),caret,current)){
            if(!current.getAsBoolean())return RestartRetention.INVALIDATED;
            return rejectRestart("region_rejected");
        }
        if(!current.getAsBoolean())return RestartRetention.INVALIDATED;
        selectionStart=caret;selectionEnd=caret;
        restartDecision="retained";traceComposition(CompositionTrace.Event.INPUT_RETAINED);refreshStatus();drainInputReplies();
        // Drained replies may legitimately advance preedit/owned range. Their
        // writes still must not authorize the old frame after lifecycle reentry.
        return inputStartCurrent(active,starts,lifecycle,connection,info)&&ready&&chinese&&!privateSession
                &&!searchActive&&!searchClosing&&sameEditor(info)?RestartRetention.RETAINED:RestartRetention.INVALIDATED;
    }
    private static final class InitialContext {
        static boolean matches(EditorInfo info,String text){CharSequence before=info.getInitialTextBeforeCursor(text.length(),0);return before!=null&&text.contentEquals(before);}
        static String after(EditorInfo info){CharSequence after=info.getInitialTextAfterCursor(VerifiedRestart.MAX_AFTER,0);return after==null||after.length()>VerifiedRestart.MAX_AFTER?null:after.toString();}
        static String rankingBefore(EditorInfo info){CharSequence before=info.getInitialTextBeforeCursor(CandidateRankingContext.MAX_INITIAL_UNITS,0);return before==null||before.length()>CandidateRankingContext.MAX_INITIAL_UNITS?null:before.toString();}
    }
    @Override public void onStartInput(EditorInfo info, boolean restarting) {
        final int startingLifecycle=++inputLifecycle;
        final File workspace=AccountWorkspace.activeRoot(this);
        final boolean retain=restarting&&workspace.equals(editorWorkspace);
        final InputConnection startingConnection=getCurrentInputConnection();
        final String trustedBefore=configurationContext==null?rankingContext.text():configurationContext;
        traceComposition(restarting?CompositionTrace.Event.INPUT_RESTART:CompositionTrace.Event.INPUT_NEW);
        final boolean keepTools=retain&&canKeepTools(info);
        notePanel(restarting?"input_restart":"input_new");if(keepTools)notePanel("restart_keep_tools");
        learning.beginEditor(false);cancelVoice(false);touches.cancel();
        ++inputStarts;if(restarting)++inputRestarts;else restartDecision="new_editor";
        if(inputLifecycle!=startingLifecycle||getCurrentInputConnection()!=startingConnection
                ||getCurrentInputEditorInfo()!=info)return;
        if(retain&&reusePendingRestart(info)){
            // Keep the barrier, held replies/actions and original deadline.
            // Only a newest-generation proof may release them; physical reads
            // are serial and bounded, never restarted on the input thread.
            super.onStartInput(info,restarting);return;
        }
        RestartTicket priorRestart=verifiedRestart!=null?verifiedRestart:restoringRestart;
        if(retain&&priorRestart!=null&&epoch==priorRestart.epoch&&info==priorRestart.info
                &&getCurrentInputConnection()==priorRestart.connection&&sameEditor(info)&&EnglishLearningEligibility.allows(info,privateSession)){
            // A second same-editor restart cannot silently consume held keys
            // and report a successful ordinary retain. Explicitly retire this
            // attempt, preserve App text and ask for re-entry; no empty layout.
            cancelVerifiedRestart("fresh_superseded",true);super.onStartInput(info,restarting);
            if(inputLifecycle!=startingLifecycle||getCurrentInputConnection()!=startingConnection
                    ||getCurrentInputEditorInfo()!=info)return;
            beginRankingEditor(info,false);restartDecision="fresh_superseded";
            restartPrompt();return;
        }
        cancelVerifiedRestart("fresh_superseded",false);
        invalidateRanking(true,false);rankingContext.suspend();rankingVisible=false;
        cancelMarkerLoss();super.onStartInput(info,restarting);
        if(inputLifecycle!=startingLifecycle||getCurrentInputConnection()!=startingConnection
                ||getCurrentInputEditorInfo()!=info)return;
        // Ordinary restart frame begins: invalidation must not fall through to
        // fresh verification or rebuild using an older EditorInfo.
        final int resumeEpoch=epoch,resumeStarts=inputStarts;
        final InputConnection resumeConnection=getCurrentInputConnection();
        final RestartRetention retained=retain?retainRestartedComposition(info):RestartRetention.REJECTED;
        if(retained==RestartRetention.INVALIDATED
                ||!inputStartCurrent(resumeEpoch,resumeStarts,startingLifecycle,resumeConnection,info))return;
        if(retained==RestartRetention.RETAINED){editorInfoIdentity=info;editorConnection=resumeConnection;beginRankingEditor(info,false);configureRanking();return;}
        // Ordinary restart frame ends.
        if(retain&&beginVerifiedRestart(info,trustedBefore))return;
        rebuildCore(info,keepTools,workspace);
    }

    private void rebuildCore(EditorInfo info,boolean keepTools,File workspace) {
        editorWorkspace=workspace;
        latestCandidateView=null;firstCandidateId=null;shownCompositionRevision=-1;
        inputReplies.clear();replyUnits=0;
        editorPackage=info.packageName;editorField=info.fieldId;editorType=info.inputType;editorOptions=info.imeOptions;
        editorInfoIdentity=info;editorConnection=getCurrentInputConnection();editorAfterSnapshot=null;
        selectionEcho.reset(info.initialSelStart,info.initialSelEnd);
        ++dataQuerySerial;searchActive=false;searchReady=false;searchClosing=false;searchQuery="";dataPanel=null; final int active = ++epoch; ready = false; preedit=""; generation=0;
        traceComposition(CompositionTrace.Event.INPUT_REBUILT);
        int variation = info.inputType & InputType.TYPE_MASK_VARIATION;
        selectionStart=info.initialSelStart;selectionEnd=info.initialSelEnd;
        int type = info.inputType & InputType.TYPE_MASK_CLASS;
        sensitive = variation == InputType.TYPE_TEXT_VARIATION_PASSWORD || variation == InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD || variation == InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD || type == InputType.TYPE_CLASS_NUMBER || type == InputType.TYPE_CLASS_PHONE;
        privateSession = sensitive || (info.imeOptions & EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING) != 0;
        if(android.os.Build.VERSION.SDK_INT>=30&&EnglishLearningEligibility.allows(info,privateSession))try{editorAfterSnapshot=InitialContext.after(info);}catch(RuntimeException ignored){}
        beginRankingEditor(info,true);
        chinese = !sensitive;nineKey=getSharedPreferences("keyboard",MODE_PRIVATE).getBoolean("nine_key",false); shift=false;layer=keepTools?"tools":"letters";readingChoices=new JSONArray();renderKeys();
        final boolean privateMode = privateSession;
        final boolean useNine=chinese&&nineKey;
        final boolean enhance=rankingEligible;
        refreshStatus();idleToolbar();
        worker.execute(() -> {
            closeSearchCore();if(handle!=0) { NativeCore.close(handle); handle=0; }
            try {
                ResourceInstaller.prepare(this,workspace);
                handle=NativeCore.open(workspace.getAbsolutePath(), privateMode);
                final boolean success = handle!=0;
                if(success)NativeCore.request(handle,new JSONObject().put("op","candidate_ranking").put("enabled",enhance).toString());
                final JSONObject initial=success?new JSONObject(NativeCore.request(handle,new JSONObject().put("op","layout").put("name",useNine?"nine_key":"qwerty").toString())):null;
                main.post(() -> { if(epoch==active) { ready=success;if(initial!=null)apply(initial,null,null); refreshStatus(); } });
            } catch (Exception | LinkageError error) {
                main.post(() -> { if(epoch==active && status!=null)status.setText("词库准备失败 · 可使用英文，请重新打开键盘"); });
            }
        });
    }
    private void refreshStatus() {
        if(status==null)return;
        if(searchActive){status.setText(preedit.isEmpty()?(searchReady?"搜索资料 · 本机":"正在准备搜索键盘…"):"搜索："+preedit);status.setContentDescription(searchReady?"搜索资料 · 本机":"正在准备搜索键盘…");status.setTextColor(theme.accent);return;}
        String state=privateSession?"隐私输入 · 不学习":ready?(chinese?"⚡ 闪电 · 离线":"⚡ ZapIME · English"):"正在准备离线词库…";
        status.setContentDescription(preedit.isEmpty()?state:preedit);
        status.setTextSize(preedit.isEmpty()?12:15);
        status.setText(preedit.isEmpty()?(privateSession?"隐私输入 · 不学习":ready?(chinese?(nineKey?"九键拼音":"全键拼音"):"English")+(rankingEligible&&rankingState.equals("unavailable")?"  ·  基础候选":""):"正在准备离线词库…"):preedit);
        status.setTextColor(preedit.isEmpty()?theme.muted:theme.accent);
    }
    private void beginRankingEditor(EditorInfo info,boolean initialSnapshot) {
        rankingEnabled=CandidateRankingPreferences.enabled(this);
        rankingEligible=rankingEnabled&&CandidateRankingPreferences.eligible(info,privateSession);
        rankingContextEligible=rankingEligible&&EnglishLearningEligibility.allows(info,privateSession);
        String before=null;
        if(initialSnapshot&&rankingContextEligible&&info.initialSelStart>=0
                &&info.initialSelStart==info.initialSelEnd&&android.os.Build.VERSION.SDK_INT>=30){
            try{before=InitialContext.rankingBefore(info);}catch(RuntimeException unavailable){before=null;}
        }
        rankingContext.begin(rankingContextEligible,before,info.initialSelStart,info.initialSelEnd);
        rankingState=!rankingEnabled?"disabled":rankingEligible?"idle":"excluded";
        if(!rankingEligible&&rankingWorker!=null)rankingWorker.invalidate(true,true);
    }
    private void resumeRanking(EditorInfo info) {
        rankingVisible=true;
        boolean enabled=CandidateRankingPreferences.enabled(this);
        boolean eligible=enabled&&CandidateRankingPreferences.eligible(info,privateSession);
        boolean changed=enabled!=rankingEnabled||eligible!=rankingEligible;
        if(changed){invalidateRanking(true,!eligible);beginRankingEditor(info,false);configureRanking();}
        if(!rankingContext.active())rankingContext.rebase(rankingContextEligible&&!searchActive,selectionStart,selectionEnd);
        if(latestCandidateView!=null)scheduleRanking(latestCandidateView);
        refreshStatus();
    }
    private void configureRanking() {
        if(!ready||searchActive||searchClosing)return;
        try{send(new JSONObject().put("op","candidate_ranking").put("enabled",rankingEligible),null);}catch(JSONException ignored){}
    }
    private void invalidateRanking(boolean clearContext,boolean releaseModel) {
        ++rankingInputRevision;
        if(pendingRanking!=null)main.removeCallbacks(pendingRanking);
        pendingRanking=null;
        if(clearContext)rankingContext.clear();
        if(rankingWorker!=null)rankingWorker.invalidate(clearContext,releaseModel);
    }
    private void suspendRanking() {
        rankingVisible=false;
        invalidateRanking(true,true);
        rankingContext.suspend();
    }
    private boolean canRank() {
        return verifiedRestart==null&&restoringRestart==null&&rankingVisible&&rankingEligible&&rankingContext.hasContext()&&ready&&chinese&&!privateSession&&!searchActive&&!searchClosing
                &&layer.equals("letters")&&!preedit.isEmpty()&&getCurrentInputConnection()!=null;
    }
    private void scheduleRanking(JSONObject view) {
        if(!canRank()||pendingMarkerLoss!=null||!inputReplies.isEmpty())return;
        JSONObject ranking=view.optJSONObject("ranking");
        if(ranking==null||!ranking.optBoolean("enabled")||ranking.optBoolean("applied"))return;
        JSONArray rows=ranking.optJSONArray("candidates");
        if(rows==null||rows.length()<2||rows.length()>32)return;
        final String[] ids=new String[rows.length()],texts=new String[rows.length()];
        for(int i=0;i<rows.length();++i){JSONObject row=rows.optJSONObject(i);if(row==null)return;ids[i]=row.optString("id",null);texts[i]=row.optString("text",null);}
        if(pendingRanking!=null)main.removeCallbacks(pendingRanking);
        final int active=epoch;
        final long inputRevision=rankingInputRevision,candidateGeneration=view.optLong("generation",-1),contextVersion=rankingContext.version();
        final String context=rankingContext.text();
        pendingRanking=()->{
            pendingRanking=null;
            if(!canRank()||epoch!=active||rankingInputRevision!=inputRevision||generation!=candidateGeneration
                    ||rankingContext.version()!=contextVersion||touches.isActive()||pendingMarkerLoss!=null)return;
            try{
                CandidateRankingWorker.Request request=new CandidateRankingWorker.Request(active,candidateGeneration,inputRevision,contextVersion,context,ids,texts,400);
                if(rankingWorker==null)rankingWorker=new CandidateRankingWorker(new NativeCandidateRankingBackend(this),task->main.post(task),this::rankingCompleted);
                ++rankingSubmitted;
                rankingWorker.submit(request);
            }catch(IllegalArgumentException unavailable){rankingState="unavailable";}
        };
        // The local list is already visible. This bounded pause coalesces typing
        // without placing model work, file I/O or remote editor reads on it.
        main.postDelayed(pendingRanking,80);
    }
    private void rankingCompleted(CandidateRankingWorker.Request request,String[] orderedIds,String state) {
        if(request.expired()||!canRank()||request.epoch!=epoch||request.inputRevision!=rankingInputRevision
                ||request.contextVersion!=rankingContext.version()||request.generation!=generation)return;
        rankingState=state;
        if(orderedIds==null||touches.isActive()||pendingMarkerLoss!=null||!inputReplies.isEmpty())return;
        final String encoded;
        try{encoded=new JSONObject().put("op","candidate_rank").put("generation",request.generation)
                .put("ids",new JSONArray(orderedIds)).put("model",CandidateModelCatalog.MODEL_ID).toString();}
        catch(JSONException invalid){return;}
        worker.execute(()->{
            // Only the original input owner mutates the core. New main-thread
            // input invalidates this token before its operation enters the queue.
            if(request.expired()||request.inputRevision!=rankingInputRevision||handle==0)return;
            try{
                JSONObject result=new JSONObject(NativeCore.request(handle,encoded));
                main.post(()->publishRanking(request,result));
            }catch(Exception|LinkageError unavailable){main.post(()->{if(request.epoch==epoch&&request.inputRevision==rankingInputRevision)rankingState="unavailable";});}
        });
    }
    private void publishRanking(CandidateRankingWorker.Request request,JSONObject result) {
        // A touch/marker handoff can begin while the core owner applies the
        // permutation. Do not detach the still-visible button in that interval.
        // Its original ID+composition revision remains valid across pure ranks.
        if(touches.isActive()||pendingMarkerLoss!=null||!inputReplies.isEmpty())return;
        if(request.expired()||!canRank()||request.epoch!=epoch||request.inputRevision!=rankingInputRevision
                ||request.contextVersion!=rankingContext.version()||request.generation!=generation
                ||result.has("error")||!result.isNull("commit"))return;
        rankedInputRevision=request.inputRevision;
        ++rankedSnapshots;
        generation=result.optLong("generation");
        // Display-only: never rewrite marked text or submit a commit here.
        renderResult(result);
    }
    private void send(JSONObject request, String fallback) {
        if(verifiedRestart!=null||restoringRestart!=null){
            String encoded=request.toString();
            holdRestartAction(()->{try{send(new JSONObject(encoded),fallback);}catch(JSONException ignored){}},encoded.length()+(fallback==null?0:fallback.length()),false);return;
        }
        finishMarkerLoss();
        final int active=epoch;final boolean toSearch=searchActive;
        final String op=request.optString("op"),name=request.optString("name");
        invalidateRanking(op.equals("reset")||(op.equals("command")&&(name.equals("Backspace")||name.equals("Cancel"))),false);
        if(!toSearch&&firstCandidateId!=null&&(op.equals("key")||(op.equals("command")&&name.equals("CommitCandidate")))){
            try{request.put("first_candidate_id",firstCandidateId).put("composition_revision",shownCompositionRevision);}catch(JSONException ignored){}
        }
        if(op.equals("reset")||(op.equals("command")&&(name.equals("Backspace")||name.equals("Cancel"))))learning.invalidate();
        final EnglishLearningSession.Ticket learningTicket=(op.equals("key")||op.equals("select")||(op.equals("command")&&(name.equals("CommitRaw")||name.equals("CommitCandidate"))))?captureLearning():null;
        if(!ready||searchClosing||(toSearch&&!searchReady))return;
        worker.execute(() -> {
            long target=toSearch?searchHandle:handle;if(target==0)return;
            try {
                JSONObject result=new JSONObject(NativeCore.request(target,request.toString()));
                main.post(() -> {traceReplyEpoch(CompositionTrace.ReplyPath.INPUT,active); if(epoch==active){if(toSearch)applySearch(result,fallback);else deliverInputReply(active,result,fallback,learningTicket);} });
            } catch (Exception error) { main.post(() -> { if(epoch==active){learning.invalidate();if(status!=null)status.setText("输入会话错误 · 请重新打开键盘");} }); }
        });
    }
    private void deliverInputReply(int active,JSONObject value,String fallback,EnglishLearningSession.Ticket learningTicket){
        if(epoch!=active){traceComposition(CompositionTrace.Event.REPLY_STALE);return;}
        if(verifiedRestart!=null||restoringRestart!=null){
            holdRestartAction(()->{if(epoch==active)apply(value,fallback,learningTicket);},value.toString().length()+(fallback==null?0:fallback.length()),true);return;
        }
        if(pendingMarkerLoss==null&&inputReplies.isEmpty()){traceComposition(CompositionTrace.Event.REPLY_APPLY);apply(value,fallback,learningTicket);return;}
        // Retain ordered worker replies during the short marker handoff, never
        // write them into an unverified range or let later replies overtake.
        String encoded=value.toString();int units=encoded==null?65537:encoded.length()+(fallback==null?0:fallback.length());
        if(inputReplies.size()>=64||units>65536-replyUnits){traceComposition(CompositionTrace.Event.REPLY_OVERFLOW);abandonComposition();if(status!=null)status.setText("输入位置已变化，请重新输入");return;}
        traceComposition(CompositionTrace.Event.REPLY_HELD);
        inputReplies.addLast(new InputReply(active,value,fallback,units,learningTicket));replyUnits+=units;drainInputReplies();
    }
    private void drainInputReplies(){
        while(pendingMarkerLoss==null&&!inputReplies.isEmpty()){
            InputReply reply=inputReplies.removeFirst();replyUnits-=reply.units;
            if(epoch==reply.epoch){traceComposition(CompositionTrace.Event.REPLY_APPLY);apply(reply.value,reply.fallback,reply.learningTicket);}else traceComposition(CompositionTrace.Event.REPLY_STALE);
        }
    }
    private boolean applicationCurrent(int active,int starts,InputConnection original){
        return epoch==active&&inputStarts==starts&&getCurrentInputConnection()==original
                &&(getCurrentInputEditorInfo()==null||sameEditor(getCurrentInputEditorInfo()));
    }
    private void apply(JSONObject value, String fallback,EnglishLearningSession.Ticket learningTicket) {
        if(value.has("error")){traceComposition(CompositionTrace.Event.APPLY_ERROR); learning.invalidate();if(status!=null)status.setText("操作未完成，请在个人资料中检查候选规则。"); return; }
        InputConnection connection=getCurrentInputConnection(); if(connection==null){traceComposition(CompositionTrace.Event.APPLY_NO_CONNECTION);learning.invalidate();return;}
        generation=value.optLong("generation");
        final String previousPreedit=preedit;final int applicationEpoch=epoch,applicationStarts=inputStarts;
        connection.beginBatchEdit();
        try {
        if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
        boolean wroteText=!value.isNull("commit");
        if(wroteText){traceComposition(CompositionTrace.Event.APPLY_COMMIT);trackCoreCommit(connection,value,learningTicket);}
        if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
        if(!value.optBoolean("handled") && fallback!=null) {
            if(fallback.equals("⌫")) delete(connection);
            else if(fallback.equals("↵"))enter(connection);
            else {trackCommit(connection,fallback,learningTicket);wroteText=true;}
        }
        if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
        preedit=NineKeyDisplay.composition(value);
        if(!preedit.isEmpty()){traceComposition(CompositionTrace.Event.APPLY_PREEDIT);trackCompose(connection,preedit);}
        else {
            // Empty layout/view replies must not replace an editor selection.
            // Only clear a composition that this IME actually owns and cancelled.
            if(!wroteText&&!previousPreedit.isEmpty()){traceComposition(CompositionTrace.Event.APPLY_CLEAR_OWNED);trackCompose(connection,"");}
            if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
            traceComposition(wroteText?CompositionTrace.Event.APPLY_FINISH_AFTER_COMMIT:CompositionTrace.Event.APPLY_FINISH_EMPTY);
            boolean finished=connection.finishComposingText();
            if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
            if(finished)selectionEcho.finish();else {invalidateRanking(true,false);learning.invalidate();selectionEcho.invalidate();}
            selectionEcho.expect();
        }
        } finally { connection.endBatchEdit(); }
        if(!applicationCurrent(applicationEpoch,applicationStarts,connection))return;
        refreshStatus();
        renderResult(value);
        scheduleRanking(value);
    }
    private EnglishLearningSession.Ticket captureLearning(){
        return !privateSession&&!searchActive&&(layer.equals("letters")||layer.equals("symbols")||layer.equals("numbers")||layer.equals("emoji"))?learning.capture():null;
    }
    private void trackCoreCommit(InputConnection connection,JSONObject result,EnglishLearningSession.Ticket ticket){
        // Only a current core reply with explicit engine provenance is eligible.
        // Personal candidate extensions share select/CommitCandidate operations,
        // so the request name alone cannot distinguish saved text from typing.
        Object source=result.opt("commit_source");
        boolean typed=source instanceof String&&source.equals("engine");
        trackCommit(connection,result.optString("commit"),typed?ticket:null,typed);
    }
    private void trackCommit(InputConnection connection,String text,EnglishLearningSession.Ticket ticket){
        trackCommit(connection,text,ticket,true);
    }
    private void trackCommit(InputConnection connection,String text,EnglishLearningSession.Ticket ticket,boolean typed){
        final int active=epoch,starts=inputStarts;final InputConnection original=getCurrentInputConnection();final long contextVersion=rankingContext.version();
        boolean accepted=false;
        try{accepted=connection.commitText(text,1);}
        finally{
            if(applicationCurrent(active,starts,original)){
                if(accepted)selectionEcho.commit(text.length());else selectionEcho.invalidate();selectionEcho.expect();
                if(ticket==null)learning.invalidate();else learning.committed(ticket,text,accepted,android.os.SystemClock.uptimeMillis());
                if(connection==original&&contextVersion==rankingContext.version()){
                    invalidateRanking(false,false);rankingContext.committed(text,accepted,typed&&!privateSession&&!searchActive);
                }
            }
        }
    }
    private void trackCompose(InputConnection connection,String text){
        final int active=epoch,starts=inputStarts;final InputConnection original=getCurrentInputConnection();
        boolean accepted=connection.setComposingText(text,1);
        if(!applicationCurrent(active,starts,original))return;
        if(accepted)selectionEcho.compose(text.length());else {invalidateRanking(true,false);learning.invalidate();selectionEcho.invalidate();}selectionEcho.expect();
    }
    private void renderResult(JSONObject value){
        latestCandidateView=value;firstCandidateId=null;shownCompositionRevision=value.optLong("composition_revision",-1);
        // Readings replace the punctuation rail; all key hit targets stay fixed.
        JSONArray choices=value.optJSONArray("spellings");readingChoices=preedit.isEmpty()||choices==null?new JSONArray():choices;renderReadingRail();
        if(candidates==null)return; candidates.removeAllViews(); JSONArray words=value.optJSONArray("candidates"); if(preedit.isEmpty()){idleToolbar();return;}if(words==null)return;
        final long shownGeneration=generation,shownComposition=shownCompositionRevision;
        JSONArray ids=value.optJSONArray("candidate_ids");
        if(ids!=null&&ids.length()==words.length()&&words.length()>0)firstCandidateId=ids.optString(0,null);
        for(int i=0;i<words.length();i++) { final int index=i;final String candidateId=ids!=null&&ids.length()==words.length()?ids.optString(i,null):null; Button b=Ui.button(this,words.optString(i),theme.toolbar,false);b.setTextSize(20);b.setSingleLine(true);if(i==0)b.setTypeface(android.graphics.Typeface.create("sans-serif-medium",0));b.setTextColor(i==0?theme.accent:theme.ink);b.setPadding(dp(13),0,dp(13),0);candidates.addView(b,new LinearLayout.LayoutParams(-2,dp(44))); bind(b,() -> { try { JSONObject selection=new JSONObject().put("op","select").put("index",index).put("generation",shownGeneration);if(candidateId!=null&&shownComposition>=0)selection.put("id",candidateId).put("composition_revision",shownComposition);send(selection,null); } catch(JSONException ignored) {} },false); b.setOnLongClickListener(v -> { if(privateSession||searchActive)return false; try { JSONObject pin=new JSONObject().put("op","personal_pin").put("index",index).put("generation",shownGeneration);if(candidateId!=null&&shownComposition>=0)pin.put("id",candidateId).put("composition_revision",shownComposition);send(pin,null); return true; } catch(JSONException ignored) { return false; } }); }
    }
    private void press(String key) {
        if(holdRestartAction(()->press(key),key.length(),false))return;
        InputConnection connection=getCurrentInputConnection(); if(connection==null)return;
        if(searchClosing||(searchActive&&!searchReady))return;
        invalidateRanking(false,false);
        final boolean toSearch=searchActive;
        boolean inputChinese=toSearch?searchChinese:chinese;
        if(toSearch&&key.equals("↵")){finishDataSearch(true);return;}
        if(key.equals("重输")){learning.invalidate();try{send(new JSONObject().put("op","reset"),null);}catch(JSONException ignored){}return;}
        if(key.equals("符")){layer="symbols";renderKeys();return;}
        if(key.equals("表情")){layer="emoji";renderKeys();return;}
        if(layer.equals("edit")&&!key.equals("返回")&&!key.equals("空格")&&!key.equals("⌫")&&!key.equals("↵")&&!key.equals("，")&&!key.equals("。")){
            invalidateRanking(true,false);learning.invalidate();final int active=epoch;command("CommitRaw",null);Runnable edit=()->{if(epoch!=active)return;InputConnection c=getCurrentInputConnection();if(c==null)return;invalidateRanking(true,false);learning.invalidate();selectionEcho.invalidate();
                int code=key.equals("←")?21:key.equals("→")?22:key.equals("↑")?19:key.equals("↓")?20:0;
                if(code!=0){c.sendKeyEvent(new android.view.KeyEvent(0,code));c.sendKeyEvent(new android.view.KeyEvent(1,code));}
                else {int id=key.equals("全选")?android.R.id.selectAll:key.equals("复制")?android.R.id.copy:key.equals("剪切")?android.R.id.cut:android.R.id.paste;if(!privateSession||id==android.R.id.paste||id==android.R.id.selectAll)c.performContextMenuAction(id);}
            };if(ready)worker.execute(()->main.post(()->deliverOldRestartAction(active,edit)));else edit.run();return;
        }
        if(key.equals("123")){layer="numbers";renderKeys();return;}
        if(key.equals("返回")){layer="letters";renderKeys();return;}
        if(key.equals("⇧")) { shift=!shift;renderKeys();return; }
        if(key.equals("中/英")) { if(sensitive)return; command("CommitRaw",null);if(toSearch)searchChinese=!searchChinese;else chinese=!chinese;shift=false;syncLayout();refreshStatus();renderKeys();return; }
        if(key.startsWith("t9-")){try{send(new JSONObject().put("op","key").put("text",key.substring(3)),null);}catch(JSONException ignored){}return;}
        if(key.equals("分词")){try{send(new JSONObject().put("op","key").put("text","'"),null);}catch(JSONException ignored){}return;}
        if(!inputChinese || key.equals("，") || key.equals("。") || key.equals("？") || key.equals("！") || (!layer.equals("letters")&&!key.equals("⌫")&&!key.equals("空格")&&!key.equals("↵")) || (shift&&key.length()==1&&Character.isLetter(key.charAt(0)))) {
            if(inputChinese)command("CommitRaw",null);
            final int active=epoch;final EnglishLearningSession.Ticket learningTicket=captureLearning();
            final String text=key.equals("空格")?" ":(shift?key.toUpperCase(java.util.Locale.ROOT):key);
            Runnable insert=() -> {
                if(epoch!=active)return;
                InputConnection current=getCurrentInputConnection(); if(current==null)return;
                if(toSearch){if(key.equals("⌫"))deleteQuery();else appendQuery(text);return;}
                if(key.equals("⌫"))delete(current);
                else if(key.equals("↵"))enter(current);
                else trackCommit(current,text,learningTicket);
            };
            // 与尚在处理的中文按键共用队列，避免切到英文后先插入新字符。
            if(ready)worker.execute(() -> main.post(()->deliverOldRestartAction(active,insert))); else insert.run();
            boolean wasShift=shift;shift=false;if(wasShift)renderKeys();return;
        }
        if(key.equals("⌫")) { command("Backspace","⌫"); return; }
        if(key.equals("空格")) { command("CommitCandidate"," "); return; }
        if(key.equals("↵")) { command("CommitRaw","↵"); return; }
        try { send(new JSONObject().put("op","key").put("text",key),key); } catch(JSONException ignored) {}
    }
    private void openDataPanel(){
        if(holdRestartAction(this::openDataPanel,1,false))return;
        if(privateSession){Toast.makeText(this,"隐私输入不读取本机资料",Toast.LENGTH_SHORT).show();return;}
        if(!ready)return;command("CommitRaw",null);learning.invalidate();layer="data";searchQuery="";dataKind="all";renderKeys();
    }
    private void buildDataPanel(){
        if(privateSession){layer="letters";renderKeys();return;}
        dataPanel=new LocalDataPanel(this,theme,new LocalDataPanel.Host(){
            public void request(JSONObject input,java.util.function.Consumer<JSONObject> done){dataRequest(input,done);}
            public void search(){startDataSearch();}
            public void capture(){captureClipboard();}
            public void close(){dataPanel=null;layer="letters";renderKeys();try{send(new JSONObject().put("op","view"),null);}catch(JSONException ignored){}}
        },dataKind,searchQuery);body.addView(dataPanel.view);dataPanel.load();
    }
    private void dataRequest(JSONObject input,java.util.function.Consumer<JSONObject> done){
        if(privateSession||!ready||!layer.equals("data"))return;final int active=epoch;final LocalDataPanel owner=dataPanel;
        final File workspace=editorWorkspace;
        if(workspace==null)return;
        if(input.optString("op").equals("personal_commit")){invalidateRanking(true,false);learning.invalidate();}
        final boolean query=input.optString("op").equals("personal_query");final int serial=query?++dataQuerySerial:0;
        (query?reader:worker).execute(()->{if(query?serial!=dataQuerySerial:handle==0)return;JSONObject result;try{result=new JSONObject(query?NativeCore.queryPersonal(workspace.getAbsolutePath(),input.toString()):NativeCore.request(handle,input.toString()));}catch(Exception error){result=new JSONObject();try{result.put("error","local_failure");}catch(JSONException ignored){}}final JSONObject value=result;
            main.post(()->{traceReplyEpoch(CompositionTrace.ReplyPath.PERSONAL,active);if(epoch!=active||privateSession||dataPanel!=owner||!layer.equals("data")||(query&&serial!=dataQuerySerial))return;if(!value.has("error")&&input.optString("op").equals("personal_commit"))deliverInputReply(active,value,null,null);done.accept(value);});});
    }
    private void captureClipboard(){
        if(privateSession||dataPanel==null||!layer.equals("data"))return;
        android.content.ClipboardManager manager=(android.content.ClipboardManager)getSystemService(CLIPBOARD_SERVICE);
        android.content.ClipData clip;
        try{clip=manager.getPrimaryClip();}catch(SecurityException error){Toast.makeText(this,"系统暂不允许读取剪贴板，请稍后重试",Toast.LENGTH_SHORT).show();return;}
        if(clip==null||clip.getItemCount()==0){Toast.makeText(this,"剪贴板没有可保存的文字",Toast.LENGTH_SHORT).show();return;}
        android.os.PersistableBundle extras=clip.getDescription().getExtras();
        if(extras!=null&&extras.getBoolean("android.content.extra.IS_SENSITIVE",false)){Toast.makeText(this,"敏感剪贴板不保存到历史",Toast.LENGTH_SHORT).show();return;}
        CharSequence text=clip.getItemAt(0).getText();
        if(text==null||text.length()==0||text.length()>65536){Toast.makeText(this,"仅支持保存不超过 64 KiB 的纯文字",Toast.LENGTH_SHORT).show();return;}
        try{JSONObject input=new JSONObject().put("op","personal_edit").put("id",java.util.UUID.randomUUID().toString()).put("operation_id",java.util.UUID.randomUUID().toString()).put("expected_revision",0).put("content",new JSONObject().put("type","clipboard").put("text",text.toString()).put("expires_at_ms",System.currentTimeMillis()+7L*86400000).put("pinned",false));final LocalDataPanel owner=dataPanel;dataRequest(input,result->{if(!result.has("error")){Toast.makeText(this,"已保存到本机，7 天后过期；长期保留请转为收藏",Toast.LENGTH_LONG).show();owner.captured();}else Toast.makeText(this,"保存未完成，请检查文字长度",Toast.LENGTH_SHORT).show();});}catch(JSONException ignored){}
    }
    private void startDataSearch(){
        if(holdRestartAction(this::startDataSearch,1,false))return;
        if(privateSession||!ready||dataPanel==null||editorWorkspace==null)return;final File workspace=editorWorkspace;dataKind=dataPanel.kind;searchQuery=dataPanel.query;searchBefore=searchQuery;
        invalidateRanking(true,false);rankingContext.suspend();
        command("CommitRaw",null);learning.invalidate();searchActive=true;searchReady=false;searchClosing=false;searchChinese=true;shift=false;layer="letters";renderKeys();idleToolbar();refreshStatus();final int active=epoch;
        worker.execute(()->{closeSearchCore();try{searchHandle=NativeCore.open(workspace.getAbsolutePath(),true);if(searchHandle==0)throw new IOException();JSONObject initial=new JSONObject(NativeCore.request(searchHandle,new JSONObject().put("op","layout").put("name","qwerty").toString()));main.post(()->{if(epoch==active&&searchActive){searchReady=true;applySearch(initial,null);}});}catch(Exception|LinkageError error){main.post(()->{if(epoch==active){searchReady=false;status.setText("搜索键盘准备失败，请取消后重试");}});}});
    }
    private void closeSearchCore(){if(searchHandle!=0){NativeCore.close(searchHandle);searchHandle=0;}}
    private void finishDataSearch(boolean keep){
        if(!searchActive||searchClosing)return;
        if(searchReady)command(keep?"CommitCandidate":"Cancel",null);searchClosing=true;final int active=epoch;
        worker.execute(()->{closeSearchCore();main.post(()->{if(epoch!=active)return;if(!keep)searchQuery=searchBefore;searchActive=false;searchReady=false;searchClosing=false;rankingContext.rebase(rankingContextEligible&&rankingVisible,selectionStart,selectionEnd);preedit="";shift=false;layer="data";renderKeys();idleToolbar();refreshStatus();try{send(new JSONObject().put("op","view"),null);}catch(JSONException ignored){}});});
    }
    private void refreshSearchLabel(){if(searchLabel!=null)searchLabel.setText("查找："+searchQuery+(preedit.isEmpty()?"":"  "+preedit));}
    private void clearDataSearch(){if(!searchActive||!searchReady||searchClosing)return;command("Cancel",null);final int active=epoch;worker.execute(()->main.post(()->{if(epoch==active&&searchActive){searchQuery="";refreshSearchLabel();}}));}
    private void appendQuery(String text){if(searchQuery.codePointCount(0,searchQuery.length())+text.codePointCount(0,text.length())>128){Toast.makeText(this,"搜索最多 128 字",Toast.LENGTH_SHORT).show();return;}searchQuery+=text;refreshSearchLabel();}
    private void deleteQuery(){if(searchQuery.isEmpty())return;android.icu.text.BreakIterator chars=android.icu.text.BreakIterator.getCharacterInstance(java.util.Locale.ROOT);chars.setText(searchQuery);searchQuery=searchQuery.substring(0,Math.max(0,chars.preceding(searchQuery.length())));refreshSearchLabel();}
    private void applySearch(JSONObject value,String fallback){
        if(value.has("error")){status.setText("搜索输入未完成，请重试");return;}generation=value.optLong("generation");
        if(!value.isNull("commit"))appendQuery(value.optString("commit"));
        if(!value.optBoolean("handled")&&fallback!=null){if(fallback.equals("⌫"))deleteQuery();else appendQuery(fallback);}
        preedit=NineKeyDisplay.composition(value);refreshSearchLabel();refreshStatus();renderResult(value);
    }
    private static boolean voicePermissionGranted(Context context){return context.checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)==android.content.pm.PackageManager.PERMISSION_GRANTED;}
    private void startVoice(){
        if(holdRestartAction(this::startVoice,1,false))return;
        if(!ready||privateSession||searchActive||!preedit.isEmpty()){Toast.makeText(this,"请先完成当前输入，语音不用于隐私输入框",Toast.LENGTH_SHORT).show();return;}
        if(!voicePermissionGranted(this)){open(VoiceSettingsActivity.class);return;}
        final VoiceEngineSession engine=new VoiceEngineSession(VoiceEnginePreferences.selected(this));
        invalidateRanking(true,true);
        learning.invalidate();cancelVoice(false);voiceUseConcise=VoiceTextCleanupPreferences.enabled(this);final int ticket=voiceTicket,active=epoch;layer="voice";voiceState="loading";voiceText="";renderKeys();idleToolbar();
        // Drain already queued keyboard replies before capturing the exact editor position.
        worker.execute(()->main.post(()->{
            if(ticket!=voiceTicket||epoch!=active||!layer.equals("voice"))return;
            InputConnection target=getCurrentInputConnection();
            if(target==null||!preedit.isEmpty()||selectionStart<0||selectionStart!=selectionEnd){cancelVoice(true);return;}
            voiceTarget=target;voiceSelection=selectionVersion;voiceCursor=selectionStart;final int selected=voiceSelection;
            // Remote editor queries can wait seconds. Keep Cancel and the IME
            // main looper responsive even when the other App is not responding.
            VoiceWorker.EXECUTOR.execute(()->{
                boolean modelReady=false;
                try{
                    if(!engine.voiceKey()&&!VoiceModels.installed(this)&&VoiceModels.bundled(this))
                        VoiceModels.prepareBundled(this,Thread.currentThread()::isInterrupted);
                    modelReady=engine.available(()->VoiceModels.installed(this)||VoiceModels.recoverable(this),()->VoiceKeyModels.installed(this)||VoiceKeyModels.recoverable(this));
                }catch(Exception ignored){}
                if(!modelReady){main.post(()->{if(ticket==voiceTicket&&epoch==active&&layer.equals("voice")){cancelVoice(true);open(VoiceSettingsActivity.class);}});return;}
                String[] context=voiceContext(target);main.post(()->{
                if(ticket!=voiceTicket||epoch!=active||!layer.equals("voice"))return;
                if(context==null||target!=getCurrentInputConnection()||selected!=selectionVersion){cancelVoice(true);Toast.makeText(this,"输入位置不可用，请重试",Toast.LENGTH_SHORT).show();return;}
                voiceBefore=context[0];voiceAfter=context[1];
                voice=new VoiceCapture(this,engine,(state,text)->{
                    if(ticket!=voiceTicket||active!=epoch||!layer.equals("voice"))return;
                    if(!voicePermissionGranted(this)){cancelVoice(true);return;}
                    if(voiceCommit!=null)return;
                    if(state.equals("recording")&&voiceState.equals("decoding"))return;
                    voiceState=state;
                    if(state.equals("result")){
                        voiceRawText=text==null?"":text;
                        voiceConciseText=VoiceTextCleanup.concise(voiceRawText);
                        voiceText=voiceUseConcise?voiceConciseText:voiceRawText;
                    }else voiceText=text==null?"":text;
                    updateVoicePanel();
                });voice.start();
            });});
        }));
    }
    private void buildVoicePanel(){
        body.setPadding(0,0,0,0);
        voiceLabel=Ui.text(this,"",15,theme.accent);voiceLabel.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);voiceLabel.setPadding(dp(16),dp(10),dp(16),dp(6));body.addView(voiceLabel,new LinearLayout.LayoutParams(-1,dp(40)));
        voiceScroll=new ScrollView(this);voicePreview=Ui.text(this,"",18,theme.ink);voicePreview.setPadding(dp(16),dp(6),dp(16),dp(6));voicePreview.setContentDescription("语音识别预览");voiceScroll.addView(voicePreview);body.addView(voiceScroll,new LinearLayout.LayoutParams(-1,dp(100)));
        LinearLayout controls=new LinearLayout(this);
        Button cancel=Ui.button(this,"取消",theme.special,false);cancel.setPadding(0,0,0,0);cancel.setTextColor(theme.ink);place(controls,cancel,1,48);bind(cancel,()->cancelVoice(true),false);
        voiceStop=Ui.button(this,"停止录音",theme.special,false);voiceStop.setPadding(0,0,0,0);voiceStop.setTextColor(theme.ink);place(controls,voiceStop,1,48);bind(voiceStop,()->{if(voiceState.equals("recording")&&voice!=null){voice.stop();voiceState="decoding";updateVoicePanel();}else if(voiceTerminal())startVoice();},false);
        voiceInsert=Ui.button(this,"确认插入",theme.accent,true);voiceInsert.setPadding(0,0,0,0);place(controls,voiceInsert,1.2f,48);bind(voiceInsert,this::insertVoice,false);body.addView(controls);
        voiceToggle=Ui.button(this,"查看精简版",theme.deck,false);
        voiceToggle.setTextColor(theme.ink);
        voiceToggle.setTextSize(14);
        voiceToggle.setContentDescription("切换语音识别原文与本机精简版");
        body.addView(voiceToggle,new LinearLayout.LayoutParams(-1,dp(40)));
        bind(voiceToggle,()->{
            if(!voiceState.equals("result")||voiceCommit!=null||voiceRawText.equals(voiceConciseText))return;
            voiceUseConcise=!voiceUseConcise;
            voiceText=voiceUseConcise?voiceConciseText:voiceRawText;
            updateVoicePanel();
        },false);
        Button settings=Ui.button(this,"语音设置",theme.deck,false);settings.setTextColor(theme.muted);settings.setTextSize(12);body.addView(settings,new LinearLayout.LayoutParams(-1,dp(40)));bind(settings,()->{cancelVoice(true);open(VoiceSettingsActivity.class);},false);updateVoicePanel();
    }
    private void updateVoicePanel(){
        if(voiceLabel==null||!layer.equals("voice"))return;
        String label="正在校验并加载离线模型…";
        if(voiceState.equals("recording"))label="正在聆听 · 最长 60 秒";
        if(voiceState.equals("decoding"))label="录音已停止 · 正在整理文字…";
        if(voiceState.equals("checking"))label="正在核对输入位置…";
        if(voiceState.equals("result"))label=voiceUseConcise&&!voiceConciseText.equals(voiceRawText)?"识别完成 · 精简版（请核对）":"识别完成 · 原文（确认后插入）";
        if(voiceState.equals("empty"))label="没有识别到文字，可重新录音";
        if(voiceState.equals("microphone_error"))label="麦克风不可用，请检查权限或重试";
        if(voiceState.equals("microphone_silenced"))label="系统已暂停麦克风，请检查权限或占用后重试";
        if(voiceState.equals("timeout"))label="识别超时，可重新录音";
        if(voiceState.equals("error"))label="离线识别未完成，请检查模型或重试";
        if(!label.contentEquals(voiceLabel.getText()))voiceLabel.setText(label);
        String preview=voiceText.isEmpty()?"录音不保存、不上传":voiceText;
        if(voicePreview!=null)voicePreview.setContentDescription(voiceState.equals("result")?(voiceUseConcise?"语音识别精简版，请核对文字":"语音识别原文"):"语音识别预览");
        if(voiceToggle!=null){boolean available=voiceState.equals("result")&&voiceCommit==null&&!voiceRawText.equals(voiceConciseText);
            voiceToggle.setEnabled(available);voiceToggle.setAlpha(available?1f:.4f);
            voiceToggle.setText(!voiceState.equals("result")?"识别完成后可切换文本":!available?"当前内容无需精简":voiceUseConcise?"查看识别原文":"查看精简版（离线）");}
        if(!preview.contentEquals(voicePreview.getText())){boolean bottom=voicePreview.getHeight()-voiceScroll.getHeight()-voiceScroll.getScrollY()<=dp(24);voicePreview.setText(preview);if(bottom){final ScrollView scroll=voiceScroll;scroll.post(()->{if(scroll.isAttachedToWindow())scroll.fullScroll(View.FOCUS_DOWN);});}}
        voiceStop.setText(voiceTerminal()?"重新录音":"停止录音");voiceStop.setEnabled(voiceState.equals("recording")||voiceTerminal());voiceStop.setAlpha(voiceStop.isEnabled()?1f:.4f);voiceInsert.setEnabled(voiceState.equals("result")&&!voiceText.trim().isEmpty());voiceInsert.setAlpha(voiceInsert.isEnabled()?1f:.4f);
    }
    private boolean voiceTerminal(){return voiceState.equals("result")||voiceState.equals("empty")||voiceState.equals("error")||voiceState.equals("timeout")||voiceState.equals("microphone_error")||voiceState.equals("microphone_silenced");}
    private void insertVoice(){
        if(voiceCommit!=null||!voiceState.equals("result")||voiceText.trim().isEmpty())return;
        final InputConnection target=getCurrentInputConnection();
        if(!voicePermissionGranted(this)||target==null||target!=voiceTarget||voiceSelection!=selectionVersion||privateSession||searchActive||!ready||!preedit.isEmpty()
                ||voiceCursor<0||selectionStart!=voiceCursor||selectionEnd!=voiceCursor||voiceBefore==null||voiceAfter==null){cancelVoice(true);return;}
        final int ticket=voiceTicket,active=epoch;
        final VoiceCommitTransaction request=new VoiceCommitTransaction(
                new VoiceCommitTransaction.Editor(target,ticket,active,voiceSelection,voiceCursor,voiceCursor,true),
                voiceBefore,voiceAfter,voiceText);
        voiceCommit=request;voiceState="checking";updateVoicePanel();
        VoiceWorker.EXECUTOR.execute(()->{String[] context=voiceContext(target);main.post(()->{
            if(ticket!=voiceTicket||active!=epoch||!layer.equals("voice")||voiceCommit!=request)return;
            VoiceCommitTransaction.Editor current=new VoiceCommitTransaction.Editor(getCurrentInputConnection(),voiceTicket,epoch,
                    selectionVersion,selectionStart,selectionEnd,voicePermissionGranted(this)&&ready&&!privateSession&&!searchActive&&preedit.isEmpty()&&target==voiceTarget);
            VoiceCommitTransaction.Outcome outcome=request.finish(current,context,()->{selectionEcho.invalidate();cancelVoice(true);});
            if(outcome==VoiceCommitTransaction.Outcome.REJECTED)Toast.makeText(this,"编辑器未接受文字，请重试",Toast.LENGTH_SHORT).show();
            else if(outcome==VoiceCommitTransaction.Outcome.INVALID)Toast.makeText(this,"输入位置已变化，请重新录音",Toast.LENGTH_SHORT).show();
        });});
    }
    private String[] voiceContext(InputConnection target){try{CharSequence before=target.getTextBeforeCursor(128,0),after=target.getTextAfterCursor(128,0);return before==null||after==null||before.length()>128||after.length()>128?null:new String[]{before.toString(),after.toString()};}catch(RuntimeException unavailable){return null;}}
    private void cancelVoice(boolean restore){
        ++voiceTicket;voiceBack=false;if(voiceCommit!=null){voiceCommit.cancel();voiceCommit=null;}if(voice!=null){voice.cancel();voice=null;}voiceTarget=null;voiceCursor=-1;voiceBefore=null;voiceAfter=null;voiceText="";voiceRawText="";voiceConciseText="";voiceUseConcise=false;voiceState="";voiceLabel=null;voicePreview=null;voiceScroll=null;voiceStop=null;voiceInsert=null;voiceToggle=null;
        if(layer.equals("voice")){layer="letters";if(restore&&body!=null){renderKeys();idleToolbar();refreshStatus();}}
    }
    @Override public boolean onKeyDown(int code,android.view.KeyEvent event){if(code==android.view.KeyEvent.KEYCODE_BACK){if(voiceBack)return true;if(layer.equals("voice")){cancelVoice(true);voiceBack=true;return true;}}return super.onKeyDown(code,event);}
    @Override public boolean onKeyUp(int code,android.view.KeyEvent event){if(code==android.view.KeyEvent.KEYCODE_BACK&&voiceBack){voiceBack=false;return true;}return super.onKeyUp(code,event);}
    @Override public void onTrimMemory(int level){super.onTrimMemory(level);if(level==android.content.ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW||level==android.content.ComponentCallbacks2.TRIM_MEMORY_RUNNING_CRITICAL||level>=android.content.ComponentCallbacks2.TRIM_MEMORY_BACKGROUND){invalidateRanking(true,true);cancelVoice(true);VoiceWorker.EXECUTOR.execute(VoiceWorker::releaseCaches);}}
    private void delete(InputConnection c){
        final int active=epoch,starts=inputStarts,version=selectionVersion;final InputConnection original=getCurrentInputConnection();
        invalidateRanking(true,false);
        learning.invalidate();
        selectionEcho.invalidate();
        CharSequence selected=c.getSelectedText(0);
        if(!applicationCurrent(active,starts,original)||selectionVersion!=version)return;
        if(selected!=null&&selected.length()>0){c.commitText("",1);return;}
        // ICU character boundaries keep variation selectors, modifiers, ZWJ
        // sequences, regional-indicator flags and combining marks together.
        final int limit=1024;
        CharSequence before=c.getTextBeforeCursor(limit,0);
        if(!applicationCurrent(active,starts,original)||selectionVersion!=version)return;
        if(before==null||before.length()==0){c.deleteSurroundingTextInCodePoints(1,0);return;}
        String text=before.toString();
        android.icu.text.BreakIterator characters=android.icu.text.BreakIterator.getCharacterInstance(java.util.Locale.ROOT);
        characters.setText(text);int start=characters.preceding(text.length());
        boolean uncertain=start<=0&&text.length()==limit;
        // A truncated run of regional indicators has unknown pairing parity.
        if(text.length()==limit){int pos=text.length();while(pos>0){int cp=text.codePointBefore(pos);if(cp<0x1f1e6||cp>0x1f1ff)break;pos-=Character.charCount(cp);}uncertain|=pos==0;}
        if(uncertain){c.sendKeyEvent(new android.view.KeyEvent(0,android.view.KeyEvent.KEYCODE_DEL));if(!applicationCurrent(active,starts,original)||selectionVersion!=version)return;c.sendKeyEvent(new android.view.KeyEvent(1,android.view.KeyEvent.KEYCODE_DEL));return;}
        c.deleteSurroundingText(text.length()-Math.max(0,start),0);
    }
    private void command(String name, String fallback) { try { send(new JSONObject().put("op","command").put("name",name),fallback); } catch(JSONException ignored) {} }
    private void enter(InputConnection connection) { invalidateRanking(true,false);learning.invalidate();selectionEcho.invalidate();EditorInfo info=getCurrentInputEditorInfo(); int action=info==null?0:info.imeOptions & EditorInfo.IME_MASK_ACTION; if(action!=0 && action!=EditorInfo.IME_ACTION_NONE && action!=EditorInfo.IME_ACTION_UNSPECIFIED && (info.imeOptions & EditorInfo.IME_FLAG_NO_ENTER_ACTION)==0)connection.performEditorAction(action); else connection.commitText("\n",1); }
    @Override public void onFinishInput() {++inputLifecycle;cancelVerifiedRestart("fresh_finished",false);editorInfoIdentity=null;editorConnection=null;editorAfterSnapshot=null;traceComposition(CompositionTrace.Event.INPUT_FINISHED); suspendRanking();latestCandidateView=null;firstCandidateId=null;shownCompositionRevision=-1;learning.suspend();cancelMarkerLoss();inputReplies.clear();replyUnits=0;selectionEcho.invalidate();editorPackage=null;cancelVoice(false);touches.cancel();++epoch;++dataQuerySerial; ready=false;searchReady=false;searchActive=false;searchClosing=false;searchQuery="";dataPanel=null; preedit=""; if(getCurrentInputConnection()!=null)getCurrentInputConnection().finishComposingText(); worker.execute(() -> { closeSearchCore();if(handle!=0) { NativeCore.close(handle); handle=0; } }); super.onFinishInput(); }
    @Override public void onDestroy() {
        AccountWorkspace.clearChangeListener(workspaceChanged);
        AccountWorkspace.stopObservingData(synced);
        // InputMethodService.onDestroy invokes our onFinishInput. Keep the worker
        // accepting that final close before shutting it down; both closes are queued
        // on its owning thread and clear the handle so the core is closed once.
        cancelVerifiedRestart("fresh_destroyed",false);learning.suspend();touches.cancel();++epoch;ready=false;
        try { super.onDestroy(); }
        finally {
            if(rankingWorker!=null)rankingWorker.close();
            worker.execute(() -> { closeSearchCore();if(handle!=0){NativeCore.close(handle);handle=0;} });
            worker.shutdown();
            ++dataQuerySerial;reader.shutdownNow();
        }
    }
}
