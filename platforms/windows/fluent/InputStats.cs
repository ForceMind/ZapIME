// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Linq;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.System;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private void ClearStatistics(Policy p)=>ConfirmJournal("清空全部输入统计？",
        "将删除本机全部时段的输入字数、用时和选词汇总，无法撤销。统计开关、输入历史和候选记忆不变。",
        "清空统计",()=>ChangeJournal(new{op="clearStats",p.rev},"已清空全部时段的输入统计。"));
    private static Grid JColumns(params UIElement[] cells)
    {
        var grid=new Grid{ColumnSpacing=8};
        for(int i=0;i<cells.Length;i++){
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            Grid.SetColumn((FrameworkElement)cells[i],i);grid.Children.Add(cells[i]);
        }
        return grid;
    }
    private static double? Metric(long[]? values,int index)
    {
        if(values==null)return null;
        long samples=values[3]+values[5]+values[7],hits=values[4]+values[6]+values[8];
        return index switch{
            0=>values[1],
            1 when values[2]>0=>Math.Round(60000d*values[1]/values[2],MidpointRounding.AwayFromZero),
            2 when samples>0=>Math.Round(100d*hits/samples,1,MidpointRounding.AwayFromZero),
            _=>null
        };
    }
    private static string JNumber(double? value,int index)=>value?.ToString(index==2?"F1":"#,0")??"—";
    private void StatisticsPage(StackPanel page,Policy p,JsonElement raw)
    {
        var daily=raw.GetProperty("days").Deserialize<long[][]>()!;
        if(!p.stats){
            page.Children.Add(Card(PgSettingRow(daily.Length==0?"尚未开启输入统计":"已停用输入统计",
                ButtonOf("开启统计",()=>Configure(p with{stats=true}),true),
                "只累计启用期间的汇总，不读取历史、剪贴板或词库进行补算。"),18,Pale));
            if(daily.Length==0)return;
        }
        var area=Stack(14);
        page.Children.Add(area);
        void Draw(){
            area.Children.Clear();
            var today=DateTime.Today;
            var start=today.AddDays(1-jPeriod);
            string range=jPeriod==1?today.ToString("M 月 d 日"):$"{start:M 月 d 日} – {today:M 月 d 日}";
            var tabs=PgActions();
            foreach(int period in new[]{1,7,30}){
                var tab=ButtonOf(period==1?"今天":$"近 {period} 天",()=>{jPeriod=period;Draw();},period==jPeriod);
                tabs.Children.Add(tab);
            }
            area.Children.Add(Pair(tabs,Text(range,14,Gray)));
            var values=Enumerable.Range(0,jPeriod).Select(i=>daily.FirstOrDefault(d=>d[0]==jPeriod-1-i)).ToArray();
            int covered=values.Count(d=>d!=null);
            var sum=covered==0?null:Enumerable.Range(0,10).Select(i=>values.Sum(d=>d?[i]??0)).ToArray();
            string[] titles={"输入字数","平均速度","首选命中率"},units={"字","字/分钟","%"};
            string[] hints={
                "按闪电确认上屏的可见字素计，含标点。组合表情算 1 字，不含空白、粘贴及找回。",
                "区间总字数 ÷ 有效分钟，取整。从拼写开始累计至确认上屏，每次操作间隔最多计 10 秒。取消的拼写不计。",
                "选中原始首选的次数 ÷ 可判定类型的选词总次数。翻页或切换高亮行不改变原始排名。"
            };
            var panel=Stack(12);
            var metrics=new Button[3];
            for(int i=0;i<3;++i){
                int k=i;
                var metric=Stack(5);uint color=jMetric==i?Blue:Ink;
                metric.Children.Add(Text(titles[i],14,jMetric==i?Blue:Gray,true));
                var n=Metric(sum,i);
                metric.Children.Add(PgActions(Text(JNumber(n,i),26,color,true),Text(n.HasValue?units[i]:"",13,Gray)));
                var b=new Button{Content=metric,HorizontalAlignment=Align.Stretch,HorizontalContentAlignment=Align.Stretch,
                    Background=Brush(White),Padding=new Thickness(5,3,5,9),BorderBrush=Brush(jMetric==i?Blue:Edge),
                    BorderThickness=new Thickness(0,0,0,jMetric==i?3:1)};
                b.Click+=(_,_)=>{jMetric=k;Draw();};
                ToolTipService.SetToolTip(b,hints[k]);metrics[i]=b;
            }
            panel.Children.Add(JColumns(metrics));
            var chart=Stack(6);
            var data=values.Select(v=>Metric(v,jMetric)).ToArray();
            var maximum=jMetric==2?100:Math.Max(1,data.Max()??0);
            var info=Text("",14,Blue,true);
            info.HorizontalAlignment=Align.Center;
            chart.Children.Add(info);
            var bars=new Button[jPeriod];
            var tracks=new Border[jPeriod];
            string Description(int i){
                var v=values[i];
                string coverage=v==null?"未统计":v[9]!=0?"部分时段":"";
                string label=JNumber(data[i],jMetric)+(data[i].HasValue?units[jMetric]:"");
                return $"{start.AddDays(i):M 月 d 日}    {label}    {coverage}";
            }
            void Highlight(int index){
                info.Text=Description(index);
                for(int k=0;k<bars.Length;k++)tracks[k].Background=Brush(k==index?Blue:0x86B6FF);
            }
            for(int i=0;i<jPeriod;i++){
                int index=i;
                var block=Stack(5);
                var bar=new Border{Height=data[i] is >0?Math.Max(3,126*data[i]!.Value/maximum):0,MaxWidth=55,
                    VerticalAlignment=VerticalAlignment.Bottom,CornerRadius=new CornerRadius(jPeriod>7?2:5,jPeriod>7?2:5,0,0)};
                tracks[i]=bar;
                var plot=new Grid{Height=128};
                plot.Children.Add(bar);block.Children.Add(plot);
                if(jPeriod<=7){
                    var value=Text(JNumber(data[i],jMetric),12,Gray);
                    value.HorizontalAlignment=Align.Center;block.Children.Insert(0,value);
                    var label=Text(i==jPeriod-1?"今天":start.AddDays(i).ToString("M/d"),12,Gray);
                    label.HorizontalAlignment=Align.Center;block.Children.Add(label);
                }else if(data[i]==null){
                    var missing=Text("–",11,Gray);missing.VerticalAlignment=VerticalAlignment.Bottom;
                    missing.HorizontalAlignment=Align.Center;plot.Children.Add(missing);
                }
                var b=new Button{Content=block,HorizontalAlignment=Align.Stretch,HorizontalContentAlignment=Align.Stretch,
                    Padding=new Thickness(0),BorderThickness=new Thickness(0),Background=Brush(White),MinWidth=0};
                AutomationProperties.SetName(b,Description(i));
                b.GotFocus+=(_,_)=>Highlight(index);
                b.PointerEntered+=(_,_)=>Highlight(index);
                b.Click+=(_,_)=>Highlight(index);
                b.PreviewKeyDown+=(_,e)=>{
                    if(e.Key is not (VirtualKey.Left or VirtualKey.Right))return;
                    e.Handled=true;bars[Math.Clamp(index+(e.Key==VirtualKey.Right?1:-1),0,bars.Length-1)].Focus(FocusState.Keyboard);
                };
                bars[i]=b;
            }
            var plotRow=JColumns(bars);plotRow.ColumnSpacing=jPeriod>7?3:8;
            chart.Children.Add(plotRow);
            Highlight(jPeriod-1);
            if(jPeriod>7)chart.Children.Add(Pair(Text(start.ToString("M/d"),12,Gray),Text("今天",12,Gray)));
            if(jPeriod>1)panel.Children.Add(chart);
            if(covered<jPeriod||values.Any(d=>d?[9]>0))
                panel.Children.Add(Text($"{jPeriod-covered} 天未统计，{values.Count(d=>d?[9]>0)} 天仅含部分时段。无有效分母时显示「—」。",13,Gray));
            panel.Children.Add(Text(hints[jMetric],13,Gray));
            area.Children.Add(Card(panel,18));
            area.Children.Add(SpellingBreakdown(sum));
            area.Children.Add(Pair(Text("仅汇总本机近 30 个自然日的数据。",13,Gray),ButtonOf("清空统计",()=>ClearStatistics(p),false,Red)));
        }
        Draw();
    }
    private Border SpellingBreakdown(long[]? data)
    {
        var card=Stack(10);
        card.Children.Add(Text("拼音选词",16,Ink,true));
        string[] names={"全拼","简拼","混拼"};
        uint[] inks={Blue,0x16AEA2,0x9274F7};
        long total=data==null?0:data[3]+data[5]+data[7];
        var layout=new Grid{ColumnSpacing=18};
        layout.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        layout.ColumnDefinitions.Add(new ColumnDefinition());
        var ring=new Grid{Width=122,Height=122};
        ring.Children.Add(new Ellipse{Stroke=Brush(Edge),StrokeThickness=11});
        var center=Stack(0);center.HorizontalAlignment=Align.Center;center.VerticalAlignment=VerticalAlignment.Center;
        center.Children.Add(Text(data==null?"—":total.ToString("#,0"),18,Ink,true));
        center.Children.Add(Text("次选词",12,Gray));ring.Children.Add(center);
        var table=Stack(9);
        table.Children.Add(JColumns(Text("输入方式",13,Gray),Text("选词次数",13,Gray),Text("占比",13,Gray),Text("首选命中率",13,Gray)));
        table.Children.Add(PgRule());
        double offset=0;
        for(int i=0;i<3;++i){
            long count=data?[3+i*2]??0,hits=data?[4+i*2]??0;
            double share=total==0?0:count/(double)total;
            if(count>0){
                double length=111*Math.PI/11;
                var slice=new Ellipse{Stroke=Brush(inks[i]),StrokeThickness=11,
                    StrokeDashArray=new DoubleCollection{Math.Max(.01,share*length-.15),length+1},
                    RenderTransform=new RotateTransform{CenterX=61,CenterY=61,Angle=-90+offset*360}};
                ring.Children.Add(slice);
            }
            offset+=share;
            var name=PgActions(new Border{Background=Brush(inks[i]),Width=10,Height=10,CornerRadius=new CornerRadius(3)},Text(names[i],14));
            var hit=Stack(3);
            hit.Children.Add(Text(count==0?"—":(100d*hits/count).ToString("F1")+"%",14,Ink,true));
            hit.Children.Add(new ProgressBar{Minimum=0,Maximum=Math.Max(1,count),Value=hits,Foreground=Brush(inks[i])});
            table.Children.Add(JColumns(name,Text(data==null?"—":count.ToString("#,0"),14),
                Text(total==0?"—":share.ToString("0.#%"),14),hit));
        }
        layout.Children.Add(ring);Grid.SetColumn(table,1);layout.Children.Add(table);card.Children.Add(layout);
        return Card(card,18);
    }
}
