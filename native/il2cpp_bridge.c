// Calls into the game's il2cpp runtime from the Linux layer.
//
// Wine maps the game as an ordinary Linux process, so GameAssembly.dll's code
// is in our address space. The only obstacles are the calling convention (the
// win_call* shims in winabi.S) and finding the exports (the PE export table is
// parsed straight out of /proc/self/mem).
//
// Once attached, the layer can ask for the ghost's transform position and
// project it through the game's own camera - the data the external reader
// cannot reach, because it lives in Unity's native Transform.
//
// STATUS: not wired in yet. Resolving exports and il2cpp_domain_get work from
// the layer (verified in /tmp/phasmosdk-vk.log), but il2cpp_thread_attach needs
// a thread Wine created - a raw pthread from this library has no TEB, and the
// attach aborts. The next step is to run these calls on a thread made with
// kernel32 CreateThread (through the same shims) or on the presenting thread.

#include "crash.h"
#include "il2cpp_bridge.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include "hde64.h"

#include <math.h>
#include <pthread.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

#include "winabi.h"

#if defined(__x86_64__)
#define MS_ABI_ATTR __attribute__((ms_abi))
#else
#define MS_ABI_ATTR
#endif

static double now_seconds(void);
static int object_alive(uint64_t object);
static int native_alive(uint64_t native);
static int class_name_contains(uint64_t object, const char *needle);
static void install_update_hook(void *klass);
static void *swap_method_pointer(void *klass, const char *name, void *detour,
                                 void **original_out);
static void *swap_method_pointer_argc(void *klass, const char *name, int argc, void *detour,
                                      void **original_out);
#define PLAYER_MAX_OBJECTS 4
static void reset_player_bones(void);
static void update_camera_cache(void);
static void update_candle_state(void);
static void update_fingerprint_state(void);
static pthread_mutex_t g_world_mutex;
static void *g_salt_class = NULL;
static void *g_candle_class = NULL;
#define CANDLE_MAX 16
static pthread_mutex_t g_candle_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_candle_objects[CANDLE_MAX];
static int g_candle_count = 0;
static int g_candle_lit = 0;
static int g_candle_total = 0;
static int g_candle_valid = 0;
// Fingerprints: EvidenceController.activeFingerprints (+0x60).
static volatile uint64_t g_evidence_object = 0;
static volatile int g_fp_total = 0;
static volatile int g_fp_obake_media = 0;
static volatile int g_fp_type_mask = 0;
static volatile int g_fp_seen = 0;
// GhostAI.currentState (+0x30): the game's own action state machine.
static volatile int g_ghost_state = -1;
static volatile unsigned g_ghost_state_events[24];
static int g_last_ghost_state = -1;
static volatile float g_ghost_agent_speed;
static volatile int g_ghost_agent_speed_valid;
static void MS_ABI_ATTR emf_update_detour(void *self);
static void MS_ABI_ATTR dna_spawn_detour(void *self, int32_t arg);
static int finite3(const float *value);
static int find_instances_of(void *klass, uintptr_t *out, int capacity);

static void bridge_log(const char *format, ...) {
    FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
    if (file == NULL) {
        return;
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

static int g_mem = -1;
static uintptr_t g_module = 0;

typedef struct {
    void *domain_get;
    void *thread_attach;
    void *thread_detach;
    void *gc_disable;
    void *gc_enable;
    void *domain_assembly_open;
    void *assembly_get_image;
    void *class_from_name;
    void *class_get_method_from_name;
    void *runtime_invoke;
    void *class_get_type;
} Exports;

static Exports g_exports;
static int g_ready = 0;

// --- reading the game's memory ---------------------------------------------

static int read_mem(uintptr_t address, void *buffer, size_t size) {
    if (g_mem < 0 || address == 0) {
        return 0;
    }
    return pread(g_mem, buffer, size, (off_t)address) == (ssize_t)size;
}

static uint32_t read_u32(uintptr_t address) {
    uint32_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static uint64_t read_pointer(uintptr_t address) {
    uint64_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static uint16_t read_u16(uintptr_t address) {
    uint16_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

// --- locating the module and its exports ------------------------------------

// --- mapped regions: a candidate must point inside one before we touch it ---

typedef struct {
    uintptr_t start;
    uintptr_t end;
    int executable;
    int writable;
} BridgeRegion;

#define MAX_BRIDGE_REGIONS 65536
static BridgeRegion g_regions[MAX_BRIDGE_REGIONS];
static int g_region_count = 0;

static void load_regions(void) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == NULL) {
        return;
    }
    char line[512];
    g_region_count = 0;
    while (fgets(line, sizeof(line), maps) != NULL && g_region_count < MAX_BRIDGE_REGIONS) {
        unsigned long start = 0;
        unsigned long end = 0;
        char perms[8] = "";
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3) {
            continue;
        }
        BridgeRegion *region = &g_regions[g_region_count++];
        region->start = start;
        region->end = end;
        region->writable = strchr(perms, 'w') != NULL;
        region->executable = strchr(perms, 'x') != NULL;
    }
    fclose(maps);
}

// The region snapshot is taken once at resolve time. A managed object can live in
// a mapping created later (or past the old entry cap), and then object_alive lied
// about a perfectly good object. Reload the maps on a miss, at most once a second.
static int in_region(uintptr_t address, int want_executable, int want_writable) {
    for (int i = 0; i < g_region_count; ++i) {
        if (address < g_regions[i].start || address >= g_regions[i].end) {
            continue;
        }
        if (want_executable && !g_regions[i].executable) {
            return 0;
        }
        if (want_writable && !g_regions[i].writable) {
            return 0;
        }
        return 1;
    }
    return 0;
}

static int in_region_refresh(uintptr_t address, int want_executable, int want_writable) {
    if (in_region(address, want_executable, want_writable)) {
        return 1;
    }
    static double last = 0.0;
    const double now = now_seconds();
    if (now - last < 1.0) {
        return 0;
    }
    last = now;
    load_regions();
    return in_region(address, want_executable, want_writable);
}


static int readable(uintptr_t address, size_t size) {
    uint8_t probe[8];
    if (size > sizeof(probe) || address == 0) {
        size = sizeof(probe);
    }
    return read_mem(address, probe, size);
}

// A managed object start: klass here, monitor NULL, native pointer into a
// mapped, readable region. Random qwords equal to a class pointer usually fail
// one of these.
static int looks_like_object(uintptr_t candidate, void *klass) {
    if (read_pointer(candidate) != (uint64_t)(uintptr_t)klass) {
        return 0;
    }
    if (read_pointer(candidate + 0x08) != 0) {
        return 0;
    }
    const uintptr_t native = read_pointer(candidate + 0x10);
    if (native == 0 || !in_region(native, 0, 0) || !readable(native, 8)) {
        return 0;
    }
    // Unity's native objects do not always start with a plain vtable pointer,
    // so the vtable check is only advisory: the klass + native checks are what
    // make a candidate plausible.
    return 1;
}

static uintptr_t find_module_base(const char *needle) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == NULL) {
        return 0;
    }
    char line[1024];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), maps) != NULL) {
        if (strstr(line, needle) == NULL) {
            continue;
        }
        unsigned long start = 0;
        if (sscanf(line, "%lx-", &start) == 1) {
            base = start;
            break;
        }
    }
    fclose(maps);
    return base;
}

// RVA of an export from the PE export directory.
static uint32_t export_rva(const char *name) {
    const uintptr_t base = g_module;
    uint32_t pe_offset = read_u32(base + 0x3C);
    if (pe_offset == 0) {
        return 0;
    }
    const uintptr_t nt = base + pe_offset;
    if (read_u32(nt) != 0x00004550) {  // "PE\0\0"
        return 0;
    }
    const uint16_t optional_size = read_u16(nt + 20);
    const uintptr_t optional = nt + 24;
    if (read_u16(optional) != 0x20B) {  // PE32+
        return 0;
    }
    const uint32_t export_rva = read_u32(optional + 112);
    if (export_rva == 0) {
        return 0;
    }
    const uintptr_t directory = base + export_rva;
    const uint32_t name_count = read_u32(directory + 24);
    const uint32_t names_rva = read_u32(directory + 32);
    const uint32_t ordinals_rva = read_u32(directory + 36);
    const uint32_t functions_rva = read_u32(directory + 28);

    for (uint32_t i = 0; i < name_count; ++i) {
        const uint32_t name_rva = read_u32(base + names_rva + i * 4);
        char candidate[128] = "";
        if (!read_mem(base + name_rva, candidate, sizeof(candidate) - 1)) {
            continue;
        }
        if (strcmp(candidate, name) != 0) {
            continue;
        }
        const uint16_t ordinal = read_u16(base + ordinals_rva + i * 2);
        return read_u32(base + functions_rva + ordinal * 4);
    }
    return 0;
}

// Address of an import already resolved by the Wine loader (nothing patched).
static void *utf8_iat_address(const char *module_needle, const char *dll_name,
                              const char *function_name) {
    const uintptr_t image = find_module_base(module_needle);
    if (image == 0) {
        return NULL;
    }
    const uint32_t pe_offset = read_u32(image + 0x3C);
    if (pe_offset == 0 || read_u32(image + pe_offset) != 0x00004550) {
        return NULL;
    }
    const uintptr_t optional = image + pe_offset + 24;
    if (read_u16(optional) != 0x20B) {
        return NULL;
    }
    const uint32_t imports = read_u32(optional + 120);
    if (imports == 0) {
        return NULL;
    }
    for (uintptr_t descriptor = image + imports;; descriptor += 20) {
        const uint32_t original = read_u32(descriptor);
        const uint32_t name_rva = read_u32(descriptor + 12);
        const uint32_t first_thunk = read_u32(descriptor + 16);
        if (name_rva == 0 || first_thunk == 0) {
            break;
        }
        char module[128] = "";
        if (!read_mem(image + name_rva, module, sizeof(module) - 1)) {
            break;
        }
        if (strcasecmp(module, dll_name) != 0) {
            continue;
        }
        uintptr_t thunk = image + (original != 0 ? original : first_thunk);
        for (uint32_t index = 0;; ++index) {
            uint64_t entry = 0;
            if (!read_mem(thunk + index * 8, &entry, sizeof(entry)) || entry == 0) {
                break;
            }
            if ((entry & 0x8000000000000000ULL) != 0) {
                continue;
            }
            char imported[128] = "";
            if (!read_mem(image + (uint32_t)entry + 2, imported, sizeof(imported) - 1)) {
                continue;
            }
            if (strcmp(imported, function_name) == 0) {
                void *value = NULL;
                read_mem(image + first_thunk + index * 8, &value, sizeof(value));
                return value;
            }
        }
    }
    return NULL;
}

// --- il2cpp helpers ---------------------------------------------------------

// MethodInfo* itself (il2cpp_runtime_invoke needs this, not the code pointer).
static void *method_info(void *klass, const char *name, int argc) {
    if (klass == NULL) {
        return NULL;
    }
    return (void *)win_call3(g_exports.class_get_method_from_name, (uint64_t)klass,
                             (uint64_t)(uintptr_t)name, (uint64_t)argc);
}

static void *method_pointer(void *klass, const char *name, int argc) {
    if (klass == NULL) {
        return NULL;
    }
    void *method = (void *)win_call3(g_exports.class_get_method_from_name, (uint64_t)klass,
                                     (uint64_t)(uintptr_t)name, (uint64_t)argc);
    if (method == NULL) {
        bridge_log("bridge: method %s/%d not found", name, argc);
        return NULL;
    }
    uint64_t pointer = 0;
    read_mem((uintptr_t)method, &pointer, sizeof(pointer));
    return (void *)(uintptr_t)pointer;
}

static void pick_player_camera(void);
static int install_camera_hook(void);

// --- Camera.Render hook -----------------------------------------------------
// An inline hook needs the length of every instruction it overwrites, so a
// small decoder for the prologue patterns IL2CPP emits is included here.

extern void camera_hook(void);
extern volatile unsigned long long camera_hook_value;
extern void *camera_hook_trampoline;

static int instruction_length(const uint8_t *code) {
    int index = 0;
    // legacy prefixes
    while (code[index] == 0x66 || code[index] == 0x67 || code[index] == 0xF2 ||
           code[index] == 0xF3 || code[index] == 0x2E || code[index] == 0x36 ||
           code[index] == 0x3E || code[index] == 0x26 || code[index] == 0x64 ||
           code[index] == 0x65) {
        ++index;
    }
    // REX
    if (code[index] >= 0x40 && code[index] <= 0x4F) {
        ++index;
    }
    const uint8_t opcode = code[index];

    // single byte, no operands
    if ((opcode >= 0x50 && opcode <= 0x5F) || opcode == 0x90 || opcode == 0xCC ||
        opcode == 0x55 || opcode == 0x53 || opcode == 0x56 || opcode == 0x57) {
        return index + 1;
    }
    if (opcode >= 0xB8 && opcode <= 0xBF) {
        return index + 5;
    }
    if (opcode == 0xE8 || opcode == 0xE9) {
        return index + 5;
    }
    if (opcode == 0xEB) {
        return index + 2;
    }
    if (opcode == 0x0F) {
        const uint8_t second = code[index + 1];
        if (second == 0x1E) {  // endbr64: F3 0F 1E FA
            return index + 4;
        }
        return 0;
    }

    // opcodes with a modrm operand
    const int has_modrm = opcode == 0x80 || opcode == 0x82 || opcode == 0xC6 ||
                          opcode == 0x83 || opcode == 0x81 || opcode == 0x89 ||
                          opcode == 0x8B || opcode == 0x8D || opcode == 0x01 ||
                          opcode == 0x03 || opcode == 0x29 || opcode == 0x2B ||
                          opcode == 0xC7 || opcode == 0x39 || opcode == 0x3B ||
                          opcode == 0x85 || opcode == 0x87;
    if (!has_modrm) {
        return 0;
    }
    int offset = index + 1;
    const uint8_t modrm = code[offset++];
    const int mod = modrm >> 6;
    const int rm = modrm & 7;
    if (mod != 3 && rm == 4) {
        ++offset;  // SIB
    }
    if (mod == 1) {
        offset += 1;
    } else if (mod == 2) {
        offset += 4;
    } else if (mod == 0 && rm == 5) {
        offset += 4;
    }
    if (opcode == 0x83 || opcode == 0x80 || opcode == 0x82 || opcode == 0xC6) {
        offset += 1;
    } else if (opcode == 0x81 || opcode == 0xC7) {
        offset += 4;
    }
    return offset;
}

typedef struct {
    void *get_transform;
    void *get_position;
    void *get_main;
    void *world_to_screen;
    void *get_bone_transform;
    void *get_animator;
    void *get_main_managed;
    void *get_main_native;
    void *get_rotation;
    void *gameobject_get_transform;
    void *get_pixel_width;
    void *get_pixel_height;
    void *cursor_set_lock;
    void *cursor_set_visible;
    void *input_key_down;
    void *input_mouse_down;
    void *input_key;
    void *input_mouse;
    void *get_child_count;
    void *get_child;
    void *get_parent;
    void *get_game_object;
    void *get_active_self;
    void *get_name;
    void *get_component_fast;
    void *light_get_intensity;
    void *light_set_intensity;
    void *light_set_range;
    void *light_set_enabled;
    void *input_mouse_position;
} Methods;

// HumanBodyBones pairs drawn as the skeleton, same table the public cheat uses.
static const int kBonePairs[][2] = {
    // HumanBodyBones as this Unity build numbers them: UpperChest = 54,
    // Neck = 9, Head = 10, shoulders from 11. Arms, legs, head and spine only -
    // the old table connected unrelated bones (hand to toes, jaw to neck) and
    // the ESP looked like a green blob.
    {10, 9},   // head - neck
    {9, 54},   // neck - upper chest
    {54, 8},   // upper chest - chest
    {8, 7},    // chest - spine
    {7, 0},    // spine - hips
    {8, 11},   // chest - left shoulder
    {11, 13},  // left shoulder - left upper arm
    {13, 15},  // left upper arm - left lower arm
    {15, 17},  // left lower arm - left hand
    {8, 12},   // chest - right shoulder
    {12, 14},  // right shoulder - right upper arm
    {14, 16},  // right upper arm - right lower arm
    {16, 18},  // right lower arm - right hand
    {0, 1},    // hips - left upper leg
    {1, 3},    // left upper leg - left lower leg
    {3, 5},    // left lower leg - left foot
    {5, 19},   // left foot - left toes
    {0, 2},    // hips - right upper leg
    {2, 4},    // right upper leg - right lower leg
    {4, 6},    // right lower leg - right foot
    {6, 20},   // right foot - right toes
};

static Methods g_methods;
static uint64_t g_domain = 0;
static void *g_camera = NULL;
static unsigned long g_camera_ticks = 0;
static int g_resolved = 0;

// Written by the bridge thread, read by the presenting thread.
static volatile unsigned long long g_target = 0;
static volatile unsigned long long g_camera_override = 0;
static volatile unsigned long long g_player = 0;
static void *g_camera_class = NULL;
static int g_attached = 0;
static void *g_win_create_thread;
static void *g_color_adjustments_class;
static void *g_light_class;
typedef void(MS_ABI_ATTR *UpdateThunk)(void *self);
typedef void(MS_ABI_ATTR *SpawnThunk)(void *self, int32_t arg);
static void *g_original_emf_update;
static void *g_original_dna_spawn;
// Bone evidence: DNAEvidence.Spawn is hooked, the position is resolved on our
// own main-thread tick.
static volatile uint64_t g_bone_instance = 0;
static volatile int g_bone_enabled = 0;
static volatile int g_bone_have = 0;
static float g_bone_world[3] = {0.0f, 0.0f, 0.0f};
// Cursed possessions: object pointers from the state reader, positions resolved
// here on the main thread.
#define CURSED_MAX 7
static volatile uint64_t g_cursed_objects[CURSED_MAX];
static volatile int g_cursed_count = 0;
static float g_cursed_world[CURSED_MAX][3];
static int g_cursed_have[CURSED_MAX];
static volatile int g_cursed_enabled = 0;
static unsigned char g_cursed_flags[CURSED_MAX];
// Fuse box: pointer from the state reader, position resolved here.
static volatile uint64_t g_fuse_object = 0;
static float g_fuse_world[3] = {0.0f, 0.0f, 0.0f};
static volatile int g_fuse_have = 0;
static volatile int g_fuse_enabled = 0;
static volatile int g_phase_hint = 0;
static void *g_clip_class;
static void *g_game_object_class;
static void *g_object_class;
static uint64_t g_scene_lights[8];
static uint64_t g_scene_light_native[8];
static float g_scene_light_intensity[8];
static float g_scene_light_range[8];
static int g_scene_light_count;
static uint64_t g_clip_light_native;
static float g_clip_intensity;
static float g_clip_range;
static int g_camera_picked = 0;
static volatile int g_have_screen = 0;
static float g_screen[3] = {0.0f, 0.0f, 0.0f};
static float g_world[3] = {0.0f, 0.0f, 0.0f};
static volatile float g_target_distance = 0.0f;
static volatile double g_world_time = 0.0;

