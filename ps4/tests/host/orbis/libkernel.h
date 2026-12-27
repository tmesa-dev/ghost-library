#pragma once
#include <stdint.h>
#define ORBIS_KERNEL_PRIO_FIFO_LOWEST 0
inline int sceKernelUsleep(unsigned) { return 0; } inline uint64_t sceKernelGetProcessTime() { return 0; }
