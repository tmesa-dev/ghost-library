using System.Security.Cryptography;
using System.Text.Json;
namespace Ghost.Client;

/// <summary>
/// Signed-update support shared by the Windows apps.
/// update.json lists the newest version and the SHA-256 of each installer; update.sig is an ECDSA P-256 / SHA-256
/// signature over the exact bytes of update.json. The matching PUBLIC key is compiled into the app, so an update
/// source (GitHub, a mirror, a custom URL, the Ghost server) can never push code the owner did not sign.
/// </summary>
public static class UpdateSigning
{
    public static (string privatePem, string publicPem) NewKeyPair()
    {
        using var k = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        return (k.ExportPkcs8PrivateKeyPem(), k.ExportSubjectPublicKeyInfoPem());
    }
    public static string Sign(string privatePem, byte[] data) { using var k = ECDsa.Create(); k.ImportFromPem(privatePem); return Convert.ToBase64String(k.SignData(data, HashAlgorithmName.SHA256)); }
    public static bool Verify(string publicPem, byte[] data, string signatureB64)
    {
        try { using var k = ECDsa.Create(); k.ImportFromPem(publicPem); return k.VerifyData(data, Convert.FromBase64String(signatureB64.Trim()), HashAlgorithmName.SHA256); }
        catch (Exception e) when (e is FormatException or CryptographicException or ArgumentException) { return false; }
    }
}

public sealed record UpdateFile(string File, string Sha256, long Size);
public sealed record UpdateManifest(string Version, string? Notes, Dictionary<string, UpdateFile> Components);

public enum UpdateState { UpToDate, Available, Unreachable, Untrusted }
public sealed record UpdateCheck(UpdateState State, UpdateManifest? Manifest = null, UpdateFile? File = null, Uri? FileUrl = null, string? Error = null)
{
    public bool IsAvailable => State == UpdateState.Available;
}

public enum UpdateSourceKind { GitHub, Server, Custom }

public static class Updater
{
    /// <summary>Where the project's releases live. Override in settings if you fork.</summary>
    public const string DefaultRepo = "tmesa-dev/ghost-library";

    public static Uri ManifestUrl(UpdateSourceKind kind, string? serverUrl, string? customUrl, string repo = DefaultRepo)
    {
        switch (kind)
        {
            case UpdateSourceKind.GitHub: return new Uri($"https://github.com/{repo}/releases/latest/download/update.json");
            case UpdateSourceKind.Server:
                if (string.IsNullOrWhiteSpace(serverUrl)) throw new ArgumentException("No server address set.");
                return new Uri(serverUrl.TrimEnd('/') + "/updates/update.json");
            default:
                var c = (customUrl ?? "").Trim();
                if (c.Length == 0) throw new ArgumentException("No custom update address set.");
                if (!c.Contains("://")) c = "https://" + c;
                return new Uri(c.EndsWith(".json", StringComparison.OrdinalIgnoreCase) ? c : c.TrimEnd('/') + "/update.json");
        }
    }

    /// <summary>True when <paramref name="candidate"/> is a strictly newer dotted version than <paramref name="current"/>.</summary>
    public static bool IsNewer(string candidate, string current) =>
        Version.TryParse(Pad(candidate), out var a) && Version.TryParse(Pad(current), out var b) && a > b;
    static string Pad(string v) { v = v.Trim().TrimStart('v', 'V'); var n = v.Split('.').Length; return n < 2 ? v + ".0" : v; }

