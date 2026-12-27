using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
namespace Ghost.Client;

// Serverless mode: mods live on GitHub. The zip files are assets of a release tagged "mods"; the list the apps read is catalog.json,
// an asset of a release tagged "catalog" (stable URL: https://github.com/<repo>/releases/download/catalog/catalog.json).
// Who may publish = who has write access to the repository (GitHub decides, with a personal access token).

public sealed record CatalogFile(string Source, string Target);
public sealed record CatalogMod(long Id, string Name, string Description, string Category, string Type, string Publisher, string Version, string Region, string GameVersion,
    string[] Cusa, string Sha256, long Size, string Url, string InstallNotes, CatalogFile[] Files, string? DlcName, string? DlcListPath, string Updated);

public static class CatalogJson
{
    // Field names match what the server's /mods answers, so the PS4 app reads both the same way. The manifest keeps the Pascal-case names the console expects.
    public static string Write(IEnumerable<CatalogMod> mods)
    {
        var arr = new JsonArray();
        foreach (var m in mods)
        {
            var files = new JsonArray(m.Files.Select(f => (JsonNode)new JsonObject { ["Source"] = f.Source, ["Target"] = f.Target }).ToArray());
            var manifest = new JsonObject { ["Files"] = files };
            if (m.DlcName is not null) { manifest["DlcName"] = m.DlcName; manifest["DlcListPath"] = m.DlcListPath; }
            arr.Add(new JsonObject
            {
                ["id"] = m.Id, ["name"] = m.Name, ["description"] = m.Description, ["category"] = m.Category, ["type"] = m.Type, ["publisher"] = m.Publisher,
                ["version"] = m.Version, ["region"] = m.Region, ["game_version"] = m.GameVersion, ["cusa"] = new JsonArray(m.Cusa.Select(c => (JsonNode)c).ToArray()),
                ["sha256"] = m.Sha256, ["size"] = m.Size, ["version_id"] = m.Id, ["downloads"] = 0, ["rating"] = 0, ["rating_count"] = 0,
                ["url"] = m.Url, ["installNotes"] = m.InstallNotes, ["manifest"] = manifest, ["updated"] = m.Updated
            });
        }
        return new JsonObject { ["format"] = 1, ["mods"] = arr }.ToJsonString(new JsonSerializerOptions { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping });
    }

    public static List<CatalogMod> Parse(string json)
    {
        var list = new List<CatalogMod>();
        var root = JsonNode.Parse(json) as JsonObject ?? throw new FormatException("catalog.json is not an object");
        foreach (var n in root["mods"]?.AsArray() ?? [])
        {
            if (n is not JsonObject o) continue;
            string S(string k) => o[k]?.GetValue<string>() ?? "";
            var m = o["manifest"] as JsonObject;
            var files = (m?["Files"]?.AsArray() ?? []).Select(f => new CatalogFile(f?["Source"]?.GetValue<string>() ?? "", f?["Target"]?.GetValue<string>() ?? "")).ToArray();
            list.Add(new CatalogMod(o["id"]?.GetValue<long>() ?? 0, S("name"), S("description"), S("category"), S("type"), S("publisher"), S("version"), S("region"), S("game_version"),
                (o["cusa"]?.AsArray() ?? []).Select(c => c?.GetValue<string>() ?? "").ToArray(), S("sha256"), o["size"]?.GetValue<long>() ?? 0, S("url"), S("installNotes"), files,
                m?["DlcName"]?.GetValue<string>(), m?["DlcListPath"]?.GetValue<string>(), S("updated")));
        }
        return list;
    }
}

public sealed class GithubException(string message, HttpStatusCode? status = null) : Exception(message) { public HttpStatusCode? Status { get; } = status; }

public sealed record PublishInput(string ZipPath, string Name, string Description, string Category, string Type, string Publisher, string Version, string Region, string GameVersion,
    string[] Cusa, string InstallNotes, CatalogFile[] Files, string? DlcName, string? DlcListPath);

public sealed class GithubPublisher(HttpClient http, string repo, string token)
{
    public const long MaxAsset = 2L * 1024 * 1024 * 1024 - 1;   // GitHub's limit per release asset is 2 GiB
    public const string ModsTag = "mods", CatalogTag = "catalog";
    static readonly Regex RepoRx = new(@"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$");
    public static bool IsValidRepo(string r) => RepoRx.IsMatch(r ?? "");
    public static string CatalogUrl(string repo) => $"https://github.com/{repo}/releases/download/{CatalogTag}/catalog.json";

