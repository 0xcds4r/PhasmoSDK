// Vulkan layer: frame access and a small on-screen overlay.
//
// libvulkan loads the layer inside the game process (DXVK included), so every
// presented frame passes through vkQueuePresentKHR. The overlay is written
// straight into the swapchain image with a buffer-to-image copy - no shaders,
// no pipeline, no render pass - which keeps the layer small enough to be safe:
// any failure simply skips the drawing and presents the frame unchanged.
//
// Build:  cc -shared -fPIC -O2 -o build-native/libphasmovk_overlay.so native/vkoverlay.c -ldl
// Use:    VK_LAYER_PATH=<dir> VK_INSTANCE_LAYERS=VK_LAYER_PHASMO_overlay
//         (or ./run.sh --vk)
// Log:    /tmp/phasmosdk-vk.log

#include <stdarg.h>
#include <stdbool.h>
#include <pthread.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "crash.h"
#include "font.h"
#include "gamestate.h"
#include "il2cpp_bridge.h"

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define LAYER_NAME "VK_LAYER_PHASMO_overlay"
// The game creates a new swapchain on every scene change; the old ones stay in
// the list until their handle is reused, so the ring must be large.
#define MAX_CHAINS 64
#define MAX_IMAGES 8

// --- logging ----------------------------------------------------------------

static void log_line(const char *format, ...) {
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

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// --- device state -----------------------------------------------------------

#define OVERLAY_FRAMES 3

typedef struct {
    VkDevice device;
    PFN_vkGetDeviceProcAddr gdpa;
    VkQueue queue;
    uint32_t queue_family;

    VkPhysicalDevice physical;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkMapMemory MapMemory;
    PFN_vkUnmapMemory UnmapMemory;
    PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges;
    PFN_vkCreateCommandPool CreateCommandPool;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
    PFN_vkBeginCommandBuffer BeginCommandBuffer;
    PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkCreateFence CreateFence;
    PFN_vkWaitForFences WaitForFences;
    PFN_vkResetFences ResetFences;
    PFN_vkGetFenceStatus GetFenceStatus;
    PFN_vkCmdClearColorImage CmdClearColorImage;
    PFN_vkCreateImageView CreateImageView;
    PFN_vkDestroyImageView DestroyImageView;

    VkBuffer buffer;
    VkDeviceMemory memory;
    uint8_t *pixels;
    VkBuffer canvas;
    VkDeviceMemory canvas_memory;
    uint8_t *canvas_pixels;
    VkCommandPool pool;
    int resources_complete;
    VkCommandBuffer commands[OVERLAY_FRAMES];
    VkFence fences[OVERLAY_FRAMES];
    uint32_t frame_index;
} DeviceState;

static DeviceState g_device;
static PFN_vkGetInstanceProcAddr g_next_instance_proc = NULL;
static PFN_vkQueuePresentKHR g_next_present = NULL;

typedef struct {
    VkSwapchainKHR handle;
    VkFormat format;
    VkExtent2D extent;
    uint32_t image_count;
    VkImageUsageFlags usage;
    VkImage images[MAX_IMAGES];
    VkImageView views[MAX_IMAGES];
} Chain;

static Chain g_chains[MAX_CHAINS];

// Queue -> family, so the overlay's command pool is created for the family of
// the queue it actually submits to. Getting this wrong is undefined behaviour
// and takes the driver down.
typedef struct {
    VkQueue queue;
    uint32_t family;
} QueueFamily;

static QueueFamily g_queues[8];
static int g_queue_count = 0;
static uint32_t g_pool_family = UINT32_MAX;
static int g_chain_count = 0;

static double g_last_report = 0.0;
static unsigned long g_presents = 0;
static unsigned g_fps = 0;

// --- layer chaining ---------------------------------------------------------

static VkLayerInstanceCreateInfo *instance_chain_info(const VkInstanceCreateInfo *info) {
    VkLayerInstanceCreateInfo *chain = (VkLayerInstanceCreateInfo *)info->pNext;
    while (chain != NULL &&
           !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
             chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerInstanceCreateInfo *)chain->pNext;
    }
    return chain;
}

static VkLayerDeviceCreateInfo *device_chain_info(const VkDeviceCreateInfo *info) {
    VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)info->pNext;
    while (chain != NULL &&
           !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
             chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerDeviceCreateInfo *)chain->pNext;
    }
    return chain;
}

// --- text ---------------------------------------------------------------

#include "font8x8_basic.h"
#include "evdevinput.h"
#include "perf.h"

#define TEXT_SCALE 1
#define CHAR_W (GLYPH_PX * TEXT_SCALE)
#define GLYPH_PX 8
#define LINE_HEIGHT (GLYPH_PX * TEXT_SCALE + 2)
#define PANEL_PADDING 8
// Absolute screen coordinates for the coral: the swapchain is at most 1920x1200
// here, so the canvas matches that and the copies need no offset math.
#define CANVAS_WIDTH 1920
#define CANVAS_HEIGHT 1200
#define PANEL_MAX_WIDTH 1400
#define PANEL_MAX_HEIGHT 720

static void put_pixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || y < 0 || x >= PANEL_MAX_WIDTH || y >= PANEL_MAX_HEIGHT) {
        return;
    }
    uint8_t *pixel = g_device.pixels + ((size_t)y * PANEL_MAX_WIDTH + x) * 4;
    // B8G8R8A8_UNORM
    pixel[0] = b;
    pixel[1] = g;
    pixel[2] = r;
    pixel[3] = 255;
}

static int text_width(const char *text) {
    return (int)strlen(text) * GLYPH_PX * TEXT_SCALE;
}

static void draw_text(int origin_x, int origin_y, const char *text, uint8_t r, uint8_t g,
                      uint8_t b) {
    if (text == NULL) {
        return;
    }
    int x = origin_x;
    for (const char *cursor = text; *cursor != 0; ++cursor) {
        const unsigned char character = (unsigned char)*cursor;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                for (int dy = 0; dy < TEXT_SCALE; ++dy) {
                    for (int dx = 0; dx < TEXT_SCALE; ++dx) {
                        put_pixel(x + column * TEXT_SCALE + dx, origin_y + row * TEXT_SCALE + dy,
                                  r, g, b);
                    }
                }
            }
        }
        x += GLYPH_PX * TEXT_SCALE;
    }
}

// --- HUD content ------------------------------------------------------------

static pthread_mutex_t g_hud_mutex = PTHREAD_MUTEX_INITIALIZER;

// FPS sparkline shown next to the counter: one bar per sample.
#define PANEL_FPS_SAMPLES 24
static int g_fps_history[PANEL_FPS_SAMPLES];
static int g_fps_history_count = 0;
static double g_fps_history_time = 0.0;

// Object tracked by the il2cpp bridge (ghost when present, otherwise player).
static unsigned long long g_bridge_target = 0;
static float g_segments[21][4];
static float g_bone_world[21 * 6];
static float g_bone_world_prev[21 * 6];
static int g_bone_world_count = 0;
static int g_bone_world_prev_count = 0;
static double g_bone_time = 0.0;
static double g_bone_time_prev = 0.0;
static unsigned g_bone_generation = 0;
static int g_segment_count = 0;
static int g_bone_count = 0;
static unsigned long long g_bridge_ghost = 0;
static int g_hotkey_ready = 0;
static int g_panel_visible = 1;
static volatile int g_esp = 1;
static volatile int g_emf_visible = 1;
static volatile int g_marker_visible = 1;
static volatile int g_banner_visible = 1;
static volatile int g_skeleton_glow = 1;
static volatile int g_bone_highlight = 0;
static volatile int g_cursed_highlight = 0;
static volatile int g_fuse_highlight = 0;
static volatile int g_players_esp = 0;
static volatile int g_menu_open = 0;
static int g_menu_selected = 0;
static int g_menu_scroll = 0;
static volatile int g_sprint = 0;
static volatile int g_speed_enabled = 0;
static volatile int g_escape_boost = 0;
static volatile int g_detector = 0;
static float g_speed_value = 1.6f;

#define MENU_ITEMS 14
#define MENU_VISIBLE 7
#define MENU_KIND_TOGGLE 0
#define MENU_KIND_VALUE 1
#define MENU_KIND_ACTION 2

static const char *kMenuNames[MENU_ITEMS] = {"Status panel", "Ghost skeleton", "EMF markers",
                                             "Infinite sprint", "Off-screen arrow",
                                             "Hunt banner", "Skeleton glow", "Player speed",
                                             "Bone ESP", "Cursed ESP", "Fuse box ESP",
                                             "Player skeleton", "Escape boost",
                                             "Ghost detector"};
static const char *kMenuHints[MENU_ITEMS] = {"Info overlay (F6)", "Bone ESP (F7)",
                                             "Interaction markers (F8)", "Stamina lock (F9)",
                                             "Direction + metres", "STARTED / ENDED notice",
                                             "Soft halo pass", "Walk speed, arrows adjust",
                                             "Highlight the DNA bone",
                                             "Cursed possessions", "Highlight the fusebox",
                                             "Remote players, blue",
                                             "Faster when the ghost closes in",
                                             "Behaviour-based ghost guess"};
static volatile int *kMenuTargets[MENU_ITEMS] = {&g_panel_visible, &g_esp, &g_emf_visible,
                                                 &g_sprint, &g_marker_visible,
                                                 &g_banner_visible, &g_skeleton_glow,
                                                 &g_speed_enabled, &g_bone_highlight,
                                                 &g_cursed_highlight, &g_fuse_highlight,
                                                 &g_players_esp, &g_escape_boost,
                                                 &g_detector};
static const int kMenuKinds[MENU_ITEMS] = {
    MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_TOGGLE,
    MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_VALUE,  MENU_KIND_TOGGLE, MENU_KIND_TOGGLE,
    MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_TOGGLE, MENU_KIND_TOGGLE};

static unsigned long long g_player_camera = 0;
static unsigned long long g_player_object = 0;
static char g_state_room[64] = "-";
static char g_state_ghost[128] = "-";
static char g_state_ghost_room[64] = "-";
static char g_state_ghost_current[64] = "-";
static unsigned long long g_state_players[4];
static int g_state_player_count = 0;
static unsigned long long g_state_local_player = 0;
static unsigned long long g_state_ghost_target_a = 0;
static unsigned long long g_state_ghost_target_b = 0;
static float g_state_audio_visible = 0.0f;
static float g_state_audio_default = 0.0f;
static float g_state_interaction_f50 = 0.0f;
static float g_state_interaction_f54 = 0.0f;
static float g_state_whisper = 0.0f;
static int g_state_interaction_config = 0;
static int g_state_model_dots = 0;
static int g_state_params_known = 0;
static float g_state_activity = 0.0f;
static int g_state_activity_known = 0;
static float g_state_dots_timer = 0.0f;
static int g_state_dots_known = 0;
static int g_state_orbs = 0;
static int g_state_orbs_known = 0;
static int g_state_freezing = 0;
static int g_state_freezing_known = 0;
static int g_state_lights_on = 0;
static int g_state_lights_total = 0;
static int g_state_lights_ready = 0;
static int g_state_doors_closed = 0;
static int g_state_doors_total = 0;
static int g_state_doors_ready = 0;
static int g_state_salt_used = 0;
static int g_state_salt_total = 0;
static int g_state_salt_ready = 0;
static float g_state_sanity = 0.0f;
static int g_state_have_sanity = 0;
static float g_state_stamina = 0.0f;
static int g_state_have_stamina = 0;
static float g_state_ghost_speed = 0.0f;
static char g_player_names[4][64];
static int g_state_have_speed = 0;
static int g_state_hunting = 0;
static int g_state_phase = 0;
static float g_state_interaction[3];
static int g_state_have_interaction = 0;
static char g_notice_text[64] = "";
static double g_notice_until = 0.0;
static uint8_t g_notice_r = 255, g_notice_g = 255, g_notice_b = 255;

// F6 panel, F7 skeleton, F9 infinite sprint.
static int g_hierarchy_dump = 0;
static int g_hierarchy_env = -1;

static void detector_sample(void);

// --- persistent settings ---------------------------------------------------

static int g_settings_dirty = 0;
static int g_settings_loaded = 0;
static double g_settings_saved_at = 0.0;

static void settings_path(char *out, size_t size) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg != NULL && xdg[0] != 0) {
        snprintf(out, size, "%s/phasmosdk/overlay.conf", xdg);
    } else if (home != NULL && home[0] != 0) {
        snprintf(out, size, "%s/.config/phasmosdk/overlay.conf", home);
    } else {
        snprintf(out, size, "/tmp/phasmosdk-overlay.conf");
    }
}

static void settings_load(void) {
    char path[512];
    settings_path(path, sizeof(path));
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return;
    }
    char line[128];
    while (fgets(line, sizeof(line), file) != NULL) {
        char key[64];
        char value[64];
        if (sscanf(line, "%63[^=]=%63s", key, value) != 2) {
            continue;
        }
        const int on = strcmp(value, "1") == 0;
        if (strcmp(key, "panel") == 0) {
            g_panel_visible = on;
        } else if (strcmp(key, "skeleton") == 0) {
            g_esp = on;
        } else if (strcmp(key, "emf") == 0) {
            g_emf_visible = on;
        } else if (strcmp(key, "sprint") == 0) {
            g_sprint = on;
        } else if (strcmp(key, "arrow") == 0) {
            g_marker_visible = on;
        } else if (strcmp(key, "banner") == 0) {
            g_banner_visible = on;
        } else if (strcmp(key, "glow") == 0) {
            g_skeleton_glow = on;
        } else if (strcmp(key, "bone") == 0) {
            g_bone_highlight = on;
        } else if (strcmp(key, "cursed") == 0) {
            g_cursed_highlight = on;
        } else if (strcmp(key, "speed_on") == 0) {
            g_speed_enabled = on;
        } else if (strcmp(key, "escape") == 0) {
            g_escape_boost = on;
        } else if (strcmp(key, "detector") == 0) {
            g_detector = on;
        } else if (strcmp(key, "speed") == 0) {
            const float value_speed = (float)atof(value);
            if (value_speed >= 0.5f && value_speed <= 5.0f) {
                g_speed_value = value_speed;
            }
        }
    }
    fclose(file);
}

static void settings_save(void) {
    char path[512];
    settings_path(path, sizeof(path));
    // Create the parent directory (ignoring "already exists").
    char directory[512];
    snprintf(directory, sizeof(directory), "%s", path);
    char *slash = strrchr(directory, '/');
    if (slash != NULL) {
        *slash = 0;
        char partial[512];
        snprintf(partial, sizeof(partial), "%s", directory);
        for (char *cursor = partial + 1; *cursor != 0; ++cursor) {
            if (*cursor != '/') {
                continue;
            }
            *cursor = 0;
            mkdir(partial, 0755);
            *cursor = '/';
        }
        mkdir(partial, 0755);
    }
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return;
    }
    fprintf(file, "panel=%d\nskeleton=%d\nemf=%d\nsprint=%d\narrow=%d\nbanner=%d\nglow=%d\n",
            g_panel_visible ? 1 : 0, g_esp ? 1 : 0, g_emf_visible ? 1 : 0, g_sprint ? 1 : 0,
            g_marker_visible ? 1 : 0, g_banner_visible ? 1 : 0, g_skeleton_glow ? 1 : 0);
    fprintf(file,
            "bone=%d\ncursed=%d\nspeed_on=%d\nspeed=%.2f\nescape=%d\ndetector=%d\n",
            g_bone_highlight ? 1 : 0, g_cursed_highlight ? 1 : 0, g_speed_enabled ? 1 : 0,
            (double)g_speed_value, g_escape_boost ? 1 : 0, g_detector ? 1 : 0);
    fclose(file);
}

static void settings_tick(void) {
    if (!g_settings_loaded) {
        g_settings_loaded = 1;
        settings_load();
        g_settings_dirty = 0;
        return;
    }
    if (g_settings_dirty && now_seconds() - g_settings_saved_at > 0.5) {
        g_settings_saved_at = now_seconds();
        g_settings_dirty = 0;
        settings_save();
    }
}

static void hotkeys_poll(void) {
    if (g_hierarchy_env < 0) {
        g_hierarchy_env = getenv("PHASMO_HIER_DUMP") != NULL ? 1 : 0;
    }
    if (!g_hotkey_ready) {
        g_hotkey_ready = evdevinput_init();
        if (g_hotkey_ready) {
            evdevinput_watch(64);  // KEY_F6
            evdevinput_watch(65);  // KEY_F7
            evdevinput_watch(67);  // KEY_F9
            evdevinput_watch(66);  // KEY_F8
            evdevinput_watch(87);   // KEY_F11
            evdevinput_watch(103);  // KEY_UP
            evdevinput_watch(108);  // KEY_DOWN
            evdevinput_watch(28);   // KEY_ENTER
            evdevinput_watch(1);    // KEY_ESC
            evdevinput_watch(105);  // KEY_LEFT
            evdevinput_watch(106);  // KEY_RIGHT

        }
    }
    if (!g_hotkey_ready) {
        return;
    }
    if (evdevinput_take(64)) {
        g_panel_visible = !g_panel_visible;
        g_settings_dirty = 1;
    }
    if (evdevinput_take(65)) {
        g_esp = !g_esp;
        g_settings_dirty = 1;
    }
    if (evdevinput_take(67)) {
        g_sprint = !g_sprint;
        g_settings_dirty = 1;
    }
    if (evdevinput_take(66)) {
        g_emf_visible = !g_emf_visible;
        g_settings_dirty = 1;
    }
    if (evdevinput_take(87)) {
        g_menu_open = !g_menu_open;
    }
    if (g_menu_open) {
        if (evdevinput_take(103)) {
            g_menu_selected = (g_menu_selected + MENU_ITEMS - 1) % MENU_ITEMS;
        }
        if (evdevinput_take(108)) {
            g_menu_selected = (g_menu_selected + 1) % MENU_ITEMS;
        }
        if (kMenuKinds[g_menu_selected] == MENU_KIND_VALUE) {
            if (evdevinput_take(105)) {
                g_settings_dirty = 1;
                g_speed_value -= 0.1f;
                if (g_speed_value < 0.5f) {
                    g_speed_value = 0.5f;
                }
            }
            if (evdevinput_take(106)) {
                g_settings_dirty = 1;
                g_speed_value += 0.1f;
                if (g_speed_value > 5.0f) {
                    g_speed_value = 5.0f;
                }
            }
        } else {
            // Keep the arrows from queuing adjustments for the value row.
            evdevinput_take(105);
            evdevinput_take(106);
        }
        if (evdevinput_take(28)) {
            if (kMenuTargets[g_menu_selected] != NULL) {
                *kMenuTargets[g_menu_selected] = !*kMenuTargets[g_menu_selected];
            }
            g_settings_dirty = 1;
        }
        if (evdevinput_take(1)) {
            g_menu_open = 0;
        }
        // Keep the selected row inside the visible window.
        if (g_menu_selected < g_menu_scroll) {
            g_menu_scroll = g_menu_selected;
        }
        if (g_menu_selected >= g_menu_scroll + MENU_VISIBLE) {
            g_menu_scroll = g_menu_selected - MENU_VISIBLE + 1;
        }
        if (g_menu_scroll > MENU_ITEMS - MENU_VISIBLE) {
            g_menu_scroll = MENU_ITEMS - MENU_VISIBLE;
        }
        if (g_menu_scroll < 0) {
            g_menu_scroll = 0;
        }
    }
    if (g_sprint) {
        gamestate_keep_stamina(g_player_object);
    }
    if (g_speed_enabled || g_escape_boost) {
        float target_speed = g_speed_enabled ? g_speed_value : 1.6f;
        if (g_escape_boost && g_state_hunting) {
            float ghost_speed = 0.0f;
            const float distance = bridge_ghost_distance();
            // Only when the ghost is actually closing in and moving.
            if (distance > 0.0f && distance < 4.5f && bridge_ghost_speed(&ghost_speed) &&
                ghost_speed > 0.1f) {
                const float needed = ghost_speed + 0.8f;
                if (needed > target_speed) {
                    target_speed = needed;
                }
                if (target_speed > 4.0f) {
                    target_speed = 4.0f;  // walking; sprinting adds another 1.4
                }
            }
        }
        gamestate_keep_speed(target_speed);
    }
    detector_sample();
    bridge_set_bone_highlight(g_bone_highlight);
    bridge_set_cursed_highlight(g_cursed_highlight);
    bridge_set_fuse_enabled(g_fuse_highlight);
    if (g_hierarchy_env) {
        static double last_hier = 0.0;
        const double hier_now = now_seconds();
        if (hier_now - last_hier > 3.0) {
            last_hier = hier_now;
            bridge_hierarchy_dump();
        }
    }
}

// --- background state reader ------------------------------------------------

