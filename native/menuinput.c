#include "menuinput.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "il2cpp_bridge.h"

#if defined(__x86_64__)
#define MS_ABI __attribute__((ms_abi))
#else
#define MS_ABI
#endif

typedef intptr_t LRESULT;
typedef uintptr_t WPARAM;
typedef uintptr_t LPARAM;
typedef unsigned int UINT;
typedef int BOOL;
typedef void *HWND;
typedef struct {
    long left, top, right, bottom;
} RECT;
typedef struct {
    long x, y;
} POINT;

typedef LRESULT(MS_ABI *WndProcFn)(HWND, UINT, WPARAM, LPARAM);
typedef LRESULT(MS_ABI *CallWindowProcFn)(WndProcFn, HWND, UINT, WPARAM, LPARAM);
typedef void *(MS_ABI *SetWindowLongPtrFn)(HWND, int, void *);
typedef uintptr_t(MS_ABI *SetTimerFn)(HWND, uintptr_t, UINT, void *);
typedef BOOL(MS_ABI *GetClientRectFn)(HWND, RECT *);
typedef BOOL(MS_ABI *GetCursorPosFn)(POINT *);
typedef BOOL(MS_ABI *ScreenToClientFn)(HWND, POINT *);
typedef HWND(MS_ABI *GetForegroundWindowFn)(void);

#define WM_KEYDOWN 0x0100
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_TIMER 0x0113
#define VK_F8 0x77
#define GWLP_WNDPROC (-4)
#define TIMER_ID 0x51D1

static HWND g_window;
static WndProcFn g_old_proc;
static CallWindowProcFn g_call_window_proc;
static int g_enabled;

static volatile int g_f8;
static volatile int g_click;
static volatile int g_mouse_x;
static volatile int g_mouse_y;
static volatile int g_have_mouse;

static GetClientRectFn g_get_client_rect;
static GetCursorPosFn g_get_cursor_pos;
static ScreenToClientFn g_screen_to_client;

// --- PE helpers -------------------------------------------------------------

static int read_mem(uintptr_t address, void *buffer, size_t size) {
    FILE *file = fopen("/proc/self/mem", "rb");
    if (file == NULL) {
        return 0;
    }
    const int ok = fseek(file, (long)address, SEEK_SET) == 0 &&
                   fread(buffer, 1, size, file) == size;
    fclose(file);
    return ok;
}

static const char *find_ci(const char *haystack, const char *needle) {
    const size_t length = strlen(needle);
    for (const char *cursor = haystack; *cursor != 0; ++cursor) {
        if (strncasecmp(cursor, needle, length) == 0) {
            return cursor;
        }
    }
    return NULL;
}

static uintptr_t module_base(const char *needle) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == NULL) {
        return 0;
    }
    char line[1024];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), maps) != NULL) {
        if (find_ci(line, needle) == NULL) {
            continue;
        }
        unsigned long start = 0;
        if (sscanf(line, "%lx-", &start) == 1) {
            base = (uintptr_t)start;
            break;
        }
    }
    fclose(maps);
    return base;
}

static uint32_t peek_u32(uintptr_t address) {
    uint32_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static uint16_t peek_u16(uintptr_t address) {
    uint16_t value = 0;
    read_mem(address, &value, sizeof(value));
    return value;
}

static void **find_iat_slot(uintptr_t image, const char *dll_name, const char *function_name) {
    const uint32_t pe_offset = peek_u32(image + 0x3C);
    const uintptr_t nt = image + pe_offset;
    if (pe_offset == 0 || peek_u32(nt) != 0x00004550) {
        return NULL;
    }
    const uintptr_t optional = nt + 24;
    if (peek_u16(optional) != 0x20B) {
        return NULL;
    }
    const uint32_t imports = peek_u32(optional + 120);
    if (imports == 0) {
        return NULL;
    }
    for (uintptr_t descriptor = image + imports;; descriptor += 20) {
        const uint32_t original = peek_u32(descriptor);
        const uint32_t name_rva = peek_u32(descriptor + 12);
        const uint32_t first_thunk = peek_u32(descriptor + 16);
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
                return (void **)(image + first_thunk + index * 8);
            }
        }
    }
    return NULL;
}

static void *iat_address(uintptr_t image, const char *dll, const char *name) {
    void **slot = find_iat_slot(image, dll, name);
    void *value = NULL;
    if (slot != NULL) {
        read_mem((uintptr_t)slot, &value, sizeof(value));
    }
    return value;
}

