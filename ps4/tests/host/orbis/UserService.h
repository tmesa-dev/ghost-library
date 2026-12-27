#pragma once
struct OrbisUserServiceInitializeParams { int priority; };
inline int sceUserServiceInitialize(OrbisUserServiceInitializeParams *) { return 0; } inline int sceUserServiceGetInitialUser(int *) { return 0; }
