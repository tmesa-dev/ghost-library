using System.Security.Cryptography;
namespace Ghost.Core;

public static class Hashing
{
    public static string Sha256File(string path) { using var s = File.OpenRead(path); return Convert.ToHexStringLower(SHA256.HashData(s)); }
    public static string Sha256Bytes(byte[] b) => Convert.ToHexStringLower(SHA256.HashData(b));
    public static bool Verify(string path, string expectedHex) => string.Equals(Sha256File(path), expectedHex, StringComparison.OrdinalIgnoreCase);
}
