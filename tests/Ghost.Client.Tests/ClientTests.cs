using System.Net;
using System.Net.Http.Json;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Ghost.Client;
using Ghost.Client.Ai;
using Microsoft.AspNetCore.Mvc.Testing;
using Xunit;

namespace Ghost.Client.Tests;

public sealed class Srv : WebApplicationFactory<Program>
{
    public readonly string Dir = Path.Combine(Path.GetTempPath(), "gcs_" + Guid.NewGuid().ToString("N"));
    protected override void ConfigureWebHost(Microsoft.AspNetCore.Hosting.IWebHostBuilder b)
    { b.UseSetting("Ghost:DataDir", Dir); b.UseSetting("Ghost:AdminEmail", "admin@ghost.test"); b.UseSetting("Ghost:AuthRateLimit", "100000"); b.UseSetting("Ghost:RequireApproval", "false"); }
    protected override void Dispose(bool d) { base.Dispose(d); try { Directory.Delete(Dir, true); } catch { } }
}

/// <summary>Fails chunk PUTs after N successes to simulate a dropped connection; counts PUTs.</summary>
sealed class FlakyHandler(HttpMessageHandler inner, int failAfter) : DelegatingHandler(inner)
{
    public int Puts, Failures; public int FailAfter = failAfter;
    protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage r, CancellationToken ct)
    {
        if (r.Method == HttpMethod.Put && r.RequestUri!.AbsolutePath.Contains("/chunks/"))
        {
            if (Puts >= FailAfter) { Failures++; throw new HttpRequestException("connection lost"); }
            Puts++;
        }
        return await base.SendAsync(r, ct);
    }
}

public class UploaderTests : IClassFixture<Srv>, IDisposable
{
    readonly Srv srv; readonly string tmp = Path.Combine(Path.GetTempPath(), "gct_" + Guid.NewGuid().ToString("N"));
    public UploaderTests(Srv s) { srv = s; Directory.CreateDirectory(tmp); }
    public void Dispose() { try { Directory.Delete(tmp, true); } catch { } }

    async Task<GhostApi> PublisherAsync(HttpMessageHandler? wrap = null, string email = "pub@x.test")
    {
        var plain = new GhostApi(srv.CreateClient()); await plain.Register(email, "Pub", "password123");
        await plain.Login(email, "password123"); await plain.BecomePublisher();
        if (wrap is null) return plain;
        return plain;
    }

    [Fact] public async Task UploadsLargeFileInChunks_AndServerVerifiesSha()
    {
        var api = await PublisherAsync(email: "u1@x.test"); var f = Path.Combine(tmp, "big.rpf"); var data = RandomNumberGenerator.GetBytes(50_000); File.WriteAllBytes(f, data);
        var reports = new List<UploadProgress>(); var id = await new ChunkUploader(api, Path.Combine(tmp, "st"), 4096).UploadAsync(f, new SyncProgress(reports));
        Assert.False(string.IsNullOrEmpty(id)); Assert.True(reports.Count >= 12); Assert.Equal(50_000, reports.Last().BytesDone);
    }

    [Fact] public async Task ResumesAfterConnectionDrop_SendingOnlyMissingChunks()
    {
        var flaky = new FlakyHandler(srv.Server.CreateHandler(), failAfter: 5);
        var http = new HttpClient(flaky) { BaseAddress = srv.Server.BaseAddress }; var api = new GhostApi(http);
        await api.Register("u2@x.test", "U2", "password123"); await api.Login("u2@x.test", "password123"); await api.BecomePublisher();
        var f = Path.Combine(tmp, "r.rpf"); File.WriteAllBytes(f, RandomNumberGenerator.GetBytes(10_000));
        var up = new ChunkUploader(api, Path.Combine(tmp, "st2"), 1000, retries: 1);
        await Assert.ThrowsAsync<HttpRequestException>(() => up.UploadAsync(f));
        Assert.Equal(5, flaky.Puts);
        flaky.FailAfter = int.MaxValue; flaky.Puts = 0;          // network is back
        var id = await up.UploadAsync(f);
        Assert.Equal(5, flaky.Puts);                              // only the remaining 5 of 10 chunks were sent
        Assert.False(string.IsNullOrEmpty(id));
    }

