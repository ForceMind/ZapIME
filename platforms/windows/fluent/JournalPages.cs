// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Threading.Tasks;
using DispatcherQueueTimer=Microsoft.UI.Dispatching.DispatcherQueueTimer;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Storage.Pickers;
using Windows.System;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private sealed record Policy(int rev,bool history,bool stats,int hours,int key,string[] excluded);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate nint JournalApi(nint window,[MarshalAs(UnmanagedType.LPUTF8Str)]string json);
    private static JsonElement QueryJournal(nint owner,object request)
    {
        var api=Marshal.GetDelegateForFunctionPointer<JournalApi>(
            NativeLibrary.GetExport(NativeLibrary.GetMainProgramHandle(),"ZapLocalInput"));
        var p=api(owner,JsonSerializer.Serialize(request));
        if(p==0)throw new InvalidOperationException();
        try{return JsonSerializer.Deserialize<JsonElement>(Marshal.PtrToStringUTF8(p)!);}
        finally{Marshal.FreeCoTaskMem(p);}
    }

    private int journalEpoch;
    private bool journalLoading;
    private DispatcherQueueTimer? jExpiry,jDebounce;
    private ContentDialog? jDialog;
    private string jQuery="",jApp="";
    private int jStart,jPeriod=7,jMetric;
    private long jId;
    private bool jReading,jAgain;
    private BitmapImage? jArt;
    private TextBlock? jMessage;
    private Action<JsonElement>? jResults;
    private static string Duration(int h)=>h==168?"7 天":$"{h} 小时";

    internal void StopJournal()
    {
        ++journalEpoch;
        jExpiry?.Stop();jDebounce?.Stop();jExpiry=jDebounce=null;
        jDialog?.Hide();jDialog=null;jMessage=null;jResults=null;
        jApp=jQuery="";jStart=0;jId=0;jReading=jAgain=journalLoading=false;
    }
    // Marshal explicitly to this island. A worker can finish after a page change.
    private void JournalRequest(object request,Action<JsonElement> complete)
    {
        var dispatcher=Root.DispatcherQueue;
        int epoch=journalEpoch;
        var owner=Program.MainWindow;
        _=Task.Run(()=>{
            JsonElement result;
            try{result=QueryJournal(owner,request);}
            catch(Exception ex){Program.Trace("journal-read",ex);result=JsonSerializer.SerializeToElement(new{error="storage"});}
            dispatcher.TryEnqueue(()=>{
                if(epoch!=journalEpoch)return;
                try{complete(result);}
                catch(Exception ex){Program.Trace("journal-view",ex);JournalFailure();}
            });
        });
    }
    private void JournalFailure()
    {
        jExpiry?.Stop();jDebounce?.Stop();jResults=null;jReading=jAgain=false;
        var page=PgHeading(JournalTitle);
        page.Children.Add(Card(PgSettingRow("暂时无法读取本机记录",ButtonOf("重新加载",()=>StartJournal()),
            "请检查本机存储后重试。读取失败时不显示估算值。")));
        main.Content=page;
    }
    private string JournalTitle=>nav switch{
        541=>"输入历史",542=>"输入统计",543=>"隐私  ›  输入历史与统计",_=>"快捷键  ›  找回输入"
    };
    private void StartJournal(string notice="",bool error=false)
    {
        ++journalEpoch;
        jExpiry?.Stop();jDebounce?.Stop();jResults=null;jAgain=jReading=false;
        journalLoading=true;
        var loading=PgHeading(JournalTitle);
        loading.Children.Add(new ProgressBar{IsIndeterminate=true});
        main.Content=loading;
        JournalRequest(new{op=nav==542?"stats":"policy"},raw=>{
            if(raw.TryGetProperty("error",out _)){JournalFailure();return;}
            var p=raw.GetProperty("policy").Deserialize<Policy>()!;
            var page=nav switch{
                541=>PgHeading(JournalTitle,ButtonOf("记录设置",()=>Send(543))),
                542=>PgHeading(JournalTitle,ButtonOf("统计设置",()=>Send(543))),
                543=>PgHeading(JournalTitle,ButtonOf("返回隐私",()=>Send(304))),
                _=>PgHeading(JournalTitle,ButtonOf("返回快捷键",()=>Send(303)))
            };
            jMessage=Text("",14);page.Children.Add(jMessage);JournalNote(notice,error);
            var paused=Flag(raw,"paused");
            if(paused)page.Children.Add(Card(PgSettingRow("部分内容未能保存，已暂停记录",
                ButtonOf("重试保存",()=>ChangeJournal(new{op="retry",p.rev},"已恢复后续记录，未保存的内容无法补回。")),
                "请检查可用空间。已经上屏的文字不受影响。")));
            if(Flag(raw,"conflict")&&p.history&&nav!=544)
                page.Children.Add(Card(PgSettingRow("找回快捷键被占用",ButtonOf("更改快捷键",()=>Send(544)),
                    "仍可从输入历史中选择片段并复制。")));
            switch(nav){
                case 541: HistoryPage(page,p,paused);break;
                case 542: StatisticsPage(page,p,raw);break;
                case 543: JournalPrivacy(page,p,Num(raw,"count"));break;
                case 544: JournalShortcut(page,p,Flag(raw,"conflict"));break;
            }
            if(nav!=541)journalLoading=false;
            main.Content=page;
        });
    }
    private void JournalNote(string note,bool error=false)
    {
        if(jMessage==null)return;
        jMessage.Text=note;
        jMessage.Foreground=Brush(error?Red:Green);
        jMessage.Visibility=note==""?Visibility.Collapsed:Visibility.Visible;
        AutomationProperties.SetLiveSetting(jMessage,Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
    }
    private void ChangeJournal(object command,string done,Policy? proposal=null)
    {
        if(journalLoading)return;
        jDebounce?.Stop();jExpiry?.Stop();jReading=jAgain=false;
        ++journalEpoch;
        journalLoading=true;
        if(main.Content is FrameworkElement page)page.IsHitTestVisible=false;
        JournalNote("正在保存…");
        JournalRequest(command,raw=>{
            journalLoading=false;
            if(main.Content is FrameworkElement current)current.IsHitTestVisible=true;
            switch(Str(raw,"error")){
                case "": StartJournal(done);break;
                case "confirm" when proposal!=null:
                    var affected=Num(raw,"affected");
                    ConfirmJournal($"缩短为 {Duration(proposal.hours)} 并删除 {affected} 条记录？",
                        "到期时间按每组最后一次上屏计算。删除后无法通过调长时限恢复。",
                        "确认并删除",()=>Configure(proposal,affected));
                    break;
                case "changed": StartJournal("记录已更新或过期，已重新加载，请核对后操作。",true);break;
                case "conflict": JournalNote("组合键已被占用，原快捷键仍保留。请换一组按键。",true);break;
                case "invalid": JournalNote("所选应用或快捷键不可用，原设置已保留。",true);break;
                default: StartJournal("保存失败，请检查本机存储，核对当前状态后重试。",true);break;
            }
        });
    }
    private void Configure(Policy p,int affected=-1)=>
        ChangeJournal(new{op="configure",p.rev,policy=p,affected},"设置已保存。",p);

    private void ShowJournalDialog(ContentDialog dialog,Action accepted,Action? secondary=null)
    {
        if(jDialog!=null||journalLoading)return;
        var epoch=journalEpoch;jDialog=dialog;
        dialog.XamlRoot=Root.XamlRoot;
        dialog.RequestedTheme=Root.RequestedTheme;
        dialog.DefaultButton=ContentDialogButton.Close;
        dialog.Closed+=(_,e)=>{
            if(epoch!=journalEpoch)return;
            jDialog=null;
            if(e.Result==ContentDialogResult.Primary)accepted();
            if(e.Result==ContentDialogResult.Secondary)secondary?.Invoke();
        };
        try{_=dialog.ShowAsync();}
        catch(Exception ex){jDialog=null;Program.Trace("journal-dialog",ex);JournalNote("暂时无法打开确认窗口，请重试。",true);}
    }
    private void ConfirmJournal(string title,string message,string primary,Action accept,Action? settings=null)
    {
        ShowJournalDialog(new ContentDialog{Title=title,Content=Text(message),PrimaryButtonText=primary,
            CloseButtonText="取消",SecondaryButtonText=settings==null?"":"先设置范围"},accept,settings);
    }
    private Image Folder(double width)
    {
        if(jArt==null){
            using var file=typeof(Surface).Assembly.GetManifestResourceStream("ZapIME.HistoryFolder")!;
            using var stream=file.AsRandomAccessStream();
            var art=new BitmapImage{DecodePixelWidth=300};art.SetSource(stream);jArt=art;
        }
        return new Image{Source=jArt,Width=width,Height=width*.84};
    }
    private ToggleSwitch JournalSwitch(Policy p,bool history)
    {
        bool on=history?p.history:p.stats;
        var control=new ToggleSwitch{OnContent="",OffContent="",IsOn=on,MinWidth=46,VerticalAlignment=VerticalAlignment.Center};
        AutomationProperties.SetName(control,history?"开启输入防丢":"开启输入统计");
        control.Toggled+=(_,_)=>{
            if(control.IsOn==on)return;
            control.IsOn=on;
            if(history&&!on){
                ConfirmJournal("开启输入防丢？",
                    $"仅在本机加密保存闪电已确认上屏的文字和应用名，保留 {Duration(p.hours)}。不会保存原始按键、整份文档或粘贴内容。应用中后来删掉的字仍可能保留。\n\n始终跳过密码、私密、禁学、排除的应用及无法确认隐私状态的输入框。未写入磁盘的末尾可能无法找回。",
                    "开启防丢",()=>Configure(p with{history=true}),()=>EditJournalRules(p));
            }else if(on){
                ConfirmJournal(history?"停用输入防丢？":"停用输入统计？",
                    history?"不再记录新内容，释放找回快捷键。现有历史可继续查看和复制，按原期限到期。统计开关不变。"
                           :"不再累计新的字数、用时或选词次数。现有汇总保留至自然到期，输入历史不受影响。",
                    "停用",()=>Configure(history?p with{history=false}:p with{stats=false}));
            }else Configure(p with{stats=true});
        };
        return control;
    }
    private void JournalPrivacy(StackPanel page,Policy p,int count)
    {
        var lead=Stack(9);
        lead.Children.Add(PgActions(Icon("\uE72E",Blue,15),Text("仅保存在这台电脑",13,Blue,true)));
        lead.Children.Add(Text("只开统计，也能了解输入习惯",21,Ink,true));
        lead.Children.Add(Text("输入历史和统计默认关闭。两者可以独立开启，随时停用。",14,Gray));
        page.Children.Add(Card(Pair(lead,Folder(124)),20,Pale));
        page.Children.Add(Text("输入历史",17,Ink,true));
        UIElement clear=count==0?Text("暂无记录",14,Gray):
            ButtonOf($"清空 {count} 条",()=>ConfirmJournal($"清空全部 {count} 条输入历史？",
            "所有应用的历史都将被删除，无法撤销。输入防丢开关、统计和个人词库保持原样。","清空历史",
            ()=>ChangeJournal(new{op="clearHistory",p.rev,count},"已清空输入历史。")),false,Red);
        page.Children.Add(RowGroup(
            PgSettingRow("开启输入防丢",JournalSwitch(p,true),"分段保存已上屏的文字，应用崩溃后可手动找回。"),
            PgSettingRow("保留时长",ButtonOf(Duration(p.hours)+"   ⌄",()=>EditJournalRules(p))),
            PgSettingRow("清空输入历史",clear)));
        page.Children.Add(Text("输入统计",17,Ink,true));
        page.Children.Add(RowGroup(
            PgSettingRow("开启输入统计",JournalSwitch(p,false),"仅保留近 30 个自然日的字数、用时和选词次数等汇总，不保存正文。"),
            PgSettingRow("查看和管理",PgActions(ButtonOf("查看统计",()=>Send(542)),
                ButtonOf("清空统计",()=>ClearStatistics(p),false,Red)))));
        page.Children.Add(RowGroup(PgSettingRow($"不记录的应用  ·  {p.excluded.Length}",ButtonOf("选择应用",()=>EditJournalRules(p)),
            "历史和统计都跳过排除的应用、密码、私密、禁学及隐私状态不明的字段。")));
    }

    private void EditJournalRules(Policy p)
    {
        var body=Stack(10);
        var hours=new[]{1,24,168};
        var length=new ComboBox{ItemsSource=hours.Select(Duration).ToArray(),SelectedIndex=Array.IndexOf(hours,p.hours)};
        body.Children.Add(PgSettingRow("保留时长",length));
        body.Children.Add(Text("按每组最后一次上屏时间计算。搜索、查看和复制不会延长保留时间。",14,Gray));
        body.Children.Add(PgRule());
        var apps=p.excluded.ToList();
        var list=Stack(4);
        var message=Text("",13,Red);
        void Refresh(){
            list.Children.Clear();
            if(apps.Count==0)list.Children.Add(Text("暂未排除应用",14,Gray));
            foreach(string name in apps)
                list.Children.Add(Pair(Text(name),ButtonOf("移除",()=>{apps.Remove(name);Refresh();})));
        }
        Refresh();
        var dialog=new ContentDialog{Title="保留时长和排除应用",Content=body,PrimaryButtonText="保存",CloseButtonText="取消"};
        var dispatcher=Root.DispatcherQueue;
        int epoch=journalEpoch;
        async void Add(){
            string? app=null;bool failed=false;
            dialog.IsPrimaryButtonEnabled=false;
            try{
                var picker=new FileOpenPicker();
                WinRT.Interop.InitializeWithWindow.Initialize(picker,Program.MainWindow);
                picker.FileTypeFilter.Add(".exe");
                var file=await picker.PickSingleFileAsync();
                app=file?.Name;
            }catch(Exception ex){Program.Trace("journal-choose",ex);failed=true;}
            dispatcher.TryEnqueue(()=>{
                if(journalEpoch!=epoch||jDialog!=dialog)return;
                dialog.IsPrimaryButtonEnabled=true;
                message.Text=failed?"无法打开应用选择器，请重试。":"";
                if(app==null)return;
                if(apps.Contains(app,StringComparer.OrdinalIgnoreCase))message.Text="该应用已在列表中。";
                else if(apps.Count>=100)message.Text="最多可排除 100 个应用。";
                else {apps.Add(app);Refresh();}
            });
        }
        body.Children.Add(Pair(Text("不记录的应用",16,Ink,true),ButtonOf("＋ 添加应用",Add)));
        body.Children.Add(Text("选择 .exe 后请核对文件名。所有同名进程都跳过历史和统计。旧记录仍可手动删除。",14,Gray));
        body.Children.Add(new ScrollViewer{Content=list,MaxHeight=190});
        body.Children.Add(message);
        ShowJournalDialog(dialog,()=>Configure(p with{hours=hours[length.SelectedIndex],excluded=apps.ToArray()}));
    }
    private static string ChordName(int chord)
    {
        int key=chord&255;
        string name=key switch{
            186=>";",187=>"=",188=>",",189=>"-",190=>".",191=>"/",192=>"\u0060",
            219=>"[",220=>"\\",221=>"]",222=>"'",_=>((char)key).ToString()
        };
        return ((chord&256)!=0?"Ctrl + ":"")+((chord&512)!=0?"Shift + ":"")+((chord&1024)!=0?"Alt + ":"")+name;
    }
    private void JournalShortcut(StackPanel page,Policy p,bool conflict)
    {
        var editor=Stack(14);
        var label=Text(ChordName(p.key),19,Blue,true);
        var note=Text("",14,Gray);
        bool listening=false;
        void Cancel(){
            listening=false;label.Text=ChordName(p.key);
            note.Text=conflict?"快捷键被占用。可更改组合键，或从输入历史中复制。":
                p.history?"在原应用的输入框按快捷键，手动选择需要补回的片段。":"开启输入防丢后此快捷键才会生效。";
        }
        var button=ButtonOf("录入快捷键",()=>{
            listening=true;label.Text="请按新组合键";note.Text="按 Esc 取消，新的组合键可用时才会替换旧设置。";
        });
        static bool Down(VirtualKey key)=>Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(key)
            .HasFlag(Windows.UI.Core.CoreVirtualKeyStates.Down);
        button.PreviewKeyDown+=(_,e)=>{
            if(!listening)return;
            if(e.Key==VirtualKey.Tab){Cancel();return;}
            e.Handled=true;
            if(e.Key==VirtualKey.Escape){Cancel();return;}
            int k=(int)e.Key;
            if(k is 16 or 17 or 18 or >=160 and <=165)return;
            if(k>255||Down(VirtualKey.LeftWindows)||Down(VirtualKey.RightWindows)||Down(VirtualKey.RightMenu)){
                note.Text="请避开系统保留键。";return;
            }
            int chord=k|(Down(VirtualKey.Control)?256:0)|(Down(VirtualKey.Shift)?512:0)|(Down(VirtualKey.Menu)?1024:0);
            Cancel();
            if(chord!=p.key)Configure(p with{key=chord});
        };
        button.LostFocus+=(_,_)=>Cancel();Cancel();
        editor.Children.Add(Pair(label,button));
        editor.Children.Add(note);editor.Children.Add(PgRule());
        editor.Children.Add(Text("支持 Ctrl、Ctrl + Shift 或 Shift + Alt 加字母、数字和部分标点。请避开系统、输入法及剪贴板快捷键。",14,Gray));
        page.Children.Add(Card(editor,22));
        page.Children.Add(ButtonOf("打开输入历史",()=>Send(541)));
    }
}