static void *state_thread(void *argument) {
    (void)argument;
    gamestate_init();
    int retry_in = 0;
    int dumps = 0;
    int test_notice = getenv("PHASMO_NOTICE_TEST") != NULL ? 1 : 0;
    for (;;) {
        crash_set_phase("state");
        GameState state;
        gamestate_poll(&state);
        bridge_set_bone_object(state.bone_object);
        bridge_set_cursed(state.cursed, state.cursed_count);
        bridge_cursed_flags(state.cursed_flags, state.cursed_count);
        bridge_set_fuse_object(state.fuse_object);
        // Salt piles are not registered anywhere; scan for instances every 30 s
        // while in a contract (the class was resolved on the main thread).
        if (state.phase == 4) {
            static double last_salt_scan = 0.0;
            const double salt_now = now_seconds();
            if (salt_now - last_salt_scan > 30.0) {
                last_salt_scan = salt_now;
                int salt_used = 0;
                int salt_total = 0;
                bridge_scan_candles();
                if (bridge_scan_salt(&salt_used, &salt_total) > 0) {
                    g_state_salt_used = salt_used;
                    g_state_salt_total = salt_total;
                    g_state_salt_ready = 1;
                    log_line("salt: %d spots, %d used", salt_total, salt_used);
                }
            }
        } else {
            g_state_salt_used = 0;
            g_state_salt_total = 0;
            g_state_salt_ready = 0;
        }
        bridge_set_evidence(state.evidence_object);
        bridge_set_players(state.players, state.player_count);
        pthread_mutex_lock(&g_hud_mutex);
        for (int i = 0; i < 4; ++i) {
            snprintf(g_player_names[i], sizeof(g_player_names[i]), "%s",
                     i < state.player_count ? state.player_names[i] : "");
        }
        pthread_mutex_unlock(&g_hud_mutex);
        if (dumps < 2 && state.have_player) {
            gamestate_dump_player();
            ++dumps;
        }
        if (test_notice && state.have_player) {
            snprintf(g_notice_text, sizeof(g_notice_text), "%s", "HUNT STARTED");
            g_notice_r = 255;
            g_notice_g = 90;
            g_notice_b = 90;
            g_notice_until = now_seconds() + 10.0;
        }
        if (!state.ready && retry_in-- <= 0) {
            // The level controller only exists inside a contract; keep looking
            // until it shows up, but do not scan every second.
            gamestate_tick();
            retry_in = 5;
        }
        pthread_mutex_lock(&g_hud_mutex);
        snprintf(g_state_room, sizeof(g_state_room), "%s",
                 state.have_player ? state.player_room : "-");
        snprintf(g_state_ghost, sizeof(g_state_ghost), "%s",
                 state.have_ghost ? state.ghost : "-");
        snprintf(g_state_ghost_room, sizeof(g_state_ghost_room), "%s",
                 state.have_ghost ? state.ghost_room : "-");
        snprintf(g_state_ghost_current, sizeof(g_state_ghost_current), "%s",
                 state.have_ghost ? state.ghost_current_room : "-");
        g_state_sanity = state.sanity;
        g_state_have_sanity = state.have_sanity;
        g_state_stamina = state.stamina;
        g_state_have_stamina = state.have_stamina;
        g_state_ghost_speed = state.ghost_speed;
        g_state_have_speed = state.have_ghost_speed;
        for (int i = 0; i < 4; ++i) {
            g_state_players[i] = i < state.player_count ? state.players[i] : 0;
        }
        g_state_player_count = state.player_count;
        g_state_local_player = state.player_object;
        g_state_ghost_target_a = state.ghost_target_a;
        g_state_ghost_target_b = state.ghost_target_b;
        g_state_audio_visible = state.audio_loop_visible;
        g_state_audio_default = state.audio_loop_default;
        g_state_interaction_f50 = state.interaction_f50;
        g_state_interaction_f54 = state.interaction_f54;
        g_state_whisper = state.whisper_radius;
        g_state_interaction_config = state.interaction_config;
        g_state_model_dots = state.ghost_model_dots;
        g_state_params_known = state.params_known;
        g_state_activity = state.activity_multiplier;
        g_state_activity_known = state.activity_known;
        g_state_dots_timer = state.dots_timer;
        g_state_dots_known = state.dots_known;
        g_state_orbs = state.orbs_evidence;
        g_state_orbs_known = state.orbs_known;
        g_state_freezing = state.freezing_evidence;
        g_state_freezing_known = state.freezing_known;
        g_state_lights_on = state.lights_on;
        g_state_lights_total = state.lights_total;
        g_state_lights_ready = state.lights_ready;
        g_state_doors_closed = state.doors_closed;
        g_state_doors_total = state.doors_total;
        g_state_doors_ready = state.doors_ready;
        static int previous_hunting = 0;
        if (state.hunting != previous_hunting) {
            previous_hunting = state.hunting;
            snprintf(g_notice_text, sizeof(g_notice_text), "%s",
                     state.hunting ? "HUNT STARTED" : "HUNT ENDED");
            g_notice_r = state.hunting ? 255 : 127;
            g_notice_g = state.hunting ? 90 : 240;
            g_notice_b = state.hunting ? 90 : 224;
            g_notice_until = now_seconds() + 2.5;
            log_line("notice: %s", state.hunting ? "HUNT STARTED" : "HUNT ENDED");
        }
        g_state_hunting = state.hunting;
        g_state_phase = state.phase;
        if (state.have_interaction) {
            g_state_interaction[0] = state.interaction[0];
            g_state_interaction[1] = state.interaction[1];
            g_state_interaction[2] = state.interaction[2];
            g_state_have_interaction = 1;
        }
        pthread_mutex_unlock(&g_hud_mutex);
        pthread_mutex_lock(&g_hud_mutex);
        g_bridge_target = state.ghost_object != 0 ? state.ghost_object : state.player_object;
        g_bridge_ghost = state.ghost_object;
        g_player_camera = state.camera;
        g_player_object = state.player_object;
        pthread_mutex_unlock(&g_hud_mutex);
        sleep(1);
    }
    return NULL;
}

static void start_state_thread(void) {
    static int started = 0;
    if (started) {
        return;
    }
    started = 1;

    pthread_t thread;
    if (pthread_create(&thread, NULL, state_thread, NULL) == 0) {
        pthread_detach(thread);
    }
}

// --- drawing ----------------------------------------------------------------

static uint32_t family_for_queue(VkQueue queue);

// --- status panel -----------------------------------------------------------
//
// Layout follows the overlay mock-up: a clipped top-right corner, a 2 px accent
// bar on the left, a dark scanlined body and segments separated by hairlines.
// Everything is drawn with the 8 px bitmap font, so values are laid out by hand.

typedef struct {
    int x;
    int y;
    int draw;  // 0 = measure only
} PanelCursor;

static const uint8_t PANEL_INK[3] = {217, 232, 236};
static const uint8_t PANEL_DIM[3] = {126, 147, 159};
static const uint8_t PANEL_AMBER[3] = {255, 194, 74};

static const char *phase_name(int phase) {
    static const char *names[] = {"unknown", "menu", "lobby", "loading", "contract", "dead"};
    if (phase < 0 || phase >= (int)(sizeof(names) / sizeof(names[0]))) {
        return "unknown";
    }
    return names[phase];
}

static void panel_theme(int phase, int hunting, uint8_t out[3]) {
    if (hunting) {
        out[0] = 255;
        out[1] = 74;
        out[2] = 74;
        return;
    }
    switch (phase) {
        case 1:  // menu
            out[0] = 154;
            out[1] = 167;
            out[2] = 178;
            break;
        case 2:  // lobby
            out[0] = 127;
            out[1] = 182;
            out[2] = 255;
            break;
        case 3:  // loading
            out[0] = 255;
            out[1] = 194;
            out[2] = 74;
            break;
        case 5:  // dead
            out[0] = 181;
            out[1] = 139;
            out[2] = 255;
            break;
        default:  // contract / unknown
            out[0] = 127;
            out[1] = 240;
            out[2] = 224;
            break;
    }
}

static void panel_rect(int x, int y, int w, int h, const uint8_t color[3]) {
    for (int dy = 0; dy < h; ++dy) {
        for (int dx = 0; dx < w; ++dx) {
            put_pixel(x + dx, y + dy, color[0], color[1], color[2]);
        }
    }
}

static void panel_text(PanelCursor *cursor, const char *text, const uint8_t color[3]) {
    if (cursor->draw) {
        draw_text(cursor->x, cursor->y, text, color[0], color[1], color[2]);
    }
    cursor->x += text_width(text);
}

static void panel_divider(PanelCursor *cursor, int height, int y_offset) {
    static const uint8_t line[3] = {27, 38, 48};
    cursor->x += 6;
    if (cursor->draw) {
        panel_rect(cursor->x, cursor->y + y_offset, 1, height, line);
    }
    cursor->x += 1 + 6;
}

static void panel_sparkline(PanelCursor *cursor, const uint8_t theme[3]) {
    const int height = 8;
    if (cursor->draw) {
        for (int i = 0; i < PANEL_FPS_SAMPLES; ++i) {
            int value = g_fps_history[i];
            if (value < 1) {
                value = 1;
            }
            if (value > 120) {
                value = 120;
            }
            int bar = (value * height + 119) / 120;
            if (bar < 1) {
                bar = 1;
            }
            panel_rect(cursor->x + i, cursor->y + height - bar, 1, bar, theme);
        }
    }
    cursor->x += PANEL_FPS_SAMPLES;
}

static void panel_proximity(PanelCursor *cursor, float distance, const uint8_t theme[3]) {
    static const uint8_t track[3] = {35, 45, 52};
    const int width = 22;
    const int height = 3;
    const int y = cursor->y + (8 - height) / 2;
    if (cursor->draw) {
        panel_rect(cursor->x, y, width, height, track);
        float ratio = 1.0f - distance / 40.0f;
        if (ratio < 0.18f) {
            ratio = 0.18f;  // never an empty bar
        }
        if (ratio > 1.0f) {
            ratio = 1.0f;
        }
        panel_rect(cursor->x, y, (int)((float)width * ratio), height, theme);
    }
    cursor->x += width;
}


static void panel_hunt_tag(PanelCursor *cursor, const uint8_t red[3]) {
    static const uint8_t ink[3] = {22, 9, 10};
    const char *text = "HUNTING";
    const int width = text_width(text) + 8;
    const int height = 10;
    if (cursor->draw) {
        panel_rect(cursor->x, cursor->y - 1, width, height, red);
        draw_text(cursor->x + 4, cursor->y, text, ink[0], ink[1], ink[2]);
    }
    cursor->x += width;
}

static void panel_row_state(PanelCursor *cursor, int fps, int phase, const char *room,
                            float sanity, int have_sanity, float stamina, int have_stamina,
                            int show_room, const uint8_t theme[3]) {
    char buffer[64];
    panel_text(cursor, "FPS", PANEL_DIM);
    cursor->x += 4;
    snprintf(buffer, sizeof(buffer), "%d", fps);
    panel_text(cursor, buffer, PANEL_INK);
    cursor->x += 4;
    panel_sparkline(cursor, theme);

    panel_divider(cursor, 8, 0);
    if (cursor->draw) {
        panel_rect(cursor->x, cursor->y + 2, 4, 4, theme);
    }
    cursor->x += 4 + 4;
    panel_text(cursor, phase_name(phase), theme);

    // Everything about the player stays on this line.
    if (show_room) {
        panel_divider(cursor, 8, 0);
        panel_text(cursor, "Room:", PANEL_DIM);
        cursor->x += 4;
        panel_text(cursor, room, PANEL_INK);
    }
    if (have_sanity) {
        panel_divider(cursor, 8, 0);
        panel_text(cursor, "Sanity", PANEL_DIM);
        cursor->x += 4;
        snprintf(buffer, sizeof(buffer), "%.0f%%", (double)sanity);
        panel_text(cursor, buffer, PANEL_INK);
    }
    if (have_stamina) {
        panel_divider(cursor, 8, 0);
        panel_text(cursor, "Stam", PANEL_DIM);
        cursor->x += 4;
        snprintf(buffer, sizeof(buffer), "%.1f", (double)stamina);
        panel_text(cursor, buffer, PANEL_INK);
    }
}

static void panel_row_info(PanelCursor *cursor, const char *ghost, float distance,
                           const char *favourite, const char *ghost_room, float ghost_speed,
                           int have_speed, int hunting, int show_ghost, const uint8_t theme[3]) {
    char buffer[64];
    // Everything about the ghost lives on the second line.
    if (show_ghost) {
        panel_divider(cursor, 12, 0);
        panel_text(cursor, "Ghost:", PANEL_DIM);
        cursor->x += 4;
        panel_text(cursor, ghost, PANEL_INK);
        if (distance >= 0.0f) {
            cursor->x += 4;
            snprintf(buffer, sizeof(buffer), "(%d m)", (int)(distance + 0.5f));
            panel_text(cursor, buffer, theme);
            cursor->x += 6;
            panel_proximity(cursor, distance, theme);
        }
        panel_divider(cursor, 12, 0);
        panel_text(cursor, "Fav room:", PANEL_DIM);
        cursor->x += 4;
        panel_text(cursor, favourite, PANEL_INK);
    }
    if (ghost_room != NULL && ghost_room[0] != '-' && ghost_room[0] != 0) {
        panel_divider(cursor, 12, 0);
        panel_text(cursor, "Room:", PANEL_DIM);
        cursor->x += 4;
        panel_text(cursor, ghost_room, PANEL_AMBER);
    }
    if (have_speed) {
        panel_divider(cursor, 12, 0);
        panel_text(cursor, "Spd", PANEL_DIM);
        cursor->x += 4;
        snprintf(buffer, sizeof(buffer), "%.1f", (double)ghost_speed);
        panel_text(cursor, buffer, PANEL_AMBER);
    }
    if (hunting) {
        cursor->x += 8;
        panel_hunt_tag(cursor, theme);
    }
}

// The outline is a rectangle with the top-right corner cut at 45 degrees.
static int panel_max_x(int width, int y) {
    if (y < 7) {
        return width - 7 + y;
    }
    return width - 1;
}

static int panel_inside(int width, int height, int x, int y) {
    return x >= 0 && y >= 0 && y < height && x <= panel_max_x(width, y);
}

// Fills the panel for the current state and returns its size.
static void rasterize_panel(int *width, int *height, int fps, int phase, const char *room,
                            const char *ghost, float distance, const char *favourite, int hunting,
                            const char *ghost_room, float sanity, int have_sanity,
                            float stamina, int have_stamina, float ghost_speed,
                            int have_speed) {
    uint8_t theme[3];
    panel_theme(phase, hunting, theme);
    const int show_room = phase == 4 || phase == 5;
    const int show_ghost = phase == 4 || phase == 5;

    PanelCursor measure = {0, 0, 0};
    panel_row_state(&measure, fps, phase, room, sanity, have_sanity, stamina, have_stamina,
                    show_room, theme);
    const int state_width = measure.x;
    PanelCursor measure_keys = {0, 0, 0};
    panel_row_info(&measure_keys, ghost, distance, favourite, ghost_room, ghost_speed, have_speed,
                   hunting, show_ghost, theme);
    const int key_width = measure_keys.x;

    int content_width = state_width > key_width ? state_width : key_width;
    if (content_width > PANEL_MAX_WIDTH - 16) {
        content_width = PANEL_MAX_WIDTH - 16;
    }
    const int panel_width = content_width + 6 + 7 + 1;
    const int panel_height = 36;

    // Body: near-black with a faint scanline every third row.
    static const uint8_t body[3] = {5, 9, 13};
    static const uint8_t scanline[3] = {8, 11, 15};
    for (int y = 0; y < panel_height; ++y) {
        const int max_x = panel_max_x(panel_width, y);
        for (int x = 0; x <= max_x; ++x) {
            put_pixel(x, y, body[0], body[1], body[2]);
        }
        if (y % 3 == 2) {
            for (int x = 0; x <= max_x; ++x) {
                put_pixel(x, y, scanline[0], scanline[1], scanline[2]);
            }
        }
    }
    // Hairline outline: the lit edges take the theme colour, the far ones fade out.
    uint8_t edge_dark[3] = {(uint8_t)(theme[0] / 2), (uint8_t)(theme[1] / 2),
                            (uint8_t)(theme[2] / 2)};
    for (int y = 0; y < panel_height; ++y) {
        for (int x = 0; x <= panel_max_x(panel_width, y); ++x) {
            if (!panel_inside(panel_width, panel_height, x, y)) {
                continue;
            }
            const int left = !panel_inside(panel_width, panel_height, x - 1, y);
            const int right = !panel_inside(panel_width, panel_height, x + 1, y);
            const int top = !panel_inside(panel_width, panel_height, x, y - 1);
            const int bottom = !panel_inside(panel_width, panel_height, x, y + 1);
            if (!left && !right && !top && !bottom) {
                continue;
            }
            // The clipped corner is a lit diagonal, not the dim right edge.
            const int diagonal = right && y < 7;
            const uint8_t *color = (left || top || diagonal) ? theme : edge_dark;
            put_pixel(x, y, color[0], color[1], color[2]);
        }
    }
    // 2 px accent bar on the left, inset from the outline.
    for (int y = 2; y < panel_height - 2; ++y) {
        put_pixel(1, y, theme[0], theme[1], theme[2]);
        put_pixel(2, y, theme[0], theme[1], theme[2]);
    }

    PanelCursor state = {6, 6, 1};
    panel_row_state(&state, fps, phase, room, sanity, have_sanity, stamina, have_stamina,
                    show_room, theme);
    PanelCursor keys = {6, 18, 1};
    panel_row_info(&keys, ghost, distance, favourite, ghost_room, ghost_speed, have_speed, hunting,
                   show_ghost, theme);

    *width = panel_width;
    *height = panel_height;
}

// --- F11 control menu -------------------------------------------------------
//
// Staged in the lower half of the panel buffer (the panel uses the first rows,
// the meter chip row 160) and copied out in strips so its clipped corner is real.

#define MENU_ROW 300
#define MENU_WIDTH 560
#define MENU_HEIGHT 344

// The staging buffer is shared by the panel, the meter chip and the menu; these
// catch a future layout change at build time instead of corrupting memory.
_Static_assert(MENU_ROW + MENU_HEIGHT <= PANEL_MAX_HEIGHT, "menu must fit the staging buffer");
_Static_assert(MENU_WIDTH <= PANEL_MAX_WIDTH, "menu must fit the staging buffer width");

static void menu_text_scaled(int x, int y, const char *text, int scale, uint8_t r, uint8_t g,
                             uint8_t b) {
    int cursor = x;
    for (const char *c = text; *c != 0; ++c) {
        const unsigned char character = (unsigned char)*c;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                for (int dy = 0; dy < scale; ++dy) {
                    for (int dx = 0; dx < scale; ++dx) {
                        put_pixel(cursor + column * scale + dx, y + row * scale + dy, r, g, b);
                    }
                }
            }
        }
        cursor += GLYPH_PX * scale + scale;
    }
}

static int menu_text_width_scaled(const char *text, int scale) {
    const int length = (int)strlen(text);
    return length > 0 ? length * GLYPH_PX * scale + (length - 1) * scale : 0;
}

