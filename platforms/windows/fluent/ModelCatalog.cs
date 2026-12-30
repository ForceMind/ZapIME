// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZapIME.Fluent;

internal sealed class ModelProblem(string message, string field = "") : Exception(message)
{
    internal string Field { get; } = field;
}

internal static class ModelRules
{
    internal const int TaskCount = 5, MaxModels = 1024, MaxChannels = 32;
    private static bool UnsafeCharacter(char c) => char.IsControl(c) ||
        char.GetUnicodeCategory(c) is UnicodeCategory.Format or UnicodeCategory.LineSeparator or UnicodeCategory.ParagraphSeparator;

    internal static string Name(string s)
    {
        if (string.IsNullOrWhiteSpace(s) || s.Length > 48 || s.Any(UnsafeCharacter))
            throw new ModelProblem("请填写 1 至 48 个字符的渠道名称。", "name");
        return s.Trim();
    }

    internal static string Address(string input, bool local)
    {
        var s = input.Trim();
        if (s.Length is < 1 or > 512 || s.Any(c => c <= 32 || c > 126 || c is '\\' or '@' or '%' or '?' or '#') ||
            !Uri.TryCreate(s, UriKind.Absolute, out var u) || u.Port <= 0 ||
            u.Scheme != "https" && !(local && u.Scheme == "http") ||
            u.HostNameType is not (UriHostNameType.IPv4 or UriHostNameType.IPv6 or UriHostNameType.Dns) ||
            !s.StartsWith(u.Scheme + "://",StringComparison.OrdinalIgnoreCase) ||
            !Regex.IsMatch(u.AbsolutePath, @"\A/[a-zA-Z0-9_./~-]*\z") ||
            s.Split('/').Any(x => x is "." or ".."))
            throw new ModelProblem(local ? "请填写本机基础地址和端口，不要带查询参数或密钥。" :
                "请填写 HTTPS 基础地址，不要带登录信息、查询参数或密钥。", "address");
        var host = u.Host;
        var literal = s.Substring(u.Scheme.Length + 3).Split('/')[0];
        if (local)
        {
            if (host is not ("localhost" or "127.0.0.1" or "[::1]") ||
                !Regex.IsMatch(literal, @"\A(localhost|127\.0\.0\.1|\[::1\])(:[0-9]{1,5})?\z", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant))
                throw new ModelProblem("本机服务只允许 127.0.0.1、localhost 或 [::1]。", "address");
        }
        else if (u.IsLoopback)
            throw new ModelProblem("连接这台电脑时，请改选本地模型服务。", "address");
        return u.GetLeftPart(UriPartial.Path).TrimEnd('/');
    }

    internal static void Key(string key, bool local)
    {
        if ((!local && key.Length == 0) || key.Length > 4096 || key.Any(c => c < 33 || c > 126))
            throw new ModelProblem("请检查 API 密钥，不要包含空格或换行。", "key");
    }

    internal static bool ModelId(string? s) =>
        !string.IsNullOrWhiteSpace(s) && s.Length <= 160 && s.Trim() == s && !s.Any(UnsafeCharacter);

    // A file is a single draft. Never import a saved proof, another credential
    // location, extra headers or task settings supplied by the file.
    internal static ModelDraft Import(byte[] bytes)
    {
        try
        {
            using var doc = JsonDocument.Parse(bytes.AsMemory(bytes.AsSpan().StartsWith("\uFEFF"u8) ? 3 : 0),
                new JsonDocumentOptions { MaxDepth = 2 });
            var fields = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var p in doc.RootElement.EnumerateObject())
                if (p.Name is not ("name" or "type" or "base_url" or "api_key") ||
                    p.Value.ValueKind != JsonValueKind.String || !fields.TryAdd(p.Name, p.Value.GetString()!))
                    throw new FormatException();
            var local = fields["type"] switch { "local" => true, "cloud" => false, _ => throw new FormatException() };
            var draft = new ModelDraft();
            draft.Name = Name(fields["name"]);
            draft.SetEndpoint(local, Address(fields["base_url"], local));
            draft.SetKey(fields.GetValueOrDefault("api_key", ""));
            if (draft.Key.Length != 0) Key(draft.Key, local);
            return draft;
        }
        catch (Exception e) when (e is JsonException or FormatException or KeyNotFoundException or InvalidOperationException or ModelProblem)
        { throw new ModelProblem("配置无效。请检查文件格式、地址和密钥，或改为手动填写。"); }
    }
}

internal sealed record ModelChannel(Guid Id, string Name, bool Local, string Address, string SealedKey,
    string[] Models, string Default, string?[] Overrides)
{
    internal string? Resolve(int task)
    {
        var id = Overrides[task] ?? Default;
        return Models.Contains(id, StringComparer.Ordinal) ? id : null;
    }

    internal ModelChannel Choose(int task, string? id)
    {
        if (id == null ? task < 0 : !Models.Contains(id, StringComparer.Ordinal))
            throw new ModelProblem("模型已不可用，请先刷新列表。");
        if (task == -1) return this with { Default = id! };
        var next = (string?[])Overrides.Clone();
        next[task] = id;
        return this with { Overrides = next };
    }
}

