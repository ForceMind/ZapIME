// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Cache;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;

namespace ZapIMEAccount
{
    internal sealed class IdentityException : Exception
    {
        public readonly string Code;
        public readonly int Status;

        internal IdentityException(string code, int status = 0) : base(code)
        {
            Code = code;
            Status = status;
        }
    }

    internal sealed class AccountConfig
    {
        public string Server { get; private set; }
        public string Issuer { get; private set; }
        public string Audience { get; private set; }
        public string ClientId { get; private set; }
        public string AuthorizationEndpoint { get; private set; }
        public string TokenEndpoint { get; private set; }
        public string UserCenter { get; private set; }

        internal static AccountConfig Native(string server)
        {
            Uri uri = IdentityWire.Https(server.Trim(), false);
            string origin = uri.GetLeftPart(UriPartial.Authority);
            if (uri.AbsolutePath != "/" || !(server.Trim().Equals(origin, StringComparison.OrdinalIgnoreCase) ||
                server.Trim().Equals(origin + "/", StringComparison.OrdinalIgnoreCase) ||
                server.Trim().Equals(origin + ":443", StringComparison.OrdinalIgnoreCase) ||
                server.Trim().Equals(origin + ":443/", StringComparison.OrdinalIgnoreCase)))
                throw new IdentityException("endpoint_invalid");
            return new AccountConfig { Server=origin, Issuer=origin+"/account", Audience=origin,
                ClientId="zapime-native", AuthorizationEndpoint=origin+"/console/auth/authorize",
                TokenEndpoint=origin+"/console/auth/token", UserCenter=origin+"/console/" };
        }

        internal static AccountConfig Load(string path)
        {
            try
            {
                using (var stream = File.OpenRead(path))
                    return Parse(IdentityWire.ReadBounded(stream, 8192));
            }
            catch (FileNotFoundException) { throw new IdentityException("configuration_missing"); }
            catch (DirectoryNotFoundException) { throw new IdentityException("configuration_missing"); }
            catch (IOException) { throw new IdentityException("configuration_invalid"); }
            catch (UnauthorizedAccessException) { throw new IdentityException("configuration_invalid"); }
            catch (IdentityException) { throw new IdentityException("configuration_invalid"); }
        }

        internal static AccountConfig Parse(byte[] bytes)
        {
            try
            {
                var data = IdentityWire.Json(bytes, 8192);
                if (data.Count != 7) throw new IdentityException("configuration_invalid");
                var config = new AccountConfig
                {
                    Server = IdentityWire.Text(data, "server"),
                    Issuer = IdentityWire.Text(data, "issuer"),
                    Audience = IdentityWire.Text(data, "audience"),
                    ClientId = IdentityWire.Text(data, "client_id"),
                    AuthorizationEndpoint = IdentityWire.Text(data, "authorization_endpoint"),
                    TokenEndpoint = IdentityWire.Text(data, "token_endpoint"),
                    UserCenter = IdentityWire.Text(data, "user_center")
                };
                Uri server = IdentityWire.Https(config.Server, false);
                Uri center = IdentityWire.Https(config.UserCenter, false);
                IdentityWire.Https(config.Issuer, false);
                IdentityWire.Https(config.Audience, false);
                IdentityWire.Https(config.AuthorizationEndpoint, false);
                IdentityWire.Https(config.TokenEndpoint, false);
                if (server.AbsolutePath != "/" || !IdentityWire.SameOrigin(server, center) ||
                    !IdentityWire.Visible(config.ClientId, 255))
                    throw new IdentityException("configuration_invalid");
                config.Server = server.GetLeftPart(UriPartial.Authority);
                if (config.ClientId == "zapime-native" &&
                    (config.Issuer != config.Server + "/account" ||
                     config.Audience != config.Server ||
                     config.AuthorizationEndpoint != config.Server + "/console/auth/authorize" ||
                     config.TokenEndpoint != config.Server + "/console/auth/token" ||
                     config.UserCenter != config.Server + "/console/"))
                    throw new IdentityException("configuration_invalid");
                return config;
            }
            catch (IdentityException) { throw new IdentityException("configuration_invalid"); }
        }
    }

    internal sealed class LoginIdentity
    {
        public string AccountId { get; set; }
        public string SubjectFingerprint { get; set; }
        public string DisplayName { get; set; }

        internal void Validate()
        {
            if (!IdentityWire.ValidUuid(AccountId) || !IdentityWire.ValidFingerprint(SubjectFingerprint) ||
                (DisplayName != null && !Regex.IsMatch(DisplayName, @"\A[a-z0-9][a-z0-9._-]{2,63}\z")))
                throw new IdentityException("identity_mismatch");
        }
    }

    // Serialize only inside the host's current-user DPAPI state. Persist once
    // before enrollment so a lost response never creates another device.
    internal sealed class InstallationIdentity
    {
        public string AccountId { get; set; }
        public string SubjectFingerprint { get; set; }
        public string DeviceId { get; set; }
        public string Name { get; set; }
        public string DeviceToken { get; set; }
        public string PrivateKey { get; set; }

        internal static InstallationIdentity Create(string accountId, string subjectFingerprint, string name)
        {
            var login = new LoginIdentity { AccountId = accountId, SubjectFingerprint = subjectFingerprint };
            login.Validate();
            if (!IdentityWire.ValidName(name)) throw new IdentityException("invalid_device_name");
            byte[] blob = null;
            try
            {
                var parameters = new CngKeyCreationParameters
                {
                    ExportPolicy = CngExportPolicies.AllowPlaintextExport,
                    KeyUsage = CngKeyUsages.Signing
                };
                using (var key = CngKey.Create(CngAlgorithm.ECDsaP256, null, parameters))
                    blob = key.Export(CngKeyBlobFormat.EccPrivateBlob);
                return new InstallationIdentity
                {
                    AccountId = accountId,
                    SubjectFingerprint = subjectFingerprint,
                    DeviceId = Guid.NewGuid().ToString("D"),
                    Name = name,
                    DeviceToken = "zap1_" + IdentityWire.RandomToken(),
                    PrivateKey = Convert.ToBase64String(blob)
                };
            }
            catch (CryptographicException) { throw new IdentityException("installation_key_unavailable"); }
            finally { if (blob != null) Array.Clear(blob, 0, blob.Length); }
        }

