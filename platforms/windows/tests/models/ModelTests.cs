// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using ZapIME.Fluent;

internal static class ModelTests
{
    private static readonly string Key = Guid.NewGuid().ToString("N");
    private const string Models = """{"data":[{"id":"first"},{"id":"second"},{"id":"first"}]}""";
    private const string Reply = """{"choices":[{"message":{"role":"assistant","content":"好"}}]}""";
    private static void Check(bool ok,string label)
    {
        if (!ok) throw new Exception(label);
    }
    private static void Reject<T>(Action op) where T:Exception
    {
        try { op(); } catch (T) { return; }
        throw new Exception("Expected " + typeof(T).Name);
    }
    private static void Rules()
    {
        Check(ModelRules.Address("https://SERVER.example:443/custom/v1/",false) == "https://server.example/custom/v1","canonical address");
        foreach (var bad in new[]{"http://server.example/v1","https://user@server.example","https://server.example/v1?x=a",
                 "https://server.example/#key","https://server.example/../v1","https://127.0.0.1","https://host/a%2fb","https://host:0"})
            Reject<ModelProblem>(()=>ModelRules.Address(bad,false));
        foreach (var bad in new[]{"https://remote.example","http://localhost.example","http://127.0.0.1:11434@remote.example",
            "http://127.1:5", "http://localhost\\@remote.example/","http://[::2]"})
            Reject<ModelProblem>(()=>ModelRules.Address(bad,true));
        Check(ModelRules.Address("http://[::1]:8001/v1",true)=="http://[::1]:8001/v1","ipv6");
        Reject<ModelProblem>(()=>ModelRules.Key("a\r\nb",false));
        Reject<ModelProblem>(()=>ModelRules.Key("",false));
        Reject<ModelProblem>(()=>ModelRules.Import("""{"name":"a","name":"b","type":"cloud","base_url":"https://example.com"}"""u8.ToArray()));
        Reject<ModelProblem>(()=>ModelRules.Import("""{"name":"a","type":"cloud","base_url":"https://example.com","verified":true}"""u8.ToArray()));
        Console.WriteLine("PASS model endpoints, type separation and import fields");
    }

