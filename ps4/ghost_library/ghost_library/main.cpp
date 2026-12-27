// Ghost Library for PS4 - 1080p framebuffer UI, DualShock 4 control.
// UI + console glue only; all install/security logic lives in core.cpp (tested natively).
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include <math.h>
#include <orbis/AudioOut.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include "core.h"
#include "log.h"
#include "net.h"
// We blend glyphs ourselves (real anti-aliasing), so we need the framebuffer pointer, which Scene2D keeps private.
#define class struct   /* Scene2D keeps its members private by default: make them public */
#include "graphics.h"
#undef class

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
static const char *FONT_LAT = "/app0/assets/fonts/NotoSans-Regular.ttf", *FONT_LAT_B = "/app0/assets/fonts/NotoSans-Bold.ttf";
static const char *FONT_ARA = "/app0/assets/fonts/NotoSansArabic-Regular.ttf", *FONT_ARA_B = "/app0/assets/fonts/NotoSansArabic-Bold.ttf";

// ---------- theme ----------
static const Color BG = {9, 8, 18}, CARD = {22, 20, 38}, FIELD = {36, 31, 62}, LINE = {58, 50, 96}, TXT = {240, 238, 250}, MUTED = {150, 145, 182},
                   ACCENT = {139, 92, 255}, GOLD = {255, 200, 76}, DANGER = {240, 76, 86}, OK = {76, 214, 150}, WARN = {244, 190, 80}, PINK = {240, 96, 170};
static const int SB_W = 380, CW = W - SB_W;   // right-hand menu (physically on the right in English and in Arabic)

// ---------- globals ----------
static Scene2D *scene;
struct Font { FT_Face lat = nullptr, ara = nullptr; };
static Font fS, fM, fL;
static bool g_mir = false;
static int g_ox = 0;   // logical x offset of the area being drawn (content vs side menu)   // Arabic UI: the whole screen is mirrored (right-to-left)
static const char *L(const char *en, const char *ar) { return g_mir ? ar : en; }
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
static std::string clean(const std::string &s) { std::string o = s; for (char &c : o) if ((unsigned char)c < 0x20) c = ' '; return o; }
static std::vector<uint32_t> g_back((size_t)1920 * 1080);   // everything is drawn here, in normal RAM; one copy to the screen per frame (reading video memory is very slow)
static uint32_t *fbp() { return g_back.data(); }
static void rect(int x, int y, int w, int h, Color c) {
    x += g_ox;
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    if (g_mir) x = W - x - w;
    uint32_t px = 0x80000000u | ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b; uint32_t *fb = fbp();
    for (int j = y; j < y + h; j++) { uint32_t *q = fb + (long)j * W + x; for (int i = 0; i < w; i++) q[i] = px; }
}
static void frame(int x, int y, int w, int h, int t, Color c) { rect(x, y, w, t, c); rect(x, y + h - t, w, t, c); rect(x, y, t, h, c); rect(x + w - t, y, t, h, c); }
static void rectA(int x, int y, int w, int h, Color c, int a) {   // alpha blended
    x += g_ox;
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x; if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0 || a <= 0) return;
    if (g_mir) x = W - x - w;
    uint32_t *fb = fbp();
    for (int j = y; j < y + h; j++) {
        uint32_t *q = fb + (long)j * W + x;
        for (int i = 0; i < w; i++) {
            uint32_t o = q[i]; int r = (o >> 16) & 255, g = (o >> 8) & 255, b = o & 255;
            r += ((int)c.r - r) * a / 255; g += ((int)c.g - g) * a / 255; b += ((int)c.b - b) * a / 255;
            q[i] = 0x80000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
}
static void rrect(int x, int y, int w, int h, Color c, int a, int r = 10) {   // rounded, alpha blended
    if (r * 2 > h) r = h / 2; if (r * 2 > w) r = w / 2; if (r < 1) { rectA(x, y, w, h, c, a); return; }
    for (int i = 0; i < r; i++) { int in = r - (int)sqrtf((float)(r * r - (r - i) * (r - i))); rectA(x + in, y + i, w - 2 * in, 1, c, a); rectA(x + in, y + h - 1 - i, w - 2 * in, 1, c, a); }
    rectA(x, y + r, w, h - 2 * r, c, a);
}
static void glow(int x, int y, int w, int h, Color c) { for (int i = 1; i <= 7; i++) { int a = 80 - i * 10; rectA(x - i, y - i, w + 2 * i, 1, c, a); rectA(x - i, y + h + i - 1, w + 2 * i, 1, c, a); rectA(x - i, y - i, 1, h + 2 * i, c, a); rectA(x + w + i - 1, y - i, 1, h + 2 * i, c, a); } }
static void selBox(int x, int y, int w, int h, Color c) { const int t = 3; rectA(x - t, y - t, w + 2 * t, t, c, 255); rectA(x - t, y + h, w + 2 * t, t, c, 255); rectA(x - t, y, t, h, c, 255); rectA(x + w, y, t, h, c, 255); }   // crisp selection box: no doubt about what is selected
static void panel(int x, int y, int w, int h, Color c = CARD) { rrect(x, y, w, h, c, 228, 16); rectA(x + 16, y, w - 32, 3, ACCENT, 230); }
static void gradBar(int x, int y, int w, int h, double pct) {
    if (pct < 0) pct = 0; if (pct > 1) pct = 1;
    rrect(x, y, w, h, FIELD, 255, h / 2); int fw = (int)(w * pct);
    for (int i = 0; i < fw; i++) { double t = (double)i / w; Color c = {(uint8_t)(ACCENT.r + (GOLD.r - ACCENT.r) * t), (uint8_t)(ACCENT.g + (GOLD.g - ACCENT.g) * t), (uint8_t)(ACCENT.b + (GOLD.b - ACCENT.b) * t)}; rect(x + i, y, 1, h, c); }
}

// ---- background (rendered once), logo (raw RGB 128x128 from assets/img/logo.raw) ----
static std::vector<uint32_t> g_bg;
static void buildBg() {
    g_bg.assign((size_t)W * H, 0);
    for (int y = 0; y < H; y++) {
        float t = (float)y / H;
        for (int x = 0; x < W; x++) {
            float r = 8 + 22 * t, g = 7 + 7 * t, b = 18 + 38 * t;
            float dx = x - W * 0.80f, dy = y - H * 0.10f, d2 = (dx * dx + dy * dy) / (820.0f * 820.0f); if (d2 < 1) { float k = (1 - d2) * (1 - d2); r += 70 * k; g += 34 * k; b += 130 * k; }
            dx = x - W * 0.06f; dy = y - H * 0.98f; d2 = (dx * dx + dy * dy) / (640.0f * 640.0f); if (d2 < 1) { float k = (1 - d2) * (1 - d2); r += 62 * k; g += 40 * k; b += 4 * k; }
            float vx = (x - W * 0.5f) / (W * 0.5f), vy = (y - H * 0.5f) / (H * 0.5f), v = 1.0f - 0.28f * (vx * vx + vy * vy) * 0.6f; r *= v; g *= v; b *= v;
            g_bg[(size_t)y * W + x] = 0x80000000u | ((uint32_t)(r > 255 ? 255 : r) << 16) | ((uint32_t)(g > 255 ? 255 : g) << 8) | (uint32_t)(b > 255 ? 255 : b);
        }
    }
}
static std::vector<uint8_t> g_logo;
static void loadLogo() { FILE *f = fopen("/app0/assets/fonts/logo.raw", "rb"); if (!f) return; g_logo.resize(128 * 128 * 3); if (fread(g_logo.data(), 1, g_logo.size(), f) != g_logo.size()) g_logo.clear(); fclose(f); }
static void drawLogo(int x, int y, int size) {   // round, with a gold ring
    int px0 = x + g_ox; if (g_mir) px0 = W - px0 - size; float rr = size / 2.0f; uint32_t *fb = fbp();
    for (int j = 0; j < size; j++) for (int i = 0; i < size; i++) {
        float dx = i - rr + 0.5f, dy = j - rr + 0.5f, d = sqrtf(dx * dx + dy * dy); if (d > rr) continue;
        int px = px0 + i, py = y + j; if (px < 0 || px >= W || py < 0 || py >= H) continue;
        uint8_t cr = (uint8_t)ACCENT.r, cg = (uint8_t)ACCENT.g, cb = (uint8_t)ACCENT.b;
        if (!g_logo.empty()) { int sx = i * 128 / size, sy = j * 128 / size; const uint8_t *q = &g_logo[((size_t)sy * 128 + sx) * 3]; cr = q[0]; cg = q[1]; cb = q[2]; }
        if (d > rr - 3.5f) { cr = GOLD.r; cg = GOLD.g; cb = GOLD.b; }
        fb[(long)py * W + px] = 0x80000000u | ((uint32_t)cr << 16) | ((uint32_t)cg << 8) | cb;
    }
}

// ---- text: UTF-8 -> Arabic shaping + bidi (core.cpp) -> per-glyph anti-aliased blending ----
static std::u32string visual(const std::string &s) { std::u32string u = gl::utf8_decode(clean(s)); return gl::bidi_visual(u, g_mir && gl::has_arabic(u)); }   // a pure-English line keeps normal punctuation even in the Arabic UI
static FT_Face faceFor(const Font &f, char32_t c) {
    bool arab = c >= 0x0600 && c <= 0xFEFF && !(c >= 0x2000 && c < 0x2100);
    FT_Face a = arab ? f.ara : f.lat, b = arab ? f.lat : f.ara;
    if (a && FT_Get_Char_Index(a, (FT_ULong)c)) return a;
    if (b && FT_Get_Char_Index(b, (FT_ULong)c)) return b;
    return nullptr;
}
static int twv(const Font &f, const std::u32string &v) {
    long w = 0;
    for (char32_t c : v) { FT_Face fc = faceFor(f, c); if (fc && FT_Load_Char(fc, (FT_ULong)c, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) == 0) w += fc->glyph->advance.x; }
    return (int)(w >> 6);
}
static int tw(const Font &f, const std::string &s) { return twv(f, visual(s)); }
static uint8_t g_gamma[256];
static void initGamma() { for (int i = 0; i < 256; i++) { double a = i / 255.0; g_gamma[i] = (uint8_t)(255.0 * (a * (2.0 - a) * 0.35 + a * 0.65) + 0.5); } }   // slight boost: light text on dark looks thin otherwise
static void text(const Font &f, int x, int base, const std::string &s, Color c) {
    std::u32string v = visual(s);
    x += g_ox; int x0 = g_mir ? W - x - twv(f, v) : x;
    long pen = (long)x0 << 6;
    uint32_t *fbuf = fbp();
    for (char32_t ch : v) {
        FT_Face fc = faceFor(f, ch); if (!fc) continue;
        if (FT_Load_Char(fc, (FT_ULong)ch, FT_LOAD_RENDER | FT_LOAD_NO_HINTING) != 0) continue;
        FT_GlyphSlot g = fc->glyph; const FT_Bitmap &bm = g->bitmap;
        int gx = (int)(pen >> 6) + g->bitmap_left, gy = base - g->bitmap_top;
        if (bm.pixel_mode == FT_PIXEL_MODE_GRAY)
            for (unsigned r = 0; r < bm.rows; r++) {
                int py = gy + (int)r; if (py < 0 || py >= H) continue;
                const unsigned char *row = bm.buffer + (long)r * bm.pitch;
                for (unsigned q = 0; q < bm.width; q++) {
                    int a = g_gamma[row[q]]; int px = gx + (int)q; if (a == 0 || px < 0 || px >= W) continue;
                    uint32_t *d = fbuf + (long)py * W + px; uint32_t o = *d; int dr = (o >> 16) & 255, dg = (o >> 8) & 255, db = o & 255;
                    dr += ((int)c.r - dr) * a / 255; dg += ((int)c.g - dg) * a / 255; db += ((int)c.b - db) * a / 255;
                    *d = 0x80000000u | ((uint32_t)dr << 16) | ((uint32_t)dg << 8) | (uint32_t)db;
                }
            }
        pen += g->advance.x;
    }
}
static std::string fit(const Font &f, std::string s, int maxW) {
    if (tw(f, s) <= maxW) return s;
    std::u32string u = gl::utf8_decode(s);
    while (!u.empty() && tw(f, gl::utf8_encode(u) + "...") > maxW) u.pop_back();
    return gl::utf8_encode(u) + "...";
}
static std::vector<std::string> wrap(const Font &f, const std::string &s, int maxW) {
    std::vector<std::string> lines; std::string cur, word; std::string in = clean(s) + " ";
    for (char c : in) {
        if (c != ' ') { word += c; continue; }
        if (word.empty()) continue;
        std::string trial = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && tw(f, trial) > maxW) { lines.push_back(cur); cur = word; } else cur = trial;
        word.clear();
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}
static std::string sizeStr(long long b) { char t[32]; if (b >= (1LL << 30)) snprintf(t, sizeof t, "%.2f GB", b / 1073741824.0); else snprintf(t, sizeof t, "%.1f MB", b / 1048576.0); return t; }
static std::string pretty(std::string s) { for (char &c : s) if (c == '_') c = ' '; if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]); return s; }

