#define _GNU_SOURCE
#include "font.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- minimal FreeType declarations -----------------------------------------
// Declared here instead of including ft2build.h so the layer builds on machines
// without the development headers; the shared library is loaded at runtime.

typedef struct FT_LibraryRec_ *FT_Library;
typedef struct FT_FaceRec_ *FT_Face;
typedef struct FT_GlyphSlotRec_ *FT_GlyphSlot;

typedef struct {
    void *data;
    void (*finalizer)(void *);
} FT_Generic;

typedef struct {
    long x;
    long y;
} FT_Vector;

typedef struct {
    long xMin;
    long yMin;
    long xMax;
    long yMax;
} FT_BBox;

typedef struct {
    long width;
    long height;
    long horiBearingX;
    long horiBearingY;
    long horiAdvance;
    long vertBearingX;
    long vertBearingY;
    long vertAdvance;
} FT_Glyph_Metrics;

typedef struct {
    unsigned int rows;
    unsigned int width;
    int pitch;
    unsigned char *buffer;
    unsigned short num_grays;
    unsigned char pixel_mode;
    unsigned char palette_mode;
    void *palette;
} FT_Bitmap;

typedef struct FT_GlyphSlotRec_ {
    FT_Library library;
    FT_Face face;
    FT_GlyphSlot next;
    unsigned int glyph_index;
    FT_Generic generic;
    FT_Glyph_Metrics metrics;
    long linearHoriAdvance;
    long linearVertAdvance;
    FT_Vector advance;
    int format;
    FT_Bitmap bitmap;
    int bitmap_left;
    int bitmap_top;
} FT_GlyphSlotRec;

typedef struct FT_FaceRec_ {
    long num_faces;
    long face_index;
    long face_flags;
    long style_flags;
    long num_glyphs;
    char *family_name;
    char *style_name;
    int num_fixed_sizes;
    void *available_sizes;
    int num_charmaps;
    void **charmaps;
    FT_Generic generic;
    FT_BBox bbox;
    unsigned short units_per_EM;
    short ascender;
    short descender;
    short height;
    short max_advance_width;
    short max_advance_height;
    short underline_position;
    short underline_thickness;
    FT_GlyphSlot glyph;
    void *size;
    void *charmap;
} FT_FaceRec;

typedef int (*ft_init_t)(FT_Library *);
typedef int (*ft_new_face_t)(FT_Library, const char *, long, FT_Face *);
typedef int (*ft_set_pixel_sizes_t)(FT_Face, unsigned int, unsigned int);
typedef int (*ft_load_char_t)(FT_Face, unsigned long, int);

#define FT_LOAD_RENDER 0x4
#define FONT_PIXEL_SIZE 12
#define FONT_LINE_HEIGHT 14
#define FONT_CACHE_SIZE 512

typedef struct {
    uint32_t codepoint;
    int width;
    int height;
    int left;
    int top;
    int advance;
    unsigned char *bitmap;  // 1 byte per pixel, 0/1
} FontGlyph;

static ft_init_t ft_init = NULL;
static ft_new_face_t ft_new_face = NULL;
static ft_set_pixel_sizes_t ft_set_pixel_sizes = NULL;
static ft_load_char_t ft_load_char = NULL;

static FT_Face g_face = NULL;
static int g_ready = -1;  // -1 = not tried yet
static pthread_mutex_t g_font_mutex = PTHREAD_MUTEX_INITIALIZER;
static FontGlyph g_cache[FONT_CACHE_SIZE];
static int g_cache_count = 0;