static void rasterize_menu(int *out_x, int *out_y, int *out_w, int *out_h, uint32_t screen_width,
                           uint32_t screen_height) {
    static const uint8_t theme[3] = {127, 240, 224};
    static const uint8_t ink[3] = {217, 232, 236};
    static const uint8_t dim[3] = {126, 147, 159};
    static const uint8_t line[3] = {27, 38, 48};
    static const uint8_t body[3] = {5, 9, 13};
    static const uint8_t selected_bg[3] = {13, 27, 31};
    static const uint8_t switch_off[3] = {83, 99, 107};
    static const uint8_t knob_off[3] = {102, 115, 124};

    // Body with the 16 px clipped corner and the themed hairline.
    for (int row = 0; row < MENU_HEIGHT; ++row) {
        const int max_x = row < 16 ? MENU_WIDTH - 16 + row : MENU_WIDTH - 1;
        for (int column = 0; column <= max_x; ++column) {
            uint8_t r = body[0];
            uint8_t g = body[1];
            uint8_t b = body[2];
            if (column == 0 || row == 0 || column == max_x || row == MENU_HEIGHT - 1) {
                const int lit = (column == 0 || row == 0 || (row < 16 && column == max_x));
                r = lit ? theme[0] : (uint8_t)(theme[0] / 2);
                g = lit ? theme[1] : (uint8_t)(theme[1] / 2);
                b = lit ? theme[2] : (uint8_t)(theme[2] / 2);
            } else if ((row % 3) == 2) {
                r = 8;
                g = 11;
                b = 15;
            }
            put_pixel(column, MENU_ROW + row, r, g, b);
        }
    }
    // 3 px accent on the left.
    panel_rect(1, MENU_ROW + 2, 3, MENU_HEIGHT - 4, theme);

    menu_text_scaled(16, MENU_ROW + 14, "PhasmoSDK", 3, theme[0], theme[1], theme[2]);
    draw_text(18, MENU_ROW + 48, "CONTROL PANEL // BUILD 0.4", dim[0], dim[1], dim[2]);
    const char *status = "STATUS: ACTIVE";
    const char *profile = "PROFILE: DEFAULT";
    draw_text(MENU_WIDTH - 14 - text_width(status), MENU_ROW + 16, status, theme[0], theme[1],
              theme[2]);
    draw_text(MENU_WIDTH - 14 - text_width(profile), MENU_ROW + 28, profile, dim[0], dim[1],
              dim[2]);
    panel_rect(10, MENU_ROW + 64, MENU_WIDTH - 20, 1, line);

    for (int visible = 0; visible < MENU_VISIBLE; ++visible) {
        const int i = g_menu_scroll + visible;
        if (i >= MENU_ITEMS) {
            break;
        }
        if (kMenuNames[i] == NULL || kMenuHints[i] == NULL) {
            continue;  // a table entry is missing; never feed NULL to draw_text
        }
        const int item_y = MENU_ROW + 72 + visible * 34;
        if (i == g_menu_selected) {
            panel_rect(8, item_y, MENU_WIDTH - 16, 32, selected_bg);
            panel_rect(8, item_y, 2, 32, theme);
        }
        draw_text(18, item_y + 6, kMenuNames[i], ink[0], ink[1], ink[2]);
        draw_text(18, item_y + 18, kMenuHints[i], dim[0], dim[1], dim[2]);

        const int on = kMenuTargets[i] != NULL ? *kMenuTargets[i] != 0 : 0;
        const int sx = MENU_WIDTH - 48;
        const int sy = item_y + 9;
        for (int row = 0; row < 14; ++row) {
            for (int column = 0; column < 28; ++column) {
                const int border = (row == 0 || row == 13 || column == 0 || column == 27);
                if (border) {
                    const uint8_t *color = on ? theme : switch_off;
                    put_pixel(sx + column, MENU_ROW + sy + row, color[0], color[1], color[2]);
                } else if (on) {
                    put_pixel(sx + column, MENU_ROW + sy + row, 24, 60, 56);
                } else {
                    put_pixel(sx + column, MENU_ROW + sy + row, body[0], body[1], body[2]);
                }
            }
        }
        const uint8_t *knob = on ? theme : knob_off;
        panel_rect(sx + (on ? 16 : 3), MENU_ROW + sy + 3, 8, 8, knob);
        // Current value, right-aligned just before the switch.
        char value_text[16];
        if (kMenuKinds[i] == MENU_KIND_VALUE) {
            snprintf(value_text, sizeof(value_text), "%.1fx", (double)g_speed_value);
        } else {
            snprintf(value_text, sizeof(value_text), "%s", on ? "ON" : "OFF");
        }
        const int state_x = sx - 10 - text_width(value_text);
        const uint8_t *state_color = on ? theme : knob_off;
        draw_text(state_x, item_y + 13, value_text, state_color[0], state_color[1],
                  state_color[2]);
    }
    // Scrollbar: only when the list does not fit.
    if (MENU_ITEMS > MENU_VISIBLE) {
        const int track_y = MENU_ROW + 72;
        const int track_h = MENU_VISIBLE * 34 - 4;
        panel_rect(MENU_WIDTH - 8, track_y, 2, track_h, line);
        int thumb_h = track_h * MENU_VISIBLE / MENU_ITEMS;
        if (thumb_h < 12) {
            thumb_h = 12;
        }
        const int max_scroll = MENU_ITEMS - MENU_VISIBLE;
        const int thumb_y = track_y + (track_h - thumb_h) * g_menu_scroll / (max_scroll > 0 ? max_scroll : 1);
        panel_rect(MENU_WIDTH - 8, thumb_y, 2, thumb_h, theme);
    }

    const int footer_y = MENU_ROW + MENU_HEIGHT - 32;
    panel_rect(10, footer_y, MENU_WIDTH - 20, 1, line);
    draw_text(16, footer_y + 9, "UP/DOWN  NAVIGATE    ENTER  TOGGLE    F11/ESC  CLOSE",
              dim[0], dim[1], dim[2]);

    int x = ((int)screen_width - MENU_WIDTH) / 2;
    int y = ((int)screen_height - MENU_HEIGHT) / 2;
    if (x < 4) {
        x = 4;
    }
    if (y < 4) {
        y = 4;
    }
    if (x + MENU_WIDTH > (int)screen_width - 4) {
        x = (int)screen_width - MENU_WIDTH - 4;
    }
    if (y + MENU_HEIGHT > (int)screen_height - 4) {
        y = (int)screen_height - MENU_HEIGHT - 4;
    }
    *out_x = x;
    *out_y = y;
    *out_w = MENU_WIDTH;
    *out_h = MENU_HEIGHT;
}

static void destroy_resources(void) {
    if (g_device.pool != NULL && g_device.DestroyCommandPool != NULL) {
        g_device.DestroyCommandPool(g_device.device, g_device.pool, NULL);
    }
    if (g_device.buffer != NULL && g_device.DestroyBuffer != NULL) {
        g_device.DestroyBuffer(g_device.device, g_device.buffer, NULL);
    }
    if (g_device.memory != NULL && g_device.FreeMemory != NULL) {
        g_device.FreeMemory(g_device.device, g_device.memory, NULL);
    }
    if (g_device.canvas != NULL && g_device.DestroyBuffer != NULL) {
        g_device.DestroyBuffer(g_device.device, g_device.canvas, NULL);
    }
    if (g_device.canvas_memory != NULL && g_device.FreeMemory != NULL) {
        g_device.FreeMemory(g_device.device, g_device.canvas_memory, NULL);
    }
    g_device.buffer = NULL;
    g_device.memory = NULL;
    g_device.pixels = NULL;
    g_device.canvas = NULL;
    g_device.canvas_memory = NULL;
    g_device.canvas_pixels = NULL;
    g_device.pool = NULL;
    memset(g_device.commands, 0, sizeof(g_device.commands));
    memset(g_device.fences, 0, sizeof(g_device.fences));
    g_device.frame_index = 0;
    g_device.resources_complete = 0;
}

static bool create_resources(void) {
    if (g_device.resources_complete) {
        return true;
    }
    if (g_device.buffer != NULL || g_device.memory != NULL || g_device.pool != NULL ||
        g_device.canvas != NULL) {
        // A previous attempt failed half way; start over instead of reporting
        // success with missing pieces.
        destroy_resources();
    }
    if (g_device.queue_family == UINT32_MAX || g_device.CreateBuffer == NULL) {
        return false;
    }

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = (VkDeviceSize)PANEL_MAX_WIDTH * PANEL_MAX_HEIGHT * 4,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (g_device.CreateBuffer(g_device.device, &buffer_info, NULL, &g_device.buffer) != VK_SUCCESS) {
        log_line("overlay: vkCreateBuffer failed");
        return false;
    }

    VkMemoryRequirements requirements = {};
    g_device.GetBufferMemoryRequirements(g_device.device, g_device.buffer, &requirements);

    // Find a memory type the buffer accepts and that we can actually map. The
    // device memory properties are not reachable through the layer chain
    // without the instance, so every acceptable type is tried in turn.
    uint32_t type_index = UINT32_MAX;
    for (uint32_t i = 0; i < 32; ++i) {
        if ((requirements.memoryTypeBits & (1u << i)) == 0) {
            continue;
        }
        VkMemoryAllocateInfo alloc_info = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = i,
        };
        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (g_device.AllocateMemory(g_device.device, &alloc_info, NULL, &memory) != VK_SUCCESS) {
            continue;
        }
        if (g_device.BindBufferMemory(g_device.device, g_device.buffer, memory, 0) != VK_SUCCESS) {
            if (g_device.FreeMemory != NULL) {
                g_device.FreeMemory(g_device.device, memory, NULL);
            }
            continue;
        }
        void *pixels = NULL;
        if (g_device.MapMemory(g_device.device, memory, 0, VK_WHOLE_SIZE, 0, &pixels) !=
            VK_SUCCESS) {
            if (g_device.FreeMemory != NULL) {
                g_device.FreeMemory(g_device.device, memory, NULL);
            }
            continue;
        }
        g_device.memory = memory;
        g_device.pixels = (uint8_t *)pixels;
        type_index = i;
        break;
    }
    if (type_index == UINT32_MAX) {
        log_line("overlay: no mappable memory type for the overlay buffer");
        return false;
    }

    // Second buffer for the skeleton: lines are drawn anywhere on screen, so
    // the copy region is the bounding box of the projected bones.
    VkBufferCreateInfo canvas_info = buffer_info;
    canvas_info.size = (VkDeviceSize)CANVAS_WIDTH * CANVAS_HEIGHT * 4;
    if (g_device.CreateBuffer(g_device.device, &canvas_info, NULL, &g_device.canvas) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements canvas_requirements = {};
    g_device.GetBufferMemoryRequirements(g_device.device, g_device.canvas, &canvas_requirements);
    VkMemoryAllocateInfo canvas_alloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = canvas_requirements.size,
        .memoryTypeIndex = type_index,
    };
    if (g_device.AllocateMemory(g_device.device, &canvas_alloc, NULL, &g_device.canvas_memory) !=
        VK_SUCCESS) {
        return false;
    }
    if (g_device.BindBufferMemory(g_device.device, g_device.canvas, g_device.canvas_memory, 0) !=
        VK_SUCCESS) {
        return false;
    }
    if (g_device.MapMemory(g_device.device, g_device.canvas_memory, 0, VK_WHOLE_SIZE, 0,
                           (void **)&g_device.canvas_pixels) != VK_SUCCESS) {
        return false;
    }

    VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = g_device.queue_family,
    };
    if (g_device.CreateCommandPool(g_device.device, &pool_info, NULL, &g_device.pool) != VK_SUCCESS) {
        return false;
    }
    g_pool_family = g_device.queue_family;
    VkCommandBufferAllocateInfo command_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = g_device.pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = OVERLAY_FRAMES,
    };
    if (g_device.AllocateCommandBuffers(g_device.device, &command_info, g_device.commands) !=
        VK_SUCCESS) {
        return false;
    }
    // One fence per command buffer, all signalled so the first frames can be
    // recorded without waiting.
    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    for (int i = 0; i < OVERLAY_FRAMES; ++i) {
        if (g_device.CreateFence(g_device.device, &fence_info, NULL, &g_device.fences[i]) !=
            VK_SUCCESS) {
            return false;
        }
    }
    g_device.frame_index = 0;
    g_device.resources_complete = 1;
    log_line("overlay: resources ready (%dx%d buffer, family %u, mem type %u)",
             PANEL_MAX_WIDTH, PANEL_MAX_HEIGHT, g_device.queue_family, type_index);
    return true;
}

static Chain *find_chain(VkSwapchainKHR handle) {
    for (int i = 0; i < g_chain_count; ++i) {
        if (g_chains[i].handle == handle) {
            return &g_chains[i];
        }
    }
    return NULL;
}

static bool tracing(void) {
    static int enabled = -1;
    if (enabled < 0) {
        enabled = getenv("PHASMO_VK_TRACE") != NULL ? 1 : 0;
    }
    return enabled == 1;
}

static void update_bridge(uint32_t screen_width, uint32_t screen_height) {
    static int started = -1;
    if (started < 0) {
        const char *value = getenv("PHASMO_VK_BRIDGE");
        started = (value == NULL || value[0] != '0') ? 1 : 0;  // on by default
        if (!started) {
            return;
        }
    }
    if (!started) {
        return;
    }
    pthread_mutex_lock(&g_hud_mutex);
    const unsigned long long ghost = g_bridge_ghost;
    const unsigned long long target = g_bridge_target;
    pthread_mutex_unlock(&g_hud_mutex);
    // Test mode: synthesise a stick figure so the bone renderer can be checked
    // without a contract. Same path the real ghost data takes.
    static int test_mode = -1;
    if (test_mode < 0) {
        test_mode = getenv("PHASMO_VK_ESP_TEST") != NULL ? 1 : 0;
    }
    if (test_mode) {
        static const int pairs[][4] = {
            {960, 300, 960, 380}, {960, 380, 960, 460}, {960, 460, 960, 520},
            {900, 380, 860, 440}, {860, 440, 840, 500},
            {1020, 380, 1060, 440}, {1060, 440, 1080, 500},
            {930, 520, 910, 620}, {910, 620, 900, 700},
            {990, 520, 1010, 620}, {1010, 620, 1020, 700},
            {930, 300, 960, 300}, {990, 300, 960, 300},
        };
        const int count = (int)(sizeof(pairs) / sizeof(pairs[0]));
        pthread_mutex_lock(&g_hud_mutex);
        for (int i = 0; i < count && i < 21; ++i) {
            g_segments[i][0] = (float)pairs[i][0];
            g_segments[i][1] = (float)pairs[i][1];
            g_segments[i][2] = (float)pairs[i][2];
            g_segments[i][3] = (float)pairs[i][3];
        }
        g_segment_count = count;
        pthread_mutex_unlock(&g_hud_mutex);
        return;
    }

    static int autostart = -1;
    if (autostart < 0) {
        autostart = getenv("PHASMO_VK_AUTOSTART") != NULL ? 1 : 0;
        if (autostart) {
            log_line("autostart: requested");
            bridge_poll();  // resolves il2cpp first
            bridge_start_contract();
        }
    }

    // Only touch il2cpp once the ghost exists. Doing it for the player as soon
    // as the lobby loads made the game hang on the "Initializing..." screen.
    if (g_player_camera != 0) {
        bridge_set_camera(g_player_camera);
    }
    pthread_mutex_lock(&g_hud_mutex);
    const unsigned long long player_object = g_player_object;
    pthread_mutex_unlock(&g_hud_mutex);
    if (player_object != 0) {
        bridge_set_player(player_object);
    }
    hotkeys_poll();
    // Give the scene a few seconds to settle: resolving il2cpp and calling into
    // it while a level is still streaming is what this build does not survive.
    static double ghost_seen = 0.0;
    if (ghost == 0) {
        ghost_seen = 0.0;
    } else if (ghost_seen == 0.0) {
        ghost_seen = now_seconds();
    }
    const int settled = ghost != 0 && ghost_seen != 0.0 && now_seconds() - ghost_seen > 4.0;
    static double last_players = 0.0;
    static int last_players_phase = -1;
    static double players_phase_since = 0.0;
    const int players_phase_now = g_state_phase;
    if (players_phase_now != last_players_phase) {
        last_players_phase = players_phase_now;
        players_phase_since = now_seconds();
    }
    // The lobby needs a few seconds after load before il2cpp can be touched: doing
    // it during "Initializing..." used to wedge the game.
    const int lobby_ready =
        players_phase_now == 2 && now_seconds() - players_phase_since > 6.0;
    const int players_phase =
        players_phase_now == 4 || players_phase_now == 5 || lobby_ready;
    if (players_phase && g_players_esp && g_panel_visible &&
        now_seconds() - last_players > 0.1) {
        last_players = now_seconds();
        bridge_prepare();
        bridge_request_player_bones();
    }
    // The skeleton is rebuilt at 25 Hz: each bone is a managed call from the
    // presenting thread, and 70 times a second occasionally wedged the game.
    static double last_skeleton = 0.0;
    static double last_poll = 0.0;
    const double skeleton_now = now_seconds();
    if (!settled || !g_panel_visible) {
        // F6 off disables the whole world overlay; the F7/F8/F9 states are kept
        // and nothing needs to be fetched while hidden.
        pthread_mutex_lock(&g_hud_mutex);
        g_segment_count = 0;
        pthread_mutex_unlock(&g_hud_mutex);
    } else if (g_esp) {
        if (skeleton_now - last_skeleton > (g_state_hunting ? 0.08 : 0.04)) {
            last_skeleton = skeleton_now;
            bridge_set_target(target);
            // First call resolves the runtime and installs the update hook; the hook
            // then performs the poll and the bone collection on the main thread.
            bridge_prepare();
            bridge_request_bones();
        }
    } else {
        pthread_mutex_lock(&g_hud_mutex);
        g_segment_count = 0;
        pthread_mutex_unlock(&g_hud_mutex);
        // F7 off: still poll the ghost every 200 ms so the panel distance lives.
        if (skeleton_now - last_poll > 0.2) {
            last_poll = skeleton_now;
            bridge_set_target(target);
            bridge_prepare();
            bridge_request_poll();
        }
    }
}

static void canvas_plot(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || y < 0 || x >= CANVAS_WIDTH || y >= CANVAS_HEIGHT) {
        return;
    }
    uint8_t *pixel = g_device.canvas_pixels + ((size_t)y * CANVAS_WIDTH + x) * 4;
    // The swapchain image is B8G8R8A8_UNORM; storing RGB here swapped red/blue.
    pixel[0] = b;
    pixel[1] = g;
    pixel[2] = r;
    pixel[3] = 255;
}

void overlay_canvas_pixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    canvas_plot(x, y, r, g, b);
}

static void canvas_line(int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    int error = dx - dy;
    for (;;) {
        canvas_plot(x0, y0, r, g, b);
        canvas_plot(x0 + 1, y0, r, g, b);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int doubled = 2 * error;
        if (doubled > -dy) {
            error -= dy;
            x0 += sx;
        }
        if (doubled < dx) {
            error += dx;
            y0 += sy;
        }
    }
}

// Paints the skeleton into the canvas and returns the squares to copy. buffer ->
// image copies cannot blend, so every copied square must be fully covered by the
// stroke. Bones are drawn as overlapping 3x3 tiles (a thin continuous line) and
// the joints as 5x5 dots, which keeps the ghost readable instead of a green blob.
#define BONE_LINE 3
#define BONE_JOINT 5
#define BONE_HALO 7
#define BONE_STEP 2
#define BONE_HALO_STEP 3
#define SKELETON_MAX_TILES 2000

static void add_bone_tile(int *xs, int *ys, int *sizes, int *points, int max_points, int x, int y,
                          int size, uint8_t r, uint8_t g, uint8_t b, uint32_t swapchain_width,
                          uint32_t swapchain_height) {
    if (*points >= max_points) {
        return;
    }
    const int half = size / 2;
    if (x < half || y < half || x >= (int)swapchain_width - half ||
        y >= (int)swapchain_height - half) {
        return;
    }
    for (int k = 0; k < *points; ++k) {
        const int dx = xs[k] - x;
        const int dy = ys[k] - y;
        if (dx * dx + dy * dy <= 1 && sizes[k] == size) {
            return;  // already painted, the copy would be redundant
        }
    }
    for (int dy = -half; dy <= half; ++dy) {
        for (int dx = -half; dx <= half; ++dx) {
            canvas_plot(x + dx, y + dy, r, g, b);
        }
    }
    xs[*points] = x;
    ys[*points] = y;
    sizes[*points] = size;
    ++*points;
}

static int prepare_skeleton_points(int *xs, int *ys, int *sizes, int max_points,
                                   uint32_t swapchain_width, uint32_t swapchain_height) {
    float segments[21][4];
    int count = 0;
    pthread_mutex_lock(&g_hud_mutex);
    memcpy(segments, g_segments, sizeof(segments));
    count = g_segment_count;
    pthread_mutex_unlock(&g_hud_mutex);
    if (count <= 0 || g_device.canvas_pixels == NULL) {
        return 0;
    }

    const float pulse =
        0.5f + 0.5f * sinf((float)now_seconds() * 6.0f);
    uint8_t halo_r = 0, halo_g = 60, halo_b = 35;
    uint8_t core_r = (uint8_t)(60 + 90 * pulse), core_g = 255;
    uint8_t core_b = (uint8_t)(120 + 40 * pulse);
    if (g_state_hunting) {
        halo_r = 70;
        halo_g = 0;
        halo_b = 0;
        core_r = (uint8_t)(180 + 75 * pulse);
        core_g = 60;
        core_b = 60;
    }
    int points = 0;
    // Two passes: a soft, wide halo first, the bright core on top. The canvas is
    // painted in this order, so the core always covers the halo centre.
    for (int pass = g_skeleton_glow ? 0 : 1; pass < 2; ++pass) {
        const int size = pass == 0 ? BONE_HALO : BONE_LINE;
        const int step_px = pass == 0 ? BONE_HALO_STEP : BONE_STEP;
        const uint8_t r = pass == 0 ? halo_r : core_r;
        const uint8_t g = pass == 0 ? halo_g : core_g;
        const uint8_t b = pass == 0 ? halo_b : core_b;
        for (int i = 0; i < count && points < max_points; ++i) {
            const float x0f = segments[i][0];
            const float y0f = segments[i][1];
            const float x1f = segments[i][2];
            const float y1f = segments[i][3];
            if (!(x0f == x0f) || !(y0f == y0f) || !(x1f == x1f) || !(y1f == y1f) ||
                x0f < -10000.0f || x0f > 10000.0f || y0f < -10000.0f || y0f > 10000.0f ||
                x1f < -10000.0f || x1f > 10000.0f || y1f < -10000.0f || y1f > 10000.0f) {
                continue;
            }
            const float dx = x1f - x0f;
            const float dy = y1f - y0f;
            const float length = sqrtf(dx * dx + dy * dy);
            if (!(length == length) || length > 5000.0f) {
                continue;
            }
            int steps = (int)(length / (float)step_px);
            if (steps < 1) {
                steps = 1;
            }
            if (steps > 2000) {
                steps = 2000;
            }
            for (int step = 1; step < steps; ++step) {
                const float t = (float)step / (float)steps;
                add_bone_tile(xs, ys, sizes, &points, max_points, (int)(x0f + dx * t),
                              (int)(y0f + dy * t), size, r, g, b, swapchain_width,
                              swapchain_height);
            }
            if (pass == 1) {
                add_bone_tile(xs, ys, sizes, &points, max_points, (int)x0f, (int)y0f,
                              BONE_JOINT, core_r, core_g, core_b, swapchain_width,
                              swapchain_height);
                add_bone_tile(xs, ys, sizes, &points, max_points, (int)x1f, (int)y1f,
                              BONE_JOINT, core_r, core_g, core_b, swapchain_width,
                              swapchain_height);
            }
        }
    }

    return points;

}

