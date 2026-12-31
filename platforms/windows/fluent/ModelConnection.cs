// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace ZapIME.Fluent;

// One immutable destination and credential per explicit operation. Never put
// the key into the native view, exception text, an endpoint or an HTTP log.
internal sealed class ModelTarget
{
    private readonly string binding, sealedKey, entered;
    internal readonly bool Local;
    internal readonly string Address;

    internal ModelTarget(Guid id, bool local, string address, string sealedKey, string entered)
    {
        Local = local;
        Address = ModelRules.Address(address, local);
        this.sealedKey = sealedKey;
        this.entered = entered;
        binding = id.ToString("N") + "/" + (local ? "local/" : "cloud/") + Address;
    }

    internal ModelTarget(ModelChannel channel) : this(channel.Id, channel.Local, channel.Address, channel.SealedKey, "") { }
    internal string Seal() => sealedKey.Length != 0 ? sealedKey :
        entered.Length == 0 ? "" : ModelVault.SealKey(entered, binding);
    internal string Credential()
    {
        var key = sealedKey.Length == 0 ? entered : ModelVault.OpenKey(sealedKey, binding);
        ModelRules.Key(key, Local);
        return key;
    }
}

internal sealed record ModelResult(string[]? Models, string Selected, bool Success, string Message);

internal static class ModelConnection
{
    internal static HttpClient CreateClient(bool local)
    {
        var handler = new SocketsHttpHandler
        {
            AllowAutoRedirect = false, UseCookies = false, UseProxy = !local,
            Credentials = null, ConnectTimeout = TimeSpan.FromSeconds(8),
            MaxResponseHeadersLength = 32, MaxResponseDrainSize = 0
        };
        return new HttpClient(handler) { Timeout = Timeout.InfiniteTimeSpan };
    }