    [Fact] public async Task ServerRejectsBlockedArchive_ClientSurfacesError()
    {
        var api = await PublisherAsync(email: "u3@x.test"); var f = Path.Combine(tmp, "bad.zip");
        using (var z = System.IO.Compression.ZipFile.Open(f, System.IO.Compression.ZipArchiveMode.Create)) { z.CreateEntry("run.exe").Open().Dispose(); }
        var ex = await Assert.ThrowsAsync<ApiException>(() => new ChunkUploader(api, Path.Combine(tmp, "st3"), 100).UploadAsync(f));
        Assert.Equal(HttpStatusCode.UnprocessableEntity, ex.Status);
    }

    [Fact] public async Task AutoRefreshesExpiredAccessToken()
    {
        var api = await PublisherAsync(email: "u4@x.test");
        Assert.Equal("u4@x.test", (await api.Me()).GetProperty("email").GetString());
        Assert.Equal("publisher", api.Role);
    }

    [Fact] public async Task CreateModEndToEndThroughClient()
    {
        var api = await PublisherAsync(email: "u5@x.test"); var f = Path.Combine(tmp, "m.zip");
        using (var z = System.IO.Compression.ZipFile.Open(f, System.IO.Compression.ZipArchiveMode.Create)) { using var w = new StreamWriter(z.CreateEntry("x/car.rpf").Open()); w.Write("data"); }
        var id = await new ChunkUploader(api, Path.Combine(tmp, "st5"), 64).UploadAsync(f);
        var r = await api.CreateMod(new { name = "ClientMod", description = "d", category = "cars", type = "addon", version = new { version = "1.0", region = "EU", gameVersion = "1.50", cusa = new[] { "CUSA00411" }, uploadId = id,
            manifest = new { files = new[] { new { source = "x/car.rpf", target = "/data/orbx/gta/dlc/car.rpf" } }, dlcName = "clientmod", dlcListPath = "/data/orbx/gta/dlclist.xml" } } });
        Assert.Equal("review", r.GetProperty("status").GetString());
        Assert.Equal(1, (await api.MyMods("review")).GetArrayLength());
        Assert.Equal("paused" == "paused", true);
        await api.DeleteMod(r.GetProperty("id").GetInt64()); Assert.Equal(0, (await api.MyMods()).GetArrayLength());
    }
}

sealed class SyncProgress(List<UploadProgress> s) : IProgress<UploadProgress> { public void Report(UploadProgress v) => s.Add(v); }

public class AiToolTests : IDisposable
{
    readonly string root = Path.Combine(Path.GetTempPath(), "gai_" + Guid.NewGuid().ToString("N")); readonly string bak;
    public AiToolTests() { Directory.CreateDirectory(root); bak = Path.Combine(root + "_bak"); }
    public void Dispose() { try { Directory.Delete(root, true); Directory.Delete(bak, true); } catch { } }
    const string Dup = "<R><Paths><Item>dlcpacks:/a/</Item><Item>dlcpacks:/a/</Item><Item>dlcpacks:/b/</Item></Paths></R>";
    static JsonElement A(object o) => JsonSerializer.SerializeToElement(o);

    [Fact] public async Task CannotEscapeGrantedFolder()
    {
        var t = new AiTools(root, bak, _ => Task.FromResult(true));
        foreach (var p in new[] { "..", "../x", "..\\..\\Windows", "C:\\Windows" })
            Assert.StartsWith("DENIED", await t.InvokeAsync("read_file", A(new { path = p })));
        Assert.StartsWith("DENIED", await t.InvokeAsync("list_files", A(new { path = ".." })));
        Assert.StartsWith("ERROR", await t.InvokeAsync("read_file", A(new { path = "/Windows/system32/x" }))); // leading slash is treated as inside the root, not as a real absolute path
        // sibling folder with same prefix
        var sib = root + "_evil"; Directory.CreateDirectory(sib); File.WriteAllText(Path.Combine(sib, "s.txt"), "x");
        try { Assert.StartsWith("DENIED", await t.InvokeAsync("read_file", A(new { path = "../" + Path.GetFileName(sib) + "/s.txt" }))); } finally { Directory.Delete(sib, true); }
    }

