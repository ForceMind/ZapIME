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
    public App() => InitializeComponent();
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
    private static int Update(nint window,int width,int height,nint state)
    {
        try
        {
            if(window==0){
                source?.Dispose(); source=null; surface=null; return 1;
            }
            if(source==null){
                source=new DesktopWindowXamlSource();
                source.Initialize(Microsoft.UI.Win32Interop.GetWindowIdFromWindow(window));
                surface=new Surface(Export<ActionCallback>("ZapFluentAction"));
                source.Content=surface.Root;
            }
            if(width<=0 || height<=0){source.SiteBridge.Hide();return 1;}
            surface!.Update(Marshal.PtrToStringUTF8(state)!);
            source.SiteBridge.MoveAndResize(new RectInt32(0,0,width,height));
            source.SiteBridge.Show();
            return 1;
        }
        catch(Exception ex){
            Console.Error.WriteLine($"Fluent render failed {ex.GetType().Name} 0x{ex.HResult:X8}");
            return 0;
        }
    }
    private static T Export<T>(string name) where T:Delegate =>
        Marshal.GetDelegateForFunctionPointer<T>(NativeLibrary.GetExport(NativeLibrary.GetMainProgramHandle(),name));
    [STAThread]
    static int Main()
    {
        int code=1;
        var run=Export<NativeRun>("ZapFluentRun");
        WinRT.ComWrappersSupport.InitializeComWrappers();
        Application.Start(_=>{
            var queue=DispatcherQueue.GetForCurrentThread();
            SynchronizationContext.SetSynchronizationContext(new DispatcherQueueSynchronizationContext(queue));
            var app=new App();
            queue.TryEnqueue(()=>{
                try { code=run(Render); }
                finally { Update(0,0,0,0); app.Exit(); }
            });
        });
        return code;
    }
}
