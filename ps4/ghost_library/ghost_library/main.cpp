// Ghost Library for PS4 - 1080p framebuffer UI, DualShock 4 control.
// UI + console glue only; all install/security logic lives in core.cpp (tested natively).
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include "core.h"
#include "graphics.h"
#include "log.h"
#include "net.h"

#ifndef GHOST_APP_VERSION
#define GHOST_APP_VERSION "1.2.0"
#endif
#ifndef GHOST_UPDATE_REPO
#define GHOST_UPDATE_REPO "tmesa-dev/ghost-library"
#endif
#ifndef GHOST_DEFAULT_SERVER
#define GHOST_DEFAULT_SERVER "http://127.0.0.1:5080"
#endif

std::stringstream debugLogStream;  // required by the toolchain's common graphics code

#define W 1920
#define H 1080
static const char *DATA_DIR = "/data/ghost";
static const char *FONT = "/app0/assets/fonts/Gontserrat-Regular.ttf";

// ---------- theme ----------
static const Color BG = {13, 13, 19}, CARD = {23, 23, 34}, FIELD = {31, 31, 46}, LINE = {43, 43, 63}, TXT = {236, 236, 246}, MUTED = {142, 142, 168},
                   ACCENT = {124, 92, 255}, DANGER = {229, 72, 77}, OK = {72, 199, 142}, WARN = {232, 184, 79};

// ---------- globals ----------
static Scene2D *scene;
static FT_Face fS, fM, fL;
static int frameID = 0;
static gl::Settings g_set;
static gl::PathPolicy g_serverPolicy;           // allowed roots announced by the server
static std::vector<std::string> g_cats = {"all", "favorites", "installed"};
static std::vector<std::string> g_installed;

static std::string settingsPath() { return std::string(DATA_DIR) + "/settings.cfg"; }
static std::string registryPath() { return std::string(DATA_DIR) + "/ghost-installed.json"; }
static void logLine(const std::string &s) {
    std::string old; gl::read_file(std::string(DATA_DIR) + "/ghost.log", old);
    if (old.size() > 64 * 1024) old.erase(0, old.size() - 32 * 1024);
    gl::write_file(std::string(DATA_DIR) + "/ghost.log", old + s + "\n");
}

// ---------- drawing helpers ----------
static std::string ascii(const std::string &s) { std::string o = s; for (char &c : o) { if ((unsigned char)c >= 0x80) c = '?'; else if ((unsigned char)c < 0x20) c = ' '; } return o; }
static void rect(int x, int y, int w, int h, Color c) {
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    if (w > 0 && h > 0) scene->DrawRectangle(x, y, w, h, c);
}
static void frame(int x, int y, int w, int h, int t, Color c) { rect(x, y, w, t, c); rect(x, y + h - t, w, t, c); rect(x, y, t, h, c); rect(x + w - t, y, t, h, c); }
static int tw(FT_Face f, const std::string &s) {
    int w = 0;
    for (unsigned char ch : ascii(s)) { if (FT_Load_Char(f, ch, FT_LOAD_DEFAULT) == 0) w += f->glyph->advance.x >> 6; }
    return w;
}
static void text(FT_Face f, int x, int base, const std::string &s, Color c) { std::string a = ascii(s); scene->DrawText((char *)a.c_str(), f, x, base, BG, c); }
static std::string fit(FT_Face f, std::string s, int maxW) {
    if (tw(f, s) <= maxW) return s;
    while (!s.empty() && tw(f, s + "...") > maxW) s.pop_back();
    return s + "...";
}
static std::vector<std::string> wrap(FT_Face f, const std::string &s, int maxW) {
    std::vector<std::string> lines; std::string cur, word; std::string in = ascii(s) + " ";
    for (char c : in) {
        if (c != ' ') { word += c; continue; }
        if (word.empty()) continue;
        std::string trial = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && tw(f, trial) > maxW) { lines.push_back(cur); cur = word; } else cur = trial;
        word.clear();
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}static std::string sizeStr(long long b) { char t[32]; if (b >= (1LL << 30)) snprintf(t, sizeof t, "%.2f GB", b / 1073741824.0); else snprintf(t, sizeof t, "%.1f MB", b / 1048576.0); return t; }
static std::string pretty(std::string s) { for (char &c : s) if (c == '_') c = ' '; if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]); return s; }

// ---------- model ----------
struct Mod {
    long id = 0, versionId = 0, downloads = 0; int ratingCount = 0; double rating = 0; long long size = 0;
    std::string name, desc, category, type, publisher, version, region, gameVersion, sha;
    std::vector<std::string> cusa;
};
static std::vector<Mod> g_mods;
static int g_sel = 0, g_top = 0, g_catIdx = 0, g_typeIdx = 0, g_sortIdx = 0;
static const char *kTypes[] = {"all", "addon", "replace", "normal", "menu"};
static const char *kSorts[] = {"newest", "downloads", "rating", "name", "updated"};
static const char *kSortLabel[] = {"Newest", "Most downloaded", "Top rated", "Name", "Recently updated"};
static std::string g_status;  // one-line status in the header

