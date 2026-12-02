// In-game menu for the Vulkan layer: F8 opens a cursor driven panel with tabs
// for the player, the ghost and the ESP, where known bool/float fields can be
// edited by writing /proc/self/mem.
#include "menu.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "il2cpp_bridge.h"
#include "evdevinput.h"
#include "xcbinput.h"


// Defined in vkoverlay.c (font8x8_basic.h defines the array, not a reference).
extern char font8x8_basic[128][8];

#define TEXT_SCALE 2
#define GLYPH_PX 8
#define CHAR_W (GLYPH_PX * TEXT_SCALE)
#define LINE_H 24

#define VK_F8 0x77

typedef enum { OBJ_PLAYER = 0, OBJ_GHOST, OBJ_SANITY } Object;
typedef enum { FIELD_BOOL, FIELD_FLOAT } FieldKind;

typedef struct {
    const char *name;
    int tab;
    Object object;
    unsigned offset;
    FieldKind kind;
    float minimum;
    float maximum;
    float step;
} Field;

enum { TAB_PLAYER = 0, TAB_GHOST, TAB_ESP, TAB_COUNT };

static const char *kTabNames[TAB_COUNT] = {"Player", "Ghost", "ESP"};

static const Field kPlayerFields[] = {
    {"dead", TAB_PLAYER, OBJ_PLAYER, 0x28, FIELD_BOOL, 0, 0, 0},
    {"in light", TAB_PLAYER, OBJ_SANITY, 0x48, FIELD_BOOL, 0, 0, 0},
    {"cursed", TAB_PLAYER, OBJ_SANITY, 0x50, FIELD_BOOL, 0, 0, 0},
    {"insanity", TAB_PLAYER, OBJ_SANITY, 0x30, FIELD_FLOAT, 0.0f, 100.0f, 5.0f},
    {"sanity rate", TAB_PLAYER, OBJ_SANITY, 0x54, FIELD_FLOAT, 0.0f, 10.0f, 0.5f},
    {"setup rate", TAB_PLAYER, OBJ_SANITY, 0x58, FIELD_FLOAT, 0.0f, 10.0f, 0.5f},
    {"difficulty rate", TAB_PLAYER, OBJ_SANITY, 0x4c, FIELD_FLOAT, 0.0f, 10.0f, 0.5f},
};

static const Field kGhostFields[] = {
    {"appeared", TAB_GHOST, OBJ_GHOST, 0xa8, FIELD_BOOL, 0, 0, 0},
    {"hunting", TAB_GHOST, OBJ_GHOST, 0xf1, FIELD_BOOL, 0, 0, 0},
    {"using lights", TAB_GHOST, OBJ_GHOST, 0xf2, FIELD_BOOL, 0, 0, 0},
    {"hunted recently", TAB_GHOST, OBJ_GHOST, 0xd8, FIELD_BOOL, 0, 0, 0},
    {"smudge blocked", TAB_GHOST, OBJ_GHOST, 0xf3, FIELD_BOOL, 0, 0, 0},
    {"demon ability", TAB_GHOST, OBJ_GHOST, 0xf0, FIELD_BOOL, 0, 0, 0},
    {"speed", TAB_GHOST, OBJ_GHOST, 0xc8, FIELD_FLOAT, 0.0f, 15.0f, 0.5f},
    {"salt mult", TAB_GHOST, OBJ_GHOST, 0xcc, FIELD_FLOAT, 0.0f, 5.0f, 0.25f},
    {"incense mult", TAB_GHOST, OBJ_GHOST, 0xd0, FIELD_FLOAT, 0.0f, 5.0f, 0.25f},
    {"event mult", TAB_GHOST, OBJ_GHOST, 0xd4, FIELD_FLOAT, 0.0f, 5.0f, 0.25f},
    {"appear timer", TAB_GHOST, OBJ_GHOST, 0x198, FIELD_FLOAT, 0.0f, 120.0f, 5.0f},
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long long g_player = 0;
static unsigned long long g_ghost = 0;

static int g_open = 0;
static int g_allow = 0;
static volatile int g_journal = 0;
static int g_f8_open = 0;
static int g_esp = 1;
static int g_tab = TAB_PLAYER;

static int g_cursor_x = -1;
static int g_cursor_y = -1;
static int g_hover_row = -1;
static int g_hover_tab = -1;
static int g_hover_control = 0;  // -1 minus, +1 plus, 0 none

// --- memory access ----------------------------------------------------------

static int read_value(unsigned long long object, unsigned offset, void *out, size_t size) {
    if (object == 0) {
        return 0;
    }
    FILE *file = fopen("/proc/self/mem", "rb");
    if (file == NULL) {
        return 0;
    }
    const int ok = fseek(file, (long)(object + offset), SEEK_SET) == 0 &&
                   fread(out, 1, size, file) == size;
    fclose(file);
    return ok;
}

static int write_value(unsigned long long object, unsigned offset, const void *value,
                       size_t size) {
    if (object == 0) {
        return 0;
    }
    const int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) {
        return 0;
    }
    const int ok = pwrite(fd, value, size, (off_t)(object + offset)) == (ssize_t)size;
    close(fd);
    return ok;
}