static std::string catName(const std::string &c) {
    if (g_mir) { if (c == "all") return "الكل"; if (c == "favorites") return "المفضلة"; if (c == "installed") return "المثبّتة"; }
    return pretty(c);
}
static std::string typeName(const std::string &t) {
    if (g_mir) { if (t == "all") return "الكل"; if (t == "addon") return "إضافة DLC"; if (t == "replace") return "استبدال"; if (t == "normal") return "عادي"; if (t == "menu") return "قائمة"; }
    return pretty(t);
}

// ---------- model ----------
struct Mod {
    long id = 0, versionId = 0, downloads = 0; int ratingCount = 0; double rating = 0; long long size = 0;
    std::string name, desc, category, type, publisher, version, region, gameVersion, sha, url, updated;
    std::vector<std::string> cusa;
};
static std::vector<Mod> g_mods;
static int g_sel = 0, g_top = 0, g_catIdx = 0, g_typeIdx = 0, g_sortIdx = 0;
static const char *kTypes[] = {"all", "addon", "replace", "normal", "menu"};
static const char *kSorts[] = {"newest", "downloads", "rating", "name", "updated"};
static const char *kSortLabel[] = {"Newest", "Most downloaded", "Top rated", "Name", "Recently updated"};
static const char *kSortLabelAr[] = {"الأحدث", "الأكثر تحميلاً", "الأعلى تقييماً", "الاسم", "آخر تحديث"};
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
    int keep = g_ox; g_ox = 0;
    rectA(0, 0, W, 110, {4, 3, 10}, 195); rectA(0, 108, W, 2, ACCENT, 210);
    drawLogo(56, 14, 82);
    text(fL, 160, 72, L("GHOST LIBRARY", "قوست لايبرري"), TXT);
    int rw = tw(fS, right); text(fS, W - 60 - rw, 66, right, MUTED);
    g_ox = keep;
}
static void footer(const std::string &hints) {
    int keep = g_ox; g_ox = 0;
    rectA(0, 1008, W, 72, {4, 3, 10}, 205); rectA(0, 1008, W, 2, ACCENT, 160);
    std::string cr = L("Credits: Discord go-st", "حقوق: ديسكورد go-st"); int cw = tw(fS, cr);
    text(fS, 60, 1052, fit(fS, hints, W - 160 - cw), MUTED); text(fS, W - 60 - cw, 1052, cr, GOLD);
    g_ox = keep;
}
static Color typeColor(const std::string &t) { if (t == "addon") return ACCENT; if (t == "replace") return GOLD; if (t == "menu") return PINK; return OK; }
static int chip(int x, int y, const std::string &s, Color c) { int w = tw(fS, s) + 32; rrect(x, y, w, 40, c, 80, 20); text(fS, x + 16, y + 28, s, TXT); return w + 10; }