static void canvas_text_scaled(int origin_x, int origin_y, const char *value, int scale,
                               uint8_t r, uint8_t g, uint8_t b) {
    int x = origin_x;
    for (const char *cursor = value; *cursor != 0; ++cursor) {
        const unsigned char character = (unsigned char)*cursor;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                for (int dy = 0; dy < scale; ++dy) {
                    for (int dx = 0; dx < scale; ++dx) {
                        canvas_plot(x + column * scale + dx, origin_y + row * scale + dy, r, g,
                                    b);
                    }
                }
            }
        }
        x += GLYPH_PX * scale;
    }
}

static void marker_tile(int *xs, int *ys, int *sizes, int *count, int max_tiles, int x, int y,
                        int size, uint8_t r, uint8_t g, uint8_t b, uint32_t screen_width,
                        uint32_t screen_height);
static void marker_line(int *xs, int *ys, int *sizes, int *count, int max_tiles, int x0, int y0,
                        int x1, int y1, uint8_t r, uint8_t g, uint8_t b, uint32_t screen_width,
                        uint32_t screen_height);

// Hunt banner: bright letter-spaced text flanked by two rules, as in the mock-up.
// Drawn as tiles so it has no background plate.
#define NOTICE_MAX_TILES 6000

static void notice_glyphs(int *xs, int *ys, int *sizes, int *count, int max_tiles, int origin_x,
                          int origin_y, const char *text, uint8_t r, uint8_t g, uint8_t b,
                          int scale, int spacing, int tile, uint32_t screen_width,
                          uint32_t screen_height) {
    int x = origin_x;
    for (const char *cursor = text; *cursor != 0; ++cursor) {
        const unsigned char character = (unsigned char)*cursor;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                marker_tile(xs, ys, sizes, count, max_tiles,
                            x + column * scale + scale / 2,
                            origin_y + row * scale + scale / 2, tile, r, g, b, screen_width,
                            screen_height);
            }
        }
        x += GLYPH_PX * scale + spacing;
    }
}

// Fills the tile list for the current notification. Returns the tile count.
static int rasterize_notice(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                            int *sizes, int *out_count) {
    if (!g_banner_visible) {
        return 0;
    }
    if (g_notice_text[0] == 0 || now_seconds() > g_notice_until) {
        return 0;
    }
    const int scale = 2;
    const int spacing = 3;
    const int length = (int)strlen(g_notice_text);
    if (length <= 0) {
        return 0;
    }
    const int text_width = length * GLYPH_PX * scale + (length - 1) * spacing;
    const int line_length = 60;
    const int gap = 14;
    const int total = text_width + 2 * (gap + line_length);
    int x = ((int)screen_width - total) / 2;
    if (x < 8) {
        x = 8;
    }
    int y = (int)screen_height * 7 / 100;
    if (y < 24) {
        y = 24;
    }
    int count = 0;
    const uint8_t r = g_notice_r;
    const uint8_t g = g_notice_g;
    const uint8_t b = g_notice_b;
    const int text_x = x + line_length + gap;
    // Dim, wider pass first: the brighter tiles are copied on top of it and the
    // leftovers read as a glow.
    notice_glyphs(xs, ys, sizes, &count, NOTICE_MAX_TILES, text_x, y, g_notice_text,
                  (uint8_t)(r / 3), (uint8_t)(g / 3), (uint8_t)(b / 3), scale, spacing, 5,
                  screen_width, screen_height);
    notice_glyphs(xs, ys, sizes, &count, NOTICE_MAX_TILES, text_x, y, g_notice_text, r, g, b,
                  scale, spacing, 3, screen_width, screen_height);
    const int line_y = y + GLYPH_PX * scale / 2;
    marker_line(xs, ys, sizes, &count, NOTICE_MAX_TILES, x, line_y, x + line_length, line_y, r, g,
                b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &count, NOTICE_MAX_TILES, x + total - line_length, line_y, x + total,
                line_y, r, g, b, screen_width, screen_height);
    *out_count = count;
    return count;
}

// --- loading screen ---------------------------------------------------------
//
// While the level is loading (or the phase is still unknown) the game shows a
// black screen, so the overlay draws the boot screen from the mock-up: the title,
// a 21-cell progress bar and the boot steps. Fake progress drives the bar; the
// steps follow it.
#define LOADING_MAX_TILES 4096

static void loading_text(int *xs, int *ys, int *sizes, int *count, int x, int y, const char *text,
                         uint8_t r, uint8_t g, uint8_t b, int scale, int spacing, int tile,
                         uint32_t screen_width, uint32_t screen_height) {
    notice_glyphs(xs, ys, sizes, count, LOADING_MAX_TILES, x, y, text, r, g, b, scale, spacing,
                  tile, screen_width, screen_height);
}


// Fake load time of the boot screen; the bar fills over it and stays full.
#define LOADING_SECONDS 26.0

static float loading_progress(int phase) {
    static int tracked_phase = -1;
    static double since = 0.0;
    const double now = now_seconds();
    if (phase != tracked_phase) {
        tracked_phase = phase;
        since = now;
    }
    float progress = (float)((now - since) / LOADING_SECONDS);
    if (progress < 0.0f) {
        progress = 0.0f;
    }
    if (progress > 1.0f) {
        progress = 1.0f;
    }
    return progress;
}

static int rasterize_loading(uint32_t screen_width, uint32_t screen_height, int phase, int *xs,
                             int *ys, int *sizes, int *out_count) {
    if (phase != 0 && phase != 3) {
        return 0;
    }
    static const uint8_t ink[3] = {217, 232, 236};
    static const uint8_t dim[3] = {126, 147, 159};

    const int title_width = 9 * GLYPH_PX * 4 + 8 * 3;
    int x = (int)screen_width / 2 - title_width / 2;
    if (x < 12) {
        x = 12;
    }
    int y = (int)screen_height / 2 - 30;
    if (y < 40) {
        y = 40;
    }
    int count = 0;
    loading_text(xs, ys, sizes, &count, x + 3, y + 3, "PhasmoSDK", 20, 70, 64, 4, 3, 5,
                 screen_width, screen_height);
    loading_text(xs, ys, sizes, &count, x, y, "PhasmoSDK", ink[0], ink[1], ink[2], 4, 3, 5,
                 screen_width, screen_height);
    loading_text(xs, ys, sizes, &count, x + 2, y + 44, "by 0xcds4r", dim[0], dim[1], dim[2], 1, 0,
                 1, screen_width, screen_height);

    // 21-cell load bar, filling over ~26 seconds.
    static const uint8_t on[3] = {127, 240, 224};
    static const uint8_t empty_cell[3] = {30, 36, 42};
    const float progress = loading_progress(phase);
    const int filled = (int)(progress * 21.0f + 0.5f);
    const int bar_width = 21 * 10;
    const int bar_x = (int)screen_width / 2 - bar_width / 2;
    const int bar_y = y + 70;
    for (int i = 0; i < 21; ++i) {
        const uint8_t *color = i < filled ? on : empty_cell;
        marker_tile(xs, ys, sizes, &count, LOADING_MAX_TILES, bar_x + i * 10 + 3, bar_y + 3, 5,
                    color[0], color[1], color[2], screen_width, screen_height);
    }
    *out_count = count;
    return count;
}

// EMF interaction markers: one label per active ghost interaction, projected with
// the camera matrices and drawn with the remaining photo window.
static int rasterize_emf(uint32_t screen_width, uint32_t screen_height, int *rects,
                         int max_rects) {
    if (!g_emf_visible || !g_panel_visible) {
        return 0;
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    // No interaction markers while the ghost itself is off camera: they would be
    // drawn while the off-screen arrow is up, which reads as clutter.
    {
        float ghost_x = 0.0f;
        float ghost_y = 0.0f;
        float ghost_distance = 0.0f;
        int ghost_visible = 0;
        if (bridge_ghost_screen((int)screen_width, (int)screen_height, &ghost_x, &ghost_y,
                                &ghost_distance, &ghost_visible) &&
            !ghost_visible) {
            return 0;
        }
    }
    static float entries[32 * 7];
    const int count = bridge_emf_snapshot(entries, 32);
    int drawn = 0;
    for (int i = 0; i < count && drawn < max_rects; ++i) {
        const float *entry = entries + i * 7;
        const float pair[6] = {entry[0], entry[1], entry[2], entry[0], entry[1], entry[2]};
        float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (bridge_project_bones(pair, 1, segment, 1, (float)screen_width,
                                 (float)screen_height) != 1) {
            continue;
        }
        if (!(segment[0] == segment[0]) || !(segment[1] == segment[1])) {
            continue;
        }
        char text[40];
        snprintf(text, sizeof(text), "EMF %.0f  %.1fs", entry[4], entry[6]);
        const int scale = 1;
        const int padding = 4;
        const int text_width = (int)strlen(text) * GLYPH_PX * scale;
        const int width = text_width + padding * 2;
        const int height = GLYPH_PX * scale + padding * 2;
        int x = (int)segment[0] - width / 2;
        int y = (int)segment[1] - height - 10;
        if (x < 2) {
            x = 2;
        }
        if (y < 2) {
            y = 2;
        }
        if (x + width > (int)screen_width - 2) {
            x = (int)screen_width - width - 2;
        }
        if (y + height > (int)screen_height - 2) {
            y = (int)screen_height - height - 2;
        }
        if (width <= 0 || height <= 0 || x < 0 || y < 0) {
            continue;
        }
        // Strength palette: green -> yellow -> orange -> red.
        const float strength = entry[4];
        uint8_t accent_r = 90, accent_g = 255, accent_b = 120;
        if (strength >= 4.5f) {
            accent_r = 255;
            accent_g = 70;
            accent_b = 70;
        } else if (strength >= 3.5f) {
            accent_r = 255;
            accent_g = 150;
            accent_b = 60;
        } else if (strength >= 2.5f) {
            accent_r = 255;
            accent_g = 220;
            accent_b = 80;
        } else if (strength >= 1.5f) {
            accent_r = 180;
            accent_g = 255;
            accent_b = 110;
        }
        for (int dy = 0; dy < height; ++dy) {
            for (int dx = 0; dx < width; ++dx) {
                const int border = (dx == 0 || dy == 0 || dx == width - 1 || dy == height - 1);
                if (border) {
                    canvas_plot(x + dx, y + dy, accent_r, accent_g, accent_b);
                } else {
                    canvas_plot(x + dx, y + dy, 12, 14, 20);
                }
            }
        }
        // Countdown bar: the real EMF timer is 5 s, so this shrinks with it.
        float ratio = entry[6] / 5.0f;
        if (ratio < 0.0f) {
            ratio = 0.0f;
        }
        if (ratio > 1.0f) {
            ratio = 1.0f;
        }
        const int bar_width = (int)((float)(width - 2) * ratio);
        for (int dx = 0; dx < bar_width; ++dx) {
            for (int dy = height - 3; dy < height - 1; ++dy) {
                canvas_plot(x + 1 + dx, y + dy, accent_r, accent_g, accent_b);
            }
        }
        for (int k = -4; k <= 4; ++k) {
            canvas_plot((int)segment[0] + k, (int)segment[1], accent_r, accent_g, accent_b);
            canvas_plot((int)segment[0], (int)segment[1] + k, accent_r, accent_g, accent_b);
        }
        canvas_text_scaled(x + padding, y + padding, text, scale, 235, 240, 245);
        rects[drawn * 4 + 0] = x;
        rects[drawn * 4 + 1] = y;
        rects[drawn * 4 + 2] = width;
        rects[drawn * 4 + 3] = height;
        ++drawn;
    }
    return drawn;
}

// Off-camera ghost marker: an arrow at the screen edge pointing at the ghost with
// the distance next to it. Drawn as small opaque tiles (a rectangle copy cannot
// blend, so a background plate would be visible otherwise).
static void marker_tile(int *xs, int *ys, int *sizes, int *count, int max_tiles, int x, int y,
                        int size, uint8_t r, uint8_t g, uint8_t b, uint32_t screen_width,
                        uint32_t screen_height) {
    if (*count >= max_tiles) {
        return;
    }
    const int half = size / 2;
    if (x < half || y < half || x >= (int)screen_width - half ||
        y >= (int)screen_height - half) {
        return;
    }
    for (int dy = -half; dy <= half; ++dy) {
        for (int dx = -half; dx <= half; ++dx) {
            canvas_plot(x + dx, y + dy, r, g, b);
        }
    }
    xs[*count] = x;
    ys[*count] = y;
    sizes[*count] = size;
    ++*count;
}

static void marker_line(int *xs, int *ys, int *sizes, int *count, int max_tiles, int x0, int y0,
                        int x1, int y1, uint8_t r, uint8_t g, uint8_t b,
                        uint32_t screen_width, uint32_t screen_height) {
    const int dx = x1 - x0;
    const int dy = y1 - y0;
    const int steps = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx)
                                                                : (dy < 0 ? -dy : dy);
    for (int i = 0; i <= steps; ++i) {
        const float t = steps > 0 ? (float)i / (float)steps : 0.0f;
        marker_tile(xs, ys, sizes, count, max_tiles, x0 + (int)(dx * t), y0 + (int)(dy * t), 3,
                    r, g, b, screen_width, screen_height);
    }
}

static void marker_text(int *xs, int *ys, int *sizes, int *count, int max_tiles, int x, int y,
                        const char *value, uint8_t r, uint8_t g, uint8_t b,
                        uint32_t screen_width, uint32_t screen_height) {
    int cursor = x;
    for (const char *c = value; *c != 0; ++c) {
        const unsigned char character = (unsigned char)*c;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                marker_tile(xs, ys, sizes, count, max_tiles, cursor + column, y + row, 2, r, g,
                            b, screen_width, screen_height);
            }
        }
        cursor += GLYPH_PX;
    }
}

#define MARKER_MAX_TILES 1400

// The chip is staged in the panel buffer below the panel itself (the panel is at
// most 36 rows tall, the buffer is 200).
#define GHOST_CHIP_ROW 160
_Static_assert(GHOST_CHIP_ROW + 32 <= PANEL_MAX_HEIGHT, "chip must fit the staging buffer");

// Off-screen indicator: a chevron pointing at the ghost plus a chip with the
// distance and a proximity bar, mirroring the mock-up. The chevrons fade behind
// the head; the chip is drawn into the panel buffer and copied as a rectangle.
static int rasterize_ghost_marker(uint32_t screen_width, uint32_t screen_height, int *xs,
                                  int *ys, int *sizes, int *out_count, int *chip_x, int *chip_y,
                                  int *chip_w, int *chip_h) {
    // F6 off hides the whole world overlay (skeleton, EMF, arrow/distance).
    if (!g_panel_visible || !g_marker_visible) {
        return 0;
    }
    // Only inside a contract: the ghost object outlives the contract and a stale
    // marker used to stay on screen in the lobby.
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    float screen_x = 0.0f;
    float screen_y = 0.0f;
    float distance = 0.0f;
    int visible = 0;
    if (!bridge_ghost_screen((int)screen_width, (int)screen_height, &screen_x, &screen_y,
                             &distance, &visible)) {
        return 0;
    }
    if (visible) {
        return 0;
    }
    const int center_x = (int)screen_width / 2;
    const int center_y = (int)screen_height / 2;
    float dx = screen_x - (float)center_x;
    float dy = screen_y - (float)center_y;
    const float length = sqrtf(dx * dx + dy * dy);
    if (!(length > 0.001f)) {
        return 0;
    }
    dx /= length;
    dy /= length;
    const float perp_x = -dy;
    const float perp_y = dx;

    // Colour by proximity, red during a hunt (same scale as the mock-up).
    uint8_t color[3] = {127, 240, 224};
    if (g_state_hunting) {
        color[0] = 255;
        color[1] = 74;
        color[2] = 74;
    } else if (distance < 8.0f) {
        color[0] = 255;
        color[1] = 194;
        color[2] = 74;
    } else if (distance > 35.0f) {
        color[0] = 76;
        color[1] = 144;
        color[2] = 134;
    }
    float closeness = (distance - 3.0f) / 50.0f;
    if (closeness < 0.0f) {
        closeness = 0.0f;
    }
    if (closeness > 1.0f) {
        closeness = 1.0f;
    }
    const float scale = 1.35f - 0.5f * closeness;
    const int point_x = (int)screen_x;
    const int point_y = (int)screen_y;

    int count = 0;
    // Echoes first, so the head is drawn over them.
    for (int echo = 2; echo >= 0; --echo) {
        const float factor = echo == 0 ? 1.0f : (echo == 1 ? 0.5f : 0.28f);
        const uint8_t r = (uint8_t)((float)color[0] * factor);
        const uint8_t g = (uint8_t)((float)color[1] * factor);
        const uint8_t b = (uint8_t)((float)color[2] * factor);
        const float base_x = (float)point_x - dx * (float)(echo * 6) * scale;
        const float base_y = (float)point_y - dy * (float)(echo * 6) * scale;
        const int apex_x = (int)(base_x + dx * 4.0f * scale);
        const int apex_y = (int)(base_y + dy * 4.0f * scale);
        const int wing1_x = (int)(base_x - dx * 3.0f * scale + perp_x * 6.0f * scale);
        const int wing1_y = (int)(base_y - dy * 3.0f * scale + perp_y * 6.0f * scale);
        const int wing2_x = (int)(base_x - dx * 3.0f * scale - perp_x * 6.0f * scale);
        const int wing2_y = (int)(base_y - dy * 3.0f * scale - perp_y * 6.0f * scale);
        marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, apex_x, apex_y, wing1_x, wing1_y, r,
                    g, b, screen_width, screen_height);
        marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, apex_x, apex_y, wing2_x, wing2_y, r,
                    g, b, screen_width, screen_height);
    }

    // Chip behind the arrow (towards the screen centre) with the metres.
    char text[24];
    snprintf(text, sizeof(text), "%.0f m", distance);
    const int inner_text = (int)strlen(text) * GLYPH_PX;
    const int width = inner_text + 12;
    const int height = 17;
    const float offset = 22.0f * scale + 10.0f + fabsf(dx) * 36.0f + fabsf(dy) * 14.0f;
    int x = (int)((float)point_x - dx * offset) - width / 2;
    int y = (int)((float)point_y - dy * offset) - height / 2;
    if (x < 4) {
        x = 4;
    }
    if (y < 4) {
        y = 4;
    }
    if (x + width > (int)screen_width - 4) {
        x = (int)screen_width - width - 4;
    }
    if (y + height > (int)screen_height - 4) {
        y = (int)screen_height - height - 4;
    }

    // Body with a 6 px clipped corner, 1 px themed outline and a 2 px accent.
    // Staged at row GHOST_CHIP_ROW of the panel buffer.
    for (int row = 0; row < height; ++row) {
        const int max_x = row < 6 ? width - 6 + row : width - 1;
        for (int column = 0; column <= max_x; ++column) {
            const int border = (column == 0 || row == 0 || column == max_x || row == height - 1);
            uint8_t r = 5;
            uint8_t g = 9;
            uint8_t b = 13;
            if (border) {
                const int lit = (column == 0 || row == 0 || (row < 6 && column == max_x));
                r = lit ? color[0] : (uint8_t)(color[0] / 2);
                g = lit ? color[1] : (uint8_t)(color[1] / 2);
                b = lit ? color[2] : (uint8_t)(color[2] / 2);
            } else if ((row % 3) == 2) {
                r = 8;
                g = 11;
                b = 15;
            }
            put_pixel(column, GHOST_CHIP_ROW + row, r, g, b);
        }
    }
    for (int row = 2; row < height - 2; ++row) {
        put_pixel(1, GHOST_CHIP_ROW + row, color[0], color[1], color[2]);
        put_pixel(2, GHOST_CHIP_ROW + row, color[0], color[1], color[2]);
    }
    draw_text(7, GHOST_CHIP_ROW + 3, text, 217, 232, 236);
    // Proximity bar: closer means fuller.
    float ratio = 1.0f - distance / 60.0f;
    if (ratio < 0.06f) {
        ratio = 0.06f;
    }
    if (ratio > 1.0f) {
        ratio = 1.0f;
    }
    const int track_x = 7;
    const int track_w = width - 12;
    const int track_y = GHOST_CHIP_ROW + height - 4;
    for (int column = 0; column < track_w; ++column) {
        put_pixel(track_x + column, track_y, 35, 45, 52);
        put_pixel(track_x + column, track_y + 1, 35, 45, 52);
    }
    const int filled = (int)((float)track_w * ratio);
    for (int column = 0; column < filled; ++column) {
        put_pixel(track_x + column, track_y, color[0], color[1], color[2]);
        put_pixel(track_x + column, track_y + 1, color[0], color[1], color[2]);
    }

    *chip_x = x;
    *chip_y = y;
    *chip_w = width;
    *chip_h = height;
    *out_count = count;
    return count > 0 ? 1 : 0;
}

