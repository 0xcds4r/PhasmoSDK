// XCB cursor/click input. Safe from any thread and never touches the game: it
// is only used while the journal is open, when the game itself releases the
// pointer.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int xcbinput_init(void);
int xcbinput_left_clicked(void);
int xcbinput_cursor(int screen_width, int screen_height, int *x, int *y);

#ifdef __cplusplus
}
#endif