static gl::Compat compatOf(const Mod &m) {
    gl::Compat c = gl::check_compat(g_set.game, m.region, m.gameVersion, m.cusa);
    if (!g_mir) return c;
    const gl::GameSetup &g = g_set.game; bool cusaOk = false; for (auto &x : m.cusa) if (x == g.cusa) cusaOk = true;
    if (!g.done) c.message = "جهّز نسختك من GTA V أولاً (خيارات).";
    else if (m.region != g.region) c.message = "هذا المود لنسخة " + m.region + " ونسختك " + g.region + ".";
    else if (!cusaOk) c.message = "غير مخصص لرقم CUSA حقك (" + g.cusa + ").";
    else if (m.gameVersion != g.gameVersion) c.message = "مصنوع لتحديث اللعبة " + m.gameVersion + " وعندك " + g.gameVersion + ". ممكن يسبب كراش.";
    else c.message = "متوافق مع لعبتك.";
    return c;
}
static Color compatColor(gl::CompatLevel l) { return l == gl::CompatOk ? OK : l == gl::CompatWarn ? WARN : DANGER; }

static int g_focus = 0, g_sbSel = 0, g_sbTop = 0;   // 0 = mod list, 1 = side menu
struct SbItem { std::string label; int kind; int idx; Color col; };   // kind: 0 category, 1 type, 2 sort, 3 setup, 4 language
static std::vector<SbItem> sbItems() {
    static const Color pal[] = {ACCENT, PINK, GOLD, OK, {90, 170, 255}, {255, 140, 80}};
    std::vector<SbItem> v;
    for (size_t i = 0; i < g_cats.size(); i++) v.push_back({catName(g_cats[i]), 0, (int)i, pal[i % 6]});
    v.push_back({std::string(L("Type: ", "النوع: ")) + typeName(kTypes[g_typeIdx]), 1, 0, ACCENT});
    v.push_back({std::string(L("Sort: ", "الترتيب: ")) + (g_mir ? kSortLabelAr[g_sortIdx] : kSortLabel[g_sortIdx]), 2, 0, GOLD});
    v.push_back({L("Reload", "تحديث القائمة"), 5, 0, {90, 170, 255}});
    v.push_back({L("Settings", "الإعدادات"), 3, 0, MUTED});
    v.push_back({g_mir ? "English" : "العربية", 4, 0, OK});
    return v;
}
static void drawSidebar() {
    int keep = g_ox; g_ox = g_mir ? 0 : CW;
    rectA(0, 110, SB_W, 898, {5, 4, 11}, 185); rectA(g_mir ? SB_W - 2 : 0, 110, 2, 898, ACCENT, 170);
    text(fS, 34, 158, L("MENU", "القائمة"), GOLD);
    std::vector<SbItem> it = sbItems(); const int vis = 14, h = 56;
    if (g_sbSel < g_sbTop) g_sbTop = g_sbSel; if (g_sbSel >= g_sbTop + vis) g_sbTop = g_sbSel - vis + 1; if (g_sbTop < 0) g_sbTop = 0;
    for (int i = 0; i < vis && g_sbTop + i < (int)it.size(); i++) {
        const SbItem &e = it[g_sbTop + i]; int y = 178 + i * h; bool cur = e.kind == 0 && e.idx == g_catIdx, sel = g_focus == 1 && g_sbTop + i == g_sbSel;
        if (i > 0 && e.kind != 0 && it[g_sbTop + i - 1].kind == 0) rectA(30, y - 5, SB_W - 60, 2, LINE, 255);
        if (sel) { rrect(14, y, SB_W - 28, h - 8, GOLD, 50, 14); glow(14, y, SB_W - 28, h - 8, GOLD); selBox(14, y, SB_W - 28, h - 8, GOLD); }
        else if (cur) rrect(14, y, SB_W - 28, h - 8, ACCENT, 70, 14);
        rrect(34, y + 9, 30, 30, e.col, 255, 9);
        text(fM, 82, y + 35, fit(fM, e.label, SB_W - 82 - 24), sel ? GOLD : TXT);
    }
    g_ox = keep;
}

static void coverArt(int x, int y, int w, int h, const Mod &m) {   // generated "cover": type-colored gradient + the mod's initials
    Color c = typeColor(m.type);
    for (int i = 0; i < h; i += 4) { double t = (double)i / h; rectA(x, y + i, w, 4, c, (int)(150 - 120 * t)); }
    std::string ini; for (char32_t ch : gl::utf8_decode(m.name)) { ini += gl::utf8_encode(std::u32string(1, ch)); if (ini.size() >= 2) break; }
    int iw = tw(fL, ini); text(fL, x + (w - iw) / 2, y + h / 2 + 20, ini, TXT);
}

static void drawList() {
    g_ox = 0; header(g_status.empty() ? std::string("GTA V  |  ") + g_set.game.region + "  " + g_set.game.cusa + "  v" + g_set.game.gameVersion : g_status);
    drawSidebar();
    g_ox = g_mir ? SB_W : 0;
    std::string cat = g_cats[g_catIdx];
    text(fL, 50, 182, catName(cat), TXT);
    std::string cnt = std::to_string(g_mods.size()) + (g_mir ? " مود" : " mods"); text(fS, 950 - tw(fS, cnt), 176, cnt, MUTED);
    const int rowH = 84, rows = 9, x = 50, w = 900, y0 = 208;
    if (g_mods.empty()) { panel(x, y0, w, 200); text(fM, x + 40, y0 + 110, L("No mods here.", "ما فيه مودات هنا."), MUTED); }
    for (int i = 0; i < rows && g_top + i < (int)g_mods.size(); i++) {
        const Mod &m = g_mods[g_top + i]; bool sel = g_top + i == g_sel && g_focus == 0; bool cur = g_top + i == g_sel; int y = y0 + i * rowH, rh = rowH - 8;
        rrect(x, y, w, rh, sel ? FIELD : CARD, sel ? 245 : 190, 14);
        if (sel) { glow(x, y, w, rh, GOLD); selBox(x, y, w, rh, GOLD); } else if (cur) rectA(x, y + 8, 4, rh - 16, ACCENT, 220);
        Color tc = typeColor(m.type); rrect(x + 18, y + 8, 60, 60, tc, 200, 14);
        std::string ini = gl::utf8_encode(gl::utf8_decode(m.name).substr(0, 1)); text(fM, x + 18 + (60 - tw(fM, ini)) / 2, y + 50, ini, TXT);
        text(fM, x + 96, y + 36, fit(fM, m.name, 520), sel ? GOLD : TXT);
        std::string tags = typeName(m.type) + "  |  " + m.publisher + "  |  v" + m.version + "  |  " + sizeStr(m.size);
        text(fS, x + 96, y + 64, fit(fS, tags, 560), MUTED);
        std::string right = std::to_string(m.downloads) + (g_mir ? " تحميل" : " dl"); text(fS, x + w - 24 - tw(fS, right), y + 34, right, TXT);
        std::string rt = m.ratingCount ? std::to_string((int)(m.rating * 10) / 10) + "." + std::to_string((int)(m.rating * 10) % 10) + "/5" : std::string("-");
        std::string flags = (isInstalled(m.id) ? std::string(L("INSTALLED ", "مثبّت ")) : std::string()) + (isFav(m.id) ? L("FAV ", "مفضلة ") : "") + rt;
        text(fS, x + w - 24 - tw(fS, flags), y + 64, flags, isInstalled(m.id) ? OK : MUTED);
    }
    // preview card
    const int px = 980, pw = 510; panel(px, 208, pw, 756);
    if (!g_mods.empty()) {
        const Mod &m = g_mods[g_sel]; coverArt(px + 14, 224, pw - 28, 190, m);
        int y = 458; for (auto &l : wrap(fM, m.name, pw - 50)) { text(fM, px + 26, y, l, TXT); y += 42; if (y > 540) break; }
        text(fS, px + 26, y, std::string(L("by ", "بواسطة ")) + m.publisher + "   v" + m.version, MUTED); y += 46;
        int cx = px + 26; cx += chip(cx, y - 28, typeName(m.type), typeColor(m.type)); chip(cx, y - 28, m.region + "  " + m.gameVersion, ACCENT); y += 38;
        gl::Compat c = compatOf(m);
        for (auto &l : wrap(fS, c.message, pw - 50)) { text(fS, px + 26, y, l, compatColor(c.level)); y += 34; }
        y += 10; int n = 0; for (auto &l : wrap(fS, m.desc, pw - 50)) { if (n++ >= 6 || y > 940) break; text(fS, px + 26, y, l, TXT); y += 32; }
    }
    footer(g_focus == 1 ? L("Up/Down: choose    X: select    Circle: close the menu", "فوق/تحت: اختيار    X: تحديد    دائرة: إغلاق القائمة")
                        : L("Up/Down: choose    X: open    Triangle: menu    Square: favorite", "فوق/تحت: اختيار    X: فتح    مثلث: القائمة    مربع: مفضلة"));
}