// Bone evidence marker: a pulsing diamond over the spawned DNA evidence plus a
// label. The position is resolved by the main-thread bridge, never here.
static int rasterize_bone_marker(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                                 int *sizes, int *out_count) {
    if (!g_panel_visible || !g_bone_highlight) {
        return 0;
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    float world[3] = {0.0f, 0.0f, 0.0f};
    if (!bridge_bone_snapshot(world)) {
        return 0;
    }
    const float pair[6] = {world[0], world[1], world[2], world[0], world[1], world[2]};
    float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (bridge_project_bones(pair, 1, segment, 1, (float)screen_width, (float)screen_height) != 1) {
        return 0;
    }
    if (!(segment[0] == segment[0]) || !(segment[1] == segment[1])) {
        return 0;
    }
    const int point_x = (int)segment[0];
    const int point_y = (int)segment[1];
    if (point_x < 4 || point_y < 4 || point_x > (int)screen_width - 4 ||
        point_y > (int)screen_height - 4) {
        return 0;
    }
    const float pulse = 0.5f + 0.5f * sinf((float)now_seconds() * 4.0f);
    const int radius = 7 + (int)(3.0f * pulse);
    const uint8_t r = 255;
    const uint8_t g = (uint8_t)(170 + 50 * pulse);
    const uint8_t b = 70;
    int count = 0;
    marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, point_x, point_y - radius, point_x + radius,
                point_y, r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, point_x + radius, point_y, point_x,
                point_y + radius, r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, point_x, point_y + radius,
                point_x - radius, point_y, r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &count, MARKER_MAX_TILES, point_x - radius, point_y, point_x,
                point_y - radius, r, g, b, screen_width, screen_height);
    marker_text(xs, ys, sizes, &count, MARKER_MAX_TILES, point_x - 16, point_y + radius + 5,
                "BONE", 255, 210, 120, screen_width, screen_height);
    *out_count = count;
    return count;
}

// Cursed possessions: a violet diamond per item with its name underneath.
static const char *kCursedNames[7] = {"OUIJA", "MUSIC", "TAROT", "CIRCLE", "MIRROR", "DOLL",
                                      "PAW"};

static int rasterize_cursed(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                            int *sizes, int *out_count) {
    if (!g_panel_visible || !g_cursed_highlight) {
        return 0;
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    float entries[7 * 5];
    const int count = bridge_cursed_snapshot(entries, 7);
    int tiles = 0;
    const float pulse = 0.5f + 0.5f * sinf((float)now_seconds() * 4.0f);
    const int radius = 6 + (int)(2.0f * pulse);
    for (int i = 0; i < count; ++i) {
        const float *entry = entries + i * 5;
        const float pair[6] = {entry[0], entry[1], entry[2], entry[0], entry[1], entry[2]};
        float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (bridge_project_bones(pair, 1, segment, 1, (float)screen_width,
                                 (float)screen_height) != 1) {
            continue;
        }
        if (!(segment[0] == segment[0]) || !(segment[1] == segment[1])) {
            continue;
        }
        const int px = (int)segment[0];
        const int py = (int)segment[1];
        if (px < 6 || py < 6 || px > (int)screen_width - 6 || py > (int)screen_height - 6) {
            continue;
        }
        const int index = (int)entry[3];
        const int flags = (int)entry[4];
        const char *label =
            index >= 0 && index < 7 ? kCursedNames[index] : "CURSED";
        uint8_t r = 196;
        uint8_t g = (uint8_t)(120 + 40 * pulse);
        uint8_t b = 255;
        if ((flags & 2) != 0) {
            // Broken: grey it out.
            r = 120;
            g = 120;
            b = 132;
        } else if ((flags & 1) != 0) {
            // In use: red so it stands out.
            r = 255;
            g = 90;
            b = 110;
        }
        marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px, py - radius, px + radius, py, r, g,
                    b, screen_width, screen_height);
        marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px + radius, py, px, py + radius, r, g,
                    b, screen_width, screen_height);
        marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px, py + radius, px - radius, py, r, g,
                    b, screen_width, screen_height);
        marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px - radius, py, px, py - radius, r, g,
                    b, screen_width, screen_height);
        char text[24];
        snprintf(text, sizeof(text), "%s%s", label,
                 (flags & 2) != 0 ? " X" : ((flags & 1) != 0 ? " *" : ""));
        const int label_x = px - (int)strlen(text) * GLYPH_PX / 2;
        marker_text(xs, ys, sizes, &tiles, MARKER_MAX_TILES, label_x, py + radius + 5, text,
                    (uint8_t)(r / 1), (uint8_t)(g + 60 > 255 ? 255 : g + 60), 255, screen_width,
                    screen_height);
    }
    *out_count = tiles;
    return tiles;
}

typedef struct {
    int *xs;
    int *ys;
    int *sizes;
    int *count;
    int max;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint32_t screen_width;
    uint32_t screen_height;
} NameTiles;

static void name_emit(void *context, int x, int y) {
    NameTiles *tiles = (NameTiles *)context;
    marker_tile(tiles->xs, tiles->ys, tiles->sizes, tiles->count, tiles->max, x, y, 1, tiles->r,
                tiles->g, tiles->b, tiles->screen_width, tiles->screen_height);
}

// --- ghost detector ---------------------------------------------------------
//
// Small behaviour model: it samples the ghost's measured speed while it roams and
// while it hunts, plus how the speed depends on distance and time, and names the
// ghosts those patterns are typical for. A guess, not a verdict.

typedef struct {
    int phase;
    int roam_samples;
    float roam_max;
    int hunt_samples;
    float hunt_max;
    float near_max;
    float far_max;
    float first_hunt;
    float last_hunt;
    float min_sanity;
    // Per-hunt peaks: the newest eight hunts are enough to spot alternation.
    int hunt_active;
    float hunt_peak;
    float hunt_start;
    float hunt_peaks[8];
    int hunt_peaks_count;
    // Behaviour that is not speed: activity rate and hunt cadence.
    unsigned start_interactions;
    unsigned interactions;
    double contract_start;
    int hunt_events;
    float roam_levels[24];
    int roam_levels_count;
    double last_roam_sample;
    int fast_with_fuse_on;
    int fast_with_fuse_off;
    int slow_with_fuse_on;
    float max_hunt_start_sanity;
    int prev_lights_on;
    int prev_lights_total;
    int mare_events;
    int prev_doors_closed;
    int prev_doors_total;
    int yurei_events;
    char prev_room[64];
    int candles_valid;
    int prev_candle_lit;
    int prev_candle_total;
    double last_extinguish;
    int onryo_events;
    int fp_obake_events;
    int uv_seen;
    int evidence_orbs;
    int evidence_freezing;
    unsigned throwing_events;
    unsigned light_events;
    int target_counts[5];  // 0..3 remote players, 4 the local player
    int target_hunts;
    int hunt_target_done;
} DetectorStats;

static DetectorStats g_detector_stats;
static double g_detector_last_sample = 0.0;

static void detector_reset(int phase) {
    memset(&g_detector_stats, 0, sizeof(g_detector_stats));
    g_detector_stats.phase = phase;
    g_detector_stats.min_sanity = 100.0f;
    g_detector_stats.contract_start = now_seconds();
    g_detector_stats.start_interactions = bridge_interaction_count();
}

static void detector_push_peak(float peak) {
    if (peak <= 0.0f) {
        return;
    }
    if (g_detector_stats.hunt_peaks_count < 8) {
        g_detector_stats.hunt_peaks[g_detector_stats.hunt_peaks_count++] = peak;
        return;
    }
    memmove(g_detector_stats.hunt_peaks, g_detector_stats.hunt_peaks + 1,
            sizeof(g_detector_stats.hunt_peaks) - sizeof(g_detector_stats.hunt_peaks[0]));
    g_detector_stats.hunt_peaks[7] = peak;
}

static int detector_has_peak(float low, float high) {
    const int count = g_detector_stats.hunt_peaks_count < 8 ? g_detector_stats.hunt_peaks_count : 8;
    for (int i = 0; i < count; ++i) {
        const float peak = g_detector_stats.hunt_peaks[i];
        if (peak >= low && peak <= high) {
            return 1;
        }
    }
    return 0;
}

static int detector_roam_near(float center) {
    int count = 0;
    for (int i = 0; i < g_detector_stats.roam_levels_count; ++i) {
        const float value = g_detector_stats.roam_levels[i];
        if (value >= center - 0.25f && value <= center + 0.25f) {
            ++count;
        }
    }
    return count;
}

static void detector_sample(void) {
    if (!g_detector) {
        return;
    }
    if (g_detector_stats.phase != g_state_phase) {
        detector_reset(g_state_phase);
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return;
    }
    const double now = now_seconds();
    if (now - g_detector_last_sample < 0.1) {
        return;
    }
    g_detector_last_sample = now;
    float speed = 0.0f;
    if (!bridge_ghost_speed(&speed) || !(speed > 0.0f)) {
        return;
    }
    const float distance = bridge_ghost_distance();
    if (!(distance > 0.0f) || !isfinite(distance)) {
        return;
    }
    if (g_state_have_sanity && g_state_sanity < g_detector_stats.min_sanity) {
        g_detector_stats.min_sanity = g_state_sanity;
    }
    g_detector_stats.interactions = bridge_interaction_count();
    if (g_state_orbs_known) {
        g_detector_stats.evidence_orbs = g_state_orbs;
    }
    if (g_state_freezing_known) {
        g_detector_stats.evidence_freezing = g_state_freezing;
    }
    {
        unsigned states[24];
        if (bridge_ghost_state_events(states, 24) >= 0) {
            g_detector_stats.throwing_events = states[6];  // GhostAI state "throwing"
            g_detector_stats.light_events = states[4];     // "light"
        }
    }
    // Throttled diagnostic so the target offsets can be verified in the log.
    {
        static double last_target_log = 0.0;
        if ((g_state_ghost_target_a != 0 || g_state_ghost_target_b != 0) &&
            now - last_target_log > 10.0) {
            last_target_log = now;
            log_line("detector: target a %p b %p local %p players %d", (void *)g_state_ghost_target_a,
                     (void *)g_state_ghost_target_b, (void *)g_state_local_player,
                     g_state_player_count);
        }
    }
    // Onryo: candles go out shortly before a hunt.
    {
        int lit = 0;
        int total = 0;
        if (bridge_candle_state(&lit, &total) && total > 0) {
            if (g_detector_stats.candles_valid &&
                g_detector_stats.prev_candle_total == total &&
                lit < g_detector_stats.prev_candle_lit) {
                g_detector_stats.last_extinguish = now;
            }
            static int logged_lit = -1;
            static int logged_total = -1;
            if (total != logged_total || lit != logged_lit) {
                logged_lit = lit;
                logged_total = total;
                log_line("candles: %d/%d lit", lit, total);
            }
            g_detector_stats.candles_valid = 1;
            g_detector_stats.prev_candle_lit = lit;
            g_detector_stats.prev_candle_total = total;
        }
    }

    // Obake: one of the active fingerprints carries the Obake media values.
    {
        int fp_total = 0;
        int fp_obake = 0;
        int fp_types = 0;
        if (bridge_fingerprint_state(&fp_total, &fp_obake, &fp_types) && fp_total > 0) {
            g_detector_stats.uv_seen = 1;
            if (fp_obake > 0) {
                g_detector_stats.fp_obake_events = 1;
            }
            static double last_fp_log = 0.0;
            if (now - last_fp_log > 10.0) {
                last_fp_log = now;
                char ghost_type[128];
                pthread_mutex_lock(&g_hud_mutex);
                snprintf(ghost_type, sizeof(ghost_type), "%s", g_state_ghost);
                pthread_mutex_unlock(&g_hud_mutex);
                log_line("obake probe: %d/%d obake media, ghost %s (types 0x%x)", fp_obake,
                         fp_total, ghost_type, fp_types);
            }
        }
    }

    // Verification log: evidence flags and the finger-print probe next to the known
    // ghost type from the panel, so the signals can be checked in a real game.
    {
        static double last_evidence_log = 0.0;
        if (now - last_evidence_log > 15.0) {
            last_evidence_log = now;
            int fp_total = 0;
            int fp_obake = 0;
            int fp_types = 0;
            bridge_fingerprint_state(&fp_total, &fp_obake, &fp_types);
            char ghost_type[128];
            pthread_mutex_lock(&g_hud_mutex);
            snprintf(ghost_type, sizeof(ghost_type), "%s", g_state_ghost);
            pthread_mutex_unlock(&g_hud_mutex);
            log_line("evidence: orbs %d/%d uv %d freezing %d/%d fp %d/%d obake act %.2f dots %.2f "
                     "audio %.2f/%.2f gi %.2f/%.2f whisper %.2f cfg %d mdots %d ghost %s",
                     g_state_orbs, g_state_orbs_known, g_detector_stats.uv_seen,
                     g_state_freezing, g_state_freezing_known, fp_obake, fp_total,
                     (double)g_state_activity, (double)g_state_dots_timer,
                     (double)g_state_audio_visible, (double)g_state_audio_default,
                     (double)g_state_interaction_f50, (double)g_state_interaction_f54,
                     (double)g_state_whisper, g_state_interaction_config, g_state_model_dots,
                     ghost_type);
        }
    }

    // Room-based tells: the Mare switches the lights off, the Yurei slams doors.
    // Both only count when the ghost stays in the same room and no player is there.
    if (g_state_lights_ready || g_state_doors_ready) {
        char player_room[64];
        char ghost_room[64];
        pthread_mutex_lock(&g_hud_mutex);
        memcpy(player_room, g_state_room, sizeof(player_room));
        memcpy(ghost_room, g_state_ghost_current, sizeof(ghost_room));
        pthread_mutex_unlock(&g_hud_mutex);
        const int same_room = strcmp(ghost_room, g_detector_stats.prev_room) == 0;
        const int player_absent = strcmp(player_room, ghost_room) != 0;
        if (g_state_lights_ready && g_state_lights_total > 0) {
            if (same_room && g_detector_stats.prev_lights_total == g_state_lights_total &&
                g_state_lights_on < g_detector_stats.prev_lights_on && player_absent) {
                ++g_detector_stats.mare_events;
            }
            g_detector_stats.prev_lights_on = g_state_lights_on;
            g_detector_stats.prev_lights_total = g_state_lights_total;
        }
        if (g_state_doors_ready && g_state_doors_total > 0) {
            if (same_room && g_detector_stats.prev_doors_total == g_state_doors_total &&
                g_state_doors_closed > g_detector_stats.prev_doors_closed && player_absent) {
                ++g_detector_stats.yurei_events;
            }
            g_detector_stats.prev_doors_closed = g_state_doors_closed;
            g_detector_stats.prev_doors_total = g_state_doors_total;
        }
        snprintf(g_detector_stats.prev_room, sizeof(g_detector_stats.prev_room), "%s", ghost_room);
    }
    // Roaming speeds, sampled sparsely: The Twins show two separate levels.
    if (!g_state_hunting && speed > 0.8f && speed < 2.6f &&
        now - g_detector_stats.last_roam_sample > 2.0) {
        g_detector_stats.last_roam_sample = now;
        if (g_detector_stats.roam_levels_count < 24) {
            g_detector_stats.roam_levels[g_detector_stats.roam_levels_count++] = speed;
        } else {
            memmove(g_detector_stats.roam_levels, g_detector_stats.roam_levels + 1,
                    sizeof(g_detector_stats.roam_levels) - sizeof(float));
            g_detector_stats.roam_levels[23] = speed;
        }
    }
    if (g_state_hunting) {
        if (!g_detector_stats.hunt_active) {
            g_detector_stats.hunt_active = 1;
            g_detector_stats.hunt_peak = 0.0f;
            g_detector_stats.hunt_start = -1.0f;
            g_detector_stats.hunt_target_done = 0;
            ++g_detector_stats.hunt_events;
            if (g_detector_stats.last_extinguish > 0.0 &&
                now - g_detector_stats.last_extinguish < 15.0) {
                ++g_detector_stats.onryo_events;
            }
            // The Demon can hunt at any sanity; other hunts start low.
            if (g_state_have_sanity &&
                g_state_sanity > g_detector_stats.max_hunt_start_sanity) {
                g_detector_stats.max_hunt_start_sanity = g_state_sanity;
            }
        }
        if (g_detector_stats.hunt_start < 0.0f) {
            g_detector_stats.hunt_start = speed;
        }
        if (speed > g_detector_stats.hunt_peak) {
            g_detector_stats.hunt_peak = speed;
        }
        // Banshee: the ghost keeps its target on the same player across hunts.
        if (!g_detector_stats.hunt_target_done && g_state_player_count + 1 >= 2 &&
            (g_state_ghost_target_a != 0 || g_state_ghost_target_b != 0)) {
            for (int i = 0; i < 4 && i < g_state_player_count; ++i) {
                if (g_state_players[i] == 0) {
                    continue;
                }
                if (g_state_players[i] == g_state_ghost_target_a ||
                    g_state_players[i] == g_state_ghost_target_b) {
                    ++g_detector_stats.target_counts[i];
                    ++g_detector_stats.target_hunts;
                    g_detector_stats.hunt_target_done = 1;
                    break;
                }
            }
            if (!g_detector_stats.hunt_target_done && g_state_local_player != 0 &&
                (g_state_local_player == g_state_ghost_target_a ||
                 g_state_local_player == g_state_ghost_target_b)) {
                ++g_detector_stats.target_counts[4];
                ++g_detector_stats.target_hunts;
                g_detector_stats.hunt_target_done = 1;
            }
        }
        if (g_detector_stats.hunt_samples == 0) {
            g_detector_stats.first_hunt = speed;
        }
        ++g_detector_stats.hunt_samples;
        g_detector_stats.last_hunt = speed;
        if (speed > g_detector_stats.hunt_max) {
            g_detector_stats.hunt_max = speed;
        }
        if (distance < 5.0f && speed > g_detector_stats.near_max) {
            g_detector_stats.near_max = speed;
        }
        if (distance > 10.0f && speed > g_detector_stats.far_max) {
            g_detector_stats.far_max = speed;
        }
        // Jinn is only fast while the fuse is on; a fast hunt with the fuse off
        // rules it out (and points at Raiju).
        int fuse_on = 0;
        if (bridge_fuse_state(&fuse_on)) {
            if (speed >= 2.3f) {
                if (fuse_on) {
                    g_detector_stats.fast_with_fuse_on = 1;
                } else {
                    g_detector_stats.fast_with_fuse_off = 1;
                }
            } else if (speed <= 1.6f && fuse_on) {
                // The Hantu is slow in a warmed-up room (fuse on) and fast in the cold.
                g_detector_stats.slow_with_fuse_on = 1;
            }
        }
    } else {
        if (g_detector_stats.hunt_active) {
            g_detector_stats.hunt_active = 0;
            detector_push_peak(g_detector_stats.hunt_peak);
        }
        ++g_detector_stats.roam_samples;
        if (speed > g_detector_stats.roam_max) {
            g_detector_stats.roam_max = speed;
        }
    }
}

// Ghost -> readable evidence bits. Only orbs, UV and freezing can be read from
// memory; EMF5/writing/spirit box/DOTS are not represented as flags, so they are
// ignored. The Mimic can fake orbs, so it always passes.
#define EV_ORBS 1u
#define EV_UV 2u
#define EV_FREEZING 4u

typedef struct {
    const char *name;
    unsigned bits;
} GhostEvidence;

static const GhostEvidence kGhostEvidence[] = {
    {"Spirit", 0},
    {"Wraith", 0},
    {"Phantom", EV_UV},
    {"Poltergeist", EV_UV},
    {"Banshee", EV_UV},
    {"Jinn", EV_UV},
    {"Mare", EV_ORBS},
    {"Revenant", EV_ORBS | EV_FREEZING},
    {"Shade", EV_FREEZING},
    {"Demon", EV_UV | EV_FREEZING},
    {"Yurei", EV_ORBS | EV_FREEZING},
    {"Oni", EV_FREEZING},
    {"Yokai", EV_ORBS},
    {"Hantu", EV_ORBS | EV_UV | EV_FREEZING},
    {"Goryo", EV_UV},
    {"Myling", EV_UV},
    {"Onryo", EV_ORBS | EV_FREEZING},
    {"The Twins", EV_FREEZING},
    {"Raiju", EV_ORBS},
    {"Obake", EV_ORBS},
    {"Mimic", EV_UV | EV_FREEZING},
    {"Moroi", EV_FREEZING},
    {"Deogen", 0},
    {"Thaye", EV_ORBS},
    {"Gallu", EV_UV},
    {"Dayan", EV_ORBS},
    {"Obambo", EV_UV},
    {"Kormos", EV_ORBS | EV_UV},
    {"Aswang", EV_FREEZING},
    {"Deildegast", 0},
};

