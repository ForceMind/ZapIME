// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace ZapIME
{
    internal sealed class Release
    {
        public readonly long Sequence;
        public readonly string Version;
        public readonly string Hash;
        public readonly int Protocol;
        public readonly long Size;
        internal readonly Uri DownloadUri;

        internal Release(long sequence, string version, string hash, int protocol, long size, Uri downloadUri)
        {
            Sequence = sequence;
            Version = version;
            Hash = hash;
            Protocol = protocol;
            Size = size;
            DownloadUri = downloadUri;
        }
    }

    internal static class Feed
    {
        // The signed payload is canonical, LF-delimited ASCII, including its final LF:
        // zapime-service-v1
        // arch=x64
        // protocol=4
        // sequence=1
        // version=1.0.1
        // sha256=<lowercase SHA256 of service>
        // size=<exact service length in bytes>
        // The JSON envelope contains the canonical Base64 payload and RSA PKCS#1 v1.5
        // SHA-256 signature. The XML key is a public RSA 3072 key from the installer.
        private const int MaxEnvelope = 16384;
        internal const long MaxImage = 64L * 1024 * 1024;
        private const int RequestTimeout = 20000;
        private const string Base64 = "[A-Za-z0-9+/]+={0,2}";
        private const string White = "[ \\t\\r\\n]*";
        private const string Number = "(?:0|[1-9][0-9]{0,18})";
        private const string VersionNumber = "(?:0|[1-9][0-9]{0,8})";
        private static readonly Regex EnvelopePattern = new Regex(
            "\\A" + White + "\\{" + White +
            "\"(?<first>manifest|signature)\"" + White + ":" + White + "\"(?<firstValue>" + Base64 + ")\"" +
            White + "," + White +
            "\"(?<second>manifest|signature)\"" + White + ":" + White + "\"(?<secondValue>" + Base64 + ")\"" +
            White + "\\}" + White + "\\z", RegexOptions.CultureInvariant);
        private static readonly Regex KeyPattern = new Regex(
            "\\A<RSAKeyValue><Modulus>(?<mod>" + Base64 + ")</Modulus><Exponent>(?<exp>" + Base64 +
            ")</Exponent></RSAKeyValue>\\z", RegexOptions.CultureInvariant);
        private static readonly Regex ManifestPattern = new Regex(
            @"\Azapime-service-v1\narch=x64\nprotocol=(?<protocol>" + Number +
            @")\nsequence=(?<sequence>" + Number +
            @")\nversion=(?<version>" + VersionNumber + @"\." + VersionNumber + @"\." + VersionNumber +
            @")\nsha256=(?<hash>[0-9a-f]{64})\nsize=(?<size>" + Number + @")\n\z",
            RegexOptions.CultureInvariant);

        // Both real requests and compiled-in test streams must pass the same HTTP,
        // envelope, signature, size and content checks.
        internal sealed class Response : IDisposable
        {
            internal readonly HttpStatusCode Status;
            internal readonly Uri Uri;
            internal readonly long Length;
            internal readonly Stream Body;
            private readonly IDisposable owner;
            internal Response(HttpStatusCode status, Uri uri, long length, Stream body, IDisposable owner)
            {
                Status = status;
                Uri = uri;
                Length = length;
                Body = body;
                this.owner = owner;
            }
            public void Dispose()
            {
                try { if (Body != null) Body.Dispose(); }
                finally { if (owner != null) owner.Dispose(); }
            }
        }

#if W7_TEST
        internal static Func<Uri, Response> TestOpen;
#endif

        private static Response Open(Uri uri)
        {
#if W7_TEST
            if (TestOpen != null) return TestOpen(uri);
#endif
            // Under the legacy Framework compiler, explicitly require TLS 1.2.
            // Keep the normal Windows certificate chain and hostname checks.
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            var request = (HttpWebRequest)WebRequest.Create(uri);
            request.Method = "GET";
            request.AllowAutoRedirect = false;
            request.AutomaticDecompression = DecompressionMethods.None;
            request.Timeout = RequestTimeout;
            request.ReadWriteTimeout = RequestTimeout;
            request.UseDefaultCredentials = false;
            request.Credentials = null;
            request.CachePolicy = new System.Net.Cache.RequestCachePolicy(System.Net.Cache.RequestCacheLevel.NoCacheNoStore);
            HttpWebResponse response = null;
            try
            {
                response = (HttpWebResponse)request.GetResponse();
                return new Response(response.StatusCode, response.ResponseUri, response.ContentLength,
                                    response.GetResponseStream(), response);
            }
            catch (WebException error)
            {
                using (var failed = error.Response as HttpWebResponse)
                {
                    if (failed != null && (int)failed.StatusCode >= 300 && (int)failed.StatusCode < 400)
                        throw Invalid("redirect");
                }
                if (response != null) response.Dispose();
                throw new WebException("Update request failed.", error.Status);
            }
            catch
            {
                if (response != null) response.Dispose();
                throw;
            }
        }

        private static CryptographicException Invalid(string reason)
        {
            return new CryptographicException("Update verification failed: " + reason);
        }

        private static Uri ManifestUri(string source)
        {
            Uri url;
            if (String.IsNullOrEmpty(source) || source.Length > 2048 ||
                !Uri.TryCreate(source, UriKind.Absolute, out url) ||
                url.Scheme != Uri.UriSchemeHttps || String.IsNullOrEmpty(url.Host) ||
                url.UserInfo.Length != 0 || url.Fragment.Length != 0 || url.Query.Length != 0 ||
                url.AbsolutePath.Length <= 1 || url.AbsolutePath.EndsWith("/", StringComparison.Ordinal))
                throw Invalid("HTTPS endpoint");
            return url;
        }

        private static string Ascii(byte[] raw)
        {
            foreach (byte b in raw)
                if (b > 0x7f) throw Invalid("ASCII payload");
            return Encoding.ASCII.GetString(raw);
        }

        private static byte[] Decode(string encoded, int maxLength)
        {
            byte[] decoded;
            try { decoded = Convert.FromBase64String(encoded); }
            catch (FormatException) { throw Invalid("Base64"); }
            if (decoded.Length > maxLength || decoded.Length == 0 ||
                Convert.ToBase64String(decoded) != encoded)
                throw Invalid("Base64");
            return decoded;
        }

        private static RSAParameters PublicKey(string xml)
        {
            if (String.IsNullOrEmpty(xml) || xml.Length > 2048) throw Invalid("public key");
            Match match = KeyPattern.Match(xml);
            if (!match.Success) throw Invalid("public key");
            byte[] modulus = Decode(match.Groups["mod"].Value, 384);
            byte[] exponent = Decode(match.Groups["exp"].Value, 4);
            // Accept exact 3072-bit moduli and standard public exponent 65537.
            if (modulus.Length != 384 || (modulus[0] & 0x80) == 0 ||
                (modulus[modulus.Length - 1] & 1) == 0 ||
                exponent.Length != 3 || exponent[0] != 1 || exponent[1] != 0 || exponent[2] != 1)
                throw Invalid("RSA 3072 public key");
            return new RSAParameters { Modulus = modulus, Exponent = exponent };
        }

        private static void Verify(byte[] payload, byte[] signature, RSAParameters key)
        {
            if (signature.Length != 384) throw Invalid("signature length");
            using (var rsa = new RSACryptoServiceProvider(new CspParameters(24)
                { Flags = CspProviderFlags.CreateEphemeralKey }))
            {
                rsa.PersistKeyInCsp = false;
                rsa.ImportParameters(key);
                if (rsa.KeySize != 3072 || !rsa.VerifyData(payload, CryptoConfig.MapNameToOID("SHA256"), signature))
                    throw Invalid("RSA signature");
            }
        }

        private static void CheckResponse(Response response, Uri expected, long limit, bool exact)
        {
            if (response == null || response.Body == null || response.Uri == null ||
                !String.Equals(response.Uri.AbsoluteUri, expected.AbsoluteUri, StringComparison.Ordinal) ||
                ((int)response.Status >= 300 && (int)response.Status < 400))
                throw Invalid("HTTP redirect");
            if (response.Status != HttpStatusCode.OK)
                throw new WebException("Update server error.", WebExceptionStatus.ProtocolError);
            if (response.Length < -1 || response.Length > limit || (exact && response.Length >= 0 && response.Length != limit))
                throw Invalid("response length");
        }

        private static int Read(Stream stream, byte[] buffer, int count, Stopwatch elapsed, TimeSpan deadline)
        {
            if (elapsed.Elapsed > deadline)
                throw new WebException("Update request timed out.", WebExceptionStatus.Timeout);
            int received;
            try { received = stream.Read(buffer, 0, count); }
            catch (IOException) { throw new WebException("Update response interrupted.", WebExceptionStatus.ReceiveFailure); }
            if (elapsed.Elapsed > deadline)
                throw new WebException("Update request timed out.", WebExceptionStatus.Timeout);
            return received;
        }

        private static byte[] ReadManifest(Uri url)
        {
            var timer = Stopwatch.StartNew();
            using (Response response = Open(url))
            using (var data = new MemoryStream())
            {
                CheckResponse(response, url, MaxEnvelope, false);
                var buffer = new byte[4096];
                int count;
                while ((count = Read(response.Body, buffer, buffer.Length, timer, TimeSpan.FromSeconds(45))) != 0)
                {
                    if (data.Length + count > MaxEnvelope) throw Invalid("envelope size");
                    data.Write(buffer, 0, count);
                }
                if (response.Length >= 0 && data.Length != response.Length) throw Invalid("envelope length");
                return data.ToArray();
            }
        }

        internal static Release Check(string manifestUrl, string publicKeyXml, long minSequence)
        {
            Uri url = ManifestUri(manifestUrl);
            if (minSequence < 0) throw Invalid("sequence floor");
            RSAParameters key = PublicKey(publicKeyXml);
            Match envelope = EnvelopePattern.Match(Ascii(ReadManifest(url)));
            if (!envelope.Success || envelope.Groups["first"].Value == envelope.Groups["second"].Value)
                throw Invalid("JSON envelope");
            bool manifestFirst = envelope.Groups["first"].Value == "manifest";
            byte[] payload = Decode(envelope.Groups[manifestFirst ? "firstValue" : "secondValue"].Value, 2048);
            byte[] signature = Decode(envelope.Groups[manifestFirst ? "secondValue" : "firstValue"].Value, 384);
            Verify(payload, signature, key);
            Match fields = ManifestPattern.Match(Ascii(payload));
            if (!fields.Success) throw Invalid("manifest format");
            long sequence, size;
            int protocol;
            if (!Int64.TryParse(fields.Groups["sequence"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out sequence) ||
                sequence < 1 || sequence < minSequence ||
                !Int64.TryParse(fields.Groups["size"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out size) ||
                size < 1 || size > MaxImage ||
                !Int32.TryParse(fields.Groups["protocol"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out protocol) ||
                protocol < 1)
                throw Invalid("manifest limits or downgrade");
            string hash = fields.Groups["hash"].Value;
            // No server-provided paths, filenames or URLs.
            Uri image = new Uri(url, "ZapIMEHost-" + hash + ".exe");
            return new Release(sequence, fields.Groups["version"].Value, hash, protocol, size, image);
        }

        internal static string Hex(byte[] bytes)
        {
            var result = new StringBuilder(bytes.Length * 2);
            foreach (byte value in bytes) result.Append(value.ToString("x2", CultureInfo.InvariantCulture));
            return result.ToString();
        }

        private static string Destination(string path)
        {
            if (String.IsNullOrEmpty(path) || !Path.IsPathRooted(path))
                throw new IOException("An absolute local staging path is required.");
            string full = Path.GetFullPath(path);
            if (full.StartsWith(@"\\", StringComparison.Ordinal) || full.IndexOf(':', 2) >= 0)
                throw new IOException("A local staging file is required.");
            var folder = new FileInfo(full).Directory;
            for (; folder != null; folder = folder.Parent)
            {
                if ((folder.Attributes & FileAttributes.ReparsePoint) != 0)
                    throw new IOException("Reparse-point staging directory.");
            }
            return full;
        }

        internal static void Download(Release release, string newFile, Action<int> progress)
        {
            if (release == null) throw new ArgumentNullException("release");
            string destination = Destination(newFile);
            bool created = false, completed = false;
            var timer = Stopwatch.StartNew();
            try
            {
                using (Response response = Open(release.DownloadUri))
                using (var sha = SHA256.Create())
                {
                    CheckResponse(response, release.DownloadUri, release.Size, true);
                    using (var file = new FileStream(destination, FileMode.CreateNew, FileAccess.Write,
                                                    FileShare.None, 65536, FileOptions.SequentialScan))
                    {
                        created = true;
                        int last = 0;
                        if (progress != null) progress(last);
                        byte[] buffer = new byte[65536];
                        long total = 0;
                        int count;
                        while ((count = Read(response.Body, buffer, buffer.Length, timer, TimeSpan.FromMinutes(5))) != 0)
                        {
                            total += count;
                            if (total > release.Size) throw Invalid("oversize service");
                            file.Write(buffer, 0, count);
                            sha.TransformBlock(buffer, 0, count, buffer, 0);
                            int next = (int)Math.Min(99, total * 100 / release.Size);
                            if (next != last && progress != null) progress(next);
                            last = next;
                        }
                        sha.TransformFinalBlock(new byte[0], 0, 0);
                        if (total != release.Size || Hex(sha.Hash) != release.Hash)
                            throw Invalid("service SHA-256 or length");
                        file.Flush(true);
                    }
                }
                if (progress != null) progress(100);
                completed = true;
            }
            finally
            {
                if (created && !completed) File.Delete(destination);
            }
        }
    }
}
