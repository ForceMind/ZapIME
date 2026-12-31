// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;

namespace ZapIME.Fluent;

// Only the settings worker opens this store. No account routes, model requests,
// passwords or file contents are sent to the native input service.
internal static class ModelVault
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Blob { internal int Size; internal IntPtr Data; }

    [DllImport("crypt32.dll", ExactSpelling = true)]
    private static extern bool CryptProtectData(ref Blob data, IntPtr description, ref Blob entropy,
        IntPtr reserved, IntPtr prompt, int flags, out Blob result);
    [DllImport("crypt32.dll", ExactSpelling = true)]
    private static extern bool CryptUnprotectData(ref Blob data, IntPtr description, ref Blob entropy,
        IntPtr reserved, IntPtr prompt, int flags, out Blob result);
    [DllImport("kernel32.dll", ExactSpelling = true)]
    private static extern IntPtr LocalFree(IntPtr ptr);

    private const int MaxBytes = 4 * 1024 * 1024;
    private const string Scope = "ZapIME.Windows.ModelCatalog.v1";

    private static byte[] Protect(byte[] bytes, string purpose, bool protect)
    {
        var entropy = Encoding.UTF8.GetBytes(purpose);
        var src = GCHandle.Alloc(bytes, GCHandleType.Pinned);
        var extra = GCHandle.Alloc(entropy, GCHandleType.Pinned);
        var result = new Blob();
        try
        {
            var input = new Blob { Size = bytes.Length, Data = src.AddrOfPinnedObject() };
            var context = new Blob { Size = entropy.Length, Data = extra.AddrOfPinnedObject() };
            // CRYPTPROTECT_UI_FORBIDDEN with current-user protection.
            bool ok = protect
                ? CryptProtectData(ref input, IntPtr.Zero, ref context, IntPtr.Zero, IntPtr.Zero, 1, out result)
                : CryptUnprotectData(ref input, IntPtr.Zero, ref context, IntPtr.Zero, IntPtr.Zero, 1, out result);
            if (!ok || result.Size <= 0 || result.Size > MaxBytes || result.Data == IntPtr.Zero)
                throw new CryptographicException();
            var output = new byte[result.Size];
            Marshal.Copy(result.Data, output, 0, result.Size);
            return output;
        }
        finally
        {
            if (result.Data != IntPtr.Zero)
            {
                if (!protect && result.Size > 0) Marshal.Copy(new byte[result.Size],0,result.Data,result.Size);
                LocalFree(result.Data);
            }
            extra.Free(); src.Free();
            CryptographicOperations.ZeroMemory(bytes);
        }
    }

    internal static string SealKey(string key, string binding) =>
        Convert.ToBase64String(Protect(Encoding.UTF8.GetBytes(key), Scope + "/key/" + binding, true));
    internal static string OpenKey(string box, string binding)
    {
        var plain = Protect(Convert.FromBase64String(box), Scope + "/key/" + binding, false);
        try { return Encoding.UTF8.GetString(plain); }
        finally { CryptographicOperations.ZeroMemory(plain); }
    }

    private static string Location(bool create)
    {
        var dir = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (!Path.IsPathFullyQualified(dir)) throw new IOException();
        void Descend(string component)
        {
            dir = Path.Combine(dir, component);
            if (create) Directory.CreateDirectory(dir);
            Safe(dir, true);
        }
        Descend("ZapIME");
        if (Environment.GetEnvironmentVariable("ZAPIME_TEST_LIBRARY_ID") is string id)
        {
            if (!Regex.IsMatch(id, @"\A[0-9a-f]{32}\z")) throw new IOException();
            Descend("isolated");
            Descend(id);
        }
        Descend("windows");
        return Path.Combine(dir, "models.dat");
    }

    private static void Safe(string path, bool directory)
    {
        try
        {
            var attrs = File.GetAttributes(path);
            if (attrs.HasFlag(FileAttributes.ReparsePoint) || attrs.HasFlag(FileAttributes.Directory) != directory)
                throw new IOException();
        }
        catch (FileNotFoundException) { }
        catch (DirectoryNotFoundException) { }
    }

    private static byte[] Read(string path, int limit)
    {
        Safe(path, false);
        using var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete);
        if (f.Length <= 0 || f.Length > limit) throw new FormatException();
        var bytes = new byte[(int)f.Length];
        f.ReadExactly(bytes);
        return bytes;
    }

    internal static ModelDraft Import(string path)
    {
        if (!Path.IsPathFullyQualified(path) || path.StartsWith(@"\\",StringComparison.Ordinal) ||
            !string.Equals(Path.GetExtension(path), ".json", StringComparison.OrdinalIgnoreCase))
            throw new ModelProblem("请从这台电脑选择一个 JSON 文件。");
        var bytes = Read(path, 32768);
        try { return ModelRules.Import(bytes); }
        finally { CryptographicOperations.ZeroMemory(bytes); }
    }

    internal static long Stamp() => File.GetLastWriteTimeUtc(Location(false)).Ticks;

    internal static ModelCatalog Load()
    {
        var path = Location(false);
        byte[] encrypted;
        try { encrypted = Read(path, MaxBytes); }
        catch (FileNotFoundException) { return ModelCatalog.Empty; }
        catch (DirectoryNotFoundException) { return ModelCatalog.Empty; }
        var bytes = Protect(encrypted, Scope, false);
        try
        {
            var data = JsonSerializer.Deserialize<ModelCatalog>(bytes) ?? throw new FormatException();
            data.Validate();
            return data;
        }
        finally { CryptographicOperations.ZeroMemory(bytes); }
    }

    internal static ModelCatalog Write(ModelCatalog next, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        var path = Location(true);
        Safe(path + ".lock", false);
        using var gate = new FileStream(path + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None,
            1, FileOptions.DeleteOnClose);
        if (Load().Revision != next.Revision)
            throw new ModelProblem("配置已在别处更新，请重新加载。");
        var saved = next with { Revision = Guid.NewGuid() };
        saved.Validate();
        var encrypted = Protect(JsonSerializer.SerializeToUtf8Bytes(saved), Scope, true);
        var temp = path + ".tmp";
        Safe(temp,false);
        bool owned = false;
        try
        {
            // Both files are encrypted. A crash can leave a staging file, never
            // a partially written active catalog or plaintext recovery copy.
            File.Delete(temp);
            using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                owned = true;
                output.Write(encrypted);
                output.Flush(true);
            }
            token.ThrowIfCancellationRequested();
            File.Move(temp, path, true);
            owned = false;
            return saved;
        }
        finally { if (owned) File.Delete(temp); }
    }
}