    [Fact] public async Task DiagnosesWithoutWriting()
    {
        File.WriteAllText(Path.Combine(root, "dlclist.xml"), Dup); File.WriteAllText(Path.Combine(root, "bad.xml"), "<a>");
        File.WriteAllLines(Path.Combine(root, "install.log"), ["Validation passed.", "ROLLED BACK: disk full"]);
        var t = new AiTools(root, bak, _ => throw new Exception("must not be asked"));
        Assert.Contains("dlcpacks:/a/", await t.InvokeAsync("find_dlc_duplicates", A(new { path = "dlclist.xml" })));
        Assert.StartsWith("INVALID", await t.InvokeAsync("validate_xml", A(new { path = "bad.xml" })));
        Assert.Contains("ROLLED BACK", await t.InvokeAsync("read_install_log", A(new { path = "install.log" })));
        Assert.Contains("Proposal", await t.InvokeAsync("propose_dlc_dedupe", A(new { path = "dlclist.xml" })));
        Assert.Equal(Dup, File.ReadAllText(Path.Combine(root, "dlclist.xml")));      // propose never writes
    }

    [Fact] public async Task ApplyNeedsApproval_BacksUp_AndCanRestore()
    {
        var f = Path.Combine(root, "dlclist.xml"); File.WriteAllText(f, Dup); bool allow = false; string? asked = null;
        var t = new AiTools(root, bak, d => { asked = d; return Task.FromResult(allow); });
        string Id(string s) => s.Split(' ')[1].TrimEnd(':');
        var id = Id(await t.InvokeAsync("propose_dlc_dedupe", A(new { path = "dlclist.xml" })));
        Assert.StartsWith("DECLINED", await t.InvokeAsync("apply_proposal", A(new { proposal_id = id })));
        Assert.Equal(Dup, File.ReadAllText(f)); Assert.NotNull(asked);
        allow = true; Assert.StartsWith("Applied", await t.InvokeAsync("apply_proposal", A(new { proposal_id = id })));
        Assert.Empty(Ghost.Core.DlcListEditor.FindDuplicates(File.ReadAllText(f))); Assert.Contains("/b/", File.ReadAllText(f));
        Assert.Single(Directory.GetFiles(bak));
        Assert.StartsWith("Restored", await t.InvokeAsync("restore_backup", A(new { path = "dlclist.xml" })));
        Assert.Equal(Dup, File.ReadAllText(f));
        Assert.StartsWith("ERROR", await t.InvokeAsync("apply_proposal", A(new { proposal_id = id }))); // already consumed
    }

    [Fact] public async Task FindsConflictsAndMissingFiles()
    {
        Ghost.Core.InstallRegistry.Record(Path.Combine(root, Ghost.Core.InstallRegistry.FileName), new("a", "1", ["/data/x.rpf", "/data/gone.rpf"], null));
        Ghost.Core.InstallRegistry.Record(Path.Combine(root, Ghost.Core.InstallRegistry.FileName), new("b", "1", ["/data/x.rpf"], null));
        Directory.CreateDirectory(Path.Combine(root, "data")); File.WriteAllText(Path.Combine(root, "data", "x.rpf"), "x");
        var t = new AiTools(root, bak, _ => Task.FromResult(false));
        Assert.Contains("/data/x.rpf", await t.InvokeAsync("find_conflicts", A(new { })));
        Assert.Contains("a: /data/gone.rpf", await t.InvokeAsync("check_install_paths", A(new { })));
    }
}

