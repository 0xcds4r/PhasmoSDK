#include "xcbinput.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct xcb_connection_t xcb_connection_t;
typedef uint32_t xcb_window_t;
typedef uint32_t xcb_cookie_t;

typedef struct {
    uint8_t response_type;
    uint8_t same_screen;
    uint16_t sequence;
    uint32_t length;
    uint16_t child;
    uint16_t root_x;
    uint16_t root_y;
    uint16_t win_x;
    uint16_t win_y;
    uint16_t state;
    uint8_t pad[2];
} xcb_query_pointer_reply_t;

typedef struct {
    uint8_t response_type;
    uint8_t keys[32];
    uint8_t pad[6];
} xcb_query_keymap_reply_t;

typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t roots_len;
    uint32_t formats_len;
    uint32_t screens_len;
    uint32_t images_len;
    uint8_t pad1[16];
} xcb_setup_t;

typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t root;
    uint32_t width;
    uint32_t height;
    uint32_t width_mm;
    uint32_t height_mm;
    uint16_t maps;
    uint8_t pad1[18];
} xcb_screen_t;

typedef struct {
    xcb_screen_t *data;
    int rem;
    int index;
} xcb_screen_iterator_t;

#define KEY_F8 74

static void *g_library;
static xcb_connection_t *g_connection;
static xcb_window_t g_root;
static int g_width;
static int g_height;
static xcb_cookie_t (*g_query_pointer)(xcb_connection_t *, xcb_window_t);
static xcb_query_pointer_reply_t *(*g_query_pointer_reply)(xcb_connection_t *, xcb_cookie_t,
                                                           void **);
static xcb_cookie_t (*g_query_keymap)(xcb_connection_t *);
static xcb_query_keymap_reply_t *(*g_query_keymap_reply)(xcb_connection_t *, xcb_cookie_t,
                                                         void **);
static int g_f8_down;
static int g_button_down;

int xcbinput_init(void) {
    if (g_connection != NULL) {
        return 1;
    }
    g_library = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
    if (g_library == NULL) {
        return 0;
    }
    xcb_connection_t *(*connect_display)(const char *, int *) =
        (xcb_connection_t * (*)(const char *, int *))dlsym(g_library, "xcb_connect");
    xcb_setup_t *(*get_setup)(xcb_connection_t *) =
        (xcb_setup_t * (*)(xcb_connection_t *))dlsym(g_library, "xcb_get_setup");
    xcb_screen_iterator_t (*roots_iterator)(const xcb_setup_t *) =
        (xcb_screen_iterator_t (*)(const xcb_setup_t *))dlsym(g_library,
                                                              "xcb_setup_roots_iterator");
    g_query_pointer = (xcb_cookie_t (*)(xcb_connection_t *, xcb_window_t))
        dlsym(g_library, "xcb_query_pointer");
    g_query_pointer_reply =
        (xcb_query_pointer_reply_t * (*)(xcb_connection_t *, xcb_cookie_t, void **))
            dlsym(g_library, "xcb_query_pointer_reply");
    g_query_keymap =
        (xcb_cookie_t (*)(xcb_connection_t *))dlsym(g_library, "xcb_query_keymap");
    g_query_keymap_reply =
        (xcb_query_keymap_reply_t * (*)(xcb_connection_t *, xcb_cookie_t, void **))
            dlsym(g_library, "xcb_query_keymap_reply");
    if (connect_display == NULL || get_setup == NULL || roots_iterator == NULL ||
        g_query_pointer == NULL || g_query_pointer_reply == NULL || g_query_keymap == NULL ||
        g_query_keymap_reply == NULL) {
        return 0;
    }
    g_connection = connect_display(NULL, NULL);
    if (g_connection == NULL) {
        return 0;
    }
    xcb_setup_t *setup = get_setup(g_connection);
    if (setup == NULL) {
        return 0;
    }
    xcb_screen_t *screen = roots_iterator(setup).data;
    if (screen == NULL) {
        return 0;
    }
    g_root = screen->root;
    g_width = (int)screen->width;
    g_height = (int)screen->height;
    FILE *log = fopen("/tmp/phasmosdk-vk.log", "a");
    if (log != NULL) {
        fprintf(log, "xcbinput: ready (root %u, %dx%d)\n", g_root, g_width, g_height);
        fclose(log);
    }
    return g_root != 0;
}

static xcb_query_pointer_reply_t *query_pointer(void) {
    return g_query_pointer_reply(g_connection, g_query_pointer(g_connection, g_root), NULL);
}

int xcbinput_cursor(int screen_width, int screen_height, int *x, int *y) {
    if (g_connection == NULL || g_width <= 0 || g_height <= 0) {
        return 0;
    }
    xcb_query_pointer_reply_t *reply = query_pointer();
    if (reply == NULL) {
        return 0;
    }
    *x = (int)reply->root_x * screen_width / g_width;
    *y = (int)reply->root_y * screen_height / g_height;
    free(reply);
    return 1;
}

int xcbinput_f8_pressed(void) {
    if (g_connection == NULL) {
        return 0;
    }
    xcb_query_keymap_reply_t *reply =
        g_query_keymap_reply(g_connection, g_query_keymap(g_connection), NULL);
    if (reply == NULL) {
        return 0;
    }
    const int down = (reply->keys[KEY_F8 / 8] >> (KEY_F8 % 8)) & 1;
    free(reply);
    const int pressed = down && !g_f8_down;
    g_f8_down = down;
    return pressed;
}

int xcbinput_left_clicked(void) {
    if (g_connection == NULL) {
        return 0;
    }
    xcb_query_pointer_reply_t *reply = query_pointer();
    if (reply == NULL) {
        return 0;
    }
    const int down = (reply->state & 0x100) != 0;
    free(reply);
    const int pressed = down && !g_button_down;
    g_button_down = down;
    return pressed;
}
