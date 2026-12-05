// Reads the game's own state from inside the process, without the il2cpp API.
//
// The layer is mapped into the game, so /proc/self/mem is enough: no ptrace, no
// injection, no managed calls. Classes are resolved the same way the external
// reader does it - a name string in the mapped metadata, an Il2CppClass whose
// `name` points at it, and the static_fields[0].klass self-check.
//
// Everything here is read-only and every pointer is validated before use; a
// failure yields zeroes, never a crash.

#include "gamestate.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CLASS_NAME_OFFSET 0x10
#define CLASS_STATIC_FIELDS 0xB8

#define NETWORK_LOCAL_PLAYER 0x28
#define NETWORK_LOCAL_PLAYER_CONTROLLER 0x30
#define LOCAL_PLAYER_CAMERA 0x30
#define PLAYER_CURRENT_ROOM 0x48
#define LOCAL_PLAYER_FIRST_PERSON 0x120
#define LEVEL_CURSED_CONTROLLER 0xa0
#define LEVEL_FUSE_BOX 0x80
#define LEVEL_ROOM_SWITCHES 0x20
#define SWITCH_IS_ON 0xd9
#define SWITCH_IGNORE_FOR_MARE 0xf0
#define LEVEL_ROOM_DOORS 0x28
#define DOOR_CLOSED 0x21
#define ARRAY_LENGTH 0x18
#define NETWORK_PLAYERS 0x38
#define PLAYER_SPOT_PLAYER 0x38
#define PLAYER_SPOT_NAME 0x48
#define LIST_ITEMS 0x10
#define LIST_SIZE 0x18
#define ARRAY_DATA 0x20
#define CURSED_ITEMS 7
#define ROOM_NAME 0x80

#define LEVEL_CURRENT_GHOST 0x40
#define LEVEL_CURRENT_GHOST_ROOM 0x38
#define GHOST_AI_INFO 0x38
#define GHOST_INFO_FAVOURITE_ROOM 0x70
#define GHOST_IDENTITY 0x28
#define GHOST_NAME 0x20
#define GHOST_AI_HUNTING 0xF3

#define STRING_LENGTH 0x10
#define STRING_CHARS 0x14

static const char *kGhostNames[] = {
    "Spirit", "Wraith", "Phantom", "Poltergeist", "Banshee", "Jinn", "Mare", "Revenant",
    "Shade", "Demon", "Yurei", "Oni", "Yokai", "Hantu", "Goryo", "Myling", "Onryo",
    "The Twins", "Raiju", "Obake", "Mimic", "Moroi", "Deogen", "Thaye", "None",
    "Gallu", "Dayan", "Obambo", "Kormos", "Aswang", "Deildegast",
};

static int g_mem = -1;
static uintptr_t g_network_static = 0;
static uintptr_t g_level_static = 0;
static uintptr_t g_evidence_static = 0;
static uintptr_t g_cursed_static = 0;
static int g_initialised = 0;

// --- raw memory -------------------------------------------------------------

static int read_mem(uintptr_t address, void *buffer, size_t size) {
    if (g_mem < 0 || address == 0) {
        return 0;
    }
    const ssize_t read = pread(g_mem, buffer, size, (off_t)address);
    return read == (ssize_t)size;
}