static unsigned long long object_pointer(Object object) {
    unsigned long long base = 0;
    pthread_mutex_lock(&g_lock);
    if (object == OBJ_PLAYER) {
        base = g_player;
    } else if (object == OBJ_GHOST) {
        base = g_ghost;
    } else if (object == OBJ_SANITY) {
        base = g_player;
    }
    pthread_mutex_unlock(&g_lock);
    if (base == 0) {
        return 0;
    }
    if (object == OBJ_SANITY) {
        unsigned long long sanity = 0;
        if (!read_value(base, 0x88, &sanity, sizeof(sanity))) {
            return 0;
        }
        base = sanity;
    }
    // A stale object (scene change) must never be written to.
    uintptr_t klass = 0;
    if (!read_value(base, 0, &klass, sizeof(klass)) || klass == 0) {
        return 0;
    }
    return base;
}

// --- drawing ----------------------------------------------------------------

extern void overlay_canvas_pixel(int x, int y, uint8_t r, uint8_t g, uint8_t b);

static void fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int dy = 0; dy < h; ++dy) {
        for (int dx = 0; dx < w; ++dx) {
            overlay_canvas_pixel(x + dx, y + dy, r, g, b);
        }
    }
}

static void text(int x, int y, const char *value, uint8_t r, uint8_t g, uint8_t b) {
    int cursor = x;
    for (const char *c = value; *c != 0; ++c) {
        const unsigned char character = (unsigned char)*c;
        const char *glyph = font8x8_basic[character < 128 ? character : '?'];
        for (int row = 0; row < GLYPH_PX; ++row) {
            for (int column = 0; column < GLYPH_PX; ++column) {
                if ((glyph[row] & (1 << column)) == 0) {
                    continue;
                }
                for (int dy = 0; dy < TEXT_SCALE; ++dy) {
                    for (int dx = 0; dx < TEXT_SCALE; ++dx) {
                        overlay_canvas_pixel(cursor + column * TEXT_SCALE + dx,
                                             y + row * TEXT_SCALE + dy, r, g, b);
                    }
                }
            }
        }
        cursor += CHAR_W;
    }
}

static void textf(int x, int y, uint8_t r, uint8_t g, uint8_t b, const char *format, ...) {
    char buffer[96];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    text(x, y, buffer, r, g, b);
}

// --- layout -----------------------------------------------------------------

#define PANEL_WIDTH 620
#define HEADER_HEIGHT 44
#define TAB_HEIGHT 34
#define ROW_HEIGHT 24
#define PADDING 12

static const Field *active_fields(int tab, int *count) {
    if (tab == TAB_PLAYER) {
        *count = (int)(sizeof(kPlayerFields) / sizeof(kPlayerFields[0]));
        return kPlayerFields;
    }
    if (tab == TAB_GHOST) {
        *count = (int)(sizeof(kGhostFields) / sizeof(kGhostFields[0]));
        return kGhostFields;
    }
    *count = 1;  // ESP tab has a single synthetic row
    return NULL;
}