static int resolve_il2cpp_locked(void) {
    crash_set_phase("resolve");
    g_mem = open("/proc/self/mem", O_RDONLY);
    g_module = find_module_base("GameAssembly.dll");
    if (g_mem < 0 || g_module == 0) {
        bridge_log("bridge: GameAssembly.dll not found (base %p)", (void *)g_module);
        return 0;
    }

    g_exports.domain_get = (void *)(g_module + export_rva("il2cpp_domain_get"));
    g_exports.thread_attach = (void *)(g_module + export_rva("il2cpp_thread_attach"));
    g_exports.thread_detach = (void *)(g_module + export_rva("il2cpp_thread_detach"));
    g_exports.gc_disable = (void *)(g_module + export_rva("il2cpp_gc_disable"));
    g_exports.gc_enable = (void *)(g_module + export_rva("il2cpp_gc_enable"));
    g_exports.domain_assembly_open =
        (void *)(g_module + export_rva("il2cpp_domain_assembly_open"));
    g_exports.assembly_get_image = (void *)(g_module + export_rva("il2cpp_assembly_get_image"));
    g_exports.class_from_name = (void *)(g_module + export_rva("il2cpp_class_from_name"));
    g_exports.class_get_method_from_name =
        (void *)(g_module + export_rva("il2cpp_class_get_method_from_name"));
    g_exports.runtime_invoke = (void *)(g_module + export_rva("il2cpp_runtime_invoke"));
    g_exports.class_get_type = (void *)(g_module + export_rva("il2cpp_class_get_type"));

    if (g_exports.domain_get == NULL || g_exports.thread_attach == NULL ||
        g_exports.domain_assembly_open == NULL || g_exports.assembly_get_image == NULL ||
        g_exports.class_from_name == NULL || g_exports.class_get_method_from_name == NULL) {
        bridge_log("bridge: exports missing");
        return 0;
    }

    const uint64_t domain = win_call0(g_exports.domain_get);
    if (domain == 0) {
        bridge_log("bridge: no domain");
        return 0;
    }
    // Deliberately no thread attach: attaching the presenting thread hangs this
    // build (the Windows plugin hit the same wall). The calls used below are
    // metadata lookups and native icalls, which read the domain directly.
    g_domain = domain;
    bridge_log("bridge: domain %p (no thread attach)", (void *)domain);

    void *core = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                   (uint64_t)(uintptr_t)"UnityEngine.CoreModule.dll");
    void *core_image = core != NULL
                           ? (void *)win_call1(g_exports.assembly_get_image,
                                               (uint64_t)(uintptr_t)core)
                           : NULL;
    if (core_image == NULL) {
        bridge_log("bridge: no UnityEngine.CoreModule image");
        return 0;
    }

    void *component = (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)core_image,
                                        (uint64_t)(uintptr_t)"UnityEngine",
                                        (uint64_t)(uintptr_t)"Component");
    void *transform = (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)core_image,
                                        (uint64_t)(uintptr_t)"UnityEngine",
                                        (uint64_t)(uintptr_t)"Transform");
    void *camera = (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)core_image,
                                     (uint64_t)(uintptr_t)"UnityEngine",
                                     (uint64_t)(uintptr_t)"Camera");
    g_camera_class = camera;
    if (component == NULL || transform == NULL || camera == NULL) {
        bridge_log("bridge: classes missing %p %p %p", component, transform, camera);
        return 0;
    }

    g_methods.get_transform = method_pointer(component, "get_transform", 0);
    g_methods.get_position = method_pointer(transform, "get_position_Injected", 2);
    g_methods.get_main = method_pointer(camera, "get_main", 0);
    g_methods.get_main_managed = g_methods.get_main;
    // get_main_Injected is the icall behind Camera.main and returns the native
    // camera pointer directly - no managed thread state needed, unlike get_main.
    g_methods.get_main_native = method_pointer(camera, "get_main_Injected", 0);
    // (IntPtr _unity_self, in Vector3 world, int eye, out Vector3 screen)
    g_methods.world_to_screen = method_pointer(camera, "WorldToScreenPoint_Injected", 4);

    void *animation = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                        (uint64_t)(uintptr_t)"UnityEngine.AnimationModule.dll");
    void *animation_image = animation != NULL
                                ? (void *)win_call1(g_exports.assembly_get_image,
                                                    (uint64_t)(uintptr_t)animation)
                                : NULL;
    void *animator = animation_image != NULL
                         ? (void *)win_call3(g_exports.class_from_name,
                                             (uint64_t)(uintptr_t)animation_image,
                                             (uint64_t)(uintptr_t)"UnityEngine",
                                             (uint64_t)(uintptr_t)"Animator")
                         : NULL;
    g_methods.get_bone_transform = method_pointer(animator, "GetBoneTransform", 1);
    // Must be the _Injected form: the managed getters need a thread state and
    // crashed the game, exactly like ServerManager.StartGame did.
    g_methods.get_rotation = method_pointer(transform, "get_rotation_Injected", 2);
    g_game_object_class = NULL;
    void *game_object = (void *)win_call3(g_exports.class_from_name,
                                          (uint64_t)(uintptr_t)core_image,
                                          (uint64_t)(uintptr_t)"UnityEngine",
                                          (uint64_t)(uintptr_t)"GameObject");
    g_methods.gameobject_get_transform =
        method_pointer(game_object, "get_transform_Injected", 1);
    g_game_object_class = game_object;
    // GetComponentFastPath(Type, IntPtr result): the native fast path writes the
    // component pointer into the passed slot - no managed allocation, no
    // runtime_invoke (which needs an attached thread and crashes here).
    g_methods.get_component_fast =
        method_pointer(game_object, "GetComponentFastPath", 2);
    // Menu input through Unity's own API: no Win32, no raw input hooks.
    void *input_assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                             (uint64_t)(uintptr_t)"UnityEngine.InputLegacyModule.dll");
    void *input_image = input_assembly != NULL
                            ? (void *)win_call1(g_exports.assembly_get_image,
                                                (uint64_t)(uintptr_t)input_assembly)
                            : NULL;
    // Cursor lives in CoreModule (Input is in InputLegacyModule).
    void *cursor_class = (void *)win_call3(g_exports.class_from_name,
                                           (uint64_t)(uintptr_t)core_image,
                                           (uint64_t)(uintptr_t)"UnityEngine",
                                           (uint64_t)(uintptr_t)"Cursor");
    void *input_class = input_image != NULL
                            ? (void *)win_call3(g_exports.class_from_name,
                                                (uint64_t)(uintptr_t)input_image,
                                                (uint64_t)(uintptr_t)"UnityEngine",
                                                (uint64_t)(uintptr_t)"Input")
                            : NULL;
    g_methods.cursor_set_lock = method_pointer(cursor_class, "set_lockState", 1);
    g_methods.cursor_set_visible = method_pointer(cursor_class, "set_visible", 1);
    g_methods.input_key_down = method_pointer(input_class, "GetKeyDownInt", 1);
    g_methods.input_mouse_down = method_pointer(input_class, "GetMouseButtonDown", 1);
    g_methods.input_mouse_position = method_pointer(input_class, "get_mousePosition", 0);
    g_methods.input_key = method_pointer(input_class, "GetKeyInt", 1);
    bridge_log("bridge: menu input keyInt %p keyDown %p mouseButton %p",
               g_methods.input_key, g_methods.input_key_down, g_methods.input_mouse);
    g_methods.input_mouse = method_pointer(input_class, "GetMouseButton", 1);
    // Brightness (F10): UnityEngine.Rendering.Universal.ColorAdjustments, the
    // post-exposure parameter of the game's volume profiles.
    {
        void *urp = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                      (uint64_t)(uintptr_t)"Unity.RenderPipelines.Universal.Runtime.dll");
        void *urp_image = urp != NULL
                              ? (void *)win_call1(g_exports.assembly_get_image,
                                                  (uint64_t)(uintptr_t)urp)
                              : NULL;
        g_color_adjustments_class =
            urp_image != NULL
                ? (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)urp_image,
                                    (uint64_t)(uintptr_t)"UnityEngine.Rendering.Universal",
                                    (uint64_t)(uintptr_t)"ColorAdjustments")
                : NULL;
        bridge_log("bridge: ColorAdjustments class %p", g_color_adjustments_class);
    }
    g_win_create_thread = utf8_iat_address(
        "UnityPlayer.dll", "KERNEL32.dll", "CreateThread");
    bridge_log("bridge: menu thread CreateThread %p", g_win_create_thread);
    bridge_log("bridge: menu api lock %p visible %p key %p mouse %p pos %p",
               g_methods.cursor_set_lock, g_methods.cursor_set_visible,
               g_methods.input_key_down, g_methods.input_mouse_down,
               g_methods.input_mouse_position);
    // Light components, for the brightness cheat: their intensity lives in the
    // native object, but the managed getter/setter are thin icall wrappers.
    void *light_class = (void *)win_call3(g_exports.class_from_name,
                                          (uint64_t)(uintptr_t)core_image,
                                          (uint64_t)(uintptr_t)"UnityEngine",
                                          (uint64_t)(uintptr_t)"Light");
    {
        void *assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                           (uint64_t)(uintptr_t)"Assembly-CSharp.dll");
        void *image = assembly != NULL
                          ? (void *)win_call1(g_exports.assembly_get_image,
                                              (uint64_t)(uintptr_t)assembly)
                          : NULL;
        if (image != NULL) {
            g_clip_class = (void *)win_call3(g_exports.class_from_name,
                                             (uint64_t)(uintptr_t)image,
                                             (uint64_t)(uintptr_t)"",
                                             (uint64_t)(uintptr_t)"ClipDistanceController");
            if (g_clip_class == NULL) {
                g_clip_class = (void *)win_call3(g_exports.class_from_name,
                                                 (uint64_t)(uintptr_t)image,
                                                 (uint64_t)(uintptr_t)"Game",
                                                 (uint64_t)(uintptr_t)"ClipDistanceController");
            }
        }
        bridge_log("bridge: ClipDistanceController class %p", g_clip_class);
    }
    g_methods.light_get_intensity = method_pointer(light_class, "get_intensity", 0);
    g_methods.light_set_intensity = method_pointer(light_class, "set_intensity", 1);
    g_methods.light_set_range = method_pointer(light_class, "set_range", 1);
    g_methods.light_set_enabled = method_pointer(light_class, "set_enabled", 1);
    g_light_class = light_class;
    bridge_log("bridge: Light class %p get %p set %p", light_class,
               g_methods.light_get_intensity, g_methods.light_set_intensity);

    g_methods.get_child_count = method_pointer(transform, "get_childCount", 0);
    g_methods.get_child = method_pointer(transform, "GetChild", 1);
    g_methods.get_parent = method_pointer(transform, "get_parent", 0);
    g_methods.get_game_object = method_pointer(component, "get_gameObject", 0);
    g_methods.get_active_self = method_pointer(game_object, "get_activeSelf", 0);
    void *object_class = (void *)win_call3(g_exports.class_from_name,
                                           (uint64_t)(uintptr_t)core_image,
                                           (uint64_t)(uintptr_t)"UnityEngine",
                                           (uint64_t)(uintptr_t)"Object");
    g_object_class = object_class;
    g_methods.get_name = method_pointer(object_class, "get_name", 0);
    bridge_log("bridge: hier methods count %p child %p parent %p go %p name %p",
               g_methods.get_child_count, g_methods.get_child, g_methods.get_parent,
               g_methods.get_game_object, g_methods.get_name);
    g_methods.get_pixel_width = method_pointer(camera, "get_pixelWidth_Injected", 1);
    g_methods.get_pixel_height = method_pointer(camera, "get_pixelHeight_Injected", 1);
    bridge_log("bridge: pixel getters %p %p", g_methods.get_pixel_width,
               g_methods.get_pixel_height);
    bridge_log("bridge: animator %p, GetBoneTransform %p", animator,
               g_methods.get_bone_transform);
    {
        void *assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                           (uint64_t)(uintptr_t)"Assembly-CSharp.dll");
        void *image = assembly != NULL
                          ? (void *)win_call1(g_exports.assembly_get_image,
                                              (uint64_t)(uintptr_t)assembly)
                          : NULL;
        void *player_anim = image != NULL
                                ? (void *)win_call3(g_exports.class_from_name,
                                                    (uint64_t)(uintptr_t)image,
                                                    (uint64_t)(uintptr_t)"",
                                                    (uint64_t)(uintptr_t)"PlayerCharacterAnimations")
                                : NULL;
        if (player_anim != NULL) {
            g_methods.get_animator = method_pointer(player_anim, "get_Animator", 0);
        }
        bridge_log("bridge: PlayerCharacterAnimations %p get_Animator %p", player_anim,
                   g_methods.get_animator);
    }
    bridge_log("bridge: methods transform %p position %p main %p native %p project %p",
               g_methods.get_transform, g_methods.get_position, g_methods.get_main,
               g_methods.get_main_native, g_methods.world_to_screen);
    if (g_methods.get_transform == NULL || g_methods.get_position == NULL ||
        g_methods.get_main == NULL || g_methods.world_to_screen == NULL) {
        return 0;
    }
    if (g_region_count == 0) {
        load_regions();
    }
    // Resolved from here on: a detour fired during the hook installation must not
    // re-enter resolve_il2cpp and swap the pointers twice.
    g_resolved = 1;

    // Hook the main-thread update so managed calls can be queued from the render
    // thread.
    {
        void *assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                           (uint64_t)(uintptr_t)"Assembly-CSharp.dll");
        void *image = assembly != NULL
                          ? (void *)win_call1(g_exports.assembly_get_image,
                                              (uint64_t)(uintptr_t)assembly)
                          : NULL;
        void *klass = image != NULL
                          ? (void *)win_call3(g_exports.class_from_name,
                                              (uint64_t)(uintptr_t)image,
                                              (uint64_t)(uintptr_t)"",
                                              (uint64_t)(uintptr_t)"LocalPCPlayer")
                          : NULL;
        if (klass != NULL) {
            install_update_hook(klass);
        } else {
            bridge_log("unityhook: LocalPCPlayer class not found");
        }
        if (klass != NULL) {
            void *emf = (void *)win_call3(g_exports.class_from_name,
                                          (uint64_t)(uintptr_t)image,
                                          (uint64_t)(uintptr_t)"",
                                          (uint64_t)(uintptr_t)"EMF");
            if (emf != NULL) {
                void *original = swap_method_pointer(emf, "Update", (void *)&emf_update_detour,
                                                     &g_original_emf_update);
                if (original != NULL) {
                    bridge_log("unityhook: EMF.Update hooked (original %p)", original);
                } else {
                    bridge_log("unityhook: EMF.Update hook failed");
                }
            } else {
                bridge_log("unityhook: EMF class not found");
            }
        }
    }
    // Bone evidence: remember the DNAEvidence instance when the game spawns it.
    {
        void *assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                           (uint64_t)(uintptr_t)"Assembly-CSharp.dll");
        void *image = assembly != NULL
                          ? (void *)win_call1(g_exports.assembly_get_image,
                                              (uint64_t)(uintptr_t)assembly)
                          : NULL;
        if (image != NULL) {
            void *dna = (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)image,
                                          (uint64_t)(uintptr_t)"",
                                          (uint64_t)(uintptr_t)"DNAEvidence");
            if (dna != NULL) {
                void *original = swap_method_pointer_argc(dna, "Spawn", 1,
                                                          (void *)&dna_spawn_detour,
                                                          &g_original_dna_spawn);
                bridge_log("unityhook: DNAEvidence.Spawn %s", original != NULL ? "hooked"
                                                                              : "hook failed");
            } else {
                bridge_log("unityhook: DNAEvidence class not found");
            }
            // Salt piles have no registry anywhere; the class is resolved here so
            // the state thread can scan instances without touching il2cpp.
            g_salt_class = (void *)win_call3(g_exports.class_from_name,
                                             (uint64_t)(uintptr_t)image,
                                             (uint64_t)(uintptr_t)"",
                                             (uint64_t)(uintptr_t)"SaltSpot");
            bridge_log("bridge: SaltSpot class %p", g_salt_class);
            g_candle_class = (void *)win_call3(g_exports.class_from_name,
                                               (uint64_t)(uintptr_t)image,
                                               (uint64_t)(uintptr_t)"",
                                               (uint64_t)(uintptr_t)"Candle");
            bridge_log("bridge: Candle class %p get_activeSelf %p", g_candle_class,
                       g_methods.get_active_self);
        }
    }
    g_resolved = 1;
    return 1;
}

static pthread_mutex_t g_resolve_mutex = PTHREAD_MUTEX_INITIALIZER;

// Serialised: resolve_il2cpp must run exactly once. A detour fired while the hooks
// are being installed used to enter it again, swap the pointers twice and call
// itself forever (the hang).
static int resolve_il2cpp(void) {
    if (g_resolved) {
        return 1;
    }
    // Never block the game's Update thread behind a resolution running on the
    // presenting thread: a try-lock means this tick is simply skipped.
    if (pthread_mutex_trylock(&g_resolve_mutex) != 0) {
        return g_resolved;
    }
    if (g_resolved) {
        pthread_mutex_unlock(&g_resolve_mutex);
        return 1;
    }
    const int result = resolve_il2cpp_locked();
    pthread_mutex_unlock(&g_resolve_mutex);
    return result;
}

