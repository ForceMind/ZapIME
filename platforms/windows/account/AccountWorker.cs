// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Threading;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace ZapIMEAccount
{
    // One serialized account writer, separate from both the TSF channel and
    // the manager. UI reads immutable snapshots while a network call is active.
    internal sealed class AccountWorker : IDisposable
    {
        readonly object gate = new object();
        AccountStorage vault;
        AccountConfig config;
        IAccountIdentity identity;
        AccountRoutes routes;
        string dataRoot;
        readonly Func<AccountConfig, INativeAccountIdentity> nativeFactory;
        AccountConfig candidate;
        INativeAccountIdentity candidateIdentity;
        string candidateState="idle", candidateError="", candidateIssue="";
        Map capabilities=new Map();
        int candidatePending;
        string recentToken;
        DateTime recentDeadline;
        bool ActiveNative { get { return routes.ActiveKey!="-" ; } }
        readonly string home;
        AccountState state;
        readonly ManualResetEvent idle = new ManualResetEvent(true);
        CancellationTokenSource active;
        Map queued;
        byte[] queuedSecret;
        Map view;
        Map conflict;
        List<Map> copies = new List<Map>(), devices = new List<Map>();
        DateTime due = DateTime.UtcNow;
        bool stopping;
        long done, total;
        internal AccountWorker(string homeDirectory, string root, AccountConfig configuration, IAccountIdentity provider = null,
            Func<AccountConfig, INativeAccountIdentity> factory = null)
        {
            home=homeDirectory;
            routes=AccountRoutes.Read(root);
            nativeFactory=factory ?? (value=>new AccountIdentity(value));
            vault=routes.Vault(routes.ActiveKey);
            dataRoot=routes.DataRoot(routes.ActiveKey);
            state=vault.ReadState();
            config=ActiveNative || (configuration==null && state.Server!=null) ? AccountConfig.Native(state.Server) : configuration;
            if (state.Server != null && (config==null || state.Server != config.Server)) throw new InvalidDataException();
            if (ActiveNative && AccountRoutes.Key(config.Server,StateAccount(state))!=routes.ActiveKey) throw new InvalidDataException();
            if (state.SignedIn) state.Login.Validate();
            if (state.Device != null) state.Device.Validate();
            identity=provider ?? (config==null ? null : ActiveNative ? nativeFactory(config) : new AccountIdentity(config));
            Publish(Initial(), "");
        }

        string Initial()
        {
            if (!state.SignedIn) return "signedOut";
            if (!String.IsNullOrEmpty(state.Blocked)) return state.Blocked;
            if (state.Scope == 0) return "local";
            if (state.Recovery) return "recovery";
            if (conflict != null) return "conflict";
            return state.Pending == 0 && !String.IsNullOrEmpty(state.Checked) ? "synced" : "syncing";
        }

        void Publish(string status, string message)
        {
            lock (gate)
            {
                view = new Map {
                    {"status",status}, {"account",state.SignedIn ? state.Login.AccountId : ""},
                    {"displayName",state.SignedIn ? state.Login.DisplayName ?? "" : ""},
                    {"words",Transfer.Includes(state.Scope,1)}, {"phrases",Transfer.Includes(state.Scope,3)},
                    {"favorites",Transfer.Includes(state.Scope,4)}, {"checked",state.Checked ?? ""},
                    {"message",message}, {"done",done}, {"total",total}, {"pending",state.Pending},
                    {"devices",devices}, {"conflict",conflict}, {"copies",copies},
                    {"clipboard",Transfer.Includes(state.Scope,5)},
                    {"server",config==null?"":config.Server}, {"configured",config!=null},
                    {"activeNative",ActiveNative}, {"candidateServer",candidate==null?"":candidate.Server},
                    {"candidateState",candidateState}, {"candidateError",candidateError}, {"candidateIssue",candidateIssue},
                    {"registrationOpen",Frames.Flag(capabilities,"registration_open")},
                    {"mailEnabled",Frames.Flag(capabilities,"mail_enabled")},
                    {"oidcEnabled",Frames.Flag(capabilities,"oidc_enabled")},
                    {"switchPending",candidatePending>0}, {"candidatePending",candidatePending},
                    {"firstConsent",ActiveNative && state.SignedIn && state.Scope==0 && !state.Enrolled},
                    {"needsPassword",ActiveNative && (recentToken==null || DateTime.UtcNow>=recentDeadline)}
                };
            }
        }
        internal void Tick()
        {
            lock (gate)
            {
                if (!stopping && candidateState=="idle" && active == null && state.SignedIn && state.Enrolled &&
                    state.Scope != 0 && !state.Recovery && String.IsNullOrEmpty(state.Blocked) && DateTime.UtcNow >= due)
                    Start(Transfer.Op("auto"), null);
            }
        }
        internal Map Request(Map request, byte[] secret)
        {
            string op = Frames.Text(request, "op");
            lock (gate)
            {
                if (stopping || op == "status")
                {
                    if(active==null && ActiveNative) view["needsPassword"]=recentToken==null || DateTime.UtcNow>=recentDeadline;
                    return view;
                }
                if (op == "discard")
                {
                    Frames.Clear(queuedSecret); queuedSecret=null; queued=null;
                    if(active!=null && candidateState!="idle") active.Cancel();
                    else { ResetCandidate(); Publish(Initial(),""); }
                    return view;
                }
                if (op == "cancel")
                {
                    if (active != null) active.Cancel();
                    Frames.Clear(queuedSecret); queuedSecret=null; queued = null;
                    return view;
                }
                if (op == "reopen") { if(identity!=null) identity.Reopen(); return view; }
                if (active != null)
                {
                    if (op=="detect") { Frames.Clear(queuedSecret); queuedSecret=null; queued=request; candidateState="detecting"; active.Cancel(); Publish(Initial(),""); return view; }
                    if (op == "logout" || op == "scopes" || op == "resolve" || op == "assign" || op == "revoke")
                    {
                        if (queued == null || Frames.Text(queued,"op") != "logout")
                        {
                            Frames.Clear(queuedSecret);
                            queuedSecret=secret==null ? null : (byte[])secret.Clone();
                            queued=request;
                        }
                        active.Cancel();
                    }
                    return view;
                }
                if (op == "detect" || op=="nativeLogin" || op=="nativeRegister" || op=="forgot" ||
                    (op=="login" && config!=null) || state.SignedIn)
                    Start(request, secret==null ? null : (byte[])secret.Clone());
                return view;
            }
        }
#if W8_TEST
        internal Map Await()
        {
            if (!idle.WaitOne(30000)) throw new TimeoutException();
            lock (gate) return view;
        }
#endif
        void Start(Map request, byte[] code)
        {
            string op = Frames.Text(request, "op");
            active = new CancellationTokenSource();
            idle.Reset();
            done = total = 0;
            if (op=="detect" || op=="nativeLogin" || op=="nativeRegister" || op=="forgot")
            {
                candidateState=op=="detect"?"detecting":op=="nativeLogin"?"signingIn":op=="nativeRegister"?"registering":"sendingReset";
                candidateError=candidateIssue="";
                Publish(Initial(),"");
            }
            else if (op == "login" || op == "revoke" || (op == "scopes" && !state.Enrolled && Transfer.Selection(request) != 0))
                Publish("waiting", ActiveNative ? "正在核对账户…" : op == "revoke" ? "请在浏览器中重新验证本人账户，确认撤销设备。" : "请在浏览器中完成登录。");
            else if (op != "auto" && op != "center" && op != "devices") Publish("syncing", "正在核对账户和资料…");
            ThreadPool.QueueUserWorkItem(delegate {
                try { Execute(op, request, code, active.Token); }
                catch (OperationCanceledException) { if(IsCandidate(op)) ResetCandidate(); Publish(Initial(), "操作已取消。"); }
                catch (IdentityException e) { if(IsCandidate(op)) CandidateFailure(e); else Failure(op, e); }
                catch (DataFailure e)
                {
#if W8_TEST
                    Console.Error.WriteLine("W8 synthetic operation {0}: {1}", op, e.Message);
#endif
                    if(IsCandidate(op)) { CandidateFailure(new IdentityException(e.Message)); }
                    else Publish(state.Recovery ? "recovery" : "error",
                        e.Message == "sync_workspace_binding_mismatch" ? "此资料库已经绑定其他账户或密钥，请使用原账户。" :
                        e.Message == "sync_conflict_stale" ? "版本已变化，请重新同步后比较。" :
                        state.Recovery ? "无法核对恢复文件和恢复码，请重新选择或输入。" :
                        "资料核对失败，已保留本机内容。请重新同步。");
                }
                catch (Exception) {
                    if(IsCandidate(op)) CandidateFailure(new IdentityException("storage_unavailable"));
                    else Publish(state.Recovery ? "recovery" : "error", "操作未完成，请检查本机文件和账户配置后重试。");
                }
                finally
                {
                    Frames.Clear(code);
                    var native=identity as INativeAccountIdentity; if(native!=null) native.ClearToken();
                    lock (gate)
                    {
                        active.Dispose(); active = null;
                        due = DateTime.UtcNow.AddSeconds(state.Pending > 0 && Frames.Text(view,"status") == "syncing" ? 1 : 30);
                        if (!stopping && queued != null)
                        {
                            var next = queued; var nextSecret=queuedSecret; queued=null; queuedSecret=null;
                            Start(next,nextSecret);
                        }
                        else { Frames.Clear(queuedSecret); queuedSecret=null; idle.Set(); }
                    }
                }
            });
        }

        void Failure(string op, IdentityException error)
        {
            bool offline = error.Code == "network_unavailable" || error.Code == "timeout" || error.Status >= 500;
            if(error.Code=="reauth_required") { Publish(Initial(),"请重新输入密码核验账户。"); return; }
            if (op == "recover" || state.Recovery)
                Publish("recovery", offline ? "网络暂不可用，恢复尚未完成，请稍后重试。" : "原密钥核对未通过，请检查账户和恢复文件。");
            else if (op == "revoke")
                Publish(Initial(), "未确认撤销成功，请重新核对设备列表和本人身份。");
            else if (!state.Enrolled)
                Publish(state.SignedIn ? "local" : "signedOut", offline ? "登录超时或网络不可用，请重试。" : "未能验证原账户或授权此设备，请重新登录。");
            else if (error.Status == 401 || error.Status == 403)
            {
                state.Blocked = DateTime.UtcNow.Ticks >= state.Expires ? "expired" : "revoked";
                try { vault.SaveState(state); } catch (Exception) { Publish("error","无法保存登录状态。"); return; }
                Publish(state.Blocked, "授权已失效或被撤销。已停止自动同步，请重新登录。");
            }
            else Publish(offline ? "offline" : "error", offline ? "连接中断，联网后会继续核对待同步内容。" : "服务未确认本轮同步，请稍后重试。");
        }

        DataClient Data(string account) { return new DataClient(home,dataRoot,account); }

        static string StateAccount(AccountState value)
        {
            return value.Login!=null ? value.Login.AccountId : value.Device!=null ? value.Device.AccountId : null;
        }

        static bool IsCandidate(string op) { return op=="detect" || op=="nativeLogin" || op=="nativeRegister" || op=="forgot"; }

        void ResetCandidate()
        {
            candidate=null; candidateIdentity=null; capabilities=new Map();
            candidateState="idle"; candidateError=candidateIssue=""; candidatePending=0;
        }

        void CandidateFailure(IdentityException error)
        {
            if(candidateState=="idle") return;
            bool registering=candidateState=="registering";
            candidateState="error";
            candidateIssue="";
            if(registering && (error.Code=="timeout" || error.Code=="network_unavailable" ||
                error.Code=="response_invalid" || error.Status==504 || error.Status==408))
            {
                candidateIssue="unknown";
                candidateError="暂时无法确认注册结果。请先尝试登录，避免重复注册。";
                Publish(Initial(),"");
                return;
            }
            if(error.Status==503 || error.Code=="server_busy")
            {
                candidateIssue="maintenance";
                candidateError="服务器正在维护或繁忙，请稍后重新检测。";
                Publish(Initial(),"");
                return;
            }
            switch(error.Code)
            {
                case "tls_untrusted": candidateError="无法验证服务器证书，请核对域名和系统时间。"; break;
                case "endpoint_invalid": candidateError="请输入有效的 HTTPS 服务器地址。"; break;
                case "configuration_invalid": case "redirect_rejected": candidateError="不支持此服务器，请核对地址和版本。"; break;
                case "timeout": case "network_unavailable": candidateError="网络暂不可用，请重新检测。"; break;
                case "limit_reached": candidateError="尝试过多，请等待 10 分钟再试。"; break;
                case "username_taken": candidateIssue="username"; candidateError="用户名已被使用，换一个或直接登录。"; break;
                case "email_taken": case "email_already_verified":
                    candidateIssue="email"; candidateError="邮箱已被使用，请更换邮箱或直接登录。"; break;
                case "invalid_request": candidateError="请核对填写的信息后重试。"; break;
                case "unauthorized": candidateIssue="credentials"; candidateError="用户名或密码不正确，请核对后重试。"; break;
                case "forbidden": candidateError="服务器拒绝该操作，请联系管理员。"; break;
                case "pending_confirmation": candidateError="原站还有待发资料，请确认处理后再切换。"; break;
                default: candidateError="操作未完成，请检查服务器与本机资料后重试。"; break;
            }
            Publish(Initial(),"");
        }

        int Pending()
        {
            string account=StateAccount(state);
            if(account==null || state.Scope==0) return 0;
            var kinds=new List<int>();
            foreach(int kind in Transfer.Kinds) if(Transfer.Includes(state.Scope,kind)) kinds.Add(kind);
            var request=new Map{{"op","pending_count"},{"kinds",kinds}};
            return checked((int)Frames.Number(Data(account).Call(request,null),"pending"));
        }

        void Detect(Map request,CancellationToken cancel)
        {
            candidate=null; candidateIdentity=null; capabilities=new Map(); candidatePending=0;
            candidate=AccountConfig.Native(Frames.Text(request,"server"));
            candidateIdentity=nativeFactory(candidate);
            capabilities=candidateIdentity.Detect(cancel);
            candidatePending=Pending();
            cancel.ThrowIfCancellationRequested();
            candidateState="detected";
            Publish(Initial(),"");
        }

        void RequireCandidate(Map request)
        {
            if(candidate==null || candidateIdentity==null || capabilities.Count==0 ||
                AccountConfig.Native(Frames.Text(request,"server")).Server!=candidate.Server)
                throw new IdentityException("configuration_invalid");
        }

        void NativeSwitch(Map request,byte[] password,CancellationToken cancel)
        {
            RequireCandidate(request);
            var target=candidate;
            var targetIdentity=candidateIdentity;
            string token=targetIdentity.NativeLogin(Frames.Text(request,"login"),password,cancel);
            var login=targetIdentity.Login(token,cancel);
            login.Validate();
            string key=AccountRoutes.Key(target.Server,login.AccountId);
            string oldAccount=StateAccount(state);
            string oldKey=oldAccount!=null && config!=null ? AccountRoutes.Key(config.Server,oldAccount) : "-";
            candidatePending=Pending();
            if(oldKey!="-" && oldKey!=key && candidatePending!=0 && !Frames.Flag(request,"preserve"))
                throw new IdentityException("pending_confirmation");
            string baseKey=routes.BaseKey;
            if(baseKey=="-" && routes.ActiveKey=="-" && oldKey!="-") baseKey=oldKey;
            if(baseKey=="-" && routes.ActiveKey=="-" && !File.Exists(Path.Combine(routes.Root,"account.dat")))
            {
                try
                {
                    var prior= new DataClient(home,routes.Root,login.AccountId).Call(Transfer.Op("preflight"),null);
                    if(prior.ContainsKey("bound") && !Frames.Flag(prior,"bound")) baseKey=key;
                }
                catch(DataFailure error) { if(error.Message!="sync_workspace_binding_mismatch") throw; }
            }
            var nextRoutes=new AccountRoutes(routes.Root,baseKey,key);
            var nextVault=nextRoutes.Vault(key);
            var nextState=nextVault.ReadState();
            // The fixed installation used the base library and vault. Copy only
            // for its authenticated identity and retain its original files.
            var legacy=routes.Vault("-");
            var legacyState=legacy.ReadState();
            bool migrateLegacy=nextState.Server==null && legacyState.Server==target.Server &&
                StateAccount(legacyState)==login.AccountId;
            if(migrateLegacy) nextState=legacyState;
            if ((nextState.Server!=null && nextState.Server!=target.Server) ||
                (nextState.Login!=null && (nextState.Login.AccountId!=login.AccountId || nextState.Login.SubjectFingerprint!=login.SubjectFingerprint)) ||
                (nextState.Device!=null && (nextState.Device.AccountId!=login.AccountId || nextState.Device.SubjectFingerprint!=login.SubjectFingerprint)))
                throw new DataFailure("sync_workspace_binding_mismatch");
            string nextDataRoot=nextRoutes.DataRoot(key);
            new DataClient(home,nextDataRoot,login.AccountId).Call(Transfer.Op("preflight"),null);
            cancel.ThrowIfCancellationRequested();
            if(migrateLegacy)
            {
                byte[] previous=legacy.Material();
                try { if(previous!=null) nextVault.KeepMaterial(previous); }
                finally { Frames.Clear(previous); }
            }
            // New local edits can arrive during authentication. A second
            // read observes the latest queued work before the commit.
            candidatePending=Pending();
            if(oldKey!="-" && oldKey!=key && candidatePending!=0 && !Frames.Flag(request,"preserve"))
                throw new IdentityException("pending_confirmation");
            nextState.Server=target.Server; nextState.Login=login; nextState.SignedIn=true;
            nextState.Checked=null; nextState.Blocked=null;
            lock(gate)
            {
                cancel.ThrowIfCancellationRequested();
                nextVault.SaveState(nextState);
                if(routes.ActiveKey!=key || routes.BaseKey!=baseKey) nextRoutes.Commit();
                // No further failing IO before publishing the already committed route.
                routes=nextRoutes; vault=nextVault; state=nextState; dataRoot=nextDataRoot;
                config=target; identity=targetIdentity;
                recentToken=token; recentDeadline=DateTime.UtcNow.AddMinutes(3);
                devices=new List<Map>(); conflict=null; copies=new List<Map>();
                ResetCandidate();
                Publish(Initial(),"登录成功。");
            }
            if(state.Scope!=0)
            {
                try { PrepareNative(null,cancel,false); Login(state.Scope,cancel); Execute("sync",Transfer.Op("sync"),null,cancel); }
                catch(IdentityException e) { Failure("login",e); }
                catch(DataFailure) { Publish("error","登录成功，请重新同步。"); }
            }
        }

        void PrepareNative(byte[] password,CancellationToken cancel,bool fresh)
        {
            if(!ActiveNative) return;
            var native=(INativeAccountIdentity)identity;
            string token;
            if(!fresh && recentToken!=null && DateTime.UtcNow<recentDeadline)
            {
                token=recentToken; recentToken=null;
            }
            else
            {
                if(password==null || password.Length==0) throw new IdentityException("reauth_required");
                token=native.NativeLogin(state.Login.DisplayName,password,cancel);
                var login=native.Login(token,cancel);
                if(login.AccountId!=state.Login.AccountId || login.SubjectFingerprint!=state.Login.SubjectFingerprint)
                    throw new IdentityException("identity_mismatch");
            }
            native.PrepareToken(token);
        }

        void Login(int scope, CancellationToken cancel)
        {
            string token = identity.AcquireAccessToken(cancel, false);
            var login = identity.Login(token, cancel);
            cancel.ThrowIfCancellationRequested();
            if ((state.SignedIn && (state.Login.AccountId != login.AccountId ||
                state.Login.SubjectFingerprint != login.SubjectFingerprint)) ||
                (state.Device != null && (state.Device.AccountId != login.AccountId ||
                state.Device.SubjectFingerprint != login.SubjectFingerprint)))
                throw new DataFailure("sync_workspace_binding_mismatch");
            Data(login.AccountId).Call(Transfer.Op("preflight"), null);
            cancel.ThrowIfCancellationRequested();
            if (scope != 0)
            {
                if (state.Device == null)
                {
                    state.Device = InstallationIdentity.Create(login.AccountId, login.SubjectFingerprint, "Windows");
                    state.Server = config.Server;
                    vault.SaveState(state);
                }
                SessionIdentity session = null;
                try { session = identity.Session(state.Device, cancel); }
                catch (IdentityException e) { if (e.Status != 401) throw; }
                if (session == null && state.Expires > 0)
                {
                    // A successful previous enrollment and a fresh account
                    // authentication distinguish revocation from a lost first
                    // enrollment response. Persist the replacement before the
                    // request, so a restart cannot generate extra identities.
                    var previous = state.Device.DeviceId;
                    var replacement = InstallationIdentity.Create(login.AccountId, login.SubjectFingerprint, "Windows");
                    if (state.ReplacedDevices == null) state.ReplacedDevices = new List<string>();
                    if (!state.ReplacedDevices.Contains(previous)) state.ReplacedDevices.Add(previous);
                    state.Device = replacement;
                    state.Expires = 0;
                    state.Enrolled = false;
                    state.Server = config.Server;
                    vault.SaveState(state);
                }
                if (session == null) session = identity.Enroll(login, state.Device, token, cancel);
                state.Expires = session.ExpiresAt.UtcDateTime.Ticks;
            }
            cancel.ThrowIfCancellationRequested();
            state.Server = config.Server; state.SignedIn = true; state.Login = login;
            state.Scope = scope; state.Enrolled = scope != 0; state.Blocked = null;
            state.Checked = null;
            vault.SaveState(state);
            Publish(scope == 0 ? "local" : "syncing", scope == 0 ? "仅登录，资料保存在本机。" : "正在核对同步范围…");
        }

        void Devices(CancellationToken cancel)
        {
            var current = new List<Map>();
            foreach (var d in identity.Devices(state.Device, cancel))
                current.Add(new Map { {"id",d.Id}, {"name",d.Name}, {"self",d.Id == state.Device.DeviceId},
                    {"revoked",d.RevokedAt.HasValue}, {"owner",d.Role == "owner"},
                    {"expires",d.ExpiresAt.LocalDateTime.ToString("yyyy-MM-dd HH:mm")} });
            devices = current;
        }

        void Execute(string op, Map request, byte[] code, CancellationToken cancel)
        {
            if(request.ContainsKey("activeServer") || request.ContainsKey("activeAccount"))
            {
                if(Frames.Text(request,"activeServer")!=(config==null?"":config.Server) ||
                    Frames.Text(request,"activeAccount")!=(state.SignedIn?state.Login.AccountId:""))
                { Publish(Initial(),"账户已更换，请重新核对后再操作。"); return; }
            }
            if(op=="detect") { Detect(request,cancel); return; }
            if(op=="nativeLogin") { NativeSwitch(request,code,cancel); return; }
            if(op=="nativeRegister" || op=="forgot")
            {
                RequireCandidate(request);
                if(op=="nativeRegister")
                {
                    if(!Frames.Flag(capabilities,"registration_open"))throw new IdentityException("forbidden");
                    candidateIdentity.NativeRegister(Frames.Text(request,"username"),Frames.Text(request,"email"),code,cancel);
                    candidateState="registered";
                }
                else { candidateIdentity.Forgot(Frames.Text(request,"login"),cancel); candidateState="resetSent"; }
                Publish(Initial(),""); return;
            }
            if(op=="switchSync") op="sync";
            if (op == "logout")
            {
                state.SignedIn = state.Enrolled = false;
                recentToken=null;
                if(!ActiveNative) { state.Login=null; state.Scope=0; }
                state.Checked = state.Blocked = null;
                devices = new List<Map>(); conflict = null; copies = new List<Map>();
                vault.SaveState(state);
                Publish("signedOut", "已退出，本机资料和待同步修改已保留。"); return;
            }
            if (op == "center")
            {
                Process.Start(new ProcessStartInfo(config.UserCenter) { UseShellExecute = true }); return;
            }
            if (op == "login")
            {
                int selected = Frames.Flag(request,"only") ? 0 : Transfer.Selection(request);
                if (selected == 0 && !Frames.Flag(request,"only")) throw new InvalidDataException();
                Login(selected, cancel);
            }
            else if (!String.IsNullOrEmpty(state.Blocked)) { Publish(Initial(),"请重新登录。"); return; }
            else if (op == "scopes")
            {
                int selected = Transfer.Selection(request);
                if (selected != 0 && !state.Enrolled) { PrepareNative(code,cancel,false); Login(selected, cancel); }
                else
                {
                    state.Scope = selected;
                    state.Checked = null;
                    conflict = null; copies = new List<Map>();
                    vault.SaveState(state);
                }
            }
            else if (op != "auto" && op != "sync" && op != "devices" && op != "revoke" &&
                op != "resolve" && op != "assign" && op != "recover") throw new InvalidDataException();
            if (!state.Enrolled) { Publish("local","仅登录，开启同步后可管理设备。"); return; }
            if (op == "devices" || op == "revoke")
            {
                if (op == "revoke")
                {
                    string id = Frames.Text(request,"id");
                    if (!devices.Exists(d => Frames.Text(d,"id") == id && !Frames.Flag(d,"self") &&
                        !Frames.Flag(d,"revoked") && !Frames.Flag(d,"owner"))) throw new InvalidDataException();
                    PrepareNative(code,cancel,true);
                    try { identity.Revoke(state.Device, id, cancel); }
                    catch (IdentityException)
                    {
                        Devices(cancel);
                        if (!devices.Exists(d => Frames.Text(d,"id") == id && Frames.Flag(d,"revoked"))) throw;
                    }
                }
                Devices(cancel);
                Publish(Initial(), op == "devices" ? "" : "已核对设备列表。"); return;
            }
            if (state.Scope == 0) { Publish("local","已停止同步。两端已有资料均保留。"); return; }
            if (state.Recovery && op != "recover" && op != "sync" && op != "login")
            { Publish("recovery","需要原密钥才能继续。"); return; }

            var session = identity.Session(state.Device, cancel);
            state.Expires = session.ExpiresAt.UtcDateTime.Ticks;
            var data = Data(state.Login.AccountId);
            byte[] material = null;
            try
            {
                material = GetMaterial(data, op, request, code, cancel);
                if (material == null) return;
                cancel.ThrowIfCancellationRequested();
                data.Call(Transfer.Op("bind"), material);
                vault.KeepMaterial(material);
                state.Recovery = false;
                if (op == "login" || op == "scopes" || devices.Count == 0) Devices(cancel);
                if (op == "assign") Assign(data, request, material);
                if (op == "resolve") Resolve(data, request, material, cancel);
                var transfer = new Transfer(state.Device.DeviceId,
                    (command, body) => data.Call(command, material, body),
                    (path, body) => Send(path, body, cancel),
                    cancel, (count, max) => {
                        done = count; total = max;
                        if (op != "auto" || (max > 0 && conflict == null)) Publish("syncing","正在同步已开启的资料…");
                    }, state.ReplacedDevices);
                transfer.Run(state.Scope);
                cancel.ThrowIfCancellationRequested();
                Refresh(data, material);
                if (state.Pending == 0 && conflict == null)
                    state.Checked = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss");
                vault.SaveState(state);
                if(candidate!=null) candidatePending=Pending();
                Publish(Initial(), conflict == null ? "" : "两个版本均已保留，请确认要使用的内容。");
            }
            finally { Frames.Clear(material); }
        }

        HttpReply Send(string path, byte[] body, CancellationToken cancel)
        {
            return identity.Request(body == null ? "GET" : "POST", path, state.Device.DeviceToken,
                body, body == null ? null : "application/json", 8 * 1024 * 1024, cancel);
        }

        byte[] GetMaterial(DataClient data, string op, Map request, byte[] code, CancellationToken cancel)
        {
            if (op == "recover")
            {
                if (!state.Recovery || code == null || code.Length != 43) throw new InvalidDataException();
                string path = Frames.Text(request, "path");
                if (!Path.IsPathRooted(path) || path.StartsWith(@"\\", StringComparison.Ordinal)) throw new InvalidDataException();
                byte[] package;
                using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
                    package = IdentityWire.ReadBounded(file, 16384);
                byte[] original = data.Recover(code, package);
                Frames.Clear(code);
                try { return identity.ImportMaterial(state.Device, original, cancel); }
                finally { Frames.Clear(original); }
            }
            var existing = vault.Material();
            if (existing != null && !state.Recovery) return existing;
            try
            {
                try { return identity.EnableMaterial(state.Device, cancel); }
                catch (IdentityException e)
                {
                    if (e.Code != "console_key_required" && e.Code != "key_descriptor_legacy") throw;
                    if (existing != null) return identity.ImportMaterial(state.Device, existing, cancel);
                    state.Recovery = true;
                    vault.SaveState(state);
                    Publish("recovery","此账户需要原密钥。可稍后恢复并继续本机输入。");
                    return null;
                }
            }
            finally { Frames.Clear(existing); }
        }

        void Assign(DataClient data, Map request, byte[] material)
        {
            var copy = copies.Find(c => Frames.Text(c,"id") == Frames.Text(request,"id"));
            if (copy == null || !Transfer.Includes(state.Scope,3)) throw new InvalidDataException();
            data.Call(new Map { {"op","repair_snippet"}, {"id",copy["id"]}, {"rev",copy["rev"]},
                {"code",request["code"]} }, material);
        }
        void Resolve(DataClient data, Map request, byte[] material, CancellationToken cancel)
        {
            if (conflict == null) throw new DataFailure("sync_conflict_stale");
            int kind = Convert.ToInt32(conflict["kind"]);
            if (!Transfer.Includes(state.Scope,kind)) throw new InvalidDataException();
            var recheck = new Transfer(state.Device.DeviceId,
                (cmd, body) => data.Call(cmd, material, body), (path, body) => Send(path, body, cancel),
                cancel, delegate { });
            foreach (var row in Frames.Rows(data.Call(Transfer.Op("status"),material),"kinds"))
                if (Frames.Number(row,"kind") == kind) recheck.Pull(kind, Frames.Number(row,"cursor"));
            Refresh(data, material);
            if (conflict == null || Frames.Text(conflict,"id") != Frames.Text(request,"id") ||
                Frames.Text(conflict,"version") != Frames.Text(request,"version"))
            {
                throw new DataFailure("sync_conflict_stale");
            }
            cancel.ThrowIfCancellationRequested();
            var cmdResolve = Transfer.Op("resolve", kind);
            cmdResolve["id"] = conflict["id"];
            cmdResolve["version"] = Convert.ToInt64(conflict["version"]);
            cmdResolve["choice"] = request["choice"];
            data.Call(cmdResolve, material);
            Refresh(data, material);
        }

        void Refresh(DataClient data, byte[] material)
        {
            var status = data.Call(Transfer.Op("status"),material);
            int pending = 0;
            Map next = null;
            foreach (var row in Frames.Rows(status,"kinds"))
            {
                int kind = Convert.ToInt32(row["kind"]);
                if (!Transfer.Includes(state.Scope,kind)) continue;
                pending += Convert.ToInt32(row["pending"]);
                if (Frames.Number(row,"conflicts") == 0 || next != null) continue;
                foreach (var pair in Frames.Rows(data.Call(Transfer.Op("conflicts",kind),material),"rows"))
                {
                    Map local = pair["local"] as Map, remote = pair["remote"] as Map;
                    Map left = local == null ? null : local["content"] as Map;
                    Map right = remote == null ? null : remote["content"] as Map;
                    string source = Frames.Text(pair,"remote_device_id");
                    var from = devices.Find(d => Frames.Text(d,"id") == source);
                    next = new Map {
                        {"id",pair["id"]}, {"version",Frames.Text(pair,"version")}, {"kind",kind},
                        {"local",Frames.Text(left,"text")}, {"remote",Frames.Text(right,"text")},
                        {"localDeleted",local == null || Frames.Flag(local,"deleted")},
                        {"remoteDeleted",remote == null || Frames.Flag(remote,"deleted")},
                        {"code",Frames.Text(left ?? right,"code")}, {"device",from == null ? source : from["name"]},
                        {"localTime","本机版本 " + Frames.Text(pair,"local_revision")},
                        {"remoteTime","云端版本 " + Frames.Text(pair,"remote_revision")}
                    };
                    break;
                }
                if (next == null) throw new InvalidDataException();
            }
            var remaining = new List<Map>();
            if (Transfer.Includes(state.Scope,3))
                remaining.AddRange(Frames.Rows(data.Call(Transfer.Op("copies"),material),"rows"));
            copies = remaining; conflict = next; state.Pending = pending;
        }

        public void Dispose()
        {
            lock (gate) { stopping = true; if (active != null) active.Cancel(); }
            if (idle.WaitOne(5000)) idle.Dispose();
        }
    }
}
