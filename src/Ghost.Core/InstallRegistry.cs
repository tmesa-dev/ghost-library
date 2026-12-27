using System.Text.Json;
namespace Ghost.Core;

public sealed record InstalledMod(string ModId, string Version, string[] Files, string? DlcName);

/// <summary>Records what each mod installed (ghost-installed.json) so conflicts can be detected and uninstalls are exact.</summary>
public static class InstallRegistry
{
    public const string FileName = "ghost-installed.json";
    static readonly JsonSerializerOptions Opt = new() { WriteIndented = true };

    public static List<InstalledMod> Load(string path) =>
        File.Exists(path) && File.ReadAllText(path) is { } s && !string.IsNullOrWhiteSpace(s) ? JsonSerializer.Deserialize<List<InstalledMod>>(s) ?? [] : [];

    public static void Save(string path, IEnumerable<InstalledMod> mods) => File.WriteAllText(path, JsonSerializer.Serialize(mods, Opt));

    public static void Record(string path, InstalledMod mod)
    {
        var all = Load(path); all.RemoveAll(m => m.ModId == mod.ModId); all.Add(mod); Save(path, all);
    }

    /// <summary>Targets written by more than one installed mod.</summary>
    public static IReadOnlyList<(string Target, string[] Mods)> FindConflicts(IEnumerable<InstalledMod> mods) =>
        mods.SelectMany(m => m.Files.Select(f => (File: f.Replace('\\', '/').ToLowerInvariant(), m.ModId)))
            .GroupBy(x => x.File).Where(g => g.Select(x => x.ModId).Distinct().Count() > 1)
            .Select(g => (g.Key, g.Select(x => x.ModId).Distinct().ToArray())).ToList();
}

