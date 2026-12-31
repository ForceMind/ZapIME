// SPDX-License-Identifier: GPL-3.0-only
using System;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Windows.System;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private Border RowGroup(params UIElement[] rows)
    {
        var group=PgStack(8);
        foreach(var r in rows){
            if(group.Children.Count>0)group.Children.Add(PgRule());
            group.Children.Add(r);
        }
        return PgCard(group);
    }
    private void SaveHint(StackPanel page)
    {
        page.Children.Add(PgRow(PgLive(PgSettingsNotice,14,false,PgMuted),PgButton(PgRetry)));
    }

    private Button ThemeTile(int mode,string title,string glyph)
    {
        var sample=new Grid{ColumnSpacing=0,Height=52,CornerRadius=new CornerRadius(6)};
        for(int i=0;i<2;i++){
            sample.ColumnDefinitions.Add(new ColumnDefinition());
            bool light=mode==1 || mode==0&&i==0;
            var mini=PgStack(5);
            for(int j=0;j<3;j++)mini.Children.Add(new Border{
                Height=4,Width=j==1?28:20,CornerRadius=new CornerRadius(2),
                Background=j==1?PgBrush(0x1766ED,0x498BFF):light?PgBrush(0xA8BDD8,0xA8BDD8):PgBrush(0x7288A8,0x7288A8)
            });
            var panel=new Border{Background=light?PgBrush(0xE7F1FF,0xE7F1FF):PgBrush(0x1A2D4A,0x1A2D4A),
                Padding=new Thickness(4,8,4,8),Child=mini,VerticalAlignment=VerticalAlignment.Stretch};
            Grid.SetColumn(panel,i);sample.Children.Add(panel);
        }
        var check=PgIcon("\uE73E",14);
        var body=PgStack(9);
        body.Children.Add(sample);
        body.Children.Add(PgRow(PgActions(PgIcon(glyph,15),PgLabel(title,14)),check,1));
        var b=new Button{Content=body,HorizontalAlignment=Align.Stretch,HorizontalContentAlignment=Align.Stretch,
            CornerRadius=new CornerRadius(10),Padding=new Thickness(10),BorderThickness=new Thickness(1)};
        PgId(b,330+mode);
        AutomationProperties.SetName(b,title);
        pgBindings.Add(()=>{
            bool on=PgInt(PgSettings,"theme")==mode;
            b.Background=on?PgPale:PgPaper;b.BorderBrush=on?PgAccent:PgLine;
            b.IsEnabled=PgEnabled(330+mode);check.Visibility=on?Visibility.Visible:Visibility.Collapsed;
            AutomationProperties.SetHelpText(b,on?"已选择":"未选择");
        });
        b.Click+=(_,_)=>Send(330+mode);
        return b;
    }

    private FrameworkElement Appearance()
    {
        var page=PgHeading("外观",PgButton(PgRestore));
        page.Children.Add(PgLabel("界面主题",17,true));
        var themes=new Grid{ColumnSpacing=12};
        for(int i=0;i<3;i++){
            themes.ColumnDefinitions.Add(new ColumnDefinition());
            var tile=ThemeTile(i,new[]{"跟随系统","浅色","深色"}[i],new[]{"\uE7F4","\uE706","\uE708"}[i]);
            Grid.SetColumn(tile,i);themes.Children.Add(tile);
        }
        page.Children.Add(themes);

        var slider=new Slider{Minimum=14,Maximum=32,StepFrequency=1,SmallChange=1,LargeChange=2,Width=154};
        var value=new TextBox{Width=58,MaxLength=2,TextAlignment=TextAlignment.Center,CornerRadius=new CornerRadius(7)};
        PgId(slider,333);PgId(value,334);
        AutomationProperties.SetName(slider,"候选字号");AutomationProperties.SetName(value,"输入字号");
        var demo=PgStack(9);
        demo.Children.Add(PgRow(PgLabel("你好，shi'jie",17,true),PgDerived(()=>
            (PgFlag(PgSettings,"vertical")?"竖排":"横排")+" · "+PgInt(PgSettings,"count",5)+" 个候选",14,false,PgMuted)));
        var board=PgStack(6);
        var sample=new ScrollViewer{Content=board,HorizontalScrollMode=ScrollMode.Auto,
            HorizontalScrollBarVisibility=ScrollBarVisibility.Auto,MaxHeight=290};
        demo.Children.Add(PgRow(sample,PgActions(PgButton(339,"⌄"),PgButton(340,"⌃"))));
        page.Children.Add(PgLabel("候选窗预览",17,true));page.Children.Add(PgCard(demo,18,true));
        void Draw(int font){
            board.Children.Clear();
            var words=new[]{"世界","师姐","时节","视界","使节","十届","石阶","试剂","市街",
                            "释解","实借","适届","失节","识别","时接","仕阶","时界","世杰",
                            "诗节","师阶","饰界","师界","石碣","市界","世捷","石街","世劫"};
            bool vertical=PgFlag(PgSettings,"vertical");
            int count=Math.Clamp(PgInt(PgSettings,"count",5),3,9);
            for(int j=0;j<(!vertical&&PgPresent(340)&&PgEnabled(340)?3:1);j++){
                var line=PgStack(3);line.Orientation=vertical?Orientation.Vertical:Orientation.Horizontal;
                for(int i=0;i<count;i++){
                    bool hot=i==0&&j==0;
                    var word=PgLabel((j==0?(i+1)+" ":"")+words[j*count+i],font,hot,hot?PgOnBlue:PgInk);
                    word.TextWrapping=TextWrapping.NoWrap;
                    line.Children.Add(new Border{Child=word,Background=hot?PgBlueFill:PgPaper,
                        Padding=new Thickness(8,4,8,4),CornerRadius=new CornerRadius(7)});
                }
                board.Children.Add(line);
            }
        }
        var error=PgLabel("",13,false,PgFailure);
        error.Visibility=Visibility.Collapsed;
        void Commit(int size){
            if(pgApplying||nav!=302||!PgEnabled(333))return;
            if(size<14||size>32){
                error.Text="请输入 14 至 32 的整数。";error.Visibility=Visibility.Visible;return;
            }
            error.Visibility=Visibility.Collapsed;
            if(size!=PgInt(PgSettings,"font",20))Send(510,size.ToString());
        }
        slider.ValueChanged+=(_,e)=>{
            if(pgApplying)return;
            int size=(int)e.NewValue;value.Text=size.ToString();Draw(size);
        };
        slider.AddHandler(UIElement.PointerReleasedEvent,new PointerEventHandler((_,_)=>Commit((int)slider.Value)),true);
        slider.AddHandler(UIElement.KeyUpEvent,new KeyEventHandler((_,_)=>Commit((int)slider.Value)),true);
        slider.LostFocus+=(_,_)=>Commit((int)slider.Value);
        value.KeyDown+=(_,e)=>{
            if(e.Key==VirtualKey.Enter){e.Handled=true;Commit(int.TryParse(value.Text,out var n)?n:0);}
            else if(e.Key==VirtualKey.Escape){
                value.Text=PgInt(PgSettings,"font",20).ToString();error.Visibility=Visibility.Collapsed;e.Handled=true;
            }
        };
        pgBindings.Add(()=>{
            int size=Math.Clamp(PgInt(PgSettings,"font",20),14,32);
            slider.IsEnabled=PgEnabled(333);value.IsEnabled=PgEnabled(334);
            slider.Value=size;
            if(value.FocusState==FocusState.Unfocused)value.Text=size.ToString();
            Draw(size);
        });
        page.Children.Add(PgLabel("候选显示",17,true));
        page.Children.Add(RowGroup(
            PgSettingRow("候选字号",PgActions(slider,value),"随屏幕缩放比例调整"),
            PgSettingRow("首行候选数",PgActions(PgButton(335,"−"),PgLive(341,16,true),PgButton(336,"＋")),"可设为 3 至 9 个"),
            PgSettingRow("候选排列",PgActions(
                PgButton(337,"横排",selected:()=>!PgFlag(PgSettings,"vertical")),
                PgButton(338,"竖排",selected:()=>PgFlag(PgSettings,"vertical"))),"横排时可展开至三行")));
        page.Children.Add(error);
        SaveHint(page);
        return page;
    }

    private FrameworkElement Shortcuts()
    {
        var page=PgHeading("快捷键",PgButton(PgRestore));
        page.Children.Add(PgLabel("输入与标点",17,true));
        page.Children.Add(RowGroup(
            PgSettingRow("切换中英文",PgButton(350),"单按切换，按住再输入字母可直接输入大写"),
            PgSettingRow("切换中英文标点",PgButton(351))));
        page.Children.Add(PgLabel("剪贴板",17,true));
        page.Children.Add(RowGroup(PgSettingRow("全局唤起快捷浮窗",PgButton(352),
            "在可验证的输入框中使用，无需开启自动记录")));
        page.Children.Add(PgDerived(()=>Flag(view,"shortcutConflict")?
            "快捷键已被占用。请选择另一组按键，或释放占用后等待重新连接。":"",14,false,PgFailure));
        page.Children.Add(PgLabel("闪电助手",17,true));
        page.Children.Add(RowGroup(Pair(PgDerived(()=>Num(view,"assistantKey")==0?"未读取到组合键":
            ChordName(Num(view,"assistantKey")),16,true),ButtonOf("更改",AssistantShortcut))));
        page.Children.Add(PgDerived(()=>Flag(view,"assistantConflict")?
            "闪电助手快捷键被占用，请更改组合键。":"",14,false,PgFailure));
        page.Children.Add(PgLabel("候选操作",17,true));
        page.Children.Add(RowGroup(PgSettingRow("找回输入",ButtonOf("设置快捷键",()=>Send(544)),
            "默认 Ctrl + Shift + H，开启输入防丢后生效")));
        page.Children.Add(RowGroup(PgSettingRow("翻页",PgLabel("− / ＋    或    PgUp / PgDn",15,false,PgAccent)),
            PgSettingRow("展开与选词",PgLabel("↑ ↓   和   数字键",15,false,PgAccent),"数字跟随高亮行")));
        SaveHint(page);
        return page;
    }
    internal Action<int>? RecordedShortcut {get;private set;}
    private async void AssistantShortcut()
    {
        int key=Num(view,"assistantKey");
        var content=Stack(14);
        var label=Text(key==0?"请按下组合键":ChordName(key),19,Blue,true);
        var note=Text("请按下新的组合键，按 Esc 取消。",14,Gray);
        var dialog=new ContentDialog{Title="更改闪电助手快捷键",Content=content,XamlRoot=Root.XamlRoot,
            PrimaryButtonText="保存",CloseButtonText="取消",IsPrimaryButtonEnabled=false};
        void Choose(int code){
            key=code;label.Text=ChordName(key);
            bool history=key==Num(view,"historyKey");
            bool conflict=history||key==Num(PgSettings,"clip")||key==Num(PgSettings,"marks");
            dialog.IsPrimaryButtonEnabled=!conflict;
            note.Text=history?"此组合键已用于找回输入。请改用其他组合键。":
                conflict?"已用于剪贴板或标点切换，请更换组合键。":"保存时检查系统和找回输入快捷键，冲突时保留原设置。";
        }
        content.Children.Add(label);content.Children.Add(note);
        content.Children.Add(ButtonOf("恢复建议组合键",()=>Choose(0x300+'J')));
        static bool Down(VirtualKey k)=>Microsoft.UI.Input.InputKeyboardSource.GetKeyStateForCurrentThread(k)
            .HasFlag(Windows.UI.Core.CoreVirtualKeyStates.Down);
        dialog.PreviewKeyDown+=(_,e)=>{
            if(e.Key is VirtualKey.Escape or VirtualKey.Tab or VirtualKey.Enter or VirtualKey.Space)return;
            e.Handled=true;
            int k=(int)e.Key;
            if(k is 16 or 17 or 18 or >=160 and <=165)return;
            if(k>255||Down(VirtualKey.LeftWindows)||Down(VirtualKey.RightWindows)||Down(VirtualKey.RightMenu)){
                dialog.IsPrimaryButtonEnabled=false;note.Text="请避开系统保留键。";return;
            }
            Choose(k|(Down(VirtualKey.Control)?256:0)|(Down(VirtualKey.Shift)?512:0)|(Down(VirtualKey.Menu)?1024:0));
        };
        RecordedShortcut=Choose;Send(547,"record");
        try{if(await dialog.ShowAsync()==ContentDialogResult.Primary)Send(548,key.ToString());}
        catch(Exception ex){Program.Trace("assistant shortcut",ex);}
        finally{RecordedShortcut=null;Send(547);}
    }

    private FrameworkElement Privacy()
    {
        var page=PgHeading("隐私");
        page.Children.Add(RowGroup(PgSettingRow("输入历史与统计",ButtonOf("记录设置",()=>Send(543)),
            "仅保存在本机。单独开启输入防丢或统计，也可排除应用。")));
        page.Children.Add(PgLabel("本机学习",17,true));
        page.Children.Add(RowGroup(PgSettingRow("个性化学习",PgToggle(360,"个性化学习",()=>Flag(PgSettings,"learning")),
            "仅在允许学习的输入框内，根据选词调整候选顺序"),
            PgSettingRow("个人词库",PgButton(361,"管理词库"),"可单独清除自动学习的词条，保留手动添加的词条")));
        page.Children.Add(PgLabel("剪贴板",17,true));
        page.Children.Add(RowGroup(PgSettingRow("自动记录与清空",PgButton(362,"管理记录"),
            "需主动开启。临时记录留在本机，7 天后到期。关闭学习时暂停记录。")));
        page.Children.Add(PgCard(PgSettingRow("同步范围",ButtonOf("账户与同步",()=>Send(307)),
            "收藏是独立副本。云剪贴板仅同步手动保存且已授权的内容。"),16,true));
        SaveHint(page);
        return page;
    }

    private FrameworkElement About()
    {
        var page=PgHeading("关于",PgButton(PgRestore));
        var identity=PgStack(5);
        identity.Children.Add(PgLabel("闪电输入法",23,true));
        identity.Children.Add(PgLive(373,14,false,PgMuted));
        page.Children.Add(PgCard(PgRow(identity,PgIcon("\uE945",44)),22,true));
        page.Children.Add(PgLabel("版本核对",17,true));
        page.Children.Add(RowGroup(PgSettingRow("已安装版本",PgLive(370)),
            PgSettingRow("当前应用加载的接入层",PgLive(371)),
            PgSettingRow("当前输入服务",PgLive(372))));
        page.Children.Add(PgLive(374,15,false,PgMuted));
        page.Children.Add(ButtonOf("查看更新",()=>Send(306)));
        SaveHint(page);
        return page;
    }

    private FrameworkElement Updates()
    {
        var page=PgHeading("更新",PgButton(384,"返回更新"),PgButton(380,primary:true));
        var summary=PgStack(7);
        summary.Children.Add(PgLive(386,19,true,PgAccent));
        summary.Children.Add(PgLive(387,15,false,PgMuted));
        var progress=new ProgressBar{Minimum=0,Maximum=100,Height=5};
        pgBindings.Add(()=>{
            progress.Visibility=PgPresent(393)?Visibility.Visible:Visibility.Collapsed;
            progress.Value=int.TryParse(PgText(393).TrimEnd('%'),out var n)?Math.Clamp(n,0,100):0;
        });
        summary.Children.Add(progress);summary.Children.Add(PgLive(393,14,false,PgMuted));
        page.Children.Add(PgCard(summary,19,true));
        page.Children.Add(RowGroup(PgSettingRow("已安装版本",PgLive(388)),PgSettingRow("当前运行版本",PgLive(389))));
        var prefs=RowGroup(
            PgSettingRow("自动检查更新",PgToggle(381,"自动检查更新",()=>PgText(381)=="开启")),
            PgSettingRow("后台下载",PgToggle(382,"后台下载",()=>PgText(382)=="开启"),"下载并校验后，切换输入法时启用"),
            PgSettingRow("版本管理",PgButton(383,"查看记录")));
        var history=PgStack(12);
        history.Children.Add(PgLabel("更新记录",17,true));
        history.Children.Add(RowGroup(PgRow(PgLive(391),PgLive(396)),PgRow(PgLive(392),PgLive(397))));
        history.Children.Add(PgActions(PgButton(394),PgButton(395)));
        history.Children.Add(PgSettingRow("卸载闪电输入法",PgButton(385),"在安装程序中确认是否保留本机资料"));
        pgBindings.Add(()=>{
            prefs.Visibility=PgPresent(384)?Visibility.Collapsed:Visibility.Visible;
            history.Visibility=PgPresent(384)?Visibility.Visible:Visibility.Collapsed;
        });
        page.Children.Add(prefs);page.Children.Add(history);page.Children.Add(PgLive(390,14,false,PgMuted));
        return page;
    }
}