static void drawDetail() {
    const Mod &m = g_cur; header(L("Mod details", "تفاصيل المود"));
    panel(60, 130, 1800, 840);
    int y = 190; for (auto &l : wrap(fL, m.name, 1700)) { text(fL, 100, y, l, TXT); y += 64; }
    text(fS, 100, y, std::string(L("by ", "بواسطة ")) + m.publisher + "     " + typeName(m.type) + "     " + catName(m.category) + "     " + L("version ", "الإصدار ") + m.version, MUTED); y += 44;
    std::string cu; for (auto &c : m.cusa) cu += (cu.empty() ? "" : ", ") + c;
    text(fS, 100, y, std::string(L("Game update ", "تحديث اللعبة ")) + m.gameVersion + " / " + m.region + "     CUSA " + cu, MUTED); y += 38;
    text(fS, 100, y, sizeStr(m.size) + "     " + std::to_string(m.downloads) + L(" downloads     rating ", " تحميل     التقييم ") + (m.ratingCount ? std::to_string(m.rating).substr(0, 3) + "/5  -  " + std::to_string(m.ratingCount) + L(" votes", " تقييم") : std::string("-")), MUTED); y += 54;
    gl::Compat c = compatOf(m);
    rect(100, y - 30, 1720, 44, FIELD); text(fS, 116, y, c.message, compatColor(c.level)); y += 56;
    if (isInstalled(m.id)) { text(fS, 100, y, L("Installed on this console. Pressing X re-installs / updates it.", "مثبّت على جهازك. ضغط X يعيد التثبيت / يحدّثه."), OK); y += 44; }
    text(fM, 100, y, L("Description", "الوصف"), ACCENT); y += 40; int n = 0;
    for (auto &l : wrap(fS, m.desc, 1700)) { if (n++ >= 5) break; text(fS, 100, y, l, TXT); y += 32; }
    y += 18; text(fM, 100, y, L("How it installs", "طريقة التثبيت"), ACCENT); y += 40;
    for (auto &l : wrap(fS, g_detail["installNotes"].str(L("(no notes)", "(بدون ملاحظات)")), 1700)) { if (y > 900) break; text(fS, 100, y, l, TXT); y += 32; }
    const gl::J &files = g_detail["manifest"]["Files"];
    for (size_t i = 0; i < files.size() && y < 930; i++) { text(fS, 100, y, "-> " + files.at(i)["Target"].str(), MUTED); y += 30; }
    if (!g_detail["manifest"]["DlcName"].isNull() && y < 960) text(fS, 100, y, g_mir ? "+ يضيف إدخال DLC باسم '" + g_detail["manifest"]["DlcName"].str() + "' إلى dlclist.xml (ولا يغيّر شي ثاني)" : "+ adds DLC entry '" + g_detail["manifest"]["DlcName"].str() + "' to dlclist.xml (nothing else is changed)", WARN);
    footer(c.level == gl::CompatBlock ? L("Circle: back    Triangle: install anyway (not recommended)    Square: favorite", "دائرة: رجوع    مثلث: ثبّت رغم التحذير (غير مفضّل)    مربع: مفضلة") : L("X: install    Circle: back    Square: favorite", "X: تثبيت    دائرة: رجوع    مربع: مفضلة"));
}

static void drawSetup() {
    header(L("First-time setup", "الإعداد الأول"));
    panel(360, 130, 1200, 840);
    text(fL, 400, 205, L("GTA V setup", "إعداد GTA V"), TXT);
    text(fS, 400, 250, L("Mods are checked against this. Incompatible mods are blocked with a warning.", "المودات تتحقق من هذي البيانات، والمود غير المتوافق ينمنع مع تحذير."), MUTED);
    std::string folder = g_serverPolicy.roots.empty() ? g_set.game.folder : g_serverPolicy.roots[g_folderIdx % g_serverPolicy.roots.size()];
    const char *labelsEn[] = {"Game version (region)", "CUSA number", "Game update", "Game folder", "App update source", "Language"};
    const char *labelsAr[] = {"نسخة اللعبة (المنطقة)", "رقم CUSA", "تحديث اللعبة", "مجلد اللعبة", "مصدر تحديث التطبيق", "اللغة"};
    std::string srcName = g_set.updateSource == "github" ? L("GitHub (global)", "GitHub (عالمي)") : g_set.updateSource == "custom" ? std::string(L("Custom URL (", "رابط مخصص (")) + g_set.updateUrl + ")" : L("Ghost server", "سيرفر قوست");
    std::string vals[6] = {g_set.game.region == "US" ? L("American (US)", "أمريكية (US)") : L("European (EU)", "أوروبية (EU)"), g_set.game.cusa, g_set.game.gameVersion, folder, srcName, g_set.lang == "ar" ? "العربية" : "English"};
    for (int i = 0; i < 6; i++) {
        int y = 290 + i * 86; bool sel = g_setupRow == i;
        rect(400, y, 1120, 76, sel ? FIELD : BG); if (sel) frame(400, y, 1120, 76, 3, ACCENT);
        text(fS, 424, y + 28, g_mir ? labelsAr[i] : labelsEn[i], MUTED);
        if (i == 1) {   // CUSA digits with cursor (always left-to-right, even in the Arabic UI)
            bool keep = g_mir; g_mir = false; int x = keep ? 1520 - 24 - 9 * 22 : 424;
            for (int k = 0; k < 9; k++) { std::string ch(1, g_set.game.cusa[k]); Color col = (sel && k - 4 == g_cusaPos) ? ACCENT : TXT; text(fM, x, y + 62, ch, col); if (sel && k - 4 == g_cusaPos) rect(x, y + 67, 18, 3, ACCENT); x += 22; }
            g_mir = keep;
        } else text(fM, 424, y + 62, fit(fM, vals[i], 1060), TXT);
    }
    int y = 290 + 6 * 86; rect(400, y, 1120, 60, g_setupRow == 6 ? ACCENT : FIELD); text(fM, 424, y + 41, L("Save", "حفظ"), TXT);
    footer(L("Up/Down: choose    Left/Right: change    X: next / save    Circle: back", "فوق/تحت: اختيار    يمين/يسار: تغيير    X: التالي / حفظ    دائرة: رجوع"));
}

static void drawBusy() {
    header(g_busyTitle);
    panel(360, 340, 1200, 390);
    text(fL, 400, 430, g_busyTitle, TXT); text(fM, 400, 500, g_busyStage, MUTED);
    gradBar(400, 560, 1120, 24, g_busyTotal > 0 ? (double)std::min(g_busyDone, g_busyTotal) / (double)g_busyTotal : 0.0);
    drawLogo(1380, 372, 130);
    char t[96]; if (g_busyTotal > 0) snprintf(t, sizeof t, "%s / %s  (%d%%)", sizeStr((long long)g_busyDone).c_str(), sizeStr((long long)g_busyTotal).c_str(), (int)(100.0 * g_busyDone / g_busyTotal)); else t[0] = 0;
    text(fS, 400, 625, t, MUTED); text(fS, 400, 660, L("Please keep the console on.", "لا تطفّي الجهاز."), MUTED);
}