// Everything below runs on the presenting thread, exactly like the hooks in
// the public Phasmophobia cheat do: attach that thread once (it is a Wine
// thread with a TEB, created by the game), then call the game's own APIs from
// the present callback. No foreign thread, no GC surprises: the existing
// PhasmoHook-Black does precisely this (UnityResolve::ThreadAttach in
// initializeImGui, game queries in GlobalDraw).
void bridge_poll(void) {
    static int attached = 0;
    if (!attached) {
        if (!resolve_il2cpp()) {
            return;
        }
        attached = 1;
    }

    static double last = 0.0;
    const double now = now_seconds();
    if (now - last < 0.1) {
        return;
    }
    last = now;
    update_camera_cache();
    if (g_phase_hint == 4) {
        update_candle_state();
        update_fingerprint_state();
    }

    const unsigned long long target = g_target;
    if (target == 0 || !object_alive(target)) {
        // Left the contract, or the ghost object is gone: nothing to point at.
        pthread_mutex_lock(&g_world_mutex);
        g_have_screen = 0;
        g_target_distance = 0.0f;
        pthread_mutex_unlock(&g_world_mutex);
        return;
    }

    const uint64_t transform = win_call1(g_methods.get_transform, (uint64_t)(uintptr_t)target);
    if (transform == 0) {
        return;
    }
    const uint64_t transform_native = read_pointer((uintptr_t)transform + 0x10);
    if (!native_alive(transform_native)) {
        return;
    }
    float position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, transform_native, (uint64_t)(uintptr_t)position);

    // No camera calls here: Camera.main is garbage without a thread attach and
    // passing it to WorldToScreenPoint crashed the game when the player left
    // the truck. The projection is done by hand from the head transform.
    pthread_mutex_lock(&g_world_mutex);
    g_world[0] = position[0];
    g_world[1] = position[1];
    g_world[2] = position[2];
    g_have_screen = 1;
    g_world_time = now;
    pthread_mutex_unlock(&g_world_mutex);

    // Diagnostics only: GhostInfo.activityMultiplier (+0x78) and the two floats on
    // GhostInteraction (+0x50/+0x54). Per-ghost tuning, not tells.
    {
        static double last_params_log = 0.0;
        const double params_now = now_seconds();
        if (params_now - last_params_log > 15.0) {
            last_params_log = params_now;
            const uint64_t info = read_pointer((uintptr_t)target + 0x38);
            const uint64_t interaction = read_pointer((uintptr_t)target + 0x50);
            float activity = 0.0f;
            float first = 0.0f;
            float second = 0.0f;
            if (object_alive(info)) {
                read_mem((uintptr_t)info + 0x78, &activity, sizeof(activity));
            }
            if (object_alive(interaction)) {
                read_mem((uintptr_t)interaction + 0x50, &first, sizeof(first));
                read_mem((uintptr_t)interaction + 0x54, &second, sizeof(second));
            }
            bridge_log("ghost params: activity %.2f interaction %.2f %.2f", (double)activity,
                       (double)first, (double)second);
        }
    }

    // Ghost speed, measured from successive positions: no managed calls (the
    // NavMeshAgent get_speed icall is not callable through a MethodInfo pointer in
    // this build and faulted). Teleports are ignored.
    {
        static float last_position[3];
        static int have_last = 0;
        static double last_time = 0.0;
        static float smoothed = 0.0f;
        if (!have_last) {
            memcpy(last_position, position, sizeof(last_position));
            last_time = now;
            have_last = 1;
        } else {
            const double dt = now - last_time;
            if (dt > 0.02) {
                const float dx = position[0] - last_position[0];
                const float dy = position[1] - last_position[1];
                const float dz = position[2] - last_position[2];
                const float distance = sqrtf(dx * dx + dy * dy + dz * dz);
                const float instant = distance / (float)dt;
                if (isfinite(instant) && instant >= 0.0f && instant < 20.0f) {
                    smoothed = g_ghost_agent_speed_valid ? (0.6f * smoothed + 0.4f * instant)
                                                         : instant;
                    g_ghost_agent_speed = smoothed;
                    g_ghost_agent_speed_valid = 1;
                }
                memcpy(last_position, position, sizeof(last_position));
                last_time = now;
            }
        }
    }

    // Distance to the local player, computed here because this is the main thread.
    if (g_player != 0 && object_alive(g_player)) {
        const uint64_t player_transform = win_call1(g_methods.get_transform, g_player);
        if (player_transform != 0) {
            const uint64_t player_native = read_pointer((uintptr_t)player_transform + 0x10);
            if (native_alive(player_native)) {
                float player_position[3] = {0.0f, 0.0f, 0.0f};
                win_call2(g_methods.get_position, player_native,
                          (uint64_t)(uintptr_t)player_position);
                const float dx = position[0] - player_position[0];
                const float dy = position[1] - player_position[1];
                const float dz = position[2] - player_position[2];
                if (isfinite(dx) && isfinite(dy) && isfinite(dz)) {
                    const float distance = sqrtf(dx * dx + dy * dy + dz * dz);
                    pthread_mutex_lock(&g_world_mutex);
                    g_target_distance = distance;
                    pthread_mutex_unlock(&g_world_mutex);
                }
            }
        }
    }

    // Bone evidence position, resolved here because managed calls are only safe
    // on the game's own thread.
    if (g_bone_enabled) {
        static double last_bone_log = 0.0;
        const int log_now = now_seconds() - last_bone_log > 2.0;
        if (g_bone_instance == 0) {
            g_bone_have = 0;
            if (log_now) {
                last_bone_log = now_seconds();
                bridge_log("bone: highlight on, no bone known yet");
            }
        } else if (!object_alive(g_bone_instance)) {
            // Picked up or destroyed: forget the marker in the same tick.
            g_bone_have = 0;
            if (log_now) {
                last_bone_log = now_seconds();
                bridge_log("bone: instance %p is gone", (void *)g_bone_instance);
            }
        } else if (!class_name_contains(g_bone_instance, "DNAEvidence")) {
            g_bone_have = 0;
            if (log_now) {
                last_bone_log = now_seconds();
                bridge_log("bone: instance %p is not DNAEvidence", (void *)g_bone_instance);
            }
        } else {
        const uint64_t bone = g_bone_instance;
        {
            const uint64_t bone_transform = win_call1(g_methods.get_transform, bone);
            if (bone_transform != 0) {
                const uint64_t bone_native = read_pointer((uintptr_t)bone_transform + 0x10);
                if (native_alive(bone_native)) {
                    float bone_position[3] = {0.0f, 0.0f, 0.0f};
                    win_call2(g_methods.get_position, bone_native,
                              (uint64_t)(uintptr_t)bone_position);
                    if (finite3(bone_position)) {
                        pthread_mutex_lock(&g_world_mutex);
                        g_bone_world[0] = bone_position[0];
                        g_bone_world[1] = bone_position[1];
                        g_bone_world[2] = bone_position[2];
                        g_bone_have = 1;
                        pthread_mutex_unlock(&g_world_mutex);
                        if (log_now) {
                            last_bone_log = now_seconds();
                            bridge_log("bone: world %.2f %.2f %.2f", (double)bone_position[0],
                                       (double)bone_position[1], (double)bone_position[2]);
                        }
                    }
                }
            }
        }
        }
    }

    // Cursed possessions: resolve each world position on the main thread.
    if (g_cursed_enabled) {
        for (int i = 0; i < g_cursed_count; ++i) {
            const uint64_t item = g_cursed_objects[i];
            if (item == 0 || !object_alive(item)) {
                pthread_mutex_lock(&g_world_mutex);
                g_cursed_have[i] = 0;
                pthread_mutex_unlock(&g_world_mutex);
                continue;
            }
            const uint64_t item_transform = win_call1(g_methods.get_transform, item);
            if (item_transform == 0) {
                g_cursed_have[i] = 0;
                continue;
            }
            const uint64_t item_native = read_pointer((uintptr_t)item_transform + 0x10);
            if (!native_alive(item_native)) {
                g_cursed_have[i] = 0;
                continue;
            }
            float item_position[3] = {0.0f, 0.0f, 0.0f};
            win_call2(g_methods.get_position, item_native, (uint64_t)(uintptr_t)item_position);
            if (!finite3(item_position)) {
                g_cursed_have[i] = 0;
                continue;
            }
            pthread_mutex_lock(&g_world_mutex);
            g_cursed_world[i][0] = item_position[0];
            g_cursed_world[i][1] = item_position[1];
            g_cursed_world[i][2] = item_position[2];
            g_cursed_have[i] = 1;
            pthread_mutex_unlock(&g_world_mutex);
        }
    }

    // Fuse box position.
    if (g_fuse_enabled && g_fuse_object != 0) {
        const uint64_t fuse = g_fuse_object;
        if (object_alive(fuse) && class_name_contains(fuse, "FuseBox")) {
            const uint64_t fuse_transform = win_call1(g_methods.get_transform, fuse);
            if (fuse_transform != 0) {
                const uint64_t fuse_native = read_pointer((uintptr_t)fuse_transform + 0x10);
                if (native_alive(fuse_native)) {
                    float fuse_position[3] = {0.0f, 0.0f, 0.0f};
                    win_call2(g_methods.get_position, fuse_native,
                              (uint64_t)(uintptr_t)fuse_position);
                    if (finite3(fuse_position)) {
                        pthread_mutex_lock(&g_world_mutex);
                        memcpy(g_fuse_world, fuse_position, sizeof(g_fuse_world));
                        g_fuse_have = 1;
                        pthread_mutex_unlock(&g_world_mutex);
                    }
                }
            }
        } else {
            pthread_mutex_lock(&g_world_mutex);
            g_fuse_have = 0;
            pthread_mutex_unlock(&g_world_mutex);
        }
    }

    static int probes = 0;
    if (probes++ < 5) {
        bridge_log("bridge: world %.2f %.2f %.2f", position[0], position[1], position[2]);
    }

    // Hook Camera.Render once and report the camera it hands us: its transform
    // must sit at the player's head.
    // Off by default: the inline hook on get_pixelWidth froze the game once the
    // ghost appeared. PHASMO_VK_HOOK=1 enables it for experiments.
    static int hook_tried = 0;
    if (!hook_tried) {
        hook_tried = 1;
        const char *enable = getenv("PHASMO_VK_HOOK");
        if (enable != NULL && enable[0] == '1') {
            install_camera_hook();
        } else {
            bridge_log("hook: disabled (PHASMO_VK_HOOK=1 to try it)");
        }
    }
    static double last_hook_log = 0.0;
    const double now_hook = now_seconds();
    if (camera_hook_value != 0 && object_alive(camera_hook_value) &&
        now_hook - last_hook_log > 3.0) {
        last_hook_log = now_hook;
        float camera_position[3] = {0.0f, 0.0f, 0.0f};
        const uint64_t transform =
            win_call1(g_methods.get_transform, (uint64_t)camera_hook_value);
        if (transform != 0) {
            win_call2(g_methods.get_position, read_pointer((uintptr_t)transform + 0x10),
                      (uint64_t)(uintptr_t)camera_position);
        }
        bridge_log("hook: camera %p at %.2f %.2f %.2f", (void *)camera_hook_value,
                   camera_position[0], camera_position[1], camera_position[2]);
    }
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// --- manual projection ------------------------------------------------------
// The camera handle cannot be obtained without attaching to il2cpp (which
// freezes this build), so the view is rebuilt from the player's own transform:
// position, rotation, a fixed eye height and a field of view.

static float g_fov_degrees = 90.0f;
static int g_fov_loaded = 0;

static void load_fov(void) {
    if (g_fov_loaded) {
        return;
    }
    g_fov_loaded = 1;
    const char *value = getenv("PHASMO_VK_FOV");
    if (value != NULL) {
        const float parsed = (float)atof(value);
        if (parsed > 20.0f && parsed < 170.0f) {
            g_fov_degrees = parsed;
        }
    }
}

static void rotate_by_quaternion(const float q[4], const float v[3], float out[3]) {
    // v' = v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float tx = 2.0f * (qy * v[2] - qz * v[1]);
    const float ty = 2.0f * (qz * v[0] - qx * v[2]);
    const float tz = 2.0f * (qx * v[1] - qy * v[0]);
    out[0] = v[0] + qw * tx + (qy * tz - qz * ty);
    out[1] = v[1] + qw * ty + (qz * tx - qx * tz);
    out[2] = v[2] + qw * tz + (qx * ty - qy * tx);
}

static int project_view(const float eye[3], const float right[3], const float up[3],
                        const float forward[3], float tan_half, float aspect, float width,
                        float height, const float point[3], float *screen_x, float *screen_y) {
    const float dx = point[0] - eye[0];
    const float dy = point[1] - eye[1];
    const float dz = point[2] - eye[2];
    const float x = dx * right[0] + dy * right[1] + dz * right[2];
    const float y = dx * up[0] + dy * up[1] + dz * up[2];
    const float z = dx * forward[0] + dy * forward[1] + dz * forward[2];
    if (z <= 0.05f) {
        return 0;
    }
    const float ndc_x = (x / z) / (tan_half * aspect);
    const float ndc_y = (y / z) / tan_half;
    *screen_x = (ndc_x * 0.5f + 0.5f) * width;
    *screen_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * height;
    return 1;
}

// Fills out[] with screen-space segments: x1,y1,x2,y2 per bone pair.

// Scans the native Camera object for 4x4 matrices and logs them together with
// the camera position implied by each of them. Pure memory reads.
static void dump_camera_matrices(uint64_t native, const float camera_position[3]) {
    static int dumped = 0;
    if (dumped >= 2 || native == 0) {
        return;
    }
    ++dumped;
    uint8_t *data = malloc(0x4000);
    if (data == NULL) {
        return;
    }
    if (!read_mem((uintptr_t)native, data, 0x4000)) {
        free(data);
        return;
    }
    int views = 0;
    int projections = 0;
    for (size_t off = 0; off + 64 <= 0x4000; off += 4) {
        float m[16];
        memcpy(m, data + off, sizeof(m));
        if (fabsf(m[15] - 1.0f) < 0.001f) {
            // Rows as stored.
            const float *r0 = m, *r1 = m + 4, *r2 = m + 8;
            const float l0 = r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2];
            const float l1 = r1[0] * r1[0] + r1[1] * r1[1] + r1[2] * r1[2];
            const float l2 = r2[0] * r2[0] + r2[1] * r2[1] + r2[2] * r2[2];
            const float d01 = r0[0] * r1[0] + r0[1] * r1[1] + r0[2] * r1[2];
            const float d02 = r0[0] * r2[0] + r0[1] * r2[1] + r0[2] * r2[2];
            const float d12 = r1[0] * r2[0] + r1[1] * r2[1] + r1[2] * r2[2];
            if (fabsf(l0 - 1.0f) < 0.01f && fabsf(l1 - 1.0f) < 0.01f &&
                fabsf(l2 - 1.0f) < 0.01f && fabsf(d01) < 0.02f && fabsf(d02) < 0.02f &&
                fabsf(d12) < 0.02f && views < 6) {
                ++views;
                // position = -R^T * t
                const float px = -(r0[0] * m[3] + r1[0] * m[7] + r2[0] * m[11]);
                const float py = -(r0[1] * m[3] + r1[1] * m[7] + r2[1] * m[11]);
                const float pz = -(r0[2] * m[3] + r1[2] * m[7] + r2[2] * m[11]);
                bridge_log("matrix@%zx rows-pos %.2f %.2f %.2f (cam %.2f %.2f %.2f)",
                           off, px, py, pz, camera_position[0], camera_position[1],
                           camera_position[2]);
                bridge_log("matrix@%zx  %g %g %g %g | %g %g %g %g | %g %g %g %g | "
                           "%g %g %g %g",
                           off, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8],
                           m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
            }
        }
        if (fabsf(m[15]) < 0.001f && fabsf(m[11] + 1.0f) < 0.01f && projections < 4) {
            ++projections;
            bridge_log("proj@%zx  %g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g",
                       off, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9],
                       m[10], m[11], m[12], m[13], m[14], m[15]);
        }
    }
    free(data);
    bridge_log("matrix scan: %d view candidates, %d projection candidates", views,
               projections);
}


// The native Camera keeps its worldToCameraMatrix and projectionMatrix inline;
// both are found once by shape and then re-read per frame (they change with the
// camera). Pure memory reads - no managed call is involved in projecting a
// joint, which is what made WorldToScreenPoint unreliable from this thread.
static int camera_matrix_offsets(uint64_t native, size_t *view_offset,
                                 size_t *projection_offset, const float camera_position[3]) {
    uint8_t *data = malloc(0x4000);
    if (data == NULL) {
        return 0;
    }
    if (!read_mem((uintptr_t)native, data, 0x4000)) {
        free(data);
        return 0;
    }
    int found_view = 0;
    int found_projection = 0;
    size_t view = 0;
    size_t projection = 0;
    for (size_t off = 0; off + 64 <= 0x4000; off += 4) {
        float m[16];
        memcpy(m, data + off, sizeof(m));
        if (!found_view && fabsf(m[15] - 1.0f) < 0.001f) {
            const float *r0 = m, *r1 = m + 4, *r2 = m + 8;
            const float l0 = r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2];
            const float l1 = r1[0] * r1[0] + r1[1] * r1[1] + r1[2] * r1[2];
            const float l2 = r2[0] * r2[0] + r2[1] * r2[1] + r2[2] * r2[2];
            const float d01 = r0[0] * r1[0] + r0[1] * r1[1] + r0[2] * r1[2];
            const float d02 = r0[0] * r2[0] + r0[1] * r2[1] + r0[2] * r2[2];
            const float d12 = r1[0] * r2[0] + r1[1] * r2[1] + r1[2] * r2[2];
            const int orthonormal = fabsf(l0 - 1.0f) < 0.01f && fabsf(l1 - 1.0f) < 0.01f &&
                                    fabsf(l2 - 1.0f) < 0.01f && fabsf(d01) < 0.02f &&
                                    fabsf(d02) < 0.02f && fabsf(d12) < 0.02f;
            if (orthonormal) {
                // Row-vector form: the translation lives in the last row. The
                // camera's own position must satisfy p * R + t = 0.
                const float px = -(m[0] * camera_position[0] + m[4] * camera_position[1] +
                                   m[8] * camera_position[2]);
                const float py = -(m[1] * camera_position[0] + m[5] * camera_position[1] +
                                   m[9] * camera_position[2]);
                const float pz = -(m[2] * camera_position[0] + m[6] * camera_position[1] +
                                   m[10] * camera_position[2]);
                const int matches = fabsf(px - m[12]) < 0.5f && fabsf(py - m[13]) < 0.5f &&
                                    fabsf(pz - m[14]) < 0.5f;
                if (matches) {
                    found_view = 1;
                    view = off;
                }
            }
        }
        if (!found_projection && fabsf(m[15]) < 0.001f && fabsf(m[11] + 1.0f) < 0.01f &&
            fabsf(m[14]) > 0.0001f && m[0] > 0.01f && m[5] > 0.01f) {
            found_projection = 1;
            projection = off;
        }
    }
    free(data);
    if (!found_view || !found_projection) {
        return 0;
    }
    *view_offset = view;
    *projection_offset = projection;
    return 1;
}

