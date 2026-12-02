// Runs the menu input on the game's main thread.
//
// Unity's Input/Cursor APIs may only be called from the thread that owns the
// input state; every attempt from the presenting thread or a worker crashed the
// game. The proven approach (used by the Windows plugin) is a window timer: the
// window procedure is subclassed once a contract is loaded and WM_TIMER drives
// the polling on the main thread.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Installs the subclass and the timer (idempotent). Returns 1 on success.
int menuinput_enable(void);

int menuinput_f8_pressed(void);
int menuinput_clicked(void);

// Cursor in the game's screen space and the client size.
int menuinput_cursor(int screen_width, int screen_height, int *x, int *y);

#ifdef __cplusplus
}
#endif
