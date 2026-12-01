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
#include <string.h>
#include <unistd.h>

#include "winabi.h"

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

typedef struct {
    void *get_transform;
    void *get_position;
    void *get_main;
    void *world_to_screen;
} Methods;

static Methods g_methods;
static uint64_t g_domain = 0;
static void *g_camera = NULL;
static unsigned long g_camera_ticks = 0;
static int g_resolved = 0;

// Written by the bridge thread, read by the presenting thread.
static volatile unsigned long long g_target = 0;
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
    // Attach only around the calls: a foreign thread left attached is what the
    // GC trips over. Each batch attaches, works, detaches.
    g_domain = domain;
    win_call1(g_exports.thread_attach, domain);
    bridge_log("bridge: attached to domain %p", (void *)domain);
    win_call1(g_exports.thread_detach, domain);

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
    if (component == NULL || transform == NULL || camera == NULL) {
        bridge_log("bridge: classes missing %p %p %p", component, transform, camera);
        return 0;
    }

    g_methods.get_transform = method_pointer(component, "get_transform", 0);
    g_methods.get_position = method_pointer(transform, "get_position_Injected", 2);
    g_methods.get_main = method_pointer(camera, "get_main", 0);
    // (IntPtr _unity_self, in Vector3 world, int eye, out Vector3 screen)
    g_methods.world_to_screen = method_pointer(camera, "WorldToScreenPoint_Injected", 4);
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

// Runs on a thread created by kernel32!CreateThread, so the managed runtime can
// attach it (a raw pthread from this library has no TEB).
static void bridge_thread_body(void) {
    if (!resolve_il2cpp()) {
        return;
    }
    for (;;) {
        const unsigned long long target = g_target;
        if (target == 0) {
            usleep(100000);
            continue;
        }
        // The collector must not walk this thread while our native frames are
        // on its stack, so it is held off for the duration of the batch.
        if (g_exports.gc_disable != NULL) {
            win_call0(g_exports.gc_disable);
        }
        win_call1(g_exports.thread_attach, g_domain);
        const uint64_t transform =
            win_call1(g_methods.get_transform, (uint64_t)(uintptr_t)target);
        if (transform == 0) {
            win_call1(g_exports.thread_detach, g_domain);
            if (g_exports.gc_enable != NULL) {
                win_call0(g_exports.gc_enable);
            }
            usleep(100000);
            continue;
        }
        // The _Injected variants take the native pointer, not the managed object.
        const uint64_t transform_native = read_pointer((uintptr_t)transform + 0x10);
        float position[3] = {0.0f, 0.0f, 0.0f};
        win_call2(g_methods.get_position, transform_native, (uint64_t)(uintptr_t)position);

        if (g_camera == NULL || (++g_camera_ticks % 20) == 0) {
            g_camera = (void *)win_call0(g_methods.get_main);
        }
        if (g_camera != NULL) {
            float projected[3] = {0.0f, 0.0f, 0.0f};
            const uint64_t camera_native = read_pointer((uintptr_t)g_camera + 0x10);
            win_call4(g_methods.world_to_screen, camera_native,
                      (uint64_t)(uintptr_t)position, 0 /* MonoOrStereoscopicEye.Mono */,
                      (uint64_t)(uintptr_t)projected);
            g_screen[0] = projected[0];
            g_screen[1] = projected[1];
            g_screen[2] = projected[2];
            g_world[0] = position[0];
            g_world[1] = position[1];
            g_world[2] = position[2];
            g_have_screen = 1;
            static int probes = 0;
            if (probes++ < 5) {
                bridge_log("bridge: world %.2f %.2f %.2f -> screen %.0f %.0f", position[0],
                           position[1], position[2], projected[0], projected[1]);
            }
        }
        win_call1(g_exports.thread_detach, g_domain);
        if (g_exports.gc_enable != NULL) {
            win_call0(g_exports.gc_enable);
        }
        usleep(100000);
    }
}

void bridge_start(void) {
    static int started = 0;
    if (started) {
        return;
    }
    started = 1;
    bridge_log("bridge: start requested");

    if (g_mem < 0) {
        g_mem = open("/proc/self/mem", O_RDONLY);
    }
    const uintptr_t kernel32 = find_module_base("kernel32.dll");
    bridge_log("bridge: kernel32 base %p", (void *)kernel32);
    if (kernel32 == 0) {
        bridge_log("bridge: kernel32 not found");
        return;
    }
    g_module = kernel32;
    const uint32_t create_thread_rva = export_rva("CreateThread");
    if (create_thread_rva == 0) {
        bridge_log("bridge: CreateThread export not found");
        return;
    }
    void *create_thread = (void *)(kernel32 + create_thread_rva);

    bridge_log("bridge: CreateThread at %p, entry %p", create_thread, (void *)win_thread_entry);
    win_thread_target = (void *)&bridge_thread_body;
    const uint64_t handle = win_call6(create_thread, 0, 0, (uint64_t)(uintptr_t)win_thread_entry, 0,
                                      0, 0);
    bridge_log("bridge: CreateThread -> %p", (void *)handle);
}

void bridge_set_target(unsigned long long object) { g_target = object; }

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