    private static async Task Respond(TcpListener listener, int status,string body,bool post=false,
        CancellationTokenSource? stop=null)
    {
        using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(8));
        using var peer=await listener.AcceptTcpClientAsync(timeout.Token);
        using var stream=peer.GetStream();
        using var reader=new StreamReader(stream,Encoding.ASCII,leaveOpen:true);
        Check(await reader.ReadLineAsync(timeout.Token)==(post?"POST /v1/chat/completions HTTP/1.1":"GET /v1/models HTTP/1.1"),"request path");
        int length=0; bool bearer=false;
        while(await reader.ReadLineAsync(timeout.Token) is { Length:>0 } h)
        {
            if(h.StartsWith("Content-Length: "))length=int.Parse(h.Substring(16));
            if(h.StartsWith("Authorization: "))bearer=h=="Authorization: Bearer "+Key;
        }
        Check(bearer,"scoped auth");
        if(post)
        {
            Check(length is >0 and <1024,"bounded fixture");
            var chars=new char[length];
            Check(await reader.ReadBlockAsync(chars.AsMemory(),timeout.Token)==length,"complete test body");
            var root=JsonSerializer.Deserialize<JsonElement>(new string(chars));
            Check(root.EnumerateObject().Count()==3 && root.GetProperty("model").GetString()=="first" &&
                !root.GetProperty("stream").GetBoolean() && root.GetProperty("messages").GetArrayLength()==1 &&
                root.GetProperty("messages")[0].GetProperty("content").GetString()=="请只回复一个好字。","synthetic payload only");
        }
        if(stop!=null){stop.Cancel();return;}
        var bytes=Encoding.UTF8.GetBytes(body);
        string extra=status==302?"Location: /not-allowed\r\n":"";
        var header=$"HTTP/1.1 {status} Response\r\n{extra}Content-Type: application/json\r\nConnection: close\r\nContent-Length: {bytes.Length}\r\n\r\n";
        await stream.WriteAsync(Encoding.ASCII.GetBytes(header),timeout.Token);
        await stream.WriteAsync(bytes,timeout.Token);
    }

    private static async Task<ModelChannel> Network(TcpListener listener,string address,string dir)
    {
        var path=Path.Combine(dir,"test.json");
        File.WriteAllBytes(path,JsonSerializer.SerializeToUtf8Bytes(new {type="local",name="test",base_url=address,api_key=Key}));
        var draft=ModelVault.Import(path);
        File.Delete(path);
        Check(!draft.Verified&&!listener.Pending(),"import is inert");
        Reject<ModelProblem>(()=>draft.Freeze());
        var target=draft.Target();
        async Task<ModelResult> Request(int status, string data, string? reply=null,bool refresh=false)
        {
            var task=ModelConnection.Run(target,"",refresh,CancellationToken.None);
            await Respond(listener,status,data);
            if(reply!=null)await Respond(listener,200,reply,true);
            var result=await task;
            Check(!result.Message.Contains(Key)&&!listener.Pending(),"no echo or extra requests");
            return result;
        }
        Check(!(await Request(302,Key)).Success,"no redirect");
        Check(!(await Request(401,Key)).Success,"denied");
        Check(!(await Request(429,Key)).Success,"rate limit");
        Check(!(await Request(200,"{}")).Success,"invalid list");
        Check(!(await Request(200,"{\"data\":[]}")).Success,"empty list");
        Check(!(await Request(200,"{\"data\":[{\"id\":\""+Key+"\"}]}")).Success,"key not displayed");
        var list=await Request(200,Models,null,true);
        Check(list.Success&&list.Models!.Length==2,"list without chat");
        var fail=await Request(200,Models,"{\"choices\":[]}");
        Check(!fail.Success&&fail.Models!.Length==2,"keep list on no reply");
        using(var cancel=new CancellationTokenSource())
        {
            var request=ModelConnection.Run(target,"",false,cancel.Token);
            await Respond(listener,200,Models,false,cancel);
            try{await request;throw new Exception("late result");}catch(OperationCanceledException){}
        }
        var old=draft.BeginTest();
        var ok=await Request(200,Models,Reply);
        Check(ok.Success&&ok.Selected=="first","real reply");
        draft.SetEndpoint(true,address+"/new");
        draft.Apply(old,ok);
        Check(!draft.Verified&&draft.Key==""&&draft.Models.Length==0,"late response ignored");
        draft.SetEndpoint(true,address);
        draft.SetKey(Key);
        draft.Apply(draft.BeginTest(),ok);
        draft.Select("second");
        Reject<ModelProblem>(()=>draft.Freeze());
        draft.Select("first");
        Console.WriteLine("PASS model loopback GET + POST, no retry, errors, cancel and invalidation");
        return draft.Freeze();
    }

    private static void Storage(ModelChannel channel,string scope)
    {
        var cancel=CancellationToken.None;
        var first=ModelVault.Write(ModelCatalog.Empty.Save(channel),cancel);
        var path=Path.Combine(scope,"windows","models.dat");
        var raw=File.ReadAllBytes(path);
        Check(!Encoding.UTF8.GetString(raw).Contains(Key)&&!Encoding.UTF8.GetString(raw).Contains(channel.Address),"no plaintext");
        var book=ModelVault.Load();
        Check(new ModelTarget(book.Current!).Credential()==Key&&first.Revision==book.Revision,"reopen");
        Reject<CryptographicException>(()=>new ModelTarget(channel with {Address=channel.Address+"/other"}).Credential());
        var edit=new ModelDraft(book.Current);
        Check(edit.ReuseKey&&edit.Verified,"rename preserves binding");
        edit.SetEndpoint(true,channel.Address+"/other");
        edit.SetEndpoint(true,channel.Address);
        Check(!edit.Verified&&!edit.ReuseKey&&edit.Key=="","no key resurrection");
        var second=channel with {Id=Guid.NewGuid(),Name="another",SealedKey=""};
        var task=channel.Choose(3,"first").Choose(-1,"second");
        Check(task.Resolve(3)=="first"&&task.Resolve(0)=="second","independent defaults");
        var missing=task with {Models=new[]{"second"}};
        Check(missing.Resolve(3)==null && missing.Choose(3,null).Resolve(3)=="second","missing model needs user choice");
        var updated=ModelVault.Write(book.Save(task).Save(second),cancel);
        Check(updated.Active==channel.Id,"no auto switch");
        Reject<ModelProblem>(()=>ModelVault.Write(book,cancel));
        Reject<ModelProblem>(()=>updated.Save(second with {Name=channel.Name}));
        Reject<OperationCanceledException>(()=>ModelVault.Write(updated,new CancellationToken(true)));
        Check(ModelVault.Load().Revision==updated.Revision,"cancel preserves revision");
        var switched=ModelVault.Write(updated.Switch(second.Id),cancel);
        Check(switched.Current!.SealedKey==""&&switched.Current.Overrides[3]==null,"isolated assignment");
        var removed=ModelVault.Write(switched.Remove(second.Id),cancel);
        Check(ModelVault.Load().Current==null&&removed.Channels.Length==1,"no fallback on removal");
        var last=ModelVault.Write(removed.Switch(channel.Id).Remove(channel.Id),cancel);
        Check(last.Current==null&&ModelVault.Load().Channels.Length==0,"remove last");
        File.WriteAllBytes(path,new byte[]{1,2,3});
        Reject<CryptographicException>(()=>ModelVault.Write(last,cancel));
        Check(File.ReadAllBytes(path).Length==3,"no overwrite on damage");
        Console.WriteLine("PASS model vault DPAPI, restart, tasks, missing model, switching, removal and write guards");
    }

    public static async Task Main()
    {
        Rules();
        var id=Guid.NewGuid().ToString("N");
        Environment.SetEnvironmentVariable("ZAPIME_TEST_LIBRARY_ID",id);
        var dir=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"ZapIME","isolated",id);
        if(Directory.Exists(dir))throw new Exception("unexpected fixture directory");
        using var listener=new TcpListener(IPAddress.Loopback,0);
        listener.Start();
        var address=$"http://127.0.0.1:{((IPEndPoint)listener.LocalEndpoint).Port}/v1";
        try
        {
            Check(ModelVault.Load().Channels.Length==0,"isolated");
            Directory.CreateDirectory(dir);
            Storage(await Network(listener,address,dir),dir);
        }
        finally
        {
            File.Delete(Path.Combine(dir,"test.json"));
            File.Delete(Path.Combine(dir,"windows","models.dat"));
            if(Directory.Exists(Path.Combine(dir,"windows")))Directory.Delete(Path.Combine(dir,"windows"));
            if(Directory.Exists(dir))Directory.Delete(dir);
        }
    }
}
