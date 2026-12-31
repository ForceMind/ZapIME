// SPDX-License-Identifier: GPL-3.0-only
using Microsoft.Win32;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace ZapIME
{
    internal static class Installation
    {
        private const string Clsid = "{D72EF286-C9D0-4AAE-B13A-18E84F59B765}";
        private const string Tip = @"Software\Microsoft\CTF\TIP\" + Clsid;
        private const string Profile = "0x0804:" + Clsid + "{042DCDBD-B1DC-4A0D-931C-567221A172E8}";
        private const string Com = @"Software\Classes\CLSID\" + Clsid;
        private const string Inproc = Com + @"\InprocServer32";
        private const string Run = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string RunName = "ZapIMEUpdate";
        private const string Removal = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\ZapIME";
        private const string Setup = "ZapIMESetup.exe";
        private const string Manifest = "payload.txt";
        private const string PriorId = "b4d8aea";
        private const string PriorHash = "2ffa36ddd288c9b057eeab8b2df2471ea24bdedd380358f88b338eeb0744475e";
        private const string PriorW7 = "b6f685c";
        private const string PriorRanking = "173aa3a";
        private const string PriorFast = "f01ee78";
        private const string PriorSingle = "c173234";
        private const string PriorForecast = "a32b63c";
        private const string PriorPaste = "2db710c";
        private const string PriorBrowser = "93e5702";
        private const string PriorS7 = "3d23ff0";
        private const string PriorModels = "b2beb3a";
        private const string PriorChat = "87fe635";
        private const string PriorRecall = "db7de90";
        private const string PriorMemory = "c31047d";
        private const string PriorHandoff = "bf356f2";
        private const string PriorQuick = "8f5ec8e";
        private const string PriorHistory = "e408dd2";
        private const string PriorWinUI = "28e488b";
        private const string PriorKeypad = "8fca44f";
        private const string PriorBlue = "83f7078";
        private const string PriorConsent = "d8f40bd";
        private const string PriorSingleton = "0d75ef6";
        private const string PriorCenter = "8e6ee92";
        private const string PriorManager = "365f558";
        private const string PriorRegistration = "0449a64";
        private static readonly string[] HandoffRetained = {
            PriorQuick, PriorHistory, PriorWinUI, PriorKeypad, PriorBlue, PriorConsent,
            PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7
        };
        private static readonly string[] MemoryRetained = new List<string>(HandoffRetained) { PriorHandoff }.ToArray();
        private static readonly string[] RecallRetained = new List<string>(MemoryRetained) { PriorMemory }.ToArray();
        private static readonly string[] ModelsRetained = new List<string>(RecallRetained) { PriorRecall }.ToArray();
        private static readonly string[] ChatRetained = new List<string>(ModelsRetained) { PriorModels }.ToArray();
        private const string PriorS7Original = "f628b0bc1eb9c99ca034a9513a724209d2325eec8d9dd04bea3c54948a599065";
        private const string PriorS7Hot = "7bf6bac711355fba2c8c907883717b38866277375f1e10cfb041f7b61e15e842";
        private static readonly Regex Digest = new Regex(@"\A[0-9a-f]{64}\z", RegexOptions.CultureInvariant);
        private static readonly Regex Id = new Regex(@"\A[0-9a-f]{7}\z", RegexOptions.CultureInvariant);
        private static readonly UTF8Encoding Utf8 = new UTF8Encoding(false, true);
        private static readonly string[] MutableFiles = {
            "update.json", "update.tmp", "current.tmp", "recovery.txt", "recovery.tmp",
            "watch.lock", "update.lock", "download.tmp"
        };

        private static string BaseDirectory()
        {
            string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            if (String.IsNullOrWhiteSpace(local) || !Id.IsMatch(Build.Id))
                throw new IOException("无法确认安装路径。");
            string dir = Path.Combine(local, "Programs", "ZapIME");
            SafePath(dir);
            return dir;
        }

        private static string ProgramDirectory()
        {
            return Path.Combine(BaseDirectory(), Build.Id);
        }

        private static string SetupPath()
        {
            return Path.Combine(Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location), Setup);
        }

        private static bool SamePath(string a, string b)
        {
            return !String.IsNullOrEmpty(a) && !String.IsNullOrEmpty(b) &&
                   String.Equals(Path.GetFullPath(a), Path.GetFullPath(b),
                                 StringComparison.OrdinalIgnoreCase);
        }

        // Fail closed on any reparse point, including a parent's junction.
        private static void SafePath(string name)
        {
            string path = Path.GetFullPath(name);
            if (!Path.IsPathRooted(path) || path.StartsWith(@"\\", StringComparison.Ordinal))
                throw new IOException("安装和资料路径必须位于本机磁盘。");
            for (string part = path; part != null; part = Path.GetDirectoryName(part))
            {
                try
                {
                    if ((File.GetAttributes(part) & FileAttributes.ReparsePoint) != 0)
                        throw new IOException("拒绝通过链接访问安装或资料文件。");
                }
                catch (FileNotFoundException) { }
                catch (DirectoryNotFoundException) { }
            }
        }

        private static string Sha(string file)
        {
            SafePath(file);
            using (var stream = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var hash = SHA256.Create())
                return Hex(hash.ComputeHash(stream));
        }

        private static string Hex(byte[] data)
        {
            var result = new StringBuilder(data.Length * 2);
            foreach (byte item in data)
                result.Append(item.ToString("x2", CultureInfo.InvariantCulture));
            return result.ToString();
        }

        internal static bool HostName(string name)
        {
            return name.StartsWith("ZapIMEHost-", StringComparison.Ordinal) &&
                   name.EndsWith(".exe", StringComparison.Ordinal) &&
                   name.Length == 79 && Digest.IsMatch(name.Substring(11, 64));
        }

        private static bool ManifestPath(string name)
        {
            if (String.IsNullOrEmpty(name) || name.Length > 200 ||
                !Regex.IsMatch(name, @"\A[A-Za-z0-9._+/-]+\z", RegexOptions.CultureInvariant))
                return false;

            foreach (string item in name.Split('/'))
            {
                if (item.Length == 0 || item == "." || item == ".." || item.EndsWith(".", StringComparison.Ordinal))
                    return false;
                string stem = item.Split('.')[0];
                if (Regex.IsMatch(stem, @"\A(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])\z",
                                  RegexOptions.IgnoreCase | RegexOptions.CultureInvariant))
                    return false;
            }
            return name == "ZapIMETsf.dll" || name == "current.txt" || name == "LICENSE" ||
                   name == "nlohmann-json-LICENSE.MIT" || HostName(name) ||
                   name == "ZapIMEAccountData.exe" || name == "account-config.json" ||
                   Regex.IsMatch(name, @"\A(?:Microsoft\.[A-Za-z0-9._-]+|CoreMessagingXP|marshal|dcompi|dwmcorei|DwmSceneI|DWriteCore|MRM|WebView2Loader|wuceffectsi|SessionHandleIPCProxyStub|WinUIEdit)\.dll\z", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant) ||
                   Regex.IsMatch(name, @"\A[A-Za-z0-9-]+/[A-Za-z0-9._-]+\.dll\.mui\z", RegexOptions.CultureInvariant) ||
                   name == "resources.pri" ||
                   Regex.IsMatch(name, @"\AMicrosoft\.UI\.Xaml/Themes/[A-Za-z0-9._-]+\.xbf\z", RegexOptions.CultureInvariant) ||
                   name.StartsWith("Fluent/", StringComparison.Ordinal) ||
                   name.StartsWith("EngineResources/", StringComparison.Ordinal) ||
                   name.StartsWith("third_party/", StringComparison.Ordinal) ||
                   name.StartsWith("rust-licenses/", StringComparison.Ordinal);
        }

        internal static bool AccountConfigured(string dir)
        {
            var files = ReadPayload(dir);
            if (!files.ContainsKey("ZapIMEAccountData.exe")) return false;
            if (files.ContainsKey("account-config.json") != File.Exists(Path.Combine(dir, "account-config.json"))) throw new CryptographicException();
            foreach (string name in new[] { "ZapIMEAccountData.exe", "account-config.json" })
                if (files.ContainsKey(name) && Sha(Path.Combine(dir, name)) != files[name]) throw new CryptographicException();
            return true;
        }

        // The digest of this exact manifest is compiled into the installer.
        private static Dictionary<string, string> ReadPayload(string dir, string expectedHash = null)
        {
            string path = Path.Combine(dir, Manifest);
            SafePath(path);
            byte[] raw;
            using (var source = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                if (source.Length <= 0 || source.Length > 1024 * 1024)
                    throw new CryptographicException("安装包清单大小无效。");
                raw = new byte[(int)source.Length];
                int done = 0;
                while (done < raw.Length)
                {
                    int count = source.Read(raw, done, raw.Length - done);
                    if (count == 0) throw new IOException("无法完整读取安装包清单。");
                    done += count;
                }
            }
            using (var hash = SHA256.Create())
                if (Hex(hash.ComputeHash(raw)) != (expectedHash ?? Build.PayloadHash))
                    throw new CryptographicException("安装包清单无法验证，请重新下载安装包。");

            string content = Utf8.GetString(raw);
            var files = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            using (var reader = new StringReader(content))
            {
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    if (line.Length <= 66 || line.Substring(64, 2) != "  " ||
                        !Digest.IsMatch(line.Substring(0, 64)) || !ManifestPath(line.Substring(66)))
                        throw new CryptographicException("安装包清单格式无效。");
                    string name = line.Substring(66);
                    if (files.ContainsKey(name))
                        throw new CryptographicException("安装包含重复文件。");
                    files.Add(name, line.Substring(0, 64));
                }
            }
            if (!files.ContainsKey("ZapIMETsf.dll") || !files.ContainsKey("current.txt") ||
                !files.ContainsKey("LICENSE") || !files.ContainsKey("nlohmann-json-LICENSE.MIT") ||
                !files.ContainsKey("EngineResources/msime-dictionary-manifest.json") ||
                !files.ContainsKey("EngineResources/msime-pinyin.db"))
                throw new CryptographicException("安装包文件不完整。");
            int hosts = 0;
            foreach (var file in files)
                if (HostName(file.Key))
                {
                    if (file.Key.Substring(11, 64) != file.Value)
                        throw new CryptographicException("输入服务文件名与摘要不一致。");
                    hosts++;
                }
            if (hosts != 2)
                throw new CryptographicException("安装包缺少输入服务或备用版本。");
            return files;
        }

        private static string FullFile(string dir, string name)
        {
            string file = Path.GetFullPath(Path.Combine(dir, name.Replace('/', Path.DirectorySeparatorChar)));
            if (!file.StartsWith(Path.GetFullPath(dir) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                throw new IOException("文件路径超出程序目录。");
            SafePath(file);
            return file;
        }

        // Destination is create-only; verify the copied bytes before publication.
        private static void CopyFile(string source, string target, string expected)
        {
            SafePath(source);
            SafePath(target);
            Directory.CreateDirectory(Path.GetDirectoryName(target));
            using (var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var output = new FileStream(target, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                input.CopyTo(output);
                output.Flush(true);
            }
            if (Sha(target) != expected)
                throw new CryptographicException("安装包文件无法验证，请重新下载安装包。");
        }

        private static string ReadRegistry(RegistryKey root, string key, string name)
        {
            using (var item = root.OpenSubKey(key, false))
            {
                if (item == null) return null;
                return item.GetValue(name, null, RegistryValueOptions.DoNotExpandEnvironmentNames) as string;
            }
        }

        private static bool ExistsRegistry(RegistryKey root, string key)
        {
            using (var item = root.OpenSubKey(key, false))
                return item != null;
        }

        private static void CheckMaintenanceOwnership(string dir, bool allowRepair)
        {
            using (var run = Registry.CurrentUser.OpenSubKey(Run, false))
            {
                if (run != null)
                {
                    object entry = run.GetValue(RunName, null, RegistryValueOptions.DoNotExpandEnvironmentNames);
                    if (entry != null && (!allowRepair || run.GetValueKind(RunName) != RegistryValueKind.String ||
                                          entry as string != WatchCommand(dir)))
                        throw new IOException("已经存在其他后台更新入口，请先完成原有卸载。");
                }
            }
            if (ExistsRegistry(Registry.CurrentUser, Removal))
            {
                // Only an explicitly resumed installation in a verified directory may repair an interrupted write.
                if (!allowRepair)
                    throw new IOException("已经存在版本管理入口，请先完成原有安装或卸载。");
                using (var key = Registry.CurrentUser.OpenSubKey(Removal, false))
                {
                    object location = key.GetValue("InstallLocation");
                    object command = key.GetValue("UninstallString");
                    if ((location != null && !SamePath(location as string, dir)) ||
                        (command != null && command as string != UninstallCommand(dir)) ||
                        key.SubKeyCount != 0)
                        throw new IOException("已经存在其他版本管理入口。");
                }
            }
        }

        internal static string RegisteredPath()
        {
            string path = ReadRegistry(Registry.CurrentUser, Inproc, "");
            if (path == null && ExistsRegistry(Registry.CurrentUser, Com))
                throw new IOException("发现不完整的闪电输入法注册，请先修复。");
            if (path != null && ReadRegistry(Registry.CurrentUser, Inproc, "ThreadingModel") != "Apartment")
                throw new IOException("无法确认原有闪电输入法注册。");
            return path;
        }

        private const string LanguageProfile = @"0x00000804\{042DCDBD-B1DC-4A0D-931C-567221A172E8}";

        private static bool HasProfile(RegistryKey root)
        {
            // UnregisterProfile can leave the TIP and language container keys behind.
            // Never delete a container, and reject any other registered profile under this CLSID.
            using (var languages = root.OpenSubKey(Tip + @"\LanguageProfile"))
            {
                if (languages == null) return false;
                bool found = false;
                foreach (string tag in languages.GetSubKeyNames())
                using (var language = languages.OpenSubKey(tag))
                {
                    if (language == null) throw new IOException("语言配置正在变化。");
                    foreach (string profile in language.GetSubKeyNames())
                    {
                        if (!String.Equals(tag + "\\" + profile, LanguageProfile, StringComparison.OrdinalIgnoreCase))
                            throw new IOException("发现其他语言配置，已停止操作。");
                        // InstallLayoutOrTip keeps the user's preference even when GetProfile,
                        // the language registration, keyboard category and COM server are gone.
                        // Leave that preference alone. It does not describe a registered TIP.
                        if (root == Registry.CurrentUser)
                        using (var settings = language.OpenSubKey(profile))
                        {
                            if (settings == null) throw new IOException("语言配置正在变化。");
                            if (settings.GetValue("Description") == null && settings.GetValue("IconFile") == null)
                                continue;
                        }
                        found = true;
                    }
                }
                return found;
            }
        }

        private static void VerifyRegistrationScope()
        {
            using (var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            {
                if (ExistsRegistry(machine, Com))
                    throw new IOException("发现系统级闪电输入法，请通过原安装程序更新或卸载。");
                // TSF may place profile metadata under HKLM even with a per-user COM server.
                // The icon path can still refer to an earlier build after a bridge migration.
                if (HasProfile(machine))
                {
                    string profile = Tip + @"\LanguageProfile\" + LanguageProfile;
                    string icon = ReadRegistry(machine, profile, "IconFile");
                    if (RegisteredPath() == null || String.IsNullOrEmpty(icon) ||
                        !SamePath(Path.GetDirectoryName(Path.GetDirectoryName(icon)), BaseDirectory()) ||
                        !Id.IsMatch(Path.GetFileName(Path.GetDirectoryName(icon))) ||
                        !String.Equals(Path.GetFileName(icon), "ZapIMETsf.dll", StringComparison.OrdinalIgnoreCase))
                        throw new IOException("发现其他安装的语言配置，已停止操作。");
                }
            }
        }

        private const string ProfileKey = Tip + @"\LanguageProfile\" + LanguageProfile;

        private static string ExistingIcon(RegistryKey root)
        {
            using (var item = root.OpenSubKey(ProfileKey))
            {
                if (item == null) return null;
                object iconValue = item.GetValue("IconFile", null, RegistryValueOptions.DoNotExpandEnvironmentNames);
                if (iconValue == null) return null;
                string icon = iconValue as string;
                if (String.IsNullOrEmpty(icon) || item.GetValueKind("IconFile") != RegistryValueKind.String ||
                    !SamePath(Path.GetDirectoryName(Path.GetDirectoryName(icon)), BaseDirectory()) ||
                    !Id.IsMatch(Path.GetFileName(Path.GetDirectoryName(icon))) ||
                    !String.Equals(Path.GetFileName(icon), "ZapIMETsf.dll", StringComparison.OrdinalIgnoreCase) ||
                    !Object.Equals(item.GetValue("IconIndex"), 0) ||
                    item.GetValueKind("IconIndex") != RegistryValueKind.DWord)
                    throw new IOException("无法确认输入法图标的原注册路径。");
                return icon;
            }
        }

        // Registration can leave shared TSF profile metadata in HKLM.
        // Respect its ACL. An ordinary user can upgrade the per-user COM
        // server and settings even if that particular icon cannot be changed.
        private static void RefreshProfileIcon(RegistryKey root, string next, Stack<Action> undo)
        {
            string prior = ExistingIcon(root);
            if (prior == null || SamePath(prior, next)) return;
            RegistryKey item;
            try
            {
                item = root.OpenSubKey(ProfileKey, RegistryKeyPermissionCheck.ReadWriteSubTree,
                    System.Security.AccessControl.RegistryRights.QueryValues |
                    System.Security.AccessControl.RegistryRights.SetValue);
            }
            catch (UnauthorizedAccessException) { return; }
            catch (System.Security.SecurityException) { return; }
            if (item == null) throw new IOException("输入法图标注册已变化，请重试。");
            bool machine = root.Name == Registry.LocalMachine.Name;
            using (item)
            {
                if (item.GetValueKind("IconFile") != RegistryValueKind.String ||
                    !Object.Equals(item.GetValue("IconFile"), prior))
                    throw new IOException("输入法图标注册已变化，请重试。");
                undo.Push(delegate
                {
                    if (machine)
                    {
                        using (var original = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
                            RestoreProfileIcon(original, prior, next);
                    }
                    else RestoreProfileIcon(Registry.CurrentUser, prior, next);
                });
                item.SetValue("IconFile", next, RegistryValueKind.String);
                item.Flush();
                if (ExistingIcon(root) != next)
                    throw new IOException("无法确认新输入法图标。");
            }
        }

        private static void RestoreProfileIcon(RegistryKey root, string prior, string published)
        {
            using (var item = root.OpenSubKey(ProfileKey, true))
            {
                if (item == null) throw new IOException("输入法图标注册已变化。");
                string actual = ExistingIcon(root);
                if (actual == prior) return;
                if (actual != published)
                    throw new IOException("输入法图标注册已变化，无法恢复原值。");
                item.SetValue("IconFile", prior, RegistryValueKind.String);
                item.Flush();
                if (ExistingIcon(root) != prior)
                    throw new IOException("无法恢复原输入法图标。");
            }
        }

        private static void RefreshProfileIcons(string dll, Stack<Action> undo)
        {
            RefreshProfileIcon(Registry.CurrentUser, dll, undo);
            using (var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
                RefreshProfileIcon(machine, dll, undo);
        }

        internal static bool SwitcherIconCurrent(string dir)
        {
            string dll = Path.Combine(dir, "ZapIMETsf.dll");
            string user = ExistingIcon(Registry.CurrentUser);
            using (var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            {
                string shared = ExistingIcon(machine);
                return (user != null || shared != null) &&
                    (user == null || SamePath(user, dll)) && (shared == null || SamePath(shared, dll));
            }
        }

        private static void UndoChanges(Stack<Action> undo)
        {
            var errors = new List<Exception>();
            while (undo.Count > 0)
            {
                try { undo.Pop()(); }
                catch (Exception error) { errors.Add(error); }
            }
            if (errors.Count > 0)
                throw new AggregateException("无法恢复全部图标和入口。", errors);
        }

        private static void SetRegistrationPath(string expected, string next)
        {
            using (var item = Registry.CurrentUser.OpenSubKey(Inproc, true))
            {
                if (item == null || item.GetValueKind("") != RegistryValueKind.String ||
                    !SamePath(item.GetValue("") as string, expected) ||
                    item.GetValue("ThreadingModel") as string != "Apartment")
                    throw new IOException("安装注册状态发生变化，请重试。");
                item.SetValue("", next, RegistryValueKind.String);
                item.Flush();
            }
            if (!SamePath(RegisteredPath(), next))
                throw new IOException("无法确认新版本的注册路径。");
        }

        private static string Quote(string value)
        {
            if (value.IndexOf('"') >= 0 || value.EndsWith(@"\", StringComparison.Ordinal))
                throw new IOException("程序路径无效。");
            return "\"" + value + "\"";
        }

        private static bool RegisterDll(string dll, bool register)
        {
            SafePath(dll);
            string executable = Path.Combine(Environment.SystemDirectory, "regsvr32.exe");
            var info = new ProcessStartInfo(executable, "/s " + (register ? "" : "/u ") + Quote(dll));
            info.UseShellExecute = false;
            info.CreateNoWindow = true;
            using (var process = Process.Start(info))
            {
                if (!process.WaitForExit(20000))
                {
                    process.Kill();
                    process.WaitForExit(2000);
                    return false;
                }
                return process.ExitCode == 0;
            }
        }

        [DllImport("kernel32.dll", EntryPoint = "LoadLibraryExW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr LoadLibraryEx(string path, IntPtr file, uint flags);
        [DllImport("kernel32.dll", CharSet = CharSet.Ansi, ExactSpelling = true)]
        private static extern IntPtr GetProcAddress(IntPtr module, string name);
        [DllImport("kernel32.dll", ExactSpelling = true)]
        private static extern bool FreeLibrary(IntPtr module);
        [UnmanagedFunctionPointer(CallingConvention.Winapi, CharSet = CharSet.Unicode)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private delegate bool InstallTip(string tip, uint flags);

        private static bool EnableTip(bool enable)
        {
            IntPtr module = LoadLibraryEx(Path.Combine(Environment.SystemDirectory, "input.dll"),
                                          IntPtr.Zero, 0x00000800);
            if (module == IntPtr.Zero) return false;
            try
            {
                IntPtr address = GetProcAddress(module, "InstallLayoutOrTip");
                if (address == IntPtr.Zero) return false;
                var action = (InstallTip)Marshal.GetDelegateForFunctionPointer(address, typeof(InstallTip));
                return action(Profile, enable ? 0u : 1u);
            }
            finally { FreeLibrary(module); }
        }

        private static string WatchCommand(string dir)
        {
            return Quote(Path.Combine(dir, Setup)) + " --watch";
        }

        private static string UninstallCommand(string dir)
        {
            return Quote(Path.Combine(dir, Setup)) + " --uninstall";
        }

        internal static string StartShortcutPath()
        {
            string programs = Environment.GetFolderPath(Environment.SpecialFolder.Programs);
            if (String.IsNullOrWhiteSpace(programs))
                throw new IOException("无法确认当前用户的开始菜单路径。");
            string path = Path.Combine(programs, "闪电输入法.lnk");
            SafePath(path);
            return path;
        }

        // Use the wide Shell API even when the machine's ANSI code page
        // cannot represent the Chinese .lnk name or the user's profile path.
        [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
        private class ShellLink { }

        [ComImport, Guid("000214F9-0000-0000-C000-000000000046"),
         InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellLinkW
        {
            void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int size, IntPtr data, uint flags);
            void GetIDList(out IntPtr pidl);
            void SetIDList(IntPtr pidl);
            void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int size);
            void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string value);
            void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int size);
            void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string value);
            void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int size);
            void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string value);
            void GetHotkey(out ushort value);
            void SetHotkey(ushort value);
            void GetShowCmd(out int value);
            void SetShowCmd(int value);
            void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder value, int size, out int index);
            void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string value, int index);
            void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string value, uint reserved);
            void Resolve(IntPtr window, uint flags);
            void SetPath([MarshalAs(UnmanagedType.LPWStr)] string value);
        }

        private static bool ShortcutMatches(string path, string dir)
        {
            SafePath(path);
            if (!File.Exists(path)) return false;
            var link = (IShellLinkW)new ShellLink();
            try
            {
                ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Load(path, 0);
                string setup = Path.Combine(dir, Setup);
                var value = new StringBuilder(32768);
                link.GetPath(value, value.Capacity, IntPtr.Zero, 4); // SLGP_RAWPATH
                if (!SamePath(value.ToString(), setup)) return false;
                link.GetArguments(value, value.Capacity);
                if (value.ToString() != "--settings") return false;
                link.GetWorkingDirectory(value, value.Capacity);
                if (!SamePath(value.ToString(), dir)) return false;
                int index;
                link.GetIconLocation(value, value.Capacity, out index);
                return index == 0 && SamePath(value.ToString(), setup);
            }
            finally { Marshal.ReleaseComObject(link); }
        }

        internal static bool StartShortcutCurrent(string dir)
        {
            return ShortcutMatches(StartShortcutPath(), dir);
        }

        private static void RemoveStartShortcut(string dir)
        {
            string path = StartShortcutPath();
            if (ShortcutMatches(path, dir)) File.Delete(path);
        }

        private static void EnsureStartShortcut(string dir, Stack<Action> undo)
        {
            string path = StartShortcutPath();
            if (File.Exists(path) || Directory.Exists(path))
            {
                if (!ShortcutMatches(path, dir))
                    throw new IOException("开始菜单中已有其他同名快捷方式，请先移开该快捷方式。");
                return;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string pending = Path.Combine(Path.GetDirectoryName(path), ".zapime-" + Guid.NewGuid().ToString("N") + ".lnk");
            SafePath(pending);
            try
            {
                var link = (IShellLinkW)new ShellLink();
                try
                {
                    string setup = Path.Combine(dir, Setup);
                    link.SetPath(setup);
                    link.SetArguments("--settings");
                    link.SetWorkingDirectory(dir);
                    link.SetIconLocation(setup, 0);
                    link.SetDescription("闪电输入法设置");
                    ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Save(pending, true);
                }
                finally { Marshal.ReleaseComObject(link); }
                if (!ShortcutMatches(pending, dir))
                    throw new IOException("无法验证开始菜单快捷方式。");
                File.Move(pending, path);
                undo.Push(delegate { RemoveStartShortcut(dir); });
                if (!StartShortcutCurrent(dir))
                    throw new IOException("无法确认开始菜单快捷方式。");
            }
            finally { if (File.Exists(pending)) DeleteFile(pending); }
        }

        private static void RegisterMaintenance(string dir)
        {
            using (var run = Registry.CurrentUser.CreateSubKey(Run))
            {
                run.SetValue(RunName, WatchCommand(dir), RegistryValueKind.String);
                run.Flush();
            }
            using (var uninstall = Registry.CurrentUser.CreateSubKey(Removal))
            {
                uninstall.SetValue("DisplayName", "闪电输入法 ZapIME", RegistryValueKind.String);
                uninstall.SetValue("DisplayVersion", Build.Version, RegistryValueKind.String);
                uninstall.SetValue("InstallLocation", dir, RegistryValueKind.String);
                uninstall.SetValue("UninstallString", UninstallCommand(dir), RegistryValueKind.String);
                uninstall.SetValue("DisplayIcon", Path.Combine(dir, Setup), RegistryValueKind.String);
                uninstall.SetValue("NoModify", 1, RegistryValueKind.DWord);
                uninstall.SetValue("NoRepair", 1, RegistryValueKind.DWord);
                uninstall.Flush();
            }
            if (ReadRegistry(Registry.CurrentUser, Run, RunName) != WatchCommand(dir) || !OwnsRemoval(dir))
                throw new IOException("无法确认更新和卸载入口已注册。");
        }

        // Transfer only the five version-specific values. Every write is
        // conditional on the previous type and value, including rollback.
        private static void MaintenanceValue(string path, string name, object expected, object next,
                                             Stack<Action> undo)
        {
            using (var key = Registry.CurrentUser.OpenSubKey(path, next != null))
            {
                var kind = expected is int ? RegistryValueKind.DWord : RegistryValueKind.String;
                if (key == null || !Object.Equals(key.GetValue(name, null, RegistryValueOptions.DoNotExpandEnvironmentNames), expected)
                    || key.GetValueKind(name) != kind)
                    throw new IOException("原版本维护入口已经变化，已停止升级。");
                if (next == null) return;
                if (undo != null)
                    undo.Push(delegate {
                        if (ReadRegistry(Registry.CurrentUser, path, name) == (string)expected)
                            MaintenanceValue(path, name, expected, null, null);
                        else MaintenanceValue(path, name, next, expected, null);
                    });
                key.SetValue(name, next, kind);
                key.Flush();
                if (!Object.Equals(key.GetValue(name), next) || key.GetValueKind(name) != kind)
                    throw new IOException("无法确认维护入口。");
            }
        }

        private static void TransferMaintenance(string old, string target, Stack<Action> undo)
        {
            CheckMaintenanceOwnership(old, true);
            MaintenanceValue(Removal, "DisplayName", "闪电输入法 ZapIME", null, null);
            MaintenanceValue(Removal, "NoModify", 1, null, null);
            MaintenanceValue(Removal, "NoRepair", 1, null, null);
            MaintenanceValue(Run, RunName, WatchCommand(old), target == null ? null : WatchCommand(target), undo);
            MaintenanceValue(Removal, "DisplayVersion", "开发版 " + Path.GetFileName(old), target == null ? null : Build.Version, undo);
            MaintenanceValue(Removal, "DisplayIcon", Path.Combine(old, Setup), target == null ? null : Path.Combine(target, Setup), undo);
            MaintenanceValue(Removal, "UninstallString", UninstallCommand(old), target == null ? null : UninstallCommand(target), undo);
            MaintenanceValue(Removal, "InstallLocation", old, target, undo);
        }

        internal static bool ApprovedS7HotPointer(string content)
        {
            return content == PriorS7Hot + "\n" + PriorS7Original;
        }

        internal static bool VerifiedPriorPointer(string dir, string originalHash, string retainedBy)
        {
            string file = Path.Combine(dir, "current.txt");
            string hash = Sha(file);
            string id = Path.GetFileName(dir);
            // 87fe635 retains exactly fifteen hosts with b2beb3a as backup.
            if (retainedBy == PriorChat)
                return Array.IndexOf(ChatRetained, id) >= 0 &&
                    hash == "1c92f3c022d5cd651e652d0db372b1170f630f2a015256bd9a72639a13d8d67c";
            if (id == PriorChat) return retainedBy == null && hash == originalHash;
            // Only the fourteen retained hosts may carry b2beb3a / db7de90.
            if (retainedBy == PriorModels)
                return Array.IndexOf(ModelsRetained, id) >= 0 &&
                    hash == "9762fad4c465e2e70f544f5c9acc85d5c1c9847bcc93086fd75fc217655b936e";
            if (id == PriorModels) return retainedBy == null && hash == originalHash;
            // db7de90 must carry its packaged pointer. Its thirteen bridges
            // carry the exact db7de90 / c31047d pair written at install time.
            if (retainedBy == PriorRecall)
                return Array.IndexOf(RecallRetained, id) >= 0 &&
                    hash == "677d07ad8dfc5482c2ac23a47edc198b5f81b419a1c49e17ed37779c5c0212d8";
            if (id == PriorRecall) return retainedBy == null && hash == originalHash;
            // Only the twelve known retained hosts carry c31047d / bf356f2.
            if (retainedBy == PriorMemory)
                return Array.IndexOf(MemoryRetained, id) >= 0 &&
                    hash == "39d30b6d77b7e19b0118532d3cc10f91f6bb0cdd04f204db34b21b4696bc4924";
            if (id == PriorMemory) return retainedBy == null && hash == originalHash;
            // bf356f2 owns its packaged pointer. Only its eleven retained bridges
            // may carry the exact bf356f2 / 8f5ec8e pair, never an older pair.
            if (retainedBy == PriorHandoff)
                return Array.IndexOf(HandoffRetained, id) >= 0 &&
                    hash == "c23f62976d795e9cc1613948d8c8005320d259dfe6c94bbcf4a0f5c2be66e922";
            if (id == PriorHandoff) return retainedBy == null && hash == originalHash;
            if (hash == originalHash) return true;
            // Never admit an older bridge pair for the 8f5ec8e installation itself.
            if (id == PriorQuick) return false;
            // Exact 8f5ec8e / e408dd2 primary and fallback written to ten retained directories.
            if (CompatibleLegacy(dir) &&
                hash == "2970909b58e090ac2dee87cc0e68a5787630e639f0e4671efab1e651e32de741") return true;
            // Exact e408dd2 / 28e488b pointer on the nine bridged installations.
            if (id != PriorHistory && CompatibleLegacy(dir) &&
                hash == "d7f9a84c5ac63c7b4ea72a154d44b29c137ebb70e5822f37879ff5691f29b023") return true;
            // Verified 28e488b primary and 8fca44f fallback on eight retained hosts.
            if (id != PriorHistory && id != PriorWinUI && CompatibleLegacy(dir) &&
                hash == "2839bc19416c0edcfe28b563126bb9b83a1a43e67803e4c1817e433c6c18a028") return true;
            // Exact shared pointer written to the seven retained hosts by 8fca44f.
            if ((id == PriorBlue || id == PriorConsent || id == PriorSingleton || id == PriorCenter ||
                id == PriorManager || id == PriorRegistration || id == PriorS7) &&
                hash == "846e80158eb7405e534541b33668a1c276829a51db82b7eb487334b210b26868") return true;
            // Verified 83f7078 primary and d8f40bd fallback on its six retained hosts.
            if ((id == PriorConsent || id == PriorSingleton || id == PriorCenter || id == PriorManager || id == PriorRegistration || id == PriorS7) &&
                hash == "772ffd0b02c521d36f8882c07c9f271def1278ca1291aec6558c92630e31e05b") return true;
            // Verified d8f40bd primary and 0d75ef6 fallback.
            if ((id == PriorSingleton || id == PriorCenter || id == PriorManager || id == PriorRegistration || id == PriorS7) &&
                hash == "3aff358d17b48499a8fb7e4fac628c8464996bf629cc8a98301e0f8c683495aa") return true;
            // Exact shared pointer written to the four retained hosts by 0d75ef6.
            if ((id == PriorCenter || id == PriorManager || id == PriorRegistration || id == PriorS7) &&
                hash == "f11e8b4a0058a6c0a5f25c2f7f6bcab11c4121071ad82ab3a18c86c88ae834ac") return true;
            if ((id == PriorManager || id == PriorRegistration || id == PriorS7) &&
                hash == "2b734c75ee0c687f38a2d45c45dd533babaf6c4ea5c9e08939d9418e275f827f") return true;
            // Exact pointer pairs produced by the verified 365f558 migration.
            // Never accept arbitrary mutable pointers from retained directories.
            if (Path.GetFileName(dir) == PriorRegistration &&
                hash == "6a2f9b16884023d799abd76e73b2e8e65e1497b0612a60a6105c59de3b91b8e6") return true;
            if (Path.GetFileName(dir) == PriorS7 &&
                hash == "79d6417ca3f6002e6122821753b8d3bde32f3fc162aaaa8eb4f388605afc5eec") return true;
            return Path.GetFileName(dir) == PriorS7 &&
                   new FileInfo(file).Length == 129 &&
                   ApprovedS7HotPointer(File.ReadAllText(file, Utf8));
        }

        private static void VerifyPreviousW7(string dir, string retainedBy = null)
        {
            // CI uses the current verified distribution as an isolated stand-in.
            // The shipping installer accepts only the archived W7 release.
#if W7_TEST
            string manifestHash = Build.PayloadHash, setupHash = Sha(SetupPath());
#else
            bool ranking = Path.GetFileName(dir) == PriorRanking;
            string manifestHash = ranking
                ? "c9c74e4f5a5d84be4c429652224c8c87b21364b124f13b4386b9979007bb9180"
                : "9461654b25b77de226c201caca2a79ca5f2a52219053564a938f5ec185c36723";
            string setupHash = ranking
                ? "7c1dabd9d2fda8a79f3d07fb4f5166238bf47d175eb5ff08b3f54b3a1e644879"
                : "1b17b6ee008939e4cd67f18a3a534109faacadbf9c7a2a6c5d07b0a025312e82";
            if (Path.GetFileName(dir) == PriorFast)
            {
                manifestHash = "111fec82c2dea7d20d9b07d35782ea248605e28f407027549a681a7c83562310";
                setupHash = "4399f4c2e009f766a7d2ee7b5d5672b24b16c8def5d15d9cc0eaf670ce9a2dce";
            }
            if (Path.GetFileName(dir) == PriorSingle)
            {
                manifestHash = "05e046e548fb8bee79370534080752ed9dbaefac1583a4a3ca97d09d1ba7193f";
                setupHash = "ee88d9b11aca24ace5c8449d7764ffe5bd4ff36c4a4035ea6d06d24a7d433158";
            }
            if (Path.GetFileName(dir) == PriorForecast)
            {
                manifestHash = "42aa64eefba73acc5dbc3321ab4f09e2434e3ddb31452a04081e2665e7769372";
                setupHash = "786e4ff42a809cb8ce6ed217aa4c884d38f3dbf27824a9d7d86b514a013de132";
            }
            if (Path.GetFileName(dir) == PriorPaste)
            {
                manifestHash = "b4144530c173dc48890ca822679defc7e0b60c28fced9910a21d5573f97e8f1b";
                setupHash = "e9f9928dfcb98af94db271663d01699eec7a9236f42f410d5e4874b9b838e1a3";
            }
            if (Path.GetFileName(dir) == PriorBrowser)
            {
                manifestHash = "61bfd8a1307e4b980dcd02c01456382f70303b25ff9d5d9cea1c33ba52940dfb";
                setupHash = "c2495f70f94132fe0f73b2b909fdc822198e8b03bceefa0d2cbe4a59d4711271";
            }
            if (Path.GetFileName(dir) == PriorS7)
            {
                manifestHash = "255deb39ea2285944ec4cbdd2aa1b1035c4f58b3e79f87e09ff9f22606ed5a59";
                setupHash = "bb71e2bfabb3fedc821147d1da18d660e37e9a64de1516e3e46ef18b9c934d55";
            }
            if (Path.GetFileName(dir) == PriorRegistration)
            {
                manifestHash = "7950ccef7091743cf6ba3e195f066f2725be534f0016794a6c543aad93086605";
                setupHash = "b5aebdbca8b3e524e2bf55c54bf16de89a9f522ebcc8344ccf451296a1021165";
            }
            if (Path.GetFileName(dir) == PriorManager)
            {
                manifestHash = "dd9b020947c90e239b9696c21333a5e17c6b2cd979a1fc7bce5c67ab13d6ed04";
                setupHash = "9de02eca02b130a1cf77cbf4bc230f25302257a447403a694384fde00f8ef762";
            }
            if (Path.GetFileName(dir) == PriorChat)
            {
                manifestHash = "68e9cf5fed6fc2915de5e5aa19dc580e4142a02335a8859699b83a472a81129e";
                setupHash = "1775df4416ef9b05d1b4a53e4064f7076fede6cf8a4a6906302077a08deb888d";
            }
            if (Path.GetFileName(dir) == PriorModels)
            {
                manifestHash = "5c6989b674ca00ffd83f9551282374ef31fde7c67f2197d51aad2da72df29528";
                setupHash = "6e1d27e8e895574b6fc240419fae46f2b22a6757113cbb0cea7dcaaf86aad02e";
            }
            if (Path.GetFileName(dir) == PriorRecall)
            {
                manifestHash = "640e4ef424aea947565079275598111d8ca9e0c2a93f98d95c125065f664464d";
                setupHash = "ed36c59d2cb93eb1262c3f285e3cda82df63b59772d19a1143916f46183dec2b";
            }
            if (Path.GetFileName(dir) == PriorMemory)
            {
                manifestHash = "2d316b4b6a7de1c7e3da9d9f3eaec28b0411420990cb1239921511e537d10af1";
                setupHash = "315bd99f8bd78f082e0e24b7c67fc30a71b9f14d083258672904c8665294c8d2";
            }
            if (Path.GetFileName(dir) == PriorHandoff)
            {
                manifestHash = "6fcb31359669bb89f38ba2b7f42f2fbe11d5574598399cb8feac5d4e161aec0b";
                setupHash = "1bb532b5cc7cd5219c4861ebd5d780c694a211d0222f3830dcbb319698e85aa9";
            }
            if (Path.GetFileName(dir) == PriorQuick)
            {
                manifestHash = "7197fb03f5e436bad92f9db1d58d7cf372a24a8d1d646c79d44be0852b16a9d4";
                setupHash = "6e925708174c6c64907b4b8aec0e6fa76aa9c0f9ecebfba58b99b8125e60790c";
            }
            if (Path.GetFileName(dir) == PriorHistory)
            {
                manifestHash = "6beb900d7f6ff45adfd7d3059dc083713d6af9264c2cba71723f341921da0f18";
                setupHash = "96336516384d4e6afbbaf855d094c76ebca4dffd9ac36e01e3461e3833da2571";
            }
            if (Path.GetFileName(dir) == PriorWinUI)
            {
                manifestHash = "28df37e0fed2f6ff777e553ba2d2ca2d7350d5f777df57c42c8c6b8c74287721";
                setupHash = "325dc3f83aa802b599082e714ed0e59a3c23bf530a50af58955cda9be4b36637";
            }
            if (Path.GetFileName(dir) == PriorKeypad)
            {
                manifestHash = "f57e76d2bc9e1766531fb639abe6bb15aa326b2f939fce77d6c39be48bc45ac0";
                setupHash = "b740f8f59e38c59546b60c49c4daee10fa8b878dea6243ec8ac0fec3606e4d44";
            }
            if (Path.GetFileName(dir) == PriorBlue)
            {
                manifestHash = "c849f50d176f7baae5bd02f33693b990a93f123e7766f8aa25ab88ab5f74b7e2";
                setupHash = "fffb56c41cf733d4d99b38e876fe288c04cf1f7fbe9ab39253650a1135df2f59";
            }
            if (Path.GetFileName(dir) == PriorConsent)
            {
                manifestHash = "6078c9911ef7ad4674025680f5d12fa070699ff8025991b30ea4fc3265961e11";
                setupHash = "03e4f7f68d65d304f1d5883e894a0b1ea234c412830becf21a2f726993033777";
            }
            if (Path.GetFileName(dir) == PriorSingleton)
            {
                manifestHash = "02b43f8a2e4e52b9098da53a86951f57a7235cefde62ad80cd567efbf6a397d0";
                setupHash = "d551ab8a49e1c894a0ac33df43d638aabd624618652e8487ed64ef8dd0bbc6b1";
            }
            if (Path.GetFileName(dir) == PriorCenter)
            {
                manifestHash = "9347deb6c6af92efd38aa3010e3c6b450a4d5b70f808d1472f69a59ac64ed5d2";
                setupHash = "6b6b3d1e63b9f769f1060f60c446268e876abfee9dcebddc2cb97855034e8379";
            }
#endif
            var files = ReadPayload(dir, manifestHash);
            if (Sha(Path.Combine(dir, Setup)) != setupHash ||
                Sha(Path.Combine(dir, "ZapIMETsf.dll")) != files["ZapIMETsf.dll"] ||
                !VerifiedPriorPointer(dir, files["current.txt"], retainedBy))
                throw new CryptographicException("原 W7 安装文件已经变化，无法升级。");
            ValidateCurrent(dir);
            // The installed S7 development bundle and the one verified hot swap
            // are both known. Verify every archived file except its mutable pointer.
            if (CompatibleLegacy(dir))
            {
                foreach (var entry in files)
                    if (entry.Key != "current.txt" && Sha(FullFile(dir, entry.Key)) != entry.Value)
                        throw new CryptographicException("原 S7 安装文件已经变化，无法升级。");
            }
            if (retainedBy == null) TransferMaintenance(dir, null, null);
            else if (retainedBy == PriorChat
                     ? Array.IndexOf(ChatRetained, Path.GetFileName(dir)) < 0
                     : retainedBy == PriorModels
                     ? Array.IndexOf(ModelsRetained, Path.GetFileName(dir)) < 0
                     : retainedBy == PriorRecall
                     ? Array.IndexOf(RecallRetained, Path.GetFileName(dir)) < 0
                     : retainedBy == PriorMemory
                     ? Array.IndexOf(MemoryRetained, Path.GetFileName(dir)) < 0
                     : Array.IndexOf(HandoffRetained, Path.GetFileName(dir)) < 0 ||
                       (Path.GetFileName(dir) == PriorQuick && retainedBy != PriorHandoff))
                throw new IOException("旧目录不属于兼容版本。");
        }

        private static bool CompatibleLegacy(string dir)
        {
            string id = Path.GetFileName(dir);
            return id == PriorChat || Array.IndexOf(ChatRetained, id) >= 0;
        }

        private static void SwapPointer(string path, string expected, string value)
        {
            SafePath(path);
            string tmp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                using (var file = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    byte[] bytes = Utf8.GetBytes(value);
                    file.Write(bytes, 0, bytes.Length);
                    file.Flush(true);
                }
                if (File.ReadAllText(path, Utf8) != expected) throw new IOException("旧版本已发生变化。");
                File.Replace(tmp, path, null);
            }
            finally { if (File.Exists(tmp)) DeleteFile(tmp); }
        }

        // The old protocol-4 DLL reads this directory again on reactivation.
        // Keep its previous verified primary as fallback. Never patch an image
        // in place or replace arbitrary historical directories.
        private static void BridgeLegacy(string old, string target, Stack<Action> undo)
        {
            if (!CompatibleLegacy(old)) throw new IOException("不能转接此版本。");
            string id = CurrentHashes(target)[0], prior = CurrentHashes(old)[0];
            if (id == prior) return;
            string name = "ZapIMEHost-" + id + ".exe";
            string host = Path.Combine(old, name);
            SafePath(host);
            if (!File.Exists(host))
            {
                CopyFile(Path.Combine(target, name), host, id);
                undo.Push(delegate { if (Sha(host) == id) DeleteFile(host); });
            }
            if (Sha(host) != id) throw new CryptographicException("入口服务文件无法验证。");
            string pointer = Path.Combine(old, "current.txt");
            string before = File.ReadAllText(pointer, Utf8), next = id + "\n" + prior;
            SwapPointer(pointer, before, next);
            undo.Push(delegate { SwapPointer(pointer, next, before); });
            ValidateCurrent(old);
        }

#if W7_TEST
        internal static void TestBridgeRollback(string old)
        {
            string pointer = Path.Combine(old, "current.txt"), before = File.ReadAllText(pointer, Utf8);
            string[] ids = CurrentHashes(old);
            string fixture = Path.Combine(BaseDirectory(), ".bridge-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(fixture);
            string version = Path.Combine(fixture, "current.txt");
            File.WriteAllText(version, ids[1], Utf8);
            var undo = new Stack<Action>();
            try
            {
                BridgeLegacy(old, fixture, undo);
                if (File.ReadAllText(pointer, Utf8) != ids[1] + "\n" + ids[0])
                    throw new IOException("legacy handoff failed");
            }
            finally
            {
                UndoChanges(undo);
                File.Delete(version);
                Directory.Delete(fixture);
            }
            if (File.ReadAllText(pointer, Utf8) != before) throw new IOException("legacy handoff rollback failed");
        }

        internal static string PrepareManagedFixture()
        {
            // The synthetic downgrade renames this folder. Stop the verified
            // resident processes first, as a real uninstall would.
            StopHistory();
            string dir = ProgramDirectory(), old = Path.Combine(BaseDirectory(), PriorRegistration);
            RemoveStartShortcut(dir);
            Directory.Move(dir, old);
            SetRegistrationPath(Path.Combine(dir, "ZapIMETsf.dll"), Path.Combine(old, "ZapIMETsf.dll"));
            RefreshProfileIcons(Path.Combine(old, "ZapIMETsf.dll"), new Stack<Action>());
            RegisterMaintenance(old);
            EnsureStartShortcut(old, new Stack<Action>());
            using (var key = Registry.CurrentUser.OpenSubKey(Removal, true))
                key.SetValue("DisplayVersion", "开发版 " + PriorRegistration, RegistryValueKind.String);
            VerifyPreviousW7(old);
            return old;
        }
#endif

        private static bool OwnsRemoval(string dir)
        {
            return SamePath(ReadRegistry(Registry.CurrentUser, Removal, "InstallLocation"), dir) &&
                   ReadRegistry(Registry.CurrentUser, Removal, "UninstallString") == UninstallCommand(dir);
        }

        private static void DeleteMaintenance(string dir, bool removeEntry)
        {
            using (var run = Registry.CurrentUser.OpenSubKey(Run, true))
            {
                if (run != null && String.Equals(run.GetValue(RunName) as string, WatchCommand(dir), StringComparison.Ordinal))
                    run.DeleteValue(RunName, false);
            }
            if (removeEntry && OwnsRemoval(dir))
                Registry.CurrentUser.DeleteSubKey(Removal, false);
        }

        private static void CheckCancel(Func<bool> cancelled)
        {
            if (cancelled != null && cancelled())
                throw new OperationCanceledException("已取消安装。");
        }

        private static string[] CurrentHashes(string dir)
        {
            string file = Path.Combine(dir, "current.txt");
            SafePath(file);
            if (new FileInfo(file).Length > 132)
                throw new IOException("输入服务版本文件无效。");
            string content = File.ReadAllText(file, Utf8);
            string[] versions = content.TrimEnd('\n').Split('\n');
            // A verified rollback publishes just the known-good hash.
            if (versions.Length > 2 || !Digest.IsMatch(versions[0]) ||
                (versions.Length == 2 && (!Digest.IsMatch(versions[1]) || versions[0] == versions[1])))
                throw new IOException("输入服务版本文件无效。");
            return versions;
        }

        private static void ValidateCurrent(string dir)
        {
            foreach (string hash in CurrentHashes(dir))
                if (Sha(Path.Combine(dir, "ZapIMEHost-" + hash + ".exe")) != hash)
                    throw new CryptographicException("输入服务文件无法验证。");
        }

        private static bool OwnsPayload(string dir, Dictionary<string, string> files)
        {
            return Directory.Exists(dir) && Sha(Path.Combine(dir, Manifest)) == Build.PayloadHash &&
                   Sha(Path.Combine(dir, Setup)) == Sha(SetupPath()) &&
                   Sha(Path.Combine(dir, "ZapIMETsf.dll")) == files["ZapIMETsf.dll"];
        }

        internal static string Install(bool automatic, Action<int, string> progress, Func<bool> cancelled)
        {
            if (!Environment.Is64BitProcess)
                throw new IOException("请使用 Windows x64 安装程序。");
            string source = Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location);
            string target = ProgramDirectory();
            string dll = Path.Combine(target, "ZapIMETsf.dll");
            string prior = RegisteredPath();
            VerifyRegistrationScope();
            progress(0, "正在验证安装包");
            var files = ReadPayload(source);
            CheckCancel(cancelled);

            if (SamePath(prior, dll))
            {
                if (!OwnsPayload(target, files))
                    throw new IOException("已安装版本不完整，请使用原安装程序修复。");
                ValidateCurrent(target);
                CheckMaintenanceOwnership(target, true);
                if (!OwnsRemoval(target) || ReadRegistry(Registry.CurrentUser, Run, RunName) != WatchCommand(target))
                    RegisterMaintenance(target);
                var repairUndo = new Stack<Action>();
                try
                {
                    EnsureStartShortcut(target, repairUndo);
                    RefreshProfileIcons(dll, repairUndo);
                }
                catch
                {
                    UndoChanges(repairUndo);
                    throw;
                }
                progress(100, SwitcherIconCurrent(target) ? "该版本已安装。" :
                    "该版本已安装。系统输入法切换器暂时保留原图标。");
                return target;
            }
            string old = Path.Combine(BaseDirectory(), PriorId, "ZapIMETsf.dll");
            bool migrating = prior != null;
            string previous = Path.Combine(BaseDirectory(), PriorW7);
            foreach (string id in new[] { PriorRanking, PriorFast, PriorSingle, PriorForecast, PriorPaste, PriorBrowser, PriorS7, PriorRegistration, PriorManager, PriorCenter, PriorSingleton, PriorConsent, PriorBlue, PriorKeypad, PriorWinUI, PriorHistory, PriorQuick, PriorHandoff, PriorMemory, PriorRecall, PriorModels, PriorChat })
            {
                string ranked = Path.Combine(BaseDirectory(), id);
                if (SamePath(prior, Path.Combine(ranked, "ZapIMETsf.dll"))) previous = ranked;
            }
            bool managed = SamePath(prior, Path.Combine(previous, "ZapIMETsf.dll"));
            if (managed) VerifyPreviousW7(previous);
            else if (migrating && (!SamePath(prior, old) || Sha(old) != PriorHash))
                throw new IOException("已安装其他版本，请从已安装版本的更新入口操作。");
            if (!migrating && HasProfile(Registry.CurrentUser))
                throw new IOException("发现旧输入法配置，请先修复或使用原卸载程序。");
            Directory.CreateDirectory(BaseDirectory());
            bool resume = Directory.Exists(target);
            if (resume && !OwnsPayload(target, files))
                throw new IOException("安装目录已存在且无法验证，请使用原安装程序恢复。");
            if (File.Exists(target)) throw new IOException("安装目录已被其他文件占用。");
            if (resume) ValidateCurrent(target);
            if (!managed) CheckMaintenanceOwnership(target, false);
            var undo = new Stack<Action>();
            string stage = Path.Combine(BaseDirectory(), ".stage-" + Build.Id + "-" + Guid.NewGuid().ToString("N"));
            bool published = resume;
            bool registrationAttempted = false;
            bool enabledAttempted = false;
            bool maintenanceAttempted = false;
            try
            {
                if (!resume)
                {
                    SafePath(stage);
                    Directory.CreateDirectory(stage);
                    int done = 0;
                    foreach (var entry in files)
                    {
                        CheckCancel(cancelled);
                        CopyFile(FullFile(source, entry.Key), FullFile(stage, entry.Key), entry.Value);
                        progress(5 + (++done * 65 / files.Count), "正在验证并复制输入法文件");
                    }
                    CopyFile(Path.Combine(source, Manifest), Path.Combine(stage, Manifest), Build.PayloadHash);
                    string own = SetupPath();
                    CopyFile(own, Path.Combine(stage, Setup), Sha(own));
                    if (CurrentHashes(stage).Length != 2) throw new IOException("安装包缺少备用服务。");
                    ValidateCurrent(stage);
                    CheckCancel(cancelled);
                    if (managed && CompatibleLegacy(previous))
                    {
                        var preference = new Updates(previous).PriorDevelopmentPreferences();
                        Program.Init(stage, preference.Item1);
                        if (!preference.Item2) new Updates(stage).Preference("--download-off");
                    }
                    else Program.Init(stage, automatic);
                    CheckCancel(cancelled);
                    Directory.Move(stage, target);
                    published = true;
                }
                CheckCancel(cancelled);
                if (resume)
                {
                    foreach (var entry in files)
                        if (entry.Key != "current.txt" && Sha(FullFile(target, entry.Key)) != entry.Value)
                            throw new CryptographicException("未完成安装的文件不能验证，请重新下载安装包。");
                }
                progress(76, "正在登记当前用户的输入法");
                if (migrating)
                {
                    if (managed) VerifyPreviousW7(previous);
                    registrationAttempted = true;
                    SetRegistrationPath(prior, dll);
                    RefreshProfileIcons(dll, undo);
                }
                else
                {
                    // A new product registration may fail midway. Own the rollback before registering.
                    if (RegisteredPath() != null || HasProfile(Registry.CurrentUser))
                        throw new IOException("输入法注册状态发生变化，请重试。");
                    registrationAttempted = true;
                    if (!RegisterDll(dll, true) || !SamePath(RegisteredPath(), dll))
                        throw new IOException("无法注册闪电输入法。");
                    enabledAttempted = true;
                    if (!EnableTip(true))
                        throw new IOException("无法为当前用户启用闪电输入法。");
                    VerifyRegistrationScope();
                }
                CheckCancel(cancelled);
                if (managed)
                {
                    TransferMaintenance(previous, target, undo);
                    if (!OwnsRemoval(target) || ReadRegistry(Registry.CurrentUser, Run, RunName) != WatchCommand(target)
                        || !SamePath(RegisteredPath(), dll))
                        throw new IOException("无法确认升级后的安装入口。");
                }
                else
                {
                    maintenanceAttempted = true;
                    RegisterMaintenance(target);
                }
                if (managed && CompatibleLegacy(previous))
                {
                    // Only touch an exact product-owned shortcut. Keep custom links intact.
                    if (StartShortcutCurrent(previous))
                    {
                        string link = StartShortcutPath();
                        byte[] saved = File.ReadAllBytes(link);
                        RemoveStartShortcut(previous);
                        undo.Push(delegate
                        {
                            using (var output = new FileStream(link, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                                output.Write(saved, 0, saved.Length);
                            if (!StartShortcutCurrent(previous)) throw new IOException("快捷方式恢复失败。");
                        });
                    }
                    BridgeLegacy(previous, target, undo);
                    string[] retained = Path.GetFileName(previous) == PriorChat
                        ? ChatRetained
                        : Path.GetFileName(previous) == PriorModels
                        ? ModelsRetained
                        : Path.GetFileName(previous) == PriorRecall
                        ? RecallRetained
                        : Path.GetFileName(previous) == PriorMemory
                        ? MemoryRetained
                        : Path.GetFileName(previous) == PriorHandoff
                        ? HandoffRetained
                        : Path.GetFileName(previous) == PriorQuick
                        ? new[] { PriorHistory, PriorWinUI, PriorKeypad, PriorBlue, PriorConsent, PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorHistory
                        ? new[] { PriorWinUI, PriorKeypad, PriorBlue, PriorConsent, PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorWinUI
                        ? new[] { PriorKeypad, PriorBlue, PriorConsent, PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorKeypad
                        ? new[] { PriorBlue, PriorConsent, PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorBlue
                        ? new[] { PriorConsent, PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorConsent
                        ? new[] { PriorSingleton, PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorSingleton
                        ? new[] { PriorCenter, PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorCenter
                        ? new[] { PriorManager, PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorManager
                        ? new[] { PriorRegistration, PriorS7 }
                        : Path.GetFileName(previous) == PriorRegistration ? new[] { PriorS7 } : new string[0];
                    foreach (string priorId in retained)
                    {
                        string legacy = Path.Combine(BaseDirectory(), priorId);
                        if (!Directory.Exists(legacy)) continue;
                        VerifyPreviousW7(legacy, Path.GetFileName(previous));
                        BridgeLegacy(legacy, target, undo);
                    }
                }
                EnsureStartShortcut(target, undo);
                progress(98, "正在完成安装");
                CheckCancel(cancelled);
                progress(100, SwitcherIconCurrent(target) ? "安装完成" :
                    "安装完成。系统输入法切换器暂时保留原图标。");
                return target;
            }
            catch (Exception problem)
            {
                if (managed)
                {
                    var errors = new List<Exception> { problem };
                    if (registrationAttempted)
                    {
                        try
                        {
                            if (SamePath(RegisteredPath(), dll)) SetRegistrationPath(dll, prior);
                            if (!SamePath(RegisteredPath(), prior)) throw new IOException("无法恢复原 W7 注册。");
                        }
                        catch (Exception error) { errors.Add(error); }
                    }
                    while (undo.Count > 0)
                    {
                        try { undo.Pop()(); }
                        catch (Exception error) { errors.Add(error); }
                    }
                    if (errors.Count > 1)
                        throw new IOException("原 W7 入口未完全恢复，已保留安装目录。", new AggregateException(errors));
                    registrationAttempted = false;
                }
                // Preserve the old registration and the user's data even if cleanup fails.
                try
                {
                    UndoChanges(undo);
                    if (maintenanceAttempted)
                    {
                        // Install did not own an existing maintenance entry.
                        DeleteMaintenance(target, true);
                        if (ExistsRegistry(Registry.CurrentUser, Removal))
                        {
                            using (var key = Registry.CurrentUser.OpenSubKey(Removal))
                            {
                                if (key.GetSubKeyNames().Length != 0 ||
                                    (key.GetValue("InstallLocation") != null && !SamePath(key.GetValue("InstallLocation") as string, target)))
                                    throw new IOException("无法确认遗留卸载入口。");
                            }
                            Registry.CurrentUser.DeleteSubKey(Removal, false);
                        }
                    }
                    if (registrationAttempted)
                    {
                        if (migrating)
                        {
                            string actual = RegisteredPath();
                            if (SamePath(actual, dll)) SetRegistrationPath(dll, prior);
                            else if (!SamePath(actual, prior)) throw new IOException("无法恢复安装前的注册。");
                        }
                        else
                        {
                            if (enabledAttempted && !EnableTip(false))
                                throw new IOException("无法撤回输入法启用状态。");
                            RegisterDll(dll, false);
                            if (ExistsRegistry(Registry.CurrentUser, Com) ||
                                HasProfile(Registry.CurrentUser))
                                throw new IOException("无法撤回全部输入法注册。");
                        }
                    }
                    string owned = published ? target : stage;
                    if (Directory.Exists(owned))
                        RemoveOwnedTree(owned, files, null);
                }
                catch (Exception cleanup)
                {
                    throw new IOException("安装未完成，部分安装文件或注册未能撤回。请再次运行安装程序修复。", new AggregateException(problem, cleanup));
                }
                throw;
            }
        }

        private static bool OwnedFile(string name, Dictionary<string, string> payload)
        {
            if (payload.ContainsKey(name) || name == Setup || name == Manifest || HostName(name)) return true;
            foreach (string item in MutableFiles)
                if (name == item) return true;
            return false;
        }

        private static void CollectOwned(string root, string dir, Dictionary<string, string> payload,
                                         List<string> files, List<string> folders)
        {
            SafePath(dir);
            foreach (string name in Directory.GetFiles(dir))
            {
                SafePath(name);
                string relative = name.Substring(root.Length + 1).Replace(Path.DirectorySeparatorChar, '/');
                if (!OwnedFile(relative, payload))
                    throw new IOException("程序目录中存在无法确认所有权的文件，请手动移出后重试。");
                files.Add(name);
            }
            foreach (string child in Directory.GetDirectories(dir))
            {
                SafePath(child);
                string relative = child.Substring(root.Length + 1).Replace(Path.DirectorySeparatorChar, '/') + "/";
                bool known = false;
                foreach (string name in payload.Keys)
                    if (name.StartsWith(relative, StringComparison.OrdinalIgnoreCase))
                    {
                        known = true;
                        break;
                    }
                if (!known)
                    throw new IOException("程序目录中存在无法确认所有权的文件夹，请手动移出后重试。");
                CollectOwned(root, child, payload, files, folders);
                folders.Add(child);
            }
        }

        private static void AssertFree(string file)
        {
            SafePath(file);
            if (!File.Exists(file)) return;
            // Opening for writing detects mapped executable/DLL images as well as ordinary open handles.
            try
            {
                using (var stream = new FileStream(file, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { }
            }
            catch (IOException error)
            {
                throw new IOException("输入法文件仍被应用使用。请保存工作、切换其他输入法并完整关闭占用的应用后重试。", error);
            }
        }

        private static void CollectProgram(string target, Dictionary<string, string> payload,
                                           List<string> files, List<string> folders)
        {
            CollectOwned(target, target, payload, files, folders);
            foreach (string file in files) AssertFree(file);
        }

        private static void DeleteFile(string path)
        {
            SafePath(path);
            File.Delete(path);
        }

        private static void RemoveOwnedTree(string path, Dictionary<string, string> payload, Action beforeFinal)
        {
            var files = new List<string>();
            var folders = new List<string>();
            CollectProgram(path, payload, files, folders);
            string setup = Path.Combine(path, Setup), manifest = Path.Combine(path, Manifest);
            foreach (string file in files)
                if (!SamePath(file, setup) && !SamePath(file, manifest))
                    DeleteFile(file);
            foreach (string folder in folders)
            {
                SafePath(folder);
                Directory.Delete(folder, false);
            }
            if (beforeFinal != null) beforeFinal();
            DeleteFile(manifest);
            DeleteFile(setup);
            SafePath(path);
            Directory.Delete(path, false);
        }

        private static string[] PersonalFiles()
        {
            string data = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZapIME", "windows");
            SafePath(data);
            string database = Path.Combine(data, "library.sqlite3");
            var personal = new List<string> { database + "-wal", database + "-shm", database + "-journal", database,
                                  Path.Combine(data, "account.dat"), Path.Combine(data, "account.dat.tmp"),
                                  Path.Combine(data, "material.dat"), Path.Combine(data, "material.dat.tmp"),
                                  Path.Combine(data, "settings", "input.json"),
                                  Path.Combine(data, "settings", "pending.json"),
                                  Path.Combine(data, "settings", "clipboard-history.json"),
                                  Path.Combine(data, "settings", "clipboard-history.pending.json"),
                                  Path.Combine(data, "settings", "write.lock") };
            string journal = Path.Combine(data, "local-input", "journal.db");
            personal.Add(Path.Combine(data, "models.dat"));
            personal.Add(Path.Combine(data, "models.dat.tmp"));
            personal.AddRange(new [] {journal+"-wal", journal+"-shm", journal+"-journal", journal,
                                      Path.Combine(data, "local-input", "paused")});
            string accounts=Path.Combine(data,"accounts");
            SafePath(accounts);
            if(Directory.Exists(accounts))
            {
                foreach(string profile in Directory.GetDirectories(accounts))
                {
                    if(!Digest.IsMatch(Path.GetFileName(profile))) continue;
                    SafePath(profile);
                    string db=Path.Combine(profile,"data","library.sqlite3");
                    personal.AddRange(new [] {db+"-wal",db+"-shm",db+"-journal",db});
                    string auth=Path.Combine(profile,"auth");
                    foreach(string name in new [] {"account.dat","account.dat.tmp","material.dat","material.dat.tmp"})
                        personal.Add(Path.Combine(auth,name));
                }
            }
            personal.Add(Path.Combine(data,"account-route.txt.tmp"));
            personal.Add(Path.Combine(data,"account-route.txt"));
            return personal.ToArray();
        }

        internal static string Uninstall(string dir, bool erase, Action<int, string> progress)
        {
            if (!Environment.Is64BitProcess || !SamePath(dir, ProgramDirectory()))
                throw new IOException("无法确认要卸载的闪电输入法版本。");
            dir = Path.GetFullPath(dir);
            SafePath(dir);
            VerifyRegistrationScope();
            if (!OwnsRemoval(dir))
                throw new IOException("无法确认此版本的卸载入口。");
            var files = ReadPayload(dir);
            string current = ReadRegistry(Registry.CurrentUser, Inproc, "");
            string dll = Path.Combine(dir, "ZapIMETsf.dll");
            if (current != null && (!SamePath(current, dll) || Sha(dll) != files["ZapIMETsf.dll"]))
                throw new IOException("输入法注册路径已经变化，请使用实际安装版本的卸载入口。");
            if (Sha(Path.Combine(dir, Setup)) != Sha(SetupPath()))
                throw new CryptographicException("卸载程序版本不匹配。");

            StopHistory();
            progress(10, "正在检查应用占用");
            CollectProgram(dir, files, new List<string>(), new List<string>());
            var personal = erase ? PersonalFiles() : new string[0];
            if (erase)
            {
                foreach (string file in personal) AssertFree(file);
                // Previously retained development builds can still be mapped in other apps.
                // Refuse erasure until these input modules and worker images are released.
                foreach (string version in Directory.GetDirectories(BaseDirectory()))
                {
                    if (SamePath(version, dir) || !Id.IsMatch(Path.GetFileName(version))) continue;
                    SafePath(version);
                    AssertFree(Path.Combine(version, "ZapIMETsf.dll"));
                    foreach (string service in Directory.GetFiles(version, "ZapIMEHost-*.exe"))
                        if (HostName(Path.GetFileName(service))) AssertFree(service);
                }
            }

            CheckMaintenanceOwnership(dir, true);
            progress(32, "正在移除当前用户的输入法注册");
            if (current != null || HasProfile(Registry.CurrentUser) || ExistsRegistry(Registry.CurrentUser, Com))
            {
                if (Sha(dll) != files["ZapIMETsf.dll"])
                    throw new CryptographicException("无法验证要注销的输入法组件。");
                if (!EnableTip(false))
                    throw new IOException("暂时无法移除输入源，请切换其他输入法后重试。");
                RegisterDll(dll, false);
                VerifyRegistrationScope();
                if (ExistsRegistry(Registry.CurrentUser, Com) ||
                    HasProfile(Registry.CurrentUser))
                    throw new IOException("输入法注销未完成，请重试卸载。");
            }

            // Keep the uninstall entry and setup executable until all requested cleanup succeeds.
            DeleteMaintenance(dir, false);
            RemoveStartShortcut(dir);
            progress(56, "正在移除本版程序文件");
            RemoveOwnedTree(dir, files, delegate
            {
                if (erase)
                {
                    progress(83, "程序已移除，正在清除确认选择的本机资料");
                    foreach (string file in personal)
                    {
                        AssertFree(file);
                        DeleteFile(file);
                    }
                    foreach (string file in personal)
                        if (File.Exists(file)) throw new IOException("资料尚未完全清除，请重试卸载。");
                }
                else
                    progress(83, "程序已移除，已保留本机资料");
            });
            DeleteMaintenance(dir, true);
            if (ExistsRegistry(Registry.CurrentUser, Removal) ||
                ReadRegistry(Registry.CurrentUser, Run, RunName) == WatchCommand(dir))
                throw new IOException("卸载入口尚未清除，请重试。");
            progress(100, erase ? "卸载完成，所选本机资料已清除。" : "卸载完成，已保留本机资料。");
            return erase ? "卸载完成，所选本机资料已清除。" : "卸载完成，已保留本机资料。";
        }

        // Use the existing per-user --watch entry. No additional startup value,
        // scheduled task, network dependency or model initialization.
        internal static void StartHistory(string dir)
        {
            string consent = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "ZapIME", "windows", "settings", "clipboard-history.json");
            if (!SamePath(dir, ProgramDirectory()) ||
                !SamePath(RegisteredPath(), Path.Combine(dir, "ZapIMETsf.dll")) || !OwnsRemoval(dir)) return;
            // Global recall is independent of clipboard monitoring and never subscribes to it.
            LaunchVerifiedHost(dir, "--quick-key");
            if (!File.Exists(consent)) return;
            SafePath(consent);
            // The worker is the sole parser of consent. Missing, malformed or
            // disabled settings exit before registering for clipboard changes.
            LaunchVerifiedHost(dir, "--clipboard-history");
        }

        internal static readonly string HistoryStop = @"Local\ZapIME.History." + Build.Id + ".stop";

        internal static readonly string QuickStop = @"Local\ZapIME.Quick." + Build.Id + ".stop";

        private static void StopHistory()
        {
            StopWorker(QuickStop);
            StopWorker(HistoryStop);
        }

        private static void StopWorker(string name)
        {
            System.Threading.EventWaitHandle stop;
            if (!System.Threading.EventWaitHandle.TryOpenExisting(name, out stop)) return;
            using (stop) stop.Set();
            for (int i = 0; i < 50; i++)
            {
                System.Threading.Thread.Sleep(100);
                if (!System.Threading.EventWaitHandle.TryOpenExisting(name, out stop)) return;
                stop.Dispose();
            }
            throw new IOException("剪贴板记录服务尚未退出，请稍后重试。");
        }

        internal static void OpenSettings(string dir)
        {
            if (!SamePath(dir, ProgramDirectory()) || !SamePath(SetupPath(), Path.Combine(dir, Setup)))
                throw new IOException("只能从已安装的设置入口打开。");
            string registered = RegisteredPath();
            if (String.IsNullOrEmpty(registered)) throw new IOException("没有已注册的输入法。");
            dir = Path.GetDirectoryName(registered);
            if (!Id.IsMatch(Path.GetFileName(dir)) || !SamePath(Path.GetDirectoryName(dir), BaseDirectory()) ||
                !SamePath(registered, Path.Combine(dir, "ZapIMETsf.dll")) || !File.Exists(registered) || !OwnsRemoval(dir))
                throw new IOException("无法确认要打开的输入法版本。");
            SafePath(registered);
            LaunchVerifiedHost(dir, "--settings");
        }

        private static void LaunchVerifiedHost(string dir, string action)
        {
            foreach (string hash in CurrentHashes(dir))
            {
                string host = Path.Combine(dir, "ZapIMEHost-" + hash + ".exe");
                SafePath(host);
                if (!File.Exists(host)) continue;
                using (var stream = new FileStream(host, FileMode.Open, FileAccess.Read, FileShare.Read))
                using (var verify = SHA256.Create())
                {
                    if (Hex(verify.ComputeHash(stream)) != hash) continue;
                    var options = new ProcessStartInfo(host, action) { UseShellExecute = false, CreateNoWindow = true };
                    using (var process = Process.Start(options)) { }
                    return;
                }
            }
            throw new CryptographicException("输入服务文件无法验证。");
        }
    }
}
