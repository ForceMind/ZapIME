// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Globalization;
using System.Linq;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Windows.System;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private sealed record Segment(long at,string text);
    private sealed record Entry(long id,long version,string app,long last,long expires,Segment[] parts);
    private static DateTime Local(long stamp)=>DateTimeOffset.FromUnixTimeMilliseconds(stamp).LocalDateTime;
    private static string DayTitle(long at){
        var date=Local(at).Date;
        return (date-DateTime.Today).Days switch{
            -1=>"昨天",0=>"今天",1=>"明天",_=>date.ToString("M 月 d 日")
        };
    }
    private static int Elements(string s){
        int count=0;
        var parts=StringInfo.GetTextElementEnumerator(s);
        while(parts.MoveNext())if(!string.IsNullOrWhiteSpace(parts.GetTextElement()))++count;
        return count;
    }
    private static string DisplayApp(string name)=>name.EndsWith(".exe",StringComparison.OrdinalIgnoreCase)?name[..^4]:name;
    private void FetchHistory()
    {
        if(nav!=541||jResults==null)return;
        if(jReading){jAgain=true;return;}
        jReading=true;
        var query=jQuery;var app=jApp;int start=jStart;
        JournalRequest(new{op="list",query,app,start},raw=>{
            jReading=false;
            if(jAgain||query!=jQuery||app!=jApp||start!=jStart){
                jAgain=false;jDebounce?.Stop();FetchHistory();return;
            }
            if(raw.TryGetProperty("error",out _)){JournalFailure();return;}
            if(start>0&&Num(raw,"total")<=start){jStart=Math.Max(0,start-12);FetchHistory();return;}
            jResults?.Invoke(raw);
        });
    }
    private void HistoryPage(StackPanel page,Policy p,bool paused)
    {
        var info=Stack(4);
        info.Children.Add(PgActions(Text("输入防丢",17,Ink,true),
            Text(paused?"● 保存暂停":p.history?"● 正在记录":"已停用",13,paused?Red:p.history?Green:Gray)));
        info.Children.Add(Text(p.history?$"仅保存闪电确认上屏的文字，{Duration(p.hours)}后自动删除。按 {ChordName(p.key)} 找回。"
            :"仅在开启后记录。已有内容仍可复制，保留到原到期时间。",14,Gray));
        var top=Pair(info,JournalSwitch(p,true));top.VerticalAlignment=VerticalAlignment.Center;
        var hero=new Grid{ColumnSpacing=12};
        hero.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});hero.ColumnDefinitions.Add(new ColumnDefinition());
        hero.Children.Add(Folder(70));Grid.SetColumn(top,1);hero.Children.Add(top);
        page.Children.Add(Card(hero,12,Pale));
        var box=new TextBox{Text=jQuery,PlaceholderText="搜索输入内容",MaxLength=128,IsSpellCheckEnabled=false,
            IsTextPredictionEnabled=false,CornerRadius=new CornerRadius(7)};
        AutomationProperties.SetName(box,"搜索输入内容");
        var filter=new ComboBox{Width=108};AutomationProperties.SetName(filter,"按应用筛选");
        var results=Stack(5);var details=new Border{Padding=new Thickness(16,12,16,12),
            BorderBrush=Brush(Edge),BorderThickness=new Thickness(1,0,0,0)};
        var list=Stack(10);
        list.Padding=new Thickness(10,12,10,12);
        list.Children.Add(Pair(box,filter,6));
        list.Children.Add(PgRule());
        list.Children.Add(new ScrollViewer{Content=results,MaxHeight=360});
        var footer=Stack(4);list.Children.Add(footer);
        var panel=new Grid();
        panel.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(41,GridUnitType.Star),MinWidth=238});
        panel.ColumnDefinitions.Add(new ColumnDefinition{Width=new GridLength(59,GridUnitType.Star)});
        Grid.SetColumn(details,1);panel.Children.Add(list);panel.Children.Add(details);
        page.Children.Add(Card(panel,0));
        var timer=Root.DispatcherQueue.CreateTimer();jDebounce=timer;
        timer.Interval=TimeSpan.FromMilliseconds(230);timer.IsRepeating=false;
        timer.Tick+=(_,_)=>FetchHistory();
        jExpiry=Root.DispatcherQueue.CreateTimer();jExpiry.IsRepeating=false;
        jExpiry.Tick+=(_,_)=>{
            jDialog?.Hide();jId=0;details.Child=null;results.Children.Clear();footer.Children.Clear();
            JournalNote("记录已过期，正在重新加载。");FetchHistory();
        };
        bool composing=false,binding=false;
        void Filter(bool delay=false){
            if(binding||composing)return;
            jQuery=box.Text;jId=0;jStart=0;
            jDebounce?.Stop();details.Child=null;results.Children.Clear();footer.Children.Clear();
            JournalNote("");results.Children.Add(Text("正在查找…",14,Gray));
            if(delay)timer.Start();else FetchHistory();
        }
        box.TextCompositionStarted+=(_,_)=>{composing=true;timer.Stop();};
        box.TextCompositionEnded+=(_,_)=>{composing=false;Filter(true);};
        box.TextChanged+=(_,_)=>Filter(true);
        filter.SelectionChanged+=(_,_)=>{
            if(binding||filter.SelectedIndex<0)return;
            jApp=filter.SelectedIndex==0?"":(string)filter.SelectedItem;Filter();
        };
        jResults=raw=>{
            if(Num(raw.GetProperty("policy"),"rev")!=p.rev){StartJournal();return;}
            var rows=raw.GetProperty("rows").Deserialize<Entry[]>()!;
            var apps=raw.GetProperty("apps").Deserialize<string[]>()!.ToList();
            if(jApp!=""&&!apps.Contains(jApp))apps.Add(jApp);
            apps.Insert(0,"全部应用");binding=true;
            filter.ItemsSource=apps;filter.SelectedIndex=jApp==""?0:apps.IndexOf(jApp);binding=false;
            int total=Num(raw,"total");
            results.Children.Clear();footer.Children.Clear();details.Child=null;
            journalLoading=false;
            jExpiry?.Stop();
            if(total>12){
                var prev=ButtonOf("上一页",()=>{jStart-=12;jId=0;FetchHistory();});
                var next=ButtonOf("下一页",()=>{jStart+=12;jId=0;FetchHistory();});
                prev.IsEnabled=jStart>0;next.IsEnabled=jStart+rows.Length<total;
                footer.Children.Add(Pair(Text($"{jStart/12+1} / {(total+11)/12}",13,Gray),PgActions(prev,next)));
            }
            if(jQuery!=""||jApp!="")
                footer.Children.Add(ButtonOf("清除搜索和筛选",()=>{binding=true;box.Text="";jApp="";binding=false;Filter();}));
            if(rows.Length==0){
                bool narrowed=jQuery!=""||jApp!="";
                results.Children.Add(Text(narrowed?"未找到匹配的记录":"暂无输入历史",15,Gray));
                details.Child=Text(narrowed?"换个关键词或查看全部应用。到期的文字无法再搜索。":
                    p.history?"在支持的输入框通过闪电确认上屏后，这里会出现记录。":"开启输入防丢后，可在这里找回已保存的文字。",15,Gray);
                return;
            }
            long remaining=rows.Min(x=>x.expires)-DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
            if(remaining<=0){FetchHistory();return;}
            jExpiry!.Interval=TimeSpan.FromMilliseconds(remaining);jExpiry.Start();
            int selectedIndex=Math.Max(0,Array.FindIndex(rows,x=>x.id==jId));
            var buttons=new Button[rows.Length];
            void Select(int index,bool focus){
                selectedIndex=index;
                jId=rows[index].id;
                for(int i=0;i<buttons.Length;i++){
                    buttons[i].Background=Brush(i==index?Pale:White);
                    buttons[i].BorderBrush=Brush(i==index?Blue:White);
                }
                if(focus)buttons[index].Focus(FocusState.Keyboard);
                HistoryDetails(details,rows[index],p,false);
            }
            string previous="";
            for(int i=0;i<rows.Length;i++){
                var entry=rows[i];int index=i;
                var day=DayTitle(entry.last);
                if(day!=previous){results.Children.Add(Text(day,13,Gray,true));previous=day;}
                var body=Stack(3);
                body.Children.Add(Pair(Text(DisplayApp(entry.app),15,Ink,true),Text(Local(entry.last).ToString("HH:mm"),12,Gray)));
                var snippet=entry.parts.FirstOrDefault(part=>part.text.Contains(jQuery,StringComparison.OrdinalIgnoreCase))??entry.parts[0];
                int hit=snippet.text.IndexOf(jQuery,StringComparison.OrdinalIgnoreCase);
                int cut=Math.Max(0,hit-6);
                if(cut>0&&char.IsLowSurrogate(snippet.text[cut]))--cut;
                var preview=Text(cut>0?"…"+snippet.text[cut..]:snippet.text,13,Gray);
                preview.MaxLines=1;preview.TextTrimming=TextTrimming.CharacterEllipsis;
                body.Children.Add(preview);
                var row=new Button{Content=body,HorizontalContentAlignment=Align.Stretch,HorizontalAlignment=Align.Stretch,
                    Padding=new Thickness(11,9,10,9),CornerRadius=new CornerRadius(8),BorderThickness=new Thickness(3,0,0,0)};
                row.Click+=(_,_)=>Select(index,false);
                row.PreviewKeyDown+=(_,e)=>{
                    if(e.Key is not (VirtualKey.Up or VirtualKey.Down))return;
                    e.Handled=true;Select(Math.Clamp(selectedIndex+(e.Key==VirtualKey.Down?1:-1),0,rows.Length-1),true);
                };
                buttons[i]=row;results.Children.Add(row);
            }
            Select(selectedIndex,false);
        };
        FetchHistory();
    }
    private void HistoryDetails(Border host,Entry row,Policy p,bool choosing)
    {
        var detail=Stack(12);
        var heading=Stack(3);
        heading.Children.Add(Text(DisplayApp(row.app),17,Ink,true));
        heading.Children.Add(Text($"{DayTitle(row.last)}  {Local(row.parts[0].at):HH:mm} – {Local(row.last):HH:mm}",13,Gray));
        var lengths=row.parts.Select(s=>Elements(s.text)).ToArray();
        detail.Children.Add(Pair(heading,Text($"{lengths.Length} 个片段  ·  {lengths.Sum()} 字",13,Gray)));
        detail.Children.Add(PgRule());
        var lines=Stack(14);
        var check=new CheckBox[row.parts.Length];
        var summary=Text("",13,Blue,true);
        var copy=ButtonOf(choosing?"复制所选":"复制全文",()=>{},true);
        int[] Indices()=>Enumerable.Range(0,row.parts.Length).Where(i=>!choosing||check[i].IsChecked==true).ToArray();
        void Count(){
            var ids=Indices();copy.IsEnabled=ids.Length!=0;
            summary.Text=$"已选 {ids.Length} 段，共 {ids.Sum(i=>lengths[i])} 字";
        }
        void Render(bool picking)=>HistoryDetails(host,row,p,picking);
        FrameworkElement? firstMatch=null;
        for(int i=0;i<row.parts.Length;i++){
            var part=row.parts[i];int index=i;
            var line=Stack(5);
            line.Children.Add(Text($"●  {Local(part.at):HH:mm}",12,Blue));
            var text=Text(part.text,15);
            int hit=part.text.IndexOf(jQuery,StringComparison.OrdinalIgnoreCase);
            if(jQuery.Length>0&&hit>=0){
                var highlighter=new TextHighlighter{Background=Brush(Pale),Foreground=Brush(Blue)};
                highlighter.Ranges.Add(new Microsoft.UI.Xaml.Documents.TextRange{StartIndex=hit,Length=jQuery.Length});
                text.TextHighlighters.Add(highlighter);firstMatch??=line;
            }
            line.Children.Add(text);
            if(!choosing){lines.Children.Add(line);continue;}
            var tick=new CheckBox{Content=line,HorizontalContentAlignment=Align.Stretch,HorizontalAlignment=Align.Stretch};
            tick.Click+=(_,_)=>Count();
            tick.PreviewKeyDown+=(_,e)=>{
                if(e.Key==VirtualKey.Escape){e.Handled=true;Render(false);}
                if(e.Key is not (VirtualKey.Up or VirtualKey.Down))return;
                e.Handled=true;check[Math.Clamp(index+(e.Key==VirtualKey.Down?1:-1),0,check.Length-1)].Focus(FocusState.Keyboard);
            };
            check[i]=tick;lines.Children.Add(tick);
        }
        if(choosing)Count();
        if(firstMatch!=null)firstMatch.Loaded+=(sender,_)=>((FrameworkElement)sender).StartBringIntoView();
        detail.Children.Add(new ScrollViewer{Content=lines,MinHeight=184,MaxHeight=286});
        detail.Children.Add(choosing?summary:Text($"{DayTitle(row.expires)} {Local(row.expires):HH:mm} 自动删除",13,Gray));
        detail.Children.Add(PgRule());
        var actions=PgActions(ButtonOf(choosing?"取消":"选择片段",()=>Render(!choosing)),copy);
        copy.Click+=(_,_)=>{
            var indices=Indices();
            if(indices.Length==0)return;
            copy.IsEnabled=false;
            JournalRequest(new{op="copy",p.rev,row.id,row.version,parts=indices},raw=>{
                if(Flag(raw,"copied"))JournalNote("已复制，可返回目标应用粘贴。");
                else if(Str(raw,"error")=="changed"){StartJournal("该记录已更新或过期，请重新选择。",true);return;}
                else JournalNote("复制失败，请确认剪贴板可用后重试。",true);
                copy.IsEnabled=!choosing||Indices().Length>0;
            });
        };
        if(choosing){actions.HorizontalAlignment=Align.Right;detail.Children.Add(actions);}
        else {
            var delete=ButtonOf("删除",()=>ConfirmJournal($"删除 {DisplayApp(row.app)} 的这条记录？",
                $"{DayTitle(row.last)} {Local(row.last):HH:mm}，共 {row.parts.Length} 个片段。删除后无法恢复，统计不变。","删除",
                ()=>ChangeJournal(new{op="remove",p.rev,row.id,row.version},"已删除这条记录。")),false,Red);
            delete.Padding=new Thickness(6);
            detail.Children.Add(Pair(delete,actions,5));
        }
        host.Child=detail;
    }
}