    /// <summary>Fetches and verifies the manifest. Never throws: failures are reported in the result.</summary>
    public static async Task<UpdateCheck> CheckAsync(HttpClient http, Uri manifestUrl, string currentVersion, string component, string publicKeyPem, CancellationToken ct = default)
    {
        try
        {
            var body = await GetBytes(http, manifestUrl, 256 * 1024, ct);
            var sig = System.Text.Encoding.ASCII.GetString(await GetBytes(http, new Uri(manifestUrl, "update.sig"), 4096, ct));
            if (!UpdateSigning.Verify(publicKeyPem, body, sig)) return new UpdateCheck(UpdateState.Untrusted, Error: "The update information is not signed by the owner.");
            var m = JsonSerializer.Deserialize<UpdateManifest>(body, new JsonSerializerOptions(JsonSerializerDefaults.Web));
            if (m is null || string.IsNullOrWhiteSpace(m.Version) || m.Components is null) return new UpdateCheck(UpdateState.Unreachable, Error: "Bad update file.");
            if (!IsNewer(m.Version, currentVersion)) return new UpdateCheck(UpdateState.UpToDate, m);
            if (!m.Components.TryGetValue(component, out var f)) return new UpdateCheck(UpdateState.UpToDate, m);   // new version, but not for this app
            if (f.File.Contains('/') || f.File.Contains('\\') || f.File.Contains("..")) return new UpdateCheck(UpdateState.Untrusted, Error: "Unsafe file name in update.");
            return new UpdateCheck(UpdateState.Available, m, f, new Uri(manifestUrl, f.File));
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or InvalidOperationException or UriFormatException or ArgumentException)
        {
            return new UpdateCheck(UpdateState.Unreachable, Error: e.Message);
        }
    }

    static async Task<byte[]> GetBytes(HttpClient http, Uri url, int max, CancellationToken ct)
    {
        using var r = await http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, ct); r.EnsureSuccessStatusCode();
        if (r.Content.Headers.ContentLength > max) throw new HttpRequestException("Update file too large.");
        using var s = await r.Content.ReadAsStreamAsync(ct); using var ms = new MemoryStream(); var buf = new byte[8192]; int n;
        while ((n = await s.ReadAsync(buf, ct)) > 0) { ms.Write(buf, 0, n); if (ms.Length > max) throw new HttpRequestException("Update file too large."); }
        return ms.ToArray();
    }

    /// <summary>Downloads the installer next to <paramref name="destDir"/>, checks size and SHA-256, and returns its path. The file is deleted if the hash is wrong.</summary>
    public static async Task<string> DownloadAsync(HttpClient http, UpdateCheck check, string destDir, IProgress<(long done, long total)>? progress = null, CancellationToken ct = default)
    {
        if (!check.IsAvailable || check.File is null || check.FileUrl is null) throw new InvalidOperationException("No update to download.");
        Directory.CreateDirectory(destDir);
        var path = Path.Combine(destDir, check.File.File); var part = path + ".part"; File.Delete(path);
        using (var r = await http.GetAsync(check.FileUrl, HttpCompletionOption.ResponseHeadersRead, ct))
        {
            r.EnsureSuccessStatusCode();
            long total = r.Content.Headers.ContentLength ?? check.File.Size;
            await using var s = await r.Content.ReadAsStreamAsync(ct); await using var o = File.Create(part);
            var buf = new byte[81920]; long done = 0; int n;
            while ((n = await s.ReadAsync(buf, ct)) > 0) { await o.WriteAsync(buf.AsMemory(0, n), ct); done += n; progress?.Report((done, total)); }
        }
        string actual; await using (var f = File.OpenRead(part)) actual = Convert.ToHexStringLower(await SHA256.HashDataAsync(f, ct));
        if (!string.Equals(actual, check.File.Sha256, StringComparison.OrdinalIgnoreCase) || new FileInfo(part).Length != check.File.Size)
        { File.Delete(part); throw new InvalidDataException("The downloaded update is damaged or was tampered with; it was deleted."); }
        File.Move(part, path); return path;
    }
}

/// <summary>The owner's PUBLIC update-signing key. The private half never leaves the owner's machine.</summary>
public static class UpdateKey
{
    public const string PublicPem = "-----BEGIN PUBLIC KEY-----\nMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE6P7NUpd4UV7x8YiTUYOYfO3Spwqu\njQa42nx/xh1Dc9TzHwhY65aOTiA5+Hsm1SjZVAr8oTPgqu+S7R2g6i96YA==\n-----END PUBLIC KEY-----\n";
}
