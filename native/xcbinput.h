// Absolute pointer position from XCB (Linux). Only used while the journal is
// open, when the pointer is free, so the drawn cursor matches the real one.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
int xcbinput_init(void);
int xcbinput_cursor(int screen_width, int screen_height, int *x, int *y);
#ifdef __cplusplus
}
#endif
