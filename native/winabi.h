// SysV -> Microsoft x64 call shims (see winabi.S).
#pragma once

#include <stdint.h>

uint64_t win_call0(void *fn);
uint64_t win_call1(void *fn, uint64_t a);
uint64_t win_call2(void *fn, uint64_t a, uint64_t b);
uint64_t win_call3(void *fn, uint64_t a, uint64_t b, uint64_t c);
uint64_t win_call4(void *fn, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
uint64_t win_call6(void *fn, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e,
                   uint64_t f);

// Entry thunk for a thread created with kernel32!CreateThread.
uintptr_t win_thread_entry(void);

// SysV function the thunk calls; set before creating the thread.
extern void *win_thread_target;
