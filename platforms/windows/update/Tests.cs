// SPDX-License-Identifier: GPL-3.0-only
#if W7_TEST
using System;
using System.IO;
using System.Diagnostics;
using System.Text.RegularExpressions;
using Microsoft.Win32;
using System.Drawing;
using System.Runtime.InteropServices;

namespace ZapIME
{
    internal static class Tests
    {
        static void Require(bool ok, string message)
        {
            if (!ok) throw new Exception("W7 " + message);
        }
        static string Env(string name) { return Environment.GetEnvironmentVariable(name) ?? ""; }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode, EntryPoint = "ExtractIconExW")]
        static extern uint ExtractIconEx(string path, int index, IntPtr[] large, IntPtr[] small, uint count);
        [DllImport("user32.dll")]
        static extern bool DestroyIcon(IntPtr icon);

        static Bitmap IconImage(string path)
        {
            Require(ExtractIconEx(path, -1, null, null, 0) == 1, "one app icon " + Path.GetFileName(path));
            var large = new IntPtr[1];
            try
            {
                Require(ExtractIconEx(path, 0, large, null, 1) == 1 && large[0] != IntPtr.Zero,
                    "extract app icon " + Path.GetFileName(path));
                using (var icon = Icon.FromHandle(large[0])) return icon.ToBitmap();
            }
            finally { if (large[0] != IntPtr.Zero) DestroyIcon(large[0]); }
        }

        static void CheckIcons(string dir)
        {
            using (Bitmap setup = IconImage(Path.Combine(dir, "ZapIMESetup.exe")))
            {
                string[] paths = Array.ConvertAll(File.ReadAllLines(Path.Combine(dir, "current.txt")),
                    hash => "ZapIMEHost-" + hash + ".exe");
                Array.Resize(ref paths, paths.Length + 1);
                paths[paths.Length - 1] = "ZapIMETsf.dll";
                foreach (string file in paths)
                    using (Bitmap image = IconImage(Path.Combine(dir, file)))
                    {
                        Require(image.Size == setup.Size, "app icon dimensions");
                        for (int y = 0; y < image.Height; ++y)
                            for (int x = 0; x < image.Width; ++x)
                                Require(setup.GetPixel(x, y) == image.GetPixel(x, y), "consistent app icon");
                    }
            }
            Console.WriteLine("PASS consistent installer, input service and TSF icons");
        }
        static void CheckMaintenance(bool installed)
        {
            using (var item = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\ZapIME"))
            using (var run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run"))
            {
                Require((item != null) == installed, "uninstall registration");
                Require((run != null && run.GetValue("ZapIMEUpdate") != null) == installed, "login registration");
            }
            Require(Directory.Exists(Program.Home) == installed, "installation directory");
            Require(File.Exists(Installation.StartShortcutPath()) == installed, "start-menu registration");
            if (installed)
            {
                Require(Installation.StartShortcutCurrent(Program.Home), "start-menu settings and icon");
                Require(Installation.SwitcherIconCurrent(Program.Home), "input switcher icon path");
            }
            Require(Installation.RegisteredPath() == (installed ? Path.Combine(Program.Home,"ZapIMETsf.dll") : null), "COM registration");
        }
        static void CheckHandoffPointers()
        {
            const string handoff = "d6873ad6dde9c47da815cab487d97ec14516db93a1f1b00c31c2b8bed755e188";
            CheckPointerSet("bf356f2", "08cc952d9f48f7f0d0189fa003b422ffaf510905067635b9742e74ca887da95f",
                handoff, "b9c5ccba2dffa206a619c9c0e68033bba63b342e281888479c2ead00c639a216",
                "51b74b02e1e286fd4df3891afa76bf7620bff72cd53a3dbed9a09ed7afdf162a");
            CheckPointerSet("c31047d", "e842420a5b87388c9b576a73fb6880af2774e75ce45bbe76f3e84f9abc26ef95",
                "5e09d674e7edb4855245d3b1aad3c98faac9e21327e80331141faf4750441efa", handoff,
                "2f77ea5f211cf223ad49f09f95898fac850983598c31975975bfbbd2e82a5e50");
            CheckPointerSet("db7de90", "44b31d22106e93abd8716f508141ed5f0f60d273038ed8d248c3c3a8bbbb096b",
                "57c5e0ccff9ba0f3c3c99e3cfba882ff5b2e5c2f4b4088bcf5e8392144391c93",
                "5e09d674e7edb4855245d3b1aad3c98faac9e21327e80331141faf4750441efa",
                "61e8a44e67d00004941a3f74dd86d17b87e5f53d8808bbb9f0a9369ec2c08351");
            CheckPointerSet("b2beb3a", "6dffdb94c9c873633e1c72dd78411ea74e4a2de0710c970e16e79327241580cd",
                "9b06a928bad0daf5c7bc3a3ada0fc2d32f0a3d11948dd37148ff214ff4fd58ad",
                "57c5e0ccff9ba0f3c3c99e3cfba882ff5b2e5c2f4b4088bcf5e8392144391c93",
                "e89f81536aa4b0569fe6589cad4e579bb9e9d08b2f15e747a56ebb24d33d3831");
            CheckPointerSet("87fe635", "3ff0aa9918da9485058c8515c9f33d46a3b186eac275a8700b3679de9579a512",
                "32d189b76fe01c5d07801ad1a595ce4fe5e7e79b7e0f5d46a78eb0a209369c25",
                "9b06a928bad0daf5c7bc3a3ada0fc2d32f0a3d11948dd37148ff214ff4fd58ad",
                "f21aed6321d1d2b738fcb7968cc5594822fac83e2174f7eac70d5f9d7afbf115");
        }
        static void CheckPointerSet(string active, string original, string primary, string fallback, string packagedFallback)
        {
            string packaged = primary + "\n" + packagedFallback;
            string pair = primary + "\n" + fallback;
            string root = Path.Combine(Path.GetTempPath(), "zapime-pointer-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try
            {
                foreach (string id in new[] { "87fe635", "b2beb3a", "db7de90", "c31047d", "bf356f2", "1234567", "8f5ec8e", "e408dd2", "28e488b", "8fca44f",
                                              "83f7078", "d8f40bd", "0d75ef6", "8e6ee92", "365f558", "0449a64", "3d23ff0" })
                {
                    string dir = Directory.CreateDirectory(Path.Combine(root, id)).FullName;
                    string path = Path.Combine(dir, "current.txt");
                    try
                    {
                        File.WriteAllText(path, pair);
                        bool retained = id != active && id != "1234567" && id != "87fe635" &&
                            (id != "b2beb3a" || active == "87fe635") &&
                            (id != "db7de90" || active == "b2beb3a" || active == "87fe635") &&
                            (id != "c31047d" || active == "db7de90" || active == "b2beb3a" || active == "87fe635");
                        Require(Installation.VerifiedPriorPointer(dir, original, active) == retained,
                            "retained bridge membership " + id);
                        foreach (string owner in new[] { null, "8f5ec8e", "bf356f2", "c31047d", "db7de90", "b2beb3a", "87fe635" })
                            if (owner != active)
                                Require(!Installation.VerifiedPriorPointer(dir, original, owner), "wrong bridge owner");
                        foreach (string bad in new[] { fallback + "\n" + primary, pair + "\n",
                                primary + "\n" + new string('a', 64), packaged })
                        {
                            File.WriteAllText(path, bad);
                            Require(!Installation.VerifiedPriorPointer(dir, original, active), "stale or changed pointer");
                        }
                        if (id == active) Require(Installation.VerifiedPriorPointer(dir, original, null),
                            active + " requires its archived pointer");
                    }
                    finally { File.Delete(path); Directory.Delete(dir); }
                }
            }
            finally { Directory.Delete(root); }
            Console.WriteLine("PASS " + active + " archived pointer, retained bridge pairs and rejection cases");
        }

        static void ManagedUpgrade(string dir, string data)
        {
            string old = Installation.PrepareManagedFixture();
            string dll = Path.Combine(old, "ZapIMETsf.dll");
            Require(Installation.SwitcherIconCurrent(old), "old input switcher icon");
            Installation.TestBridgeRollback(old);
            string manifest = Path.Combine(old, "payload.txt");
            byte[] original = File.ReadAllBytes(manifest);
            bool refused = false;
            try
            {
                File.AppendAllText(manifest, "invalid");
                Installation.Install(true, delegate { }, () => false);
            }
            catch (System.Security.Cryptography.CryptographicException) { refused = true; }
            finally { File.WriteAllBytes(manifest, original); }
            Require(refused && Installation.RegisteredPath() == dll && !Directory.Exists(dir), "old manifest guard");
            Directory.CreateDirectory(data);
            string db = Path.Combine(data, "library.sqlite3");
            File.WriteAllText(db, "synthetic");
            bool cancelled = false;
            int progress = 0;
            try { Installation.Install(true, (n, text) => progress = n, () => progress >= 98); }
            catch (OperationCanceledException) { cancelled = true; }
            Require(cancelled && Installation.RegisteredPath() == dll && !Directory.Exists(dir), "upgrade rollback");
            Require(Installation.SwitcherIconCurrent(old) && Installation.StartShortcutCurrent(old),
                "upgrade icon and shortcut rollback");
            var probe = new ProcessStartInfo(Path.Combine(Path.GetDirectoryName(typeof(Tests).Assembly.Location),
                "ZapIMEManagerProbe.exe"), "\"" + old + "\" \"" + dir + "\"") {
                UseShellExecute = false, RedirectStandardInput = true, RedirectStandardOutput = true
            };
            using (var child = Process.Start(probe))
            {
                var ready = child.StandardOutput.ReadLineAsync();
                Require(ready.Wait(8000) && ready.Result == "ready", "old session before upgrade");
                // Retry also verifies all restored maintenance values, types and old files.
                Require(Installation.Install(true, delegate { }, () => false) == dir, "managed upgrade");
                child.StandardInput.WriteLine("check");
                Require(child.WaitForExit(30000) && child.ExitCode == 0, "live manager handoff");
            }
            ZapIMEAccount.AccountServer.Stop();
            Console.WriteLine("PASS retained session opens active word, clipboard and settings windows with live account pipe");
            CheckMaintenance(true);
            Require(File.Exists(dll) && File.ReadAllText(db) == "synthetic", "upgrade retention");
            foreach (string model in new[] { "msime-bigram.bin", "msime-trigram.bin",
                        "sentence-model.safetensors", "sentence-model-desktop.safetensors" })
                Require(File.Exists(Path.Combine(dir, "EngineResources", "Ranking", model)), "installed model");
            Console.WriteLine("PASS W7 managed upgrade, old manifest guard, rollback, retention and four ranking models");
        }
        static void Exercise(string dir)
        {
            var u = new Updates(dir);
            string file = Path.Combine(dir, "current.txt");
            string[] ids = File.ReadAllLines(file);
            Require(ids.Length == 2 && ids[0] != ids[1], "initial images");
            string old = ids[0], next = ids[1];
            string candidate = Path.Combine(dir, "ZapIMEHost-" + next + ".exe");
            Require(u.Load().status == "unconfigured" && u.Load().automatic && u.Load().download, "development source");
            u.Preference("--auto-off");
            u.Preference("--download-on");
            Require(!u.Load().automatic && !u.Load().download, "dependent switches");
            u.Preference("--auto-on");
            FeedTests.WithRelease(candidate, Build.Sequence + 1, "1.0.1", delegate(string url, string key)
            {
                u.Run("--watch", url, key);
                Require(u.Load().status == "available" && File.ReadAllLines(file)[0] == old, "check only");
                // Force the actual file publication path, not reuse of an existing image.
                File.Delete(candidate);
                u.Preference("--download-on");
                u.Run("--watch", url, key);
                Require(u.Load().status == "ready" && u.Load().progress == 100 && File.Exists(candidate) &&
                    File.ReadAllText(file) == next + "\n" + old, "signed download and pointer");
                u.Run("--check", url, key);
                Require(u.Load().status == "latest", "same release");
                string failure = Path.Combine(dir, "recovery.txt");
                File.WriteAllText(failure, next + "\n-");
                u.Run("--recover", url, key);
                Require(File.ReadAllText(file) == old && File.ReadAllText(failure) == next + "\n" + old,
                    "explicit recovery");
                u.Run("--download", url, key);
                Require(File.ReadAllText(file) == old && u.Load().sequence == Build.Sequence + 1, "quarantine");
            });
            FeedTests.WithRelease(candidate, Build.Sequence, "1.0.0", delegate(string url, string key) {
                u.Run("--download", url, key);
                Require(u.Load().status == "invalid" && File.ReadAllText(file) == old, "downgrade after rollback");
            });
        }
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_open16([MarshalAs(UnmanagedType.LPWStr)]string path, out IntPtr db);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_prepare16_v2(IntPtr db, [MarshalAs(UnmanagedType.LPWStr)]string sql, int n, out IntPtr stmt, IntPtr tail);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_step(IntPtr stmt);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_column_int(IntPtr stmt, int col);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_finalize(IntPtr stmt);
        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        static extern int sqlite3_close(IntPtr db);

        static bool CapturedOnce(string path)
        {
            if (!File.Exists(path)) return false;
            IntPtr db = IntPtr.Zero, stmt = IntPtr.Zero;
            try
            {
                return sqlite3_open16(path, out db) == 0 &&
                    sqlite3_prepare16_v2(db, "SELECT count(*),sum(text='合成独立记录样本') FROM library_local_history",
                        -1, out stmt, IntPtr.Zero) == 0 && sqlite3_step(stmt) == 100 &&
                    sqlite3_column_int(stmt, 0) == 1 && sqlite3_column_int(stmt, 1) == 1;
            }
            finally
            {
                if (stmt != IntPtr.Zero) sqlite3_finalize(stmt);
                if (db != IntPtr.Zero) sqlite3_close(db);
            }
        }

        static bool HistoryAlive()
        {
            System.Threading.EventWaitHandle stop;
            if (!System.Threading.EventWaitHandle.TryOpenExisting(Installation.HistoryStop, out stop)) return false;
            stop.Dispose();
            return true;
        }

        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern IntPtr FindWindow(string cls,string name);
        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string cls,string name);
        [DllImport("user32.dll")]
        static extern IntPtr SendMessageTimeoutW(IntPtr h,uint message,IntPtr w,IntPtr l,uint flags,uint ms,out UIntPtr result);
        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern IntPtr GetProp(IntPtr h,string key);
        [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
        [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h,uint message,IntPtr w,IntPtr l);
        [DllImport("user32.dll")] static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
        static void Stroke(byte vk,bool up) { keybd_event(vk,0,up?2u:0u,UIntPtr.Zero); }
        static int RecallStage()
        {
            var popup=FindWindow("ZapIME.QuickClipboard",null);
            return popup==IntPtr.Zero?0:GetProp(popup,"ZapIME.RecallStage").ToInt32();
        }
        static void PumpUntil(Func<bool> ready,string label)
        {
            var clock=Stopwatch.StartNew();
            do {
                System.Windows.Forms.Application.DoEvents();
                if(ready())return;
                System.Threading.Thread.Sleep(10);
            } while(clock.ElapsedMilliseconds < 6000);
            throw new Exception("global recall " + label + " stage=" + RecallStage());
        }
        // The login entry launches the hotkey worker independently of history.
        // History exit does not imply that the hotkey loop is pumping messages.
        static bool QuickWorkerReady()
        {
            IntPtr receiver=FindWindowEx(new IntPtr(-3),IntPtr.Zero,"ZapIME.Assistant.Key",null);
            UIntPtr result;
            if(receiver==IntPtr.Zero || SendMessageTimeoutW(receiver,0,IntPtr.Zero,IntPtr.Zero,2,150,out result)==IntPtr.Zero)
                return false;
            System.Threading.EventWaitHandle conflict;
            if(!System.Threading.EventWaitHandle.TryOpenExisting(@"Local\ZapIME.Quick.Conflict.v1",out conflict))return false;
            using(conflict)return !conflict.WaitOne(0);
        }
        static void QuickRecall()
        {
            using(var form=new System.Windows.Forms.Form())
            using(var box=new System.Windows.Forms.TextBox())
            {
                box.ImeMode=System.Windows.Forms.ImeMode.Disable;
                box.Text="A|B";
                form.Controls.Add(box);
                form.Show();
                SetForegroundWindow(form.Handle);
                form.Activate();
                box.Focus();
                box.Select(1,0);
                PumpUntil(QuickWorkerReady,"hotkey worker ready");
                var stable=Stopwatch.StartNew();
                PumpUntil(delegate {
                    if(!box.Focused || GetForegroundWindow()!=form.Handle || box.Capture ||
                       box.SelectionStart!=1 || box.SelectionLength!=0 ||
                       System.Windows.Forms.Control.ModifierKeys!=System.Windows.Forms.Keys.None)
                    {
                        stable.Restart();
                        return false;
                    }
                    return stable.ElapsedMilliseconds>=100;
                },"stable editor focus and caret");
                Console.WriteLine("global_recall step=synthetic_editor");
                Action chord=delegate {
                    Require(box.Focused && GetForegroundWindow()==form.Handle,"synthetic editor only");
                    Stroke(0xA2,false);Stroke(0xA0,false);Stroke(0xBA,false);
                    Stroke(0xBA,true);Stroke(0xA0,true);Stroke(0xA2,true);
                };
                Action open=delegate {
                    chord();
                    PumpUntil(delegate {
                        var popup=FindWindow("ZapIME.QuickClipboard",null);
                        return popup!=IntPtr.Zero && GetForegroundWindow()==popup &&
                               GetProp(popup,"ZapIME.ClipboardPreview")!=IntPtr.Zero;
                    },"open with recording disabled and preview");
                };
                open();
                Console.WriteLine("global_recall step=preview");
                box.Select(0,0);
                Stroke(13,false);Stroke(13,true);
                PumpUntil(()=>box.Focused&&GetForegroundWindow()==form.Handle&&RecallStage()==5,"restore after changed selection");
                Require(box.Text=="A|B","no stale write");
                Console.WriteLine("global_recall step=stale_caret_refused");
                box.Select(1,0);
                open();
                Stroke(13,false);Stroke(13,true);
                PumpUntil(()=>box.Focused&&RecallStage()==12&&box.Text=="A合成独立记录样本|B","exact caret and single insert");
                box.PasswordChar='*';
                box.Select(1,0);
                chord();
                PumpUntil(delegate {
                    var h=FindWindow("ZapIME.QuickClipboard",null);
                    return h!=IntPtr.Zero && GetProp(h,"ZapIME.EditorPID")!=IntPtr.Zero && box.Focused &&
                        GetProp(h,"ZapIME.ClipboardRows")==IntPtr.Zero && GetProp(h,"ZapIME.ClipboardPreview")==IntPtr.Zero;
                },"password field refused before list");
                Require(System.Windows.Forms.Clipboard.GetText()=="关闭后的合成文字","system clipboard unchanged");
                box.PasswordChar='\0';
                box.Select(1,0);
                string original=box.Text;
                PumpUntil(()=>box.Focused && GetForegroundWindow()==form.Handle,"assistant editor focus");
                Stroke(0xA2,false);Stroke(0xA0,false);Stroke(0x4A,false);
                Stroke(0x4A,true);Stroke(0xA0,true);Stroke(0xA2,true);
                PumpUntil(delegate {
                    var h=FindWindow("ZapIME.Assistant","闪电助手");
                    return h!=IntPtr.Zero && GetForegroundWindow()==h;
                },"global assistant without TIP");
                var assistant=FindWindow("ZapIME.Assistant","闪电助手");
                Require(PostMessageW(assistant,0x10,IntPtr.Zero,IntPtr.Zero),"close blank assistant");
                PumpUntil(()=>FindWindow("ZapIME.Assistant","闪电助手")==IntPtr.Zero && box.Focused,
                    "assistant returns to original editor");
                Require(box.Text==original && System.Windows.Forms.Clipboard.GetText()=="关闭后的合成文字",
                    "assistant opening did not change text or clipboard");
                Console.WriteLine("PASS W13.2 global assistant chord without TIP, no mutation and focus return");
                form.Close();
            }
            Console.WriteLine("PASS global shortcut without TIP or recording, full preview, stale caret, direct insert, unchanged clipboard");
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern bool MoveFileEx(string source, string destination, uint flags);

        // Mirror ClipboardHistory.cpp. A foreground reader shares deletion,
        // not in-place changes. Never publish truncated or partial consent.
        static void PublishConsent(string pref, string json, bool replace)
        {
            string next = pref + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                File.WriteAllText(next, json);
                var timer = Stopwatch.StartNew();
                const uint overwrite = 1, writeThrough = 8;
                while (!MoveFileEx(next, pref, replace ? overwrite | writeThrough : writeThrough))
                {
                    int error = Marshal.GetLastWin32Error();
                    if (!replace || (error != 5 && error != 32 && error != 33) || timer.ElapsedMilliseconds >= 1000)
                        throw new System.ComponentModel.Win32Exception(error);
                    System.Threading.Thread.Sleep(20);
                }
                Require(File.ReadAllText(pref) == json, "consent publication");
            }
            finally { if (File.Exists(next)) File.Delete(next); }
        }

        static void LoginHistory(string dir, string data)
        {
            // Only called inside the hosted-runner + empty profile gate, without a manager or TIP worker.
            string folder = Path.Combine(data, "settings"), db = Path.Combine(data, "library.sqlite3");
            string pref = Path.Combine(folder, "clipboard-history.json");
            Require(!File.Exists(pref) && !File.Exists(db) && !HistoryAlive(), "default off");
            Directory.CreateDirectory(folder);
            string exe = Path.Combine(dir, "ZapIMESetup.exe");
            Require((string)Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run",
                "ZapIMEUpdate", null) == "\"" + exe + "\" --watch", "login command");
            System.Windows.Forms.Clipboard.SetText("不补录的合成文字");
            PublishConsent(pref, "{\"enabled\":true,\"revision\":1}", false);
            try
            {
                using (var child = Process.Start(new ProcessStartInfo(exe, "--watch") { UseShellExecute = false }))
                    Require(child.WaitForExit(10000) && child.ExitCode == 0, "unconfigured login entry");
                Require(System.Threading.SpinWait.SpinUntil(HistoryAlive, 5000), "independent history process");
                Installation.StartHistory(dir);
                System.Threading.Thread.Sleep(900);
                Require(HistoryAlive() && !File.Exists(db), "no backfill on login");
                System.Windows.Forms.Clipboard.SetText("合成独立记录样本");
                Require(System.Threading.SpinWait.SpinUntil(() => CapturedOnce(db), 5000), "capture without editor or manager");
            }
            finally
            {
                PublishConsent(pref, "{\"enabled\":false,\"revision\":2}", true);
                ZapIMEAccount.AccountServer.Stop();
            }
            Require(System.Threading.SpinWait.SpinUntil(() => !HistoryAlive(), 5000), "history process exited on opt-out");
            System.Windows.Forms.Clipboard.SetText("关闭后的合成文字");
            System.Threading.Thread.Sleep(300);
            Require(CapturedOnce(db), "no capture after opt-out");
            QuickRecall();
            Console.WriteLine("PASS independent clipboard: login, duplicate launch, no backfill, capture without UI or TIP, opt-out exit");
        }

        [STAThread]
        static int Main()
        {
            Console.OutputEncoding = new System.Text.UTF8Encoding(false);
            try
            {
                string run = Env("GITHUB_RUN_ID");
                Require(Env("GITHUB_ACTIONS") == "true" && Env("RUNNER_ENVIRONMENT") == "github-hosted" &&
                    Regex.IsMatch(run, @"\A[0-9]+\z") && Regex.IsMatch(Env("GITHUB_RUN_ATTEMPT"), @"\A[0-9]+\z") &&
                    Env("ZAPIME_EMPTY_ZH_FIXTURE") == run, "disposable runner only");
                string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
                string data = Path.Combine(local, "ZapIME", "windows");
                Require(!Directory.Exists(Path.Combine(local, "Programs", "ZapIME")) &&
                    !Directory.Exists(data) && !File.Exists(data), "empty user required");
                CheckMaintenance(false);
                string old = "f628b0bc1eb9c99ca034a9513a724209d2325eec8d9dd04bea3c54948a599065";
                string next = "7bf6bac711355fba2c8c907883717b38866277375f1e10cfb041f7b61e15e842";
                Require(Installation.ApprovedS7HotPointer(next + "\n" + old) &&
                    !Installation.ApprovedS7HotPointer(old + "\n" + next) &&
                    !Installation.ApprovedS7HotPointer(next + "\n" + old + "\n") &&
                    !Installation.ApprovedS7HotPointer(next + "\n" + new string('a', 64)), "known hot-service pointer only");
                CheckHandoffPointers();
                FeedTests.Run(Path.GetTempPath());
                Console.WriteLine("PASS W7 RSA-3072, download integrity and negative cases");
                int progress = 0;
                bool cancelled = false;
                try { Installation.Install(true, (n, text) => progress = n, () => progress >= 45); }
                catch (OperationCanceledException) { cancelled = true; }
                Require(cancelled, "cancelled install");
                CheckMaintenance(false);
                Console.WriteLine("PASS W7 cancellation before publication");
                string source = Path.GetDirectoryName(typeof(Tests).Assembly.Location);
                var setup = new ProcessStartInfo(Path.Combine(source, "ZapIMESetup.exe"), "--install")
                    { UseShellExecute = false, WorkingDirectory = source, RedirectStandardError = true,
                      StandardErrorEncoding = System.Text.Encoding.UTF8 };
                using (var process = Process.Start(setup))
                {
                    // A verified resident host may inherit the writer. On success the
                    // setup exit code is final, even while that process stays alive.
                    var errors=process.StandardError.ReadToEndAsync();
                    Require(process.WaitForExit(30000), "setup timed out");
                    if(process.ExitCode!=0)
                        throw new Exception("setup failed " + process.ExitCode + " " +
                            (errors.Wait(500)?errors.Result:"error stream still held by a child"));
                    Console.WriteLine("PASS W7 setup process completed while hotkey host resident");
                }
                string dir = Program.Home;
                CheckMaintenance(true);
                CheckIcons(dir);
                Require(Installation.Install(false, delegate { }, () => false) == dir, "installed version");
                Console.WriteLine("PASS W7 per-user registration and repeated setup");
                LoginHistory(dir, data);
                new Updates(dir).Preference("--auto-off");
                ManagedUpgrade(dir, data);
                var preferences = new Updates(dir);
                Require(!preferences.Load().automatic && !preferences.Load().download, "preserve prior preferences");
                preferences.Preference("--auto-on");
                preferences.Preference("--download-on");
                Exercise(dir);
                Console.WriteLine("PASS W7 published service, replay rejection and recovery");
                Require(Installation.Install(false, delegate { }, () => false) == dir, "reopen after rollback");
                Directory.CreateDirectory(Path.Combine(data, "settings"));
                string db = Path.Combine(data, "library.sqlite3"), settings = Path.Combine(data, "settings", "input.json");
                File.WriteAllText(db, "synthetic");
                File.WriteAllText(settings, "{}");
                string history = Path.Combine(data, "settings", "clipboard-history.json");
                PublishConsent(history, "{}", true);
                string journal = Path.Combine(data, "local-input", "journal.db");
                Directory.CreateDirectory(Path.GetDirectoryName(journal));
                File.WriteAllText(journal, "synthetic-journal");
                bool occupied = false;
                using (File.Open(Path.Combine(dir, "current.txt"), FileMode.Open, FileAccess.Read, FileShare.None))
                {
                    try { Installation.Uninstall(dir, true, delegate { }); }
                    catch (IOException) { occupied = true; }
                }
                Require(occupied && File.Exists(db), "busy guard");
                CheckMaintenance(true);
                Installation.Uninstall(dir, false, delegate { });
                CheckMaintenance(false);
                Console.WriteLine("PASS W7 uninstall without erasure");
                Require(File.ReadAllText(db) == "synthetic" && File.ReadAllText(settings) == "{}" && File.ReadAllText(history) == "{}", "retain by default");
                Require(File.ReadAllText(journal) == "synthetic-journal", "retain journal by default");
                dir = Installation.Install(false, delegate { }, () => false);
                CheckMaintenance(true);
                Require(!new Updates(dir).Load().automatic, "opt out");
                Installation.Uninstall(dir, true, delegate { });
                CheckMaintenance(false);
                Require(!File.Exists(db) && !File.Exists(settings) && !File.Exists(history), "explicit erase");
                Require(!File.Exists(journal), "explicit journal erase");
                Console.WriteLine("PASS W7 install, signed updates, cancellation, retention and explicit removal");
                return 0;
            }
            catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        }
    }
}
#endif