internal sealed record ModelCatalog(Guid Revision, Guid? Active, ModelChannel[] Channels)
{
    internal static ModelCatalog Empty => new(Guid.Empty, null, Array.Empty<ModelChannel>());
    internal ModelChannel? Current => Channels.SingleOrDefault(c => c.Id == Active);
    internal ModelCatalog Save(ModelChannel channel)
    {
        CheckName(channel.Name, channel.Id);
        var list = Channels.ToList();
        var pos = list.FindIndex(c => c.Id == channel.Id);
        if (pos >= 0) list[pos] = channel;
        else
        {
            if (list.Count >= ModelRules.MaxChannels) throw new ModelProblem("渠道数量已达上限，请先移除不用的渠道。");
            list.Add(channel);
        }
        return this with { Active = Channels.Length == 0 ? channel.Id : Active, Channels = list.ToArray() };
    }

    internal void CheckName(string name, Guid id)
    {
        if (Channels.Any(c => c.Id != id && string.Equals(c.Name, ModelRules.Name(name), StringComparison.OrdinalIgnoreCase)))
            throw new ModelProblem("这个名称已使用，请换一个渠道名称。", "name");
    }

    internal ModelCatalog Switch(Guid id) => Channels.Any(c => c.Id == id)
        ? this with { Active = id } : throw new ModelProblem("渠道已移除，请重新加载。");
    internal ModelCatalog Remove(Guid id) => this with
    {
        Active = Active == id ? null : Active,
        Channels = Channels.Where(c => c.Id != id).ToArray()
    };

    internal void Validate()
    {
        if (Revision == Guid.Empty || Channels == null || Channels.Length > ModelRules.MaxChannels ||
            Channels.Any(c => c == null) || Channels.DistinctBy(c => c.Id).Count() != Channels.Length ||
            (Active != null && Current == null)) throw new FormatException();
        foreach (var c in Channels)
        {
            if (c.Id == Guid.Empty || ModelRules.Name(c.Name) != c.Name || ModelRules.Address(c.Address,c.Local) != c.Address ||
                c.SealedKey == null || (!c.Local && c.SealedKey.Length == 0) || c.SealedKey.Length > 16384 ||
                c.Models == null || c.Models.Length > ModelRules.MaxModels || !c.Models.All(ModelRules.ModelId) ||
                c.Models.Distinct(StringComparer.Ordinal).Count() != c.Models.Length ||
                !ModelRules.ModelId(c.Default) || c.Overrides == null || c.Overrides.Length != ModelRules.TaskCount ||
                c.Overrides.Any(t => t != null && !ModelRules.ModelId(t))) throw new FormatException();
            CheckName(c.Name,c.Id);
        }
    }
}

// Editing uses a separate snapshot. Once the destination changes, changing it
// back cannot resurrect a previous credential or a successful test.
internal sealed class ModelDraft
{
    internal readonly ModelChannel? Original;
    internal readonly Guid Id;
    internal string Name = "";
    internal bool Local { get; private set; }
    internal string Address { get; private set; } = "";
    internal string Key { get; private set; } = "";
    internal bool ReuseKey { get; private set; }
    internal string[] Models { get; private set; } = Array.Empty<string>();
    internal string Selected { get; private set; } = "";
    private string verified = "";
    private bool changed;
    internal bool Dirty => Original == null ? changed || Name != "" : changed || Name != Original.Name;
    internal bool Verified => verified != "" && Selected == verified && Models.Contains(Selected);
    internal int Version { get; private set; }

    internal ModelDraft(ModelChannel? channel = null)
    {
        Original = channel;
        Id = channel?.Id ?? Guid.NewGuid();
        if (channel == null) return;
        Name = channel.Name;
        Address = channel.Address;
        Local = channel.Local;
        ReuseKey = channel.SealedKey.Length != 0;
        Models = channel.Models;
        Selected = channel.Default;
        verified = Selected;
    }

    private void Invalidate()
    {
        Version++; changed = true; verified = Selected = "";
        Models = Array.Empty<string>();
    }

    internal void SetEndpoint(bool local, string address)
    {
        if (Local == local && Address == address) return;
        Local = local; Address = address; Key = ""; ReuseKey = false;
        Invalidate();
    }

    internal void SetKey(string key)
    {
        if (Key == key && !ReuseKey) return;
        ReuseKey = false; Key = key;
        Invalidate();
    }

    internal void Select(string id)
    {
        if (!Models.Contains(id)) throw new ModelProblem("请重新选择可用模型。");
        if (Selected != id) { changed = true; Version++; Selected = id; }
    }

    internal ModelTarget Target()
    {
        ModelRules.Name(Name);
        var address = ModelRules.Address(Address, Local);
        if (!ReuseKey) ModelRules.Key(Key, Local);
        return new ModelTarget(Id, Local, address, ReuseKey ? Original!.SealedKey : "", Key);
    }

    internal int BeginTest()
    {
        verified = "";
        return ++Version;
    }
    internal void Apply(int version, ModelResult result)
    {
        if (Version != version) return;
        if (result.Models != null)
        {
            Models = result.Models;
            Selected = result.Selected;
        }
        verified = result.Success ? result.Selected : "";
    }
    internal ModelChannel Freeze()
    {
        if (!Verified) throw new ModelProblem("请先测试所选模型。");
        var t = Target();
        bool same = Original != null && Original.Local == Local && Original.Address == t.Address;
        return new ModelChannel(Id, ModelRules.Name(Name), Local, t.Address, t.Seal(),
            Models, Selected, same ? Original!.Overrides : new string?[ModelRules.TaskCount]);
    }
}
