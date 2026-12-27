#pragma once
#include <stdint.h>
enum OrbisAudioOutPort { ORBIS_AUDIO_OUT_PORT_TYPE_MAIN = 0 };
enum { ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO = 1 };
#define ORBIS_USER_SERVICE_USER_ID_SYSTEM 0xFF
inline int sceAudioOutInit() { return 0; }
inline int sceAudioOutOpen(int, int, int, unsigned, unsigned, unsigned) { return -1; }
inline int sceAudioOutOutput(int, const void *) { return 0; }
