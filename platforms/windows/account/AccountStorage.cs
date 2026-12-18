// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace ZapIMEAccount
{
    internal static class Frames
    {
        internal static readonly Encoding Utf8 = new UTF8Encoding(false, true);
        internal static byte[] Encode(object value) { return Utf8.GetBytes(new JavaScriptSerializer { MaxJsonLength = 4 * 1024 * 1024 }.Serialize(value)); }
        internal static T Decode<T>(byte[] bytes)
        {
            return new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 }.Deserialize<T>(Utf8.GetString(bytes));
        }
        internal static void Clear(byte[] bytes) { if (bytes != null) Array.Clear(bytes, 0, bytes.Length); }
        internal static byte[] Read(Stream stream, int limit)
        {
            var reader = new BinaryReader(stream);
            int n = reader.ReadInt32();
            if (n < 0 || n > limit) throw new InvalidDataException();
            byte[] bytes = reader.ReadBytes(n);
            if (bytes.Length != n) throw new EndOfStreamException();
            return bytes;
        }
        internal static void Write(Stream stream, byte[] bytes)
        {
            var writer = new BinaryWriter(stream);
            writer.Write(bytes == null ? 0 : bytes.Length);
            if (bytes != null) writer.Write(bytes);
            writer.Flush();
        }
        internal static string Text(Map map, string key)
        {
            object value;
            return map != null && map.TryGetValue(key, out value) ? Convert.ToString(value) : "";
        }
        internal static bool Flag(Map map, string key)
        {
            object value;
            return map.TryGetValue(key, out value) && value is bool && (bool)value;
        }
        internal static long Number(Map map, string key) { return Convert.ToInt64(map[key]); }
        internal static IEnumerable<Map> Rows(Map map, string name)
        {
            foreach (object row in (System.Collections.IEnumerable)map[name]) yield return (Map)row;
        }
    }

    internal sealed class AccountState
    {
        public string Server { get; set; }
        public LoginIdentity Login { get; set; }
        public InstallationIdentity Device { get; set; }
        public bool Enrolled { get; set; }
        public bool SignedIn { get; set; }
        public bool Recovery { get; set; }
        public string Blocked { get; set; }
        public long Expires { get; set; }
        public int Scope { get; set; }
        public string Checked { get; set; }
        public int Pending { get; set; }
        // Device IDs definitively rejected on an explicit login for this same
        // subject. The old ciphertext snapshot and original publisher remain.
        public List<string> ReplacedDevices { get; set; }
    }

    internal sealed class AccountStorage
    {
        internal readonly string Root;
        internal AccountStorage(string root) { Root = root; }
        private static byte[] Entropy(string name) { return Frames.Utf8.GetBytes("ZapIME/Windows/W8/" + name); }
        private byte[] Load(string name)
        {
            byte[] bytes;
            try { string path=Path.Combine(Root,name); AccountRoutes.SafePath(path); bytes=File.ReadAllBytes(path); }
            catch (FileNotFoundException) { return null; }
            catch (DirectoryNotFoundException) { return null; }
            return ProtectedData.Unprotect(bytes, Entropy(name), DataProtectionScope.CurrentUser);
        }
        private void Save(string name, byte[] value)
        {
            string path = Path.Combine(Root, name), tmp = path + ".tmp";
            AccountRoutes.SafePath(path);AccountRoutes.SafePath(tmp);
            Directory.CreateDirectory(Root);
            var bytes = ProtectedData.Protect(value, Entropy(name), DataProtectionScope.CurrentUser);
            using (var f = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                f.Write(bytes, 0, bytes.Length);
                f.Flush(true);
            }
            if (File.Exists(path)) File.Replace(tmp, path, null);
            else File.Move(tmp, path);
        }
        internal AccountState ReadState()
        {
            byte[] bytes = Load("account.dat");
            try { return bytes == null ? new AccountState() : Frames.Decode<AccountState>(bytes); }
            finally { Frames.Clear(bytes); }
        }
        internal void SaveState(AccountState state)
        {
            byte[] bytes = Frames.Encode(state);
            try { Save("account.dat", bytes); }
            finally { Frames.Clear(bytes); }
        }
        internal byte[] Material() { return Load("material.dat"); }
        internal void KeepMaterial(byte[] secret)
        {
            if (secret.Length != 72) throw new InvalidDataException();
            byte[] existing = Material();
            if (existing == null) { Save("material.dat", secret); existing = Material(); }
            try
            {
                if (existing == null || existing.Length != 72) throw new CryptographicException();
                int diff = 0;
                for (int i = 0; i < 72; i++) diff |= existing[i] ^ secret[i];
                if (diff != 0) throw new CryptographicException();
            }
            finally { Frames.Clear(existing); }
        }
    }

    internal sealed class DataFailure : Exception
    {
        internal DataFailure(string code) : base(code) { }
    }

    // Start the pinned helper in our own data directory. No user-controlled
    // arguments, standard output logging, plaintext files or environment keys.
    internal sealed class DataClient
    {
        private readonly string home, root, account;
        internal DataClient(string home, string root, string account)
        {
            this.home = home; this.root = root; this.account = account;
        }
        internal Map Call(Map request, byte[] key, byte[] body = null)
        {
            byte[] unused;
            var result = Run(request, key, body, out unused);
            Frames.Clear(unused);
            return result;
        }
        internal byte[] Recover(byte[] code, byte[] file)
        {
            byte[] key;
            Run(new Map { {"op","recover"} }, code, file, out key);
            return key;
        }
        private Map Run(Map request, byte[] key, byte[] body, out byte[] recovered)
        {
            Directory.CreateDirectory(root);
            request["account"] = account;
            var info = new ProcessStartInfo(Path.Combine(home, "ZapIMEAccountData.exe")) {
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = root,
                RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true
            };
            using (Process child = Process.Start(info))
            using (var timer = new Timer(delegate {
                try { if (!child.HasExited) child.Kill(); } catch (InvalidOperationException) { }
                catch (System.ComponentModel.Win32Exception) { }
            }, null, 45000, Timeout.Infinite))
            {
                child.BeginErrorReadLine();
                using (Stream output = child.StandardInput.BaseStream)
                {
                    Frames.Write(output, Frames.Encode(request));
                    Frames.Write(output, key);
                    Frames.Write(output, body);
                }
                var input = child.StandardOutput.BaseStream;
                var result = Frames.Decode<Map>(Frames.Read(input, 8 * 1024 * 1024));
                recovered = Frames.Read(input, 72);
                if (!child.WaitForExit(5000) || child.ExitCode != 0) throw new IOException();
                if (result.ContainsKey("error")) throw new DataFailure(Frames.Text(result, "error"));
                return result;
            }
        }
    }
}