        internal void Validate()
        {
            new LoginIdentity { AccountId = AccountId, SubjectFingerprint = SubjectFingerprint }.Validate();
            if (!IdentityWire.ValidUuid(DeviceId) || !IdentityWire.ValidDeviceToken(DeviceToken) ||
                !IdentityWire.ValidName(Name) || String.IsNullOrEmpty(PrivateKey) || PrivateKey.Length != 140)
                throw new IdentityException("identity_mismatch");
        }
    }

    internal sealed class SessionIdentity
    {
        public string AccountId { get; set; }
        public string DeviceId { get; set; }
        public string Role { get; set; }
        public DateTimeOffset ExpiresAt { get; set; }
    }

    internal sealed class DeviceIdentity
    {
        public string Id { get; set; }
        public string Name { get; set; }
        public string Role { get; set; }
        public DateTimeOffset ExpiresAt { get; set; }
        public DateTimeOffset? RevokedAt { get; set; }
    }

    internal sealed class HttpReply
    {
        public readonly int Status;
        public readonly byte[] Body;
        public readonly string ContentType;

        internal HttpReply(int status, byte[] body, string contentType)
        {
            Status = status;
            Body = body;
            ContentType = contentType;
        }
    }

    internal static class IdentityWire
    {
        internal static readonly Encoding Utf8 = new UTF8Encoding(false, true);
        private static readonly Regex UuidPattern = new Regex(@"\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\z", RegexOptions.CultureInvariant);
        private static readonly Regex HashPattern = new Regex(@"\A[0-9a-f]{64}\z", RegexOptions.CultureInvariant);
        private static readonly Regex TokenPattern = new Regex(@"\A[A-Za-z0-9_-]+\z", RegexOptions.CultureInvariant);
        private static readonly Regex TimestampPattern = new Regex(@"\A[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(?:\.[0-9]{1,9})?(?:Z|[+-][0-9]{2}:[0-9]{2})\z", RegexOptions.CultureInvariant);

        internal static bool ValidUuid(string value)
        {
            return value != null && UuidPattern.IsMatch(value) && value != "00000000-0000-0000-0000-000000000000";
        }

        internal static bool ValidFingerprint(string value)
        {
            return value != null && HashPattern.IsMatch(value);
        }

        internal static bool Visible(string value, int maxLength)
        {
            if (String.IsNullOrEmpty(value) || value.Length > maxLength) return false;
            foreach (char c in value) if (c < '!' || c > '~') return false;
            return true;
        }

        internal static bool ValidName(string value)
        {
            if (String.IsNullOrWhiteSpace(value) || value.Length > 128) return false;
            foreach (char c in value) if (c < 32 || c == 127) return false;
            try { return Utf8.GetByteCount(value) <= 128; }
            catch (EncoderFallbackException) { return false; }
        }

        internal static bool ValidDeviceToken(string token)
        {
            if (token == null || token.Length != 48 || !token.StartsWith("zap1_", StringComparison.Ordinal)) return false;
            string payload = token.Substring(5);
            if (!TokenPattern.IsMatch(payload)) return false;
            byte[] raw = Convert.FromBase64String(payload.Replace('-', '+').Replace('_', '/') + "=");
            try { return raw.Length == 32 && Base64Url(raw) == payload; }
            finally { Array.Clear(raw, 0, raw.Length); }
        }

        internal static bool ValidAccessToken(string token)
        {
            if (!Visible(token, 16384)) return false;
            string[] parts = token.Split('.');
            return parts.Length == 3 && TokenPattern.IsMatch(parts[0]) &&
                TokenPattern.IsMatch(parts[1]) && TokenPattern.IsMatch(parts[2]);
        }

        internal static Uri Https(string value, bool query)
        {
            Uri uri;
            if (!Visible(value, 2048) || value.IndexOf('\\') != -1 ||
                !Uri.TryCreate(value, UriKind.Absolute, out uri) || uri.Scheme != Uri.UriSchemeHttps ||
                String.IsNullOrEmpty(uri.Host) || uri.UserInfo.Length != 0 || value.Contains("#") ||
                (!query && value.Contains("?"))) throw new IdentityException("endpoint_invalid");
            return uri;
        }

        internal static bool SameOrigin(Uri a, Uri b)
        {
            return a.Scheme == b.Scheme && a.IdnHost == b.IdnHost && a.Port == b.Port;
        }

        internal static byte[] ReadBounded(Stream stream, int maximum)
        {
            var bytes = new byte[8192];
            using (var output = new MemoryStream())
            {
                try
                {
                    while (true)
                    {
                        int count = stream.Read(bytes, 0, Math.Min(bytes.Length, maximum + 1 - (int)output.Length));
                        if (count == 0) return output.ToArray();
                        output.Write(bytes, 0, count);
                        if (output.Length > maximum) throw new IdentityException("response_too_large");
                    }
                }
                finally
                {
                    Array.Clear(bytes, 0, bytes.Length);
                    Array.Clear(output.GetBuffer(), 0, (int)output.Length);
                }
            }
        }