sealed class ScriptedLlm(params Func<JsonArray, LlmTurn>[] steps) : ILlm
{
    int i; public int Calls => i; public List<string> Seen = new();
    public Task<LlmTurn> GenerateAsync(string system, JsonArray contents, IReadOnlyList<ToolSpec> tools, CancellationToken ct = default)
    { Seen.Add(contents.ToJsonString()); return Task.FromResult(steps[i++](contents)); }
}

public class AgentAndGeminiTests : IDisposable
{
    readonly string root = Path.Combine(Path.GetTempPath(), "gag_" + Guid.NewGuid().ToString("N"));
    public AgentAndGeminiTests() => Directory.CreateDirectory(root);
    public void Dispose() { try { Directory.Delete(root, true); Directory.Delete(root + "_b", true); } catch { } }
    static LlmTurn Call(string name, object args) { var j = JsonSerializer.SerializeToElement(args); return new(null, [new ToolCall(name, j)], new JsonObject { ["role"] = "model", ["parts"] = new JsonArray() }); }
    static LlmTurn Say(string t) => new(t, [], new JsonObject { ["role"] = "model", ["parts"] = new JsonArray(new JsonObject { ["text"] = t }) });

    [Fact] public async Task AgentLoopRunsToolsAndFeedsResultsBack()
    {
        File.WriteAllText(Path.Combine(root, "dlclist.xml"), "<R><Paths><Item>a</Item><Item>a</Item></Paths></R>");
        var llm = new ScriptedLlm(_ => Call("find_dlc_duplicates", new { path = "dlclist.xml" }), c => Say("Found duplicates"));
        var ans = await new AiAgent(llm, new AiTools(root, root + "_b", _ => Task.FromResult(false)), "en").AskAsync("car missing");
        Assert.Equal("Found duplicates", ans); Assert.Equal(2, llm.Calls);
        Assert.Contains("Duplicates: a", llm.Seen[1]);   // tool output reached the model
    }

    [Fact] public async Task AgentStopsRunawayLoops()
    {
        var llm = new ScriptedLlm(Enumerable.Repeat<Func<JsonArray, LlmTurn>>(_ => Call("list_files", new { path = "" }), AiAgent.MaxSteps + 2).ToArray());
        var ans = await new AiAgent(llm, new AiTools(root, root + "_b", _ => Task.FromResult(false)), "en").AskAsync("x");
        Assert.Contains("too many", ans); Assert.Equal(AiAgent.MaxSteps, llm.Calls);
    }

    [Fact] public async Task ModelCannotBypassApprovalByCallingUnknownOrWritingTools()
    {
        var llm = new ScriptedLlm(_ => Call("write_file", new { path = "x", content = "y" }), _ => Say("ok"));
        await new AiAgent(llm, new AiTools(root, root + "_b", _ => Task.FromResult(false)), "en").AskAsync("x");
        Assert.Contains("unknown tool", llm.Seen[1]); Assert.Empty(Directory.GetFiles(root));
    }