enum Screen { S_LIST, S_DETAIL, S_SETUP, S_BUSY, S_DIALOG, S_UPDATE };
static Screen g_screen = S_LIST, g_prevScreen = S_LIST;
static bool g_dirty = true;

// detail screen state
static gl::J g_detail; static Mod g_cur;
// busy
static std::string g_busyTitle, g_busyStage; static uint64_t g_busyDone = 0, g_busyTotal = 0;
// dialog
static std::string g_dlgTitle; static std::vector<std::string> g_dlgLines; static Color g_dlgColor = TXT; static bool g_dlgConfirm = false;
// setup
static int g_setupRow = 0, g_cusaPos = 0, g_folderIdx = 0;
// forced update
static gl::UpdateInfo g_upd; static std::string g_updMsg; static bool g_updFailedStatus = false;

static bool isFav(long id) { return std::find(g_set.favorites.begin(), g_set.favorites.end(), id) != g_set.favorites.end(); }
static bool isInstalled(long id) { return std::find(g_installed.begin(), g_installed.end(), std::to_string(id)) != g_installed.end(); }
static void toggleFav(long id) {
    auto it = std::find(g_set.favorites.begin(), g_set.favorites.end(), id);
    if (it == g_set.favorites.end()) g_set.favorites.push_back(id); else g_set.favorites.erase(it);
    gl::settings_save(settingsPath(), g_set);
}

// ---------- screens: drawing ----------
static void header(const std::string &right) {
    rect(0, 0, W, 96, CARD); rect(0, 95, W, 1, LINE);
    rect(60, 28, 40, 40, ACCENT); rect(70, 38, 6, 12, BG); rect(84, 38, 6, 12, BG);
    text(fL, 120, 68, "GHOST LIBRARY", TXT);
    int rw = tw(fS, right); text(fS, W - 60 - rw, 62, right, MUTED);
}
static void footer(const std::string &hints) { rect(0, 1000, W, 80, CARD); rect(0, 1000, W, 1, LINE); text(fS, 60, 1050, hints, MUTED); }

static gl::Compat compatOf(const Mod &m) { return gl::check_compat(g_set.game, m.region, m.gameVersion, m.cusa); }
static Color compatColor(gl::CompatLevel l) { return l == gl::CompatOk ? OK : l == gl::CompatWarn ? WARN : DANGER; }

static void drawList() {
    header(g_status.empty() ? std::string("GTA V  |  ") + g_set.game.region + "  " + g_set.game.cusa + "  v" + g_set.game.gameVersion : g_status);
    std::string cat = g_cats[g_catIdx];
    text(fM, 60, 146, "< L1   " + pretty(cat) + "   R1 >", ACCENT);
    text(fS, 700, 144, std::string("Type: ") + pretty(kTypes[g_typeIdx]) + "     Sort: " + kSortLabel[g_sortIdx] + "     " + std::to_string(g_mods.size()) + " mods", MUTED);
    const int rowH = 88, rows = 9, x = 60, w = 1100, y0 = 176;
    if (g_mods.empty()) text(fM, x + 20, y0 + 60, "No mods here.", MUTED);
    for (int i = 0; i < rows && g_top + i < (int)g_mods.size(); i++) {
        const Mod &m = g_mods[g_top + i]; bool sel = g_top + i == g_sel; int y = y0 + i * rowH;
        rect(x, y, w, rowH - 8, sel ? FIELD : CARD); if (sel) { frame(x, y, w, rowH - 8, 3, ACCENT); }
        text(fM, x + 24, y + 38, fit(fM, m.name, 620), TXT);
        std::string tags = pretty(m.type) + "  |  " + m.publisher + "  |  v" + m.version + "  |  " + sizeStr(m.size);
        text(fS, x + 24, y + 68, fit(fS, tags, 700), MUTED);
        std::string right = std::to_string(m.downloads) + " dl   " + (m.ratingCount ? std::to_string((int)(m.rating * 10) / 10) + "." + std::to_string((int)(m.rating * 10) % 10) : std::string("-")) + " *";
        text(fS, x + w - 24 - tw(fS, right), y + 38, right, TXT);
        std::string flags; if (isInstalled(m.id)) flags += "INSTALLED  "; if (isFav(m.id)) flags += "FAV";
        text(fS, x + w - 24 - tw(fS, flags), y + 68, flags, OK);
    }
    // preview
    rect(1200, 176, 660, 792, CARD);
    if (!g_mods.empty()) {
        const Mod &m = g_mods[g_sel]; int y = 226;
        for (auto &l : wrap(fM, m.name, 600)) { text(fM, 1230, y, l, TXT); y += 44; }
        text(fS, 1230, y, "by " + m.publisher + "   v" + m.version, MUTED); y += 40;
        text(fS, 1230, y, "Game " + m.gameVersion + " / " + m.region, MUTED); y += 34;
        std::string cu; for (auto &c : m.cusa) cu += (cu.empty() ? "" : ", ") + c; text(fS, 1230, y, fit(fS, "CUSA " + cu, 600), MUTED); y += 46;
        gl::Compat c = compatOf(m);
        for (auto &l : wrap(fS, c.message, 600)) { text(fS, 1230, y, l, compatColor(c.level)); y += 32; }
        y += 14; int n = 0; for (auto &l : wrap(fS, m.desc, 600)) { if (n++ >= 9) break; text(fS, 1230, y, l, TXT); y += 32; }
    }
    footer("Up/Down: select    X: open    L1/R1: category    Square: type    Triangle: sort    L3: favorite    R2: refresh    OPTIONS: GTA V setup");
}