        internal static Dictionary<string, object> Json(byte[] bytes, int maximum)
        {
            try
            {
                if (bytes == null || bytes.Length == 0 || bytes.Length > maximum) throw new IdentityException("response_invalid");
                var parsed = new JavaScriptSerializer { MaxJsonLength = maximum, RecursionLimit = 16 }.DeserializeObject(Utf8.GetString(bytes))
                    as Dictionary<string, object>;
                if (parsed == null) throw new IdentityException("response_invalid");
                return parsed;
            }
            catch (ArgumentException) { throw new IdentityException("response_invalid"); }
            catch (InvalidOperationException) { throw new IdentityException("response_invalid"); }
        }

        internal static string Text(Dictionary<string, object> data, string key)
        {
            object value;
            if (!data.TryGetValue(key, out value) || !(value is string)) throw new IdentityException("response_invalid");
            return (string)value;
        }

        internal static void ProtocolOne(Dictionary<string, object> data)
        {
            object value;
            if (!data.TryGetValue("protocol", out value) || !(value is int) || (int)value != 1)
                throw new IdentityException("response_invalid");
        }

        internal static DateTimeOffset Timestamp(string value)
        {
            DateTimeOffset result;
            if (value.Length > 40 || !TimestampPattern.IsMatch(value) ||
                !DateTimeOffset.TryParse(value, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out result))
                throw new IdentityException("response_invalid");
            return result.ToUniversalTime();
        }

        internal static string RandomToken()
        {
            byte[] raw = new byte[32];
            try { using (var rng = new RNGCryptoServiceProvider()) rng.GetBytes(raw); return Base64Url(raw); }
            finally { Array.Clear(raw, 0, raw.Length); }
        }

        internal static byte[] Hash(byte[] value)
        {
            using (var sha = SHA256.Create()) return sha.ComputeHash(value);
        }

        internal static string Base64Url(byte[] raw)
        {
            return Convert.ToBase64String(raw).TrimEnd('=').Replace('+', '-').Replace('/', '_');
        }

        internal static string Hex(byte[] bytes)
        {
            return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant();
        }

        internal static byte[] FieldHash(params byte[][] fields)
        {
            using (var buffer = new MemoryStream())
            {
                foreach (byte[] field in fields)
                {
                    int length = field.Length;
                    buffer.WriteByte((byte)(length >> 24));
                    buffer.WriteByte((byte)(length >> 16));
                    buffer.WriteByte((byte)(length >> 8));
                    buffer.WriteByte((byte)length);
                    buffer.Write(field, 0, length);
                }
                return Hash(buffer.ToArray());
            }
        }

        internal static bool Equal(byte[] a, byte[] b)
        {
            if (a.Length != b.Length) return false;
            int different = 0;
            for (int i = 0; i < a.Length; i++) different |= a[i] ^ b[i];
            return different == 0;
        }

        internal static byte[] PublicKeySpki(CngKey key)
        {
            byte[] blob = key.Export(CngKeyBlobFormat.EccPublicBlob);
            if (blob.Length != 72 || BitConverter.ToUInt32(blob, 0) != 0x31534345 || BitConverter.ToUInt32(blob, 4) != 32)
                throw new IdentityException("installation_key_unavailable");
            // SubjectPublicKeyInfo: id-ecPublicKey, prime256v1, uncompressed point.
            byte[] prefix = { 0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
                0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04 };
            byte[] der = new byte[prefix.Length + 64];
            Buffer.BlockCopy(prefix, 0, der, 0, prefix.Length);
            Buffer.BlockCopy(blob, 8, der, prefix.Length, 64);
            return der;
        }

        private static void WriteDerInteger(Stream target, byte[] value, int start)
        {
            int end = start + 32;
            while (start + 1 < end && value[start] == 0) start++;
            bool leadingZero = (value[start] & 0x80) != 0;
            target.WriteByte(0x02);
            target.WriteByte((byte)(end - start + (leadingZero ? 1 : 0)));
            if (leadingZero) target.WriteByte(0);
            target.Write(value, start, end - start);
        }

        internal static byte[] DerSignature(byte[] signature)
        {
            if (signature.Length != 64) throw new IdentityException("installation_key_unavailable");
            using (var stream = new MemoryStream())
            {
                stream.WriteByte(0x30);
                stream.WriteByte(0);
                WriteDerInteger(stream, signature, 0);
                WriteDerInteger(stream, signature, 32);
                byte[] der = stream.ToArray();
                der[1] = (byte)(der.Length - 2);
                return der;
            }
        }

        internal static void ValidateMaterial(string account, byte[] material)
        {
            byte[] magic = { (byte)'Z', (byte)'S', (byte)'K', (byte)'M', 0, 0, 0, 1 };
            if (!ValidUuid(account) || material == null || material.Length != 72)
                throw new IdentityException("material_invalid");
            for (int i = 0; i < magic.Length; i++)
                if (material[i] != magic[i]) throw new IdentityException("material_invalid");
            if (BitConverter.ToString(material, 8, 16).Replace("-", "").ToLowerInvariant() != account.Replace("-", ""))
                throw new IdentityException("material_invalid");
            bool any = false;
            for (int i = 24; i < 40; i++) any |= material[i] != 0;
            if (!any) throw new IdentityException("material_invalid");
        }
    }

    internal interface IAccountIdentity
    {
        bool Reopen();
        string AcquireAccessToken(CancellationToken cancel, bool freshAuthentication);
        HttpReply Request(string method, string path, string deviceToken, byte[] body, string contentType,
            int maxResponseBytes, CancellationToken cancel);
        LoginIdentity Login(string accessToken, CancellationToken cancel);
        SessionIdentity Enroll(LoginIdentity login, InstallationIdentity installation, string accessToken, CancellationToken cancel);
        SessionIdentity Session(InstallationIdentity installation, CancellationToken cancel);
        byte[] EnableMaterial(InstallationIdentity installation, CancellationToken cancel);
        byte[] ImportMaterial(InstallationIdentity installation, byte[] material, CancellationToken cancel);
        DeviceIdentity[] Devices(InstallationIdentity installation, CancellationToken cancel);
        void Revoke(InstallationIdentity installation, string targetDeviceId, CancellationToken cancel);
    }

