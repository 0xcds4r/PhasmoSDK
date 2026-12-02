// Linux evdev input for the menu.
//
// Reading /dev/input/event* gives the physical keyboard and mouse globally,
// regardless of pointer grabs or focus, and without touching the game process.
// It is thread-safe, needs no display server and survives Wine's pointer lock,
// which is why it replaced every Win32/X11 attempt.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int evdevinput_init(void);

// Rising edge of F8, consumed by the caller.
int evdevinput_f8_pressed(void);

// Accumulated relative mouse motion and the left-button edge.
void evdevinput_take_mouse(int *dx, int *dy, int *clicked);

#ifdef __cplusplus
}
#endif
