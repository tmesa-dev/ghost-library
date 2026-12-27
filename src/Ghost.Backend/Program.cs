using System.Security.Claims;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading.RateLimiting;
using Ghost.Backend;
using Ghost.Core;
using Microsoft.AspNetCore.Authentication.JwtBearer;
using Microsoft.AspNetCore.Authorization;
using Microsoft.IdentityModel.Tokens;

var builder = WebApplication.CreateBuilder(args);
var cfg = builder.Configuration;
var dataDir = Path.GetFullPath(cfg["Ghost:DataDir"] ?? "ghost-data");
Directory.CreateDirectory(dataDir);
foreach (var s in new[] { "files", "chunks", "media" }) Directory.CreateDirectory(Path.Combine(dataDir, s));

var jwtKey = cfg["Ghost:JwtKey"];
if (string.IsNullOrWhiteSpace(jwtKey) || jwtKey.Length < 32)
{
    // Persist a generated secret so restarts keep tokens valid; never hard-coded in source.
    var keyFile = Path.Combine(dataDir, "jwt.key");
    if (!File.Exists(keyFile)) File.WriteAllText(keyFile, Convert.ToHexString(System.Security.Cryptography.RandomNumberGenerator.GetBytes(48)));
    jwtKey = File.ReadAllText(keyFile).Trim();
}
var tokens = new TokenService(jwtKey);
var db = new Db(Path.Combine(dataDir, "ghost.db"));
var allowedRoots = cfg.GetSection("Ghost:AllowedRoots").Get<string[]>() ?? ["/data/orbx/gta"];
var policy = new InstallPathPolicy(allowedRoots);
var adminEmail = cfg["Ghost:AdminEmail"]?.ToLowerInvariant();
var accessPassword = cfg["Ghost:AccessPassword"];   // shared password handed out by the owner; publishers join with it + any display name
var requireApproval = !string.Equals(cfg["Ghost:RequireApproval"], "false", StringComparison.OrdinalIgnoreCase);  // default ON: the owner approves every new account
long maxFile = long.Parse(cfg["Ghost:MaxFileBytes"] ?? (2L * 1024 * 1024 * 1024).ToString());

builder.Services.AddSingleton(db).AddSingleton(tokens);
builder.Services.AddSingleton<Ghost.Backend.IHelpAi>(_ => new Ghost.Backend.GeminiHelp(cfg["Ghost:GeminiKey"], cfg["Ghost:GeminiModel"] ?? "gemini-2.5-flash", new HttpClient { Timeout = TimeSpan.FromSeconds(25) }));
builder.Services.AddSingleton(new Ghost.Backend.AiBudget(int.Parse(cfg["Ghost:AiDailyLimit"] ?? "300")));
builder.Services.AddAuthentication(JwtBearerDefaults.AuthenticationScheme).AddJwtBearer(o =>
{
    o.MapInboundClaims = false;
    o.TokenValidationParameters = new TokenValidationParameters
    {
        ValidIssuer = TokenService.Issuer, ValidAudience = TokenService.Issuer, IssuerSigningKey = tokens.Key,
        RoleClaimType = "role", NameClaimType = "email", ClockSkew = TimeSpan.FromSeconds(10)
    };
});
builder.Services.AddAuthorization();
builder.Services.AddRateLimiter(o =>
{
    o.RejectionStatusCode = 429;
    o.AddPolicy("ai", ctx => RateLimitPartition.GetFixedWindowLimiter(ctx.Connection.RemoteIpAddress?.ToString() ?? "x",
        _ => new FixedWindowRateLimiterOptions { PermitLimit = int.Parse(cfg["Ghost:AiRateLimit"] ?? "6"), Window = TimeSpan.FromMinutes(1) }));
    o.AddPolicy("auth", ctx => RateLimitPartition.GetFixedWindowLimiter(ctx.Connection.RemoteIpAddress?.ToString() ?? "x",
        _ => new FixedWindowRateLimiterOptions { PermitLimit = int.Parse(cfg["Ghost:AuthRateLimit"] ?? "30"), Window = TimeSpan.FromMinutes(1) }));
});
builder.WebHost.ConfigureKestrel(k => k.Limits.MaxRequestBodySize = 64 * 1024 * 1024);

var app = builder.Build();
app.UseRateLimiter(); app.UseAuthentication(); app.UseAuthorization();

// ---------- helpers ----------
string Now() => DateTime.UtcNow.ToString("O");
long Uid(ClaimsPrincipal u) => long.Parse(u.FindFirstValue("uid")!);
string Role(ClaimsPrincipal u) => u.FindFirstValue("role") ?? Roles.User;
bool AtLeast(ClaimsPrincipal u, string r) => Roles.Rank(Role(u)) >= Roles.Rank(r);
void Audit(long? uid, string action, string? detail = null) => db.Exec("INSERT INTO audit_log(user_id,action,detail,at) VALUES(@uid,@action,@detail,@at)", new { uid, action, detail, at = Now() });
IResult Bad(string msg) => Results.BadRequest(new { error = msg });
string[] Categories = ["streets", "cars", "car_packs", "characters", "weapons", "maps", "graphics", "sounds", "ui", "menus", "misc"];
string[] Types = ["addon", "replace", "normal", "menu"];
var cusaRx = new Regex(@"^CUSA\d{5}$");
const string Publishers = "publisher,moderator,admin";
const string Moderators = "moderator,admin";

