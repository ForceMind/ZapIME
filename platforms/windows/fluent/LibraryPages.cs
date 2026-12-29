// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private Button? order,addRecord;
    private ComboBox? source;
    private void BuildLibrary()
    {
        bool word=nav==101;
        var page=Stack(16);
        addRecord=ButtonOf(word?"＋ 添加词条":"＋ 添加短语",()=>Send(103),true);
        PgId(addRecord,103);
        page.Children.Add(Pair(Text(word?"个人词库":"常用短语",26,Ink,true),addRecord));
        var query=search=new TextBox{
            PlaceholderText=word?"搜索词条或拼音":"搜索短语或快捷码",
            CornerRadius=new CornerRadius(8),MaxLength=256,HorizontalAlignment=Align.Stretch
        };
        PgId(query,104);
        AutomationProperties.SetName(query,query.PlaceholderText);
        query.TextChanged+=(_,_)=>{if(!updating&&search==query)Send(104,query.Text);};
        query.Loaded+=(_,_)=>{if(query==search)query.Focus(FocusState.Programmatic);};
        order=ButtonOf("最近修改",()=>{});
        AutomationProperties.SetName(order,"选择排序或筛选");
        var choices=new MenuFlyout();
        void Choice(string label,int id){
            var action=new MenuFlyoutItem{Text=label};
            action.Click+=(_,_)=>Send(id);choices.Items.Add(action);
        }
        Choice("最近修改",105);
        if(word)Choice("仅看置顶",106);
        Choice("最近使用",107);
        order.Flyout=choices;
        if(word){
            var filter=source=new ComboBox{MinWidth=116,CornerRadius=new CornerRadius(8)};
            AutomationProperties.SetName(filter,"词条来源");
            foreach(string name in new[]{"全部来源","手动添加","自动学习"})filter.Items.Add(name);
            filter.SelectionChanged+=(_,_)=>{
                if(!updating&&source==filter&&filter.SelectedIndex>=0)Send(520+filter.SelectedIndex);
            };
            page.Children.Add(Pair(query,PgActions(filter,order)));
        }else{
            source=null;
            page.Children.Add(Pair(query,order));
        }
        header=Stack(8);page.Children.Add(header);
        items=Stack(0);page.Children.Add(Card(items,0));
        main.Content=page;
    }

    private void RenderLibrary()
    {
        var data=PgValue(view,"library");
        if(data.ValueKind!=JsonValueKind.Object)return;
        bool word=nav==101,ready=Flag(data,"ready"),busy=Flag(view,"busy");
        var query=Str(data,"query");
        if(search!.Text!=query)search.Text=query;
        if(source!=null)source.SelectedIndex=Num(data,"source");
        order!.Content=Num(data,"tab") switch{1=>"仅看置顶  ⌄",2=>"最近使用  ⌄",_=>"最近修改  ⌄"};
        addRecord!.IsEnabled=ready&&!busy;
        var info=header!;info.Children.Clear();
        var notice=Str(data,"message");
        if(notice!=""||Flag(data,"undo")||Flag(data,"focused")){
            var hint=Text(notice,14,Flag(data,"warning")?Red:Green);
            if(Flag(data,"undo"))info.Children.Add(Pair(hint,ButtonOf("撤销",()=>Send(109))));
            else info.Children.Add(hint);
            if(Flag(data,"focused"))info.Children.Add(ButtonOf("显示全部",()=>Send(114)));
        }
        var table=items!;table.Children.Clear();
        if(!ready){
            table.Children.Add(Card(busy||Flag(data,"loading")?Text("正在读取…",15,Gray):ButtonOf("重新加载",()=>Send(110))));
            return;
        }
        var rows=data.GetProperty("rows");
        if(rows.GetArrayLength()==0){
            var empty=Stack(12);
            bool limited=query.Length>0||Num(data,"tab")!=0||(word&&Num(data,"source")!=0);
            empty.Children.Add(Text(limited?"没有匹配的记录":word?"还没有个人词条":"还没有常用短语",17,Ink,true));
            if(query!="")empty.Children.Add(ButtonOf("清空搜索",()=>search.Text=""));
            else if(limited)empty.Children.Add(Text("可切换来源或查看全部记录。",14,Gray));
            else empty.Children.Add(Text(word?"添加常用的词语和拼音。":"添加短语并设置快捷码。",14,Gray));
            table.Children.Add(Card(empty,24));
        } else {
            TextBlock Cell(string text,bool strong=false,uint color=Gray){
                var t=Text(text,14,color,strong);
                t.MaxLines=1;t.TextTrimming=TextTrimming.CharacterEllipsis;return t;
            }
            void Row(bool head,bool highlighted,params UIElement[] cells){
                var line=new Grid{ColumnSpacing=9,MinHeight=head?42:54,Padding=new Thickness(14,3,10,3),
                    Background=Brush(highlighted?Pale:head?CanvasColor:White)};
                var widths=word?new[]{30,28,20,20,0}:new[]{50,24,20,0};
                for(int i=0;i<cells.Length;i++){
                    line.ColumnDefinitions.Add(new ColumnDefinition{Width=widths[i]==0?
                        new GridLength(38):new GridLength(widths[i],GridUnitType.Star)});
                    Grid.SetColumn((FrameworkElement)cells[i],i);line.Children.Add(cells[i]);
                }
                table.Children.Add(line);table.Children.Add(PgRule());
            }
            if(word)Row(true,false,Cell("词条"),Cell("拼音"),Cell("来源"),Cell("添加时间"),Cell(""));
            else Row(true,false,Cell("短语内容"),Cell("快捷码"),Cell("添加时间"),Cell(""));
            foreach(var rec in rows.EnumerateArray()){
                string id=Str(rec,"id");
                // A menu can remain open over a refresh: never dispatch a row number.
                string token=id+":"+rec.GetProperty("rev").GetRawText()+":"+data.GetProperty("profileEpoch").GetRawText();
                bool pinned=Flag(rec,"pinned"),learned=Flag(rec,"learned");
                var menu=new MenuFlyout();
                void ActionItem(string title,int command){
                    var item=new MenuFlyoutItem{Text=title};
                    item.Click+=(_,_)=>Send(command,token);menu.Items.Add(item);
                }
                if(!learned)ActionItem("编辑…",524);
                if(word)ActionItem(pinned?"取消置顶":"置顶",523);
                ActionItem(learned?"删除学习记录…":"删除…",525);
                var action=ButtonOf("⋯",()=>{});
                action.Flyout=menu;action.IsEnabled=!busy;action.Padding=new Thickness(6,3,6,3);
                action.BorderThickness=new Thickness(0);AutomationProperties.SetName(action,"更多操作");
                var label=Cell((pinned?"↑  ":"")+Str(rec,"text").Replace('\n',' ').Replace('\r',' '),word,Ink);
                var code=Cell(word?Str(rec,"spelling"):Str(rec,"code"),false,word?Gray:Blue);
                if(code.Text.Length==0)code.Text=word?Str(rec,"code"):"待分配";
                var created=DateTimeOffset.FromUnixTimeMilliseconds(rec.GetProperty("created").GetInt64()).ToLocalTime();
                var date=Cell(created.ToString(created.Date==DateTime.Today?"HH:mm":"MM-dd"));
                if(word)Row(false,id==Str(data,"highlight"),label,code,Cell(learned?"自动学习":"手动添加"),date,action);
                else Row(false,id==Str(data,"highlight"),label,code,date,action);
            }
        }
        int index=Num(data,"page"),count=Num(data,"total"),size=Math.Max(1,Num(data,"size"));
        var back=ButtonOf("‹",()=>Send(111));var next=ButtonOf("›",()=>Send(112));
        back.IsEnabled=!busy&&index>0;next.IsEnabled=!busy&&(index+1)*size<count;
        AutomationProperties.SetName(back,"上一页");AutomationProperties.SetName(next,"下一页");
        var foot=Pair(Text($"共 {count} "+(word?"个词条":"条短语"),14,Gray),
            PgActions(back,Text($"{index+1} / {Math.Max(1,(count+size-1)/size)}",14),next));
        foot.Margin=new Thickness(15,8,12,8);table.Children.Add(foot);
        if(word&&Num(data,"learned")>0){
            var clear=ButtonOf("清除学习记录…",()=>Send(108),false,Red);
            clear.IsEnabled=!busy;
            table.Children.Add(Card(Pair(Text("保留手动添加的词条",14,Gray),clear),12,CanvasColor));
        }
    }
}
