// Calls into the game's il2cpp runtime from the layer.
#pragma once

// Creates a Windows thread (kernel32!CreateThread) that attaches to il2cpp and
// projects the target object every 100 ms. Must be called from a thread Wine
// created (the presenting thread), because CreateThread needs a TEB.
void bridge_start(void);

// Object (component) whose world/screen position should be tracked.
void bridge_set_target(unsigned long long object);

int bridge_visible(void);
void bridge_get_screen(float *screen_x, float *screen_y, float *world);
