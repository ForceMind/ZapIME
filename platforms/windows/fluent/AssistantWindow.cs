// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;
using Windows.UI;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed class AssistantWindow : IDisposable
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate nint Command(int id,[MarshalAs(UnmanagedType.LPWStr)]string value);
    private readonly Command native;
    private JsonElement Call(int id,string value="")
    {
        var p=native(id,value);
        if(p==0)return default;
        try{return JsonSerializer.Deserialize<JsonElement>(Marshal.PtrToStringUTF8(p)!);}
        finally{Marshal.FreeCoTaskMem(p);}
    }

    internal Grid Root { get; }=new();
    private readonly Grid layout=new(){Padding=new Thickness(22,14,22,14),RowSpacing=10};
    private readonly ScrollViewer feed=new(){HorizontalScrollMode=ScrollMode.Disabled,
        HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled,VerticalScrollBarVisibility=ScrollBarVisibility.Auto};
    private readonly StackPanel panel=new(){Spacing=14};
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer watch;
    private readonly bool blocked,selected,dark;
    private readonly string chord,target;
    private bool lost,consumed,closed,composing,readPending,atBottom=true,changed;
    private long stamp=-1;
    private string attachment="",draft="",note="",modelNote="正在读取模型配置…";
    private ChatSession chat=new();
    private ChatDestination? destination,next;
    private CancellationTokenSource? job;
    private TextBox? editor;
    private TextBlock? response,state,endpoint,model;
    private Button? send;
    private ContentDialog? dialog;
    private const uint Ink=0x152444,Gray=0x536782,Blue=0x1161ED,Line=0xDDE6F3,
        Muted=0xF6F9FE,White=0xFFFFFF,Pale=0xE5EFFF,Green=0x087D62,Alert=0xAC4816;
    private SolidColorBrush Brush(uint c)
    {
        if(dark)c=c switch{Ink=>0xF1F5FF,Gray=>0xB9C9E0,Blue=>0x82B9FF,Line=>0x38475D,
            Muted=>0x161E2B,White=>0x202835,Pale=>0x263F67,Green=>0x72DDBB,Alert=>0xFFBB8D,_=>c};
        return new SolidColorBrush(Color.FromArgb(255,(byte)(c>>16),(byte)(c>>8),(byte)c));
    }
    private TextBlock Text(string value,double size=15,uint color=Ink,bool bold=false)=>new(){
        Text=value,FontSize=size,Foreground=Brush(color),TextWrapping=TextWrapping.Wrap,
        VerticalAlignment=VerticalAlignment.Center,FontWeight=bold?FontWeights.SemiBold:FontWeights.Normal
    };
    private FontIcon Glyph(string glyph,uint color=Blue,double size=16)=>new(){
        Glyph=glyph,FontFamily=new FontFamily("Segoe MDL2 Assets"),Foreground=Brush(color),FontSize=size
    };
    private static StackPanel Row(params UIElement[] items)
    {
        var p=new StackPanel{Orientation=Orientation.Horizontal,Spacing=10,VerticalAlignment=VerticalAlignment.Center};
        foreach(var item in items)p.Children.Add(item);
        return p;
    }
    private static Grid Pair(FrameworkElement left,FrameworkElement right)
    {
        var g=new Grid{ColumnSpacing=10};
        g.ColumnDefinitions.Add(new(){Width=new GridLength(1,GridUnitType.Star)});
        g.ColumnDefinitions.Add(new(){Width=GridLength.Auto});
        Grid.SetColumn(right,1);
        g.Children.Add(left);g.Children.Add(right);
        return g;
    }
    private Border Card(UIElement child,uint fill=Muted,uint stroke=Line,int pad=13)=>new(){
        Background=Brush(fill),BorderBrush=Brush(stroke),CornerRadius=new CornerRadius(12),
        BorderThickness=new Thickness(1),Padding=new Thickness(pad),Child=child
    };
    private Button Button(string id,string title,Action action,bool primary=false,bool flat=false,string icon="")
    {
        var b=new Button{Content=title,CornerRadius=new CornerRadius(8),Padding=flat?new Thickness(7):new Thickness(14,8,14,8),
            Background=primary?new SolidColorBrush(Color.FromArgb(255,28,101,240)):Brush(White),
            Foreground=primary?new SolidColorBrush(Microsoft.UI.Colors.White):Brush(flat?Gray:Ink),
            BorderBrush=Brush(Line),MinWidth=32,BorderThickness=new Thickness(flat||primary?0:1)};
        if(flat)b.Background=new SolidColorBrush(Microsoft.UI.Colors.Transparent);
        if(icon.Length>0){
            var glyph=Glyph(icon,Gray,15);
            glyph.Foreground=b.Foreground;
            if(flat){b.Content=glyph;ToolTipService.SetToolTip(b,title);}
            else{
                var caption=Text(title,14);caption.Foreground=b.Foreground;
                b.Content=Row(glyph,caption);
            }
        }
        AutomationProperties.SetName(b,title);AutomationProperties.SetAutomationId(b,"Chat"+id);
        b.Click+=(_,_)=>{if(!closed)action();};
        return b;
    }
    private static int Count(string s)=>s.EnumerateRunes().Count();
    private string Receiver=>destination==null?"打开模型管理":new Uri(destination.Address).Authority;
    private string ScopeLabel=>chat.History.Count>0?"本次对话使用 ":
        (attachment.Length>0?"仅发送问题和选文至 ":"仅发送问题至 ");
    private bool CanAsk=>!closed&&!blocked&&!changed&&destination!=null&&modelNote.Length==0&&!chat.Running;

    internal AssistantWindow(Command command)
    {
        native=command;
        var initial=Call(0);
        blocked=initial.GetProperty("blocked").GetBoolean();
        selected=initial.GetProperty("selection").GetBoolean();
        target=initial.GetProperty("target").GetString()!;
        chord=initial.GetProperty("key").GetString()!;
        int mode=initial.GetProperty("theme").GetInt32();
        dark=mode==2||mode==0&&Application.Current.RequestedTheme==ApplicationTheme.Dark;
        Root.RequestedTheme=dark?ElementTheme.Dark:ElementTheme.Light;
        Root.Background=Brush(White);
        Root.Children.Add(Card(layout,White,Line,0));
        for(int i=0;i<5;i++)layout.RowDefinitions.Add(new(){Height=i==1?new GridLength(1,GridUnitType.Star):GridLength.Auto});
        feed.Content=panel;
        feed.ViewChanged+=(_,_)=>atBottom=feed.ScrollableHeight-feed.VerticalOffset<30;
        panel.SizeChanged+=(_,_)=>{if(atBottom)ScrollEnd();};
        Root.PreviewKeyDown+=KeyDown;
        watch=Root.DispatcherQueue.CreateTimer();
        watch.Interval=TimeSpan.FromMilliseconds(700);
        watch.Tick+=(_,_)=>CheckModels(false);
        Root.Loaded+=(_,_)=>{
            if(closed)return;
            Draw();
            if(!blocked){watch.Start();CheckModels(true);}
        };
    }
    internal void Signal(int signal)
    {
        Root.DispatcherQueue.TryEnqueue(()=>{
            if(closed)return;
            if(signal==1){Close();return;}
            if(signal==3&&!lost&&!blocked&&!consumed){
                lost=true;
                if(!chat.Running&&note.Length==0)
                    note="原输入位置已变化，回答仍可复制。";
                if(Root.IsLoaded)Draw();
                return;
            }
            if(signal==2&&!blocked&&Root.IsLoaded){CheckModels(true);Focus();}
        });
    }
    private void Focus()
    {
        if(!closed&&dialog==null&&editor?.IsEnabled==true)editor.Focus(FocusState.Programmatic);
    }
    public void Dispose()
    {
        closed=true;watch.Stop();
        job?.Cancel();job=null;
        dialog?.Hide();dialog=null;
        draft=attachment="";
        chat=new();
    }
    private async void CheckModels(bool force)
    {
        if(readPending||closed||blocked)return;
        readPending=true;
        long seen=stamp;
        long checkedStamp=-1;
        try{
            var result=await Task.Run(()=>{
                long current=checkedStamp=ModelVault.Stamp();
                return (current,where:!force&&current==seen?null:ChatDestination.Resolve(ModelVault.Load()));
            });
            if(closed||result.where==null)return;
            stamp=result.current;
            next=result.where;
            bool differs=destination!=null&&!destination.Same(next);
            if(differs&&chat.Running)Stop();
            var previous=changed;
            changed=differs;
            if(!changed)destination=next;
            string warning=changed?"接收服务已改变，原对话不会转交。":"";
            bool refresh=warning!=modelNote||previous!=changed;
            modelNote=warning;
            if(refresh||model?.Text!=destination?.Model)Draw();
        }catch(Exception ex){
            if(closed)return;
            if(chat.Running)Stop();
            stamp=ex is ModelProblem?checkedStamp:-1;next=null;changed=false;
            string warning=ex is ModelProblem problem?problem.Message:"无法读取模型配置，请打开模型管理。";
            if(modelNote!=warning){modelNote=warning;Draw();}
        }finally{readPending=false;}
    }
    private void ScrollEnd()
    {
        Root.DispatcherQueue.TryEnqueue(()=>{if(!closed&&atBottom)feed.ChangeView(null,feed.ScrollableHeight,null,true);});
    }
    private void Put(FrameworkElement c,int row){Grid.SetRow(c,row);layout.Children.Add(c);}
    private void Header()
    {
        var bolt=Glyph("\uE945");bolt.Foreground=new SolidColorBrush(Microsoft.UI.Colors.White);
        var logo=new Border{Width=30,Height=30,CornerRadius=new CornerRadius(8),Child=bolt,
            Background=new SolidColorBrush(Color.FromArgb(255,18,100,240))};
        model=Text(destination?.Model??(blocked?"受保护的输入区域":"对话模型"),14,Gray);
        model.TextTrimming=TextTrimming.CharacterEllipsis;model.TextWrapping=TextWrapping.NoWrap;
        model.MaxWidth=Math.Clamp(Root.ActualWidth-315,60,332);
        var title=Row(logo,Text("闪电助手",17,Ink,true),Text("  │  ",15,Line),
            Glyph(destination?.Local==true?"\uE7F8":"\uE753",Blue),model);
        var buttons=Row();
        if(!blocked)buttons.Children.Add(Button("Models","模型管理",Models,flat:true,icon:"\uE713"));
        buttons.Children.Add(Button("Close","关闭",Close,flat:true,icon:"\uE711"));
        var bar=new Border{Margin=new Thickness(-22,-14,-22,0),Padding=new Thickness(22,13,16,13),
            BorderThickness=new Thickness(0,0,0,1),BorderBrush=Brush(Line),Child=Pair(title,buttons)};
        var gradient=new LinearGradientBrush{StartPoint=new Windows.Foundation.Point(0,0),EndPoint=new Windows.Foundation.Point(1,0)};
        gradient.GradientStops.Add(new GradientStop{Color=Brush(dark?Pale:0xEDF5FF).Color,Offset=0});
        gradient.GradientStops.Add(new GradientStop{Color=Brush(White).Color,Offset=1});
        bar.Background=gradient;Put(bar,0);
    }
    private void Models()
    {
        if(Call(3).ValueKind!=JsonValueKind.True){note="无法打开模型管理，请稍后重试。";Draw();}
    }
    private void Draw()
    {
        if(closed)return;
        composing=false;editor=null;send=null;state=null;response=null;
        layout.Children.Clear();panel.Children.Clear();
        Header();Put(feed,1);
        if(blocked){
            panel.Children.Add(Text("这个位置无法使用助手",21,Ink,true));
            panel.Children.Add(Text("受保护的输入区域不会被读取。请回到普通编辑器重新唤起。",15,Gray));
            panel.Children.Add(Button("Back","回到编辑器",Close,true));
            return;
        }
        bool result=chat.Last!=null||chat.History.Count>0;
        Call(2,result?"expand":"");
        if(!result){
            if(attachment.Length>0){
                panel.Children.Add(Pair(Row(Glyph("\uE8A4"),Text("来自「"+target+"」",15,Ink,true),
                    Text("·  "+Count(attachment)+" 字",14,Gray)),Button("Remove","移除",Remove,flat:true)));
                panel.Children.Add(Card(new Border{BorderThickness=new Thickness(3,0,0,0),BorderBrush=Brush(Blue),
                    Padding=new Thickness(13,0,0,0),Child=Text(attachment,16,Gray)}));
            }else{
                panel.Children.Add(Text("有什么想问的？",22,Ink,true));
                panel.Children.Add(Text(selected&&!lost?"直接输入问题，或选择附上原来选中的文字。":
                    !lost&&target.Length>0?"直接提问，回答可以复制或插入原光标处。":"可以直接提问和复制回答。当前输入位置无法核实，已停用插入。",15,Gray));
            }
        }else{
            foreach(var item in chat.History)Turn(item.Prompt,item.Answer,false);
            if(!chat.Complete&&chat.Last!=null)Turn(chat.Last.Prompt,chat.Answer,true);
            ResultActions();
        }
        var notice=new StackPanel{Spacing=4};
        if(modelNote.Length>0)notice.Children.Add(Pair(Text(modelNote,14,Alert),changed?
            Button("Changed","查看变更",Change):Button("Configure","模型管理",Models)));
        if(note.Length>0)notice.Children.Add(Text(note,14,Alert));
        if(notice.Children.Count>0)Put(notice,2);
        Editor(result);Footer(result);
        Root.DispatcherQueue.TryEnqueue(Focus);
        if(result&&atBottom)ScrollEnd();
    }
    private void Turn(ChatPrompt question,string answer,bool active)
    {
        var bubble=new StackPanel{Spacing=6};
        if(question.Selection.Length>0)bubble.Children.Add(Text("选中文字  ·  "+Count(question.Selection)+" 字",13,Blue));
        bubble.Children.Add(Text(question.Question,16));
        var box=Card(bubble,Pale,Pale);box.HorizontalAlignment=Align.Right;
        box.MaxWidth=500;panel.Children.Add(box);
        panel.Children.Add(Row(Glyph("\uE8D4"),Text(destination?.Model??"闪电助手",14,Blue,true)));
        var content=Text(answer,17);
        content.LineHeight=28;content.IsTextSelectionEnabled=true;
        if(active)response=content;
        AutomationProperties.SetAutomationId(content,active?"ChatLive":"ChatAnswer"+panel.Children.Count);
        panel.Children.Add(content);
    }
    private void ResultActions()
    {
        state=Text("",14,Gray);
        AutomationProperties.SetAutomationId(state,"ChatStatus");
        var buttons=Row();
        if(chat.Running){
            state.Text="正在等待回复…";
            buttons.Children.Add(Button("Stop","停止生成",Stop,icon:"\uE71A"));
        }else{
            state.Text=chat.Complete?(lost?"原位置已变化，保留结果":target):"内容不完整";
            if(chat.Answer.Length!=0)
                buttons.Children.Add(Button("Copy",chat.Complete?"复制":"复制片段",Copy,icon:"\uE8C8"));
            if(!chat.Complete)buttons.Children.Add(Button("Edit","返回问题",EditAgain));
            else{
                var insert=Button("Insert",selected?"插到选文后":"插入光标处",Insert,true,icon:"\uE751");
                insert.IsEnabled=target.Length!=0&&!lost&&!consumed;
                buttons.Children.Add(insert);
            }
        }
        panel.Children.Add(Pair(state,buttons));
    }
    private void Footer(bool result)
    {
        endpoint=Text((result?"本次对话使用 ":ScopeLabel)+Receiver,13,Gray);
        endpoint.TextTrimming=TextTrimming.CharacterEllipsis;endpoint.TextWrapping=TextWrapping.NoWrap;
        endpoint.MaxWidth=Math.Max(125,Root.ActualWidth-248);
        var link=Button("Scope","查看发送范围",()=>Review(false),flat:true);
        link.Content=Row(Glyph("\uEA18",Green,14),endpoint);
        var keys=result?Row(Text(chat.Running?"Esc  停止":"Esc  关闭",13,Gray)):Row(Text("唤起",13,Gray));
        if(!result)foreach(string key in chord.Split(" + "))keys.Children.Add(Card(Text(key,12,Gray,true),Muted,Line,4));
        Put(Pair(link,keys),4);
    }
    private void Editor(bool result)
    {
        var input=new TextBox{
            Text=draft,PlaceholderText=result?"继续提问…":"输入你的问题…",AcceptsReturn=true,
            TextWrapping=TextWrapping.Wrap,FontSize=16,MinHeight=result?44:60,MaxHeight=result?78:120,
            BorderThickness=new Thickness(0),Background=new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            IsSpellCheckEnabled=false,IsTextPredictionEnabled=false,
            IsEnabled=!chat.Running&&(!result||chat.Complete)
        };
        editor=input;
        AutomationProperties.SetAutomationId(input,"ChatQuestion");
        AutomationProperties.SetName(input,result?"继续提问":"输入你的问题");
        input.TextChanged+=(_,_)=>{if(editor==input){draft=input.Text;UpdateSend();}};
        input.TextCompositionStarted+=(_,_)=>{if(editor==input)composing=true;};
        input.TextCompositionEnded+=(_,_)=>{if(editor==input)input.DispatcherQueue.TryEnqueue(()=>composing=false);};
        input.SelectionStart=input.Text.Length;
        send=Button("Send",result?"发送追问":"发送",()=>Review(true),true,icon:"\uE74A");
        UpdateSend();
        if(result){Put(Card(Pair(input,send),Muted,Line,10),3);return;}
        var lower=new StackPanel{Spacing=6};lower.Children.Add(input);
        var tools=Row();
        if(selected&&!lost){
            if(attachment.Length>0)tools.Children.Add(Text("已附上选文",14,Blue));
            else tools.Children.Add(Button("Attach","附上选中文字",Attach));
        }
        if(attachment.Length==0&&(!selected||Root.ActualWidth>460))tools.Children.Add(Text("Shift + Enter  换行",13,Gray));
        lower.Children.Add(Pair(tools,send));Put(Card(lower,White,Blue,12),3);
    }
    private void UpdateSend()
    {
        if(send!=null)send.IsEnabled=CanAsk&&editor?.IsEnabled==true&&!string.IsNullOrWhiteSpace(draft);
    }
    private void KeyDown(object sender,KeyRoutedEventArgs e)
    {
        if(closed||dialog!=null||composing||e.Handled)return;
        if(e.Key==VirtualKey.Escape){
            e.Handled=true;
            if(e.KeyStatus.WasKeyDown)return;
            if(chat.Running)Stop();else Close();
        }
        else if(e.Key==VirtualKey.Enter&&editor?.FocusState!=FocusState.Unfocused&&editor?.IsEnabled==true&&
            !Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Shift)
                .HasFlag(Windows.UI.Core.CoreVirtualKeyStates.Down)){
            e.Handled=true;
            if(!e.KeyStatus.WasKeyDown&&send?.IsEnabled==true)Review(true);
        }
    }
    private void Attach()
    {
        if(lost||blocked||chat.Running||!selected)return;
        var result=Call(5);
        if(result.ValueKind==JsonValueKind.String){
            attachment=result.GetString()!;
            note="";
        }else{
            lost=true;
            note=result.ValueKind==JsonValueKind.Number?"选文过长，请缩短后重新唤起。":"未能核对原来的选文，可以只发送问题。";
        }
        Draw();
    }
    private void Remove()
    {
        attachment="";note="已移除选文，问题已保留。";Draw();
    }
    private void Insert()
    {
        if(!chat.Complete||chat.Running||consumed||lost||blocked||target.Length==0)return;
        consumed=true;
        var result=Call(6,chat.Answer);
        if(result.ValueKind==JsonValueKind.True){Dismiss();return;}
        lost=true;
        note=result.ValueKind==JsonValueKind.False?"原输入位置已变化，未插入。请复制回答。":
            "无法确认是否已写入，请先核对原文。已停用重复插入。";
        Draw();
    }
    private void Copy()
    {
        if(chat.Running||chat.Answer.Length==0||blocked||state==null)return;
        state.Text=Call(4,chat.Answer).ValueKind==JsonValueKind.True?"已复制到剪贴板":"复制未成功，请稍后重试或手动选择文字。";
    }
    private void EditAgain()
    {
        if(chat.Last==null||chat.Complete||chat.Running)return;
        draft=chat.Last.Prompt.Question;
        attachment=chat.Last.Prompt.Selection;
        chat.EditAgain();note="请核对后再发。再次发送可能产生费用。";Draw();
    }
    private async Task<ContentDialogResult> Ask(string title,UIElement content,string accept,string cancel,string other="")
    {
        if(dialog!=null||closed)return ContentDialogResult.None;
        dialog=new ContentDialog{Title=title,Content=content,PrimaryButtonText=accept,
            SecondaryButtonText=other,CloseButtonText=cancel,XamlRoot=Root.XamlRoot,RequestedTheme=Root.RequestedTheme};
        AutomationProperties.SetAutomationId(dialog,"ChatReview");
        try{return await dialog.ShowAsync();}
        catch(Exception ex){Program.Trace("chat dialog",ex);return ContentDialogResult.None;}
        finally{dialog=null;if(!closed)Focus();}
    }
    private async void Change()
    {
        if(next==null||destination==null||!changed)return;
        var later=next;
        var body=new StackPanel{Spacing=10};
        body.Children.Add(Text("原来的服务",14,Gray));body.Children.Add(Text(Describe(destination)));
        body.Children.Add(Text("现在选择的服务",14,Gray));body.Children.Add(Text(Describe(later)));
        body.Children.Add(Text("原对话和选文不会转交给新服务。开始新对话会清除本窗口的内容。",14,Alert));
        var decision=await Ask("接收服务已改变",body,"使用新服务开始提问","返回原对话","查看模型管理");
        if(closed)return;
        if(decision==ContentDialogResult.Secondary){Models();return;}
        if(decision!=ContentDialogResult.Primary||!changed||next!=later)return;
        chat=new();draft=attachment=note=modelNote="";destination=later;changed=false;
        Draw();
    }
    private static string Describe(ChatDestination d)=>d.Name+"  ·  "+d.Model+"\n"+d.Address;
    private async void Review(bool sendNow)
    {
        if(closed||dialog!=null||blocked||composing)return;
        if(changed){Change();return;}
        if(destination==null){Models();return;}
        bool editing=editor?.IsEnabled==true;
        bool can=editing&&CanAsk&&send?.IsEnabled==true;
        if(sendNow&&!can)return;
        bool follow=chat.History.Count>0;
        var prompt=new ChatPrompt(draft,attachment);
        var to=destination;
        var session=chat;
        var previous=chat.Last;
        if(!sendNow||follow){
            var body=new StackPanel{Spacing=10};
            body.Children.Add(Text("接收服务",14,Gray,true));body.Children.Add(Text(Describe(to)));
            void Section(string title,string value){
                if(value.Length==0)return;
                body.Children.Add(Text(title,14,Blue,true));body.Children.Add(Text(value));
            }
            foreach(var exchange in chat.History){
                Section("此前的问题",exchange.Prompt.Question);Section("选中文字",exchange.Prompt.Selection);
                Section("回答",exchange.Answer);
            }
            var show=editing?prompt:chat.Last?.Prompt;
            if(show!=null){Section("本轮问题",show.Question);Section("选中文字",show.Selection);}
            body.Children.Add(Text("仅使用本次对话，不附加输入历史或剪贴板。发送后服务方可能按用量计费。",13,Gray));
            var result=await Ask(follow&&can?"本次追问会带上什么？":"本次发送范围",new ScrollViewer{
                MaxHeight=Math.Max(90,Root.ActualHeight-210),Content=body},can?(follow?"发送追问":"发送"):"",
                editing?"返回修改":"返回",editing&&attachment.Length>0?"移除选文":"");
            if(closed||session!=chat||previous!=chat.Last)return;
            if(result==ContentDialogResult.Secondary){Remove();return;}
            if(result!=ContentDialogResult.Primary||!can||!CanAsk||destination!=to||prompt!=new ChatPrompt(draft,attachment))return;
        }
        try{Start(new ChatRequest(to,chat.History,prompt));}
        catch(ModelProblem ex){note=ex.Message;Draw();}
    }
    private async void Start(ChatRequest request)
    {
        if(!CanAsk||!chat.Begin(request))return;
        using var cancel=new CancellationTokenSource();
        job=cancel;
        atBottom=true;
        draft=attachment=note="";
        Draw();
        var ui=Root.DispatcherQueue;
        string? error;
        try{
            error=await Task.Run(()=>ChatConnection.Run(request,delta=>ui.TryEnqueue(()=>{
                if(closed||job!=cancel||!chat.Append(request,delta))return;
                if(response!=null)response.Text=chat.Answer;
                if(state!=null)state.Text="正在生成…";
            }),cancel.Token));
        }catch(Exception ex){Program.Trace("chat request",ex);error="无法完成请求，请核对模型配置。";}
        if(closed||job!=cancel)return;
        job=null;
        if(!chat.End(request,error==null))return;
        note=error??"";
        Draw();
    }
    private void Stop()
    {
        if(!chat.Running||chat.Last==null)return;
        var old=job;job=null;
        chat.End(chat.Last,false);old?.Cancel();
        note="已停止生成。已提交的请求可能仍会计费。";
        Draw();
    }
    private async void Close()
    {
        if(dialog!=null||closed)return;
        if(chat.Running){
            var current=chat.Last;
            var answer=await Ask("正在生成，要停止并关闭吗？",Text("停止后不会接收后续回复，已经发出的请求无法收回。"),"停止并关闭","继续等待","只停止生成");
            if(closed||current!=chat.Last)return;
            if(answer==ContentDialogResult.Secondary){Stop();return;}
            if(answer!=ContentDialogResult.Primary)return;
        }else if(draft.Length>0||attachment.Length>0){
            if(await Ask("要放弃还没发送的问题吗？",Text("放弃会清除本次提问和附件，原文不受影响。"),"放弃并关闭","继续编辑")!=ContentDialogResult.Primary)return;
        }
        Dismiss();
    }
    private void Dismiss()
    {
        if(closed)return;
        closed=true;job?.Cancel();Call(1);
    }
}
