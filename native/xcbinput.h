// XCB input for the menu.
//
// Unity's own Input/Cursor APIs cannot be called from this layer at all: the
// presenting thread, an attached worker and a subsetted window procedure each
// crash the game (verified). XCB is thread-safe and works outside the process,
// which makes it the only way to read the pointer and clicks. It is used while
// the journal is open, when the game itself releases the cursor.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int xcbinput_init(void);
int xcbinput_f8_pressed(void);
int xcbinput_left_clicked(void);
int xcbinput_cursor(int screen_width, int screen_height, int *x, int *y);

#ifdef __cplusplus
}
#endif
