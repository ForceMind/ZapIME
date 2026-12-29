// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Text.Json;
using System.Linq;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Text;
using Windows.System;
using Windows.UI;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private JsonElement view;
    private readonly Program.ActionCallback send;
    private void Send(int id,string value="") => send(id,value);
    private const uint Ink=0x162C4B,Blue=0x155ADC,Gray=0x526881,White=0xFFFFFF,Pale=0xE4EFFF,
        Edge=0xD5E1F1,Red=0xAA3443,Green=0x08785F;
    private static SolidColorBrush Brush(uint n) => new(Color.FromArgb(255,(byte)(n>>16),(byte)(n>>8),(byte)n));
    private static TextBlock Text(string text,double size=15,uint ink=Ink,bool bold=false) =>
        new(){Text=text,FontSize=size,Foreground=Brush(ink),FontWeight=bold?FontWeights.SemiBold:FontWeights.Normal,
            TextWrapping=TextWrapping.Wrap,VerticalAlignment=VerticalAlignment.Center};
    private static FontIcon Icon(string glyph,uint ink=Blue,double size=18) =>
        new(){Glyph=glyph,FontSize=size,Foreground=Brush(ink),FontFamily=new FontFamily("Segoe MDL2 Assets")};
    private static StackPanel Stack(double gap=8) => new(){Spacing=gap};
    private static Grid Pair(UIElement first, UIElement last, double gap=10){
        var box=new Grid{ColumnSpacing=gap};
        box.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(1,GridUnitType.Star)});
        box.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        Grid.SetColumn((FrameworkElement)last,1);box.Children.Add(first);box.Children.Add(last);return box;
    }
    private static Border Card(UIElement body,double pad=15,uint fill=White) =>
        new(){Background=Brush(fill),CornerRadius=new CornerRadius(12),BorderBrush=Brush(Edge),
            BorderThickness=new Thickness(1),Padding=new Thickness(pad),Child=body};
    private static Button ButtonOf(string s,Action click,bool primary=false,uint ink=Blue){
        var b=new Button{Content=s,CornerRadius=new CornerRadius(8),Padding=new Thickness(14,7,14,7),
            Background=Brush(primary?Blue:White),Foreground=Brush(primary?White:ink),
            BorderBrush=Brush(primary?Blue:Edge),BorderThickness=new Thickness(1)};
        b.Click+=(_,_)=>click();return b;
    }
    private static string Str(JsonElement obj,string key,string fallback="") =>
        obj.ValueKind==JsonValueKind.Object&&obj.TryGetProperty(key,out var v)&&v.ValueKind==JsonValueKind.String?v.GetString()!:fallback;
    private static bool Flag(JsonElement obj,string key) =>
        obj.ValueKind==JsonValueKind.Object&&obj.TryGetProperty(key,out var v)&&v.ValueKind==JsonValueKind.True;
    private static int Num(JsonElement obj,string key) =>
        obj.ValueKind==JsonValueKind.Object&&obj.TryGetProperty(key,out var v)&&v.TryGetInt32(out var n)?n:0;
    internal Grid Root {get;}=new(){RequestedTheme=ElementTheme.Light,Background=Brush(0xF3F7FC)};
    private readonly ScrollViewer side=new(){Background=Brush(0xECF3FE),HorizontalScrollMode=ScrollMode.Disabled};
    private readonly ScrollViewer main=new(){HorizontalScrollMode=ScrollMode.Disabled,HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled};
    private int nav=-1,accountPage=-1,arrangedNav=-1;
    private string sideLabel="",lastData="";
    private bool manage=false,updating=false;
    private TextBox? search;
    private StackPanel? items;
    private Border? preview;
    private StackPanel? header;
    private string currentId="",previewTag="";
    private int selected;
    internal Surface(Program.ActionCallback sink){
        send=sink;
        Root.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(196)});
        Root.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(1,GridUnitType.Star)});
        Grid.SetColumn(main,1);Root.Children.Add(side);Root.Children.Add(main);
        Root.SizeChanged+=(_,e)=>{
            bool compact=e.NewSize.Width<850;
            Root.ColumnDefinitions[0].Width=new GridLength(e.NewSize.Width<300?e.NewSize.Width:compact?166:212);
            main.Padding=new Thickness(compact?14:28,22,compact?14:28,22);
        };
        // The native handoff probe waits for real XAML layout, including the
        // destination content, rather than just for a successful state update.
        Root.LayoutUpdated+=(_,_)=>{
            if(arrangedNav==nav||nav<0||!Root.IsLoaded||side.ActualWidth<=0)return;
            if((nav is 301 or 307 or 102) &&
               main.Content is not FrameworkElement { IsLoaded:true, ActualWidth:>0, ActualHeight:>0 })return;
            arrangedNav=nav;
            Send(-nav);
        };
        Root.KeyDown+=(_,e)=>{
            if(nav!=102)return;
            if(e.Key==VirtualKey.F&&Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Control)
                .HasFlag(Windows.UI.Core.CoreVirtualKeyStates.Down)){
                search?.Focus(FocusState.Keyboard);search?.SelectAll();e.Handled=true;
            }else if(e.Key==VirtualKey.Escape){
                if(manage){manage=false;BuildClip();}else if(search!=null)search.Text="";
                e.Handled=true;
            }
        };
    }
    private void Navigation(JsonElement account){
        var name=Flag(account,"signedIn")?Str(account,"name"):"点击登录";
        if(string.IsNullOrWhiteSpace(name))name="我的账户";
        if(sideLabel==nav+name)return;
        sideLabel=nav+name;
        var col=Stack(3);col.Margin=new Thickness(10,14,10,14);
        var brand=new StackPanel{Orientation=Orientation.Horizontal,Spacing=10,Margin=new Thickness(9,0,0,12)};
        brand.Children.Add(new Border{Child=Icon("\uE945",White,20),Background=Brush(Blue),CornerRadius=new CornerRadius(9),Width=32,Height=32});
        brand.Children.Add(Text("闪电输入法",19,Ink,true));col.Children.Add(brand);
        void Row(int id,string glyph,string label){
            bool on=id==nav;
            var text=Text(label,15,on?Blue:Ink,on);
            text.MaxLines=1;text.TextTrimming=TextTrimming.CharacterEllipsis;
            var stack=Stack(1);stack.Children.Add(text);
            if(id==307)stack.Children.Add(Text("账户与同步",13,Gray));
            var row=new Grid{ColumnSpacing=11};
            row.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            row.ColumnDefinitions.Add(new ColumnDefinition());
            row.Children.Add(Icon(glyph,on?Blue:Gray));Grid.SetColumn(stack,1);row.Children.Add(stack);
            var button=new Button{Content=row,HorizontalAlignment=Align.Stretch,HorizontalContentAlignment=Align.Stretch,
                Background=Brush(on?0xD8E8FFu:0xECF3FEu),BorderThickness=new Thickness(on?4:0,0,0,0),
                BorderBrush=Brush(Blue),CornerRadius=new CornerRadius(8),Padding=new Thickness(on?10:14,8,7,8)};
            AutomationProperties.SetAutomationId(button,"zap"+id);
            if(on&&id==301)button.Loaded+=(_,_)=>{
                if(nav==301)button.Focus(FocusState.Programmatic);
            };
            button.Click+=(_,_)=>Send(id);
            col.Children.Add(button);
        }
        void Group(string s){var t=Text(s,13,Gray);t.Margin=new Thickness(13,12,0,3);col.Children.Add(t);}
        Row(307,"\uE77B",name);Group("输入设置");Row(301,"\uE713","常规");Row(302,"\uE790","外观");
        Row(303,"\uE765","快捷键");Row(304,"\uE72E","隐私");Group("我的资料");
        Row(101,"\uE736","个人词库");Row(308,"\uE8BD","常用短语");Row(102,"\uE77F","剪贴板");
        Group("系统");Row(306,"\uE895","更新");Row(305,"\uE946","关于");
        side.Content=col;
    }
    internal void Update(string json){
        if(lastData==json)return;
        using var doc=JsonDocument.Parse(json);
        view=doc.RootElement.Clone();
        var next=Num(view,"nav");var a=view.GetProperty("account");
        var page=Num(a,"page");bool change=next!=nav;
        if(change){arrangedNav=-1;manage=false;previewTag="";currentId="";main.ChangeView(null,0,null,true);}
        nav=next;
        Navigation(a);
        updating=true;
        try{
            bool full=nav is 301 or 307 or 102;
            main.Visibility=full?Visibility.Visible:Visibility.Collapsed;
            if(nav==301){if(change)main.Content=General();else PgApply();}
            else if(nav==307){
                if(change||page!=accountPage||!RefreshFields()){
                    main.Content=Account();main.ChangeView(null,0,null,true);
                }
            }else if(nav==102){
                if(change){PgBegin(0);BuildClip();}
                else RenderClip();
            }else if(change){PgBegin(0);main.Content=null;}
            if(change&&nav!=102){search=null;header=null;items=null;preview=null;}
            lastData=json;
            accountPage=page;
        }finally{updating=false;}
    }
    private JsonElement Clip => view.GetProperty("clip");
    private void BuildClip(){
        var body=Stack(14);
        body.Children.Add(Pair(Text("剪贴板",28,Ink,true),ButtonOf(manage?"返回列表":"管理设置",()=>{
            manage=!manage;BuildClip();
        })));
        header=Stack(9);body.Children.Add(header);
        if(manage){items=categories=null;preview=null;search=null;}
        else{
            search=new TextBox{PlaceholderText="搜索记录",Width=169,MaxLength=256,CornerRadius=new CornerRadius(8)};
            AutomationProperties.SetAutomationId(search,"HistorySearch");
            var input=search;
            input.Loaded+=(_,_)=>{if(nav==102&&input==search)input.Focus(FocusState.Programmatic);};
            search.TextChanged+=(_,_)=>{if(!updating)Send(104,search.Text);};
            var top=categories=new StackPanel{Orientation=Orientation.Horizontal,Spacing=3};
            for(int i=0;i<3;i++){
                int index=i;
                var b=ButtonOf(new[]{"最近","已置顶","收藏夹"}[i],()=>Send(105+index));
                b.Padding=new Thickness(8,6,8,6);top.Children.Add(b);
            }
            body.Children.Add(Pair(top,search));items=Stack(5);preview=new Border();
            var cols=new Grid{MinHeight=340,ColumnSpacing=15};
            cols.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(4,GridUnitType.Star)});
            cols.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(6,GridUnitType.Star)});
            cols.Children.Add(items);Grid.SetColumn(preview,1);cols.Children.Add(preview);
            body.Children.Add(Card(cols,12));
        }
        main.Content=body;previewTag="";
        RenderClip();
    }
    private int profileEpoch=-1;
    private StackPanel? categories;
    private void RenderClip(){
        var data=Clip;var hist=data.GetProperty("history");
        if(profileEpoch!=Num(data,"profileEpoch")){
            profileEpoch=Num(data,"profileEpoch");
            items?.Children.Clear();
            if(preview!=null)preview.Child=null;
            currentId=previewTag="";
        }
        var on=Flag(hist,"enabled");var active=Flag(hist,"active");
        var head=header!;head.Children.Clear();
        var status=Stack(3);status.Children.Add(Text("自动记录",18,Ink,true));
        status.Children.Add(Text(hist.TryGetProperty("error",out _)?"设置暂不可用，请重试":on?
            active?"仅保存在本机  ·  7 天后到期":"等待监听  ·  锁屏或关闭学习时暂停":"已关闭  ·  仍可手动保存",14,Gray));
        var toggle=new ToggleSwitch{IsOn=on,OnContent="",OffContent="",MinWidth=0,Width=52,IsEnabled=!Flag(view,"busy")};
        AutomationProperties.SetName(toggle,"自动记录");AutomationProperties.SetAutomationId(toggle,"HistoryEnabled");
        toggle.Toggled+=(_,_)=>{if(!updating&&toggle.IsOn!=on){toggle.IsOn=on;Send(500);}};
        head.Children.Add(Card(Pair(status,toggle),15,Pale));
        var note=Str(data,"message");
        if(note.Length>0)head.Children.Add(Text(note,14,Flag(data,"warning")?Red:Green));
        if(manage){
            var info=Stack(13);
            info.Children.Add(Text("保留时间",17,Ink,true));info.Children.Add(Text("临时记录保留 7 天，置顶不续期。收藏为独立副本。",15,Gray));
            info.Children.Add(Text("隐私保护",17,Ink,true));
            info.Children.Add(Text("仅记录纯文字。跳过敏感标记、疑似验证码和超过 8192 个 UTF-16 单元的内容。无法识别所有秘密，请勿复制口令。",15,Gray));
            info.Children.Add(Text("登录 Windows 后自动启动。关闭设置、切换输入法仍会记录，停用期间不补录。",15,Gray));
            var n=Num(data,"localCount");
            var clear=ButtonOf("清空本机临时记录…",()=>Send(502),false,Red);clear.IsEnabled=n>0;
            info.Children.Add(Pair(Text("本机临时记录  "+n+" 条"),clear));head.Children.Add(Card(info));return;
        }
        if(!on||!active)head.Children.Add(ButtonOf("保存当前文本",()=>Send(103)));
        if(Flag(data,"new"))head.Children.Add(ButtonOf("有新记录  ·  查看最新",()=>Send(501)));
        var query=Str(data,"query");
        if(search!.Text!=query){
            bool was=updating;updating=true;search.Text=query;updating=was;
        }
        var tab=Num(data,"tab");
        if(categories!=null)for(int i=0;i<3;i++){
            var chip=(Button)categories.Children[i];chip.Background=Brush(i==tab?Pale:White);chip.Foreground=Brush(i==tab?Blue:Gray);
        }
        if(!Flag(data,"ready")&&Flag(view,"busy"))return;
        var list=items!;list.Children.Clear();
        var rows=data.GetProperty("rows").EnumerateArray().ToArray();
        var row=data.GetProperty("preview");
        currentId=Str(row,"id");selected=0;
        if(!Flag(data,"ready")){
            list.Children.Add(ButtonOf("重新加载",()=>Send(110)));
        }else if(rows.Length==0){
            list.Children.Add(Text(query!=""?"没有找到记录":tab==2?"暂无收藏":tab==1?"暂无置顶":on?"已开启，等待下一次复制":"还没有记录",16,Gray,true));
            if(query!="")list.Children.Add(ButtonOf("清除搜索",()=>search!.Text=""));
        }
        for(int i=0;i<rows.Length;i++){
            var rec=rows[i];var id=Str(rec,"id");bool chosen=currentId==id;
            var label=Str(rec,"text").Split('\n','\r')[0];
            if(chosen)selected=i;
            var group=Stack(4);var title=Text(label,15,chosen?Blue:Ink,true);
            title.MaxLines=1;title.TextTrimming=TextTrimming.CharacterEllipsis;group.Children.Add(title);
            var born=DateTimeOffset.FromUnixTimeMilliseconds(rec.GetProperty("created").GetInt64()).ToLocalTime();
            var age=DateTimeOffset.Now-born;
            var time=age.TotalMinutes is >=0 and <1?"刚刚":born.Date==DateTime.Today?born.ToString("HH:mm"):born.ToString("MM-dd HH:mm");
            group.Children.Add(Text(time+(Flag(rec,"pinned")?"   已置顶":i==0&&tab==0&&Flag(rec,"local")&&query==""&&Num(data,"page")==0?"   最新复制":""),13,Gray));
            var item=new Button{Content=group,HorizontalAlignment=Align.Stretch,HorizontalContentAlignment=Align.Stretch,Background=Brush(chosen?Pale:White),
                BorderBrush=Brush(chosen?Blue:Edge),BorderThickness=chosen?new Thickness(3,0,0,0):new Thickness(0,0,0,1),
                CornerRadius=new CornerRadius(8),Padding=new Thickness(10,7,7,7)};
            item.Click+=(_,_)=>Send(503,id);
            item.KeyDown+=(_,e)=>{
                int dest=selected+(e.Key==VirtualKey.Up?-1:e.Key==VirtualKey.Down?1:0);
                if(dest!=selected&&dest>=0&&dest<rows.Length){e.Handled=true;focusRow=true;Send(503,Str(rows[dest],"id"));}
            };
            list.Children.Add(item);
            if(chosen&&focusRow){item.Focus(FocusState.Keyboard);focusRow=false;}
        }
        var page=Num(data,"page");
        if(page>0||Num(data,"total")>rows.Length){
            var controls=new StackPanel{Spacing=5,Orientation=Orientation.Horizontal};
            if(page>0)controls.Children.Add(ButtonOf("上一页",()=>Send(111)));
            if((page+1)*Num(data,"size")<Num(data,"total"))controls.Children.Add(ButtonOf("下一页",()=>Send(112)));
            list.Children.Add(controls);
        }
        var tag=row.GetRawText()+Flag(data,"cloud");
        if(previewTag==tag)return;
        previewTag=tag;
        if(currentId==""){
            preview!.Child=Text(rows.Length>0?"记录已变化，请重新选择。":"选择左侧记录后，可在这里查看全文。",15,Gray);return;
        }
        var chosenId=currentId;
        void Do(int command)=>Send(command,chosenId);
        var detail=Stack(12);
        var actions=new StackPanel{Orientation=Orientation.Horizontal,Spacing=2};
        void Tool(string glyph,string hint,int command){
            var b=ButtonOf("",()=>Do(command));b.Content=Icon(glyph);b.Padding=new Thickness(7);
            AutomationProperties.SetName(b,hint);ToolTipService.SetToolTip(b,hint);actions.Children.Add(b);
        }
        if(tab!=2){
            Tool("\uE718",Flag(row,"pinned")?"取消置顶":"置顶",505);
            Tool(Str(row,"favorite")==""?"\uE734":"\uE735",Str(row,"favorite")==""?"另存到收藏夹":"查看收藏",506);
        }
        var menu=new MenuFlyout();
        void More(string label,int command){var item=new MenuFlyoutItem{Text=label};item.Click+=(_,_)=>Do(command);menu.Items.Add(item);}
        if(Flag(row,"local"))More(Flag(data,"cloud")?"保存到云剪贴板…":"前往账户开启云剪贴板",509);
        More("编辑…",508);More("删除…",507);
        var more=ButtonOf("…",()=>{});more.Flyout=menu;more.Padding=new Thickness(9,4,9,4);
        AutomationProperties.SetName(more,"更多操作");actions.Children.Add(more);
        detail.Children.Add(Pair(Text(tab==2?"收藏副本":"内容预览",14,Gray),actions,3));
        var full=Text(Str(row,"text"),17);full.IsTextSelectionEnabled=true;full.LineHeight=29;
        AutomationProperties.SetAutomationId(full,"HistoryPreview");
        detail.Children.Add(new ScrollViewer{Content=full,Height=246,HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled});
        detail.Children.Add(Pair(Text(tab==2?"独立收藏":Flag(row,"local")?"仅本机":"手动保存的副本",14,Gray),ButtonOf("复制",()=>Do(504),true)));
        preview!.Child=detail;
    }
    private bool focusRow;
}
