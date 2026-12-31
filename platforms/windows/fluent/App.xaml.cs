// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Hosting;
using Windows.Graphics;

namespace ZapIME.Fluent;

public sealed partial class App : Application
{
    internal WindowsXamlManager Manager {get;}
    public App()
    {
        Manager=WindowsXamlManager.InitializeForCurrentThread();
        Program.Trace("resources");
        // Each page is built from controls. Register the dictionary directly
        // so the native executable need not carry a separate App.xbf.
        Resources.MergedDictionaries.Add(new Microsoft.UI.Xaml.Controls.XamlControlsResources());
    }
}

internal static class Program
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ActionCallback(int id,[MarshalAs(UnmanagedType.LPWStr)]string value);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int RenderCallback(nint window,int width,int height,nint state);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int NativeRun(RenderCallback callback);
    private static readonly RenderCallback Render = Update;
    private static DesktopWindowXamlSource? source;
    private static Surface? surface;
    private static AssistantWindow? assistant;
    internal static nint MainWindow { get; private set; }
    internal static void Trace(string stage, Exception? ex=null)
    {
        if(Environment.GetEnvironmentVariable("GITHUB_ACTIONS")!="true" ||
           Environment.GetEnvironmentVariable("RUNNER_ENVIRONMENT")!="github-hosted" ||
           !ulong.TryParse(Environment.GetEnvironmentVariable("GITHUB_RUN_ID"), out var id))return;
        try {
            System.IO.File.AppendAllText(System.IO.Path.Combine(System.IO.Path.GetTempPath(), $"zapime-ui-{id}.log"),
                $"Fluent {stage} {ex?.GetType().Name} {ex?.HResult:X8}\n");
        }catch(System.IO.IOException){}
    }
    private static int Update(nint window,int width,int height,nint state)
    {
        try
        {
            if(window==0){
                assistant?.Dispose();assistant=null;
                surface?.StopModels();surface?.StopJournal();source?.Dispose(); source=null; surface=null;MainWindow=0;return 1;
            }
            if(width==-2){assistant?.Signal(height);return 1;}
            if(width==-3){surface?.RecordedShortcut?.Invoke(height);return 1;}
            if(state==0 && width==-1)return surface?.CanLeaveModels(height==0)==false?0:1;
            MainWindow=window;
            if(source==null){
                Trace("initialize");
                source=new DesktopWindowXamlSource();
                source.Initialize(Microsoft.UI.Win32Interop.GetWindowIdFromWindow(window));
                if(state==1){
                    assistant=new AssistantWindow(Export<AssistantWindow.Command>("ZapAssistant"));
                    source.Content=assistant.Root;
                }else{
                    surface=new Surface(Export<ActionCallback>("ZapFluentAction"));
                    source.Content=surface.Root;
                    surface.Root.Loaded+=(_,_)=>Trace("loaded");
                }
            }
            if(width<=0 || height<=0){source.SiteBridge.Hide();return 1;}
            if(assistant==null)surface!.Update(Marshal.PtrToStringUTF8(state)!);
            source.SiteBridge.MoveAndResize(new RectInt32(0,0,width,height));
            source.SiteBridge.Show();
            return 1;
        }
        catch(Exception ex){
            Trace("render",ex);
            Console.Error.WriteLine($"Fluent render failed {ex.GetType().Name} 0x{ex.HResult:X8}");
            return 0;
        }
    }
    private static T Export<T>(string name) where T:Delegate =>
        Marshal.GetDelegateForFunctionPointer<T>(NativeLibrary.GetExport(NativeLibrary.GetMainProgramHandle(),name));
    // The DispatcherQueue types live in CoreMessagingXP rather than the
    // Microsoft.UI namespace DLL used by CsWinRT's name-based fallback.
    [DllImport("combase.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    private static extern int WindowsCreateString(string value,int length,out nint result);
    [DllImport("combase.dll", ExactSpelling=true)]
    private static extern int WindowsDeleteString(nint value);
    [DllImport("CoreMessagingXP.dll", ExactSpelling=true)]
    private static extern int DllGetActivationFactory(nint name,out nint result);
    private static nint DispatchFactory(string name,Guid iid)
    {
        if(!name.StartsWith("Microsoft.UI.Dispatching.",StringComparison.Ordinal))return 0;
        Marshal.ThrowExceptionForHR(WindowsCreateString(name,name.Length,out nint key));
        try{
            int hr=DllGetActivationFactory(key,out nint factory);
            if(hr<0){Trace("factory",Marshal.GetExceptionForHR(hr));return 0;}
            try{
                Marshal.ThrowExceptionForHR(Marshal.QueryInterface(factory,ref iid,out nint result));
                Trace("queueFactory");
                return result;
            }finally{Marshal.Release(factory);}
        }finally{WindowsDeleteString(key);}
    }
    [STAThread]
    static int Main()
    {
        Trace("main");
        AppDomain.CurrentDomain.UnhandledException+=(_,e)=>Trace("unhandled",e.ExceptionObject as Exception);
        try{return Start();}
        catch(Exception ex){Trace("start",ex);return 1;}
    }
    private static int Start()
    {
        var run=Export<NativeRun>("ZapFluentRun");
        WinRT.ComWrappersSupport.InitializeComWrappers();
        WinRT.ActivationFactory.ActivationHandler=DispatchFactory;
        Trace("start");
        var controller=DispatcherQueueController.CreateOnCurrentThread();
        try{
            Trace("dispatcher");
            var queue=controller.DispatcherQueue;
            SynchronizationContext.SetSynchronizationContext(new DispatcherQueueSynchronizationContext(queue));
            var app=new App();
            app.UnhandledException+=(_,e)=>Trace("xaml",e.Exception);
            Trace("app");
            try{return run(Render);}
            finally{Update(0,0,0,0);app.Manager.Dispose();GC.KeepAlive(app);}
        }finally{controller.ShutdownQueue();}
    }
}