static void drawUpdate() {
    header(L("Update available", "تحديث متوفر"));
    panel(260, 150, 1400, 800); frame(260, 150, 1400, 800, 4, WARN);
    text(fL, 310, 240, L("A new version is out", "فيه نسخة جديدة"), WARN);
    text(fM, 310, 310, std::string(L("Installed v", "المثبّتة v")) + GHOST_APP_VERSION + (g_mir ? "   >-   الجديدة v" : "   ->   new v") + g_upd.version + "   (" + sizeStr((long long)g_upd.size) + ")", TXT);
    std::string src = g_set.updateSource == "github" ? "GitHub" : g_set.updateSource == "custom" ? L("Custom URL", "رابط مخصص") : L("Ghost server", "سيرفر قوست");
    text(fS, 310, 356, std::string(L("Source: ", "المصدر: ")) + src + L("     A newer version is available. You can update now or ignore it.", "     فيه نسخة أحدث. تقدر تحدّث الحين أو تتجاهل."), MUTED);
    int y = 410; for (auto &l : wrap(fS, g_upd.notes, 1280)) { if (y > 600) break; text(fS, 310, y, l, TXT); y += 32; }
    if (g_busyTotal > 0 && g_screen == S_UPDATE && g_busyDone > 0) {
        gradBar(310, 650, 1280, 22, (double)std::min(g_busyDone, g_busyTotal) / (double)g_busyTotal);
        text(fS, 310, 705, sizeStr((long long)g_busyDone) + " / " + sizeStr((long long)g_busyTotal), MUTED);
    }
    y = 750; for (auto &l : wrap(fS, g_updMsg, 1280)) { text(fS, 310, y, l, g_updFailedStatus ? DANGER : OK); y += 32; }
    text(fM, 310, 900, L("X: download and verify     Circle: ignore     Triangle: change source", "X: تحميل وتحقق     دائرة: تجاهل     مثلث: تغيير المصدر"), ACCENT);
}

static bool g_dlgAi = false;   // show the AI YoungBoy avatar
static void drawDialog() {
    int keep = g_ox; g_ox = 0;
    rectA(0, 0, W, H, {0, 0, 0}, 150);
    rrect(260, 200, 1400, 680, CARD, 255, 16); panel(260, 200, 1400, 680); frame(260, 200, 1400, 680, 4, g_dlgColor);
    int tx = 310; if (g_dlgAi) { drawLogo(310, 250, 150); tx = 500; }
    text(fL, tx, 290, g_dlgTitle, g_dlgColor);
    int y = 350; for (auto &l : g_dlgLines) { if (y > 800) break; for (auto &w : wrap(fS, l, 1300 - (tx - 310))) { text(fS, tx, y, w, TXT); y += 34; if (y > 800) break; } }
    text(fM, 310, 850, g_dlgConfirm ? L("X: yes        Circle: no", "X: نعم        دائرة: لا") : "X: OK", ACCENT);
    g_ox = keep;
}

static void draw() {
    g_ox = 0; if (g_bg.size() == (size_t)W * H) memcpy(fbp(), g_bg.data(), g_bg.size() * 4); else { uint32_t bg = 0x80000000u | ((uint32_t)BG.r << 16) | ((uint32_t)BG.g << 8) | BG.b; std::fill(g_back.begin(), g_back.end(), bg); }
    switch (g_screen) {
        case S_LIST: drawList(); break;
        case S_DETAIL: drawDetail(); break;
        case S_SETUP: drawSetup(); break;
        case S_BUSY: drawBusy(); break;
        case S_UPDATE: drawUpdate(); break;
        case S_DIALOG: switch (g_prevScreen) { case S_LIST: drawList(); break; case S_DETAIL: drawDetail(); break; case S_SETUP: drawSetup(); break; default: break; } drawDialog(); break;
    }
}
static void present() { draw(); memcpy(scene->frameBuffers[scene->activeFrameBufferIdx], g_back.data(), g_back.size() * 4); scene->SubmitFlip(frameID); scene->FrameWait(frameID); scene->FrameBufferSwap(); frameID++; }

// ---------- sound (synthesised in code) ----------
enum Sfx { SFX_TICK, SFX_OK, SFX_BACK, SFX_ERR, SFX_DONE, SFX_WARN };
static int g_au = -1; static std::vector<int16_t> g_snd; static size_t g_sndPos = 0;
static void addTone(std::vector<int16_t> &v, double f0, double f1, int ms, double vol, int delayMs = 0) {
    size_t n = (size_t)(48 * ms), d = (size_t)(48 * delayMs); if (v.size() < d + n) v.resize(d + n, 0); double ph = 0;
    for (size_t i = 0; i < n; i++) {
        double t = (double)i / n, f = f0 + (f1 - f0) * t; ph += 2 * M_PI * f / 48000.0;
        double env = (1 - t) * (1 - t) * (i < 48 ? i / 48.0 : 1.0), sm = (sin(ph) + 0.35 * sin(2 * ph) + 0.12 * sin(3 * ph)) * env * vol * 8000;
        int o = v[d + i] + (int)sm; v[d + i] = (int16_t)(o > 30000 ? 30000 : o < -30000 ? -30000 : o);
    }
}
static void sfx(Sfx k) {
    if (g_au < 0) return; std::vector<int16_t> v;
    switch (k) {
        case SFX_TICK: addTone(v, 1500, 1100, 28, 0.55); break;
        case SFX_OK: addTone(v, 700, 900, 70, 0.8); addTone(v, 1050, 1400, 90, 0.7, 55); break;
        case SFX_BACK: addTone(v, 700, 420, 110, 0.8); break;
        case SFX_ERR: addTone(v, 220, 160, 170, 0.9); addTone(v, 190, 130, 220, 0.9, 150); break;
        case SFX_DONE: addTone(v, 523, 523, 110, 0.7); addTone(v, 659, 659, 110, 0.7, 90); addTone(v, 784, 784, 120, 0.7, 180); addTone(v, 1047, 1047, 330, 0.8, 270); break;
        case SFX_WARN: addTone(v, 520, 480, 120, 0.8); addTone(v, 520, 480, 140, 0.8, 140); break;
    }
    g_snd.swap(v); g_sndPos = 0;
}
static void audioInit() { sceAudioOutInit(); int h = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 256, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO); g_au = h >= 0 ? h : -1; }
static void audioPump(int grains) {   // blocks ~5.3 ms per grain, so it also paces the UI loop
    int16_t buf[512];
    for (int g = 0; g < grains; g++) {
        for (int i = 0; i < 256; i++) { int16_t sm = g_sndPos < g_snd.size() ? g_snd[g_sndPos++] : 0; buf[2 * i] = sm; buf[2 * i + 1] = sm; }
        sceAudioOutOutput(g_au, buf);
    }
    if (g_sndPos >= g_snd.size() && !g_snd.empty()) { g_snd.clear(); g_sndPos = 0; }
}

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
    if (pressed & dpad) sfx(SFX_TICK); if (pressed & ORBIS_PAD_BUTTON_CROSS) sfx(SFX_OK); if (pressed & ORBIS_PAD_BUTTON_CIRCLE) sfx(SFX_BACK);
    g_prevBtn = cur; return pressed;
}
static void pace() { if (g_au >= 0) audioPump(3); else sceKernelUsleep(16000); }