static int panel_height(int tab) {
    int count = 0;
    active_fields(tab, &count);
    return HEADER_HEIGHT + TAB_HEIGHT + count * ROW_HEIGHT + PADDING * 2;
}

static void panel_origin(int screen_w, int *x, int *y) {
    *x = (screen_w - PANEL_WIDTH) / 2;
    if (*x < 10) {
        *x = 10;
    }
    *y = 70;
}

// --- field editing ----------------------------------------------------------

static int field_value(unsigned long long object, const Field *field, float *value) {
    if (field->kind == FIELD_FLOAT) {
        float raw = 0.0f;
        if (!read_value(object, field->offset, &raw, sizeof(raw))) {
            return 0;
        }
        *value = raw;
        return 1;
    }
    unsigned char raw = 0;
    if (!read_value(object, field->offset, &raw, sizeof(raw))) {
        return 0;
    }
    *value = raw != 0 ? 1.0f : 0.0f;
    return 1;
}

static void field_apply(const Field *field, int delta) {
    const unsigned long long object = object_pointer(field->object);
    float current = 0.0f;
    if (object == 0 || !field_value(object, field, &current)) {
        return;
    }
    if (field->kind == FIELD_BOOL) {
        const unsigned char next = current == 0.0f ? 1 : 0;
        write_value(object, field->offset, &next, sizeof(next));
        return;
    }
    float next = current + (float)delta * field->step;
    if (next < field->minimum) {
        next = field->minimum;
    }
    if (next > field->maximum) {
        next = field->maximum;
    }
    write_value(object, field->offset, &next, sizeof(next));
}

// --- input ------------------------------------------------------------------

void menu_allow(int allow) { g_allow = allow; }
void menu_set_journal(int open) { g_journal = open; }

void menu_set_objects(unsigned long long player, unsigned long long ghost) {
    pthread_mutex_lock(&g_lock);
    g_player = player;
    g_ghost = ghost;
    pthread_mutex_unlock(&g_lock);
}

int menu_open(void) { return g_open; }

int menu_esp(void) { return g_esp; }

static void update_hover(int screen_w, int screen_h) {
    g_hover_row = -1;
    g_hover_tab = -1;
    g_hover_control = 0;
    if (g_cursor_x < 0) {
        return;
    }
    int x0 = 0;
    int y0 = 0;
    panel_origin(screen_w, &x0, &y0);
    if (g_cursor_x < x0 || g_cursor_x >= x0 + PANEL_WIDTH) {
        return;
    }
    const int relative_y = g_cursor_y - y0;
    if (relative_y < HEADER_HEIGHT) {
        return;
    }
    if (relative_y < HEADER_HEIGHT + TAB_HEIGHT) {
        const int tab = (g_cursor_x - x0 - PADDING) / 110;
        if (tab >= 0 && tab < TAB_COUNT) {
            g_hover_tab = tab;
        }
        return;
    }
    const int row = (relative_y - HEADER_HEIGHT - TAB_HEIGHT) / ROW_HEIGHT;
    int count = 0;
    const Field *fields = active_fields(g_tab, &count);
    if (row < 0 || row >= count) {
        return;
    }
    g_hover_row = row;
    if (fields != NULL && fields[row].kind == FIELD_FLOAT) {
        const int local_x = g_cursor_x - x0;
        if (local_x >= PANEL_WIDTH - 160 && local_x < PANEL_WIDTH - 120) {
            g_hover_control = -1;
        } else if (local_x >= PANEL_WIDTH - 60 && local_x < PANEL_WIDTH - 20) {
            g_hover_control = 1;
        }
    }
}

static void handle_click(int screen_w, int screen_h) {
    if (g_hover_tab >= 0) {
        g_tab = g_hover_tab;
        return;
    }
    if (g_hover_row < 0) {
        return;
    }
    if (g_tab == TAB_ESP) {
        g_esp = !g_esp;
        return;
    }
    int count = 0;
    const Field *fields = active_fields(g_tab, &count);
    if (fields == NULL || g_hover_row >= count) {
        return;
    }
    const Field *field = &fields[g_hover_row];
    if (field->kind == FIELD_BOOL) {
        field_apply(field, 1);
    } else if (g_hover_control != 0) {
        field_apply(field, 10 * g_hover_control);
    }
    (void)screen_w;
    (void)screen_h;
}

