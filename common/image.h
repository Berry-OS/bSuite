/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * image.h - writing PNG files, and pictures for PDF files: a JPEG or a plain PNG goes into a PDF as it is, without
 * being unpacked and packed again.  Everything returned is to free().
 */
#ifndef BSUITE_IMAGE_H
#define BSUITE_IMAGE_H
#include <stdio.h>
#include "deflate.h"
#include "thread.h"

static inline uint32_t im_be4(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline void im_put4(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - i * 8));
}

/* ── PNG files ─────────────────────────────────────────────────────── */
DF_FN void png_row(uint8_t *o, const uint8_t *c, const uint8_t *u, size_t row, size_t bp, uint8_t *t);
DF_FN uint32_t adler_join(uint32_t a, uint32_t b, size_t nb);
DF_FN uint8_t *png_pack(const void *px, int w, int h, int ch, size_t *out);
#ifndef BSUITE_SHARED
#if defined(__GNUC__) && !defined(__clang__)
#define IM_HOT __attribute__((optimize("O3"))) DF_FN         /* loops over bytes: worth vectors */
#else
#define IM_HOT DF_FN
#endif
IM_HOT uint32_t png_cost(const uint8_t *restrict p, size_t n) {
  uint32_t s = 0;
  for (size_t i = 0; i < n; i++) s += p[i] < 128 ? p[i] : 256u - p[i];
  return s;
}
IM_HOT void png_try(uint8_t *restrict o, const uint8_t *restrict c, const uint8_t *restrict u, size_t row, size_t bp, int f) {
  size_t i;
  for (i = 0; i < bp; i++) o[i] = (uint8_t)(c[i] - (f == 2 || f == 4 ? u[i] : f == 3 ? u[i] / 2 : 0));
  if (f == 1) for (; i < row; i++) o[i] = (uint8_t)(c[i] - c[i - bp]);
  else if (f == 2) for (; i < row; i++) o[i] = (uint8_t)(c[i] - u[i]);
  else if (f == 3) for (; i < row; i++) o[i] = (uint8_t)(c[i] - ((c[i - bp] + u[i]) >> 1));
  else for (; i < row; i++) {
      int16_t a = c[i - bp], b = u[i], d = u[i - bp], x = (int16_t)(b - d), y = (int16_t)(a - d), z = (int16_t)(x + y);
      int16_t pa = (int16_t)(x < 0 ? -x : x), pb = (int16_t)(y < 0 ? -y : y), pc = (int16_t)(z < 0 ? -z : z);
      int16_t bc = pb <= pc ? b : d, q = (pa <= pb) & (pa <= pc) ? a : bc;
      o[i] = (uint8_t)(c[i] - q);
    }
}
/* Writes 1 + row bytes: the number of the filter that leaves the smallest numbers, and the row c after it.  u: the row
 * above, zeros for the first one; bp: bytes in a pixel; t: room for a row. */
