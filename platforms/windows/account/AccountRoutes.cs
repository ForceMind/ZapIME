// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Text.RegularExpressions;

namespace ZapIMEAccount
{
    // This is also read by Library.h. It contains only two validated directory
    // keys, never an address or a credential. One atomic replacement changes
    // the base-library owner and active profile together.
    internal sealed class AccountRoutes
    {
        internal const string FileName = "account-route.txt";
        private static readonly Regex KeyPattern = new Regex(@"\A[0-9a-f]{64}\z");
        internal readonly string Root, BaseKey, ActiveKey;
        internal AccountRoutes(string root,string baseKey,string activeKey)
        {
            Root = root; BaseKey = baseKey; ActiveKey = activeKey;
            if (!Valid(baseKey) || !Valid(activeKey)) throw new InvalidDataException();
        }
        private static bool Valid(string key) { return key == "-" || KeyPattern.IsMatch(key ?? ""); }

        internal static string Key(string server,string account)
        {
            if (!IdentityWire.ValidUuid(account)) throw new InvalidDataException();
            return BitConverter.ToString(IdentityWire.Hash(Frames.Utf8.GetBytes(server+"\n"+account))).Replace("-","").ToLowerInvariant();
        }

        internal static void SafePath(string path)
        {
            for(string part=Path.GetFullPath(path);part!=null;part=Path.GetDirectoryName(part))
            {
                try
                {
                    if((File.GetAttributes(part)&FileAttributes.ReparsePoint)!=0)throw new IOException();
                }
                catch(FileNotFoundException) { }
                catch(DirectoryNotFoundException) { }
            }
        }

        internal static AccountRoutes Read(string root)
        {
            string[] lines;
            try
            {
                string path=Path.Combine(root,FileName);
                SafePath(path);
                using (var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete))
                {
                    var bytes=IdentityWire.ReadBounded(stream,132);
                    lines=Frames.Utf8.GetString(bytes).Split('\n');
                }
            }
            catch (DirectoryNotFoundException) { return new AccountRoutes(root,"-","-"); }
            catch (FileNotFoundException) { return new AccountRoutes(root,"-","-"); }
            if (lines.Length!=3 || lines[2]!="") throw new InvalidDataException();
            return new AccountRoutes(root,lines[0],lines[1]);
        }

        internal string DataRoot(string key)
        {
            if (!Valid(key)) throw new InvalidDataException();
            string path=key=="-" || key==BaseKey ? Root : Path.Combine(Root,"accounts",key,"data");
            SafePath(path); return path;
        }

        internal AccountStorage Vault(string key)
        {
            if (!Valid(key)) throw new InvalidDataException();
            string path=key=="-" ? Root : Path.Combine(Root,"accounts",key,"auth");
            SafePath(path); return new AccountStorage(path);
        }

        internal void Commit()
        {
            Directory.CreateDirectory(Root);
            var path=Path.Combine(Root,FileName);
            var tmp=path+".tmp";
            SafePath(path);SafePath(tmp);
            using (var file=new FileStream(tmp,FileMode.Create,FileAccess.Write,FileShare.None))
            {
                byte[] data=Frames.Utf8.GetBytes(BaseKey+"\n"+ActiveKey+"\n");
                file.Write(data,0,data.Length);
                file.Flush(true);
            }
            if (File.Exists(path)) File.Replace(tmp,path,null);
            else File.Move(tmp,path);
        }
    }
}
