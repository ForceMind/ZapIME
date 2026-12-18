// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Threading;
using Microsoft.Win32.SafeHandles;
using ZapIME;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace ZapIMEAccount
{
    internal static class AccountServer
    {
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool GetNamedPipeClientProcessId(SafePipeHandle pipe, out uint processId);

        static string StopName { get { return @"Local\ZapIME-W8-stop-" + WindowsIdentity.GetCurrent().User.Value; } }
        internal static void Stop()
        {
            EventWaitHandle stop;
            if (!EventWaitHandle.TryOpenExisting(StopName, out stop)) return;
            using (stop) stop.Set();
            for (int i = 0; i < 80; ++i)
            {
                Thread.Sleep(100);
                if (!EventWaitHandle.TryOpenExisting(StopName, out stop)) return;
                stop.Dispose();
            }
            throw new IOException("账户服务尚未退出，请稍后重试。");
        }

        static void Serve(NamedPipeServerStream pipe, AccountWorker worker)
        {
            uint pid;
            if (!GetNamedPipeClientProcessId(pipe.SafePipeHandle, out pid)) return;
            using (var caller = Process.GetProcessById(checked((int)pid)))
            {
                string path = caller.MainModule.FileName;
                if (caller.SessionId != Process.GetCurrentProcess().SessionId ||
                    !String.Equals(Path.GetDirectoryName(path), Program.Home, StringComparison.OrdinalIgnoreCase) ||
                    !Installation.HostName(Path.GetFileName(path))) return;
            }
            var request = Frames.Decode<Map>(Frames.Read(pipe, 65536));
            byte[] secret = Frames.Read(pipe, 512);
            try { Frames.Write(pipe, Frames.Encode(worker.Request(request, secret))); }
            finally { Frames.Clear(secret); }
        }

        internal static void Run()
        {
            if (!String.IsNullOrEmpty(Environment.GetEnvironmentVariable("ZAPIME_TEST_LIBRARY_ID")) ||
                !Installation.AccountConfigured(Program.Home)) return;
            string path=Path.Combine(Program.Home,"account-config.json");
            var config=File.Exists(path) ? AccountConfig.Load(path) : null;
            string root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZapIME", "windows");
            string pipeName = "ZapIME-W8-" + Process.GetCurrentProcess().SessionId + "-" + Build.Id;
            var sid = WindowsIdentity.GetCurrent().User;
            var security = new PipeSecurity();
            security.SetAccessRuleProtection(true, false);
            security.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.NetworkSid, null),
                PipeAccessRights.FullControl, AccessControlType.Deny));
            security.AddAccessRule(new PipeAccessRule(sid, PipeAccessRights.FullControl, AccessControlType.Allow));
            bool first;
            using (var stop = new EventWaitHandle(false, EventResetMode.ManualReset, StopName, out first))
            using (var guard = new Mutex(false, @"Global\ZapIME-W8-" + sid.Value))
            {
                if (!first) return;
                try { if (!guard.WaitOne(0)) return; } catch (AbandonedMutexException) { }
                try
                {
                    using (var worker = new AccountWorker(Program.Home, root, config))
                    {
                        while (!stop.WaitOne(0))
                        using (var pipe = new NamedPipeServerStream(pipeName, PipeDirection.InOut, 1,
                            PipeTransmissionMode.Byte, PipeOptions.Asynchronous, 65536, 65536, security))
                        {
                            var pending = pipe.BeginWaitForConnection(null, null);
                            using (var ready = pending.AsyncWaitHandle)
                            {
                                do
                                {
                                    if (!Program.Installed() || stop.WaitOne(0)) return;
                                    worker.Tick();
                                } while (!ready.WaitOne(1000));
                                pipe.EndWaitForConnection(pending);
                            }
                            using (var deadline = new Timer(delegate { pipe.Dispose(); }, null, 5000, Timeout.Infinite))
                            {
                                try { Serve(pipe, worker); }
                                catch (Exception) { /* Disconnected manager or invalid local frame. */ }
                            }
                        }
                    }
                }
                finally { guard.ReleaseMutex(); }
            }
        }
    }
}