static void drawDetail() {
    const Mod &m = g_cur; header("Mod details");
    rect(60, 130, 1800, 840, CARD);
    int y = 190; for (auto &l : wrap(fL, m.name, 1700)) { text(fL, 100, y, l, TXT); y += 64; }
    text(fS, 100, y, "by " + m.publisher + "     " + pretty(m.type) + "     " + pretty(m.category) + "     version " + m.version, MUTED); y += 44;
    std::string cu; for (auto &c : m.cusa) cu += (cu.empty() ? "" : ", ") + c;
    text(fS, 100, y, "Game update " + m.gameVersion + " / " + m.region + "     CUSA " + cu, MUTED); y += 38;
    text(fS, 100, y, sizeStr(m.size) + "     " + std::to_string(m.downloads) + " downloads     rating " + (m.ratingCount ? std::to_string(m.rating).substr(0, 3) : std::string("-")) + " (" + std::to_string(m.ratingCount) + ")", MUTED); y += 54;
    gl::Compat c = compatOf(m);
    rect(100, y - 30, 1720, 44, FIELD); text(fS, 116, y, c.message, compatColor(c.level)); y += 56;
    if (isInstalled(m.id)) { text(fS, 100, y, "Installed on this console. Pressing X re-installs / updates it.", OK); y += 44; }
    text(fM, 100, y, "Description", ACCENT); y += 40; int n = 0;
    for (auto &l : wrap(fS, m.desc, 1700)) { if (n++ >= 5) break; text(fS, 100, y, l, TXT); y += 32; }
    y += 18; text(fM, 100, y, "How it installs", ACCENT); y += 40;
    for (auto &l : wrap(fS, g_detail["installNotes"].str("(no notes)"), 1700)) { if (y > 900) break; text(fS, 100, y, l, TXT); y += 32; }
    const gl::J &files = g_detail["manifest"]["Files"];
    for (size_t i = 0; i < files.size() && y < 930; i++) { text(fS, 100, y, "-> " + files.at(i)["Target"].str(), MUTED); y += 30; }
    if (!g_detail["manifest"]["DlcName"].isNull() && y < 960) text(fS, 100, y, "+ adds DLC entry '" + g_detail["manifest"]["DlcName"].str() + "' to dlclist.xml (nothing else is changed)", WARN);
    footer(c.level == gl::CompatBlock ? "Circle: back    Square: install anyway (not recommended)    L3: favorite" : "X: download and install    Circle: back    L3: favorite");
}

static void drawSetup() {
    header("First-time setup");
    rect(360, 160, 1200, 760, CARD);
    text(fL, 400, 240, "GTA V setup", TXT);
    text(fS, 400, 290, "Mods are checked against this. Incompatible mods are blocked with a warning.", MUTED);
    std::string folder = g_serverPolicy.roots.empty() ? g_set.game.folder : g_serverPolicy.roots[g_folderIdx % g_serverPolicy.roots.size()];
    const char *labels[] = {"Game version (region)", "CUSA number", "Game update", "Game folder", "App update source"};
    std::string srcName = g_set.updateSource == "github" ? "GitHub (global)" : g_set.updateSource == "custom" ? "Custom URL (" + g_set.updateUrl + ")" : "Ghost server";
    std::string vals[5] = {g_set.game.region == "US" ? "American (US)" : "European (EU)", g_set.game.cusa, g_set.game.gameVersion, folder, srcName};
    for (int i = 0; i < 5; i++) {
        int y = 330 + i * 92; bool sel = g_setupRow == i;
        rect(400, y, 1120, 80, sel ? FIELD : BG); if (sel) frame(400, y, 1120, 80, 3, ACCENT);
        text(fS, 424, y + 30, labels[i], MUTED);
        if (i == 1) { // digits with cursor
            int x = 424; for (int k = 0; k < 9; k++) { std::string ch(1, g_set.game.cusa[k]); Color col = (sel && k - 4 == g_cusaPos) ? ACCENT : TXT; text(fM, x, y + 66, ch, col); if (sel && k - 4 == g_cusaPos) rect(x, y + 71, 18, 3, ACCENT); x += 22; }
        } else text(fM, 424, y + 66, fit(fM, vals[i], 1060), TXT);
    }
    int y = 330 + 5 * 92; rect(400, y, 1120, 64, g_setupRow == 5 ? ACCENT : FIELD); text(fM, 424, y + 43, "Save", TXT);
    footer("Up/Down: field    Left/Right: change    X: next CUSA digit / save    L1/R1: major version    Circle: cancel (if already set up)");
}