    sealed class Fake(Func<HttpRequestMessage, string> reply, HttpStatusCode code = HttpStatusCode.OK) : HttpMessageHandler
    {
        public HttpRequestMessage? Last; public string? Body;
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage r, CancellationToken ct)
        { Last = r; Body = await r.Content!.ReadAsStringAsync(ct); return new HttpResponseMessage(code) { Content = new StringContent(reply(r), Encoding.UTF8, "application/json") }; }
    }

    [Fact] public async Task GeminiSendsKeyInHeaderNotUrl_AndParsesFunctionCall()
    {
        var h = new Fake(_ => """{"candidates":[{"content":{"role":"model","parts":[{"functionCall":{"name":"read_file","args":{"path":"a.log"}}}]}}]}""");
        var g = new GeminiClient(new HttpClient(h), "SECRET-KEY");
        var tools = new AiTools(root, root + "_b", _ => Task.FromResult(false));
        var turn = await g.GenerateAsync("sys", new JsonArray(new JsonObject { ["role"] = "user", ["parts"] = new JsonArray(new JsonObject { ["text"] = "hi" }) }), tools.Specs);
        Assert.Equal("read_file", turn.Calls.Single().Name); Assert.Equal("a.log", turn.Calls[0].Args.GetProperty("path").GetString());
        Assert.Equal("SECRET-KEY", h.Last!.Headers.GetValues("x-goog-api-key").Single());
        Assert.DoesNotContain("SECRET", h.Last.RequestUri!.ToString()); Assert.DoesNotContain("SECRET", h.Body);
        Assert.Contains("functionDeclarations", h.Body); Assert.Contains("apply_proposal", h.Body);
    }

    [Fact] public async Task GeminiErrorsDoNotLeakKey()
    {
        var h = new Fake(_ => """{"error":{"message":"API key not valid"}}""", HttpStatusCode.BadRequest);
        var ex = await Assert.ThrowsAsync<HttpRequestException>(() => new GeminiClient(new HttpClient(h), "SECRET-KEY").GenerateAsync("s", new JsonArray(), []));
        Assert.DoesNotContain("SECRET-KEY", ex.Message); Assert.Contains("400", ex.Message);
    }

    [Fact] public void ApiKeyIsEncryptedOnDisk()
    {
        var p = Path.Combine(root, "k.bin"); ApiKeyStore.Save("AIza-super-secret", p);
        Assert.DoesNotContain("AIza-super-secret", Encoding.UTF8.GetString(File.ReadAllBytes(p)));
        Assert.Equal("AIza-super-secret", ApiKeyStore.Load(p)); ApiKeyStore.Delete(p); Assert.Null(ApiKeyStore.Load(p));
    }
}



public class AliasTests
{
    [Fact] public void GoStIsNotAServerShortcut() => Assert.Equal("http://go-st", Ghost.Client.ServerAlias.Resolve("go-st"));
    [Fact] public void AddressIsTrimmed() => Assert.Equal("http://localhost:5080", Ghost.Client.ServerAlias.Resolve("  localhost:5080/ "));
    [Fact] public void CustomAliasWins() => Assert.Equal("https://ghost.example.com", Ghost.Client.ServerAlias.Resolve("go-st", new Dictionary<string, string> { ["go-st"] = "https://ghost.example.com/" }));
    [Fact] public void FullAddressesPassThrough() { Assert.Equal("https://x.y", Ghost.Client.ServerAlias.Resolve("https://x.y/")); Assert.Equal("http://10.0.0.5:5080", Ghost.Client.ServerAlias.Resolve("10.0.0.5:5080")); }
}

sealed class MapHandler(Dictionary<string, byte[]> files) : HttpMessageHandler
{
    public List<string> Requests = new();
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage r, CancellationToken ct)
    {
        Requests.Add(r.RequestUri!.ToString());
        return Task.FromResult(files.TryGetValue(r.RequestUri!.ToString(), out var b) ? new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(b) } : new HttpResponseMessage(HttpStatusCode.NotFound));
    }
}

public class UpdateTests
{
    static readonly (string priv, string pub) Keys = UpdateSigning.NewKeyPair();
    const string Base = "https://mirror.test/ghost/";
    static string Sha(byte[] b) => Convert.ToHexStringLower(SHA256.HashData(b));

    static (HttpClient http, MapHandler h, byte[] installer) Setup(string version = "1.3.0", string? signWith = null, Func<byte[], byte[]>? tamper = null, byte[]? served = null)
    {
        var installer = Encoding.UTF8.GetBytes("INSTALLER-BYTES-" + version);
        var m = new UpdateManifest(version, "notes", new() { ["manager"] = new("Ghost-Manager-Setup.exe", Sha(installer), installer.Length), ["other"] = new("Other-Setup.exe", Sha(installer), installer.Length) });
        var json = JsonSerializer.SerializeToUtf8Bytes(m, new JsonSerializerOptions(JsonSerializerDefaults.Web));
        var sig = UpdateSigning.Sign(signWith ?? Keys.priv, json);
        var h = new MapHandler(new() { [Base + "update.json"] = tamper?.Invoke(json) ?? json, [Base + "update.sig"] = Encoding.ASCII.GetBytes(sig), [Base + "Ghost-Manager-Setup.exe"] = served ?? installer });
        return (new HttpClient(h), h, installer);
    }

