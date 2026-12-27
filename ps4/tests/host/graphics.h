// Host stand-in for the toolchain's graphics.h (preview only)
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <ft2build.h>
#include FT_FREETYPE_H
struct Color { uint8_t r, g, b; };
extern std::string g_assetBase;
class Scene2D {
public:
    int width, height; FT_Library ftLib; std::vector<uint32_t> fb; uint32_t *fbp; char **frameBuffers; int activeFrameBufferIdx = 0;
    Scene2D(int w, int h, int) : width(w), height(h) { fb.assign((size_t)w * h, 0); fbp = fb.data(); frameBuffers = (char **)&fbp; FT_Init_FreeType(&ftLib); }
    bool Init(size_t, int) { return true; }
    void FrameBufferFill(Color c) { for (auto &p : fb) p = 0x80000000u | (c.r << 16) | (c.g << 8) | c.b; }
    void DrawRectangle(int x, int y, int w, int h, Color c) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) fb[(size_t)j * width + i] = 0x80000000u | (c.r << 16) | (c.g << 8) | c.b; }
    bool InitFont(FT_Face *f, const char *path, int sz) { std::string p = path; if (p.rfind("/app0/", 0) == 0) p = g_assetBase + p.substr(5); if (FT_New_Face(ftLib, p.c_str(), 0, f)) return false; FT_Set_Pixel_Sizes(*f, 0, sz); return true; }
    void SubmitFlip(int) {} void FrameWait(int) {} void FrameBufferSwap() {}
};