static uint32_t export_rva(uintptr_t base, const char *name) {
    const uint32_t pe_offset = peek_u32(base + 0x3C);
    const uintptr_t nt = base + pe_offset;
    if (pe_offset == 0 || peek_u32(nt) != 0x00004550) {
        return 0;
    }
    const uintptr_t optional = nt + 24;
    if (peek_u16(optional) != 0x20B) {
        return 0;
    }
    const uint32_t directory = peek_u32(optional + 112);
    if (directory == 0) {
        return 0;
    }
    const uintptr_t exports = base + directory;
    const uint32_t count = peek_u32(exports + 24);
    const uint32_t names = peek_u32(exports + 32);
    const uint32_t ordinals = peek_u32(exports + 36);
    const uint32_t functions = peek_u32(exports + 28);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t name_rva = peek_u32(base + names + i * 4);
        char candidate[128] = "";
        if (name_rva == 0 || !read_mem(base + name_rva, candidate, sizeof(candidate) - 1)) {
            continue;
        }
        if (strcmp(candidate, name) != 0) {
            continue;
        }
        const uint16_t ordinal = peek_u16(base + ordinals + i * 2);
        return peek_u32(base + functions + ordinal * 4);
    }
    return 0;
}

static void *user32_export(const char *name) {
    const uintptr_t base = module_base("user32.dll");
    if (base == 0) {
        return NULL;
    }
    const uint32_t rva = export_rva(base, name);
    return rva != 0 ? (void *)(base + rva) : NULL;
}

// --- window procedure -------------------------------------------------------

static LRESULT MS_ABI menu_window_proc(HWND window, UINT message, WPARAM wparam,
                                       LPARAM lparam) {
    if (message == WM_TIMER && wparam == TIMER_ID) {
        // Main thread: safe to touch Unity.
        bridge_menu_tick();
        return 0;
    }
    if (message == WM_KEYDOWN && wparam == VK_F8) {
        g_f8 = 1;
        return 0;
    }
    if (message == WM_MOUSEMOVE) {
        g_mouse_x = (int)(short)(lparam & 0xFFFF);
        g_mouse_y = (int)(short)((lparam >> 16) & 0xFFFF);
        g_have_mouse = 1;
    }
    if (message == WM_LBUTTONDOWN) {
        g_click = 1;
    }
    return g_call_window_proc != NULL
               ? g_call_window_proc(g_old_proc, window, message, wparam, lparam)
               : 0;
}

int menuinput_enable(void) {
    if (g_enabled) {
        return 1;
    }
    const uintptr_t unity = module_base("UnityPlayer.dll");
    if (unity == 0) {
        return 0;
    }
    GetForegroundWindowFn get_foreground =
        (GetForegroundWindowFn)iat_address(unity, "USER32.dll", "GetForegroundWindow");
    SetWindowLongPtrFn set_window_long =
        (SetWindowLongPtrFn)iat_address(unity, "USER32.dll", "SetWindowLongPtrW");
    SetTimerFn set_timer = (SetTimerFn)iat_address(unity, "USER32.dll", "SetTimer");
    g_get_client_rect = (GetClientRectFn)iat_address(unity, "USER32.dll", "GetClientRect");
    g_get_cursor_pos = (GetCursorPosFn)iat_address(unity, "USER32.dll", "GetCursorPos");
    g_screen_to_client =
        (ScreenToClientFn)iat_address(unity, "USER32.dll", "ScreenToClient");
    g_call_window_proc = (CallWindowProcFn)user32_export("CallWindowProcW");
    if (get_foreground == NULL || set_window_long == NULL || set_timer == NULL ||
        g_call_window_proc == NULL) {
        return 0;
    }
    HWND window = get_foreground();
    if (window == NULL) {
        return 0;
    }
    g_old_proc = (WndProcFn)set_window_long(window, GWLP_WNDPROC, (void *)&menu_window_proc);
    if (g_old_proc == NULL) {
        return 0;
    }
    g_window = window;
    set_timer(window, TIMER_ID, 100, NULL);
    g_enabled = 1;
    FILE *log = fopen("/tmp/phasmosdk-vk.log", "a");
    if (log != NULL) {
        fprintf(log, "menuinput: timer installed on %p (old %p)\n", (void *)window,
                (void *)g_old_proc);
        fclose(log);
    }
    return 1;
}

int menuinput_f8_pressed(void) {
    if (g_f8) {
        g_f8 = 0;
        return 1;
    }
    return 0;
}

int menuinput_clicked(void) {
    if (g_click) {
        g_click = 0;
        return 1;
    }
    return 0;
}

int menuinput_cursor(int screen_width, int screen_height, int *x, int *y) {
    if (!g_enabled) {
        return 0;
    }
    RECT rect = {0, 0, 0, 0};
    if (!g_get_client_rect(g_window, &rect)) {
        return 0;
    }
    const long width = rect.right - rect.left;
    const long height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return 0;
    }
    if (g_have_mouse) {
        *x = g_mouse_x * screen_width / (int)width;
        *y = g_mouse_y * screen_height / (int)height;
    } else if (g_get_cursor_pos != NULL && g_screen_to_client != NULL) {
        POINT point = {0, 0};
        if (!g_get_cursor_pos(&point) || !g_screen_to_client(g_window, &point)) {
            return 0;
        }
        *x = (int)(point.x - rect.left) * screen_width / (int)width;
        *y = (int)(point.y - rect.top) * screen_height / (int)height;
    } else {
        return 0;
    }
    return 1;
}