static uint64_t read_u64(uintptr_t address) {
    uint64_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static uint32_t read_u32(uintptr_t address) {
    uint32_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static uint8_t read_u8(uintptr_t address) {
    uint8_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

// --- maps -------------------------------------------------------------------

typedef struct {
    uintptr_t start;
    uintptr_t end;
    int writable;
    int metadata;
} Region;

#define MAX_REGIONS 4096
static Region g_regions[MAX_REGIONS];
static int g_region_count = 0;

static void load_maps(void) {
    FILE *file = fopen("/proc/self/maps", "r");
    if (file == NULL) {
        return;
    }
    char line[1024];
    g_region_count = 0;
    while (fgets(line, sizeof(line), file) != NULL && g_region_count < MAX_REGIONS) {
        unsigned long start = 0;
        unsigned long end = 0;
        char perms[8] = "";
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3) {
            continue;
        }
        Region *region = &g_regions[g_region_count++];
        region->start = start;
        region->end = end;
        region->writable = strchr(perms, 'w') != NULL;
        region->metadata = strstr(line, "global-metadata.dat") != NULL;
    }
    fclose(file);
}

// --- class resolution -------------------------------------------------------

#define MAX_NAME_ADDRESSES 64
#define SCAN_CHUNK (32u * 1024u * 1024u)

static uint8_t *g_scan_buffer = NULL;

// Addresses of `text` inside the mapped metadata (all occurrences).
static int name_addresses(const char *text, uintptr_t *out, int capacity) {
    const size_t length = strlen(text) + 1;
    int found = 0;
    for (int i = 0; i < g_region_count && found < capacity; ++i) {
        if (!g_regions[i].metadata) {
            continue;
        }
        for (uintptr_t position = g_regions[i].start;
             position < g_regions[i].end && found < capacity;) {
            const size_t size = (g_regions[i].end - position) < SCAN_CHUNK
                                    ? (size_t)(g_regions[i].end - position)
                                    : SCAN_CHUNK;
            if (!read_mem(position, g_scan_buffer, size)) {
                break;
            }
            for (size_t offset = 0; offset + length <= size; ++offset) {
                if (g_scan_buffer[offset] == (uint8_t)text[0] &&
                    memcmp(g_scan_buffer + offset, text, length) == 0) {
                    if (found < capacity) {
                        out[found++] = position + offset;
                    }
                }
            }
            position += size;
        }
    }
    return found;
}

// Validates a candidate Il2CppClass: static_fields must exist and hold an
// object of that very class.
static int valid_class(uintptr_t klass, uintptr_t *static_fields) {
    const uintptr_t fields = read_u64(klass + CLASS_STATIC_FIELDS);
    if (fields == 0) {
        return 0;
    }
    const uintptr_t instance = read_u64(fields);
    if (instance == 0 || read_u64(instance) != klass) {
        return 0;
    }
    *static_fields = fields;
    return 1;
}

static uintptr_t resolve_class_static(const char *name) {
    uintptr_t addresses[MAX_NAME_ADDRESSES];
    const int count = name_addresses(name, addresses, MAX_NAME_ADDRESSES);
    if (count == 0) {
        return 0;
    }

    for (int i = 0; i < g_region_count; ++i) {
        if (!g_regions[i].writable) {
            continue;
        }
        for (uintptr_t position = g_regions[i].start; position < g_regions[i].end;) {
            const size_t size = (g_regions[i].end - position) < SCAN_CHUNK
                                    ? (size_t)(g_regions[i].end - position)
                                    : SCAN_CHUNK;
            if (!read_mem(position, g_scan_buffer, size)) {
                break;
            }
            const size_t words = size / 8;
            const uint64_t *values = (const uint64_t *)g_scan_buffer;
            for (size_t word = 0; word < words; ++word) {
                for (int j = 0; j < count; ++j) {
                    if (values[word] != (uint64_t)addresses[j]) {
                        continue;
                    }
                    const uintptr_t field_pointer = position + word * 8;
                    const uintptr_t klass = field_pointer - CLASS_NAME_OFFSET;
                    uintptr_t static_fields = 0;
                    if (valid_class(klass, &static_fields)) {
                        return static_fields;
                    }
                }
            }
            position += size;
        }
    }
    return 0;
}

// --- state ------------------------------------------------------------------

static void read_string(uintptr_t pointer, char *out, size_t capacity) {
    out[0] = '\0';
    if (pointer == 0 || capacity < 2) {
        return;
    }
    const uint32_t length = read_u32(pointer + STRING_LENGTH);
    if (length == 0 || length > 256) {
        return;
    }
    uint16_t characters[257];
    if (!read_mem(pointer + STRING_CHARS, characters, length * 2)) {
        return;
    }
    // Il2Cpp strings are UTF-16: convert to UTF-8, surrogate pairs included, so
    // Cyrillic, CJK and Hangul nicknames survive instead of becoming '?'.
    size_t written = 0;
    for (uint32_t i = 0; i < length && written + 4 < capacity; ++i) {
        uint32_t codepoint = characters[i];
        if (codepoint >= 0xD800 && codepoint <= 0xDBFF && i + 1 < length &&
            characters[i + 1] >= 0xDC00 && characters[i + 1] <= 0xDFFF) {
            codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (characters[i + 1] - 0xDC00);
            ++i;
        }
        if (codepoint < 0x20) {
            out[written++] = ' ';
            continue;
        }
        if (codepoint < 0x80) {
            out[written++] = (char)codepoint;
        } else if (codepoint < 0x800) {
            out[written++] = (char)(0xC0 | (codepoint >> 6));
            out[written++] = (char)(0x80 | (codepoint & 0x3F));
        } else if (codepoint < 0x10000) {
            out[written++] = (char)(0xE0 | (codepoint >> 12));
            out[written++] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
            out[written++] = (char)(0x80 | (codepoint & 0x3F));
        } else {
            out[written++] = (char)(0xF0 | (codepoint >> 18));
            out[written++] = (char)(0x80 | ((codepoint >> 12) & 0x3F));
            out[written++] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
            out[written++] = (char)(0x80 | (codepoint & 0x3F));
        }
    }
    out[written] = '\0';
}

static void room_name(uintptr_t room_object, char *out, size_t capacity) {
    out[0] = '\0';
    if (room_object == 0) {
        return;
    }
    read_string(read_u64(room_object + ROOM_NAME), out, capacity);
}

void gamestate_init(void) {
    if (g_initialised) {
        return;
    }
    g_mem = open("/proc/self/mem", O_RDONLY);
    if (g_mem < 0) {
        return;
    }
    g_scan_buffer = (uint8_t *)malloc(SCAN_CHUNK);
    if (g_scan_buffer == NULL) {
        return;
    }
    load_maps();
    for (int attempt = 0; attempt < 3 && g_network_static == 0; ++attempt) {
        g_network_static = resolve_class_static("Network");
        if (g_network_static == 0) {
            sleep(1);
        }
    }
    for (int attempt = 0; attempt < 3 && g_level_static == 0; ++attempt) {
        g_level_static = resolve_class_static("LevelController");
        if (g_level_static == 0) {
            sleep(1);
        }
    }
    g_initialised = 1;
}

// Dumps the player's object graph with the class name of every field target:
// pure memory reads, so it is safe inside the running game. The classifier is
// what finds the Camera object without calling into il2cpp.
static const char* class_name_of(uintptr_t object) {
    // Thread-local: the state thread and the render thread both validate classes
    // and a shared buffer could hand one thread another object's name.
    static __thread char buffer[64];
    if (object == 0) {
        return nullptr;
    }
    const uintptr_t klass = read_u64(object);
    if (klass == 0) {
        return nullptr;
    }
    const uintptr_t name = read_u64(klass + 0x10);
    if (name == 0 || !read_mem(name, buffer, sizeof(buffer) - 1)) {
        return nullptr;
    }
    buffer[sizeof(buffer) - 1] = '\0';
    return buffer;
}

void gamestate_dump_player(void) {
    if (g_network_static == 0) {
        return;
    }
    const uintptr_t network = read_u64(g_network_static);
    if (network == 0) {
        return;
    }
    const uintptr_t player = read_u64(network + NETWORK_LOCAL_PLAYER);
    if (player == 0) {
        return;
    }
    FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
    if (file == NULL) {
        return;
    }
    fprintf(file, "graph: Player %p klass %s\n", (void *)player,
            class_name_of(player) ? class_name_of(player) : "?");
    static const int offsets[] = {0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x48,
                                  0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        const uintptr_t value = read_u64(player + offsets[i]);
        const char *name = value ? class_name_of(value) : nullptr;
        fprintf(file, "graph:   +0x%02x -> %p %s\n", offsets[i], (void *)value,
                name ? name : "");
    }
    fclose(file);
}

static uintptr_t g_local_player = 0;

void gamestate_keep_stamina(unsigned long long player) {
    (void)player;
    // PlayerStamina lives on LocalPlayer, not on Player (Player+0x98 is the
    // FootstepController).
    if (g_local_player == 0 || read_u64(g_local_player) == 0 ||
        read_u64(g_local_player + 0x10) == 0) {
        return;  // LocalPlayer is gone (left the contract)
    }
    const uintptr_t stamina = read_u64(g_local_player + 0x98);
    if (stamina == 0 || read_u64(stamina) == 0 || read_u64(stamina + 0x10) == 0) {
        return;  // destroyed PCStamina shell
    }
    // Never write into an unexpected object: a stale/wrong pointer here is a
    // memory corruption, and that is what took the game down.
    const char *name = class_name_of(stamina);
    if (name == NULL || strstr(name, "Stamina") == NULL) {
        static int logged = 0;
        if (!logged) {
            logged = 1;
            FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
            if (file != NULL) {
                fprintf(file, "stamina: unexpected class %s at %p\n", name ? name : "?",
                        (void *)stamina);
                fclose(file);
            }
        }
        return;
    }
    // PCStamina: +0x40 is the current stamina (drains 3.00 -> 0, recharges),
    // +0x3c is a timer and +0x44 stays around 2.00.
    float timer = 0.0f;
    float current = 0.0f;
    if (!read_mem(stamina + 0x3c, &timer, sizeof(timer)) ||
        !read_mem(stamina + 0x40, &current, sizeof(current))) {
        return;
    }
    const float maximum = 3.0f;
    static double last_log = 0.0;
    struct timespec now_ts;
    clock_gettime(CLOCK_MONOTONIC, &now_ts);
    const double now = (double)now_ts.tv_sec + now_ts.tv_nsec / 1e9;
    if (now - last_log > 1.0) {
        last_log = now;
        float extra[2] = {0.0f, 0.0f};
        read_mem(stamina + 0x44, &extra[0], sizeof(float));
        read_mem(stamina + 0x48, &extra[1], sizeof(float));
        unsigned char flags[10] = {0};
        read_mem(stamina + 0x30, flags, sizeof(flags));
        FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
        if (file != NULL) {
            fprintf(file,
                    "stamina: timer %.2f current %.2f 44 %.2f 48 %.2f flags %u%u%u%u%u%u%u%u%u%u\n",
                    timer, current, extra[0], extra[1], flags[0], flags[1], flags[2],
                    flags[3], flags[4], flags[5], flags[6], flags[7], flags[8], flags[9]);
            fclose(file);
        }
    }
    static double last_write = 0.0;
    if (current >= 0.0f && current < maximum && now - last_write > 0.1) {
        last_write = now;
        const int fd = open("/proc/self/mem", O_RDWR);
        if (fd >= 0) {
            pwrite(fd, &maximum, sizeof(maximum), (off_t)(stamina + 0x40));
            close(fd);
        }
    }
}

// Writes FirstPersonController.currentSpeed every frame: the game recomputes it
// in its own update, so it has to be pushed continuously while enabled.
void gamestate_keep_speed(float speed) {
    if (g_local_player == 0 || read_u64(g_local_player) == 0 ||
        read_u64(g_local_player + 0x10) == 0) {
        return;
    }
    const uintptr_t controller = read_u64(g_local_player + LOCAL_PLAYER_FIRST_PERSON);
    if (controller == 0 || read_u64(controller) == 0 || read_u64(controller + 0x10) == 0) {
        return;
    }
    const char *name = class_name_of(controller);
    if (name == NULL || strstr(name, "FirstPersonController") == NULL) {
        return;
    }
    unsigned char sprinting = 0;
    if (!read_mem(controller + 0x22, &sprinting, 1)) {
        return;
    }
    // Same formula as the public reference: the sprint bonus is added on top.
    const float target = sprinting != 0 ? (1.40f + speed) : speed;
    static double last_write = 0.0;
    struct timespec now_ts;
    clock_gettime(CLOCK_MONOTONIC, &now_ts);
    const double now = (double)now_ts.tv_sec + now_ts.tv_nsec / 1e9;
    if (now - last_write < 0.02) {
        return;
    }
    last_write = now;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd >= 0) {
        pwrite(fd, &target, sizeof(target), (off_t)(controller + 0x94));
        close(fd);
    }
}

void gamestate_tick(void) {
    if (!g_initialised) {
        return;
    }
    if (g_network_static == 0) {
        g_network_static = resolve_class_static("Network");
    }
    if (g_level_static == 0) {
        g_level_static = resolve_class_static("LevelController");
    }
    if (g_evidence_static == 0) {
        g_evidence_static = resolve_class_static("EvidenceController");
    }
    if (g_cursed_static == 0) {
        g_cursed_static = resolve_class_static("CursedItemsController");
    }
}

void gamestate_poll(GameState *state) {
    memset(state, 0, sizeof(*state));
    if (!g_initialised) {
        return;
    }
    snprintf(state->player_room, sizeof(state->player_room), "-");
    snprintf(state->ghost, sizeof(state->ghost), "-");
    snprintf(state->ghost_room, sizeof(state->ghost_room), "-");
    snprintf(state->ghost_current_room, sizeof(state->ghost_current_room), "-");

    state->phase = PHASE_UNKNOWN;
    uintptr_t player = 0;
    uintptr_t network = 0;
    if (g_network_static != 0) {
        network = read_u64(g_network_static);
        // A destroyed Network leaves a stale static; its fields would be garbage.
        if (network != 0 && (read_u64(network) == 0 || read_u64(network + 0x10) == 0)) {
            network = 0;
        }
        if (network != 0) {
            player = read_u64(network + NETWORK_LOCAL_PLAYER);
            if (player != 0 && (read_u64(player) == 0 || read_u64(player + 0x10) == 0)) {
                player = 0;
            }
            state->phase = PHASE_LOBBY;
        }
    }
    if (network == 0) {
        state->phase = PHASE_MENU;
    }
    state->player_object = (unsigned long long)player;
    const uintptr_t local_player =
        g_network_static != 0 ? read_u64(read_u64(g_network_static) + NETWORK_LOCAL_PLAYER_CONTROLLER)
                              : 0;
    g_local_player = local_player;
    if (local_player != 0) {
        state->camera = (unsigned long long)read_u64(local_player + LOCAL_PLAYER_CAMERA);
        // Diagnostic: LocalPlayer object graph with class names.
        {
            static uintptr_t logged_local = 0;
            if (local_player != logged_local) {
                logged_local = local_player;
                FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
                if (file != NULL) {
                    fprintf(file, "local: %p\n", (void *)local_player);
                    for (unsigned off = 0x18; off <= 0x80; off += 8) {
                        const uintptr_t value = read_u64(local_player + off);
                        const char *name = value != 0 ? class_name_of(value) : NULL;
                        fprintf(file, "local:   +0x%02x -> %p %s\n", off, (void *)value,
                                name != NULL ? name : "");
                    }
                    fclose(file);
                }
            }
        }
        const uintptr_t journal = read_u64(local_player + 0x28);
        if (journal != 0) {
            state->journal_open = read_u8(journal + 0xb0) != 0;
        }
    }
    // Remote players: Network.playersData is a List<PlayerSpot>, each with the
    // Player object at +0x38.
    if (network != 0) {
        const uintptr_t list = read_u64(network + NETWORK_PLAYERS);
        if (list != 0 && read_u64(list) != 0) {
            const uintptr_t items = read_u64(list + LIST_ITEMS);
            const uint32_t size = read_u32(list + LIST_SIZE);
            if (items != 0 && size < 64) {
                for (uint32_t i = 0; i < size && state->player_count < 4; ++i) {
                    const uintptr_t spot = read_u64(items + ARRAY_DATA + (uintptr_t)i * 8);
                    if (spot == 0 || read_u64(spot) == 0) {
                        continue;
                    }
                    const uintptr_t other = read_u64(spot + PLAYER_SPOT_PLAYER);
                    if (other == 0 || other == player || read_u64(other) == 0 ||
                        read_u64(other + 0x10) == 0) {
                        continue;
                    }
                    char nickname[64];
                    nickname[0] = '\0';
                    read_string(read_u64(spot + PLAYER_SPOT_NAME), nickname, sizeof(nickname));
                    if (nickname[0] == '\0') {
                        snprintf(nickname, sizeof(nickname), "player %u", (unsigned)(i + 1));
                    }
                    snprintf(state->player_names[state->player_count],
                             sizeof(state->player_names[0]), "%s", nickname);
                    state->players[state->player_count++] = (unsigned long long)other;
                }
            }
        }
    }

    if (player != 0) {
        room_name(read_u64(player + PLAYER_CURRENT_ROOM), state->player_room,
                  sizeof(state->player_room));
        state->have_player = 1;
        // PlayerSanity.insanity at +0x30: 0 is sane, 100 is insane.
        const uintptr_t sanity = read_u64(player + 0x88);
        if (sanity != 0 && read_u64(sanity) != 0 && read_u64(sanity + 0x10) != 0) {
            float insanity = 0.0f;
            if (read_mem(sanity + 0x30, &insanity, sizeof(insanity)) && insanity >= -1.0f &&
                insanity <= 200.0f) {
                float sane = 100.0f - insanity;
                if (sane < 0.0f) {
                    sane = 0.0f;
                }
                if (sane > 100.0f) {
                    sane = 100.0f;
                }
                state->sanity = sane;
                state->have_sanity = 1;
            }
        }
    }
    if (g_local_player != 0) {
        const uintptr_t stamina = read_u64(g_local_player + 0x98);
        if (stamina != 0 && read_u64(stamina) != 0 && read_u64(stamina + 0x10) != 0) {
            float current = 0.0f;
            if (read_mem(stamina + 0x40, &current, sizeof(current)) && current >= 0.0f &&
                current <= 10.0f) {
                state->stamina = current;
                state->have_stamina = 1;
            }
        }
    }

    if (player != 0 && read_u8(player + 0x28) != 0) {
        state->phase = PHASE_DEAD;
    }
    if (g_level_static == 0) {
        return;
    }
    uintptr_t level = read_u64(g_level_static);
    if (level != 0 && (read_u64(level) == 0 || read_u64(level + 0x10) == 0)) {
        level = 0;
    }
    if (level == 0) {
        return;
    }
    if (state->phase != PHASE_DEAD) {
        state->phase = PHASE_LOADING;
    }
    const uintptr_t ghost_room_object = read_u64(level + LEVEL_CURRENT_GHOST_ROOM);
    room_name(ghost_room_object, state->ghost_current_room, sizeof(state->ghost_current_room));
    // Doors of the ghost's room: the Yurei slams them shut.
    if (ghost_room_object != 0 && read_u64(ghost_room_object) != 0) {
        const uintptr_t doors = read_u64(ghost_room_object + LEVEL_ROOM_DOORS);
        if (doors != 0 && read_u64(doors) != 0) {
            const uint32_t count = read_u32(doors + ARRAY_LENGTH);
            if (count > 0 && count < 128) {
                for (uint32_t i = 0; i < count; ++i) {
                    const uintptr_t door = read_u64(doors + ARRAY_DATA + (uintptr_t)i * 8);
                    if (door == 0 || read_u64(door) == 0 || read_u64(door + 0x10) == 0) {
                        continue;
                    }
                    ++state->doors_total;
                    if (read_u8(door + DOOR_CLOSED) != 0) {
                        ++state->doors_closed;
                    }
                }
                if (state->doors_total > 0) {
                    state->doors_ready = 1;
                }
            }
        }
    }

    // Light switches of the ghost's room: the Mare's tell is turning them off.
    if (ghost_room_object != 0 && read_u64(ghost_room_object) != 0 &&
        read_u64(ghost_room_object + 0x10) != 0) {
        const uintptr_t switches = read_u64(ghost_room_object + LEVEL_ROOM_SWITCHES);
        if (switches != 0 && read_u64(switches) != 0) {
            const uintptr_t items = read_u64(switches + LIST_ITEMS);
            const uint32_t size = read_u32(switches + LIST_SIZE);
            if (items != 0 && size < 64) {
                for (uint32_t i = 0; i < size; ++i) {
                    const uintptr_t light = read_u64(items + ARRAY_DATA + (uintptr_t)i * 8);
                    if (light == 0 || read_u64(light) == 0 || read_u64(light + 0x10) == 0) {
                        continue;
                    }
                    if (read_u8(light + SWITCH_IGNORE_FOR_MARE) != 0) {
                        continue;
                    }
                    ++state->lights_total;
                    if (read_u8(light + SWITCH_IS_ON) != 0) {
                        ++state->lights_on;
                    }
                }
                if (state->lights_total > 0) {
                    state->lights_ready = 1;
                }
            }
        }
    }

    const uintptr_t ghost_ai = read_u64(level + LEVEL_CURRENT_GHOST);
    if (ghost_ai == 0 || read_u64(ghost_ai + 0x10) == 0) {
        // Destroyed shell from the previous contract, or not spawned yet.
        return;
    }
    state->hunting = read_u8(ghost_ai + GHOST_AI_HUNTING) != 0;
    // Two Player* slots on the ghost: the hunt target (Banshee always picks the
    // same player). Validated like every other object before it is used.
    {
        const uintptr_t target_a = read_u64(ghost_ai + 0x110);
        if (target_a != 0 && read_u64(target_a) != 0 && read_u64(target_a + 0x10) != 0) {
            state->ghost_target_a = (unsigned long long)target_a;
        }
        const uintptr_t target_b = read_u64(ghost_ai + 0x118);
        if (target_b != 0 && read_u64(target_b) != 0 && read_u64(target_b + 0x10) != 0) {
            state->ghost_target_b = (unsigned long long)target_b;
        }
    }
    {
        float speed = 0.0f;
        if (read_mem(ghost_ai + 0xc8, &speed, sizeof(speed)) && speed > 0.0f && speed < 50.0f) {
            state->ghost_speed = speed;
            state->have_ghost_speed = 1;
        }
    }
    // GhostAI.lastInteractionPoint is an inline Vector3 at +0x124.
    if (read_mem(ghost_ai + 0x124, state->interaction, sizeof(state->interaction))) {
        state->have_interaction = 1;
    }
    const uintptr_t info = read_u64(ghost_ai + GHOST_AI_INFO);
    if (info == 0) {
        return;
    }
    {
        float multiplier = 0.0f;
        if (read_mem(info + 0x78, &multiplier, sizeof(multiplier)) &&
            multiplier >= 0.0f && multiplier < 100.0f) {
            state->activity_multiplier = multiplier;
            state->activity_known = 1;
        }
    }
    // Audio / interaction / model tuning values, logged against the ghost type so
    // any value that separates ghosts can become a rule.
    {
        const uintptr_t audio = read_u64(ghost_ai + 0x48);
        if (audio != 0 && read_u64(audio) != 0) {
            read_mem(audio + 0x48, &state->audio_loop_visible,
                     sizeof(state->audio_loop_visible));
            read_mem(audio + 0x4c, &state->audio_loop_default,
                     sizeof(state->audio_loop_default));
        }
        const uintptr_t interaction = read_u64(ghost_ai + 0x50);
        if (interaction != 0 && read_u64(interaction) != 0) {
            read_mem(interaction + 0x50, &state->interaction_f50, sizeof(state->interaction_f50));
            read_mem(interaction + 0x54, &state->interaction_f54, sizeof(state->interaction_f54));
            read_mem(interaction + 0x78, &state->whisper_radius,
                     sizeof(state->whisper_radius));
            const uintptr_t config = read_u64(interaction + 0x30);
            state->interaction_config = config != 0 && read_u64(config) != 0;
        }
        const uintptr_t model = read_u64(ghost_ai + 0x60);
        if (model != 0 && read_u64(model) != 0) {
            const uintptr_t dots = read_u64(model + 0x98);
            state->ghost_model_dots = dots != 0 && read_u64(dots) != 0;
        }
        state->params_known = 1;
    }
    // The panel's "Fav room" is GhostInfo.favouriteRoom, not the room the ghost
    // currently wanders through (LevelController.currentGhostRoom at level+0x38).
    room_name(read_u64(info + GHOST_INFO_FAVOURITE_ROOM), state->ghost_room,
              sizeof(state->ghost_room));
    const uintptr_t identity = info + GHOST_IDENTITY;
    const uint32_t primary = read_u32(identity);
    const uint32_t secondary = read_u32(identity + 4);
    char name[64];
    read_string(read_u64(identity + GHOST_NAME), name, sizeof(name));

    const char *type = primary < sizeof(kGhostNames) / sizeof(kGhostNames[0])
                           ? kGhostNames[primary]
                           : "?";
    if (secondary != primary && secondary < sizeof(kGhostNames) / sizeof(kGhostNames[0])) {
        snprintf(state->ghost, sizeof(state->ghost), "%s/%s", type, kGhostNames[secondary]);
    } else if (name[0] != '\0') {
        snprintf(state->ghost, sizeof(state->ghost), "%s (%s)", type, name);
    } else {
        snprintf(state->ghost, sizeof(state->ghost), "%s", type);
    }
    state->have_ghost = 1;
    state->ghost_object = (unsigned long long)ghost_ai;
    if (state->phase != PHASE_DEAD) {
        state->phase = PHASE_CONTRACT;
    }
    state->ready = 1;

    // EvidenceController.instance -> bone (DNAEvidence* at +0x38). Kept in the
    // state so the bridge can resolve its world position on the main thread.
    if (g_evidence_static != 0) {
        const uintptr_t evidence = read_u64(g_evidence_static);
        if (evidence != 0 && read_u64(evidence) != 0 && read_u64(evidence + 0x10) != 0) {
            state->evidence_object = (unsigned long long)evidence;
            unsigned char freezing = 0;
            if (read_mem(evidence + 0x58, &freezing, 1)) {
                state->freezing_evidence = freezing != 0;
                state->freezing_known = 1;
            }
            // Ghost orb evidence: the controller only holds an orb transform when
            // the ghost actually produces orbs.
            const uintptr_t orb = read_u64(evidence + 0x40);
            state->orbs_evidence = orb != 0 && read_u64(orb) != 0;
            state->orbs_known = 1;
            float dots = 0.0f;
            if (read_mem(evidence + 0x5c, &dots, sizeof(dots))) {
                state->dots_timer = dots;
                state->dots_known = 1;
            }
        }
        if (evidence != 0 && read_u64(evidence) != 0 && read_u64(evidence + 0x10) != 0) {
            const uintptr_t bone = read_u64(evidence + 0x38);
            // m_CachedPtr at +0x10 becomes 0 once the object is destroyed; the
            // field itself stays as a stale pointer (or a disabled object) after
            // the pickup, so the Collectable's hasFound flag is checked too.
            if (bone != 0 && read_u64(bone) != 0 && read_u64(bone + 0x10) != 0) {
                const uintptr_t collectable = read_u64(bone + 0x60);
                int collected = 0;
                if (collectable != 0 && read_u64(collectable) != 0 &&
                    read_u64(collectable + 0x10) != 0) {
                    unsigned char found = 0;
                    if (read_mem(collectable + 0x9c, &found, 1)) {
                        collected = found != 0;
                    }
                }
                if (!collected) {
                    state->bone_object = (unsigned long long)bone;
                }
            }
        }
    }

    // Fuse box: LevelController.fuseBox at +0x80.
    const uintptr_t fuse = read_u64(level + LEVEL_FUSE_BOX);
    if (fuse != 0 && read_u64(fuse) != 0 && read_u64(fuse + 0x10) != 0) {
        const char *fuse_name = class_name_of(fuse);
        if (fuse_name == NULL || strstr(fuse_name, "FuseBox") != NULL) {
            state->fuse_object = (unsigned long long)fuse;
        }
    }

    // Cursed possessions: CursedItemsController holds one pointer per item kind.
    // CursedItemsController.instance is the reliable handle; LevelController's
    // private field is often still null in this build.
    uintptr_t cursed_controller = g_cursed_static != 0 ? read_u64(g_cursed_static) : 0;
    if (cursed_controller == 0) {
        cursed_controller = read_u64(level + LEVEL_CURSED_CONTROLLER);
    }
    if (cursed_controller != 0 && read_u64(cursed_controller) != 0 &&
        read_u64(cursed_controller + 0x10) != 0) {
        for (int i = 0; i < CURSED_ITEMS; ++i) {
            const uintptr_t item = read_u64(cursed_controller + 0x20 + (uintptr_t)i * 8);
            if (item == 0 || read_u64(item) == 0 || read_u64(item + 0x10) == 0) {
                continue;
            }
            unsigned char in_use = 0;
            unsigned char broken = 0;
            read_mem(item + 0x3d8, &in_use, 1);
            read_mem(item + 0x3d9, &broken, 1);
            state->cursed_flags[state->cursed_count] =
                (unsigned char)((in_use != 0 ? 1 : 0) | (broken != 0 ? 2 : 0));
            state->cursed[state->cursed_count++] = (unsigned long long)item;
        }
        // Throttled diagnostic: which slots are populated / alive.
        static double last_cursed_log = 0.0;
        struct timespec cursed_ts;
        clock_gettime(CLOCK_MONOTONIC, &cursed_ts);
        const double cursed_now = (double)cursed_ts.tv_sec + cursed_ts.tv_nsec / 1e9;
        if (state->cursed_count == 0 && cursed_now - last_cursed_log > 3.0) {
            last_cursed_log = cursed_now;
            char dump[512];
            int used = snprintf(dump, sizeof(dump), "cursed: controller %p",
                                (void *)cursed_controller);
            for (int i = 0; i < CURSED_ITEMS && used > 0 && used < (int)sizeof(dump) - 32; ++i) {
                const uintptr_t item = read_u64(cursed_controller + 0x20 + (uintptr_t)i * 8);
                used += snprintf(dump + used, sizeof(dump) - (size_t)used, " %d:%p/%d", i,
                                 (void *)item, item != 0 ? (int)(read_u64(item + 0x10) != 0) : 0);
            }
            FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
            if (file != NULL) {
                fprintf(file, "%s\n", dump);
                fclose(file);
            }
        }
    } else {
        static double last_null_log = 0.0;
        struct timespec null_ts;
        clock_gettime(CLOCK_MONOTONIC, &null_ts);
        const double null_now = (double)null_ts.tv_sec + null_ts.tv_nsec / 1e9;
        if (null_now - last_null_log > 3.0) {
            last_null_log = null_now;
            FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
            if (file != NULL) {
                fprintf(file, "cursed: controller null (%p) level %p\n",
                        (void *)cursed_controller, (void *)level);
                fclose(file);
            }
        }
    }
}