DF_FN void png_row(uint8_t *o, const uint8_t *c, const uint8_t *u, size_t row, size_t bp, uint8_t *t) {
  uint32_t best = png_cost(c, row), s;
  o[0] = 0;
  memcpy(o + 1, c, row);
  for (int f = 1; f < 5 && best; f++) {
    png_try(t, c, u, row, bp, f);
    if ((s = png_cost(t, row)) < best) {
      best = s;
      o[0] = (uint8_t)f;
      memcpy(o + 1, t, row);
    }
  }
}
DF_FN uint32_t adler_join(uint32_t a, uint32_t b, size_t nb) {   /* of two pieces side by side, the second nb bytes long */
  uint32_t M = 65521, r = (uint32_t)(nb % M), s1 = a & 65535, s2 = (uint32_t)((uint64_t)r * s1 % M);
  s1 += (b & 65535) + M - 1;
  s2 += (a >> 16) + (b >> 16) + M - r;
  return s2 % M << 16 | s1 % M;
}
typedef struct {
  const uint8_t *px;
  size_t row;
  int h, ch, step, n, at, bad;
  struct {
    uint8_t *p;
    size_t n;
    uint32_t adler;
  } *z;
} PngJob;
static void png_work(void *v) {                              /* bands of rows, until none is left */
  PngJob *j = v;
  size_t row = j->row, cap = (row + 1) * (size_t)j->step;
  uint8_t *o = malloc(cap), *t = calloc(2, row), *w = malloc(DF_BOUND(cap)), *q;
  if (!o || !t || !w) __atomic_store_n(&j->bad, 1, __ATOMIC_RELAXED);
  for (int k; !__atomic_load_n(&j->bad, __ATOMIC_RELAXED) && (k = __atomic_fetch_add(&j->at, 1, __ATOMIC_RELAXED)) < j->n; ) {
    int a = k * j->step, b = a + j->step < j->h ? a + j->step : j->h;
    size_t n = (row + 1) * (size_t)(b - a), zn;
    for (int y = a; y < b; y++) {
      const uint8_t *c = j->px + (size_t)y * row;
      png_row(o + (size_t)(y - a) * (row + 1), c, y ? c - row : t + row, row, (size_t)j->ch, t);
    }
    j->z[k].adler = df_adler(1, o, n);
    zn = df_raw(w, o, n, k == j->n - 1);
    if (!(q = malloc(zn))) __atomic_store_n(&j->bad, 1, __ATOMIC_RELAXED);
    else {
      memcpy(q, w, zn);
      j->z[k].p = q;
      j->z[k].n = zn;
    }
  }
  free(o);
  free(t);
  free(w);
}
/* A PNG file of w * h pixels with ch samples of 8 bits (1 gray, 3 RGB, 4 RGBA), or NULL without memory.  The bands do
 * not depend on the number of threads, so the same picture always gives the same file. */