static int evidence_bits_for(const char *name) {
    if (name == NULL) {
        return -1;
    }
    for (size_t i = 0; i < sizeof(kGhostEvidence) / sizeof(kGhostEvidence[0]); ++i) {
        if (strcmp(kGhostEvidence[i].name, name) == 0) {
            return (int)kGhostEvidence[i].bits;
        }
    }
    return -1;  // not a ghost name (e.g. "Standard 1.7")
}

static int ghost_matches_evidence(const char *name, unsigned observed, unsigned known) {
    if (strcmp(name, "Mimic") == 0) {
        return 1;  // the Mimic fakes orbs, keep it as a possibility
    }
    const int bits = evidence_bits_for(name);
    if (bits < 0) {
        return 1;  // not a table entry: keep it untouched
    }
    return ((unsigned)bits & known) == (observed & known);
}

static void trim_in_place(char *text) {
    char *start = text;
    while (*start == ' ') {
        ++start;
    }
    size_t length = strlen(start);
    while (length > 0 && start[length - 1] == ' ') {
        start[--length] = 0;
    }
    if (start != text) {
        memmove(text, start, length + 1);
    }
}

// Keeps only the alternatives that are compatible with the observed evidence and
// returns the number of candidates that matched.
static int filter_by_evidence(const char *name, unsigned observed, unsigned known, char *out,
                              size_t size) {
    out[0] = '\0';
    if (name == NULL) {
        return 0;
    }
    if (known == 0) {
        snprintf(out, size, "%s", name);
        return 1;
    }
    char buffer[160];
    snprintf(buffer, sizeof(buffer), "%s", name);
    int matched = 0;
    char *save = NULL;
    for (char *part = strtok_r(buffer, "/", &save); part != NULL; part = strtok_r(NULL, "/", &save)) {
        trim_in_place(part);
        if (part[0] == 0 || !ghost_matches_evidence(part, observed, known)) {
            continue;
        }
        if (matched > 0) {
            strncat(out, " / ", size - strlen(out) - 1);
        }
        strncat(out, part, size - strlen(out) - 1);
        ++matched;
    }
    return matched;
}

// Up to `max_names` ghosts whose readable evidence matches; empty when nothing is
// known yet.
static int evidence_candidates(unsigned observed, unsigned known, char *out, size_t size,
                               int max_names) {
    out[0] = '\0';
    if (known == 0) {
        return 0;
    }
    int count = 0;
    for (size_t i = 0; i < sizeof(kGhostEvidence) / sizeof(kGhostEvidence[0]); ++i) {
        const GhostEvidence *entry = &kGhostEvidence[i];
        if ((entry->bits & known) != (observed & known)) {
            continue;
        }
        if (count > 0) {
            strncat(out, " / ", size - strlen(out) - 1);
        }
        strncat(out, entry->name, size - strlen(out) - 1);
        if (++count >= max_names) {
            break;
        }
    }
    return count;
}

// Fills the bottom-centre line: the best guess, its rough confidence and the
// evidence it was based on.
static void detector_text(char *out, size_t size) {
    const DetectorStats *d = &g_detector_stats;
    if (d->roam_samples + d->hunt_samples < 4) {
        snprintf(out, size, "GHOST SCAN  collecting...  roam %d  hunt %d", d->roam_samples,
                 d->hunt_samples);
        return;
    }
    const char *name = NULL;
    int confidence = 0;
    if (d->hunt_max >= 2.8f && d->roam_max >= 2.0f) {
        name = "Deildegast";  // ~3.0 even outside hunts, slows as props move
        confidence = 85;
    } else if (d->roam_samples >= 2 && d->roam_max <= 1.3f && d->hunt_max >= 2.5f) {
        name = "Revenant";
        confidence = 85;
    } else if (detector_has_peak(1.30f, 1.55f) && detector_has_peak(1.80f, 2.10f)) {
        name = "Obambo";  // calm 1.45 <-> aggressive 1.96
        confidence = 75;
    } else if (detector_has_peak(2.10f, 2.35f) && detector_has_peak(1.60f, 1.80f)) {
        name = "Kormos";  // 1.7 vs 2.21 when travelling to a sound
        confidence = 65;
    } else if (detector_has_peak(1.28f, 1.45f) || detector_has_peak(1.85f, 2.05f)) {
        name = "Gallu";  // fixed 1.36 / 1.96 states
        confidence = 60;
    } else if (detector_has_peak(1.05f, 1.30f)) {
        name = "Dayan";  // 1.2 while players stand still
        confidence = 60;
    } else if (detector_has_peak(2.15f, 2.35f)) {
        name = "Dayan / Kormos";
        confidence = 45;
    } else if (d->hunt_start > 0.0f && d->hunt_start <= 1.65f &&
               d->hunt_peak - d->hunt_start >= 0.75f) {
        name = "Aswang";  // low start, fastest line-of-sight ramp
        confidence = 55;
    } else if (d->near_max > 0.0f && d->far_max > 0.0f && d->near_max + 0.4f < d->far_max) {
        name = "Deogen";
        confidence = 70;
    } else if (d->hunt_peaks_count >= 2 &&
               d->hunt_peaks[0] > d->hunt_peaks[d->hunt_peaks_count - 1] + 0.35f) {
        name = "Thaye";
        confidence = 60;
    } else if (d->min_sanity < 30.0f && d->hunt_max > 2.0f) {
        name = "Moroi";
        confidence = 50;
    } else if (detector_roam_near(1.5f) >= 4 && detector_roam_near(1.9f) >= 4) {
        name = "The Twins";  // two roaming speeds ~1.5 and ~1.9
        confidence = 55;
    } else if (g_state_activity_known && g_state_activity >= 1.5f) {
        name = "Poltergeist";  // high-activity tuning value
        confidence = 40;
    } else if (g_state_activity_known && g_state_activity <= 0.6f &&
               now_seconds() - d->contract_start > 180.0) {
        name = "Shade";  // low-activity tuning value
        confidence = 40;
    } else if ((d->hunt_events >= 3 && now_seconds() - d->contract_start <= 300.0) ||
               d->max_hunt_start_sanity > 70.0f) {
        name = "Demon";  // frequent hunts or a hunt at high sanity
        confidence = 55;
    } else if (now_seconds() - d->contract_start >= 480.0 && d->hunt_events == 0 &&
               d->interactions - d->start_interactions < 8) {
        name = "Shade";  // quiet and never hunts
        confidence = 50;
    } else if (d->throwing_events >= 3 ||
               (now_seconds() - d->contract_start > 60.0 &&
                (float)(d->interactions - d->start_interactions) /
                        ((float)(now_seconds() - d->contract_start) / 60.0f) >=
                    8.0f)) {
        name = "Poltergeist";  // throws objects constantly
        confidence = d->throwing_events >= 3 ? 55 : 45;
    } else if (g_state_player_count + 1 >= 2 && d->target_hunts >= 2 &&
               (d->target_counts[0] == d->target_hunts || d->target_counts[1] == d->target_hunts ||
                d->target_counts[2] == d->target_hunts || d->target_counts[3] == d->target_hunts ||
                d->target_counts[4] == d->target_hunts)) {
        name = "Banshee";  // every hunt targeted the same player
        confidence = 55;
    } else if (d->fp_obake_events) {
        name = "Obake";  // a print with the Obake media values
        confidence = 45;
    } else if (d->onryo_events >= 1 && d->candles_valid) {
        name = "Onryo";  // a candle went out right before the hunt
        confidence = d->onryo_events >= 2 ? 60 : 50;
    } else if (d->yurei_events >= 2) {
        name = "Yurei";  // doors slamming shut on their own
        confidence = 45;
    } else if (d->mare_events >= 2 || d->light_events >= 5) {
        name = "Mare";  // lights keep going out on their own / light state spam
        confidence = d->light_events >= 5 ? 45 : 55;
    } else if (d->slow_with_fuse_on && d->fast_with_fuse_off &&
               (!g_state_freezing_known || g_state_freezing)) {
        // Hantu needs freezing temperatures; without that evidence it is a Raiju.
        name = g_state_freezing_known ? "Hantu" : "Hantu / Raiju";
        confidence = g_state_freezing_known ? 60 : 40;
    } else if (d->fast_with_fuse_off) {
        name = "Raiju";  // fast without the fuse: Jinn cannot do that
        confidence = 50;
    } else if (d->fast_with_fuse_on || d->hunt_max > 2.4f) {
        name = "Jinn / Raiju";
        confidence = 40;
    } else if (d->hunt_events >= 1 && g_state_salt_ready && g_state_salt_total > 0 &&
               g_state_salt_used == 0 && now_seconds() - d->contract_start > 240.0) {
        name = "Wraith";  // salt laid out and never disturbed
        confidence = 50;
    } else if (d->hunt_samples >= 5) {
        // Standard speed: narrow by the readable evidence (orbs / UV / freezing).
        const int orbs = g_state_orbs_known ? d->evidence_orbs : -1;
        // UV is tri-state: seen, verified absent after six minutes, or unknown.
        const int uv = d->uv_seen ? 1 : (now_seconds() - d->contract_start > 360.0 ? 0 : -1);
        const int freezing = g_state_freezing_known ? d->evidence_freezing : -1;
        if (orbs == 0 && uv == 0 && freezing == 0) {
            name = "Spirit / Wraith";  // neither orbs, UV nor freezing
            confidence = 50;
        } else if (orbs == 1 && uv == 0 && freezing == 0) {
            name = "Yokai";  // orbs only among the standard-speed ghosts
            confidence = 45;
        } else if (uv == 1 && orbs == 0 && freezing == 0) {
            name = "Phantom / Goryo / Myling";
            confidence = 40;
        } else if (freezing == 1 && orbs == 0 && uv == 0) {
            name = "Oni";  // freezing only
            confidence = 45;
        } else if (freezing == 1 && uv == 1) {
            name = "Mimic / Oni";
            confidence = 35;
        } else {
            name = "Standard 1.7";
            confidence = 45;
        }
    } else {
        snprintf(out, size, "GHOST SCAN  collecting...  roam %.1f  hunt %.1f", (double)d->roam_max,
                 (double)d->hunt_max);
        return;
    }
    // Intersect the speed-based guess with the readable evidence table.
    unsigned known_bits = 0;
    unsigned observed_bits = 0;
    if (g_state_orbs_known) {
        known_bits |= EV_ORBS;
        if (d->evidence_orbs) {
            observed_bits |= EV_ORBS;
        }
    }
    if (g_state_freezing_known) {
        known_bits |= EV_FREEZING;
        if (d->evidence_freezing) {
            observed_bits |= EV_FREEZING;
        }
    }
    {
        const int uv = d->uv_seen ? 1
                                  : (now_seconds() - d->contract_start > 360.0 ? 0 : -1);
        if (uv >= 0) {
            known_bits |= EV_UV;
            if (uv) {
                observed_bits |= EV_UV;
            }
        }
    }
    char final_name[160];
    snprintf(final_name, sizeof(final_name), "%s", name);
    if (known_bits != 0) {
        if (strcmp(name, "Standard 1.7") == 0) {
            char candidates[160] = "";
            if (evidence_candidates(observed_bits, known_bits, candidates, sizeof(candidates), 3) > 0) {
                snprintf(final_name, sizeof(final_name), "%s", candidates);
                confidence = 45;
            }
        } else {
            char filtered[160] = "";
            const int matched = filter_by_evidence(name, observed_bits, known_bits, filtered,
                                                   sizeof(filtered));
            if (matched > 0) {
                snprintf(final_name, sizeof(final_name), "%s", filtered);
            } else {
                char candidates[160] = "";
                if (evidence_candidates(observed_bits, known_bits, candidates, sizeof(candidates),
                                        2) > 0) {
                    snprintf(final_name, sizeof(final_name), "%s", candidates);
                }
                confidence = confidence > 30 ? confidence - 15 : 20;
            }
        }
    }
    // Show the last few hunt peaks as the evidence trail.
    char peaks[48];
    int used = 0;
    peaks[0] = '\0';
    const int count = d->hunt_peaks_count < 8 ? d->hunt_peaks_count : 8;
    const int shown = count < 3 ? count : 3;
    for (int i = 0; i < shown; ++i) {
        used += snprintf(peaks + used, sizeof(peaks) - (size_t)used, "%s%.1f",
                         i == 0 ? "" : " ", (double)d->hunt_peaks[count - shown + i]);
        if (used >= (int)sizeof(peaks) - 8) {
            break;
        }
    }
    if (peaks[0] != '\0') {
        snprintf(out, size, "GHOST SCAN  %.120s?  %d%%   roam %.1f  hunts %s", final_name,
                 confidence, (double)d->roam_max, peaks);
    } else {
        snprintf(out, size, "GHOST SCAN  %.120s?  %d%%   roam %.1f  chase %.1f", final_name,
                 confidence, (double)d->roam_max, (double)d->hunt_max);
    }
}

static int rasterize_detector(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                              int *sizes, int *out_count) {
    if (!g_detector || !g_panel_visible) {
        return 0;
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    char text[256];
    detector_text(text, sizeof(text));
    const int width = font_width(text);
    if (width <= 0) {
        return 0;
    }
    const int x = ((int)screen_width - width) / 2;
    const int y = (int)screen_height - 52;
    if (x < 4 || y < 4) {
        return 0;
    }
    uint8_t theme[3];
    panel_theme(g_state_phase, g_state_hunting, theme);
    int tiles = 0;
    NameTiles sink = {xs, ys, sizes, &tiles, 4000, 6, 9, 13, screen_width, screen_height};
    font_emit_text(x + 1, y + 1, text, name_emit, &sink);
    sink.r = theme[0];
    sink.g = theme[1];
    sink.b = theme[2];
    font_emit_text(x, y, text, name_emit, &sink);
    *out_count = tiles;
    return tiles;
}

// Bottom-right toggle HUD: the hotkey states, drawn without a panel background.
#define TOGGLE_TILE_MAX 4000

// One hotkey in the mock-up format:  [F6]  Info:  # ON
static int toggle_segment(int *xs, int *ys, int *sizes, int *count, int x, int y,
                          const char *text, const uint8_t color[3], uint32_t screen_width,
                          uint32_t screen_height) {
    if (text == NULL || text[0] == 0) {
        return 0;
    }
    NameTiles sink = {xs, ys, sizes, count, TOGGLE_TILE_MAX, 6, 9, 13, screen_width,
                      screen_height};
    font_emit_text(x + 1, y + 1, text, name_emit, &sink);
    sink.r = color[0];
    sink.g = color[1];
    sink.b = color[2];
    font_emit_text(x, y, text, name_emit, &sink);
    return font_width(text);
}

// The little LED: filled when on, an empty frame when off.
static void toggle_led(int *xs, int *ys, int *sizes, int *count, int x, int y,
                       const uint8_t color[3], int on, uint32_t screen_width,
                       uint32_t screen_height) {
    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 6; ++column) {
            const int border = row == 0 || column == 0 || row == 5 || column == 5;
            if (!on && !border) {
                continue;
            }
            marker_tile(xs, ys, sizes, count, TOGGLE_TILE_MAX, x + column, y + row, 1, color[0],
                        color[1], color[2], screen_width, screen_height);
        }
    }
}

static int rasterize_toggles(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                             int *sizes, int *out_count) {
    if (!g_panel_visible) {
        return 0;
    }
    if (g_state_phase == 0 || g_state_phase == 3) {
        return 0;  // boot screen owns the frame
    }
    static const char *keys[4] = {"[F6]", "[F7]", "[F8]", "[F9]"};
    static const char *names[4] = {"Info:", "Skeleton:", "Emf:", "Sprint:"};
    const int states[4] = {g_panel_visible, g_esp, g_emf_visible, g_sprint};
    static const uint8_t ink[3] = {217, 232, 236};
    static const uint8_t dim_light[3] = {126, 147, 159};
    static const uint8_t dim_dark[3] = {86, 102, 112};
    static const uint8_t off_color[3] = {102, 115, 124};
    uint8_t theme[3];
    panel_theme(g_state_phase, g_state_hunting, theme);

    const int gap = 7;
    const int item_gap = 20;
    int item_width[4];
    int total = 0;
    for (int i = 0; i < 4; ++i) {
        const int key_width = font_width(keys[i]);
        const int name_width = font_width(names[i]);
        const char *state_text = states[i] ? "ON" : "OFF";
        const int state_width = font_width(state_text);
        if (key_width <= 0 || name_width <= 0 || state_width <= 0) {
            return 0;  // no font: keep the corner clean
        }
        item_width[i] = key_width + gap + name_width + gap + 6 + gap + state_width;
        total += item_width[i] + (i > 0 ? item_gap : 0);
    }
    const int line_height = font_height();
    const int y = (int)screen_height - 10 - line_height;
    int cursor = (int)screen_width - 10 - total;
    if (cursor < 4 || y < 4) {
        return 0;
    }
    int tiles = 0;
    for (int i = 0; i < 4; ++i) {
        const int on = states[i] != 0;
        const uint8_t *state_color = on ? theme : off_color;
        cursor += toggle_segment(xs, ys, sizes, &tiles, cursor, y, keys[i],
                                 on ? ink : off_color, screen_width, screen_height);
        cursor += gap;
        cursor += toggle_segment(xs, ys, sizes, &tiles, cursor, y, names[i],
                                 on ? dim_light : dim_dark, screen_width, screen_height);
        cursor += gap;
        toggle_led(xs, ys, sizes, &tiles, cursor, y + line_height / 2 - 3, state_color, on,
                   screen_width, screen_height);
        cursor += 6 + gap;
        cursor += toggle_segment(xs, ys, sizes, &tiles, cursor, y, on ? "ON" : "OFF", state_color,
                                 screen_width, screen_height);
        cursor += item_gap;
    }
    *out_count = tiles;
    return tiles;
}

// Fuse box marker.
static int rasterize_fuse(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                          int *sizes, int *out_count) {
    if (!g_panel_visible || !g_fuse_highlight) {
        return 0;
    }
    if (g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    float world[3] = {0.0f, 0.0f, 0.0f};
    if (!bridge_fuse_snapshot(world)) {
        return 0;
    }
    const float pair[6] = {world[0], world[1], world[2], world[0], world[1], world[2]};
    float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (bridge_project_bones(pair, 1, segment, 1, (float)screen_width, (float)screen_height) != 1) {
        return 0;
    }
    if (!(segment[0] == segment[0]) || !(segment[1] == segment[1])) {
        return 0;
    }
    const int px = (int)segment[0];
    const int py = (int)segment[1];
    if (px < 6 || py < 6 || px > (int)screen_width - 6 || py > (int)screen_height - 6) {
        return 0;
    }
    const float pulse = 0.5f + 0.5f * sinf((float)now_seconds() * 4.0f);
    const int half = 6 + (int)(2.0f * pulse);
    const uint8_t r = 120;
    const uint8_t g = (uint8_t)(220 + 35 * pulse);
    const uint8_t b = 90;
    int tiles = 0;
    // Square outline.
    marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px - half, py - half, px + half, py - half,
                r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px + half, py - half, px + half, py + half,
                r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px + half, py + half, px - half, py + half,
                r, g, b, screen_width, screen_height);
    marker_line(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px - half, py + half, px - half, py - half,
                r, g, b, screen_width, screen_height);
    marker_text(xs, ys, sizes, &tiles, MARKER_MAX_TILES, px - 16, py + half + 5, "FUSE", r, g, b,
                screen_width, screen_height);
    *out_count = tiles;
    return tiles;
}

// Remote player skeletons, drawn blue. The bridge hands over the world pairs that
// were collected on the main thread.
#define PLAYER_BONE_MAX 84
#define PLAYER_TILE_MAX 2600

