using System.Net;
using System.Net.Http.Headers;
using System.Net.Http.Json;
using System.Text.Json;
namespace Ghost.Client;

public sealed class ApiException(HttpStatusCode status, string message) : Exception(message) { public HttpStatusCode Status { get; } = status; }

/// <summary>Typed client for Ghost.Backend. Handles token storage and one automatic refresh on 401.</summary>
public sealed class GhostApi
{
    private readonly HttpClient _http;
    private string? _access, _refresh;
    public string? Role { get; private set; }
    public GhostApi(HttpClient http) => _http = http;
    public bool IsSignedIn => _access is not null;
    public string? RefreshToken => _refresh;

    static async Task<JsonElement> Read(HttpResponseMessage r)
    {
        var body = await r.Content.ReadAsStringAsync();
        if (!r.IsSuccessStatusCode)
        {
            string msg = body; try { msg = JsonDocument.Parse(body).RootElement.GetProperty("error").GetString() ?? body; } catch { }
            throw new ApiException(r.StatusCode, msg);
        }
        return string.IsNullOrWhiteSpace(body) ? default : JsonDocument.Parse(body).RootElement.Clone();
    }

    async Task<JsonElement> Send(Func<HttpRequestMessage> make, bool retry = true)
    {
        var req = make(); if (_access is not null) req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", _access);
        var r = await _http.SendAsync(req);
        if (r.StatusCode == HttpStatusCode.Unauthorized && retry && _refresh is not null && await TryRefresh()) return await Send(make, false);
        return await Read(r);
    }

    async Task<bool> TryRefresh()
    {
        var r = await _http.PostAsJsonAsync("/auth/refresh", new { refreshToken = _refresh });
        if (!r.IsSuccessStatusCode) { _access = _refresh = null; return false; }
        Apply(await Read(r)); return true;
    }

    void Apply(JsonElement j) { _access = j.GetProperty("accessToken").GetString(); _refresh = j.GetProperty("refreshToken").GetString(); Role = j.GetProperty("role").GetString(); }

    public async Task Login(string email, string password) => Apply(await Read(await _http.PostAsJsonAsync("/auth/login", new { email, password })));
    public Task<JsonElement> Register(string email, string name, string password) => Send(() => Post("/auth/register", new { email, name, password }));
    /// <summary>Joins with the owner's shared access password and a display name. Returns {email, secret, status}; the secret is shown only this once.</summary>
    public Task<JsonElement> Join(string accessPassword, string name) => Send(() => Post("/join", new { accessPassword, name }));
    public void SignOut() { _access = _refresh = null; Role = null; }

    static HttpRequestMessage Post(string url, object? body) => new(HttpMethod.Post, url) { Content = body is null ? null : JsonContent.Create(body) };
    public async Task BecomePublisher() { await Send(() => Post("/me/become-publisher", null)); if (_refresh is not null) await TryRefresh(); }

    public Task<JsonElement> Me() => Send(() => new(HttpMethod.Get, "/me"));
    public Task<JsonElement> Meta() => Send(() => new(HttpMethod.Get, "/meta"));
    public Task<JsonElement> MyMods(string? status = null) => Send(() => new(HttpMethod.Get, "/me/mods" + (status is null ? "" : "?status=" + status)));
    public Task<JsonElement> GetMod(long id) => Send(() => new(HttpMethod.Get, $"/mods/{id}"));
    public Task<JsonElement> CreateMod(object body) => Send(() => Post("/mods", body));
    public Task<JsonElement> UpdateMod(long id, object body) => Send(() => new(HttpMethod.Put, $"/mods/{id}") { Content = JsonContent.Create(body) });
    public Task<JsonElement> AddVersion(long id, object body) => Send(() => Post($"/mods/{id}/versions", body));
    public Task<JsonElement> TogglePause(long id) => Send(() => Post($"/mods/{id}/pause", null));
    public Task<JsonElement> DeleteMod(long id) => Send(() => new(HttpMethod.Delete, $"/mods/{id}"));
    public Task<JsonElement> AddMedia(long modId, string kind, string uploadId) => Send(() => Post($"/mods/{modId}/media", new { kind, uploadId }));
    public Task<JsonElement> DeleteMedia(long mediaId) => Send(() => new(HttpMethod.Delete, $"/media/{mediaId}"));
    public Task<JsonElement> Activity() => Send(() => new(HttpMethod.Get, "/me/activity"));

    // ---- owner / moderator calls (the server enforces the roles; these just call it) ----
    public Task<JsonElement> Users(string? status = null) => Send(() => new(HttpMethod.Get, "/admin/users" + (status is null ? "" : "?status=" + status)));
    public Task<JsonElement> ApproveUser(long id) => Send(() => Post($"/admin/users/{id}/approve", null));
    public Task<JsonElement> RejectUser(long id) => Send(() => Post($"/admin/users/{id}/reject", null));
    public Task<JsonElement> SetRole(long id, string role) => Send(() => Post($"/admin/users/{id}/role", new { role }));
    public Task<JsonElement> ReviewQueue() => Send(() => new(HttpMethod.Get, "/admin/queue"));
    public Task<JsonElement> ApproveMod(long id) => Send(() => Post($"/admin/mods/{id}/approve", null));
    public Task<JsonElement> RejectMod(long id, string reason) => Send(() => Post($"/admin/mods/{id}/reject", new { reason }));
    public Task<JsonElement> Audit() => Send(() => new(HttpMethod.Get, "/admin/audit"));

    // low-level upload calls used by ChunkUploader
    internal Task<JsonElement> UploadInit(string fileName, long total, string sha, long chunk) => Send(() => Post("/uploads", new { fileName, total, sha256 = sha, chunkSize = chunk }));
    internal Task<JsonElement> UploadStatus(string id) => Send(() => new(HttpMethod.Get, $"/uploads/{id}"));
    internal Task<JsonElement> UploadChunk(string id, int n, byte[] data) => Send(() => new(HttpMethod.Put, $"/uploads/{id}/chunks/{n}") { Content = new ByteArrayContent(data) });
    internal Task<JsonElement> UploadComplete(string id) => Send(() => Post($"/uploads/{id}/complete", null));
}