DF_FN uint8_t *png_pack(const void *px, int w, int h, int ch, size_t *out) {
  PngJob j = { px, (size_t)w * (size_t)ch, h, ch, 0, 0, 0, 0, NULL };
  BsThread t[8];
  size_t len = 2, at;
  uint32_t a = 1;
  uint8_t *o = NULL;
  int i, k;
  *out = 0;
  if (w < 1 || h < 1 || j.row > 0x3FFFFFFF) return NULL;
  j.step = (int)((1u << 19) / (j.row + 1)) + 1;
  j.n = (h - 1) / j.step + 1;
  if (j.step > h) j.step = h;
  if (!(j.z = calloc((size_t)j.n, sizeof *j.z))) return NULL;
  k = j.n > 1 ? bs_thread_count() : 0;
  if (k > j.n - 1) k = j.n - 1;
  for (i = 0; i < k; i++) bs_thread_start(&t[i], png_work, &j);
  png_work(&j);
  for (i = 0; i < k; i++) bs_thread_join(&t[i]);
  for (i = 0; i < j.n; i++) len += j.z[i].n;
  len += 4;
  if (!j.bad && len < 0x7FFFFFFF && (o = malloc(len + 57))) {
    memcpy(o, "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
    im_put4(o + 16, (uint32_t)w);
    im_put4(o + 20, (uint32_t)h);
    memcpy(o + 24, ch == 1 ? "\x08\0\0\0" : ch == 3 ? "\x08\2\0\0" : "\x08\6\0\0", 5);
    im_put4(o + 29, df_crc32(0, o + 12, 17));
    im_put4(o + 33, (uint32_t)len);
    memcpy(o + 37, "IDAT\x78\x9C", 6);
    for (i = 0, at = 43; i < j.n; i++) {
      memcpy(o + at, j.z[i].p, j.z[i].n);
      at += j.z[i].n;
      a = adler_join(a, j.z[i].adler, (j.row + 1) * (size_t)(i < j.n - 1 ? j.step : h - i * j.step));
    }
    im_put4(o + at, a);
    im_put4(o + at + 4, df_crc32(0, o + 37, len + 4));
    memcpy(o + at + 8, "\0\0\0\0IEND\xAE\x42\x60\x82", 12);
    *out = at + 20;
  }
  for (i = 0; i < j.n; i++) free(j.z[i].p);
  free(j.z);
  return o;
}
#endif /* BSUITE_SHARED */

/* ── pictures for PDF files ────────────────────────────────────────── */
typedef struct {
  const uint8_t *p;          /* the bytes of the stream */
  size_t n;
  uint8_t *own;              /* to free(), or NULL */
  int comps, icc;            /* 1 gray, 3 RGB; icc: the file has colours of its own, which are not in the stream */
  char dict[240];            /* of the image, without << >>, /Length and /SMask */
} PdfPic;
DF_FN int pdf_pic(const uint8_t *d, size_t n, PdfPic *o);
DF_FN uint8_t *rgba_split(uint8_t *px, size_t n);
#ifndef BSUITE_SHARED
#define PDF_PIC "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/%s"
/* A JPEG, or a PNG of 8 bits without transparency, as a PDF takes it; 0 when the pixels have to be packed. */
DF_FN int pdf_pic(const uint8_t *d, size_t n, PdfPic *o) {
  size_t i, z = 0;
  int w = 0, h = 0, end = 0;
  memset(o, 0, sizeof *o);
  if (n > 4 && d[0] == 0xFF && d[1] == 0xD8) {               /* baseline and progressive */
    for (i = 2; i + 9 < n && d[i] == 0xFF; ) {
      int m = d[i + 1];
      if (m == 0xFF) {
        i++;
        continue;
      }
      if (m >= 0xC0 && m <= 0xC2) {
        if (d[i + 4] != 8 || (d[i + 9] != 1 && d[i + 9] != 3)) return 0;
        h = d[i + 5] << 8 | d[i + 6];
        w = d[i + 7] << 8 | d[i + 8];
        o->comps = d[i + 9];
        break;
      }
      if (m == 0xDA) return 0;
      i += 2 + ((size_t)d[i + 2] << 8 | d[i + 3]);
    }
    if (!w || !h) return 0;
    o->p = d;
    o->n = n;
    snprintf(o->dict, sizeof o->dict, PDF_PIC "/Filter/DCTDecode", w, h, o->comps == 1 ? "DeviceGray" : "DeviceRGB");
    return 1;
  }
  if (n < 57 || memcmp(d, "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16) || d[24] != 8 || (d[25] != 0 && d[25] != 2) || d[26] || d[27] || d[28]) return 0;
  if (d[16] > 0x7F || d[20] > 0x7F || !(w = (int)im_be4(d + 16)) || !(h = (int)im_be4(d + 20))) return 0;
  o->comps = d[25] ? 3 : 1;
  for (i = 8; !end; ) {                                      /* whole, or a reader would have to guess */
    size_t l;
    if (n - i < 12 || (l = im_be4(d + i)) > n - i - 12 || df_crc32(0, d + i + 4, l + 4) != im_be4(d + i + 8 + l)) break;
    if (!memcmp(d + i + 4, "tRNS", 4)) break;
    if (!memcmp(d + i + 4, "iCCP", 4)) o->icc = 1;
    if (!memcmp(d + i + 4, "IEND", 4)) end = 1;
    if (!memcmp(d + i + 4, "IDAT", 4) && l) {
      if (!z) o->p = d + i + 8;                              /* most files have one piece: nothing is copied */
      else {
        if (!o->own) {
          if (!(o->own = malloc(n))) return 0;
          memcpy(o->own, o->p, z);
          o->p = o->own;
        }
        memcpy(o->own + z, d + i + 8, l);
      }
      z += l;
    }
    i += l + 12;
  }
  if (!end || z < 6 || (o->p[0] & 15) != 8 || o->p[1] & 32 || (o->p[0] << 8 | o->p[1]) % 31) {
    free(o->own);
    o->own = NULL;
    return 0;
  }
  o->n = z;
  snprintf(o->dict, sizeof o->dict, PDF_PIC "/Filter/FlateDecode/DecodeParms<</Predictor 15/Colors %d/Columns %d>>", w, h, o->comps == 1 ? "DeviceGray" : "DeviceRGB", o->comps, w);
  return 1;
}
/* RGBA in place to RGB; what was transparent comes back as a mask, NULL when nothing was. */
DF_FN uint8_t *rgba_split(uint8_t *px, size_t n) {
  uint8_t *a = NULL;
  size_t i;
  for (i = 0; i < n && px[i * 4 + 3] == 255; i++) {}
  if (i < n) {
    if (!(a = malloc(n))) abort();
    for (i = 0; i < n; i++) a[i] = px[i * 4 + 3];
  }
  for (i = 1; i < n; i++) {
    px[i * 3] = px[i * 4];
    px[i * 3 + 1] = px[i * 4 + 1];
    px[i * 3 + 2] = px[i * 4 + 2];
  }
  return a;
}
#endif /* BSUITE_SHARED */
#endif