    internal interface INativeAccountIdentity : IAccountIdentity
    {
        Dictionary<string,object> Detect(CancellationToken cancel);
        string NativeLogin(string user,byte[] password,CancellationToken cancel);
        void NativeRegister(string username,string email,byte[] password,CancellationToken cancel);
        void Forgot(string username,CancellationToken cancel);
        void PrepareToken(string token);
        void ClearToken();
    }

    internal sealed class AccountIdentity : INativeAccountIdentity
    {
        private const int RequestTimeout = 20000;
        private const int BrowserTimeout = 300000;
        private const int MaxBody = 32 * 1024 * 1024;
        private const string CallbackPath = "/callback";
        private readonly AccountConfig config;
        private readonly object browserLock = new object();
        private bool browserActive;
        private Uri browserUrl;
        private CancellationToken browserCancel;
        private Stopwatch browserClock;
        private string preparedToken;

        public Dictionary<string, object> Detect(CancellationToken cancel)
        {
            var reply = Send("GET", new Uri(config.Server + "/console/api/local/native-config"),
                null, null, null, null, 4096, cancel, false, config.Server);
            var capabilities = SuccessfulJson(reply,4096);
            object protocol;
            if (!capabilities.TryGetValue("protocol", out protocol) || !(protocol is int) ||
                (int)protocol != 1 || IdentityWire.Text(capabilities,"origin") != config.Server)
                throw new IdentityException("configuration_invalid");
            foreach (string field in new [] {"registration_open","mail_enabled","oidc_enabled"})
                if (!capabilities.ContainsKey(field) || !(capabilities[field] is bool))
                    throw new IdentityException("configuration_invalid");
            return capabilities;
        }

        public string NativeLogin(string user, byte[] password, CancellationToken cancel)
        {
            if (password == null || password.Length == 0 || password.Length > 512 || !IdentityWire.Visible(user,320))
                throw new IdentityException("invalid_request");
            var token=NativePost("native-login", new { login=user, password=IdentityWire.Utf8.GetString(password) }, cancel);
            string access=IdentityWire.Text(token,"access_token");
            if (!String.Equals(IdentityWire.Text(token,"token_type"),"Bearer",StringComparison.OrdinalIgnoreCase) ||
                !IdentityWire.ValidAccessToken(access) || token.Count != 4)
                throw new IdentityException("token_exchange_failed");
            return access;
        }

        public void NativeRegister(string username, string email, byte[] password, CancellationToken cancel)
        {
            if (password == null || password.Length == 0 || password.Length > 512 || !IdentityWire.Visible(username,64))
                throw new IdentityException("invalid_request");
            var result=NativePost("native-register",new { username=username, email=email, password=IdentityWire.Utf8.GetString(password) },cancel);
            if (!result.ContainsKey("ok") || !Object.Equals(result["ok"],true)) throw new IdentityException("response_invalid");
        }

        public void Forgot(string username, CancellationToken cancel)
        {
            if (!IdentityWire.Visible(username,320)) throw new IdentityException("invalid_request");
            var result=NativePost("forgot", new { login=username }, cancel);
            if (!result.ContainsKey("ok") || !Object.Equals(result["ok"],true)) throw new IdentityException("response_invalid");
        }

        private Dictionary<string,object> NativePost(string path, object value, CancellationToken cancel)
        {
            byte[] body=IdentityWire.Utf8.GetBytes(new JavaScriptSerializer().Serialize(value));
            try { return SuccessfulJson(Send("POST",new Uri(config.Server+"/console/api/local/"+path),
                null,null,body,"application/json",32768,cancel,false,config.Server),32768); }
            finally { Frames.Clear(body); }
        }

        public void PrepareToken(string token) { preparedToken=token; }
        public void ClearToken() { preparedToken=null; }

        internal AccountIdentity(AccountConfig config)
        {
            if (config == null) throw new IdentityException("configuration_missing");
            this.config = config;
        }

        internal static string Form(params string[] fields)
        {
            var result = new StringBuilder();
            for (int i = 0; i < fields.Length; i += 2)
            {
                if (i != 0) result.Append('&');
                result.Append(Uri.EscapeDataString(fields[i]));
                result.Append('=');
                result.Append(Uri.EscapeDataString(fields[i + 1]));
            }
            return result.ToString();
        }

        internal static Uri AuthorizationUri(AccountConfig config, string redirect, string state, string verifier, bool fresh)
        {
            string query = Form("response_type", "code", "client_id", config.ClientId, "redirect_uri", redirect,
                "scope", "openid zapime.device_enrollment", "resource", config.Audience, "state", state,
                "code_challenge_method", "S256", "code_challenge", IdentityWire.Base64Url(IdentityWire.Hash(Encoding.ASCII.GetBytes(verifier))));
            if (fresh) query += "&prompt=login&max_age=0";
            return new Uri(config.AuthorizationEndpoint + "?" + query);
        }

        private static void OpenBrowser(Uri url)
        {
            try
            {
                using (Process process = Process.Start(new ProcessStartInfo(url.AbsoluteUri) { UseShellExecute = true })) { }
            }
            catch (System.ComponentModel.Win32Exception) { throw new IdentityException("browser_unavailable"); }
            catch (InvalidOperationException) { throw new IdentityException("browser_unavailable"); }
        }

        public bool Reopen()
        {
            lock (browserLock)
            {
                if (browserUrl == null || browserCancel.IsCancellationRequested || browserClock.ElapsedMilliseconds >= BrowserTimeout)
                    return false;
                OpenBrowser(browserUrl);
                return true;
            }
        }

