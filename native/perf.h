// CPU scheduling tweaks applied from inside the game process.
//
// The layer is loaded into the game, so it can raise the game's scheduling
// priority without touching any file in the game folder: the whole process gets a
// negative nice value and the presenting (render) thread is moved to a low
// real-time class, which removes most of the frame-time jitter.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Once per process: affinity, nice level. Safe to call repeatedly.
void perf_apply_process(void);

// Once per thread: real-time scheduling for the presenting thread.
void perf_apply_thread(void);

#ifdef __cplusplus
}
#endif