    private static async Task<JsonDocument> Request(HttpClient client, ModelTarget target,
        string key, string? model, CancellationToken token)
    {
        var url = new Uri(target.Address + (model == null ? "/models" : "/chat/completions"));
        if (target.Local && url.Host == "localhost")
            url = new UriBuilder(url) { Host = "127.0.0.1" }.Uri;
        using var request = new HttpRequestMessage(model == null ? HttpMethod.Get : HttpMethod.Post, url);
        if (key.Length != 0) request.Headers.Authorization = new AuthenticationHeaderValue("Bearer",key);
        if (model != null)
        {
            request.Content = new ByteArrayContent(JsonSerializer.SerializeToUtf8Bytes(new {
                model, messages = new[] { new { role = "user", content = "请只回复一个好字。" } }, stream = false
            }));
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/json");
        }
        using var response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, token).ConfigureAwait(false);
        if (!response.IsSuccessStatusCode)
        {
            throw new ModelProblem((int)response.StatusCode switch
            {
                >= 300 and < 400 => "服务要求跳转，已停止连接。请核对原始地址。",
                401 or 403 => "密钥无效或没有访问权限，请核对密钥和模型授权。",
                429 => "请求受限，请稍后再试或检查可用额度。",
                404 or 405 when model == null => "未找到兼容的模型列表，请核对基础地址和版本路径。",
                >= 500 => "模型服务暂时不可用，请稍后再试。",
                _ => model == null ? "无法读取模型列表，请核对地址。" : "模型未接受示例消息，请改选可对话的模型。"
            });
        }
        int limit = model == null ? 1024 * 1024 : 64 * 1024;
        if (response.Content.Headers.ContentLength > limit) throw new ModelProblem("服务返回的内容过大。");
        using var stream = await response.Content.ReadAsStreamAsync(token).ConfigureAwait(false);
        using var buffer = new MemoryStream();
        var part = new byte[8192];
        int read;
        while ((read = await stream.ReadAsync(part.AsMemory(),token).ConfigureAwait(false)) != 0)
        {
            if (buffer.Length + read > limit) throw new ModelProblem("服务返回的内容过大。");
            buffer.Write(part,0,read);
        }
        return JsonDocument.Parse(buffer.ToArray(), new JsonDocumentOptions { MaxDepth = 24 });
    }

    private static string[] List(JsonElement root, string key)
    {
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("data", out var data) ||
            data.ValueKind != JsonValueKind.Array) throw new ModelProblem("模型列表格式不兼容，请核对服务地址。");
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var row in data.EnumerateArray())
        {
            if (row.ValueKind != JsonValueKind.Object || !row.TryGetProperty("id",out var element) ||
                element.ValueKind != JsonValueKind.String || !ModelRules.ModelId(element.GetString()))
                throw new ModelProblem("模型列表包含无效名称。");
            string id = element.GetString()!;
            if (key.Length != 0 && id.Contains(key,StringComparison.Ordinal))
                throw new ModelProblem("模型列表包含异常内容，已停止读取。");
            ids.Add(id);
            if (ids.Count > ModelRules.MaxModels) throw new ModelProblem("模型过多，请精简服务的模型列表。");
        }
        return ids.ToArray();
    }

    private static bool Replied(JsonElement root) => root.ValueKind == JsonValueKind.Object &&
        root.TryGetProperty("choices",out var choices) && choices.ValueKind == JsonValueKind.Array &&
        choices.GetArrayLength() > 0 && choices[0].ValueKind == JsonValueKind.Object &&
        choices[0].TryGetProperty("message",out var msg) && msg.ValueKind == JsonValueKind.Object &&
        msg.TryGetProperty("content",out var content) && content.ValueKind == JsonValueKind.String &&
        !string.IsNullOrWhiteSpace(content.GetString());

    // A list alone never proves that a model can generate a reply. Preserve a
    // valid list on failed testing so another model can be explicitly chosen.
    internal static async Task<ModelResult> Run(ModelTarget target, string selected, bool refresh, CancellationToken cancel)
    {
        string[]? list = null;
        ModelResult Fail(string message) => new(list, selected, false, message);
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        timeout.CancelAfter(TimeSpan.FromSeconds(25));
        var token = timeout.Token;
        try
        {
            token.ThrowIfCancellationRequested();
            var key = target.Credential();
            using var client = CreateClient(target.Local);
            using (var json = await Request(client,target,key,null,token).ConfigureAwait(false))
                list = List(json.RootElement, key);
            token.ThrowIfCancellationRequested();
            if (refresh) return new(list,selected,true,list.Length == 0 ? "服务没有可选的模型。" : "模型列表已刷新。");
            if (list.Length == 0) return Fail("没有可用的模型，请核对接口和访问权限。");
            if (selected.Length == 0) selected = list[0];
            if (!list.Contains(selected)) return Fail("原模型已不可用，请重新选择后测试。");
            using var reply = await Request(client,target,key,selected,token).ConfigureAwait(false);
            token.ThrowIfCancellationRequested();
            return Replied(reply.RootElement)
                ? new(list,selected,true,"所选模型已回复测试消息。")
                : Fail("未得到有效回复，请选择可对话的模型后重试。");
        }
        catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { return Fail("等待服务超时，请检查网络或服务状态。"); }
        catch (ModelProblem error) { return Fail(error.Message); }
        catch (CryptographicException) { return Fail("无法读取本机密钥，请编辑渠道并重新填写。"); }
        catch (HttpRequestException e) when (e.HttpRequestError == HttpRequestError.SecureConnectionError || e.InnerException is AuthenticationException)
        { return Fail("无法确认证书或连接身份，请检查地址和服务证书。"); }
        catch (Exception e) when (e is HttpRequestException or IOException)
        { return Fail(target.Local ? "本机服务无法连接，请检查进程、端口和路径。" : "服务连接中断，请检查网络和地址。"); }
        catch (JsonException) { return Fail("没有收到兼容的 JSON 回复，请核对地址和模型。"); }
    }
}
