// Game state read from inside the process, without the il2cpp API.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Where the player currently is.
enum {
    PHASE_UNKNOWN = 0,
    PHASE_MENU,      // no Network.instance: main menu / not connected
    PHASE_LOBBY,     // Network up, no LevelController: lobby / waiting
    PHASE_LOADING,   // LevelController but the ghost is not spawned yet
    PHASE_CONTRACT,  // level + ghost present
    PHASE_DEAD       // player.isDead inside a contract
};

typedef struct {
    int phase;
    char player_room[48];
    char ghost[128];
    char ghost_room[48];          // favourite room
    char ghost_current_room[48];  // where the ghost is right now
    int hunting;
    int journal_open;
    int have_interaction;
    float interaction[3];
    int have_player;
    int have_ghost;
    int ready;
    unsigned long long ghost_object;
    unsigned long long bone_object;
    unsigned long long fuse_object;
    unsigned long long players[4];
    char player_names[4][64];
    int player_count;
    unsigned long long cursed[7];
    int cursed_count;
    unsigned char cursed_flags[7];  // bit0 in use, bit1 broken
    float sanity;                   // 100 = sane
    int have_sanity;
    float stamina;                  // 0..3
    int have_stamina;
    float ghost_speed;
    int have_ghost_speed;
    unsigned long long evidence_object;
    float audio_loop_visible;   // GhostAudio.loopVolumePlayerVisible (+0x48)
    float audio_loop_default;   // GhostAudio.loopVolumeDefault (+0x4c)
    float interaction_f50;      // GhostInteraction +0x50 / +0x54 tuning
    float interaction_f54;
    float whisper_radius;       // GhostInteraction.ghostWhisperSpawnSphereRadius (+0x78)
    int interaction_config;     // GhostInteraction.paranormalSoundConfiguration (+0x30) present
    int ghost_model_dots;       // GhostModel.dotsSequence (+0x98) present
    int params_known;
    float activity_multiplier;  // GhostInfo.activityMultiplier (+0x78)
    int activity_known;
    float dots_timer;           // EvidenceController.dotsCheckTimer (+0x5c)
    int dots_known;
    int orbs_evidence;      // EvidenceController.ghostOrb (+0x40) exists
    int orbs_known;
    int freezing_evidence;  // EvidenceController.isFreezingTemperatureGhost (+0x58)
    int freezing_known;
    unsigned long long ghost_target_a;  // GhostAI+0x110 / +0x118 (hunt target?)
    unsigned long long ghost_target_b;
    int lights_on;       // switches on in the ghost's current room
    int lights_total;
    int lights_ready;
    int doors_closed;    // doors of the ghost's current room
    int doors_total;
    int doors_ready;
    unsigned long long player_object;
    unsigned long long camera;
} GameState;

// Opens /proc/self/mem and resolves the classes. Expensive (a few seconds, one
// pass over writable memory); call once from a background thread.
void gamestate_init(void);

// Cheap refresh of the cached addresses; fills `state` with the current values.
void gamestate_poll(GameState *state);

// Retries unresolved classes. A class whose static singleton is null (a level
// controller outside a contract) cannot be confirmed yet, so this has to be
// called again later. Expensive: call a few seconds apart while unresolved.
void gamestate_tick(void);

// Keeps the player's stamina topped up (infinite sprint) while `player` is live.
void gamestate_keep_stamina(unsigned long long player);
void gamestate_keep_speed(float speed);

// Logs the player's object graph with class names (memory reads only).
void gamestate_dump_player(void);