static void drawBusy() {
    header(g_busyTitle);
    rect(360, 340, 1200, 340, CARD);
    text(fL, 400, 430, g_busyTitle, TXT); text(fM, 400, 500, g_busyStage, MUTED);
    rect(400, 560, 1120, 24, FIELD);
    if (g_busyTotal > 0) rect(400, 560, (int)(1120.0 * (double)std::min(g_busyDone, g_busyTotal) / (double)g_busyTotal), 24, ACCENT);
    char t[96]; if (g_busyTotal > 0) snprintf(t, sizeof t, "%s / %s  (%d%%)", sizeStr((long long)g_busyDone).c_str(), sizeStr((long long)g_busyTotal).c_str(), (int)(100.0 * g_busyDone / g_busyTotal)); else t[0] = 0;
    text(fS, 400, 625, t, MUTED); text(fS, 400, 660, "Please keep the console on.", MUTED);
}

static void drawUpdate() {
    header("Update required");
    rect(260, 150, 1400, 800, CARD); frame(260, 150, 1400, 800, 4, WARN);
    text(fL, 310, 240, "A new version is out", WARN);
    text(fM, 310, 310, std::string("Installed v") + GHOST_APP_VERSION + "   ->   new v" + g_upd.version + "   (" + sizeStr((long long)g_upd.size) + ")", TXT);
    std::string src = g_set.updateSource == "github" ? "GitHub" : g_set.updateSource == "custom" ? "Custom URL" : "Ghost server";
    text(fS, 310, 356, "Source: " + src + "     You must install this version to keep using Ghost Library.", MUTED);
    int y = 410; for (auto &l : wrap(fS, g_upd.notes, 1280)) { if (y > 600) break; text(fS, 310, y, l, TXT); y += 32; }
    if (g_busyTotal > 0 && g_screen == S_UPDATE && g_busyDone > 0) {
        rect(310, 650, 1280, 22, FIELD); rect(310, 650, (int)(1280.0 * (double)std::min(g_busyDone, g_busyTotal) / (double)g_busyTotal), 22, ACCENT);
        text(fS, 310, 705, sizeStr((long long)g_busyDone) + " / " + sizeStr((long long)g_busyTotal), MUTED);
    }
    y = 750; for (auto &l : wrap(fS, g_updMsg, 1280)) { text(fS, 310, y, l, g_updFailedStatus ? DANGER : OK); y += 32; }
    text(fM, 310, 900, "X: download and verify        Triangle: change update source", ACCENT);
}

static void drawDialog() {
    rect(260, 200, 1400, 680, CARD); frame(260, 200, 1400, 680, 4, g_dlgColor);
    text(fL, 310, 290, g_dlgTitle, g_dlgColor);
    int y = 350; for (auto &l : g_dlgLines) { if (y > 800) break; for (auto &w : wrap(fS, l, 1300)) { text(fS, 310, y, w, TXT); y += 34; if (y > 800) break; } }
    text(fM, 310, 850, g_dlgConfirm ? "X: yes        Circle: no" : "X: OK", ACCENT);
}

static void draw() {
    scene->FrameBufferFill(BG);
    switch (g_screen) {
        case S_LIST: drawList(); break;
        case S_DETAIL: drawDetail(); break;
        case S_SETUP: drawSetup(); break;
        case S_BUSY: drawBusy(); break;
        case S_UPDATE: drawUpdate(); break;
        case S_DIALOG: switch (g_prevScreen) { case S_LIST: drawList(); break; case S_DETAIL: drawDetail(); break; case S_SETUP: drawSetup(); break; default: break; } drawDialog(); break;
    }
}
static void present() { draw(); scene->SubmitFlip(frameID); scene->FrameWait(frameID); scene->FrameBufferSwap(); frameID++; }

// ---------- input ----------
static int g_pad = -1; static uint32_t g_prevBtn = 0; static int g_holdFrames = 0;
static bool padInit() {
    if (scePadInit() != 0) return false;
    OrbisUserServiceInitializeParams p; p.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST; sceUserServiceInitialize(&p);
    int uid = 0; sceUserServiceGetInitialUser(&uid);
    g_pad = scePadOpen(uid, 0, 0, NULL);
    return g_pad >= 0;
}
// returns newly pressed buttons (with auto-repeat for the D-pad)
static uint32_t poll() {
    OrbisPadData d; memset(&d, 0, sizeof d);
    if (g_pad < 0 || scePadReadState(g_pad, &d) != 0) return 0;
    uint32_t cur = d.buttons, pressed = cur & ~g_prevBtn; const uint32_t dpad = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    if (cur & dpad) { g_holdFrames++; if (g_holdFrames > 22 && (g_holdFrames % 4) == 0) pressed |= cur & dpad; } else g_holdFrames = 0;
    g_prevBtn = cur; return pressed;
}
static void pace() { sceKernelUsleep(16000); }

