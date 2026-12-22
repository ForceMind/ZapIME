// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;

namespace ZapIME
{
    internal sealed class State
    {
        public string status = "idle", target = "", highHash = "", signedHash = "";
        public string @checked = "";
        public int progress = 0;
        public long sequence = Build.Sequence, baseSequence = Build.Sequence;
        public bool configured = false, automatic = true, download = true;
        public Dictionary<string, string> versions = new Dictionary<string, string>();
        public List<Dictionary<string, string>> history = new List<Dictionary<string, string>>();
        public void Add(string version, string result)
        {
            history.Insert(0, new Dictionary<string,string> {{"version", version}, {"result", result}});
            if (history.Count > 12) history.RemoveAt(12);
        }
    }

    internal sealed class Updates
    {
        readonly string dir;
        static readonly UTF8Encoding Utf8 = new UTF8Encoding(false, true);
        static readonly Regex Hash = new Regex(@"\A[0-9a-f]{64}\z");
        readonly JavaScriptSerializer json = new JavaScriptSerializer { MaxJsonLength = 65536, RecursionLimit = 8 };
        public Updates(string directory) { dir = directory; }
        string PathOf(string name) { return Path.Combine(dir, name); }
        string Host(string hash) { return PathOf("ZapIMEHost-" + hash + ".exe"); }

