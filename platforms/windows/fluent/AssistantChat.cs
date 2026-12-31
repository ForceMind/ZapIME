// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace ZapIME.Fluent;

// A draft never carries a credential. The current channel is resolved again
// immediately before a request. No messages are stored outside this window.
internal sealed record ChatDestination(Guid Channel, string Name, bool Local, string Address, string Model)
{
    internal static ChatDestination Resolve(ModelCatalog book)
    {
        var c = book.Current ?? throw new ModelProblem("还没有连接模型服务，请先打开模型管理。");
        return new(c.Id,c.Name,c.Local,c.Address,c.Resolve(0) ??
            throw new ModelProblem("对话模型已下架，请在模型管理中重新选择。"));
    }

    internal bool Same(ChatDestination other) => Channel == other.Channel && Local == other.Local &&
        Address == other.Address && Model == other.Model;
}

internal sealed record ChatPrompt(string Question, string Selection)
{
    internal string Content => Selection.Length == 0 ? Question : Question + "\n\n选中文字：\n" + Selection;
}

internal sealed record ChatExchange(ChatPrompt Prompt, string Answer);

internal sealed class ChatRequest
{
    internal const int MaxQuestion = 8192, MaxSelection = 16384, MaxAnswer = 32768;
    internal readonly ChatDestination Destination;
    internal readonly ChatPrompt Prompt;
    internal readonly IReadOnlyList<ChatExchange> History;

    internal ChatRequest(ChatDestination destination, IEnumerable<ChatExchange> history, ChatPrompt prompt)
    {
        Destination = destination;
        Prompt = prompt;
        History = Array.AsReadOnly(history.ToArray());
        if (string.IsNullOrWhiteSpace(prompt.Question)) throw new ModelProblem("请先输入问题。");
        if (prompt.Question.Length > MaxQuestion || prompt.Selection.Length > MaxSelection ||
            History.Count >= 32 || History.Sum(x => x.Prompt.Content.Length + x.Answer.Length) + prompt.Content.Length > 65536)
            throw new ModelProblem("发送范围过大，请缩短问题或选文，或关闭浮窗重新提问。");
    }

    internal byte[] Payload()
    {
        var messages = new List<object>();
        foreach (var turn in History)
        {
            messages.Add(new { role = "user", content = turn.Prompt.Content });
            messages.Add(new { role = "assistant", content = turn.Answer });
        }
        messages.Add(new { role = "user", content = Prompt.Content });
        return JsonSerializer.SerializeToUtf8Bytes(new { model = Destination.Model, messages, stream = true });
    }
}

// Only a complete answer joins the next prompt. Stop detaches the request
// synchronously, before cancellation callbacks and queued UI work can run.
internal sealed class ChatSession
{
    private readonly List<ChatExchange> history = new();
    private readonly StringBuilder answer = new();
    internal IReadOnlyList<ChatExchange> History => history;
    internal ChatRequest? Last { get; private set; }
    internal bool Running { get; private set; }
    internal bool Complete { get; private set; }
    internal string Answer => answer.ToString();
    internal bool Begin(ChatRequest request)
    {
        if (Running || Last == request || (Last != null && !Last.Destination.Same(request.Destination)) ||
            !history.SequenceEqual(request.History)) return false;
        Last = request;
        Running = true;
        Complete = false;
        answer.Clear();
        return true;
    }
    internal bool Append(ChatRequest request, string chunk)
    {
        if (!Running || request != Last) return false;
        answer.Append(chunk);
        return true;
    }
    internal bool End(ChatRequest request, bool success)
    {
        if (!Running || request != Last) return false;
        Running = false;
        Complete = success && !string.IsNullOrWhiteSpace(Answer);
        if (Complete) history.Add(new(request.Prompt,Answer));
        return true;
    }
    internal void EditAgain()
    {
        if (Running || Complete) return;
        Last = null;
        answer.Clear();
        Complete = history.Count != 0;
        if (Complete) answer.Append(history[^1].Answer);
    }
}

internal static class ChatConnection
{
    internal const int MaxBytes = 2 * 1024 * 1024;
    private const string Interrupted = "回答中途断开，已收到的内容不完整。";
    private const string Invalid = "服务没有返回兼容的文字回复，请检查模型设置。";
    private static ModelProblem Failure(int status) => new(status switch {
        >= 300 and < 400 => "服务要求跳转，已停止连接，请核对原始地址。",
        401 or 403 => "服务拒绝访问，请在模型管理中核对凭据和权限。",
        404 => "未找到服务或对话模型，请检查接口地址并刷新模型列表。",
        413 => "内容超出服务容量，请缩短问题或选文。",
        429 => "已达请求或额度限制，请稍后再试。",
        >= 500 => "模型服务暂时不可用，请稍后再试。",
        _ => "模型未接受请求，请检查模型及发送范围。"
    });

