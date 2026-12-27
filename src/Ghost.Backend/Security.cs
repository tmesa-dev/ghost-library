using System.IdentityModel.Tokens.Jwt;
using System.Security.Claims;
using System.Security.Cryptography;
using Microsoft.IdentityModel.Tokens;
using System.Text;
namespace Ghost.Backend;

public static class Passwords
{
    private const int Iter = 210_000;
    public static string Hash(string pw)
    {
        var salt = RandomNumberGenerator.GetBytes(16);
        var h = Rfc2898DeriveBytes.Pbkdf2(pw, salt, Iter, HashAlgorithmName.SHA256, 32);
        return $"{Iter}.{Convert.ToBase64String(salt)}.{Convert.ToBase64String(h)}";
    }
    public static bool Verify(string pw, string stored)
    {
        var p = stored.Split('.'); if (p.Length != 3) return false;
        var h = Rfc2898DeriveBytes.Pbkdf2(pw, Convert.FromBase64String(p[1]), int.Parse(p[0]), HashAlgorithmName.SHA256, 32);
        return CryptographicOperations.FixedTimeEquals(h, Convert.FromBase64String(p[2]));
    }
}

public sealed class TokenService(string key)
{
    public const string Issuer = "ghost-backend";
    public SymmetricSecurityKey Key { get; } = new(Encoding.UTF8.GetBytes(key));
    public string Create(long id, string email, string role)
    {
        var t = new JwtSecurityToken(Issuer, Issuer,
            [new Claim("uid", id.ToString()), new Claim("email", email), new Claim("role", role)],
            expires: DateTime.UtcNow.AddMinutes(30), signingCredentials: new SigningCredentials(Key, SecurityAlgorithms.HmacSha256));
        return new JwtSecurityTokenHandler().WriteToken(t);
    }
    public static string NewRefresh() => Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
}

public static class Roles
{
    public const string User = "user", Publisher = "publisher", Moderator = "moderator", Admin = "admin";
    public static readonly string[] All = [User, Publisher, Moderator, Admin];
    public static int Rank(string r) => Array.IndexOf(All, r);
}

/// <summary>Rules for uploaded mod archives.</summary>
public static class UploadScanner
{
    // Executables / scripts are never accepted inside a mod package.
    public static readonly HashSet<string> Blocked = new(StringComparer.OrdinalIgnoreCase)
        { ".exe", ".dll", ".bat", ".cmd", ".ps1", ".vbs", ".js", ".msi", ".scr", ".com", ".sh", ".elf", ".self", ".prx", ".sprx", ".py", ".jar" };
    public static readonly HashSet<string> AllowedUploadExt = new(StringComparer.OrdinalIgnoreCase) { ".zip", ".rpf", ".ytd", ".ydr", ".yft", ".ytyp", ".ymap", ".meta", ".xml", ".dat", ".awc", ".png", ".jpg", ".jpeg", ".webp", ".mp4" };

    public static bool IsAllowedFileName(string name, out string error)
    {
        error = ""; var ext = Path.GetExtension(name);
        if (Blocked.Contains(ext)) { error = $"Executable file type '{ext}' is not allowed."; return false; }
        if (!AllowedUploadExt.Contains(ext)) { error = $"File type '{ext}' is not allowed."; return false; }
        return true;
    }

    /// <summary>Inspects a zip: blocks executables and path traversal entries.</summary>
    public static bool ScanZip(string path, out string error)
    {
        error = "";
        try
        {
            using var z = System.IO.Compression.ZipFile.OpenRead(path);
            foreach (var e in z.Entries)
            {
                var n = e.FullName.Replace('\\', '/');
                if (n.StartsWith('/') || n.Split('/').Contains("..")) { error = $"Unsafe path in archive: {n}"; return false; }
                if (e.Name.Length > 0 && Blocked.Contains(Path.GetExtension(e.Name))) { error = $"Archive contains blocked file: {n}"; return false; }
            }
            return true;
        }
        catch (InvalidDataException) { error = "Archive is corrupt."; return false; }
    }
}

