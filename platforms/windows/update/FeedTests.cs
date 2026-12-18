// SPDX-License-Identifier: GPL-3.0-only
#if W7_TEST
using System;
using System.Globalization;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;

namespace ZapIME
{
    internal static class FeedTests
    {
        private const string Url = "https://feed.example.test/w7/manifest.json";

        private static byte[] Bytes(string value)
        {
            return Encoding.ASCII.GetBytes(value);
        }

        private static void Require(bool condition, string name)
        {
            if (!condition) throw new InvalidOperationException("Feed test failed: " + name);
        }

        private static void Reject<T>(Action action, string name) where T : Exception
        {
            try { action(); }
            catch (T) { return; }
            throw new InvalidOperationException("Feed test unexpectedly accepted: " + name);
        }

        private sealed class Fixture : IDisposable
        {
            private readonly RSACryptoServiceProvider signingKey;
            private readonly Func<Uri, Feed.Response> previous;
            internal string Manifest;
            internal byte[] Image;
            internal string Hash;
            internal byte[] Envelope;
            internal string PublicKey;
            internal Uri ImageUri;
            internal long ImageLength = -1, EnvelopeLength = -1;
            internal HttpStatusCode Status = HttpStatusCode.OK;
            internal Uri ReturnedUri;
            internal int Requests;

            internal Fixture(byte[] image, long sequence, string version)
            {
                signingKey = new RSACryptoServiceProvider(3072, new CspParameters(24)
                    { Flags = CspProviderFlags.CreateEphemeralKey });
                signingKey.PersistKeyInCsp = false;
                Image = image;
                using (var sha = SHA256.Create()) Hash = Feed.Hex(sha.ComputeHash(image));
                ImageUri = new Uri(new Uri(Url), "ZapIMEHost-" + Hash + ".exe");
                PublicKey = signingKey.ToXmlString(false);
                Manifest = "zapime-service-v1\narch=x64\nprotocol=4\nsequence=" +
                           sequence.ToString(CultureInfo.InvariantCulture) + "\nversion=" + version +
                           "\nsha256=" + Hash + "\nsize=" + image.Length.ToString(CultureInfo.InvariantCulture) + "\n";
                Sign(Manifest);
                previous = Feed.TestOpen;
                Feed.TestOpen = Open;
            }

            internal void Sign(string manifest)
            {
                byte[] payload = Bytes(manifest);
                byte[] signature = signingKey.SignData(payload, CryptoConfig.MapNameToOID("SHA256"));
                Envelope = Pack(payload, signature);
            }

            internal static byte[] Pack(byte[] payload, byte[] signature)
            {
                return Bytes("{\"manifest\":\"" + Convert.ToBase64String(payload) +
                             "\",\"signature\":\"" + Convert.ToBase64String(signature) + "\"}");
            }

            internal void Reset()
            {
                Sign(Manifest);
                EnvelopeLength = -1;
                ImageLength = -1;
                Status = HttpStatusCode.OK;
                ReturnedUri = null;
            }

            private Feed.Response Open(Uri uri)
            {
                Requests++;
                Require(uri.AbsoluteUri == Url || uri == ImageUri, "fixed HTTPS location");
                bool manifest = uri.AbsoluteUri == Url;
                var body = new MemoryStream(manifest ? Envelope : Image, false);
                return new Feed.Response(Status, ReturnedUri ?? uri,
                    manifest ? EnvelopeLength : ImageLength, body, null);
            }

            public void Dispose()
            {
                Feed.TestOpen = previous;
                signingKey.Dispose();
            }
        }

        // The integration test supplies a real synthetic service executable. Only its
        // transport is substituted. The actual downloader verifies and stages all bytes.
        internal static void WithRelease(string exePath, long sequence, string version, Action<string, string> test)
        {
            var file = new FileInfo(exePath);
            Require(file.Exists && file.Length > 0 && file.Length <= Feed.MaxImage, "synthetic service length");
            using (var fixture = new Fixture(File.ReadAllBytes(exePath), sequence, version))
                test(Url, fixture.PublicKey);
        }

        internal static void Run(string scratch)
        {
            string directory = Path.Combine(Path.GetFullPath(scratch), "feed-test-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(directory);
            string output = Path.Combine(directory, "pending");
            byte[] image = Bytes("ZapIME synthetic test service");
            try
            {
                using (var fixture = new Fixture(image, 42, "1.2.3"))
                {
                    Require(fixture.PublicKey.IndexOf("<D>", StringComparison.Ordinal) < 0, "public key only");
                    Release release = Feed.Check(Url, fixture.PublicKey, 42);
                    Require(release.Sequence == 42 && release.Version == "1.2.3" && release.Protocol == 4 &&
                            release.Size == image.Length && release.Hash == fixture.Hash, "approved fields");
                    int last = -1;
                    Feed.Download(release, output, delegate(int percent) {
                        Require(percent >= 0 && percent <= 100 && percent >= last, "download progress");
                        last = percent;
                    });
                    Require(last == 100 && Convert.ToBase64String(File.ReadAllBytes(output)) ==
                            Convert.ToBase64String(image), "verified staged bytes");
                    Reject<IOException>(() => Feed.Download(release, output, null), "existing output");
                    Require(Convert.ToBase64String(File.ReadAllBytes(output)) == Convert.ToBase64String(image),
                            "existing file preserved");
                    File.Delete(output);

                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 43), "downgrade");
                    Require(Feed.Check(Url, fixture.PublicKey, 41).Sequence == 42, "new version");
                    int requests = fixture.Requests;
                    Reject<CryptographicException>(() => Feed.Check("http://feed.example.test/w7/manifest.json", fixture.PublicKey, 0), "plain HTTP");
                    Reject<CryptographicException>(() => Feed.Check(Url + "?secret=value", fixture.PublicKey, 0), "query string");
                    Reject<CryptographicException>(() => Feed.Check(Url + "#frag", fixture.PublicKey, 0), "fragment");
                    Reject<CryptographicException>(() => Feed.Check("https://name@feed.example.test/w7/manifest.json", fixture.PublicKey, 0), "userinfo");
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey.Replace("</RSAKeyValue>", "<D>AA==</D></RSAKeyValue>"), 0), "private key");
                    Require(fixture.Requests == requests, "reject invalid configuration before network");

