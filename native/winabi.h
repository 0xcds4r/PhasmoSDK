// SysV -> Microsoft x64 call shims (see winabi.S).
#pragma once

#include <stdint.h>

uint64_t win_call0(void *fn);
uint64_t win_call1(void *fn, uint64_t a);
uint64_t win_call2(void *fn, uint64_t a, uint64_t b);
uint64_t win_call3(void *fn, uint64_t a, uint64_t b, uint64_t c);
uint64_t win_call4(void *fn, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
