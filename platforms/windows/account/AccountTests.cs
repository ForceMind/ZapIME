// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace ZapIMEAccount
{
    internal static class AccountTests
    {
        const string Account = "11111111-1111-4111-8111-111111111111";
        const string Phone = "22222222-2222-4222-8222-222222222222";
        static void Check(bool value, string reason)
        {
            if (!value) throw new Exception("W8: " + reason);
        }

        sealed class Synthetic : INativeAccountIdentity
        {
            internal bool denied, offline, enrolled, revoked, requireRecovery, wait, badPassword;
            internal string origin;
            string prepared;
            internal int posts, logins, enrollments, registrations;
            internal string registrationFailure;
            internal string enrolledDevice;
            internal List<int> kinds = new List<int>();
            public bool Reopen() { return false; }
            public Map Detect(CancellationToken cancel) { cancel.ThrowIfCancellationRequested(); return new Map {
                {"protocol",1},{"origin",origin},{"registration_open",true},{"mail_enabled",false},{"oidc_enabled",false}}; }
            public string NativeLogin(string user,byte[] password,CancellationToken cancel)
            {
                if(wait) cancel.WaitHandle.WaitOne(10000);
                cancel.ThrowIfCancellationRequested();
                if(badPassword)throw new IdentityException("unauthorized",401);
                Check(password!=null && password.Length>0,"native password");
                logins++;
                return "synthetic";
            }
            public void NativeRegister(string username,string email,byte[] password,CancellationToken cancel)
            {
                Check(password!=null && password.Length>0,"native registration");
                ++registrations;
                if(registrationFailure!=null) throw new IdentityException(registrationFailure);
            }
            public void Forgot(string username,CancellationToken cancel) { }
            public void PrepareToken(string token){ prepared=token; }
            public void ClearToken(){ prepared=null; }
            public string AcquireAccessToken(CancellationToken cancel, bool fresh)
            {
                if (wait) cancel.WaitHandle.WaitOne(5000);
                cancel.ThrowIfCancellationRequested();
                if(prepared!=null){string token=prepared;prepared=null;return token;}
                logins++;
                return "synthetic";
            }
            public LoginIdentity Login(string token, CancellationToken cancel)
            {
                return new LoginIdentity { AccountId = Account, SubjectFingerprint = new string('1',64), DisplayName="linzhou" };
            }
            public SessionIdentity Enroll(LoginIdentity login, InstallationIdentity d, string token, CancellationToken cancel)
            {
                enrolled = true;
                enrollments++;
                enrolledDevice = d.DeviceId;
                denied = false;
                return Session(d, cancel);
            }
            public SessionIdentity Session(InstallationIdentity d, CancellationToken cancel)
            {
                if (!enrolled || denied || enrolledDevice != d.DeviceId) throw new IdentityException("unauthorized",401);
                if (offline) throw new IdentityException("network_unavailable");
                return new SessionIdentity { AccountId = Account, DeviceId = d.DeviceId, Role = "member",
                    ExpiresAt = DateTimeOffset.UtcNow.AddDays(2) };
            }
            public byte[] EnableMaterial(InstallationIdentity d, CancellationToken cancel)
            {
                if (requireRecovery) throw new IdentityException("console_key_required",409);
                var bytes = new byte[72];
                Buffer.BlockCopy(new byte[]{90,83,75,77,0,0,0,1},0,bytes,0,8);
                for (int i=8; i<72; ++i) bytes[i] = 0x11;
                bytes[14] = bytes[30] = 0x41; bytes[16] = bytes[32] = 0x81;
                return bytes;
            }
            public byte[] ImportMaterial(InstallationIdentity d, byte[] key, CancellationToken cancel)
            { throw new InvalidOperationException(); }
            public DeviceIdentity[] Devices(InstallationIdentity d, CancellationToken cancel)
            {
                return new[] { new DeviceIdentity {Id = d.DeviceId, Name = "Windows",Role = "member"},
                    new DeviceIdentity {Id = Phone,Name = "手机",Role = "member", RevokedAt = revoked ? DateTimeOffset.UtcNow : (DateTimeOffset?)null} };
            }
            public void Revoke(InstallationIdentity d, string target, CancellationToken cancel)
            {
                Check(target == Phone, "foreign target");
                revoked = true;
                throw new IdentityException("network_unavailable"); // committed but lost response
            }
            public HttpReply Request(string method, string path, string token, byte[] body, string type, int max, CancellationToken cancel)
            {
                if (method == "POST") posts++;
                Check(method == "GET" && path.StartsWith("/v1/changes/scoped?kind="), "unexpected data request");
                int kind = Int32.Parse(path.Split('=')[1].Split('&')[0]);
                kinds.Add(kind);
                return new HttpReply(200, Frames.Encode(new { kind = kind, after = 0, next_cursor = 0, head = 0, changes = new int[0] }), "application/json");
            }
        }

        static Map Run(AccountWorker worker, Map command, string expected)
        {
            worker.Request(command,null);
            var reply = worker.Await();
            Check(Frames.Text(reply,"status") == expected, Frames.Text(command,"op") + " expected " + expected +
                " got " + Frames.Text(reply,"status") + " " + Frames.Text(reply,"message"));
            return reply;
        }

        static void Exercise(string home, string root)
        {
            var fake = new Synthetic();
            var config = AccountConfig.Parse(Frames.Encode(new {
                server = "https://sync.example", issuer = "https://id.example/issuer", audience = "https://sync.example",
                client_id = "desktop-client", authorization_endpoint = "https://id.example/authorize",
                token_endpoint = "https://id.example/token", user_center = "https://sync.example/console/"
            }));
            var login = new Map { {"op","login"}, {"words",true} };
            using (var worker = new AccountWorker(home,root,config,fake))
            {
                fake.wait = true;
                worker.Request(login, null);
                Run(worker, Transfer.Op("cancel"), "signedOut");
                Check(fake.logins == 0 && !fake.enrolled, "late callback");
                fake.wait = false;
                var only=Run(worker, new Map { {"op","login"}, {"only",true} }, "local");
                Check(Frames.Text(only,"displayName")=="linzhou"&&Frames.Text(only,"account")==Account,"readable name retains UUID");
                Check(!fake.enrolled && fake.kinds.Count == 0 && !File.Exists(Path.Combine(root,"library.sqlite3")), "only login");
                fake.requireRecovery = true;
                Run(worker, new Map { {"op","scopes"}, {"words",true} }, "recovery");
                Check(!File.Exists(Path.Combine(root,"material.dat")) && fake.kinds.Count == 0, "must not reset key");
                fake.requireRecovery = false;
                Run(worker, Transfer.Op("sync"), "synced");
                Check(fake.kinds.Count == 1 && fake.kinds[0] == 1, "only words");
                Run(worker, new Map { {"op","scopes"}, {"favorites",true} }, "synced");
                Check(fake.kinds.Count == 2 && fake.kinds[1] == 4, "only favorites");
                Run(worker, Transfer.Op("scopes"), "local");
                Run(worker, Transfer.Op("sync"), "local");
                Check(fake.kinds.Count == 2, "last switch");
                Run(worker, new Map { {"op","scopes"}, {"phrases",true} }, "synced");
                Check(fake.kinds.Count == 3 && fake.kinds[2] == 3, "only snippets");
                Run(worker, new Map { {"op","revoke"}, {"id",Phone} }, "synced");
                Check(fake.revoked, "reread revoke");
                fake.offline = true;
                Run(worker, Transfer.Op("sync"), "offline");
            }
            var vault = new AccountStorage(root);
            Check(vault.ReadState().Device != null && vault.Material().Length == 72, "DPAPI reload");
            try
            {
                new DataClient(home,root,Phone).Call(Transfer.Op("preflight"),null);
                throw new Exception("W8: wrong account accepted");
            }
            catch (DataFailure error) { Check(error.Message == "sync_workspace_binding_mismatch", "binding refusal"); }
            using (var worker = new AccountWorker(home,root,config,fake))
            {
                fake.offline = false;
                worker.Tick();
                Check(Frames.Text(worker.Await(),"status") == "synced" && fake.kinds.Count == 4, "automatic reconnect");
                fake.denied = true;
                Run(worker, Transfer.Op("sync"), "revoked");
                worker.Tick();
                Check(fake.logins == 2 && fake.posts == 0 && fake.kinds.Count == 4, "no automatic re-enrollment");
                var old = vault.ReadState().Device.DeviceId;
                Run(worker, new Map{{"op","login"},{"phrases",true}}, "synced");
                Check(fake.enrollments == 2 && vault.ReadState().Device.DeviceId != old
                    && vault.ReadState().ReplacedDevices.Contains(old), "fresh login after revocation replaces credential");
                Check(vault.Material().Length == 72, "relogin retains old material");
                Run(worker, Transfer.Op("logout"), "signedOut");
                Check(!vault.ReadState().SignedIn && vault.Material().Length == 72, "logout retains binding");
            }
        }

        static void NativeProfiles(string home,string root)
        {
            const string a="https://a.example",b="https://b.example:8443";
            var first=new Synthetic{origin=a};
            var second=new Synthetic{origin=b};
            Func<AccountConfig,INativeAccountIdentity> factory=config=>config.Server==a?first:second;
            var aKey=AccountRoutes.Key(a,Account);var bKey=AccountRoutes.Key(b,Account);
            Check(aKey!=bKey,"same UUID on other origin");
            var password=Frames.Utf8.GetBytes("synthetic-password");
            try
            {
                using(var worker=new AccountWorker(home,root,null,null,factory))
                {
                    Check(!Frames.Flag(worker.Request(Transfer.Op("status"),null),"configured"),"generic first start");
                    worker.Request(new Map{{"op","detect"},{"server",a}},null);
                    Check(Frames.Text(worker.Await(),"candidateState")=="detected","detect A");
                    var registration=new Map{{"op","nativeRegister"},{"server",a},{"username","linzhou"},{"email",""}};
                    foreach(var item in new Dictionary<string,string>{{"username_taken","username"},
                        {"email_already_verified","email"},{"timeout","unknown"},{"network_unavailable","unknown"}})
                    {
                        first.registrationFailure=item.Key;
                        worker.Request(registration,password);
                        Check(Frames.Text(worker.Await(),"candidateIssue")==item.Value,"registration feedback");
                    }
                    first.registrationFailure=null;
                    worker.Request(registration,password);
                    var created=worker.Await();
                    Check(Frames.Text(created,"candidateState")=="registered" && Frames.Text(created,"candidateIssue")=="" &&
                        first.registrations==5 && first.logins==0 && first.enrollments==0 && first.posts==0,
                        "registration is single-shot and independent of login and sync");
                    worker.Request(new Map{{"op","nativeLogin"},{"server",a},{"login","linzhou"},{"only",true}},password);
                    var view=worker.Await();
                    Check(Frames.Text(view,"status")=="local" && Frames.Flag(view,"firstConsent") && first.enrollments==0,"first login only");
                    var routes=AccountRoutes.Read(root);
                    Check(routes.ActiveKey==aKey && routes.BaseKey==aKey && routes.DataRoot(aKey)==root,"first adopts unbound base");
                    Run(worker,new Map{{"op","scopes"},{"phrases",true}},"synced");
                    var old=routes.Vault(aKey).ReadState().Device;
                    Check(old!=null && first.kinds.Count>0 && first.kinds.TrueForAll(k=>k==3),"first selective enrollment");
                    worker.Request(new Map{{"op","detect"},{"server",b}},null);
                    Check(Frames.Text(worker.Await(),"candidateState")=="detected","detect B");
                    second.badPassword=true;
                    worker.Request(new Map{{"op","nativeLogin"},{"server",b},{"login","linzhou"},{"only",true}},password);
                    Check(Frames.Text(worker.Await(),"candidateState")=="error" && AccountRoutes.Read(root).ActiveKey==aKey,"bad password retains A");
                    second.badPassword=false;
                    worker.Request(new Map{{"op","nativeLogin"},{"server",b},{"login","linzhou"},{"only",true}},password);
                    Check(Frames.Text(worker.Await(),"status")=="local","B login succeeds");
                    routes=AccountRoutes.Read(root);
                    Check(routes.ActiveKey==bKey && routes.DataRoot(bKey)!=root && routes.Vault(bKey).Material()==null,"B new material and library");
                    Run(worker,new Map{{"op","scopes"},{"clipboard",true}},"synced");
                    Check(second.kinds.Count>0 && second.kinds.TrueForAll(k=>k==5),"B clipboard only");
                    Check(routes.Vault(aKey).ReadState().Device.DeviceId==old.DeviceId &&
                        routes.Vault(bKey).ReadState().Device.DeviceToken!=old.DeviceToken,"distinct device credentials");
                    worker.Request(new Map{{"op","detect"},{"server",a}},null);worker.Await();
                    first.wait=true;
                    worker.Request(new Map{{"op","nativeLogin"},{"server",a},{"login","linzhou"},{"only",true}},password);
                    worker.Request(Transfer.Op("discard"),null);worker.Await();
                    Check(AccountRoutes.Read(root).ActiveKey==bKey,"cancel retains B");
                }
                using(var restarted=new AccountWorker(home,root,null,null,factory))
                {
                    Check(Frames.Text(restarted.Request(Transfer.Op("status"),null),"server")==b,"restart B");
                    first.wait=false;
                    restarted.Request(new Map{{"op","detect"},{"server",a}},null);restarted.Await();
                    restarted.Request(new Map{{"op","nativeLogin"},{"server",a},{"login","linzhou"},{"only",true}},password);
                    Check(Frames.Text(restarted.Await(),"status")=="synced" && AccountRoutes.Read(root).ActiveKey==aKey,"switch back to A");
                    Check(first.enrollments==1 && first.kinds.TrueForAll(k=>k==3),"A resumes previous scope and device");
                }
            }
            finally{Frames.Clear(password);}
        }
        static int Main(string[] args)
        {
            string root = Path.Combine(Path.GetTempPath(), "zapime-w8-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try
            {
                IdentityTests.Run();
                string config = Path.Combine(args[0],"account-config.json");
                if (File.Exists(config)) AccountConfig.Load(config);
                Exercise(Path.GetFullPath(args[0]),root);
                NativeProfiles(Path.GetFullPath(args[0]),Path.Combine(root,"s7"));
                Console.WriteLine("S7 PASS: generic account start, same UUID on two origins, scoped selection, failed login, cancel, and restart/switch back");
                Console.WriteLine("W8 PASS: isolated identity, cancel, DPAPI, SQLite, scope isolation, offline restart, recovery gate, revocation and logout");
                return 0;
            }
            finally { Directory.Delete(root,true); }
        }
    }
}
