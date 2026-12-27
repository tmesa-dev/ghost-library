namespace Ghost.Core;

/// <summary>Restricts where a mod may write. Paths are virtual (console-style) and normalised before checks.</summary>
public sealed class InstallPathPolicy
{
    private readonly string[] _allowedRoots;
    public InstallPathPolicy(IEnumerable<string> allowedRoots) =>
        _allowedRoots = allowedRoots.Select(Normalize).Select(r => r.TrimEnd('/') + "/").ToArray();

    public static string Normalize(string p) => p.Replace('\\', '/').Trim();

    public bool TryResolve(string path, out string normalized, out string error)
    {
        normalized = ""; error = "";
        var p = Normalize(path);
        if (p.Length == 0 || p.Contains('\0')) { error = "Empty or invalid path."; return false; }
        if (!p.StartsWith('/')) { error = "Path must be absolute."; return false; }
        var parts = new List<string>();
        foreach (var seg in p.Split('/', StringSplitOptions.RemoveEmptyEntries))
        {
            if (seg == ".") continue;
            if (seg == "..") { error = "Path traversal is not allowed."; return false; }
            parts.Add(seg);
        }
        normalized = "/" + string.Join('/', parts);
        var withSlash = normalized + "/";
        if (!_allowedRoots.Any(r => withSlash.StartsWith(r, StringComparison.Ordinal))) { error = $"Path '{normalized}' is outside allowed locations."; return false; }
        return true;
    }
}