    HttpRequestMessage Req(HttpMethod m, string url, HttpContent? c = null, string accept = "application/vnd.github+json")
    {
        var r = new HttpRequestMessage(m, url) { Content = c };
        r.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token); r.Headers.Accept.ParseAdd(accept);
        r.Headers.TryAddWithoutValidation("X-GitHub-Api-Version", "2022-11-28"); r.Headers.UserAgent.ParseAdd("GhostManager");
        return r;
    }
    async Task<JsonNode> Send(HttpRequestMessage r, CancellationToken ct)
    {
        using var res = await http.SendAsync(r, ct); var body = await res.Content.ReadAsStringAsync(ct);
        if (!res.IsSuccessStatusCode)
        {
            var msg = res.StatusCode switch { HttpStatusCode.Unauthorized => "GitHub rejected the token (expired or wrong).", HttpStatusCode.Forbidden or HttpStatusCode.NotFound => "No write access to this repository with this token.", _ => $"GitHub answered {(int)res.StatusCode}." };
            throw new GithubException(msg, res.StatusCode);
        }
        return string.IsNullOrWhiteSpace(body) ? new JsonObject() : JsonNode.Parse(body)!;
    }

    async Task<JsonNode> GetOrCreateRelease(string tag, CancellationToken ct)
    {
        using var res = await http.SendAsync(Req(HttpMethod.Get, $"https://api.github.com/repos/{repo}/releases/tags/{tag}"), ct);
        if (res.IsSuccessStatusCode) return JsonNode.Parse(await res.Content.ReadAsStringAsync(ct))!;
        if (res.StatusCode != HttpStatusCode.NotFound) throw new GithubException(res.StatusCode == HttpStatusCode.Unauthorized ? "GitHub rejected the token (expired or wrong)." : $"GitHub answered {(int)res.StatusCode}.", res.StatusCode);
        var body = new JsonObject { ["tag_name"] = tag, ["name"] = tag == CatalogTag ? "Ghost catalog (do not delete)" : "Ghost mods", ["body"] = "Managed by Ghost Manager.", ["draft"] = false, ["prerelease"] = true };
        return await Send(Req(HttpMethod.Post, $"https://api.github.com/repos/{repo}/releases", new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json")), ct);
    }

    async Task DeleteAssetIfExists(JsonNode release, string name, CancellationToken ct)
    {
        foreach (var a in release["assets"]?.AsArray() ?? [])
            if (a?["name"]?.GetValue<string>() == name) { using var _ = await http.SendAsync(Req(HttpMethod.Delete, $"https://api.github.com/repos/{repo}/releases/assets/{a["id"]}"), ct); }
    }

    async Task Upload(JsonNode release, string name, HttpContent content, CancellationToken ct)
    {
        await DeleteAssetIfExists(release, name, ct);
        var up = release["upload_url"]!.GetValue<string>(); var brace = up.IndexOf('{'); if (brace > 0) up = up[..brace];
        content.Headers.ContentType = new MediaTypeHeaderValue("application/octet-stream");
        await Send(Req(HttpMethod.Post, $"{up}?name={Uri.EscapeDataString(name)}", content), ct);
    }

    async Task<List<CatalogMod>> LoadCatalog(JsonNode release, CancellationToken ct)
    {
        foreach (var a in release["assets"]?.AsArray() ?? [])
            if (a?["name"]?.GetValue<string>() == "catalog.json")
            {
                using var res = await http.SendAsync(Req(HttpMethod.Get, $"https://api.github.com/repos/{repo}/releases/assets/{a["id"]}", accept: "application/octet-stream"), ct);
                if (!res.IsSuccessStatusCode) throw new GithubException($"Could not read the current catalog ({(int)res.StatusCode}).", res.StatusCode);
                return CatalogJson.Parse(await res.Content.ReadAsStringAsync(ct));
            }
        return [];
    }

    public static string Slug(string s) { var t = Regex.Replace(s.ToLowerInvariant(), @"[^a-z0-9]+", "-").Trim('-'); return t.Length == 0 ? "mod" : t.Length > 40 ? t[..40] : t; }

    public async Task<CatalogMod> PublishAsync(PublishInput p, IProgress<(long done, long total)>? progress = null, CancellationToken ct = default)
    {
        if (!IsValidRepo(repo)) throw new GithubException("The repository must look like owner/name.");
        if (string.IsNullOrWhiteSpace(token)) throw new GithubException("A GitHub token is needed.");
        var fi = new FileInfo(p.ZipPath); if (!fi.Exists) throw new GithubException("The package file is missing.");
        if (fi.Length > MaxAsset) throw new GithubException("GitHub accepts files up to 2 GB. Split the mod.");
        if (p.Files.Length == 0) throw new GithubException("The install list is empty.");
        string sha; await using (var fs = fi.OpenRead()) sha = Convert.ToHexStringLower(await SHA256.HashDataAsync(fs, ct));

        var mods = await GetOrCreateRelease(ModsTag, ct);
        var asset = $"{Slug(p.Name)}-{Slug(p.Version)}-{sha[..8]}.zip";
        await using (var fs = fi.OpenRead()) await Upload(mods, asset, new ProgressContent(fs, fi.Length, progress), ct);

        var cat = await GetOrCreateRelease(CatalogTag, ct);
        var list = await LoadCatalog(cat, ct);
        var existing = list.FirstOrDefault(m => string.Equals(m.Name, p.Name, StringComparison.OrdinalIgnoreCase));
        var id = existing?.Id ?? (list.Count == 0 ? 1 : list.Max(m => m.Id) + 1);
        var entry = new CatalogMod(id, p.Name, p.Description, p.Category, p.Type, p.Publisher, p.Version, p.Region, p.GameVersion, p.Cusa, sha, fi.Length,
            $"https://github.com/{repo}/releases/download/{ModsTag}/{asset}", p.InstallNotes, p.Files, p.DlcName, p.DlcListPath, DateTime.UtcNow.ToString("O"));
        list = list.Where(m => m.Id != id).Append(entry).OrderBy(m => m.Id).ToList();
        await Upload(cat, "catalog.json", new StringContent(CatalogJson.Write(list), new UTF8Encoding(false), "application/octet-stream"), ct);
        return entry;
    }

    sealed class ProgressContent(Stream s, long len, IProgress<(long, long)>? pr) : HttpContent
    {
        protected override async Task SerializeToStreamAsync(Stream to, System.Net.TransportContext? ctx)
        {
            var buf = new byte[256 * 1024]; long done = 0; int n;
            while ((n = await s.ReadAsync(buf)) > 0) { await to.WriteAsync(buf.AsMemory(0, n)); done += n; pr?.Report((done, len)); }
        }
        protected override bool TryComputeLength(out long length) { length = len; return true; }
    }
}
