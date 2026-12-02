// Calls into the game's il2cpp runtime from the layer.
#pragma once

// Call from the presenting thread (a Wine thread with a TEB). The first call
// attaches the thread and resolves everything; later calls project the target.
void bridge_poll(void);

void bridge_set_target(unsigned long long object);

// Scans for Camera objects and picks the one that projects the ghost on screen.
int bridge_find_camera(float screen_width, float screen_height);

// Camera object to project with (the player's), instead of Camera.main.
void bridge_set_camera(unsigned long long camera);

// The local player, used for a camera sanity check.
void bridge_set_player(unsigned long long player);

// Calls ServerManager.StartGame() to start a contract from the menu.
int bridge_start_contract(void);

// Screen-space skeleton segments (x1,y1,x2,y2) for the tracked ghost.
int bridge_skeleton(float *out, int max_segments, float screen_width, float screen_height);
int bridge_visible(void);
void bridge_get_screen(float *screen_x, float *screen_y, float *world);
