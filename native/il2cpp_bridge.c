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

#include "il2cpp_bridge.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

#include "winabi.h"

static double now_seconds(void);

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

#define MAX_BRIDGE_REGIONS 4096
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
    // The native object starts with a vtable pointer into an executable module
    // (UnityPlayer). Random data almost never satisfies all of this.
    const uintptr_t vtable = read_pointer(native);
    if (vtable == 0 || !in_region(vtable, 1, 0) || !readable(vtable, 16)) {
        return 0;
    }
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

// --- il2cpp helpers ---------------------------------------------------------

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

typedef struct {
    void *get_transform;
    void *get_position;
    void *get_main;
    void *world_to_screen;
    void *get_bone_transform;
    void *get_main_managed;
    void *get_pixel_width;
    void *get_pixel_height;
} Methods;

// HumanBodyBones pairs drawn as the skeleton, same table the public cheat uses.
static const int kBonePairs[][2] = {
    {10, 9},   {9, 8},   {8, 7},   {7, 6},   {6, 3},    // head..hips
    {17, 18}, {18, 20}, {20, 22},                        // left arm
    {16, 19}, {19, 21}, {21, 23},                        // right arm
    {1, 4},   {4, 5},   {5, 13},                         // left leg + toes
    {2, 7},   {7, 8},   {8, 10},                         // spine chain
    {14, 15}, {15, 16},                                  // right leg
    {24, 10}, {25, 10}, {26, 10},                        // eyes + jaw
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
static int g_camera_picked = 0;
static volatile int g_have_screen = 0;
static float g_screen[3] = {0.0f, 0.0f, 0.0f};
static float g_world[3] = {0.0f, 0.0f, 0.0f};

static int resolve_il2cpp(void) {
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
    g_methods.get_pixel_width = method_pointer(camera, "get_pixelWidth_Injected", 1);
    g_methods.get_pixel_height = method_pointer(camera, "get_pixelHeight_Injected", 1);
    bridge_log("bridge: pixel getters %p %p", g_methods.get_pixel_width,
               g_methods.get_pixel_height);
    bridge_log("bridge: animator %p, GetBoneTransform %p", animator,
               g_methods.get_bone_transform);
    bridge_log("bridge: methods transform %p position %p main %p project %p",
               g_methods.get_transform, g_methods.get_position, g_methods.get_main,
               g_methods.world_to_screen);
    if (g_methods.get_transform == NULL || g_methods.get_position == NULL ||
        g_methods.get_main == NULL || g_methods.world_to_screen == NULL) {
        return 0;
    }
    g_resolved = 1;
    return 1;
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

    const unsigned long long target = g_target;
    if (target == 0) {
        return;
    }

    const uint64_t transform = win_call1(g_methods.get_transform, (uint64_t)(uintptr_t)target);
    if (transform == 0) {
        return;
    }
    const uint64_t transform_native = read_pointer((uintptr_t)transform + 0x10);
    float position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, transform_native, (uint64_t)(uintptr_t)position);

    // Attaching the presenting thread hangs this build even inside a contract,
    // so managed getters are off the table. The camera is found by a stricter
    // scan instead (vtable checks), at most twice.
    if (!g_camera_picked) {
        static double last_pick = 0.0;
        static int attempts = 0;
        const double now_pick = now_seconds();
        if (attempts < 2 && now_pick - last_pick > 3.0) {
            last_pick = now_pick;
            ++attempts;
            pick_player_camera();
        }
    }
    if (g_camera == NULL || (++g_camera_ticks % 20) == 0) {
        g_camera = (void *)win_call0(g_methods.get_main);
    }
    if (g_camera == NULL) {
        return;
    }
    const uint64_t camera_native = read_pointer((uintptr_t)g_camera + 0x10);
    float projected[3] = {0.0f, 0.0f, 0.0f};
    win_call4(g_methods.world_to_screen, camera_native, (uint64_t)(uintptr_t)position,
              0 /* MonoOrStereoscopicEye.Mono */, (uint64_t)(uintptr_t)projected);

    g_screen[0] = projected[0];
    g_screen[1] = projected[1];
    g_screen[2] = projected[2];
    g_world[0] = position[0];
    g_world[1] = position[1];
    g_world[2] = position[2];
    g_have_screen = 1;

    static int probes = 0;
    if (probes++ < 5) {
        bridge_log("bridge: world %.2f %.2f %.2f -> screen %.0f %.0f", position[0], position[1],
                   position[2], projected[0], projected[1]);
    }
    // Sanity check: the player stands at the camera, so his projection must be
    // near the screen centre. If it is not, the camera we use is the wrong one.
    static double last_player_log = 0.0;
    const double now_for_player = now_seconds();
    if (g_player != 0 && now_for_player - last_player_log > 2.0) {
        last_player_log = now_for_player;
        const uint64_t player_transform = win_call1(g_methods.get_transform, g_player);
        if (player_transform != 0) {
            float player_world[3] = {0.0f, 0.0f, 0.0f};
            win_call2(g_methods.get_position, read_pointer((uintptr_t)player_transform + 0x10),
                      (uint64_t)(uintptr_t)player_world);
            float player_screen[3] = {0.0f, 0.0f, 0.0f};
            win_call4(g_methods.world_to_screen, camera_native,
                      (uint64_t)(uintptr_t)player_world, 0, (uint64_t)(uintptr_t)player_screen);
            bridge_log("player: world %.2f %.2f %.2f -> screen %.0f %.0f (centre expected)",
                       player_world[0], player_world[1], player_world[2], player_screen[0],
                       player_screen[1]);
        }
    }
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// Fills out[] with screen-space segments: x1,y1,x2,y2 per bone pair.
int bridge_skeleton(float *out, int max_segments, float screen_width, float screen_height) {
    if (!g_resolved || g_target == 0 || g_methods.get_bone_transform == NULL ||
        g_methods.world_to_screen == NULL || g_camera == NULL) {
        return 0;
    }
    // GhostAI -> GhostModel -> Animator
    const uint64_t model = read_pointer((uintptr_t)g_target + 0x60);
    if (model == 0) {
        return 0;
    }
    const uint64_t animator = read_pointer((uintptr_t)model + 0x50);
    if (animator == 0) {
        return 0;
    }
    const uint64_t camera = read_pointer((uintptr_t)g_camera + 0x10);

    float pixel_width = 0.0f;
    float pixel_height = 0.0f;
    // The game may render at a higher resolution than the window (upscaling),
    // so WorldToScreenPoint's pixels are scaled back to the swapchain size.
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    if (g_methods.get_pixel_width != NULL && g_methods.get_pixel_height != NULL &&
        screen_width > 0.0f && screen_height > 0.0f) {
        pixel_width = (float)(int32_t)win_call1(g_methods.get_pixel_width, camera);
        pixel_height = (float)(int32_t)win_call1(g_methods.get_pixel_height, camera);
        if (pixel_width > 1.0f && pixel_height > 1.0f) {
            scale_x = screen_width / pixel_width;
            scale_y = screen_height / pixel_height;
        }
    }

    const size_t pair_count = sizeof(kBonePairs) / sizeof(kBonePairs[0]);
    int written = 0;
    float last_raw_x = 0.0f;
    float last_raw_y = 0.0f;
    for (size_t i = 0; i < pair_count && written < max_segments; ++i) {
        float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        int valid = 1;
        for (int endpoint = 0; endpoint < 2; ++endpoint) {
            const uint64_t bone =
                win_call2(g_methods.get_bone_transform, animator, (uint64_t)kBonePairs[i][endpoint]);
            if (bone == 0) {
                valid = 0;
                break;
            }
            const uint64_t bone_native = read_pointer((uintptr_t)bone + 0x10);
            float world[3] = {0.0f, 0.0f, 0.0f};
            win_call2(g_methods.get_position, bone_native, (uint64_t)(uintptr_t)world);
            float projected[3] = {0.0f, 0.0f, 0.0f};
            win_call4(g_methods.world_to_screen, camera, (uint64_t)(uintptr_t)world, 0,
                      (uint64_t)(uintptr_t)projected);
            if (projected[2] <= 0.0f) {
                valid = 0;
                break;
            }
            last_raw_x = projected[0];
            last_raw_y = projected[1];
            segment[endpoint * 2] = projected[0] * scale_x;
            segment[endpoint * 2 + 1] = projected[1] * scale_y;
        }
        if (!valid) {
            continue;
        }
        static double last_log = 0.0;
        static int logged = 0;
        const double now = now_seconds();
        if (now - last_log > 2.0) {
            last_log = now;
            bridge_log("project: raw %.0f,%.0f scaled %.1f,%.1f scale %.3f,%.3f (cam %.0fx%.0f "
                       "extent %.0fx%.0f) joints %d",
                       last_raw_x, last_raw_y, segment[0], segment[1], scale_x, scale_y,
                       pixel_width, pixel_height, screen_width, screen_height, written);
            if (++logged > 6) {
                // keep logging, the budget is just to show the format once
            }
        }
        memcpy(out + written * 4, segment, sizeof(segment));
        ++written;
    }
    return written;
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
    float player_position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, read_pointer((uintptr_t)player_transform + 0x10),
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
    if (instance == 0) {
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

void bridge_set_target(unsigned long long object) { g_target = object; }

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
