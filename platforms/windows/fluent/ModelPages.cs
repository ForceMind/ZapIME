// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private ModelCatalog? modelBook;
    private ModelDraft? modelEdit;
    private CancellationTokenSource? modelJob;
    private ContentDialog? modelDialog;
    private PasswordBox? modelPassword;
    private bool modelsLoading, modelSaving, modelPicking, modelFailed, modelRefresh;
    private int modelEpoch;
    private string modelNote = "";
    private bool ModelBusy => modelJob != null || modelPicking;
    private static readonly string[] Tasks = {"对话与问答","纠错与润色","长文写作","日记整理","记忆提取"};
    private static readonly string[] TaskGlyphs = {"\uE8F2","\uE790","\uE70F","\uE82D","\uE81C"};

    private void ClearModelPassword()
    {
        var old = modelPassword;
        modelPassword = null;
        if (old != null) old.Password = "";
    }

    private void CancelModelJob()
    {
        var old = modelJob;
        modelJob = null;
        old?.Cancel();
    }

    internal void StopModels()
    {
        ++modelEpoch;
        CancelModelJob();
        modelDialog?.Hide();
        modelDialog = null;
        ClearModelPassword();
        modelBook = null;
        modelEdit = null;
        modelNote = "";
        modelFailed = modelPicking = modelSaving = modelsLoading = false;
    }

    internal bool CanLeaveModels(bool closing)
    {
        if (modelSaving || modelDialog != null || modelPicking) return false;
        if (modelEdit?.Dirty != true) return true;
        // Secondary entry points may raise this window but may not replace a draft.
        if (closing) LeaveModels(()=>Send(546));
        return false;
    }

    private void LeaveModels(Action next)
    {
        if (modelDialog != null || modelPicking || modelSaving) return;
        void Leave()
        {
            CancelModelJob();
            ClearModelPassword();
            modelEdit = null;
            modelNote = "";
            modelFailed = false;
            next();
        }
        if (modelEdit?.Dirty != true) { Leave(); return; }
        AskModel("要放弃未保存的内容吗？", Text("离开后将清除这次填写的密钥和测试结果。已保存的渠道保持不变。"),
            "放弃修改", Leave, "继续编辑");
    }

    private bool ModelEscape()
    {
        if (modelDialog != null || modelSaving || modelPicking) return false;
        if (modelJob != null && !modelsLoading) CancelTest();
        else if (modelEdit != null) LeaveModels(RenderModels);
        else return false;
        return true;
    }

    private void AskModel(string title, UIElement body, string label, Action accept,
        string close = "取消", Action? alternative = null)
    {
        if (modelDialog != null || modelSaving || modelPicking) return;
        var epoch = modelEpoch;
        var dialog = new ContentDialog { XamlRoot=Root.XamlRoot,RequestedTheme=Root.RequestedTheme,
            Title=title,Content=body,PrimaryButtonText=label,CloseButtonText=close,
            DefaultButton=ContentDialogButton.Close,SecondaryButtonText=alternative == null ? "" : "重新选择" };
        modelDialog = dialog;
        dialog.Closed += (_,e)=>{
            if (epoch != modelEpoch || modelDialog != dialog) return;
            modelDialog = null;
            if (e.Result == ContentDialogResult.Primary) accept();
            if (e.Result == ContentDialogResult.Secondary) alternative?.Invoke();
        };
        try { _=dialog.ShowAsync(); }
        catch { modelDialog=null; ModelMessage("暂时无法打开确认窗口，请重试。",true); }
    }

    private void ModelMessage(string text, bool error = false)
    {
        modelFailed=error;
        modelNote=text;
        RenderModels();
    }

    // All operations capture the current draft or an immutable channel. A late
    // response from an abandoned operation must not affect a later screen.
    private void ModelWork<T>(Func<CancellationToken,Task<T>> run, Action<T> done, string failure, bool write=false)
    {
        if (ModelBusy) return;
        var current = modelJob = new CancellationTokenSource();
        var token = current.Token;
        modelSaving = write;
        modelNote = "";
        modelFailed = false;
        var dispatcher = Root.DispatcherQueue;
        RenderModels();
        _=Task.Run(async ()=>{
            T value=default!;
            string? problem=null;
            try { value=await run(token).ConfigureAwait(false); }
            catch (ModelProblem ex) { problem=ex.Message; }
            catch { problem=failure; }
            if (!dispatcher.TryEnqueue(()=>{
                current.Dispose();
                if (modelJob!=current || nav!=545) return;
                modelJob=null;
                modelSaving=modelsLoading=false;
                if (problem!=null) ModelMessage(problem,true);
                else done(value);
            })) current.Dispose();
        });
    }

    private void LoadModels()
    {
        modelsLoading=true;
        ModelWork(_=>Task.FromResult(ModelVault.Load()),book=>{
            modelBook=book;RenderModels();
        },"无法读取此 Windows 用户的模型配置。原文件已保留，请检查存储后重试。");
    }

    private void SaveModels(Func<ModelCatalog> update, string notice)
    {
        ModelWork(token=>Task.FromResult(ModelVault.Write(update(),token)),saved=>{
            modelBook=saved;
            modelEdit=null;
            main.ChangeView(null,0,null,true);
            ModelMessage(notice);
        },"未能安全保存到本机。原配置已保留，请检查存储后重试。",true);
    }

    private void CancelTest()
    {
        if (modelJob==null || modelSaving || modelsLoading) return;
        CancelModelJob();
        ModelMessage("已取消，迟到的回复不会生效。");
    }

    private void CheckService(ModelChannel channel, bool refresh)
    {
        if (ModelBusy) return;
        modelRefresh=refresh;
        ModelWork(t=>ModelConnection.Run(new ModelTarget(channel),channel.Default,refresh,t),result=>{
            if (!result.Success)
            {
                ModelMessage(result.Message+(refresh?"  列表未更新。":""),true);
                return;
            }
            if (!refresh) { ModelMessage(result.Message); return; }
            var book=modelBook!;
            SaveModels(()=>book.Save(channel with { Models=result.Models! }),result.Message);
        },"服务暂不可用，请稍后手动重试。");
    }

    private Button ModelButton(string label,string id,Action action,bool primary=false,bool enabled=true,uint ink=Blue)
    {
        var b=ButtonOf(label,action,primary,ink);
        b.IsEnabled=enabled;
        AutomationProperties.SetAutomationId(b,"Model"+id);
        AutomationProperties.SetName(b,label);
        return b;
    }

    private Button ModelLink(string glyph,string label,string id,Action action,uint color=Blue)
    {
        var button=ModelButton(label,id,action,false,!ModelBusy,color);
        button.Background=null;button.BorderThickness=new Thickness(0);
        button.Padding=new Thickness(4,5,4,5);
        button.Content=PgActions(Icon(glyph,color,15),Text(label,14,color));
        return button;
    }

    private void RenderModels()
    {
        ClearModelPassword();
        if (modelBook==null)
        {
            var page=PgHeading("模型管理");
            if (modelsLoading) page.Children.Add(new ProgressBar{IsIndeterminate=true});
            else page.Children.Add(Card(Pair(Text(modelNote,15,Red),ModelButton("重新加载","Reload",LoadModels))));
            main.Content=page;
        }
        else main.Content=modelEdit==null ? ModelOverview(modelBook) : ModelForm(modelEdit);
    }

    private FrameworkElement ModelOverview(ModelCatalog book)
    {
        var add=ModelButton("＋ 添加渠道","Add",()=>OpenModel(new ModelDraft()),true,!ModelBusy);
        var page=PgHeading("模型管理",add);
        if (ModelBusy)
        {
            var note=Text(modelSaving?"正在安全保存…":modelRefresh?"正在更新模型列表…":"正在测试连接…",14,Gray);
            page.Children.Add(modelSaving ? note : Pair(note,ModelButton("取消","CancelRequest",CancelTest)));
            page.Children.Add(new ProgressBar{IsIndeterminate=true});
        }
        else if (modelNote!="") page.Children.Add(Text(modelNote,14,modelFailed?Red:Green));
        if (book.Current is not ModelChannel channel)
        {
            if (book.Channels.Length==0)
            {
                var center=Stack(17);center.HorizontalAlignment=Align.Center;center.Margin=new Thickness(0,48,0,48);
                var icon=Icon("\uE8F1",Blue,36);icon.HorizontalAlignment=Align.Center;
                center.Children.Add(icon);
                center.Children.Add(new TextBlock{Text="还没有添加模型渠道",TextAlignment=TextAlignment.Center,
                    FontSize=21,Foreground=PgInk,FontWeight=Microsoft.UI.Text.FontWeights.SemiBold});
                center.Children.Add(Text("连接云端 API，或使用这台电脑上已启动的模型服务。",15,Gray));
                var row=PgActions(ModelButton("添加渠道","First",()=>OpenModel(new ModelDraft()),true,!ModelBusy),
                    ModelButton("导入配置","ImportFirst",ImportModel,false,!ModelBusy));
                row.HorizontalAlignment=Align.Center;
                center.Children.Add(row);page.Children.Add(Card(center));
            }
            else
            {
                page.Children.Add(Text("未选择当前渠道。请先确认接收请求的服务。",15,Gray));
                foreach(var other in book.Channels)
                {
                    var info=Stack(5);
                    info.Children.Add(Text(other.Name,16,Ink,true));info.Children.Add(Text(other.Address,14,Gray));
                    page.Children.Add(Card(Pair(info,PgActions(ModelButton("编辑","Manage",()=>OpenModel(new ModelDraft(other)),false,!ModelBusy),
                        ModelButton("选择渠道","Switch",()=>SwitchModel(book,other),false,!ModelBusy)))));
                }
            }
            page.Children.Add(Text("添加前了解一下",16,Ink,true));
            var help=Stack(16);
            help.Children.Add(ModelInfo("\uE72E","普通打字仍在本机处理","配置渠道不会开启日记、记忆或自动上传输入历史。"));
            help.Children.Add(PgRule());
            help.Children.Add(ModelInfo("\uE7F8","已在本机运行模型？","在添加渠道时选择「本地模型服务」，填写端口和版本路径。服务离线时不会自动切到云端。"));
            page.Children.Add(Card(help,22));
            return page;
        }
        page.Children.Add(ModelHeader(book,channel));
        page.Children.Add(Pair(Text("可用模型  "+channel.Models.Length+" 个",16,Ink,true),
            ModelLink("\uE72C","刷新列表","Refresh",()=>CheckService(channel,true))));
        page.Children.Add(Card(ModelChoice(book,channel,-1)));
        page.Children.Add(Text("按任务选择模型",16,Ink,true));
        var tasks=Stack(9);
        for (int i=0;i<Tasks.Length;i++)
        {
            if (i!=0) tasks.Children.Add(PgRule());
            tasks.Children.Add(ModelChoice(book,channel,i));
        }
        page.Children.Add(Card(tasks));
        page.Children.Add(Pair(Text(channel.Local?"请求只发往当前本机服务，离线时不会自动切到云端。":
            "普通打字由本机处理。配置模型不会自动上传输入历史。",13,Gray),Icon("\uE72E",Gray,16)));
        return page;
    }

    private Grid ModelInfo(string glyph,string label,string note="")
    {
        var group=Stack(4);
        group.Children.Add(Text(label,15,Ink,true));
        if (note!="") group.Children.Add(Text(note,13,Gray));
        var box=new Grid{ColumnSpacing=12};
        box.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        box.ColumnDefinitions.Add(new ColumnDefinition());
        box.Children.Add(new Border{CornerRadius=new CornerRadius(8),Width=33,Height=33,Background=PgPale,Child=Icon(glyph)});
        Grid.SetColumn(group,1);box.Children.Add(group);
        return box;
    }

    private Border ModelHeader(ModelCatalog book, ModelChannel channel)
    {
        var info=Stack(5);
        var unavailable=Enumerable.Range(0,Tasks.Length).Count(i=>channel.Resolve(i)==null);
        bool missing=!channel.Models.Contains(channel.Default);
        var label=missing?"默认模型不可用":unavailable!=0?$"{unavailable} 项任务需要处理":modelFailed?"请检查连接":"已验证";
        info.Children.Add(PgActions(Icon(channel.Local?"\uE7F8":"\uE753",Blue,16),
            Text(channel.Local?"本机服务":"云端 API",14,Blue,true),
            Text("  ·  "+label,14,missing||unavailable!=0||modelFailed?Red:Green)));
        var name=Text(channel.Name,21,Ink,true);
        name.MaxLines=1;name.TextTrimming=TextTrimming.CharacterEllipsis;name.MaxWidth=306;
        var select=new Button{Content=PgActions(name,Icon("\uE70D",Gray,15)),Background=null,
            Padding=new Thickness(0,2,4,2),BorderThickness=new Thickness(0),IsEnabled=!ModelBusy};
        AutomationProperties.SetAutomationId(select,"ModelChannels");
        var menu=new MenuFlyout();
        foreach (var item in book.Channels)
        {
            var option=new MenuFlyoutItem{Text=item.Name+"  ·  "+item.Address};
            if (item.Id==channel.Id) option.Icon=Icon("\uE73E");
            option.Click+=(_,_)=>{if (item.Id!=channel.Id) SwitchModel(book,item);};
            menu.Items.Add(option);
        }
        menu.Items.Add(new MenuFlyoutSeparator());
        var more=new MenuFlyoutItem{Text="添加渠道",Icon=Icon("\uE710")};
        more.Click+=(_,_)=>OpenModel(new ModelDraft());
        menu.Items.Add(more);select.Flyout=menu;
        info.Children.Add(select);
        info.Children.Add(Text(channel.Address,14,Gray));
        info.Children.Add(PgActions(ModelLink("\uE70F","编辑渠道","Edit",()=>OpenModel(new ModelDraft(channel))),
            ModelLink("\uE945","测试连接","Retest",()=>CheckService(channel,false))));
        info.Children.Add(Text(channel.Local?"测试仅向本机发送一条示例消息。":"测试发送一条示例消息，服务方可能计费。",12,Gray));
        return PgCard(Pair(info,ModelArtwork()),18,true);
    }

    private void SwitchModel(ModelCatalog book, ModelChannel next)
    {
        var info=Stack(12);
        if (book.Current is ModelChannel from)
            info.Children.Add(ModelInfo(from.Local?"\uE7F8":"\uE753","当前  ·  "+from.Name,from.Address));
        info.Children.Add(ModelInfo(next.Local?"\uE7F8":"\uE753","切换后  ·  "+next.Name,next.Address));
        info.Children.Add(Text("后续请求将使用目标渠道自己的模型和密钥。不会搬移对话或重发已提交的内容。",14,Gray));
        AskModel("切换到「"+next.Name+"」？",info,"确认切换",()=>
            SaveModels(()=>book.Switch(next.Id),"已切换到 "+next.Name+"。"));
    }

    private ComboBox ModelMenu(string id,string heading,string[] models,string? selected,bool inherit,Action<string?> changed)
    {
        var menu=new ComboBox{Width=216,IsEnabled=!ModelBusy,HorizontalAlignment=Align.Right,
            CornerRadius=new CornerRadius(7),PlaceholderText="请选择模型",MaxDropDownHeight=280};
        AutomationProperties.SetName(menu,heading);
        AutomationProperties.SetAutomationId(menu,"Model"+id);
        if (inherit) menu.Items.Add("跟随默认模型");
        foreach (string model in models) menu.Items.Add(model);
        int index=selected==null ? (inherit?0:-1) : Array.IndexOf(models,selected);
        if (index<0 && selected!=null)
        {
            menu.PlaceholderText=selected+" · 不可用";
            menu.BorderBrush=PgFailure;
        }
        else menu.SelectedIndex=index+(selected!=null&&inherit?1:0);
        menu.SelectionChanged+=(_,_)=>{
            if (ModelBusy || nav!=545 || !menu.IsLoaded || menu.SelectedIndex<0) return;
            var slot=menu.SelectedIndex-(inherit?1:0);
            var value=slot<0?null:models[slot];
            if (value!=selected) changed(value);
        };
        return menu;
    }

    private Grid ModelChoice(ModelCatalog book,ModelChannel channel,int task)
    {
        string title=task<0?"默认模型":Tasks[task];
        var left=Stack(4);
        left.Children.Add(ModelInfo(task<0?"\uE8F1":TaskGlyphs[task],title,task<0?"未单独指定的任务都会使用此模型。":""));
        if (task<0?!channel.Models.Contains(channel.Default):channel.Resolve(task)==null)
            left.Children.Add(Text("原模型已不可用，请重新指定。",13,Red));
        var combo=ModelMenu(task<0?"Default":"Task"+task,title,channel.Models,task<0?channel.Default:channel.Overrides[task],task>=0,
            id=>SaveModels(()=>book.Save(channel.Choose(task,id)),"已保存，下次请求生效。"));
        return Pair(left,combo);
    }
}
