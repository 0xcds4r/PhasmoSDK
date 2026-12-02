#include "x11input.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef struct _XDisplay Display;
typedef unsigned long Window;
typedef unsigned long KeySym;

static void *g_library;
static Display *g_display;
static int (*g_query_keymap)(Display *, char *);
static int (*g_query_pointer)(Display *, Window, Window *, Window *, int *, int *, int *,
                              int *, unsigned int *);
static unsigned char (*g_keysym_to_keycode)(Display *, KeySym);
static int (*g_display_width)(Display *, int);
static int (*g_display_height)(Display *, int);
static unsigned char g_f8_keycode;
static int g_f8_down;
static int g_button_down;

int x11input_init(void) {
    if (g_display != NULL) {
        return 1;
    }
    g_library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (g_library == NULL) {
        return 0;
    }
    Display *(*open_display)(const char *) =
        (Display * (*)(const char *))dlsym(g_library, "XOpenDisplay");
    g_query_keymap = (int (*)(Display *, char *))dlsym(g_library, "XQueryKeymap");
    g_query_pointer = (int (*)(Display *, Window, Window *, Window *, int *, int *, int *,
                               int *, unsigned int *))dlsym(g_library, "XQueryPointer");
    g_keysym_to_keycode =
        (unsigned char (*)(Display *, KeySym))dlsym(g_library, "XKeysymToKeycode");
    g_display_width = (int (*)(Display *, int))dlsym(g_library, "XDisplayWidth");
    g_display_height = (int (*)(Display *, int))dlsym(g_library, "XDisplayHeight");
    if (open_display == NULL || g_query_keymap == NULL || g_query_pointer == NULL ||
        g_keysym_to_keycode == NULL) {
        return 0;
    }
    g_display = open_display(NULL);
    if (g_display == NULL) {
        return 0;
    }
    g_f8_keycode = g_keysym_to_keycode(g_display, 0xFFC5);  // XK_F8
    FILE *log = fopen("/tmp/phasmosdk-vk.log", "a");
    if (log != NULL) {
        fprintf(log, "x11input: ready (f8 keycode %u)\n", g_f8_keycode);
        fclose(log);
    }
    return g_f8_keycode != 0;
}

int x11input_f8_pressed(void) {
    if (g_display == NULL || g_f8_keycode == 0) {
        return 0;
    }
    char keys[32] = {0};
    g_query_keymap(g_display, keys);
    const int down = (keys[g_f8_keycode / 8] >> (g_f8_keycode % 8)) & 1;
    const int pressed = down && !g_f8_down;
    g_f8_down = down;
    return pressed;
}

int x11input_cursor(int screen_width, int screen_height, int *x, int *y) {
    if (g_display == NULL || g_display_width == NULL || g_display_height == NULL) {
        return 0;
    }
    Window root = 0;
    Window child = 0;
    int root_x = 0;
    int root_y = 0;
    int window_x = 0;
    int window_y = 0;
    unsigned int mask = 0;
    if (!g_query_pointer(g_display, 0, &root, &child, &root_x, &root_y, &window_x, &window_y,
                         &mask)) {
        return 0;
    }
    const int width = g_display_width(g_display, 0);
    const int height = g_display_height(g_display, 0);
    if (width <= 0 || height <= 0) {
        return 0;
    }
    *x = root_x * screen_width / width;
    *y = root_y * screen_height / height;
    return 1;
}

int x11input_left_clicked(void) {
    if (g_display == NULL) {
        return 0;
    }
    Window root = 0;
    Window child = 0;
    int root_x = 0;
    int root_y = 0;
    int window_x = 0;
    int window_y = 0;
    unsigned int mask = 0;
    if (!g_query_pointer(g_display, 0, &root, &child, &root_x, &root_y, &window_x, &window_y,
                         &mask)) {
        return 0;
    }
    const int down = (mask & 0x100) != 0;  // Button1Mask
    const int pressed = down && !g_button_down;
    g_button_down = down;
    return pressed;
}