app.MapGet("/health", () => new { status = "ok" });
// Update mirror: the owner drops update.json, update.sig and the installers into <DataDir>/updates (see release/Ghost.Release).
// Public and read-only; files are verified by the apps (signature + SHA-256), so this server is not trusted with code either.
var updatesRx = new Regex(@"^[A-Za-z0-9][A-Za-z0-9._-]{0,99}$");
app.MapGet("/updates/{file}", (string file) =>
{
    var path = Path.Combine(dataDir, "updates", file);
    return updatesRx.IsMatch(file) && File.Exists(path) ? Results.File(path, "application/octet-stream", enableRangeProcessing: true) : Results.NotFound();
});
app.MapGet("/meta", () => new { categories = Categories, types = Types, allowedRoots, regions = new[] { "US", "EU" } });

// ---------- auth ----------
app.MapPost("/auth/register", (RegisterReq r) =>
{
    if (string.IsNullOrWhiteSpace(r.Email) || !r.Email.Contains('@') || r.Email.Length > 200) return Bad("Invalid email.");
    if (string.IsNullOrWhiteSpace(r.Name) || r.Name.Length > 40) return Bad("Invalid name.");
    if (r.Password is null || r.Password.Length < 8) return Bad("Password must be at least 8 characters.");
    var email = r.Email.Trim().ToLowerInvariant();
    if (db.One("SELECT id FROM users WHERE email=@email", new { email }) is not null) return Results.Conflict(new { error = "Email already registered." });
    var isOwner = email == adminEmail;
    if (requireApproval && !isOwner) return Results.Json(new { error = "Registration is closed. Join with the access password from the owner." }, statusCode: 403);
    var role = isOwner ? Roles.Admin : Roles.User;
    var status = isOwner || !requireApproval ? "active" : "pending";   // the owner account is never gated
    var id = db.Insert("INSERT INTO users(email,name,pass_hash,role,status,created) VALUES(@email,@name,@h,@role,@status,@c)", new { email, name = r.Name.Trim(), h = Passwords.Hash(r.Password), role, status, c = Now() });
    Audit(id, "register", status);
    return Results.Ok(new { id, email, role, status });
}).RequireRateLimiting("auth");

// "Ask AI YoungBoy" from the PS4 app (no account on the console): rate limited per IP, capped per day, key stays on the server.
app.MapPost("/ai/help", async (Ghost.Backend.HelpReq r, Ghost.Backend.IHelpAi ai, Ghost.Backend.AiBudget budget, CancellationToken ct) =>
{
    if (!ai.Configured) return Results.Json(new { error = "AI help is not set up on this server." }, statusCode: 503);
    if (!budget.TryTake()) return Results.Json(new { error = "AI help is busy today. Try again tomorrow." }, statusCode: 429);
    try
    {
        var reply = (await ai.AskAsync(Ghost.Backend.HelpPrompt.System(r.Lang), Ghost.Backend.HelpPrompt.Build(r), ct)).Trim();
        if (reply.Length > 1400) reply = reply[..1400];
        return Results.Ok(new { reply });
    }
    catch (Exception) { return Results.Json(new { error = "AI help could not answer right now." }, statusCode: 502); }
}).RequireRateLimiting("ai");

// Publishers do not make accounts: they type the owner's shared access password and a display name. The server mints a private device
// credential (returned once) and the request waits as "pending" until the owner approves it. Login with the credential then behaves like any account.
app.MapPost("/join", (JoinReq r) =>
{
    if (string.IsNullOrEmpty(accessPassword)) return Results.Json(new { error = "Joining is disabled: the owner has not set an access password on this server." }, statusCode: 403);
    var given = System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(r.AccessPassword ?? ""));
    var real = System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(accessPassword));
    if (!System.Security.Cryptography.CryptographicOperations.FixedTimeEquals(given, real)) { Audit(null, "join_failed"); return Results.Json(new { error = "Wrong access password." }, statusCode: 401); }
    var name = (r.Name ?? "").Trim();
    if (name.Length < 2 || name.Length > 40 || name.Any(char.IsControl)) return Bad("Name must be 2-40 characters.");
    var email = $"device-{Guid.NewGuid():N}@ghost.invalid"; var secret = TokenService.NewRefresh();
    var status = requireApproval ? "pending" : "active"; var role = requireApproval ? Roles.User : Roles.Publisher;
    var id = db.Insert("INSERT INTO users(email,name,pass_hash,role,status,created) VALUES(@email,@name,@h,@role,@status,@c)", new { email, name, h = Passwords.Hash(secret), role, status, c = Now() });
    Audit(id, "join", $"{name} ({status})");
    return Results.Ok(new { id, email, secret, status });
}).RequireRateLimiting("auth");

IResult IssueTokens(long id, string email, string role)
{
    var rt = TokenService.NewRefresh();
    db.Exec("INSERT INTO refresh_tokens(token,user_id,expires) VALUES(@rt,@id,@e)", new { rt, id, e = DateTime.UtcNow.AddDays(30).ToString("O") });
    return Results.Ok(new { accessToken = tokens.Create(id, email, role), refreshToken = rt, role });
}

app.MapPost("/auth/login", (LoginReq r) =>
{
    var u = db.One("SELECT id,email,pass_hash,role,status FROM users WHERE email=@e", new { e = (r.Email ?? "").Trim().ToLowerInvariant() });
    if (u is null || !Passwords.Verify(r.Password ?? "", (string)u["pass_hash"]!)) { Audit(null, "login_failed", r.Email); return Results.Json(new { error = "Invalid credentials." }, statusCode: 401); }
    // only revealed after the password is correct, so this cannot be used to probe which emails exist
    if ((string)u["status"]! == "pending") return Results.Json(new { error = "Your account is waiting for the owner's approval." }, statusCode: 403);
    if ((string)u["status"]! == "rejected") return Results.Json(new { error = "Your registration was declined by the owner." }, statusCode: 403);
    Audit((long)u["id"]!, "login");
    return IssueTokens((long)u["id"]!, (string)u["email"]!, (string)u["role"]!);
}).RequireRateLimiting("auth");

