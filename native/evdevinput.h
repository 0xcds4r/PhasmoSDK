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

// Register a key code for edge detection and consume its rising edge.
void evdevinput_watch(int code);
int evdevinput_take(int code);

// Accumulated relative mouse motion and the left-button edge.
void evdevinput_take_mouse(int *dx, int *dy, int *clicked);

#ifdef __cplusplus
}
#endif
