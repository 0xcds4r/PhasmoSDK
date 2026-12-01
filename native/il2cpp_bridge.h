// Calls into the game's il2cpp runtime from the layer.
#pragma once

// Resolves GameAssembly.dll, its il2cpp exports and the Unity classes needed
// to turn a ghost object into a screen position. Returns 1 on success.
int bridge_init(void);
int bridge_ready(void);

// True when the ghost object is valid and projected; world may be NULL.
int bridge_ghost_screen(void *ghost, float *screen_x, float *screen_y, float *world);