// ---------- modal helpers ----------
static void showDialog(const std::string &title, const std::vector<std::string> &lines, Color c, bool confirm, bool &answer) {
    Screen back = g_screen; g_prevScreen = back; g_screen = S_DIALOG; g_dlgTitle = title; g_dlgLines = lines; g_dlgColor = c; g_dlgConfirm = confirm; answer = false;
    present(); present();
    for (;;) {
        uint32_t b = poll();
        if (b & ORBIS_PAD_BUTTON_CROSS) { answer = true; break; }
        if ((b & ORBIS_PAD_BUTTON_CIRCLE) && confirm) { answer = false; break; }
        pace();
    }
    g_screen = back; g_dirty = true;
}
static void message(const std::string &title, const std::vector<std::string> &lines, Color c) { bool a; showDialog(title, lines, c, false, a); }
static bool confirmDlg(const std::string &title, const std::vector<std::string> &lines, Color c) { bool a; showDialog(title, lines, c, true, a); return a; }

static void busy(const std::string &title, const std::string &stage, uint64_t done = 0, uint64_t total = 0) {
    static uint64_t last = 0; uint64_t now = sceKernelGetProcessTime();
    bool stageChange = g_busyStage != stage || g_busyTitle != title;
    g_busyTitle = title; g_busyStage = stage; g_busyDone = done; g_busyTotal = total; g_screen = S_BUSY;
    if (stageChange || now - last > 120000 || (total && done >= total)) { present(); last = now; }
}

// ---------- server ----------
static std::string server() { return g_set.server.empty() ? std::string(GHOST_DEFAULT_SERVER) : g_set.server; }

static bool loadMeta() {
    std::string body; int st = net::get(server() + "/meta", body, 64 * 1024); if (st != 200) return false;
    gl::J j; if (!gl::json_parse(body, j)) return false;
    g_cats = {"all", "favorites", "installed"}; g_serverPolicy.roots.clear();
    for (size_t i = 0; i < j["categories"].size(); i++) g_cats.push_back(j["categories"].at(i).str());
    for (size_t i = 0; i < j["allowedRoots"].size(); i++) g_serverPolicy.roots.push_back(j["allowedRoots"].at(i).str());
    return !g_serverPolicy.roots.empty();
}

static void parseMod(const gl::J &m, Mod &o) {
    o.id = (long)m["id"].num(); o.name = m["name"].str(); o.desc = m["description"].str(); o.category = m["category"].str(); o.type = m["type"].str(); o.publisher = m["publisher"].str();
    o.version = m["version"].str(); o.region = m["region"].str(); o.gameVersion = m["game_version"].str(); o.sha = m["sha256"].str(); o.versionId = (long)m["version_id"].num();
    o.size = (long long)m["size"].num(); o.downloads = (long)m["downloads"].num(); o.rating = m["rating"].num(); o.ratingCount = (int)m["rating_count"].num();
    o.cusa.clear(); for (size_t i = 0; i < m["cusa"].size(); i++) o.cusa.push_back(m["cusa"].at(i).str());
}

static bool loadMods() {
    g_installed = gl::registry_ids(registryPath());
    std::string cat = g_cats[g_catIdx];
    std::string url = server() + "/mods?limit=200&sort=" + kSorts[g_sortIdx];
    if (cat != "all" && cat != "favorites" && cat != "installed") url += "&category=" + cat;
    if (g_typeIdx > 0) url += std::string("&type=") + kTypes[g_typeIdx];
    std::string body; int st = net::get(url, body, 8 * 1024 * 1024);
    gl::J j; if (st != 200 || !gl::json_parse(body, j) || j.t != gl::J::Arr) { g_status = st < 0 ? "Cannot reach server" : "Server error " + std::to_string(st); return false; }
    g_mods.clear();
    for (size_t i = 0; i < j.size(); i++) {
        Mod m; parseMod(j.at(i), m);
        if (cat == "favorites" && !isFav(m.id)) continue;
        if (cat == "installed" && !isInstalled(m.id)) continue;
        g_mods.push_back(m);
    }
    g_sel = std::min(g_sel, std::max(0, (int)g_mods.size() - 1)); g_top = std::min(g_top, g_sel); g_status.clear(); return true;
}

static void refresh() { busy("Loading", "Contacting server..."); bool ok = loadMods(); g_screen = S_LIST; g_dirty = true; if (!ok) message("Server unreachable", {"Could not load the library from " + server(), "Check your connection or edit 'server=' in " + settingsPath()}, DANGER); }