// Projects a world point through the camera's own matrices (row-vector form,
// exactly how Unity builds them). Returns 0 when the point is behind the camera.
static int project_with_matrices(const float view[16], const float projection[16],
                                 float pixel_width, float pixel_height,
                                 const float point[3], float *screen_x, float *screen_y) {
    const float vx = view[0] * point[0] + view[4] * point[1] + view[8] * point[2] + view[12];
    const float vy = view[1] * point[0] + view[5] * point[1] + view[9] * point[2] + view[13];
    const float vz = view[2] * point[0] + view[6] * point[1] + view[10] * point[2] + view[14];
    if (vz > -0.05f) {
        return 0;  // Unity camera space looks down -Z
    }
    const float clip_x = projection[0] * vx + projection[4] * vy + projection[8] * vz +
                         projection[12];
    const float clip_y = projection[1] * vx + projection[5] * vy + projection[9] * vz +
                         projection[13];
    const float clip_w = projection[3] * vx + projection[7] * vy + projection[11] * vz +
                         projection[15];
    if (clip_w <= 0.0001f) {
        return 0;
    }
    const float ndc_x = clip_x / clip_w;
    const float ndc_y = clip_y / clip_w;
    *screen_x = (ndc_x * 0.5f + 0.5f) * pixel_width;
    *screen_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * pixel_height;
    return 1;
}

// A managed component is only usable while its native object exists: after a
// contract ends the ghost objects stay in memory as destroyed shells, and a
// native call on one of those kills the game.
static int object_alive(uint64_t object) {
    if (object == 0 || !in_region_refresh((uintptr_t)object, 0, 0)) {
        return 0;
    }
    const uint64_t klass = read_pointer((uintptr_t)object);
    if (klass == 0 || !in_region_refresh((uintptr_t)klass, 0, 0)) {
        return 0;
    }
    return read_pointer((uintptr_t)object + 0x10) != 0;
}

// --- main-thread trampoline --------------------------------------------------
// The present thread must not call managed code. Bone collection is queued and
// executed from a hook on LocalPCPlayer.Update, which Unity calls on the main
// thread every frame.

static volatile int g_job_bones = 0;
static volatile int g_job_skeleton = 0;
static volatile int g_job_fullbright = -1;
static float g_bone_cache[21 * 6];
static int g_bone_cache_count = 0;
static unsigned g_bone_generation = 0;
static pthread_mutex_t g_bone_mutex = PTHREAD_MUTEX_INITIALIZER;
static void *g_original_update = NULL;

// --- EMF interaction markers -------------------------------------------------
// The game spawns an EMF component at a ghost interaction; hooking its Update
// gives the instance and its world position while the interaction is visible.

typedef struct {
    uint64_t instance;
    double timestamp;
    double first_seen;
    double position_time;
    float position[3];
    int strength;
    float last_d0;
    float counted_d0;
} EmfRecord;

static EmfRecord g_emf_records[32];
static int g_emf_record_count = 0;
static pthread_mutex_t g_emf_mutex = PTHREAD_MUTEX_INITIALIZER;
// Every interaction restarts the EMF component's own timer at 5.00; counting
// those restarts gives the interaction rate without any managed call.
static volatile unsigned g_interaction_count = 0;

unsigned bridge_interaction_count(void) { return g_interaction_count; }

static void record_emf(uint64_t instance, double now) {
    if (instance == 0) {
        return;
    }
    pthread_mutex_lock(&g_emf_mutex);
    int slot = -1;
    for (int i = 0; i < g_emf_record_count; ++i) {
        if (g_emf_records[i].instance == instance) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        // Reuse a stale slot: otherwise the table filled up after 32 distinct EMF
        // components and no new interaction was ever recorded again.
        for (int i = 0; i < g_emf_record_count; ++i) {
            if (now - g_emf_records[i].timestamp > 1.0) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        if (g_emf_record_count >= 32) {
            pthread_mutex_unlock(&g_emf_mutex);
            return;
        }
        slot = g_emf_record_count++;
    }
    if (g_emf_records[slot].instance != instance) {
        memset(&g_emf_records[slot], 0, sizeof(EmfRecord));
        g_emf_records[slot].instance = instance;
        g_emf_records[slot].first_seen = now;
    }
    // Only bookkeeping here: this runs inside EMF.Update, and calling back into
    // Unity from there deadlocked. The position is resolved later from our own
    // Update hook. Reading the timer is a plain memory read.
    float timer_d0 = 0.0f;
    if (read_mem((uintptr_t)instance + 0xd0, &timer_d0, sizeof(timer_d0)) &&
        timer_d0 > g_emf_records[slot].counted_d0 + 1.0f) {
        g_emf_records[slot].counted_d0 = timer_d0;
        ++g_interaction_count;
    }
    g_emf_records[slot].timestamp = now;
    pthread_mutex_unlock(&g_emf_mutex);
}

// Resolves the positions of active EMF records. Runs from LocalPCPlayer.Update,
// not from inside EMF.Update.
static void update_emf_positions(void) {
    uint64_t pending[32];
    int pending_count = 0;
    const double now = now_seconds();
    pthread_mutex_lock(&g_emf_mutex);
    for (int i = 0; i < g_emf_record_count && pending_count < 32; ++i) {
        EmfRecord *record = &g_emf_records[i];
        if (now - record->timestamp > 20.0) {
            continue;
        }
        // The interaction point does not move: resolve it once per interaction.
        if (record->position_time != 0.0) {
            continue;
        }
        record->position_time = now;
        pending[pending_count++] = record->instance;
        if (pending_count >= 4) {
            break;
        }
    }
    pthread_mutex_unlock(&g_emf_mutex);
    for (int i = 0; i < pending_count; ++i) {
        const uint64_t instance = pending[i];
        const uint64_t transform = win_call1(g_methods.get_transform, instance);
        if (transform == 0) {
            continue;
        }
        const uint64_t native = read_pointer((uintptr_t)transform + 0x10);
        if (!native_alive(native)) {
            continue;
        }
        float position[3] = {0.0f, 0.0f, 0.0f};
        win_call2(g_methods.get_position, native, (uint64_t)(uintptr_t)position);
        if (!finite3(position)) {
            continue;
        }
        int strength = 0;
        read_mem((uintptr_t)instance + 0x28, &strength, sizeof(strength));
        float timer_cc = 0.0f;
        float timer_d0 = 0.0f;
        read_mem((uintptr_t)instance + 0xcc, &timer_cc, sizeof(timer_cc));
        read_mem((uintptr_t)instance + 0xd0, &timer_d0, sizeof(timer_d0));
        bridge_log("emf: strength %d cc %.2f d0 %.2f", strength, timer_cc, timer_d0);
        pthread_mutex_lock(&g_emf_mutex);
        for (int k = 0; k < g_emf_record_count; ++k) {
            if (g_emf_records[k].instance == instance) {
                memcpy(g_emf_records[k].position, position, sizeof(position));
                g_emf_records[k].strength = strength;
                break;
            }
        }
        pthread_mutex_unlock(&g_emf_mutex);
    }
}

static void MS_ABI_ATTR emf_update_detour(void *self) {
    crash_set_phase("hook-emf");
    record_emf((uint64_t)self, now_seconds());
    if (g_original_emf_update != NULL) {
        ((UpdateThunk)g_original_emf_update)(self);
    }
}

static void MS_ABI_ATTR dna_spawn_detour(void *self, int32_t arg) {
    // Called on the main thread when a bone is spawned; only store the instance.
    if (self != NULL) {
        g_bone_instance = (uint64_t)self;
        g_bone_have = 0;
        bridge_log("bone: DNAEvidence.Spawn instance %p", self);
    }
    if (g_original_dna_spawn != NULL) {
        ((SpawnThunk)g_original_dna_spawn)(self, arg);
    }
}

void bridge_set_bone_highlight(int enabled) { g_bone_enabled = enabled; }

void bridge_set_cursed_highlight(int enabled) { g_cursed_enabled = enabled; }

void bridge_set_phase(int phase) {
    const int previous = g_phase_hint;
    g_phase_hint = phase;
    if (phase != previous) {
        // Any phase change invalidates the remote player skeletons: the lobby ->
        // loading -> contract transition destroys the old avatars, and a stale
        // skeleton must not survive it.
        reset_player_bones();
    }
    if (phase != 4 && previous == 4) {
        // Left the contract: forget everything that belonged to it.
        pthread_mutex_lock(&g_world_mutex);
        g_have_screen = 0;
        g_target_distance = 0.0f;
        g_bone_have = 0;
        g_fuse_have = 0;
        g_ghost_agent_speed_valid = 0;
        memset((void *)g_cursed_have, 0, sizeof(g_cursed_have));
        g_cursed_count = 0;
        pthread_mutex_unlock(&g_world_mutex);
        reset_player_bones();
    }
}

void bridge_set_fuse_enabled(int enabled) { g_fuse_enabled = enabled; }

void bridge_set_fuse_object(unsigned long long object) {
    pthread_mutex_lock(&g_world_mutex);
    if (object == 0) {
        g_fuse_object = 0;
        g_fuse_have = 0;
    } else if ((uint64_t)object != g_fuse_object) {
        g_fuse_object = (uint64_t)object;
        g_fuse_have = 0;
    }
    pthread_mutex_unlock(&g_world_mutex);
}

// FuseBox.isOn at +0x90: Jinn only speeds up while the fuse is on.
int bridge_fuse_state(int *is_on) {
    if (is_on == NULL) {
        return 0;
    }
    pthread_mutex_lock(&g_world_mutex);
    const uint64_t fuse = g_fuse_object;
    pthread_mutex_unlock(&g_world_mutex);
    if (fuse == 0 || !object_alive(fuse)) {
        return 0;
    }
    unsigned char value = 0;
    if (!read_mem((uintptr_t)fuse + 0x90, &value, 1)) {
        return 0;
    }
    *is_on = value != 0;
    return 1;
}

int bridge_fuse_snapshot(float *out) {
    if (out == NULL || !g_fuse_enabled) {
        return 0;
    }
    pthread_mutex_lock(&g_world_mutex);
    const int have = g_fuse_have;
    if (have) {
        memcpy(out, g_fuse_world, sizeof(g_fuse_world));
    }
    pthread_mutex_unlock(&g_world_mutex);
    return have;
}

void bridge_set_cursed(const unsigned long long *objects, int count) {
    if (count < 0) {
        count = 0;
    }
    if (count > CURSED_MAX) {
        count = CURSED_MAX;
    }
    pthread_mutex_lock(&g_world_mutex);
    int changed = count != g_cursed_count;
    for (int i = 0; i < count; ++i) {
        if (objects[i] == 0) {
            count = i;
            changed = 1;
            break;
        }
        if (g_cursed_objects[i] != objects[i]) {
            changed = 1;
        }
        g_cursed_objects[i] = objects[i];
    }
    if (changed) {
        memset((void *)g_cursed_have, 0, sizeof(g_cursed_have));
        g_cursed_count = count;
    }
    pthread_mutex_unlock(&g_world_mutex);
}

void bridge_cursed_flags(const unsigned char *flags, int count) {
    if (flags == NULL || count <= 0) {
        return;
    }
    if (count > CURSED_MAX) {
        count = CURSED_MAX;
    }
    pthread_mutex_lock(&g_world_mutex);
    memcpy(g_cursed_flags, flags, (size_t)count);
    pthread_mutex_unlock(&g_world_mutex);
}

int bridge_cursed_snapshot(float *out, int max_entries) {
    if (out == NULL || !g_cursed_enabled || max_entries <= 0) {
        return 0;
    }
    int count = 0;
    pthread_mutex_lock(&g_world_mutex);
    for (int i = 0; i < g_cursed_count && count < max_entries; ++i) {
        if (!g_cursed_have[i]) {
            continue;
        }
        float *entry = out + count * 5;
        entry[0] = g_cursed_world[i][0];
        entry[1] = g_cursed_world[i][1];
        entry[2] = g_cursed_world[i][2];
        entry[3] = (float)i;
        entry[4] = (float)g_cursed_flags[i];
        ++count;
    }
    pthread_mutex_unlock(&g_world_mutex);
    return count;
}

// Fallback source: the bone object read from EvidenceController.instance (+0x38).
// Called from the background state thread, so it only stores the pointer.
void bridge_set_bone_object(unsigned long long object) {
    // Zero means "there is no bone right now"; a stale pointer must not keep the
    // marker alive after the pickup.
    pthread_mutex_lock(&g_world_mutex);
    if (object == 0) {
        g_bone_instance = 0;
        g_bone_have = 0;
    } else if ((uint64_t)object != g_bone_instance) {
        g_bone_instance = (uint64_t)object;
        g_bone_have = 0;
    }
    pthread_mutex_unlock(&g_world_mutex);
}

int bridge_bone_snapshot(float *out) {
    if (out == NULL || !g_bone_enabled) {
        return 0;
    }
    pthread_mutex_lock(&g_world_mutex);
    const int have = g_bone_have;
    if (have) {
        memcpy(out, g_bone_world, sizeof(g_bone_world));
    }
    pthread_mutex_unlock(&g_world_mutex);
    return have;
}

// Snapshot for the renderer: 7 floats per entry
// (x, y, z, remaining, strength, timer_cc, timer_d0).
int bridge_emf_snapshot(float *out, int max_entries) {
    if (out == NULL || max_entries <= 0) {
        return 0;
    }
    const double now = now_seconds();
    int count = 0;
    pthread_mutex_lock(&g_emf_mutex);
    for (int i = 0; i < g_emf_record_count && count < max_entries; ++i) {
        const double age = now - g_emf_records[i].timestamp;
        // The EMF.Update hook refreshes the timestamp every frame while the
        // component is alive; a stale record is a destroyed/pooled instance and
        // must not keep a marker on screen.
        if (age < 0.0 || age > 1.0 || g_emf_records[i].position_time == 0.0) {
            continue;
        }
        float *entry = out + count * 7;
        entry[0] = g_emf_records[i].position[0];
        entry[1] = g_emf_records[i].position[1];
        entry[2] = g_emf_records[i].position[2];
        entry[3] = (float)(20.0 - age);
        entry[4] = (float)g_emf_records[i].strength;
        float timer_cc = 0.0f;
        float timer_d0 = 0.0f;
        read_mem((uintptr_t)g_emf_records[i].instance + 0xcc, &timer_cc, sizeof(timer_cc));
        read_mem((uintptr_t)g_emf_records[i].instance + 0xd0, &timer_d0, sizeof(timer_d0));
        // A jump back to 5.00 means a new interaction on a reused component.
        if (timer_d0 > g_emf_records[i].last_d0 + 1.0f) {
            g_emf_records[i].first_seen = now;
            g_emf_records[i].position_time = 0.0;
        }
        g_emf_records[i].last_d0 = timer_d0;
        // +0xD0 is the game's own countdown (5 s). Our own age is used as a
        // fallback: if the game value stalls, the marker must still expire.
        float remaining = timer_d0;
        const float own = (float)(5.0 - (now - g_emf_records[i].first_seen));
        if (own < remaining) {
            remaining = own;
        }
        if (remaining <= 0.0f) {
            continue;
        }
        entry[5] = timer_cc;
        entry[6] = remaining;
        ++count;
    }
    pthread_mutex_unlock(&g_emf_mutex);
    return count;
}

// Returns the original pointer of a hooked method, or NULL.
static void *swap_method_pointer_argc(void *klass, const char *name, int argc, void *detour,
                                      void **original_out) {
    if (klass == NULL || detour == NULL || original_out == NULL || *original_out != NULL) {
        return NULL;
    }
    void *method = (void *)win_call3(g_exports.class_get_method_from_name,
                                     (uint64_t)(uintptr_t)klass, (uint64_t)(uintptr_t)name,
                                     (uint64_t)argc);
    if (method == NULL) {
        return NULL;
    }
    void *original = NULL;
    if (!read_mem((uintptr_t)method, &original, sizeof(original)) || original == NULL) {
        return NULL;
    }
    // Publish the original before the detour can run: otherwise the very first
    // call would jump to a NULL pointer.
    *original_out = original;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return NULL;
    }
    const ssize_t written = pwrite(fd, &detour, sizeof(detour), (off_t)(uintptr_t)method);
    close(fd);
    return written == (ssize_t)sizeof(detour) ? original : NULL;
}

static void *swap_method_pointer(void *klass, const char *name, void *detour,
                                 void **original_out) {
    return swap_method_pointer_argc(klass, name, 0, detour, original_out);
}

void bridge_request_bones(void) {
    g_job_skeleton = 1;
    g_job_bones = 1;
}

// Poll only: refreshes the ghost position/distance without collecting the bones.
void bridge_request_poll(void) { g_job_bones = 1; }

// Resolves the runtime and installs the main-thread hook. Called once from the
// presenting thread at the first skeleton request; afterwards every managed call
// happens on the hooked thread.
void bridge_prepare(void) {
    if (!g_resolved) {
        resolve_il2cpp();
    }
}

// --- player skeletons -------------------------------------------------------

static volatile uint64_t g_player_objects[PLAYER_MAX_OBJECTS];
static volatile int g_player_object_count = 0;
static volatile int g_job_players = 0;
static pthread_mutex_t g_player_bone_mutex = PTHREAD_MUTEX_INITIALIZER;
static float g_player_bone_cache[84 * 6];
static int g_player_valid[PLAYER_MAX_OBJECTS];
static float g_player_head[PLAYER_MAX_OBJECTS][3];
static float g_player_body[PLAYER_MAX_OBJECTS][3];

static int g_player_bone_count = 0;
static unsigned g_player_bone_generation = 0;

static void reset_player_bones(void) {
    pthread_mutex_lock(&g_player_bone_mutex);
    g_player_bone_count = 0;
    for (int i = 0; i < PLAYER_MAX_OBJECTS; ++i) {
        g_player_valid[i] = 0;
    }
    ++g_player_bone_generation;
    pthread_mutex_unlock(&g_player_bone_mutex);
}

