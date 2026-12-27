#pragma once
#include <stdint.h>
enum { ORBIS_PAD_BUTTON_UP = 1, ORBIS_PAD_BUTTON_DOWN = 2, ORBIS_PAD_BUTTON_LEFT = 4, ORBIS_PAD_BUTTON_RIGHT = 8, ORBIS_PAD_BUTTON_CROSS = 16, ORBIS_PAD_BUTTON_CIRCLE = 32, ORBIS_PAD_BUTTON_SQUARE = 64,
       ORBIS_PAD_BUTTON_TRIANGLE = 128, ORBIS_PAD_BUTTON_L1 = 256, ORBIS_PAD_BUTTON_R1 = 512, ORBIS_PAD_BUTTON_R2 = 1024, ORBIS_PAD_BUTTON_L3 = 2048, ORBIS_PAD_BUTTON_R3 = 4096, ORBIS_PAD_BUTTON_OPTIONS = 8192 };
struct OrbisPadData { uint32_t buttons; };
inline int scePadInit() { return 0; } inline int scePadOpen(int, int, int, void *) { return -1; } inline int scePadReadState(int, OrbisPadData *) { return -1; }
