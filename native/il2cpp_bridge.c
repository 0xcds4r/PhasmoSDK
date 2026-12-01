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
static void *g_camera = NULL;
static unsigned long g_camera_frame = 0;

int bridge_init(void) {
    if (g_ready) {
        return 1;
    }
    bridge_log("bridge: init called");
    g_mem = open("/proc/self/mem", O_RDONLY);
    bridge_log("bridge: mem fd %d", g_mem);
    g_module = find_module_base("GameAssembly.dll");
    if (g_mem < 0 || g_module == 0) {
        bridge_log("bridge: GameAssembly.dll not found (base %p)", (void *)g_module);
        return 0;
    }

    bridge_log("bridge: start, module %p", (void *)g_module);
    g_exports.domain_get = (void *)(g_module + export_rva("il2cpp_domain_get"));
    g_exports.thread_attach = (void *)(g_module + export_rva("il2cpp_thread_attach"));
    g_exports.domain_assembly_open =
        (void *)(g_module + export_rva("il2cpp_domain_assembly_open"));
    g_exports.assembly_get_image = (void *)(g_module + export_rva("il2cpp_assembly_get_image"));
    g_exports.class_from_name = (void *)(g_module + export_rva("il2cpp_class_from_name"));
    g_exports.class_get_method_from_name =
        (void *)(g_module + export_rva("il2cpp_class_get_method_from_name"));

    bridge_log("bridge: exports domain %p attach %p open %p image %p class %p method %p",
               g_exports.domain_get, g_exports.thread_attach, g_exports.domain_assembly_open,
               g_exports.assembly_get_image, g_exports.class_from_name,
               g_exports.class_get_method_from_name);
    if (g_exports.domain_get == NULL || g_exports.thread_attach == NULL ||
        g_exports.domain_assembly_open == NULL || g_exports.assembly_get_image == NULL ||
        g_exports.class_from_name == NULL || g_exports.class_get_method_from_name == NULL) {
        bridge_log("bridge: exports missing");
        return 0;
    }

    bridge_log("bridge: calling domain_get");
    const uint64_t domain = win_call0(g_exports.domain_get);
    bridge_log("bridge: domain %p", (void *)domain);
    if (domain != 0) {
        win_call1(g_exports.thread_attach, domain);
    }

    void *core = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                   (uint64_t)(uintptr_t)"UnityEngine.CoreModule.dll");
    if (core == NULL) {
        core = (void *)win_call2(g_exports.domain_assembly_open, 0,
                                 (uint64_t)(uintptr_t)"UnityEngine.dll");
    }
    void *core_image = core != NULL ? (void *)win_call1(g_exports.assembly_get_image,
                                                       (uint64_t)(uintptr_t)core)
                                    : NULL;
    bridge_log("bridge: domain %p core image %p", (void *)domain, core_image);
    if (core_image == NULL) {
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
    bridge_log("bridge: classes component %p transform %p camera %p", component, transform,
               camera);
    if (component == NULL || transform == NULL || camera == NULL) {
        return 0;
    }

    g_methods.get_transform = method_pointer(component, "get_transform", 0);
    g_methods.get_position = method_pointer(transform, "get_position_Injected", 2);
    g_methods.get_main = method_pointer(camera, "get_main", 0);
    g_methods.world_to_screen = method_pointer(camera, "WorldToScreenPoint_Injected", 3);
    bridge_log("bridge: methods transform %p position %p main %p project %p",
               g_methods.get_transform, g_methods.get_position, g_methods.get_main,
               g_methods.world_to_screen);

    if (g_methods.get_transform == NULL || g_methods.get_position == NULL ||
        g_methods.get_main == NULL || g_methods.world_to_screen == NULL) {
        return 0;
    }
    g_ready = 1;
    bridge_log("bridge: ready");
    return 1;
}

int bridge_ready(void) { return g_ready; }

int bridge_ghost_screen(void *ghost, float *screen_x, float *screen_y, float *world) {
    if (!g_ready || ghost == NULL) {
        return 0;
    }
    const uint64_t transform = win_call1(g_methods.get_transform, (uint64_t)(uintptr_t)ghost);
    if (transform == 0) {
        return 0;
    }

    float position[3] = {0.0f, 0.0f, 0.0f};
    win_call2(g_methods.get_position, transform, (uint64_t)(uintptr_t)position);

    // Camera.main walks the scene; refreshing it once a second is plenty.
    if (g_camera == NULL || (++g_camera_frame % 60) == 0) {
        g_camera = (void *)win_call0(g_methods.get_main);
    }
    if (g_camera == NULL) {
        return 0;
    }

    float projected[3] = {0.0f, 0.0f, 0.0f};
    win_call3(g_methods.world_to_screen, (uint64_t)(uintptr_t)g_camera,
              (uint64_t)(uintptr_t)position, (uint64_t)(uintptr_t)projected);

    if (screen_x != NULL) {
        *screen_x = projected[0];
    }
    if (screen_y != NULL) {
        *screen_y = projected[1];
    }
    if (world != NULL) {
        world[0] = position[0];
        world[1] = position[1];
        world[2] = position[2];
    }
    return 1;
}