app.MapPost("/auth/refresh", (RefreshReq r) =>
{
    var t = db.One("SELECT user_id,expires FROM refresh_tokens WHERE token=@t", new { t = r.RefreshToken });
    if (t is null || DateTime.Parse((string)t["expires"]!, null, System.Globalization.DateTimeStyles.RoundtripKind) < DateTime.UtcNow) return Results.Json(new { error = "Invalid refresh token." }, statusCode: 401);
    db.Exec("DELETE FROM refresh_tokens WHERE token=@t", new { t = r.RefreshToken }); // rotate
    var u = db.One("SELECT id,email,role,status FROM users WHERE id=@id", new { id = t["user_id"] })!;
    if ((string)u["status"]! != "active") return Results.Json(new { error = "Account is not active." }, statusCode: 401);
    return IssueTokens((long)u["id"]!, (string)u["email"]!, (string)u["role"]!);
}).RequireRateLimiting("auth");

app.MapGet("/me", (ClaimsPrincipal u) => db.One("SELECT id,email,name,role,created FROM users WHERE id=@id", new { id = Uid(u) })).RequireAuthorization();
app.MapPost("/me/become-publisher", (ClaimsPrincipal u) =>
{
    if (requireApproval) return Results.Json(new { error = "Publisher access is granted by the owner." }, statusCode: 403);
    if (Role(u) == Roles.User) { db.Exec("UPDATE users SET role='publisher' WHERE id=@id", new { id = Uid(u) }); Audit(Uid(u), "become_publisher"); }
    return Results.Ok(new { role = Role(u) == Roles.User ? Roles.Publisher : Role(u), note = "Sign in again to refresh your token." });
}).RequireAuthorization();

// ---- owner: registration approvals ----
app.MapGet("/admin/users", (string? status) =>
    Results.Ok(db.Query("SELECT id,email,name,role,status,created FROM users" + (status is null ? "" : " WHERE status=@status") + " ORDER BY id DESC LIMIT 500", status is null ? null : new { status })))
    .RequireAuthorization(new AuthorizeAttribute { Roles = "admin" });
app.MapPost("/admin/users/{id:long}/approve", (long id, ClaimsPrincipal u) =>
{
    // approved accounts become publishers; revoking/changing the role is a separate explicit action
    if (db.Exec("UPDATE users SET status='active', role=CASE WHEN role='user' THEN 'publisher' ELSE role END WHERE id=@id AND status<>'active'", new { id }) == 0) return Results.NotFound();
    Audit(Uid(u), "approve_user", $"user={id}");
    return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = "admin" });
app.MapPost("/admin/users/{id:long}/reject", (long id, ClaimsPrincipal u) =>
{
    if (id == Uid(u)) return Bad("You cannot reject yourself.");
    if (db.Exec("UPDATE users SET status='rejected' WHERE id=@id", new { id }) == 0) return Results.NotFound();
    db.Exec("DELETE FROM refresh_tokens WHERE user_id=@id", new { id });
    Audit(Uid(u), "reject_user", $"user={id}");
    return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = "admin" });

app.MapPost("/admin/users/{id:long}/role", (long id, RoleReq r, ClaimsPrincipal u) =>
{
    if (!Roles.All.Contains(r.Role)) return Bad("Unknown role.");
    if (db.Exec("UPDATE users SET role=@r WHERE id=@id", new { r = r.Role, id }) == 0) return Results.NotFound();
    Audit(Uid(u), "set_role", $"user={id} role={r.Role}");
    return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = "admin" });

// ---------- uploads (chunked, resumable, SHA-256 verified) ----------
string ChunkDir(string id) => Path.Combine(dataDir, "chunks", id);
long ChunkLen(Dictionary<string, object?> up, int n)
{
    long cs = (long)up["chunk_size"]!, total = (long)up["total"]!;
    return Math.Min(cs, total - n * cs);
}
int ChunkCount(Dictionary<string, object?> up) => (int)(((long)up["total"]! + (long)up["chunk_size"]! - 1) / (long)up["chunk_size"]!);