void menu_update(int screen_w, int screen_h) {
    static int forced = -1;
    static int input_ready = -1;
    static int absolute_ready = -1;
    static int was_open = 0;
    if (forced < 0) {
        forced = getenv("PHASMO_MENU_FORCE") != NULL ? 1 : 0;
    }
    if (input_ready < 0) {
        input_ready = evdevinput_init();
    }
    if (absolute_ready < 0) {
        absolute_ready = xcbinput_init();
    }
    if (forced) {
        g_open = 1;
        g_cursor_x = screen_w / 2;
        g_cursor_y = screen_h / 2;
        return;
    }
    if (input_ready && evdevinput_f8_pressed()) {
        g_f8_open = !g_f8_open;
        FILE *log = fopen("/tmp/phasmosdk-vk.log", "a");
        if (log != NULL) {
            fprintf(log, "menu: f8 %s\n", g_f8_open ? "open" : "closed");
            fclose(log);
        }
    }
    g_open = g_f8_open || (g_journal && g_allow);
    int dx = 0;
    int dy = 0;
    int clicked = 0;
    if (input_ready) {
        evdevinput_take_mouse(&dx, &dy, &clicked);
    }
    if (!g_open) {
        was_open = 0;
        g_cursor_x = -1;
        g_cursor_y = -1;
        return;
    }
    if (!was_open) {
        was_open = 1;
        if (!xcbinput_cursor(screen_w, screen_h, &g_cursor_x, &g_cursor_y)) {
            g_cursor_x = screen_w / 2;
            g_cursor_y = screen_h / 2;
        }
    }
    // While the journal is open the game releases the pointer, so the absolute
    // X position is exact and the drawn cursor matches the real one. With the
    // pointer locked, only the raw deltas are available.
    if (!g_journal || !absolute_ready ||
        !xcbinput_cursor(screen_w, screen_h, &g_cursor_x, &g_cursor_y)) {
        g_cursor_x += dx;
        g_cursor_y += dy;
    }
    if (g_cursor_x < 0) {
        g_cursor_x = 0;
    }
    if (g_cursor_y < 0) {
        g_cursor_y = 0;
    }
    if (g_cursor_x > screen_w - 1) {
        g_cursor_x = screen_w - 1;
    }
    if (g_cursor_y > screen_h - 1) {
        g_cursor_y = screen_h - 1;
    }
    update_hover(screen_w, screen_h);
    if (clicked) {
        handle_click(screen_w, screen_h);
    }
}

// --- rasterization ----------------------------------------------------------

static void draw_cursor(int screen_w, int screen_h) {
    if (g_cursor_x < 0 || g_cursor_y < 0) {
        return;
    }
    for (int i = 0; i < 16; ++i) {
        for (int thickness = 0; thickness < 2; ++thickness) {
            const int x = g_cursor_x + i / 2 + thickness;
            const int y = g_cursor_y + i;
            if (x < screen_w && y < screen_h) {
                overlay_canvas_pixel(x, y, 255, 255, 255);
            }
        }
    }
    for (int i = 0; i < 10; ++i) {
        const int x = g_cursor_x + i / 3;
        const int y = g_cursor_y + i;
        if (x < screen_w && y < screen_h) {
            overlay_canvas_pixel(x, y, 20, 20, 20);
        }
    }
}