void bridge_set_players(const unsigned long long *objects, int count) {
    if (objects == NULL || count < 0) {
        count = 0;
    }
    if (count > PLAYER_MAX_OBJECTS) {
        count = PLAYER_MAX_OBJECTS;
    }
    for (int i = 0; i < count; ++i) {
        g_player_objects[i] = objects[i];
    }
    g_player_object_count = count;
}

void bridge_request_player_bones(void) { g_job_players = 1; }

int bridge_cached_player_bones(float *out, int max_pairs, unsigned *generation) {
    pthread_mutex_lock(&g_player_bone_mutex);
    int count = g_player_bone_count;
    if (generation != NULL) {
        *generation = g_player_bone_generation;
    }
    if (count > max_pairs) {
        count = max_pairs;
    }
    if (out != NULL && count > 0) {
        memcpy(out, g_player_bone_cache, (size_t)count * 6 * sizeof(float));
    }
    pthread_mutex_unlock(&g_player_bone_mutex);
    return count;
}

int bridge_player_snapshot(float *out, int max_entries) {
    if (out == NULL || max_entries <= 0) {
        return 0;
    }
    pthread_mutex_lock(&g_player_bone_mutex);
    int count = 0;
    for (int i = 0; i < g_player_object_count && count < max_entries; ++i) {
        if (!g_player_valid[i]) {
            continue;
        }
        float *entry = out + count * 5;
        entry[0] = g_player_head[i][0];
        entry[1] = g_player_head[i][1];
        entry[2] = g_player_head[i][2];
        entry[3] = (float)i;
        entry[4] = 1.0f;
        ++count;
    }
    pthread_mutex_unlock(&g_player_bone_mutex);
    return count;
}

// Same pairs as the ghost, but for remote players: the animator comes from
// PlayerCharacterAnimations.get_Animator and the player transform is the sanity
// reference.
static void collect_player_bones(void) {
    float collected[84 * 6];
    float heads[PLAYER_MAX_OBJECTS][3];
    float bodies[PLAYER_MAX_OBJECTS][3];
    int valid[PLAYER_MAX_OBJECTS];
    memset(heads, 0, sizeof(heads));
    memset(bodies, 0, sizeof(bodies));
    memset(valid, 0, sizeof(valid));
    int pairs = 0;
    const size_t pair_count = sizeof(kBonePairs) / sizeof(kBonePairs[0]);
    if (g_methods.get_animator == NULL || g_methods.get_bone_transform == NULL ||
        g_methods.get_position == NULL) {
        return;
    }
    for (int p = 0; p < g_player_object_count && p < PLAYER_MAX_OBJECTS && pairs < 84; ++p) {
        const uint64_t object = g_player_objects[p];
        if (object == 0 || !object_alive(object) || !class_name_contains(object, "Player")) {
            continue;
        }
        const uint64_t animations = read_pointer((uintptr_t)object + 0xf8);
        if (!object_alive(animations) ||
            !class_name_contains(animations, "PlayerCharacterAnimations")) {
            continue;
        }
        const uint64_t animator = win_call1(g_methods.get_animator, animations);
        if (!object_alive(animator)) {
            continue;
        }
        const uint64_t transform = win_call1(g_methods.get_transform, object);
        if (transform == 0) {
            continue;
        }
        const uint64_t native = read_pointer((uintptr_t)transform + 0x10);
        if (!native_alive(native)) {
            continue;
        }
        float reference[3] = {0.0f, 0.0f, 0.0f};
        win_call2(g_methods.get_position, native, (uint64_t)(uintptr_t)reference);
        if (!finite3(reference)) {
            continue;
        }
        float head_position[3] = {reference[0], reference[1] + 1.6f, reference[2]};
        {
            const uint64_t head_bone = win_call2(g_methods.get_bone_transform, animator, 10);
            if (head_bone != 0) {
                const uint64_t head_native = read_pointer((uintptr_t)head_bone + 0x10);
                if (native_alive(head_native)) {
                    float value[3] = {0.0f, 0.0f, 0.0f};
                    win_call2(g_methods.get_position, head_native, (uint64_t)(uintptr_t)value);
                    if (finite3(value)) {
                        memcpy(head_position, value, sizeof(head_position));
                    }
                }
            }
        }
        memcpy(heads[p], head_position, sizeof(head_position));
        memcpy(bodies[p], reference, sizeof(reference));
        valid[p] = 1;
        for (size_t i = 0; i < pair_count && pairs < 84; ++i) {
            float world[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            int valid = 1;
            for (int endpoint = 0; endpoint < 2; ++endpoint) {
                const uint64_t bone = win_call2(g_methods.get_bone_transform, animator,
                                                (uint64_t)kBonePairs[i][endpoint]);
                if (bone == 0) {
                    valid = 0;
                    break;
                }
                const uint64_t bone_native = read_pointer((uintptr_t)bone + 0x10);
                if (!native_alive(bone_native)) {
                    valid = 0;
                    break;
                }
                win_call2(g_methods.get_position, bone_native,
                          (uint64_t)(uintptr_t)&world[endpoint * 3]);
                const float *point = &world[endpoint * 3];
                if (!finite3(point)) {
                    valid = 0;
                    break;
                }
                const float dx = point[0] - reference[0];
                const float dy = point[1] - reference[1];
                const float dz = point[2] - reference[2];
                if (dx * dx + dy * dy + dz * dz > 64.0f) {
                    valid = 0;
                    break;
                }
            }
            if (!valid) {
                continue;
            }
            memcpy(collected + pairs * 6, world, sizeof(world));
            ++pairs;
        }
    }
    pthread_mutex_lock(&g_player_bone_mutex);
    memcpy(g_player_bone_cache, collected, sizeof(collected));
    memcpy(g_player_head, heads, sizeof(heads));
    memcpy(g_player_body, bodies, sizeof(bodies));
    memcpy(g_player_valid, valid, sizeof(valid));
    g_player_bone_count = pairs;
    ++g_player_bone_generation;
    pthread_mutex_unlock(&g_player_bone_mutex);
}

int bridge_cached_bones(float *out, int max_pairs, unsigned *generation) {
    pthread_mutex_lock(&g_bone_mutex);
    int count = g_bone_cache_count;
    if (generation != NULL) {
        *generation = g_bone_generation;
    }
    if (count > max_pairs) {
        count = max_pairs;
    }
    if (out != NULL && count > 0) {
        memcpy(out, g_bone_cache, (size_t)count * 6 * sizeof(float));
    }
    pthread_mutex_unlock(&g_bone_mutex);
    return count;
}

// --- fullbright (F10) -------------------------------------------------------

static uint64_t g_fb_lights[96];
static float g_fb_intensity[96];
static float g_fb_range[96];
static int g_fb_count = 0;

void bridge_request_fullbright(int enabled) { g_job_fullbright = enabled ? 1 : 0; }

static int apply_fullbright(int enabled) {
    if (!g_resolved || g_light_class == NULL || g_object_class == NULL) {
        return 0;
    }
    if (enabled && g_fb_count == 0) {
        // Walk the player's hierarchy and grab the Light component of every node
        // through GetComponentFastPath - no allocation, no FindObjectsOfType.
        if (g_player == 0 || !object_alive(g_player) || g_methods.get_component_fast == NULL ||
            g_exports.class_get_type == NULL) {
            bridge_log("fullbright: cannot walk the hierarchy");
            return 0;
        }
        const uint64_t start_transform = win_call1(g_methods.get_transform, g_player);
        if (start_transform == 0) {
            return 0;
        }
        uint64_t root = start_transform;
        for (int i = 0; i < 64; ++i) {
            const uint64_t parent = win_call1(g_methods.get_parent, root);
            if (parent == 0) {
                break;
            }
            root = parent;
        }
        void *type = (void *)win_call1(g_exports.class_get_type, (uint64_t)g_light_class);
        if (type == NULL) {
            bridge_log("fullbright: no System.Type for Light");
            return 0;
        }
        bridge_log("fullbright: walking from %p", (void *)root);
        uint64_t stack[512];
        int stack_size = 0;
        stack[stack_size++] = root;
        int visited = 0;
        while (stack_size > 0 && g_fb_count < 96 && visited < 600) {
            const uint64_t transform = stack[--stack_size];
            ++visited;
            const uint64_t game_object = win_call1(g_methods.get_game_object, transform);
            if (game_object != 0) {
                void *component = NULL;
                win_call3(g_methods.get_component_fast, game_object, (uint64_t)(uintptr_t)type,
                          (uint64_t)(uintptr_t)&component);
                if (component != NULL && class_name_contains((uint64_t)component, "Light") &&
                    object_alive((uint64_t)component)) {
                    const uint64_t native = read_pointer((uintptr_t)component + 0x10);
                    if (native_alive(native)) {
                        g_fb_lights[g_fb_count] = native;
                        read_mem((uintptr_t)native + 0xc8, &g_fb_intensity[g_fb_count],
                                 sizeof(float));
                        read_mem((uintptr_t)native + 0xcc, &g_fb_range[g_fb_count],
                                 sizeof(float));
                        ++g_fb_count;
                    }
                }
            }
            int children = 0;
            if (g_methods.get_child_count != NULL) {
                children = (int)(win_call1(g_methods.get_child_count, transform) & 0xFFFF);
            }
            for (int i = 0; i < children && stack_size < 512; ++i) {
                const uint64_t child = win_call2(g_methods.get_child, transform, (uint64_t)i);
                if (child != 0) {
                    stack[stack_size++] = child;
                }
            }
        }
        bridge_log("fullbright: %d lights in %d nodes", g_fb_count, visited);
    }
    if (g_fb_count == 0) {
        return 0;
    }
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return 0;
    }
    for (int i = 0; i < g_fb_count; ++i) {
        float intensity = g_fb_intensity[i];
        float range = g_fb_range[i];
        if (enabled) {
            // Dim the sun, otherwise everything blows out.
            intensity = 255.0f;
            range = 50.0f;
        }
        pwrite(fd, &intensity, sizeof(intensity), (off_t)(g_fb_lights[i] + 0xc8));
        pwrite(fd, &range, sizeof(range), (off_t)(g_fb_lights[i] + 0xcc));
    }
    close(fd);
    bridge_log("fullbright: %s %d lights", enabled ? "on" : "off", g_fb_count);
    return g_fb_count;
}

static void run_jobs(void) {
    crash_set_phase("job-run");
    if (g_job_fullbright >= 0) {
        const int enabled = g_job_fullbright;
        g_job_fullbright = -1;
        apply_fullbright(enabled);
    }
    if (g_job_players) {
        g_job_players = 0;
        crash_set_phase("job-player-bones");
        // Refreshes the camera cache too: player skeletons also render in the
        // lobby, where no ghost bone job runs.
        bridge_poll();
        collect_player_bones();
    }

    if (!g_job_bones) {
        return;
    }
    g_job_bones = 0;
    crash_set_phase("job-poll");
    bridge_poll();
    update_emf_positions();
    if (!g_job_skeleton) {
        return;
    }
    g_job_skeleton = 0;
    crash_set_phase("job-bones");
    float world[21 * 6] = {0.0f};
    const int pairs = bridge_collect_bones(world, 21);
    pthread_mutex_lock(&g_bone_mutex);
    memcpy(g_bone_cache, world, sizeof(world));
    g_bone_cache_count = pairs;
    ++g_bone_generation;
    pthread_mutex_unlock(&g_bone_mutex);
}

typedef void(MS_ABI_ATTR *UpdateThunk)(void *self);

static void MS_ABI_ATTR unity_update_detour(void *self) {
    crash_set_phase("hook-update");
    run_jobs();
    if (g_original_update != NULL) {
        ((UpdateThunk)g_original_update)(self);
    }
}

// The hook is installed by swapping the function pointer inside the MethodInfo -
// a data write, no code patching, so a prologue with RIP-relative instructions
// cannot break. Unity invokes Update through this pointer.
static void install_update_hook(void *klass) {
    if (klass == NULL || g_original_update != NULL) {
        return;
    }
    void *method = (void *)win_call3(g_exports.class_get_method_from_name,
                                     (uint64_t)(uintptr_t)klass, (uint64_t)(uintptr_t)"Update",
                                     0);
    if (method == NULL) {
        bridge_log("unityhook: Update MethodInfo not found");
        return;
    }
    void *original = NULL;
    if (!read_mem((uintptr_t)method, &original, sizeof(original)) || original == NULL) {
        bridge_log("unityhook: Update has no method pointer");
        return;
    }
    g_original_update = original;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return;
    }
    void *detour = (void *)&unity_update_detour;
    const ssize_t written = pwrite(fd, &detour, sizeof(detour), (off_t)(uintptr_t)method);
    close(fd);
    if (written != (ssize_t)sizeof(detour)) {
        bridge_log("unityhook: writing the method pointer failed");
        return;
    }
    bridge_log("unityhook: Update %p -> %p (was %p)", (void *)method, detour, original);
}

static int finite3(const float *value) {
    return isfinite(value[0]) && isfinite(value[1]) && isfinite(value[2]);
}

static void log_object(const char *label, uint64_t object) {
    char name[80];
    memset(name, 0, sizeof(name));
    uint64_t cached = 0;
    if (object != 0) {
        const uint64_t klass = read_pointer((uintptr_t)object);
        if (klass != 0) {
            const uint64_t klass_name = read_pointer((uintptr_t)klass + 0x10);
            if (klass_name != 0) {
                read_mem((uintptr_t)klass_name, name, sizeof(name) - 1);
            }
        }
        cached = read_pointer((uintptr_t)object + 0x10);
    }
    bridge_log("bones:   %s %p (%s) cached %p", label, (void *)object, name,
               (void *)cached);
}

static void bone_fail(const char *reason) {
    static double last = 0.0;
    const double now = now_seconds();
    if (now - last < 2.0) {
        return;
    }
    last = now;
    bridge_log("bones: %s", reason);
}

int bridge_collect_bones(float *out_world, int max_pairs) {
    if (!g_resolved || g_target == 0 || g_methods.get_bone_transform == NULL) {
        bone_fail("bridge not resolved or no target");
        return 0;
    }
    if (out_world == NULL || max_pairs <= 0) {
        return 0;
    }
    if (!object_alive(g_target) || !object_alive(g_player)) {
        bone_fail("target or player is a dead object");
        return 0;
    }
    if (!class_name_contains(g_target, "Ghost")) {
        bone_fail("target is not a ghost");
        return 0;  // the cached target is the player, not a ghost
    }
    // +0x60 is the assigned GhostModel. +0x70/+0x78 are GhostModel[] arrays (the
    // male/female pools), not models: using them here only produced garbage.
    const uint64_t model = read_pointer((uintptr_t)g_target + 0x60);
    if (!object_alive(model)) {
        static double last_dump = 0.0;
        const double dump_now = now_seconds();
        if (dump_now - last_dump > 5.0) {
            last_dump = dump_now;
            log_object("ghost", g_target);
            log_object("ghost+0x38", read_pointer((uintptr_t)g_target + 0x38));
            log_object("ghost+0x50", read_pointer((uintptr_t)g_target + 0x50));
            log_object("ghost+0x58", read_pointer((uintptr_t)g_target + 0x58));
            log_object("ghost+0x60", read_pointer((uintptr_t)g_target + 0x60));
            log_object("ghost+0x70", read_pointer((uintptr_t)g_target + 0x70));
            log_object("ghost+0x78", read_pointer((uintptr_t)g_target + 0x78));
        }
        bone_fail("no live ghost model");
        return 0;
    }
    const uint64_t animator = read_pointer((uintptr_t)model + 0x50);
    if (!object_alive(animator)) {
        bone_fail("ghost model has no live animator");
        return 0;
    }
    // The ghost's own transform is the reference point: a bone that is not within a
    // few metres of it is a stale or wrong bone and must not be drawn.
    const uint64_t ghost_transform = win_call1(g_methods.get_transform, g_target);
    if (ghost_transform == 0) {
        bone_fail("ghost has no transform");
        return 0;
    }
    const uint64_t ghost_native = read_pointer((uintptr_t)ghost_transform + 0x10);
    if (!native_alive(ghost_native)) {
        bone_fail("ghost transform is not native");
        return 0;
    }
    float ghost_position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, ghost_native, (uint64_t)(uintptr_t)ghost_position);
    if (!finite3(ghost_position)) {
        return 0;
    }
    const size_t pair_count = sizeof(kBonePairs) / sizeof(kBonePairs[0]);
    int pairs = 0;
    for (size_t i = 0; i < pair_count && pairs < max_pairs; ++i) {
        float world[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        int valid = 1;
        for (int endpoint = 0; endpoint < 2; ++endpoint) {
            const uint64_t bone = win_call2(g_methods.get_bone_transform, animator,
                                            (uint64_t)kBonePairs[i][endpoint]);
            if (bone == 0) {
                valid = 0;
                break;
            }
            const uint64_t bone_native = read_pointer((uintptr_t)bone + 0x10);
            if (!native_alive(bone_native)) {
                valid = 0;
                break;
            }
            win_call2(g_methods.get_position, bone_native,
                      (uint64_t)(uintptr_t)&world[endpoint * 3]);
            const float *point = &world[endpoint * 3];
            if (!finite3(point)) {
                valid = 0;
                break;
            }
            const float dx = point[0] - ghost_position[0];
            const float dy = point[1] - ghost_position[1];
            const float dz = point[2] - ghost_position[2];
            if (dx * dx + dy * dy + dz * dz > 64.0f) {
                valid = 0;  // more than 8 m from the ghost: not this skeleton
                break;
            }
        }
        if (!valid) {
            continue;
        }
        memcpy(out_world + pairs * 6, world, sizeof(world));
        ++pairs;
    }
    if (pairs == 0) {
        bone_fail("no valid bone pairs");
    }
    return pairs;
}

// Projects cached world-space bone pairs. Only memory reads and arithmetic, so
// it can run every frame while the bones themselves are recollected at 25 Hz -
// that is what keeps the skeleton glued to the camera instead of lagging behind.
// Camera matrices: the offsets and the pixel size are discovered on the main
// thread (they need managed getters), then the presenting thread only reads the
// matrices out of the camera object - no managed calls off the game thread.
static pthread_mutex_t g_world_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile float g_ghost_agent_speed = 0.0f;
static volatile int g_ghost_agent_speed_valid = 0;
static pthread_mutex_t g_camera_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_camera_native = 0;
static size_t g_camera_view_offset = 0;
static size_t g_camera_projection_offset = 0;
static float g_camera_pixel_width = 0.0f;
static float g_camera_pixel_height = 0.0f;
static int g_camera_ready = 0;

