// Desktop preview of the PS4 text engine: shapes + reorders + blends exactly like main.cpp and writes a PPM. Not part of the PKG.
// Build/run: ps4/preview.sh   (needs libfreetype-dev)
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <string>
#include <vector>
#include "../ghost_library/ghost_library/core.h"
static const int W = 1200, H = 520;
static std::vector<uint32_t> fbuf(W * H, 0xFF0D0D13);
struct Font { FT_Face lat, ara; };
static bool g_mir = false;
static FT_Face faceFor(const Font &f, char32_t c) {
    bool arab = c >= 0x0600 && c <= 0xFEFF && !(c >= 0x2000 && c < 0x2100);
    FT_Face a = arab ? f.ara : f.lat, b = arab ? f.lat : f.ara;
    if (a && FT_Get_Char_Index(a, (FT_ULong)c)) return a; if (b && FT_Get_Char_Index(b, (FT_ULong)c)) return b; return nullptr;
}
static int twv(const Font &f, const std::u32string &v) { long w = 0; for (char32_t c : v) { FT_Face fc = faceFor(f, c); if (fc && !FT_Load_Char(fc, c, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP)) w += fc->glyph->advance.x; } return (int)(w >> 6); }
static uint8_t gam[256];
static void text(const Font &f, int x, int base, const std::string &s, int cr, int cg, int cb) {
    std::u32string v = gl::bidi_visual(gl::utf8_decode(s), g_mir); int x0 = g_mir ? W - x - twv(f, v) : x; long pen = (long)x0 << 6;
    for (char32_t ch : v) {
        FT_Face fc = faceFor(f, ch); if (!fc || FT_Load_Char(fc, ch, FT_LOAD_RENDER | FT_LOAD_NO_HINTING)) continue;
        FT_GlyphSlot g = fc->glyph; FT_Bitmap &bm = g->bitmap; int gx = (int)(pen >> 6) + g->bitmap_left, gy = base - g->bitmap_top;
        for (unsigned r = 0; r < bm.rows; r++) for (unsigned q = 0; q < bm.width; q++) {
            int a = gam[bm.buffer[r * bm.pitch + q]]; int px = gx + q, py = gy + r; if (!a || px < 0 || px >= W || py < 0 || py >= H) continue;
            uint32_t o = fbuf[py * W + px]; int dr = (o >> 16) & 255, dg = (o >> 8) & 255, db = o & 255;
            dr += (cr - dr) * a / 255; dg += (cg - dg) * a / 255; db += (cb - db) * a / 255; fbuf[py * W + px] = 0xFF000000u | (dr << 16) | (dg << 8) | db;
        }
        pen += g->advance.x;
    }
}
int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "fonts"; FT_Library lib; FT_Init_FreeType(&lib);
    for (int i = 0; i < 256; i++) { double a = i / 255.0; gam[i] = (uint8_t)(255.0 * (a * (2.0 - a) * 0.35 + a * 0.65) + 0.5); }
    auto mk = [&](const char *lat, const char *ara, int px) { Font f; FT_New_Face(lib, (std::string(dir) + "/" + lat).c_str(), 0, &f.lat); FT_Set_Pixel_Sizes(f.lat, 0, px); FT_New_Face(lib, (std::string(dir) + "/" + ara).c_str(), 0, &f.ara); FT_Set_Pixel_Sizes(f.ara, 0, px); return f; };
    Font S = mk("NotoSans-Regular.ttf", "NotoSansArabic-Regular.ttf", 26), M = mk("NotoSans-Regular.ttf", "NotoSansArabic-Regular.ttf", 32), Lg = mk("NotoSans-Bold.ttf", "NotoSansArabic-Bold.ttf", 52);
    text(Lg, 60, 70, "GHOST LIBRARY - Car Pack v2", 236, 236, 246);
    text(M, 60, 130, "Pack: Sultan RS + Banshee (DLC)  1,250 dl  4.5 *", 124, 92, 255);
    text(S, 60, 175, "The quick brown fox jumps over the lazy dog 0123456789", 142, 142, 168);
    g_mir = true;
    text(Lg, 60, 270, "قوست لايبرري", 236, 236, 246);
    text(M, 60, 330, "الإعداد الأول: نسخة اللعبة (المنطقة)", 124, 92, 255);
    text(S, 60, 380, "المود غير متوافق. مصنوع لتحديث اللعبة 1.27 وعندك 1.28 - ممكن يسبب كراش. پچگژ", 142, 142, 168);
    text(S, 60, 430, "بواسطة Ghost Team   الإصدار v1.3.0   1,250 تحميل   لا تطفّي الجهاز.", 236, 236, 246);
    text(S, 60, 480, "فوق/تحت: اختيار    X: فتح    L1/R1: القسم    R3: English", 142, 142, 168);
    FILE *o = fopen(argc > 2 ? argv[2] : "preview.ppm", "wb"); fprintf(o, "P6\n%d %d\n255\n", W, H);
    for (uint32_t p : fbuf) { fputc((p >> 16) & 255, o); fputc((p >> 8) & 255, o); fputc(p & 255, o); } fclose(o); return 0;
}