// ---------- install ----------
static void doInstall(bool force) {
    Mod m = g_cur; gl::Compat c = compatOf(m);
    if (c.level == gl::CompatBlock && !force) return;
    if (c.level != gl::CompatOk) {
        if (!confirmDlg(c.level == gl::CompatBlock ? "INCOMPATIBLE MOD" : "Compatibility warning", {c.message, "Installing it can make GTA V crash or fail to start.", "Install anyway?"}, c.level == gl::CompatBlock ? DANGER : WARN)) return;
    }
    gl::Plan plan; std::string err;
    if (!gl::plan_from_manifest(g_detail, std::to_string(m.id), plan, err)) { message("Cannot install", {err}, DANGER); return; }
    gl::PathPolicy policy; policy.roots = {g_set.game.folder};
    mkdir((std::string(DATA_DIR)).c_str(), 0777); gl::mkdir_p(std::string(DATA_DIR) + "/downloads");
    std::string zip = std::string(DATA_DIR) + "/downloads/" + std::to_string(m.versionId) + ".zip", part = zip + ".part";

    // 1. download (resumes if a partial file exists)
    std::string have; std::string sha;
    bool needDl = !(gl::file_exists(zip) && gl::sha256_file(zip, sha) && sha == m.sha);
    if (needDl) {
        remove(zip.c_str());
        for (int attempt = 0; attempt < 2; attempt++) {
            struct stat s; uint64_t resume = (attempt == 0 && stat(part.c_str(), &s) == 0) ? (uint64_t)s.st_size : 0;
            int st = net::download(server() + "/files/" + std::to_string(m.versionId), part, resume, [&](uint64_t d, uint64_t t) { busy("Downloading", m.name, d, t ? t : (uint64_t)m.size); return true; });
            if (st == 416 || (st == 200 && resume)) { remove(part.c_str()); continue; }
            if (st != 200 && st != 206) { message("Download failed", {st < 0 ? "Connection lost. Press X on the mod again to resume." : "Server answered " + std::to_string(st)}, DANGER); g_screen = S_DETAIL; return; }
            break;
        }
        // 2. integrity
        busy("Verifying", "Checking SHA-256...", 0, 1);
        if (!gl::sha256_file(part, sha, [&](uint64_t d, uint64_t t) { busy("Verifying", "Checking SHA-256...", d, t); }) || sha != m.sha) {
            remove(part.c_str()); message("File is damaged", {"The downloaded file does not match the published SHA-256.", "It was deleted. Try again, or report the mod."}, DANGER); g_screen = S_DETAIL; return;
        }
        rename(part.c_str(), zip.c_str());
    }
    // 3. install transactionally; replacing files needs explicit approval
    char stamp[32]; snprintf(stamp, sizeof stamp, "%llu", (unsigned long long)sceKernelGetProcessTime());
    std::string backup = std::string(DATA_DIR) + "/backups/" + std::to_string(m.id) + "_" + stamp;
    busy("Installing", "Checking paths and files...");
    auto prog = [&](int d, int t) { busy("Installing", "Writing files...", (uint64_t)d, (uint64_t)t); };
    gl::InstallResult r = gl::install_zip(zip, plan, policy, "/", backup, false, nullptr, prog);
    if (!r.ok && r.error.rfind("Refusing to overwrite", 0) == 0) {
        if (!confirmDlg("Replace existing files?", {r.error, "Your current files are backed up first and restored if anything fails."}, WARN)) { g_screen = S_DETAIL; return; }
        busy("Installing", "Writing files...");
        r = gl::install_zip(zip, plan, policy, "/", backup, true, nullptr, prog);
    }
    g_screen = S_DETAIL;
    std::string logTxt; for (auto &l : r.log) logTxt += l + "; ";
    logLine((r.ok ? "INSTALL OK mod=" : "INSTALL FAIL mod=") + std::to_string(m.id) + " " + logTxt);
    if (!r.ok) { message("Install failed - nothing was changed", {r.error, "All files were restored to how they were."}, DANGER); return; }
    std::vector<std::string> files; for (auto &s : plan.steps) files.push_back(s.target);
    gl::registry_record(registryPath(), std::to_string(m.id), m.version, files, plan.dlcName);
    g_installed = gl::registry_ids(registryPath());
    message("Installed", {m.name + " v" + m.version + " is ready.", std::to_string(plan.steps.size()) + " file(s) written." + (plan.dlcName.empty() ? "" : " dlclist.xml entry added."), "A backup of anything replaced is in " + backup}, OK);
}

static void openDetail() {
    if (g_mods.empty()) return;
    g_cur = g_mods[g_sel]; busy("Loading", "Fetching mod page...");
    std::string body; int st = net::get(server() + "/mods/" + std::to_string(g_cur.id), body, 2 * 1024 * 1024);
    if (st != 200 || !gl::json_parse(body, g_detail)) { g_screen = S_LIST; message("Cannot open mod", {st < 0 ? "No connection to the server." : "Server answered " + std::to_string(st)}, DANGER); return; }
    g_screen = S_DETAIL; g_dirty = true;
}

// ---------- setup ----------
static void saveSetup() {
    std::string folder = g_serverPolicy.roots.empty() ? g_set.game.folder : g_serverPolicy.roots[g_folderIdx % g_serverPolicy.roots.size()];
    g_set.game.folder = folder; g_set.game.done = true;
    if (!gl::settings_save(settingsPath(), g_set)) { message("Could not save", {"Cannot write " + settingsPath()}, DANGER); return; }
    g_screen = S_LIST; g_dirty = true;
}

