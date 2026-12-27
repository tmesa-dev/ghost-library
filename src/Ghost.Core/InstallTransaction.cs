namespace Ghost.Core;

public sealed record InstallStep(string SourceFile, string TargetPath, bool Overwrite);
public sealed record InstallPlan(string ModId, IReadOnlyList<InstallStep> Steps, string? DlcName = null, string? DlcListPath = null);
public sealed record InstallResult(bool Success, string? Error, IReadOnlyList<string> Log);

/// <summary>Executes an install plan under a root directory with backup + full rollback on failure.</summary>
public sealed class InstallTransaction
{
    private readonly string _root; private readonly InstallPathPolicy _policy; private readonly string _backupDir;
    public InstallTransaction(string rootDir, InstallPathPolicy policy, string backupDir)
    { _root = Path.GetFullPath(rootDir); _policy = policy; _backupDir = backupDir; }

    private string Map(string virt) => Path.GetFullPath(Path.Combine(_root, virt.TrimStart('/')));

    public InstallResult Run(InstallPlan plan, Func<InstallStep, bool>? confirmOverwrite = null, Action<InstallStep>? failureInjection = null)
    {
        var log = new List<string>(); var created = new List<string>(); var backups = new List<(string target, string bak)>();
        Directory.CreateDirectory(_backupDir);
        try
        {
            foreach (var s in plan.Steps)
            {
                if (!_policy.TryResolve(s.TargetPath, out var n, out var err)) throw new InvalidOperationException(err);
                if (!File.Exists(s.SourceFile)) throw new FileNotFoundException("Missing source file", s.SourceFile);
                if (!Map(n).StartsWith(_root, StringComparison.Ordinal)) throw new InvalidOperationException("Path escapes install root.");
                if (File.Exists(Map(n)) && !(s.Overwrite && (confirmOverwrite?.Invoke(s) ?? false)))
                    throw new InvalidOperationException($"Refusing to overwrite '{n}' without user approval.");
            }
            log.Add("Validation passed.");
            foreach (var s in plan.Steps)
            {
                _policy.TryResolve(s.TargetPath, out var n, out _); var dest = Map(n);
                Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
                if (File.Exists(dest)) { var bak = Path.Combine(_backupDir, Guid.NewGuid().ToString("N")); File.Copy(dest, bak); backups.Add((dest, bak)); }
                else created.Add(dest);
                failureInjection?.Invoke(s);
                File.Copy(s.SourceFile, dest, true); log.Add($"Wrote {n}");
            }
            if (plan.DlcName is not null && plan.DlcListPath is not null)
            {
                if (!_policy.TryResolve(plan.DlcListPath, out var n, out var err)) throw new InvalidOperationException(err);
                var p = Map(n); var bak = Path.Combine(_backupDir, Guid.NewGuid().ToString("N")); File.Copy(p, bak); backups.Add((p, bak));
                var r = DlcListEditor.AddEntry(File.ReadAllText(p), plan.DlcName);
                if (r.Changed) File.WriteAllText(p, r.Xml);
                log.Add("dlclist: " + r.Message);
            }
            return new InstallResult(true, null, log);
        }
        catch (Exception ex)
        {
            foreach (var (t, b) in backups) File.Copy(b, t, true);
            foreach (var c in created) if (File.Exists(c)) File.Delete(c);
            log.Add("ROLLED BACK: " + ex.Message);
            return new InstallResult(false, ex.Message, log);
        }
    }
}