        public string AcquireAccessToken(CancellationToken cancel, bool freshAuthentication)
        {
            cancel.ThrowIfCancellationRequested();
            if (preparedToken != null) { string token=preparedToken; preparedToken=null; return token; }
            lock (browserLock)
            {
                if (browserActive) throw new IdentityException("login_in_progress");
                browserActive = true;
            }
            var listener = new TcpListener(IPAddress.Loopback, 0);
            try
            {
                listener.ExclusiveAddressUse = true;
                listener.Start(4);
                int port = ((IPEndPoint)listener.LocalEndpoint).Port;
                string host = "127.0.0.1:" + port.ToString(CultureInfo.InvariantCulture);
                string redirect = "http://" + host + CallbackPath;
                string state = IdentityWire.RandomToken();
                string verifier = IdentityWire.RandomToken();
                var clock = Stopwatch.StartNew();
                lock (browserLock)
                {
                    browserCancel = cancel;
                    browserClock = clock;
                    browserUrl = AuthorizationUri(config, redirect, state, verifier, freshAuthentication);
                    cancel.ThrowIfCancellationRequested();
                    OpenBrowser(browserUrl);
                }
                string code = WaitForCallback(listener, host, state, config.Issuer, clock, cancel);
                lock (browserLock) browserUrl = null;
                listener.Stop();
                cancel.ThrowIfCancellationRequested();
                string form = Form("grant_type", "authorization_code", "code", code,
                    "redirect_uri", redirect, "client_id", config.ClientId, "resource", config.Audience, "code_verifier", verifier);
                byte[] encoded = IdentityWire.Utf8.GetBytes(form);
                try
                {
                    var reply = Send("POST", IdentityWire.Https(config.TokenEndpoint, false), null, null,
                        encoded, "application/x-www-form-urlencoded", 32768, cancel);
                    try
                    {
                        if (reply.Status != 200) throw new IdentityException("token_exchange_failed", reply.Status);
                        var token = IdentityWire.Json(reply.Body, 32768);
                        string access = IdentityWire.Text(token, "access_token");
                        if (!String.Equals(IdentityWire.Text(token, "token_type"), "Bearer", StringComparison.OrdinalIgnoreCase) ||
                            !IdentityWire.ValidAccessToken(access)) throw new IdentityException("token_exchange_failed");
                        cancel.ThrowIfCancellationRequested();
                        return access;
                    }
                    finally { Array.Clear(reply.Body, 0, reply.Body.Length); }
                }
                finally { Array.Clear(encoded, 0, encoded.Length); }
            }
            catch (SocketException)
            {
                cancel.ThrowIfCancellationRequested();
                throw new IdentityException("callback_unavailable");
            }
            finally
            {
                listener.Stop();
                lock (browserLock) { browserUrl = null; browserActive = false; }
            }
        }

        private static string WaitForCallback(TcpListener listener, string host, string state, string issuer, Stopwatch clock, CancellationToken cancel)
        {
            while (clock.ElapsedMilliseconds < BrowserTimeout)
            {
                cancel.ThrowIfCancellationRequested();
                if (!listener.Pending()) { cancel.WaitHandle.WaitOne(50); continue; }
                using (TcpClient client = listener.AcceptTcpClient())
                {
                    string code = null;
                    bool denied = false;
                    try
                    {
                        client.ReceiveTimeout = 250;
                        client.SendTimeout = 250;
                        using (NetworkStream stream = client.GetStream())
                        {
                            string header = ReadHeader(stream, clock, cancel);
                            if (header != null) ParseCallback(header, host, state, out code, out denied, issuer);
                            cancel.ThrowIfCancellationRequested();
                            bool accepted = code != null || denied;
                            string message = accepted ? "Return to ZapIME." : "Invalid callback.";
                            byte[] response = Encoding.ASCII.GetBytes("HTTP/1.1 " + (accepted ? "200 OK" : "400 Bad Request") +
                                "\r\nContent-Type: text/plain; charset=us-ascii\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n" +
                                "X-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'none'\r\nConnection: close\r\nContent-Length: " +
                                message.Length.ToString(CultureInfo.InvariantCulture) + "\r\n\r\n" + message);
                            stream.Write(response, 0, response.Length);
                        }
                    }
                    catch (IOException) { }
                    catch (SocketException) { }
                    cancel.ThrowIfCancellationRequested();
                    if (clock.ElapsedMilliseconds >= BrowserTimeout) break;
                    if (denied) throw new IdentityException("authorization_denied");
                    if (code != null) return code;
                }
            }
            cancel.ThrowIfCancellationRequested();
            throw new IdentityException("timeout");
        }

        private static string ReadHeader(Stream stream, Stopwatch total, CancellationToken cancel)
        {
            var clientClock = Stopwatch.StartNew();
            var header = new StringBuilder();
            while (header.Length < 16384 && clientClock.ElapsedMilliseconds < 1000 && total.ElapsedMilliseconds < BrowserTimeout)
            {
                cancel.ThrowIfCancellationRequested();
                int b = stream.ReadByte();
                if (b < 0 || b > 127 || (b < 32 && b != 13 && b != 10 && b != 9)) return null;
                header.Append((char)b);
                int length = header.Length;
                if (length >= 4 && header[length - 4] == '\r' && header[length - 3] == '\n' &&
                    header[length - 2] == '\r' && header[length - 1] == '\n') return header.ToString();
            }
            return null;
        }

