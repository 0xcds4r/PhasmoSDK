// Crash reporter for the Vulkan layer.
//
// Linux-level signals (the ones Wine passes through when the emulated process
// faults) are logged with the faulting thread, the fault address, the register
// state, a backtrace and the "phase" the layer was in at that moment. After the
// dump the previous handler (Wine's) is chained so its own crash dump still
// happens.
#pragma once

// Installs the handlers. Idempotent; also runs from a library constructor.
void crash_install(void);

// Records what the calling thread is doing. A plain store, safe to call from
// anywhere, including from inside signal handlers.
void crash_set_phase(const char *phase);

// Last phase recorded by any thread (fallback for threads that never set one).
extern volatile const char *g_crash_phase;
