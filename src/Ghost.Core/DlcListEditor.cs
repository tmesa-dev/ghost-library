using System.Xml.Linq;
namespace Ghost.Core;

/// <summary>Safely adds a single DLC entry to dlclist.xml without replacing the user's file.</summary>
public static class DlcListEditor
{
    public sealed record Result(string Xml, bool Changed, string Message);

    // GTA V format: <SMandatoryPacksData><Paths><Item>dlcpacks:/name/</Item></Paths></SMandatoryPacksData>
    public static string EntryFor(string dlcName)
    {
        if (!IsValidDlcName(dlcName)) throw new ArgumentException("Invalid DLC folder name.", nameof(dlcName));
        return $"dlcpacks:/{dlcName}/";
    }

    public static bool IsValidDlcName(string? n) =>
        !string.IsNullOrWhiteSpace(n) && n.Length <= 64 &&
        n.All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '-');

    public static Result AddEntry(string existingXml, string dlcName)
    {
        var entry = EntryFor(dlcName);
        XDocument doc;
        try { doc = XDocument.Parse(existingXml, LoadOptions.PreserveWhitespace); }
        catch (System.Xml.XmlException ex) { throw new InvalidDataException("dlclist.xml is not valid XML: " + ex.Message, ex); }

        var paths = doc.Descendants("Paths").FirstOrDefault()
            ?? throw new InvalidDataException("dlclist.xml has no <Paths> element.");

        bool exists = paths.Elements("Item").Any(i => string.Equals(i.Value.Trim(), entry, StringComparison.OrdinalIgnoreCase));
        if (exists) return new Result(existingXml, false, "Entry already present.");

        paths.Add(new XElement("Item", entry));
        var xml = doc.Declaration is null ? doc.ToString() : doc.Declaration + Environment.NewLine + doc;
        Validate(xml);
        return new Result(xml, true, "Entry added.");
    }

    public static Result RemoveEntry(string existingXml, string dlcName)
    {
        var entry = EntryFor(dlcName);
        var doc = XDocument.Parse(existingXml);
        var items = doc.Descendants("Item").Where(i => string.Equals(i.Value.Trim(), entry, StringComparison.OrdinalIgnoreCase)).ToList();
        if (items.Count == 0) return new Result(existingXml, false, "Entry not found.");
        foreach (var i in items) i.Remove();
        return new Result(doc.ToString(), true, "Entry removed.");
    }

    public static IReadOnlyList<string> FindDuplicates(string xml) =>
        XDocument.Parse(xml).Descendants("Paths").Elements("Item").Select(i => i.Value.Trim().ToLowerInvariant())
            .GroupBy(x => x).Where(g => g.Count() > 1).Select(g => g.Key).ToList();


    /// <summary>Removes repeated entries (case-insensitive), keeping the first occurrence.</summary>
    public static Result RemoveDuplicates(string xml)
    {
        var doc = XDocument.Parse(xml); var seen = new HashSet<string>(); int removed = 0;
        foreach (var item in doc.Descendants("Paths").Elements("Item").ToList())
            if (!seen.Add(item.Value.Trim().ToLowerInvariant())) { item.Remove(); removed++; }
        return removed == 0 ? new Result(xml, false, "No duplicates.") : new Result(doc.ToString(), true, $"Removed {removed} duplicate(s).");
    }
    public static void Validate(string xml) { try { XDocument.Parse(xml); } catch (System.Xml.XmlException ex) { throw new InvalidDataException(ex.Message, ex); } }
}