// ---------- modal helpers ----------
static void showDialog(const std::string &title, const std::vector<std::string> &lines, Color c, bool confirm, bool &answer) {
    Screen back = g_screen; g_prevScreen = back; g_screen = S_DIALOG; g_dlgTitle = title; g_dlgLines = lines; g_dlgColor = c; g_dlgConfirm = confirm; answer = false;
    sfx(c.r == DANGER.r && c.g == DANGER.g ? SFX_ERR : c.r == OK.r && c.g == OK.g ? SFX_DONE : c.r == WARN.r && c.g == WARN.g ? SFX_WARN : SFX_OK);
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

#ifndef GHOST_CATALOG_REPO
#define GHOST_CATALOG_REPO "tmesa-dev/ghost-library"
#endif
// GitHub mode: the list of mods is catalog.json, an asset of the release tagged "catalog"; the zip files are assets of the release tagged "mods".
static std::string errCode() { char t[40]; snprintf(t, sizeof t, "(code 0x%08X)", (unsigned)net::last_error()); return t; }
static bool ghMode() { return g_set.source != "server"; }
static gl::J g_catalog; static bool g_catOk = false;
static std::string catalogUrl() { return "https://github.com/" + (g_set.repo.empty() ? std::string(GHOST_CATALOG_REPO) : g_set.repo) + "/releases/download/catalog/catalog.json"; }
static bool fetchCatalog() {
    std::string body; int st = net::get(catalogUrl(), body, 6 * 1024 * 1024); if (st != 200) { g_status = st < 0 ? std::string(L("Cannot reach GitHub ", "ما أقدر أوصل لـ GitHub ")) + errCode() : std::string(L("GitHub answered ", "رد GitHub ")) + std::to_string(st); logLine("CATALOG FAIL " + g_status); return false; }
    gl::J j; if (!gl::json_parse(body, j) || j["mods"].t != gl::J::Arr) { g_status = L("The catalog is damaged", "ملف المودات تالف"); return false; }
    g_catalog = j; g_catOk = true; return true;
}
static bool loadMeta() {
    if (ghMode()) {
        if (!fetchCatalog()) return false;
        g_cats = {"all", "favorites", "installed"}; g_serverPolicy.roots = {g_set.game.folder};
        for (size_t i = 0; i < g_catalog["mods"].size(); i++) { std::string c = g_catalog["mods"].at(i)["category"].str(); if (!c.empty() && std::find(g_cats.begin(), g_cats.end(), c) == g_cats.end()) g_cats.push_back(c); }
        return true;
    }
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
    o.url = m["url"].str(); o.updated = m["updated"].str();
}

static bool loadMods() {
    g_installed = gl::registry_ids(registryPath());
    std::string cat = g_cats[g_catIdx];
    if (ghMode()) {
        if (!g_catOk && !fetchCatalog()) return false;
        g_mods.clear();
        for (size_t i = 0; i < g_catalog["mods"].size(); i++) {
            Mod m; parseMod(g_catalog["mods"].at(i), m);
            if (cat == "favorites" && !isFav(m.id)) continue;
            if (cat == "installed" && !isInstalled(m.id)) continue;
            if (cat != "all" && cat != "favorites" && cat != "installed" && m.category != cat) continue;
            if (g_typeIdx > 0 && m.type != kTypes[g_typeIdx]) continue;
            g_mods.push_back(m);
        }
        if (g_sortIdx == 3) std::sort(g_mods.begin(), g_mods.end(), [](const Mod &a, const Mod &b) { return a.name < b.name; });
        else std::sort(g_mods.begin(), g_mods.end(), [](const Mod &a, const Mod &b) { return a.updated != b.updated ? a.updated > b.updated : a.id > b.id; });
        g_sel = std::min(g_sel, std::max(0, (int)g_mods.size() - 1)); g_top = std::min(g_top, g_sel); g_status.clear(); return true;
    }
    std::string url = server() + "/mods?limit=200&sort=" + kSorts[g_sortIdx];
    if (cat != "all" && cat != "favorites" && cat != "installed") url += "&category=" + cat;
    if (g_typeIdx > 0) url += std::string("&type=") + kTypes[g_typeIdx];
    std::string body; int st = net::get(url, body, 8 * 1024 * 1024);
    gl::J j; if (st != 200 || !gl::json_parse(body, j) || j.t != gl::J::Arr) { g_status = st < 0 ? L("Cannot reach server", "السيرفر غير متصل") : std::string(L("Server error ", "خطأ من السيرفر ")) + std::to_string(st); return false; }
    g_mods.clear();
    for (size_t i = 0; i < j.size(); i++) {
        Mod m; parseMod(j.at(i), m);
        if (cat == "favorites" && !isFav(m.id)) continue;
        if (cat == "installed" && !isInstalled(m.id)) continue;
        g_mods.push_back(m);
    }
    g_sel = std::min(g_sel, std::max(0, (int)g_mods.size() - 1)); g_top = std::min(g_top, g_sel); g_status.clear(); return true;
}

static void refresh() { busy(L("Loading", "جاري التحميل"), L("Contacting server...", "الاتصال بالسيرفر...")); bool ok = loadMods(); g_screen = S_LIST; g_dirty = true; if (!ok) message(L("Server unreachable", "ما قدرت أتصل بالسيرفر"), {L("Could not load the library.", "تعذّر تحميل المكتبة."), g_status, L("Check your internet connection and try again.", "تأكد من اتصال الإنترنت وجرّب مرة ثانية.")}, DANGER); }

// ---------- AI YoungBoy: asks the Ghost server (which holds the Gemini key) why an install failed ----------
static std::string tailLog() { std::string t; gl::read_file(std::string(DATA_DIR) + "/ghost.log", t); if (t.size() > 1500) t.erase(0, t.size() - 1500); return t; }
static void askAi(const Mod &m, const std::string &err) {
    if (ghMode()) return;   // AI YoungBoy needs the Ghost server (it holds the Gemini key); not available when mods come straight from GitHub
    g_dlgAi = true; bool yes = confirmDlg(L("AI YoungBoy", "الذكاء الاصطناعي YoungBoy"), {L("Want help figuring out why it failed?", "تبي أساعدك تعرف ليش ما انثبّت؟"), L("Only the error and the app log are sent to your Ghost server.", "يتم إرسال الخطأ وسجل التطبيق فقط إلى سيرفر قوست.")}, GOLD); g_dlgAi = false;
    if (!yes) return;
    busy(L("AI YoungBoy", "YoungBoy"), L("Thinking...", "يفكّر..."));
    std::string body = "{\"mod\":\"" + gl::json_escape(m.name) + "\",\"version\":\"" + gl::json_escape(m.version) + "\",\"type\":\"" + gl::json_escape(m.type) + "\",\"error\":\"" + gl::json_escape(err) + "\",\"log\":\"" + gl::json_escape(tailLog()) +
                       "\",\"region\":\"" + g_set.game.region + "\",\"cusa\":\"" + gl::json_escape(g_set.game.cusa) + "\",\"gameVersion\":\"" + gl::json_escape(g_set.game.gameVersion) + "\",\"lang\":\"" + g_set.lang + "\"}";
    std::string resp; int st = net::post(server() + "/ai/help", body, resp, 64 * 1024); gl::J j; bool ok = st == 200 && gl::json_parse(resp, j) && !j["reply"].str().empty();
    g_screen = S_DETAIL;
    std::string reply = ok ? j["reply"].str() : st == 503 ? std::string(L("AI help is not set up on this server yet.", "مساعد الذكاء الاصطناعي غير مفعّل على السيرفر بعد.")) : st == 429 ? std::string(L("AI help is busy. Try again in a minute.", "المساعد مشغول. جرّب بعد دقيقة.")) : std::string(L("AI help could not answer right now.", "المساعد ما قدر يرد الحين."));
    std::vector<std::string> lines; size_t a = 0; while (a <= reply.size()) { size_t e = reply.find('\n', a); if (e == std::string::npos) e = reply.size(); lines.push_back(reply.substr(a, e - a)); a = e + 1; }
    g_dlgAi = true; message(L("AI YoungBoy says", "YoungBoy يقول"), lines, ok ? GOLD : WARN); g_dlgAi = false;
}

// ---------- install ----------
static void doInstall(bool force) {
    Mod m = g_cur; gl::Compat c = compatOf(m);
    if (c.level == gl::CompatBlock && !force) return;
    if (c.level != gl::CompatOk) {
        if (!confirmDlg(c.level == gl::CompatBlock ? L("INCOMPATIBLE MOD", "مود غير متوافق") : L("Compatibility warning", "تحذير توافق"), {c.message, L("Installing it can make GTA V crash or fail to start.", "تثبيته ممكن يخلي GTA V يكرّش أو ما يشتغل."), L("Install anyway?", "تثبّت رغم كذا؟")}, c.level == gl::CompatBlock ? DANGER : WARN)) return;
    }
    gl::Plan plan; std::string err;
    if (!gl::plan_from_manifest(g_detail, std::to_string(m.id), plan, err)) { message(L("Cannot install", "ما أقدر أثبّت"), {err}, DANGER); return; }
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
            int st = net::download(ghMode() ? m.url : server() + "/files/" + std::to_string(m.versionId), part, resume, [&](uint64_t d, uint64_t t) { busy(L("Downloading", "جاري التحميل"), m.name, d, t ? t : (uint64_t)m.size); return true; });
            if (st == 416 || (st == 200 && resume)) { remove(part.c_str()); continue; }
            if (st != 200 && st != 206) { message(L("Download failed", "فشل التحميل"), {st < 0 ? L("Connection lost. Press X on the mod again to resume.", "انقطع الاتصال. اضغط X على المود مرة ثانية للمتابعة.") : std::string(L("Server answered ", "رد السيرفر ")) + std::to_string(st)}, DANGER); g_screen = S_DETAIL; askAi(m, st < 0 ? std::string("connection lost during download") : "server answered " + std::to_string(st)); return; }
            break;
        }
        // 2. integrity
        busy(L("Verifying", "جاري التحقق"), "SHA-256...", 0, 1);
        if (!gl::sha256_file(part, sha, [&](uint64_t d, uint64_t t) { busy(L("Verifying", "جاري التحقق"), "SHA-256...", d, t); }) || sha != m.sha) {
            remove(part.c_str()); message(L("File is damaged", "الملف تالف"), {L("The downloaded file does not match the published SHA-256.", "الملف المحمّل ما يطابق SHA-256 المنشور."), L("It was deleted. Try again, or report the mod.", "انحذف. جرّب مرة ثانية أو بلّغ عن المود.")}, DANGER); g_screen = S_DETAIL; askAi(m, "downloaded file does not match the published SHA-256"); return;
        }
        rename(part.c_str(), zip.c_str());
    }
    // 3. install transactionally; replacing files needs explicit approval
    char stamp[32]; snprintf(stamp, sizeof stamp, "%llu", (unsigned long long)sceKernelGetProcessTime());
    std::string backup = std::string(DATA_DIR) + "/backups/" + std::to_string(m.id) + "_" + stamp;
    busy(L("Installing", "جاري التثبيت"), L("Checking paths and files...", "فحص المسارات والملفات..."));
    auto prog = [&](int d, int t) { busy(L("Installing", "جاري التثبيت"), L("Writing files...", "كتابة الملفات..."), (uint64_t)d, (uint64_t)t); };
    gl::InstallResult r = gl::install_zip(zip, plan, policy, "/", backup, false, nullptr, prog);
    if (!r.ok && r.error.rfind("Refusing to overwrite", 0) == 0) {
        if (!confirmDlg(L("Replace existing files?", "استبدال الملفات الموجودة؟"), {r.error, L("Your current files are backed up first and restored if anything fails.", "ملفاتك الحالية تنحفظ نسخة احتياطية أول، وترجع لو صار أي فشل.")}, WARN)) { g_screen = S_DETAIL; return; }
        busy(L("Installing", "جاري التثبيت"), L("Writing files...", "كتابة الملفات..."));
        r = gl::install_zip(zip, plan, policy, "/", backup, true, nullptr, prog);
    }
    g_screen = S_DETAIL;
    std::string logTxt; for (auto &l : r.log) logTxt += l + "; ";
    logLine((r.ok ? "INSTALL OK mod=" : "INSTALL FAIL mod=") + std::to_string(m.id) + " " + logTxt);
    if (!r.ok) { message(L("Install failed - nothing was changed", "فشل التثبيت - ما تغيّر شي"), {r.error, L("All files were restored to how they were.", "كل الملفات رجعت زي ما كانت.")}, DANGER); askAi(m, r.error); return; }
    std::vector<std::string> files; for (auto &s : plan.steps) files.push_back(s.target);
    gl::registry_record(registryPath(), std::to_string(m.id), m.version, files, plan.dlcName);
    g_installed = gl::registry_ids(registryPath());
    message(L("Installed", "تم التثبيت"), {m.name + " v" + m.version + L(" is ready.", " جاهز."), std::to_string(plan.steps.size()) + L(" file(s) written.", " ملف انكتب.") + (plan.dlcName.empty() ? std::string() : std::string(L(" dlclist.xml entry added.", " انضاف إدخال في dlclist.xml."))), std::string(L("A backup of anything replaced is in ", "نسخة احتياطية لأي شي انستبدل في ")) + backup}, OK);
}

