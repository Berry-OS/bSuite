/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * stb.h - the stb libraries as the engines use them: pictures from memory, PNG and JPEG files, outlines of fonts.
 * Alone, an app has a static copy and keeps what it calls; in the suite (BSUITE_SHARED) the one in lib.c serves all.
 */
#ifndef BSUITE_STB_H
#define BSUITE_STB_H
#include <stddef.h>
#include "deflate.h"
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#ifdef __clang__                          /* stb shifts and multiplies signed numbers when a picture is damaged */
#pragma clang attribute push(__attribute__((no_sanitize("shift", "signed-integer-overflow"))), apply_to = function)
#endif
#define STBI_NO_STDIO
#define STBI_WRITE_NO_STDIO
#ifndef BSUITE_SHARED
#ifndef BSUITE_LIB
#define STBTT_STATIC
#define STB_IMAGE_STATIC
#define STB_IMAGE_WRITE_STATIC
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#endif
#ifndef STB_NO_TRUETYPE
#include "stb_truetype.h"
#endif
#include "stb_image.h"
#include "stb_image_write.h"
#ifdef __clang__
#pragma clang attribute pop
#endif
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
/* The size of a PNG, JPEG, GIF or BMP file, the pictures that documents may have in them; 0 for others and for sizes
 * that are not reasonable. */
static inline int picture_size(const unsigned char *d, size_t n, int *w, int *h) {
  int c;
  if (n < 8 || n > 0x7FFFFFF0 || (memcmp(d, "\x89PNG", 4) && memcmp(d, "\xFF\xD8", 2) && memcmp(d, "GIF8", 4) && memcmp(d, "BM", 2))) return 0;
  return stbi_info_from_memory(d, (int)n, w, h, &c) && *w > 0 && *h > 0 && *w <= 16384 && *h <= 16384 && (double)*w * *h <= 60e6;
}
#endif