app.MapPost("/uploads", (UploadInit r, ClaimsPrincipal u) =>
{
    var name = Path.GetFileName(r.FileName ?? "");
    if (name.Length == 0) return Bad("fileName required.");
    if (!UploadScanner.IsAllowedFileName(name, out var err)) return Bad(err);
    if (r.Total <= 0 || r.Total > maxFile) return Bad("Invalid file size.");
    if (r.Sha256 is null || !Regex.IsMatch(r.Sha256, "^[0-9a-fA-F]{64}$")) return Bad("sha256 must be 64 hex chars.");
    var cs = Math.Clamp(r.ChunkSize <= 0 ? 4L * 1024 * 1024 : r.ChunkSize, 1, 32L * 1024 * 1024);
    var id = Guid.NewGuid().ToString("N");
    db.Exec("INSERT INTO uploads(id,user_id,file_name,total,chunk_size,sha256,state,created) VALUES(@id,@u,@n,@t,@cs,@h,'open',@c)", new { id, u = Uid(u), n = name, t = r.Total, cs, h = r.Sha256.ToLowerInvariant(), c = Now() });
    Directory.CreateDirectory(ChunkDir(id));
    return Results.Ok(new { id, chunkSize = cs, chunks = (int)((r.Total + cs - 1) / cs) });
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

Dictionary<string, object?>? OwnUpload(string id, ClaimsPrincipal u) => db.One("SELECT * FROM uploads WHERE id=@id AND user_id=@u", new { id, u = Uid(u) });

app.MapGet("/uploads/{id}", (string id, ClaimsPrincipal u) =>
{
    var up = OwnUpload(id, u); if (up is null) return Results.NotFound();
    var have = Directory.Exists(ChunkDir(id)) ? Directory.GetFiles(ChunkDir(id)).Select(f => int.Parse(Path.GetFileName(f))).OrderBy(x => x).ToArray() : [];
    return Results.Ok(new { id, state = up["state"], total = up["total"], chunkSize = up["chunk_size"], received = have });
}).RequireAuthorization();

app.MapPut("/uploads/{id}/chunks/{n:int}", async (string id, int n, HttpRequest req, ClaimsPrincipal u) =>
{
    var up = OwnUpload(id, u); if (up is null) return Results.NotFound();
    if ((string)up["state"]! != "open") return Bad("Upload is not open.");
    if (n < 0 || n >= ChunkCount(up)) return Bad("Chunk index out of range.");
    var len = ChunkLen(up, n);
    using var ms = new MemoryStream(); await req.Body.CopyToAsync(ms);
    if (ms.Length != len) return Bad($"Chunk {n} must be exactly {len} bytes.");
    await File.WriteAllBytesAsync(Path.Combine(ChunkDir(id), n.ToString()), ms.ToArray());
    return Results.Ok(new { n, size = len });
}).RequireAuthorization();

app.MapPost("/uploads/{id}/complete", (string id, ClaimsPrincipal u) =>
{
    var up = OwnUpload(id, u); if (up is null) return Results.NotFound();
    if ((string)up["state"]! == "complete") return Results.Ok(new { id, state = "complete" });
    int count = ChunkCount(up); var missing = Enumerable.Range(0, count).Where(i => !File.Exists(Path.Combine(ChunkDir(id), i.ToString()))).ToArray();
    if (missing.Length > 0) return Results.Json(new { error = "Missing chunks.", missing }, statusCode: 409);
    var final = Path.Combine(dataDir, "files", id + "_" + (string)up["file_name"]!);
    using (var o = File.Create(final)) for (int i = 0; i < count; i++) { using var c = File.OpenRead(Path.Combine(ChunkDir(id), i.ToString())); c.CopyTo(o); }
    string fail = "";
    if (new FileInfo(final).Length != (long)up["total"]!) fail = "Size mismatch.";
    else if (!Hashing.Verify(final, (string)up["sha256"]!)) fail = "SHA-256 mismatch.";
    else if (final.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) && !UploadScanner.ScanZip(final, out fail)) { }
    if (fail.Length > 0)
    {
        File.Delete(final); db.Exec("UPDATE uploads SET state='failed' WHERE id=@id", new { id }); Audit(Uid(u), "upload_rejected", $"{id}: {fail}");
        return Results.Json(new { error = fail }, statusCode: 422);
    }
    Directory.Delete(ChunkDir(id), true);
    db.Exec("UPDATE uploads SET state='complete' WHERE id=@id", new { id }); Audit(Uid(u), "upload_complete", id);
    return Results.Ok(new { id, state = "complete" });
}).RequireAuthorization();

// ---------- mods ----------
string ListSql(string where, bool anyVersion = false) => $@"SELECT m.id,m.name,m.description,m.category,m.type,m.status,m.cover_url,m.created,m.updated,m.downloads,m.pending_update,
  u.name AS publisher, (SELECT ROUND(AVG(stars),2) FROM ratings r WHERE r.mod_id=m.id) AS rating, (SELECT COUNT(*) FROM ratings r WHERE r.mod_id=m.id) AS rating_count,
  v.id AS version_id, v.version, v.region, v.game_version, v.cusa, v.size, v.sha256
 FROM mods m JOIN users u ON u.id=m.publisher_id JOIN mod_versions v ON v.id=(SELECT MAX(id) FROM mod_versions WHERE mod_id=m.id{(anyVersion ? "" : " AND approved=1")}) {where}";

Dictionary<string, object?> Shape(Dictionary<string, object?> r)
{ if (r.TryGetValue("cusa", out var c) && c is string cs) r["cusa"] = cs.Trim(',').Split(',', StringSplitOptions.RemoveEmptyEntries); return r; }

app.MapGet("/mods", (HttpRequest q) =>
{
    var p = new Dictionary<string, object?>(); var w = new List<string> { "m.status='published'" };
    if (q.Query["q"].ToString() is { Length: > 0 } s) { w.Add("(m.name LIKE @q OR m.description LIKE @q OR u.name LIKE @q)"); p["q"] = $"%{s}%"; }
    if (q.Query["category"].ToString() is { Length: > 0 } c) { w.Add("m.category=@cat"); p["cat"] = c; }
    if (q.Query["type"].ToString() is { Length: > 0 } t) { w.Add("m.type=@type"); p["type"] = t; }
    if (q.Query["gameVersion"].ToString() is { Length: > 0 } gv) { w.Add("v.game_version=@gv"); p["gv"] = gv; }
    if (q.Query["region"].ToString() is { Length: > 0 } rg) { w.Add("v.region=@rg"); p["rg"] = rg.ToUpperInvariant(); }
    if (q.Query["cusa"].ToString() is { Length: > 0 } cu) { w.Add("v.cusa LIKE @cusa"); p["cusa"] = $"%,{cu.ToUpperInvariant()},%"; }
    var order = q.Query["sort"].ToString() switch
    {
        "downloads" => "m.downloads DESC", "rating" => "COALESCE((SELECT AVG(stars) FROM ratings r WHERE r.mod_id=m.id),0) DESC",
        "name" => "m.name COLLATE NOCASE ASC", "updated" => "m.updated DESC", _ => "m.created DESC"
    };
    int limit = Math.Clamp(int.TryParse(q.Query["limit"], out var l) ? l : 50, 1, 200), offset = Math.Max(0, int.TryParse(q.Query["offset"], out var o) ? o : 0);
    return Results.Ok(db.Query(ListSql("WHERE " + string.Join(" AND ", w)) + $" ORDER BY {order} LIMIT {limit} OFFSET {offset}", p).Select(Shape));
});

app.MapGet("/mods/{id:long}", (long id, ClaimsPrincipal u) =>
{
    bool authed = u.Identity?.IsAuthenticated == true;
    var row = db.One(ListSql("WHERE m.id=@id", anyVersion: true), new { id });
    if (row is null) return Results.NotFound();
    bool owner = authed && (long)db.One("SELECT publisher_id FROM mods WHERE id=@id", new { id })!["publisher_id"]! == Uid(u);
    bool staff = authed && AtLeast(u, Roles.Moderator);
    bool published = (string)row["status"]! == "published";
    if (!published && !owner && !staff) return Results.NotFound();
    bool seeAll = owner || staff;
    if (!seeAll)
    {
        row = db.One(ListSql("WHERE m.id=@id"), new { id });
        if (row is null) return Results.NotFound();
    }
    var versions = db.Query("SELECT id,version,region,game_version,cusa,sha256,size,changelog,approved,created FROM mod_versions WHERE mod_id=@id ORDER BY id DESC", new { id }).Select(Shape)
        .Where(v => seeAll || (long)v["approved"]! == 1).ToList();
    var notes = db.One("SELECT install_notes FROM mods WHERE id=@id", new { id })!["install_notes"];
    var manifest = db.One("SELECT manifest_json FROM mod_versions WHERE id=@v", new { v = row["version_id"] })!["manifest_json"];
    return Results.Ok(new
    {
        mod = Shape(row), installNotes = notes, manifest = JsonSerializer.Deserialize<JsonElement>((string)manifest!), versions,
        media = db.Query("SELECT id,kind,url FROM media WHERE mod_id=@id", new { id }),
        comments = db.Query("SELECT c.id,c.body,c.created,u.name AS author FROM comments c JOIN users u ON u.id=c.user_id WHERE c.mod_id=@id ORDER BY c.id DESC LIMIT 100", new { id })
    });
});

app.MapGet("/me/mods", (HttpRequest q, ClaimsPrincipal u) =>
{
    var p = new Dictionary<string, object?> { ["owner"] = Uid(u) }; var w = "WHERE m.publisher_id=@owner";
    if (q.Query["status"].ToString() is { Length: > 0 } s) { w += " AND m.status=@s"; p["s"] = s; }
    return Results.Ok(db.Query(ListSql(w, anyVersion: true) + " ORDER BY m.updated DESC", p).Select(Shape));
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

// validates a version payload and returns (manifestJson, error)
(string? json, string? err) ValidateVersion(VersionReq v, string modType, long uid)
{
    if (string.IsNullOrWhiteSpace(v.Version) || v.Version.Length > 20) return (null, "version required.");
    if (v.Region is not ("US" or "EU")) return (null, "region must be US or EU.");
    if (string.IsNullOrWhiteSpace(v.GameVersion) || v.GameVersion.Length > 20) return (null, "gameVersion required.");
    if (v.Cusa is null || v.Cusa.Length == 0 || !v.Cusa.All(c => cusaRx.IsMatch(c))) return (null, "cusa must be a list of CUSAxxxxx ids.");
    if (v.Manifest?.Files is null || v.Manifest.Files.Length == 0) return (null, "manifest.files required.");
    var up = db.One("SELECT * FROM uploads WHERE id=@id AND user_id=@u AND state='complete'", new { id = v.UploadId ?? "", u = uid });
    if (up is null) return (null, "uploadId must reference your completed upload.");
    var file = Path.Combine(dataDir, "files", v.UploadId + "_" + (string)up["file_name"]!);
    HashSet<string>? entries = null;
    if (file.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) { using var z = System.IO.Compression.ZipFile.OpenRead(file); entries = z.Entries.Where(e => e.Name.Length > 0).Select(e => e.FullName.Replace('\\', '/')).ToHashSet(StringComparer.OrdinalIgnoreCase); }
    foreach (var f in v.Manifest.Files)
    {
        if (!policy.TryResolve(f.Target ?? "", out _, out var e)) return (null, $"Target '{f.Target}': {e}");
        var src = (f.Source ?? "").Replace('\\', '/');
        if (src.Length == 0 || src.StartsWith('/') || src.Split('/').Contains("..")) return (null, $"Invalid source '{f.Source}'.");
        if (UploadScanner.Blocked.Contains(Path.GetExtension(src))) return (null, $"Blocked file type in manifest: {src}");
        if (entries is not null ? !entries.Contains(src) : !string.Equals(src, (string)up["file_name"]!, StringComparison.OrdinalIgnoreCase)) return (null, $"Source '{src}' not found in uploaded package.");
    }
    var dlc = v.Manifest.DlcName;
    if (dlc is not null)
    {
        if (modType != "addon") return (null, "dlcName is only valid for add-on mods.");
        if (!DlcListEditor.IsValidDlcName(dlc)) return (null, "Invalid dlcName.");
        if (!policy.TryResolve(v.Manifest.DlcListPath ?? "", out _, out var e2)) return (null, "dlcListPath: " + e2);
    }
    return (JsonSerializer.Serialize(v.Manifest), null);
}

long AddVersion(long modId, VersionReq v, string manifest, bool approved)
{
    var up = db.One("SELECT * FROM uploads WHERE id=@id", new { id = v.UploadId })!;
    var file = Path.Combine(dataDir, "files", v.UploadId + "_" + (string)up["file_name"]!);
    return db.Insert("INSERT INTO mod_versions(mod_id,version,region,game_version,cusa,sha256,size,changelog,manifest_json,file_path,approved,created) VALUES(@m,@v,@r,@g,@c,@h,@s,@cl,@mj,@fp,@ap,@now)",
        new { m = modId, v = v.Version, r = v.Region, g = v.GameVersion, c = "," + string.Join(',', v.Cusa!.Select(x => x.ToUpperInvariant()).Distinct()) + ",", h = (string)up["sha256"]!, s = (long)up["total"]!, cl = v.Changelog, mj = manifest, fp = file, ap = approved ? 1 : 0, now = Now() });
}

app.MapPost("/mods", (ModReq r, ClaimsPrincipal u) =>
{
    if (string.IsNullOrWhiteSpace(r.Name) || r.Name.Length > 80) return Bad("name required (max 80).");
    if (string.IsNullOrWhiteSpace(r.Description) || r.Description.Length > 8000) return Bad("description required.");
    if (!Categories.Contains(r.Category)) return Bad("Unknown category.");
    if (!Types.Contains(r.Type)) return Bad("Unknown type.");
    if (r.Type == "menu" && r.Category != "menus") return Bad("Mod menus must use the 'menus' category.");
    if (r.Version is null) return Bad("version required.");
    var (json, err) = ValidateVersion(r.Version, r.Type!, Uid(u)); if (err is not null) return Bad(err);
    bool auto = AtLeast(u, Roles.Moderator);
    var id = db.Insert("INSERT INTO mods(publisher_id,name,description,category,type,status,install_notes,created,updated) VALUES(@p,@n,@d,@c,@t,@s,@i,@now,@now)",
        new { p = Uid(u), n = r.Name.Trim(), d = r.Description, c = r.Category, t = r.Type, s = auto ? "published" : "review", i = r.InstallNotes, now = Now() });
    AddVersion(id, r.Version, json!, auto);
    Audit(Uid(u), "mod_create", $"mod={id}");
    return Results.Ok(new { id, status = auto ? "published" : "review" });
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

bool CanManage(ClaimsPrincipal u, long modId) => db.One("SELECT publisher_id FROM mods WHERE id=@id", new { id = modId }) is { } m && ((long)m["publisher_id"]! == Uid(u) || AtLeast(u, Roles.Admin));

app.MapPut("/mods/{id:long}", (long id, ModReq r, ClaimsPrincipal u) =>
{
    if (!CanManage(u, id)) return Results.NotFound();
    if (r.Category is not null && !Categories.Contains(r.Category)) return Bad("Unknown category.");
    db.Exec("UPDATE mods SET name=COALESCE(@n,name),description=COALESCE(@d,description),category=COALESCE(@c,category),install_notes=COALESCE(@i,install_notes),updated=@now WHERE id=@id",
        new { n = r.Name, d = r.Description, c = r.Category, i = r.InstallNotes, now = Now(), id });
    Audit(Uid(u), "mod_update", $"mod={id}"); return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

app.MapPost("/mods/{id:long}/versions", (long id, VersionReq v, ClaimsPrincipal u) =>
{
    if (!CanManage(u, id)) return Results.NotFound();
    var mod = db.One("SELECT type FROM mods WHERE id=@id", new { id })!;
    var (json, err) = ValidateVersion(v, (string)mod["type"]!, Uid(u)); if (err is not null) return Bad(err);
    if (db.One("SELECT id FROM mod_versions WHERE mod_id=@id AND version=@v", new { id, v = v.Version }) is not null) return Results.Conflict(new { error = "Version already exists." });
    bool auto = AtLeast(u, Roles.Moderator);
    var vid = AddVersion(id, v, json!, auto);
    db.Exec("UPDATE mods SET updated=@now, pending_update=@p WHERE id=@id", new { now = Now(), p = auto ? 0 : 1, id });
    Audit(Uid(u), "version_add", $"mod={id} version={v.Version}");
    return Results.Ok(new { id = vid, status = auto ? "published" : "pending_review" });
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

app.MapPost("/mods/{id:long}/pause", (long id, ClaimsPrincipal u) =>
{
    if (!CanManage(u, id)) return Results.NotFound();
    var s = (string)db.One("SELECT status FROM mods WHERE id=@id", new { id })!["status"]!;
    var ns = s == "published" ? "paused" : s == "paused" ? "published" : null;
    if (ns is null) return Bad($"Cannot pause/resume a mod in status '{s}'.");
    db.Exec("UPDATE mods SET status=@s WHERE id=@id", new { s = ns, id }); Audit(Uid(u), "mod_" + ns, $"mod={id}");
    return Results.Ok(new { status = ns });
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

app.MapDelete("/mods/{id:long}", (long id, ClaimsPrincipal u) =>
{
    if (!CanManage(u, id)) return Results.NotFound();
    foreach (var f in db.Query("SELECT file_path FROM mod_versions WHERE mod_id=@id", new { id })) { var p = (string)f["file_path"]!; if (File.Exists(p)) File.Delete(p); }
    db.Exec("DELETE FROM mods WHERE id=@id", new { id }); Audit(Uid(u), "mod_delete", $"mod={id}");
    return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

// media (cover/preview images from completed uploads)
app.MapPost("/mods/{id:long}/media", (long id, MediaReq r, ClaimsPrincipal u) =>
{
    if (!CanManage(u, id)) return Results.NotFound();
    if (r.Kind is not ("cover" or "preview")) return Bad("kind must be cover or preview.");
    var up = db.One("SELECT * FROM uploads WHERE id=@id AND user_id=@u AND state='complete'", new { id = r.UploadId ?? "", u = Uid(u) });
    if (up is null) return Bad("uploadId must reference your completed upload.");
    var ext = Path.GetExtension((string)up["file_name"]!).ToLowerInvariant();
    if (ext is not (".png" or ".jpg" or ".jpeg" or ".webp" or ".mp4")) return Bad("Media must be png/jpg/webp/mp4.");
    var src = Path.Combine(dataDir, "files", r.UploadId + "_" + (string)up["file_name"]!);
    var mid = db.Insert("INSERT INTO media(mod_id,kind,url) VALUES(@m,@k,'')", new { m = id, k = r.Kind });
    var dest = Path.Combine(dataDir, "media", mid + ext); File.Move(src, dest, true);
    db.Exec("UPDATE media SET url=@u WHERE id=@id", new { u = $"/media/{mid}", id = mid });
    if (r.Kind == "cover") db.Exec("UPDATE mods SET cover_url=@u WHERE id=@id", new { u = $"/media/{mid}", id });
    return Results.Ok(new { id = mid, url = $"/media/{mid}" });
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

app.MapDelete("/media/{mid:long}", (long mid, ClaimsPrincipal u) =>
{
    var m = db.One("SELECT mod_id FROM media WHERE id=@id", new { id = mid });
    if (m is null || !CanManage(u, (long)m["mod_id"]!)) return Results.NotFound();
    foreach (var f in Directory.GetFiles(Path.Combine(dataDir, "media"), mid + ".*")) File.Delete(f);
    db.Exec("DELETE FROM media WHERE id=@id", new { id = mid }); return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = Publishers });

app.MapGet("/media/{mid:long}", (long mid) =>
{
    var f = Directory.GetFiles(Path.Combine(dataDir, "media"), mid + ".*").FirstOrDefault(); if (f is null) return Results.NotFound();
    var ct = Path.GetExtension(f).ToLowerInvariant() switch { ".png" => "image/png", ".jpg" or ".jpeg" => "image/jpeg", ".webp" => "image/webp", ".mp4" => "video/mp4", _ => "application/octet-stream" };
    return Results.File(f, ct, enableRangeProcessing: true);
});

// ---------- download (range/resume support, hash in header) ----------
app.MapGet("/files/{versionId:long}", (long versionId, HttpContext ctx) =>
{
    var v = db.One("SELECT v.file_path,v.sha256,v.mod_id,v.approved,m.status FROM mod_versions v JOIN mods m ON m.id=v.mod_id WHERE v.id=@id", new { id = versionId });
    if (v is null || (long)v["approved"]! != 1 || (string)v["status"]! != "published" || !File.Exists((string)v["file_path"]!)) return Results.NotFound();
    ctx.Response.Headers["X-Content-SHA256"] = (string)v["sha256"]!;
    // count only the start of a download (not Range continuations)
    if (!ctx.Request.Headers.ContainsKey("Range") || ctx.Request.Headers.Range.ToString().StartsWith("bytes=0-"))
        db.Exec("UPDATE mods SET downloads=downloads+1 WHERE id=@id", new { id = v["mod_id"] });
    return Results.File((string)v["file_path"]!, "application/octet-stream", Path.GetFileName((string)v["file_path"]!)[33..], enableRangeProcessing: true);
});

app.MapGet("/review/files/{versionId:long}", (long versionId) =>
{
    var v = db.One("SELECT file_path FROM mod_versions WHERE id=@id", new { id = versionId });
    return v is null ? Results.NotFound() : Results.File((string)v["file_path"]!, "application/octet-stream", enableRangeProcessing: true);
}).RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });

// ---------- community ----------
app.MapPost("/mods/{id:long}/rating", (long id, RatingReq r, ClaimsPrincipal u) =>
{
    if (r.Stars is < 1 or > 5) return Bad("stars must be 1-5.");
    if (db.One("SELECT id FROM mods WHERE id=@id AND status='published'", new { id }) is null) return Results.NotFound();
    db.Exec("INSERT INTO ratings(user_id,mod_id,stars) VALUES(@u,@m,@s) ON CONFLICT(user_id,mod_id) DO UPDATE SET stars=@s", new { u = Uid(u), m = id, s = r.Stars });
    return Results.Ok();
}).RequireAuthorization();

app.MapPost("/mods/{id:long}/comments", (long id, CommentReq r, ClaimsPrincipal u) =>
{
    if (string.IsNullOrWhiteSpace(r.Body) || r.Body.Length > 1000) return Bad("body required (max 1000).");
    if (db.One("SELECT id FROM mods WHERE id=@id AND status='published'", new { id }) is null) return Results.NotFound();
    var cid = db.Insert("INSERT INTO comments(mod_id,user_id,body,created) VALUES(@m,@u,@b,@c)", new { m = id, u = Uid(u), b = r.Body.Trim(), c = Now() });
    return Results.Ok(new { id = cid });
}).RequireAuthorization();

app.MapDelete("/comments/{id:long}", (long id, ClaimsPrincipal u) =>
{
    var c = db.One("SELECT user_id FROM comments WHERE id=@id", new { id });
    if (c is null || ((long)c["user_id"]! != Uid(u) && !AtLeast(u, Roles.Moderator))) return Results.NotFound();
    db.Exec("DELETE FROM comments WHERE id=@id", new { id }); Audit(Uid(u), "comment_delete", $"{id}"); return Results.Ok();
}).RequireAuthorization();

app.MapPost("/mods/{id:long}/reports", (long id, ReportReq r, ClaimsPrincipal u) =>
{
    if (string.IsNullOrWhiteSpace(r.Reason) || r.Reason.Length > 1000) return Bad("reason required.");
    if (db.One("SELECT id FROM mods WHERE id=@id", new { id }) is null) return Results.NotFound();
    var rid = db.Insert("INSERT INTO reports(mod_id,reporter_id,reason,created) VALUES(@m,@u,@r,@c)", new { m = id, u = Uid(u), r = r.Reason.Trim(), c = Now() });
    return Results.Ok(new { id = rid });
}).RequireAuthorization();

app.MapPost("/favorites/{id:long}", (long id, ClaimsPrincipal u) => { db.Exec("INSERT OR IGNORE INTO favorites(user_id,mod_id) VALUES(@u,@m)", new { u = Uid(u), m = id }); return Results.Ok(); }).RequireAuthorization();
app.MapDelete("/favorites/{id:long}", (long id, ClaimsPrincipal u) => { db.Exec("DELETE FROM favorites WHERE user_id=@u AND mod_id=@m", new { u = Uid(u), m = id }); return Results.Ok(); }).RequireAuthorization();
app.MapGet("/favorites", (ClaimsPrincipal u) => Results.Ok(db.Query(ListSql("WHERE m.status='published' AND m.id IN (SELECT mod_id FROM favorites WHERE user_id=@uid)"), new { uid = Uid(u) }).Select(Shape))).RequireAuthorization();

// ---------- moderation ----------
app.MapGet("/admin/queue", () => Results.Ok(db.Query(ListSql("WHERE m.status='review' OR m.pending_update=1", anyVersion: true)).Select(Shape)))
    .RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });

app.MapPost("/admin/mods/{id:long}/approve", (long id, ClaimsPrincipal u) =>
{
    if (db.Exec("UPDATE mods SET status='published',pending_update=0,updated=@n WHERE id=@id AND status IN ('review','published')", new { n = Now(), id }) == 0) return Results.NotFound();
    db.Exec("UPDATE mod_versions SET approved=1 WHERE mod_id=@id", new { id }); Audit(Uid(u), "mod_approve", $"mod={id}"); return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });

app.MapPost("/admin/mods/{id:long}/reject", (long id, RejectReq r, ClaimsPrincipal u) =>
{
    var m = db.One("SELECT status FROM mods WHERE id=@id", new { id }); if (m is null) return Results.NotFound();
    bool everPublished = db.Scalar<long>("SELECT COUNT(*) FROM mod_versions WHERE mod_id=@id AND approved=1", new { id }) > 0;
    if (everPublished) // reject only the pending update
    {
        foreach (var f in db.Query("SELECT file_path FROM mod_versions WHERE mod_id=@id AND approved=0", new { id })) { var p = (string)f["file_path"]!; if (File.Exists(p)) File.Delete(p); }
        db.Exec("DELETE FROM mod_versions WHERE mod_id=@id AND approved=0", new { id }); db.Exec("UPDATE mods SET pending_update=0 WHERE id=@id", new { id });
    }
    else db.Exec("UPDATE mods SET status='rejected' WHERE id=@id", new { id });
    Audit(Uid(u), "mod_reject", $"mod={id} reason={r.Reason}"); return Results.Ok();
}).RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });

app.MapGet("/admin/reports", () => Results.Ok(db.Query("SELECT * FROM reports ORDER BY id DESC LIMIT 200"))).RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });
app.MapPost("/admin/reports/{id:long}/resolve", (long id) => { db.Exec("UPDATE reports SET state='resolved' WHERE id=@id", new { id }); return Results.Ok(); }).RequireAuthorization(new AuthorizeAttribute { Roles = Moderators });
app.MapGet("/admin/audit", () => Results.Ok(db.Query("SELECT * FROM audit_log ORDER BY id DESC LIMIT 500"))).RequireAuthorization(new AuthorizeAttribute { Roles = "admin" });
app.MapGet("/me/activity", (ClaimsPrincipal u) => Results.Ok(db.Query("SELECT action,detail,at FROM audit_log WHERE user_id=@u ORDER BY id DESC LIMIT 200", new { u = Uid(u) }))).RequireAuthorization();

app.Run();

public record RegisterReq(string? Email, string? Name, string? Password);
public record LoginReq(string? Email, string? Password);
public record RefreshReq(string? RefreshToken);
public record RoleReq(string? Role);
public record JoinReq(string? AccessPassword, string? Name);
public record UploadInit(string? FileName, long Total, string? Sha256, long ChunkSize);
public record FileMap(string? Source, string? Target);
public record Manifest(FileMap[]? Files, string? DlcName, string? DlcListPath);
public record VersionReq(string? Version, string? Region, string? GameVersion, string[]? Cusa, string? UploadId, string? Changelog, Manifest? Manifest);
public record ModReq(string? Name, string? Description, string? Category, string? Type, string? InstallNotes, VersionReq? Version);
public record MediaReq(string? Kind, string? UploadId);
public record RatingReq(int Stars);
public record CommentReq(string? Body);
public record ReportReq(string? Reason);
public record RejectReq(string? Reason);
public partial class Program { }