static void openDetail() {
    if (g_mods.empty()) return;
    g_cur = g_mods[g_sel];
    if (ghMode()) {   // everything about the mod is already in the catalog
        for (size_t i = 0; i < g_catalog["mods"].size(); i++) if ((long)g_catalog["mods"].at(i)["id"].num() == g_cur.id) { g_detail = g_catalog["mods"].at(i); g_screen = S_DETAIL; g_dirty = true; return; }
        return;
    }
    busy(L("Loading", "جاري التحميل"), L("Fetching mod page...", "جلب صفحة المود..."));
    std::string body; int st = net::get(server() + "/mods/" + std::to_string(g_cur.id), body, 2 * 1024 * 1024);
    if (st != 200 || !gl::json_parse(body, g_detail)) { g_screen = S_LIST; message(L("Cannot open mod", "ما أقدر أفتح المود"), {st < 0 ? L("No connection to the server.", "ما فيه اتصال بالسيرفر.") : std::string(L("Server answered ", "رد السيرفر ")) + std::to_string(st)}, DANGER); return; }
    g_screen = S_DETAIL; g_dirty = true;
}

// ---------- setup ----------
static void saveSetup() {
    std::string folder = g_serverPolicy.roots.empty() ? g_set.game.folder : g_serverPolicy.roots[g_folderIdx % g_serverPolicy.roots.size()];
    g_set.game.folder = folder; g_set.game.done = true;
    if (!gl::settings_save(settingsPath(), g_set)) { message(L("Could not save", "ما انحفظ"), {std::string(L("Cannot write ", "ما أقدر أكتب ")) + settingsPath()}, DANGER); return; }
    g_screen = S_LIST; g_dirty = true;
}

static void setLang(const std::string &l) { g_set.lang = l; g_mir = l == "ar"; gl::settings_save(settingsPath(), g_set); g_dirty = true; }

static void cycleUpdateSource(int dir) {
    std::vector<std::string> opts = {"server", "github"}; if (!g_set.updateUrl.empty()) opts.push_back("custom");
    size_t i = 0; for (size_t k = 0; k < opts.size(); k++) if (opts[k] == g_set.updateSource) i = k;
    g_set.updateSource = opts[(i + opts.size() + dir) % opts.size()];
}

static void inputSetup(uint32_t b) {
    gl::GameSetup &g = g_set.game; std::string &cu = g.cusa;
    if (b & ORBIS_PAD_BUTTON_UP) g_setupRow = (g_setupRow + 6) % 7;
    if (b & ORBIS_PAD_BUTTON_DOWN) g_setupRow = (g_setupRow + 1) % 7;
    int dir = (b & ORBIS_PAD_BUTTON_RIGHT) ? 1 : (b & ORBIS_PAD_BUTTON_LEFT) ? -1 : 0;
    if (g_setupRow == 0 && dir) g.region = g.region == "US" ? "EU" : "US";
    if (g_setupRow == 1) {
        if (dir) { char &ch = cu[4 + g_cusaPos]; ch = (char)('0' + ((ch - '0') + dir + 10) % 10); }
        if (b & ORBIS_PAD_BUTTON_CROSS) g_cusaPos = (g_cusaPos + 1) % 5;
    }
    if (g_setupRow == 2 && dir) {   // 1.00 .. 1.99 in steps of 0.01 (hold the D-pad to run through them)
        int v = atoi(g.gameVersion.c_str()) * 100 + (g.gameVersion.find('.') == std::string::npos ? 0 : atoi(g.gameVersion.c_str() + g.gameVersion.find('.') + 1));
        v += dir; if (v < 100) v = 199; if (v > 199) v = 100; char t[16]; snprintf(t, sizeof t, "%d.%02d", v / 100, v % 100); g.gameVersion = t;
    }
    if (g_setupRow == 3 && dir && !g_serverPolicy.roots.empty()) g_folderIdx = (g_folderIdx + (int)g_serverPolicy.roots.size() + dir) % (int)g_serverPolicy.roots.size();
    if (g_setupRow == 4 && dir) cycleUpdateSource(dir);
    if (g_setupRow == 5 && (dir || (b & ORBIS_PAD_BUTTON_CROSS))) setLang(g_mir ? "en" : "ar");
    if ((b & ORBIS_PAD_BUTTON_CROSS) && g_setupRow == 6) saveSetup();
    if ((b & ORBIS_PAD_BUTTON_CIRCLE) && g.done) { g_screen = S_LIST; }
}

static void sbActivate(const SbItem &e) {
    if (e.kind == 0) { g_catIdx = e.idx; g_sel = g_top = 0; g_focus = 0; refresh(); }
    else if (e.kind == 1) { g_typeIdx = (g_typeIdx + 1) % 5; g_sel = g_top = 0; refresh(); }
    else if (e.kind == 2) { g_sortIdx = ghMode() ? (g_sortIdx == 3 ? 0 : 3) : (g_sortIdx + 1) % 5; g_sel = g_top = 0; refresh(); }
    else if (e.kind == 5) { g_catOk = false; refresh(); }
    else if (e.kind == 3) { g_screen = S_SETUP; g_focus = 0; }
    else setLang(g_mir ? "en" : "ar");
}

