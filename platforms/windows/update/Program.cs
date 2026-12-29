// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Threading;
using System.Windows.Forms;

namespace ZapIME
{
    internal static class Program
    {
        internal static readonly string Home = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "ZapIME", Build.Id);
        static readonly string Channel = @"Local\ZapIME-" + WindowsIdentity.GetCurrent().User.Value;
        static bool Configured { get { return Build.Url.Length > 0 && Build.PublicKey.Length > 0; } }
        internal static void Init(string dir, bool automatic) { new Updates(dir).Init(automatic, Configured); }

        internal static bool Installed()
        {
            return String.Equals(Application.ExecutablePath, Path.Combine(Home, "ZapIMESetup.exe"), StringComparison.OrdinalIgnoreCase)
                && String.Equals(Installation.RegisteredPath(), Path.Combine(Home, "ZapIMETsf.dll"), StringComparison.OrdinalIgnoreCase);
        }
        static void Start(string path, string action)
        {
            using (Process.Start(new ProcessStartInfo(path, action) {
                WorkingDirectory = Path.GetDirectoryName(path), UseShellExecute = false
            })) { }
        }
        internal static void StartWatcher()
        {
            if (Configured) Start(Path.Combine(Home, "ZapIMESetup.exe"), "--watch");
            else Installation.StartHistory(Home);
        }
        static void Watch(Updates updates)
        {
            if (!Configured) return;
            bool owner;
            using (var stop = new EventWaitHandle(false, EventResetMode.ManualReset, Channel + "-stop", out owner))
            {
                if (!owner) return;
                do
                {
                    if (!Installed()) return;
                    try { updates.Run("--watch", Build.Url, Build.PublicKey); }
                    catch (IOException) { /* Another transfer may already own this cycle. */ }
                } while (!stop.WaitOne(TimeSpan.FromHours(12)));
            }
        }
        internal static string Remove(bool erase, Action<int,string> progress)
        {
            ZapIMEAccount.AccountServer.Stop();
            EventWaitHandle stop;
            if (EventWaitHandle.TryOpenExisting(Channel + "-stop", out stop))
            {
                using (stop) stop.Set();
                for (int i = 0; i < 40; i++)
                {
                    Thread.Sleep(100);
                    if (!EventWaitHandle.TryOpenExisting(Channel + "-stop", out stop)) break;
                    stop.Dispose();
                }
            }
            try { return Installation.Uninstall(Home, erase, progress); }
            catch
            {
                if (File.Exists(Path.Combine(Home, "ZapIMETsf.dll"))) StartWatcher();
                throw;
            }
        }

        [DllImport("user32.dll")]
        static extern bool SetProcessDPIAware();
        [STAThread]
        static int Main(string[] args)
        {
            string action = args.Length == 0 ? "" : args[0];
            if (args.Length > 1) return 2;
            try
            {
                if (action == "--uninstall")
                {
                    // The uninstaller must not lock the installation directory or take a caller-supplied path.
                    if (!String.Equals(Application.ExecutablePath, Path.Combine(Home, "ZapIMESetup.exe"), StringComparison.OrdinalIgnoreCase))
                        return 2;
                    string dir = Path.Combine(Path.GetTempPath(), "ZapIME-" + Guid.NewGuid().ToString("N"));
                    Directory.CreateDirectory(dir);
                    string helper = Path.Combine(dir, "ZapIMESetup.exe");
                    File.Copy(Application.ExecutablePath, helper);
                    Start(helper, "--confirm-uninstall");
                    return 0;
                }
                if (action == "" || action == "--install" || action == "--confirm-uninstall")
                {
                    bool owner;
                    using (var guard = new Mutex(true, Channel + "-setup", out owner))
                    {
                        if (!owner) return 3;
                        if (action == "--install")
                        {
                            Installation.Install(true, delegate { }, delegate { return false; });
                            StartWatcher();
                        }
                        else
                        {
                            SetProcessDPIAware();
                            Application.EnableVisualStyles();
                            Application.SetCompatibleTextRenderingDefault(false);
                            Application.Run(new SetupForm(action == "--confirm-uninstall"));
                        }
                        return 0;
                    }
                }
                // Only the read-only settings launcher can follow a newer installation.
                if (action == "--settings") { Installation.OpenSettings(Home); return 0; }
                if (!Installed()) return 2;
                var updates = new Updates(Home);
                switch (action)
                {
                    case "--account": ZapIMEAccount.AccountServer.Run(); break;
                    case "--watch":
                        Installation.StartHistory(Home);
                        if (Installation.AccountConfigured(Home))
                            Start(Path.Combine(Home, "ZapIMESetup.exe"), "--account");
                        Watch(updates); break;
                    case "--check": case "--download": case "--recover":
                        updates.Run(action, Build.Url, Build.PublicKey);
                        break;
                    default: updates.Preference(action); break;
                }
                return 0;
            }
            catch (Exception error)
            {
                if (action == "--account") return 1;
                if (action == "" || action == "--uninstall" || action == "--confirm-uninstall")
                    MessageBox.Show(error.Message, "闪电输入法", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                else
                {
                    using (var writer = new StreamWriter(Console.OpenStandardError(), new System.Text.UTF8Encoding(false)))
                        writer.WriteLine(error.GetType().Name + ": " + error.Message);
                }
                return 1;
            }
        }
    }
}
