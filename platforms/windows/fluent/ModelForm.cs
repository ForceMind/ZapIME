// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Linq;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.Storage.Pickers;
using Align=Microsoft.UI.Xaml.HorizontalAlignment;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private Grid ModelArtwork()
    {
        var art=new Grid{Width=122,Height=110,Margin=new Thickness(6,0,22,0),IsHitTestVisible=false};
        for(int i=2;i>=0;i--)
        {
            var plate=new Border{Width=80,Height=80,CornerRadius=new CornerRadius(14),Background=i==0?PgBlueFill:PgPaper,
                BorderBrush=PgLine,BorderThickness=new Thickness(1),RenderTransformOrigin=new Point(.5,.5),
                RenderTransform=new CompositeTransform{Rotation=45}};
            var layer=new Grid{Height=110,Width=122,RenderTransformOrigin=new Point(.5,.5),
                RenderTransform=new CompositeTransform{ScaleY=.54,TranslateY=i*19-18}};
            layer.Children.Add(plate);
            if (i==0) layer.Children.Add(new Polygon {Fill=PgOnBlue,Points=new PointCollection {
                new Point(57,29),new Point(81,29),new Point(65,50),new Point(78,50),
                new Point(44,84),new Point(55,59),new Point(42,59)}});
            art.Children.Add(layer);
        }
        return art;
    }

    private void OpenModel(ModelDraft draft)
    {
        if (ModelBusy) return;
        modelEdit=draft;
        modelRefresh=false;
        ModelMessage("");
        main.ChangeView(null,0,null,true);
    }

    private async void ImportModel()
    {
        if (ModelBusy || modelDialog!=null) return;
        var dispatcher=Root.DispatcherQueue;
        int epoch=modelEpoch;
        modelPicking=true;
        ModelDraft? parsed=null;
        string error="";
        try
        {
            var picker=new FileOpenPicker();
            WinRT.Interop.InitializeWithWindow.Initialize(picker,Program.MainWindow);
            picker.FileTypeFilter.Add(".json");
            var file=await picker.PickSingleFileAsync();
            if (file!=null)
            {
                string path=file.Path;
                parsed=await Task.Run(()=>ModelVault.Import(path)).ConfigureAwait(false);
            }
        }
        catch (ModelProblem ex) { error=ex.Message; }
        catch { error="无法导入，请检查文件是否可读且不超过 32 KB。"; }
        dispatcher.TryEnqueue(()=>{
            if (epoch!=modelEpoch || nav!=545) return;
            modelPicking=false;
            if (error!="") { ModelMessage(error,true); return; }
            if (parsed==null) return;
            var info=Stack(13);
            info.Children.Add(Text("请核对密钥将用于哪个地址。",15,Gray));
            info.Children.Add(ModelInfo(parsed.Local?"\uE7F8":"\uE753",parsed.Name,parsed.Local?"本机服务":"云端 API"));
            info.Children.Add(Text(parsed.Address,16,Blue,true));
            info.Children.Add(Text(parsed.Key==""?"文件不包含密钥。":"已包含密钥，填入后保持隐藏。",14));
            info.Children.Add(Text("仅替换当前草稿，不联网，不覆盖已保存的渠道。",14,Gray));
            AskModel("确认导入内容",info,"填入表单",()=>OpenModel(parsed),"取消",ImportModel);
        });
    }

    private void RemoveModel(ModelChannel channel)
    {
        var book=modelBook!;
        var info=Stack(14);
        info.Children.Add(Text(channel.Name,17,Ink,true));
        info.Children.Add(Text(channel.Address,14,Gray));
        info.Children.Add(PgRule());
        info.Children.Add(ModelInfo("\uE72E","从这台电脑移除","删除已保存的地址、密钥和模型分配。不会撤销服务方的密钥或删除日记和个人词库。"));
        if (channel.Id==book.Active)
            info.Children.Add(ModelInfo("\uE7BA","停止使用当前渠道","不会自动改用其他渠道。普通打字仍可继续。"));
        AskModel("移除这个渠道？",info,"确认移除",()=>
            SaveModels(()=>book.Remove(channel.Id),"已从本机移除渠道。"));
    }

    private void TestDraft(ModelDraft draft)
    {
        if (ModelBusy || draft!=modelEdit) return;
        ModelTarget target;
        try { target=draft.Target();modelBook!.CheckName(draft.Name,draft.Id); }
        catch (ModelProblem error) { ModelMessage(error.Message,true);return; }
        var selected=draft.Selected;
        int version=draft.BeginTest();
        ModelWork(t=>ModelConnection.Run(target,selected,false,t),result=>{
            if (draft!=modelEdit || draft.Version!=version) return;
            draft.Apply(version,result);
            ModelMessage(result.Message,!result.Success);
        },"测试连接未完成，请检查服务地址和密钥。");
    }

    private void SaveDraft(ModelDraft draft)
    {
        if (ModelBusy || draft!=modelEdit || !draft.Verified) return;
        var book=modelBook!;
        SaveModels(()=>book.Save(draft.Freeze()),draft.Original!=null?"修改已保存。":
            book.Channels.Length==0?"已保存为当前渠道。":"渠道已保存。请从列表中确认切换后再使用。");
    }

    private Grid ModelField(string label, FrameworkElement element)
    {
        var title=Text(label,15);
        title.Width=104;title.VerticalAlignment=VerticalAlignment.Top;title.Margin=new Thickness(0,8,0,0);
        var line=new Grid{ColumnSpacing=8};
        line.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        line.ColumnDefinitions.Add(new ColumnDefinition());
        line.Children.Add(title);Grid.SetColumn(element,1);line.Children.Add(element);
        return line;
    }

    private FrameworkElement ModelForm(ModelDraft draft)
    {
        var existing=draft.Original;
        bool locked=ModelBusy;
        var page=PgHeading(existing==null?"模型管理  ›  添加渠道":"模型管理  ›  编辑渠道",
            existing==null?ModelLink("\uE8E5","导入配置","Import",ImportModel):
                ModelLink("\uE74D","移除渠道","Remove",()=>RemoveModel(existing),Red));
        var fields=Stack(17);
        var modes=PgActions();
        foreach (bool isLocal in new[]{false,true})
        {
            bool active=isLocal==draft.Local;
            var type=ModelButton(isLocal?"本地模型服务":"云端 API",isLocal?"Local":"Cloud",()=>{
                if (draft.Local==isLocal || ModelBusy) return;
                draft.SetEndpoint(isLocal,"");
                ModelMessage("已切换服务类型，请填写新的服务地址。");
            },false,!locked,active?Blue:Gray);
            type.Background=active?PgPaper:Brush(Rail);
            type.BorderBrush=active?PgAccent:PgLine;
            modes.Children.Add(type);
        }
        var caption=Text("兼容 OpenAI 接口",13,Gray);
        var types=Pair(modes,caption);
        types.SizeChanged+=(_,e)=>caption.Visibility=e.NewSize.Width<430?Visibility.Collapsed:Visibility.Visible;
        fields.Children.Add(ModelField("服务类型",types));
        fields.Children.Add(PgRule());

        TextBox Input(string label,string id,string text,string hint,int max)
        {
            var box=new TextBox{Text=text,PlaceholderText=hint,MaxLength=max,MinHeight=38,
                IsEnabled=!locked,CornerRadius=new CornerRadius(7),IsSpellCheckEnabled=false,IsTextPredictionEnabled=false};
            AutomationProperties.SetName(box,label);
            AutomationProperties.SetAutomationId(box,"Model"+id);
            return box;
        }
        var name=Input("渠道名称","Name",draft.Name,"为这个模型服务取一个名字",48);
        var address=Input("服务地址",draft.Local?"LocalAddress":"Address",draft.Address,
            draft.Local?"http://127.0.0.1:11434/v1":"https://models.example.com/v1",512);
        var key=modelPassword=new PasswordBox{Password=draft.Key,MaxLength=4096,MinHeight=38,IsEnabled=!locked,
            PasswordRevealMode=PasswordRevealMode.Peek,CornerRadius=new CornerRadius(7)};
        AutomationProperties.SetName(key,"API 密钥");
        AutomationProperties.SetAutomationId(key,"ModelKey");
        TextBlock Hint(uint ink=Red)=>new(){TextWrapping=TextWrapping.Wrap,Foreground=Brush(ink),
            FontSize=13,Visibility=Visibility.Collapsed};
        var nameError=Hint();var addressError=Hint();var keyError=Hint();
        var names=Stack(5);names.Children.Add(name);names.Children.Add(nameError);
        fields.Children.Add(ModelField("渠道名称",names));
        var addresses=Stack(6);addresses.Children.Add(address);
        addresses.Children.Add(Text(draft.Local?"仅使用本机回环地址，请按服务填写端口和版本路径。":
            "填写 API 基础地址，保留服务方提供的版本路径。",13,Gray));
        addresses.Children.Add(addressError);fields.Children.Add(ModelField("服务地址",addresses));
        var keys=Stack(6);
        var clear=ModelButton("清除","ClearKey",()=>{
            draft.SetKey("");ModelMessage("已从草稿清除密钥，原配置不变。");
        },false,!locked);
        keys.Children.Add(Pair(key,clear));
        var hint=Text("",13,Gray);
        keys.Children.Add(Pair(hint,Icon("\uE72E",Green,16)));keys.Children.Add(keyError);
        fields.Children.Add(ModelField("API 密钥",keys));
        fields.Children.Add(PgRule());
        var waiting=locked&&!modelSaving;
        var test=ModelButton(waiting?"取消测试":draft.Verified?"重新测试":"测试连接","Test",
            ()=>{if (waiting) CancelTest();else TestDraft(draft);});
        var tip=Text(waiting?"取消后将丢弃迟到结果。已发出的请求可能计费。":draft.Local?
            "测试只向本机服务发送一条示例消息。":"测试仅发送一条示例消息，服务方可能按用量计费。",13,Gray);
        var testRow=new Grid{ColumnSpacing=14};
        testRow.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        testRow.ColumnDefinitions.Add(new ColumnDefinition());
        testRow.Children.Add(test);Grid.SetColumn(tip,1);testRow.Children.Add(tip);
        fields.Children.Add(testRow);
        page.Children.Add(PgCard(fields,21));
        page.Children.Add(Text("测试结果",16,Ink,true));
        var outcome=Stack(7);
        var resultBody=Stack(4);
        var title=Text("",16,Ink,true);
        AutomationProperties.SetAutomationId(title,"ModelResult");
        var detail=Text("",13,Gray);
        resultBody.Children.Add(title);resultBody.Children.Add(detail);
        var choose=ModelMenu("DraftChoice","默认模型",draft.Models,draft.Selected==""?null:draft.Selected,false,id=>{
            if (id==null || draft!=modelEdit) return;
            draft.Select(id);
            ModelMessage(draft.Verified?"已选择本次验证通过的模型。":"请测试新选择的模型。");
        });
        var picker=Stack(4);
        picker.Children.Add(Text("默认模型",13,Gray));picker.Children.Add(choose);
        outcome.Children.Add(Pair(resultBody,picker));
        if (locked) outcome.Children.Add(new ProgressBar{IsIndeterminate=true});
        page.Children.Add(PgCard(outcome,18));
        var save=ModelButton(existing==null?"保存渠道":"保存修改","Save",()=>SaveDraft(draft),true);
        var buttons=PgActions(ModelButton("取消","Cancel",()=>LeaveModels(RenderModels),false,!locked),save);
        buttons.HorizontalAlignment=Align.Right;
        page.Children.Add(buttons);

        static void Error(TextBlock target,string message)
        {
            target.Text=message;
            target.Visibility=message==""?Visibility.Collapsed:Visibility.Visible;
        }
        void Validate(bool edited=false)
        {
            if (draft!=modelEdit || modelPassword!=key) return;
            if (edited) {modelNote="";modelFailed=false;}
            bool valid=true;
            Error(nameError,"");Error(addressError,"");Error(keyError,"");
            try {ModelRules.Name(draft.Name);modelBook!.CheckName(draft.Name,draft.Id);}
            catch(ModelProblem e){valid=false;if (draft.Name!="") Error(nameError,e.Message);}
            try {ModelRules.Address(draft.Address,draft.Local);}
            catch(ModelProblem e){valid=false;if(draft.Address!="")Error(addressError,e.Message);}
            if (!draft.ReuseKey) try {ModelRules.Key(draft.Key,draft.Local);}
            catch(ModelProblem e){valid=false;if(draft.Key!=""||draft.Address!="")Error(keyError,e.Message);}
            clear.Visibility=draft.ReuseKey?Visibility.Visible:Visibility.Collapsed;
            key.PlaceholderText=draft.ReuseKey?"密钥已保存，输入可替换":draft.Local?"选填，按本机服务要求填写":"输入此地址对应的 API 密钥";
            hint.Text=existing!=null&&draft.Address!=existing.Address
                ?"地址已更改，不会沿用原密钥。取消修改可保留原配置。":"密钥由 Windows 加密保存在本机，仅用于上面的地址。";
            test.IsEnabled=waiting || !locked&&valid;
            test.Content=waiting?"取消测试":draft.Verified?"重新测试":"测试连接";
            AutomationProperties.SetName(test,test.Content.ToString());
            save.IsEnabled=!locked&&valid&&draft.Verified;
            picker.Visibility=draft.Models.Length==0?Visibility.Collapsed:Visibility.Visible;
            title.Text=modelSaving?"正在安全保存…":waiting?"正在测试连接…":modelFailed?"操作未完成":
                draft.Verified?"连接成功":modelNote!=""?"待测试":"尚未测试";
            title.Foreground=modelFailed?PgFailure:draft.Verified?PgSuccess:PgAccent;
            detail.Text=modelSaving?"原配置将在保存成功后替换。":waiting?"正在获取模型并检查示例回复。":
                modelNote!=""?modelNote:draft.Verified?$"已获取 {draft.Models.Length} 个模型，所选模型已通过验证。":"先核对服务地址，再测试模型能否实际回复。";
        }
        name.TextChanged+=(_,_)=>{
            if (locked || modelPassword!=key || name.Text==draft.Name) return;
            draft.Name=name.Text; Validate(true);
        };
        address.TextChanged+=(_,_)=>{
            if (locked || modelPassword!=key || address.Text==draft.Address) return;
            draft.SetEndpoint(draft.Local,address.Text);
            key.Password="";
            Validate(true);
        };
        key.PasswordChanged+=(_,_)=>{
            if (locked || modelPassword!=key || key.Password==draft.Key) return;
            draft.SetKey(key.Password);Validate(true);
        };
        Validate();
        return page;
    }
}
