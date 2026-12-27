// Owner-side release tool.
//   keygen   <outDir>                      create the update-signing key pair (do this ONCE; keep update-signing.pem secret)
//   manifest <dir> <version> <notes> <key.pem>   hash the installers found in <dir>, write update.json + update.sig next to them
using System.Security.Cryptography;
using System.Text.Json;
using Ghost.Client;

if (args.Length >= 2 && args[0] == "keygen")
{
    var priv = Path.Combine(args[1], "update-signing.pem"); Directory.CreateDirectory(args[1]);
    if (File.Exists(priv)) { Console.Error.WriteLine("A key already exists there. Refusing to overwrite it (existing installs trust it)."); return 1; }
    var (p, pub) = UpdateSigning.NewKeyPair();
    File.WriteAllText(priv, p); File.WriteAllText(Path.Combine(args[1], "update-public.pem"), pub);
    Console.WriteLine("Private key: " + priv + "  (KEEP SECRET, BACK IT UP, never commit it)\nPublic key (put in UpdateKey.PublicPem):\n" + pub);
    return 0;
}
if (args.Length >= 5 && args[0] == "manifest")
{
    var dir = args[1]; var version = args[2]; var notes = args[3]; var key = File.ReadAllText(args[4]);
    var map = new Dictionary<string, string> { ["manager"] = "Ghost-Manager-Setup.exe", ["pkg"] = $"Ghost-Library-{version}.pkg" };
    var comps = new Dictionary<string, UpdateFile>();
    foreach (var (name, file) in map)
    {
        var path = Path.Combine(dir, file); if (!File.Exists(path)) { Console.WriteLine("skip (not found): " + file); continue; }
        using var f = File.OpenRead(path); comps[name] = new UpdateFile(file, Convert.ToHexStringLower(SHA256.HashData(f)), new FileInfo(path).Length);
    }
    var bytes = JsonSerializer.SerializeToUtf8Bytes(new UpdateManifest(version, notes, comps), new JsonSerializerOptions(JsonSerializerDefaults.Web) { WriteIndented = true });
    File.WriteAllBytes(Path.Combine(dir, "update.json"), bytes);
    File.WriteAllText(Path.Combine(dir, "update.sig"), UpdateSigning.Sign(key, bytes));
    Console.WriteLine($"Wrote update.json + update.sig for {version} ({comps.Count} components).");
    return 0;
}
Console.Error.WriteLine("usage: keygen <outDir> | manifest <dir> <version> <notes> <key.pem>"); return 2;