static void inputList(uint32_t b) {
    int n = (int)g_mods.size();
    if (g_focus == 1) {   // menu: Up/Down choose, X select, Circle / Triangle close
        std::vector<SbItem> it = sbItems(); int m = (int)it.size();
        if (b & ORBIS_PAD_BUTTON_DOWN) g_sbSel = (g_sbSel + 1) % m;
        if (b & ORBIS_PAD_BUTTON_UP) g_sbSel = (g_sbSel + m - 1) % m;
        if (b & (ORBIS_PAD_BUTTON_CIRCLE | ORBIS_PAD_BUTTON_TRIANGLE | ORBIS_PAD_BUTTON_LEFT)) g_focus = 0;
        if ((b & ORBIS_PAD_BUTTON_CROSS) && g_sbSel < m) sbActivate(it[g_sbSel]);
        return;
    }
    // list: Up/Down choose, X open, Triangle menu, Square favorite   (that is all)
    if (b & (ORBIS_PAD_BUTTON_TRIANGLE | ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_OPTIONS)) { g_focus = 1; g_sbSel = g_catIdx; }
    if ((b & ORBIS_PAD_BUTTON_DOWN) && g_sel + 1 < n) g_sel++;
    if ((b & ORBIS_PAD_BUTTON_UP) && g_sel > 0) g_sel--;
    if (g_sel < g_top) g_top = g_sel; if (g_sel >= g_top + 9) g_top = g_sel - 8;
    if ((b & ORBIS_PAD_BUTTON_SQUARE) && n) { toggleFav(g_mods[g_sel].id); if (g_cats[g_catIdx] == "favorites") loadMods(); }
    if ((b & ORBIS_PAD_BUTTON_CROSS) && n) openDetail();
}

static void inputDetail(uint32_t b) {
    if (b & ORBIS_PAD_BUTTON_CIRCLE) g_screen = S_LIST;
    if (b & ORBIS_PAD_BUTTON_SQUARE) toggleFav(g_cur.id);
    gl::Compat c = compatOf(g_cur);
    if ((b & ORBIS_PAD_BUTTON_CROSS) && c.level != gl::CompatBlock) doInstall(false);
    if ((b & ORBIS_PAD_BUTTON_TRIANGLE) && c.level == gl::CompatBlock) doInstall(true);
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
    std::string dir = "/data/pkg"; gl::mkdir_p(dir);   // created if it does not exist
    std::string file = dir + "/" + g_upd.file, part = file + ".part", sha;
    g_updFailedStatus = false; g_updMsg.clear();
    if (!(gl::file_exists(file) && gl::sha256_file(file, sha) && sha == g_upd.sha256)) {
        remove(file.c_str());
        std::string base = gl::update_base_url(g_set, GHOST_UPDATE_REPO);
        for (int attempt = 0; attempt < 2; attempt++) {
            struct stat s; uint64_t resume = (attempt == 0 && stat(part.c_str(), &s) == 0) ? (uint64_t)s.st_size : 0;
            int st = net::download(base + g_upd.file, part, resume, [&](uint64_t d, uint64_t t) { g_busyDone = d; g_busyTotal = t ? t : g_upd.size; present(); return true; });
            if (st == 416 || (st == 200 && resume)) { remove(part.c_str()); continue; }
            if (st != 200 && st != 206) { g_updFailedStatus = true; g_updMsg = st < 0 ? L("Connection lost. Press X to resume.", "انقطع الاتصال. اضغط X للمتابعة.") : std::string(L("Server answered ", "رد السيرفر ")) + std::to_string(st); return; }
            break;
        }
        g_updMsg = L("Verifying...", "جاري التحقق..."); present();
        if (!gl::sha256_file(part, sha) || sha != g_upd.sha256) { remove(part.c_str()); g_updFailedStatus = true; g_updMsg = L("The download does not match the published SHA-256 and was deleted. Press X to try again.", "التحميل ما يطابق SHA-256 المنشور وانحذف. اضغط X وجرّب مرة ثانية."); return; }
        rename(part.c_str(), file.c_str());
    }
    g_busyDone = g_busyTotal = 0;
    g_updMsg = std::string(L("Download complete. Install the update from /data/pkg, then delete the old version.", "تم التحميل. ثبّت التحديث من مجلد /data/pkg واحذف النسخة القديمة.")) + "  (" + g_upd.file + ")";
}

// Offers the update: X downloads and verifies it, Circle ignores it (asked again at the next launch).
static void forcedUpdate(const gl::UpdateInfo &u) {
    g_upd = u; g_updMsg.clear(); g_busyDone = g_busyTotal = 0; g_screen = S_UPDATE; logLine("UPDATE OFFERED " + u.version);
    int dirty = 2;
    for (;;) {
        uint32_t b = poll();
        if (b & ORBIS_PAD_BUTTON_CIRCLE) { logLine("UPDATE IGNORED " + g_upd.version); g_screen = S_LIST; g_dirty = true; return; }   // the user may skip it; the offer comes back next launch
        if (b & ORBIS_PAD_BUTTON_CROSS) { downloadUpdate(); dirty = 2; }
        if (b & ORBIS_PAD_BUTTON_TRIANGLE) {
            cycleUpdateSource(1); gl::settings_save(settingsPath(), g_set);
            g_updMsg = L("Checking...", "جاري الفحص..."); present(); bool failed = false; gl::UpdateInfo nu;
            if (fetchUpdate(nu, failed)) { g_upd = nu; g_updMsg.clear(); g_updFailedStatus = false; }
            else if (failed) { g_updFailedStatus = true; g_updMsg = L("Cannot reach this source. Triangle: try another source.", "ما أقدر أوصل لهذا المصدر. مثلث: جرّب مصدر ثاني."); }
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
    if (!scene->InitFont(&fS.lat, FONT_LAT, 26) || !scene->InitFont(&fM.lat, FONT_LAT, 32) || !scene->InitFont(&fL.lat, FONT_LAT_B, 52)) for (;;) {}
    if (!scene->InitFont(&fS.ara, FONT_ARA, 26) || !scene->InitFont(&fM.ara, FONT_ARA, 32) || !scene->InitFont(&fL.ara, FONT_ARA_B, 52)) { fS.ara = fM.ara = fL.ara = nullptr; }   // no Arabic font file => Arabic letters simply do not draw; English still works
    initGamma(); buildBg(); loadLogo(); audioInit();
    padInit();
    mkdir(DATA_DIR, 0777);
    if (!gl::settings_load(settingsPath(), g_set)) { g_set.server = GHOST_DEFAULT_SERVER; gl::settings_save(settingsPath(), g_set); }
    if (g_set.server.empty()) g_set.server = GHOST_DEFAULT_SERVER;
    if (ghMode() && g_set.updateSource == "server") g_set.updateSource = "github";   // no Ghost server in GitHub mode
    g_mir = g_set.lang == "ar";

    busy(L("Ghost Library", "قوست لايبرري"), L("Starting network...", "تشغيل الشبكة..."));
    bool netOk = net::init();
    busy(L("Ghost Library", "قوست لايبرري"), L("Contacting server...", "الاتصال بالسيرفر..."));
    bool metaOk = netOk && loadMeta();
    if (metaOk) loadMods();
    if (!metaOk) g_serverPolicy.roots = {g_set.game.folder};
    for (size_t i = 0; i < g_serverPolicy.roots.size(); i++) if (g_serverPolicy.roots[i] == g_set.game.folder) g_folderIdx = (int)i;
    g_screen = g_set.game.done ? S_LIST : S_SETUP; g_dirty = true;
    if (netOk) { gl::UpdateInfo u; bool failed = false; if (fetchUpdate(u, failed)) forcedUpdate(u); }   // newer version => cannot continue; unreachable source => carry on
    if (!metaOk) message(L("Server unreachable", "ما قدرت أتصل بالسيرفر"), {netOk ? std::string(L("Could not connect.", "ما قدرت أتصل.")) + " " + g_status : std::string(L("Network could not start.", "الشبكة ما اشتغلت.")), L("Check your internet connection, then restart the app.", "تأكد من اتصال الإنترنت وبعدها أعد تشغيل التطبيق.")}, DANGER);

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
