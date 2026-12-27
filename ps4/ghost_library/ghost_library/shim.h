// Force-included for the PS4 build: the OpenOrbis libc++ headers use nanosleep() but libc's time.h doesn't declare it.
#pragma once
#ifdef __cplusplus
#include <time.h>
extern "C" int nanosleep(const struct timespec *, struct timespec *);
#endif