        internal static void ParseCallback(string header, string host, string expectedState, out string code, out bool denied, string issuer = null)
        {
            code = null;
            denied = false;
            string[] lines = header.Split(new[] { "\r\n" }, StringSplitOptions.None);
            string[] request = lines[0].Split(' ');
            if (request.Length != 3 || request[0] != "GET" || request[2] != "HTTP/1.1" ||
                !request[1].StartsWith(CallbackPath + "?", StringComparison.Ordinal) || request[1].Contains("#")) return;
            int hosts = 0;
            for (int i = 1; i < lines.Length && lines[i].Length != 0; i++)
            {
                int colon = lines[i].IndexOf(':');
                if (colon <= 0 || Char.IsWhiteSpace(lines[i][0])) return;
                string name = lines[i].Substring(0, colon);
                if (String.Equals(name, "Host", StringComparison.OrdinalIgnoreCase))
                {
                    if (lines[i].Substring(colon + 1).Trim() != host) return;
                    hosts++;
                }
            }
            if (hosts != 1) return;
            var query = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (string entry in request[1].Substring(CallbackPath.Length + 1).Split('&'))
            {
                int equals = entry.IndexOf('=');
                if (equals <= 0 || !ValidEscapes(entry)) return;
                string key = Uri.UnescapeDataString(entry.Substring(0, equals).Replace('+', ' '));
                string value = Uri.UnescapeDataString(entry.Substring(equals + 1).Replace('+', ' '));
                if (query.ContainsKey(key)) return;
                query.Add(key, value);
            }
            string state, valueCode, error;
            if (!query.TryGetValue("state", out state) || state.Length != expectedState.Length ||
                !IdentityWire.Equal(Encoding.UTF8.GetBytes(state), Encoding.UTF8.GetBytes(expectedState))) return;
            string returnedIssuer;
            if (issuer != null && query.TryGetValue("iss", out returnedIssuer) && returnedIssuer != issuer) return;
            bool hasCode = query.TryGetValue("code", out valueCode);
            bool hasError = query.TryGetValue("error", out error);
            if (hasCode == hasError) return;
            if (hasCode && IdentityWire.Visible(valueCode, 2048)) code = valueCode;
            if (hasError && IdentityWire.Visible(error, 255)) denied = true;
        }

        private static bool ValidEscapes(string value)
        {
            for (int i = 0; i < value.Length; i++)
            {
                if (value[i] != '%') continue;
                if (i + 2 >= value.Length || !Uri.IsHexDigit(value[i + 1]) || !Uri.IsHexDigit(value[i + 2])) return false;
                i += 2;
            }
            return true;
        }

        public HttpReply Request(string method, string path, string deviceToken, byte[] body, string contentType,
            int maxResponseBytes, CancellationToken cancel)
        {
            if (!IdentityWire.ValidDeviceToken(deviceToken)) throw new IdentityException("identity_mismatch");
            return Send(method, ServerUri(path), deviceToken, null, body, contentType, maxResponseBytes, cancel);
        }

        private Uri ServerUri(string path)
        {
            if (String.IsNullOrEmpty(path) || !path.StartsWith("/v1/", StringComparison.Ordinal))
                throw new IdentityException("endpoint_invalid");
            Uri uri = IdentityWire.Https(config.Server + path, true);
            if (!IdentityWire.SameOrigin(uri, new Uri(config.Server)) || !uri.AbsolutePath.StartsWith("/v1/", StringComparison.Ordinal))
                throw new IdentityException("endpoint_invalid");
            return uri;
        }

        private static HttpReply Send(string method, Uri uri, string bearer, string device, byte[] body, string contentType,
            int maxResponseBytes, CancellationToken cancel, bool accountDisplay = false, string origin = null)
        {
            cancel.ThrowIfCancellationRequested();
            if (maxResponseBytes < 0 || maxResponseBytes > MaxBody || (body != null && body.Length > MaxBody) ||
                (method != "GET" && method != "POST" && method != "PUT" && method != "DELETE") ||
                (method == "GET" && body != null) ||
                (body != null && contentType != "application/json" && contentType != "application/json; charset=utf-8" &&
                 contentType != "application/octet-stream" && contentType != "application/x-www-form-urlencoded"))
                throw new IdentityException("request_invalid");
            // Keep the platform's certificate chain and hostname verification.
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            var request = (HttpWebRequest)WebRequest.Create(uri);
            request.Method = method;
            request.AllowAutoRedirect = false;
            request.AutomaticDecompression = DecompressionMethods.None;
            request.UseDefaultCredentials = false;
            request.Credentials = null;
            request.CachePolicy = new RequestCachePolicy(RequestCacheLevel.NoCacheNoStore);
            request.Timeout = RequestTimeout;
            request.ReadWriteTimeout = RequestTimeout;
            request.MaximumResponseHeadersLength = 32;
            request.KeepAlive = false;
            request.AllowWriteStreamBuffering = false;
            if (bearer != null) request.Headers[HttpRequestHeader.Authorization] = "Bearer " + bearer;
            if (device != null) request.Headers["X-ZapIME-Device"] = device;
            if (accountDisplay) request.Headers["X-ZapIME-Account-Display"] = "1";
            if (origin != null) request.Headers["Origin"] = origin;
            if (body != null) { request.ContentType = contentType; request.ContentLength = body.Length; }
            else if (method == "POST" || method == "PUT") request.ContentLength = 0;
            int expired = 0;
            try
            {
                using (cancel.Register(() => request.Abort()))
                using (var timer = new Timer(delegate { Interlocked.Exchange(ref expired, 1); request.Abort(); }, null, RequestTimeout, Timeout.Infinite))
                {
                    if (body != null && body.Length != 0)
                        using (Stream output = request.GetRequestStream()) output.Write(body, 0, body.Length);
                    HttpWebResponse response;
                    try { response = (HttpWebResponse)request.GetResponse(); }
                    catch (WebException error)
                    {
                        response = error.Response as HttpWebResponse;
                        if (response == null) throw;
                    }
                    using (response)
                    {
                        int status = (int)response.StatusCode;
                        if (response.ResponseUri != uri || (status >= 300 && status < 400)) throw new IdentityException("redirect_rejected", status);
                        if (response.ContentLength > maxResponseBytes) throw new IdentityException("response_too_large", status);
                        byte[] bytes;
                        using (Stream input = response.GetResponseStream()) bytes = IdentityWire.ReadBounded(input, maxResponseBytes);
                        if (cancel.IsCancellationRequested || Volatile.Read(ref expired) != 0 ||
                            (response.ContentLength >= 0 && bytes.Length != response.ContentLength))
                        {
                            Array.Clear(bytes, 0, bytes.Length);
                            cancel.ThrowIfCancellationRequested();
                            if (Volatile.Read(ref expired) != 0) throw new IdentityException("timeout");
                            throw new IdentityException("response_invalid", status);
                        }
                        return new HttpReply(status, bytes, response.ContentType);
                    }
                }
            }
            catch (WebException error)
            {
                cancel.ThrowIfCancellationRequested();
                if (Volatile.Read(ref expired) != 0 || error.Status == WebExceptionStatus.Timeout) throw new IdentityException("timeout");
                if (error.Status == WebExceptionStatus.TrustFailure || error.Status == WebExceptionStatus.SecureChannelFailure)
                    throw new IdentityException("tls_untrusted");
                throw new IdentityException("network_unavailable");
            }
            catch (IOException)
            {
                cancel.ThrowIfCancellationRequested();
                if (Volatile.Read(ref expired) != 0) throw new IdentityException("timeout");
                throw new IdentityException("network_unavailable");
            }
            finally { request.Abort(); }
        }

