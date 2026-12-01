// Calls into the game's il2cpp runtime from the layer.
#pragma once

// Call from the presenting thread (a Wine thread with a TEB). The first call
// attaches the thread and resolves everything; later calls project the target.
void bridge_poll(void);

void bridge_set_target(unsigned long long object);
int bridge_visible(void);
void bridge_get_screen(float *screen_x, float *screen_y, float *world);