// Main thread only. Cheap when the camera did not change.
static void update_camera_cache(void) {
    const uint64_t camera_object = g_camera_override;
    if (camera_object == 0 || !object_alive(camera_object)) {
        pthread_mutex_lock(&g_camera_mutex);
        g_camera_ready = 0;
        pthread_mutex_unlock(&g_camera_mutex);
        return;
    }
    const uint64_t native = read_pointer((uintptr_t)camera_object + 0x10);
    if (!native_alive(native)) {
        pthread_mutex_lock(&g_camera_mutex);
        g_camera_ready = 0;
        pthread_mutex_unlock(&g_camera_mutex);
        return;
    }
    static uint64_t cached_native = 0;
    static size_t view_offset = 0;
    static size_t projection_offset = 0;
    static float pixel_width = 0.0f;
    static float pixel_height = 0.0f;
    static int have_offsets = 0;
    if ((native != cached_native || !have_offsets || pixel_width < 1.0f) &&
        g_methods.get_transform != NULL) {
        have_offsets = 0;
        cached_native = native;
        pixel_width = 0.0f;
        pixel_height = 0.0f;
        const uint64_t transform = win_call1(g_methods.get_transform, camera_object);
        if (transform != 0) {
            const uint64_t transform_native = read_pointer((uintptr_t)transform + 0x10);
            if (native_alive(transform_native)) {
                float position[3] = {0.0f, 0.0f, 0.0f};
                win_call2(g_methods.get_position, transform_native,
                          (uint64_t)(uintptr_t)position);
                if (finite3(position) && camera_matrix_offsets(native, &view_offset,
                                                               &projection_offset, position)) {
                    have_offsets = 1;
                }
            }
        }
        if (have_offsets && g_methods.get_pixel_width != NULL &&
            g_methods.get_pixel_height != NULL) {
            const float width = (float)(int32_t)win_call1(g_methods.get_pixel_width, native);
            const float height = (float)(int32_t)win_call1(g_methods.get_pixel_height, native);
            if (width >= 1.0f && height >= 1.0f && width < 16384.0f && height < 16384.0f) {
                pixel_width = width;
                pixel_height = height;
            }
        }
        bridge_log("camera: matrices at view +0x%zx proj +0x%zx, pixel %.0fx%.0f",
                   view_offset, projection_offset, pixel_width, pixel_height);
    }
    pthread_mutex_lock(&g_camera_mutex);
    g_camera_native = native;
    g_camera_view_offset = view_offset;
    g_camera_projection_offset = projection_offset;
    g_camera_pixel_width = pixel_width;
    g_camera_pixel_height = pixel_height;
    g_camera_ready = have_offsets && pixel_width >= 1.0f && pixel_height >= 1.0f ? 1 : 0;
    pthread_mutex_unlock(&g_camera_mutex);
}

int bridge_project_bones(const float *world, int pairs, float *out, int max_segments,
                         float screen_width, float screen_height) {
    if (!g_resolved || world == NULL || out == NULL || pairs <= 0 || max_segments <= 0) {
        return 0;
    }
    if (!(screen_width >= 1.0f) || !(screen_height >= 1.0f) || !isfinite(screen_width) ||
        !isfinite(screen_height)) {
        return 0;
    }
    pthread_mutex_lock(&g_camera_mutex);
    const uint64_t camera_native = g_camera_native;
    const size_t view_offset = g_camera_view_offset;
    const size_t projection_offset = g_camera_projection_offset;
    const float pixel_width = g_camera_pixel_width;
    const float pixel_height = g_camera_pixel_height;
    const int ready = g_camera_ready;
    pthread_mutex_unlock(&g_camera_mutex);
    if (!ready || !native_alive(camera_native)) {
        return 0;
    }
    float view_matrix[16];
    float projection_matrix[16];
    if (!read_mem((uintptr_t)camera_native + view_offset, view_matrix, sizeof(view_matrix)) ||
        !read_mem((uintptr_t)camera_native + projection_offset, projection_matrix,
                  sizeof(projection_matrix))) {
        return 0;
    }

    int written = 0;
    for (int i = 0; i < pairs && written < max_segments; ++i) {
        const float *pair = world + i * 6;
        if (!finite3(pair) || !finite3(pair + 3)) {
            continue;
        }
        float screen[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        int valid = 1;
        for (int endpoint = 0; endpoint < 2; ++endpoint) {
            float pixel_x = 0.0f;
            float pixel_y = 0.0f;
            if (!project_with_matrices(view_matrix, projection_matrix, pixel_width,
                                       pixel_height, pair + endpoint * 3, &pixel_x,
                                       &pixel_y)) {
                valid = 0;
                break;
            }
            const float projected_x = pixel_x * (screen_width / pixel_width);
            const float projected_y = pixel_y * (screen_height / pixel_height);
            if (!isfinite(projected_x) || !isfinite(projected_y) ||
                projected_x < -10000.0f || projected_x > 10000.0f ||
                projected_y < -10000.0f || projected_y > 10000.0f) {
                valid = 0;
                break;
            }
            screen[endpoint * 2] = projected_x;
            screen[endpoint * 2 + 1] = projected_y;
        }
        if (!valid) {
            continue;
        }
        memcpy(out + written * 4, screen, sizeof(screen));
        ++written;
    }
    return written;
}

// Managed class name of an object, e.g. "GhostAI". Used to be sure a cached
// pointer still refers to the type the code assumes.
static int class_name_contains(uint64_t object, const char *needle) {
    if (object == 0) {
        return 0;
    }
    const uint64_t klass = read_pointer((uintptr_t)object);
    if (klass == 0) {
        return 0;
    }
    const uint64_t name = read_pointer((uintptr_t)klass + 0x10);
    if (name == 0) {
        return 0;
    }
    char buffer[64] = {0};
    if (!read_mem((uintptr_t)name, buffer, sizeof(buffer) - 1)) {
        return 0;
    }
    return strstr(buffer, needle) != NULL;
}

// Managed class name of an object, for diagnostics ("GameObject", "Transform"...).
static void read_il2cpp_string(uint64_t string, char *out, size_t size) {
    out[0] = '\0';
    if (string == 0 || size < 2) {
        return;
    }
    int32_t length = 0;
    if (!read_mem((uintptr_t)string + 0x10, &length, sizeof(length))) {
        return;
    }
    if (length <= 0 || length > 200) {
        return;
    }
    const size_t bytes = (size_t)length * 2;
    char buffer[512];
    if (bytes >= sizeof(buffer)) {
        return;
    }
    if (!read_mem((uintptr_t)string + 0x14, buffer, bytes)) {
        return;
    }
    size_t index = 0;
    for (int32_t i = 0; i < length && index + 1 < size; ++i) {
        const unsigned char c = (unsigned char)buffer[i * 2];
        out[index++] = (c >= 0x20 && c <= 0x7e) ? (char)c : '?';
    }
    out[index] = '\0';
}

static const char *object_class_name(uint64_t object) {
    static char buffer[64];
    if (object == 0) {
        return "-";
    }
    const uint64_t klass = read_pointer((uintptr_t)object);
    if (klass == 0) {
        return "?";
    }
    const uint64_t name = read_pointer((uintptr_t)klass + 0x10);
    if (name == 0 || !read_mem((uintptr_t)name, buffer, sizeof(buffer) - 1)) {
        return "?";
    }
    buffer[sizeof(buffer) - 1] = '\0';
    for (char *c = buffer; *c != 0; ++c) {
        if (*c < 0x20 || *c > 0x7e) {
            *c = '?';
        }
    }
    return buffer;
}

// Native side of a managed component: usable only while the pointer is mapped.
static int native_alive(uint64_t native) {
    return native != 0 && in_region_refresh((uintptr_t)native, 0, 0) &&
           readable((uintptr_t)native, 8);
}

int bridge_skeleton(float *out, int max_segments, float screen_width, float screen_height) {
    float world[21 * 6] = {0.0f};
    const int pairs = bridge_collect_bones(world, 21);
    return bridge_project_bones(world, pairs, out, max_segments, screen_width, screen_height);
}

// Installs the inline hook on Camera.Render. Returns 1 on success.
static int install_camera_hook(void) {
    if (camera_hook_trampoline != NULL) {
        return 1;
    }
    // Camera.Render is not called by the SRP (URP renders the pipeline), so a
    // few entry points are tried in order; all of them take the camera in rcx.
    static const char *kTargets[] = {"get_pixelWidth", "get_pixelHeight", "Render",
                                     "get_depth", "get_fieldOfView"};
    void *render = NULL;
    const char *target_name = NULL;
    for (size_t i = 0; i < sizeof(kTargets) / sizeof(kTargets[0]); ++i) {
        void *candidate = method_pointer(g_camera_class, kTargets[i], 0);
        if (candidate != NULL) {
            render = candidate;
            target_name = kTargets[i];
            break;
        }
    }
    if (render == NULL) {
        bridge_log("hook: no camera method found to hook");
        return 0;
    }

    const uint8_t *target = (const uint8_t *)render;
    int length = 0;
    while (length < 12) {
        // The decoder reads ahead; a function ending on a page boundary would fault.
        if (!readable((uintptr_t)(target + length), 16)) {
            bridge_log("hook: prologue not readable at +%d", length);
            return 0;
        }
        hde64s decoded;
        const unsigned int step = hde64_disasm(target + length, &decoded);
        if (step == 0 || (decoded.flags & F_ERROR) != 0) {
            bridge_log("hook: hde64 failed at +%d (bytes %02x %02x %02x %02x)", length,
                       target[length], target[length + 1], target[length + 2],
                       target[length + 3]);
            return 0;
        }
        length += (int)step;
        if (length > 32) {
            bridge_log("hook: prologue too long");
            return 0;
        }
    }

    void *trampoline = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (trampoline == MAP_FAILED) {
        bridge_log("hook: mmap failed");
        return 0;
    }
    uint8_t *code = (uint8_t *)trampoline;
    memcpy(code, target, (size_t)length);
    code[length + 0] = 0x48;  // mov rax, imm64
    code[length + 1] = 0xB8;
    const uint64_t resume = (uint64_t)(uintptr_t)(target + length);
    memcpy(code + length + 2, &resume, sizeof(resume));
    code[length + 10] = 0xFF;  // jmp rax
    code[length + 11] = 0xE0;

    const long page = (long)((uintptr_t)target & ~0xFFFULL);
    if (mprotect((void *)page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        bridge_log("hook: mprotect failed");
        return 0;
    }
    uint8_t patch[12] = {0x48, 0xB8};
    const uint64_t detour = (uint64_t)(uintptr_t)&camera_hook;
    memcpy(patch + 2, &detour, sizeof(detour));
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    memcpy((void *)target, patch, sizeof(patch));
    mprotect((void *)page, 0x2000, PROT_READ | PROT_EXEC);
    __builtin___clear_cache((char *)target, (char *)target + 12);

    camera_hook_trampoline = trampoline;
    bridge_log("hook: Camera.%s %p patched (%d bytes), trampoline %p", target_name, render,
               length, trampoline);
    return 1;
}

// Collects managed objects of class `klass` that own a live native object.
static int find_instances_of(void *klass, uintptr_t *out, int capacity) {
    if (g_mem < 0 || klass == NULL || out == NULL) {
        return 0;
    }
    uint8_t *buffer = malloc(32u * 1024u * 1024u);
    if (buffer == NULL) {
        return 0;
    }
    int found = 0;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps != NULL) {
        char line[512];
        while (found < capacity && fgets(line, sizeof(line), maps) != NULL) {
            unsigned long start = 0;
            unsigned long end = 0;
            char perms[8] = "";
            if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3 || strchr(perms, 'w') == NULL) {
                continue;
            }
            for (uintptr_t position = start; position < end && found < capacity;) {
                const size_t size = (end - position) < (32u * 1024u * 1024u)
                                        ? (size_t)(end - position)
                                        : (32u * 1024u * 1024u);
                if (!read_mem(position, buffer, size)) {
                    break;
                }
                const uint64_t wanted = (uint64_t)(uintptr_t)klass;
                for (size_t offset = 0; offset + 8 <= size; offset += 8) {
                    uint64_t value = 0;
                    memcpy(&value, buffer + offset, sizeof(value));
                    if (value != wanted) {
                        continue;
                    }
                    const uintptr_t candidate = position + offset;
                    if (looks_like_object(candidate, klass)) {
                        out[found++] = candidate;
                        if (found >= capacity) {
                            break;
                        }
                    }
                }
                position += size;
            }
        }
        fclose(maps);
    }
    free(buffer);
    return found;
}

// Picks the camera whose transform sits closest to the player: that is the
// first person camera. Camera.main returned garbage here, so the instance is
// found by scanning for objects of the Camera class.
static void pick_player_camera(void) {
    if (g_camera_picked || g_camera_class == NULL || g_player == 0) {
        return;
    }
    if (g_region_count == 0) {
        load_regions();
    }
    const uint64_t player_transform = win_call1(g_methods.get_transform, g_player);
    if (player_transform == 0) {
        return;
    }
    const uint64_t player_transform_native =
        player_transform != 0 ? read_pointer((uintptr_t)player_transform + 0x10) : 0;
    if (!native_alive(player_transform_native)) {
        return;
    }
    float player_position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, player_transform_native,
              (uint64_t)(uintptr_t)player_position);

    uintptr_t candidates[32];
    const int count = find_instances_of(g_camera_class, candidates, 32);
    float best_distance = 4.0f;
    void *best = NULL;
    for (int i = 0; i < count; ++i) {
        if (!looks_like_object(candidates[i], g_camera_class)) {
            continue;
        }
        bridge_log("camera try %p (native %p)", (void *)candidates[i],
                   (void *)read_pointer(candidates[i] + 0x10));
        const uint64_t transform = win_call1(g_methods.get_transform, candidates[i]);
        if (transform == 0 || !in_region((uintptr_t)transform, 0, 0)) {
            continue;
        }
        float position[3] = {0.0f, 0.0f, 0.0f};
        win_call2(g_methods.get_position, read_pointer((uintptr_t)transform + 0x10),
                  (uint64_t)(uintptr_t)position);
        if (!readable(read_pointer((uintptr_t)transform + 0x10), 8)) {
            continue;
        }
        const float dx = position[0] - player_position[0];
        const float dy = position[1] - player_position[1];
        const float dz = position[2] - player_position[2];
        const float distance = dx * dx + dy * dy + dz * dz;
        bridge_log("camera candidate %p at %.2f %.2f %.2f (d2 %.2f)", (void *)candidates[i],
                   position[0], position[1], position[2], distance);
        if (distance < best_distance) {
            best_distance = distance;
            best = (void *)candidates[i];
        }
    }
    if (best != NULL) {
        g_camera = best;
        g_camera_picked = 1;
        bridge_log("camera: picked %p (d2 %.2f)", best, best_distance);
    }
}

// Scans writable memory for the first managed object whose class pointer is
// `klass` and which owns a live native object (a MonoBehaviour instance).
static uintptr_t find_instance_of(void *klass) {
    if (g_mem < 0 || klass == NULL) {
        return 0;
    }
    uint8_t *buffer = malloc(32u * 1024u * 1024u);
    if (buffer == NULL) {
        return 0;
    }
    uintptr_t found = 0;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps != NULL) {
        char line[512];
        while (found == 0 && fgets(line, sizeof(line), maps) != NULL) {
            unsigned long start = 0;
            unsigned long end = 0;
            char perms[8] = "";
            if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) != 3) {
                continue;
            }
            if (strchr(perms, 'w') == NULL) {
                continue;
            }
            for (uintptr_t position = start; position < end;) {
                const size_t size = (end - position) < (32u * 1024u * 1024u)
                                        ? (size_t)(end - position)
                                        : (32u * 1024u * 1024u);
                if (!read_mem(position, buffer, size)) {
                    break;
                }
                const uint64_t wanted = (uint64_t)(uintptr_t)klass;
                for (size_t offset = 0; offset + 8 <= size; offset += 8) {
                    uint64_t value = 0;
                    memcpy(&value, buffer + offset, sizeof(value));
                    if (value != wanted) {
                        continue;
                    }
                    const uintptr_t candidate = position + offset;
                    // A live component has a native pointer at +0x10.
                    if (read_pointer(candidate + 0x10) != 0) {
                        found = candidate;
                        break;
                    }
                }
                position += size;
            }
        }
        fclose(maps);
    }
    free(buffer);
    return found;
}

// Starts a contract from the menu: ServerManager.StartGame(), the same call the
// host makes when everyone votes. Returns 1 when the call was issued.
int bridge_start_contract(void) {
    if (g_mem < 0) {
        g_mem = open("/proc/self/mem", O_RDONLY);
    }
    if (!g_resolved) {
        return 0;
    }
    void *assembly = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                       (uint64_t)(uintptr_t)"Assembly-CSharp.dll");
    void *image = assembly != NULL
                      ? (void *)win_call1(g_exports.assembly_get_image, (uint64_t)(uintptr_t)assembly)
                      : NULL;
    if (image == NULL) {
        bridge_log("autostart: no Assembly-CSharp image");
        return 0;
    }
    void *klass = (void *)win_call3(g_exports.class_from_name, (uint64_t)(uintptr_t)image,
                                    (uint64_t)(uintptr_t)"",
                                    (uint64_t)(uintptr_t)"ServerManager");
    if (klass == NULL) {
        bridge_log("autostart: ServerManager class not found");
        return 0;
    }
    const uintptr_t instance = find_instance_of(klass);
    bridge_log("autostart: ServerManager %p instance %p", klass, (void *)instance);
    if (instance == 0 || !object_alive(instance)) {
        return 0;
    }
    void *start_game = method_pointer(klass, "StartGame", 0);
    if (start_game == NULL) {
        bridge_log("autostart: StartGame not found");
        return 0;
    }
    win_call1(start_game, instance);
    bridge_log("autostart: StartGame called");
    return 1;
}