        private static void RequireAccessToken(string token)
        {
            if (!IdentityWire.ValidAccessToken(token)) throw new IdentityException("authorization_invalid");
        }

        private static void RequireSuccess(HttpReply reply)
        {
            if (reply.Status == 200) return;
            string code = "http_error";
            try
            {
                string remote = IdentityWire.Text(IdentityWire.Json(reply.Body, 4096), "error");
                switch (remote)
                {
                    case "unauthorized": case "forbidden": case "invalid_request": case "limit_reached":
                    case "username_taken": case "email_taken": case "email_already_verified": case "not_found": case "server_busy": case "storage_unavailable": case "console_key_required":
                    case "console_key_unavailable": case "key_descriptor_legacy": case "key_descriptor_mismatch":
                    case "key_descriptor_conflict": code = remote; break;
                }
            }
            catch (IdentityException) { }
            finally { Array.Clear(reply.Body, 0, reply.Body.Length); }
            throw new IdentityException(code, reply.Status);
        }

        private static Dictionary<string, object> SuccessfulJson(HttpReply reply, int maximum)
        {
            RequireSuccess(reply);
            try { return IdentityWire.Json(reply.Body, maximum); }
            finally { Array.Clear(reply.Body, 0, reply.Body.Length); }
        }

        public LoginIdentity Login(string accessToken, CancellationToken cancel)
        {
            RequireAccessToken(accessToken);
            var reply = Send("GET", ServerUri("/v1/account-login"), accessToken, null, null, null, 4096, cancel,
                config.ClientId == "zapime-native");
            return ParseLoginReply(config, SuccessfulJson(reply, 4096));
        }

        internal static LoginIdentity ParseLoginReply(AccountConfig config, Dictionary<string,object> data)
        {
            IdentityWire.ProtocolOne(data);
            var result = new LoginIdentity { AccountId = IdentityWire.Text(data, "account_id"), SubjectFingerprint = IdentityWire.Text(data, "subject_fingerprint") };
            if (config.ClientId == "zapime-native" && data.ContainsKey("display_name"))
                result.DisplayName = IdentityWire.Text(data,"display_name");
            result.Validate();
            return result;
        }

        internal byte[] BuildEnrollment(LoginIdentity login, InstallationIdentity installation, string accessToken)
        {
            RequireAccessToken(accessToken);
            login.Validate();
            installation.Validate();
            if (login.AccountId != installation.AccountId || login.SubjectFingerprint != installation.SubjectFingerprint)
                throw new IdentityException("identity_mismatch");
            byte[] blob = null;
            try
            {
                blob = Convert.FromBase64String(installation.PrivateKey);
                if (blob.Length != 104 || Convert.ToBase64String(blob) != installation.PrivateKey ||
                    BitConverter.ToUInt32(blob, 0) != 0x32534345 || BitConverter.ToUInt32(blob, 4) != 32)
                    throw new IdentityException("installation_key_unavailable");
                using (var key = CngKey.Import(blob, CngKeyBlobFormat.EccPrivateBlob))
                using (var ecdsa = new ECDsaCng(key))
                {
                    byte[] publicKey = IdentityWire.PublicKeySpki(key);
                    byte[] tokenHash = IdentityWire.Hash(Encoding.ASCII.GetBytes(installation.DeviceToken));
                    var utf8 = IdentityWire.Utf8;
                    byte[] fingerprint = IdentityWire.FieldHash(utf8.GetBytes("zapime-auto-device-v1"), utf8.GetBytes(config.Issuer),
                        utf8.GetBytes(config.Audience), utf8.GetBytes(login.AccountId), utf8.GetBytes(installation.DeviceId),
                        utf8.GetBytes(login.SubjectFingerprint), utf8.GetBytes(installation.Name), publicKey, tokenHash);
                    byte[] digest = IdentityWire.FieldHash(utf8.GetBytes("zapime-auto-device-sign-v1"), fingerprint,
                        IdentityWire.Hash(Encoding.ASCII.GetBytes(accessToken)));
                    byte[] der = IdentityWire.DerSignature(ecdsa.SignHash(digest));
                    return utf8.GetBytes(new JavaScriptSerializer().Serialize(new
                    {
                        device_id = installation.DeviceId, account_id = login.AccountId, name = installation.Name,
                        public_key = IdentityWire.Base64Url(publicKey), token_sha256 = IdentityWire.Base64Url(tokenHash),
                        signature = IdentityWire.Base64Url(der)
                    }));
                }
            }
            catch (FormatException) { throw new IdentityException("installation_key_unavailable"); }
            catch (CryptographicException) { throw new IdentityException("installation_key_unavailable"); }
            finally { if (blob != null) Array.Clear(blob, 0, blob.Length); }
        }

