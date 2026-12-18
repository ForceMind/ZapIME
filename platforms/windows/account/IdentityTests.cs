// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

namespace ZapIMEAccount
{
    internal static class IdentityTests
    {
        private const string Account = "11111111-1111-4111-8111-111111111111";
        private const string Fingerprint = "c9b875570ecbf5ab5ba8aefada87def3d92c65fb1fd6c111acadaebb770933d5";
        private const string Access = "synthetic.header.signature";
        private const string Configuration = "{\"server\":\"https://sync.example\",\"issuer\":\"https://id.example/issuer\","
            + "\"audience\":\"https://sync.example\",\"client_id\":\"desktop-client\",\"authorization_endpoint\":\"https://id.example/authorize\","
            + "\"token_endpoint\":\"https://id.example/token\",\"user_center\":\"https://sync.example/console/\"}";

        private static void Check(bool condition, string reason)
        {
            if (!condition) throw new Exception("Identity test: " + reason);
        }

        private static void Reject(Action action, string code)
        {
            try { action(); }
            catch (IdentityException error) { Check(error.Code == code, "unexpected rejection"); return; }
            throw new Exception("Identity test: expected rejection " + code);
        }

        internal static void Run()
        {
            var config = AccountConfig.Parse(Encoding.UTF8.GetBytes(Configuration));
            ConfigurationAndCallback(config);
            Check(AccountConfig.Native(" HTTPS://SYNC.EXAMPLE:443/ ").Server=="https://sync.example","canonical default port");
            Check(AccountConfig.Native("https://sync.example:8443").Server=="https://sync.example:8443","explicit server port");
            foreach(var invalid in new [] { "http://sync.example", "https://sync.example/user", "https://user@sync.example",
                "https://sync.example/../", "https://sync.example/?x=y", "https://sync.example/#x" })
                Reject(()=>AccountConfig.Native(invalid),"endpoint_invalid");
            var builtin = Configuration.Replace("https://id.example/issuer", "https://sync.example/account")
                .Replace("desktop-client", "zapime-native")
                .Replace("https://id.example/authorize", "https://sync.example/console/auth/authorize")
                .Replace("https://id.example/token", "https://sync.example/console/auth/token");
            var builtinConfig = AccountConfig.Parse(Encoding.UTF8.GetBytes(builtin));
            Check(builtinConfig.ClientId == "zapime-native", "builtin configuration");
            Check(AccountIdentity.AuthorizationUri(builtinConfig, "http://127.0.0.1:12345/callback",
                "synthetic-state", "synthetic-verifier", false).AbsolutePath == "/console/auth/authorize",
                "builtin browser endpoint");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes(builtin.Replace(
                "https://sync.example/console/auth/token", "https://else.example/console/auth/token"))),
                "configuration_invalid");
            var reply = new Dictionary<string, object> {{"protocol",1},{"account_id",Account},{"subject_fingerprint", Fingerprint}};
            Check(AccountIdentity.ParseLoginReply(builtinConfig, reply).DisplayName == null,"legacy account response");
            reply["display_name"] = "linzhou";
            LoginIdentity named = AccountIdentity.ParseLoginReply(builtinConfig, reply);
            Check(named.DisplayName == "linzhou" && named.AccountId == Account && named.SubjectFingerprint == Fingerprint,
                "builtin readable name is not the data identity");
            Check(AccountIdentity.ParseLoginReply(config, reply).DisplayName == null,"external identity keeps legacy behavior");
            reply["display_name"] = "invalid name";
            Reject(() => AccountIdentity.ParseLoginReply(builtinConfig, reply),"identity_mismatch");
            Enrollment(config);
            MaterialAndTransport(config);
        }

        private static void ConfigurationAndCallback(AccountConfig config)
        {
            Check(config.Server == "https://sync.example" && config.ClientId == "desktop-client", "configuration fields");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes(Configuration.Replace("https://", "http://"))), "configuration_invalid");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes(Configuration.Replace("https://sync.example/console/", "https://else.example/console/"))), "configuration_invalid");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes(Configuration.Replace("https://id.example/token", "https://x@id.example/token"))), "configuration_invalid");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes(Configuration.Replace("https://id.example/authorize", "https://id.example/authorize?state=fixed"))), "configuration_invalid");
            Reject(() => AccountConfig.Parse(Encoding.UTF8.GetBytes("{}")), "configuration_invalid");

            const string verifier = "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk";
            const string state = "synthetic-state";
            const string host = "127.0.0.1:12345";
            string redirect = "http://" + host + "/callback";
            Uri login = AccountIdentity.AuthorizationUri(config, redirect, state, verifier, false);
            Check(login.AbsoluteUri.Contains("code_challenge=E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"), "PKCE RFC vector");
            Check(login.AbsoluteUri.Contains("redirect_uri=http%3A%2F%2F127.0.0.1%3A12345%2Fcallback") &&
                login.AbsoluteUri.Contains("resource=https%3A%2F%2Fsync.example") && !login.AbsoluteUri.Contains("prompt="), "loopback and resource");
            Uri revoke = AccountIdentity.AuthorizationUri(config, redirect, state, verifier, true);
            Check(revoke.Query.Contains("prompt=login&max_age=0"), "fresh authorization request");

            Action<string, string, string, bool> assertCallback = delegate(string path, string headerHost, string expectedCode, bool expectedDenied)
            {
                string code;
                bool denied;
                AccountIdentity.ParseCallback("GET " + path + " HTTP/1.1\r\nHost: " + headerHost + "\r\n\r\n", host, state, out code, out denied,config.Issuer);
                Check(code == expectedCode && denied == expectedDenied, "callback decision");
            };
            assertCallback("/callback?code=example%2Bcode&state=" + state, host, "example+code", false);
            assertCallback("/callback?state=" + state + "&error=access_denied", host, null, true);
            assertCallback("/callback?code=example&state=wrong", host, null, false);
            assertCallback("/callback?code=example&state=" + state + "&state=" + state, host, null, false);
            assertCallback("/callback?code=example&state=" + state + "&%63ode=second", host, null, false);
            assertCallback("/callback?code=example&state=" + state + "&error=denied", host, null, false);
            assertCallback("/callback?code=example&state=" + state + "&iss=https%3A%2F%2Fother.example", host, null, false);
            assertCallback("/callback?code=%0D%0A&state=" + state, host, null, false);
            assertCallback("/callback?code=%GG&state=" + state, host, null, false);
            assertCallback("/callback?code=example&state=" + state, "other.example", null, false);
            assertCallback("/other?code=example&state=" + state, host, null, false);
            assertCallback("/callback?code=example&state=" + state, host + "\r\nHost: " + host, null, false);
            Check(!new AccountIdentity(config).Reopen(), "no pending browser flow");
        }

        private static byte[] DecodeUrl(string value)
        {
            string encoded = value.Replace('-', '+').Replace('_', '/');
            return Convert.FromBase64String(encoded.PadRight((encoded.Length + 3) / 4 * 4, '='));
        }

        private static byte[] DecodeDerSignature(byte[] der)
        {
            Check(der[0] == 0x30 && der[1] == der.Length - 2, "DER sequence");
            int position = 2;
            var raw = new byte[64];
            for (int part = 0; part < 2; part++)
            {
                Check(der[position++] == 0x02, "DER integer tag");
                int length = der[position++];
                Check(length > 0 && length <= 33 && (der[position] & 0x80) == 0, "DER integer range");
                if (length > 1 && der[position] == 0)
                {
                    Check((der[position + 1] & 0x80) != 0, "DER integer canonical zero");
                    position++;
                    length--;
                }
                Check(length <= 32, "ECDSA coordinate size");
                Buffer.BlockCopy(der, position, raw, part * 32 + 32 - length, length);
                position += length;
            }
            Check(position == der.Length, "DER trailing data");
            return raw;
        }

        private static void Enrollment(AccountConfig config)
        {
            byte[] first = new byte[32], second = new byte[32];
            for (int i = 0; i < first.Length; i++) { first[i] = (byte)i; second[i] = (byte)(i + 32); }
            Check(IdentityWire.Hex(IdentityWire.FieldHash(Encoding.UTF8.GetBytes("zapime-auto-device-sign-v1"), first, second)) ==
                "9640a93775ecc3469253a7756e764cbb9ba993b952cc78cc2185a76606f8be20", "length-prefixed binary Go signature digest");
            var utf8 = IdentityWire.Utf8;
            Check(IdentityWire.Hex(IdentityWire.FieldHash(utf8.GetBytes("zapime-account-login-v1"), utf8.GetBytes(config.Issuer),
                utf8.GetBytes("example-subject"), utf8.GetBytes(config.Audience), utf8.GetBytes(Account))) == Fingerprint, "subject fingerprint digest");
            var login = new LoginIdentity { AccountId = Account, SubjectFingerprint = Fingerprint };
            var saved = InstallationIdentity.Create(Account, Fingerprint, "Synthetic Windows Device");
            var serializer = new JavaScriptSerializer();
            // The host protects this serializable state with DPAPI before writing.
            LoginIdentity restoredLogin = serializer.Deserialize<LoginIdentity>(serializer.Serialize(login));
            InstallationIdentity restored = serializer.Deserialize<InstallationIdentity>(serializer.Serialize(saved));
            Check(restoredLogin.AccountId == login.AccountId && restoredLogin.SubjectFingerprint == login.SubjectFingerprint &&
                restored.DeviceToken == saved.DeviceToken && restored.PrivateKey == saved.PrivateKey && restored.DeviceId == saved.DeviceId,
                "DPAPI host state serialization fields");
            saved.Validate();
            var identity = new AccountIdentity(config);
            var payload = IdentityWire.Json(identity.BuildEnrollment(restoredLogin, restored, Access), 4096);
            Check(payload.Count == 6 && IdentityWire.Text(payload, "device_id") == saved.DeviceId &&
                IdentityWire.Text(payload, "account_id") == Account && IdentityWire.Text(payload, "name") == saved.Name,
                "automatic enrollment shape");
            byte[] publicKey = DecodeUrl(IdentityWire.Text(payload, "public_key"));
            byte[] hash = DecodeUrl(IdentityWire.Text(payload, "token_sha256"));
            byte[] der = DecodeUrl(IdentityWire.Text(payload, "signature"));
            Check(publicKey.Length == 91 && IdentityWire.Hex(publicKey).StartsWith(
                "3059301306072a8648ce3d020106082a8648ce3d03010703420004"), "P-256 SPKI prefix");
            Check(IdentityWire.Equal(hash, IdentityWire.Hash(Encoding.ASCII.GetBytes(saved.DeviceToken))), "hash of complete device token");
            // Verify against the server field order with only the transmitted public key.
            byte[] fingerprint = IdentityWire.FieldHash(utf8.GetBytes("zapime-auto-device-v1"), utf8.GetBytes(config.Issuer),
                utf8.GetBytes(config.Audience), utf8.GetBytes(Account), utf8.GetBytes(saved.DeviceId), utf8.GetBytes(Fingerprint),
                utf8.GetBytes(saved.Name), publicKey, hash);
            byte[] digest = IdentityWire.FieldHash(utf8.GetBytes("zapime-auto-device-sign-v1"), fingerprint, IdentityWire.Hash(Encoding.ASCII.GetBytes(Access)));
            byte[] publicBlob = new byte[72];
            Buffer.BlockCopy(new byte[] { 69, 67, 83, 49, 32, 0, 0, 0 }, 0, publicBlob, 0, 8);
            Buffer.BlockCopy(publicKey, 27, publicBlob, 8, 64);
            using (var key = CngKey.Import(publicBlob, CngKeyBlobFormat.EccPublicBlob))
            using (var ecdsa = new ECDsaCng(key))
            {
                byte[] signature = DecodeDerSignature(der);
                Check(ecdsa.VerifyHash(digest, signature), "real CNG signature verification");
                digest[0] ^= 1;
                Check(!ecdsa.VerifyHash(digest, signature), "signature bound to access token and enrollment");
            }
            Reject(() => identity.BuildEnrollment(new LoginIdentity { AccountId = "22222222-2222-4222-8222-222222222222", SubjectFingerprint = Fingerprint },
                saved, Access), "identity_mismatch");
            Reject(() => identity.BuildEnrollment(login, saved, "wrong\r\nvalue"), "authorization_invalid");
            Reject(() => InstallationIdentity.Create(Account, Fingerprint, "\r\ndevice"), "invalid_device_name");
        }

        private static void MaterialAndTransport(AccountConfig config)
        {
            byte[] material = new byte[72];
            Buffer.BlockCopy(new byte[] { 90, 83, 75, 77, 0, 0, 0, 1 }, 0, material, 0, 8);
            for (int i = 8; i < 24; i++) material[i] = 0x11;
            material[14] = 0x41; material[16] = 0x81; material[24] = 1;
            IdentityWire.ValidateMaterial(Account, material);
            Reject(() => IdentityWire.ValidateMaterial("22222222-2222-4222-8222-222222222222", material), "material_invalid");
            material[24] = 0;
            Reject(() => IdentityWire.ValidateMaterial(Account, material), "material_invalid");
            Reject(() => IdentityWire.ValidateMaterial(Account, new byte[71]), "material_invalid");
            Check(IdentityWire.Timestamp("2026-12-17T23:45:00.123456789Z").Offset == TimeSpan.Zero &&
                IdentityWire.Timestamp("2026-12-18T07:45:00+08:00") == IdentityWire.Timestamp("2026-12-17T23:45:00Z"),
                "RFC3339 timestamps with PostgreSQL and Go precision");
            Reject(() => IdentityWire.Timestamp("2026-12-17 23:45:00Z"), "response_invalid");
            using (var stream = new MemoryStream(new byte[8]))
                Check(IdentityWire.ReadBounded(stream, 8).Length == 8, "exact response bound");
            using (var stream = new MemoryStream(new byte[9]))
                Reject(() => IdentityWire.ReadBounded(stream, 8), "response_too_large");
            var identity = new AccountIdentity(config);
            const string token = "zap1_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
            Reject(() => identity.Request("GET", "https://other.example/v1/session", token, null, null, 1, CancellationToken.None), "endpoint_invalid");
            Reject(() => identity.Request("GET", "/v1/../console/", token, null, null, 1, CancellationToken.None), "endpoint_invalid");
            using (var cancellation = new CancellationTokenSource())
            {
                cancellation.Cancel();
                bool stopped = false;
                try { identity.AcquireAccessToken(cancellation.Token, false); }
                catch (OperationCanceledException) { stopped = true; }
                Check(stopped && !identity.Reopen(), "cancelled flow without a browser");
                stopped = false;
                try { identity.Request("GET", "/v1/session", token, null, null, 4096, cancellation.Token); }
                catch (OperationCanceledException) { stopped = true; }
                Check(stopped, "cancelled transport without a request");
            }
            Array.Clear(material, 0, material.Length);
        }
    }
}
