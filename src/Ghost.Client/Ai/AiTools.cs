using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Ghost.Core;
namespace Ghost.Client.Ai;

public sealed record ToolSpec(string Name, string Description, JsonObject Parameters);

/// <summary>
/// Tools the AI can call. All paths are confined to <c>Root</c> (a folder the user explicitly granted).
/// Read tools run freely. The only way to modify anything is propose_* (records a proposal, writes nothing)
/// followed by apply_proposal, which asks the user, backs up first, and can be undone with restore_backup.
/// </summary>
public sealed class AiTools
{
    public string Root { get; }
    private readonly string _backupDir;
    private readonly Func<string, Task<bool>> _approve;
    private readonly Dictionary<string, Proposal> _proposals = new();
    const int MaxRead = 200 * 1024;

    sealed record Proposal(string Id, string Description, string File, string NewContent);

    public AiTools(string root, string backupDir, Func<string, Task<bool>> approve)
    { Root = Path.GetFullPath(root).TrimEnd('\\', '/') + Path.DirectorySeparatorChar; _backupDir = backupDir; _approve = approve; Directory.CreateDirectory(backupDir); }

    static JsonObject Schema(params (string name, string type, string desc)[] props) => new()
    {
        ["type"] = "object",
        ["properties"] = new JsonObject(props.Select(p => KeyValuePair.Create(p.name, (JsonNode?)new JsonObject { ["type"] = p.type, ["description"] = p.desc }))),
        ["required"] = new JsonArray(props.Select(p => (JsonNode)p.name).ToArray())
    };

    public IReadOnlyList<ToolSpec> Specs { get; } =
    [
        new("list_files", "List files and folders under a path inside the granted folder.", Schema(("path", "string", "Relative path, '' for root"))),
        new("read_file", "Read a text file (max 200KB).", Schema(("path", "string", "Relative file path"))),
        new("validate_xml", "Check that an XML file is well-formed.", Schema(("path", "string", "Relative file path"))),
        new("find_dlc_duplicates", "List duplicated entries in a dlclist.xml.", Schema(("path", "string", "Relative path to dlclist.xml"))),
        new("read_install_log", "Return the last lines of an install log and any ROLLED BACK/error lines.", Schema(("path", "string", "Relative path to log"))),
        new("find_conflicts", "Find files written by more than one installed mod using ghost-installed.json in the root.", new JsonObject { ["type"] = "object", ["properties"] = new JsonObject() }),
        new("check_install_paths", "Check that every file recorded in ghost-installed.json exists under the root.", new JsonObject { ["type"] = "object", ["properties"] = new JsonObject() }),
        new("propose_dlc_dedupe", "Prepare (do NOT apply) a fix that removes duplicate entries from dlclist.xml. Returns a proposal id.", Schema(("path", "string", "Relative path to dlclist.xml"))),
        new("apply_proposal", "Apply a prepared proposal. The user is asked to approve; a backup is created first.", Schema(("proposal_id", "string", "Id returned by a propose_* tool"))),
        new("restore_backup", "Restore a file from its most recent backup.", Schema(("path", "string", "Relative path of the file to restore"))),
    ];

    bool TryPath(string rel, out string full, out string err)
    {
        err = ""; full = "";
        if (rel is null || rel.Contains('\0')) { err = "bad path"; return false; }
        full = Path.GetFullPath(Path.Combine(Root, rel.Replace('/', Path.DirectorySeparatorChar).TrimStart('\\', '/')));
        if (!(full + Path.DirectorySeparatorChar).StartsWith(Root, StringComparison.OrdinalIgnoreCase)) { err = "Path is outside the folder you granted."; return false; }
        return true;
    }

