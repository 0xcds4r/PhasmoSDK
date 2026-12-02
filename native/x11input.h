// X11 side of the menu input: F8 and the left button. Unity's own Input API is
// used for the cursor position (see bridge_menu_poll), but key presses do not
// reach it reliably when polled from the present thread, while XQueryKeymap
// reads the global key state directly.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int x11input_init(void);
int x11input_f8_pressed(void);
int x11input_left_clicked(void);

// Cursor in the game's screen space: the X pointer is mapped from the root
// window to `screen_width` x `screen_height` (the game runs fullscreen).
int x11input_cursor(int screen_width, int screen_height, int *x, int *y);

#ifdef __cplusplus
}
#endif
