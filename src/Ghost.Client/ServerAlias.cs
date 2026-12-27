namespace Ghost.Client;

/// <summary>Lets users type a short name (e.g. "go-st") instead of a full server address.</summary>
public static class ServerAlias
{
    public static readonly IReadOnlyDictionary<string, string> Defaults = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
    {
        // Point this at the real hosted Ghost server once one is deployed (editable in %APPDATA%\GhostManager\settings.json).
        ["go-st"] = "http://localhost:5080",
    };

    /// <summary>Returns the full URL for an alias, or the input itself (normalised) when it is already an address.</summary>
    public static string Resolve(string input, IDictionary<string, string>? custom = null)
    {
        var t = (input ?? "").Trim().TrimEnd('/');
        if (custom is not null && custom.TryGetValue(t, out var c)) return c.TrimEnd('/');
        if (Defaults.TryGetValue(t, out var d)) return d.TrimEnd('/');
        if (t.Length > 0 && !t.Contains("://")) t = "http://" + t;
        return t;
    }
}