        static void Local(string path)
        {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) throw new IOException("路径无效。");
        }
        string Read(string file, int limit)
        {
            string path = PathOf(file);
            Local(path);
            using (var stream = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete))
            {
                if (stream.Length > limit) throw new IOException("版本记录过大。");
                using (var reader = new StreamReader(stream, Utf8)) return reader.ReadToEnd();
            }
        }
        void Write(string name, string temp, string data)
        {
            string dest = PathOf(name), pending = PathOf(temp);
            byte[] bytes = Utf8.GetBytes(data);
            if (bytes.Length > 65536) throw new IOException("版本记录过大。");
            File.Delete(pending);
            using (var stream = File.Open(pending, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                stream.Write(bytes, 0, bytes.Length);
                stream.Flush(true);
            }
            if (File.Exists(dest)) { Local(dest); File.Replace(pending, dest, null); }
            else File.Move(pending, dest);
        }
        string[] Current()
        {
            var ids = Read("current.txt", 132).TrimEnd('\n').Split('\n');
            if (ids.Length > 2 || Array.Exists(ids, h => !Hash.IsMatch(h))) throw new IOException("版本记录无效。");
            return ids;
        }
        public State Load()
        {
            var s = json.Deserialize<State>(Read("update.json", 65536));
            if (s == null || s.baseSequence != Build.Sequence || s.sequence < Build.Sequence ||
                !Hash.IsMatch(s.highHash) || s.versions == null || s.history == null)
                throw new IOException("更新记录无效。");
            return s;
        }
        // Only used after the installer has independently verified the known
        // unconfigured S7 bundle and its exact service pointer.
        internal Tuple<bool, bool> PriorDevelopmentPreferences()
        {
            var old = json.Deserialize<Dictionary<string, object>>(Read("update.json", 65536));
            object configured, automatic, download;
            if (old == null || !old.TryGetValue("configured", out configured) ||
                !Object.Equals(configured, false) || !old.TryGetValue("automatic", out automatic) ||
                !old.TryGetValue("download", out download) || !(automatic is bool) || !(download is bool) ||
                (!(bool)automatic && (bool)download))
                throw new IOException("原安装的更新偏好无效。");
            return Tuple.Create((bool)automatic, (bool)download);
        }

        void Save(State s) { Write("update.json", "update.tmp", json.Serialize(s)); }
        public void Init(bool automatic, bool configured)
        {
            var ids = Current();
            var s = new State { configured = configured, status = configured ? "idle" : "unconfigured",
                automatic = automatic, download = automatic, highHash = ids[0] };
            s.versions.Add(ids[0], Build.Version);
            if (ids.Length == 2) s.versions.Add(ids[1], "备用服务");
            Save(s);
        }

        // Only preferences and short state writes share this lock. Neither a transfer nor
        // the input service waits for network I/O inside a critical section.
        FileStream Lock(string file)
        {
            string name = PathOf(file);
            if (File.Exists(name)) Local(name);
            for (int i = 0; ; i++)
            {
                try { return File.Open(name, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None); }
                catch (IOException) { if (i >= 40) throw; Thread.Sleep(25); }
            }
        }
        public void Preference(string command)
        {
            using (Lock("update.lock"))
            {
                var s = Load();
                switch (command)
                {
                    case "--auto-on": s.automatic = true; break;
                    case "--auto-off": s.automatic = s.download = false; break;
                    case "--download-on": s.download = s.automatic; break;
                    case "--download-off": s.download = false; break;
                    default: throw new ArgumentException("无效操作。");
                }
                Save(s);
            }
        }
        void Report(State s, string status)
        {
            using (Lock("update.lock"))
            {
                var current = Load();
                s.automatic = current.automatic;
                s.download = current.download;
                s.status = status;
                Save(s);
            }
        }
        static bool Valid(string file, string hash)
        {
            if (!File.Exists(file)) return false;
            Local(file);
            using (var stream = File.OpenRead(file))
            using (var sha = SHA256.Create())
                return stream.Length > 0 && stream.Length <= Feed.MaxImage && Feed.Hex(sha.ComputeHash(stream)) == hash;
        }
        string Failed()
        {
            if (!File.Exists(PathOf("recovery.txt"))) return "";
            return Read("recovery.txt", 129).Split('\n')[0];
        }
        void Recover(State s)
        {
            Report(s, "recovering");
            using (Lock("update.lock"))
            {
                var ids = Current();
                var prior = ids[ids.Length - 1];
                if (Failed() != ids[0] || !s.versions.ContainsKey(prior) || !Valid(Host(prior), prior))
                    throw new IOException("未找到可用版本。");
                if (prior != ids[0])
                {
                    Write("recovery.txt", "recovery.tmp", ids[0] + "\n" + prior);
                    Write("current.txt", "current.tmp", prior);
                }
                else File.Delete(PathOf("recovery.txt"));
            }
            Report(s, "unknown"); // Only an actual session can establish successful activation.
        }
        public void Run(string command, string url, string publicKey)
        {
            using (Lock("watch.lock"))
            {
                var s = Load();
                if (command == "--watch" && !s.automatic) return;
                try
                {
                    if (command == "--recover") { Recover(s); return; }
                    if (String.IsNullOrEmpty(url) || String.IsNullOrEmpty(publicKey))
                    {
                        Report(s, "unconfigured");
                        return;
                    }
                    s.progress = 0;
                    Report(s, "checking");
                    Release r = Feed.Check(url, publicKey, s.sequence);
                    if (r.Sequence == s.sequence && s.highHash != r.Hash) throw new CryptographicException();
                    s.sequence = r.Sequence;
                    s.highHash = r.Hash;
                    s.target = r.Version;
                    s.@checked = DateTime.Now.ToString("yyyy-MM-dd HH:mm");
                    if (r.Protocol != 4) { Report(s, "incompatible"); return; }
                    if (Failed() == r.Hash) { Report(s, "failed"); return; }
                    string previous = Current()[0];
                    if (r.Hash == previous && Valid(Host(previous), previous)) { Report(s, "latest"); return; }
                    Report(s, "available");
                    if (command != "--download" && !s.download) return;
                    string pending = PathOf("download.tmp");
                    File.Delete(pending);
                    try
                    {
                        Feed.Download(r, pending, delegate(int p) {
                            s.progress = p;
                            Report(s, p == 100 ? "verifying" : "downloading");
                        });
                        if (!Valid(pending, r.Hash)) throw new CryptographicException();
                        string image = Host(r.Hash);
                        if (File.Exists(image))
                        {
                            if (!Valid(image, r.Hash)) throw new CryptographicException();
                        }
                        else File.Move(pending, image);
                        if (!Valid(Host(previous), previous)) throw new CryptographicException();
                        using (Lock("update.lock"))
                        {
                            if (Current()[0] != previous || Failed() == previous || Failed() == r.Hash)
                                throw new IOException("安装版本已变化。");
                            var preferences = Load();
                            s.automatic = preferences.automatic;
                            s.download = preferences.download;
                            var versions = new Dictionary<string,string>();
                            versions[previous] = s.versions[previous];
                            versions[r.Hash] = r.Version;
                            s.versions = versions;
                            s.signedHash = r.Hash;
                            Save(s); // Persist the signed sequence before making the image selectable.
                            Write("current.txt", "current.tmp", r.Hash + "\n" + previous);
                            s.Add(r.Version, "验证通过，已安装");
                            s.status = "ready";
                            Save(s);
                        }
                    }
                    finally { File.Delete(pending); }
                }
                catch (WebException) { Report(s, "offline"); }
                catch (CryptographicException) { s.Add(s.target, "验证未通过"); Report(s, "invalid"); }
                catch (UnauthorizedAccessException) { Report(s, "storage"); }
                catch (IOException) { Report(s, "storage"); }
            }
        }
    }
}
