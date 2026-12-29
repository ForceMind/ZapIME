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
        if(System.IO.Path.GetFileName(Environment.ProcessPath)=="ZapIMEFluentProbe.exe"){
            try{
                var path=Microsoft.Windows.ApplicationModel.Resources.ResourceLoader.GetDefaultResourceFilePath();
                var map=new Microsoft.Windows.ApplicationModel.Resources.ResourceManager(path).MainResourceMap;
                Program.Trace($"PRI {path} entries {map.ResourceCount}");
            }catch(Exception ex){Program.Trace("PRI",ex);}
        }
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
    internal static void Trace(string stage, Exception? ex=null)
    {
        if(Environment.GetEnvironmentVariable("GITHUB_ACTIONS")!="true" ||
           Environment.GetEnvironmentVariable("RUNNER_ENVIRONMENT")!="github-hosted" ||
           !ulong.TryParse(Environment.GetEnvironmentVariable("GITHUB_RUN_ID"), out var id))return;
        try {
            string method="";
            if(ex!=null&&System.IO.Path.GetFileName(Environment.ProcessPath)=="ZapIMEFluentProbe.exe")
                method=ex.Message.Replace('\r',' ').Replace('\n',' ');
            if(ex!=null)foreach(var frame in new System.Diagnostics.StackTrace(ex,false).GetFrames()){
                var call=frame.GetMethod();
                method+=$" {call?.DeclaringType?.Name}.{call?.Name}";
            }
            System.IO.File.AppendAllText(System.IO.Path.Combine(System.IO.Path.GetTempPath(), $"zapime-ui-{id}.log"),
                $"Fluent {stage} {ex?.GetType().Name} {ex?.HResult:X8} {method}\n");
        }catch(System.IO.IOException){}
    }
    private static int Update(nint window,int width,int height,nint state)
    {
        try
        {
            if(window==0){
                source?.Dispose(); source=null; surface=null; return 1;
            }
            if(source==null){
                Trace("initialize");
                source=new DesktopWindowXamlSource();
                Trace("attach");
                source.Initialize(Microsoft.UI.Win32Interop.GetWindowIdFromWindow(window));
                Trace("surface");
                surface=new Surface(Export<ActionCallback>("ZapFluentAction"));
                source.Content=surface.Root;
                surface.Root.Loaded+=(_,_)=>Trace("loaded");
            }
            if(width<=0 || height<=0){source.SiteBridge.Hide();return 1;}
            if(!surface!.Root.IsLoaded)Trace("content");
            surface.Update(Marshal.PtrToStringUTF8(state)!);
            source.SiteBridge.MoveAndResize(new RectInt32(0,0,width,height));
            source.SiteBridge.Show();
            if(!surface.Root.IsLoaded)Trace("shown");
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
