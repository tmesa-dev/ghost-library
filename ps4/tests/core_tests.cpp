// Native (Linux) tests for the PS4 app's portable core:  see ps4/run-tests.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdexcept>

#include "../ghost_library/ghost_library/core.h"
#include "../ghost_library/ghost_library/miniz.h"

using namespace gl;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string tmpdir() { char t[] = "/tmp/ghostXXXXXX"; return mkdtemp(t); }
static std::string slurp(const std::string &p) { std::string s; read_file(p, s); return s; }

static std::string make_zip(const std::string &path, const std::vector<std::pair<std::string, std::string>> &files) {
    mz_zip_archive z; memset(&z, 0, sizeof z); mz_zip_writer_init_heap(&z, 0, 0);
    for (auto &f : files) mz_zip_writer_add_mem(&z, f.first.c_str(), f.second.data(), f.second.size(), MZ_BEST_SPEED);
    void *buf; size_t n; mz_zip_writer_finalize_heap_archive(&z, &buf, &n);
    write_file(path, std::string((char *)buf, n)); mz_zip_writer_end(&z); free(buf); return path;
}

static void test_sha() {
    CHECK(sha256_hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256_hex(m.data(), m.size()) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string big(1000000, 'a');
    CHECK(sha256_hex(big.data(), big.size()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    std::string d = tmpdir(), f = d + "/x"; write_file(f, "abc"); std::string h; CHECK(sha256_file(f, h) && h == sha256_hex("abc", 3));
    CHECK(!sha256_file(d + "/missing", h));
}

static void test_json() {
    J j; CHECK(json_parse("{\"a\":[1,2.5,{\"b\":null}],\"s\":\"x\\ny\\u00e9\\ud83d\\ude00\",\"t\":true}", j));
    CHECK(j["a"].size() == 3 && j["a"].at(1).num() == 2.5 && j["a"].at(2)["b"].isNull());
    CHECK(j["s"].str() == "x\ny\xC3\xA9\xF0\x9F\x98\x80"); CHECK(j["t"].b && j["missing"].isNull() && j["a"].at(9).isNull());
    CHECK(json_parse("[]", j) && json_parse("  {}  ", j) && json_parse("-3e2", j) && j.num() == -300);
    CHECK(!json_parse("{", j) && !json_parse("{\"a\":}", j) && !json_parse("[1,]", j) && !json_parse("{\"a\":1} x", j) && !json_parse("\"abc", j) && !json_parse("", j) && !json_parse("nul", j));
    std::string deep(200, '['); CHECK(!json_parse(deep, j));  // depth limit, no stack overflow
    CHECK(json_escape("a\"b\\c\n\x01") == "a\\\"b\\\\c\\n\\u0001");
}

static void test_policy() {
    PathPolicy p{{"/data/orbx/gta"}}; std::string n, e;
    CHECK(p.resolve("/data/orbx/gta/mods/a.rpf", n, e) && n == "/data/orbx/gta/mods/a.rpf");
    CHECK(p.resolve("\\data\\orbx\\gta\\x", n, e) && n == "/data/orbx/gta/x");
    CHECK(p.resolve("/data/orbx/gta/./a//b", n, e) && n == "/data/orbx/gta/a/b");
    CHECK(!p.resolve("/system/x", n, e)); CHECK(!p.resolve("/data/orbx/gta/../../etc/passwd", n, e)); CHECK(!p.resolve("rel/x", n, e));
    CHECK(!p.resolve("/data/orbx/gtaX/a", n, e)); CHECK(!p.resolve("", n, e)); CHECK(!p.resolve("/data/orbx", n, e));
    CHECK(is_blocked_extension("a.EXE") && is_blocked_extension("x.sprx") && !is_blocked_extension("car.rpf") && !is_blocked_extension("noext"));
}

static void test_dlc() {
    const char *pretty = "<?xml version=\"1.0\"?>\n<SMandatoryPacksData>\n  <Paths>\n    <Item>dlcpacks:/mpbeach/</Item>\n  </Paths>\n</SMandatoryPacksData>\n";
    std::string out;
    CHECK(dlc_add(pretty, "mycar", out) == DlcAdded);
    CHECK(out.find("<Item>dlcpacks:/mpbeach/</Item>") != std::string::npos && out.find("<Item>dlcpacks:/mycar/</Item>") != std::string::npos);
    CHECK(out.find("</Paths>") > out.find("mycar") && xml_wellformed(out));
    CHECK(out.substr(0, 30) == std::string(pretty).substr(0, 30));                       // untouched prefix
    std::string again; CHECK(dlc_add(out, "MyCar", again) == DlcAlready);                 // case-insensitive duplicate
    std::string inl; CHECK(dlc_add("<R><Paths><Item>dlcpacks:/a/</Item></Paths></R>", "b", inl) == DlcAdded && inl == "<R><Paths><Item>dlcpacks:/a/</Item><Item>dlcpacks:/b/</Item></Paths></R>");
    CHECK(dlc_add("<R><Paths>", "b", out) == DlcBadXml); CHECK(dlc_add("<R></R>", "b", out) == DlcNoPaths);
    CHECK(dlc_add(pretty, "a/b", out) == DlcBadName); CHECK(dlc_add(pretty, "", out) == DlcBadName); CHECK(dlc_add(pretty, "x y", out) == DlcBadName);
    CHECK(xml_wellformed("<a x=\"1>2\"><b/><!-- <c> --></a>")); CHECK(!xml_wellformed("<a><b></a></b>")); CHECK(!xml_wellformed("<a/><b/>")); CHECK(!xml_wellformed("text"));
}

static const char *kDlcList = "<R>\n <Paths>\n  <Item>dlcpacks:/a/</Item>\n </Paths>\n</R>\n";

static void test_install() {
    PathPolicy pol{{"/data/orbx/gta"}};
    std::string d = tmpdir(), root = d + "/root", bak = d + "/bak";
    std::string zip = make_zip(d + "/m.zip", {{"car/car.rpf", "CARDATA"}, {"car/meta.xml", "<a/>"}, {"run.exe", "MZ"}});
    Plan plan; plan.modId = "m1"; plan.steps = {{"car/car.rpf", "/data/orbx/gta/mods/car.rpf"}, {"car/meta.xml", "/data/orbx/gta/mods/meta.xml"}};

    auto r = install_zip(zip, plan, pol, root, bak, false);
    CHECK(r.ok); CHECK(slurp(root + "/data/orbx/gta/mods/car.rpf") == "CARDATA");
    CHECK(!file_exists(root + "/data/orbx/gta/mods/car.rpf.ghosttmp"));

    // refuses to overwrite without approval and leaves the file alone
    write_file(root + "/data/orbx/gta/mods/car.rpf", "USERS-OWN");
    r = install_zip(zip, plan, pol, root, bak, false);
    CHECK(!r.ok && slurp(root + "/data/orbx/gta/mods/car.rpf") == "USERS-OWN");
    // with approval: overwrites and keeps a backup
    r = install_zip(zip, plan, pol, root, bak, true); CHECK(r.ok && slurp(root + "/data/orbx/gta/mods/car.rpf") == "CARDATA");

    // outside path / traversal / blocked type / missing source: nothing is written
    std::string d2 = tmpdir(); std::string root2 = d2 + "/root";
    Plan bad = plan; bad.steps = {{"car/car.rpf", "/system/priv/car.rpf"}}; CHECK(!install_zip(zip, bad, pol, root2, d2 + "/bak", false).ok);
    bad.steps = {{"car/car.rpf", "/data/orbx/gta/../../x"}}; CHECK(!install_zip(zip, bad, pol, root2, d2 + "/bak", false).ok);
    bad.steps = {{"run.exe", "/data/orbx/gta/run.exe"}}; CHECK(!install_zip(zip, bad, pol, root2, d2 + "/bak", false).ok);
    bad.steps = {{"nope.rpf", "/data/orbx/gta/n.rpf"}}; CHECK(!install_zip(zip, bad, pol, root2, d2 + "/bak", false).ok);
    bad.steps = {{"car/car.rpf", "/data/orbx/gta/ok.rpf"}, {"run.exe", "/data/orbx/gta/run.exe"}};
    CHECK(!install_zip(zip, bad, pol, root2, d2 + "/bak", false).ok && !file_exists(root2 + "/data/orbx/gta/ok.rpf"));  // validate-all-first
    CHECK(!install_zip(d2 + "/missing.zip", plan, pol, root2, d2 + "/bak", false).ok);
    write_file(d2 + "/garbage.zip", "this is not a zip"); CHECK(!install_zip(d2 + "/garbage.zip", plan, pol, root2, d2 + "/bak", false).ok);

    // failure half-way: everything restored (overwritten file back, new file removed)
    std::string d3 = tmpdir(), root3 = d3 + "/root";
    write_file(root3 + "/data/orbx/gta/mods/car.rpf", "ORIGINAL"); // mkdir below makes dirs, create parent first
    mkdir_p(root3 + "/data/orbx/gta/mods"); write_file(root3 + "/data/orbx/gta/mods/car.rpf", "ORIGINAL");
    r = install_zip(zip, plan, pol, root3, d3 + "/bak", true, [](const Step &s) { if (s.source == "car/meta.xml") throw std::runtime_error("disk full"); });
    CHECK(!r.ok && slurp(root3 + "/data/orbx/gta/mods/car.rpf") == "ORIGINAL" && !file_exists(root3 + "/data/orbx/gta/mods/meta.xml"));
    CHECK(r.log.back().find("ROLLED BACK") == 0);

    // dlclist add keeps user's entries; invalid xml aborts before any file is written
    std::string d4 = tmpdir(), root4 = d4 + "/root"; mkdir_p(root4 + "/data/orbx/gta"); write_file(root4 + "/data/orbx/gta/dlclist.xml", kDlcList);
    Plan dp = plan; dp.dlcName = "mycar"; dp.dlcListPath = "/data/orbx/gta/dlclist.xml";
    r = install_zip(zip, dp, pol, root4, d4 + "/bak", false); CHECK(r.ok);
    std::string xml = slurp(root4 + "/data/orbx/gta/dlclist.xml"); CHECK(xml.find("dlcpacks:/a/") != std::string::npos && xml.find("dlcpacks:/mycar/") != std::string::npos);
    std::string d5 = tmpdir(), root5 = d5 + "/root"; mkdir_p(root5 + "/data/orbx/gta"); write_file(root5 + "/data/orbx/gta/dlclist.xml", "<R><Paths>");
    r = install_zip(zip, dp, pol, root5, d5 + "/bak", false); CHECK(!r.ok && !file_exists(root5 + "/data/orbx/gta/mods/car.rpf") && slurp(root5 + "/data/orbx/gta/dlclist.xml") == "<R><Paths>");
    // a failure AFTER the dlclist edit is impossible by design (it is last); failure before it restores the user's dlclist untouched:
    std::string d6 = tmpdir(), root6 = d6 + "/root"; mkdir_p(root6 + "/data/orbx/gta"); write_file(root6 + "/data/orbx/gta/dlclist.xml", kDlcList);
    r = install_zip(zip, dp, pol, root6, d6 + "/bak", false, [](const Step &s) { if (s.source == "car/meta.xml") throw std::runtime_error("x"); });
    CHECK(!r.ok && slurp(root6 + "/data/orbx/gta/dlclist.xml") == kDlcList);

    // truncated archive (corrupt data) is detected, nothing left behind
    std::string z = slurp(zip); write_file(d2 + "/trunc.zip", z.substr(0, z.size() / 2)); CHECK(!install_zip(d2 + "/trunc.zip", plan, pol, root2, d2 + "/bak", false).ok);
}

static void test_misc() {
    std::string d = tmpdir(), reg = d + "/sub/ghost-installed.json";
    CHECK(registry_record(reg, "1", "1.0", {"/a", "/b"}, "") && registry_record(reg, "2", "2.0", {"/c"}, "dlc2") && registry_record(reg, "1", "1.1", {"/a"}, ""));
    auto ids = registry_ids(reg); CHECK(ids.size() == 2 && ids[0] == "2" && ids[1] == "1");
    J j; CHECK(json_parse(slurp(reg), j) && j.size() == 2 && j.at(1)["Version"].str() == "1.1" && j.at(0)["DlcName"].str() == "dlc2" && j.at(1)["DlcName"].isNull());

    GameSetup g; g.done = true; g.region = "US"; g.cusa = "CUSA00419"; g.gameVersion = "1.50";
    CHECK(check_compat(g, "US", "1.50", {"CUSA00419"}).level == CompatOk);
    CHECK(check_compat(g, "EU", "1.50", {"CUSA00419"}).level == CompatBlock);
    CHECK(check_compat(g, "US", "1.50", {"CUSA00411"}).level == CompatBlock);
    CHECK(check_compat(g, "US", "1.46", {"CUSA00419"}).level == CompatWarn);
    g.done = false; CHECK(check_compat(g, "US", "1.50", {"CUSA00419"}).level == CompatWarn);

    Settings s; s.game.done = true; s.game.region = "EU"; s.game.cusa = "CUSA00411"; s.game.gameVersion = "1.46"; s.game.folder = "/data/x"; s.server = "http://h:5080"; s.favorites = {3, 9, 12};
    CHECK(settings_save(d + "/cfg/settings.cfg", s)); Settings t; CHECK(settings_load(d + "/cfg/settings.cfg", t));
    CHECK(t.game.done && t.game.region == "EU" && t.game.cusa == "CUSA00411" && t.game.gameVersion == "1.46" && t.game.folder == "/data/x" && t.server == "http://h:5080" && t.favorites.size() == 3 && t.favorites[2] == 12);
    write_file(d + "/bad.cfg", "region=XX\nfavorites=abc,,-4,7\n\x01garbage"); Settings u; CHECK(settings_load(d + "/bad.cfg", u) && u.game.region == "US" && u.favorites.size() == 1 && u.favorites[0] == 7);

    J detail; json_parse("{\"mod\":{\"version\":\"1.0\"},\"manifest\":{\"Files\":[{\"Source\":\"a\",\"Target\":\"/data/orbx/gta/a\"}],\"DlcName\":\"x\",\"DlcListPath\":\"/data/orbx/gta/dlclist.xml\"}}", detail);
    Plan p; std::string err; CHECK(plan_from_manifest(detail, "7", p, err) && p.steps.size() == 1 && p.dlcName == "x" && p.version == "1.0");
    J empty; json_parse("{\"manifest\":{\"Files\":[]}}", empty); CHECK(!plan_from_manifest(empty, "7", p, err));
}

static void test_update() {
    CHECK(version_newer("1.10", "1.2") && version_newer("v2.0.0", "1.9.9") && version_newer("1.2.1", "1.2") && !version_newer("1.2", "1.2.0") && !version_newer("1.1", "1.2"));
    CHECK(!version_newer("", "1.0") && !version_newer("x", "1.0") && !version_newer("1..2", "1.0") && !version_newer("1.0", "1.0.") && !version_newer("1.0-beta", "0.1"));
    std::string sha(64, 'A'); UpdateInfo u;
    std::string ok = "{\"version\":\"1.3.0\",\"notes\":\"n\",\"components\":{\"pkg\":{\"file\":\"Ghost-Library.pkg\",\"sha256\":\"" + sha + "\",\"size\":123}}}";
    CHECK(update_parse(ok, "pkg", u) && u.version == "1.3.0" && u.file == "Ghost-Library.pkg" && u.size == 123 && u.sha256 == std::string(64, 'a'));
    CHECK(!update_parse(ok, "manager", u));
    std::string evil = ok; evil.replace(evil.find("Ghost-Library.pkg"), 17, "../x.pkg"); CHECK(!update_parse(evil, "pkg", u));
    std::string evil2 = ok; evil2.replace(evil2.find("Ghost-Library.pkg"), 17, "a/b.pkg"); CHECK(!update_parse(evil2, "pkg", u));
    std::string shortHash = ok; shortHash.replace(shortHash.find(sha), 64, "abc"); CHECK(!update_parse(shortHash, "pkg", u));
    std::string nonHex = ok; nonHex.replace(nonHex.find(sha), 1, "Z"); CHECK(!update_parse(nonHex, "pkg", u));
    CHECK(!update_parse("[]", "pkg", u) && !update_parse("{", "pkg", u));
    Settings s; s.server = "http://h:5080"; s.updateSource = "server"; CHECK(update_base_url(s, "o/r") == "http://h:5080/updates/");
    s.updateSource = "github"; CHECK(update_base_url(s, "o/r") == "https://github.com/o/r/releases/latest/download/");
    s.updateSource = "custom"; s.updateUrl = "https://cdn.x/g/update.json"; CHECK(update_base_url(s, "o/r") == "https://cdn.x/g/");
    s.updateUrl = "https://cdn.x/g"; CHECK(update_base_url(s, "o/r") == "https://cdn.x/g/"); s.updateUrl = ""; CHECK(update_base_url(s, "o/r") == "http://h:5080/updates/");
    std::string d = tmpdir(); s.updateSource = "github"; s.updateUrl = "https://c/"; CHECK(settings_save(d + "/s.cfg", s)); Settings t; CHECK(settings_load(d + "/s.cfg", t) && t.updateSource == "github" && t.updateUrl == "https://c/");
    write_file(d + "/b.cfg", "update_source=ftp\n"); Settings u2; CHECK(settings_load(d + "/b.cfg", u2) && u2.updateSource == "github");
}

static void test_text() {
    auto U = [](const char *s) { return utf8_decode(s); };
    CHECK(utf8_encode(U("a\xC3\xA9\xD8\xB3\xF0\x9F\x98\x80")) == "a\xC3\xA9\xD8\xB3\xF0\x9F\x98\x80");
    CHECK(utf8_decode("\xC3").size() == 1 && utf8_decode("\xC3")[0] == 0xFFFD && utf8_decode("\xC0\x80")[0] == 0xFFFD && utf8_decode("\xED\xA0\x80")[0] == 0xFFFD && utf8_decode("\xFF").size() == 1);
    // "salam": seen+lam+alef+meem  -> initial seen, lam-alef(final, joined to seen), isolated meem ; drawn right-to-left
    std::u32string sal = U("\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85");
    std::u32string v = bidi_visual(sal, true);
    CHECK(v.size() == 3 && v[0] == 0xFEE1 && v[1] == 0xFEFC && v[2] == 0xFEB3);
    // "marhaba" mim ra ha ba alef: mim-initial, ra-final, ha-initial, ba-medial?? -> mim ini, ra fin, ha ini, ba med... check ends: alef final
    std::u32string mrhb = U("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7");
    v = bidi_visual(mrhb, true);
    CHECK(v.size() == 5 && v[4] == 0xFEE3 && v[3] == 0xFEAE && v[2] == 0xFEA3 && v[1] == 0xFE92 && v[0] == 0xFE8E);
    // isolated letters / hamza / tashkeel dropped
    CHECK(bidi_visual(U("\xD8\xA7"), true) == std::u32string(1, (char32_t)0xFE8D));
    CHECK(bidi_visual(U("\xD8\xA8\xD9\x8E"), true).size() == 1);                  // ba + fatha -> fatha dropped
    CHECK(bidi_visual(U("\xD8\xA1\xD8\xA8"), true) == (std::u32string(1, (char32_t)0xFE8F) + std::u32string(1, (char32_t)0xFE80)));   // hamza never joins
    // Latin and digits keep their own order inside an Arabic paragraph; whole line is mirrored
    std::u32string mixed = U("\xD8\xB3 AB 12");
    v = bidi_visual(mixed, true);   // logical: seen, ' ', A, B, ' ', 1, 2   -> visual: 12 AB ' ' ... seen
    CHECK(utf8_encode(v) == "AB 12 \xEF\xBA\xB1");
    // Latin paragraph containing Arabic: Arabic run reversed, rest untouched
    v = bidi_visual(U("go \xD8\xA8\xD8\xA7 now"), false);
    CHECK(v.size() == 9 && v[0] == 'g' && v[1] == 'o' && v[3] == 0xFE8E && v[4] == 0xFE91 && v[8] == 'w');
    // plain English is untouched in an English paragraph; in an Arabic paragraph a pure-Latin line keeps its word order
    CHECK(bidi_visual(U("Car Pack 2"), false) == U("Car Pack 2") && bidi_visual(U("Car Pack 2"), true) == U("Car Pack 2"));
    // number with separators stays together; brackets mirror in RTL runs
    CHECK(utf8_encode(bidi_visual(U("1,000"), true)) == "1,000");
    v = bidi_visual(U("(\xD8\xA7)"), true); CHECK(v.size() == 3 && v[0] == '(' && v[2] == ')');
    CHECK(bidi_visual(U(""), true).empty());
    CHECK(has_arabic(U("a\xD8\xB3")) && !has_arabic(U("abc")));
    { Settings q; CHECK(q.source == "github"); q.source = "server"; q.repo = "o/r"; std::string dd = tmpdir(); CHECK(settings_save(dd + "/q.cfg", q)); Settings w; CHECK(settings_load(dd + "/q.cfg", w) && w.source == "server" && w.repo == "o/r"); write_file(dd + "/r.cfg", "source=ftp\nrepo=../x\n"); Settings z; CHECK(settings_load(dd + "/r.cfg", z) && z.source == "github" && z.repo.empty()); }
    Settings s; s.lang = "ar"; std::string d = tmpdir(); CHECK(settings_save(d + "/l.cfg", s)); Settings t; CHECK(settings_load(d + "/l.cfg", t) && t.lang == "ar");
    write_file(d + "/m.cfg", "lang=fr\n"); Settings u; CHECK(settings_load(d + "/m.cfg", u) && u.lang == "ar");
}

int main() {
    test_sha(); test_json(); test_policy(); test_dlc(); test_install(); test_misc(); test_update(); test_text();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