// Finds every Camera object in memory (pure reads + vtable validation) and
// logs how each one projects the tracked ghost: the real first person camera is
// the one whose result lands on screen.
int bridge_find_camera(float screen_width, float screen_height) {
    if (g_camera_class == NULL || g_methods.world_to_screen == NULL || g_mem < 0) {
        return 0;
    }
    if (g_region_count == 0) {
        load_regions();
    }
    uintptr_t candidates[32];
    const int count = find_instances_of(g_camera_class, candidates, 32);
    bridge_log("findcam: %d camera objects", count);

    const uint64_t ghost_transform =
        g_target != 0 ? win_call1(g_methods.get_transform, g_target) : 0;
    float ghost[3] = {0.0f, 0.0f, 0.0f};
    if (ghost_transform != 0) {
        win_call2(g_methods.get_position, read_pointer((uintptr_t)ghost_transform + 0x10),
                  (uint64_t)(uintptr_t)ghost);
    }

    int best = -1;
    for (int i = 0; i < count; ++i) {
        const uint64_t native = read_pointer(candidates[i] + 0x10);
        float projected[3] = {0.0f, 0.0f, 0.0f};
        if (ghost_transform != 0) {
            win_call4(g_methods.world_to_screen, native, (uint64_t)(uintptr_t)ghost, 0,
                      (uint64_t)(uintptr_t)projected);
        }
        const int on_screen = projected[2] > 0.0f && projected[0] > 0.0f &&
                              projected[0] < screen_width && projected[1] > 0.0f &&
                              projected[1] < screen_height;
        float camera_position[3] = {0.0f, 0.0f, 0.0f};
        const uint64_t camera_transform = win_call1(g_methods.get_transform, candidates[i]);
        if (camera_transform != 0) {
            win_call2(g_methods.get_position,
                      read_pointer((uintptr_t)camera_transform + 0x10),
                      (uint64_t)(uintptr_t)camera_position);
        }
        bridge_log("findcam: %p native %p at %.2f %.2f %.2f ghost -> %.0f,%.0f z %.1f %s",
                   (void *)candidates[i], (void *)native, camera_position[0],
                   camera_position[1], camera_position[2], projected[0], projected[1],
                   projected[2], on_screen ? "ON SCREEN" : "");
        if (on_screen && best < 0) {
            best = i;
        }
    }
    if (best >= 0) {
        g_camera_override = candidates[best];
        bridge_log("findcam: picked %p", (void *)candidates[best]);
        return 1;
    }
    return 0;
}

// --- brightness (F10) -------------------------------------------------------

typedef struct {
    uint64_t parameter;
    int value_offset;
    uint8_t original_override;
    float original_value;
    float enabled_value;
} BrightnessTarget;

static BrightnessTarget g_brightness[16];
static int g_brightness_count = 0;

static int sane_float(float value) {
    return value == value && value > -1000.0f && value < 1000.0f;
}

// Adds one ColorAdjustments parameter (post exposure or contrast) to the list.
static void add_brightness_target(uint64_t parameter, float enabled_value) {
    if (g_brightness_count >= 16 || parameter == 0) {
        return;
    }
    if (!class_name_contains(parameter, "FloatParameter")) {
        return;
    }
    float at18 = 0.0f;
    float at14 = 0.0f;
    read_mem((uintptr_t)parameter + 0x18, &at18, sizeof(at18));
    read_mem((uintptr_t)parameter + 0x14, &at14, sizeof(at14));
    int value_offset = 0;
    if (sane_float(at18)) {
        value_offset = 0x18;
    } else if (sane_float(at14)) {
        value_offset = 0x14;
    }
    if (value_offset == 0) {
        return;
    }
    BrightnessTarget *target = &g_brightness[g_brightness_count++];
    target->parameter = parameter;
    target->value_offset = value_offset;
    unsigned char override_state = 0;
    read_mem((uintptr_t)parameter + 0x10, &override_state, sizeof(override_state));
    target->original_override = override_state;
    read_mem((uintptr_t)parameter + value_offset, &target->original_value,
             sizeof(target->original_value));
    target->enabled_value = enabled_value;
    bridge_log("brightness: %p param %p off 0x%x original %.2f -> %.2f",
               (void *)parameter, (void *)parameter, value_offset,
               target->original_value, enabled_value);
}

// --- light boost (F10) ------------------------------------------------------

typedef struct {
    uint64_t object;
    float original;
} LightTarget;

static LightTarget g_lights[64];
static int g_light_count = 0;

int bridge_lights_scan(void) {
    g_light_count = 0;
    if (!g_resolved || g_light_class == NULL || g_mem < 0 ||
        g_methods.light_get_intensity == NULL || g_methods.light_set_intensity == NULL) {
        return 0;
    }
    if (g_region_count == 0) {
        load_regions();
    }
    uintptr_t candidates[64];
    const int found = find_instances_of(g_light_class, candidates, 64);
    for (int i = 0; i < found && g_light_count < 64; ++i) {
        if (!class_name_contains(candidates[i], "Light") || !object_alive(candidates[i])) {
            continue;
        }
        const float intensity = win_call1_f(g_methods.light_get_intensity, candidates[i]);
        if (!(intensity == intensity) || intensity < 0.0f || intensity > 1000.0f) {
            continue;
        }
        g_lights[g_light_count].object = candidates[i];
        g_lights[g_light_count].original = intensity;
        ++g_light_count;
    }
    bridge_log("lights: %d of %d candidates", g_light_count, found);
    return g_light_count;
}

void bridge_lights_set(int enabled) {
    if (g_light_count == 0 || g_methods.light_set_intensity == NULL) {
        return;
    }
    int applied = 0;
    for (int i = 0; i < g_light_count; ++i) {
        if (!object_alive(g_lights[i].object)) {
            continue;
        }
        const float value = enabled ? 8.0f : g_lights[i].original;
        win_call2_f(g_methods.light_set_intensity, g_lights[i].object, value);
        ++applied;
    }
    bridge_log("lights: %s %d", enabled ? "boosted" : "restored", applied);
}

// Boosts the player's torch Light by writing the native fields directly. The
// dump showed +0xc8 == Torch.startIntensity (1.800) and +0xcc/+0x1e8 == 15.000
// (the range), so those are written instead of calling the crashing setters.
int bridge_torch_light(int enabled) {
    if (!g_resolved) {
        bridge_log("torch: bridge not resolved");
        return 0;
    }
    if (g_player == 0 || !object_alive(g_player)) {
        bridge_log("torch: player unavailable");
        return 0;
    }
    const uint64_t flashlight = read_pointer((uintptr_t)g_player + 0x170);
    if (!object_alive(flashlight)) {
        bridge_log("torch: no flashlight component");
        return 0;
    }
    const uint64_t torch = read_pointer((uintptr_t)flashlight + 0x38);
    if (!object_alive(torch)) {
        bridge_log("torch: nothing equipped");
        return 0;
    }
    const uint64_t light = read_pointer((uintptr_t)torch + 0x3d8);
    const uint64_t native = object_alive(light) ? read_pointer((uintptr_t)light + 0x10) : 0;
    if (!native_alive(native)) {
        bridge_log("torch: native light missing");
        return 0;
    }
    float start = 1.8f;
    read_mem((uintptr_t)torch + 0x448, &start, sizeof(start));
    if (start <= 0.0f || start > 100.0f) {
        start = 1.8f;
    }
    const float intensity = enabled ? 25.0f : start;
    const float range = enabled ? 120.0f : 15.0f;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return 0;
    }
    pwrite(fd, &intensity, sizeof(intensity), (off_t)(native + 0xc8));
    pwrite(fd, &range, sizeof(range), (off_t)(native + 0xcc));
    pwrite(fd, &range, sizeof(range), (off_t)(native + 0x1e8));
    close(fd);
    bridge_log("torch: native %p intensity %.2f range %.0f (%s)", (void *)native, intensity,
               range, enabled ? "boosted" : "restored");
    return 1;
}

// Read-only watch of the player's torch Light native object. The managed setters
// crash this build, so the intensity field has to be identified from its
// behaviour: run with PHASMO_LIGHT_WATCH=1, toggle the flashlight in game, and the
// float that changes is m_Intensity.
void bridge_light_watch(void) {
    if (!g_resolved || g_player == 0 || !object_alive(g_player)) {
        return;
    }
    const uint64_t flashlight = read_pointer((uintptr_t)g_player + 0x170);
    if (!object_alive(flashlight)) {
        return;
    }
    const uint64_t torch = read_pointer((uintptr_t)flashlight + 0x38);
    if (!object_alive(torch)) {
        return;
    }
    const uint64_t light = read_pointer((uintptr_t)torch + 0x3d8);
    const uint64_t native = object_alive(light) ? read_pointer((uintptr_t)light + 0x10) : 0;
    if (!native_alive(native)) {
        return;
    }
    float start = 0.0f;
    read_mem((uintptr_t)torch + 0x448, &start, sizeof(start));
    char line[1024] = "";
    size_t used = 0;
    used += snprintf(line + used, sizeof(line) - used, "lightwatch: native %p start %.3f",
                     (void *)native, start);
    uint8_t data[0x300];
    if (read_mem((uintptr_t)native, data, sizeof(data))) {
        for (size_t offset = 0; offset + 4 <= sizeof(data); offset += 4) {
            float value = 0.0f;
            memcpy(&value, data + offset, sizeof(value));
            if (!(value == value) || value < 0.001f || value > 300.0f) {
                continue;
            }
            if (used + 24 >= sizeof(line)) {
                break;
            }
            used += snprintf(line + used, sizeof(line) - used, " %zx=%.3f", offset, value);
        }
    }
    bridge_log("%s", line);
}

// Read-only dump of the camera's managed object graph (Component -> GameObject ->
// Transform) and of the native Transform, to find the Light components the game
// attaches around the player.
static void log_transform_node(uint64_t transform, int depth, int *budget) {
    if (transform == 0 || *budget <= 0 || depth > 3) {
        return;
    }
    --*budget;
    char name[128] = "";
    const uint64_t game_object =
        g_methods.get_game_object != NULL
            ? win_call1(g_methods.get_game_object, transform)
            : 0;
    if (game_object != 0 && g_methods.get_name != NULL) {
        read_il2cpp_string(win_call1(g_methods.get_name, game_object), name, sizeof(name));
    }
    int children = 0;
    if (g_methods.get_child_count != NULL) {
        children = (int)(win_call1(g_methods.get_child_count, transform) & 0xFFFF);
    }
    bridge_log("hier: %*s%s (%d children)", depth * 2, "", name[0] ? name : "?", children);
    for (int i = 0; i < children && *budget > 0; ++i) {
        if (g_methods.get_child == NULL) {
            break;
        }
        const uint64_t child = win_call2(g_methods.get_child, transform, (uint64_t)i);
        if (child == 0) {
            continue;
        }
        log_transform_node(child, depth + 1, budget);
    }
}

void bridge_hierarchy_dump(void) {
    if (!g_resolved || g_camera_override == 0 || !object_alive(g_camera_override)) {
        bridge_log("hier: no camera");
        return;
    }
    if (g_methods.get_game_object == NULL || g_methods.get_child_count == NULL ||
        g_methods.get_child == NULL || g_methods.get_name == NULL ||
        g_methods.get_parent == NULL) {
        bridge_log("hier: methods missing");
        return;
    }
    const uint64_t camera_transform = win_call1(g_methods.get_transform, g_camera_override);
    if (camera_transform == 0) {
        bridge_log("hier: camera has no transform");
        return;
    }
    // Climb to the scene root.
    uint64_t root = camera_transform;
    for (int i = 0; i < 64; ++i) {
        const uint64_t parent = win_call1(g_methods.get_parent, root);
        if (parent == 0) {
            break;
        }
        root = parent;
    }
    bridge_log("hier: root of the camera is %p", (void *)root);
    int budget = 200;
    log_transform_node(root, 0, &budget);
}

// Finds the Light component of a GameObject by reading its managed object:
// GameObjects keep an array of ComponentPair { Component*; int classID; }.
static uint64_t find_light_component(uint64_t game_object) {
    for (unsigned off = 0x10; off <= 0x80; off += 8) {
        const uint64_t value = read_pointer((uintptr_t)game_object + off);
        if (value == 0) {
            continue;
        }
        if (class_name_contains(value, "Light") && object_alive(value)) {
            return value;
        }
        int32_t length = 0;
        if (!read_mem((uintptr_t)value + 0x18, &length, sizeof(length))) {
            continue;
        }
        if (length <= 0 || length > 64) {
            continue;
        }
        for (int i = 0; i < length; ++i) {
            const uint64_t element = read_pointer((uintptr_t)value + 0x20 + (size_t)i * 8);
            if (element != 0 && class_name_contains(element, "Light") &&
                object_alive(element)) {
                return element;
            }
        }
    }
    return 0;
}

// Walks the player's hierarchy and collects the Light components named
// PCAreaLight / PCHeadLight. GetComponent goes through il2cpp_runtime_invoke so a
// managed exception cannot unwind into our frames.
static void collect_scene_light(uint64_t transform, const char *name, int depth, int *budget) {
    if (transform == 0 || *budget <= 0 || depth > 5 || g_scene_light_count >= 8) {
        return;
    }
    const uint64_t game_object = win_call1(g_methods.get_game_object, transform);
    if (game_object != 0) {
        const uint64_t component = find_light_component(game_object);
        if (component != 0) {
            int duplicate = 0;
            for (int i = 0; i < g_scene_light_count; ++i) {
                if (g_scene_lights[i] == component) {
                    duplicate = 1;
                    break;
                }
            }
            const uint64_t native =
                duplicate == 0 ? read_pointer((uintptr_t)component + 0x10) : 0;
            if (!duplicate && native_alive(native)) {
                g_scene_lights[g_scene_light_count] = component;
                g_scene_light_native[g_scene_light_count] = native;
                read_mem((uintptr_t)native + 0xc8, &g_scene_light_intensity[g_scene_light_count],
                         sizeof(float));
                read_mem((uintptr_t)native + 0xcc, &g_scene_light_range[g_scene_light_count],
                         sizeof(float));
                bridge_log("scenelight: %s native %p intensity %.2f range %.2f",
                           name != NULL && name[0] != 0 ? name : "?", (void *)native,
                           g_scene_light_intensity[g_scene_light_count],
                           g_scene_light_range[g_scene_light_count]);
                ++g_scene_light_count;
            }
        }
    }
    int children = 0;
    if (g_methods.get_child_count != NULL) {
        children = (int)(win_call1(g_methods.get_child_count, transform) & 0xFFFF);
    }
    for (int i = 0; i < children && *budget > 0; ++i) {
        const uint64_t child = win_call2(g_methods.get_child, transform, (uint64_t)i);
        if (child == 0) {
            continue;
        }
        --*budget;
        char child_name[128] = "";
        const uint64_t child_game_object = win_call1(g_methods.get_game_object, child);
        if (child_game_object != 0 && g_methods.get_name != NULL) {
            read_il2cpp_string(win_call1(g_methods.get_name, child_game_object), child_name,
                               sizeof(child_name));
        }
        collect_scene_light(child, child_name, depth + 1, budget);
    }
}

int bridge_scene_lights(int enabled) {
    if (!g_resolved || g_camera_override == 0 || !object_alive(g_camera_override)) {
        return 0;
    }
    if (enabled && g_scene_light_count == 0) {
        const uint64_t camera_transform =
            win_call1(g_methods.get_transform, g_camera_override);
        if (camera_transform == 0) {
            return 0;
        }
        uint64_t root = camera_transform;
        for (int i = 0; i < 64; ++i) {
            const uint64_t parent = win_call1(g_methods.get_parent, root);
            if (parent == 0) {
                break;
            }
            root = parent;
        }
        int budget = 400;
        char root_name[128] = "";
        const uint64_t root_object = win_call1(g_methods.get_game_object, root);
        if (root_object != 0) {
            read_il2cpp_string(win_call1(g_methods.get_name, root_object), root_name,
                               sizeof(root_name));
        }
        bridge_log("scenelight: scanning from %s", root_name);
        collect_scene_light(root, root_name, 0, &budget);
        bridge_log("scenelight: %d found", g_scene_light_count);
    }
    if (g_scene_light_count == 0) {
        return 0;
    }
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return 0;
    }
    for (int i = 0; i < g_scene_light_count; ++i) {
        const float intensity = enabled ? 20.0f : g_scene_light_intensity[i];
        const float range = enabled ? 120.0f : g_scene_light_range[i];
        pwrite(fd, &intensity, sizeof(intensity), (off_t)(g_scene_light_native[i] + 0xc8));
        pwrite(fd, &range, sizeof(range), (off_t)(g_scene_light_native[i] + 0xcc));
    }
    close(fd);
    bridge_log("scenelight: %s %d lights", enabled ? "boosted" : "restored",
               g_scene_light_count);
    return g_scene_light_count;
}

// The camera-attached light of ClipDistanceController (the faint light that shows
// up near geometry). Found by a one-time read-only scan; the Light native layout
// is the same as the torch's (+0xc8 intensity, +0xcc range).
int bridge_clip_light(int enabled) {
    if (!g_resolved || g_clip_class == NULL) {
        return 0;
    }
    if (enabled && g_clip_light_native == 0) {
        if (g_region_count == 0) {
            load_regions();
        }
        uintptr_t candidates[16];
        const int found = find_instances_of(g_clip_class, candidates, 16);
        bridge_log("clip: %d candidates", found);
        for (int i = 0; i < found && g_clip_light_native == 0; ++i) {
            const uint64_t field = read_pointer(candidates[i] + 0x50);
            bridge_log("clip: [%d] %p name? %s +0x50 %p %s", i, (void *)candidates[i],
                       class_name_contains(candidates[i], "Clip") ? "Clip*" : "other",
                       (void *)field,
                       field != 0 ? (class_name_contains(field, "Light") ? "Light" : "other")
                                  : "-");
            if (!class_name_contains(candidates[i], "ClipDistanceController") ||
                !object_alive(candidates[i])) {
                continue;
            }
            const uint64_t light = field;
            if (!object_alive(light) || !class_name_contains(light, "Light")) {
                continue;
            }
            const uint64_t native = read_pointer((uintptr_t)light + 0x10);
            if (!native_alive(native)) {
                continue;
            }
            read_mem((uintptr_t)native + 0xc8, &g_clip_intensity, sizeof(g_clip_intensity));
            read_mem((uintptr_t)native + 0xcc, &g_clip_range, sizeof(g_clip_range));
            g_clip_light_native = native;
            bridge_log("clip: light %p native %p intensity %.2f range %.2f",
                       (void *)light, (void *)native, g_clip_intensity, g_clip_range);
        }
    }
    if (g_clip_light_native == 0) {
        return 0;
    }
    const float intensity = enabled ? 12.0f : g_clip_intensity;
    const float range = enabled ? 120.0f : g_clip_range;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return 0;
    }
    pwrite(fd, &intensity, sizeof(intensity), (off_t)(g_clip_light_native + 0xc8));
    pwrite(fd, &range, sizeof(range), (off_t)(g_clip_light_native + 0xcc));
    close(fd);
    bridge_log("clip: %s intensity %.2f range %.0f", enabled ? "boosted" : "restored",
               intensity, range);
    return 1;
}

