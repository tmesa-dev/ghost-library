// Desktop preview of the real PS4 screens: compiles main.cpp against stand-in headers and writes PPM frames. Preview only (not in the PKG).
#include <string>
std::string g_assetBase;
#define main ps4_main
#include "../ghost_library/ghost_library/main.cpp"
#undef main
namespace net { bool init() { return true; } int get(const std::string &, std::string &, uint64_t) { return -1; } int post(const std::string &, const std::string &, std::string &, uint64_t) { return -1; }
                int download(const std::string &, const std::string &, uint64_t, const std::function<bool(uint64_t, uint64_t)> &) { return -1; } }
static void dump(const char *name) {
    draw(); std::string p = std::string(g_assetBase) + "/../out_" + name + ".ppm"; FILE *o = fopen(p.c_str(), "wb"); fprintf(o, "P6\n%d %d\n255\n", W, H);
    for (uint32_t px : scene->fb) { fputc((px >> 16) & 255, o); fputc((px >> 8) & 255, o); fputc(px & 255, o); } fclose(o);
}
static Mod mk(long id, const char *n, const char *t, const char *pub, long dl, double rt, long long sz, const char *desc) {
    Mod m; m.id = id; m.name = n; m.type = t; m.publisher = pub; m.version = "1.2"; m.downloads = dl; m.rating = rt; m.ratingCount = 7; m.size = sz; m.region = "US"; m.gameVersion = "1.27"; m.cusa = {"CUSA00419"}; m.desc = desc; m.category = "vehicles"; return m;
}
int main(int argc, char **argv) {
    g_assetBase = argc > 1 ? argv[1] : "."; scene = new Scene2D(W, H, 4);
    FONT_LAT = (new std::string("/app0/NotoSans-Regular.ttf"))->c_str();
    scene->InitFont(&fS.lat, "/app0/NotoSans-Regular.ttf", 26); scene->InitFont(&fM.lat, "/app0/NotoSans-Regular.ttf", 32); scene->InitFont(&fL.lat, "/app0/NotoSans-Bold.ttf", 52);
    scene->InitFont(&fS.ara, "/app0/NotoSansArabic-Regular.ttf", 26); scene->InitFont(&fM.ara, "/app0/NotoSansArabic-Regular.ttf", 32); scene->InitFont(&fL.ara, "/app0/NotoSansArabic-Bold.ttf", 52);
    initGamma(); buildBg();
    { FILE *f = fopen((g_assetBase + "/logo.raw").c_str(), "rb"); if (f) { g_logo.resize(128 * 128 * 3); fread(g_logo.data(), 1, g_logo.size(), f); fclose(f); } }
    g_set.game.done = true; g_set.game.region = "US"; g_set.game.cusa = "CUSA00419"; g_set.game.gameVersion = "1.27"; g_set.game.folder = "/data/orbx/gta";
    g_cats = {"all", "favorites", "installed", "vehicles", "weapons", "maps", "menus", "scripts", "skins"};
    g_mods = {mk(1, "Sultan RS Drift Pack", "addon", "Ghost Team", 1250, 4.5, 38 << 20, "Adds 12 drift-tuned cars with realistic handling and custom sounds. Install as DLC add-on. Works offline only."),
              mk(2, "Real Weapons Replace", "replace", "Abu Khalid", 830, 4.1, 12 << 20, "Replaces the default weapon models with realistic ones."), mk(3, "Ghost Mod Menu", "menu", "Ghost Team", 9120, 4.9, 3 << 20, "A clean mod menu."),
              mk(4, "Los Santos Revival Map", "normal", "Nawaf", 410, 3.8, 210 << 20, "Big map overhaul."), mk(5, "سيارات خليجية", "addon", "المطور", 77, 4.2, 64 << 20, "حزمة سيارات خليجية بجودة عالية، تتثبت كإضافة DLC.")};
    g_installed = {"2"}; g_set.favorites = {3};
    g_set.lang = "en"; g_mir = false; g_screen = S_LIST; g_focus = 0; dump("list_en");
    g_focus = 1; g_sbSel = 3; dump("list_en_menu"); g_focus = 0;
    g_set.lang = "ar"; g_mir = true; g_sel = 4; dump("list_ar"); g_focus = 1; g_sbSel = 5; dump("list_ar_menu"); g_focus = 0; g_sel = 0;
    gl::json_parse("{\"installNotes\":\"Drops the add-on folder into the game and adds one dlclist.xml entry.\",\"manifest\":{\"Files\":[{\"Target\":\"/data/orbx/gta/dlcpacks/sultan/\"}],\"DlcName\":\"sultan_rs\"}}", g_detail); g_cur = g_mods[0];
    g_screen = S_DETAIL; dump("detail_ar"); g_set.lang = "en"; g_mir = false; dump("detail_en");
    g_screen = S_SETUP; g_serverPolicy.roots = {"/data/orbx/gta"}; g_setupRow = 5; dump("setup_en");
    g_screen = S_BUSY; g_busyTitle = "Downloading"; g_busyStage = "Sultan RS Drift Pack"; g_busyDone = 17 << 20; g_busyTotal = 38 << 20; dump("busy_en");
    g_screen = S_LIST; g_prevScreen = S_LIST; g_screen = S_DIALOG; g_dlgTitle = "AI YoungBoy says"; g_dlgLines = {"1. Check that your CUSA number matches the mod.", "2. Free at least 200 MB.", "3. Press X on the mod again to resume the download."}; g_dlgColor = GOLD; g_dlgConfirm = false; g_dlgAi = true; dump("dialog_en");
    g_set.lang = "ar"; g_mir = true; g_dlgTitle = "YoungBoy يقول"; g_dlgLines = {"1. تأكد أن رقم CUSA يطابق المود.", "2. فاضي على الأقل 200 ميغا.", "3. اضغط X على المود مرة ثانية للمتابعة."}; dump("dialog_ar");
    return 0;
}
