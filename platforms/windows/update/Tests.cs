// SPDX-License-Identifier: GPL-3.0-only
#if W7_TEST
using System;
using System.IO;
using System.Diagnostics;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace ZapIME
{
    internal static class Tests
    {
        static void Require(bool ok, string message)
        {
            if (!ok) throw new Exception("W7 " + message);
        }
        static string Env(string name) { return Environment.GetEnvironmentVariable(name) ?? ""; }
        static void CheckMaintenance(bool installed)
        {
            using (var item = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\ZapIME"))
            using (var run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run"))
            {
                Require((item != null) == installed, "uninstall registration");
                Require((run != null && run.GetValue("ZapIMEUpdate") != null) == installed, "login registration");
            }
            Require(Directory.Exists(Program.Home) == installed, "installation directory");
            Require(Installation.RegisteredPath() == (installed ? Path.Combine(Program.Home,"ZapIMETsf.dll") : null), "COM registration");
        }
        static void ManagedUpgrade(string dir, string data)
        {
            string old = Installation.PrepareManagedFixture();
            string dll = Path.Combine(old, "ZapIMETsf.dll");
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
            // Retry also verifies all restored maintenance values, types and old files.
            Require(Installation.Install(true, delegate { }, () => false) == dir, "managed upgrade");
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
                    Require(process.WaitForExit(30000), "setup timed out");
                    Require(process.ExitCode == 0, "setup failed " + process.StandardError.ReadToEnd());
                }
                string dir = Program.Home;
                CheckMaintenance(true);
                Require(Installation.Install(false, delegate { }, () => false) == dir, "installed version");
                Console.WriteLine("PASS W7 per-user registration and repeated setup");
                ManagedUpgrade(dir, data);
                Exercise(dir);
                Console.WriteLine("PASS W7 published service, replay rejection and recovery");
                Require(Installation.Install(false, delegate { }, () => false) == dir, "reopen after rollback");
                Directory.CreateDirectory(Path.Combine(data, "settings"));
                string db = Path.Combine(data, "library.sqlite3"), settings = Path.Combine(data, "settings", "input.json");
                File.WriteAllText(db, "synthetic");
                File.WriteAllText(settings, "{}");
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
                Require(File.ReadAllText(db) == "synthetic" && File.ReadAllText(settings) == "{}", "retain by default");
                dir = Installation.Install(false, delegate { }, () => false);
                CheckMaintenance(true);
                Require(!new Updates(dir).Load().automatic, "opt out");
                Installation.Uninstall(dir, true, delegate { });
                CheckMaintenance(false);
                Require(!File.Exists(db) && !File.Exists(settings), "explicit erase");
                Console.WriteLine("PASS W7 install, signed updates, cancellation, retention and explicit removal");
                return 0;
            }
            catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        }
    }
}
#endif
