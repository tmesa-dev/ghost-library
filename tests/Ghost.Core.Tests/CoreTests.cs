using Ghost.Core;
using Xunit;
namespace Ghost.Core.Tests;

public class DlcTests
{
    const string Base = "<?xml version=\"1.0\"?><SMandatoryPacksData><Paths><Item>dlcpacks:/mpbeach/</Item></Paths></SMandatoryPacksData>";
    [Fact] public void AddsPreservingExisting() { var r = DlcListEditor.AddEntry(Base, "mycar"); Assert.True(r.Changed); Assert.Contains("mpbeach", r.Xml); Assert.Contains("dlcpacks:/mycar/", r.Xml); }
    [Fact] public void NoDuplicate() { var a = DlcListEditor.AddEntry(Base, "mycar").Xml; var b = DlcListEditor.AddEntry(a, "MyCar"); Assert.False(b.Changed); Assert.Empty(DlcListEditor.FindDuplicates(b.Xml)); }
    [Fact] public void RejectsBadXml() => Assert.Throws<InvalidDataException>(() => DlcListEditor.AddEntry("<a>", "x"));
    [Theory][InlineData("x/y")][InlineData("a b")][InlineData("")] public void RejectsBadName(string n) => Assert.Throws<ArgumentException>(() => DlcListEditor.EntryFor(n));
    [Fact] public void DetectsDuplicates() => Assert.Single(DlcListEditor.FindDuplicates("<R><Paths><Item>a</Item><Item>A</Item></Paths></R>"));
}

public class RegistryTests
{
    [Fact] public void RemovesDuplicatesKeepingOthers()
    {
        var r = DlcListEditor.RemoveDuplicates("<R><Paths><Item>dlcpacks:/a/</Item><Item>dlcpacks:/b/</Item><Item>DLCPACKS:/A/</Item></Paths></R>");
        Assert.True(r.Changed); Assert.Empty(DlcListEditor.FindDuplicates(r.Xml)); Assert.Contains("/b/", r.Xml);
    }
    [Fact] public void FindsConflicts()
    {
        var c = InstallRegistry.FindConflicts(new[] { new InstalledMod("a", "1", new[] { "/data/x.rpf", "/data/y" }, null), new InstalledMod("b", "1", new[] { "/DATA/x.rpf" }, null) });
        Assert.Single(c); Assert.Equal(2, c[0].Mods.Length);
    }
    [Fact] public void RecordReplacesSameMod()
    {
        var p = Path.GetTempFileName(); try { InstallRegistry.Record(p, new("a", "1", new[] { "/f" }, null)); InstallRegistry.Record(p, new("a", "2", new[] { "/f" }, null)); var l = InstallRegistry.Load(p); Assert.Single(l); Assert.Equal("2", l[0].Version); } finally { File.Delete(p); }
    }
}

public class PolicyTests
{
    readonly InstallPathPolicy p = new(new[] { "/data/orbx/gtav" });
    [Theory][InlineData("/data/orbx/gtav/mods/a.rpf")][InlineData("\\data\\orbx\\gtav\\x")] public void Allows(string s) => Assert.True(p.TryResolve(s, out _, out _));
    [Theory][InlineData("/system/x")][InlineData("/data/orbx/gtav/../../etc")][InlineData("rel/x")][InlineData("/data/orbx/gtavX/a")] public void Blocks(string s) => Assert.False(p.TryResolve(s, out _, out _));
}

public class InstallTests : IDisposable
{
    readonly string d = Path.Combine(Path.GetTempPath(), "ghost_" + Guid.NewGuid().ToString("N"));
    public InstallTests() => Directory.CreateDirectory(d);
    public void Dispose() => Directory.Delete(d, true);
    string Src(string name, string content) { var f = Path.Combine(d, "src_" + name); File.WriteAllText(f, content); return f; }
    InstallTransaction Tx() => new(Path.Combine(d, "root"), new InstallPathPolicy(new[] { "/data/orbx/gtav" }), Path.Combine(d, "bak"));
    string A => Path.Combine(d, "root", "data", "orbx", "gtav", "a.txt");

    [Fact] public void InstallsFiles() { var r = Tx().Run(new("m", new[] { new InstallStep(Src("a", "1"), "/data/orbx/gtav/a.txt", false) })); Assert.True(r.Success); Assert.Equal("1", File.ReadAllText(A)); }
    [Fact] public void RefusesOutsidePath() { var r = Tx().Run(new("m", new[] { new InstallStep(Src("a", "1"), "/system/a.txt", false) })); Assert.False(r.Success); }
    [Fact] public void RefusesOverwriteWithoutConsent()
    {
        Tx().Run(new("m", new[] { new InstallStep(Src("a", "old"), "/data/orbx/gtav/a.txt", false) }));
        var r = Tx().Run(new("m", new[] { new InstallStep(Src("b", "new"), "/data/orbx/gtav/a.txt", true) }));
        Assert.False(r.Success); Assert.Equal("old", File.ReadAllText(A));
    }
    [Fact] public void RollsBackOnFailure()
    {
        Tx().Run(new("m", new[] { new InstallStep(Src("a", "old"), "/data/orbx/gtav/a.txt", false) }));
        var plan = new InstallPlan("m", new[] { new InstallStep(Src("b", "new"), "/data/orbx/gtav/a.txt", true), new InstallStep(Src("c", "x"), "/data/orbx/gtav/c.txt", false) });
        var r = Tx().Run(plan, _ => true, s => { if (s.TargetPath.EndsWith("c.txt")) throw new IOException("disk full"); });
        Assert.False(r.Success);
        Assert.Equal("old", File.ReadAllText(A));
        Assert.False(File.Exists(Path.Combine(d, "root", "data", "orbx", "gtav", "c.txt")));
    }
    [Fact] public void EditsDlcListKeepingExisting()
    {
        var list = Path.Combine(d, "root", "data", "orbx", "gtav", "dlclist.xml"); Directory.CreateDirectory(Path.GetDirectoryName(list)!);
        File.WriteAllText(list, "<R><Paths><Item>dlcpacks:/a/</Item></Paths></R>");
        var r = Tx().Run(new("m", new[] { new InstallStep(Src("a", "1"), "/data/orbx/gtav/a.txt", false) }, "mycar", "/data/orbx/gtav/dlclist.xml"));
        Assert.True(r.Success); var t = File.ReadAllText(list); Assert.Contains("dlcpacks:/mycar/", t); Assert.Contains("dlcpacks:/a/", t);
    }
    [Fact] public void Sha256Works() { var f = Src("h", "abc"); Assert.True(Hashing.Verify(f, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")); }
}

