// Calls into the game's il2cpp runtime from the layer.
#pragma once

// Call from the presenting thread (a Wine thread with a TEB). The first call
// attaches the thread and resolves everything; later calls project the target.
void bridge_poll(void);

void bridge_set_target(unsigned long long object);

// Scans for Camera objects and picks the one that projects the ghost on screen.
int bridge_find_camera(float screen_width, float screen_height);

// Menu input through Unity (Input/Cursor). Returns 1 when F8 was pressed.
int bridge_menu_poll(float *x, float *y, int *clicked);
void bridge_menu_cursor(int open);
void bridge_menu_prepare(void);
void bridge_menu_tick(void);

// Brightness cheat: find the volume profiles' ColorAdjustments and raise their
// post exposure (memory writes only, no managed calls).
void bridge_light_watch(void);
int bridge_torch_light(int enabled);
int bridge_clip_light(int enabled);
void bridge_hierarchy_dump(void);
int bridge_scene_lights(int enabled);
int bridge_lights_scan(void);
void bridge_lights_set(int enabled);
int bridge_brightness_scan(void);
void bridge_brightness_set(int enabled, float exposure);

// Camera object to project with (the player's), instead of Camera.main.
void bridge_set_camera(unsigned long long camera);

// The local player, used for a camera sanity check.
void bridge_set_player(unsigned long long player);

// Calls ServerManager.StartGame() to start a contract from the menu.
int bridge_start_contract(void);

// Screen-space skeleton segments (x1,y1,x2,y2) for the tracked ghost.
int bridge_skeleton(float *out, int max_segments, float screen_width, float screen_height);

// Two-phase skeleton: collect world-space bone pairs (managed calls, 25 Hz) and
// project them with the current camera (pure math, every frame).
int bridge_collect_bones(float *out_world, int max_pairs);

// Post bone collection to the main-thread hook and read the last result. The
// presenting thread never calls managed code.
void bridge_request_bones(void);
void bridge_request_poll(void);
void bridge_set_bone_highlight(int enabled);
void bridge_set_bone_object(unsigned long long object);
void bridge_set_cursed_highlight(int enabled);
void bridge_cursed_flags(const unsigned char *flags, int count);
void bridge_set_phase(int phase);
void bridge_set_players(const unsigned long long *objects, int count);
void bridge_request_player_bones(void);
int bridge_cached_player_bones(float *out, int max_pairs, unsigned *generation);
int bridge_player_snapshot(float *out, int max_entries);
void bridge_set_fuse_enabled(int enabled);
void bridge_set_fuse_object(unsigned long long object);
int bridge_fuse_snapshot(float *out);
int bridge_fuse_state(int *is_on);
void bridge_set_cursed(const unsigned long long *objects, int count);
int bridge_cursed_snapshot(float *out, int max_entries);
int bridge_bone_snapshot(float *out);
void bridge_prepare(void);
void bridge_request_fullbright(int enabled);
int bridge_cached_bones(float *out, int max_pairs, unsigned *generation);

// Active EMF interactions: 5 floats per entry (x, y, z, remaining, strength).
int bridge_emf_snapshot(float *out, int max_entries);

// Off-screen marker for the tracked ghost: screen position, distance and whether
// the point is inside the frame.
int bridge_ghost_screen(int screen_width, int screen_height, float *screen_x,
                        float *screen_y, float *distance, int *visible);
float bridge_ghost_distance(void);
int bridge_ghost_speed(float *out);
int bridge_ghost_state_events(unsigned *out, int max_states);
unsigned bridge_interaction_count(void);
int bridge_scan_salt(int *used_out, int *total_out);
int bridge_scan_candles(void);
int bridge_candle_state(int *lit_out, int *total_out);
void bridge_set_evidence(unsigned long long object);
int bridge_fingerprint_state(int *total, int *obake_media, int *type_mask);
int bridge_project_bones(const float *world, int pairs, float *out, int max_segments,
                         float screen_width, float screen_height);
int bridge_visible(void);
void bridge_get_screen(float *screen_x, float *screen_y, float *world);