static void font_log(const char *format, ...) {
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

static const char *kFontCandidates[] = {
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.otf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
};

static uint32_t next_codepoint(const char **text) {
    const unsigned char *s = (const unsigned char *)*text;
    if (*s == 0) {
        return 0;
    }
    if (s[0] < 0x80) {
        *text += 1;
        return s[0];
    }
    uint32_t value;
    int extra;
    if ((s[0] & 0xE0) == 0xC0) {
        value = s[0] & 0x1F;
        extra = 1;
    } else if ((s[0] & 0xF0) == 0xE0) {
        value = s[0] & 0x0F;
        extra = 2;
    } else if ((s[0] & 0xF8) == 0xF0) {
        value = s[0] & 0x07;
        extra = 3;
    } else {
        *text += 1;
        return 0xFFFD;
    }
    for (int i = 1; i <= extra; ++i) {
        if (s[i] == 0) {
            *text += i;
            return 0xFFFD;
        }
        if ((s[i] & 0xC0) != 0x80) {
            *text += i;
            return 0xFFFD;
        }
        value = (value << 6) | (uint32_t)(s[i] & 0x3F);
    }
    *text += extra + 1;
    return value;
}

int font_init(void) {
    pthread_mutex_lock(&g_font_mutex);
    if (g_ready >= 0) {
        const int ready = g_ready;
        pthread_mutex_unlock(&g_font_mutex);
        return ready;
    }
    g_ready = 0;
    void *library = dlopen("libfreetype.so.6", RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        library = dlopen("libfreetype.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (library == NULL) {
        font_log("font: libfreetype not found, nicknames fall back to the bitmap font");
        pthread_mutex_unlock(&g_font_mutex);
        return 0;
    }
    ft_init = (ft_init_t)dlsym(library, "FT_Init_FreeType");
    ft_new_face = (ft_new_face_t)dlsym(library, "FT_New_Face");
    ft_set_pixel_sizes = (ft_set_pixel_sizes_t)dlsym(library, "FT_Set_Pixel_Sizes");
    ft_load_char = (ft_load_char_t)dlsym(library, "FT_Load_Char");
    if (ft_init == NULL || ft_new_face == NULL || ft_set_pixel_sizes == NULL ||
        ft_load_char == NULL) {
        pthread_mutex_unlock(&g_font_mutex);
        return 0;
    }
    FT_Library ft = NULL;
    if (ft_init(&ft) != 0 || ft == NULL) {
        pthread_mutex_unlock(&g_font_mutex);
        return 0;
    }
    const char *loaded_path = NULL;
    for (size_t i = 0; i < sizeof(kFontCandidates) / sizeof(kFontCandidates[0]); ++i) {
        FT_Face face = NULL;
        if (ft_new_face(ft, kFontCandidates[i], 0, &face) == 0 && face != NULL) {
            if (ft_set_pixel_sizes(face, 0, FONT_PIXEL_SIZE) == 0) {
                g_face = face;
                loaded_path = kFontCandidates[i];
                break;
            }
        }
    }
    g_ready = g_face != NULL ? 1 : 0;
    if (g_face != NULL) {
        font_log("font: %s at %dpx (family %s)", loaded_path, FONT_PIXEL_SIZE,
                 g_face->family_name != NULL ? g_face->family_name : "?");
    } else {
        font_log("font: no usable font found, nicknames fall back to the bitmap font");
    }
    const int ready = g_ready;
    pthread_mutex_unlock(&g_font_mutex);
    return ready;
}

int font_height(void) { return FONT_LINE_HEIGHT; }

static FontGlyph *glyph_for(uint32_t codepoint) {
    for (int i = 0; i < g_cache_count; ++i) {
        if (g_cache[i].codepoint == codepoint) {
            return &g_cache[i];
        }
    }
    if (g_face == NULL || g_cache_count >= FONT_CACHE_SIZE) {
        return NULL;
    }
    if (ft_load_char(g_face, (unsigned long)codepoint, FT_LOAD_RENDER) != 0) {
        return NULL;
    }
    const FT_GlyphSlot slot = g_face->glyph;
    if (slot == NULL) {
        return NULL;
    }
    FontGlyph *glyph = &g_cache[g_cache_count];
    memset(glyph, 0, sizeof(*glyph));
    glyph->codepoint = codepoint;
    glyph->width = (int)slot->bitmap.width;
    glyph->height = (int)slot->bitmap.rows;
    // A broken font or a hostile glyph must not make us allocate a huge bitmap.
    if (glyph->width < 0 || glyph->height < 0 || glyph->width > 64 || glyph->height > 64) {
        glyph->width = 0;
        glyph->height = 0;
    }
    glyph->left = slot->bitmap_left;
    glyph->top = slot->bitmap_top;
    glyph->advance = (int)(slot->advance.x >> 6);
    if (glyph->advance == 0) {
        glyph->advance = glyph->width > 0 ? glyph->width : FONT_PIXEL_SIZE / 2;
    }
    if (glyph->width > 0 && glyph->height > 0) {
        const size_t size = (size_t)glyph->width * (size_t)glyph->height;
        glyph->bitmap = (unsigned char *)malloc(size);
        if (glyph->bitmap != NULL) {
            const int pitch = slot->bitmap.pitch;
            for (int row = 0; row < glyph->height; ++row) {
                const int source_row = pitch >= 0 ? row : glyph->height - 1 - row;
                const unsigned char *source =
                    slot->bitmap.buffer + (size_t)source_row * (size_t)(pitch >= 0 ? pitch : -pitch);
                unsigned char *destination = glyph->bitmap + (size_t)row * (size_t)glyph->width;
                for (int column = 0; column < glyph->width; ++column) {
                    destination[column] = source[column] >= 110 ? 1 : 0;
                }
            }
        }
    }
    ++g_cache_count;
    return glyph;
}

int font_width(const char *utf8) {
    if (utf8 == NULL || !font_init()) {
        return 0;
    }
    int width = 0;
    pthread_mutex_lock(&g_font_mutex);
    const char *cursor = utf8;
    for (;;) {
        const uint32_t codepoint = next_codepoint(&cursor);
        if (codepoint == 0) {
            break;
        }
        FontGlyph *glyph = glyph_for(codepoint);
        if (glyph != NULL) {
            width += glyph->advance;
        } else {
            width += FONT_PIXEL_SIZE / 2;
        }
    }
    pthread_mutex_unlock(&g_font_mutex);
    return width;
}

void font_emit_text(int x, int y, const char *utf8, font_pixel_cb emit, void *context) {
    if (utf8 == NULL || emit == NULL || !font_init()) {
        return;
    }
    pthread_mutex_lock(&g_font_mutex);
    int pen = x;
    const char *cursor = utf8;
    for (;;) {
        const uint32_t codepoint = next_codepoint(&cursor);
        if (codepoint == 0) {
            break;
        }
        FontGlyph *glyph = glyph_for(codepoint);
        if (glyph == NULL) {
            pen += FONT_PIXEL_SIZE / 2;
            continue;
        }
        if (glyph->bitmap != NULL) {
            for (int row = 0; row < glyph->height; ++row) {
                for (int column = 0; column < glyph->width; ++column) {
                    if (glyph->bitmap[(size_t)row * (size_t)glyph->width + (size_t)column] == 0) {
                        continue;
                    }
                    emit(context, pen + glyph->left + column, y + (FONT_PIXEL_SIZE - glyph->top) + row);
                }
            }
        }
        pen += glyph->advance;
    }
    pthread_mutex_unlock(&g_font_mutex);
}