static int rasterize_player_skeleton(uint32_t screen_width, uint32_t screen_height, int *xs,
                                     int *ys, int *sizes, int *out_count) {
    if (!g_panel_visible || !g_players_esp) {
        return 0;
    }
    if (g_state_phase != 2 && g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    static float world[PLAYER_BONE_MAX * 6];
    unsigned generation = 0;
    const int pairs = bridge_cached_player_bones(world, PLAYER_BONE_MAX, &generation);
    if (pairs <= 0) {
        return 0;
    }
    static float segments[PLAYER_BONE_MAX][4];
    const int count = bridge_project_bones(world, pairs, &segments[0][0], PLAYER_BONE_MAX,
                                           (float)screen_width, (float)screen_height);
    const uint8_t r = 90;
    const uint8_t g = 170;
    const uint8_t b = 255;
    int tiles = 0;
    for (int i = 0; i < count && tiles < PLAYER_TILE_MAX; ++i) {
        const float x0f = segments[i][0];
        const float y0f = segments[i][1];
        const float x1f = segments[i][2];
        const float y1f = segments[i][3];
        if (!(x0f == x0f) || !(y0f == y0f) || !(x1f == x1f) || !(y1f == y1f) ||
            x0f < -10000.0f || x0f > 10000.0f || y0f < -10000.0f || y0f > 10000.0f ||
            x1f < -10000.0f || x1f > 10000.0f || y1f < -10000.0f || y1f > 10000.0f) {
            continue;
        }
        const float dx = x1f - x0f;
        const float dy = y1f - y0f;
        const float length = sqrtf(dx * dx + dy * dy);
        if (!(length == length) || length > 5000.0f) {
            continue;
        }
        int steps = (int)(length / (float)BONE_STEP);
        if (steps < 1) {
            steps = 1;
        }
        if (steps > 1200) {
            steps = 1200;
        }
        for (int step = 1; step < steps; ++step) {
            const float t = (float)step / (float)steps;
            add_bone_tile(xs, ys, sizes, &tiles, PLAYER_TILE_MAX, (int)(x0f + dx * t),
                          (int)(y0f + dy * t), BONE_LINE, r, g, b, screen_width, screen_height);
        }
        add_bone_tile(xs, ys, sizes, &tiles, PLAYER_TILE_MAX, (int)x0f, (int)y0f, BONE_JOINT, r, g,
                      b, screen_width, screen_height);
        add_bone_tile(xs, ys, sizes, &tiles, PLAYER_TILE_MAX, (int)x1f, (int)y1f, BONE_JOINT, r, g,
                      b, screen_width, screen_height);
    }
    *out_count = tiles;
    return tiles;
}

// Nicknames above remote players' heads.
#define PLAYER_NAME_TILES 6000


static int rasterize_player_names(uint32_t screen_width, uint32_t screen_height, int *xs, int *ys,
                                  int *sizes, int *out_count) {
    if (!g_panel_visible || !g_players_esp) {
        return 0;
    }
    if (g_state_phase != 2 && g_state_phase != 4 && g_state_phase != 5) {
        return 0;
    }
    float entries[4 * 5];
    const int count = bridge_player_snapshot(entries, 4);
    if (count <= 0) {
        return 0;
    }
    char names[4][64];
    pthread_mutex_lock(&g_hud_mutex);
    memcpy(names, g_player_names, sizeof(names));
    pthread_mutex_unlock(&g_hud_mutex);
    int tiles = 0;
    for (int i = 0; i < count; ++i) {
        const float *entry = entries + i * 5;
        const int index = (int)entry[3];
        if (index < 0 || index >= 4 || names[index][0] == 0) {
            continue;
        }
        const float pair[6] = {entry[0], entry[1], entry[2], entry[0], entry[1], entry[2]};
        float segment[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (bridge_project_bones(pair, 1, segment, 1, (float)screen_width,
                                 (float)screen_height) != 1) {
            continue;
        }
        if (!(segment[0] == segment[0]) || !(segment[1] == segment[1])) {
            continue;
        }
        const int px = (int)segment[0];
        const int py = (int)segment[1] - font_height() - 6;
        if (px < 0 || py < 8 || px > (int)screen_width || py > (int)screen_height) {
            continue;
        }
        const int text_width = font_width(names[index]);
        const int text_x = px - text_width / 2;
        if (text_width > 0) {
            NameTiles sink = {xs, ys, sizes, &tiles, PLAYER_NAME_TILES, 0, 0, 0, screen_width,
                              screen_height};
            // Dark drop shadow first, then the bright text on top.
            sink.r = 6;
            sink.g = 9;
            sink.b = 13;
            font_emit_text(text_x + 1, py + 1, names[index], name_emit, &sink);
            sink.r = 200;
            sink.g = 225;
            sink.b = 255;
            font_emit_text(text_x, py, names[index], name_emit, &sink);
        } else {
            // No FreeType / no font: fall back to the bitmap font.
            marker_text(xs, ys, sizes, &tiles, PLAYER_NAME_TILES, text_x, py, names[index], 200,
                        225, 255, screen_width, screen_height);
        }
    }
    *out_count = tiles;
    return tiles;
}

static void draw_overlay(VkQueue queue, Chain *chain, uint32_t image_index, int fps) {
    crash_set_phase("present");
    start_state_thread();
    perf_apply_thread();
    if (chain != NULL && (chain->extent.width <= 0 || chain->extent.height <= 0)) {
        return;
    }
    // Every copy source is the fixed canvas; a larger swapchain would read past it.
    if (chain != NULL && (chain->extent.width > CANVAS_WIDTH ||
                          chain->extent.height > CANVAS_HEIGHT)) {
        static int logged = 0;
        if (!logged) {
            logged = 1;
            log_line("overlay: swapchain %ux%u exceeds the %dx%d canvas, overlay disabled",
                     chain->extent.width, chain->extent.height, CANVAS_WIDTH, CANVAS_HEIGHT);
        }
        return;
    }
    if (chain != NULL) {
        update_bridge(chain->extent.width, chain->extent.height);
    }
    static int trace_budget = 20;
    const bool trace = tracing() && trace_budget-- > 0;
    if (trace) {
        log_line("draw: chain=%p index=%u family=%u", (void *)chain, image_index,
                 g_device.queue_family);
    }
    const uint32_t family = family_for_queue(queue);
    if (chain == NULL || image_index >= chain->image_count) {
        return;
    }
    if (family != g_device.queue_family) {
        // The queue used for presentation belongs to another family than the
        // ones seen so far: rebuild the pool for it.
        g_device.queue_family = family;
        if (g_device.buffer != NULL) {
            destroy_resources();
        }
    }
    if (!create_resources()) {
        return;
    }
    if (family != g_pool_family) {
        if (g_device.DestroyCommandPool != NULL && g_device.pool != NULL) {
            g_device.DestroyCommandPool(g_device.device, g_device.pool, NULL);
            g_device.pool = NULL;
            memset(g_device.commands, 0, sizeof(g_device.commands));
            memset(g_device.fences, 0, sizeof(g_device.fences));
            g_device.frame_index = 0;
            create_resources();
        }
    }
    if (g_device.CmdPipelineBarrier == NULL || g_device.CmdCopyBufferToImage == NULL ||
        g_device.QueueSubmit == NULL || g_device.pixels == NULL) {
        if (trace) {
            log_line("draw: missing functions");
        }
        return;
    }
    if (trace) {
        log_line("draw: resources ok, image %p", (void *)chain->images[image_index]);
    }
    VkImage image = chain->images[image_index];
    if (image == VK_NULL_HANDLE) {
        return;
    }

    int panel_width = 0;
    int panel_height = 0;
    char room[64];
    char ghost_name[128];
    char ghost_room[64];
    char ghost_current[64];
    int hunting = 0;
    int phase = 0;
    pthread_mutex_lock(&g_hud_mutex);
    snprintf(room, sizeof(room), "%s", g_state_room);
    snprintf(ghost_name, sizeof(ghost_name), "%s", g_state_ghost);
    snprintf(ghost_room, sizeof(ghost_room), "%s", g_state_ghost_room);
    snprintf(ghost_current, sizeof(ghost_current), "%s", g_state_ghost_current);
    hunting = g_state_hunting;
    phase = g_state_phase;
    pthread_mutex_unlock(&g_hud_mutex);
    // One sparkline sample every ~450 ms, like a rolling FPS graph.
    {
        const double now = now_seconds();
        if (fps > 0 && now - g_fps_history_time > 0.45) {
            g_fps_history_time = now;
            if (g_fps_history_count < PANEL_FPS_SAMPLES) {
                g_fps_history[g_fps_history_count++] = fps;
            } else {
                memmove(g_fps_history, g_fps_history + 1,
                        (PANEL_FPS_SAMPLES - 1) * sizeof(g_fps_history[0]));
                g_fps_history[PANEL_FPS_SAMPLES - 1] = fps;
            }
        }
    }
    settings_tick();
    hotkeys_poll();
    bridge_set_phase(phase);
    if (!g_panel_visible || phase == 0 || phase == 3) {
        // The boot screen is up: no status panel on top of it.
        panel_width = 0;
        panel_height = 0;
    } else {
        crash_set_phase("panel");
        // Sanity, stamina and the ghost speed only make sense inside a contract.
        const int in_contract = phase == 4 || phase == 5;
        float ghost_speed = g_state_ghost_speed;
        int have_speed = g_state_have_speed;
        float agent_speed = 0.0f;
        if (bridge_ghost_speed(&agent_speed)) {
            ghost_speed = agent_speed;
            have_speed = 1;
        }
        rasterize_panel(&panel_width, &panel_height, fps > 0 ? fps : 0, phase, room,
                        ghost_name[0] == '-' ? "-" : ghost_name,
                        phase == 4 ? bridge_ghost_distance() : -1.0f, ghost_room, hunting,
                        ghost_current, g_state_sanity,
                        in_contract ? g_state_have_sanity : 0, g_state_stamina,
                        in_contract ? g_state_have_stamina : 0, ghost_speed,
                        in_contract ? have_speed : 0);
    }
    int menu_x = 0;
    int menu_y = 0;
    int menu_w = 0;
    int menu_h = 0;
    if (g_menu_open) {
        rasterize_menu(&menu_x, &menu_y, &menu_w, &menu_h, chain->extent.width,
                       chain->extent.height);
    }
    if (g_device.FlushMappedMemoryRanges != NULL) {
        VkMappedMemoryRange mapped = {
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = g_device.memory,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        g_device.FlushMappedMemoryRanges(g_device.device, 1, &mapped);
    }

    // A command buffer may only be re-recorded once the GPU has finished with it.
    // Submitting one buffer every frame without ever checking the fence reused an
    // in-flight buffer, which corrupts the command stream (the driver then reports
    // an invalid push buffer and the display hangs). Three slots, and a busy slot
    // is skipped for this frame instead of waiting - waiting in Present deadlocks.
    static int device_lost = 0;
    if (device_lost) {
        return;
    }
    if (!g_device.resources_complete) {
        return;
    }
    uint32_t slot = g_device.frame_index % OVERLAY_FRAMES;
    if (g_device.GetFenceStatus != NULL && g_device.ResetFences != NULL &&
        g_device.GetFenceStatus(g_device.device, g_device.fences[slot]) != VK_SUCCESS) {
        return;
    }
    if (g_device.ResetFences == NULL ||
        g_device.ResetFences(g_device.device, 1, &g_device.fences[slot]) != VK_SUCCESS) {
        return;
    }
    ++g_device.frame_index;
    const VkCommandBuffer command = g_device.commands[slot];

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (g_device.BeginCommandBuffer(command, &begin_info) != VK_SUCCESS) {
        if (trace) {
            log_line("draw: begin failed");
        }
        return;
    }

    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_transfer = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = range,
    };
    g_device.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                                &to_transfer);
    // Boot screen: the game is black here, so clear the whole frame and only draw
    // the title on top of it.
    if ((g_state_phase == 0 || g_state_phase == 3) && g_device.CmdClearColorImage != NULL) {
        VkClearColorValue black;
        memset(&black, 0, sizeof(black));
        black.float32[0] = 0.0235f;  // #06080b
        black.float32[1] = 0.0314f;
        black.float32[2] = 0.0431f;
        black.float32[3] = 1.0f;
        const VkImageSubresourceRange clear_range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        g_device.CmdClearColorImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black,
                                    1, &clear_range);
    }

    // The panel can be wider than the current swapchain (the window starts small
    // and is resized), and an imageOffset/extent outside the image is invalid.
    if (panel_width > (int)chain->extent.width - 8) {
        panel_width = (int)chain->extent.width - 8;
    }
    if (panel_height > (int)chain->extent.height - 8) {
        panel_height = (int)chain->extent.height - 8;
    }
    if (panel_width > 0 && panel_height > 0) {
        // Bottom-left corner of the screen. The copy is split per row for the
        // clipped corner: those rows are one pixel shorter each, so the scene
        // shows through and the diagonal edge is a real cut instead of whatever
        // was left in the staging buffer.
        const int panel_x = 8;
        const int panel_y = (int)chain->extent.height - panel_height - 8;
        const int panel_fits = panel_y >= 0 && panel_y + panel_height <= (int)chain->extent.height;
        int row = 0;
        while (panel_fits && row < panel_height) {
            int strip_height = 1;
            int strip_width = panel_width;
            if (row < 7) {
                // +1: the diagonal outline pixel sits exactly at max_x for the
                // row and must be part of the copied strip.
                strip_width = panel_width - 6 + row;
                if (strip_width < 1) {
                    strip_width = 1;
                }
            } else {
                strip_height = panel_height - row;
            }
            if (panel_x + strip_width > (int)chain->extent.width) {
                strip_width = (int)chain->extent.width - panel_x;
            }
            VkBufferImageCopy strip = {
                .bufferOffset = (VkDeviceSize)((size_t)row * PANEL_MAX_WIDTH * 4),
                // Rows in the staging buffer are PANEL_MAX_WIDTH wide; without this
                // the copy would read them as panel_width and smear the text.
                .bufferRowLength = PANEL_MAX_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {panel_x, panel_y + row, 0},
                .imageExtent = {(uint32_t)strip_width, (uint32_t)strip_height, 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.buffer, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &strip);
            row += strip_height;
        }
    }

    crash_set_phase("toggles");
    {
        static int toggle_xs[TOGGLE_TILE_MAX];
        static int toggle_ys[TOGGLE_TILE_MAX];
        static int toggle_sizes[TOGGLE_TILE_MAX];
        int toggle_count = 0;
        if (rasterize_toggles(chain->extent.width, chain->extent.height, toggle_xs, toggle_ys,
                              toggle_sizes, &toggle_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < toggle_count; ++i) {
                const int half = toggle_sizes[i] / 2;
                const int x = toggle_xs[i] - half;
                const int y = toggle_ys[i] - half;
                if (x < 0 || y < 0 || x + toggle_sizes[i] > (int)chain->extent.width ||
                    y + toggle_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)toggle_sizes[i], (uint32_t)toggle_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    crash_set_phase("detector");
    {
        static int det_xs[4000];
        static int det_ys[4000];
        static int det_sizes[4000];
        int det_count = 0;
        if (rasterize_detector(chain->extent.width, chain->extent.height, det_xs, det_ys,
                               det_sizes, &det_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < det_count; ++i) {
                const int half = det_sizes[i] / 2;
                const int x = det_xs[i] - half;
                const int y = det_ys[i] - half;
                if (x < 0 || y < 0 || x + det_sizes[i] > (int)chain->extent.width ||
                    y + det_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)det_sizes[i], (uint32_t)det_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    crash_set_phase("menu-copy");
    if (menu_w > 0 && menu_h > 0 && menu_x >= 0 && menu_y >= 0 &&
        menu_x + menu_w <= (int)chain->extent.width &&
        menu_y + menu_h <= (int)chain->extent.height) {
        int menu_row = 0;
        while (menu_row < menu_h) {
            int strip_height = 1;
            int strip_width = menu_w;
            if (menu_row < 16) {
                strip_width = menu_w - 15 + menu_row;
            } else {
                strip_height = menu_h - menu_row;
            }
            VkBufferImageCopy strip = {
                .bufferOffset =
                    (VkDeviceSize)((size_t)(MENU_ROW + menu_row) * PANEL_MAX_WIDTH * 4),
                .bufferRowLength = PANEL_MAX_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {menu_x, menu_y + menu_row, 0},
                .imageExtent = {(uint32_t)strip_width, (uint32_t)strip_height, 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.buffer, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &strip);
            menu_row += strip_height;
        }
    }

    VkImageMemoryBarrier to_present = to_transfer;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    g_device.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1,
                                &to_present);

    crash_set_phase("skeleton");
    // Skeleton: one small copy per joint.
    if (!g_esp || !g_panel_visible || (g_state_phase != 4 && g_state_phase != 5)) {
        // F7 off (or the whole overlay hidden with F6): clear the cached bones,
        // otherwise the last projected skeleton keeps being copied every frame.
        pthread_mutex_lock(&g_hud_mutex);
        g_segment_count = 0;
        g_bone_count = 0;
        g_bone_world_count = 0;
        g_bone_world_prev_count = 0;
        pthread_mutex_unlock(&g_hud_mutex);
    } else {
        // Re-project the cached bone pairs with this frame's camera so the
        // skeleton tracks the view at full frame rate.
        float fresh[21 * 6] = {};
        unsigned generation = 0;
        const int fresh_pairs = bridge_cached_bones(fresh, 21, &generation);
        float world[21 * 6];
        float previous[21 * 6];
        int pairs = 0;
        int previous_pairs = 0;
        double current_time = 0.0;
        double previous_time = 0.0;
        pthread_mutex_lock(&g_hud_mutex);
        if (generation != g_bone_generation) {
            g_bone_generation = generation;
            memcpy(g_bone_world_prev, g_bone_world, sizeof(g_bone_world_prev));
            g_bone_world_prev_count = g_bone_world_count;
            g_bone_time_prev = g_bone_time;
            memcpy(g_bone_world, fresh, sizeof(g_bone_world));
            g_bone_world_count = fresh_pairs;
            g_bone_time = now_seconds();
        }
        memcpy(world, g_bone_world, sizeof(world));
        memcpy(previous, g_bone_world_prev, sizeof(previous));
        pairs = g_bone_world_count;
        previous_pairs = g_bone_world_prev_count;
        current_time = g_bone_time;
        previous_time = g_bone_time_prev;
        pthread_mutex_unlock(&g_hud_mutex);
        // The ghost moves between two 25 Hz samples; extrapolate along the last
        // step so a sprinting ghost does not leave the skeleton behind.
        if (pairs > 0 && pairs == previous_pairs && current_time > previous_time) {
            const double span = current_time - previous_time;
            double ahead = (now_seconds() - current_time) / span;
            if (ahead < 0.0) {
                ahead = 0.0;
            }
            if (ahead > 1.0) {
                ahead = 1.0;
            }
            for (int i = 0; i < pairs * 6; ++i) {
                world[i] += (float)((world[i] - previous[i]) * ahead);
            }
        }
        float segments[21][4] = {};
        const int count = bridge_project_bones(world, pairs, &segments[0][0], 21,
                                               (float)chain->extent.width,
                                               (float)chain->extent.height);
        pthread_mutex_lock(&g_hud_mutex);
        memcpy(g_segments, segments, sizeof(segments));
        g_segment_count = count;
        g_bone_count = count;
        pthread_mutex_unlock(&g_hud_mutex);
    }
    int bone_x[SKELETON_MAX_TILES];
    int bone_y[SKELETON_MAX_TILES];
    int bone_size[SKELETON_MAX_TILES];
    const int bone_raw = prepare_skeleton_points(bone_x, bone_y, bone_size, SKELETON_MAX_TILES,
                                                 chain->extent.width, chain->extent.height);
    const int bone_count = bone_raw & 0x3FFF;
    if (bone_count > 0 && g_device.FlushMappedMemoryRanges != NULL) {
        VkMappedMemoryRange canvas_range = {
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = g_device.canvas_memory,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
    }
    static int bone_trace = 0;
    if (bone_trace++ < 5) {
        log_line("bones: %d tiles of %d segments, extent %ux%u, canvas %p, first %d,%d",
                 bone_count, g_segment_count, chain->extent.width, chain->extent.height,
                 (void *)g_device.canvas_pixels, bone_count > 0 ? bone_x[0] : -1,
                 bone_count > 0 ? bone_y[0] : -1);
    }
    for (int i = 0; i < bone_count; ++i) {
        const int half = bone_size[i] / 2;
        VkBufferImageCopy bone_region = {
            .bufferOffset = (VkDeviceSize)(((bone_y[i] - half) * CANVAS_WIDTH +
                                            (bone_x[i] - half)) * 4),
            .bufferRowLength = CANVAS_WIDTH,
            .bufferImageHeight = 0,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageOffset = {bone_x[i] - half, bone_y[i] - half, 0},
            .imageExtent = {(uint32_t)bone_size[i], (uint32_t)bone_size[i], 1},
        };
        g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bone_region);
    }

    crash_set_phase("player-skeleton");
    {
        static int player_xs[PLAYER_TILE_MAX];
        static int player_ys[PLAYER_TILE_MAX];
        static int player_sizes[PLAYER_TILE_MAX];
        int player_count = 0;
        if (rasterize_player_skeleton(chain->extent.width, chain->extent.height, player_xs,
                                      player_ys, player_sizes, &player_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < player_count; ++i) {
                const int half = player_sizes[i] / 2;
                const int x = player_xs[i] - half;
                const int y = player_ys[i] - half;
                if (x < 0 || y < 0 || x + player_sizes[i] > (int)chain->extent.width ||
                    y + player_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)player_sizes[i], (uint32_t)player_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    crash_set_phase("player-names");
    {
        static int name_xs[PLAYER_NAME_TILES];
        static int name_ys[PLAYER_NAME_TILES];
        static int name_sizes[PLAYER_NAME_TILES];
        int name_count = 0;
        if (rasterize_player_names(chain->extent.width, chain->extent.height, name_xs, name_ys,
                                   name_sizes, &name_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < name_count; ++i) {
                const int half = name_sizes[i] / 2;
                const int x = name_xs[i] - half;
                const int y = name_ys[i] - half;
                if (x < 0 || y < 0 || x + name_sizes[i] > (int)chain->extent.width ||
                    y + name_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)name_sizes[i], (uint32_t)name_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    crash_set_phase("notice");
    static int notice_xs[NOTICE_MAX_TILES];
    static int notice_ys[NOTICE_MAX_TILES];
    static int notice_sizes[NOTICE_MAX_TILES];
    int notice_count = 0;
    if (rasterize_notice(chain->extent.width, chain->extent.height, notice_xs, notice_ys,
                         notice_sizes, &notice_count) > 0) {
        if (g_device.FlushMappedMemoryRanges != NULL) {
            VkMappedMemoryRange canvas_range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = g_device.canvas_memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
        }
        for (int i = 0; i < notice_count; ++i) {
            const int half = notice_sizes[i] / 2;
            const int x = notice_xs[i] - half;
            const int y = notice_ys[i] - half;
            if (x < 0 || y < 0 || x + notice_sizes[i] > (int)chain->extent.width ||
                y + notice_sizes[i] > (int)chain->extent.height) {
                continue;
            }
            VkBufferImageCopy notice_region = {
                .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                .bufferRowLength = CANVAS_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {x, y, 0},
                .imageExtent = {(uint32_t)notice_sizes[i], (uint32_t)notice_sizes[i], 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                          &notice_region);
        }
    }

    crash_set_phase("loading");
    static int load_xs[LOADING_MAX_TILES];
    static int load_ys[LOADING_MAX_TILES];
    static int load_sizes[LOADING_MAX_TILES];
    int load_count = 0;
    if (rasterize_loading(chain->extent.width, chain->extent.height, phase, load_xs, load_ys,
                          load_sizes, &load_count) > 0) {
        if (g_device.FlushMappedMemoryRanges != NULL) {
            VkMappedMemoryRange canvas_range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = g_device.canvas_memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
        }
        for (int i = 0; i < load_count; ++i) {
            const int half = load_sizes[i] / 2;
            const int x = load_xs[i] - half;
            const int y = load_ys[i] - half;
            if (x < 0 || y < 0 || x + load_sizes[i] > (int)chain->extent.width ||
                y + load_sizes[i] > (int)chain->extent.height) {
                continue;
            }
            VkBufferImageCopy load_region = {
                .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                .bufferRowLength = CANVAS_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {x, y, 0},
                .imageExtent = {(uint32_t)load_sizes[i], (uint32_t)load_sizes[i], 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &load_region);
        }
    }

    crash_set_phase("emf");
    int emf_rects[32 * 4];
    const int emf_count = rasterize_emf(chain->extent.width, chain->extent.height, emf_rects,
                                        32);
    if (emf_count > 0) {
        if (g_device.FlushMappedMemoryRanges != NULL) {
            VkMappedMemoryRange canvas_range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = g_device.canvas_memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
        }
        for (int i = 0; i < emf_count; ++i) {
            const int x = emf_rects[i * 4 + 0];
            const int y = emf_rects[i * 4 + 1];
            const int w = emf_rects[i * 4 + 2];
            const int h = emf_rects[i * 4 + 3];
            if (w <= 0 || h <= 0 || x + w > (int)chain->extent.width ||
                y + h > (int)chain->extent.height) {
                continue;
            }
            VkBufferImageCopy region = {
                .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                .bufferRowLength = CANVAS_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {x, y, 0},
                .imageExtent = {(uint32_t)w, (uint32_t)h, 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
    }

    crash_set_phase("ghost-marker");
    int ghost_xs[MARKER_MAX_TILES];
    int ghost_ys[MARKER_MAX_TILES];
    int ghost_sizes[MARKER_MAX_TILES];
    int ghost_count = 0;
    int chip_x = 0;
    int chip_y = 0;
    int chip_w = 0;
    int chip_h = 0;
    if (rasterize_ghost_marker(chain->extent.width, chain->extent.height, ghost_xs, ghost_ys,
                               ghost_sizes, &ghost_count, &chip_x, &chip_y, &chip_w, &chip_h)) {
        if (g_device.FlushMappedMemoryRanges != NULL) {
            VkMappedMemoryRange canvas_range = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = g_device.canvas_memory,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
        }
        for (int i = 0; i < ghost_count; ++i) {
            const int half = ghost_sizes[i] / 2;
            const int x = ghost_xs[i] - half;
            const int y = ghost_ys[i] - half;
            if (x < 0 || y < 0 || x + ghost_sizes[i] > (int)chain->extent.width ||
                y + ghost_sizes[i] > (int)chain->extent.height) {
                continue;
            }
            VkBufferImageCopy region = {
                .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                .bufferRowLength = CANVAS_WIDTH,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {x, y, 0},
                .imageExtent = {(uint32_t)ghost_sizes[i], (uint32_t)ghost_sizes[i], 1},
            };
            g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
        if (chip_w > 0 && chip_h > 0 && chip_x >= 0 && chip_y >= 0 &&
            chip_x + chip_w <= (int)chain->extent.width &&
            chip_y + chip_h <= (int)chain->extent.height) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange chip_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &chip_range);
            }
            // Same trick as the panel: the first rows are one pixel shorter each
            // so the clipped corner is a real cut and not stale buffer pixels.
            int chip_row = 0;
            while (chip_row < chip_h) {
                int strip_height = 1;
                int strip_width = chip_w;
                if (chip_row < 6) {
                    strip_width = chip_w - 5 + chip_row;
                } else {
                    strip_height = chip_h - chip_row;
                }
                VkBufferImageCopy chip = {
                    .bufferOffset =
                        (VkDeviceSize)((size_t)(GHOST_CHIP_ROW + chip_row) * PANEL_MAX_WIDTH * 4),
                    .bufferRowLength = PANEL_MAX_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {chip_x, chip_y + chip_row, 0},
                    .imageExtent = {(uint32_t)strip_width, (uint32_t)strip_height, 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.buffer, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &chip);
                chip_row += strip_height;
            }
        }
    }

    crash_set_phase("bone");
    {
        int bone_xs[MARKER_MAX_TILES];
        int bone_ys[MARKER_MAX_TILES];
        int bone_sizes[MARKER_MAX_TILES];
        int bone_count = 0;
        if (rasterize_bone_marker(chain->extent.width, chain->extent.height, bone_xs, bone_ys,
                                  bone_sizes, &bone_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < bone_count; ++i) {
                const int half = bone_sizes[i] / 2;
                const int x = bone_xs[i] - half;
                const int y = bone_ys[i] - half;
                if (x < 0 || y < 0 || x + bone_sizes[i] > (int)chain->extent.width ||
                    y + bone_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)bone_sizes[i], (uint32_t)bone_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    crash_set_phase("cursed");
    {
        int cursed_xs[MARKER_MAX_TILES];
        int cursed_ys[MARKER_MAX_TILES];
        int cursed_sizes[MARKER_MAX_TILES];
        int cursed_count = 0;
        if (rasterize_cursed(chain->extent.width, chain->extent.height, cursed_xs, cursed_ys,
                             cursed_sizes, &cursed_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < cursed_count; ++i) {
                const int half = cursed_sizes[i] / 2;
                const int x = cursed_xs[i] - half;
                const int y = cursed_ys[i] - half;
                if (x < 0 || y < 0 || x + cursed_sizes[i] > (int)chain->extent.width ||
                    y + cursed_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)cursed_sizes[i], (uint32_t)cursed_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    {
        int fuse_xs[MARKER_MAX_TILES];
        int fuse_ys[MARKER_MAX_TILES];
        int fuse_sizes[MARKER_MAX_TILES];
        int fuse_count = 0;
        if (rasterize_fuse(chain->extent.width, chain->extent.height, fuse_xs, fuse_ys,
                           fuse_sizes, &fuse_count)) {
            if (g_device.FlushMappedMemoryRanges != NULL) {
                VkMappedMemoryRange canvas_range = {
                    .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                    .memory = g_device.canvas_memory,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                g_device.FlushMappedMemoryRanges(g_device.device, 1, &canvas_range);
            }
            for (int i = 0; i < fuse_count; ++i) {
                const int half = fuse_sizes[i] / 2;
                const int x = fuse_xs[i] - half;
                const int y = fuse_ys[i] - half;
                if (x < 0 || y < 0 || x + fuse_sizes[i] > (int)chain->extent.width ||
                    y + fuse_sizes[i] > (int)chain->extent.height) {
                    continue;
                }
                VkBufferImageCopy region = {
                    .bufferOffset = (VkDeviceSize)((y * CANVAS_WIDTH + x) * 4),
                    .bufferRowLength = CANVAS_WIDTH,
                    .bufferImageHeight = 0,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageOffset = {x, y, 0},
                    .imageExtent = {(uint32_t)fuse_sizes[i], (uint32_t)fuse_sizes[i], 1},
                };
                g_device.CmdCopyBufferToImage(command, g_device.canvas, image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            }
        }
    }

    if (g_device.EndCommandBuffer(command) != VK_SUCCESS) {
        return;
    }
    if (trace) {
        log_line("draw: recorded");
    }

    crash_set_phase("submit");
    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &command,
    };
    if (trace) {
        log_line("draw: submitting to queue %p cb %p", (void *)queue, (void *)command);
    }
    VkResult submit_result = g_device.QueueSubmit(queue, 1, &submit_info, g_device.fences[slot]);
    if (trace) {
        log_line("draw: submit returned %d", (int)submit_result);
    }
    if (submit_result == VK_ERROR_DEVICE_LOST) {
        device_lost = 1;
        log_line("overlay: device lost, overlay disabled");
        return;
    }
    if (submit_result != VK_SUCCESS) {
        return;
    }
    // Waiting for the fence inside Present deadlocks against the present path
    // in DXVK, so the copy is submitted asynchronously. The GPU executes it in
    // queue order, before the present that follows.
    if (trace) {
        log_line("draw: submitted");
    }
}

// --- hooks ------------------------------------------------------------------

static uint32_t family_for_queue(VkQueue queue) {
    for (int i = 0; i < g_queue_count; ++i) {
        if (g_queues[i].queue == queue) {
            return g_queues[i].family;
        }
    }
    return g_device.queue_family;
}

static VKAPI_ATTR void VKAPI_CALL overlay_GetDeviceQueue(VkDevice device, uint32_t family,
                                                         uint32_t index, VkQueue *queue) {
    if (g_device.GetDeviceQueue != NULL) {
        g_device.GetDeviceQueue(device, family, index, queue);
    }
    if (queue != NULL) {
        g_device.queue = *queue;
        if (g_queue_count < 8) {
            g_queues[g_queue_count].queue = *queue;
            g_queues[g_queue_count].family = family;
            ++g_queue_count;
        }
    }
    g_device.queue_family = family;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR *create_info,
    const VkAllocationCallbacks *allocator, VkSwapchainKHR *swapchain) {
    // The overlay copies pixels into the swapchain image, which is only legal
    // when the image was created with TRANSFER_DST usage. DXVK asks for
    // COLOR_ATTACHMENT only, so the flag is added on the way through.
    VkSwapchainCreateInfoKHR patched = *create_info;
    patched.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkResult result = g_device.CreateSwapchainKHR(device, &patched, allocator, swapchain);
    if (result == VK_SUCCESS) {
        Chain *chain = &g_chains[g_chain_count % MAX_CHAINS];
        ++g_chain_count;
        memset(chain, 0, sizeof(*chain));
        chain->handle = *swapchain;
        chain->format = create_info->imageFormat;
        chain->extent = create_info->imageExtent;
        chain->usage = patched.imageUsage;
        log_line("overlay: swapchain %p %ux%u format %d", (void *)*swapchain,
                 create_info->imageExtent.width, create_info->imageExtent.height,
                 (int)create_info->imageFormat);
    }
    return result;
}

static VKAPI_ATTR void VKAPI_CALL overlay_DestroySwapchainKHR(VkDevice device,
                                                              VkSwapchainKHR swapchain,
                                                              const VkAllocationCallbacks *allocator) {
    Chain *chain = find_chain(swapchain);
    if (chain != NULL) {
        memset(chain, 0, sizeof(*chain));
    }
    if (g_device.DestroySwapchainKHR != NULL) {
        for (int i = 0; i < g_chain_count; ++i) {
            if (g_chains[i].handle != swapchain) {
                continue;
            }
            for (uint32_t v = 0; v < g_chains[i].image_count; ++v) {
                if (g_chains[i].views[v] != VK_NULL_HANDLE &&
                    g_device.DestroyImageView != NULL) {
                    g_device.DestroyImageView(device, g_chains[i].views[v], allocator);
                }
                g_chains[i].views[v] = VK_NULL_HANDLE;
            }
            break;
        }
        g_device.DestroySwapchainKHR(device, swapchain, allocator);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_GetSwapchainImagesKHR(VkDevice device,
                                                                    VkSwapchainKHR swapchain,
                                                                    uint32_t *count,
                                                                    VkImage *images) {
    VkResult result = g_device.GetSwapchainImagesKHR(device, swapchain, count, images);
    if (result == VK_SUCCESS && images != NULL) {
        Chain *chain = find_chain(swapchain);
        if (chain != NULL) {
            chain->image_count = *count < MAX_IMAGES ? *count : MAX_IMAGES;
            for (uint32_t i = 0; i < chain->image_count; ++i) {
                chain->images[i] = images[i];
            }
        }
    }
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_QueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *present_info) {
    ++g_presents;
    const double now = now_seconds();
    if (now - g_last_report >= 1.0) {
        g_fps = (unsigned)((double)g_presents / (now - g_last_report));
        log_line("overlay: %u fps", g_fps);
        g_presents = 0;
        g_last_report = now;
    }

    static int draw_enabled = -1;
    static int trace_budget = 4;
    if (draw_enabled < 0) {
        const char *draw = getenv("PHASMO_VK_DRAW");
        draw_enabled = (draw == NULL || draw[0] != '0') ? 1 : 0;
    }
    if (!draw_enabled) {
        return g_next_present != NULL ? g_next_present(queue, present_info) : VK_SUCCESS;
    }
    if (present_info != NULL && present_info->swapchainCount > 0 &&
        present_info->pSwapchains != NULL && present_info->pImageIndices != NULL) {
        Chain *chain = find_chain(present_info->pSwapchains[0]);
        if (trace_budget-- > 0) {
            log_line("present: swapchain=%p found=%p chains=%d", (void *)present_info->pSwapchains[0],
                     (void *)chain, g_chain_count);
        }
        if (chain != NULL && present_info->pImageIndices[0] < chain->image_count) {
            draw_overlay(queue, chain, present_info->pImageIndices[0], (int)g_fps);
        }
    }
    if (g_next_present == NULL) {
        return VK_SUCCESS;
    }
    return g_next_present(queue, present_info);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL overlay_GetDeviceProcAddr(VkDevice device,
                                                                          const char *name) {
    if (strcmp(name, "vkQueuePresentKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_QueuePresentKHR;
    }
    if (strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return (PFN_vkVoidFunction)overlay_GetDeviceProcAddr;
    }
    if (strcmp(name, "vkCreateSwapchainKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_CreateSwapchainKHR;
    }
    if (strcmp(name, "vkGetSwapchainImagesKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_GetSwapchainImagesKHR;
    }
    if (strcmp(name, "vkDestroySwapchainKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_DestroySwapchainKHR;
    }
    if (strcmp(name, "vkGetDeviceQueue") == 0) {
        return (PFN_vkVoidFunction)overlay_GetDeviceQueue;
    }
    if (g_device.gdpa == NULL) {
        return NULL;
    }
    return g_device.gdpa(device, name);
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateInstance(
    const VkInstanceCreateInfo *create_info, const VkAllocationCallbacks *allocator,
    VkInstance *instance) {
    VkLayerInstanceCreateInfo *chain = instance_chain_info(create_info);
    if (chain == NULL || chain->u.pLayerInfo == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr next_proc = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    PFN_vkCreateInstance create = (PFN_vkCreateInstance)next_proc(NULL, "vkCreateInstance");
    if (create == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = create(create_info, allocator, instance);
    if (result != VK_SUCCESS) {
        return result;
    }
    g_next_instance_proc = next_proc;
    perf_apply_process();
    log_line("overlay: instance %p", (void *)*instance);
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateDevice(VkPhysicalDevice physical_device,
                                                           const VkDeviceCreateInfo *create_info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDevice *device) {
    VkLayerDeviceCreateInfo *chain = device_chain_info(create_info);
    if (chain == NULL || chain->u.pLayerInfo == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    PFN_vkGetInstanceProcAddr next_instance_proc =
        chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_device_proc = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    PFN_vkCreateDevice create =
        (PFN_vkCreateDevice)next_instance_proc(VK_NULL_HANDLE, "vkCreateDevice");
    if (create == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = create(physical_device, create_info, allocator, device);
    if (result != VK_SUCCESS) {
        return result;
    }

    memset(&g_device, 0, sizeof(g_device));
    g_chain_count = 0;
    g_device.device = *device;
    g_device.physical = physical_device;
    g_device.gdpa = next_device_proc;
    g_device.queue_family = UINT32_MAX;
    g_next_present = (PFN_vkQueuePresentKHR)next_device_proc(*device, "vkQueuePresentKHR");

#define RESOLVE(field, name) \
    g_device.field = (PFN_vk##name)next_device_proc(*device, "vk" #name)
    RESOLVE(CreateSwapchainKHR, CreateSwapchainKHR);
    RESOLVE(GetSwapchainImagesKHR, GetSwapchainImagesKHR);
    RESOLVE(DestroySwapchainKHR, DestroySwapchainKHR);
    RESOLVE(GetDeviceQueue, GetDeviceQueue);
    RESOLVE(CreateBuffer, CreateBuffer);
    RESOLVE(GetBufferMemoryRequirements, GetBufferMemoryRequirements);
    RESOLVE(AllocateMemory, AllocateMemory);
    RESOLVE(BindBufferMemory, BindBufferMemory);
    RESOLVE(MapMemory, MapMemory);
    RESOLVE(UnmapMemory, UnmapMemory);
    RESOLVE(FlushMappedMemoryRanges, FlushMappedMemoryRanges);
    RESOLVE(CreateCommandPool, CreateCommandPool);
    RESOLVE(AllocateCommandBuffers, AllocateCommandBuffers);
    RESOLVE(BeginCommandBuffer, BeginCommandBuffer);
    RESOLVE(EndCommandBuffer, EndCommandBuffer);
    RESOLVE(CmdPipelineBarrier, CmdPipelineBarrier);
    RESOLVE(CmdCopyBufferToImage, CmdCopyBufferToImage);
    RESOLVE(QueueSubmit, QueueSubmit);
    RESOLVE(CreateFence, CreateFence);
    RESOLVE(WaitForFences, WaitForFences);
    RESOLVE(ResetFences, ResetFences);
    RESOLVE(GetFenceStatus, GetFenceStatus);
    RESOLVE(CmdClearColorImage, CmdClearColorImage);
    RESOLVE(CreateImageView, CreateImageView);
    RESOLVE(DestroyImageView, DestroyImageView);
#undef RESOLVE

    log_line("overlay: device %p present=%p", (void *)*device, (void *)g_next_present);
    return VK_SUCCESS;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL overlay_GetInstanceProcAddr(
    VkInstance instance, const char *name) {
    if (strcmp(name, "vkCreateInstance") == 0) {
        return (PFN_vkVoidFunction)overlay_CreateInstance;
    }
    if (strcmp(name, "vkCreateDevice") == 0) {
        return (PFN_vkVoidFunction)overlay_CreateDevice;
    }
    if (strcmp(name, "vkGetInstanceProcAddr") == 0) {
        return (PFN_vkVoidFunction)overlay_GetInstanceProcAddr;
    }
    if (g_next_instance_proc == NULL) {
        return NULL;
    }
    PFN_vkVoidFunction next = g_next_instance_proc(instance, name);
    if (strcmp(name, "vkQueuePresentKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_QueuePresentKHR;
    }
    return next;
}

// --- loader interface -------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *version) {
    if (version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    version->loaderLayerInterfaceVersion = 2;
    version->pfnGetInstanceProcAddr = overlay_GetInstanceProcAddr;
    version->pfnGetDeviceProcAddr = overlay_GetDeviceProcAddr;
    version->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL phasmo_GetInstanceProcAddr(VkInstance instance,
                                                                   const char *name) {
    return overlay_GetInstanceProcAddr(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL phasmo_GetDeviceProcAddr(VkDevice device,
                                                                 const char *name) {
    return overlay_GetDeviceProcAddr(device, name);
}