int bridge_brightness_scan(void) {
    g_brightness_count = 0;
    if (!g_resolved || g_color_adjustments_class == NULL || g_mem < 0) {
        return 0;
    }
    if (g_region_count == 0) {
        load_regions();
    }
    uintptr_t candidates[32];
    const int found = find_instances_of(g_color_adjustments_class, candidates, 32);
    for (int i = 0; i < found && g_brightness_count < 16; ++i) {
        if (!class_name_contains(candidates[i], "ColorAdjustments")) {
            continue;
        }
        // +0x38 postExposure, +0x40 contrast (ColorAdjustments layout).
        add_brightness_target(read_pointer(candidates[i] + 0x38), 4.0f);
        add_brightness_target(read_pointer(candidates[i] + 0x40), 100.0f);
    }
    bridge_log("brightness: %d parameters (exposure + contrast)", g_brightness_count);
    return g_brightness_count;
}

void bridge_brightness_set(int enabled, float unused) {
    (void)unused;
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return;
    }
    for (int i = 0; i < g_brightness_count; ++i) {
        const BrightnessTarget *target = &g_brightness[i];
        if (read_pointer((uintptr_t)target->parameter) == 0) {
            continue;
        }
        const unsigned char override_state = enabled ? 1 : target->original_override;
        const float value = enabled ? target->enabled_value : target->original_value;
        pwrite(fd, &override_state, sizeof(override_state), (off_t)(target->parameter + 0x10));
        pwrite(fd, &value, sizeof(value), (off_t)(target->parameter + target->value_offset));
    }
    close(fd);
}

// Projects the tracked ghost for the off-screen marker. Returns 1 when a marker
// should be drawn: `visible` tells whether the point is inside the frame, the
// coordinates are in screen pixels either way, and `distance` is in metres.
int bridge_ghost_screen(int screen_width, int screen_height, float *screen_x,
                        float *screen_y, float *distance, int *visible) {
    if (!g_resolved || g_target == 0 || screen_x == NULL || screen_y == NULL) {
        return 0;
    }
    float world[3];
    int have_screen = 0;
    float world_distance = 0.0f;
    pthread_mutex_lock(&g_world_mutex);
    have_screen = g_have_screen;
    world[0] = g_world[0];
    world[1] = g_world[1];
    world[2] = g_world[2];
    world_distance = g_target_distance;
    pthread_mutex_unlock(&g_world_mutex);
    if (!have_screen) {
        return 0;
    }
    // The cached target survives a return to the lobby; without these guards the
    // arrow stayed on screen using stale coordinates.
    if (now_seconds() - g_world_time > 1.0 || !object_alive(g_target) ||
        !class_name_contains(g_target, "Ghost")) {
        return 0;
    }
    pthread_mutex_lock(&g_camera_mutex);
    const uint64_t camera_native = g_camera_native;
    const size_t view_offset = g_camera_view_offset;
    const size_t projection_offset = g_camera_projection_offset;
    const float pixel_width = g_camera_pixel_width;
    const float pixel_height = g_camera_pixel_height;
    const int camera_ready = g_camera_ready;
    pthread_mutex_unlock(&g_camera_mutex);
    if (!camera_ready || !native_alive(camera_native)) {
        return 0;
    }
    float view[16];
    float projection[16];
    if (!read_mem((uintptr_t)camera_native + view_offset, view, sizeof(view)) ||
        !read_mem((uintptr_t)camera_native + projection_offset, projection,
                  sizeof(projection))) {
        return 0;
    }
    const float vx = view[0] * world[0] + view[4] * world[1] + view[8] * world[2] + view[12];
    const float vy = view[1] * world[0] + view[5] * world[1] + view[9] * world[2] + view[13];
    const float vz = view[2] * world[0] + view[6] * world[1] + view[10] * world[2] + view[14];
    if (!isfinite(vx) || !isfinite(vy) || !isfinite(vz)) {
        return 0;
    }
    if (distance != NULL) {
        *distance = world_distance;
    }
    const float half_w = screen_width * 0.5f;
    const float half_h = screen_height * 0.5f;
    int is_visible = 0;
    float pixel_x = 0.0f;
    float pixel_y = 0.0f;

    // Yaw/pitch of the target in view space. The normalised perspective
    // direction saturates as soon as the point leaves the frame, which made the
    // arrow stand still while the player was still turning. The angles keep
    // changing all the way to the sides and behind.
    const float horizontal = sqrtf(vx * vx + vz * vz);
    // When the target is almost straight above or below, the horizontal yaw is
    // degenerate. Treating that as "behind" used to point the arrow down while
    // the ghost was up: keep it in the front hemisphere so the pitch decides.
    const int degenerate = horizontal <= 0.0001f;
    const float yaw_side = degenerate ? 0.0f : vx / horizontal;
    const float yaw_forward = degenerate ? 1.0f : -vz / horizontal;
    const float pitch = degenerate ? (vy >= 0.0f ? 1.5707964f : -1.5707964f)
                                   : atan2f(vy, horizontal);

    if (vz < -0.05f) {
        const float clip_x = projection[0] * vx + projection[4] * vy + projection[8] * vz +
                             projection[12];
        const float clip_y = projection[1] * vx + projection[5] * vy + projection[9] * vz +
                             projection[13];
        const float clip_w = projection[3] * vx + projection[7] * vy + projection[11] * vz +
                             projection[15];
        if (clip_w > 0.0001f) {
            const float ndc_x = clip_x / clip_w;
            const float ndc_y = clip_y / clip_w;
            if (ndc_x >= -1.0f && ndc_x <= 1.0f && ndc_y >= -1.0f && ndc_y <= 1.0f) {
                is_visible = 1;
                pixel_x = (ndc_x * 0.5f + 0.5f) * pixel_width;
                pixel_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * pixel_height;
                pixel_x *= screen_width / pixel_width;
                pixel_y *= screen_height / pixel_height;
            }
        }
    }

    float direction_x = yaw_side;
    float direction_y = -sinf(pitch);
    if (yaw_forward < 0.0f) {
        // Behind the player: blend the vertical towards "down" as the target goes
        // to the back, so the marker slides along the bottom edge instead of
        // flipping. The blend fades out when the target is steeply above or below:
        // a ghost on the upper floor must still point up.
        const float blend = (-yaw_forward) * fabsf(cosf(pitch));
        direction_y = direction_y * (1.0f - blend) + 1.0f * blend;
    }

    if (!is_visible) {
        // Off screen or behind: place the marker where the ray towards the target
        // crosses the screen border, so the arrow and its position agree.
        float dx = direction_x;
        float dy = direction_y;
        const float length = sqrtf(dx * dx + dy * dy);
        if (!(length > 0.001f)) {
            dx = 0.0f;
            dy = -1.0f;
        } else {
            dx /= length;
            dy /= length;
        }
        const float limit_x = half_w - 90.0f;
        const float limit_y = half_h - 120.0f;
        float scale = 1.0e9f;
        if (fabsf(dx) > 0.0001f) {
            const float candidate = limit_x / fabsf(dx);
            if (candidate < scale) {
                scale = candidate;
            }
        }
        if (fabsf(dy) > 0.0001f) {
            const float candidate = limit_y / fabsf(dy);
            if (candidate < scale) {
                scale = candidate;
            }
        }
        if (!(scale < 1.0e8f)) {
            scale = 0.0f;
        }
        pixel_x = half_w + dx * scale;
        pixel_y = half_h + dy * scale;
    }

    if (visible != NULL) {
        *visible = is_visible;
    }
    *screen_x = pixel_x;
    *screen_y = pixel_y;
    return 1;
}

// Collects Candle instances for the main-thread poll; candles have no registry.
int bridge_scan_candles(void) {
    if (g_candle_class == NULL) {
        return 0;
    }
    uintptr_t found[CANDLE_MAX];
    const int count = find_instances_of(g_candle_class, found, CANDLE_MAX);
    pthread_mutex_lock(&g_candle_mutex);
    g_candle_count = 0;
    for (int i = 0; i < count && g_candle_count < CANDLE_MAX; ++i) {
        if (object_alive(found[i])) {
            g_candle_objects[g_candle_count++] = (uint64_t)found[i];
        }
    }
    const int total = g_candle_count;
    pthread_mutex_unlock(&g_candle_mutex);
    return total;
}

// Resolved on the main thread from the collected instances: follow
// Candle -> candleObjects -> fireSource -> flame and ask the flame GameObject
// whether it is active. Isolated to the poll so no managed call happens on the
// presenting thread.
static void update_candle_state(void) {
    if (g_candle_class == NULL || g_methods.get_active_self == NULL) {
        return;
    }
    uint64_t objects[CANDLE_MAX];
    int count = 0;
    pthread_mutex_lock(&g_candle_mutex);
    count = g_candle_count;
    memcpy(objects, g_candle_objects, sizeof(objects));
    pthread_mutex_unlock(&g_candle_mutex);
    int lit = 0;
    int total = 0;
    for (int i = 0; i < count; ++i) {
        if (!object_alive(objects[i])) {
            continue;
        }
        const uint64_t candle_object = read_pointer((uintptr_t)objects[i] + 0x3d8);
        if (!object_alive(candle_object)) {
            continue;
        }
        const uint64_t fire = read_pointer((uintptr_t)candle_object + 0x18);
        if (!object_alive(fire)) {
            continue;
        }
        const uint64_t flame = read_pointer((uintptr_t)fire + 0x30);
        if (!object_alive(flame) || !class_name_contains(flame, "GameObject")) {
            continue;
        }
        ++total;
        if ((win_call1(g_methods.get_active_self, flame) & 0xFF) != 0) {
            ++lit;
        }
    }
    pthread_mutex_lock(&g_candle_mutex);
    g_candle_lit = lit;
    g_candle_total = total;
    g_candle_valid = 1;
    pthread_mutex_unlock(&g_candle_mutex);
}

void bridge_set_evidence(unsigned long long object) { g_evidence_object = object; }

int bridge_fingerprint_state(int *total, int *obake_media, int *type_mask) {
    if (total == NULL || obake_media == NULL || type_mask == NULL) {
        return 0;
    }
    const int seen = g_fp_seen;
    *total = g_fp_total;
    *obake_media = g_fp_obake_media;
    *type_mask = g_fp_type_mask;
    return seen;
}

// Reads EvidenceController.activeFingerprints and inspects each Fingerprint:
// the type enum (normal/small/multiSmall) and whether the Obake media values are
// assigned on the instance.
static void update_fingerprint_state(void) {
    const uint64_t evidence = g_evidence_object;
    if (evidence == 0 || !object_alive(evidence)) {
        g_fp_seen = 0;
        g_fp_total = 0;
        return;
    }
    const uint64_t container = read_pointer((uintptr_t)evidence + 0x60);
    if (!object_alive(container)) {
        g_fp_seen = 1;
        g_fp_total = 0;
        return;
    }
    const int is_list = class_name_contains(container, "List");
    const uint64_t base = is_list ? read_pointer((uintptr_t)container + 0x10) : container;
    const uint32_t count = read_u32((uintptr_t)container + 0x18);
    if (base == 0 || count > 64) {
        return;
    }
    int total = 0;
    int obake_media = 0;
    int type_mask = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t fp = read_pointer((uintptr_t)base + 0x20 + (uintptr_t)i * 8);
        if (fp == 0 || !object_alive(fp)) {
            continue;
        }
        ++total;
        const int type = (int)read_u32((uintptr_t)fp + 0x78);
        if (type >= 0 && type < 8) {
            type_mask |= 1 << type;
        }
        if (object_alive(read_pointer((uintptr_t)fp + 0x38))) {
            ++obake_media;
        }
    }
    g_fp_total = total;
    g_fp_obake_media = obake_media;
    g_fp_type_mask = type_mask;
    g_fp_seen = 1;
    static double last_log = 0.0;
    const double now = now_seconds();
    if (now - last_log > 5.0) {
        last_log = now;
        bridge_log("fingerprints: %d total, %d obake media, types 0x%x", total, obake_media,
                   type_mask);
    }
}

int bridge_candle_state(int *lit_out, int *total_out) {
    if (lit_out == NULL || total_out == NULL) {
        return 0;
    }
    pthread_mutex_lock(&g_candle_mutex);
    const int valid = g_candle_valid;
    *lit_out = g_candle_lit;
    *total_out = g_candle_total;
    pthread_mutex_unlock(&g_candle_mutex);
    return valid;
}

// Enumerates SaltSpot instances (no registry exists in the game). Pure memory
// reads, so it is safe from the state thread; the class pointer was resolved on
// the main thread during resolve_il2cpp.
int bridge_scan_salt(int *used_out, int *total_out) {
    if (used_out == NULL || total_out == NULL) {
        return 0;
    }
    *used_out = 0;
    *total_out = 0;
    if (g_salt_class == NULL) {
        return 0;
    }
    uintptr_t found[64];
    const int count = find_instances_of(g_salt_class, found, 64);
    for (int i = 0; i < count; ++i) {
        if (!object_alive(found[i])) {
            continue;
        }
        unsigned char used = 0;
        if (!read_mem(found[i] + 0x48, &used, 1)) {
            continue;
        }
        ++*total_out;
        if (used != 0) {
            ++*used_out;
        }
    }
    return *total_out;
}

int bridge_ghost_state_events(unsigned *out, int max_states) {
    if (out == NULL || max_states <= 0) {
        return -1;
    }
    const int limit = max_states < 24 ? max_states : 24;
    for (int i = 0; i < limit; ++i) {
        out[i] = g_ghost_state_events[i];
    }
    return g_ghost_state;
}

int bridge_ghost_speed(float *out) {
    if (out == NULL || !g_ghost_agent_speed_valid) {
        return 0;
    }
    *out = g_ghost_agent_speed;
    return 1;
}

float bridge_ghost_distance(void) {
    pthread_mutex_lock(&g_world_mutex);
    const float distance = g_target_distance;
    pthread_mutex_unlock(&g_world_mutex);
    return distance;
}

void bridge_set_target(unsigned long long object) {
    if (object != g_target) {
        g_ghost_agent_speed_valid = 0;
        g_ghost_agent_speed = 0.0f;
    }
    g_target = object;
}

// Menu input via Unity's API. Returns 1 when F8 was pressed this frame; fills the
// cursor position (Unity screen pixels, bottom-left origin) and the left click.
// The input getters are managed calls that must not run on the presenting
// thread (that crashes this build). A thread created with Win32 CreateThread has
// a TEB, so it can be attached to the runtime like the Windows plugin's worker,
// and it polls UnityEngine.Input safely. The presenting thread only reads the
// atomics it publishes.
static volatile int g_menu_f8;
static volatile int g_menu_click;
static volatile float g_menu_pos_x;
static volatile float g_menu_pos_y;
static volatile int g_menu_open_request = -1;
static volatile int g_menu_applied = -1;
static volatile int g_menu_thread_live;

// Main-thread tick (WM_TIMER): applies the cursor lock request and publishes
// the pointer state. Unity's input APIs are only safe here.
void bridge_menu_tick(void) {
    if (!g_resolved) {
        return;
    }
    const int request = g_menu_open_request;
    if (request != g_menu_applied) {
        g_menu_applied = request;
        if (g_methods.cursor_set_lock != NULL) {
            win_call1(g_methods.cursor_set_lock, request ? 0 : 1);  // None / Locked
        }
        if (g_methods.cursor_set_visible != NULL) {
            win_call1(g_methods.cursor_set_visible, request ? 1 : 0);
        }
    }
}

static uint32_t MS_ABI_ATTR menu_thread_entry(void *argument) {
    (void)argument;
    if (g_exports.thread_attach != NULL && g_domain != 0) {
        win_call1(g_exports.thread_attach, g_domain);
    }
    g_menu_thread_live = 1;
    bridge_log("menu thread: attached");
    for (;;) {
        bridge_menu_tick();
        usleep(100000);
    }
    return 0;
}

static void start_menu_thread(void) {
    static int started = 0;
    // Off by default: Unity's input getters are main-thread only and the worker
    // crashes the game on the first poll, attached or not.
    if (started || g_win_create_thread == NULL || getenv("PHASMO_MENU_THREAD") == NULL) {
        return;
    }
    started = 1;
    win_call6(g_win_create_thread, 0, 0, (uint64_t)(uintptr_t)&menu_thread_entry, 0, 0, 0);
}

int bridge_menu_poll(float *x, float *y, int *clicked) {
    if (!g_resolved) {
        return 0;
    }
    start_menu_thread();
    int pressed = 0;
    if (g_menu_f8) {
        g_menu_f8 = 0;
        pressed = 1;
    }
    if (clicked != NULL) {
        *clicked = 0;
        if (g_menu_click) {
            g_menu_click = 0;
            *clicked = 1;
        }
    }
    if (x != NULL && y != NULL) {
        *x = g_menu_pos_x;
        *y = g_menu_pos_y;
    }
    return pressed;
}

void bridge_menu_prepare(void) {
    if (!g_resolved) {
        resolve_il2cpp();
    }
}

// Unlocks and shows the OS cursor (or restores the locked/hidden state).
void bridge_menu_cursor(int open) { g_menu_open_request = open ? 1 : 0; }

// UnionOf: the player's own camera. Camera.main is not the rendering camera in
// this build (its projection put the ghost 9000 px off a 1850 px image).
void bridge_set_camera(unsigned long long camera) { g_camera_override = camera; }

void bridge_set_player(unsigned long long player) { g_player = player; }

int bridge_visible(void) { return g_have_screen; }

void bridge_get_screen(float *screen_x, float *screen_y, float *world) {
    if (screen_x != NULL) {
        *screen_x = g_screen[0];
    }
    if (screen_y != NULL) {
        *screen_y = g_screen[1];
    }
    if (world != NULL) {
        world[0] = g_world[0];
        world[1] = g_world[1];
        world[2] = g_world[2];
    }
}