                    byte[] originalEnvelope = fixture.Envelope;
                    string json = Encoding.ASCII.GetString(originalEnvelope);
                    string payload = Convert.ToBase64String(Bytes(fixture.Manifest));
                    fixture.Envelope = Bytes(json.Replace(payload, Convert.ToBase64String(Bytes(fixture.Manifest.Replace("sequence=42", "sequence=43")))));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "tampered signed manifest");
                    fixture.Envelope = Bytes(json.Replace("\"signature\":", "\"manifest\":"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "duplicate envelope field");
                    fixture.Envelope = Bytes(json.Substring(0, json.Length - 1) + ",\"extra\":true}");
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "extra envelope field");
                    fixture.Reset();
                    fixture.Sign(fixture.Manifest.Replace("arch=x64", "arch=arm64"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "wrong platform");
                    fixture.Sign(fixture.Manifest.Replace("sequence=42", "sequence=042"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "noncanonical sequence");
                    fixture.Sign(fixture.Manifest.Replace("sequence=42", "sequence=9999999999999999999"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "sequence overflow");
                    fixture.Sign(fixture.Manifest.Replace("protocol=4", "protocol=0"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "invalid protocol");
                    fixture.Sign(fixture.Manifest.Replace("protocol=4", "protocol=5"));
                    Require(Feed.Check(Url, fixture.PublicKey, 0).Protocol == 5, "signed incompatible protocol reaches caller");
                    fixture.Sign(fixture.Manifest.Replace("version=1.2.3", "version=1.02.3"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "noncanonical version");
                    fixture.Sign(fixture.Manifest.Replace(fixture.Hash, "..\\new.exe"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "manifest path instead of hash");
                    fixture.Sign(fixture.Manifest.Replace("size=" + image.Length, "size=67108865"));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "manifest service limit");
                    fixture.Sign(fixture.Manifest.TrimEnd('\n'));
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "missing final LF");
                    fixture.Reset();
                    fixture.ReturnedUri = new Uri("https://different.example.test/w7/manifest.json");
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "redirect destination");
                    fixture.Reset();
                    fixture.Status = HttpStatusCode.Redirect;
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "redirect status");
                    fixture.Status = HttpStatusCode.NotFound;
                    Reject<WebException>(() => Feed.Check(Url, fixture.PublicKey, 0), "HTTP 404");
                    fixture.Reset();
                    fixture.EnvelopeLength = 16385;
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "oversize envelope header");
                    fixture.EnvelopeLength = -1;
                    fixture.Envelope = new byte[16385];
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "oversize envelope stream");
                    fixture.Reset();
                    fixture.EnvelopeLength = fixture.Envelope.Length + 1;
                    Reject<CryptographicException>(() => Feed.Check(Url, fixture.PublicKey, 0), "short envelope");
                    fixture.Reset();
                    using (var wrong = new RSACryptoServiceProvider(3072, new CspParameters(24)
                        { Flags = CspProviderFlags.CreateEphemeralKey }))
                    {
                        wrong.PersistKeyInCsp = false;
                        Reject<CryptographicException>(() => Feed.Check(Url, wrong.ToXmlString(false), 0), "wrong key");
                    }

                    fixture.Image = (byte[])image.Clone();
                    fixture.Image[0] ^= 1;
                    Reject<CryptographicException>(() => Feed.Download(release, output, null), "wrong service hash");
                    Require(!File.Exists(output), "wrong hash cleanup");
                    fixture.Image = new byte[image.Length - 1];
                    Reject<CryptographicException>(() => Feed.Download(release, output, null), "short service stream");
                    Require(!File.Exists(output), "short service cleanup");
                    fixture.Image = new byte[image.Length + 1];
                    Reject<CryptographicException>(() => Feed.Download(release, output, null), "oversize service stream");
                    Require(!File.Exists(output), "oversize cleanup");
                    fixture.Image = image;
                    fixture.ImageLength = image.Length - 1;
                    Reject<CryptographicException>(() => Feed.Download(release, output, null), "bad service header");
                    Require(!File.Exists(output), "bad header no staging");
                    fixture.ImageLength = -1;
                    fixture.Status = HttpStatusCode.MovedPermanently;
                    Reject<CryptographicException>(() => Feed.Download(release, output, null), "service redirect");
                    fixture.Reset();
                    fixture.ImageLength = image.Length;
                    Feed.Download(release, output, null);
                    Require(File.Exists(output), "explicit content length accepted");
                    File.Delete(output);
                }
                Console.WriteLine("PASS W7 signed manifest, HTTPS location, downgrade, image integrity and staging");
            }
            finally
            {
                // Only this invocation's unique scratch file and directory.
                if (File.Exists(output)) File.Delete(output);
                Directory.Delete(directory);
            }
        }
    }
}
#endif
