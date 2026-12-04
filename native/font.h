// Unicode text for the overlay, using FreeType through dlopen.
//
// The bitmap font used for the panel is ASCII-only, but player nicknames are
// arbitrary Unicode (Cyrillic, CJK, Hangul, emoji...). A system font is loaded at
// runtime - Noto Sans CJK when present - and glyphs are rasterised once into a
// small cache. When FreeType or a font is missing every call reports "not ready"
// and the caller falls back to the bitmap font.
#pragma once

#include <stdint.h>

// Loads FreeType and a font. Idempotent. Returns 1 when text can be rasterised.
int font_init(void);

// Pixel height of a line of text.
int font_height(void);

// Width of `utf8` in pixels (0 when the font is not ready).
int font_width(const char *utf8);

// Calls `emit` for every lit pixel of `utf8`, with absolute coordinates. `y` is the
// top of the line, not the baseline.
typedef void (*font_pixel_cb)(void *context, int x, int y);
void font_emit_text(int x, int y, const char *utf8, font_pixel_cb emit, void *context);
