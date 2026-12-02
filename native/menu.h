// In-game menu drawn into the layer's canvas. F8 toggles it.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void menu_set_objects(unsigned long long player, unsigned long long ghost);
// The Unity metadata is only touched once a level is loaded: resolving it while
// the lobby is still streaming kills this build.
void menu_allow(int allow);
void menu_set_journal(int open);
void menu_update(int screen_w, int screen_h);
int menu_open(void);
int menu_esp(void);

// Draws the panel and the cursor into the canvas; returns its rectangle.
int menu_rasterize(int screen_w, int screen_h, int *out_x, int *out_y, int *out_w,
                   int *out_h);

#ifdef __cplusplus
}
#endif