        public SessionIdentity Enroll(LoginIdentity login, InstallationIdentity installation, string accessToken, CancellationToken cancel)
        {
            cancel.ThrowIfCancellationRequested();
            byte[] body = BuildEnrollment(login, installation, accessToken);
            var reply = Send("POST", ServerUri("/v1/device-enrollment/automatic"), accessToken, null, body, "application/json", 4096, cancel);
            return ReadSession(reply, installation);
        }

        public SessionIdentity Session(InstallationIdentity installation, CancellationToken cancel)
        {
            installation.Validate();
            return ReadSession(Request("GET", "/v1/session", installation.DeviceToken, null, null, 4096, cancel), installation);
        }

        private static SessionIdentity ReadSession(HttpReply reply, InstallationIdentity installation)
        {
            var data = SuccessfulJson(reply, 4096);
            IdentityWire.ProtocolOne(data);
            var session = new SessionIdentity { AccountId = IdentityWire.Text(data, "account_id"), DeviceId = IdentityWire.Text(data, "device_id"),
                Role = IdentityWire.Text(data, "role"), ExpiresAt = IdentityWire.Timestamp(IdentityWire.Text(data, "expires_at")) };
            if (session.AccountId != installation.AccountId || session.DeviceId != installation.DeviceId || session.Role != "member" ||
                session.ExpiresAt <= DateTimeOffset.UtcNow) throw new IdentityException("identity_mismatch");
            return session;
        }

        public byte[] EnableMaterial(InstallationIdentity installation, CancellationToken cancel)
        {
            return TransferMaterial(installation, null, cancel);
        }

        public byte[] ImportMaterial(InstallationIdentity installation, byte[] material, CancellationToken cancel)
        {
            IdentityWire.ValidateMaterial(installation.AccountId, material);
            return TransferMaterial(installation, material, cancel);
        }

        private byte[] TransferMaterial(InstallationIdentity installation, byte[] material, CancellationToken cancel)
        {
            installation.Validate();
            var reply = Request("POST", material == null ? "/v1/console-material/enable" : "/v1/console-material/import",
                installation.DeviceToken, material ?? new byte[0], "application/octet-stream", 4096, cancel);
            RequireSuccess(reply);
            try
            {
                if (!String.Equals(reply.ContentType, "application/octet-stream", StringComparison.OrdinalIgnoreCase)) throw new IdentityException("material_invalid");
                IdentityWire.ValidateMaterial(installation.AccountId, reply.Body);
                if (material != null && !IdentityWire.Equal(material, reply.Body)) throw new IdentityException("key_descriptor_mismatch");
                return reply.Body;
            }
            catch { Array.Clear(reply.Body, 0, reply.Body.Length); throw; }
        }

        public DeviceIdentity[] Devices(InstallationIdentity installation, CancellationToken cancel)
        {
            installation.Validate();
            var reply = Request("GET", "/v1/devices", installation.DeviceToken, null, null, 512 * 1024, cancel);
            var data = SuccessfulJson(reply, 512 * 1024);
            object raw;
            if (!data.TryGetValue("devices", out raw) || !(raw is object[])) throw new IdentityException("response_invalid");
            var results = new List<DeviceIdentity>();
            var ids = new HashSet<string>(StringComparer.Ordinal);
            foreach (object value in (object[])raw)
            {
                var row = value as Dictionary<string, object>;
                if (row == null) throw new IdentityException("response_invalid");
                object revoked;
                if (!row.TryGetValue("revoked_at", out revoked)) throw new IdentityException("response_invalid");
                var item = new DeviceIdentity { Id = IdentityWire.Text(row, "id"), Name = IdentityWire.Text(row, "name"),
                    Role = IdentityWire.Text(row, "role"), ExpiresAt = IdentityWire.Timestamp(IdentityWire.Text(row, "expires_at")),
                    RevokedAt = revoked == null ? (DateTimeOffset?)null : IdentityWire.Timestamp(IdentityWire.Text(row, "revoked_at")) };
                if (!IdentityWire.ValidUuid(item.Id) || !IdentityWire.ValidName(item.Name) ||
                    (item.Role != "owner" && item.Role != "member") || !ids.Add(item.Id)) throw new IdentityException("response_invalid");
                results.Add(item);
            }
            return results.ToArray();
        }

        public void Revoke(InstallationIdentity installation, string targetDeviceId, CancellationToken cancel)
        {
            installation.Validate();
            if (!IdentityWire.ValidUuid(targetDeviceId) || targetDeviceId == installation.DeviceId) throw new IdentityException("invalid_device");
            // The server consumes the fresh OIDC token's JTI exclusively for
            // revocation. Do not send this access token to Login or Enroll.
            string freshToken = AcquireAccessToken(cancel, true);
            byte[] body = IdentityWire.Utf8.GetBytes(new JavaScriptSerializer().Serialize(new { device_id = targetDeviceId }));
            var reply = Send("POST", ServerUri("/v1/account/devices/revoke"), freshToken,
                installation.DeviceToken, body, "application/json", 4096, cancel);
            var data = SuccessfulJson(reply, 4096);
            object revoked;
            if (!data.TryGetValue("revoked", out revoked) || !(revoked is bool) || !(bool)revoked)
                throw new IdentityException("response_invalid");
        }
    }
}