    internal static async Task<string?> Run(ChatRequest frozen, Action<string> emit, CancellationToken cancel)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        timeout.CancelAfter(TimeSpan.FromSeconds(120));
        var token = timeout.Token;
        try
        {
            token.ThrowIfCancellationRequested();
            var book = ModelVault.Load();
            if (!frozen.Destination.Same(ChatDestination.Resolve(book)))
                return "接收服务已改变，未发送。请重新核对。";
            var target = new ModelTarget(book.Current!);
            var key = target.Credential();
            using var client = ModelConnection.CreateClient(target.Local);
            var url = new Uri(target.Address + "/chat/completions");
            if (target.Local && url.Host == "localhost") url = new UriBuilder(url) { Host = "127.0.0.1" }.Uri;
            using var request = new HttpRequestMessage(HttpMethod.Post,url);
            if (key.Length != 0) request.Headers.Authorization = new AuthenticationHeaderValue("Bearer",key);
            request.Headers.Accept.Add(new MediaTypeWithQualityHeaderValue("text/event-stream"));
            request.Content = new ByteArrayContent(frozen.Payload());
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/json");
            token.ThrowIfCancellationRequested();
            using var response = await client.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,token).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode) throw Failure((int)response.StatusCode);
            if (response.Content.Headers.ContentLength > MaxBytes) throw new ModelProblem("回复过大，已停止接收。");
            using var stream = await response.Content.ReadAsStreamAsync(token).ConfigureAwait(false);
            var media = response.Content.Headers.ContentType?.MediaType;
            await Receive(stream,string.Equals(media,"application/json",StringComparison.OrdinalIgnoreCase),emit,token).ConfigureAwait(false);
            token.ThrowIfCancellationRequested();
            return null;
        }
        catch (OperationCanceledException) { return cancel.IsCancellationRequested ? "已停止生成。" : "等待回复超时，服务可能已处理请求。"; }
        catch (ModelProblem ex) { return ex.Message; }
        catch (CryptographicException) { return "本机配置无法解密，请检查模型管理。"; }
        catch (HttpRequestException ex) when (ex.HttpRequestError == HttpRequestError.SecureConnectionError || ex.InnerException is AuthenticationException)
        { return "无法确认证书或连接身份，请核对地址。"; }
        catch (Exception ex) when (ex is IOException or HttpRequestException)
        { return frozen.Destination.Local ? "本机模型服务没有响应，请检查服务和端口。" : "连接中断，请检查网络。"; }
        catch (Exception ex) when (ex is JsonException or DecoderFallbackException or InvalidOperationException or FormatException or KeyNotFoundException)
        { return Invalid; }
        catch (UnauthorizedAccessException) { return "无法访问模型配置，请检查模型管理。"; }
    }

    // Bound raw bytes even if a peer never terminates a line. Decode each SSE
    // event only once it is complete, independent of network chunk boundaries.
    internal static async Task Receive(Stream stream, bool json, Action<string> emit, CancellationToken token)
    {
        int total = 0, chars = 0;
        bool text = false, finished = false;
        var bytes = new byte[8192];
        var frame = new MemoryStream();
        var utf8 = new UTF8Encoding(false,true);
        var data = new StringBuilder();
        bool ReadEvent(string value)
        {
            token.ThrowIfCancellationRequested();
            if (value == "[DONE]") return true;
            using var doc = JsonDocument.Parse(value,new JsonDocumentOptions { MaxDepth = 24 });
            var root = doc.RootElement;
            if (root.TryGetProperty("error",out _)) throw new ModelProblem(Interrupted);
            var choices = root.GetProperty("choices");
            if (choices.GetArrayLength() == 0) return false;
            var choice = choices[0];
            if (choice.TryGetProperty("index",out var index) && index.GetInt32() != 0) throw new ModelProblem(Invalid);
            if (choice.TryGetProperty(json ? "message" : "delta",out var message) &&
                message.ValueKind == JsonValueKind.Object && message.TryGetProperty("content",out var body) &&
                body.GetString() is { Length: > 0 } part)
            {
                if (finished || part.Contains('\0')) throw new ModelProblem(Invalid);
                if ((chars += part.Length) > ChatRequest.MaxAnswer) throw new ModelProblem("回复过长，已停止接收。");
                if (!string.IsNullOrWhiteSpace(part)) text = true;
                emit(part);
            }
            if (choice.TryGetProperty("finish_reason",out var reason) && reason.ValueKind != JsonValueKind.Null)
            {
                if (reason.GetString() != "stop") throw new ModelProblem("模型未完成回答，请检查已收到的片段。");
                finished = true;
            }
            return false;
        }
        bool Line()
        {
            var line = utf8.GetString(frame.GetBuffer(),0,(int)frame.Length).TrimStart('\uFEFF');
            frame.SetLength(0);
            if (line.StartsWith("data:",StringComparison.Ordinal))
            {
                if (data.Length > 0) data.Append('\n');
                data.Append(line.AsSpan(line.StartsWith("data: ",StringComparison.Ordinal) ? 6 : 5));
            }
            else if (line.Length == 0 && data.Length > 0)
            {
                string value = data.ToString();
                data.Clear();
                return ReadEvent(value);
            }
            return false;
        }
        bool done = false, cr = false;
        while (!done)
        {
            int n = await stream.ReadAsync(bytes.AsMemory(),token).ConfigureAwait(false);
            if (n == 0) break;
            if ((total += n) > MaxBytes) throw new ModelProblem("回复过大，已停止接收。");
            if (json) { frame.Write(bytes,0,n); continue; }
            for (int i=0; i<n; ++i)
            {
                byte b = bytes[i];
                if (b == 10 && cr) { cr = false; continue; }
                cr = b == 13;
                if (cr || b == 10)
                {
                    if (Line()) { done = true; break; }
                }
                else frame.WriteByte(b);
            }
        }
        token.ThrowIfCancellationRequested();
        if (json) ReadEvent(utf8.GetString(frame.GetBuffer(),0,(int)frame.Length));
        else if (!done && (!finished || data.Length != 0 || frame.Length != 0)) throw new ModelProblem(Interrupted);
        if (!text) throw new ModelProblem(Invalid);
    }
}