static void cycleUpdateSource(int dir) {
    std::vector<std::string> opts = {"server", "github"}; if (!g_set.updateUrl.empty()) opts.push_back("custom");
    size_t i = 0; for (size_t k = 0; k < opts.size(); k++) if (opts[k] == g_set.updateSource) i = k;
    g_set.updateSource = opts[(i + opts.size() + dir) % opts.size()];
}

static void inputSetup(uint32_t b) {
    gl::GameSetup &g = g_set.game; std::string &cu = g.cusa;
    if (b & ORBIS_PAD_BUTTON_UP) g_setupRow = (g_setupRow + 5) % 6;
    if (b & ORBIS_PAD_BUTTON_DOWN) g_setupRow = (g_setupRow + 1) % 6;
    int dir = (b & ORBIS_PAD_BUTTON_RIGHT) ? 1 : (b & ORBIS_PAD_BUTTON_LEFT) ? -1 : 0;
    if (g_setupRow == 0 && dir) g.region = g.region == "US" ? "EU" : "US";
    if (g_setupRow == 1) {
        if (dir) { char &ch = cu[4 + g_cusaPos]; ch = (char)('0' + ((ch - '0') + dir + 10) % 10); }
        if (b & ORBIS_PAD_BUTTON_CROSS) g_cusaPos = (g_cusaPos + 1) % 5;
    }
    if (g_setupRow == 2) {
        int maj = atoi(g.gameVersion.c_str()), min = g.gameVersion.find('.') == std::string::npos ? 0 : atoi(g.gameVersion.c_str() + g.gameVersion.find('.') + 1);
        if (dir) min = (min + dir + 100) % 100;
        if (b & ORBIS_PAD_BUTTON_R1) maj = std::min(9, maj + 1);
        if (b & ORBIS_PAD_BUTTON_L1) maj = std::max(1, maj - 1);
        char t[16]; snprintf(t, sizeof t, "%d.%02d", maj, min); g.gameVersion = t;
    }
    if (g_setupRow == 3 && dir && !g_serverPolicy.roots.empty()) g_folderIdx = (g_folderIdx + (int)g_serverPolicy.roots.size() + dir) % (int)g_serverPolicy.roots.size();
    if (g_setupRow == 4 && dir) cycleUpdateSource(dir);
    if ((b & ORBIS_PAD_BUTTON_CROSS) && g_setupRow == 5) saveSetup();
    if (b & ORBIS_PAD_BUTTON_OPTIONS) saveSetup();
    if ((b & ORBIS_PAD_BUTTON_CIRCLE) && g.done) { g_screen = S_LIST; }
}

static void inputList(uint32_t b) {
    int n = (int)g_mods.size();
    if ((b & ORBIS_PAD_BUTTON_DOWN) && g_sel + 1 < n) g_sel++;
    if ((b & ORBIS_PAD_BUTTON_UP) && g_sel > 0) g_sel--;
    if (g_sel < g_top) g_top = g_sel; if (g_sel >= g_top + 9) g_top = g_sel - 8;
    if (b & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)) { g_catIdx = (g_catIdx + (int)g_cats.size() + ((b & ORBIS_PAD_BUTTON_R1) ? 1 : -1)) % (int)g_cats.size(); g_sel = g_top = 0; refresh(); }
    if (b & ORBIS_PAD_BUTTON_SQUARE) { g_typeIdx = (g_typeIdx + 1) % 5; g_sel = g_top = 0; refresh(); }
    if (b & ORBIS_PAD_BUTTON_TRIANGLE) { g_sortIdx = (g_sortIdx + 1) % 5; g_sel = g_top = 0; refresh(); }
    if (b & ORBIS_PAD_BUTTON_R2) refresh();
    if ((b & ORBIS_PAD_BUTTON_L3) && n) { toggleFav(g_mods[g_sel].id); if (g_cats[g_catIdx] == "favorites") loadMods(); }
    if ((b & ORBIS_PAD_BUTTON_CROSS) && n) openDetail();
    if (b & ORBIS_PAD_BUTTON_OPTIONS) g_screen = S_SETUP;
}

static void inputDetail(uint32_t b) {
    if (b & ORBIS_PAD_BUTTON_CIRCLE) g_screen = S_LIST;
    if (b & ORBIS_PAD_BUTTON_L3) toggleFav(g_cur.id);
    gl::Compat c = compatOf(g_cur);
    if ((b & ORBIS_PAD_BUTTON_CROSS) && c.level != gl::CompatBlock) doInstall(false);
    if ((b & ORBIS_PAD_BUTTON_SQUARE) && c.level == gl::CompatBlock) doInstall(true);
}

// ---------- forced update ----------
static bool fetchUpdate(gl::UpdateInfo &u, bool &failed) {
    std::string body; failed = false;
    int st = net::get(gl::update_base_url(g_set, GHOST_UPDATE_REPO) + "update.json", body, 256 * 1024);
    if (st != 200) { failed = true; return false; }
    if (!gl::update_parse(body, "pkg", u)) return false;                // nothing for the console app / malformed: ignore
    return gl::version_newer(u.version, GHOST_APP_VERSION);
}