    public async Task<string> InvokeAsync(string name, JsonElement args)
    {
        try
        {
            string P(string k) => args.TryGetProperty(k, out var v) ? v.GetString() ?? "" : "";
            string Resolve(string k) { if (!TryPath(P(k), out var f, out var e)) throw new UnauthorizedAccessException(e); return f; }
            switch (name)
            {
                case "list_files":
                    {
                        var d = Resolve("path"); if (!Directory.Exists(d)) return "ERROR: not a directory";
                        return string.Join('\n', Directory.EnumerateFileSystemEntries(d).Take(300).Select(e => (Directory.Exists(e) ? "[dir] " : "") + Path.GetRelativePath(Root, e)));
                    }
                case "read_file":
                    {
                        var f = Resolve("path"); if (!File.Exists(f)) return "ERROR: file not found";
                        var b = File.ReadAllBytes(f); return Encoding.UTF8.GetString(b, 0, Math.Min(b.Length, MaxRead));
                    }
                case "validate_xml":
                    { var f = Resolve("path"); try { DlcListEditor.Validate(File.ReadAllText(f)); return "OK: well-formed XML."; } catch (InvalidDataException ex) { return "INVALID: " + ex.Message; } }
                case "find_dlc_duplicates":
                    { var d = DlcListEditor.FindDuplicates(File.ReadAllText(Resolve("path"))); return d.Count == 0 ? "No duplicates." : "Duplicates: " + string.Join(", ", d); }
                case "read_install_log":
                    {
                        var lines = File.ReadAllLines(Resolve("path")); var bad = lines.Where(l => l.Contains("ROLLED BACK") || l.Contains("error", StringComparison.OrdinalIgnoreCase) || l.Contains("Refusing")).ToArray();
                        return "LAST LINES:\n" + string.Join('\n', lines.TakeLast(30)) + "\nPROBLEM LINES:\n" + (bad.Length == 0 ? "none" : string.Join('\n', bad));
                    }
                case "find_conflicts":
                    {
                        var c = InstallRegistry.FindConflicts(InstallRegistry.Load(Path.Combine(Root, InstallRegistry.FileName)));
                        return c.Count == 0 ? "No conflicts." : string.Join('\n', c.Select(x => $"{x.Target} <- {string.Join(", ", x.Mods)}"));
                    }
                case "check_install_paths":
                    {
                        var missing = InstallRegistry.Load(Path.Combine(Root, InstallRegistry.FileName)).SelectMany(m => m.Files.Select(f => (m.ModId, f)))
                            .Where(x => TryPath(x.f, out var full, out _) && !File.Exists(full)).Select(x => $"{x.ModId}: {x.f}").ToArray();
                        return missing.Length == 0 ? "All recorded files exist." : "MISSING:\n" + string.Join('\n', missing);
                    }
                case "propose_dlc_dedupe":
                    {
                        var f = Resolve("path"); var r = DlcListEditor.RemoveDuplicates(File.ReadAllText(f));
                        if (!r.Changed) return "Nothing to fix.";
                        var id = Guid.NewGuid().ToString("N")[..8]; _proposals[id] = new(id, $"Remove duplicate entries from {Path.GetRelativePath(Root, f)} ({r.Message})", f, r.Xml);
                        return $"Proposal {id}: {_proposals[id].Description}. Call apply_proposal to request user approval.";
                    }
                case "apply_proposal":
                    {
                        if (!_proposals.TryGetValue(P("proposal_id"), out var p)) return "ERROR: unknown proposal";
                        if (!await _approve(p.Description)) return "DECLINED by user. Nothing was changed.";
                        DlcListEditor.Validate(p.NewContent);
                        var bak = BackupPath(p.File); File.Copy(p.File, bak, true);
                        File.WriteAllText(p.File, p.NewContent); _proposals.Remove(p.Id);
                        return $"Applied. Backup saved; use restore_backup to undo.";
                    }
                case "restore_backup":
                    {
                        var f = Resolve("path"); var b = Directory.GetFiles(_backupDir, Path.GetFileName(f) + ".*.bak").OrderBy(x => x).LastOrDefault();
                        if (b is null) return "ERROR: no backup found";
                        if (!await _approve($"Restore {Path.GetRelativePath(Root, f)} from backup")) return "DECLINED by user.";
                        File.Copy(b, f, true); return "Restored.";
                    }
                default: return "ERROR: unknown tool " + name;
            }
        }
        catch (UnauthorizedAccessException ex) { return "DENIED: " + ex.Message; }
        catch (Exception ex) when (ex is IOException or System.Xml.XmlException or InvalidDataException or JsonException) { return "ERROR: " + ex.Message; }
    }

    string BackupPath(string file) => Path.Combine(_backupDir, $"{Path.GetFileName(file)}.{DateTime.UtcNow:yyyyMMddHHmmssfff}.bak");
}