int menu_rasterize(int screen_w, int screen_h, int *out_x, int *out_y, int *out_w,
                   int *out_h) {
    if (!g_open) {
        return 0;
    }
    int x0 = 0;
    int y0 = 0;
    panel_origin(screen_w, &x0, &y0);
    int height = panel_height(g_tab);
    if (y0 + height > screen_h - 8) {
        height = screen_h - 8 - y0;
    }
    if (height < HEADER_HEIGHT + TAB_HEIGHT + ROW_HEIGHT) {
        return 0;
    }
    const int width = PANEL_WIDTH;

    fill_rect(x0, y0, width, height, 16, 18, 24);
    for (int x = 0; x < width; ++x) {
        overlay_canvas_pixel(x0 + x, y0, 90, 110, 160);
        overlay_canvas_pixel(x0 + x, y0 + height - 1, 90, 110, 160);
    }
    for (int y = 0; y < height; ++y) {
        overlay_canvas_pixel(x0, y0 + y, 90, 110, 160);
        overlay_canvas_pixel(x0 + width - 1, y0 + y, 90, 110, 160);
    }

    text(x0 + PADDING, y0 + 10, "PhasmoSDK", 120, 200, 255);
    text(x0 + width - 220, y0 + 10, "F8 to close", 140, 150, 160);

    // Tabs.
    for (int tab = 0; tab < TAB_COUNT; ++tab) {
        const int tab_x = x0 + PADDING + tab * 110;
        const int tab_y = y0 + HEADER_HEIGHT;
        const int selected = tab == g_tab;
        const int hovered = tab == g_hover_tab;
        fill_rect(tab_x, tab_y + 4, 100, TAB_HEIGHT - 4,
                  selected ? 40 : (hovered ? 32 : 24),
                  selected ? 70 : (hovered ? 46 : 30),
                  selected ? 110 : (hovered ? 66 : 42));
        text(tab_x + 12, tab_y + 10, kTabNames[tab],
             selected ? 210 : 170, selected ? 230 : 180, selected ? 255 : 190);
    }
    fill_rect(x0 + PADDING, y0 + HEADER_HEIGHT + TAB_HEIGHT - 2, width - PADDING * 2, 2, 70,
              90, 140);

    int count = 0;
    const Field *fields = active_fields(g_tab, &count);
    for (int row = 0; row < count; ++row) {
        const int row_y = y0 + HEADER_HEIGHT + TAB_HEIGHT + row * ROW_HEIGHT;
        if (row_y + ROW_HEIGHT > y0 + height) {
            break;
        }
        if (row == g_hover_row) {
            fill_rect(x0 + PADDING, row_y, width - PADDING * 2, ROW_HEIGHT, 34, 40, 56);
        }
        if (g_tab == TAB_ESP) {
            text(x0 + PADDING + 6, row_y + 4, "highlight ghost", 200, 220, 235);
            fill_rect(x0 + width - 46, row_y + 4, 16, 16, g_esp ? 60 : 30,
                      g_esp ? 255 : 40, g_esp ? 90 : 46);
            if (g_esp) {
                text(x0 + width - 42, row_y + 5, "x", 20, 40, 20);
            }
            continue;
        }
        const Field *field = &fields[row];
        const unsigned long long object = object_pointer(field->object);
        float value = 0.0f;
        const int present = object != 0 && field_value(object, field, &value);
        text(x0 + PADDING + 6, row_y + 4, field->name,
             present ? 200 : 110, present ? 220 : 115, present ? 235 : 125);
        if (!present) {
            text(x0 + width - 120, row_y + 4, "n/a", 120, 90, 90);
            continue;
        }
        if (field->kind == FIELD_BOOL) {
            fill_rect(x0 + width - 46, row_y + 4, 16, 16, value > 0.5f ? 60 : 30,
                      value > 0.5f ? 255 : 40, value > 0.5f ? 90 : 46);
            if (value > 0.5f) {
                text(x0 + width - 42, row_y + 5, "x", 20, 40, 20);
            }
            continue;
        }
        const uint8_t minus_r = g_hover_row == row && g_hover_control == -1 ? 200 : 110;
        const uint8_t plus_r = g_hover_row == row && g_hover_control == 1 ? 200 : 110;
        text(x0 + width - 160, row_y + 4, "-", minus_r, minus_r, minus_r + 20);
        text(x0 + width - 60, row_y + 4, "+", plus_r, plus_r, plus_r + 20);
        textf(x0 + width - 130, row_y + 4, 235, 235, 150, "%.2f", value);
    }
    draw_cursor(screen_w, screen_h);
    *out_x = x0;
    *out_y = y0;
    *out_w = width;
    *out_h = height;
    return 1;
}