static void downloadUpdate() {
    std::string dir = std::string(DATA_DIR) + "/updates"; gl::mkdir_p(dir);
    std::string file = dir + "/" + g_upd.file, part = file + ".part", sha;
    g_updFailedStatus = false; g_updMsg.clear();
    if (!(gl::file_exists(file) && gl::sha256_file(file, sha) && sha == g_upd.sha256)) {
        remove(file.c_str());
        std::string base = gl::update_base_url(g_set, GHOST_UPDATE_REPO);
        for (int attempt = 0; attempt < 2; attempt++) {
            struct stat s; uint64_t resume = (attempt == 0 && stat(part.c_str(), &s) == 0) ? (uint64_t)s.st_size : 0;
            int st = net::download(base + g_upd.file, part, resume, [&](uint64_t d, uint64_t t) { g_busyDone = d; g_busyTotal = t ? t : g_upd.size; present(); return true; });
            if (st == 416 || (st == 200 && resume)) { remove(part.c_str()); continue; }
            if (st != 200 && st != 206) { g_updFailedStatus = true; g_updMsg = st < 0 ? "Connection lost. Press X to resume." : "Server answered " + std::to_string(st); return; }
            break;
        }
        g_updMsg = "Verifying..."; present();
        if (!gl::sha256_file(part, sha) || sha != g_upd.sha256) { remove(part.c_str()); g_updFailedStatus = true; g_updMsg = "The download does not match the published SHA-256 and was deleted. Press X to try again."; return; }
        rename(part.c_str(), file.c_str());
    }
    g_busyDone = g_busyTotal = 0;
    g_updMsg = "Downloaded and verified: " + file + "   Install this package with your PS4 package installer, then start Ghost Library again.";
}

// Blocks until the running version is up to date (i.e. forever, until the user installs the new package and restarts) or the update disappears.
static void forcedUpdate(const gl::UpdateInfo &u) {
    g_upd = u; g_updMsg.clear(); g_busyDone = g_busyTotal = 0; g_screen = S_UPDATE; logLine("UPDATE REQUIRED " + u.version);
    int dirty = 2;
    for (;;) {
        uint32_t b = poll();
        if (b & ORBIS_PAD_BUTTON_CROSS) { downloadUpdate(); dirty = 2; }
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) {
            cycleUpdateSource(1); gl::settings_save(settingsPath(), g_set);
            g_updMsg = "Checking..."; present(); bool failed = false; gl::UpdateInfo nu;
            if (fetchUpdate(nu, failed)) { g_upd = nu; g_updMsg.clear(); g_updFailedStatus = false; }
            else if (failed) { g_updFailedStatus = true; g_updMsg = "Cannot reach this source. Triangle: try another source."; }
            else { g_screen = S_LIST; g_dirty = true; return; }   // this source has nothing newer: let the user in
            dirty = 2;
        }
        if (dirty > 0) { present(); dirty--; } else pace();
    }
}

int main() {
    setvbuf(stdout, NULL, _IONBF, 0);
    scene = new Scene2D(W, H, 4);
    if (!scene->Init(0xC000000, 2)) for (;;) {}
    if (!scene->InitFont(&fS, FONT, 26) || !scene->InitFont(&fM, FONT, 32) || !scene->InitFont(&fL, FONT, 52)) for (;;) {}
    padInit();
    mkdir(DATA_DIR, 0777);
    if (!gl::settings_load(settingsPath(), g_set)) { g_set.server = GHOST_DEFAULT_SERVER; gl::settings_save(settingsPath(), g_set); }
    if (g_set.server.empty()) g_set.server = GHOST_DEFAULT_SERVER;

    busy("Ghost Library", "Starting network...");
    bool netOk = net::init();
    busy("Ghost Library", "Contacting server...");
    bool metaOk = netOk && loadMeta();
    if (metaOk) loadMods();
    if (!metaOk) g_serverPolicy.roots = {g_set.game.folder};
    for (size_t i = 0; i < g_serverPolicy.roots.size(); i++) if (g_serverPolicy.roots[i] == g_set.game.folder) g_folderIdx = (int)i;
    g_screen = g_set.game.done ? S_LIST : S_SETUP; g_dirty = true;
    if (netOk) { gl::UpdateInfo u; bool failed = false; if (fetchUpdate(u, failed)) forcedUpdate(u); }   // newer version => cannot continue; unreachable source => carry on
    if (!metaOk) message("Server unreachable", {netOk ? "Could not reach " + server() : "Network could not start.", "Set 'server=' in " + settingsPath() + " (or rebuild with SERVER=...), then restart."}, DANGER);

    int dirty = 2;
    for (;;) {
        uint32_t b = poll(); Screen before = g_screen;
        if (b) {
            switch (g_screen) { case S_LIST: inputList(b); break; case S_DETAIL: inputDetail(b); break; case S_SETUP: inputSetup(b); break; default: break; }
            dirty = 2;
        }
        if (g_screen != before || g_dirty) { dirty = 2; g_dirty = false; }
        if (dirty > 0) { present(); dirty--; } else pace();
    }
    return 0;
}