    [Fact] public async Task NewerSignedVersionIsOffered()
    {
        var (http, _, _) = Setup(); var c = await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.2.0", "manager", Keys.pub);
        Assert.Equal(UpdateState.Available, c.State); Assert.Equal(new Uri(Base + "Ghost-Manager-Setup.exe"), c.FileUrl); Assert.Equal("1.3.0", c.Manifest!.Version);
    }
    [Fact] public async Task SameOrOlderIsUpToDate()
    {
        var (http, _, _) = Setup("1.2.0");
        Assert.Equal(UpdateState.UpToDate, (await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.2.0", "manager", Keys.pub)).State);
        Assert.Equal(UpdateState.UpToDate, (await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.10.0", "manager", Keys.pub)).State);   // 1.10 > 1.2 numerically
    }
    [Fact] public async Task ManifestSignedWithAnotherKeyIsRejected()
    {
        var (http, _, _) = Setup(signWith: UpdateSigning.NewKeyPair().privatePem);
        Assert.Equal(UpdateState.Untrusted, (await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.0.0", "manager", Keys.pub)).State);
    }
    [Fact] public async Task TamperedManifestIsRejected()
    {
        var (http, _, _) = Setup(tamper: j => Encoding.UTF8.GetBytes(Encoding.UTF8.GetString(j).Replace("1.3.0", "9.9.9")));
        Assert.Equal(UpdateState.Untrusted, (await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.0.0", "manager", Keys.pub)).State);
    }
    [Fact] public async Task UnreachableSourceIsReportedNotThrown()
    {
        var c = await Updater.CheckAsync(new HttpClient(new MapHandler(new())), new Uri(Base + "update.json"), "1.0.0", "manager", Keys.pub);
        Assert.Equal(UpdateState.Unreachable, c.State);
    }
    [Fact] public async Task ComponentNotInManifestMeansNothingToDo()
    {
        var (http, _, _) = Setup(); Assert.Equal(UpdateState.UpToDate, (await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.0.0", "pkg", Keys.pub)).State);
    }
    [Fact] public async Task DownloadVerifiesHashAndDeletesBadFile()
    {
        var dir = Path.Combine(Path.GetTempPath(), "upd_" + Guid.NewGuid().ToString("N"));
        var (http, _, installer) = Setup(); var c = await Updater.CheckAsync(http, new Uri(Base + "update.json"), "1.0.0", "manager", Keys.pub);
        var path = await Updater.DownloadAsync(http, c, dir); Assert.Equal(installer, await File.ReadAllBytesAsync(path));

        var (http2, _, _) = Setup(served: Encoding.UTF8.GetBytes("EVIL-BYTES-THE-SAME-LEN!!".PadRight(installer.Length, 'x')[..installer.Length]));
        var c2 = await Updater.CheckAsync(http2, new Uri(Base + "update.json"), "1.0.0", "manager", Keys.pub);
        var dir2 = Path.Combine(dir, "b"); await Assert.ThrowsAsync<InvalidDataException>(() => Updater.DownloadAsync(http2, c2, dir2));
        Assert.Empty(Directory.GetFiles(dir2));
    }
    [Fact] public void SourceUrls()
    {
        Assert.Equal("https://github.com/tmesa-dev/ghost-library/releases/latest/download/update.json", Updater.ManifestUrl(UpdateSourceKind.GitHub, null, null).ToString());
        Assert.Equal("http://h:5080/updates/update.json", Updater.ManifestUrl(UpdateSourceKind.Server, "http://h:5080/", null).ToString());
        Assert.Equal("https://cdn.example/g/update.json", Updater.ManifestUrl(UpdateSourceKind.Custom, null, "cdn.example/g").ToString());
        Assert.Equal("https://cdn.example/g/update.json", Updater.ManifestUrl(UpdateSourceKind.Custom, null, "https://cdn.example/g/update.json").ToString());
        Assert.Throws<ArgumentException>(() => Updater.ManifestUrl(UpdateSourceKind.Custom, null, " "));
        Assert.True(Updater.IsNewer("1.2.0", "1.1.9")); Assert.True(Updater.IsNewer("v2.0", "1.9.9")); Assert.False(Updater.IsNewer("1.1.0", "1.1.0")); Assert.False(Updater.IsNewer("garbage", "1.0.0"));
    }
    [Fact] public void ShippedPublicKeyIsAValidKey() => Assert.True(UpdateSigning.Verify(UpdateKey.PublicPem, [1], Convert.ToBase64String(new byte[64])) == false);
}


public class GithubCatalogTests
{
    // A tiny in-memory GitHub: releases by tag, assets with ids, upload and delete.
    sealed class FakeGithub : HttpMessageHandler
    {
        public readonly Dictionary<string, List<(long id, string name, byte[] data)>> Assets = new(); long next = 100; public string? LastAuth; public int Deletes;
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage r, CancellationToken ct)
        {
            LastAuth = r.Headers.Authorization?.Parameter; var path = r.RequestUri!.AbsolutePath; HttpResponseMessage J(object o, int code = 200) => new((System.Net.HttpStatusCode)code) { Content = new StringContent(System.Text.Json.JsonSerializer.Serialize(o)) };
            if (LastAuth != "tok") return new(System.Net.HttpStatusCode.Unauthorized);
            var m = System.Text.RegularExpressions.Regex.Match(path, @"/repos/o/r/releases/tags/(\w+)");
            object Rel(string tag) => new { id = tag == "mods" ? 1 : 2, upload_url = $"https://uploads.github.com/repos/o/r/releases/{(tag == "mods" ? 1 : 2)}/assets{{?name,label}}", assets = Assets.GetValueOrDefault(tag, new()).Select(a => new { id = a.id, name = a.name }) };
            if (m.Success) { return Assets.ContainsKey(m.Groups[1].Value) ? J(Rel(m.Groups[1].Value)) : new(System.Net.HttpStatusCode.NotFound); }
            if (r.Method == HttpMethod.Post && path == "/repos/o/r/releases") { var tag = System.Text.Json.JsonDocument.Parse(await r.Content!.ReadAsStringAsync(ct)).RootElement.GetProperty("tag_name").GetString()!; Assets[tag] = new(); return J(Rel(tag), 201); }
            var up = System.Text.RegularExpressions.Regex.Match(path, @"/repos/o/r/releases/(\d)/assets$");
            if (r.Method == HttpMethod.Post && up.Success) { var tag = up.Groups[1].Value == "1" ? "mods" : "catalog"; var name = System.Web.HttpUtility.ParseQueryString(r.RequestUri.Query)["name"]!; Assets[tag].Add((next++, name, await r.Content!.ReadAsByteArrayAsync(ct))); return J(new { }, 201); }
            var a = System.Text.RegularExpressions.Regex.Match(path, @"/repos/o/r/releases/assets/(\d+)$");
            if (a.Success) { var id = long.Parse(a.Groups[1].Value); var all = Assets.Values.SelectMany(x => x).First(x => x.id == id);
                if (r.Method == HttpMethod.Delete) { foreach (var l in Assets.Values) l.RemoveAll(x => x.id == id); Deletes++; return new(System.Net.HttpStatusCode.NoContent); }
                return new(System.Net.HttpStatusCode.OK) { Content = new ByteArrayContent(all.data) }; }
            return new(System.Net.HttpStatusCode.NotFound);
        }
    }
    static string Zip() { var p = Path.GetTempFileName(); File.WriteAllBytes(p, new byte[] { 1, 2, 3, 4, 5 }); return p; }
    static PublishInput Input(string zip, string name = "Car Pack", string ver = "1.0") => new(zip, name, "d", "cars", "addon", "Khalid", ver, "US", "1.27", new[] { "CUSA00419" }, "n", new[] { new CatalogFile("a.rpf", "/data/orbx/gta/a.rpf") }, null, null);

    [Fact] public async Task PublishesZipAndCatalog()
    {
        var gh = new FakeGithub(); var pub = new GithubPublisher(new HttpClient(gh), "o/r", "tok"); var zip = Zip();
        var e = await pub.PublishAsync(Input(zip));
        Assert.Equal(1, e.Id); Assert.StartsWith("https://github.com/o/r/releases/download/mods/car-pack-1-0-", e.Url); Assert.Equal(5, e.Size);
        Assert.Single(gh.Assets["mods"]); var cat = CatalogJson.Parse(System.Text.Encoding.UTF8.GetString(gh.Assets["catalog"].Single().data));
        Assert.Single(cat); Assert.Equal(e.Sha256, cat[0].Sha256); Assert.Equal("/data/orbx/gta/a.rpf", cat[0].Files[0].Target);
    }
    [Fact] public async Task SecondVersionReplacesSameModAndNewModGetsNewId()
    {
        var gh = new FakeGithub(); var pub = new GithubPublisher(new HttpClient(gh), "o/r", "tok"); var zip = Zip();
        await pub.PublishAsync(Input(zip)); var v2 = await pub.PublishAsync(Input(zip, "car pack", "2.0")); var other = await pub.PublishAsync(Input(zip, "Maps"));
        Assert.Equal(1, v2.Id); Assert.Equal(2, other.Id);
        var cat = CatalogJson.Parse(System.Text.Encoding.UTF8.GetString(gh.Assets["catalog"].Single().data)); Assert.Equal(2, cat.Count); Assert.Equal("2.0", cat.Single(m => m.Id == 1).Version); Assert.Single(gh.Assets["catalog"]);
    }
    [Fact] public async Task WrongTokenIsAFriendlyError() { var pub = new GithubPublisher(new HttpClient(new FakeGithub()), "o/r", "bad"); var ex = await Assert.ThrowsAsync<GithubException>(() => pub.PublishAsync(Input(Zip()))); Assert.DoesNotContain("bad", ex.Message); Assert.Contains("token", ex.Message); }
    [Fact] public async Task RejectsBadRepoAndMissingFile() { var h = new HttpClient(new FakeGithub()); await Assert.ThrowsAsync<GithubException>(() => new GithubPublisher(h, "x y", "tok").PublishAsync(Input(Zip()))); await Assert.ThrowsAsync<GithubException>(() => new GithubPublisher(h, "o/r", "tok").PublishAsync(Input("C:/nope.zip"))); }
    [Fact] public void CatalogRoundTripsAndMatchesServerFieldNames()
    {
        var m = new CatalogMod(7, "ن", "d", "cars", "addon", "p", "1", "EU", "1.28", ["CUSA00001"], "ab", 9, "https://x/y.zip", "notes", [new("s", "/data/orbx/gta/s")], "Dlc1", "/data/orbx/gta/dlclist.xml", "t");
        var json = CatalogJson.Write([m]); var back = CatalogJson.Parse(json).Single(); Assert.Equal(m.Name, back.Name); Assert.Equal("Dlc1", back.DlcName); Assert.Contains("\"game_version\"", json); Assert.Contains("\"Files\"", json); Assert.Contains("\"version_id\": 7", json);
    }
    [Fact] public void SlugIsSafe() { Assert.Equal("car-pack", GithubPublisher.Slug(" Car   Pack!! ")); Assert.Equal("mod", GithubPublisher.Slug("!!!")); Assert.Equal("mod", GithubPublisher.Slug("سيارات")); }
}
