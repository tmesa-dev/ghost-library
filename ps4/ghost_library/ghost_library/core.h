// Ghost Library (PS4) - portable core. No console APIs in here, so it is unit-tested natively on Linux.
// Semantics mirror Ghost.Core (C#): path policy, dlclist insert-only editing, transactional install with rollback.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace gl {

// ---------- SHA-256 ----------
std::string sha256_hex(const void *data, size_t len);
bool sha256_file(const std::string &path, std::string &hexOut, const std::function<void(uint64_t, uint64_t)> &progress = nullptr);

// ---------- minimal JSON ----------
struct J {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;

    const J &operator[](const char *key) const;  // Null object when missing
    const J &at(size_t i) const;
    size_t size() const { return t == Arr ? a.size() : t == Obj ? o.size() : 0; }
    bool isNull() const { return t == Null; }
    std::string str(const std::string &def = "") const { return t == Str ? s : def; }
    double num(double def = 0) const { return t == Num ? n : def; }
};
bool json_parse(const std::string &text, J &out);
std::string json_escape(const std::string &s);

// ---------- filesystem helpers ----------
bool file_exists(const std::string &p);
bool read_file(const std::string &p, std::string &out);
bool write_file(const std::string &p, const std::string &data);
bool mkdir_p(const std::string &p);

// ---------- path policy ----------
struct PathPolicy {
    std::vector<std::string> roots;  // e.g. "/data/orbx/gta"
    bool resolve(const std::string &in, std::string &normalized, std::string &err) const;
};
bool is_blocked_extension(const std::string &name);

// ---------- dlclist.xml ----------
bool dlc_valid_name(const std::string &n);
bool xml_wellformed(const std::string &xml);
enum DlcResult { DlcAdded, DlcAlready, DlcBadXml, DlcNoPaths, DlcBadName };
// Inserts exactly one <Item>dlcpacks:/name/</Item> before </Paths>. Everything else is kept byte-for-byte.
DlcResult dlc_add(const std::string &xml, const std::string &name, std::string &out);

// ---------- install ----------
struct Step { std::string source, target; };
struct Plan {
    std::string modId, version;
    std::vector<Step> steps;
    std::string dlcName, dlcListPath;
};
struct InstallResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> log;
};
// root: "/" on console (target paths are real paths); a temp dir in tests.
// Validates everything first, backs up, writes via temp+rename, edits dlclist, and fully rolls back on any failure.
InstallResult install_zip(const std::string &zipPath, const Plan &plan, const PathPolicy &policy, const std::string &root,
                          const std::string &backupDir, bool allowOverwrite,
                          const std::function<void(const Step &)> &beforeWrite = nullptr,
                          const std::function<void(int, int)> &progress = nullptr);

bool plan_from_manifest(const J &detail, const std::string &modId, Plan &plan, std::string &err);

// record installed files so conflicts/uninstall are exact (same file format as Ghost.Core InstallRegistry)
bool registry_record(const std::string &path, const std::string &modId, const std::string &version, const std::vector<std::string> &files,
                     const std::string &dlcName);
std::vector<std::string> registry_ids(const std::string &path);

// ---------- game setup + compatibility ----------
struct GameSetup {
    bool done = false;
    std::string region = "US";    // US | EU
    std::string cusa = "CUSA00419";
    std::string gameVersion = "1.50";
    std::string folder = "/data/orbx/gta";
};
enum CompatLevel { CompatOk, CompatWarn, CompatBlock };
struct Compat { CompatLevel level; std::string message; };
Compat check_compat(const GameSetup &g, const std::string &modRegion, const std::string &modGameVersion, const std::vector<std::string> &modCusa);

struct Settings {
    GameSetup game;
    std::string server;
    std::string source = "github";         // where mods come from: "github" (catalog.json in a release) | "server" (the Ghost server)
    std::string repo;                      // "owner/name" of the GitHub catalog; empty = the repo baked into the build
    std::vector<long> favorites;
    std::string lang = "ar";               // "en" | "ar"
    std::string updateSource = "github";   // "server" | "github" | "custom"
    std::string updateUrl;                 // base URL for "custom" (edit settings.cfg: update_url=...)
};
bool settings_load(const std::string &path, Settings &s);
bool settings_save(const std::string &path, const Settings &s);

// ---- app updates ----
// update.json comes from the chosen source. NOTE: unlike the Windows apps, the PS4 build cannot verify the owner's ECDSA signature
// (no crypto library is linked); it relies on HTTPS + the SHA-256 listed in update.json.
struct UpdateInfo { std::string version, notes, file, sha256; uint64_t size = 0; };
bool version_newer(const std::string &candidate, const std::string &current);   // dotted numeric compare: 1.10 > 1.2
bool update_parse(const std::string &json, const std::string &component, UpdateInfo &out);   // false when absent/malformed/unsafe
std::string update_base_url(const Settings &s, const std::string &repo);          // always ends with '/'

// ---- text: UTF-8, Arabic shaping and bidi (so Arabic shows connected and right-to-left with a plain glyph renderer) ----
std::u32string utf8_decode(const std::string &s);                // invalid bytes become U+FFFD; never reads past the end
std::string utf8_encode(const std::u32string &s);
bool has_arabic(const std::u32string &s);
// Takes logical-order text, joins Arabic letters into presentation forms (U+FE70..FEFF, U+FB50..), drops tashkeel marks,
// and returns the codepoints in LEFT-TO-RIGHT DRAW ORDER. rtlParagraph: base direction (true for the Arabic UI).
std::u32string bidi_visual(const std::u32string &logical, bool rtlParagraph);

}  // namespace gl
