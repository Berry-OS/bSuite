/*
 * bPre
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * pre.c - the engine of bPre, without any user interface: memory, ZIP, XML, images, fonts, shapes, the deck
 * and its editing, text layout and drawing, PPTX, PDF.  File contents are untrusted: every reader is bounded.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pre.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

/* ════════════════════ memory, strings, formats, images, ZIP and XML ════════════════════ */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_TGA
#define STBI_MAX_DIMENSIONS 16384
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ── memory, strings ───────────────────────────────────────────────── */
void *xrealloc(void *p, size_t n) {
  void *q = realloc(p, n ? n : 1);
  if (!q) {
    fputs("out of memory\n", stderr);
    abort();
  }
  return q;
}
void *xalloc(size_t n) {
  void *p = xrealloc(NULL, n);
  memset(p, 0, n ? n : 1);
  return p;
}
static char *xstrdup(const char *s) {
  return xdup(s, strlen(s) + 1);
}
void *xdup(const void *p, size_t n) {
  return p ? memcpy(xrealloc(NULL, n), p, n) : NULL;
}
void buf_add(Buf *b, const void *p, size_t n) {
  if (b->n + n + 1 > b->cap) {
    b->cap = (b->n + n + 1) * 3 / 2 + 64;
    b->p = xrealloc(b->p, b->cap);
  }
  if (n) memcpy(b->p + b->n, p, n);
  b->n += n;
  b->p[b->n] = 0;
}
void buf_str(Buf *b, const char *s) {
  buf_add(b, s, strlen(s));
}
void buf_u8(Buf *b, uint32_t c) {
  char t[4];
  buf_add(b, t, (size_t)u8_put(t, c));
}
void buf_fmt(Buf *b, const char *f, ...) {
  char t[1024];
  va_list ap;
  int n;
  va_start(ap, f);
  n = vsnprintf(t, sizeof t, f, ap);
  va_end(ap);
  if (n < (int)sizeof t) {
    if (n > 0) buf_add(b, t, (size_t)n);
    return;
  }
  char *q = xalloc((size_t)n + 1);
  va_start(ap, f);
  vsnprintf(q, (size_t)n + 1, f, ap);
  va_end(ap);
  buf_add(b, q, (size_t)n);
  free(q);
}

int u8_get(const char **s) {
  const unsigned char *p = (const unsigned char *)*s;
  int c = p[0], n, i;
  if (!c) return 0;
  if (c < 0x80) {
    *s += 1;
    return c;
  }
  n = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
  if (!n) {
    *s += 1;
    return 0xFFFD;
  }
  c &= 0x3F >> n;
  for (i = 1; i <= n; i++) {
    if ((p[i] & 0xC0) != 0x80) {
      *s += i;
      return 0xFFFD;
    }
    c = c << 6 | (p[i] & 0x3F);
  }
  *s += n + 1;
  return c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) || !c ? 0xFFFD : c;
}
int u8_put(char *o, uint32_t c) {
  if (c < 0x80) {
    o[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    o[0] = (char)(0xC0 | c >> 6);
    o[1] = (char)(0x80 | (c & 63));
    return 2;
  }
  if (c < 0x10000) {
    o[0] = (char)(0xE0 | c >> 12);
    o[1] = (char)(0x80 | (c >> 6 & 63));
    o[2] = (char)(0x80 | (c & 63));
    return 3;
  }
  o[0] = (char)(0xF0 | c >> 18);
  o[1] = (char)(0x80 | (c >> 12 & 63));
  o[2] = (char)(0x80 | (c >> 6 & 63));
  o[3] = (char)(0x80 | (c & 63));
  return 4;
}
int is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
         (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

static uint32_t hash_bytes(const void *p, size_t n) {
  const unsigned char *s = p;
  uint32_t h = 2166136261u;
  while (n--) h = (h ^ *s++) * 16777619u;
  return h;
}

static char **g_str;
static int g_nstr, *g_strh, g_strhc;
int str_id(const char *s) {
  if (!s || !*s) return 0;
  if (!g_nstr) {
    g_str = xalloc(sizeof *g_str * 65536);
    g_str[0] = xstrdup("");
    g_nstr = 1;
    g_strhc = 1 << 17;
    g_strh = xalloc(sizeof(int) * (size_t)g_strhc);
  }
  uint32_t h = hash_bytes(s, strlen(s)) & (uint32_t)(g_strhc - 1);
  for (; g_strh[h]; h = (h + 1) & (uint32_t)(g_strhc - 1)) if (!strcmp(g_str[g_strh[h]], s)) return g_strh[h];
  if (g_nstr >= 65536) return 0;
  g_str[g_nstr] = xstrdup(s);
  g_strh[h] = g_nstr;
  return g_nstr++;
}
const char *str_get(int id) {
  return id > 0 && id < g_nstr ? g_str[id] : "";
}
void buf_esc(Buf *b, const char *s) {
  for (; *s; s++) if (*s == '&') buf_str(b, "&amp;");
    else if (*s == '<') buf_str(b, "&lt;");
    else if (*s == '>') buf_str(b, "&gt;");
    else if (*s == '"') buf_str(b, "&quot;");
    else if ((unsigned char)*s >= 32 || *s == '\t' || *s == '\n') buf_add(b, s, 1);
}
#ifdef _WIN32
static FILE *open_u8(const char *path, const wchar_t *mode) {
  wchar_t w[1200];
  return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1200) ? _wfopen(w, mode) : NULL;
}
#define OPEN(p, m) open_u8(p, L##m)
#else
#define OPEN(p, m) fopen(p, m)
#endif
unsigned char *file_read(const char *path, size_t *n) {
  FILE *f = OPEN(path, "rb");
  long len;
  unsigned char *p = NULL;
  *n = 0;
  if (!f) return NULL;
  if (!fseek(f, 0, SEEK_END) && (len = ftell(f)) >= 0 && len < 0x40000000 && !fseek(f, 0, SEEK_SET)) {
    p = xrealloc(NULL, (size_t)len + 1);
    if (fread(p, 1, (size_t)len, f) != (size_t)len) {
      free(p);
      p = NULL;
    }
    else {
      p[len] = 0;
      *n = (size_t)len;
    }
  }
  fclose(f);
  return p;
}
int file_write(const char *path, const void *p, size_t n) {
  FILE *f = OPEN(path, "wb");
  int ok;
  if (!f) return 0;
  ok = fwrite(p, 1, n, f) == n;
  return !fclose(f) && ok;
}
const char *path_ext(const char *path) {
  const char *b = path, *d = NULL;
  for (; *path; path++) if (*path == '/' || *path == '\\') {
      b = path + 1;
      d = NULL;
    }
    else if (*path == '.' && path > b) d = path + 1;
  return d ? d : "";
}

#define FCHUNK 1024
static Fmt **g_fmt;
static uint32_t g_nfmt, *g_fmth, g_fmthc;
const Fmt *fmt_get(uint32_t id) {
  return &g_fmt[id / FCHUNK][id % FCHUNK];
}
uint32_t fmt_id(const Fmt *f) {
  static Fmt lastf;
  static uint32_t last = 0xFFFFFFFFu;
  if (last != 0xFFFFFFFFu && !memcmp(f, &lastf, sizeof *f)) return last;
  if (g_nfmt * 2 >= g_fmthc) {
    uint32_t i, h, c = g_fmthc ? g_fmthc * 2 : 1024;
    free(g_fmth);
    g_fmth = xalloc(sizeof *g_fmth * c);
    g_fmthc = c;
    for (i = 0; i < g_nfmt; i++) {
      for (h = hash_bytes(fmt_get(i), sizeof *f) & (c - 1); g_fmth[h]; h = (h + 1) & (c - 1)) {} g_fmth[h] = i + 1;
    }
  }
  uint32_t h = hash_bytes(f, sizeof *f) & (g_fmthc - 1);
  for (; g_fmth[h]; h = (h + 1) & (g_fmthc - 1)) if (!memcmp(fmt_get(g_fmth[h] - 1), f, sizeof *f)) goto done;
  if (g_nfmt % FCHUNK == 0) {
    g_fmt = xrealloc(g_fmt, sizeof *g_fmt * (g_nfmt / FCHUNK + 1));
    g_fmt[g_nfmt / FCHUNK] = xalloc(sizeof(Fmt) * FCHUNK);
  }
  g_fmt[g_nfmt / FCHUNK][g_nfmt % FCHUNK] = *f;
  g_fmth[h] = ++g_nfmt;
done:
  lastf = *f;
  last = g_fmth[h] - 1;
  return last;
}
Fmt fmt_none(void) {
  Fmt f;
  memset(&f, 0, sizeof f);
  f.color = f.hilite = C_NONE;
  return f;
}
void fmt_merge(Fmt *d, const Fmt *s, int m) {
  if (m & F_B) d->b = s->b;
  if (m & F_I) d->i = s->i;
  if (m & F_U) d->u = s->u;
  if (m & F_S) d->s = s->s;
  if (m & F_VA) d->va = s->va;
  if (m & F_FONT) {
    d->font = s->font;
    d->ea = s->ea;
  }
  if (m & F_SIZE) d->size = s->size;
  if (m & F_COLOR) d->color = s->color;
  if (m & F_HILITE) d->hilite = s->hilite;
  if (m & F_LINK) d->link = s->link;
}

/* ── colours ───────────────────────────────────────────────────────── */
static float hue(float p, float q, float t) {
  t -= floorf(t);
  return t < 1 / 6.f ? p + (q - p) * 6 * t : t < .5f ? q : t < 2 / 3.f ? p + (q - p) * (2 / 3.f - t) * 6 : p;
}
uint32_t color_rgb(const Theme *t, Color c) {
  if (c == C_NONE) return t->c[TC_DK1];
  if (!IS_TC(c)) return c & 0xFFFFFF;
  int slot = (int)(c >> 24 & 15), mod = (int)(c >> 8 & 0xFFFF), off = (int)(c & 255);
  uint32_t v = t->c[slot < TC_COUNT ? slot : 0];
  if (mod == 100 && !off) return v;
  float r = (float)(v >> 16 & 255) / 255, g = (float)(v >> 8 & 255) / 255, b = (float)(v & 255) / 255, hi = fmaxf(r, fmaxf(g, b)), lo = fminf(r, fminf(g, b)), l = (hi + lo) / 2, d = hi - lo, h = 0, s = 0, p, q;
  if (d > 0) {
    s = l > .5f ? d / (2 - hi - lo) : d / (hi + lo);
    h = hi == r ? (g - b) / d : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    h /= 6;
  }
  l = CLAMP(l * (float)mod / 100 + (float)off / 100, 0, 1);
  q = l < .5f ? l * (1 + s) : l + s - l * s;
  p = 2 * l - q;
  r = hue(p, q, h + 1 / 3.f);
  g = hue(p, q, h);
  b = hue(p, q, h - 1 / 3.f);
  return (uint32_t)(r * 255 + .5f) << 16 | (uint32_t)(g * 255 + .5f) << 8 | (uint32_t)(b * 255 + .5f);
}

/* ── images ────────────────────────────────────────────────────────── */
static Image **g_img;
static int g_nimg;
int image_add(const unsigned char *data, size_t n) {
  int i, w, h, c;
  Image *m;
  if (n < 8 || n > 0x7FFFFFF0 || !stbi_info_from_memory(data, (int)n, &w, &h, &c) || w < 1 || h < 1 || (double)w * h > 60e6) return 0;
  for (i = 0; i < g_nimg; i++) if (g_img[i]->n == n && !memcmp(g_img[i]->data, data, n)) return i + 1;
  m = xalloc(sizeof *m);
  m->data = xdup(data, n);
  m->n = n;
  m->w = w;
  m->h = h;
  strcpy(m->ext, data[0] == 0xFF ? "jpg" : data[0] == 'G' ? "gif" : data[0] == 'B' ? "bmp" : "png");
  g_img = xrealloc(g_img, sizeof *g_img * (size_t)(g_nimg + 1));
  g_img[g_nimg++] = m;
  return g_nimg;
}
Image *image_get(int id) {
  return id > 0 && id <= g_nimg ? g_img[id - 1] : NULL;
}
Image *image_ready(int id) {
  Image *m = image_get(id);
  int w, h, c, x, y, k;
  size_t i, n;
  uint8_t *p;
  if (!m) return NULL;
  if (m->nmip) return m->mip[0].px ? m : NULL;
  m->nmip = 1;
  p = stbi_load_from_memory(m->data, (int)m->n, &w, &h, &c, 4);
  if (!p) return NULL;
  for (i = 0, n = (size_t)w * (size_t)h; i < n; i++) {
    unsigned a = p[i * 4 + 3];
    if (a < 255) for (k = 0; k < 3; k++) p[i * 4 + k] = (uint8_t)((p[i * 4 + k] * a + 127) / 255);
  }
  m->mip[0] = (Mip) {
    p, w, h
  };
  while (m->nmip < 16 && (w > 1 || h > 1)) {                                  /* halves, for smooth reduction */
    int W = MAX(w / 2, 1), H = MAX(h / 2, 1);
    uint8_t *s = m->mip[m->nmip - 1].px, *q = xrealloc(NULL, (size_t)W * (size_t)H * 4);
    for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
        int x0 = MIN(x * 2, w - 1), x1 = MIN(x0 + 1, w - 1), y0 = MIN(y * 2, h - 1), y1 = MIN(y0 + 1, h - 1);
        for (k = 0; k < 4; k++) q[((size_t)y * (size_t)W + (size_t)x) * 4 + (size_t)k] = (uint8_t)((s[((size_t)y0 * (size_t)w + (size_t)x0) * 4 + (size_t)k] + s[((size_t)y0 * (size_t)w + (size_t)x1) * 4 + (size_t)k] + s[((size_t)y1 * (size_t)w + (size_t)x0) * 4 + (size_t)k] + s[((size_t)y1 * (size_t)w + (size_t)x1) * 4 + (size_t)k] + 2) / 4);
      }
    m->mip[m->nmip++] = (Mip) {
      q, W, H
    };
    w = W;
    h = H;
  }
  return m;
}
static void to_buf(void *u, void *p, int n) {
  buf_add(u, p, (size_t)n);
}
int png_encode(const uint8_t *rgba, int w, int h, Buf *out) {
  return stbi_write_png_to_func(to_buf, out, w, h, 4, rgba, w * 4);
}
int zlib_pack(const void *p, size_t n, Buf *out) {
  int len = 0;
  unsigned char *z;
  if (n > 0x7FFFFFF0) return 0;
  z = stbi_zlib_compress((unsigned char *)(uintptr_t)p, (int)n, &len, 6);
  if (!z) return 0;
  buf_add(out, z, (size_t)len);
  free(z);
  return 1;
}

/* ── ZIP ───────────────────────────────────────────────────────────── */
static unsigned rd16(const unsigned char *p) {
  return p[0] | (unsigned)p[1] << 8;
}
static uint32_t rd32(const unsigned char *p) {
  return rd16(p) | (uint32_t)rd16(p + 2) << 16;
}
unsigned char *zip_get(const Zip *z, const char *name, size_t *out) {
  size_t e, cd, nl = strlen(name);
  int i, n;
  *out = 0;
  if (z->n < 22) return NULL;
  for (e = z->n - 22; rd32(z->p + e) != 0x06054b50; e--) if (!e || z->n - e > 66000) return NULL;
  n = (int)rd16(z->p + e + 10);
  cd = rd32(z->p + e + 16);
  for (i = 0; i < n && cd + 46 <= z->n && rd32(z->p + cd) == 0x02014b50; i++) {
    const unsigned char *h = z->p + cd;
    size_t fl = rd16(h + 28), cs = rd32(h + 20), us = rd32(h + 24), lo = rd32(h + 42);
    if (cd + 46 + fl > z->n) return NULL;
    if (fl == nl && !memcmp(h + 46, name, nl)) {
      unsigned method = rd16(h + 10);
      size_t off;
      unsigned char *d;
      int len = 0;
      if (lo + 30 > z->n || us > 400u << 20) return NULL;
      off = lo + 30 + rd16(z->p + lo + 26) + rd16(z->p + lo + 28);
      if (off > z->n || cs > z->n - off) return NULL;
      if (method == 0) {
        d = xrealloc(NULL, cs + 1);
        memcpy(d, z->p + off, cs);
        d[cs] = 0;
        *out = cs;
        return d;
      }
      if (method != 8 || cs > 0x7FFFFFFF) return NULL;
      d = xrealloc(NULL, us + 1);                                       /* the declared size is the limit */
      len = stbi_zlib_decode_noheader_buffer((char *)d, (int)us, (const char *)z->p + off, (int)cs);
      if (len < 0) {
        free(d);
        return NULL;
      }
      d[len] = 0;
      *out = (size_t)len;
      return d;
    }
    cd += 46 + fl + rd16(h + 30) + rd16(h + 32);
  }
  return NULL;
}
int zip_store;                                                               /* tests: leave the parts uncompressed */
static uint32_t crc32b(const unsigned char *p, size_t n) {
  static uint32_t t[256];
  uint32_t c = ~0u;
  int i, k;
  if (!t[1]) for (i = 0; i < 256; i++) {
      uint32_t v = (uint32_t)i;
      for (k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
      t[i] = v;
    }
  while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
static void w16(Buf *b, unsigned v) {
  unsigned char t[2] = { (unsigned char)v, (unsigned char)(v >> 8) };
  buf_add(b, t, 2);
}
static void w32(Buf *b, uint32_t v) {
  w16(b, v & 0xFFFF);
  w16(b, v >> 16);
}
void zip_add(ZipW *z, const char *name, const void *p, size_t n, int pack) {
  Buf c = {0};
  uint32_t crc = crc32b(p, n), at = (uint32_t)z->out.n;
  const char *d = p;
  size_t dn = n;
  int m = 0, i;
  if (pack && !zip_store && n && zlib_pack(p, n, &c) && c.n > 6 && c.n - 6 < n) {
    d = c.p + 2;  /* without the zlib wrapper */
    dn = c.n - 6;
    m = 8;
  }
  for (i = 0; i < 2; i++) {
    Buf *b = i ? &z->cd : &z->out;
    w32(b, i ? 0x02014b50 : 0x04034b50);
    if (i) w16(b, 20);
    w16(b, 20);
    w16(b, 0x800);
    w16(b, (unsigned)m);
    w16(b, 0);
    w16(b, 0x5a21);
    w32(b, crc);
    w32(b, (uint32_t)dn);
    w32(b, (uint32_t)n);
    w16(b, (unsigned)strlen(name));
    w16(b, 0);
    if (i) {
      w16(b, 0);
      w16(b, 0);
      w16(b, 0);
      w32(b, 0);
      w32(b, at);
    }
    buf_str(b, name);
    if (!i) buf_add(b, d, dn);
  }
  z->n++;
  free(c.p);
}
void zip_end(ZipW *z, Buf *out) {
  uint32_t at = (uint32_t)z->out.n;
  buf_add(&z->out, z->cd.p, z->cd.n);
  w32(&z->out, 0x06054b50);
  w16(&z->out, 0);
  w16(&z->out, 0);
  w16(&z->out, (unsigned)z->n);
  w16(&z->out, (unsigned)z->n);
  w32(&z->out, (uint32_t)z->cd.n);
  w32(&z->out, at);
  w16(&z->out, 0);
  buf_add(out, z->out.p, z->out.n);
  free(z->out.p);
  free(z->cd.p);
}

/* ── XML ───────────────────────────────────────────────────────────── */
#define XCHUNK 65536
typedef struct Mem {
  struct Mem *next;
  size_t n, cap;
  char d[];
} Mem;
static void *mget(Xml *x, size_t n) {
  Mem *m = x->mem;
  void *p;
  n = (n + 7) & ~(size_t)7;
  if (!m || m->n + n > m->cap) {
    size_t c = n > XCHUNK ? n : XCHUNK;
    Mem *q = xalloc(sizeof *q + c);
    q->cap = c;
    q->next = m;
    x->mem = m = q;
  }
  p = m->d + m->n;
  m->n += n;
  return p;
}
static char *xtext(Xml *x, const char *s, const char *e, int raw) {             /* entities decoded */
  static const struct {
    const char *n;
    char c;
  } T[] = { {"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''} };
  char *o = mget(x, (size_t)(e - s) + 1), *q = o;
  size_t i;
  while (s < e) {
    if (*s != '&' || raw) {
      if (*s) *q++ = *s;
      s++;
      continue;
    }
    const char *z = memchr(s, ';', (size_t)MIN(e - s, 12));
    if (!z) {
      *q++ = *s++;
      continue;
    }
    if (s[1] == '#') {
      long c = s[2] == 'x' ? strtol(s + 3, NULL, 16) : strtol(s + 2, NULL, 10);
      if (c > 0 && c < 0x110000 && (c < 0xD800 || c > 0xDFFF)) {
        char t[4];
        int n = u8_put(t, (uint32_t)c);
        if (n <= z - s + 1) {
          memcpy(q, t, (size_t)n);
          q += n;
        }
      }
      s = z + 1;
      continue;
    }
    for (i = 0; i < sizeof T / sizeof *T; i++) if ((size_t)(z - s) == strlen(T[i].n) && !memcmp(s + 1, T[i].n, strlen(T[i].n))) break;
    if (i < sizeof T / sizeof *T) {
      *q++ = T[i].c;
      s = z + 1;
    }
    else *q++ = *s++;
  }
  *q = 0;
  return o;
}
#define XDEPTH 200
Xml *xml_parse(const char *p, size_t len) {
  Xml *x = xalloc(sizeof *x);
  const char *e = p + len;
  Node *st[XDEPTH];
  int sp = 0, deep = 0;
  x->root = mget(x, sizeof(Node));
  x->root->name = x->root->text = "";
  st[0] = x->root;
  while (p < e) {
    const char *s = p;
    if (*p != '<') {
      while (p < e && *p != '<') p++;
      if (!deep && sp && !st[sp]->kid) {
        char *t = xtext(x, s, p, 0);
        if (*st[sp]->text) {
          size_t a = strlen(st[sp]->text), b = strlen(t);
          char *u = mget(x, a + b + 1);
          memcpy(u, st[sp]->text, a);
          memcpy(u + a, t, b + 1);
          t = u;
        }
        st[sp]->text = t;
      }
      continue;
    }
    if (e - p >= 4 && !memcmp(p, "<!--", 4)) {
      p += 4;
      while (p < e && !(e - p >= 3 && !memcmp(p, "-->", 3))) p++;
      p = e - p >= 3 ? p + 3 : e;
      continue;
    }
    if (e - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
      s = p += 9;
      while (p < e && !(e - p >= 3 && !memcmp(p, "]]>", 3))) p++;
      if (!deep && sp) st[sp]->text = xtext(x, s, p, 1);
      p = e - p >= 3 ? p + 3 : e;
      continue;
    }
    if (e - p >= 2 && p[1] == '/') {
      while (p < e && *p != '>') p++;
      if (p < e) p++;
      if (deep) deep--;
      else if (sp) sp--;
      continue;
    }
    if (e - p >= 2 && (p[1] == '?' || p[1] == '!')) {
      while (p < e && *p != '>') p++;
      if (p < e) p++;
      continue;
    }
    const char *k = ++p;
    Attr at[64];
    int na = 0, empty = 0;
    while (p < e && *p != '>' && *p != '/' && (unsigned char)*p > ' ') {
      if (*p == ':') k = p + 1;
      p++;
    }
    const char *ke = p;
    while (p < e && *p != '>') {
      if (*p == '/') {
        empty = 1;
        p++;
        continue;
      }
      if ((unsigned char)*p <= ' ') {
        p++;
        continue;
      }
      const char *a = p, *ae;
      empty = 0;
      while (p < e && *p != '=' && *p != '>' && (unsigned char)*p > ' ') p++;
      ae = p;
      while (p < e && *p != '"' && *p != '\'' && *p != '>') p++;
      if (p >= e || *p == '>') break;
      char q = *p++;
      const char *v = p;
      while (p < e && *p != q) p++;
      if (na < 64) {
        at[na].k = xtext(x, a, ae, 1);
        at[na++].v = xtext(x, v, p, 0);
      }
      if (p < e) p++;
    }
    if (p < e) p++;
    if (deep || sp + 1 >= XDEPTH) {
      if (!empty) deep++;
      continue;
    }
    Node *n = mget(x, sizeof *n), *u = st[sp];
    n->name = xtext(x, k, ke, 1);
    n->text = "";
    n->na = na;
    if (na) {
      n->a = mget(x, sizeof *at * (size_t)na);
      memcpy(n->a, at, sizeof *at * (size_t)na);
    }
    if (u->last) u->last->next = n;
    else u->kid = n;
    u->last = n;
    if (!empty) st[++sp] = n;
  }
  return x;
}
void xml_free(Xml *x) {
  if (x) {
    Mem *m = x->mem, *q;
    for (; m; m = q) {
      q = m->next;
      free(m);
    }
    free(x);
  }
}
const Node *xn(const Node *n, const char *path) {
  while (n && *path) {
    size_t k = strcspn(path, "/");
    const Node *c;
    for (c = n->kid; c; c = c->next) if (!strncmp(c->name, path, k) && !c->name[k]) break;
    n = c;
    path += k + (path[k] == '/');
  }
  return n;
}
const char *xa(const Node *n, const char *key) {
  int i;
  if (n) for (i = 0; i < n->na; i++) if (!strcmp(n->a[i].k, key)) return n->a[i].v;
  return "";
}
double xf(const Node *n, const char *key, double def) {
  const char *s = xa(n, key);
  char *e;
  double v = strtod(s, &e);
  return e == s || !isfinite(v) ? def : CLAMP(v, -1e12, 1e12);
}
int xb(const Node *n, const char *key, int def) {
  const char *s = xa(n, key);
  return *s ? *s == '1' || *s == 't' || !strcmp(s, "on") : def;
}

/* ════════════════════ fonts ════════════════════ */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ── font files ────────────────────────────────────────────────────── */
struct Face {
  stbtt_fontinfo f;
  int id, ok, idx;
  float em, asc, height;
  char *key;
};
unsigned char *(*font_resource)(const char *, size_t *);
unsigned char *(*font_role)(int, size_t *);

/* Candidates by file name, best first; "name#n" picks a face of a collection. */
#define SANS_R "Arial.ttf|LiberationSans-Regular.ttf|Arimo-Regular.ttf|DejaVuSans.ttf|NotoSans-Regular.ttf|Roboto-Regular.ttf|Inter-Regular.ttf"
#define SANS_B "Arial Bold.ttf|arialbd.ttf|LiberationSans-Bold.ttf|Arimo-Bold.ttf|DejaVuSans-Bold.ttf|NotoSans-Bold.ttf|Roboto-Bold.ttf"
#define SANS_I "Arial Italic.ttf|ariali.ttf|LiberationSans-Italic.ttf|DejaVuSans-Oblique.ttf|Roboto-Italic.ttf"
#define SANS_BI "Arial Bold Italic.ttf|arialbi.ttf|LiberationSans-BoldItalic.ttf|DejaVuSans-BoldOblique.ttf|Roboto-BoldItalic.ttf"
#define SERIF_R "Times New Roman.ttf|times.ttf|LiberationSerif-Regular.ttf|Tinos-Regular.ttf|DejaVuSerif.ttf|NotoSerif-Regular.ttf|BIZUDPMincho-Regular.ttf"
#define SERIF_B "Times New Roman Bold.ttf|timesbd.ttf|LiberationSerif-Bold.ttf|DejaVuSerif-Bold.ttf|NotoSerif-Bold.ttf"
#define SERIF_I "Times New Roman Italic.ttf|timesi.ttf|LiberationSerif-Italic.ttf|DejaVuSerif-Italic.ttf|NotoSerif-Italic.ttf"
#define SERIF_BI "Times New Roman Bold Italic.ttf|timesbi.ttf|LiberationSerif-BoldItalic.ttf|DejaVuSerif-BoldItalic.ttf|NotoSerif-BoldItalic.ttf"
#define MONO_R "Courier New.ttf|cour.ttf|LiberationMono-Regular.ttf|DejaVuSansMono.ttf|DroidSansMono.ttf|FiraCode-Regular.ttf|CJK-Regular.ttf"
#define MONO_B "Courier New Bold.ttf|courbd.ttf|LiberationMono-Bold.ttf|DejaVuSansMono-Bold.ttf|FiraCode-Bold.ttf"
#define MONO_I "Courier New Italic.ttf|couri.ttf|LiberationMono-Italic.ttf|DejaVuSansMono-Oblique.ttf"
#define MONO_BI "Courier New Bold Italic.ttf|courbi.ttf|LiberationMono-BoldItalic.ttf|DejaVuSansMono-BoldOblique.ttf"
#define GOTHIC_R "ヒラギノ角ゴシック W3.ttc|YuGothM.ttc|YuGothR.ttc|meiryo.ttc|msgothic.ttc|NotoSansCJK-Regular.ttc|NotoSansCJKjp-Regular.otf|NotoSansJP-Regular.ttf|NotoSansJP-Regular.otf|ipaexg.ttf|ipagp.ttf|TakaoPGothic.ttf|VL-PGothic-Regular.ttf|DroidSansFallbackFull.ttf|DroidSansFallback.ttf|CJK-Regular.ttf"
#define GOTHIC_B "ヒラギノ角ゴシック W6.ttc|YuGothB.ttc|meiryob.ttc|NotoSansCJK-Bold.ttc|NotoSansCJKjp-Bold.otf|NotoSansJP-Bold.ttf"
#define MINCHO_R "ヒラギノ明朝 ProN.ttc|yumin.ttf|msmincho.ttc|NotoSerifCJK-Regular.ttc|NotoSerifCJKjp-Regular.otf|NotoSerifJP-Regular.ttf|NotoSerifJP-Regular.otf|ipaexm.ttf|ipamp.ttf|TakaoPMincho.ttf|BIZUDPMincho-Regular.ttf"
#define MINCHO_B "ヒラギノ明朝 ProN.ttc#2|yumindb.ttf|NotoSerifCJK-Bold.ttc|NotoSerifCJKjp-Bold.otf|NotoSerifJP-Bold.ttf"
enum { G_SANS, G_SERIF, G_MONO, G_GOTHIC, G_MINCHO, G_SYMBOL, G_COUNT };
static const char *const generic[G_COUNT][4] = { {SANS_R, SANS_B, SANS_I, SANS_BI}, {SERIF_R, SERIF_B, SERIF_I, SERIF_BI}, {MONO_R, MONO_B, MONO_I, MONO_BI},
  {GOTHIC_R, GOTHIC_B, "", ""}, {MINCHO_R, MINCHO_B, "", ""}, {"Arial Unicode.ttf|seguisym.ttf|Apple Symbols.ttf|DejaVuSans.ttf|NotoSansSymbols2-Regular.ttf|NotoSansSymbols-Regular-Subsetted.ttf", "", "", ""}
};
static const struct {
  const char *name;
  int g;
  const char *f[4];
} FONTS[] = {
  {"游明朝|Yu Mincho|YuMincho", G_MINCHO, {"yumin.ttf|YuMincho.ttc", "yumindb.ttf", "", ""}},
  {"游ゴシック|Yu Gothic|YuGothic|游ゴシック Light", G_GOTHIC, {"YuGothM.ttc|YuGothR.ttc|YuGothic-Medium.otf", "YuGothB.ttc|YuGothic-Bold.otf", "", ""}},
  {"ＭＳ 明朝|MS Mincho|ＭＳ Ｐ明朝|MS PMincho", G_MINCHO, {"msmincho.ttc", "", "", ""}},
  {"ＭＳ ゴシック|MS Gothic|ＭＳ Ｐゴシック|MS PGothic", G_GOTHIC, {"msgothic.ttc", "", "", ""}},
  {"メイリオ|Meiryo|Meiryo UI", G_GOTHIC, {"meiryo.ttc", "meiryob.ttc", "", ""}},
  {"Arial|Helvetica", G_SANS, {SANS_R, SANS_B, SANS_I, SANS_BI}},
  {"Calibri", G_SANS, {"calibri.ttf|Carlito-Regular.ttf", "calibrib.ttf|Carlito-Bold.ttf", "calibrii.ttf|Carlito-Italic.ttf", "calibriz.ttf|Carlito-BoldItalic.ttf"}},
  {"Verdana", G_SANS, {"Verdana.ttf", "Verdana Bold.ttf|verdanab.ttf", "Verdana Italic.ttf|verdanai.ttf", "Verdana Bold Italic.ttf|verdanaz.ttf"}},
  {"Times New Roman|Times", G_SERIF, {SERIF_R, SERIF_B, SERIF_I, SERIF_BI}},
  {"Georgia", G_SERIF, {"Georgia.ttf", "Georgia Bold.ttf|georgiab.ttf", "Georgia Italic.ttf|georgiai.ttf", "Georgia Bold Italic.ttf|georgiaz.ttf"}},
  {"Courier New|Courier", G_MONO, {MONO_R, MONO_B, MONO_I, MONO_BI}},
};
const char *const font_list[] = { "游明朝", "游ゴシック", "ＭＳ 明朝", "ＭＳ ゴシック", "メイリオ", "Arial", "Calibri", "Verdana", "Times New Roman", "Georgia", "Courier New", NULL };
#ifndef _WIN32
static char **g_ff;
static int g_nff = -1;            /* every font file found below the font directories */
#endif
#ifndef _WIN32
static void scan(const char *dir, int depth) {
  DIR *h = opendir(dir);
  struct dirent *e;
  char p[1024];
  if (!h) return;
  while ((e = readdir(h)) && g_nff < 20000) {
    const char *x = strrchr(e->d_name, '.');
    if (e->d_name[0] == '.') continue;
    if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
    if (x && (!strcmp(x, ".ttf") || !strcmp(x, ".ttc") || !strcmp(x, ".otf") || !strcmp(x, ".TTF") || !strcmp(x, ".TTC"))) {
      if (g_nff % 256 == 0) g_ff = xrealloc(g_ff, sizeof *g_ff * (size_t)(g_nff + 256));
      g_ff[g_nff] = xrealloc(NULL, strlen(p) + 1);
      strcpy(g_ff[g_nff++], p);
    } else if (depth > 0) scan(p, depth - 1);
  }
  closedir(h);
}
#endif
static int same_name(const char *a, const char *b) {
  for (; *a && *b; a++, b++) {
    int x = *a | (*a >= 'A' && *a <= 'Z' ? 32 : 0), y = *b | (*b >= 'A' && *b <= 'Z' ? 32 : 0);
    if (x != y) return 0;
  }
  return *a == *b;
}
static unsigned char *load_named(const char *name, size_t *n) {
  char p[1024];
  unsigned char *d;
#ifdef _WIN32
  const char *w = getenv("WINDIR"), *l = getenv("LOCALAPPDATA");
  snprintf(p, sizeof p, "%s\\Fonts\\%s", w ? w : "C:\\Windows", name);
  if ((d = file_read(p, n))) return d;
  if (l) {
    snprintf(p, sizeof p, "%s\\Microsoft\\Windows\\Fonts\\%s", l, name);
    if ((d = file_read(p, n))) return d;
  }
#else
  static const char *const dirs[] = { "/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts", "/system/fonts", NULL };
  int i;
  for (i = 0; dirs[i]; i++) {
    snprintf(p, sizeof p, "%s/%s", dirs[i], name);
    if ((d = file_read(p, n))) return d;
  }
  if (g_nff < 0) {
    const char *home = getenv("HOME");
    g_nff = 0;
    scan("/usr/share/fonts", 6);
    scan("/usr/local/share/fonts", 6);
    if (home) {
      snprintf(p, sizeof p, "%s/.local/share/fonts", home);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/.fonts", home);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/Library/Fonts", home);
      scan(p, 2);
    }
  }
  for (i = 0; i < g_nff; i++) {
    const char *b = strrchr(g_ff[i], '/');
    if (same_name(b + 1, name) && (d = file_read(g_ff[i], n))) return d;
  }
#endif
  if (font_resource) {
    snprintf(p, sizeof p, "fonts/%s", name);
    if ((d = font_resource(p, n))) return d;
  }
  return NULL;
}

static Face **g_face;
static int g_nface;
static Face *face_from(const char *key, unsigned char *data, int index) {
  Face *f = xalloc(sizeof *f);
  int a, d, g, off;
  f->key = xrealloc(NULL, strlen(key) + 1);
  strcpy(f->key, key);
  f->id = g_nface;
  f->idx = index;
  if (data) {
    off = stbtt_GetFontOffsetForIndex(data, index);
    if (off < 0) off = stbtt_GetFontOffsetForIndex(data, 0);
    if (off >= 0 && stbtt_InitFont(&f->f, data, off)) {
      f->ok = 1;
      f->em = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
      stbtt_GetFontVMetrics(&f->f, &a, &d, &g);
      /* Fonts disagree wildly about line gaps; keep the pitch in the range printed text uses. */
      float h = (float)(a - d + g) * f->em, box = (float)(a - d) * f->em;
      h = h < 1.17f ? 1.17f : h > 1.42f ? 1.42f : h;
      f->height = h;
      f->asc = (float)a * f->em + (h - box) / 2;
    } else free(data);
  }
  g_face = xrealloc(g_face, sizeof *g_face * (size_t)(g_nface + 1));
  return g_face[g_nface++] = f;
}
static Face *face_named(const char *spec) {
  char key[256], *h;
  int i, idx = 0;
  size_t n;
  snprintf(key, sizeof key, "%s", spec);
  for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, key)) return g_face[i];
  if ((h = strrchr(key, '#'))) {
    idx = atoi(h + 1);
    *h = 0;
  }
  unsigned char *d = load_named(key, &n);
  if (h) *h = '#';
  return face_from(key, d, idx);
}
static Face *face_first(const char *list) {
  char one[256];
  const char *e;
  for (; *list; list = *e ? e + 1 : e) {
    size_t n;
    if (!(e = strchr(list, '|'))) e = list + strlen(list);
    n = (size_t)(e - list);
    if (n >= sizeof one) continue;
    memcpy(one, list, n);
    one[n] = 0;
    Face *f = face_named(one);
    if (f->ok) return f;
  }
  return NULL;
}
static Face *face_role(int role) {
  char key[32];
  int i;
  size_t n = 0;
  snprintf(key, sizeof key, "role:%d", role);
  for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, key)) return g_face[i]->ok ? g_face[i] : NULL;
  if (!font_role) return NULL;
  Face *f = face_from(key, font_role(role, &n), 0);
  return f->ok ? f : NULL;
}
int face_id(const Face *f) {
  return f->id;
}

/* ── font families ─────────────────────────────────────────────────── */
typedef struct {
  Face *f;
  uint8_t sb, si;
} Slot;
typedef struct {
  uint32_t cp;
  GRef g;
} GHash;
typedef struct {
  int font, b, i, n;
  Slot s[8];
  GHash *h;
  int hc, hn;
} Fam;
static Fam **g_fam;
static int g_nfam;

static int in_list(const char *list, const char *name) {
  size_t n = strlen(name), k;
  for (;; list += k + 1) {
    const char *e = strchr(list, '|');
    k = e ? (size_t)(e - list) : strlen(list);
    if (k == n && !strncmp(list, name, n)) return 1;
    if (!e) return 0;
  }
}
static int guess(const char *s) {
  static const char *const serif[] = { "明朝", "Mincho", "Serif", "Times", "Georgia", "Cambria", "Century", "Garamond", "Roman", "Palatino", "Book", "教科書", NULL };
  static const char *const mono[] = { "Courier", "Consol", "Mono", "Menlo", "Code", "Monaco", NULL };
  static const char *const jp[] = { "ゴシック", "Gothic", "メイリオ", "Meiryo", "角ゴ", "Sans CJK", "Sans JP", "BIZ", NULL };
  int i, g = G_SANS;
  for (i = 0; jp[i]; i++) if (strstr(s, jp[i])) g = G_GOTHIC;
  for (i = 0; mono[i]; i++) if (strstr(s, mono[i])) g = G_MONO;
  for (i = 0; serif[i]; i++) if (strstr(s, serif[i]) && !strstr(s, "Sans")) g = (unsigned char)s[0] >= 0x80 || strstr(s, "Mincho") ? G_MINCHO : G_SERIF;
  return g;
}

static void slot(Fam *m, Face *f, int b, int i) {
  int k;
  if (!f || m->n >= 8) return;
  for (k = 0; k < m->n; k++) if (m->s[k].f == f) return;
  m->s[m->n].f = f;
  m->s[m->n].sb = (uint8_t)b;
  m->s[m->n].si = (uint8_t)i;
  m->n++;
}
static void slot_styles(Fam *m, const char *const f[4], int b, int i) {
  Face *x;
  if (b && i && (x = face_first(f[3]))) {
    slot(m, x, 0, 0);
    return;
  }
  if (b && (x = face_first(f[1]))) {
    slot(m, x, 0, i);
    return;
  }
  if (i && (x = face_first(f[2]))) {
    slot(m, x, b, 0);
    return;
  }
  slot(m, face_first(f[0]), b, i);
}
static Fam *family(int font, int b, int i) {
  static Fam *last;
  int k, g = -1;
  const char *name = str_get(font);
  if (last && last->font == font && last->b == b && last->i == i) return last;
  for (k = 0; k < g_nfam; k++) if (g_fam[k]->font == font && g_fam[k]->b == b && g_fam[k]->i == i) return last = g_fam[k];
  Fam *m = xalloc(sizeof *m);
  m->font = font;
  m->b = b;
  m->i = i;
  g_fam = xrealloc(g_fam, sizeof *g_fam * (size_t)(g_nfam + 1));
  g_fam[g_nfam++] = m;
  for (k = 0; k < (int)(sizeof FONTS / sizeof *FONTS); k++) if (in_list(FONTS[k].name, name)) {
      g = FONTS[k].g;
      slot_styles(m, FONTS[k].f, b, i);
      break;
    }
  if (g < 0) {                                       /* some other installed font: try its name as the file name */
    char f[4][200];
    const char *q[4];
    static const char *const suf[4] = { "", " Bold", " Italic", " Bold Italic" };
    g = guess(name);
    for (k = 0; k < 4; k++) {
      snprintf(f[k], sizeof f[k], "%.60s%s.ttf|%.60s%s.otf|%.60s%s.ttc", name, suf[k], name, suf[k], name, suf[k]);
      q[k] = f[k];
    }
    if (*name && !strpbrk(name, "/\\|#")) slot_styles(m, q, b, i);
  }
  slot_styles(m, generic[g], b, i);
  if (g == G_SANS || g == G_MONO) slot_styles(m, generic[G_GOTHIC], b, i);
  if (g == G_SERIF) slot_styles(m, generic[G_MINCHO], b, i);
  if (g == G_MINCHO || g == G_SERIF) slot_styles(m, generic[G_GOTHIC], b, i);
  if (m->n < 2 || g >= G_GOTHIC) slot_styles(m, generic[G_SANS], b, i);
  slot(m, face_role(2), b, i);                       /* LUNA_FONT_CJK, then the regular UI face */
  slot(m, face_first(generic[G_SYMBOL][0]), 0, i);
  if (!m->n) slot(m, face_role(0), b, i);
  if (!m->n) slot(m, face_first("Inter-Regular.ttf|FiraCode-Regular.ttf"), b, i);
  return last = m;
}
GRef font_glyph(int font, int b, int i, uint32_t cp) {
  Fam *m = family(font, b, i);
  uint32_t h;
  int k, g = 0, adv, lsb;
  GRef r;
  if (cp == 0xA0 || cp == 0x2007 || cp == 0x202F) cp = ' ';
  if (cp == 0x2011) cp = '-';
  if (m->hn * 2 >= m->hc) {
    GHash *o = m->h;
    int oc = m->hc;
    m->hc = oc ? oc * 2 : 512;
    m->h = xalloc(sizeof *m->h * (size_t)m->hc);
    for (k = 0; k < oc; k++) if (o[k].cp) {
        for (h = o[k].cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) {} m->h[h] = o[k];
      }
    free(o);
  }
  for (h = cp * 2654435761u & (uint32_t)(m->hc - 1); m->h[h].cp; h = (h + 1) & (uint32_t)(m->hc - 1)) if (m->h[h].cp == cp) return m->h[h].g;
  memset(&r, 0, sizeof r);
  for (k = 0; k < m->n; k++) if ((g = stbtt_FindGlyphIndex(&m->s[k].f->f, (int)cp))) break;
  if (k == m->n) k = 0;
  if (m->n) {
    r.face = m->s[k].f;
    r.glyph = g;
    r.sb = m->s[k].sb;
    r.si = m->s[k].si;
    stbtt_GetGlyphHMetrics(&r.face->f, g, &adv, &lsb);
    r.adv = (float)adv * r.face->em;
  } else r.adv = is_cjk(cp) ? 1.f : .5f;
  if (cp) {
    m->h[h].cp = cp;
    m->h[h].g = r;
    m->hn++;
  }
  return r;
}
void font_metrics(int font, int b, int i, float *asc, float *height) {
  Fam *m = family(font, b, i);
  if (m->n) {
    *asc = m->s[0].f->asc;
    *height = m->s[0].f->height;
  }
  else {
    *asc = .95f;
    *height = 1.25f;
  }
}
float text_width(const char *s, int font, int b, float pt) {
  float w = 0;
  int c;
  while ((c = u8_get(&s))) w += font_glyph(font, b, 0, (uint32_t)c).adv;
  return w * pt;
}

/* ── outlines ──────────────────────────────────────────────────────── */
typedef struct {
  int glyph;
  uint8_t used, si;
  Path p;
} GP;                       /* si: 1 slanted, 2 emboldened */
static void embolden(Path *p, float w) {                /* the stroke must wind like the outline, or they would cancel out */
  Path s = {0};
  float a = 0, *q;
  int i, k, n, j;
  path_stroke(p, w, 0, &s);
  for (i = k = n = 0; i < p->n; i++) {
    if (p->op[i] == 'M') n = k;
    else if (p->op[i] == 'Z') {
      for (j = n; j < k; j++) {
        int e = j + 1 < k ? j + 1 : n;
        a += p->p[j * 2] * p->p[e * 2 + 1] - p->p[e * 2] * p->p[j * 2 + 1];
      }
    }
    k += p->op[i] == 'C' ? 3 : p->op[i] != 'Z';
  }
  for (i = k = n = 0; a < 0 && i < s.n; i++) {
    if (s.op[i] == 'M') n = k;
    else if (s.op[i] == 'Z') for (j = 0, q = s.p; j < (k - n) / 2; j++) {
        float x = q[(n + j) * 2], y = q[(n + j) * 2 + 1];
        int e = k - 1 - j;
        q[(n + j) * 2] = q[e * 2];
        q[(n + j) * 2 + 1] = q[e * 2 + 1];
        q[e * 2] = x;
        q[e * 2 + 1] = y;
      }
    k += s.op[i] != 'Z';
  }
  path_add(p, &s, mat_id());
  path_free(&s);
}
typedef struct {
  GP *h;
  int n, cap;
} GPs;
const Path *glyph_path(const GRef *g) {
  static GPs *fs;
  static int nf;
  static const Path none;
  GPs *f;
  uint32_t h;
  int i, n, si = g->si | g->sb << 1;
  stbtt_vertex *v = NULL;
  if (!g->face || !g->face->ok) return &none;
  if (g->face->id >= nf) {
    int o = nf;
    nf = g->face->id + 8;
    fs = xrealloc(fs, sizeof *fs * (size_t)nf);
    memset(fs + o, 0, sizeof *fs * (size_t)(nf - o));
  }
  f = &fs[g->face->id];
  if (f->n * 2 >= f->cap) {
    GP *o = f->h;
    int oc = f->cap;
    f->cap = oc ? oc * 2 : 256;
    f->h = xalloc(sizeof(GP) * (size_t)f->cap);
    for (i = 0; i < oc; i++) if (o[i].used) {
        for (h = ((uint32_t)o[i].glyph * 2654435761u >> 7 ^ (uint32_t)o[i].si) & (uint32_t)(f->cap - 1); f->h[h].used; h = (h + 1) & (uint32_t)(f->cap - 1)) {} f->h[h] = o[i];
      }
    free(o);
  }
  for (h = ((uint32_t)g->glyph * 2654435761u >> 7 ^ (uint32_t)si) & (uint32_t)(f->cap - 1); f->h[h].used; h = (h + 1) & (uint32_t)(f->cap - 1)) if (f->h[h].glyph == g->glyph && f->h[h].si == si) return &f->h[h].p;
  GP *q = &f->h[h];
  q->used = 1;
  q->glyph = g->glyph;
  q->si = (uint8_t)si;
  f->n++;
  n = stbtt_GetGlyphShape(&g->face->f, g->glyph, &v);
  float s = g->face->em, k = g->si ? .21f : 0, cx = 0, cy = 0;
  int open = 0;
#define GX(X, Y) ((float)(X) * s + (float)(Y) * s * k)
#define GY(Y) (-(float)(Y) * s)
  for (i = 0; i < n; i++) {
    float x = GX(v[i].x, v[i].y), y = GY(v[i].y), a = GX(v[i].cx, v[i].cy), b = GY(v[i].cy);
    if (v[i].type == STBTT_vmove) {
      if (open) path_z(&q->p);
      path_m(&q->p, x, y);
      open = 1;
    }
    else if (v[i].type == STBTT_vline) path_l(&q->p, x, y);
    else if (v[i].type == STBTT_vcurve) path_c(&q->p, cx + (a - cx) * 2 / 3, cy + (b - cy) * 2 / 3, x + (a - x) * 2 / 3, y + (b - y) * 2 / 3, x, y);
    else path_c(&q->p, a, b, GX(v[i].cx1, v[i].cy1), GY(v[i].cy1), x, y);
    cx = x;
    cy = y;
  }
  if (open) path_z(&q->p);
  if (g->sb) embolden(&q->p, .036f);
  stbtt_FreeShape(&g->face->f, v);
  return &q->p;
}

/* ════════════════════ geometry ════════════════════ */
/* ── matrices ──────────────────────────────────────────────────────── */
Mat mat_mul(Mat a, Mat b) {
  Mat m = { a.a * b.a + a.c * b.b, a.b * b.a + a.d * b.b, a.a * b.c + a.c * b.d, a.b * b.c + a.d * b.d, a.a * b.e + a.c * b.f + a.e, a.b * b.e + a.d * b.f + a.f };
  return m;
}
Mat mat_inv(Mat m) {
  float d = m.a * m.d - m.b * m.c;
  if (fabsf(d) < 1e-12f) return mat_id();
  Mat r = { m.d / d, -m.b / d, -m.c / d, m.a / d, 0, 0 };
  r.e = -(r.a * m.e + r.c * m.f);
  r.f = -(r.b * m.e + r.d * m.f);
  return r;
}
Mat mat_shape(const Shape *s) {
  float a = s->rot * PI_F / 180, c = s->rot ? cosf(a) : 1, n = s->rot ? sinf(a) : 0, fx = s->fh ? -1.f : 1.f, fy = s->fv ? -1.f : 1.f;
  Mat m = { c * fx, n * fx, -n * fy, c * fy, 0, 0 };
  m.e = s->x + s->w / 2 - m.a * s->w / 2 - m.c * s->h / 2;
  m.f = s->y + s->h / 2 - m.b * s->w / 2 - m.d * s->h / 2;
  return m;
}

/* ── paths ─────────────────────────────────────────────────────────── */
void path_free(Path *p) {
  free(p->op);
  free(p->p);
  memset(p, 0, sizeof *p);
}
static float *padd(Path *p, int op, int k) {
  if (p->n >= p->cop) {
    p->cop = p->cop * 2 + 16;
    p->op = xrealloc(p->op, (size_t)p->cop);
  }
  if (p->np + k > p->cp) {
    p->cp = p->cp * 2 + 32;
    p->p = xrealloc(p->p, sizeof(float) * 2 * (size_t)p->cp);
  }
  p->op[p->n++] = (uint8_t)op;
  p->np += k;
  return p->p + 2 * (p->np - k);
}
void path_m(Path *p, float x, float y) {
  float *q = padd(p, 'M', 1);
  q[0] = x;
  q[1] = y;
}
void path_l(Path *p, float x, float y) {
  float *q = padd(p, 'L', 1);
  q[0] = x;
  q[1] = y;
}
void path_c(Path *p, float a, float b, float c, float d, float x, float y) {
  float *q = padd(p, 'C', 3);
  q[0] = a;
  q[1] = b;
  q[2] = c;
  q[3] = d;
  q[4] = x;
  q[5] = y;
}
void path_z(Path *p) {
  padd(p, 'Z', 0);
}
void path_arc(Path *p, float cx, float cy, float rx, float ry, float a0, float sw, int move) {
  int n = (int)ceilf(fabsf(sw) / 90 - .001f), i;
  float s = sw / (float)MAX(n, 1) * PI_F / 180, k = 4 / 3.f * tanf(s / 4), a = a0 * PI_F / 180;
  if (move) path_m(p, cx + rx * cosf(a), cy + ry * sinf(a));
  else path_l(p, cx + rx * cosf(a), cy + ry * sinf(a));
  for (i = 0; i < n; i++, a += s) {
    float c0 = cosf(a), s0 = sinf(a), c1 = cosf(a + s), s1 = sinf(a + s);
    path_c(p, cx + rx * (c0 - k * s0), cy + ry * (s0 + k * c0), cx + rx * (c1 + k * s1), cy + ry * (s1 - k * c1), cx + rx * c1, cy + ry * s1);
  }
}
void path_rect(Path *p, float x, float y, float w, float h) {
  path_m(p, x, y);
  path_l(p, x + w, y);
  path_l(p, x + w, y + h);
  path_l(p, x, y + h);
  path_z(p);
}
void path_ellipse(Path *p, float cx, float cy, float rx, float ry, int rev) {
  path_arc(p, cx, cy, rx, ry, 0, rev ? -360 : 360, 1);
  path_z(p);
}
void path_add(Path *p, const Path *q, Mat m) {
  int i, k = 0, j, n;
  for (i = 0; i < q->n; i++) {
    n = q->op[i] == 'C' ? 3 : q->op[i] == 'Z' ? 0 : 1;
    float *o = padd(p, q->op[i], n);
    for (j = 0; j < n; j++, k++) mat_pt(&m, q->p[k * 2], q->p[k * 2 + 1], &o[j * 2], &o[j * 2 + 1]);
  }
}
int path_box(const Path *p, Mat m, Rect *r) {
  int i;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, x, y;
  for (i = 0; i < p->np; i++) {
    mat_pt(&m, p->p[i * 2], p->p[i * 2 + 1], &x, &y);
    x0 = fminf(x0, x);
    x1 = fmaxf(x1, x);
    y0 = fminf(y0, y);
    y1 = fmaxf(y1, y);
  }
  if (!p->np) {
    *r = (Rect) {
      0, 0, 0, 0
    };
    return 0;
  }
  *r = (Rect) {
    x0, y0, x1 - x0, y1 - y0
  };
  return 1;
}
static Path **g_paths;
static int g_npaths;
int path_store(const Path *p) {
  int i;
  for (i = 0; i < g_npaths; i++) if (g_paths[i]->n == p->n && g_paths[i]->np == p->np && !memcmp(g_paths[i]->op, p->op, (size_t)p->n) && !memcmp(g_paths[i]->p, p->p, sizeof(float) * 2 * (size_t)p->np)) return i + 1;
  if (!p->n) return 0;
  Path *q = xalloc(sizeof *q);
  path_add(q, p, mat_id());
  g_paths = xrealloc(g_paths, sizeof *g_paths * (size_t)(g_npaths + 1));
  g_paths[g_npaths++] = q;
  return g_npaths;
}
const Path *path_get(int id) {
  return id > 0 && id <= g_npaths ? g_paths[id - 1] : NULL;
}

/* ── strokes ───────────────────────────────────────────────────────── */
/* Every piece winds the same way, so overlaps do not cancel out. */
static void poly(Path *o, const float *p, int n) {
  float a = 0;
  int i;
  for (i = 0; i < n; i++) {
    int j = (i + 1) % n;
    a += p[i * 2] * p[j * 2 + 1] - p[j * 2] * p[i * 2 + 1];
  }
  if (fabsf(a) < 1e-9f) return;
  for (i = 0; i < n; i++) {
    int j = a > 0 ? i : n - 1 - i;
    if (i) path_l(o, p[j * 2], p[j * 2 + 1]);
    else path_m(o, p[j * 2], p[j * 2 + 1]);
  }
  path_z(o);
}
typedef struct {
  float *p;
  int n, cap;
} Pts;
static void pt(Pts *t, float x, float y) {
  if (t->n && fabsf(t->p[t->n * 2 - 2] - x) < 1e-4f && fabsf(t->p[t->n * 2 - 1] - y) < 1e-4f) return;
  if (t->n >= t->cap) {
    t->cap = t->cap * 2 + 64;
    t->p = xrealloc(t->p, sizeof(float) * 2 * (size_t)t->cap);
  }
  t->p[t->n * 2] = x;
  t->p[t->n * 2 + 1] = y;
  t->n++;
}
static void stroke_run(const Pts *t, int closed, float r, Path *o) {
  int i, n = t->n, segs = closed ? n : n - 1;
  const float *p = t->p;
  for (i = 0; i < segs; i++) {
    const float *a = p + i * 2, *b = p + (i + 1) % n * 2;
    float dx = b[0] - a[0], dy = b[1] - a[1], l = hypotf(dx, dy);
    if (l < 1e-6f) continue;
    float nx = -dy / l * r, ny = dx / l * r, q[8] = { a[0] + nx, a[1] + ny, b[0] + nx, b[1] + ny, b[0] - nx, b[1] - ny, a[0] - nx, a[1] - ny };
    poly(o, q, 4);
    if (i + 1 < segs || closed) {                                           /* the join after this piece */
      const float *c = p + (i + 2) % n * 2;
      float ex = c[0] - b[0], ey = c[1] - b[1], m = hypotf(ex, ey);
      if (m < 1e-6f) continue;
      float mx = -ey / m * r, my = ex / m * r, cr = dx * ey - dy * ex, dot = (nx * mx + ny * my) / (r * r), s = cr > 0 ? -1.f : 1.f;
      if (fabsf(cr) < 1e-6f * l * m && dot > 0) continue;
      if (dot > -.75f) {
        float k = s / (1 + dot), j[8] = { b[0], b[1], b[0] + nx * s, b[1] + ny * s, b[0] + (nx + mx) * k, b[1] + (ny + my) * k, b[0] + mx * s, b[1] + my * s };
        poly(o, j, 4);
      }
      else {
        float j[6] = { b[0], b[1], b[0] + nx * s, b[1] + ny * s, b[0] + mx * s, b[1] + my * s };
        poly(o, j, 3);
      }
    }
  }
  if (n == 1) path_ellipse(o, p[0], p[1], r, r, 0);
}
static void stroke_dash(const Pts *t, int closed, float w, int dash, Path *o) {
  static const float pat[DA_COUNT][5] = { {0}, {4, 3, 0}, {1, 2, 0}, {4, 2, 1, 2, 0}, {8, 3, 0} };
  if (dash <= DA_SOLID || dash >= DA_COUNT) {
    stroke_run(t, closed, w / 2, o);
    return;
  }
  int i, k = 0, segs = closed ? t->n : t->n - 1, on = 1;
  float left = pat[dash][0] * w, total = 0;
  Pts r = {0};
  if (segs > 0) pt(&r, t->p[0], t->p[1]);
  for (i = 0; i < segs; i++) {
    const float *a = t->p + i * 2, *b = t->p + (i + 1) % t->n * 2;
    float l = hypotf(b[0] - a[0], b[1] - a[1]), at = 0;
    while (l - at > left && total < 20000) {
      at += left;
      float x = a[0] + (b[0] - a[0]) * at / l, y = a[1] + (b[1] - a[1]) * at / l;
      if (on) {
        pt(&r, x, y);
        stroke_run(&r, 0, w / 2, o);
      }
      r.n = 0;
      on = !on;
      if (on) pt(&r, x, y);
      if (!pat[dash][++k]) k = 0;
      left = pat[dash][k] * w;
      total++;
    }
    left -= l - at;
    if (on) pt(&r, b[0], b[1]);
  }
  if (on && r.n > 1) stroke_run(&r, 0, w / 2, o);
  free(r.p);
}
void path_stroke(const Path *p, float w, int dash, Path *out) {
  Pts t = {0};
  int i, k = 0, j;
  if (w < .05f) w = .05f;
  for (i = 0; i <= p->n; i++) {
    int op = i < p->n ? p->op[i] : 'M';
    const float *q = p->p + k * 2;
    if (op == 'M') {
      if (t.n > 1) stroke_dash(&t, 0, w, dash, out);
      t.n = 0;
      if (i < p->n) {
        pt(&t, q[0], q[1]);
        k++;
      }
    }
    else if (op == 'L') {
      pt(&t, q[0], q[1]);
      k++;
    }
    else if (op == 'C') {
      float x = t.n ? t.p[t.n * 2 - 2] : q[0], y = t.n ? t.p[t.n * 2 - 1] : q[1], l = hypotf(q[0] - x, q[1] - y) + hypotf(q[2] - q[0], q[3] - q[1]) + hypotf(q[4] - q[2], q[5] - q[3]);
      int n = CLAMP((int)(sqrtf(l) * 2.2f), 3, 60);
      for (j = 1; j <= n; j++) {
        float u = (float)j / (float)n, v = 1 - u, a = v * v * v, b = 3 * v * v * u, c = 3 * v * u * u, d = u * u * u;
        pt(&t, a * x + b * q[0] + c * q[2] + d * q[4], a * y + b * q[1] + c * q[3] + d * q[5]);
      }
      k += 3;
    } else {
      float x = t.n ? t.p[0] : 0, y = t.n ? t.p[1] : 0;
      if (t.n > 1 && hypotf(t.p[t.n * 2 - 2] - x, t.p[t.n * 2 - 1] - y) < 1e-3f) t.n--;
      if (t.n > 1) stroke_dash(&t, 1, w, dash, out);
      t.n = 0;
      if (i + 1 < p->n && p->op[i + 1] != 'M') pt(&t, x, y);
    }
  }
  free(t.p);
}

/* ── presets ───────────────────────────────────────────────────────── */
#define PRESETS(X) \
    X(rect, "四角形", 0, 0,0,0,0, 'b') X(roundRect, "角丸四角形", 1, 16667,0,0,0, 'b') X(ellipse, "楕円", 0, 0,0,0,0, 'b') X(triangle, "三角形", 1, 50000,0,0,0, 'b') X(rtTriangle, "直角三角形", 0, 0,0,0,0, 'b') \
    X(parallelogram, "平行四辺形", 1, 25000,0,0,0, 'b') X(trapezoid, "台形", 1, 25000,0,0,0, 'b') X(diamond, "ひし形", 0, 0,0,0,0, 'b') X(pentagon, "五角形", 0, 0,0,0,0, 'b') X(hexagon, "六角形", 1, 25000,0,0,0, 'b') X(octagon, "八角形", 1, 29289,0,0,0, 'b') \
    X(plus, "十字形", 1, 25000,0,0,0, 'b') X(snip1Rect, "1 つの角を切り取った四角形", 1, 16667,0,0,0, 'b') X(snip2SameRect, "上の角を切り取った四角形", 1, 16667,0,0,0, 'b') X(round1Rect, "1 つの角を丸めた四角形", 1, 16667,0,0,0, 'b') X(round2SameRect, "上の角を丸めた四角形", 1, 16667,0,0,0, 'b') X(round2DiagRect, "対角を丸めた四角形", 1, 16667,0,0,0, 'b') \
    X(donut, "ドーナツ", 1, 25000,0,0,0, 'b') X(frame, "フレーム", 1, 12500,0,0,0, 'b') X(can, "円柱", 1, 25000,0,0,0, 'b') X(cube, "立方体", 1, 25000,0,0,0, 'b') X(pie, "パイ", 2, 0,16200000,0,0, 'b') X(chord, "弦", 2, 2700000,16200000,0,0, 'b') X(blockArc, "アーチ", 3, 10800000,0,25000,0, 'b') \
    X(teardrop, "涙形", 0, 0,0,0,0, 'b') X(foldedCorner, "メモ", 1, 16667,0,0,0, 'b') X(heart, "ハート", 0, 0,0,0,0, 'b') X(lightningBolt, "稲妻", 0, 0,0,0,0, 'b') X(sun, "太陽", 1, 25000,0,0,0, 'b') X(moon, "月", 1, 50000,0,0,0, 'b') X(cloud, "雲", 0, 0,0,0,0, 'b') X(smileyFace, "スマイル", 0, 0,0,0,0, 'b') X(noSmoking, "禁止", 1, 18750,0,0,0, 'b') X(wave, "波", 1, 12500,0,0,0, 'b') \
    X(rightArrow, "右矢印", 2, 50000,50000,0,0, 'a') X(leftArrow, "左矢印", 2, 50000,50000,0,0, 'a') X(upArrow, "上矢印", 2, 50000,50000,0,0, 'a') X(downArrow, "下矢印", 2, 50000,50000,0,0, 'a') X(leftRightArrow, "左右矢印", 2, 50000,50000,0,0, 'a') X(upDownArrow, "上下矢印", 2, 50000,50000,0,0, 'a') X(quadArrow, "四方向矢印", 3, 22500,22500,22500,0, 'a') \
    X(notchedRightArrow, "V 字形矢印", 2, 50000,50000,0,0, 'a') X(stripedRightArrow, "ストライプ矢印", 2, 50000,50000,0,0, 'a') X(homePlate, "五角形の矢印", 1, 50000,0,0,0, 'a') X(chevron, "山形", 1, 50000,0,0,0, 'a') X(bentUpArrow, "屈折矢印", 3, 25000,25000,25000,0, 'a') \
    X(flowChartProcess, "処理", 0, 0,0,0,0, 'f') X(flowChartAlternateProcess, "代替処理", 0, 0,0,0,0, 'f') X(flowChartDecision, "判断", 0, 0,0,0,0, 'f') X(flowChartInputOutput, "データ", 0, 0,0,0,0, 'f') X(flowChartPredefinedProcess, "定義済み処理", 0, 0,0,0,0, 'f') X(flowChartInternalStorage, "内部記憶", 0, 0,0,0,0, 'f') X(flowChartDocument, "書類", 0, 0,0,0,0, 'f') \
    X(flowChartTerminator, "端子", 0, 0,0,0,0, 'f') X(flowChartPreparation, "準備", 0, 0,0,0,0, 'f') X(flowChartManualInput, "手操作入力", 0, 0,0,0,0, 'f') X(flowChartManualOperation, "手作業", 0, 0,0,0,0, 'f') X(flowChartConnector, "結合子", 0, 0,0,0,0, 'f') X(flowChartOffpageConnector, "他ページ結合子", 0, 0,0,0,0, 'f') X(flowChartMagneticDisk, "磁気ディスク", 0, 0,0,0,0, 'f') X(flowChartDelay, "論理積ゲート", 0, 0,0,0,0, 'f') \
    X(flowChartExtract, "抜き出し", 0, 0,0,0,0, 'f') X(flowChartMerge, "組合せ", 0, 0,0,0,0, 'f') X(flowChartOr, "論理和", 0, 0,0,0,0, 'f') X(flowChartSummingJunction, "和接合", 0, 0,0,0,0, 'f') \
    X(star4, "星 4", 1, 12500,0,0,0, 's') X(star5, "星 5", 1, 19098,0,0,0, 's') X(star6, "星 6", 1, 28868,0,0,0, 's') X(star8, "星 8", 1, 37500,0,0,0, 's') X(star12, "星 12", 1, 37500,0,0,0, 's') X(star16, "星 16", 1, 37500,0,0,0, 's') X(star24, "星 24", 1, 37500,0,0,0, 's') X(irregularSeal1, "爆発", 0, 0,0,0,0, 's') \
    X(wedgeRectCallout, "四角形の吹き出し", 2, -20833,62500,0,0, 'c') X(wedgeRoundRectCallout, "角丸の吹き出し", 3, -20833,62500,16667,0, 'c') X(wedgeEllipseCallout, "円形の吹き出し", 2, -20833,62500,0,0, 'c') X(cloudCallout, "雲形の吹き出し", 2, -20833,62500,0,0, 'c') \
    X(leftBracket, "左大かっこ", 1, 8333,0,0,0, 'm') X(rightBracket, "右大かっこ", 1, 8333,0,0,0, 'm') X(leftBrace, "左中かっこ", 2, 8333,50000,0,0, 'm') X(rightBrace, "右中かっこ", 2, 8333,50000,0,0, 'm') X(bracketPair, "大かっこ", 1, 16667,0,0,0, 'm') X(bracePair, "中かっこ", 1, 8333,0,0,0, 'm') \
    X(mathPlus, "加算", 1, 23520,0,0,0, 'm') X(mathMinus, "減算", 1, 23520,0,0,0, 'm') X(mathMultiply, "乗算", 1, 23520,0,0,0, 'm') X(mathDivide, "除算", 0, 0,0,0,0, 'm') X(mathEqual, "等号", 2, 23520,11760,0,0, 'm') X(arc, "円弧", 2, 16200000,0,0,0, 'm') \
    X(line, "線", 0, 0,0,0,0, 'l') X(straightConnector1, "直線コネクタ", 0, 0,0,0,0, 'l') X(bentConnector3, "カギ線コネクタ", 1, 50000,0,0,0, 'l') X(curvedConnector3, "曲線コネクタ", 1, 50000,0,0,0, 'l')
#define X(n, l, k, a, b, c, d, g) GE_##n,
enum { PRESETS(X) GE_COUNT };
#undef X
#define X(n, l, k, a, b, c, d, g) { #n, l, k, { a, b, c, d }, g },
const GeoDef geos[] = { PRESETS(X) };
const int ngeo = GE_COUNT;
#undef X
int geo_find(const char *s) {
  int i;
  for (i = 0; i < ngeo; i++) if (!strcmp(geos[i].prst, s)) return i;
  return -1;
}

static void pts(Path *p, const float *q, int n, float w, float h) {
  int i;
  for (i = 0; i < n; i++) if (i) path_l(p, q[i * 2] * w, q[i * 2 + 1] * h);
    else path_m(p, q[0] * w, q[1] * h);
  path_z(p);
}
#define PTS(p, ...) do { const float q_[] = { __VA_ARGS__ }; pts(p, q_, COUNT(q_) / 2, 1, 1); } while (0)
#define PTU(p, ...) do { const float q_[] = { __VA_ARGS__ }; pts(p, q_, COUNT(q_) / 2, w, h); } while (0)
static void round4(Path *p, float w, float h, float a, float b, float c, float d) {      /* corner radii from the top left, clockwise */
  path_m(p, a, 0);
  path_l(p, w - b, 0);
  if (b > 0) path_arc(p, w - b, b, b, b, -90, 90, 0);
  path_l(p, w, h - c);
  if (c > 0) path_arc(p, w - c, h - c, c, c, 0, 90, 0);
  path_l(p, d, h);
  if (d > 0) path_arc(p, d, h - d, d, d, 90, 90, 0);
  path_l(p, 0, a);
  if (a > 0) path_arc(p, a, a, a, a, 180, 90, 0);
  path_z(p);
}
static void seg(Path *p, float a, float b, float c, float d) {
  path_m(p, a, b);
  path_l(p, c, d);
}
static void cloud(Path *p, float w, float h) {
  static const float a[] = { 200, 235, 268, 300, 335, 5, 40, 75, 108, 140, 172 };
  int i, n = COUNT(a);
  for (i = 0; i <= n; i++) {
    float t = a[i % n] * PI_F / 180, u = a[(i + n - 1) % n] * PI_F / 180, x = w / 2 + w * .42f * cosf(t), y = h / 2 + h * .40f * sinf(t), k = 1.36f, m;
    if (!i) {
      path_m(p, x, y);
      continue;
    }
    m = t - u;
    if (m < 0) m += 2 * PI_F;
    path_c(p, w / 2 + w * .42f * k * cosf(u + m * .08f), h / 2 + h * .40f * k * sinf(u + m * .08f), w / 2 + w * .42f * k * cosf(u + m * .92f), h / 2 + h * .40f * k * sinf(u + m * .92f), x, y);
  }
  path_z(p);
}
static void star(Path *p, float w, float h, int n, float a) {
  int i;
  for (i = 0; i < n * 2; i++) {
    float t = ((float)i * 180 / (float)n - 90) * PI_F / 180, r = i & 1 ? a : .5f, x = w / 2 + w * r * cosf(t), y = h / 2 + h * r * sinf(t);
    if (i) path_l(p, x, y);
    else path_m(p, x, y);
  }
  path_z(p);
}
static float deg(int v) {
  return (float)v / 60000;
}
static float sweep(int a, int b) {
  float s = deg(b) - deg(a);
  while (s <= 0) s += 360;
  return s;
}

int geo_path(const Shape *s, Path *f, Path *l) {
  float w = s->w, h = s->h, ss = fminf(w, h), a, b, c, x, y, r;
  const int *A = s->adj;
  Path t = {0};
#define ADJ(i) ((float)A[i] / 100000)
#define LIM(i, m) CLAMP(ADJ(i), 0, m)
  if (s->path) {
    const Path *p = path_get(s->path);
    Mat m = { w, 0, 0, h, 0, 0 };
    if (p) {
      int i, closed = 0;
      for (i = 0; i < p->n; i++) closed |= p->op[i] == 'Z';
      path_add(closed ? f : l, p, m);
    }
    return 1;
  }
  switch (s->geo) {
  case GE_rect:
  case GE_flowChartProcess:
  default:
    path_rect(f, 0, 0, w, h);
    break;
  case GE_roundRect:
    r = ss * LIM(0, .5f);
    round4(f, w, h, r, r, r, r);
    break;
  case GE_flowChartAlternateProcess:
    r = ss / 6;
    round4(f, w, h, r, r, r, r);
    break;
  case GE_ellipse:
  case GE_flowChartConnector:
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    break;
  case GE_triangle:
    PTS(f, w * LIM(0, 1), 0, w, h, 0, h);
    break;
  case GE_flowChartExtract:
    PTU(f, .5f, 0, 1, 1, 0, 1);
    break;
  case GE_flowChartMerge:
    PTU(f, 0, 0, 1, 0, .5f, 1);
    break;
  case GE_rtTriangle:
    PTU(f, 0, 0, 1, 1, 0, 1);
    break;
  case GE_parallelogram:
    x = fminf(ss * fmaxf(ADJ(0), 0), w);
    PTS(f, x, 0, w, 0, w - x, h, 0, h);
    break;
  case GE_flowChartInputOutput:
    PTU(f, .2f, 0, 1, 0, .8f, 1, 0, 1);
    break;
  case GE_trapezoid:
    x = fminf(ss * fmaxf(ADJ(0), 0), w / 2);
    PTS(f, x, 0, w - x, 0, w, h, 0, h);
    break;
  case GE_flowChartManualOperation:
    PTU(f, 0, 0, 1, 0, .8f, 1, .2f, 1);
    break;
  case GE_flowChartManualInput:
    PTU(f, 0, .2f, 1, 0, 1, 1, 0, 1);
    break;
  case GE_diamond:
  case GE_flowChartDecision:
    PTU(f, .5f, 0, 1, .5f, .5f, 1, 0, .5f);
    break;
  case GE_pentagon:
    PTU(f, .5f, 0, 1, .382f, .809f, 1, .191f, 1, 0, .382f);
    break;
  case GE_hexagon:
    x = fminf(ss * fmaxf(ADJ(0), 0), w / 2);
    PTS(f, x, 0, w - x, 0, w, h / 2, w - x, h, x, h, 0, h / 2);
    break;
  case GE_flowChartPreparation:
    PTU(f, .2f, 0, .8f, 0, 1, .5f, .8f, 1, .2f, 1, 0, .5f);
    break;
  case GE_octagon:
    x = ss * LIM(0, .5f);
    PTS(f, x, 0, w - x, 0, w, x, w, h - x, w - x, h, x, h, 0, h - x, 0, x);
    break;
  case GE_plus:
    x = ss * LIM(0, .5f);
    PTS(f, x, 0, w - x, 0, w - x, x, w, x, w, h - x, w - x, h - x, w - x, h, x, h, x, h - x, 0, h - x, 0, x, x, x);
    break;
  case GE_snip1Rect:
    x = ss * LIM(0, .5f);
    PTS(f, 0, 0, w - x, 0, w, x, w, h, 0, h);
    break;
  case GE_snip2SameRect:
    x = ss * LIM(0, .5f);
    PTS(f, x, 0, w - x, 0, w, x, w, h, 0, h, 0, x);
    break;
  case GE_round1Rect:
    r = ss * LIM(0, .5f);
    round4(f, w, h, 0, r, 0, 0);
    break;
  case GE_round2SameRect:
    r = ss * LIM(0, .5f);
    round4(f, w, h, r, r, 0, 0);
    break;
  case GE_round2DiagRect:
    r = ss * LIM(0, .5f);
    round4(f, w, h, r, 0, r, 0);
    break;
  case GE_donut:
    r = ss * LIM(0, .5f);
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    if (r < ss / 2) path_ellipse(f, w / 2, h / 2, w / 2 - r, h / 2 - r, 1);
    break;
  case GE_frame:
    x = ss * LIM(0, .5f);
    path_rect(f, 0, 0, w, h);
    PTS(f, x, x, x, h - x, w - x, h - x, w - x, x);
    break;
  case GE_can:
  case GE_flowChartMagneticDisk:
    y = s->geo == GE_can ? fminf(ss * fmaxf(ADJ(0), 0) / 2, h / 2) : h / 6;
    path_arc(f, w / 2, y, w / 2, y, 180, 180, 1);
    path_arc(f, w / 2, h - y, w / 2, y, 0, 180, 0);
    path_z(f);
    path_arc(l, w / 2, y, w / 2, y, 0, 180, 1);
    break;
  case GE_cube:
    x = ss * LIM(0, 1);
    PTS(f, x, 0, w, 0, w, h - x, w - x, h, 0, h, 0, x);
    path_m(l, 0, x);
    path_l(l, w - x, x);
    path_l(l, w - x, h);
    seg(l, w - x, x, w, 0);
    break;
  case GE_pie:
    path_m(f, w / 2, h / 2);
    path_arc(f, w / 2, h / 2, w / 2, h / 2, deg(A[0]), sweep(A[0], A[1]), 0);
    path_z(f);
    break;
  case GE_chord:
    path_arc(f, w / 2, h / 2, w / 2, h / 2, deg(A[0]), sweep(A[0], A[1]), 1);
    path_z(f);
    break;
  case GE_arc:
    path_arc(l, w / 2, h / 2, w / 2, h / 2, deg(A[0]), sweep(A[0], A[1]), 1);
    break;
  case GE_blockArc:
    r = ss * LIM(2, .5f);
    a = sweep(A[0], A[1]);
    path_arc(f, w / 2, h / 2, w / 2, h / 2, deg(A[0]), a, 1);
    path_arc(f, w / 2, h / 2, w / 2 - r, h / 2 - r, deg(A[0]) + a, -a, 0);
    path_z(f);
    break;
  case GE_teardrop:
    path_arc(f, w / 2, h / 2, w / 2, h / 2, 0, 270, 1);
    path_c(f, w * .72f, 0, w * .9f, 0, w, 0);
    path_c(f, w, h * .1f, w, h * .28f, w, h / 2);
    path_z(f);
    break;
  case GE_foldedCorner:
    x = ss * LIM(0, .5f);
    PTS(f, 0, 0, w, 0, w, h - x, w - x, h, 0, h);
    path_m(l, w - x, h);
    path_l(l, w - x * .8f, h - x * .8f);
    path_l(l, w, h - x);
    break;
  case GE_heart:
    path_m(f, w / 2, h / 4);
    path_c(f, w * .708f, -h / 3, w * 1.52f, h / 4, w / 2, h);
    path_c(f, -w * .52f, h / 4, w * .292f, -h / 3, w / 2, h / 4);
    path_z(f);
    break;
  case GE_lightningBolt:
    PTU(f, .39f, 0, .59f, .28f, .51f, .32f, .77f, .55f, .69f, .59f, 1, 1, .46f, .69f, .57f, .63f, .23f, .46f, .35f, .39f, 0, .18f);
    break;
  case GE_sun: {
    int i;
    a = CLAMP(ADJ(0), .125f, .46875f);
    path_ellipse(f, w / 2, h / 2, w / 2 - w * a, h / 2 - h * a, 0);
    for (i = 0; i < 8; i++) {
      float q = (float)i * PI_F / 4, d = .19f, k = .5f - a * .72f;
      PTS(f, w / 2 + w / 2 * cosf(q), h / 2 + h / 2 * sinf(q), w / 2 + w * k * cosf(q + d), h / 2 + h * k * sinf(q + d), w / 2 + w * k * cosf(q - d), h / 2 + h * k * sinf(q - d));
    }
    break;
  }
  case GE_moon:
    x = w * LIM(0, .875f);
    path_m(f, w, 0);
    path_c(f, w * .45f, 0, 0, h * .22f, 0, h / 2);
    path_c(f, 0, h * .78f, w * .45f, h, w, h);
    path_c(f, x + (w - x) * .45f, h * .86f, x, h * .7f, x, h / 2);
    path_c(f, x, h * .3f, x + (w - x) * .45f, h * .14f, w, 0);
    path_z(f);
    break;
  case GE_cloud:
    cloud(f, w, h);
    break;
  case GE_smileyFace:
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    path_ellipse(l, w * .34f, h * .36f, w * .05f, h * .05f, 0);
    path_ellipse(l, w * .66f, h * .36f, w * .05f, h * .05f, 0);
    path_m(l, w * .23f, h * .68f);
    path_c(l, w * .35f, h * .85f, w * .65f, h * .85f, w * .77f, h * .68f);
    break;
  case GE_noSmoking:
    r = ss * LIM(0, .5f);
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    {
      float q = asinf(CLAMP(r / 2 / fmaxf(ss / 2 - r, .01f), 0, 1)) * 180 / PI_F, rx = w / 2 - r, ry = h / 2 - r;
      path_arc(f, w / 2, h / 2, rx, ry, 45 + 180 - q, -180 + 2 * q, 1);
      path_z(f);
      path_arc(f, w / 2, h / 2, rx, ry, 45 - q, -180 + 2 * q, 1);
      path_z(f);
    }
    break;
  case GE_wave:
    y = h * LIM(0, .2f);
    path_m(f, 0, y);
    path_c(f, w / 3, -y * 7 / 3, w * 2 / 3, y * 13 / 3, w, y);
    path_l(f, w, h - y);
    path_c(f, w * 2 / 3, h + y * 7 / 3, w / 3, h - y * 13 / 3, 0, h - y);
    path_z(f);
    break;
  case GE_rightArrow:
  case GE_notchedRightArrow:
  case GE_stripedRightArrow:
  case GE_leftArrow:
    y = h * LIM(0, 1) / 2;
    x = fminf(ss * fmaxf(ADJ(1), 0), w);
    a = s->geo == GE_stripedRightArrow ? ss * 5 / 32 : 0;
    c = s->geo == GE_notchedRightArrow && h > 0 ? x * y * 2 / h : 0;
    path_m(&t, a, h / 2 - y);
    path_l(&t, w - x, h / 2 - y);
    path_l(&t, w - x, 0);
    path_l(&t, w, h / 2);
    path_l(&t, w - x, h);
    path_l(&t, w - x, h / 2 + y);
    path_l(&t, a, h / 2 + y);
    if (c > 0) path_l(&t, c, h / 2);
    path_z(&t);
    if (a > 0) {
      path_rect(&t, 0, h / 2 - y, ss / 32, y * 2);
      path_rect(&t, ss / 16, h / 2 - y, ss / 16, y * 2);
    }
    if (s->geo == GE_leftArrow) {
      Mat m = { -1, 0, 0, 1, w, 0 };
      path_add(f, &t, m);
    }
    else path_add(f, &t, mat_id());
    break;
  case GE_upArrow:
  case GE_downArrow: {
    x = w * LIM(0, 1) / 2;
    y = fminf(ss * fmaxf(ADJ(1), 0), h);
    int u = s->geo == GE_upArrow;
#define FY(v) (u ? (v) : h - (v))
    PTS(f, w / 2, FY(0), w, FY(y), w / 2 + x, FY(y), w / 2 + x, FY(h), w / 2 - x, FY(h), w / 2 - x, FY(y), 0, FY(y));
    break;
  }
  case GE_leftRightArrow:
    y = h * LIM(0, 1) / 2;
    x = fminf(ss * fmaxf(ADJ(1), 0), w / 2);
    PTS(f, 0, h / 2, x, 0, x, h / 2 - y, w - x, h / 2 - y, w - x, 0, w, h / 2, w - x, h, w - x, h / 2 + y, x, h / 2 + y, x, h);
    break;
  case GE_upDownArrow:
    x = w * LIM(0, 1) / 2;
    y = fminf(ss * fmaxf(ADJ(1), 0), h / 2);
    PTS(f, w / 2, 0, w, y, w / 2 + x, y, w / 2 + x, h - y, w, h - y, w / 2, h, 0, h - y, w / 2 - x, h - y, w / 2 - x, y, 0, y);
    break;
  case GE_quadArrow: {
    b = LIM(1, .5f);
    a = CLAMP(ADJ(0), 0, b * 2) / 2 * ss;
    c = CLAMP(ADJ(2), 0, .5f - b < 0 ? 0 : .5f) * ss;
    b *= ss;
    float X = w / 2, Y = h / 2;
    PTS(f, X, 0, X + b, c, X + a, c, X + a, Y - a, w - c, Y - a, w - c, Y - b, w, Y, w - c, Y + b, w - c, Y + a, X + a, Y + a, X + a, h - c, X + b, h - c, X, h, X - b, h - c, X - a, h - c, X - a, Y + a, c, Y + a, c, Y + b, 0, Y, c, Y - b, c, Y - a, X - a, Y - a, X - a, c, X - b, c);
    break;
  }
  case GE_bentUpArrow:
    a = ss * LIM(0, .5f);
    b = ss * LIM(1, .5f);
    c = ss * LIM(2, .5f);
    PTS(f, 0, h - a, w - b - a / 2, h - a, w - b - a / 2, c, w - b * 2, c, w - b, 0, w, c, w - b + a / 2, c, w - b + a / 2, h, 0, h);
    break;
  case GE_homePlate:
    x = fminf(ss * fmaxf(ADJ(0), 0), w);
    PTS(f, 0, 0, w - x, 0, w, h / 2, w - x, h, 0, h);
    break;
  case GE_chevron:
    x = fminf(ss * fmaxf(ADJ(0), 0), w);
    PTS(f, 0, 0, w - x, 0, w, h / 2, w - x, h, 0, h, x, h / 2);
    break;
  case GE_flowChartPredefinedProcess:
    path_rect(f, 0, 0, w, h);
    seg(l, w / 8, 0, w / 8, h);
    seg(l, w * 7 / 8, 0, w * 7 / 8, h);
    break;
  case GE_flowChartInternalStorage:
    path_rect(f, 0, 0, w, h);
    seg(l, w / 8, 0, w / 8, h);
    seg(l, 0, h / 8, w, h / 8);
    break;
  case GE_flowChartDocument:
    path_m(f, 0, 0);
    path_l(f, w, 0);
    path_l(f, w, h * .8f);
    path_c(f, w / 2, h * .8f, w / 2, h * 1.1f, 0, h * .934f);
    path_z(f);
    break;
  case GE_flowChartTerminator:
    path_arc(f, w * .161f, h / 2, w * .161f, h / 2, 90, 180, 1);
    path_arc(f, w * .839f, h / 2, w * .161f, h / 2, -90, 180, 0);
    path_z(f);
    break;
  case GE_flowChartOffpageConnector:
    PTU(f, 0, 0, 1, 0, 1, .8f, .5f, 1, 0, .8f);
    break;
  case GE_flowChartDelay:
    path_m(f, 0, 0);
    path_arc(f, w / 2, h / 2, w / 2, h / 2, -90, 180, 0);
    path_l(f, 0, h);
    path_z(f);
    break;
  case GE_flowChartOr:
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    seg(l, w / 2, 0, w / 2, h);
    seg(l, 0, h / 2, w, h / 2);
    break;
  case GE_flowChartSummingJunction:
    path_ellipse(f, w / 2, h / 2, w / 2, h / 2, 0);
    seg(l, w * .146f, h * .146f, w * .854f, h * .854f);
    seg(l, w * .854f, h * .146f, w * .146f, h * .854f);
    break;
  case GE_star4:
    star(f, w, h, 4, LIM(0, .5f));
    break;
  case GE_star5:
    star(f, w, h, 5, LIM(0, .5f));
    break;
  case GE_star6:
    star(f, w, h, 6, LIM(0, .5f));
    break;
  case GE_star8:
    star(f, w, h, 8, LIM(0, .5f));
    break;
  case GE_star12:
    star(f, w, h, 12, LIM(0, .5f));
    break;
  case GE_star16:
    star(f, w, h, 16, LIM(0, .5f));
    break;
  case GE_star24:
    star(f, w, h, 24, LIM(0, .5f));
    break;
  case GE_irregularSeal1:
    PTU(f, .5f, .27f, .672f, 0, .655f, .244f, .846f, .205f, .775f, .339f, .98f, .375f, .82f, .48f, 1, .617f, .783f, .6f, .82f, .84f, .64f, .66f, .6f, .92f, .48f, .69f, .395f, 1, .36f, .73f, .225f, .81f, .265f, .64f, 0, .66f, .18f, .53f, 0, .4f, .23f, .37f, .01f, .11f, .33f, .3f, .39f, .11f);
    break;
  case GE_wedgeRectCallout:
  case GE_wedgeRoundRectCallout: {
    float X = w / 2 + w * ADJ(0), Y = h / 2 + h * ADJ(1), dx = X - w / 2, dy = Y - h / 2;
    int v = fabsf(dy) * w > fabsf(dx) * h, side = v ? (dy < 0 ? 0 : 2) : dx > 0 ? 1 : 3;
    r = s->geo == GE_wedgeRoundRectCallout ? ss * LIM(2, .5f) : 0;
    float p0 = (v ? dx : dy) > 0 ? 7 / 12.f : 1 / 6.f, p1 = p0 + .25f;
    path_m(f, r, 0);
    if (side == 0) {
      path_l(f, w * p0, 0);
      path_l(f, X, Y);
      path_l(f, w * p1, 0);
    }
    path_l(f, w - r, 0);
    if (r > 0) path_arc(f, w - r, r, r, r, -90, 90, 0);
    if (side == 1) {
      path_l(f, w, h * p0);
      path_l(f, X, Y);
      path_l(f, w, h * p1);
    }
    path_l(f, w, h - r);
    if (r > 0) path_arc(f, w - r, h - r, r, r, 0, 90, 0);
    if (side == 2) {
      path_l(f, w * p1, h);
      path_l(f, X, Y);
      path_l(f, w * p0, h);
    }
    path_l(f, r, h);
    if (r > 0) path_arc(f, r, h - r, r, r, 90, 90, 0);
    if (side == 3) {
      path_l(f, 0, h * p1);
      path_l(f, X, Y);
      path_l(f, 0, h * p0);
    }
    path_l(f, 0, r);
    if (r > 0) path_arc(f, r, r, r, r, 180, 90, 0);
    path_z(f);
    break;
  }
  case GE_wedgeEllipseCallout: {
    float X = w * ADJ(0), Y = h * ADJ(1), q = atan2f(Y * w, X * h) * 180 / PI_F;
    path_arc(f, w / 2, h / 2, w / 2, h / 2, q + 11, 338, 1);
    path_l(f, w / 2 + X, h / 2 + Y);
    path_z(f);
    break;
  }
  case GE_cloudCallout: {
    int i;
    cloud(f, w, h);
    for (i = 0; i < 3; i++) {
      float k = 1 - (float)i * .16f, X = w / 2 + w * ADJ(0), Y = h / 2 + h * ADJ(1), rr = ss * (.03f + .018f * (float)i), ex = w / 2 + (X - w / 2) * k, ey = h / 2 + (Y - h / 2) * k;
      path_ellipse(f, ex, ey, rr, rr, 0);
    }
    break;
  }
  case GE_leftBracket:
    y = fminf(ss * fmaxf(ADJ(0), 0), h / 2);
    path_arc(l, w, h - y, w, y, 90, 90, 1);
    path_arc(l, w, y, w, y, 180, 90, 0);
    break;
  case GE_rightBracket:
    y = fminf(ss * fmaxf(ADJ(0), 0), h / 2);
    path_arc(l, 0, y, w, y, -90, 90, 1);
    path_arc(l, 0, h - y, w, y, 0, 90, 0);
    break;
  case GE_leftBrace:
  case GE_rightBrace: {
    Mat m = { s->geo == GE_leftBrace ? 1.f : -1.f, 0, 0, 1, s->geo == GE_leftBrace ? 0 : w, 0 };
    b = h * LIM(1, 1);
    y = fminf(ss * fmaxf(ADJ(0), 0), fminf(b, h - b) / 2);
    path_arc(&t, w, h - y, w / 2, y, 90, 90, 1);
    path_arc(&t, 0, b + y, w / 2, y, 0, -90, 0);
    path_arc(&t, 0, b - y, w / 2, y, 90, -90, 0);
    path_arc(&t, w, y, w / 2, y, 180, 90, 0);
    path_add(l, &t, m);
    break;
  }
  case GE_bracketPair:
    r = ss * LIM(0, .5f);
    path_arc(l, r, h - r, r, r, 90, 90, 1);
    path_arc(l, r, r, r, r, 180, 90, 0);
    path_arc(l, w - r, r, r, r, -90, 90, 1);
    path_arc(l, w - r, h - r, r, r, 0, 90, 0);
    break;
  case GE_bracePair:
    r = ss * LIM(0, .25f);
    path_arc(l, r * 2, h - r, r, r, 90, 90, 1);
    path_arc(l, 0, h / 2 + r, r, r, 0, -90, 0);
    path_arc(l, 0, h / 2 - r, r, r, 90, -90, 0);
    path_arc(l, r * 2, r, r, r, 180, 90, 0);
    path_arc(l, w - r * 2, r, r, r, -90, 90, 1);
    path_arc(l, w, h / 2 - r, r, r, 180, -90, 0);
    path_arc(l, w, h / 2 + r, r, r, -90, -90, 0);
    path_arc(l, w - r * 2, h - r, r, r, 0, 90, 0);
    break;
  case GE_mathPlus:
    a = ss * LIM(0, .73f) / 2;
    x = w * .1325f;
    y = h * .1325f;
    PTS(f, w / 2 - a, y, w / 2 + a, y, w / 2 + a, h / 2 - a, w - x, h / 2 - a, w - x, h / 2 + a, w / 2 + a, h / 2 + a, w / 2 + a, h - y, w / 2 - a, h - y, w / 2 - a, h / 2 + a, x, h / 2 + a, x, h / 2 - a, w / 2 - a, h / 2 - a);
    break;
  case GE_mathMinus:
    a = h * LIM(0, 1) / 2;
    path_rect(f, w * .1325f, h / 2 - a, w * .735f, a * 2);
    break;
  case GE_mathMultiply: {
    Shape p = *s;
    Path q = {0};
    float n = ss * 1.05f;
    p.geo = GE_mathPlus;
    p.w = p.h = n;
    geo_path(&p, &q, l);
    Mat m = { .7071f * w / ss, .7071f * h / ss, -.7071f * w / ss, .7071f * h / ss, 0, 0 };
    m.e = w / 2 - (m.a + m.c) * n / 2;
    m.f = h / 2 - (m.b + m.d) * n / 2;
    path_add(f, &q, m);
    path_free(&q);
    break;
  }
  case GE_mathDivide:
    path_rect(f, w * .1325f, h * .4412f, w * .735f, h * .1176f);
    path_ellipse(f, w / 2, h * .235f, h * .1176f, h * .1176f, 0);
    path_ellipse(f, w / 2, h * .765f, h * .1176f, h * .1176f, 0);
    break;
  case GE_mathEqual:
    a = h * LIM(0, .36f);
    b = h * LIM(1, 1) / 2;
    path_rect(f, w * .1325f, h / 2 - b - a, w * .735f, a);
    path_rect(f, w * .1325f, h / 2 + b, w * .735f, a);
    break;
  case GE_line:
  case GE_straightConnector1:
    seg(l, 0, 0, w, h);
    break;
  case GE_bentConnector3:
    x = w * ADJ(0);
    path_m(l, 0, 0);
    path_l(l, x, 0);
    path_l(l, x, h);
    path_l(l, w, h);
    break;
  case GE_curvedConnector3:
    x = w * ADJ(0);
    path_m(l, 0, 0);
    path_c(l, x / 2, 0, x, h / 4, x, h / 2);
    path_c(l, x, h * 3 / 4, (x + w) / 2, h, w, h);
    break;
  }
  path_free(&t);
  return 1;
}
Rect geo_text(const Shape *s) {
  float w = s->w, h = s->h, ss = fminf(w, h), a = s->adj[0] / 100000.f, x;
  Rect r = { 0, 0, w, h };
#undef IN
#define IN(l, t, rr, b) (Rect){ (l), (t), fmaxf(w - (l) - (rr), 1), fmaxf(h - (t) - (b), 1) }
  if (s->path || s->kind != K_SHAPE) return r;
  switch (s->geo) {
  case GE_ellipse:
  case GE_donut:
  case GE_flowChartConnector:
  case GE_flowChartOr:
  case GE_flowChartSummingJunction:
  case GE_smileyFace:
  case GE_noSmoking:
  case GE_wedgeEllipseCallout:
  case GE_pie:
  case GE_chord:
  case GE_teardrop:
    return IN(w * .146f, h * .146f, w * .146f, h * .146f);
  case GE_roundRect:
  case GE_wedgeRoundRectCallout:
    x = ss * CLAMP(s->geo == GE_roundRect ? a : s->adj[2] / 100000.f, 0, .5f) * .293f;
    return IN(x, x, x, x);
  case GE_flowChartAlternateProcess:
    return IN(ss * .049f, ss * .049f, ss * .049f, ss * .049f);
  case GE_triangle:
  case GE_flowChartExtract:
    return IN(w * .25f, h / 2, w * .25f, 0);
  case GE_flowChartMerge:
    return IN(w * .25f, 0, w * .25f, h / 2);
  case GE_rtTriangle:
    return IN(w / 12, h * .583f, w * .417f, h / 12);
  case GE_diamond:
  case GE_flowChartDecision:
    return IN(w / 4, h / 4, w / 4, h / 4);
  case GE_parallelogram:
  case GE_trapezoid:
    x = fminf(ss * a, w / 2) * .7f;
    return IN(x, h * .1f, x, h * .1f);
  case GE_flowChartInputOutput:
  case GE_flowChartManualOperation:
  case GE_flowChartPreparation:
    return IN(w / 5, 0, w / 5, 0);
  case GE_pentagon:
    return IN(w * .191f, h * .2f, w * .191f, 0);
  case GE_hexagon:
    return IN(w * .12f, h * .12f, w * .12f, h * .12f);
  case GE_octagon:
    x = ss * a / 2;
    return IN(x, x, x, x);
  case GE_plus:
    x = ss * a;
    return w > h ? IN(0, x, 0, x) : IN(x, 0, x, 0);
  case GE_frame:
    x = ss * a;
    return IN(x, x, x, x);
  case GE_can:
    return IN(0, ss * a, 0, ss * a / 2);
  case GE_flowChartMagneticDisk:
    return IN(0, h / 3, 0, h / 6);
  case GE_cube:
    x = ss * a;
    return IN(0, x, x, 0);
  case GE_heart:
    return IN(w / 6, h / 4, w / 6, h / 3);
  case GE_cloud:
  case GE_cloudCallout:
    return IN(w * .14f, h * .17f, w * .14f, h * .17f);
  case GE_sun:
    return IN(w * .28f, h * .28f, w * .28f, h * .28f);
  case GE_moon:
    return IN(w * a * .4f, h * .2f, w * (1 - a), h * .2f);
  case GE_star4:
    return IN(w * .3f, h * .3f, w * .3f, h * .3f);
  case GE_star5:
    return IN(w * .31f, h * .382f, w * .31f, h * .236f);
  case GE_star6:
    return IN(w * .25f, h * .25f, w * .25f, h * .25f);
  case GE_star8:
  case GE_star12:
  case GE_star16:
  case GE_star24:
    return IN(w * .22f, h * .22f, w * .22f, h * .22f);
  case GE_irregularSeal1:
    return IN(w * .22f, h * .3f, w * .22f, h * .34f);
  case GE_rightArrow:
  case GE_notchedRightArrow:
  case GE_stripedRightArrow:
  case GE_leftArrow:
    x = h * (1 - CLAMP(a, 0, 1)) / 2;
    {
      float k = fminf(ss * s->adj[1] / 100000.f, w) * (1 - CLAMP(a, 0, 1));
      return s->geo == GE_leftArrow ? IN(k, x, 0, x) : IN(0, x, k, x);
    }
  case GE_upArrow:
  case GE_downArrow:
  case GE_upDownArrow:
    x = w * (1 - CLAMP(a, 0, 1)) / 2;
    return IN(x, 0, x, 0);
  case GE_leftRightArrow:
    x = h * (1 - CLAMP(a, 0, 1)) / 2;
    return IN(ss * .2f, x, ss * .2f, x);
  case GE_homePlate:
    x = fminf(ss * a, w);
    return IN(0, 0, x / 2, 0);
  case GE_chevron:
    x = fminf(ss * a, w / 2);
    return IN(x, 0, x, 0);
  case GE_flowChartPredefinedProcess:
    return IN(w / 8, 0, w / 8, 0);
  case GE_flowChartInternalStorage:
    return IN(w / 8, h / 8, 0, 0);
  case GE_flowChartDocument:
    return IN(0, 0, 0, h * .2f);
  case GE_flowChartManualInput:
    return IN(0, h / 5, 0, 0);
  case GE_flowChartOffpageConnector:
    return IN(0, 0, 0, h / 5);
  case GE_flowChartDelay:
    return IN(0, h * .1f, w * .146f, h * .1f);
  case GE_flowChartTerminator:
    return IN(w * .05f, h * .146f, w * .05f, h * .146f);
  case GE_foldedCorner:
    return IN(0, 0, 0, ss * a);
  case GE_wave:
    return IN(0, h * a * 2, 0, h * a * 2);
  }
  return r;
}

/* ── handles: only positions are defined, dragging looks for the closest value ─ */
static int star_n(int g) {
  return g == GE_star4 ? 4 : g == GE_star5 ? 5 : g == GE_star6 ? 6 : g == GE_star8 ? 8 : g == GE_star12 ? 12 : g == GE_star16 ? 16 : g == GE_star24 ? 24 : 0;
}
int geo_handle(const Shape *s, int k, float *X, float *Y) {
  float w = s->w, h = s->h, ss = fminf(w, h), a;
  int g = s->geo, n;
  if (s->path || s->geoname || (s->kind != K_SHAPE && s->kind != K_LINE) || k >= geos[g].nadj) return 0;
  a = s->adj[k] / 100000.f;
  if (geos[g].group == 'c') {
    if (k > 1 || k == 1) {
      if (g != GE_wedgeRoundRectCallout || k != 2) return 0;
      *X = ss * CLAMP(a, 0, .5f);
      *Y = 0;
      return 1;
    }
    *X = w / 2 + w * a;
    *Y = h / 2 + h * s->adj[1] / 100000.f;
    return 1;
  }
  if ((n = star_n(g))) {
    float t = (180.f / (float)n - 90) * PI_F / 180;
    a = CLAMP(a, 0, .5f);
    *X = w / 2 + w * a * cosf(t);
    *Y = h / 2 + h * a * sinf(t);
    return 1;
  }
  switch (g) {
  case GE_pie:
  case GE_chord:
  case GE_arc:
ang: a = deg(s->adj[k]) * PI_F / 180;
    *X = w / 2 + w / 2 * cosf(a);
    *Y = h / 2 + h / 2 * sinf(a);
    return 1;
  case GE_blockArc:
    if (k < 2) goto ang;
    *X = w / 2;
    *Y = ss * CLAMP(a, 0, .5f);
    return 1;
  case GE_triangle:
    *X = w * CLAMP(a, 0, 1);
    *Y = 0;
    return 1;
  case GE_donut:
  case GE_frame:
  case GE_noSmoking:
    *X = ss * CLAMP(a, 0, .5f);
    *Y = h / 2;
    return 1;
  case GE_sun:
    *X = w * CLAMP(a, .125f, .47f);
    *Y = h / 2;
    return 1;
  case GE_moon:
    *X = w * CLAMP(a, 0, .875f);
    *Y = h / 2;
    return 1;
  case GE_can:
    *X = w / 2;
    *Y = fminf(ss * a, h);
    return 1;
  case GE_cube:
    *X = 0;
    *Y = ss * CLAMP(a, 0, 1);
    return 1;
  case GE_wave:
    *X = 0;
    *Y = h * CLAMP(a, 0, .2f);
    return 1;
  case GE_snip1Rect:
  case GE_round1Rect:
    *X = w - ss * CLAMP(a, 0, .5f);
    *Y = 0;
    return 1;
  case GE_foldedCorner:
    *X = w - ss * CLAMP(a, 0, .5f);
    *Y = h;
    return 1;
  case GE_rightArrow:
  case GE_notchedRightArrow:
  case GE_stripedRightArrow:
    if (k) {
      *X = w - fminf(ss * a, w);
      *Y = 0;
    }
    else {
      *X = 0;
      *Y = h / 2 - h * CLAMP(a, 0, 1) / 2;
    }
    return 1;
  case GE_leftArrow:
  case GE_leftRightArrow:
    if (k) {
      *X = fminf(ss * a, g == GE_leftArrow ? w : w / 2);
      *Y = 0;
    }
    else {
      *X = g == GE_leftArrow ? w : w / 2;
      *Y = h / 2 - h * CLAMP(a, 0, 1) / 2;
    }
    return 1;
  case GE_upArrow:
  case GE_upDownArrow:
    if (k) {
      *Y = fminf(ss * a, h);
      *X = 0;
    }
    else {
      *X = w / 2 - w * CLAMP(a, 0, 1) / 2;
      *Y = g == GE_upArrow ? h : h / 2;
    }
    return 1;
  case GE_downArrow:
    if (k) {
      *Y = h - fminf(ss * a, h);
      *X = 0;
    }
    else {
      *X = w / 2 - w * CLAMP(a, 0, 1) / 2;
      *Y = 0;
    }
    return 1;
  case GE_quadArrow:
    if (k == 0) {
      *X = w / 2 - ss * CLAMP(a, 0, 1) / 2;
      *Y = ss * s->adj[2] / 100000.f;
    }
    else if (k == 1) {
      *X = w / 2 - ss * CLAMP(a, 0, .5f);
      *Y = 0;
    }
    else {
      *X = w;
      *Y = ss * CLAMP(a, 0, .5f);
    }
    return 1;
  case GE_bentUpArrow:
    if (k == 0) {
      *X = 0;
      *Y = h - ss * CLAMP(a, 0, .5f);
    }
    else if (k == 1) {
      *X = w - 2 * ss * CLAMP(a, 0, .5f);
      *Y = 0;
    }
    else {
      *X = w;
      *Y = ss * CLAMP(a, 0, .5f);
    }
    return 1;
  case GE_homePlate:
  case GE_chevron:
    *X = w - fminf(ss * a, w);
    *Y = 0;
    return 1;
  case GE_leftBracket:
    *X = 0;
    *Y = ss * a;
    return 1;
  case GE_rightBracket:
    *X = w;
    *Y = ss * a;
    return 1;
  case GE_leftBrace:
  case GE_rightBrace:
    if (k) {
      *X = g == GE_leftBrace ? 0 : w;
      *Y = h * CLAMP(a, 0, 1);
    }
    else {
      *X = w / 2;
      *Y = ss * a;
    }
    return 1;
  case GE_mathPlus:
  case GE_mathMultiply:
    *X = w / 2 - ss * a / 2;
    *Y = h * .13f;
    return 1;
  case GE_mathMinus:
    *X = w * .13f;
    *Y = h / 2 - h * a / 2;
    return 1;
  case GE_mathEqual:
    *X = w * (k ? .7f : .3f);
    *Y = k ? h / 2 + h * a / 2 : h / 2 - h * s->adj[1] / 200000.f - h * a;
    return 1;
  case GE_bentConnector3:
  case GE_curvedConnector3:
    *X = w * a;
    *Y = h / 2;
    return 1;
  }
  *X = ss * CLAMP(a, 0, 1);
  *Y = 0;
  return 1;                                 /* corners */
}
void geo_drag(Shape *s, int k, float x, float y) {
  int g = s->geo, lo = 0, hi = 100000, pass, i, best = s->adj[k], step;
  float X, Y, d, bd = 1e18f;
  if (geos[g].group == 'c' && k == 0) {
    s->adj[0] = (int)((x - s->w / 2) / fmaxf(s->w, 1) * 100000);
    s->adj[1] = (int)((y - s->h / 2) / fmaxf(s->h, 1) * 100000);
    return;
  }
  if (geos[g].adj[k] > 1000000 || ((g == GE_pie || g == GE_arc || g == GE_blockArc) && k < 2)) hi = 21540000;
  else if (geos[g].group == 'l') {
    lo = -100000;
    hi = 200000;
  }
  else if (geos[g].adj[k] == 50000 && geos[g].group == 'a' && (k == 1 || geos[g].nadj == 1)) hi = 400000;
  else if (g == GE_parallelogram || g == GE_trapezoid || g == GE_hexagon) hi = 200000;
  step = (hi - lo) / 200;
  for (pass = 0; pass < 2; pass++) {
    int a = lo, b = hi;
    for (i = a; i <= b; i += step) {
      s->adj[k] = i;
      if (!geo_handle(s, k, &X, &Y)) return;
      d = hypotf(X - x, Y - y);
      if (d < bd - 1e-4f) {
        bd = d;
        best = i;
      }
    }
    lo = MAX(lo, best - step);
    hi = MIN(hi, best + step);
    step = MAX(step / 50, 1);
  }
  s->adj[k] = best;
}
void geo_site(const Shape *s, int k, float *x, float *y) {
  static const float p[4][2] = { {.5f, 0}, {0, .5f}, {.5f, 1}, {1, .5f} };
  Mat m = mat_shape(s);
  mat_pt(&m, s->w * p[k & 3][0], s->h * p[k & 3][1], x, y);
}
void slide_glue(Slide *sl) {
  int i;
  for (i = 0; i < sl->n; i++) {
    Shape *s = &sl->s[i], *a, *b;
    float p[4];
    if (s->kind != K_LINE || (!s->c0 && !s->c1)) continue;
    a = s->c0 ? shape_find(sl, s->c0) : NULL;
    b = s->c1 ? shape_find(sl, s->c1) : NULL;
    if (!a) s->c0 = 0;
    if (!b) s->c1 = 0;
    if (!a && !b) continue;
    Mat m = mat_shape(s);
    mat_pt(&m, 0, 0, &p[0], &p[1]);
    mat_pt(&m, s->w, s->h, &p[2], &p[3]);
    if (a) geo_site(a, s->s0, &p[0], &p[1]);
    if (b) geo_site(b, s->s1, &p[2], &p[3]);
    float dx = p[2] - p[0], dy = p[3] - p[1];
    int up = geos[s->geo].nadj && (a ? !(s->s0 & 1) : !(s->s1 & 1));
    if (up) {
      s->w = fabsf(dy);
      s->h = fabsf(dx);
      s->rot = 90;
      s->fv = dx > 0;
      s->fh = dy < 0;
    }
    else {
      s->w = fabsf(dx);
      s->h = fabsf(dy);
      s->rot = 0;
      s->fh = dx < 0;
      s->fv = dy < 0;
    }
    s->x = (p[0] + p[2]) / 2 - s->w / 2;
    s->y = (p[1] + p[3]) / 2 - s->h / 2;
  }
}

/* ════════════════════ the deck and its editing ════════════════════ */
#define MAX_UNDO 300
enum { OP_NONE, OP_TYPE, OP_ERASE };
#define GROW(p, n) ((p) = xrealloc((p), sizeof *(p) * (size_t)((n) + 1)))

/* ── text bodies ───────────────────────────────────────────────────── */
static PFmt pf_inh(void) {
  PFmt p;
  memset(&p, 0, sizeof p);
  p.align = AL_INH;
  p.bullet = BU_INH;
  p.bcol = C_NONE;
  p.marl = p.indent = p.before = p.after = p.line = INH;
  return p;
}
static Para para_new(void) {
  Para p;
  memset(&p, 0, sizeof p);
  p.pf = pf_inh();
  Fmt f = fmt_none();
  p.ef = fmt_id(&f);
  return p;
}
void body_init(Body *b, float size, Color c, int align) {
  int i;
  memset(b, 0, sizeof *b);
  for (i = 0; i < NLVL; i++) {
    Lvl *l = &b->lv[i];
    l->f = fmt_none();
    l->f.color = c;
    l->f.size = (uint16_t)(size * 10 + .5f);
    l->f.font = (uint16_t)str_id("+mn");
    l->f.b = l->f.i = l->f.u = l->f.s = T_OFF;
    l->p = pf_inh();
    l->p.align = (int8_t)align;
    l->p.bullet = BU_NONE;
    l->p.bch = 0x2022;
    l->p.start = 1;
    l->p.marl = 36.f * (float)i;
    l->p.indent = l->p.before = l->p.after = 0;
    l->p.line = 100;
  }
  b->ins[0] = b->ins[2] = 7.2f;
  b->ins[1] = b->ins[3] = 3.6f;
  b->cols = 1;
  b->p = xalloc(sizeof(Para));
  b->p[0] = para_new();
  b->n = 1;
}
void body_free(Body *b) {
  int i;
  for (i = 0; i < b->n; i++) free(b->p[i].t);
  free(b->p);
  b->p = NULL;
  b->n = 0;
}
Body body_dup(const Body *b) {
  Body r = *b;
  int i;
  r.p = b->p ? xdup(b->p, sizeof(Para) * (size_t)b->n) : NULL;
  for (i = 0; i < b->n; i++) {
    r.p[i].cap = b->p[i].n;
    r.p[i].t = b->p[i].n ? xdup(b->p[i].t, sizeof(Ch) * (size_t)b->p[i].n) : NULL;
  }
  return r;
}
int body_len(const Body *b) {
  int i, n = 0;
  for (i = 0; i < b->n; i++) n += b->p[i].n;
  return n;
}
int pos_cmp(Pos a, Pos b) {
  return a.p != b.p ? (a.p < b.p ? -1 : 1) : a.o < b.o ? -1 : a.o > b.o;
}
Pos body_end(const Body *b) {
  return (Pos) {
    b->n - 1, b->n ? b->p[b->n - 1].n : 0
  };
}
static Pos fix(const Body *b, Pos p) {
  p.p = CLAMP(p.p, 0, b->n - 1);
  p.o = CLAMP(p.o, 0, b->p[p.p].n);
  return p;
}
static void put(Para *p, int at, const Ch *t, int n) {
  if (p->n + n > p->cap) {
    p->cap = p->n + n + 16;
    p->t = xrealloc(p->t, sizeof(Ch) * (size_t)p->cap);
  }
  memmove(p->t + at + n, p->t + at, sizeof(Ch) * (size_t)(p->n - at));
  memcpy(p->t + at, t, sizeof(Ch) * (size_t)n);
  p->n += n;
}
static void split(Body *b, Pos at) {
  Para *p, *q;
  b->p = xrealloc(b->p, sizeof(Para) * (size_t)(b->n + 1));
  memmove(b->p + at.p + 1, b->p + at.p, sizeof(Para) * (size_t)(b->n - at.p));
  b->n++;
  p = &b->p[at.p];
  q = p + 1;
  q->t = NULL;
  q->n = q->cap = 0;
  if (p->n > at.o) put(q, 0, p->t + at.o, p->n - at.o);
  p->n = at.o;
  if (p->n) p->ef = p->t[p->n - 1].f;
}
Pos body_put(Body *b, Pos at, const Ch *t, int n) {
  int i, k;
  for (i = 0; i < n; i = k) {
    if (t[i].c == '\n') {
      split(b, at);
      at.p++;
      at.o = 0;
      k = i + 1;
      continue;
    }
    for (k = i; k < n && t[k].c != '\n'; k++) {} put(&b->p[at.p], at.o, t + i, k - i);
    at.o += k - i;
  }
  return at;
}
void body_del(Body *b, Pos a, Pos e) {
  int i;
  Para *p = &b->p[a.p];
  if (pos_cmp(a, e) >= 0) return;
  if (a.p == e.p) {
    memmove(p->t + a.o, p->t + e.o, sizeof(Ch) * (size_t)(p->n - e.o));
    if (p->n == e.o - a.o) p->ef = p->t[0].f;
    p->n -= e.o - a.o;
    return;
  }
  if (!a.o && p->n) p->ef = p->t[0].f;
  p->n = a.o;
  if (b->p[e.p].n > e.o) put(p, a.o, b->p[e.p].t + e.o, b->p[e.p].n - e.o);
  for (i = a.p + 1; i <= e.p; i++) free(b->p[i].t);
  memmove(b->p + a.p + 1, b->p + e.p + 1, sizeof(Para) * (size_t)(b->n - e.p - 1));
  b->n -= e.p - a.p;
}
static Ch *to_ch(const char *s, uint32_t f, int *n, int lvls) {
  Ch *t = xalloc(sizeof(Ch) * (strlen(s) + 1));
  int c, k = 0;
  while ((c = u8_get(&s))) {
    if (c == '\r') {
      if (*s == '\n') continue;
      c = '\n';
    }
    if (c == '\t' && !lvls) c = ' ';
    if (c < 32 && c != '\n' && c != '\v' && c != '\t') continue;
    t[k++] = (Ch) {
      (uint32_t)c, f
    };
  }
  *n = k;
  return t;
}
void body_set(Body *b, const char *s) {
  int n, i, k;
  uint32_t f = b->n ? b->p[0].ef : para_new().ef;
  Ch *t = to_ch(s, f, &n, 1);
  PFmt pf = b->n ? b->p[0].pf : pf_inh();
  body_free(b);
  b->p = xalloc(sizeof(Para));
  b->p[0] = para_new();
  b->p[0].ef = f;
  b->p[0].pf = pf;
  b->n = 1;
  body_put(b, (Pos) {
    0, 0
  }, t, n);
  free(t);
  for (i = 0; i < b->n; i++) {
    Para *p = &b->p[i];
    for (k = 0; k < p->n && p->t[k].c == '\t'; k++) {} if (k) {
      p->pf.lvl = (int8_t)MIN(k, NLVL - 1);
      memmove(p->t, p->t + k, sizeof(Ch) * (size_t)(p->n - k));
      p->n -= k;
    }
  }
}
char *body_text(const Body *b, Pos a, Pos e) {
  Buf o = {0};
  int i, k;
  buf_str(&o, "");
  for (i = a.p; i <= e.p && i < b->n; i++) {
    const Para *p = &b->p[i];
    for (k = i == a.p ? a.o : 0; k < (i == e.p ? MIN(e.o, p->n) : p->n); k++) if (p->t[k].c == '\v') buf_str(&o, "\n");
      else if (p->t[k].c != 0xFFFC) buf_u8(&o, p->t[k].c);
    if (i < e.p) buf_str(&o, "\n");
  }
  return o.p;
}
Fmt fmt_full(const Body *b, const Para *p, uint32_t id) {
  Fmt f = *fmt_get(id);
  const Fmt *d = &b->lv[CLAMP(p->pf.lvl, 0, NLVL - 1)].f;
  if (f.color == C_NONE) f.color = f.link ? TC(TC_LINK) : d->color;
  if (!f.font) f.font = d->font;
  if (!f.ea) f.ea = f.font == d->font || !d->ea ? d->ea : 0;
  if (!f.size) f.size = d->size;
  if (!f.b) f.b = d->b;
  if (!f.i) f.i = d->i;
  if (!f.u) f.u = f.link ? T_ON : d->u;
  if (!f.s) f.s = d->s;
  return f;
}
PFmt pfmt_full(const Body *b, const Para *p) {
  PFmt f = p->pf;
  const PFmt *d = &b->lv[CLAMP(p->pf.lvl, 0, NLVL - 1)].p;
  if (f.align < 0) f.align = d->align;
  if (f.bullet < 0) {
    f.bullet = d->bullet;
    f.bch = d->bch;
    f.numty = d->numty;
  }
  if (!f.bch) f.bch = 0x2022;
  if (!f.start) f.start = 1;
  if (f.bcol == C_NONE) f.bcol = d->bcol;
  if (f.marl == INH) f.marl = d->marl;
  if (f.indent == INH) f.indent = d->indent;
  if (f.before == INH) f.before = d->before;
  if (f.after == INH) f.after = d->after;
  if (f.line == INH) f.line = d->line;
  return f;
}

/* ── tables and charts ─────────────────────────────────────────────── */
static void cell_init(Cell *c) {
  memset(c, 0, sizeof *c);
  body_init(&c->b, 16, TC(TC_DK1), AL_LEFT);
  c->b.anchor = AN_MID;
  c->cs = c->rs = 1;
}
Table *table_new(int rows, int cols, float w, float rowh) {
  int i;
  Table *t = xalloc(sizeof *t);
  t->rows = CLAMP(rows, 1, TBL_MAX);
  t->cols = CLAMP(cols, 1, TBL_MAX);
  t->cw = xalloc(sizeof(float) * (size_t)t->cols);
  t->rh = xalloc(sizeof(float) * (size_t)t->rows);
  t->c = xalloc(sizeof(Cell) * (size_t)(t->rows * t->cols));
  for (i = 0; i < t->cols; i++) t->cw[i] = w / (float)t->cols;
  for (i = 0; i < t->rows; i++) t->rh[i] = rowh;
  for (i = 0; i < t->rows * t->cols; i++) cell_init(&t->c[i]);
  t->header = t->band = 1;
  table_style(t, 1);
  return t;
}
Table *table_dup(const Table *t) {
  int i, n = t->rows * t->cols;
  Table *q = xdup(t, sizeof *t);
  q->cw = xdup(t->cw, sizeof(float) * (size_t)t->cols);
  q->rh = xdup(t->rh, sizeof(float) * (size_t)t->rows);
  q->c = xdup(t->c, sizeof(Cell) * (size_t)n);
  for (i = 0; i < n; i++) q->c[i].b = body_dup(&t->c[i].b);
  return q;
}
void table_free(Table *t) {
  int i;
  if (!t) return;
  for (i = 0; i < t->rows * t->cols; i++) body_free(&t->c[i].b);
  free(t->cw);
  free(t->rh);
  free(t->c);
  free(t);
}
static Fill solid(Color c) {
  Fill f;
  memset(&f, 0, sizeof f);
  f.type = c == C_NONE ? FI_NONE : FI_SOLID;
  f.c[0] = c;
  f.al[0] = 1;
  f.n = 1;
  return f;
}
void table_style(Table *t, int st) {
  int r, k, i, a = TC_A1 + (st > 6 ? 0 : st - 1);
  Line l = { 1, 0, 0, 0, st ? TC(TC_LT1) : TC(TC_DK1), 1, 1 };
  t->border = l;
  for (r = 0; r < t->rows; r++) for (k = 0; k < t->cols; k++) {
      Cell *c = &CELL(t, r, k);
      int h = st && t->header && !r;
      c->fill = !st ? solid(C_NONE) : h ? solid(TC(a)) : solid(TC(a));
      if (st && !h) c->fill.al[0] = t->band && (r + !t->header) % 2 ? .24f : .1f;
      for (i = 0; i < NLVL; i++) {
        c->b.lv[i].f.color = h ? TC(TC_LT1) : TC(TC_DK1);
        c->b.lv[i].f.b = h || (t->header && !r) ? T_ON : T_OFF;
      }
    }
}
Chart *chart_new(int type, int ns, int nc) {
  Chart *c = xalloc(sizeof *c);
  c->type = type;
  c->ns = ns;
  c->nc = nc;
  c->sname = xalloc(sizeof(int) * (size_t)(ns + 1));
  c->cname = xalloc(sizeof(int) * (size_t)(nc + 1));
  c->v = xalloc(sizeof(double) * (size_t)(ns * nc + 1));
  c->legend = 1;
  c->grid = 1;
  c->ink = TC(TC_DK1);
  return c;
}
Chart *chart_dup(const Chart *c) {
  Chart *q = xdup(c, sizeof *c);
  q->sname = xdup(c->sname, sizeof(int) * (size_t)(c->ns + 1));
  q->cname = xdup(c->cname, sizeof(int) * (size_t)(c->nc + 1));
  q->v = xdup(c->v, sizeof(double) * (size_t)(c->ns * c->nc + 1));
  return q;
}
void chart_free(Chart *c) {
  if (c) {
    free(c->sname);
    free(c->cname);
    free(c->v);
    free(c);
  }
}
char *chart_tsv(const Chart *c) {
  Buf b = {0};
  int s, k;
  for (s = 0; s < c->ns; s++) buf_fmt(&b, "\t%s", str_get(c->sname[s]));
  buf_str(&b, "\n");
  for (k = 0; k < c->nc; k++) {
    buf_str(&b, str_get(c->cname[k]));
    for (s = 0; s < c->ns; s++) {
      double v = c->v[s * c->nc + k];
      if (isnan(v)) buf_str(&b, "\t");
      else buf_fmt(&b, "\t%.10g", v);
    }
    buf_str(&b, "\n");
  }
  return b.p;
}
Chart *chart_from_tsv(const char *t, const Chart *like) {
  int rows = 0, cols = 0, r = 0, k = 0;
  const char *p;
  char sep = strchr(t, '\t') ? '\t' : ',';
  Chart *c;
  for (p = t; *p; p++) {
    if (*p == sep) k++;
    if (*p == '\n' || !p[1]) {
      if (p > t && !(*p == '\n' && p[-1] == '\n')) rows++;
      cols = MAX(cols, k);
      k = 0;
    }
  }
  if (rows < 2 || cols < 1 || rows > 500 || cols > 50) return NULL;
  c = chart_new(like->type, cols, rows - 1);
  c->title = like->title;
  c->legend = like->legend;
  c->labels = like->labels;
  c->grid = like->grid;
  c->ink = like->ink;
  for (p = t; *p && r < rows; r++) {
    while (*p == '\n') p++;
    for (k = 0;; k++) {
      char w[200];
      size_t n = 0;
      while (*p && *p != sep && *p != '\n') {
        if (n < 190 && *p != '\r') w[n++] = *p;
        p++;
      }
      w[n] = 0;
      if (k <= cols) {
        if (!r) {
          if (k) c->sname[k - 1] = str_id(w);
        }
        else if (!k) c->cname[r - 1] = str_id(w);
        else {
          char *e, *q = w, *o = w;
          for (; *q; q++) if (*q != ',') *o++ = *q;
          *o = 0;
          double v = strtod(w, &e);
          c->v[(k - 1) * c->nc + r - 1] = e == w || !isfinite(v) ? NAN : *e == '%' ? v / 100 : v;
        }
      }
      if (*p != sep) break;
      p++;
    }
    if (r) for (k++; k <= cols; k++) c->v[(k - 1) * c->nc + r - 1] = NAN;
    if (*p) p++;
  }
  return c;
}

/* ── shapes and slides ─────────────────────────────────────────────── */
Shape shape_make(int kind, int geo, float x, float y, float w, float h) {
  Shape s;
  memset(&s, 0, sizeof s);
  s.kind = kind;
  s.geo = geo;
  s.x = x;
  s.y = y;
  s.w = w;
  s.h = h;
  s.al = 1;
  if (geo >= 0 && geo < ngeo) {
    memcpy(s.adj, geos[geo].adj, sizeof geos[geo].adj);
    s.nadj = geos[geo].nadj;
  }
  body_init(&s.b, 18, TC(TC_LT1), AL_CENTER);
  s.b.anchor = AN_MID;
  s.fill = solid(C_NONE);
  s.line = (Line) {
    0, 0, 0, 0, TC(TC_A1), 1, 1
  };
  s.sh = (Shadow) {
    0, 0x000000, .35f, 6, 3, 90
  };
  if (kind == K_SHAPE) {
    if (geos[geo].group == 'm' && strncmp(geos[geo].prst, "math", 4)) {
      s.line.on = 1;
      s.line.w = 1.5f;
    }
    else s.fill = solid(TC(TC_A1));
  }
  if (kind == K_LINE) {
    s.line.on = 1;
    s.line.w = 2;
  }
  return s;
}
void shape_label(Shape *s, const char *t) {
  body_set(&s->b, t);
}
Shape shape_dup(const Shape *a) {
  Shape s = *a;
  s.b = body_dup(&a->b);
  if (a->tb) s.tb = table_dup(a->tb);
  if (a->ch) s.ch = chart_dup(a->ch);
  return s;
}
void shape_free(Shape *a) {
  body_free(&a->b);
  table_free(a->tb);
  chart_free(a->ch);
  memset(a, 0, sizeof *a);
}
int shape_has_text(const Shape *s) {
  return s->kind == K_SHAPE && body_len(&s->b) > 0;
}
const char *shape_kind_name(const Shape *s) {
  static const char *const p[] = { "", "タイトル", "タイトル", "サブタイトル", "テキスト", "コンテンツ", "図", "日付", "フッター", "スライド番号" };
  return s->name ? str_get(s->name) : s->ph ? p[s->ph] : s->kind == K_PIC ? "画像" : s->kind == K_TABLE ? "表" : s->kind == K_CHART ? "グラフ" : s->path ? "フリーフォーム" : s->fill.type == FI_NONE && !s->line.on && s->geo == G_RECT ? "テキスト ボックス" : geos[s->geo].label;
}
Slide *slide_new(Deck *d) {
  Slide *s = xalloc(sizeof *s);
  s->ref = 1;
  s->id = ++d->ids;
  s->rev = ++d->rev_next;
  s->tr = (Trans) {
    TR_NONE, DIR_L, 1, .7f, -1
  };
  body_init(&s->notes, 14, TC(TC_DK1), AL_LEFT);
  return s;
}
void slide_unref(Slide *s) {
  int i;
  if (!s || --s->ref) return;
  for (i = 0; i < s->n; i++) shape_free(&s->s[i]);
  free(s->s);
  free(s->an);
  body_free(&s->notes);
  free(s);
}
static Slide *slide_dup(const Slide *a) {
  int i;
  Slide *s = xdup(a, sizeof *a);
  s->ref = 1;
  s->s = xrealloc(NULL, sizeof(Shape) * (size_t)(a->n + 1));
  for (i = 0; i < a->n; i++) s->s[i] = shape_dup(&a->s[i]);
  s->an = a->na ? xdup(a->an, sizeof(Anim) * (size_t)a->na) : NULL;
  s->notes = body_dup(&a->notes);
  return s;
}
Slide *slide_cur(const Deck *d) {
  return d->s.n ? d->s.s[CLAMP(d->s.cur, 0, d->s.n - 1)] : NULL;
}
Slide *slide_w(Deck *d, int i) {
  Slide *s = d->s.s[i];
  if (s->ref > 1) {
    s->ref--;
    s = d->s.s[i] = slide_dup(s);
    s->ref = 1;
  }
  s->rev = ++d->rev_next;
  return s;
}
int shape_index(const Slide *s, int id) {
  int i;
  for (i = 0; s && i < s->n; i++) if (s->s[i].id == id) return i;
  return -1;
}
Shape *shape_find(const Slide *s, int id) {
  int i = shape_index(s, id);
  return i < 0 ? NULL : &s->s[i];
}
Shape *slide_add(Deck *d, Slide *s, const Shape *a) {
  GROW(s->s, s->n);
  s->s[s->n] = *a;
  if (!a->id || shape_find(s, a->id)) s->s[s->n].id = ++d->ids;
  return &s->s[s->n++];
}
static void anim_drop(Slide *s, int target) {
  int i, k;
  for (i = k = 0; i < s->na; i++) if (s->an[i].target != target) s->an[k++] = s->an[i];
  s->na = k;
}
void slide_remove(Slide *s, int i) {
  int g = s->s[i].grp, k;
  anim_drop(s, s->s[i].id);
  shape_free(&s->s[i]);
  memmove(s->s + i, s->s + i + 1, sizeof(Shape) * (size_t)(s->n - i - 1));
  s->n--;
  if (g) {
    for (k = 0; k < s->n; k++) if (s->s[k].grp == g) return;
    anim_drop(s, g);
  }
}

/* ── themes and layouts ────────────────────────────────────────────── */
const ThemeDef themes[] = {
  {"シンプル",   {0x1F2328, 0xFFFFFF, 0x24405C, 0xEEF1F5, 0x2B6CB0, 0xDD6B20, 0x2F9E6E, 0x7F56C5, 0xCB3A63, 0xD9A21B, 0x1F63C6, 0x7F56C5}, "Arial", "Arial", 0},
  {"みなと",     {0x10242E, 0xFFFFFF, 0x0F4C66, 0xE3EEF2, 0x16809C, 0x3FB8AF, 0xF0B429, 0xEB7A59, 0x5C6F91, 0x8DA6A0, 0x16809C, 0x5C6F91}, "Arial", "Arial", 1},
  {"夕焼け",     {0x2A1A14, 0xFFFDF9, 0x7A2E1D, 0xFBEFE3, 0xD9512C, 0xF2A03D, 0x9C2F5A, 0x5F8A3A, 0x2F78B7, 0x8246A0, 0xC2410C, 0x8246A0}, "Georgia", "Arial", 3},
  {"わかば",     {0x17291D, 0xFFFFFF, 0x2C5B3F, 0xEBF4EC, 0x3F9142, 0x9DBF3B, 0x2B7A6B, 0xE3AE3F, 0xB4532A, 0x4C93A8, 0x2B7A6B, 0xB4532A}, "Arial", "Arial", 4},
  {"夜空",       {0xF4F6FB, 0x131A2B, 0xC9D3EA, 0x212B44, 0x6D7BFF, 0x19C2B2, 0xFF7A9C, 0xFFC94A, 0x55A8FF, 0xA6E36B, 0x8FA2FF, 0xFF7A9C}, "Arial", "Arial", 2},
  {"和紙",       {0x2B2723, 0xFBF8F1, 0x4A3F35, 0xEFE8DA, 0x9A3B3B, 0x5A6B4E, 0xC08A3E, 0x3F5C76, 0x7A5C7E, 0x8C8272, 0x3F5C76, 0x7A5C7E}, "游明朝", "游明朝", 5},
  {"さんご",     {0x13303A, 0xFFFFFF, 0x0F5265, 0xFDF0EC, 0xF2664F, 0x2A5150, 0x3FA58A, 0xE0A458, 0xD8345F, 0x4186C0, 0x4186C0, 0xD8345F}, "Verdana", "Arial", 6},
  {"石板",       {0x161B26, 0xFFFFFF, 0x3A4557, 0xF1F3F6, 0x5B63E0, 0x1C9CD8, 0x16A57A, 0xE8960F, 0xE04848, 0x8858DB, 0x5B63E0, 0x8858DB}, "Arial", "Arial", 7},
};
const int ntheme = COUNT(themes);
const char *const lay_type[NLAY] = { "title", "obj", "secHead", "twoObj", "twoTxTwoObj", "titleOnly", "blank", "objTx", "picTx" };
const char *const lay_label[NLAY] = { "タイトル スライド", "タイトルとコンテンツ", "セクション見出し", "2 つのコンテンツ", "比較", "タイトルのみ", "白紙", "タイトル付きのコンテンツ", "タイトル付きの図" };

static Shape ph(int type, int idx, float x, float y, float w, float h, float size, int al, int an) {
  static const float k[NLVL] = { 1, .857f, .714f, .643f, .643f };
  Shape s = shape_make(K_SHAPE, G_RECT, x, y, w, h);
  int i;
  body_free(&s.b);
  body_init(&s.b, size, TC(TC_DK1), al);
  s.fill = solid(C_NONE);
  s.ph = (uint8_t)type;
  s.phx = idx;
  s.b.anchor = (uint8_t)an;
  s.b.fit = FIT_SHRINK;
  if (type == PH_TITLE || type == PH_CTITLE) for (i = 0; i < NLVL; i++) {
      s.b.lv[i].f.font = (uint16_t)str_id("+mj");
      s.b.lv[i].f.color = TC(TC_DK2);
      s.b.lv[i].f.b = T_ON;
      s.b.lv[i].p.line = 90;
    }
  if (type == PH_OBJ || type == PH_BODY) for (i = 0; i < NLVL; i++) {
      Lvl *l = &s.b.lv[i];
      l->f.size = (uint16_t)(floorf(size * k[i] + .5f) * 10);
      l->p.line = 95;
      l->p.before = i ? 5 : 10;
      l->p.after = 0;
      if (type == PH_OBJ) {
        l->p.bullet = BU_CHAR;
        l->p.marl = 20 + 34 * (float)i;
        l->p.indent = -20;
        l->p.bcol = TC(TC_A1);
      }
    }
  return s;
}
static void deco(Deck *d, Slide *s, int geo, float x, float y, float w, float h, Color c, float al) {
  Shape a = shape_make(K_SHAPE, geo, x, y, w, h);
  a.fill = solid(c);
  a.fill.al[0] = al;
  slide_add(d, s, &a);
}
static void ink(Shape *s, Color c) {
  int i;
  for (i = 0; i < NLVL; i++) s->b.lv[i].f.color = c;
}
static Slide *layout_make(Deck *d, int k, int style, float W, float H) {
  Slide *s = slide_new(d);
  float X = W / 960, Y = H / 540, l = 66 * X, w = W - 132 * X, ty = 32 * Y, th = 84 * Y, by = 134 * Y, bh = 344 * Y;
  int first = k == 0, sec = k == 2, i, n0;
  Color tc = 0;
  s->name = str_id(lay_label[k]);
  s->type = str_id(lay_type[k]);
  if (style == 1) {
    if (first || sec) {
      deco(d, s, G_RECT, 0, 0, 26 * X, H, TC(TC_A1), 1);
      deco(d, s, G_RECT, 26 * X, 0, 7 * X, H, TC(TC_A2), 1);
    }
    else {
      deco(d, s, G_RECT, 0, 0, 12 * X, H, TC(TC_A1), 1);
      if (k != 6) deco(d, s, G_RECT, l + 7, ty + th + 3 * Y, 70 * X, 4 * Y, TC(TC_A2), 1);
    }
  }
  if (style == 2) {
    deco(d, s, G_ELLIPSE, W - 250 * X, -190 * Y, 380 * X, 380 * X, TC(TC_LT2), .8f);
    if (first) deco(d, s, G_ELLIPSE, -120 * X, H - 170 * Y, 300 * X, 300 * X, TC(TC_A1), .35f);
  }
  if (style == 3) {
    if (first || sec) {
      deco(d, s, G_RECT, 0, H - 120 * Y, W, 120 * Y, TC(TC_A1), 1);
      deco(d, s, G_RECT, 0, H - 132 * Y, W, 12 * Y, TC(TC_A2), 1);
    }
    else deco(d, s, G_RECT, 0, H - 14 * Y, W, 14 * Y, TC(TC_A1), 1);
  }
  if (style == 4) {
    if (first || sec) {
      s->bg = solid(TC(TC_DK2));
      s->has_bg = 1;
      tc = TC(TC_LT1);
      deco(d, s, geo_find("wave"), -20 * X, H - 96 * Y, W + 40 * X, 150 * Y, TC(TC_A1), 1);
    }
    else if (k != 6) {
      deco(d, s, G_RECT, 0, 0, W, 112 * Y, TC(TC_DK2), 1);
      tc = TC(TC_LT1);
      ty = 16 * Y;
    }
  }
  if (style == 5) {
    Shape a = shape_make(K_SHAPE, G_RECT, 16 * X, 16 * Y, W - 32 * X, H - 32 * Y);
    a.fill = solid(C_NONE);
    a.line = (Line) {
      1, 0, 0, 0, TC(TC_A1), 1.2f, .7f
    };
    slide_add(d, s, &a);
    if (!first && !sec && k != 6) deco(d, s, G_RECT, l + 7, ty + th + 2 * Y, w - 14, 1.2f, TC(TC_A3), 1);
  }
  if (style == 6) {
    if (first) {
      deco(d, s, G_RECT, W * .64f, 0, W * .36f, H, TC(TC_A1), 1);
      deco(d, s, G_ELLIPSE, W * .64f - 70 * X, H - 210 * Y, 140 * X, 140 * X, TC(TC_A2), 1);
    }
    else {
      deco(d, s, G_ELLIPSE, W - 74 * X, -46 * Y, 120 * X, 120 * X, TC(TC_A1), 1);
      deco(d, s, G_ELLIPSE, W - 112 * X, 34 * Y, 38 * X, 38 * X, TC(TC_A3), 1);
    }
  }
  if (style == 7 && (first || sec)) {
    s->has_bg = 1;
    tc = TC(TC_LT1);
    s->bg = solid(TC(TC_DK1));
    s->bg.type = FI_LINEAR;
    s->bg.n = 2;
    s->bg.c[1] = TC(TC_A1);
    s->bg.al[1] = 1;
    s->bg.pos[1] = 1;
    s->bg.ang = 45;
  }
  else if (style == 7 && k != 6) deco(d, s, G_RECT, l + 7, 26 * Y, 44 * X, 5 * Y, TC(TC_A1), 1);
  n0 = s->n;
#define PUT(...) do { Shape a_ = ph(__VA_ARGS__); slide_add(d, s, &a_); } while (0)
  switch (k) {
  case 0: {
    float fw = style == 6 ? W * .64f - l - 30 * X : w;
    int al = style == 0 || style == 2 || style == 5 ? AL_CENTER : AL_LEFT;
    PUT(PH_CTITLE, 0, l, 120 * Y, fw, 150 * Y, 48, al, AN_BOTTOM);
    PUT(PH_SUB, 1, l, 282 * Y, fw, 90 * Y, 22, al, AN_TOP);
    if (!tc || style != 4) ink(&s->s[s->n - 1], TCOL(TC_DK1, 75, 25));
    break;
  }
  case 1:
    PUT(PH_TITLE, 0, l, ty, w, th, 36, AL_LEFT, AN_MID);
    PUT(PH_OBJ, 1, l, by, w, bh, 26, AL_LEFT, AN_TOP);
    break;
  case 2:
    PUT(PH_TITLE, 0, l, 150 * Y, w, 130 * Y, 42, AL_LEFT, AN_BOTTOM);
    PUT(PH_BODY, 1, l, 290 * Y, w, 90 * Y, 20, AL_LEFT, AN_TOP);
    break;
  case 3:
    PUT(PH_TITLE, 0, l, ty, w, th, 36, AL_LEFT, AN_MID);
    PUT(PH_OBJ, 1, l, by, w / 2 - 10 * X, bh, 24, AL_LEFT, AN_TOP);
    PUT(PH_OBJ, 2, l + w / 2 + 10 * X, by, w / 2 - 10 * X, bh, 24, AL_LEFT, AN_TOP);
    break;
  case 4:
    PUT(PH_TITLE, 0, l, ty, w, th, 36, AL_LEFT, AN_MID);
    for (i = 0; i < 2; i++) {
      float x = l + (float)i * (w / 2 + 10 * X);
      PUT(PH_BODY, i * 2 + 1, x, by, w / 2 - 10 * X, 46 * Y, 22, AL_LEFT, AN_BOTTOM);
      for (int j = 0; j < NLVL; j++) s->s[s->n - 1].b.lv[j].f.b = T_ON;
      PUT(PH_OBJ, i * 2 + 2, x, by + 50 * Y, w / 2 - 10 * X, bh - 50 * Y, 22, AL_LEFT, AN_TOP);
    }
    break;
  case 5:
    PUT(PH_TITLE, 0, l, ty, w, th, 36, AL_LEFT, AN_MID);
    break;
  case 7:
  case 8:
    PUT(PH_TITLE, 0, l, ty, w, th, 30, AL_LEFT, AN_MID);
    PUT(PH_BODY, 2, l, by, w * .36f, bh, 18, AL_LEFT, AN_TOP);
    PUT(k == 7 ? PH_OBJ : PH_PIC, 1, l + w * .39f, by, w * .61f, bh, 24, AL_LEFT, AN_TOP);
    break;
  }
  if (tc) for (i = n0; i < s->n; i++) if (s->s[i].ph == PH_TITLE || s->s[i].ph == PH_CTITLE || first || sec) ink(&s->s[i], tc);
  if (style == 6 && !first) for (i = n0; i < s->n; i++) if (s->s[i].ph == PH_TITLE) s->s[i].w -= 60 * X;
  { float fy = style == 5 ? H - 52 * Y : H - 46 * Y;
    PUT(PH_DATE, 10, l, fy, 190 * X, 26 * Y, 12, AL_LEFT, AN_MID);
    PUT(PH_FTR, 11, W / 2 - 180 * X, fy, 360 * X, 26 * Y, 12, AL_CENTER, AN_MID);
    PUT(PH_NUM, 12, W - l - 120 * X, fy, 120 * X, 26 * Y, 12, AL_RIGHT, AN_MID);
    Color c = style == 3 && (first || sec) ? TC(TC_LT1) : tc && (first || sec) ? TC(TC_LT1) : TCOL(TC_DK1, 65, 35);
    for (i = s->n - 3; i < s->n; i++) {
      s->s[i].b.fit = FIT_NONE;
      ink(&s->s[i], c);
    }
  }
  return s;
}
int lay_by_type(const Deck *d, const char *t) {
  int i;
  for (i = 0; i < d->s.nlay; i++) if (!strcmp(str_get(d->s.lay[i]->type), t)) return i;
  return 0;
}
static int is_title(int p) {
  return p == PH_TITLE || p == PH_CTITLE;
}
static int is_foot(int p) {
  return p >= PH_DATE;
}
static int same_place(const Shape *a, const Shape *b) {
  return fabsf(a->x - b->x) < .6f && fabsf(a->y - b->y) < .6f && fabsf(a->w - b->w) < .6f && fabsf(a->h - b->h) < .6f;
}
static const Shape *lay_ph(const Slide *l, const Shape *s) {
  int i;
  if (l && s->ph) for (i = 0; i < l->n; i++) if ((is_title(l->s[i].ph) && is_title(s->ph)) || (is_foot(s->ph) && l->s[i].ph == s->ph) || (!is_title(s->ph) && !is_foot(s->ph) && l->s[i].ph && !is_foot(l->s[i].ph) && !is_title(l->s[i].ph) && l->s[i].phx == s->phx)) return &l->s[i];
  return NULL;
}
static void lay_from(Slide *s, const Slide *old, const Slide *l, int reset) {      /* move the placeholders of s to those of l */
  char used[256] = {0};
  int i, k, n = s->n;
  for (i = 0; i < n; i++) {
    Shape *a = &s->s[i];
    const Shape *o, *b = NULL;
    if (!a->ph) continue;
    for (k = 0; k < l->n && k < 256; k++) if (l->s[k].ph && !used[k] && (is_title(a->ph) ? is_title(l->s[k].ph) : is_foot(a->ph) ? l->s[k].ph == a->ph : !is_title(l->s[k].ph) && !is_foot(l->s[k].ph))) {
        b = &l->s[k];
        used[k] = 1;
        break;
      }
    if (!b) {
      if (a->kind == K_SHAPE && !body_len(&a->b)) {
        slide_remove(s, i--);
        n--;
      }
      else if (!is_foot(a->ph) && a->kind == K_SHAPE) a->phx = 100 + i;
      continue;
    }
    o = lay_ph(old, a);
    if (reset || !o || same_place(a, o)) {
      if (a->kind == K_PIC && !reset) {} else {
        a->x = b->x;
        a->y = b->y;
        if (a->kind != K_TABLE) {
          a->w = b->w;
          a->h = b->h;
        }
        a->rot = 0;
      }
    }
    a->ph = b->ph;
    a->phx = b->phx;
    memcpy(a->b.lv, b->b.lv, sizeof a->b.lv);
    a->b.anchor = b->b.anchor;
    if (reset) {
      int j, q;
      Fmt f = fmt_none();
      for (j = 0; j < a->b.n; j++) {
        Para *p = &a->b.p[j];
        int8_t lv = p->pf.lvl;
        for (q = 0; q < p->n; q++) {
          Fmt g = f;
          g.link = fmt_get(p->t[q].f)->link;
          g.fld = fmt_get(p->t[q].f)->fld;
          p->t[q].f = fmt_id(&g);
        }
        p->ef = fmt_id(&f);
        p->pf = pf_inh();
        p->pf.lvl = lv;
      }
    }
  }
  (void)k;
}
static void lay_fill(Deck *d, Slide *s, const Slide *l) {
  int i, k;
  for (i = 0; i < l->n; i++) {
    const Shape *b = &l->s[i];
    if (!b->ph || is_foot(b->ph)) continue;
    for (k = 0; k < s->n; k++) if (s->s[k].ph && lay_ph(l, &s->s[k]) == b) break;
    if (k == s->n) {
      Shape a = shape_dup(b);
      a.id = 0;
      body_set(&a.b, "");
      slide_add(d, s, &a);
    }
  }
}
void slide_layout(Deck *d, Slide *s, int lay, int reset) {
  const Slide *l = d->s.lay[lay], *o = s->lay < d->s.nlay ? d->s.lay[s->lay] : NULL;
  lay_from(s, o, l, reset);
  s->lay = lay;
  lay_fill(d, s, l);
}
static void make_layouts(Deck *d, int no) {
  int i;
  d->s.nlay = NLAY;
  d->s.lay = xalloc(sizeof(Slide *) * NLAY);
  for (i = 0; i < NLAY; i++) d->s.lay[i] = layout_make(d, i, themes[no].style, d->s.w, d->s.h);
}
static void theme_set(Deck *d, int no) {
  Theme *t = &d->s.th;
  snprintf(t->name, sizeof t->name, "%s", themes[no].name);
  memcpy(t->c, themes[no].c, sizeof t->c);
  t->major = str_id(themes[no].major);
  t->minor = str_id(themes[no].minor);
  t->major_ea = str_id(!strcmp(themes[no].major, "Georgia") || !strcmp(themes[no].major, "游明朝") ? "游明朝" : "游ゴシック");
  t->minor_ea = str_id(!strcmp(themes[no].minor, "游明朝") ? "游明朝" : "游ゴシック");
  d->s.theme_no = no;
}
void deck_theme(Deck *d, int no) {
  Slide **old = d->s.lay;
  int i, n = d->s.nlay;
  no = CLAMP(no, 0, ntheme - 1);
  theme_set(d, no);
  make_layouts(d, no);
  for (i = 0; i < d->s.n; i++) {
    Slide *s = slide_w(d, i);
    const Slide *o = s->lay < n ? old[s->lay] : NULL;
    int l = o ? lay_by_type(d, str_get(o->type)) : 0;
    if (o && !l && strcmp(str_get(o->type), "title")) l = 1;
    lay_from(s, o, d->s.lay[l], 0);
    s->lay = l;
  }
  for (i = 0; i < n; i++) slide_unref(old[i]);
  free(old);
}
static void scale_slide(Slide *s, float kx, float ky) {
  int i, j;
  for (i = 0; i < s->n; i++) {
    Shape *a = &s->s[i];
    float k = fminf(kx, ky);
    if (a->kind == K_PIC || a->rot) {
      float cx = (a->x + a->w / 2) * kx, cy = (a->y + a->h / 2) * ky;
      a->w *= k;
      a->h *= k;
      a->x = cx - a->w / 2;
      a->y = cy - a->h / 2;
    }
    else {
      a->x *= kx;
      a->y *= ky;
      a->w *= kx;
      a->h *= ky;
    }
    if (a->tb) {
      for (j = 0; j < a->tb->cols; j++) a->tb->cw[j] *= kx;
      for (j = 0; j < a->tb->rows; j++) a->tb->rh[j] *= ky;
    }
  }
}
void deck_size(Deck *d, float w, float h) {
  int i;
  float kx = w / d->s.w, ky = h / d->s.h;
  d->s.w = w;
  d->s.h = h;
  for (i = 0; i < d->s.n; i++) scale_slide(slide_w(d, i), kx, ky);
  for (i = 0; i < d->s.nlay; i++) {
    Slide *o = d->s.lay[i], *l = slide_dup(o);
    slide_unref(o);
    l->rev = ++d->rev_next;
    scale_slide(l, kx, ky);
    d->s.lay[i] = l;
  }
}

/* ── the deck and its history ──────────────────────────────────────── */
static State st_dup(const State *a) {
  State s = *a;
  int i;
  s.s = xrealloc(NULL, sizeof(Slide *) * (size_t)(a->n + 1));
  s.lay = xrealloc(NULL, sizeof(Slide *) * (size_t)(a->nlay + 1));
  for (i = 0; i < a->n; i++) (s.s[i] = a->s[i])->ref++;
  for (i = 0; i < a->nlay; i++) (s.lay[i] = a->lay[i])->ref++;
  return s;
}
static void st_free(State *s) {
  int i;
  for (i = 0; i < s->n; i++) slide_unref(s->s[i]);
  for (i = 0; i < s->nlay; i++) slide_unref(s->lay[i]);
  free(s->s);
  free(s->lay);
  memset(s, 0, sizeof *s);
}
Deck *deck_blank(void) {
  Deck *d = xalloc(sizeof *d);
  d->s.w = 960;
  d->s.h = 540;
  theme_set(d, 0);
  d->s.s = xalloc(sizeof(Slide *));
  d->s.lay = xalloc(sizeof(Slide *));
  d->ids = 255;
  return d;
}
Deck *deck_new(void) {
  Deck *d = deck_blank();
  free(d->s.lay);
  make_layouts(d, 0);
  ed_slide_add(d, 0, 0);
  while (d->nundo) st_free(&d->undo[--d->nundo]);
  d->op = 0;
  deck_saved(d);
  return d;
}
void deck_free(Deck *d) {
  if (!d) return;
  st_free(&d->s);
  while (d->nundo) st_free(&d->undo[--d->nundo]);
  while (d->nredo) st_free(&d->redo[--d->nredo]);
  free(d->undo);
  free(d->redo);
  free(d);
}
int deck_dirty(const Deck *d) {
  return d->s.rev != d->saved_rev;
}
void deck_saved(Deck *d) {
  d->saved_rev = d->s.rev;
  d->op = 0;
}
void deck_begin(Deck *d, int op) {
  if (op && op == d->op && d->nundo) {
    d->s.rev = ++d->rev_next;
    return;
  }
  if (d->nundo == MAX_UNDO) {
    st_free(&d->undo[0]);
    memmove(d->undo, d->undo + 1, sizeof(State) * (MAX_UNDO - 1));
    d->nundo--;
  }
  GROW(d->undo, d->nundo);
  d->undo[d->nundo++] = st_dup(&d->s);
  while (d->nredo) st_free(&d->redo[--d->nredo]);
  d->op = op;
  d->s.rev = ++d->rev_next;
  d->has_pend = op == OP_TYPE ? d->has_pend : 0;
}
static int travel(Deck *d, State **from, int *nf, State **to, int *nt) {
  int i, cur;
  if (!*nf) return 0;
  GROW(*to, *nt);
  (*to)[(*nt)++] = d->s;
  State old = d->s;
  d->s = (*from)[--*nf];
  cur = d->s.cur;
  for (i = 0; i < MAX(d->s.n, old.n); i++) if (i >= d->s.n || i >= old.n || d->s.s[i] != old.s[i]) {
      cur = i;  /* show what changed */
      break;
    }
  d->s.cur = CLAMP(cur, 0, MAX(d->s.n - 1, 0));
  d->op = 0;
  d->has_pend = 0;
  deck_check(d);
  return 1;
}
int deck_undo(Deck *d) {
  return travel(d, &d->undo, &d->nundo, &d->redo, &d->nredo);
}
int deck_redo(Deck *d) {
  return travel(d, &d->redo, &d->nredo, &d->undo, &d->nundo);
}
void deck_check(Deck *d) {
  int i, k;
  Slide *s;
  d->s.cur = CLAMP(d->s.cur, 0, MAX(d->s.n - 1, 0));
  s = slide_cur(d);
  for (i = k = 0; i < d->nsel; i++) if (shape_find(s, d->sel[i])) d->sel[k++] = d->sel[i];
  d->nsel = k;
  Body *b = edit_body(d);
  if (!b) d->edit = 0;
  else {
    d->car = fix(b, d->car);
    d->anc = fix(b, d->anc);
  }
}

/* ── slides ────────────────────────────────────────────────────────── */
static void slide_ins(Deck *d, Slide *s, int at) {
  GROW(d->s.s, d->s.n);
  memmove(d->s.s + at + 1, d->s.s + at, sizeof(Slide *) * (size_t)(d->s.n - at));
  d->s.s[at] = s;
  d->s.n++;
  d->s.cur = at;
  sel_clear(d);
}
static void copy_footer(Deck *d, Slide *s, const Slide *from) {
  int i;
  const Slide *l = d->s.lay[s->lay];
  if (from) for (i = 0; i < from->n; i++) if (is_foot(from->s[i].ph)) {
        Shape a = shape_dup(&from->s[i]);
        const Shape *b = lay_ph(l, &a);
        if (b) {
          a.x = b->x;
          a.y = b->y;
          a.w = b->w;
          a.h = b->h;
          memcpy(a.b.lv, b->b.lv, sizeof a.b.lv);
        }
        a.id = 0;
        slide_add(d, s, &a);
      }
}
int ed_slide_add(Deck *d, int at, int lay) {
  deck_begin(d, 0);
  at = CLAMP(at, 0, d->s.n);
  Slide *s = slide_new(d);
  s->lay = CLAMP(lay, 0, d->s.nlay - 1);
  if (d->s.nlay) {
    lay_fill(d, s, d->s.lay[s->lay]);
    if (at > 0) copy_footer(d, s, d->s.s[at - 1]);
  }
  slide_ins(d, s, at);
  return at;
}
void ed_slide_dup(Deck *d) {
  if (!d->s.n) return;
  deck_begin(d, 0);
  Slide *s = slide_dup(slide_cur(d));
  s->id = ++d->ids;
  s->rev = ++d->rev_next;
  slide_ins(d, s, d->s.cur + 1);
}
void ed_slide_del(Deck *d) {
  int c = d->s.cur;
  if (!d->s.n) return;
  deck_begin(d, 0);
  slide_unref(d->s.s[c]);
  memmove(d->s.s + c, d->s.s + c + 1, sizeof(Slide *) * (size_t)(d->s.n - c - 1));
  d->s.n--;
  d->s.cur = MIN(c, MAX(d->s.n - 1, 0));
  sel_clear(d);
}
void ed_slide_move(Deck *d, int a, int b) {
  Slide *s;
  if (a < 0 || a >= d->s.n || b < 0 || b > d->s.n || b == a || b == a + 1) return;
  deck_begin(d, 0);
  s = d->s.s[a];
  if (b > a) {
    b--;
    memmove(d->s.s + a, d->s.s + a + 1, sizeof s * (size_t)(b - a));
  }
  else memmove(d->s.s + b + 1, d->s.s + b, sizeof s * (size_t)(a - b));
  d->s.s[b] = s;
  d->s.cur = b;
}
int ed_slide_paste(Deck *d, const Slide *a, int at) {
  deck_begin(d, 0);
  Slide *s = slide_dup(a);
  s->id = ++d->ids;
  s->rev = ++d->rev_next;
  if (s->lay >= d->s.nlay) s->lay = MIN(1, d->s.nlay - 1);
  slide_ins(d, s, CLAMP(at, 0, d->s.n));
  return d->s.cur;
}
void ed_footer(Deck *d, int num, int date, const char *ftr, int skip) {
  int i, k, t;
  deck_begin(d, 0);
  for (i = 0; i < d->s.n; i++) {
    Slide *s = slide_w(d, i);
    const Slide *l = d->s.lay[s->lay];
    for (k = s->n - 1; k >= 0; k--) if (is_foot(s->s[k].ph)) slide_remove(s, k);
    if (skip && !strcmp(str_get(l->type), "title")) continue;
    for (k = 0; k < l->n; k++) if (is_foot(t = l->s[k].ph) && (t == PH_NUM ? num : t == PH_DATE ? date : *ftr)) {
        Shape a = shape_dup(&l->s[k]);
        a.id = 0;
        if (t == PH_FTR) body_set(&a.b, ftr);
        else {
          Fmt f = fmt_none();
          f.fld = t == PH_NUM ? FLD_NUM : FLD_DATE;
          Ch c = { 0xFFFC, fmt_id(&f) };
          body_set(&a.b, "");
          body_put(&a.b, (Pos) {
            0, 0
          }, &c, 1);
        }
        slide_add(d, s, &a);
      }
  }
}

/* ── selection ─────────────────────────────────────────────────────── */
void sel_clear(Deck *d) {
  d->nsel = 0;
  d->edit = 0;
}
int sel_has(const Deck *d, int id) {
  int i;
  for (i = 0; i < d->nsel; i++) if (d->sel[i] == id) return 1;
  return 0;
}
void sel_add(Deck *d, int id, int toggle) {
  Slide *s = slide_cur(d);
  Shape *a = shape_find(s, id);
  int i, k, has;
  if (!a) return;
  has = sel_has(d, id);
  d->edit = 0;
  for (i = 0; i < s->n; i++) if (s->s[i].id == id || (a->grp && s->s[i].grp == a->grp)) {
      int q = s->s[i].id;
      if (has && toggle) {
        for (k = 0; k < d->nsel; k++) if (d->sel[k] == q) {
            d->sel[k] = d->sel[--d->nsel];
            break;
          }
      }
      else if (!sel_has(d, q) && d->nsel < MAX_SEL) d->sel[d->nsel++] = q;
    }
}
void sel_all(Deck *d) {
  Slide *s = slide_cur(d);
  int i;
  sel_clear(d);
  for (i = 0; s && i < s->n; i++) sel_add(d, s->s[i].id, 0);
}
Rect shape_box(const Shape *s) {
  float a = s->rot * PI_F / 180, c = fabsf(cosf(a)), n = fabsf(sinf(a)), w = s->w * c + s->h * n, h = s->w * n + s->h * c;
  if (!s->rot) return (Rect) {
    s->x, s->y, s->w, s->h
  };
  return (Rect) {
    s->x + (s->w - w) / 2, s->y + (s->h - h) / 2, w, h
  };
}
int sel_box(const Deck *d, Rect *r) {
  int i;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  Slide *s = slide_cur(d);
  for (i = 0; i < d->nsel; i++) {
    Shape *a = shape_find(s, d->sel[i]);
    if (!a) continue;
    Rect b = shape_box(a);
    x0 = fminf(x0, b.x);
    y0 = fminf(y0, b.y);
    x1 = fmaxf(x1, b.x + b.w);
    y1 = fmaxf(y1, b.y + b.h);
  }
  if (x1 < x0) return 0;
  *r = (Rect) {
    x0, y0, x1 - x0, y1 - y0
  };
  return 1;
}
#define EACH_SEL(s, a) for (int i_ = 0; i_ < (s)->n; i_++) for (Shape *a = sel_has(d, (s)->s[i_].id) ? &(s)->s[i_] : NULL; a; a = NULL)
Shape *ed_insert(Deck *d, Shape a) {
  Slide *s;
  Shape *q;
  int i;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  if (a.kind == K_PIC || a.kind == K_TABLE || a.kind == K_CHART) for (i = 0; i < s->n; i++) {
      Shape *p = &s->s[i];
      if (p->kind == K_SHAPE && (p->ph == PH_OBJ || (p->ph == PH_PIC && a.kind == K_PIC)) && !body_len(&p->b)) {      /* it takes the place of an empty placeholder */
        if (a.kind == K_PIC) {
          float k = fminf(p->w / a.w, p->h / a.h);
          a.w *= k;
          a.h *= k;
          a.x = p->x + (p->w - a.w) / 2;
          a.y = p->y + (p->h - a.h) / 2;
        }
        else if (a.kind == K_CHART) {
          a.x = p->x;
          a.y = p->y;
          a.w = p->w;
          a.h = p->h;
        }
        else {
          int k;
          for (k = 0; k < a.tb->cols; k++) a.tb->cw[k] *= p->w / a.w;
          a.x = p->x;
          a.y = p->y;
          a.w = p->w;
        }
        a.ph = p->ph;
        a.phx = p->phx;
        a.id = p->id;
        shape_free(p);
        *p = a;
        sel_clear(d);
        sel_add(d, p->id, 0);
        return p;
      }
    }
  a.id = 0;
  q = slide_add(d, s, &a);
  if (q->tb) table_fit(&d->s, q);
  sel_clear(d);
  sel_add(d, q->id, 0);
  return shape_find(s, d->sel[0]);
}
void ed_delete_sel(Deck *d) {
  Slide *s;
  int i;
  if (!d->nsel) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  for (i = s->n - 1; i >= 0; i--) if (sel_has(d, s->s[i].id)) {
      if (s->s[i].ph == PH_OBJ && s->s[i].kind != K_SHAPE && d->nsel == 1) {
        Shape a = s->s[i];
        const Shape *b = lay_ph(d->s.lay[s->lay], &a);
        if (b) {
          Shape q = shape_dup(b);
          q.id = a.id;
          body_set(&q.b, "");
          shape_free(&s->s[i]);
          s->s[i] = q;
          continue;
        }
      }
      slide_remove(s, i);
    }
  slide_glue(s);
  sel_clear(d);
}
void ed_move(Deck *d, float dx, float dy, int op) {
  Slide *s;
  if (!d->nsel) return;
  deck_begin(d, op);
  s = slide_w(d, d->s.cur);
  EACH_SEL(s, a) {
    a->x += dx;
    a->y += dy;
    if (a->kind == K_LINE) {
      if (a->c0 && !sel_has(d, a->c0)) a->c0 = 0;
      if (a->c1 && !sel_has(d, a->c1)) a->c1 = 0;
    }
  }
  slide_glue(s);
}
void ed_resize(Deck *d, const Slide *from, Rect a, Rect b) {
  Slide *s = slide_w(d, d->s.cur);
  float kx = a.w > .01f ? b.w / a.w : 1, ky = a.h > .01f ? b.h / a.h : 1;
  int j;
  EACH_SEL(s, q) {
    const Shape *o = shape_find(from, q->id);
    if (!o) continue;
    int turn = fabsf(fmodf(fabsf(o->rot), 180) - 90) < 45;
    float w = o->w * fabsf(turn ? ky : kx), h = o->h * fabsf(turn ? kx : ky), cx = b.x + (o->x + o->w / 2 - a.x) * kx, cy = b.y + (o->y + o->h / 2 - a.y) * ky;
    q->w = w;
    q->h = h;
    q->x = cx - w / 2;
    q->y = cy - h / 2;
    q->fh = (uint8_t)(o->fh ^ (kx < 0));
    q->fv = (uint8_t)(o->fv ^ (ky < 0));
    if (q->tb) {
      for (j = 0; j < q->tb->cols; j++) q->tb->cw[j] = o->tb->cw[j] * fabsf(kx);
      for (j = 0; j < q->tb->rows; j++) q->tb->rh[j] = o->tb->rh[j] * fabsf(ky);
      table_fit(&d->s, q);
    }
  }
  slide_glue(s);
}
static void shape_shift(Slide *s, int from, int to) {
  Shape t = s->s[from];
  if (from < to) memmove(s->s + from, s->s + from + 1, sizeof t * (size_t)(to - from));
  else memmove(s->s + to + 1, s->s + to, sizeof t * (size_t)(from - to));
  s->s[to] = t;
}
void ed_order(Deck *d, int how) {
  Slide *s;
  int i, k;
  if (!d->nsel) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  if (how == Z_FRONT) {
    for (i = k = 0; i < s->n - k;) if (sel_has(d, s->s[i].id)) {
        shape_shift(s, i, s->n - 1);
        k++;
      }
      else i++;
  }
  else if (how == Z_BACK) {
    for (i = s->n - 1, k = 0; i >= k;) if (sel_has(d, s->s[i].id)) {
        shape_shift(s, i, 0);
        k++;
      }
      else i--;
  }
  else if (how == Z_UP) {
    for (i = s->n - 2; i >= 0; i--) if (sel_has(d, s->s[i].id) && !sel_has(d, s->s[i + 1].id)) {
        int g = s->s[i + 1].grp, t = i + 1;
        while (g && t + 1 < s->n && s->s[t + 1].grp == g) t++;
        shape_shift(s, i, t);
      }
  }
  else for (i = 1; i < s->n; i++) if (sel_has(d, s->s[i].id) && !sel_has(d, s->s[i - 1].id)) {
        int g = s->s[i - 1].grp, t = i - 1;
        while (g && t > 0 && s->s[t - 1].grp == g) t--;
        shape_shift(s, i, t);
      }
}
void ed_group(Deck *d) {
  Slide *s;
  int i, g, last = -1, k;
  if (d->nsel < 2) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  g = ++d->ids;
  for (i = 0; i < s->n; i++) if (sel_has(d, s->s[i].id)) last = i;
  for (i = k = 0; i <= last - k;) if (sel_has(d, s->s[i].id)) {
      if (s->s[i].grp) anim_drop(s, s->s[i].grp);
      s->s[i].grp = g;
      shape_shift(s, i, last);
      k++;
    }
    else i++;
}
void ed_ungroup(Deck *d) {
  Slide *s;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  EACH_SEL(s, a) if (a->grp) {
    anim_drop(s, a->grp);
    a->grp = 0;
  }
}
void ed_align(Deck *d, int how) {
  Slide *s = slide_cur(d);
  struct {
    int g;
    Rect r;
    float key;
  } u[MAX_SEL], t;
  int n = 0, i, k;
  Rect all;
  if (!sel_box(d, &all)) return;
  for (i = 0; i < s->n && n < MAX_SEL; i++) if (sel_has(d, s->s[i].id)) {
      Shape *a = &s->s[i];
      Rect r = shape_box(a);
      int g = a->grp ? a->grp : a->id;
      for (k = 0; k < n; k++) if (u[k].g == g) break;
      if (k == n) {
        u[n].g = g;
        u[n++].r = r;
      }
      else {
        float x1 = fmaxf(u[k].r.x + u[k].r.w, r.x + r.w), y1 = fmaxf(u[k].r.y + u[k].r.h, r.y + r.h);
        u[k].r.x = fminf(u[k].r.x, r.x);
        u[k].r.y = fminf(u[k].r.y, r.y);
        u[k].r.w = x1 - u[k].r.x;
        u[k].r.h = y1 - u[k].r.y;
      }
    }
  if (n == 1) all = (Rect) {
    0, 0, d->s.w, d->s.h
  };                            /* one thing lines up with the slide */
  if (how >= AR_HDIST && n < 3) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  float sum = 0, at;
  for (i = 0; i < n; i++) {
    u[i].key = how == AR_HDIST ? u[i].r.x + u[i].r.w / 2 : u[i].r.y + u[i].r.h / 2;
    sum += how == AR_HDIST ? u[i].r.w : u[i].r.h;
  }
  if (how >= AR_HDIST) for (i = 1; i < n; i++) for (k = i; k > 0 && u[k].key < u[k - 1].key; k--) {
        t = u[k];
        u[k] = u[k - 1];
        u[k - 1] = t;
      }
  at = how == AR_HDIST ? all.x : all.y;
  sum = ((how == AR_HDIST ? all.w : all.h) - sum) / (float)MAX(n - 1, 1);
  for (i = 0; i < n; i++) {
    Rect r = u[i].r;
    float dx = 0, dy = 0;
    switch (how) {
    case AR_LEFT:
      dx = all.x - r.x;
      break;
    case AR_CENTER:
      dx = all.x + all.w / 2 - r.x - r.w / 2;
      break;
    case AR_RIGHT:
      dx = all.x + all.w - r.x - r.w;
      break;
    case AR_TOP:
      dy = all.y - r.y;
      break;
    case AR_MIDDLE:
      dy = all.y + all.h / 2 - r.y - r.h / 2;
      break;
    case AR_BOTTOM:
      dy = all.y + all.h - r.y - r.h;
      break;
    case AR_HDIST:
      dx = at - r.x;
      at += r.w + sum;
      break;
    case AR_VDIST:
      dy = at - r.y;
      at += r.h + sum;
      break;
    }
    for (k = 0; k < s->n; k++) if (s->s[k].id == u[i].g || s->s[k].grp == u[i].g) {
        s->s[k].x += dx;
        s->s[k].y += dy;
      }
  }
  slide_glue(s);
}
void ed_flip(Deck *d, int v) {
  Rect r;
  Slide *s;
  if (!sel_box(d, &r)) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  EACH_SEL(s, a) {
    if (v) {
      a->fv ^= 1;
      a->y = 2 * r.y + r.h - a->y - a->h;
    }
    else {
      a->fh ^= 1;
      a->x = 2 * r.x + r.w - a->x - a->w;
    }
    a->rot = a->rot ? 360 - a->rot : 0;
  }
  slide_glue(s);
}
void ed_rotate(Deck *d, float deg) {
  Rect r;
  Slide *s;
  if (!sel_box(d, &r)) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  float t = deg * PI_F / 180, c = cosf(t), n = sinf(t), X = r.x + r.w / 2, Y = r.y + r.h / 2;
  EACH_SEL(s, a) {
    float x = a->x + a->w / 2 - X, y = a->y + a->h / 2 - Y;
    a->x = X + x * c - y * n - a->w / 2;
    a->y = Y + x * n + y * c - a->h / 2;
    if (a->kind != K_TABLE) a->rot = fmodf(a->rot + deg + 720, 360);
  }
  slide_glue(s);
}

Clip *clip_copy(const Deck *d) {
  Slide *s = slide_cur(d);
  int i;
  Clip *c;
  if (!s) return NULL;
  c = xalloc(sizeof *c);
  if (!d->nsel) {
    c->slide = slide_dup(s);
    return c;
  }
  c->s = xalloc(sizeof(Shape) * (size_t)d->nsel);
  for (i = 0; i < s->n; i++) if (sel_has(d, s->s[i].id)) c->s[c->n++] = shape_dup(&s->s[i]);
  return c;
}
void clip_free(Clip *c) {
  int i;
  if (!c) return;
  for (i = 0; i < c->n; i++) shape_free(&c->s[i]);
  free(c->s);
  slide_unref(c->slide);
  free(c);
}
void ed_paste(Deck *d, const Clip *c, float off) {
  int i, k, g0 = 0, g1 = 0, *ids;
  Slide *s;
  if (c->slide) {
    ed_slide_paste(d, c->slide, d->s.cur + 1);
    return;
  }
  if (!c->n || !d->s.n) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  sel_clear(d);
  ids = xalloc(sizeof(int) * (size_t)c->n);
  for (i = 0; i < c->n; i++) {
    Shape a = shape_dup(&c->s[i]);
    a.id = 0;
    a.x += off;
    a.y += off;
    if (a.ph && (is_foot(a.ph) || lay_ph(s, &a))) {
      a.ph = 0;
    }
    if (a.grp) {
      if (a.grp != g0) {
        g0 = a.grp;
        g1 = ++d->ids;
      }
      a.grp = g1;
    }
    ids[i] = slide_add(d, s, &a)->id;
  }
  for (i = 0; i < c->n; i++) {
    Shape *a = shape_find(s, ids[i]);
    int c0 = 0, c1 = 0;
    for (k = 0; k < c->n; k++) {
      if (a->c0 && c->s[k].id == a->c0) c0 = ids[k];
      if (a->c1 && c->s[k].id == a->c1) c1 = ids[k];
    }
    a->c0 = c0;
    a->c1 = c1;
    if (d->nsel < MAX_SEL) d->sel[d->nsel++] = a->id;
  }
  free(ids);
}

/* ── editing text ──────────────────────────────────────────────────── */
static Body *body_of(Slide *s, int id, int r, int c) {
  Shape *a;
  if (!s) return NULL;
  if (id == -1) return &s->notes;
  if (!(a = shape_find(s, id))) return NULL;
  if (a->tb) return r >= 0 && c >= 0 && r < a->tb->rows && c < a->tb->cols ? &CELL(a->tb, r, c).b : NULL;
  return a->kind == K_SHAPE ? &a->b : NULL;
}
Body *edit_body(const Deck *d) {
  return d->edit ? body_of(slide_cur(d), d->edit, d->er, d->ec) : NULL;
}
static Body *edit_w(Deck *d) {
  return body_of(slide_w(d, d->s.cur), d->edit, d->er, d->ec);
}
int has_tsel(const Deck *d) {
  return d->edit && pos_cmp(d->car, d->anc) != 0;
}
void tsel(const Deck *d, Pos *a, Pos *b) {
  if (pos_cmp(d->car, d->anc) < 0) {
    *a = d->car;
    *b = d->anc;
  }
  else {
    *a = d->anc;
    *b = d->car;
  }
}
static void edited(Deck *d) {                                                    /* sizes that depend on the text */
  Shape *a = d->edit > 0 ? shape_find(slide_cur(d), d->edit) : NULL;
  TBox t;
  if (!a) return;
  if (a->tb) {
    table_fit(&d->s, a);
    return;
  }
  if (a->b.fit == FIT_SHAPE && shape_tbox(&d->s, a, 0, 0, 1, &t)) {
    float h = t.lay->h + a->b.ins[1] + a->b.ins[3];
    if (a->b.vert == VT_H && geo_text(a).h > 0) {
      h *= a->h / geo_text(a).h;
      if (a->b.anchor == AN_BOTTOM) a->y += a->h - h;
      else if (a->b.anchor == AN_MID) a->y += (a->h - h) / 2;
      a->h = h;
    }
    if (a->b.nowrap && t.lay->w > 0) {
      float w = t.lay->w + a->b.ins[0] + a->b.ins[2] + 1;
      int al = pfmt_full(&a->b, &a->b.p[0]).align;
      if (al == AL_CENTER) a->x += (a->w - w) / 2;
      else if (al == AL_RIGHT) a->x += a->w - w;
      a->w = w;
    }
    tlay_free(t.lay);
  }
}
void ed_edit(Deck *d, int id, int r, int c, int all) {
  Body *b;
  d->op = 0;
  d->has_pend = 0;
  d->edit = 0;
  if (!id) return;
  if (id > 0 && (d->nsel != 1 || d->sel[0] != id)) {
    d->nsel = 1;
    d->sel[0] = id;
  }
  d->edit = id;
  d->er = r;
  d->ec = c;
  if (!(b = edit_body(d))) {
    d->edit = 0;
    return;
  }
  d->car = body_end(b);
  d->anc = all ? (Pos) {
    0, 0
} : d->car;
  d->aff = 0;
}
static uint32_t raw_at(const Body *b, Pos p) {
  const Para *q = &b->p[p.p];
  Fmt f;
  if (!q->n) return q->ef;
  f = *fmt_get(q->t[p.o ? p.o - 1 : 0].f);
  f.fld = 0;
  if (f.link && (p.o == q->n || !p.o || fmt_get(q->t[p.o].f)->link != f.link)) f.link = 0;
  return fmt_id(&f);
}
static uint32_t type_fmt(const Deck *d, const Body *b, Pos p) {
  return d->has_pend ? fmt_id(&d->pend) : raw_at(b, p);
}
static void kill_sel(Deck *d, Body *b) {
  Pos a, e;
  tsel(d, &a, &e);
  body_del(b, a, e);
  d->car = d->anc = a;
}
static void typed(Deck *d, const Ch *t, int n) {
  Body *b = edit_w(d);
  kill_sel(d, b);
  d->car = d->anc = body_put(b, d->car, t, n);
  edited(d);
}
void ed_type(Deck *d, uint32_t c) {
  Body *b = edit_body(d);
  Pos a, e;
  Ch t;
  if (!b) return;
  tsel(d, &a, &e);
  t.c = c;
  t.f = type_fmt(d, b, has_tsel(d) ? (Pos) {
    a.p, a.o + (a.o < b->p[a.p].n)
  } : a);
  deck_begin(d, has_tsel(d) ? 0 : OP_TYPE);
  d->op = OP_TYPE;
  typed(d, &t, 1);
}
void ed_text(Deck *d, const char *s) {
  Body *b = edit_body(d);
  int n;
  Ch *t;
  if (!b) return;
  t = to_ch(s, type_fmt(d, b, d->car), &n, 0);
  deck_begin(d, 0);
  typed(d, t, n);
  free(t);
}
void ed_put(Deck *d, const Ch *t, int n) {
  if (!edit_body(d)) return;
  deck_begin(d, 0);
  typed(d, t, n);
}
void ed_enter(Deck *d) {
  Body *b = edit_body(d);
  Para *p;
  PFmt f;
  if (!b) return;
  p = &b->p[d->car.p];
  f = pfmt_full(b, p);
  deck_begin(d, 0);
  if (!p->n && f.bullet && !has_tsel(d)) {
    b = edit_w(d);
    p = &b->p[d->car.p];
    if (p->pf.lvl > 0) p->pf.lvl--;
    else {
      p->pf.bullet = BU_NONE;
      p->pf.marl = p->pf.indent = 0;
    }
    edited(d);
    return;
  }
  Ch t = { '\n', 0 };
  Fmt keep = *fmt_get(type_fmt(d, b, d->car));
  typed(d, &t, 1);
  b = edit_body(d);
  if (!b->p[d->car.p].n) b->p[d->car.p].ef = fmt_id(&keep);
}
void ed_erase(Deck *d, int dir) {
  Body *b = edit_body(d);
  Pos p = d->car;
  if (!b) return;
  if (has_tsel(d)) {
    deck_begin(d, 0);
    kill_sel(d, edit_w(d));
    edited(d);
    return;
  }
  if (dir < 0 && !p.o) {
    Para *q = &b->p[p.p];
    PFmt f = pfmt_full(b, q);
    if (f.bullet || q->pf.lvl > 0) {
      deck_begin(d, 0);
      q = &edit_w(d)->p[p.p];
      if (f.bullet) {
        q->pf.bullet = BU_NONE;
        q->pf.indent = 0;
        q->pf.marl = 0;
      }
      else q->pf.lvl--;
      edited(d);
      return;
    }
  }
  if (dir > 0) {
    if (p.o < b->p[p.p].n) p.o++;
    else if (p.p + 1 < b->n) {
      p.p++;
      p.o = 0;
    }
    else return;
    d->anc = p;
  }
  else {
    if (p.o) p.o--;
    else if (p.p) {
      p.p--;
      p.o = b->p[p.p].n;
    }
    else return;
    d->anc = p;
  }
  deck_begin(d, OP_ERASE);
  kill_sel(d, edit_w(d));
  edited(d);
}
static void body_fmt(Body *b, Pos a, Pos e, const Fmt *f, int m) {
  int i, k;
  for (i = a.p; i <= e.p; i++) {
    Para *p = &b->p[i];
    int k0 = i == a.p ? a.o : 0, k1 = i == e.p ? e.o : p->n;
    for (k = k0; k < k1; k++) {
      Fmt g = *fmt_get(p->t[k].f);
      fmt_merge(&g, f, m);
      p->t[k].f = fmt_id(&g);
    }
    if (k1 == p->n) {
      Fmt g = *fmt_get(p->ef);
      fmt_merge(&g, f, m);
      p->ef = fmt_id(&g);
    }
  }
}
void ed_fmt(Deck *d, const Fmt *f, int m) {
  Body *b = edit_body(d);
  Pos a, e;
  Slide *s;
  int k;
  if (b && !has_tsel(d)) {
    if (!d->has_pend) {
      d->pend = *fmt_get(raw_at(b, d->car));
      d->has_pend = 1;
    }
    fmt_merge(&d->pend, f, m);
    if (!b->p[d->car.p].n) {
      Fmt keep = d->pend;
      deck_begin(d, 0);
      b = edit_w(d);
      b->p[d->car.p].ef = fmt_id(&keep);
      edited(d);
    }
    return;
  }
  if (b) {
    deck_begin(d, 0);
    tsel(d, &a, &e);
    body_fmt(edit_w(d), a, e, f, m);
    edited(d);
    return;
  }
  if (!d->nsel) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  EACH_SEL(s, q) {
    if (q->tb) {
      for (k = 0; k < q->tb->rows * q->tb->cols; k++) body_fmt(&q->tb->c[k].b, (Pos) {
        0, 0
      }, body_end(&q->tb->c[k].b), f, m);
      table_fit(&d->s, q);
    }
    else if (q->kind == K_SHAPE) body_fmt(&q->b, (Pos) {
      0, 0
    }, body_end(&q->b), f, m);
  }
}
static void para_fmt(Body *b, int a, int e, const PFmt *f, int m) {
  int i;
  for (i = a; i <= e; i++) {
    PFmt *p = &b->p[i].pf;
    if (m & P_ALIGN) p->align = f->align;
    if (m & P_LINE) p->line = f->line;
    if (m & P_BEFORE) p->before = f->before;
    if (m & P_AFTER) p->after = f->after;
    if (m & P_LVL) p->lvl = (int8_t)CLAMP(p->lvl + f->lvl, 0, NLVL - 1);
    if (m & P_BULLET) {
      const PFmt *l = &b->lv[CLAMP(p->lvl, 0, NLVL - 1)].p;
      p->bullet = f->bullet;
      p->bch = f->bch;
      p->numty = f->numty;
      if (f->bullet == BU_NONE) {
        p->indent = 0;
        p->marl = l->bullet ? 0 : INH;
      }
      else if (l->bullet) p->marl = p->indent = INH;
      else {
        p->marl = l->marl + 20;
        p->indent = -20;
      }
    }
  }
}
void ed_pfmt(Deck *d, const PFmt *f, int m) {
  Pos a, e;
  Slide *s;
  int k;
  if (edit_body(d)) {
    deck_begin(d, 0);
    tsel(d, &a, &e);
    para_fmt(edit_w(d), a.p, e.p, f, m);
    edited(d);
    return;
  }
  if (!d->nsel) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  EACH_SEL(s, q) {
    if (q->tb) {
      for (k = 0; k < q->tb->rows * q->tb->cols; k++) para_fmt(&q->tb->c[k].b, 0, q->tb->c[k].b.n - 1, f, m);
      table_fit(&d->s, q);
    }
    else if (q->kind == K_SHAPE) para_fmt(&q->b, 0, q->b.n - 1, f, m);
  }
}
static const Body *look(const Deck *d, Pos *p) {
  const Body *b = edit_body(d);
  Shape *a;
  Pos e;
  *p = (Pos) {
    0, 0
  };
  if (b) {
    tsel(d, p, &e);
    if (has_tsel(d) && p->o < b->p[p->p].n) p->o++;
    return b;
  }
  if (d->nsel && (a = shape_find(slide_cur(d), d->sel[0]))) {
    if (a->tb) return &a->tb->c[0].b;
    if (a->kind == K_SHAPE) return &a->b;
  }
  return NULL;
}
Fmt cur_fmt(const Deck *d) {
  Pos p;
  const Body *b = look(d, &p);
  if (!b) return fmt_none();
  return fmt_full(b, &b->p[p.p], d->edit && d->has_pend ? fmt_id(&d->pend) : raw_at(b, p));
}
PFmt cur_pfmt(const Deck *d) {
  Pos p;
  const Body *b = look(d, &p);
  return b ? pfmt_full(b, &b->p[p.p]) : pf_inh();
}
static int cclass(uint32_t c) {
  return c <= 32 || c == 0x3000 ? 0 : c < 128 && !((c | 32) >= 'a' && (c | 32) <= 'z') && !(c >= '0' && c <= '9') && c != '_' ? 1 : c >= 0x3041 && c <= 0x309F ? 2 : (c >= 0x30A0 && c <= 0x30FF) ? 3 : c >= 0x3001 && c <= 0x3020 && c != 0x3005 ? 1 : is_cjk(c) ? 4 : 5;
}
void word_at(const Body *b, Pos p, Pos *a, Pos *e) {
  const Para *q = &b->p[p.p];
  int k, c;
  *a = *e = p;
  if (!q->n) return;
  k = MIN(p.o, q->n - 1);
  c = cclass(q->t[k].c);
  a->o = k;
  e->o = k + 1;
  while (a->o > 0 && cclass(q->t[a->o - 1].c) == c) a->o--;
  while (e->o < q->n && cclass(q->t[e->o].c) == c) e->o++;
}

/* search: every text of the deck in order, (slide, shape, row, column) */
static Body *nth_text(Slide *s, int k, int *id, int *r, int *c) {
  int i, n;
  for (i = 0; i < s->n; i++) {
    Shape *a = &s->s[i];
    n = a->tb ? a->tb->rows * a->tb->cols : a->kind == K_SHAPE ? 1 : 0;
    if (k < n) {
      *id = a->id;
      *r = a->tb ? k / a->tb->cols : 0;
      *c = a->tb ? k % a->tb->cols : 0;
      return a->tb ? &a->tb->c[k].b : &a->b;
    }
    k -= n;
  }
  return NULL;
}
static uint32_t fold(uint32_t c, int nc) {
  return nc && c < 128 && c >= 'A' && c <= 'Z' ? c | 32 : c;
}
static int match(const Para *p, int o, const Ch *t, int n, int nc) {
  int i;
  if (o + n > p->n) return 0;
  for (i = 0; i < n; i++) if (fold(p->t[o + i].c, nc) != fold(t[i].c, nc)) return 0;
  return 1;
}
int deck_find(Deck *d, const char *q, int nc, int back) {
  int n, i, k, p, o, id, r, c, k0 = -1, found = 0;
  Ch *t = to_ch(q, 0, &n, 0);
  Body *b;
  Pos s0 = { 0, 0 }, s1 = s0;
  struct {
    int sl, id, r, c;
    Pos p;
  } first = {0}, last = {0}, prev = {0}, next = {0}, *w;
  int hp = 0, hn = 0;
  if (!n) {
    free(t);
    return 0;
  }
  if (d->edit > 0) {
    tsel(d, &s0, &s1);
    for (k = 0; (b = nth_text(slide_cur(d), k, &id, &r, &c)); k++) if (b == edit_body(d)) k0 = k;
  }
  for (i = 0; i < d->s.n; i++) for (k = 0; (b = nth_text(d->s.s[i], k, &id, &r, &c)); k++) for (p = 0; p < b->n; p++) for (o = 0; o + n <= b->p[p].n; o++) if (match(&b->p[p], o, t, n, nc)) {
            Pos x = { p, o };
            int cmp = i != d->s.cur ? (i < d->s.cur ? -1 : 1) : k != k0 ? (k < k0 ? -1 : 1) : back ? (pos_cmp(x, s0) < 0 ? -1 : 1) : pos_cmp(x, s1) < 0 ? -1 : 1;
#define SET(v) do { v.sl = i; v.id = id; v.r = r; v.c = c; v.p = x; } while (0)
            if (!found++) SET(first);
            SET(last);
            if (cmp < 0) {
              SET(prev);
              hp = 1;
            }
            else if (!hn) {
              SET(next);
              hn = 1;
            }
          }
  free(t);
  if (!found) return 0;
  w = back ? (hp ? &prev : &last) : hn ? &next : &first;
  d->s.cur = w->sl;
  sel_clear(d);
  ed_edit(d, w->id, w->r, w->c, 0);
  d->anc = w->p;
  d->car = (Pos) {
    w->p.p, w->p.o + n
  };
  return found;
}
int ed_replace_all(Deck *d, const char *q, const char *w, int nc) {
  int n, i, k, p, o, id, r, c, cnt = 0, m;
  Ch *t = to_ch(q, 0, &n, 0), *u;
  Body *b;
  if (!n) {
    free(t);
    return 0;
  }
  u = to_ch(w, 0, &m, 0);
  for (i = 0; i < d->s.n; i++) {
    int hit = 0;
    for (k = 0; !hit && (b = nth_text(d->s.s[i], k, &id, &r, &c)); k++) for (p = 0; p < b->n; p++) for (o = 0; o + n <= b->p[p].n; o++) hit |= match(&b->p[p], o, t, n, nc);
    if (!hit) continue;
    if (!cnt) deck_begin(d, 0);
    Slide *s = slide_w(d, i);
    for (k = 0; (b = nth_text(s, k, &id, &r, &c)); k++) for (p = 0; p < b->n; p++) for (o = 0; o + n <= b->p[p].n;) if (match(&b->p[p], o, t, n, nc)) {
            int j;
            uint32_t f = b->p[p].t[o].f;
            for (j = 0; j < m; j++) u[j].f = f;
            body_del(b, (Pos) {
              p, o
            }, (Pos) {
              p, o + n
            });
            put(&b->p[p], o, u, m);
            o += m;
            cnt++;
          }
          else o++;
    for (k = 0; k < s->n; k++) if (s->s[k].tb) table_fit(&d->s, &s->s[k]);
  }
  free(t);
  free(u);
  deck_check(d);
  return cnt;
}

/* ── tables: editing ───────────────────────────────────────────────── */
static Shape *sel_table(const Deck *d) {
  Shape *a = d->nsel == 1 ? shape_find(slide_cur(d), d->sel[0]) : NULL;
  return a && a->tb ? a : NULL;
}
static void unmerge(Table *t, int r, int c) {
  Cell *m = &CELL(t, r, c);
  int i, k, rs = m->rs, cs = m->cs;
  for (i = r; i < r + rs && i < t->rows; i++) for (k = c; k < c + cs && k < t->cols; k++) CELL(t, i, k).cs = CELL(t, i, k).rs = 1;
}
static void unmerge_all(Table *t) {
  int i;
  for (i = 0; i < t->rows * t->cols; i++) t->c[i].cs = t->c[i].rs = 1;
}
static int merge_deep(const Table *t, int r, int c, int right) {   /* how many columns or rows a merge takes in, 0 = it cannot: one cell as long as ours, or single cells */
  const Cell *m = &CELL(t, r, c), *o;
  int i, n = right ? m->rs : m->cs;
  if (!m->cs || (right ? c + m->cs >= t->cols : r + m->rs >= t->rows)) return 0;
  o = right ? &CELL(t, r, c + m->cs) : &CELL(t, r + m->rs, c);
  if (o->cs && (right ? o->rs : o->cs) == n) return right ? o->cs : o->rs;
  for (i = 0; i < n; i++) {
    o = right ? &CELL(t, r + i, c + m->cs) : &CELL(t, r + m->rs, c + i);
    if (o->cs != 1 || o->rs != 1) return 0;
  }
  return 1;
}
int ed_table(Deck *d, int op) {
  Shape *a = sel_table(d);
  Table *t;
  int r, c, i, k;
  if (!a || !d->edit) return 0;
  t = a->tb;
  r = d->er;
  c = d->ec;
  if ((op == TB_DEL_ROW && t->rows == 1) || (op == TB_DEL_COL && t->cols == 1)) {
    ed_delete_sel(d);
    return 1;
  }
  if ((op <= TB_ROW_BELOW && t->rows >= TBL_MAX) || ((op == TB_COL_LEFT || op == TB_COL_RIGHT) && t->cols >= TBL_MAX)) return 0;
  if ((op == TB_MERGE_RIGHT || op == TB_MERGE_DOWN) && !merge_deep(t, r, c, op == TB_MERGE_RIGHT)) return 0;
  if (op == TB_SPLIT && CELL(t, r, c).cs == 1 && CELL(t, r, c).rs == 1) return 0;
  deck_begin(d, 0);
  a = shape_find(slide_w(d, d->s.cur), a->id);
  t = a->tb;
  if (op <= TB_ROW_BELOW || op == TB_DEL_ROW) {
    int del = op == TB_DEL_ROW, at = op == TB_ROW_BELOW ? r + 1 : r, n = t->cols;
    if (r && !del) at = MAX(at, 0);
    unmerge_all(t);
    if (del) {
      for (k = 0; k < n; k++) body_free(&CELL(t, r, k).b);
      memmove(t->c + r * n, t->c + (r + 1) * n, sizeof(Cell) * (size_t)((t->rows - r - 1) * n));
      memmove(t->rh + r, t->rh + r + 1, sizeof(float) * (size_t)(t->rows - r - 1));
      t->rows--;
      d->er = MIN(r, t->rows - 1);
    }
    else {
      Cell *q = xalloc(sizeof(Cell) * (size_t)n);
      for (k = 0; k < n; k++) {
        q[k] = CELL(t, r, k);
        q[k].b = body_dup(&CELL(t, r, k).b);
        body_set(&q[k].b, "");
      }
      t->c = xrealloc(t->c, sizeof(Cell) * (size_t)((t->rows + 1) * n));
      t->rh = xrealloc(t->rh, sizeof(float) * (size_t)(t->rows + 1));
      memmove(t->c + (at + 1) * n, t->c + at * n, sizeof(Cell) * (size_t)((t->rows - at) * n));
      memmove(t->rh + at + 1, t->rh + at, sizeof(float) * (size_t)(t->rows - at));
      memcpy(t->c + at * n, q, sizeof(Cell) * (size_t)n);
      t->rh[at] = t->rh[r > at ? at + 1 : r];
      t->rows++;
      free(q);
      d->er = at;
    }
  } else if (op == TB_COL_LEFT || op == TB_COL_RIGHT || op == TB_DEL_COL) {
    int del = op == TB_DEL_COL, at = op == TB_COL_RIGHT ? c + 1 : c, n = t->cols, m = del ? n - 1 : n + 1;
    float w = 0, k2;
    unmerge_all(t);
    Cell *q = xalloc(sizeof(Cell) * (size_t)(t->rows * m));
    float *cw = xalloc(sizeof(float) * (size_t)m);
    for (i = 0; i < n; i++) w += t->cw[i];
    for (i = 0; i < t->rows; i++) for (k = 0; k < m; k++) if (del) {
          q[i * m + k] = CELL(t, i, k < c ? k : k + 1);
        }
        else if (k == at) {
          q[i * m + k] = CELL(t, i, c);
          q[i * m + k].b = body_dup(&CELL(t, i, c).b);
          body_set(&q[i * m + k].b, "");
        }
        else q[i * m + k] = CELL(t, i, k < at ? k : k - 1);
    for (k = 0; k < m; k++) cw[k] = del ? t->cw[k < c ? k : k + 1] : k == at ? t->cw[c] : t->cw[k < at ? k : k - 1];
    if (del) for (i = 0; i < t->rows; i++) body_free(&CELL(t, i, c).b);
    for (k2 = 0, k = 0; k < m; k++) k2 += cw[k];
    for (k = 0; k < m; k++) cw[k] *= w / k2;
    free(t->c);
    free(t->cw);
    t->c = q;
    t->cw = cw;
    t->cols = m;
    d->ec = MIN(at, m - 1);
  } else if (op == TB_MERGE_RIGHT || op == TB_MERGE_DOWN) {
    Cell *m = &CELL(t, r, c);
    int right = op == TB_MERGE_RIGHT, more = merge_deep(t, r, c, right), cs = m->cs + (right ? more : 0), rs = m->rs + (right ? 0 : more);
    for (i = r; i < r + rs; i++) for (k = c; k < c + cs; k++) {
        Cell *o = &CELL(t, i, k);
        if (o != m && body_len(&o->b)) {
          Pos e = body_end(&m->b);
          char *s = body_text(&o->b, (Pos) {
            0, 0
          }, body_end(&o->b));
          int n;
          Ch *q = to_ch(s, raw_at(&m->b, e), &n, 0);
          if (body_len(&m->b)) {
            Ch nl = { '\n', 0 };
            e = body_put(&m->b, e, &nl, 1);
          }
          body_put(&m->b, e, q, n);
          free(q);
          free(s);
          body_set(&o->b, "");
        }
      }
    for (i = r; i < r + rs; i++) for (k = c; k < c + cs; k++) CELL(t, i, k).cs = CELL(t, i, k).rs = 0;
    m->cs = (uint8_t)cs;
    m->rs = (uint8_t)rs;
  } else unmerge(t, r, c);
  table_fit(&d->s, a);
  ed_edit(d, a->id, d->er, d->ec, 0);
  return 1;
}
int ed_tab_cell(Deck *d, int dir) {
  Shape *a = sel_table(d);
  int k, n;
  if (!a || !d->edit) return 0;
  n = a->tb->rows * a->tb->cols;
  k = d->er * a->tb->cols + d->ec;
  do k += dir;
  while (k >= 0 && k < n && !a->tb->c[k].cs);
  if (k < 0) return 1;
  if (k >= n) {
    int r = d->er, c = a->tb->cols;
    if (!ed_table(d, TB_ROW_BELOW)) return 1;
    ed_edit(d, d->sel[0], r + 1, 0, 0);
    (void)c;
    return 1;
  }
  ed_edit(d, a->id, k / a->tb->cols, k % a->tb->cols, 1);
  return 1;
}
void ed_cell_fill(Deck *d, Color c) {
  Shape *a = sel_table(d);
  int i;
  if (!a) return;
  deck_begin(d, 0);
  a = shape_find(slide_w(d, d->s.cur), a->id);
  if (d->edit) CELL(a->tb, d->er, d->ec).fill = solid(c);
  else for (i = 0; i < a->tb->rows * a->tb->cols; i++) a->tb->c[i].fill = solid(c);
}

/* ── animation timing ──────────────────────────────────────────────── */
static void sched(const Slide *s, int i, int *step, float *t0) {
  int k;
  float b = 0, e = 0;
  *step = 0;
  *t0 = 0;
  for (k = 0; k <= i; k++) {
    const Anim *a = &s->an[k];
    if (a->start == ST_CLICK) {
      ++*step;
      b = e = 0;
    }
    else if (a->start == ST_AFTER) b = e;
    *t0 = b + a->delay;
    e = fmaxf(e, *t0 + a->dur);
  }
}
int anim_steps(const Slide *s) {
  int i, n = 0;
  for (i = 0; i < s->na; i++) n += s->an[i].start == ST_CLICK;
  return n;
}
float anim_len(const Slide *s, int step) {
  int i, k;
  float t, m = 0;
  for (i = 0; i < s->na; i++) {
    sched(s, i, &k, &t);
    if (k == step) m = fmaxf(m, t + s->an[i].dur);
  }
  return m;
}
static int hits(const Anim *a, int id, int grp, int para) {
  return (a->target == id || (grp && a->target == grp)) && (a->para < 0 || a->para == para);
}
int anim_targets(const Slide *s, int id, int grp, int para) {
  int i;
  for (i = 0; i < s->na; i++) if ((s->an[i].target == id || (grp && s->an[i].target == grp)) && (para == -2 ? s->an[i].para >= 0 : s->an[i].para == para)) return 1;
  return 0;
}
AState anim_state(const Slide *s, int id, int grp, int para, int step, float t) {
  AState r = { 1, 1, 0, 0, 1, 0, 0, 1, DIR_R };
  int i, k, first = 1;
  for (i = 0; i < s->na; i++) {
    const Anim *a = &s->an[i];
    float t0, p, q;
    if (!hits(a, id, grp, para)) continue;
    if (first && a->cls != AN_EMPH) {
      r.vis = a->cls != AN_ENTR;
      first = 0;
    }
    sched(s, i, &k, &t0);
    if (k > step || (k == step && t < t0)) continue;
    p = k < step || a->dur <= 0 ? 1 : CLAMP((t - t0) / a->dur, 0, 1);
    if (a->cls == AN_EMPH) {
      if (a->fx == FX_SPIN) r.rot += 360 * p;
      else if (a->fx == FX_GROW) r.sc *= 1 + .5f * p;
      else if (a->fx == FX_FADE) r.al *= 1 - .5f * p;
      else r.sc *= 1 + .12f * sinf(p * PI_F);
      continue;
    }
    r.al = 1;
    r.dx = r.dy = 0;
    r.sc = 1;
    r.rot = 0;
    r.c0 = 0;
    r.c1 = 1;
    r.vis = 1;
    if (a->cls == AN_EXIT) {
      r.vis = p < 1;
      p = 1 - p;
    }
    q = 1 - (1 - p) * (1 - p);
    if (p >= 1) continue;   /* q: slows down */
    static const float mx[4] = { -1, 0, 1, 0 }, my[4] = { 0, -1, 0, 1 };
    int dir = a->dir & 3;
    switch (a->fx) {
    case FX_APPEAR:
      if (a->cls == AN_EXIT) r.vis = p >= 1;
      break;
    case FX_FADE:
    case FX_PULSE:
      r.al = p;
      break;
    case FX_FLY:
      r.dx = -mx[dir] * (1 - q);
      r.dy = -my[dir] * (1 - q);
      break;
    case FX_FLOAT:
      r.al = p;
      r.dx = -mx[dir] * .08f * (1 - q);
      r.dy = -my[dir] * .08f * (1 - q);
      break;
    case FX_ZOOM:
    case FX_GROW:
      r.sc = fmaxf(q, .001f);
      r.al = fminf(p * 2, 1);
      break;
    case FX_WIPE:
      r.cdir = (uint8_t)dir;
      r.c0 = 0;
      r.c1 = p;
      break;
    case FX_SPIN:
      r.rot = -180 * (1 - q);
      r.al = p;
      r.sc = fmaxf(q, .001f);
      break;
    }
  }
  return r;
}
void ed_anim(Deck *d, int cls, int fx, int by) {
  Slide *s;
  int i, k, first = 1, done[MAX_SEL], nd = 0;
  if (!d->nsel) return;
  deck_begin(d, 0);
  s = slide_w(d, d->s.cur);
  for (i = 0; i < s->n; i++) if (sel_has(d, s->s[i].id)) {
      Shape *a = &s->s[i];
      int t = a->grp ? a->grp : a->id, n = by && !a->grp && a->kind == K_SHAPE && body_len(&a->b) ? a->b.n : 0;
      for (k = 0; k < nd && done[k] != t; k++) {} if (k < nd) continue;
      done[nd++] = t;
      if (cls < 0) {
        anim_drop(s, t);
        continue;
      }
      for (k = n ? 0 : -1; k < n; k++) {
        if (n && !a->b.p[k].n) continue;
        Anim q = { t, k, (uint8_t)cls, (uint8_t)fx, fx == FX_WIPE ? DIR_R : DIR_U, (uint8_t)(first || (n && k > 0) ? ST_CLICK : ST_WITH), fx == FX_APPEAR ? 0 : cls == AN_EMPH ? 1 : .5f, 0 };
        first = 0;
        GROW(s->an, s->na);
        s->an[s->na++] = q;
      }
    }
}

/* ── the sample ────────────────────────────────────────────────────── */
static Slide *smp(Deck *d, int lay, const char *title, const char *body, const char *notes) {
  ed_slide_add(d, d->s.n, lay);
  Slide *s = d->s.s[d->s.n - 1];
  if (title && s->n) body_set(&s->s[0].b, title);
  if (body && s->n > 1) body_set(&s->s[1].b, body);
  body_set(&s->notes, notes);
  s->tr.type = TR_FADE;
  return s;
}
Deck *deck_sample(void) {
  Deck *d = deck_blank();
  Slide *s;
  int i;
  Shape a, *p[4];
  free(d->s.lay);
  make_layouts(d, 1);
  theme_set(d, 1);
  smp(d, 0, "オーロラを見に行こう", "しくみ・時期・撮り方の小さなガイド", "あいさつと自己紹介。写真を 1 枚見せてから始める。");
  s = smp(d, 1, "今日の内容", "オーロラのしくみ\n\t太陽風と地球の磁場\n\t色のちがいが生まれる理由\nいつ、どこで見られるか\n写真に残すコツ\n安全とマナー", "全体で 15 分。質問は最後にまとめて受ける。");
  s->tr.type = TR_PUSH;
  d->sel[0] = s->s[1].id;
  d->nsel = 1;
  ed_anim(d, AN_ENTR, FX_FADE, 1);
  s = smp(d, 5, "太陽から夜空まで", NULL, "左から順に説明。図形はクリックで 1 つずつ出る。");
  {
    static const char *const t[4] = { "太陽風", "地球の磁場", "大気と衝突", "発光!" };
    static const int c[4] = { TC_A4, TC_A1, TC_A5, TC_A2 };
    for (i = 0; i < 4; i++) {
      a = shape_make(K_SHAPE, i == 3 ? geo_find("star8") : G_ROUND, 73 + (float)i * 211, 205, 170, i == 3 ? 150 : 120);
      if (i == 3) a.y -= 15;
      a.fill = solid(TC(c[i]));
      a.sh.on = 1;
      shape_label(&a, t[i]);
      a.b.lv[0].f.b = T_ON;
      a.b.lv[0].f.size = 220;
      p[i] = slide_add(d, s, &a);
      d->sel[i] = p[i]->id;
    }
    for (i = 0; i < 3; i++) {
      a = shape_make(K_LINE, geo_find("straightConnector1"), 0, 0, 10, 10);
      a.line.c = TC(TC_DK2);
      a.line.w = 3;
      a.line.tail = EN_ARROW;
      a.c0 = d->sel[i];
      a.s0 = 3;
      a.c1 = d->sel[i + 1];
      a.s1 = 1;
      slide_add(d, s, &a);
    }
    slide_glue(s);
    a = shape_make(K_SHAPE, G_RECT, 73, 390, 814, 44);
    a.fill = solid(C_NONE);
    shape_label(&a, "酸素は緑と赤、窒素は青と紫に光ります。");
    ink(&a, TC(TC_DK1));
    a.b.lv[0].f.size = 220;
    slide_add(d, s, &a);
    for (i = 0; i < 4; i++) {
      Anim q = { d->sel[i], -1, AN_ENTR, i == 3 ? FX_ZOOM : FX_FLY, DIR_U, ST_CLICK, .5f, 0 };
      GROW(s->an, s->na);
      s->an[s->na++] = q;
    }
  }
  s = smp(d, 5, "晴れた夜の日数 (月平均)", NULL, "9 月と 3 月が狙い目。");
  {
    static const char *const m[] = { "9月", "10月", "11月", "12月", "1月", "2月", "3月" }, *const n[] = { "トロムソ", "フェアバンクス", "イエローナイフ" };
    static const double v[] = { 6, 8, 7, 7, 7, 9, 11, 9, 10, 9, 9, 11, 12, 13, 8, 11, 8, 10, 12, 13, 14 };
    Chart *c = chart_new(CH_COL, 3, 7);
    for (i = 0; i < 3; i++) c->sname[i] = str_id(n[i]);
    for (i = 0; i < 7; i++) c->cname[i] = str_id(m[i]);
    memcpy(c->v, v, sizeof v);
    a = shape_make(K_CHART, G_RECT, 66, 134, 828, 344);
    a.fill = solid(C_NONE);
    a.ch = c;
    slide_add(d, s, &a);
  }
  s = smp(d, 5, "撮影の設定", NULL, "三脚は必須。手袋も忘れずに。");
  {
    static const char *const t[] = { "場面", "絞り", "シャッター", "ISO", "うすい光", "F2.8", "15 秒", "3200", "ふつう", "F2.8", "8 秒", "1600", "明るく速い", "F2.8", "2 秒", "1600", "月明かり", "F4", "8 秒", "800" };
    a = shape_make(K_TABLE, G_RECT, 73, 150, 814, 250);
    a.fill = solid(C_NONE);
    a.tb = table_new(5, 4, 814, 50);
    for (i = 0; i < 20; i++) body_set(&a.tb->c[i].b, t[i]);
    slide_add(d, s, &a);
  }
  s = smp(d, 3, "安全とマナー", "真夜中は −20℃ 以下\n\t重ね着と予備の電池\n凍った道は運転をひかえる\n私有地に入らない", "最後に質問を受ける。");
  body_set(&s->s[2].b, "ライトは赤色で足元だけ\nフラッシュは使わない\nごみは持ち帰る");
  s->tr.type = TR_WIPE;
  s->tr.dir = DIR_R;
  s = smp(d, 2, "空を見上げてみよう", "ありがとうございました", "");
  s->tr.type = TR_ZOOM;
  ed_footer(d, 1, 0, "オーロラ入門", 1);
  d->s.title = str_id("オーロラを見に行こう");
  d->s.cur = 0;
  sel_clear(d);
  while (d->nundo) st_free(&d->undo[--d->nundo]);
  d->op = 0;
  deck_saved(d);
  return d;
}

/* ════════════════════ text layout and drawing ════════════════════ */
int draw_editing;                                      /* the placeholder that shows no prompt */

/* ── pixels ────────────────────────────────────────────────────────── */
/* Signed areas are summed up per pixel; the running sum along a row is the coverage. */
static float *A;
static size_t A_cap;
static int A_w, A_h;
static uint8_t *A_row;
static int A_rcap;
static void edge(float x0, float y0, float x1, float y1) {
  float dir = 1, dx, x;
  int y, ye;
  if (y0 == y1) return;
  if (y0 > y1) {
    float t = x0;
    x0 = x1;
    x1 = t;
    t = y0;
    y0 = y1;
    y1 = t;
    dir = -1;
  }
  if (y1 <= 0 || y0 >= (float)A_h) return;
  dx = (x1 - x0) / (y1 - y0);
  x = x0;
  if (y0 < 0) {
    x -= y0 * dx;
    y0 = 0;
  }
  if (y1 > (float)A_h) y1 = (float)A_h;
  ye = (int)ceilf(y1);
  for (y = (int)y0; y < ye; y++) {
    float *a = A + (size_t)y * (size_t)(A_w + 2), dy = fminf((float)y + 1, y1) - fmaxf((float)y, y0), xn = x + dx * dy, d = dy * dir, p = CLAMP(x, 0, (float)A_w), q = CLAMP(xn, 0, (float)A_w), xa = fminf(p, q), xb = fmaxf(p, q), f0 = floorf(xa), f1 = ceilf(xb);
    int i0 = (int)f0, i1 = (int)f1, k;
    A_row[y] = 1;
    if (i1 <= i0 + 1) {
      float m = .5f * (p + q) - f0;
      a[i0] += d - d * m;
      a[i0 + 1] += d * m;
    }
    else {
      float s = 1 / (xb - xa), xf = xa - f0, a0 = .5f * s * (1 - xf) * (1 - xf), e = xb - f1 + 1, am = .5f * s * e * e;
      a[i0] += d * a0;
      if (i1 == i0 + 2) a[i0 + 1] += d * (1 - a0 - am);
      else {
        float a1 = s * (1.5f - xf), a2;
        a[i0 + 1] += d * (a1 - a0);
        for (k = i0 + 2; k < i1 - 1; k++) a[k] += d * s;
        a2 = a1 + (float)(i1 - i0 - 3) * s;
        a[i1 - 1] += d * (1 - a2 - am);
      }
      a[i1] += d * am;
    }
    x = xn;
  }
}
static void curve(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) {
  float l = fabsf(x0 - 2 * x1 + x2) + fabsf(y0 - 2 * y1 + y2) + fabsf(x1 - 2 * x2 + x3) + fabsf(y1 - 2 * y2 + y3), px = x0, py = y0;
  int n = CLAMP((int)(sqrtf(l) * .9f) + 1, 1, 64), i;
  for (i = 1; i <= n; i++) {
    float t = (float)i / (float)n, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t, x = a * x0 + b * x1 + c * x2 + d * x3, y = a * y0 + b * y1 + c * y2 + d * y3;
    edge(px, py, x, y);
    px = x;
    py = y;
  }
}
static inline void over(uint8_t *d, const uint8_t *s, unsigned cov) {            /* cov 0..256 */
  unsigned a = s[3] * cov, ia = 65280 - a;
  if (a >= 65280) {
    memcpy(d, s, 4);
    return;
  }
  if (!a) return;
  d[0] = (uint8_t)((s[0] * cov * 255 + d[0] * ia + 32640) / 65280);
  d[1] = (uint8_t)((s[1] * cov * 255 + d[1] * ia + 32640) / 65280);
  d[2] = (uint8_t)((s[2] * cov * 255 + d[2] * ia + 32640) / 65280);
  d[3] = (uint8_t)((a * 255 + d[3] * ia + 32640) / 65280);
}
static void premul(uint32_t c, float al, uint8_t o[4]) {
  float a = CLAMP(al, 0, 1);
  o[0] = (uint8_t)((float)(c >> 16 & 255) * a + .5f);
  o[1] = (uint8_t)((float)(c >> 8 & 255) * a + .5f);
  o[2] = (uint8_t)((float)(c & 255) * a + .5f);
  o[3] = (uint8_t)(255 * a + .5f);
}
static void ramp(const Paint *k, uint8_t lut[256][4]) {
  int i, j;
  for (i = 0; i < 256; i++) {
    float t = (float)i / 255, c[4], u;
    for (j = 0; j + 1 < k->n && k->pos[j + 1] < t; j++) {} int e = MIN(j + 1, k->n - 1);
    u = k->pos[e] > k->pos[j] ? CLAMP((t - k->pos[j]) / (k->pos[e] - k->pos[j]), 0, 1) : 0;
    for (int q = 0; q < 3; q++) c[q] = (float)(k->c[j] >> (16 - 8 * q) & 255) * (1 - u) + (float)(k->c[e] >> (16 - 8 * q) & 255) * u;
    c[3] = (k->al[j] * (1 - u) + k->al[e] * u) * k->alpha;
    for (int q = 0; q < 3; q++) lut[i][q] = (uint8_t)(c[q] * c[3] + .5f);
    lut[i][3] = (uint8_t)(255 * c[3] + .5f);
  }
}
static void sample(const Mip *m, float u, float v, uint8_t o[4]) {
  float x = CLAMP(u * (float)m->w - .5f, 0, (float)m->w - 1), y = CLAMP(v * (float)m->h - .5f, 0, (float)m->h - 1);
  int x0 = (int)x, y0 = (int)y, x1 = MIN(x0 + 1, m->w - 1), y1 = MIN(y0 + 1, m->h - 1), k;
  int fx = (int)((x - (float)x0) * 256), fy = (int)((y - (float)y0) * 256);
  const uint8_t *a = m->px + ((size_t)y0 * (size_t)m->w + (size_t)x0) * 4, *b = m->px + ((size_t)y0 * (size_t)m->w + (size_t)x1) * 4, *c = m->px + ((size_t)y1 * (size_t)m->w + (size_t)x0) * 4, *d = m->px + ((size_t)y1 * (size_t)m->w + (size_t)x1) * 4;
  for (k = 0; k < 4; k++) o[k] = (uint8_t)(((a[k] * (256 - fx) + b[k] * fx) * (256 - fy) + (c[k] * (256 - fx) + d[k] * fx) * fy + 32768) >> 16);
}
void dev_fill(Dev *d, const Path *p, Mat m, const Paint *k) {
  Rect r;
  int x0, y0, x1, y1, i, j = 0, x, y;
  float sx = 0, sy = 0, cx = 0, cy = 0;
  Mat t = mat_mul(d->m, m), g;
  uint8_t c[4], lut[256][4];
  const Mip *mip = NULL;
  int type = k->type;
  if (type == FI_NONE || !p->n || (type == FI_SOLID && k->al[0] * k->alpha <= 0)) return;
  if (d->pdf) {
    pdf_fill(d->pdf, p, t, k);
    return;
  }
  if (!path_box(p, t, &r) || !(r.x < (float)d->w && r.y < (float)d->h && r.x + r.w > 0 && r.y + r.h > 0)) return;
  x0 = (int)floorf(fmaxf(r.x, 0));
  y0 = (int)floorf(fmaxf(r.y, 0));
  x1 = (int)ceilf(fminf(r.x + r.w, (float)d->w));
  y1 = (int)ceilf(fminf(r.y + r.h, (float)d->h));
  if (x1 <= x0 || y1 <= y0) return;
  A_w = x1 - x0;
  A_h = y1 - y0;
  {
    size_t n = (size_t)(A_w + 2) * (size_t)A_h;
    if (n > A_cap) {
      A_cap = n + n / 2;
      free(A);
      A = xalloc(sizeof(float) * A_cap);
    }
    if (A_h > A_rcap) {
      A_rcap = A_h * 2;
      free(A_row);
      A_row = xalloc((size_t)A_rcap);
    }
  }
  t.e -= (float)x0;
  t.f -= (float)y0;
  for (i = 0; i < p->n; i++) {
    const float *q = p->p + j * 2;
    float X, Y;
    switch (p->op[i]) {
    case 'M':
      edge(cx, cy, sx, sy);
      mat_pt(&t, q[0], q[1], &cx, &cy);
      sx = cx;
      sy = cy;
      j++;
      break;
    case 'L':
      mat_pt(&t, q[0], q[1], &X, &Y);
      edge(cx, cy, X, Y);
      cx = X;
      cy = Y;
      j++;
      break;
    case 'C': {
      float a, b, e, f;
      mat_pt(&t, q[0], q[1], &a, &b);
      mat_pt(&t, q[2], q[3], &e, &f);
      mat_pt(&t, q[4], q[5], &X, &Y);
      curve(cx, cy, a, b, e, f, X, Y);
      cx = X;
      cy = Y;
      j += 3;
      break;
    }
    default:
      edge(cx, cy, sx, sy);
      cx = sx;
      cy = sy;
    }
  }
  edge(cx, cy, sx, sy);
  g = mat_inv(mat_mul(t, k->g));
  if (type == FI_IMAGE) {
    Image *im = image_ready(k->img);
    float s;
    if (!im) type = FI_SOLID;
    else {
      s = fmaxf(hypotf(g.a * (float)im->w, g.b * (float)im->h), hypotf(g.c * (float)im->w, g.d * (float)im->h));
      for (i = 0; i + 1 < im->nmip && s > 1.4f; i++) s /= 2;
      mip = &im->mip[i];
    }
  }
  if (type == FI_SOLID) premul(k->type == FI_IMAGE ? 0xC8CCD2 : k->c[0], k->type == FI_IMAGE ? k->alpha : k->al[0] * k->alpha, c);
  else if (type != FI_IMAGE) ramp(k, lut);
  for (y = 0; y < A_h; y++) {
    float *a = A + (size_t)y * (size_t)(A_w + 2), s = 0;
    uint8_t *o = d->px + ((size_t)(y + y0) * (size_t)d->w + (size_t)x0) * 4;
    if (!A_row[y]) continue;
    A_row[y] = 0;
    for (x = 0; x < A_w; x++, o += 4) {
      s += a[x];
      float v = fabsf(s);
      unsigned cov = v >= .998f ? 256 : (unsigned)(v * 256 + .3f);
      if (!cov) continue;
      if (type == FI_SOLID) {
        over(o, c, cov);
        continue;
      }
      float u, w;
      mat_pt(&g, (float)x + .5f, (float)y + .5f, &u, &w);
      if (type == FI_IMAGE) {
        uint8_t q[4];
        sample(mip, u, w, q);
        if (k->alpha < 1) cov = (unsigned)((float)cov * k->alpha);
        over(o, q, cov);
      }
      else {
        float z = type == FI_LINEAR ? u : hypotf(u - .5f, w - .5f) * 2;
        over(o, lut[(int)(CLAMP(z, 0, 1) * 255 + .5f)], cov);
      }
    }
    memset(a, 0, sizeof(float) * (size_t)(A_w + 2));
  }
}
static Paint paint_of(uint32_t rgb, float al) {
  Paint k;
  memset(&k, 0, sizeof k);
  k.type = FI_SOLID;
  k.n = 1;
  k.c[0] = rgb;
  k.al[0] = al;
  k.alpha = 1;
  k.g = mat_id();
  return k;
}
static Paint fill_paint(const State *st, const Fill *f, float w, float h) {
  Paint k;
  int i;
  memset(&k, 0, sizeof k);
  k.type = f->type;
  k.n = CLAMP(f->n, 1, NSTOP);
  k.alpha = 1;
  k.img = f->img;
  k.g = (Mat) {
    w, 0, 0, h, 0, 0
  };
  for (i = 0; i < k.n; i++) {
    k.c[i] = color_rgb(&st->th, f->c[i]);
    k.al[i] = f->al[i];
    k.pos[i] = f->pos[i];
  }
  if (f->type == FI_IMAGE) k.alpha = f->al[0];
  if (f->type == FI_LINEAR) {
    float a = f->ang * PI_F / 180, c = cosf(a), s = sinf(a), l = fabsf(w * c) + fabsf(h * s);
    k.g = (Mat) {
      c * l, s * l, -s * l, c * l, 0, 0
    };
    k.g.e = w / 2 - (k.g.a + k.g.c) / 2;
    k.g.f = h / 2 - (k.g.b + k.g.d) / 2;
  }
  if (f->type == FI_RADIAL) {
    k.g = (Mat) {
      w * 1.414f, 0, 0, h * 1.414f, -w * .207f, -h * .207f
    };
  }
  return k;
}

/* ── laying out text ───────────────────────────────────────────────── */
static int in_set(uint32_t c, const uint16_t *s) {
  for (; *s; s++) if (*s == c) return 1;
  return 0;
}
static int no_start(uint32_t c) {                      /* gyoto kinsoku */
  static const uint16_t s[] = { 0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x30FB, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF01, 0x309B, 0x309C, 0x30FD, 0x30FE, 0x309D, 0x309E, 0x3005, 0x30FC, 0x2019, 0x201D, 0xFF09, 0x3015, 0xFF3D, 0xFF5D, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x2026, 0x2025,
                                0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0x30F5, 0x30F6, 0x301C, 0xFF5E, 0xFF05, ',', '.', ':', ';', '?', '!', ')', ']', '}', '%', 0
                              };
  return in_set(c, s);
}
static int no_end(uint32_t c) {
  static const uint16_t s[] = { 0x2018, 0x201C, 0xFF08, 0x3014, 0xFF3B, 0xFF5B, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0xFFE5, 0xFF04, '(', '[', '{', 0 };
  return in_set(c, s);
}
static int is_space(uint32_t c) {
  return c == ' ' || c == 0x3000;
}
static int can_break(uint32_t a, uint32_t b) {
  if (is_space(b)) return 0;
  if (is_space(a) || a == '\t') return 1;
  if (a == 0xA0 || b == 0xA0 || no_start(b) || no_end(a)) return 0;
  if (is_cjk(a) || is_cjk(b)) return 1;
  return a == '-' || a == 0x2014 || a == 0x2013 || a == '/';
}

typedef struct {
  int font, ea, b, i, u, s, va;
  float pt;
  uint32_t rgb, hi;
  int link, fld;
} Look;      /* a format with everything looked up */
static int theme_font(const Theme *t, int f, int ea) {
  const char *s = str_get(f);
  if (s[0] == '+' && s[1] == 'm') return s[2] == 'j' ? (ea && t->major_ea ? t->major_ea : t->major) : ea && t->minor_ea ? t->minor_ea : t->minor;
  return f;
}
static Look char_look(const Theme *t, const Body *b, const Para *p, uint32_t id, float scale) {
  Fmt f = fmt_full(b, p, id);
  Look k;
  k.font = theme_font(t, f.font, 0);
  k.ea = f.ea ? theme_font(t, f.ea, 1) : theme_font(t, f.font, 1);
  k.b = f.b == T_ON;
  k.i = f.i == T_ON;
  k.u = f.u == T_ON;
  k.s = f.s == T_ON;
  k.va = f.va;
  k.pt = (float)f.size / 10 * scale;
  k.rgb = color_rgb(t, f.color);
  k.hi = f.hilite == C_NONE ? C_NONE : color_rgb(t, f.hilite);
  k.link = f.link;
  k.fld = f.fld;
  return k;
}
static GRef glyph_of(const Look *k, uint32_t c) {
  return font_glyph(is_cjk(c) || (c >= 0x2010 && c <= 0x2027 && c != 0x2022 && k->ea != k->font && font_glyph(k->font, k->b, k->i, c).face == NULL) ? k->ea : k->font, k->b, k->i, c);
}
static const char *field(int fld, int no) {
  static char s[32];
  if (fld == FLD_NUM) snprintf(s, sizeof s, no > 0 ? "%d" : "#", no);
  else {
    time_t t = time(NULL);
    struct tm *m = localtime(&t);
    snprintf(s, sizeof s, "%d/%d/%d", m->tm_year + 1900, m->tm_mon + 1, m->tm_mday);
  }
  return s;
}
static float str_w(const Look *k, const char *s, float pt) {
  float w = 0;
  int c;
  while ((c = u8_get(&s))) w += glyph_of(k, (uint32_t)c).adv * pt;
  return w;
}
static float ch_w(const Look *k, uint32_t c, float x, int no) {
  float pt = k->va ? k->pt * .66f : k->pt;
  if (c == '\v') return 0;
  if (c == '\t') {
    float n = (floorf(x / 72 + .01f) + 1) * 72;
    return n - x;
  }
  if (c == 0xFFFC) return k->fld ? str_w(k, field(k->fld, no), pt) : 0;
  return glyph_of(k, c).adv * pt;
}
typedef struct {
  const Theme *t;
  const Body *b;
  const Para *p;
  uint32_t id;
  int has;
  float sc;
  Look k;
} LCache;
static const Look *lk(LCache *c, const Para *p, uint32_t id) {
  if (!c->has || c->p != p || c->id != id) {
    c->k = char_look(c->t, c->b, p, id, c->sc);
    c->p = p;
    c->id = id;
    c->has = 1;
  }
  return &c->k;
}
static int number(const Body *b, int i) {
  int n = 0, k, lv = b->p[i].pf.lvl;
  PFmt f = pfmt_full(b, &b->p[i]);
  for (k = i - 1; k >= 0; k--) {
    PFmt g = pfmt_full(b, &b->p[k]);
    if (b->p[k].pf.lvl > lv) continue;
    if (b->p[k].pf.lvl < lv || g.bullet != BU_NUM || g.numty != f.numty) break;
    n++;
  }
  return f.start + n;
}
static void label(const Body *b, int i, char *o, size_t cap) {
  PFmt f = pfmt_full(b, &b->p[i]);
  int n, k;
  *o = 0;
  if (!b->p[i].n) return;
  if (f.bullet == BU_CHAR) {
    k = u8_put(o, f.bch);
    o[k] = 0;
    return;
  }
  if (f.bullet != BU_NUM) return;
  n = number(b, i);
  static const char *const r[] = { "i", "iv", "v", "ix", "x", "xl", "l", "xc", "c" };
  static const int rv[] = { 1, 4, 5, 9, 10, 40, 50, 90, 100 };
  char t[40] = "";
  switch (f.numty) {
  case 1:
    snprintf(o, cap, "%d)", n);
    break;
  case 2:
    snprintf(o, cap, "%c.", 'A' + (n - 1) % 26);
    break;
  case 3:
    snprintf(o, cap, "%c.", 'a' + (n - 1) % 26);
    break;
  case 4:
    for (k = 8, n = MIN(n, 300); k >= 0; k--) while (n >= rv[k] && strlen(t) < 30) {
        strcat(t, r[k]);
        n -= rv[k];
      }
    snprintf(o, cap, "%s.", t);
    break;
  case 5:
    if (n <= 20) {
      k = u8_put(o, 0x2460 + (uint32_t)n - 1);
      o[k] = 0;
    }
    else snprintf(o, cap, "%d", n);
    break;
  default:
    snprintf(o, cap, "%d.", n);
  }
}
static void add_line(TLay *L, TLine l) {
  if (L->n % 32 == 0) L->l = xrealloc(L->l, sizeof(TLine) * (size_t)(L->n + 32));
  L->l[L->n++] = l;
}
static void metrics(LCache *c, const Para *p, int a, int b, float *asc, float *h) {
  int i;
  float as, ht;
  *asc = *h = 0;
  for (i = a; i < b || i == a; i++) {
    uint32_t f = i < p->n ? p->t[i].f : p->ef;
    if (i > a && f == p->t[i - 1].f) continue;
    const Look *k = lk(c, p, f);
    font_metrics(k->font, k->b, k->i, &as, &ht);
    if (ht * k->pt > *h) {
      *h = ht * k->pt;
    }
    if (as * k->pt > *asc) *asc = as * k->pt;
  }
}
static TLay *lay(const Theme *t, const Body *b, float w, float H, int no, float sc) {
  TLay *L = xalloc(sizeof *L);
  int i;
  float y = 0, cw = b->cols > 1 ? (w - 18 * (float)(b->cols - 1)) / (float)b->cols : w;
  LCache c = { t, b, NULL, 0, 0, sc, {0} };
  L->scale = sc;
  for (i = 0; i < b->n; i++) {
    const Para *p = &b->p[i];
    PFmt f = pfmt_full(b, p);
    char lb[48];
    int a = 0, first = 1, L0 = L->n;
    float left = f.marl * sc, ind = f.indent * sc, bw = 0;
    label(b, i, lb, sizeof lb);
    if (*lb) {
      const Look *k = lk(&c, p, p->n ? p->t[0].f : p->ef);
      bw = str_w(k, lb, k->pt) + k->pt * .2f;
    }
    {
      float bf = f.before < 0 ? 0 : f.before;
      if (i) y += bf * sc;
    }
    do {
      float x0 = first ? fmaxf(*lb ? fmaxf(left, left + ind + bw) : left + ind, 0) : fmaxf(left, 0), av = b->nowrap ? 1e6f : fmaxf(cw - x0, 8), x = 0, bx = 0, sw = 0;
      int k, br = -1, e = p->n, end = 1;
      TLine l;
      memset(&l, 0, sizeof l);
      for (k = a; k < p->n; k++) {
        uint32_t u = p->t[k].c;
        float q;
        if (u == '\v') {
          e = k + 1;
          end = 2;
          break;
        }
        q = ch_w(lk(&c, p, p->t[k].f), u, x, no);
        if (k > a && can_break(p->t[k - 1].c, u)) {
          br = k;
          bx = sw;
        }
        if (x + q > av + .01f && k > a && !is_space(u)) {
          if (br > a) {
            e = br;
            x = bx;
          }
          else {
            e = k;
          }
          sw = br > a ? bx : x;
          end = 0;
          break;
        }
        x += q;
        if (!is_space(u)) sw = x;
      }
      l.p = i;
      l.a = a;
      l.b = e;
      l.end = (uint8_t)end;
      l.w = sw;
      l.x = x0;
      l.avail = b->nowrap ? sw : av;
      metrics(&c, p, a, e, &l.asc, &l.h);
      if (f.line >= 0) {
        float h = l.h * f.line / 100;
        l.asc += h - l.h;
        l.h = h;
      }
      else {
        float h = -f.line * sc;
        l.asc *= h / fmaxf(l.h, .01f);
        l.h = h;
      }
      l.y = y;
      y += l.h;
      if (sw + x0 > L->w) L->w = sw + x0;
      add_line(L, l);
      a = e;
      first = 0;
      if (end == 2 && a == p->n) {
        l.a = l.b = a;
        l.w = 0;
        l.end = 1;
        l.x = fmaxf(left, 0);
        l.y = y;
        y += l.h;
        add_line(L, l);
      }
    } while (a < p->n);
    y += (f.after < 0 ? 0 : f.after) * sc;
    (void)L0;
  }
  L->h = y;
  if (b->cols > 1 && H > 0) {
    float top = 0, big = 0;
    int col = 0;
    for (i = 0; i < L->n; i++) {
      TLine *l = &L->l[i];
      if (l->y - top + l->h > H + .5f && col + 1 < b->cols && l->y > top) {
        top = l->y;
        col++;
      }
      l->y -= top;
      l->col = col;
      l->x += (float)col * (cw + 18);
      big = fmaxf(big, l->y + l->h);
    }
    L->h = big;
  }
  {
    float W = cw;
    if (b->nowrap) W = w > 0 ? w : L->w;
    for (i = 0; i < L->n; i++) {
      TLine *l = &L->l[i];
      int al = pfmt_full(b, &b->p[l->p]).align;
      float room = b->nowrap ? W - (l->x - (float)l->col * (cw + 18)) - l->w : l->avail - l->w;
      if (al == AL_CENTER) l->x += room / 2;
      else if (al == AL_RIGHT) l->x += room;
    }
  }
  return L;
}
TLay *text_layout(const Theme *t, const Body *b, float w, float h, int no) {
  static const float s[] = { 1, .94f, .88f, .82f, .76f, .7f, .64f, .58f, .52f, .46f, .4f, .34f, .28f, .22f };
  int i;
  TLay *L = NULL;
  for (i = 0; i < COUNT(s); i++) {
    L = lay(t, b, w, h, no, s[i]);
    if (b->fit != FIT_SHRINK || h <= 0 || L->h <= h + .5f || i + 1 == COUNT(s)) break;
    tlay_free(L);
  }
  return L;
}
void tlay_free(TLay *l) {
  if (l) {
    free(l->l);
    free(l);
  }
}
float *line_xs(const Theme *t, const Body *b, const TLay *L, const TLine *l, int no) {
  static float *xs;
  static int cap;
  int i, n = l->b - l->a, gaps = 0, e;
  const Para *p = &b->p[l->p];
  LCache c = { t, b, NULL, 0, 0, L->scale, {0} };
  float x = 0, g = 0;
  if (n + 2 > cap) {
    cap = n * 2 + 64;
    xs = xrealloc(xs, sizeof(float) * (size_t)cap);
  }
  if (!l->end && !b->nowrap && pfmt_full(b, p).align == AL_JUST) {
    for (e = l->b; e > l->a && is_space(p->t[e - 1].c); e--) {} for (i = l->a + 1; i < e; i++) gaps += is_space(p->t[i - 1].c) || is_cjk(p->t[i - 1].c) || is_cjk(p->t[i].c);
    if (gaps) g = (l->avail - l->w) / (float)gaps;
  }
  else e = l->a;
  for (i = 0; i < n; i++) {
    const Ch *q = &p->t[l->a + i];
    if (g > 0 && i && l->a + i < e && (is_space(q[-1].c) || is_cjk(q[-1].c) || is_cjk(q->c))) x += g;
    xs[i] = x;
    x += ch_w(lk(&c, p, q->f), q->c, x, no);
  }
  xs[n] = x;
  return xs;
}

/* ── the text area of a shape ──────────────────────────────────────── */
static Rect cell_rect(const Table *t, int r, int c) {
  Rect q = { 0, 0, 0, 0 };
  int i;
  const Cell *m = &CELL(t, r, c);
  for (i = 0; i < c; i++) q.x += t->cw[i];
  for (i = 0; i < r; i++) q.y += t->rh[i];
  for (i = c; i < MIN(c + MAX(m->cs, 1), t->cols); i++) q.w += t->cw[i];
  for (i = r; i < MIN(r + MAX(m->rs, 1), t->rows); i++) q.h += t->rh[i];
  return q;
}
int shape_tbox(const State *st, const Shape *s, int r, int c, int no, TBox *t) {
  Shape q = *s;
  Rect a;
  const Body *b;
  float slack;
  memset(t, 0, sizeof *t);
  q.fh = q.fv = 0;
  if (s->tb) {
    if (r < 0 || c < 0 || r >= s->tb->rows || c >= s->tb->cols) return 0;
    a = cell_rect(s->tb, r, c);
    b = &CELL(s->tb, r, c).b;
  }
  else {
    if (s->kind != K_SHAPE) return 0;
    a = geo_text(s);
    b = &s->b;
    if (s->fh) a.x = s->w - a.x - a.w;
    if (s->fv) a.y = s->h - a.y - a.h;
  }
  a.x += b->ins[0];
  a.y += b->ins[1];
  a.w = fmaxf(a.w - b->ins[0] - b->ins[2], 1);
  a.h = fmaxf(a.h - b->ins[1] - b->ins[3], 1);
  t->m = mat_mul(mat_shape(&q), (Mat) {
    1, 0, 0, 1, a.x, a.y
  });
  t->w = a.w;
  t->h = a.h;
  if (b->vert) {
    Mat v = b->vert == VT_270 ? (Mat) {
      0, -1, 1, 0, 0, a.h
} : (Mat) {
      0, 1, -1, 0, a.w, 0
    };
    t->m = mat_mul(t->m, v);
    t->w = a.h;
    t->h = a.w;
  }
  t->b = (Body *)(uintptr_t)b;
  t->lay = text_layout(&st->th, b, t->w, t->h, no);
  slack = t->h - t->lay->h;
  t->dy = b->anchor == AN_MID ? slack / 2 : b->anchor == AN_BOTTOM ? slack : 0;
  if (s->tb && slack < 0) t->dy = 0;
  return 1;
}
Pos tbox_hit(const State *st, const TBox *t, float x, float y, int no, int *aff) {
  int i, k, best = 0;
  float bd = 1e9f, *xs;
  const TLine *l;
  *aff = 0;
  y -= t->dy;
  if (!t->lay->n) return (Pos) {
    0, 0
  };
  for (i = 0; i < t->lay->n; i++) {
    l = &t->lay->l[i];
    float dy = y < l->y ? l->y - y : y > l->y + l->h ? y - l->y - l->h : 0, dx = t->b->cols > 1 ? fmaxf(0, fmaxf(l->x - x, x - l->x - l->avail)) : 0;
    if (dy + dx < bd - .001f) {
      bd = dy + dx;
      best = i;
    }
  }
  l = &t->lay->l[best];
  xs = line_xs(&st->th, t->b, t->lay, l, no);
  x -= l->x;
  for (k = 0; k < l->b - l->a && x > (xs[k] + xs[k + 1]) / 2; k++) {}
  if (l->end == 2 && k == l->b - l->a) k--;
  *aff = !l->end && k == l->b - l->a;
  return (Pos) {
    l->p, l->a + MAX(k, 0)
  };
}
int tbox_caret(const State *st, const TBox *t, Pos p, int aff, int no, Rect *r) {
  int i, f = 0;
  const TLine *l;
  float *xs;
  for (i = 0; i < t->lay->n; i++) {
    l = &t->lay->l[i];
    if (l->p != p.p || p.o < l->a) continue;
    f = i;
    if (p.o < l->b || (p.o == l->b && (aff || l->end == 1))) break;
  }
  l = &t->lay->l[f];
  xs = line_xs(&st->th, t->b, t->lay, l, no);
  *r = (Rect) {
    l->x + xs[CLAMP(p.o - l->a, 0, l->b - l->a)], l->y + t->dy, 0, l->h
  };
  return f;
}
void table_fit(const State *st, Shape *s) {
  Table *t = s->tb;
  int r, c, i;
  if (!t) return;
  s->w = s->h = 0;
  for (c = 0; c < t->cols; c++) s->w += t->cw[c];
  for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
      Cell *q = &CELL(t, r, c);
      if (!q->cs) continue;
      Rect a = cell_rect(t, r, c);
      TLay *l = text_layout(&st->th, &q->b, fmaxf(a.w - q->b.ins[0] - q->b.ins[2], 1), 0, 1);
      float need = l->h + q->b.ins[1] + q->b.ins[3];
      tlay_free(l);
      if (need > a.h + .1f && !q->b.vert) t->rh[MIN(r + q->rs, t->rows) - 1] += need - a.h;
    }
  for (i = 0; i < t->rows; i++) s->h += t->rh[i];
}

/* ── drawing text ──────────────────────────────────────────────────── */
static void box(Dev *d, Mat m, float x, float y, float w, float h, const Paint *k) {
  Path p = {0};
  path_rect(&p, x, y, w, h);
  dev_fill(d, &p, m, k);
  path_free(&p);
}
static void glyph(Dev *d, Mat m, const Look *k, uint32_t c, float pt, float x, float y, int up) {
  GRef g = glyph_of(k, c);
  Mat q;
  if (!g.face || c <= 32) return;
  if (up && is_cjk(c) && c != 0x30FC && !(c >= 0x3008 && c <= 0x3011) && c != 0xFF08 && c != 0xFF09) q = mat_mul(m, (Mat) {
    0, -pt, pt, 0, x + pt * .88f - (c == 0x3001 || c == 0x3002 ? pt * .6f : 0), y + pt * .12f - (c == 0x3001 || c == 0x3002 ? pt * .6f : 0)
  });
  else q = mat_mul(m, (Mat) {
    pt, 0, 0, pt, x, y
  });   /* upright in vertical text */
  if (d->pdf) {
    pdf_glyph(d->pdf, &g, c, mat_mul(d->m, q), k->rgb, 1);
    return;
  }
  Paint p = paint_of(k->rgb, 1);
  dev_fill(d, glyph_path(&g), q, &p);
}
static void run(Dev *d, Mat m, const Look *k, const char *s, float pt, float x, float y) {
  int c;
  while ((c = u8_get(&s))) {
    glyph(d, m, k, (uint32_t)c, pt, x, y, 0);
    x += glyph_of(k, (uint32_t)c).adv * pt;
  }
}
void draw_body(Dev *d, const State *st, const TBox *t, int no, int para) {
  int i, j, k, a;
  const Theme *th = &st->th;
  const Body *b = t->b;
  LCache c = { th, b, NULL, 0, 0, t->lay->scale, {0} };
  for (i = 0; i < t->lay->n; i++) {
    const TLine *l = &t->lay->l[i];
    const Para *p = &b->p[l->p];
    float *xs, y = t->dy + l->y + l->asc, x = l->x;
    if (para >= 0 && l->p != para) continue;
    xs = line_xs(th, b, t->lay, l, no);
    if (!l->a && p->n) {
      char lb[48];
      label(b, l->p, lb, sizeof lb);
      if (*lb) {
        PFmt f = pfmt_full(b, p);
        Look q = *lk(&c, p, p->t[0].f);
        float w = str_w(&q, lb, q.pt), at = l->x - fmaxf(-f.indent * t->lay->scale, w + q.pt * .2f);
        if (f.bcol != C_NONE) q.rgb = color_rgb(th, f.bcol);
        q.i = 0;
        run(d, t->m, &q, lb, q.pt, at, y);
      }
    }
    for (a = l->a; a < l->b; a = k) {
      const Look *q = lk(&c, p, p->t[a].f);
      float x0 = x + xs[a - l->a], x1, pt = q->pt, by = y;
      for (k = a + 1; k < l->b && p->t[k].f == p->t[a].f; k++) {} int e = k;
      if (k == l->b) while (e > a && (is_space(p->t[e - 1].c) || p->t[e - 1].c == '\v')) e--;
      x1 = x + xs[e - l->a];
      if (q->hi != C_NONE) {
        Paint h = paint_of(q->hi, 1);
        box(d, t->m, x0, t->dy + l->y, x1 - x0, l->h, &h);
      }
      if (q->va) {
        by += q->va > 0 ? -pt * .33f : pt * .14f;
        pt *= .66f;
      }
      for (j = a; j < k; j++) if (p->t[j].c == 0xFFFC) {
          if (q->fld) run(d, t->m, q, field(q->fld, no), pt, x + xs[j - l->a], by);
        }
        else glyph(d, t->m, q, p->t[j].c, pt, x + xs[j - l->a], by, b->vert == VT_EA);
      {
        Paint h = paint_of(q->rgb, 1);
        float tk = fmaxf(pt * .055f, .4f);
        if (q->u && x1 > x0) box(d, t->m, x0, by + pt * .12f, x1 - x0, tk, &h);
        if (q->s && x1 > x0) box(d, t->m, x0, by - pt * .32f, x1 - x0, tk, &h);
      }
      if (q->link && d->pdf) {
        Rect r = { x0, t->dy + l->y, x1 - x0, l->h };
        float X, Y, X1, Y1;
        Mat m = mat_mul(d->m, t->m);
        mat_pt(&m, r.x, r.y, &X, &Y);
        mat_pt(&m, r.x + r.w, r.y + r.h, &X1, &Y1);
        pdf_link(d->pdf, (Rect) {
          fminf(X, X1), fminf(Y, Y1), fabsf(X1 - X), fabsf(Y1 - Y)
        }, str_get(q->link));
      }
    }
  }
}

/* ── charts ────────────────────────────────────────────────────────── */
typedef struct {
  Dev *d;
  const State *st;
  Mat m;
  Look k;
  float pt;
} Cx;
static void say(Cx *c, const char *s, float x, float y, int al, float pt, int bold) {
  Look k = c->k;
  k.b = bold;
  float w = str_w(&k, s, pt);
  run(c->d, c->m, &k, s, pt, al == AL_CENTER ? x - w / 2 : al == AL_RIGHT ? x - w : x, y);
}
static uint32_t ser_col(const State *st, int i) {
  static const int mod[][2] = { {100, 0}, {60, 0}, {60, 40}, {80, 0} };
  int k = i / 6 % 4;
  return color_rgb(&st->th, TCOL(TC_A1 + i % 6, mod[k][0], mod[k][1]));
}
static double nice(double v) {
  double e = pow(10, floor(log10(v))), f = v / e;
  return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 2.5 ? 2.5 : f <= 5 ? 5 : 10) * e;
}
static void num(char *o, size_t cap, double v) {
  char t[40];
  int n, i, k = 0;
  if (fabs(v) >= 1e15 || (v != 0 && fabs(v) < 1e-4)) {
    snprintf(o, cap, "%.3g", v);
    return;
  }
  snprintf(t, sizeof t, fabs(v) < 1e6 && fabs(v - round(v)) > 1e-9 ? "%.4g" : "%.0f", v);
  if (strchr(t, 'e') || strchr(t, '.')) {
    snprintf(o, cap, "%s", t);
    return;
  }
  n = (int)strlen(t);
  for (i = 0; i < n && k + 2 < (int)cap; i++) {
    o[k++] = t[i];
    if (t[i] != '-' && (n - 1 - i) % 3 == 0 && i < n - 1) o[k++] = ',';
  }
  o[k] = 0;
}
static void draw_chart(Dev *d, const State *st, const Shape *s, Mat m) {
  const Chart *c = s->ch;
  float W = s->w, H = s->h, pt = CLAMP(fminf(W, H) * .042f, 7, 15), x0 = pt * .8f, y0 = pt * .6f, x1 = W - pt * .8f, y1 = H - pt * .5f, lh = pt * 1.5f;
  Cx q;
  int i, k, pie = c->type == CH_PIE || c->type == CH_DONUT, nl = pie ? c->nc : c->ns;
  char t[64];
  Path p = {0}, z = {0};
  Paint a;
  uint32_t ik = color_rgb(&st->th, c->ink);
  memset(&q, 0, sizeof q);
  q.d = d;
  q.st = st;
  q.m = m;
  q.pt = pt;
  q.k.font = theme_font(&st->th, str_id("+mn"), 0);
  q.k.ea = theme_font(&st->th, str_id("+mn"), 1);
  q.k.rgb = ik;
  q.k.pt = pt;
  q.k.hi = C_NONE;
  if (c->title) {
    say(&q, str_get(c->title), W / 2, y0 + pt * 1.3f, AL_CENTER, pt * 1.35f, 1);
    y0 += pt * 2.3f;
  }
  if (c->legend && nl > 0 && (c->ns > 1 || pie)) {                            /* below, in as many rows as it takes */
    float w = 0, x;
    int rows = 1, a0 = 0;
    for (i = 0; i < nl; i++) {
      float e = str_w(&q.k, str_get(pie ? c->cname[i] : c->sname[i]), pt) + pt * 2.4f;
      if (w + e > x1 - x0 && w > 0) {
        rows++;
        w = 0;
      }
      w += e;
    }
    rows = MIN(rows, 4);
    y1 -= lh * (float)rows + pt * .3f;
    for (k = 0; k < rows; k++) {
      for (w = 0, i = a0; i < nl; i++) {
        float e = str_w(&q.k, str_get(pie ? c->cname[i] : c->sname[i]), pt) + pt * 2.4f;
        if (w + e > x1 - x0 && w > 0) break;
        w += e;
      }
      for (x = (W - w) / 2; a0 < i; a0++) {
        const char *n = str_get(pie ? c->cname[a0] : c->sname[a0]);
        float y = y1 + pt * .3f + lh * (float)k;
        a = paint_of(ser_col(st, a0), 1);
        box(d, m, x, y + lh * .5f - pt * .32f, pt * .75f, pt * .75f, &a);
        say(&q, n, x + pt * 1.1f, y + lh * .5f + pt * .36f, AL_LEFT, pt, 0);
        x += str_w(&q.k, n, pt) + pt * 2.4f;
      }
    }
  }
  if (c->ns < 1 || c->nc < 1 || x1 - x0 < 10 || y1 - y0 < 10) return;
  if (pie) {
    double sum = 0, at = -90;
    float r = fminf(x1 - x0, y1 - y0) / 2 * .94f, cx = W / 2, cy = (y0 + y1) / 2;
    for (i = 0; i < c->nc; i++) if (c->v[i] > 0) sum += c->v[i];
    for (i = 0; i < c->nc && sum > 0; i++) if (c->v[i] > 0) {
        float sw = (float)(c->v[i] / sum * 360), md = (float)at + sw / 2, rr = c->type == CH_DONUT ? r * .79f : r * .66f;
        p.n = p.np = 0;
        if (c->type == CH_DONUT) {
          path_arc(&p, cx, cy, r, r, (float)at, sw, 1);
          path_arc(&p, cx, cy, r * .58f, r * .58f, (float)at + sw, -sw, 0);
        }
        else {
          if (sw < 359.9f) path_m(&p, cx, cy);
          path_arc(&p, cx, cy, r, r, (float)at, sw, sw >= 359.9f);
        }
        path_z(&p);
        a = paint_of(ser_col(st, i), 1);
        dev_fill(d, &p, m, &a);
        if (c->nc > 1) {
          z.n = z.np = 0;
          path_stroke(&p, 1.2f, 0, &z);
          a = paint_of(color_rgb(&st->th, TC(TC_LT1)), 1);
          dev_fill(d, &z, m, &a);
        }
        if (c->labels && sw > 9) {
          Look keep = q.k;
          snprintf(t, sizeof t, "%.0f%%", c->v[i] / sum * 100);
          q.k.rgb = 0xFFFFFF;
          say(&q, t, cx + rr * cosf(md * PI_F / 180), cy + rr * sinf(md * PI_F / 180) + pt * .4f, AL_CENTER, pt * 1.1f, 1);
          q.k = keep;
        }
        at += sw;
      }
    path_free(&p);
    path_free(&z);
    return;
  }
  double lo = 0, hi = 0, step;
  int st_ = c->type == CH_STACK, bar = c->type == CH_BAR, area = c->type == CH_AREA, line = c->type == CH_LINE;
  float lw = 0, plot, X, Y, cw;
  for (i = 0; i < c->nc; i++) {
    double up = 0, dn = 0;
    for (k = 0; k < c->ns; k++) {
      double v = c->v[k * c->nc + i];
      if (isnan(v)) continue;
      if (st_) {
        if (v > 0) up += v;
        else dn += v;
        v = up;
        lo = fmin(lo, dn);
      }
      hi = fmax(hi, v);
      lo = fmin(lo, v);
    }
  }
  if (hi <= lo) hi = lo + 1;
  step = nice((hi - lo) / CLAMP((bar ? x1 - x0 : y1 - y0) / (pt * (bar ? 5 : 3)), 2, 8));
  hi = ceil(hi / step - 1e-9) * step;
  lo = floor(lo / step + 1e-9) * step;
  if (bar) {
    for (i = 0; i < c->nc; i++) lw = fmaxf(lw, str_w(&q.k, str_get(c->cname[i]), pt));
    lw = fminf(lw, W * .3f);
  }
  else for (double v = lo; v <= hi + step / 2; v += step) {
      num(t, sizeof t, fabs(v) < step * 1e-6 ? 0 : v);
      lw = fmaxf(lw, str_w(&q.k, t, pt));
    }
  x0 += lw + pt * .6f;
  y1 -= lh;
  plot = bar ? x1 - x0 : y1 - y0;
  if (plot < 5) return;
#define AT(v) (float)(((v) - lo) / (hi - lo)) * plot
  for (double v = lo; v <= hi + step / 2; v += step) {
    int zero = fabs(v) < step * 1e-6;
    num(t, sizeof t, zero ? 0 : v);
    a = paint_of(ik, zero ? .55f : .16f);
    if (bar) {
      X = x0 + AT(v);
      if (c->grid || zero) box(d, m, X - .35f, y0, .7f, y1 - y0, &a);
      say(&q, t, X, y1 + pt * 1.2f, AL_CENTER, pt, 0);
    }
    else {
      Y = y1 - AT(v);
      if (c->grid || zero) box(d, m, x0, Y - .35f, x1 - x0, .7f, &a);
      say(&q, t, x0 - pt * .5f, Y + pt * .35f, AL_RIGHT, pt, 0);
    }
  }
  cw = (bar ? y1 - y0 : x1 - x0) / (float)(c->nc - (area && c->nc > 1));
  {
    float used = 0;
    int skip = 1;
    for (i = 0; i < c->nc; i++) used = fmaxf(used, str_w(&q.k, str_get(c->cname[i]), pt));
    if (!bar) skip = MAX(1, (int)ceilf((used + pt * .6f) / cw));
    for (i = 0; i < c->nc; i += skip) if (bar) say(&q, str_get(c->cname[i]), x0 - pt * .5f, y0 + cw * ((float)i + .5f) + pt * .35f, AL_RIGHT, pt, 0);
      else say(&q, str_get(c->cname[i]), x0 + cw * ((float)i + (area ? 0 : .5f)), y1 + pt * 1.2f, AL_CENTER, pt, 0);
  }
  if (line || area) for (k = 0; k < c->ns; k++) {
      int open = 0;
      float px = 0;
      p.n = p.np = z.n = z.np = 0;
      for (i = 0; i <= c->nc; i++) {
        double v = i < c->nc ? c->v[k * c->nc + i] : NAN;
        if (isnan(v)) {
          if (open && area) {
            path_l(&p, px, y1 - AT(0));
            path_z(&p);
          }
          open = 0;
          continue;
        }
        X = x0 + cw * ((float)i + (area ? 0 : .5f));
        Y = y1 - AT(v);
        if (!open && area) {
          path_m(&p, X, y1 - AT(0));
          path_l(&p, X, Y);
        }
        else if (!open) path_m(&p, X, Y);
        else path_l(&p, X, Y);
        open = 1;
        px = X;
      }
      a = paint_of(ser_col(st, k), area ? .72f : 1);
      if (area) dev_fill(d, &p, m, &a);
      else {
        path_stroke(&p, fmaxf(pt * .2f, 1.4f), 0, &z);
        dev_fill(d, &z, m, &a);
        z.n = z.np = 0;
        for (i = 0; i < c->nc; i++) {
          double v = c->v[k * c->nc + i];
          if (!isnan(v)) path_ellipse(&z, x0 + cw * ((float)i + .5f), y1 - AT(v), pt * .28f, pt * .28f, 0);
        }
        dev_fill(d, &z, m, &a);
      }
      if (c->labels) for (i = 0; i < c->nc; i++) {
          double v = c->v[k * c->nc + i];
          if (isnan(v)) continue;
          num(t, sizeof t, v);
          say(&q, t, x0 + cw * ((float)i + (area ? 0 : .5f)), y1 - AT(v) - pt * .6f, AL_CENTER, pt * .9f, 0);
        }
    } else for (i = 0; i < c->nc; i++) {
      double up = 0, dn = 0;
      float bw = cw * .72f / (float)(st_ ? 1 : c->ns), o = cw * .14f;
      for (k = 0; k < c->ns; k++) {
        double v = c->v[k * c->nc + i], from = 0;
        if (isnan(v)) continue;
        if (st_) {
          if (v >= 0) {
            from = up;
            up += v;
            v = up;
          }
          else {
            from = dn;
            dn += v;
            v = dn;
          }
        }
        float b0 = AT(from), b1 = AT(v), at = cw * (float)i + o + bw * (float)(st_ ? 0 : k), g = st_ || c->ns == 1 ? 0 : bw * .06f, l0 = fminf(b0, b1), l1 = fabsf(b1 - b0);
        a = paint_of(ser_col(st, k), 1);
        if (bar) box(d, m, x0 + l0, y0 + at + g, l1, bw - 2 * g, &a);
        else box(d, m, x0 + at + g, y1 - l0 - l1, bw - 2 * g, l1, &a);
        if (c->labels) {
          num(t, sizeof t, v - from);
          if (st_) {
            Look keep = q.k;
            q.k.rgb = 0xFFFFFF;
            if (l1 > pt) say(&q, t, x0 + at + bw / 2, y1 - l0 - l1 / 2 + pt * .35f, AL_CENTER, pt * .9f, 0);
            q.k = keep;
          }
          else if (bar) say(&q, t, x0 + l0 + l1 + pt * .3f, y0 + at + bw / 2 + pt * .32f, AL_LEFT, pt * .9f, 0);
          else say(&q, t, x0 + at + bw / 2, y1 - l0 - l1 - pt * .35f, AL_CENTER, pt * .9f, 0);
        }
      }
    }
  path_free(&p);
  path_free(&z);
}

/* ── shapes ────────────────────────────────────────────────────────── */
static void arrow(Dev *d, Mat m, int kind, float x, float y, float dx, float dy, float w, const Paint *k) {   /* pointing along (dx, dy) */
  float l = hypotf(dx, dy), s = fmaxf(w, 1.6f) * 3;
  Path p = {0}, z = {0};
  if (l < 1e-5f) return;
  dx /= l;
  dy /= l;
#define Q(a, b) x + dx * (a) * s - dy * (b) * s, y + dy * (a) * s + dx * (b) * s
  if (kind == EN_OVAL) path_ellipse(&p, x, y, s / 2, s / 2, 0);
  else if (kind == EN_DIAMOND) {
    path_m(&p, Q(.5f, 0));
    path_l(&p, Q(0, .5f));
    path_l(&p, Q(-.5f, 0));
    path_l(&p, Q(0, -.5f));
    path_z(&p);
  }
  else if (kind == EN_OPEN) {
    path_m(&z, Q(-.95f, -.55f));
    path_l(&z, Q(-.12f, 0));
    path_l(&z, Q(-.95f, .55f));
    path_stroke(&z, w, 0, &p);
  }
  else {
    path_m(&p, Q(0, 0));
    path_l(&p, Q(-1, .5f));
    if (kind == EN_STEALTH) path_l(&p, Q(-.7f, 0));
    path_l(&p, Q(-1, -.5f));
    path_z(&p);
  }
  dev_fill(d, &p, m, k);
  path_free(&p);
  path_free(&z);
}
static void stroke(Dev *d, const State *st, Path *p, Mat m, const Line *l) {
  Path z = {0};
  Paint k = paint_of(color_rgb(&st->th, l->c), l->al);
  float s = fmaxf(l->w, 1.6f) * 3;
  int open = p->n > 1 && p->op[p->n - 1] != 'Z';
  if (!l->on || !p->n) return;
  if (open && l->head) {
    float *a = p->p, dx = a[0] - a[2], dy = a[1] - a[3], n = hypotf(dx, dy);
    arrow(d, m, l->head, a[0], a[1], dx, dy, l->w, &k);
    if (n > 0 && (l->head == EN_ARROW || l->head == EN_STEALTH)) {
      float q = fminf(s * .7f, n * .95f) / n;
      a[0] -= dx * q;
      a[1] -= dy * q;
    }
  }
  if (open && l->tail) {
    float *a = p->p + p->np * 2 - 2, dx = a[0] - a[-2], dy = a[1] - a[-1], n = hypotf(dx, dy);
    arrow(d, m, l->tail, a[0], a[1], dx, dy, l->w, &k);
    if (n > 0 && (l->tail == EN_ARROW || l->tail == EN_STEALTH)) {
      float q = fminf(s * .7f, n * .95f) / n;
      a[0] -= dx * q;
      a[1] -= dy * q;
    }
  }
  path_stroke(p, l->w, l->dash, &z);
  dev_fill(d, &z, m, &k);
  path_free(&z);
}
static void draw_table(Dev *d, const State *st, const Shape *s, Mat m, int no, int flags) {
  const Table *t = s->tb;
  int r, c;
  Paint k = paint_of(color_rgb(&st->th, t->border.c), t->border.al);
  float bw = t->border.w;
  for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
      const Cell *q = &CELL(t, r, c);
      if (!q->cs) continue;
      Rect a = cell_rect(t, r, c);
      Paint f = fill_paint(st, &q->fill, a.w, a.h);
      Path p = {0};
      path_rect(&p, 0, 0, a.w, a.h);
      dev_fill(d, &p, mat_mul(m, (Mat) {
        1, 0, 0, 1, a.x, a.y
      }), &f);
      path_free(&p);
    }
  if (t->border.on) for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
        if (!CELL(t, r, c).cs) continue;
        Rect a = cell_rect(t, r, c);
        box(d, m, a.x - bw / 2, a.y - bw / 2, a.w + bw, bw, &k);
        box(d, m, a.x - bw / 2, a.y + a.h - bw / 2, a.w + bw, bw, &k);
        box(d, m, a.x - bw / 2, a.y, bw, a.h, &k);
        box(d, m, a.x + a.w - bw / 2, a.y, bw, a.h, &k);
      }
  if (!(flags & DR_NOTEXT)) for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
        TBox b;
        if (CELL(t, r, c).cs && body_len(&CELL(t, r, c).b) && shape_tbox(st, s, r, c, no, &b)) {
          draw_body(d, st, &b, no, -1);
          tlay_free(b.lay);
        }
      }
}
static void blur(uint8_t *a, int w, int h, int r) {                              /* three box passes on one byte per pixel */
  int n = MAX(w, h), i, j, pass;
  uint8_t *t;
  if (r < 1) return;
  t = xalloc((size_t)n);
  for (pass = 0; pass < 6; pass++) {
    int v = pass & 1, L = v ? h : w, M = v ? w : h;
    size_t s = v ? (size_t)w : 1, e = v ? 1 : (size_t)w;
    for (j = 0; j < M; j++) {
      uint8_t *p = a + (size_t)j * e;
      int sum = 0;
      for (i = 0; i < L; i++) t[i] = p[(size_t)i * s];
      for (i = 0; i < r && i < L; i++) sum += t[i];
      for (i = 0; i < L; i++) {
        if (i + r < L) sum += t[i + r];
        if (i - r - 1 >= 0) sum -= t[i - r - 1];
        p[(size_t)i * s] = (uint8_t)(sum / (2 * r + 1));
      }
    }
  }
  free(t);
}
static void draw_shadow(Dev *d, const State *st, const Slide *sl, const Shape *s, int no, int flags) {
  Dev t;
  float k = d->pdf ? 2 : hypotf(d->m.a, d->m.b), pad = s->sh.blur * 2 + s->line.w * 4 + 2, a = s->sh.dir * PI_F / 180, ox = s->sh.dist * cosf(a), oy = s->sh.dist * sinf(a);
  Rect b = shape_box(s);
  int i, n, x, y, w, h, x0, y0;
  uint8_t *m;
  Shape q = *s;
  uint8_t c[4];
  if (s->geo && s->kind == K_SHAPE && geos[s->geo].group == 'c') {
    Path p = {0}, l = {0};
    geo_path(s, &p, &l);
    path_box(&p, mat_shape(s), &b);
    path_free(&p);
    path_free(&l);
  }
  b.x -= pad;
  b.y -= pad;
  b.w += 2 * pad;
  b.h += 2 * pad;
  w = (int)(b.w * k) + 1;
  h = (int)(b.h * k) + 1;
  if (d->pdf) {
    t.m = (Mat) {
      k, 0, 0, k, -b.x * k, -b.y * k
    };
    x0 = y0 = 0;
  }
  else {
    float X, Y;
    mat_pt(&d->m, b.x, b.y, &X, &Y);
    int ax = (int)floorf(X), ay = (int)floorf(Y), mg = (int)((s->sh.blur + s->sh.dist) * 2 * k) + 2;
    x0 = MAX(ax, -mg);
    y0 = MAX(ay, -mg);
    w = MIN(ax + w, d->w + mg) - x0;
    h = MIN(ay + h, d->h + mg) - y0;
    t.m = d->m;
    t.m.e -= (float)x0;
    t.m.f -= (float)y0;
  }
  if (w < 1 || h < 1 || (double)w * h > 60e6) return;
  t.w = w;
  t.h = h;
  t.pdf = NULL;
  t.px = xalloc((size_t)w * (size_t)h * 4);
  q.sh.on = 0;
  draw_shape(&t, st, sl, &q, no, flags & ~DR_EDIT, -1);
  n = w * h;
  m = xalloc((size_t)n);
  for (i = 0; i < n; i++) m[i] = t.px[i * 4 + 3];
  blur(m, w, h, (int)(s->sh.blur * k / 3 + .5f));
  premul(color_rgb(&st->th, s->sh.c), 1, c);
  if (d->pdf) {
    for (i = 0; i < n; i++) {
      memcpy(t.px + i * 4, c, 3);
      t.px[i * 4 + 3] = (uint8_t)((float)m[i] * s->sh.al);
    }
    pdf_rgba(d->pdf, t.px, w, h, mat_mul(d->m, (Mat) {
      (float)w / k, 0, 0, (float)h / k, b.x + ox, b.y + oy
    }));
  }
  else {
    int dx = x0 + (int)roundf(ox * k), dy = y0 + (int)roundf(oy * k);
    unsigned al = (unsigned)(s->sh.al * 256);
    for (y = MAX(0, -dy); y < h && y + dy < d->h; y++) for (x = MAX(0, -dx); x < w && x + dx < d->w; x++) if (m[y * w + x]) over(d->px + ((size_t)(y + dy) * (size_t)d->w + (size_t)(x + dx)) * 4, c, m[y * w + x] * al / 255);
  }
  free(m);
  free(t.px);
}
static void prompt(Dev *d, const State *st, const Shape *s) {
  static const char *const t[PH_COUNT] = { "", "タイトルを入力", "タイトルを入力", "サブタイトルを入力", "テキストを入力", "テキストを入力", "図を挿入", "日付", "フッター", "番号" };
  Shape q = *s;
  TBox b;
  Path p = {0}, z = {0};
  Paint k = paint_of(color_rgb(&st->th, TC(TC_DK1)), .32f);
  int i;
  path_rect(&p, 0, 0, s->w, s->h);
  path_stroke(&p, .8f, DA_DASH, &z);
  dev_fill(d, &z, mat_shape(s), &k);
  path_free(&p);
  path_free(&z);
  if (draw_editing == s->id) return;
  q.b = body_dup(&s->b);
  body_set(&q.b, t[s->ph]);
  for (i = 0; i < NLVL; i++) {
    uint32_t c = color_rgb(&st->th, q.b.lv[i].f.color), bg = color_rgb(&st->th, TC(TC_LT1)), v = 0;
    for (int j = 0; j < 24; j += 8) v |= (((c >> j & 255) * 11 + 128u * 9 + (bg >> j & 255) * 0) / 20) << j;
    q.b.lv[i].f.color = v;
  }
  if (shape_tbox(st, &q, 0, 0, 1, &b)) {
    draw_body(d, st, &b, 1, -1);
    tlay_free(b.lay);
  }
  body_free(&q.b);
}
void draw_shape(Dev *d, const State *st, const Slide *sl, const Shape *s, int no, int flags, int para) {
  Mat m = mat_shape(s);
  Path f = {0}, l = {0};
  TBox t;
  if (para >= 0) {
    if (shape_tbox(st, s, 0, 0, no, &t)) {
      draw_body(d, st, &t, no, para);
      tlay_free(t.lay);
    }
    return;
  }
  if (s->ph && s->kind == K_SHAPE && !body_len(&s->b)) {
    if (flags & DR_EDIT) prompt(d, st, s);
    if (s->fill.type == FI_NONE) return;
  }
  if (s->sh.on) draw_shadow(d, st, sl, s, no, flags);
  if (s->kind == K_TABLE) {
    if (s->tb) draw_table(d, st, s, m, no, flags);
  }
  else {
    geo_path(s, &f, &l);
    if (s->kind == K_PIC) {
      const float *c = s->crop;
      float u = fmaxf(1 - c[0] - c[2], .01f), v = fmaxf(1 - c[1] - c[3], .01f);
      Paint k;
      memset(&k, 0, sizeof k);
      k.type = FI_IMAGE;
      k.n = 1;
      k.img = s->img;
      k.alpha = s->al;
      k.g = (Mat) {
        s->w / u, 0, 0, s->h / v, -c[0] * s->w / u, -c[1] * s->h / v
      };
      dev_fill(d, &f, m, &k);
    }
    else if (s->kind != K_LINE) {
      Paint k = fill_paint(st, &s->fill, s->w, s->h);
      dev_fill(d, &f, m, &k);
    }
    if (s->ch) draw_chart(d, st, s, m);
    if (s->line.on) {
      Line q = s->line;
      Path z = {0};
      path_add(&z, &f, mat_id());
      stroke(d, st, &z, m, &q);
      path_free(&z);
      stroke(d, st, &l, m, &q);
    }
    if (s->kind == K_SHAPE && !(flags & DR_NOTEXT) && body_len(&s->b) && shape_tbox(st, s, 0, 0, no, &t)) {
      draw_body(d, st, &t, no, -1);
      tlay_free(t.lay);
    }
  }
  if (s->link && d->pdf) {
    Rect r = shape_box(s);
    float X, Y, X1, Y1;
    mat_pt(&d->m, r.x, r.y, &X, &Y);
    mat_pt(&d->m, r.x + r.w, r.y + r.h, &X1, &Y1);
    pdf_link(d->pdf, (Rect) {
      X, Y, X1 - X, Y1 - Y
    }, str_get(s->link));
  }
  path_free(&f);
  path_free(&l);
}
void draw_back(Dev *d, const State *st, const Slide *sl, int no) {
  const Slide *l = sl->lay < st->nlay ? st->lay[sl->lay] : NULL;
  int i;
  Fill w;
  memset(&w, 0, sizeof w);
  w.type = FI_SOLID;
  w.n = 1;
  w.c[0] = TC(TC_LT1);
  w.al[0] = 1;
  const Fill *f = sl->has_bg ? &sl->bg : l && l->has_bg ? &l->bg : &w;
  Paint k = fill_paint(st, &w, st->w, st->h);
  box(d, mat_id(), 0, 0, st->w, st->h, &k);
  if (f != &w) {
    k = fill_paint(st, f, st->w, st->h);
    box(d, mat_id(), 0, 0, st->w, st->h, &k);
  }
  for (i = 0; l && l != sl && i < l->n; i++) if (!l->s[i].ph) draw_shape(d, st, l, &l->s[i], no, 0, -1);
}
void draw_slide(Dev *d, const State *st, const Slide *sl, int no, int flags) {
  int i;
  draw_back(d, st, sl, no);
  for (i = 0; i < sl->n; i++) draw_shape(d, st, sl, &sl->s[i], no, flags, -1);
}
uint8_t *slide_pixels(const State *st, int i, int w, int h, int flags) {
  Dev d;
  memset(&d, 0, sizeof d);
  d.w = w;
  d.h = h;
  d.px = xalloc((size_t)w * (size_t)h * 4);
  d.m = (Mat) {
    (float)w / st->w, 0, 0, (float)h / st->h, 0, 0
  };
  draw_slide(&d, st, st->s[i], i + 1, flags);
  return d.px;
}

/* ════════════════════ PPTX, outlines, files ════════════════════ */
#define EMU 12700.
void lose(Deck *d, const char *w) {
  size_t n = strlen(d->lost);
  if (!strstr(d->lost, w) && n + strlen(w) + 4 < sizeof d->lost) snprintf(d->lost + n, sizeof d->lost - n, "%s%s", n ? "、" : "", w);
}

/* ── reading: parts and relations ──────────────────────────────────── */
typedef struct {
  char *id, *type, *to;
  int ext;
} Rel;
typedef struct {
  Rel *r;
  int n;
  char part[300];
} Rels;
typedef struct {
  const char *name;
  Lvl lv[NLVL];
} TxSt;
typedef struct {
  Zip z;
  Deck *d;
  Theme th;
  int foreign;             /* foreign: a second master, its colours and fonts are fixed on the spot */
  int map[4];
  Color ph_col;
  Rels *rel;
  Lvl def[NLVL], title[NLVL], body[NLVL], other[NLVL];
  float lnw[4];
  char (*sl)[300];
  int nsl;
  Slide *cur;
  const Slide *lay;
  int grp;
  Fill gfill;
  Xml *tst;
  int depth, is_layout;
} Rd;
static char *sdup(const char *s) {
  return xdup(s, strlen(s) + 1);
}
static void resolve(const char *base, const char *to, char *o, size_t cap) {      /* a relative target seen from the part `base` */
  char t[700];
  const char *s = strrchr(base, '/');
  size_t n = 0;
  char *p, *q;
  if (*to == '/') snprintf(t, sizeof t, "%.600s", to + 1);
  else snprintf(t, sizeof t, "%.*s%.380s", s ? (int)MIN(s - base + 1, 300) : 0, base, to);
  *o = 0;
  for (p = t; p; p = q) {
    if ((q = strchr(p, '/'))) *q++ = 0;
    if (!strcmp(p, "..")) {
      char *e;
      o[n] = 0;
      e = strrchr(o, '/');
      n = e ? (size_t)(e - o) : 0;
      o[n] = 0;
    }
    else if (*p && strcmp(p, ".") && n + strlen(p) + 2 < cap) {
      if (n) o[n++] = '/';
      strcpy(o + n, p);
      n += strlen(p);
    }
  }
}
static Xml *part(Rd *r, const char *name) {
  size_t n;
  unsigned char *p = zip_get(&r->z, name, &n);
  Xml *x = p ? xml_parse((char *)p, n) : NULL;
  free(p);
  return x;
}
static Rels rels(Rd *r, const char *name) {
  Rels q;
  char p[640], t[400];
  const char *b = strrchr(name, '/');
  Xml *x;
  const Node *k;
  memset(&q, 0, sizeof q);
  snprintf(q.part, sizeof q.part, "%s", name);
  b = b ? b + 1 : name;
  snprintf(p, sizeof p, "%.*s_rels/%s.rels", (int)(b - name), name, b);
  if (!(x = part(r, p))) return q;
  if ((k = xn(x->root, "Relationships"))) for (k = k->kid; k && q.n < 20000; k = k->next) {
      const char *ty = strrchr(xa(k, "Type"), '/');
      int ext = !strcmp(xa(k, "TargetMode"), "External");
      if (ext) snprintf(t, sizeof t, "%s", "");
      else resolve(name, xa(k, "Target"), t, sizeof t);
      GROW(q.r, q.n);
      q.r[q.n++] = (Rel) {
        sdup(xa(k, "Id")), sdup(ty ? ty + 1 : ""), sdup(ext ? xa(k, "Target") : t), ext
      };
    }
  xml_free(x);
  return q;
}
static void rels_free(Rels *q) {
  int i;
  for (i = 0; i < q->n; i++) {
    free(q->r[i].id);
    free(q->r[i].type);
    free(q->r[i].to);
  }
  free(q->r);
  memset(q, 0, sizeof *q);
}
static const Rel *rel_id(const Rels *q, const char *id) {
  int i;
  if (q && *id) for (i = 0; i < q->n; i++) if (!strcmp(q->r[i].id, id)) return &q->r[i];
  return NULL;
}
static const Rel *rel_type(const Rels *q, const char *t) {
  int i;
  for (i = 0; i < q->n; i++) if (!strcmp(q->r[i].type, t)) return &q->r[i];
  return NULL;
}
static int is(const Node *n, const char *s) {
  return !strcmp(n->name, s);
}
static float len_pt(const Node *n, const char *k, float def) {
  const char *s = xa(n, k);
  return *s ? (float)(CLAMP(strtod(s, NULL), -1e10, 1e10) / EMU) : def;
}

/* ── reading: colours, fills, lines ────────────────────────────────── */
static Color rd_color(Rd *r, const Node *p, float *al) {                         /* p holds the colour element */
  static const struct {
    const char *n;
    uint32_t c;
  } P[] = { {"black", 0}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000}, {"blue", 0x0000FF}, {"yellow", 0xFFFF00}, {"gray", 0x808080}, {"grey", 0x808080}, {"orange", 0xFFA500}, {"purple", 0x800080}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"lightGray", 0xD3D3D3}, {"darkGray", 0xA9A9A9} };
  static const char *const S[] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink" }, *const M[] = { "tx1", "bg1", "tx2", "bg2" };
  const Node *n, *k;
  Color c = C_NONE;
  double mod = 100, off = 0;
  size_t i;
  int slot = -1;
  if (al) *al = 1;
  if (!p) return C_NONE;
  for (n = p->kid; n; n = n->next) if (strlen(n->name) > 3 && !strcmp(n->name + strlen(n->name) - 3, "Clr")) break;
  if (!n) return C_NONE;
  if (is(n, "srgbClr")) c = (uint32_t)strtoul(xa(n, "val"), NULL, 16) & 0xFFFFFF;
  else if (is(n, "sysClr")) c = *xa(n, "lastClr") ? (uint32_t)strtoul(xa(n, "lastClr"), NULL, 16) & 0xFFFFFF : strstr(xa(n, "val"), "indowText") ? 0 : 0xFFFFFF;
  else if (is(n, "prstClr")) {
    c = 0;
    for (i = 0; i < sizeof P / sizeof *P; i++) if (!strcmp(P[i].n, xa(n, "val"))) c = P[i].c;
  }
  else if (is(n, "scrgbClr")) c = (uint32_t)(CLAMP(pow(xf(n, "r", 0) / 1e5, 1 / 2.2), 0, 1) * 255) << 16 | (uint32_t)(CLAMP(pow(xf(n, "g", 0) / 1e5, 1 / 2.2), 0, 1) * 255) << 8 | (uint32_t)(CLAMP(pow(xf(n, "b", 0) / 1e5, 1 / 2.2), 0, 1) * 255);
  else if (is(n, "schemeClr")) {
    const char *v = xa(n, "val");
    if (!strcmp(v, "phClr")) {
      c = r->ph_col;
      if (IS_TC(c)) {
        slot = (int)(c >> 24 & 15);
        mod = c >> 8 & 0xFFFF;
        off = c & 255;
      }
    }
    else {
      for (i = 0; i < 12; i++) if (!strcmp(v, S[i])) slot = (int)i;
      for (i = 0; i < 4; i++) if (!strcmp(v, M[i])) slot = r->map[i];
      if (slot < 0) slot = 0;
    }
  }
  for (k = n->kid; k; k = k->next) {
    double v = xf(k, "val", 100000) / 1000;
    if (is(k, "alpha")) {
      if (al) *al = (float)CLAMP(v / 100, 0, 1);
    }
    else if (is(k, "lumMod")) {
      mod = mod * v / 100;
      off = off * v / 100;
    }
    else if (is(k, "lumOff")) off += v;
    else if (is(k, "tint")) {
      mod = mod * v / 100;
      off = off * v / 100 + 100 - v;
    }
    else if (is(k, "shade")) {
      mod = mod * v / 100;
      off = off * v / 100;
    }
  }
  mod = CLAMP(mod, 0, 1000);
  off = CLAMP(off, 0, 100);
  if (slot >= 0) {
    c = TCOL(slot, (int)(mod + .5), (int)(off + .5));
    return r->foreign ? color_rgb(&r->th, c) : c;
  }
  if (c != C_NONE && (mod != 100 || off)) {
    Theme t = r->th;
    t.c[0] = c;
    c = color_rgb(&t, TCOL(0, (int)(mod + .5), (int)(off + .5)));
  }
  return c;
}
static int rd_image(Rd *r, const char *id) {
  const Rel *q = rel_id(r->rel, id);
  size_t n;
  unsigned char *p;
  int k;
  if (!q || q->ext) return 0;
  p = zip_get(&r->z, q->to, &n);
  k = p ? image_add(p, n) : 0;
  free(p);
  if (!k) lose(r->d, "対応していない形式の画像 (EMF、SVG など)");
  return k;
}
static Fill none(void) {
  Fill f;
  memset(&f, 0, sizeof f);
  f.n = 1;
  f.al[0] = 1;
  return f;
}
static int rd_fill(Rd *r, const Node *p, Fill *f) {                              /* 1 = p says something about the fill */
  const Node *n, *k;
  if (!p) return 0;
  for (n = p->kid; n; n = n->next) {
    if (is(n, "noFill")) {
      *f = none();
      return 1;
    }
    if (is(n, "grpFill")) {
      *f = r->gfill;
      return 1;
    }
    if (is(n, "solidFill")) {
      *f = none();
      f->type = FI_SOLID;
      f->c[0] = rd_color(r, n, &f->al[0]);
      if (f->c[0] == C_NONE) f->type = FI_NONE;
      return 1;
    }
    if (is(n, "pattFill")) {
      *f = none();
      f->type = FI_SOLID;
      f->c[0] = rd_color(r, xn(n, "bgClr"), &f->al[0]);
      lose(r->d, "塗りつぶしの模様");
      return 1;
    }
    if (is(n, "gradFill")) {
      float a[NSTOP * 4], o[NSTOP * 4];
      Color c[NSTOP * 4];
      int m = 0, i, j;
      *f = none();
      if ((k = xn(n, "gsLst"))) for (k = k->kid; k && m < COUNT(c); k = k->next) {
          o[m] = (float)xf(k, "pos", 0) / 1e5f;
          c[m] = rd_color(r, k, &a[m]);
          m++;
        }
      if (!m) return 1;
      for (i = 1; i < m; i++) for (j = i; j > 0 && o[j] < o[j - 1]; j--) {
          float t = o[j];
          Color q = c[j];
          o[j] = o[j - 1];
          o[j - 1] = t;
          t = a[j];
          a[j] = a[j - 1];
          a[j - 1] = t;
          c[j] = c[j - 1];
          c[j - 1] = q;
        }
      f->n = (uint8_t)MIN(m, NSTOP);
      for (i = 0; i < f->n; i++) {
        j = m <= NSTOP ? i : i * (m - 1) / (NSTOP - 1);
        f->pos[i] = CLAMP(o[j], 0, 1);
        f->c[i] = c[j];
        f->al[i] = a[j];
      }
      f->type = f->n < 2 ? FI_SOLID : xn(n, "path") ? FI_RADIAL : FI_LINEAR;
      f->ang = (float)xf(xn(n, "lin"), "ang", 0) / 60000;
      return 1;
    }
    if (is(n, "blipFill")) {
      const Node *b = xn(n, "blip");
      *f = none();
      f->img = rd_image(r, xa(b, "r:embed"));
      f->type = f->img ? FI_IMAGE : FI_NONE;
      f->al[0] = (float)xf(xn(b, "alphaModFix"), "amt", 1e5) / 1e5f;
      return 1;
    }
  }
  return 0;
}
static void rd_line(Rd *r, const Node *n, Line *l) {
  static const char *const en[] = { "none", "triangle", "arrow", "stealth", "oval", "diamond" };
  Fill f = none();
  const Node *k;
  int i;
  if (!n) return;
  if (*xa(n, "w")) l->w = len_pt(n, "w", 1);
  if (rd_fill(r, n, &f)) {
    l->on = f.type != FI_NONE;
    if (l->on && f.type != FI_IMAGE) {
      l->c = f.c[0];
      l->al = f.al[0];
    }
  }
  if ((k = xn(n, "prstDash"))) {
    const char *v = xa(k, "val");
    l->dash = !strcmp(v, "solid") ? DA_SOLID : strstr(v, "Dot") || strstr(v, "DashDot") ? DA_DASHDOT : strstr(v, "ot") ? DA_DOT : !strncmp(v, "lg", 2) ? DA_LONG : DA_DASH;
    if (!strcmp(v, "dashDot") || !strcmp(v, "sysDashDot")) l->dash = DA_DASHDOT;
    else if (!strcmp(v, "sysDot") || !strcmp(v, "dot")) l->dash = DA_DOT;
  }
  if ((k = xn(n, "headEnd"))) for (i = 0; i < EN_COUNT; i++) if (!strcmp(xa(k, "type"), en[i])) l->head = (uint8_t)i;
  if ((k = xn(n, "tailEnd"))) for (i = 0; i < EN_COUNT; i++) if (!strcmp(xa(k, "type"), en[i])) l->tail = (uint8_t)i;
}
static void rd_shadow(Rd *r, const Node *sp, Shadow *s) {
  const Node *e = xn(sp, "effectLst"), *n;
  if (!e) {
    if (xn(sp, "effectDag")) lose(r->d, "図形の効果");
    return;
  }
  s->on = 0;
  for (n = e->kid; n; n = n->next) if (is(n, "outerShdw")) {
      s->on = 1;
      s->c = rd_color(r, n, &s->al);
      s->blur = len_pt(n, "blurRad", 0);
      s->dist = len_pt(n, "dist", 0);
      s->dir = (float)xf(n, "dir", 0) / 60000;
    }
    else lose(r->d, "光彩・反射などの効果");
  if (xn(sp, "scene3d/camera") && xn(sp, "sp3d/bevelT")) lose(r->d, "3-D 効果");
}

/* ── reading: text ─────────────────────────────────────────────────── */
static uint16_t rd_font(Rd *r, const char *s) {
  if (s[0] == '+') {
    int mj = !strncmp(s, "+mj", 3), ea = strstr(s, "-ea") != NULL;
    if (r->foreign) return (uint16_t)(mj ? (ea ? r->th.major_ea : r->th.major) : ea ? r->th.minor_ea : r->th.minor);
    return (uint16_t)str_id(mj ? "+mj" : "+mn");
  }
  return (uint16_t)str_id(s);
}
static void rd_rpr(Rd *r, const Node *n, Fmt *f, int full) {                     /* full: into the defaults of a level */
  const Node *k;
  const char *s;
  if (!n) return;
  if (*xa(n, "sz")) f->size = (uint16_t)CLAMP(xf(n, "sz", 1800) / 10, 10, 60000);
  if (*xa(n, "b")) f->b = xb(n, "b", 0) ? T_ON : T_OFF;
  if (*xa(n, "i")) f->i = xb(n, "i", 0) ? T_ON : T_OFF;
  if (*(s = xa(n, "u"))) f->u = strcmp(s, "none") ? T_ON : T_OFF;
  if (*(s = xa(n, "strike"))) f->s = strcmp(s, "noStrike") ? T_ON : T_OFF;
  if (*xa(n, "baseline")) {
    double b = xf(n, "baseline", 0);
    f->va = (int8_t)(b > 0 ? 1 : b < 0 ? -1 : 0);
  }
  for (k = n->kid; k; k = k->next) {
    if (is(k, "solidFill")) f->color = rd_color(r, k, NULL);
    else if (is(k, "gradFill")) {
      if (xn(k, "gsLst/gs")) f->color = rd_color(r, xn(k, "gsLst/gs"), NULL);
    }
    else if (is(k, "latin") && *(s = xa(k, "typeface"))) f->font = rd_font(r, s);
    else if (is(k, "ea") && *(s = xa(k, "typeface"))) f->ea = rd_font(r, s);
    else if (is(k, "highlight")) f->hilite = rd_color(r, k, NULL);
    else if (is(k, "hlinkClick") && !full) {
      const Rel *q = rel_id(r->rel, xa(k, "r:id"));
      int i;
      char t[32];
      if (q && q->ext) f->link = (uint16_t)str_id(q->to);
      else if (q) {
        for (i = 0; i < r->nsl; i++) if (!strcmp(r->sl[i], q->to)) {
            snprintf(t, sizeof t, "#%d", i + 1);
            f->link = (uint16_t)str_id(t);
          }
      }
    }
  }
}
static uint16_t bullet_char(const char *s, const char *font) {
  int c = u8_get(&s);
  if (strstr(font, "ingding") || c >= 0xF000) {
    c &= 0xFF;
    switch (c) {
    case 'l':
      return 0x25CF;
    case 'n':
      return 0x25A0;
    case 0xA7:
      return 0x25AA;
    case 'q':
      return 0x25A1;
    case 0xFC:
      return 0x2713;
    case 0xD8:
      return 0x27A2;
    case 'v':
      return 0x2756;
    case 'u':
      return 0x25C6;
    default:
      return 0x2022;
    }
  }
  return (uint16_t)(c > 0 && c < 0xF000 ? c : 0x2022);
}
static float space(const Node *n, float size, int line) {
  const Node *k;
  if ((k = xn(n, "spcPct"))) {
    const char *v = xa(k, "val");
    double q = strtod(v, NULL);
    if (!strchr(v, '%')) q /= 1000;
    return (float)(line ? CLAMP(q, 10, 1000) : CLAMP(q, 0, 1000) * size * 1.2 / 100);
  }
  if ((k = xn(n, "spcPts"))) {
    float q = (float)CLAMP(xf(k, "val", 0) / 100, 0, 1500);
    return line ? -fmaxf(q, 1) : q;
  }
  return INH;
}
static void rd_ppr(Rd *r, const Node *n, PFmt *p, float size) {
  const Node *k;
  const char *s, *bf = "";
  static const char *const nt[] = { "arabicPeriod", "arabicParenR", "alphaUcPeriod", "alphaLcPeriod", "romanLcPeriod", "circleNumDbPlain" };
  int i;
  if (!n) return;
  if (*xa(n, "marL")) p->marl = len_pt(n, "marL", 0);
  if (*xa(n, "indent")) p->indent = len_pt(n, "indent", 0);
  if (*(s = xa(n, "algn"))) p->align = (int8_t)(!strcmp(s, "ctr") ? AL_CENTER : !strcmp(s, "r") ? AL_RIGHT : !strcmp(s, "just") || !strcmp(s, "dist") ? AL_JUST : AL_LEFT);
  for (k = n->kid; k; k = k->next) {
    if (is(k, "lnSpc")) p->line = space(k, size, 1);
    else if (is(k, "spcBef")) p->before = space(k, size, 0);
    else if (is(k, "spcAft")) p->after = space(k, size, 0);
    else if (is(k, "buFont")) bf = xa(k, "typeface");
    else if (is(k, "buClr")) p->bcol = rd_color(r, k, NULL);
    else if (is(k, "buNone")) p->bullet = BU_NONE;
    else if (is(k, "buChar")) {
      p->bullet = BU_CHAR;
      p->bch = bullet_char(xa(k, "char"), bf);
    }
    else if (is(k, "buBlip")) {
      p->bullet = BU_CHAR;
      p->bch = 0x2022;
    }
    else if (is(k, "buAutoNum")) {
      p->bullet = BU_NUM;
      p->numty = 0;
      for (i = 0; i < COUNT(nt); i++) if (!strcmp(xa(k, "type"), nt[i])) p->numty = (int8_t)i;
      if (strstr(xa(k, "type"), "Paren") && !p->numty) p->numty = 1;
      if (strstr(xa(k, "type"), "circle")) p->numty = 5;
      p->start = (uint16_t)CLAMP(xf(k, "startAt", 1), 1, 30000);
    }
  }
}
static void rd_list(Rd *r, const Node *l, Lvl *lv) {
  char nm[16];
  int i;
  const Node *n;
  if (!l) return;
  for (i = -1; i < NLVL; i++) {
    if (i < 0) n = xn(l, "defPPr");
    else {
      snprintf(nm, sizeof nm, "lvl%dpPr", i + 1);
      n = xn(l, nm);
    }
    if (!n) continue;
    for (int j = i < 0 ? 0 : i; j < (i < 0 ? NLVL : i + 1); j++) {
      rd_rpr(r, xn(n, "defRPr"), &lv[j].f, 1);
      rd_ppr(r, n, &lv[j].p, (float)lv[j].f.size / 10);
    }
  }
}
static void add_run(Rd *r, Para *p, const char *s, Fmt f) {
  uint32_t id = fmt_id(&f);
  int c;
  (void)r;
  while ((c = u8_get(&s)) && p->n < 200000) {
    if (c == '\n' || c == '\r') c = ' ';
    if (c < 32 && c != '\t' && c != '\v') {
      if (c != 0x0B) continue;
    }
    if (p->n >= p->cap) {
      p->cap = p->cap * 2 + 32;
      p->t = xrealloc(p->t, sizeof(Ch) * (size_t)p->cap);
    }
    p->t[p->n++] = (Ch) {
      (uint32_t)c, id
    };
  }
}
static void rd_paras(Rd *r, const Node *tx, Body *b) {
  const Node *n, *k;
  Body e;
  int cnt = 0;
  body_init(&e, 18, C_NONE, AL_LEFT);
  for (n = tx ? tx->kid : NULL; n && cnt < 20000; n = n->next) if (is(n, "p")) {
      Para p = e.p[0];
      const Node *pp = xn(n, "pPr");
      Fmt ef = fmt_none();
      p.t = NULL;
      p.n = p.cap = 0;
      p.pf.lvl = (int8_t)CLAMP(xf(pp, "lvl", 0), 0, NLVL - 1);
      {
        const Node *q;
        float size = (float)b->lv[p.pf.lvl].f.size / 10;
        for (q = n->kid; q; q = q->next) if (is(q, "r") && *xa(xn(q, "rPr"), "sz")) {
            size = (float)xf(xn(q, "rPr"), "sz", 1800) / 100;
            break;
          }
        rd_ppr(r, pp, &p.pf, size);
      }
      for (k = n->kid; k; k = k->next) {
        Fmt f = fmt_none();
        if (is(k, "r")) {
          rd_rpr(r, xn(k, "rPr"), &f, 0);
          add_run(r, &p, xn(k, "t") ? xn(k, "t")->text : "", f);
        }
        else if (is(k, "br")) {
          rd_rpr(r, xn(k, "rPr"), &f, 0);
          add_run(r, &p, "\v", f);
        }
        else if (is(k, "fld")) {
          const char *t = xa(k, "type");
          rd_rpr(r, xn(k, "rPr"), &f, 0);
          if (!strcmp(t, "slidenum")) f.fld = FLD_NUM;
          else if (!strncmp(t, "datetime", 8)) f.fld = FLD_DATE;
          add_run(r, &p, f.fld ? "\xEF\xBF\xBC" : xn(k, "t") ? xn(k, "t")->text : "", f);
        }
        else if (is(k, "endParaRPr")) rd_rpr(r, k, &ef, 0);
        else if (is(k, "AlternateContent") || is(k, "m")) lose(r->d, "数式");
      }
      if (p.n) p.ef = p.t[p.n - 1].f;
      else p.ef = fmt_id(&ef);
      if (!cnt++) {
        int i;
        for (i = 0; i < b->n; i++) free(b->p[i].t);
        b->n = 0;
      }
      GROW(b->p, b->n);
      b->p[b->n++] = p;
    }
  body_free(&e);
}
static void rd_bodypr(Rd *r, const Node *n, Body *b) {
  const char *s;
  if (!n) return;
  b->ins[0] = len_pt(n, "lIns", b->ins[0]);
  b->ins[1] = len_pt(n, "tIns", b->ins[1]);
  b->ins[2] = len_pt(n, "rIns", b->ins[2]);
  b->ins[3] = len_pt(n, "bIns", b->ins[3]);
  if (*(s = xa(n, "anchor"))) b->anchor = !strcmp(s, "ctr") ? AN_MID : !strcmp(s, "b") ? AN_BOTTOM : AN_TOP;
  if (*(s = xa(n, "wrap"))) b->nowrap = !strcmp(s, "none");
  if (*(s = xa(n, "vert"))) b->vert = !strcmp(s, "vert") ? VT_90 : !strcmp(s, "vert270") ? VT_270 : !strcmp(s, "horz") ? VT_H : VT_EA;
  b->cols = (uint8_t)CLAMP(xf(n, "numCol", b->cols), 1, 9);
  if (xn(n, "normAutofit")) b->fit = FIT_SHRINK;
  else if (xn(n, "spAutoFit")) b->fit = FIT_SHAPE;
  else if (xn(n, "noAutofit")) b->fit = FIT_NONE;
  if (xn(n, "prstTxWarp") && strcmp(xa(xn(n, "prstTxWarp"), "prst"), "textNoShape")) lose(r->d, "ワードアートの変形");
}

/* ── reading: shapes ───────────────────────────────────────────────── */
static int rd_custom(const Node *g) {                                            /* custGeom with literal coordinates; guides are looked up */
  const Node *n, *k, *q;
  struct {
    const char *n;
    double v;
  } gd[256];
  int ng = 0, i;
  Path p = {0};
  double W = 0, H = 0;
  int bad = 0;
  for (n = xn(g, "pathLst") ? xn(g, "pathLst")->kid : NULL; n; n = n->next) {
    double w = xf(n, "w", 0), h = xf(n, "h", 0);
    W = fmax(W, w);
    H = fmax(H, h);
  }
#define VAL(s) val_(s, gd, ng, W, H, &bad)
  for (i = 0; i < 2; i++) for (n = xn(g, i ? "gdLst" : "avLst") ? xn(g, i ? "gdLst" : "avLst")->kid : NULL; n && ng < 256; n = n->next) {
      char op[16];
      double v[3] = { 0, 0, 0 };
      const char *f = xa(n, "fmla");
      int j, z;
      size_t c = strcspn(f, " ");
      snprintf(op, sizeof op, "%.*s", (int)MIN(c, 15), f);
      f += c;
      for (j = 0; j < 3; j++) {
        char t[40];
        f += strspn(f, " ");
        c = strcspn(f, " ");
        snprintf(t, sizeof t, "%.*s", (int)MIN(c, 39), f);
        f += c;
        if (!*t) break;
        char *e;
        v[j] = strtod(t, &e);
        if (*e) {
          v[j] = !strcmp(t, "w") ? W : !strcmp(t, "h") ? H : !strcmp(t, "hc") ? W / 2 : !strcmp(t, "vc") ? H / 2 : !strcmp(t, "r") ? W : !strcmp(t, "b") ? H : 0;
          for (z = 0; z < ng; z++) if (!strcmp(gd[z].n, t)) v[j] = gd[z].v;
        }
      }
      gd[ng].n = xa(n, "name");
      gd[ng++].v = !strcmp(op, "val") ? v[0] : !strcmp(op, "*/") ? (v[2] ? v[0] * v[1] / v[2] : 0) : !strcmp(op, "+-") ? v[0] + v[1] - v[2] : !strcmp(op, "+/") ? (v[2] ? (v[0] + v[1]) / v[2] : 0) : !strcmp(op, "?:") ? (v[0] > 0 ? v[1] : v[2]) : !strcmp(op, "min") ? fmin(v[0], v[1]) : !strcmp(op, "max") ? fmax(v[0], v[1]) : !strcmp(op, "abs") ? fabs(v[0]) : !strcmp(op, "sqrt") ? sqrt(fabs(v[0])) : !strcmp(op, "pin") ? CLAMP(v[1], v[0], v[2]) : !strcmp(op, "sin") ? v[0] * sin(v[1] / 60000 * 3.14159265 / 180) : !strcmp(op, "cos") ? v[0] * cos(v[1] / 60000 * 3.14159265 / 180) : 0;
    }
  for (n = xn(g, "pathLst") ? xn(g, "pathLst")->kid : NULL; n; n = n->next) {
    double w = xf(n, "w", 0), h = xf(n, "h", 0);
    float x[6], cx = 0, cy = 0;
    if (w <= 0) w = W > 0 ? W : 1;
    if (h <= 0) h = H > 0 ? H : 1;
    for (k = n->kid; k && p.n < 100000; k = k->next) {
      int m = 0;
      for (q = k->kid; q && m < 6; q = q->next) if (is(q, "pt")) {
          int a;
          for (a = 0; a < 2; a++) {
            const char *s = xa(q, a ? "y" : "x");
            char *e;
            double v = strtod(s, &e);
            int z;
            if (*e) {
              v = !strcmp(s, "r") || !strcmp(s, "w") ? w : !strcmp(s, "b") || !strcmp(s, "h") ? h : !strcmp(s, "hc") ? w / 2 : !strcmp(s, "vc") ? h / 2 : 0;
              for (z = 0; z < ng; z++) if (!strcmp(gd[z].n, s)) v = gd[z].v;
            }
            x[m++] = (float)(CLAMP(v, -1e10, 1e10) / (a ? h : w));
          }
        }
      if (is(k, "moveTo") && m >= 2) path_m(&p, x[0], x[1]);
      else if (is(k, "close")) path_z(&p);
      else if (!p.n) continue;
      else if (is(k, "lnTo") && m >= 2) path_l(&p, x[0], x[1]);
      else if (is(k, "cubicBezTo") && m >= 6) path_c(&p, x[0], x[1], x[2], x[3], x[4], x[5]);
      else if (is(k, "quadBezTo") && m >= 4) {
        path_c(&p, cx + (x[0] - cx) * 2 / 3, cy + (x[1] - cy) * 2 / 3, x[2] + (x[0] - x[2]) * 2 / 3, x[3] + (x[1] - x[3]) * 2 / 3, x[2], x[3]);
      }
      else if (is(k, "arcTo")) {
        double a[4];
        int j, z;
        static const char *const at[] = { "wR", "hR", "stAng", "swAng" };
        for (j = 0; j < 4; j++) {
          const char *s = xa(k, at[j]);
          char *e;
          a[j] = strtod(s, &e);
          if (*e) {
            a[j] = !strcmp(s, "cd4") ? 5400000 : !strcmp(s, "cd2") ? 10800000 : 0;
            for (z = 0; z < ng; z++) if (!strcmp(gd[z].n, s)) a[j] = gd[z].v;
          }
          a[j] = CLAMP(a[j], -1e9, 1e9);
        }
        float rx = (float)(a[0] / w), ry = (float)(a[1] / h), sa = (float)(a[2] / 60000), sw = CLAMP((float)(a[3] / 60000), -360, 360);
        path_arc(&p, cx - rx * cosf(sa * PI_F / 180), cy - ry * sinf(sa * PI_F / 180), rx, ry, sa, sw, 0);
        m = 0;
      }
      if (p.np) {
        cx = p.p[p.np * 2 - 2];
        cy = p.p[p.np * 2 - 1];
      }
    }
  }
  i = path_store(&p);
  path_free(&p);
  (void)bad;
  return i;
}
static void rd_xfrm(const Node *x, Shape *s) {
  if (!x) return;
  if (xn(x, "off")) {
    s->x = len_pt(xn(x, "off"), "x", 0);
    s->y = len_pt(xn(x, "off"), "y", 0);
  }
  if (xn(x, "ext")) {
    s->w = fmaxf(len_pt(xn(x, "ext"), "cx", 0), 0);
    s->h = fmaxf(len_pt(xn(x, "ext"), "cy", 0), 0);
  }
  s->rot = fmodf((float)xf(x, "rot", 0) / 60000 + 360, 360);
  s->fh = (uint8_t)xb(x, "flipH", 0);
  s->fv = (uint8_t)xb(x, "flipV", 0);
}
static int ph_type(const Node *p) {
  static const char *const t[] = { "", "title", "ctrTitle", "subTitle", "body", "obj", "pic", "dt", "ftr", "sldNum" };
  const char *s = xa(p, "type");
  int i;
  if (!p) return PH_NONE;
  if (!*s) return PH_OBJ;
  for (i = 1; i < COUNT(t); i++) if (!strcmp(s, t[i])) return i;
  return !strcmp(s, "hdr") || !strcmp(s, "sldImg") ? PH_NONE : PH_OBJ;
}
static const Shape *ph_base(const Slide *l, int type, int idx) {
  int i, pass;
  if (!l || !type) return NULL;
  for (pass = 0; pass < 3; pass++) for (i = 0; i < l->n; i++) {
      const Shape *s = &l->s[i];
      int t = s->ph;
      if (!t) continue;
      int ti = type == PH_TITLE || type == PH_CTITLE, tt = t == PH_TITLE || t == PH_CTITLE, fo = type >= PH_DATE;
      if (ti) {
        if (tt) return s;
        continue;
      }
      if (fo) {
        if (t == type) return s;
        continue;
      }
      if (tt || t >= PH_DATE) continue;
      if (pass == 0 ? s->phx == idx && idx : pass == 1 ? t == type : (type == PH_OBJ || type == PH_BODY || type == PH_SUB || type == PH_PIC) && (t == PH_BODY || t == PH_OBJ) && l->type == -1) return s;
    }
  return NULL;
}
static void rd_geom(Rd *r, const Node *sp, Shape *s) {
  const Node *g = xn(sp, "prstGeom"), *a;
  int k;
  if (g) {
    const char *p = xa(g, "prst");
    s->path = 0;
    s->geoname = 0;
    k = geo_find(p);
    if (k < 0) {
      s->geoname = str_id(p);
      k = G_RECT;
      if (!strncmp(p, "bentConnector", 13)) {
        k = geo_find("bentConnector3");
        s->geoname = 0;
      }
      else if (!strncmp(p, "curvedConnector", 15)) {
        k = geo_find("curvedConnector3");
        s->geoname = 0;
      }
      else if (!strncmp(p, "actionButton", 12)) s->geoname = str_id(p);
      else lose(r->d, "一部の図形の形 (四角形で表示)");
    }
    s->geo = k;
    memcpy(s->adj, geos[k].adj, sizeof geos[k].adj);
    s->nadj = geos[k].nadj;
    if ((a = xn(g, "avLst"))) for (a = a->kid; a; a = a->next) {
        const char *n = xa(a, "name"), *f = xa(a, "fmla");
        int i = !strncmp(n, "adj", 3) ? (n[3] ? atoi(n + 3) - 1 : 0) : -1;
        if (i >= 0 && i < 8 && !strncmp(f, "val ", 4)) {
          s->adj[i] = (int)CLAMP(strtod(f + 4, NULL), -21600000., 21600000.);
          if (s->geoname) s->nadj = MAX(s->nadj, i + 1);
        }
      }
  } else if ((g = xn(sp, "custGeom"))) {
    s->path = rd_custom(g);
    s->geoname = 0;
    if (!s->path) s->geo = G_RECT;
  }
}
static int next_id(Rd *r, const Node *nv) {
  int id = (int)CLAMP(xf(nv, "id", 0), 0, 1e9);
  if (id < 1 || shape_find(r->cur, id)) return 0;
  r->d->ids = MAX(r->d->ids, id);
  return id;
}
static void rd_link(Rd *r, const Node *nv, Shape *s) {
  const Node *k = xn(nv, "hlinkClick");
  Fmt f = fmt_none();
  Node w;
  if (!k) return;
  memset(&w, 0, sizeof w);
  w.kid = (Node *)(uintptr_t)nv->kid;
  w.name = "";
  rd_rpr(r, &w, &f, 0);
  s->link = f.link;
}
static void push(Rd *r, Shape *s, const Node *nv) {
  if (*xa(nv, "descr")) s->alt = str_id(xa(nv, "descr"));
  s->grp = r->grp;
  if (r->cur->n < 20000) slide_add(r->d, r->cur, s);
  else shape_free(s);
}
static void rd_sp(Rd *r, const Node *n) {
  const Node *nv = xn(n, is(n, "cxnSp") ? "nvCxnSpPr/cNvPr" : is(n, "pic") ? "nvPicPr/cNvPr" : "nvSpPr/cNvPr"), *np = xn(n, is(n, "cxnSp") ? "nvCxnSpPr" : is(n, "pic") ? "nvPicPr" : "nvSpPr"), *ph = xn(np, "nvPr/ph"), *sp = xn(n, "spPr"), *st = xn(n, "style"), *tx = xn(n, "txBody"), *k;
  int type = ph_type(ph), idx = (int)xf(ph, "idx", 0), i, pic = is(n, "pic");
  const Shape *b;
  Shape s;
  Fill f;
  float al;
  if (xb(nv, "hidden", 0)) return;
  if (ph && !type) return;
  if ((b = ph_base(r->lay, type, idx))) {
    s = shape_dup(b);
    s.link = s.alt = s.name = 0;
    body_set(&s.b, "");
    if (r->is_layout) s.grp = 0;
  }
  else {
    s = shape_make(K_SHAPE, G_RECT, 0, 0, 0, 0);
    s.fill = none();
    memcpy(s.b.lv, type == PH_TITLE || type == PH_CTITLE ? r->title : type && type < PH_DATE ? r->body : r->def, sizeof s.b.lv);
    s.b.anchor = AN_TOP;
    s.b.fit = FIT_NONE;
  }
  s.id = next_id(r, nv);
  s.ph = (uint8_t)type;
  s.phx = idx;
  if (*xa(nv, "name")) s.name = str_id(xa(nv, "name"));
  rd_xfrm(xn(sp, "xfrm"), &s);
  rd_geom(r, sp, &s);
  if (st) {
    if ((k = xn(st, "fillRef")) && xf(k, "idx", 0) > 0) {
      s.fill = none();
      s.fill.type = FI_SOLID;
      s.fill.c[0] = rd_color(r, k, &s.fill.al[0]);
      if (s.fill.c[0] == C_NONE) s.fill.type = FI_NONE;
    }
    if ((k = xn(st, "lnRef")) && (i = (int)xf(k, "idx", 0)) > 0) {
      s.line.on = 1;
      s.line.c = rd_color(r, k, &s.line.al);
      s.line.w = r->lnw[MIN(i, 3)];
      if (s.line.c == C_NONE) s.line.on = 0;
    }
    if ((k = xn(st, "fontRef"))) {
      Color c = rd_color(r, k, &al);
      if (c != C_NONE) for (i = 0; i < NLVL; i++) s.b.lv[i].f.color = c;
    }
  }
  if (rd_fill(r, sp, &f)) s.fill = f;
  rd_line(r, xn(sp, "ln"), &s.line);
  rd_shadow(r, sp, &s.sh);
  if (is(n, "cxnSp") || (s.geo >= 0 && !s.path && !s.geoname && geos[s.geo].group == 'l')) {
    if (geos[s.geo].group != 'l') s.geo = geo_find("line");
    s.kind = K_LINE;
    s.fill = none();
    if ((k = xn(np, "cNvCxnSpPr/stCxn"))) {
      s.c0 = (int)xf(k, "id", 0);
      s.s0 = (int)xf(k, "idx", 0) & 3;
    }
    if ((k = xn(np, "cNvCxnSpPr/endCxn"))) {
      s.c1 = (int)xf(k, "id", 0);
      s.s1 = (int)xf(k, "idx", 0) & 3;
    }
  }
  if (pic) {
    const Node *bf = xn(n, "blipFill"), *c = xn(bf, "srcRect");
    static const char *const cr[] = { "l", "t", "r", "b" };
    s.kind = K_PIC;
    s.fill = none();
    s.img = rd_image(r, xa(xn(bf, "blip"), "r:embed"));
    s.al = (float)xf(xn(bf, "blip/alphaModFix"), "amt", 1e5) / 1e5f;
    for (i = 0; i < 4; i++) s.crop[i] = CLAMP((float)xf(c, cr[i], 0) / 1e5f, -5, .99f);
    if (s.crop[0] + s.crop[2] > .99f || s.crop[1] + s.crop[3] > .99f) memset(s.crop, 0, sizeof s.crop);
    if (xn(np, "nvPr/videoFile") || xn(np, "nvPr/audioFile")) lose(r->d, "動画と音声");
    if (xn(bf, "blip/duotone") || xn(bf, "blip/lum") || xn(bf, "blip/grayscl")) lose(r->d, "画像の色の調整");
    if (!s.img) {
      s.kind = K_SHAPE;
      s.fill.type = FI_SOLID;
      s.fill.c[0] = 0xE2E5EA;
    }
  }
  if (tx || !b) {
    rd_bodypr(r, xn(tx, "bodyPr"), &s.b);
    rd_list(r, xn(tx, "lstStyle"), s.b.lv);
  }
  if (tx) rd_paras(r, tx, &s.b);
  if (s.w <= 0 && s.h <= 0 && !type) {
    shape_free(&s);
    return;
  }
  rd_link(r, nv, &s);
  push(r, &s, nv);
}
static const Node *tst_part(const Node *st, const char *p) {
  const Node *n = xn(st, p);
  return n;
}
static void rd_table(Rd *r, const Node *t, Shape *s) {
  const Node *n, *k, *pr = xn(t, "tblPr"), *st = NULL;
  int nc = 0, nr = 0, i, j;
  Table *q;
  float w[TBL_MAX] = {0};
  const char *sid = xn(pr, "tableStyleId") ? xn(pr, "tableStyleId")->text : "";
  int built = 0;
  for (n = xn(t, "tblGrid") ? xn(t, "tblGrid")->kid : NULL; n && nc < TBL_MAX; n = n->next) if (is(n, "gridCol")) w[nc++] = fmaxf(len_pt(n, "w", 72), 1);
  for (n = t->kid; n; n = n->next) nr += is(n, "tr");
  if (!nc || !nr) return;
  if (nr > TBL_MAX) {
    nr = TBL_MAX;
    lose(r->d, "表の 61 行目以降");
  }
  q = table_new(nr, nc, 100, 20);
  memcpy(q->cw, w, sizeof(float) * (size_t)nc);
  q->header = (uint8_t)xb(pr, "firstRow", 0);
  q->band = (uint8_t)xb(pr, "bandRow", 0);
  if (r->tst && *sid) for (n = xn(r->tst->root, "tblStyleLst") ? xn(r->tst->root, "tblStyleLst")->kid : NULL; n; n = n->next) if (!strcmp(xa(n, "styleId"), sid)) st = n;
  if (!st && !strcmp(sid, "{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}")) {
    table_style(q, 1);
    built = 1;
  }
  else {
    Fill f0 = none();
    for (i = 0; i < nr * nc; i++) {
      q->c[i].fill = f0;
      for (j = 0; j < NLVL; j++) {
        q->c[i].b.lv[j].f.color = r->def[j].f.color;
        q->c[i].b.lv[j].f.b = T_OFF;
      }
    }
    q->border.on = 0;
  }
  for (i = 0; i < nr * nc; i++) {
    q->c[i].b.anchor = AN_TOP;
    for (j = 0; j < NLVL; j++) {
      q->c[i].b.lv[j].f.size = r->def[j].f.size;
      q->c[i].b.lv[j].f.font = r->def[j].f.font;
    }
  }
  for (i = 0, n = t->kid; n && i < nr; n = n->next) if (is(n, "tr")) {
      q->rh[i] = fmaxf(len_pt(n, "h", 20), 1);
      for (j = 0, k = n->kid; k && j < nc; k = k->next) if (is(k, "tc")) {
          Cell *c = &CELL(q, i, j);
          const Node *cp = xn(k, "tcPr"), *z;
          int v;
          if (st) for (v = 0; v < 3; v++) {
              const Node *p = tst_part(st, v == 0 ? "wholeTbl" : v == 1 ? "band1H" : "firstRow");
              if (!p || (v == 1 && (!q->band || (q->header && !i) || (i - q->header) % 2)) || (v == 2 && (!q->header || i))) continue;
              rd_fill(r, xn(p, "tcStyle/fill"), &c->fill);
              if ((z = xn(p, "tcStyle/tcBdr/insideH/ln")) && !q->border.on && v == 0) rd_line(r, z, &q->border);
              z = xn(p, "tcTxStyle");
              if (z) {
                Color col = rd_color(r, z, NULL);
                for (int e = 0; e < NLVL; e++) {
                  if (col != C_NONE) c->b.lv[e].f.color = col;
                  if (xb(z, "b", 0)) c->b.lv[e].f.b = T_ON;
                }
              }
            }
          if (built && 0) {} rd_fill(r, cp, &c->fill);
          if ((z = xn(cp, "lnB")) || (z = xn(cp, "lnR"))) {
            Line l = q->border;
            rd_line(r, z, &l);
            if (l.on) q->border = l;
          }
          c->b.ins[0] = len_pt(cp, "marL", 7.2f);
          c->b.ins[1] = len_pt(cp, "marT", 3.6f);
          c->b.ins[2] = len_pt(cp, "marR", 7.2f);
          c->b.ins[3] = len_pt(cp, "marB", 3.6f);
          if (*xa(cp, "anchor")) c->b.anchor = !strcmp(xa(cp, "anchor"), "ctr") ? AN_MID : !strcmp(xa(cp, "anchor"), "b") ? AN_BOTTOM : AN_TOP;
          if (strstr(xa(cp, "vert"), "vert")) c->b.vert = !strcmp(xa(cp, "vert"), "vert270") ? VT_270 : !strcmp(xa(cp, "vert"), "vert") ? VT_90 : VT_EA;
          c->cs = (uint8_t)CLAMP(xf(k, "gridSpan", 1), 1, nc - j);
          c->rs = (uint8_t)CLAMP(xf(k, "rowSpan", 1), 1, nr - i);
          if (xb(k, "hMerge", 0) || xb(k, "vMerge", 0)) c->cs = c->rs = 0;
          rd_paras(r, xn(k, "txBody"), &c->b);
          j++;
        }
      i++;
    }
  for (i = 0; i < nr; i++) for (j = 0; j < nc; j++) {
      int a, b, cs = CELL(q, i, j).cs, rs = CELL(q, i, j).rs;  /* overlapping spans */
      if (cs) for (a = i; a < i + rs; a++) for (b = j; b < j + cs; b++) if (a != i || b != j) CELL(q, a, b).cs = CELL(q, a, b).rs = 0;
    }
  s->kind = K_TABLE;
  s->tb = q;
  table_fit(&r->d->s, s);
}
static int rich(const Node *n) {
  Buf b = {0};
  const Node *p, *q;
  int id;
  buf_str(&b, "");
  for (p = xn(n, "rich") ? xn(n, "rich")->kid : NULL; p; p = p->next) for (q = p->kid; q; q = q->next) if (is(q, "r") && xn(q, "t")) buf_str(&b, xn(q, "t")->text);
  if (!b.n && xn(n, "strRef/strCache/pt/v")) buf_str(&b, xn(n, "strRef/strCache/pt/v")->text);
  id = str_id(b.p);
  free(b.p);
  return id;
}
static const Node *cache(const Node *n) {
  const Node *k;
  if (!n) return NULL;
  for (k = n->kid; k; k = k->next) {
    if (is(k, "strCache") || is(k, "numCache") || is(k, "strLit") || is(k, "numLit")) return k;
    if (is(k, "strRef") || is(k, "numRef")) return cache(k);
    if (is(k, "multiLvlStrRef")) return xn(k, "multiLvlStrCache/lvl");
  }
  return NULL;
}
static void rd_chart(Rd *r, const char *id, Shape *s) {
  static const struct {
    const char *n;
    int t;
  } T[] = { {"barChart", CH_COL}, {"lineChart", CH_LINE}, {"areaChart", CH_AREA}, {"pieChart", CH_PIE}, {"doughnutChart", CH_DONUT}, {"bar3DChart", CH_COL}, {"line3DChart", CH_LINE}, {"area3DChart", CH_AREA}, {"pie3DChart", CH_PIE}, {"ofPieChart", CH_PIE}, {"scatterChart", CH_LINE}, {"radarChart", CH_LINE}, {"bubbleChart", CH_LINE}, {"stockChart", CH_LINE} };
  const Rel *q = rel_id(r->rel, id);
  Xml *x = q ? part(r, q->to) : NULL;
  const Node *c = x ? xn(x->root, "chartSpace/chart") : NULL, *pa = xn(c, "plotArea"), *n, *k, *v, *first = NULL;
  Chart *o;
  int ns = 0, nc = 0, type = CH_COL, i, kinds = 0;
  if (!pa) {
    xml_free(x);
    return;
  }
  for (n = pa->kid; n; n = n->next) for (i = 0; i < COUNT(T); i++) if (is(n, T[i].n)) {
        if (!first) {
          first = n;
          type = T[i].t;
        }
        kinds++;
        if (i >= 5) lose(r->d, "一部のグラフの種類");
        for (k = n->kid; k; k = k->next) if (is(k, "ser")) {
            ns++;
            nc = MAX(nc, (int)CLAMP(xf(xn(cache(xn(k, xn(k, "val") ? "val" : "yVal")), "ptCount"), "val", 0), 0, 2000));
          }
      }
  if (kinds > 1) lose(r->d, "複合グラフの種類の違い");
  if (type == CH_COL && first) {
    if (!strcmp(xa(xn(first, "barDir"), "val"), "bar")) type = CH_BAR;
    else if (strstr(xa(xn(first, "grouping"), "val"), "tacked")) type = CH_STACK;
  }
  ns = MIN(ns, 50);
  o = chart_new(type, ns, nc);
  for (i = 0; i < ns * nc; i++) o->v[i] = NAN;
  o->legend = xn(c, "legend") != NULL;
  o->title = rich(xn(c, "title/tx"));
  if (xn(c, "title") && !o->title && ns == 1 && !xb(xn(c, "autoTitleDeleted"), "val", 0)) {
    Buf b = {0};
    (void)b;
  }
  o->grid = xn(pa, "valAx/majorGridlines") != NULL || type == CH_PIE || type == CH_DONUT;
  o->labels = xb(xn(first, "dLbls/showVal"), "val", 0) || xb(xn(first, "dLbls/showPercent"), "val", 0) || xb(xn(first, "ser/dLbls/showVal"), "val", 0) || xb(xn(first, "ser/dLbls/showPercent"), "val", 0);
  o->ink = r->def[0].f.color;
  for (i = 0, n = pa->kid; n; n = n->next) if (strstr(n->name, "Chart")) for (k = n->kid; k; k = k->next) if (is(k, "ser") && i < ns) {
          const Node *t = cache(xn(k, "tx")), *cc = cache(xn(k, xn(k, "cat") ? "cat" : "xVal")), *vv = cache(xn(k, xn(k, "val") ? "val" : "yVal"));
          int j;
          o->sname[i] = xn(t, "pt/v") ? str_id(xn(t, "pt/v")->text) : xn(k, "tx/v") ? str_id(xn(k, "tx/v")->text) : 0;
          if (cc && !i) for (v = cc->kid; v; v = v->next) if (is(v, "pt") && (j = (int)xf(v, "idx", -1)) >= 0 && j < nc && xn(v, "v")) o->cname[j] = str_id(xn(v, "v")->text);
          if (vv) for (v = vv->kid; v; v = v->next) if (is(v, "pt") && (j = (int)xf(v, "idx", -1)) >= 0 && j < nc && xn(v, "v")) {
                double z = strtod(xn(v, "v")->text, NULL);
                o->v[i * nc + j] = isfinite(z) ? z : NAN;
              }
          i++;
        }
  if (type == CH_PIE || type == CH_DONUT) o->ns = MIN(o->ns, 1);
  s->kind = K_CHART;
  s->ch = o;
  xml_free(x);
}
static void rd_tree(Rd *r, const Node *t);
typedef struct {
  Shape g;
  float cx, cy, cw, ch;
} Gx;
static void gx_apply(const Gx *x, Shape *s) {                                    /* from the coordinates of the group to those outside */
  float kx = x->cw > 0 ? x->g.w / x->cw : 1, ky = x->ch > 0 ? x->g.h / x->ch : 1, X, Y, cx = (s->x + s->w / 2 - x->cx) * kx, cy = (s->y + s->h / 2 - x->cy) * ky;
  Mat m = mat_shape(&x->g);
  int turn = fabsf(fmodf(s->rot, 180) - 90) < 45, j;
  mat_pt(&m, cx, cy, &X, &Y);
  if (s->tb) {
    for (j = 0; j < s->tb->cols; j++) s->tb->cw[j] *= kx;
    for (j = 0; j < s->tb->rows; j++) s->tb->rh[j] *= ky;
  }
  s->w *= turn ? ky : kx;
  s->h *= turn ? kx : ky;
  if (x->g.fh != x->g.fv) s->rot = 360 - s->rot;
  s->fh ^= x->g.fh;
  s->fv ^= x->g.fv;
  s->rot = fmodf(s->rot + x->g.rot + 360, 360);
  s->x = X - s->w / 2;
  s->y = Y - s->h / 2;
}
static void rd_group(Rd *r, const Node *n, const Shape *frame) {                 /* frame: a diagram inside a graphic frame */
  const Node *pr = xn(n, "grpSpPr"), *x = xn(pr, "xfrm");
  Gx g;
  int i, n0 = r->cur->n, top = !r->grp;
  Fill keep = r->gfill;
  if (r->depth > 40) return;
  memset(&g, 0, sizeof g);
  if (frame) {
    g.g = *frame;
    g.cw = frame->w;
    g.ch = frame->h;
  }
  else {
    rd_xfrm(x, &g.g);
    g.cx = len_pt(xn(x, "chOff"), "x", g.g.x);
    g.cy = len_pt(xn(x, "chOff"), "y", g.g.y);
    g.cw = len_pt(xn(x, "chExt"), "cx", g.g.w);
    g.ch = len_pt(xn(x, "chExt"), "cy", g.g.h);
  }
  if (top) {
    r->grp = frame ? frame->id : next_id(r, xn(n, "nvGrpSpPr/cNvPr"));
    if (!r->grp) r->grp = ++r->d->ids;
  }
  rd_fill(r, pr, &r->gfill);
  r->depth++;
  rd_tree(r, n);
  r->depth--;
  for (i = n0; i < r->cur->n; i++) if (x || frame) gx_apply(&g, &r->cur->s[i]);
  r->gfill = keep;
  if (top) r->grp = 0;
}
static void rd_frame(Rd *r, const Node *n) {
  const Node *nv = xn(n, "nvGraphicFramePr/cNvPr"), *g = xn(n, "graphic/graphicData"), *k, *ph = xn(n, "nvGraphicFramePr/nvPr/ph");
  const char *u = xa(g, "uri");
  Shape s = shape_make(K_SHAPE, G_RECT, 0, 0, 0, 0);
  s.fill = none();
  s.id = next_id(r, nv);
  if (*xa(nv, "name")) s.name = str_id(xa(nv, "name"));
  rd_xfrm(xn(n, "xfrm"), &s);
  if (ph) {
    s.ph = (uint8_t)ph_type(ph);
    s.phx = (int)xf(ph, "idx", 0);
  }
  if (strstr(u, "/table") && (k = xn(g, "tbl"))) rd_table(r, k, &s);
  else if (strstr(u, "/chart") && (k = xn(g, "chart"))) rd_chart(r, xa(k, "r:id"), &s);
  else if (strstr(u, "/diagram") && (k = xn(g, "relIds"))) {
    const Rel *q = rel_id(r->rel, xa(k, "r:dm")), *w;
    Xml *x = q ? part(r, q->to) : NULL, *y;
    const Node *e = x ? xn(x->root, "dataModel/extLst") : NULL;
    lose(r->d, "SmartArt の編集機能 (図形に変換)");
    for (e = e ? e->kid : NULL; e; e = e->next) if (xn(e, "dataModelExt")) break;
    w = rel_id(r->rel, xa(xn(e, "dataModelExt"), "relId"));
    if (!w) w = rel_type(r->rel, "diagramDrawing");
    if (w && (y = part(r, w->to))) {
      Rels rr = rels(r, w->to), *keep = r->rel;
      const Slide *lay = r->lay;
      r->rel = &rr;
      r->lay = NULL;
      if (!s.id) s.id = ++r->d->ids;
      if (xn(y->root, "drawing/spTree")) rd_group(r, xn(y->root, "drawing/spTree"), &s);
      r->rel = keep;
      r->lay = lay;
      rels_free(&rr);
      xml_free(y);
    }
    xml_free(x);
    shape_free(&s);
    return;
  } else if ((k = xn(g, "oleObj")) || (k = xn(g, "AlternateContent"))) {
    const Node *p = xn(k, "pic");
    if (!p) p = xn(k, "Fallback/oleObj/pic");
    lose(r->d, "埋め込みオブジェクト (絵として表示)");
    if (p) {
      shape_free(&s);
      rd_sp(r, p);
      return;
    }
  } else lose(r->d, "一部の埋め込み要素");
  if (s.kind == K_SHAPE) {
    shape_free(&s);
    return;
  }
  push(r, &s, nv);
}
static void rd_tree(Rd *r, const Node *t) {
  const Node *n, *k;
  for (n = t->kid; n; n = n->next) {
    if (is(n, "sp") || is(n, "cxnSp") || is(n, "pic")) rd_sp(r, n);
    else if (is(n, "grpSp")) rd_group(r, n, NULL);
    else if (is(n, "graphicFrame")) rd_frame(r, n);
    else if (is(n, "contentPart")) lose(r->d, "手書きインク");
    else if (is(n, "AlternateContent") && r->depth < 40) {
      k = xn(n, "Fallback");
      if (!k || !k->kid) k = xn(n, "Choice");
      r->depth++;
      if (k) rd_tree(r, k);
      r->depth--;
    }
  }
}
static void rd_bg(Rd *r, const Node *c, Slide *s) {
  const Node *b = xn(c, "bg"), *k;
  Fill f;
  if (!b) return;
  if (rd_fill(r, xn(b, "bgPr"), &f)) {
    s->bg = f;
    s->has_bg = f.type != FI_NONE;
  }
  else if ((k = xn(b, "bgRef"))) {
    f = none();
    f.type = FI_SOLID;
    f.c[0] = rd_color(r, k, &f.al[0]);
    s->bg = f;
    s->has_bg = f.c[0] != C_NONE;
  }
}
static void rd_theme(Rd *r, const char *name) {
  static const char *const S[] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink" };
  Xml *x = part(r, name);
  const Node *t = x ? xn(x->root, "theme/themeElements") : NULL, *n;
  int i, f = r->foreign;
  if (!t) {
    xml_free(x);
    return;
  }
  r->foreign = 0;
  snprintf(r->th.name, sizeof r->th.name, "%.60s", xa(xn(x->root, "theme"), "name"));
  for (i = 0; i < 12; i++) if ((n = xn(xn(t, "clrScheme"), S[i]))) {
      Color c = rd_color(r, n, NULL);
      if (c != C_NONE && !IS_TC(c)) r->th.c[i] = c;
    }
  r->foreign = f;
  for (i = 0; i < 2; i++) {
    const Node *q = xn(t, i ? "fontScheme/minorFont" : "fontScheme/majorFont");
    const char *l = xa(xn(q, "latin"), "typeface"), *e = xa(xn(q, "ea"), "typeface");
    if (!*e && q) for (n = q->kid; n; n = n->next) if (!strcmp(xa(n, "script"), "Jpan")) e = xa(n, "typeface");
    if (i) {
      r->th.minor = str_id(*l ? l : "Arial");
      r->th.minor_ea = str_id(e);
    }
    else {
      r->th.major = str_id(*l ? l : "Arial");
      r->th.major_ea = str_id(e);
    }
  }
  for (i = 1, n = xn(t, "fmtScheme/lnStyleLst") ? xn(t, "fmtScheme/lnStyleLst")->kid : NULL; n && i < 4; n = n->next, i++) r->lnw[i] = len_pt(n, "w", 1);
  xml_free(x);
}

/* transitions and animations */
static const char *const tr_name[TR_COUNT] = { "", "fade", "push", "wipe", "cover", "pull", "split", "zoom", "dissolve", "blinds", "wheel", "morph" };
static void rd_trans(Rd *r, const Node *sl, Slide *s) {
  const Node *t = xn(sl, "transition"), *n, *k;
  int i;
  const char *d;
  for (n = sl->kid; n && !t; n = n->next) if (is(n, "AlternateContent") && !(t = xn(n, "Choice/transition"))) t = xn(n, "Fallback/transition");
  if (!t) return;
  s->tr.dur = *xa(t, "p14:dur") ? (float)CLAMP(xf(t, "p14:dur", 700) / 1000, 0, 60) : !strcmp(xa(t, "spd"), "slow") ? 1.2f : !strcmp(xa(t, "spd"), "med") ? .8f : .5f;
  s->tr.click = (uint8_t)xb(t, "advClick", 1);
  s->tr.after = *xa(t, "advTm") ? (float)CLAMP(xf(t, "advTm", 0) / 1000, 0, 86400) : -1;
  for (k = t->kid; k; k = k->next) {
    if (is(k, "sndAc")) {
      lose(r->d, "画面切り替えの音");
      continue;
    }
    if (is(k, "extLst")) continue;
    for (i = 1; i < TR_COUNT; i++) if (is(k, tr_name[i])) break;
    s->tr.type = (uint8_t)(i < TR_COUNT ? i : is(k, "warp") ? TR_ZOOM : TR_FADE);
    d = xa(k, "dir");
    s->tr.dir = !strncmp(d, "u", 1) ? DIR_U : !strncmp(d, "r", 1) ? DIR_R : !strncmp(d, "d", 1) ? DIR_D : DIR_L;
  }
}
static double max_dur(const Node *n) {
  double m = 0;
  const Node *k;
  for (k = n->kid; k; k = k->next) {
    if (is(k, "cTn")) {
      double d = xf(k, "dur", 0), dl = xf(xn(k, "stCondLst/cond"), "delay", 0);
      m = fmax(m, (d > 1 ? d * (xb(k, "autoRev", 0) ? 2 : 1) : 0) + dl);
    }
    m = fmax(m, max_dur(k));
  }
  return m;
}
static const Node *find(const Node *n, const char *name) {
  const Node *k, *q;
  for (k = n->kid; k; k = k->next) {
    if (is(k, name)) return k;
    if ((q = find(k, name))) return q;
  }
  return NULL;
}
static int fx_id(int cls, int fx) {
  static const int en[FX_COUNT] = { 1, 10, 2, 23, 22, 42, 49, 53, 53 };
  return cls == AN_EMPH ? (fx == FX_SPIN ? 8 : fx == FX_GROW ? 6 : fx == FX_FADE ? 9 : 26) : en[fx];
}
static void rd_anims(Rd *r, const Node *n, Slide *s) {
  const Node *k;
  for (k = n->kid; k; k = k->next) {
    const char *c = is(k, "cTn") ? xa(k, "presetClass") : "";
    if (is(k, "cTn") && !strcmp(xa(k, "nodeType"), "interactiveSeq")) {
      lose(r->d, "クリックした図形で始まるアニメーション");
      continue;
    }
    if (!*c) {
      rd_anims(r, k, s);
      continue;
    }
    const Node *t = find(k, "spTgt"), *p = t ? find(t, "pRg") : NULL;
    Anim a;
    int id = (int)xf(k, "presetID", 0), sub = (int)xf(k, "presetSubtype", 0), i, hit = 0;
    const char *nt = xa(k, "nodeType");
    memset(&a, 0, sizeof a);
    if (!t || !strcmp(c, "mediacall") || !strcmp(c, "path") || !strcmp(c, "verb")) {
      lose(r->d, "軌跡などの一部のアニメーション");
      continue;
    }
    a.target = (int)xf(t, "spid", 0);
    a.para = p ? (int)CLAMP(xf(p, "st", 0), 0, 10000) : -1;
    a.cls = (uint8_t)(!strcmp(c, "emph") ? AN_EMPH : !strcmp(c, "exit") ? AN_EXIT : AN_ENTR);
    for (i = 0; i < FX_COUNT; i++) if (fx_id(a.cls, i) == id && (a.cls != AN_EMPH || i == FX_SPIN || i == FX_GROW || i == FX_FADE || i == FX_PULSE)) {
        a.fx = (uint8_t)i;
        hit = 1;
        break;
      }
    if (!hit) {
      a.fx = a.cls == AN_EMPH ? FX_PULSE : id == 47 || id == 37 ? FX_FLOAT : FX_FADE;
      if (id != 47 && id != 37) lose(r->d, "一部のアニメーションの動き");
    }
    if (id == 53 && a.cls != AN_EMPH) a.fx = FX_ZOOM;
    a.dir = (uint8_t)(sub & 1 ? DIR_D : sub & 2 ? DIR_L : sub & 8 ? DIR_R : DIR_U);
    if (id == 47) a.dir = DIR_D;
    if (a.fx == FX_WIPE) a.dir = (uint8_t)(sub == 1 ? DIR_D : sub == 2 ? DIR_L : sub == 4 ? DIR_U : DIR_R);
    a.start = (uint8_t)(!strncmp(nt, "with", 4) ? ST_WITH : !strncmp(nt, "after", 5) ? ST_AFTER : ST_CLICK);
    a.delay = (float)CLAMP(xf(xn(k, "stCondLst/cond"), "delay", 0) / 1000, 0, 600);
    a.dur = a.fx == FX_APPEAR ? 0 : (float)CLAMP(max_dur(k) / 1000, 0, 600);
    for (i = 0; i < s->n; i++) if (s->s[i].id == a.target || s->s[i].grp == a.target) break;
    if (i < s->n && s->na < 5000) {
      GROW(s->an, s->na);
      s->an[s->na++] = a;
    }
  }
}

static void rd_colormap(Rd *r, const Node *m) {
  static const char *const k[] = { "tx1", "bg1", "tx2", "bg2" }, *const v[] = { "dk1", "lt1", "dk2", "lt2" };
  int i, j;
  for (i = 0; i < 4; i++) {
    r->map[i] = i;
    for (j = 0; j < 4; j++) if (!strcmp(xa(m, k[i]), v[j])) r->map[i] = j;
  }
}
typedef struct {
  char p[300];
  int lay;
} LMap;
Deck *pptx_read(const unsigned char *p, size_t n, char *err, size_t cap) {
  Rd R, *r = &R;
  Rels root, pr;
  Xml *x = NULL;
  const Node *ps, *k;
  char main[300] = "ppt/presentation.xml";
  int i, j, nm = 0, no;
  LMap *lm = NULL;
  Deck *d;
  const Rel *q;
  Body t;
  memset(r, 0, sizeof R);
  r->z = (Zip) {
    p, n
  };
  r->gfill = none();
  if (n > 8 && !memcmp(p, "\xD0\xCF\x11\xE0", 4)) {
    snprintf(err, cap, "パスワード付きか、古い形式 (.ppt) のファイルです。PowerPoint などで .pptx に保存し直してください。");
    return NULL;
  }
  root = rels(r, "");
  {
    Xml *y = part(r, "_rels/.rels");
    const Node *e;
    if (y && xn(y->root, "Relationships")) for (e = xn(y->root, "Relationships")->kid; e; e = e->next) if (strstr(xa(e, "Type"), "/officeDocument") && strlen(xa(e, "Type")) > 14 && !strcmp(strrchr(xa(e, "Type"), '/'), "/officeDocument")) resolve("", xa(e, "Target"), main, sizeof main);
    xml_free(y);
  }
  rels_free(&root);
  x = part(r, main);
  ps = x ? xn(x->root, "presentation") : NULL;
  if (!ps) {
    xml_free(x);
    snprintf(err, cap, "プレゼンテーションとして読み込めません (壊れているか、別の種類のファイルです)。");
    return NULL;
  }
  r->d = d = deck_blank();
  pr = rels(r, main);
  if ((k = xn(ps, "sldSz"))) {
    d->s.w = CLAMP(len_pt(k, "cx", 960), 72, 4000);
    d->s.h = CLAMP(len_pt(k, "cy", 540), 72, 4000);
  }
  if ((q = rel_type(&pr, "tableStyles"))) r->tst = part(r, q->to);
  if (rel_type(&pr, "vbaProject")) lose(d, "マクロ");
  if (rel_type(&pr, "commentAuthors") || rel_type(&pr, "authors")) lose(d, "コメント");
  for (k = xn(ps, "extLst") ? xn(ps, "extLst")->kid : NULL; k; k = k->next) if (xn(k, "sectionLst")) lose(d, "セクション");
  if ((k = xn(ps, "sldIdLst"))) for (k = k->kid; k; k = k->next) if ((q = rel_id(&pr, xa(k, "r:id"))) && r->nsl < 5000) {
        GROW(r->sl, r->nsl);
        snprintf(r->sl[r->nsl++], 300, "%.299s", q->to);
      }
  d->ids = MAX(d->ids, r->nsl + 16);
  if ((k = xn(ps, "sldMasterIdLst"))) for (k = k->kid; k; k = k->next) {
      Rels mr;
      Xml *mx;
      const Node *m, *li;
      Slide *ms;
      if (!(q = rel_id(&pr, xa(k, "r:id"))) || !(mx = part(r, q->to))) continue;
      if (!(m = xn(mx->root, "sldMaster"))) {
        xml_free(mx);
        continue;
      }
      char mpart[300];
      snprintf(mpart, sizeof mpart, "%s", q->to);
      mr = rels(r, mpart);
      r->foreign = nm++ > 0;
      r->th = d->s.th;
      r->lnw[1] = .75f;
      r->lnw[2] = 1.5f;
      r->lnw[3] = 2.25f;
      if ((q = rel_type(&mr, "theme"))) rd_theme(r, q->to);
      if (!r->foreign) {
        d->s.th = r->th;
        d->s.theme_no = -1;
      }
      rd_colormap(r, xn(m, "clrMap"));
      body_init(&t, 18, r->foreign ? r->th.c[r->map[0]] : TC(r->map[0]), AL_LEFT);
      memcpy(r->def, t.lv, sizeof r->def);
      body_free(&t);
      rd_list(r, xn(ps, "defaultTextStyle"), r->def);
      memcpy(r->title, r->def, sizeof r->def);
      memcpy(r->body, r->def, sizeof r->def);
      memcpy(r->other, r->def, sizeof r->def);
      rd_list(r, xn(m, "txStyles/titleStyle"), r->title);
      rd_list(r, xn(m, "txStyles/bodyStyle"), r->body);
      ms = slide_new(d);
      ms->type = -1;
      r->rel = &mr;
      r->cur = ms;
      r->lay = NULL;
      r->is_layout = 1;
      rd_bg(r, xn(m, "cSld"), ms);
      if (xn(m, "cSld/spTree")) rd_tree(r, xn(m, "cSld/spTree"));
      for (li = xn(m, "sldLayoutIdLst") ? xn(m, "sldLayoutIdLst")->kid : NULL; li; li = li->next) {
        Rels lr;
        Xml *lx;
        const Node *l;
        Slide *ls;
        if (!(q = rel_id(&mr, xa(li, "r:id"))) || !(lx = part(r, q->to))) continue;
        if (!(l = xn(lx->root, "sldLayout")) || d->s.nlay >= 500) {
          xml_free(lx);
          continue;
        }
        lr = rels(r, q->to);
        GROW(lm, d->s.nlay);
        snprintf(lm[d->s.nlay].p, 300, "%.299s", q->to);
        ls = slide_new(d);
        ls->type = str_id(xa(l, "type"));
        ls->name = str_id(xa(xn(l, "cSld"), "name"));
        r->rel = &lr;
        r->cur = ls;
        r->lay = ms;
        if (xn(l, "clrMapOvr/overrideClrMapping")) rd_colormap(r, xn(l, "clrMapOvr/overrideClrMapping"));
        if (ms->has_bg) {
          ls->bg = ms->bg;
          ls->has_bg = 1;
        }
        rd_bg(r, xn(l, "cSld"), ls);
        if (xb(l, "showMasterSp", 1)) for (i = 0; i < ms->n; i++) if (!ms->s[i].ph) {
              Shape c = shape_dup(&ms->s[i]);
              slide_add(d, ls, &c);
            }
        if (xn(l, "cSld/spTree")) rd_tree(r, xn(l, "cSld/spTree"));
        rd_colormap(r, xn(m, "clrMap"));
        GROW(d->s.lay, d->s.nlay);
        d->s.lay[d->s.nlay++] = ls;
        rels_free(&lr);
        xml_free(lx);
      }
      slide_unref(ms);
      r->cur = NULL;
      rels_free(&mr);
      xml_free(mx);
    }
  r->is_layout = 0;
  if (nm > 1) lose(d, "2 つ目以降のテーマ (色とフォントは固定)");
  if (!d->s.nlay) {
    Deck *e = deck_new();
    d->s.lay = xrealloc(d->s.lay, sizeof(Slide *) * (size_t)e->s.nlay);
    for (i = 0; i < e->s.nlay; i++) (d->s.lay[d->s.nlay++] = e->s.lay[i])->ref++;
    deck_free(e);
    body_init(&t, 18, TC(TC_DK1), AL_LEFT);
    memcpy(r->def, t.lv, sizeof r->def);
    memcpy(r->body, t.lv, sizeof r->def);
    memcpy(r->title, t.lv, sizeof r->def);
    body_free(&t);
    rd_colormap(r, NULL);
    r->th = d->s.th;
  }
  for (no = 0; no < r->nsl; no++) {
    Rels sr;
    Xml *sx = part(r, r->sl[no]), *nx;
    const Node *sl = sx ? xn(sx->root, "sld") : NULL;
    Slide *s;
    if (!sl) {
      xml_free(sx);
      continue;
    }
    sr = rels(r, r->sl[no]);
    s = slide_new(d);
    s->id = no + 1;
    r->rel = &sr;
    r->cur = s;
    s->lay = 0;
    if ((q = rel_type(&sr, "slideLayout"))) for (j = 0; j < d->s.nlay && lm; j++) if (!strcmp(lm[j].p, q->to)) s->lay = j;
    r->lay = d->s.lay[s->lay];
    s->hidden = (uint8_t)!xb(sl, "show", 1);
    if (xn(sl, "clrMapOvr/overrideClrMapping")) rd_colormap(r, xn(sl, "clrMapOvr/overrideClrMapping"));
    rd_bg(r, xn(sl, "cSld"), s);
    if (xn(sl, "cSld/spTree")) rd_tree(r, xn(sl, "cSld/spTree"));
    rd_trans(r, sl, s);
    if (xn(sl, "timing/tnLst")) rd_anims(r, xn(sl, "timing/tnLst"), s);
    if (rel_type(&sr, "comments")) lose(d, "コメント");
    if ((q = rel_type(&sr, "notesSlide")) && (nx = part(r, q->to))) {
      const Node *sp = xn(nx->root, "notes/cSld/spTree");
      for (sp = sp ? sp->kid : NULL; sp; sp = sp->next) if (is(sp, "sp") && !strcmp(xa(xn(sp, "nvSpPr/nvPr/ph"), "type"), "body")) {
          char *a;
          rd_paras(r, xn(sp, "txBody"), &s->notes);
          a = body_text(&s->notes, (Pos) {
            0, 0
          }, body_end(&s->notes));
          body_free(&s->notes);
          body_init(&s->notes, 14, TC(TC_DK1), AL_LEFT);
          body_set(&s->notes, a);
          free(a);
        }
      xml_free(nx);
    }
    GROW(d->s.s, d->s.n);
    d->s.s[d->s.n++] = s;
    rels_free(&sr);
    xml_free(sx);
  }
  {
    Xml *c = part(r, "docProps/core.xml");
    if (c && xn(c->root, "coreProperties/title")) d->s.title = str_id(xn(c->root, "coreProperties/title")->text);
    xml_free(c);
  }
  for (i = 0; i < d->s.n; i++) for (j = 0; j < d->s.s[i]->n; j++) if (d->s.s[i]->s[j].tb) table_fit(&d->s, &d->s.s[i]->s[j]);
  free(lm);
  free(r->sl);
  rels_free(&pr);
  xml_free(r->tst);
  xml_free(x);
  if (!d->s.n) {
    ed_slide_add(d, 0, 0);
  }
  deck_saved(d);
  return d;
}

/* ── writing ───────────────────────────────────────────────────────── */
#define XH "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_A "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
#define NS_P NS_A " xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define RT "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define E(v) ((long long)llround((double)(v) * EMU))
typedef struct {
  const Deck *d;
  ZipW z;
  Buf ct, rel;
  int nrel, nchart;
  uint8_t *media;
  int nmedia;
  int tn;
} Wr;
static void part_put(Wr *w, const char *name, Buf *b, const char *type) {
  zip_add(&w->z, name, b->p, b->n, 1);
  if (type) buf_fmt(&w->ct, "<Override PartName=\"/%s\" ContentType=\"application/%s+xml\"/>", name, type);
  free(b->p);
  memset(b, 0, sizeof *b);
}
static void rel_begin(Wr *w) {
  w->rel.n = 0;
  w->nrel = 0;
  buf_str(&w->rel, XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
}
static int rel_add(Wr *w, const char *type, const char *to, int ext) {
  buf_fmt(&w->rel, "<Relationship Id=\"rId%d\" Type=\"%s%s\" Target=\"", ++w->nrel, RT, type);
  buf_esc(&w->rel, to);
  buf_fmt(&w->rel, "\"%s/>", ext ? " TargetMode=\"External\"" : "");
  return w->nrel;
}
static void rel_end(Wr *w, const char *part) {
  char p[200];
  const char *b = strrchr(part, '/');
  buf_str(&w->rel, "</Relationships>");
  if (b) snprintf(p, sizeof p, "%.*s_rels/%s.rels", (int)(b + 1 - part), part, b + 1);
  else snprintf(p, sizeof p, "_rels/%s.rels", part);
  zip_add(&w->z, p, w->rel.p, w->rel.n, 1);
}
static int rel_img(Wr *w, int img) {
  char t[80];
  Image *m = image_get(img);
  if (!m) return 0;
  snprintf(t, sizeof t, "../media/image%d.%s", img, m->ext);
  if (img >= w->nmedia) {
    w->media = xrealloc(w->media, (size_t)img + 1);
    memset(w->media + w->nmedia, 0, (size_t)(img + 1 - w->nmedia));
    w->nmedia = img + 1;
  }
  w->media[img] = 1;
  return rel_add(w, "image", t, 0);
}
static int rel_link(Wr *w, const char *u, const char **act) {
  char t[80];
  int i;
  *act = "";
  if (*u == '#') {
    for (i = 0; i < w->d->s.n; i++) if (w->d->s.s[i]->id == atoi(u + 1)) {
        snprintf(t, sizeof t, "slide%d.xml", i + 1);
        *act = " action=\"ppaction://hlinksldjump\"";
        return rel_add(w, "slide", t, 0);
      }
    return 0;
  }
  return *u ? rel_add(w, "hyperlink", u, 1) : 0;
}
static void w_color(Buf *b, Color c, float al) {
  static const char *const S[] = { "tx1", "bg1", "tx2", "bg2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink" };
  char m[200] = "";
  int n = 0;
  if (IS_TC(c)) {
    int mod = (int)(c >> 8 & 0xFFFF), off = (int)(c & 255);
    if (mod != 100) n = snprintf(m, sizeof m, "<a:lumMod val=\"%d\"/>", mod * 1000);
    if (off) n += snprintf(m + n, sizeof m - (size_t)n, "<a:lumOff val=\"%d\"/>", off * 1000);
  }
  if (al < .999f) snprintf(m + n, sizeof m - (size_t)n, "<a:alpha val=\"%d\"/>", (int)(al * 100000 + .5f));
  if (IS_TC(c)) buf_fmt(b, "<a:schemeClr val=\"%s\">%s</a:schemeClr>", S[MIN(c >> 24 & 15, 11)], m);
  else buf_fmt(b, "<a:srgbClr val=\"%06X\">%s</a:srgbClr>", c == C_NONE ? 0 : c & 0xFFFFFF, m);
}
static void w_fill(Wr *w, Buf *b, const Fill *f) {
  int i, r;
  if (f->type == FI_SOLID) {
    buf_str(b, "<a:solidFill>");
    w_color(b, f->c[0], f->al[0]);
    buf_str(b, "</a:solidFill>");
  }
  else if (f->type == FI_LINEAR || f->type == FI_RADIAL) {
    buf_str(b, "<a:gradFill rotWithShape=\"1\"><a:gsLst>");
    for (i = 0; i < f->n; i++) {
      buf_fmt(b, "<a:gs pos=\"%d\">", (int)(f->pos[i] * 100000));
      w_color(b, f->c[i], f->al[i]);
      buf_str(b, "</a:gs>");
    }
    if (f->type == FI_LINEAR) buf_fmt(b, "</a:gsLst><a:lin ang=\"%d\" scaled=\"0\"/></a:gradFill>", (int)(fmodf(f->ang + 360, 360) * 60000));
    else buf_str(b, "</a:gsLst><a:path path=\"circle\"><a:fillToRect l=\"50000\" t=\"50000\" r=\"50000\" b=\"50000\"/></a:path></a:gradFill>");
  }
  else if (f->type == FI_IMAGE && (r = rel_img(w, f->img))) {
    buf_fmt(b, "<a:blipFill><a:blip r:embed=\"rId%d\">", r);
    if (f->al[0] < .999f) buf_fmt(b, "<a:alphaModFix amt=\"%d\"/>", (int)(f->al[0] * 100000));
    buf_str(b, "</a:blip><a:stretch><a:fillRect/></a:stretch></a:blipFill>");
  }
  else buf_str(b, "<a:noFill/>");
}
static void w_line(Buf *b, const Line *l, const char *tag) {
  static const char *const da[] = { "solid", "dash", "sysDot", "dashDot", "lgDash" }, *const en[] = { "none", "triangle", "arrow", "stealth", "oval", "diamond" };
  if (!l->on) {
    buf_fmt(b, "<a:%s><a:noFill/></a:%s>", tag, tag);
    return;
  }
  buf_fmt(b, "<a:%s w=\"%lld\"><a:solidFill>", tag, E(l->w));
  w_color(b, l->c, l->al);
  buf_fmt(b, "</a:solidFill><a:prstDash val=\"%s\"/>", da[l->dash % DA_COUNT]);
  if (!strcmp(tag, "ln")) buf_str(b, "<a:miter lim=\"800000\"/>");
  if (l->head) buf_fmt(b, "<a:headEnd type=\"%s\"/>", en[l->head]);
  if (l->tail) buf_fmt(b, "<a:tailEnd type=\"%s\"/>", en[l->tail]);
  buf_fmt(b, "</a:%s>", tag);
}
static void w_font(Buf *b, const char *tag, const char *f, const char *sfx) {
  buf_fmt(b, "<a:%s typeface=\"", tag);
  buf_esc(b, f);
  buf_fmt(b, "%s\"/>", f[0] == '+' ? sfx : "");
}
static void w_rpr(Wr *w, Buf *b, const char *tag, const Fmt *f) {
  int r;
  const char *act;
  buf_fmt(b, "<a:%s lang=\"ja-JP\" altLang=\"en-US\"", tag);
  if (f->size) buf_fmt(b, " sz=\"%d\"", f->size * 10);
  if (f->b) buf_fmt(b, " b=\"%d\"", f->b == T_ON);
  if (f->i) buf_fmt(b, " i=\"%d\"", f->i == T_ON);
  if (f->u) buf_fmt(b, " u=\"%s\"", f->u == T_ON ? "sng" : "none");
  if (f->s) buf_fmt(b, " strike=\"%s\"", f->s == T_ON ? "sngStrike" : "noStrike");
  if (f->va) buf_fmt(b, " baseline=\"%d\"", f->va > 0 ? 30000 : -25000);
  buf_str(b, ">");
  if (f->color != C_NONE) {
    buf_str(b, "<a:solidFill>");
    w_color(b, f->color, 1);
    buf_str(b, "</a:solidFill>");
  }
  if (f->hilite != C_NONE) {
    buf_str(b, "<a:highlight>");
    w_color(b, f->hilite, 1);
    buf_str(b, "</a:highlight>");
  }
  if (f->font) {
    const char *n = str_get(f->font);
    w_font(b, "latin", n, "-lt");
    if (!f->ea) w_font(b, "ea", n, "-ea");
  }
  if (f->ea) w_font(b, "ea", str_get(f->ea), "-ea");
  if (f->link && w && (r = rel_link(w, str_get(f->link), &act))) buf_fmt(b, "<a:hlinkClick r:id=\"rId%d\"%s/>", r, act);
  buf_fmt(b, "</a:%s>", tag);
}
static void w_ppr(Buf *b, const char *tag, const PFmt *p, int lvl) {
  static const char *const al[] = { "l", "ctr", "r", "just" }, *const nt[] = { "arabicPeriod", "arabicParenR", "alphaUcPeriod", "alphaLcPeriod", "romanLcPeriod", "circleNumDbPlain" };
  buf_fmt(b, "<a:%s", tag);
  if (p->marl != INH) buf_fmt(b, " marL=\"%lld\"", E(fmaxf(p->marl, 0)));
  if (lvl) buf_fmt(b, " lvl=\"%d\"", lvl);
  if (p->indent != INH) buf_fmt(b, " indent=\"%lld\"", E(p->indent));
  if (p->align >= 0) buf_fmt(b, " algn=\"%s\"", al[p->align]);
  buf_str(b, ">");
  if (p->line != INH) {
    if (p->line >= 0) buf_fmt(b, "<a:lnSpc><a:spcPct val=\"%d\"/></a:lnSpc>", (int)(p->line * 1000));
    else buf_fmt(b, "<a:lnSpc><a:spcPts val=\"%d\"/></a:lnSpc>", (int)(-p->line * 100));
  }
  if (p->before != INH) buf_fmt(b, "<a:spcBef><a:spcPts val=\"%d\"/></a:spcBef>", (int)(p->before * 100));
  if (p->after != INH) buf_fmt(b, "<a:spcAft><a:spcPts val=\"%d\"/></a:spcAft>", (int)(p->after * 100));
  if (p->bcol != C_NONE && p->bullet) {
    buf_str(b, "<a:buClr>");
    w_color(b, p->bcol, 1);
    buf_str(b, "</a:buClr>");
  }
  if (p->bullet == BU_NONE) buf_str(b, "<a:buNone/>");
  else if (p->bullet == BU_CHAR) {
    buf_str(b, "<a:buFont typeface=\"Arial\"/><a:buChar char=\"");
    buf_u8(b, p->bch ? p->bch : 0x2022);
    buf_str(b, "\"/>");
  }
  else if (p->bullet == BU_NUM) {
    buf_fmt(b, "<a:buAutoNum type=\"%s\"", nt[CLAMP(p->numty, 0, 5)]);
    if (p->start > 1) buf_fmt(b, " startAt=\"%d\"", p->start);
    buf_str(b, "/>");
  }
}
static void w_levels(Buf *b, const Lvl *lv) {
  char t[16];
  int i;
  for (i = 0; i < 9; i++) {
    const Lvl *l = &lv[MIN(i, NLVL - 1)];
    snprintf(t, sizeof t, "lvl%dpPr", i + 1);
    w_ppr(b, t, &l->p, 0);
    w_rpr(NULL, b, "defRPr", &l->f);
    buf_fmt(b, "</a:%s>", t);
  }
}
static void w_paras(Wr *w, Buf *b, const Body *t, int full) {                     /* full: table cells do not know list styles */
  int i, k, e;
  for (i = 0; i < t->n; i++) {
    const Para *p = &t->p[i];
    PFmt pf = full ? pfmt_full(t, p) : p->pf;
    Fmt f;
    buf_str(b, "<a:p>");
    w_ppr(b, "pPr", &pf, p->pf.lvl);
    buf_str(b, "</a:pPr>");
    for (k = 0; k < p->n; k = e) {
      f = full ? fmt_full(t, p, p->t[k].f) : *fmt_get(p->t[k].f);
      if (p->t[k].c == '\v') {
        buf_str(b, "<a:br>");
        w_rpr(w, b, "rPr", &f);
        buf_str(b, "</a:br>");
        e = k + 1;
        continue;
      }
      if (p->t[k].c == 0xFFFC) {
        if (f.fld) {
          buf_fmt(b, "<a:fld id=\"{%s}\" type=\"%s\">", f.fld == FLD_NUM ? "B6F15528-21DE-4FAA-801E-634DDDAF4B2B" : "5BCAD085-E8A6-8845-BD4E-CB4CCA059FC4", f.fld == FLD_NUM ? "slidenum" : "datetime1");
          w_rpr(w, b, "rPr", &f);
          buf_str(b, "<a:t>‹#›</a:t></a:fld>");
        }
        e = k + 1;
        continue;
      }
      buf_str(b, "<a:r>");
      w_rpr(w, b, "rPr", &f);
      buf_str(b, "<a:t>");
      {
        Buf s = {0};
        for (e = k; e < p->n && p->t[e].f == p->t[k].f && p->t[e].c != '\v' && p->t[e].c != 0xFFFC; e++) buf_u8(&s, p->t[e].c);
        buf_esc(b, s.p);
        free(s.p);
      }
      buf_str(b, "</a:t></a:r>");
    }
    f = full ? fmt_full(t, p, p->ef) : *fmt_get(p->ef);
    f.link = 0;
    w_rpr(NULL, b, "endParaRPr", &f);
    buf_str(b, "</a:p>");
  }
}
static void w_body(Wr *w, Buf *b, const Body *t, const char *tag, float scale) {
  static const char *const an[] = { "t", "ctr", "b" }, *const ve[] = { "horz", "vert", "vert270", "eaVert" };
  buf_fmt(b, "<%s><a:bodyPr vert=\"%s\" wrap=\"%s\" lIns=\"%lld\" tIns=\"%lld\" rIns=\"%lld\" bIns=\"%lld\"", tag, ve[t->vert & 3], t->nowrap ? "none" : "square", E(t->ins[0]), E(t->ins[1]), E(t->ins[2]), E(t->ins[3]));
  if (t->cols > 1) buf_fmt(b, " numCol=\"%d\" spcCol=\"228600\"", t->cols);
  buf_fmt(b, " rtlCol=\"0\" anchor=\"%s\">", an[t->anchor % 3]);
  if (t->fit == FIT_SHRINK) {
    if (scale < .999f) buf_fmt(b, "<a:normAutofit fontScale=\"%d\"/>", (int)(scale * 100000));
    else buf_str(b, "<a:normAutofit/>");
  }
  else buf_str(b, t->fit == FIT_SHAPE ? "<a:spAutoFit/>" : "<a:noAutofit/>");
  buf_str(b, "</a:bodyPr><a:lstStyle>");
  w_levels(b, t->lv);
  buf_str(b, "</a:lstStyle>");
  w_paras(w, b, t, 0);
  buf_fmt(b, "</%s>", tag);
}
static void w_xfrm(Buf *b, const Shape *s, const char *ns) {
  buf_fmt(b, "<%s:xfrm", ns);
  if (s->rot) buf_fmt(b, " rot=\"%d\"", (int)lroundf(s->rot * 60000));
  if (s->fh) buf_str(b, " flipH=\"1\"");
  if (s->fv) buf_str(b, " flipV=\"1\"");
  buf_fmt(b, "><a:off x=\"%lld\" y=\"%lld\"/><a:ext cx=\"%lld\" cy=\"%lld\"/></%s:xfrm>", E(s->x), E(s->y), E(s->w), E(s->h), ns);
}
static void w_geom(Buf *b, const Shape *s) {
  int i, k, j;
  const Path *p = path_get(s->path);
  if (!p) {
    buf_fmt(b, "<a:prstGeom prst=\"%s\"><a:avLst>", s->geoname ? str_get(s->geoname) : geos[s->geo].prst);
    for (i = 0; i < s->nadj; i++) if (s->geoname || s->adj[i] != geos[s->geo].adj[i]) {
        if (s->nadj > 1 || s->geoname) buf_fmt(b, "<a:gd name=\"adj%d\" fmla=\"val %d\"/>", i + 1, s->adj[i]);
        else buf_fmt(b, "<a:gd name=\"adj%s\" fmla=\"val %d\"/>", geos[s->geo].group == 'l' ? "1" : "", s->adj[i]);
      }
    buf_str(b, "</a:avLst></a:prstGeom>");
    return;
  }
  float W = fmaxf(s->w, 1), H = fmaxf(s->h, 1);
  buf_fmt(b, "<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/><a:rect l=\"0\" t=\"0\" r=\"r\" b=\"b\"/><a:pathLst><a:path w=\"%lld\" h=\"%lld\">", E(W), E(H));
  for (i = k = 0; i < p->n; i++) {
    int o = p->op[i], n = o == 'C' ? 3 : o == 'Z' ? 0 : 1;
    const char *t = o == 'M' ? "moveTo" : o == 'L' ? "lnTo" : "cubicBezTo";
    if (!n) {
      buf_str(b, "<a:close/>");
      continue;
    }
    buf_fmt(b, "<a:%s>", t);
    for (j = 0; j < n; j++, k++) buf_fmt(b, "<a:pt x=\"%lld\" y=\"%lld\"/>", E(p->p[k * 2] * W), E(p->p[k * 2 + 1] * H));
    buf_fmt(b, "</a:%s>", t);
  }
  buf_str(b, "</a:path></a:pathLst></a:custGeom>");
}
static void w_shadow(Buf *b, const Shadow *s) {
  if (!s->on) return;
  buf_fmt(b, "<a:effectLst><a:outerShdw blurRad=\"%lld\" dist=\"%lld\" dir=\"%d\" algn=\"ctr\" rotWithShape=\"0\">", E(s->blur), E(s->dist), (int)(s->dir * 60000));
  w_color(b, s->c, s->al);
  buf_str(b, "</a:outerShdw></a:effectLst>");
}
static void w_nv(Wr *w, Buf *b, const Shape *s) {
  int r;
  const char *act;
  buf_fmt(b, "<p:cNvPr id=\"%d\" name=\"", s->id);
  buf_esc(b, s->name ? str_get(s->name) : shape_kind_name(s));
  if (!s->name) buf_fmt(b, " %d", s->id);
  buf_str(b, "\"");
  if (s->alt) {
    buf_str(b, " descr=\"");
    buf_esc(b, str_get(s->alt));
    buf_str(b, "\"");
  }
  if (s->link && (r = rel_link(w, str_get(s->link), &act))) buf_fmt(b, "><a:hlinkClick r:id=\"rId%d\"%s/></p:cNvPr>", r, act);
  else buf_str(b, "/>");
}
static void w_ph(Buf *b, const Shape *s) {
  static const char *const t[] = { "", "title", "ctrTitle", "subTitle", "body", "", "pic", "dt", "ftr", "sldNum" };
  buf_str(b, "<p:nvPr>");
  if (s->ph) {
    buf_str(b, "<p:ph");
    if (*t[s->ph]) buf_fmt(b, " type=\"%s\"", t[s->ph]);
    if (s->ph >= PH_DATE) buf_str(b, " sz=\"quarter\"");
    if (s->phx) buf_fmt(b, " idx=\"%d\"", s->phx);
    buf_str(b, "/>");
  }
  buf_str(b, "</p:nvPr>");
}
static void colname(char *o, int c) {
  if (c < 26) {
    o[0] = (char)('A' + c);
    o[1] = 0;
  }
  else {
    o[0] = (char)('A' + c / 26 - 1);
    o[1] = (char)('A' + c % 26);
    o[2] = 0;
  }
}
static void w_xlsx(const Chart *c, Buf *out) {                                    /* the data behind the chart, so that it can be edited elsewhere */
  ZipW z;
  Buf b = {0};
  int i, k;
  char q[4];
  memset(&z, 0, sizeof z);
#define ZS(n, s) do { const char *s_ = XH s; zip_add(&z, n, s_, strlen(s_), 1); } while (0)
  ZS("[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>");
  ZS("_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" RT "officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
  ZS("xl/_rels/workbook.xml.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" RT "worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>");
  ZS("xl/workbook.xml", "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");
  buf_str(&b, XH "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData><row r=\"1\">");
  for (k = 0; k < c->ns; k++) {
    colname(q, k + 1);
    buf_fmt(&b, "<c r=\"%s1\" t=\"inlineStr\"><is><t>", q);
    buf_esc(&b, str_get(c->sname[k]));
    buf_str(&b, "</t></is></c>");
  }
  buf_str(&b, "</row>");
  for (i = 0; i < c->nc; i++) {
    buf_fmt(&b, "<row r=\"%d\"><c r=\"A%d\" t=\"inlineStr\"><is><t>", i + 2, i + 2);
    buf_esc(&b, str_get(c->cname[i]));
    buf_str(&b, "</t></is></c>");
    for (k = 0; k < c->ns; k++) if (!isnan(c->v[k * c->nc + i])) {
        colname(q, k + 1);
        buf_fmt(&b, "<c r=\"%s%d\"><v>%.15g</v></c>", q, i + 2, c->v[k * c->nc + i]);
      }
    buf_str(&b, "</row>");
  }
  buf_str(&b, "</sheetData></worksheet>");
  zip_add(&z, "xl/worksheets/sheet1.xml", b.p, b.n, 1);
  free(b.p);
  zip_end(&z, out);
}
static int w_chart(Wr *w, const Chart *c) {
  Buf b = {0}, x = {0}, keep = w->rel;
  int i, k, n = ++w->nchart, nr = w->nrel, t = c->type, pie = t == CH_PIE || t == CH_DONUT, ns = pie ? MIN(c->ns, 1) : c->ns;
  char p[100], q[4];
  const char *el = t == CH_LINE ? "lineChart" : t == CH_AREA ? "areaChart" : t == CH_PIE ? "pieChart" : t == CH_DONUT ? "doughnutChart" : "barChart";
  buf_fmt(&b, XH "<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" " NS_A "><c:date1904 val=\"0\"/><c:roundedCorners val=\"0\"/><c:chart>");
  if (c->title) {
    buf_str(&b, "<c:title><c:tx><c:rich><a:bodyPr/><a:p><a:r><a:rPr lang=\"ja-JP\" b=\"1\"/><a:t>");
    buf_esc(&b, str_get(c->title));
    buf_str(&b, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
  }
  buf_fmt(&b, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/><c:%s>", !c->title, el);
  if (t == CH_COL || t == CH_BAR || t == CH_STACK) buf_fmt(&b, "<c:barDir val=\"%s\"/><c:grouping val=\"%s\"/>", t == CH_BAR ? "bar" : "col", t == CH_STACK ? "stacked" : "clustered");
  else if (!pie) buf_str(&b, "<c:grouping val=\"standard\"/>");
  buf_fmt(&b, "<c:varyColors val=\"%d\"/>", pie);
  for (k = 0; k < ns; k++) {
    colname(q, k + 1);
    buf_fmt(&b, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/><c:tx><c:strRef><c:f>Sheet1!$%s$1</c:f><c:strCache><c:ptCount val=\"1\"/><c:pt idx=\"0\"><c:v>", k, k, q);
    buf_esc(&b, str_get(c->sname[k]));
    buf_str(&b, "</c:v></c:pt></c:strCache></c:strRef></c:tx>");
    if (!pie) {
      buf_str(&b, "<c:spPr>");
      if (t == CH_LINE) buf_str(&b, "<a:ln w=\"28575\" cap=\"rnd\">");
      buf_fmt(&b, "<a:solidFill><a:schemeClr val=\"accent%d\"/></a:solidFill>", k % 6 + 1);
      if (t == CH_LINE) buf_str(&b, "</a:ln>");
      buf_str(&b, "</c:spPr>");
      if (t == CH_LINE) buf_fmt(&b, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"6\"/><c:spPr><a:solidFill><a:schemeClr val=\"accent%d\"/></a:solidFill></c:spPr></c:marker>", k % 6 + 1);
      else if (t != CH_AREA) buf_str(&b, "<c:invertIfNegative val=\"0\"/>");
    }
    else for (i = 0; i < c->nc; i++) buf_fmt(&b, "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/><c:spPr><a:solidFill><a:schemeClr val=\"accent%d\">%s</a:schemeClr></a:solidFill></c:spPr></c:dPt>", i, i % 6 + 1, i / 6 % 2 ? "<a:lumMod val=\"60000\"/>" : "");
    buf_fmt(&b, "<c:cat><c:strRef><c:f>Sheet1!$A$2:$A$%d</c:f><c:strCache><c:ptCount val=\"%d\"/>", c->nc + 1, c->nc);
    for (i = 0; i < c->nc; i++) {
      buf_fmt(&b, "<c:pt idx=\"%d\"><c:v>", i);
      buf_esc(&b, str_get(c->cname[i]));
      buf_str(&b, "</c:v></c:pt>");
    }
    buf_fmt(&b, "</c:strCache></c:strRef></c:cat><c:val><c:numRef><c:f>Sheet1!$%s$2:$%s$%d</c:f><c:numCache><c:formatCode>General</c:formatCode><c:ptCount val=\"%d\"/>", q, q, c->nc + 1, c->nc);
    for (i = 0; i < c->nc; i++) if (!isnan(c->v[k * c->nc + i])) buf_fmt(&b, "<c:pt idx=\"%d\"><c:v>%.15g</c:v></c:pt>", i, c->v[k * c->nc + i]);
    buf_str(&b, "</c:numCache></c:numRef></c:val>");
    if (t == CH_LINE) buf_str(&b, "<c:smooth val=\"0\"/>");
    buf_str(&b, "</c:ser>");
  }
  buf_fmt(&b, "<c:dLbls><c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", c->labels && !pie, c->labels && pie);
  if (t == CH_COL || t == CH_BAR) buf_str(&b, "<c:gapWidth val=\"40\"/>");
  if (t == CH_STACK) buf_str(&b, "<c:gapWidth val=\"40\"/><c:overlap val=\"100\"/>");
  if (t == CH_LINE) buf_str(&b, "<c:marker val=\"1\"/>");
  if (pie) buf_str(&b, "<c:firstSliceAng val=\"0\"/>");
  if (t == CH_DONUT) buf_str(&b, "<c:holeSize val=\"58\"/>");
  if (!pie) buf_str(&b, "<c:axId val=\"111111111\"/><c:axId val=\"222222222\"/>");
  buf_fmt(&b, "</c:%s>", el);
  if (!pie) buf_fmt(&b, "<c:catAx><c:axId val=\"111111111\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/><c:numFmt formatCode=\"General\" sourceLinked=\"0\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"low\"/><c:crossAx val=\"222222222\"/><c:crosses val=\"autoZero\"/><c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/></c:catAx><c:valAx><c:axId val=\"222222222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>%s<c:numFmt formatCode=\"General\" sourceLinked=\"0\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/><c:crossAx val=\"111111111\"/><c:crosses val=\"%s\"/><c:crossBetween val=\"%s\"/></c:valAx>", t == CH_BAR ? "maxMin" : "minMax", t == CH_BAR ? "l" : "b", t == CH_BAR ? "b" : "l", c->grid ? "<c:majorGridlines><c:spPr><a:ln w=\"9525\"><a:solidFill><a:srgbClr val=\"D9D9D9\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines>" : "", t == CH_BAR ? "max" : "autoZero", t == CH_AREA ? "midCat" : "between");
  buf_str(&b, "</c:plotArea>");
  if (c->legend) buf_str(&b, "<c:legend><c:legendPos val=\"b\"/><c:overlay val=\"0\"/></c:legend>");
  buf_str(&b, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart><c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"1400\"><a:solidFill>");
  w_color(&b, c->ink, 1);
  buf_str(&b, "</a:solidFill></a:defRPr></a:pPr><a:endParaRPr lang=\"ja-JP\"/></a:p></c:txPr><c:externalData r:id=\"rId1\"><c:autoUpdate val=\"0\"/></c:externalData></c:chartSpace>");
  snprintf(p, sizeof p, "ppt/charts/chart%d.xml", n);
  part_put(w, p, &b, "vnd.openxmlformats-officedocument.drawingml.chart");
  w_xlsx(c, &x);
  {
    char e[100];
    snprintf(e, sizeof e, "ppt/embeddings/Microsoft_Excel_Sheet%d.xlsx", n);
    zip_add(&w->z, e, x.p, x.n, 0);
    free(x.p);
    memset(&w->rel, 0, sizeof w->rel);
    rel_begin(w);
    snprintf(e, sizeof e, "../embeddings/Microsoft_Excel_Sheet%d.xlsx", n);
    rel_add(w, "package", e, 0);
    rel_end(w, p);
    free(w->rel.p);
  }
  w->rel = keep;
  w->nrel = nr;
  return n;
}
static void w_shape(Wr *w, Buf *b, const Shape *s) {
  int r, i, j;
  char t[100];
  if (s->kind == K_TABLE && s->tb) {
    const Table *q = s->tb;
    static const char *const bd[] = { "lnL", "lnR", "lnT", "lnB" }, *const an[] = { "t", "ctr", "b" }, *const ve[] = { "horz", "vert", "vert270", "eaVert" };
    buf_str(b, "<p:graphicFrame><p:nvGraphicFramePr>");
    w_nv(w, b, s);
    buf_str(b, "<p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr>");
    w_ph(b, s);
    buf_str(b, "</p:nvGraphicFramePr>");
    w_xfrm(b, s, "p");
    buf_fmt(b, "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr firstRow=\"%d\" bandRow=\"%d\"/><a:tblGrid>", q->header, q->band);
    for (i = 0; i < q->cols; i++) buf_fmt(b, "<a:gridCol w=\"%lld\"/>", E(q->cw[i]));
    buf_str(b, "</a:tblGrid>");
    for (i = 0; i < q->rows; i++) {
      buf_fmt(b, "<a:tr h=\"%lld\">", E(q->rh[i]));
      for (j = 0; j < q->cols; j++) {
        const Cell *c = &CELL(q, i, j);
        int hm = 0, vm = 0, a, z;
        if (!c->cs) for (a = 0; a <= i; a++) for (z = 0; z <= j; z++) {
              const Cell *m = &CELL(q, a, z);
              if (m->cs && a + m->rs > i && z + m->cs > j) {
                hm = z < j;
                vm = a < i;
              }
            }
        buf_str(b, "<a:tc");
        if (c->rs > 1) buf_fmt(b, " rowSpan=\"%d\"", c->rs);
        if (c->cs > 1) buf_fmt(b, " gridSpan=\"%d\"", c->cs);
        if (hm) buf_str(b, " hMerge=\"1\"");
        if (vm) buf_str(b, " vMerge=\"1\"");
        buf_str(b, "><a:txBody><a:bodyPr/><a:lstStyle/>");
        w_paras(w, b, &c->b, 1);
        buf_fmt(b, "</a:txBody><a:tcPr marL=\"%lld\" marR=\"%lld\" marT=\"%lld\" marB=\"%lld\" vert=\"%s\" anchor=\"%s\">", E(c->b.ins[0]), E(c->b.ins[2]), E(c->b.ins[1]), E(c->b.ins[3]), ve[c->b.vert & 3], an[c->b.anchor % 3]);
        for (a = 0; a < 4; a++) w_line(b, &q->border, bd[a]);
        w_fill(w, b, &c->fill);
        buf_str(b, "</a:tcPr></a:tc>");
      }
      buf_str(b, "</a:tr>");
    }
    buf_str(b, "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>");
    return;
  }
  if (s->kind == K_CHART && s->ch) {
    i = w_chart(w, s->ch);
    snprintf(t, sizeof t, "../charts/chart%d.xml", i);
    r = rel_add(w, "chart", t, 0);
    buf_str(b, "<p:graphicFrame><p:nvGraphicFramePr>");
    w_nv(w, b, s);
    buf_str(b, "<p:cNvGraphicFramePr/>");
    w_ph(b, s);
    buf_str(b, "</p:nvGraphicFramePr>");
    w_xfrm(b, s, "p");
    buf_fmt(b, "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" r:id=\"rId%d\"/></a:graphicData></a:graphic></p:graphicFrame>", r);
    return;
  }
  if (s->kind == K_PIC) {
    if (!(r = rel_img(w, s->img))) return;
    buf_str(b, "<p:pic><p:nvPicPr>");
    w_nv(w, b, s);
    buf_str(b, "<p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr>");
    w_ph(b, s);
    buf_fmt(b, "</p:nvPicPr><p:blipFill><a:blip r:embed=\"rId%d\">", r);
    if (s->al < .999f) buf_fmt(b, "<a:alphaModFix amt=\"%d\"/>", (int)(s->al * 100000));
    buf_str(b, "</a:blip>");
    if (s->crop[0] || s->crop[1] || s->crop[2] || s->crop[3]) buf_fmt(b, "<a:srcRect l=\"%d\" t=\"%d\" r=\"%d\" b=\"%d\"/>", (int)(s->crop[0] * 1e5f), (int)(s->crop[1] * 1e5f), (int)(s->crop[2] * 1e5f), (int)(s->crop[3] * 1e5f));
    buf_str(b, "<a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr>");
    w_xfrm(b, s, "a");
    w_geom(b, s);
    w_line(b, &s->line, "ln");
    w_shadow(b, &s->sh);
    buf_str(b, "</p:spPr></p:pic>");
    return;
  }
  if (s->kind == K_LINE) {
    buf_str(b, "<p:cxnSp><p:nvCxnSpPr>");
    w_nv(w, b, s);
    buf_str(b, "<p:cNvCxnSpPr>");
    if (s->c0) buf_fmt(b, "<a:stCxn id=\"%d\" idx=\"%d\"/>", s->c0, s->s0);
    if (s->c1) buf_fmt(b, "<a:endCxn id=\"%d\" idx=\"%d\"/>", s->c1, s->s1);
    buf_str(b, "</p:cNvCxnSpPr><p:nvPr/></p:nvCxnSpPr><p:spPr>");
    w_xfrm(b, s, "a");
    w_geom(b, s);
    w_line(b, &s->line, "ln");
    w_shadow(b, &s->sh);
    buf_str(b, "</p:spPr></p:cxnSp>");
    return;
  }
  float sc = 1;
  TBox tb;
  if (s->b.fit == FIT_SHRINK && body_len(&s->b) && shape_tbox(&w->d->s, s, 0, 0, 1, &tb)) {
    sc = tb.lay->scale;
    tlay_free(tb.lay);
  }
  buf_str(b, "<p:sp><p:nvSpPr>");
  w_nv(w, b, s);
  buf_str(b, s->ph ? "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr>" : s->fill.type == FI_NONE && !s->line.on && s->geo == G_RECT ? "<p:cNvSpPr txBox=\"1\"/>" : "<p:cNvSpPr/>");
  w_ph(b, s);
  buf_str(b, "</p:nvSpPr><p:spPr>");
  w_xfrm(b, s, "a");
  w_geom(b, s);
  w_fill(w, b, &s->fill);
  w_line(b, &s->line, "ln");
  w_shadow(b, &s->sh);
  buf_str(b, "</p:spPr>");
  w_body(w, b, &s->b, "p:txBody", sc);
  buf_str(b, "</p:sp>");
}
static void w_tree(Wr *w, Buf *b, const Slide *s, int only) {                     /* only: 1 placeholders, 2 the rest */
  int i, g = 0;
  buf_str(b, "<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>");
  for (i = 0; i < s->n; i++) {
    const Shape *a = &s->s[i];
    if ((only == 1 && !a->ph) || (only == 2 && a->ph)) continue;
    if (g && a->grp != g) {
      buf_str(b, "</p:grpSp>");
      g = 0;
    }
    if (a->grp && a->grp != g) {
      float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
      int k;
      g = a->grp;
      for (k = i; k < s->n && s->s[k].grp == g; k++) {
        Rect r = shape_box(&s->s[k]);
        x0 = fminf(x0, r.x);
        y0 = fminf(y0, r.y);
        x1 = fmaxf(x1, r.x + r.w);
        y1 = fmaxf(y1, r.y + r.h);
      }
      buf_fmt(b, "<p:grpSp><p:nvGrpSpPr><p:cNvPr id=\"%d\" name=\"グループ %d\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"%lld\" y=\"%lld\"/><a:ext cx=\"%lld\" cy=\"%lld\"/><a:chOff x=\"%lld\" y=\"%lld\"/><a:chExt cx=\"%lld\" cy=\"%lld\"/></a:xfrm></p:grpSpPr>", g, g, E(x0), E(y0), E(x1 - x0), E(y1 - y0), E(x0), E(y0), E(x1 - x0), E(y1 - y0));
    }
    w_shape(w, b, a);
  }
  if (g) buf_str(b, "</p:grpSp>");
  buf_str(b, "</p:spTree>");
}
static void w_bg(Wr *w, Buf *b, const Slide *s) {
  if (s->has_bg && s->bg.type) {
    buf_str(b, "<p:bg><p:bgPr>");
    w_fill(w, b, &s->bg);
    buf_str(b, "<a:effectLst/></p:bgPr></p:bg>");
  }
}
static void w_trans(Buf *b, const Trans *t) {
  static const char *const dir[] = { "l", "u", "r", "d" };
  char in[120] = "", at[100] = "";
  int n = 0;
  if (!t->type && t->click && t->after < 0) return;
  if (!t->click) n = snprintf(at, sizeof at, " advClick=\"0\"");
  if (t->after >= 0) snprintf(at + n, sizeof at - (size_t)n, " advTm=\"%d\"", (int)(t->after * 1000));
  if (t->type == TR_PUSH || t->type == TR_WIPE || t->type == TR_COVER || t->type == TR_UNCOVER) snprintf(in, sizeof in, "<p:%s dir=\"%s\"/>", tr_name[t->type], dir[t->dir & 3]);
  else if (t->type == TR_SPLIT) snprintf(in, sizeof in, "<p:split orient=\"vert\" dir=\"out\"/>");
  else if (t->type == TR_BLINDS) snprintf(in, sizeof in, "<p:blinds dir=\"vert\"/>");
  else if (t->type == TR_CLOCK) snprintf(in, sizeof in, "<p:wheel spokes=\"1\"/>");
  else if (t->type == TR_ZOOM) snprintf(in, sizeof in, "<p:zoom dir=\"in\"/>");
  else if (t->type && t->type != TR_MORPH) snprintf(in, sizeof in, "<p:%s/>", tr_name[t->type]);
  const char *spd = t->dur > 1 ? "slow" : t->dur > .6f ? "med" : "fast";
  if (t->type == TR_MORPH) buf_fmt(b, "<mc:AlternateContent xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\"><mc:Choice xmlns:p159=\"http://schemas.microsoft.com/office/powerpoint/2015/09/main\" Requires=\"p159\"><p:transition spd=\"%s\" xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" p14:dur=\"%d\"%s><p159:morph option=\"byObject\"/></p:transition></mc:Choice><mc:Fallback><p:transition spd=\"%s\"%s><p:fade/></p:transition></mc:Fallback></mc:AlternateContent>", spd, (int)(t->dur * 1000), at, spd, at);
  else buf_fmt(b, "<mc:AlternateContent xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\"><mc:Choice xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" Requires=\"p14\"><p:transition spd=\"%s\" p14:dur=\"%d\"%s>%s</p:transition></mc:Choice><mc:Fallback><p:transition spd=\"%s\"%s>%s</p:transition></mc:Fallback></mc:AlternateContent>", spd, (int)(t->dur * 1000), at, in, spd, at, in);
}
static void w_tgt(Buf *b, const Anim *a) {
  if (a->para >= 0) buf_fmt(b, "<p:tgtEl><p:spTgt spid=\"%d\"><p:txEl><p:pRg st=\"%d\" end=\"%d\"/></p:txEl></p:spTgt></p:tgtEl>", a->target, a->para, a->para);
  else buf_fmt(b, "<p:tgtEl><p:spTgt spid=\"%d\"/></p:tgtEl>", a->target);
}
static void w_effect(Wr *w, Buf *b, const Anim *a) {
  int ms = MAX((int)(a->dur * 1000), 1), out = a->cls == AN_EXIT;
  static const int sub[] = { 2, 4, 8, 1 }, wsub[] = { 2, 4, 8, 1 };
  static const char *const wd[] = { "right", "down", "left", "up" };
  int fly = a->fx == FX_FLY || a->fx == FX_FLOAT;
  buf_fmt(b, "<p:par><p:cTn id=\"%d\" presetID=\"%d\" presetClass=\"%s\" presetSubtype=\"%d\" fill=\"hold\" %snodeType=\"%s\"><p:stCondLst><p:cond delay=\"%d\"/></p:stCondLst><p:childTnLst>", ++w->tn, fx_id(a->cls, a->fx), a->cls == AN_EMPH ? "emph" : out ? "exit" : "entr", a->cls == AN_EMPH ? 0 : a->fx == FX_WIPE ? wsub[a->dir & 3] : a->fx == FX_FLY ? sub[a->dir & 3] : a->fx == FX_ZOOM ? 16 : 0, "grpId=\"0\" ", a->start == ST_CLICK ? "clickEffect" : a->start == ST_WITH ? "withEffect" : "afterEffect", (int)(a->delay * 1000));
#define VIS() do { buf_fmt(b, "<p:set><p:cBhvr><p:cTn id=\"%d\" dur=\"1\" fill=\"hold\"><p:stCondLst><p:cond delay=\"%d\"/></p:stCondLst></p:cTn>", ++w->tn, out && ms > 1 ? ms - 1 : 0); w_tgt(b, a); buf_fmt(b, "<p:attrNameLst><p:attrName>style.visibility</p:attrName></p:attrNameLst></p:cBhvr><p:to><p:strVal val=\"%s\"/></p:to></p:set>", out ? "hidden" : "visible"); } while (0)
#define ANIM(at, from, to) do { buf_fmt(b, "<p:anim calcmode=\"lin\" valueType=\"num\"><p:cBhvr additive=\"base\"><p:cTn id=\"%d\" dur=\"%d\" fill=\"hold\"/>", ++w->tn, ms); w_tgt(b, a); buf_fmt(b, "<p:attrNameLst><p:attrName>%s</p:attrName></p:attrNameLst></p:cBhvr><p:tavLst><p:tav tm=\"0\"><p:val><p:strVal val=\"%s\"/></p:val></p:tav><p:tav tm=\"100000\"><p:val><p:strVal val=\"%s\"/></p:val></p:tav></p:tavLst></p:anim>", at, out ? to : from, out ? from : to); } while (0)
#define FILTER(f, x) do { buf_fmt(b, "<p:animEffect transition=\"%s\" filter=\"%s%s%s%s\"><p:cBhvr><p:cTn id=\"%d\" dur=\"%d\"/>", out ? "out" : "in", f, *(x) ? "(" : "", x, *(x) ? ")" : "", ++w->tn, ms); w_tgt(b, a); buf_str(b, "</p:cBhvr></p:animEffect>"); } while (0)
  if (a->cls == AN_EMPH) {
    if (a->fx == FX_SPIN) {
      buf_fmt(b, "<p:animRot by=\"21600000\"><p:cBhvr><p:cTn id=\"%d\" dur=\"%d\" fill=\"hold\"/>", ++w->tn, ms);
      w_tgt(b, a);
      buf_str(b, "<p:attrNameLst><p:attrName>r</p:attrName></p:attrNameLst></p:cBhvr></p:animRot>");
    }
    else if (a->fx == FX_FADE) {
      buf_fmt(b, "<p:set><p:cBhvr><p:cTn id=\"%d\" dur=\"%d\" fill=\"hold\"/>", ++w->tn, ms);
      w_tgt(b, a);
      buf_str(b, "<p:attrNameLst><p:attrName>style.opacity</p:attrName></p:attrNameLst></p:cBhvr><p:to><p:strVal val=\"0.5\"/></p:to></p:set>");
    }
    else {
      int g = a->fx == FX_GROW;
      buf_fmt(b, "<p:animScale><p:cBhvr><p:cTn id=\"%d\" dur=\"%d\" %sfill=\"hold\"/>", ++w->tn, g ? ms : ms / 2, g ? "" : "autoRev=\"1\" ");
      w_tgt(b, a);
      buf_fmt(b, "</p:cBhvr><p:by x=\"%d\" y=\"%d\"/></p:animScale>", g ? 150000 : 112000, g ? 150000 : 112000);
    }
  } else {
    if (!out) VIS();
    if (fly) {
      int far_ = a->fx == FX_FLY;
      const char *fx = "#ppt_x", *fy = "#ppt_y";
      switch (a->dir & 3) {
      case DIR_L:
        fx = far_ ? "1+#ppt_w/2" : "#ppt_x+.08";
        break;
      case DIR_R:
        fx = far_ ? "0-#ppt_w/2" : "#ppt_x-.08";
        break;
      case DIR_U:
        fy = far_ ? "1+#ppt_h/2" : "#ppt_y+.08";
        break;
      default:
        fy = far_ ? "0-#ppt_h/2" : "#ppt_y-.08";
      }
      if (a->fx == FX_FLOAT) FILTER("fade", "");
      ANIM("ppt_x", fx, "#ppt_x");
      ANIM("ppt_y", fy, "#ppt_y");
    }
    else if (a->fx == FX_WIPE) FILTER("wipe", wd[a->dir & 3]);
    else if (a->fx == FX_ZOOM || a->fx == FX_SPIN || a->fx == FX_GROW) {
      ANIM("ppt_w", "0", "#ppt_w");
      ANIM("ppt_h", "0", "#ppt_h");
      if (a->fx == FX_SPIN) ANIM("style.rotation", "360", "0");
    }
    else if (a->fx != FX_APPEAR) FILTER("fade", "");
    if (out) VIS();
  }
  buf_str(b, "</p:childTnLst></p:cTn></p:par>");
}
static void w_timing(Wr *w, Buf *b, const Slide *s) {
  int i, k;
  float base = 0, end = 0;
  if (!s->na) return;
  w->tn = 2;
  buf_str(b, "<p:timing><p:tnLst><p:par><p:cTn id=\"1\" dur=\"indefinite\" restart=\"never\" nodeType=\"tmRoot\"><p:childTnLst><p:seq concurrent=\"1\" nextAc=\"seek\"><p:cTn id=\"2\" dur=\"indefinite\" nodeType=\"mainSeq\"><p:childTnLst>");
  for (i = 0; i < s->na; i++) {
    const Anim *a = &s->an[i];
    int nw = i == 0 || a->start == ST_CLICK, sub = nw || a->start == ST_AFTER;
    if (sub && i) buf_str(b, "</p:childTnLst></p:cTn></p:par>");
    if (nw) {
      if (i) buf_str(b, "</p:childTnLst></p:cTn></p:par>");
      base = end = 0;
      buf_fmt(b, "<p:par><p:cTn id=\"%d\" fill=\"hold\"><p:stCondLst><p:cond delay=\"indefinite\"/>%s</p:stCondLst><p:childTnLst>", ++w->tn, a->start != ST_CLICK ? "<p:cond evt=\"onBegin\" delay=\"0\"><p:tn val=\"2\"/></p:cond>" : "");
    }
    else if (sub) base = end;
    if (sub) buf_fmt(b, "<p:par><p:cTn id=\"%d\" fill=\"hold\"><p:stCondLst><p:cond delay=\"%d\"/></p:stCondLst><p:childTnLst>", ++w->tn, (int)(base * 1000));
    w_effect(w, b, a);
    end = fmaxf(end, base + a->delay + a->dur);
  }
  buf_str(b, "</p:childTnLst></p:cTn></p:par></p:childTnLst></p:cTn></p:par></p:childTnLst></p:cTn><p:prevCondLst><p:cond evt=\"onPrev\" delay=\"0\"><p:tgtEl><p:sldTgt/></p:tgtEl></p:cond></p:prevCondLst><p:nextCondLst><p:cond evt=\"onNext\" delay=\"0\"><p:tgtEl><p:sldTgt/></p:tgtEl></p:cond></p:nextCondLst></p:seq></p:childTnLst></p:cTn></p:par></p:tnLst>");
  {
    int open = 0;
    for (i = 0; i < s->na; i++) {
      Shape *a = shape_find(s, s->an[i].target);
      for (k = 0; k < i && s->an[k].target != s->an[i].target; k++) {} if (k < i || !a || a->kind != K_SHAPE) continue;
      if (!open++) buf_str(b, "<p:bldLst>");
      if (s->an[i].para >= 0) buf_fmt(b, "<p:bldP spid=\"%d\" grpId=\"0\" build=\"p\"/>", a->id);
      else buf_fmt(b, "<p:bldP spid=\"%d\" grpId=\"0\" animBg=\"1\"/>", a->id);
    }
    if (open) buf_str(b, "</p:bldLst>");
  }
  buf_str(b, "</p:timing>");
}
static void w_theme(Wr *w, const char *name) {
  static const char *const S[] = { "dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink" };
  const Theme *t = &w->d->s.th;
  Buf b = {0};
  int i;
  buf_str(&b, XH "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"");
  buf_esc(&b, *t->name ? t->name : "Theme");
  buf_str(&b, "\"><a:themeElements><a:clrScheme name=\"bPre\">");
  for (i = 0; i < 12; i++) buf_fmt(&b, "<a:%s><a:srgbClr val=\"%06X\"/></a:%s>", S[i], t->c[i], S[i]);
  buf_str(&b, "</a:clrScheme><a:fontScheme name=\"bPre\">");
  for (i = 0; i < 2; i++) {
    buf_fmt(&b, "<a:%s><a:latin typeface=\"", i ? "minorFont" : "majorFont");
    buf_esc(&b, str_get(i ? t->minor : t->major));
    buf_str(&b, "\"/><a:ea typeface=\"");
    buf_esc(&b, str_get(i ? t->minor_ea : t->major_ea));
    buf_fmt(&b, "\"/><a:cs typeface=\"\"/></a:%s>", i ? "minorFont" : "majorFont");
  }
#define PF "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
#define LN(w) "<a:ln w=\"" w "\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\">" PF "<a:prstDash val=\"solid\"/></a:ln>"
#define EF "<a:effectStyle><a:effectLst/></a:effectStyle>"
  buf_str(&b, "</a:fontScheme><a:fmtScheme name=\"bPre\"><a:fillStyleLst>" PF PF PF "</a:fillStyleLst><a:lnStyleLst>" LN("9525") LN("19050") LN("28575") "</a:lnStyleLst><a:effectStyleLst>" EF EF EF "</a:effectStyleLst><a:bgFillStyleLst>" PF PF PF "</a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>");
  part_put(w, name, &b, "vnd.openxmlformats-officedocument.theme");
}
static int lay_known(const char *t) {
  static const char *const k[] = { "title", "obj", "secHead", "twoObj", "twoTxTwoObj", "titleOnly", "blank", "objTx", "picTx", "vertTx", "vertTitleAndTx", "tx", "twoColTx", "tbl", "chart", "cust" };
  int i;
  for (i = 0; i < COUNT(k); i++) if (!strcmp(k[i], t)) return 1;
  return 0;
}
#define CMAP "<p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>"
#define PML "vnd.openxmlformats-officedocument.presentationml."
void pptx_write(const Deck *d, Buf *out) {
  Wr w;
  Buf b = {0};
  int i, k, notes = 0;
  char p[100], t[100];
  Slide m;
  const Slide *src;
  Lvl lt[NLVL], lb[NLVL];
  memset(&w, 0, sizeof w);
  w.d = d;
  buf_str(&w.ct, XH "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/><Default Extension=\"xlsx\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet\"/>");
  for (i = 0; i < d->s.n; i++) notes |= body_len(&d->s.s[i]->notes) > 0;
  /* the master repeats the placeholders of the content layout; everything visible lives in the layouts */
  src = d->s.lay[lay_by_type(d, "obj")];
  m = *src;
  m.has_bg = 0;
  memcpy(lt, src->n ? src->s[0].b.lv : d->s.lay[0]->s[0].b.lv, sizeof lt);
  memcpy(lb, lt, sizeof lb);
  for (i = 0; i < src->n; i++) if (src->s[i].ph == PH_TITLE) memcpy(lt, src->s[i].b.lv, sizeof lt);
    else if (src->s[i].ph == PH_OBJ || src->s[i].ph == PH_BODY) {
      memcpy(lb, src->s[i].b.lv, sizeof lb);
      break;
    }
  rel_begin(&w);
  for (i = 0; i < d->s.nlay; i++) {
    snprintf(t, sizeof t, "../slideLayouts/slideLayout%d.xml", i + 1);
    rel_add(&w, "slideLayout", t, 0);
  }
  rel_add(&w, "theme", "../theme/theme1.xml", 0);
  buf_str(&b, XH "<p:sldMaster " NS_P "><p:cSld><p:bg><p:bgPr><a:solidFill><a:schemeClr val=\"bg1\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg>");
  {
    Slide q = m;
    int n = 0, bodies = 0, titles = 0;
    q.s = xalloc(sizeof(Shape) * (size_t)(m.n + 1));
    for (i = 0; i < m.n; i++) {
      Shape a = m.s[i];
      if (!a.ph) continue;
      if (a.ph == PH_OBJ || a.ph == PH_BODY || a.ph == PH_SUB || a.ph == PH_PIC) {
        if (bodies++) continue;
        a.ph = PH_BODY;
        a.phx = 1;
      }
      else if (a.ph <= PH_CTITLE) {
        if (titles++) continue;
        a.ph = PH_TITLE;
      }
      a.link = 0;
      q.s[n++] = a;
    }
    q.n = n;
    w_tree(&w, &b, &q, 1);
    free(q.s);
  }
  buf_str(&b, "</p:cSld>" CMAP "<p:sldLayoutIdLst>");
  for (i = 0; i < d->s.nlay; i++) buf_fmt(&b, "<p:sldLayoutId id=\"%u\" r:id=\"rId%d\"/>", 2147483649u + (unsigned)i, i + 1);
  buf_str(&b, "</p:sldLayoutIdLst><p:txStyles><p:titleStyle>");
  w_levels(&b, lt);
  buf_str(&b, "</p:titleStyle><p:bodyStyle>");
  w_levels(&b, lb);
  buf_str(&b, "</p:bodyStyle><p:otherStyle>");
  {
    Body o;
    body_init(&o, 18, TC(TC_DK1), AL_LEFT);
    w_levels(&b, o.lv);
    body_free(&o);
  }
  buf_str(&b, "</p:otherStyle></p:txStyles></p:sldMaster>");
  part_put(&w, "ppt/slideMasters/slideMaster1.xml", &b, PML "slideMaster");
  rel_end(&w, "ppt/slideMasters/slideMaster1.xml");
  for (i = 0; i < d->s.nlay; i++) {
    const Slide *l = d->s.lay[i];
    rel_begin(&w);
    rel_add(&w, "slideMaster", "../slideMasters/slideMaster1.xml", 0);
    buf_str(&b, XH "<p:sldLayout " NS_P);
    if (lay_known(str_get(l->type))) buf_fmt(&b, " type=\"%s\"", str_get(l->type));
    buf_str(&b, " preserve=\"1\"><p:cSld name=\"");
    buf_esc(&b, str_get(l->name));
    buf_str(&b, "\">");
    w_bg(&w, &b, l);
    w_tree(&w, &b, l, 0);
    buf_str(&b, "</p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>");
    snprintf(p, sizeof p, "ppt/slideLayouts/slideLayout%d.xml", i + 1);
    part_put(&w, p, &b, PML "slideLayout");
    rel_end(&w, p);
  }
  for (i = 0; i < d->s.n; i++) {
    const Slide *s = d->s.s[i];
    int hn = body_len(&s->notes) > 0;
    rel_begin(&w);
    snprintf(t, sizeof t, "../slideLayouts/slideLayout%d.xml", CLAMP(s->lay, 0, d->s.nlay - 1) + 1);
    rel_add(&w, "slideLayout", t, 0);
    if (hn) {
      snprintf(t, sizeof t, "../notesSlides/notesSlide%d.xml", i + 1);
      rel_add(&w, "notesSlide", t, 0);
    }
    buf_fmt(&b, XH "<p:sld " NS_P "%s><p:cSld>", s->hidden ? " show=\"0\"" : "");
    w_bg(&w, &b, s);
    w_tree(&w, &b, s, 0);
    buf_str(&b, "</p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>");
    w_trans(&b, &s->tr);
    w_timing(&w, &b, s);
    buf_str(&b, "</p:sld>");
    snprintf(p, sizeof p, "ppt/slides/slide%d.xml", i + 1);
    part_put(&w, p, &b, PML "slide");
    rel_end(&w, p);
    if (hn) {
      rel_begin(&w);
      rel_add(&w, "notesMaster", "../notesMasters/notesMaster1.xml", 0);
      snprintf(t, sizeof t, "../slides/slide%d.xml", i + 1);
      rel_add(&w, "slide", t, 0);
      buf_str(&b, XH "<p:notes " NS_P "><p:cSld><p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/><p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"スライド イメージ\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\"/></p:nvPr></p:nvSpPr><p:spPr/></p:sp><p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"ノート\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr><p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/>");
      for (k = 0; k < s->notes.n; k++) {
        char *z = body_text(&s->notes, (Pos) {
          k, 0
        }, (Pos) {
          k, s->notes.p[k].n
        });
        buf_str(&b, "<a:p><a:r><a:rPr lang=\"ja-JP\"/><a:t>");
        buf_esc(&b, z);
        buf_str(&b, "</a:t></a:r></a:p>");
        free(z);
      }
      buf_str(&b, "</p:txBody></p:sp></p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:notes>");
      snprintf(p, sizeof p, "ppt/notesSlides/notesSlide%d.xml", i + 1);
      part_put(&w, p, &b, PML "notesSlide");
      rel_end(&w, p);
    }
  }
  if (notes) {
    rel_begin(&w);
    rel_add(&w, "theme", "../theme/theme2.xml", 0);
    buf_str(&b, XH "<p:notesMaster " NS_P "><p:cSld><p:bg><p:bgPr><a:solidFill><a:schemeClr val=\"bg1\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg><p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/><p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"スライド イメージ\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\" idx=\"2\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"1143000\"/><a:ext cx=\"5486400\" cy=\"3086100\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:sp><p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"ノート\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" sz=\"quarter\" idx=\"3\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"4400550\"/><a:ext cx=\"5486400\" cy=\"3600450\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"ja-JP\"/></a:p></p:txBody></p:sp></p:spTree></p:cSld>" CMAP "</p:notesMaster>");
    part_put(&w, "ppt/notesMasters/notesMaster1.xml", &b, PML "notesMaster");
    rel_end(&w, "ppt/notesMasters/notesMaster1.xml");
    w_theme(&w, "ppt/theme/theme2.xml");
  }
  w_theme(&w, "ppt/theme/theme1.xml");
  rel_begin(&w);
  rel_add(&w, "slideMaster", "slideMasters/slideMaster1.xml", 0);
  for (i = 0; i < d->s.n; i++) {
    snprintf(t, sizeof t, "slides/slide%d.xml", i + 1);
    rel_add(&w, "slide", t, 0);
  }
  if (notes) rel_add(&w, "notesMaster", "notesMasters/notesMaster1.xml", 0);
  rel_add(&w, "theme", "theme/theme1.xml", 0);
  rel_add(&w, "presProps", "presProps.xml", 0);
  rel_end(&w, "ppt/presentation.xml");
  buf_str(&b, XH "<p:presentation " NS_P " saveSubsetFonts=\"1\"><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst>");
  if (notes) buf_fmt(&b, "<p:notesMasterIdLst><p:notesMasterId r:id=\"rId%d\"/></p:notesMasterIdLst>", d->s.n + 2);
  buf_str(&b, "<p:sldIdLst>");
  for (i = 0; i < d->s.n; i++) buf_fmt(&b, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + i, i + 2);
  buf_fmt(&b, "</p:sldIdLst><p:sldSz cx=\"%lld\" cy=\"%lld\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/><p:defaultTextStyle>", E(d->s.w), E(d->s.h));
  {
    Body o;
    body_init(&o, 18, TC(TC_DK1), AL_LEFT);
    w_levels(&b, o.lv);
    body_free(&o);
  }
  buf_str(&b, "</p:defaultTextStyle></p:presentation>");
  part_put(&w, "ppt/presentation.xml", &b, PML "presentation.main");
  buf_str(&b, XH "<p:presentationPr " NS_P "/>");
  part_put(&w, "ppt/presProps.xml", &b, PML "presProps");
  buf_str(&b, XH "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>");
  buf_esc(&b, str_get(d->s.title));
  buf_str(&b, "</dc:title></cp:coreProperties>");
  zip_add(&w.z, "docProps/core.xml", b.p, b.n, 1);
  b.n = 0;
  buf_str(&w.ct, "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>");
  for (i = 1; i < w.nmedia; i++) if (w.media[i]) {
      Image *q = image_get(i);
      snprintf(p, sizeof p, "ppt/media/image%d.%s", i, q->ext);
      zip_add(&w.z, p, q->data, q->n, 0);
    }
  buf_str(&b, XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" RT "officeDocument\" Target=\"ppt/presentation.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>");
  zip_add(&w.z, "_rels/.rels", b.p, b.n, 1);
  buf_str(&w.ct, "</Types>");
  zip_add(&w.z, "[Content_Types].xml", w.ct.p, w.ct.n, 1);
  zip_end(&w.z, out);
  free(b.p);
  free(w.ct.p);
  free(w.rel.p);
  free(w.media);
}

/* ── outlines and files ────────────────────────────────────────────── */
Deck *text_read(const char *s) {
  Deck *d = deck_new();
  Buf b = {0};
  int first = 1, k;
  if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
  ed_slide_del(d);
#define END() do { if (!first && b.n) { b.p[b.n - 1] = 0; body_set(&d->s.s[d->s.n - 1]->s[1].b, b.p); } b.n = 0; } while (0)
  while (*s && d->s.n < 2000) {
    const char *e = s + strcspn(s, "\r\n"), *q = s;
    char *l;
    int ind = 0, sp = 0, hash = 0;
    while (q < e && (*q == '\t' || *q == ' ')) {
      if (*q == '\t') ind++;
      else if (++sp % 2 == 0) ind++;
      q++;
    }
    while (q < e && *q == '#') {
      hash++;
      q++;
    }
    if (hash) while (q < e && *q == ' ') q++;
    if (!hash && e - q > 1 && (*q == '-' || *q == '*') && q[1] == ' ') {
      q += 2;
      ind = MAX(ind + 1, 1);
    }
    l = xalloc((size_t)(e - q) + 1);
    memcpy(l, q, (size_t)(e - q));
    if (*l) {
      if (!ind || first) {
        END();
        ed_slide_add(d, d->s.n, first ? lay_by_type(d, "title") : lay_by_type(d, "obj"));
        body_set(&d->s.s[d->s.n - 1]->s[0].b, l);
        first = 0;
      }
      else {
        for (k = 1; k < ind; k++) buf_str(&b, "\t");
        buf_str(&b, l);
        buf_str(&b, "\n");
      }
    }
    free(l);
    s = e;
    if (*s == '\r') s++;
    if (*s == '\n') s++;
  }
  END();
  free(b.p);
  if (!d->s.n) ed_slide_add(d, 0, 0);
  d->s.cur = 0;
  deck_saved(d);
  return d;
}
char *deck_outline(const Deck *d) {
  Buf b = {0};
  int i, k, pass, j;
  buf_str(&b, "");
  for (i = 0; i < d->s.n; i++) {
    const Slide *s = d->s.s[i];
    int t = 0;
    for (pass = 0; pass < 2; pass++) for (k = 0; k < s->n; k++) {
        const Shape *a = &s->s[k];
        int ti = a->ph == PH_TITLE || a->ph == PH_CTITLE;
        if (a->kind != K_SHAPE || a->ph >= PH_DATE || ti != !pass || !body_len(&a->b)) continue;
        for (j = 0; j < a->b.n; j++) {
          char *q = body_text(&a->b, (Pos) {
            j, 0
          }, (Pos) {
            j, a->b.p[j].n
          });
          int z;
          for (z = 0; q[z]; z++) if (q[z] == '\n') q[z] = ' ';
          if (*q) {
            if (pass) for (z = 0; z <= a->b.p[j].pf.lvl; z++) buf_str(&b, "\t");
            buf_str(&b, q);
            buf_str(&b, ti && j + 1 < a->b.n ? " " : "\n");
            t = 1;
          }
          free(q);
        }
      }
    if (!t || (b.n && b.p[b.n - 1] != '\n')) buf_fmt(&b, t ? "\n" : "スライド %d\n", i + 1);
  }
  return b.p;
}
static int ext_is(const char *path, const char *e) {
  const char *x = path_ext(path);
  for (; *x && *e; x++, e++) if ((*x | 32) != *e) return 0;
  return !*x && !*e;
}
Deck *deck_open(const char *path, char *err, size_t cap) {
  size_t n;
  unsigned char *p = file_read(path, &n);
  Deck *d;
  if (!p) {
    snprintf(err, cap, "ファイルを読み込めません。");
    return NULL;
  }
  if (ext_is(path, "txt") || ext_is(path, "md")) d = text_read((char *)p);
  else d = pptx_read(p, n, err, cap);
  free(p);
  return d;
}
int deck_save(Deck *d, const char *path, char *err, size_t cap) {
  Buf b = {0};
  int ok;
  if (ext_is(path, "pdf")) pdf_write(d, 0, &b);
  else if (ext_is(path, "txt")) {
    char *s = deck_outline(d);
    buf_str(&b, s);
    free(s);
  }
  else if (ext_is(path, "png")) {
    int W = 1920, H = (int)(1920 * d->s.h / d->s.w + .5f);
    uint8_t *p = slide_pixels(&d->s, d->s.cur, W, H, 0);
    png_encode(p, W, H, &b);
    free(p);
  }
  else if (ext_is(path, "pptx")) pptx_write(d, &b);
  else {
    snprintf(err, cap, "この形式では保存できません (pptx, pdf, png, txt)。");
    return 0;
  }
  ok = b.n && file_write(path, b.p, b.n);
  free(b.p);
  if (!ok) snprintf(err, cap, "ファイルに書き込めません。");
  return ok;
}

/* ════════════════════ PDF ════════════════════ */
typedef struct {
  GRef g;
  uint32_t cp;
} PG;
typedef struct {
  PG *g;
  int n;
} PFont;                /* 255 glyphs each, code = index + 1 */
typedef struct {
  int img, obj;
} PImg;
typedef struct {
  int page;
  Rect r;
  const char *url;
} PLink;
struct Pdf {
  Buf *o;
  size_t *off;
  int nobj;
  PFont *f;
  int nf;
  PImg *im;
  int nim;
  int *xo, nxo;
  int *sh, nsh;
  PLink *lk;
  int nlk;
  int *hash, hc, hn;
  Buf c;
  int page;
  uint8_t gs[101];
};

static int obj_new(Pdf *p) {
  p->off = xrealloc(p->off, sizeof *p->off * (size_t)(p->nobj + 2));
  p->off[++p->nobj] = 0;
  return p->nobj;
}
static void obj_begin(Pdf *p, int id) {
  p->off[id] = p->o->n;
  buf_fmt(p->o, "%d 0 obj\n", id);
}
static void obj_stream(Pdf *p, int id, const char *dict, const void *data, size_t n, int pack) {
  Buf z = {0};
  if (pack && !zlib_pack(data, n, &z)) pack = 0;
  obj_begin(p, id);
  buf_fmt(p->o, "<<%s%s/Length %zu>>\nstream\n", dict, pack ? "/Filter/FlateDecode" : "", pack ? z.n : n);
  buf_add(p->o, pack ? z.p : data, pack ? z.n : n);
  buf_str(p->o, "\nendstream\nendobj\n");
  free(z.p);
}
static int glyph_code(Pdf *p, const GRef *g, uint32_t cp) {   /* font * 256 + code */
  uint32_t h;
  int k;
  if (p->hn * 2 >= p->hc) {
    int oc = p->hc, *old = p->hash;
    p->hc = oc ? oc * 2 : 1024;
    p->hash = xalloc(sizeof(int) * (size_t)p->hc);
    for (k = 0; k < oc; k++) if (old[k]) {
        const PG *q = &p->f[old[k] >> 8].g[(old[k] & 255) - 1];
        for (h = (q->cp * 31u + (uint32_t)q->g.glyph * 7u + (uint32_t)face_id(q->g.face) + q->g.sb * 3u + q->g.si * 5u) & (uint32_t)(p->hc - 1); p->hash[h]; h = (h + 1) & (uint32_t)(p->hc - 1)) {} p->hash[h] = old[k];
      }
    free(old);
  }
  for (h = (cp * 31u + (uint32_t)g->glyph * 7u + (uint32_t)face_id(g->face) + g->sb * 3u + g->si * 5u) & (uint32_t)(p->hc - 1); p->hash[h]; h = (h + 1) & (uint32_t)(p->hc - 1)) {
    const PG *q = &p->f[p->hash[h] >> 8].g[(p->hash[h] & 255) - 1];
    if (q->cp == cp && q->g.glyph == g->glyph && q->g.face == g->face && q->g.sb == g->sb && q->g.si == g->si) return p->hash[h];
  }
  if (!p->nf || p->f[p->nf - 1].n == 255) {
    p->f = xrealloc(p->f, sizeof *p->f * (size_t)(p->nf + 1));
    p->f[p->nf].g = xalloc(sizeof(PG) * 255);
    p->f[p->nf++].n = 0;
  }
  PFont *f = &p->f[p->nf - 1];
  f->g[f->n].g = *g;
  f->g[f->n].cp = cp;
  f->n++;
  p->hn++;
  return p->hash[h] = (p->nf - 1) << 8 | f->n;
}
#define ADD(a, n, v) ((a) = xrealloc((a), sizeof *(a) * (size_t)((n) + 1)), (a)[(n)++] = (v))
static void color(Pdf *p, uint32_t c, float al) {
  int k = CLAMP((int)(al * 100 + .5f), 0, 100);
  p->gs[k] = 1;
  buf_fmt(&p->c, "/G%d gs %.3f %.3f %.3f rg\n", k, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
}
static int rgba_obj(Pdf *p, const uint8_t *px, int w, int h) {                   /* premultiplied in, separate mask out */
  size_t i, n = (size_t)w * (size_t)h;
  int id, m = 0, alpha = 0, k;
  char dict[256];
  uint8_t *rgb = xrealloc(NULL, n * 3), *a = xrealloc(NULL, n);
  for (i = 0; i < n; i++) {
    a[i] = px[i * 4 + 3];
    if (a[i] != 255) alpha = 1;
    for (k = 0; k < 3; k++) rgb[i * 3 + (size_t)k] = a[i] ? (uint8_t)MIN(255, px[i * 4 + (size_t)k] * 255 / a[i]) : 0;
  }
  if (alpha) {
    m = obj_new(p);
    snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray", w, h);
    obj_stream(p, m, dict, a, n, 1);
  }
  k = snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB", w, h);
  if (m) snprintf(dict + k, sizeof dict - (size_t)k, "/SMask %d 0 R", m);
  id = obj_new(p);
  obj_stream(p, id, dict, rgb, n * 3, 1);
  free(rgb);
  free(a);
  ADD(p->xo, p->nxo, id);
  return id;
}
static int img_obj(Pdf *p, int img) {
  int i, id = 0;
  Image *im = image_get(img);
  char dict[256];
  const unsigned char *s;
  for (i = 0; i < p->nim; i++) if (p->im[i].img == img) return p->im[i].obj;
  if (!im) return 0;
  s = im->data;
  if (!strcmp(im->ext, "jpg")) {                                               /* baseline and progressive JPEG go in as they are */
    size_t k = 2;
    int comps = 0;
    while (k + 9 < im->n && s[k] == 0xFF) {
      int c = s[k + 1];
      if (c == 0xFF) {
        k++;
        continue;
      }
      if (c >= 0xC0 && c <= 0xC2) {
        comps = s[k + 9];
        break;
      }
      if (c == 0xDA) break;
      k += 2 + (size_t)(s[k + 2] << 8 | s[k + 3]);
    }
    if (comps == 1 || comps == 3) {
      snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/%s/Filter/DCTDecode", im->w, im->h, comps == 1 ? "DeviceGray" : "DeviceRGB");
      id = obj_new(p);
      obj_stream(p, id, dict, s, im->n, 0);
      ADD(p->xo, p->nxo, id);
    }
  }
  if (!id && image_ready(img)) id = rgba_obj(p, im->mip[0].px, im->w, im->h);
  PImg q = { img, id };
  ADD(p->im, p->nim, q);
  return id;
}
static void cm(Pdf *p, Mat m) {
  buf_fmt(&p->c, "%.5f %.5f %.5f %.5f %.3f %.3f cm\n", m.a, m.b, m.c, m.d, m.e, m.f);
}
static void outline_(Pdf *p, const Path *q, Mat m) {
  int i, k = 0, j;
  float X, Y;
  for (i = 0; i < q->n; i++) {
    int n = q->op[i] == 'C' ? 3 : q->op[i] == 'Z' ? 0 : 1;
    for (j = 0; j < n; j++, k++) {
      mat_pt(&m, q->p[k * 2], q->p[k * 2 + 1], &X, &Y);
      buf_fmt(&p->c, "%.2f %.2f ", X, Y);
    }
    buf_str(&p->c, q->op[i] == 'M' ? "m\n" : q->op[i] == 'L' ? "l\n" : q->op[i] == 'C' ? "c\n" : "h\n");
  }
}
void pdf_fill(Pdf *p, const Path *q, Mat m, const Paint *k) {
  int i, id;
  if (k->type == FI_SOLID) {
    color(p, k->c[0], k->al[0] * k->alpha);
    outline_(p, q, m);
    buf_str(&p->c, "f\n");
    return;
  }
  buf_str(&p->c, "q\n");
  outline_(p, q, m);
  buf_str(&p->c, "W n\n");
  if (k->type == FI_IMAGE) {
    if ((id = img_obj(p, k->img))) {
      color(p, 0, k->alpha);
      cm(p, mat_mul(mat_mul(m, k->g), (Mat) {
        1, 0, 0, -1, 0, 1
      }));
      buf_fmt(&p->c, "/I%d Do\n", id);
    }
  }
  else {
    float al = 0;
    for (i = 0; i < k->n; i++) al += k->al[i] / (float)k->n;
    id = obj_new(p);
    obj_begin(p, id);
    buf_fmt(p->o, "<</ShadingType %d/ColorSpace/DeviceRGB/Coords[%s]/Extend[true true]/Function<</FunctionType 3/Domain[0 1]/Functions[", k->type == FI_LINEAR ? 2 : 3, k->type == FI_LINEAR ? "0 0 1 0" : ".5 .5 0 .5 .5 .5");
    float at[NSTOP + 2];
    uint32_t c[NSTOP + 2];
    int n = 0;
    at[n] = 0;
    c[n++] = k->c[0];
    for (i = 0; i < k->n; i++) if (k->pos[i] > at[n - 1] + .001f && k->pos[i] < .999f) {
        at[n] = k->pos[i];
        c[n++] = k->c[i];
      }
      else if (k->pos[i] <= at[n - 1] + .001f) c[n - 1] = k->c[i];
    at[n] = 1;
    c[n++] = k->c[k->n - 1];
    for (i = 0; i + 1 < n; i++) buf_fmt(p->o, "<</FunctionType 2/Domain[0 1]/N 1/C0[%.3f %.3f %.3f]/C1[%.3f %.3f %.3f]>>", (c[i] >> 16 & 255) / 255., (c[i] >> 8 & 255) / 255., (c[i] & 255) / 255., (c[i + 1] >> 16 & 255) / 255., (c[i + 1] >> 8 & 255) / 255., (c[i + 1] & 255) / 255.);
    buf_str(p->o, "]/Bounds[");
    for (i = 1; i + 1 < n; i++) buf_fmt(p->o, "%.4f ", at[i]);
    buf_str(p->o, "]/Encode[");
    for (i = 0; i + 1 < n; i++) buf_str(p->o, "0 1 ");
    buf_str(p->o, "]>>>>\nendobj\n");
    ADD(p->sh, p->nsh, id);
    color(p, 0, al * k->alpha);
    cm(p, mat_mul(m, k->g));
    buf_fmt(&p->c, "/S%d sh\n", id);
  }
  buf_str(&p->c, "Q\n");
}
void pdf_glyph(Pdf *p, const GRef *g, uint32_t cp, Mat m, uint32_t rgb, float al) {
  int code;
  if (!g->face || cp < 32) return;
  code = glyph_code(p, g, cp);
  color(p, rgb, al);
  buf_fmt(&p->c, "BT /F%d 1 Tf %.4f %.4f %.4f %.4f %.2f %.2f Tm <%02X> Tj ET\n", code >> 8, m.a, m.b, -m.c, -m.d, m.e, m.f, code & 255);
}
void pdf_rgba(Pdf *p, const uint8_t *px, int w, int h, Mat m) {
  int i, id;
  uint8_t *q = xdup(px, (size_t)w * (size_t)h * 4);
  for (i = 0; i < w * h; i++) for (int k = 0; k < 3; k++) q[i * 4 + k] = (uint8_t)(q[i * 4 + k] * q[i * 4 + 3] / 255);
  id = rgba_obj(p, q, w, h);
  free(q);
  buf_str(&p->c, "q\n");
  color(p, 0, 1);
  cm(p, mat_mul(m, (Mat) {
    1, 0, 0, -1, 0, 1
  }));
  buf_fmt(&p->c, "/I%d Do Q\n", id);
}
void pdf_link(Pdf *p, Rect r, const char *url) {
  PLink l = { p->page, r, url };
  ADD(p->lk, p->nlk, l);
}
static void pstr(Buf *o, const char *s) {
  int c;
  buf_str(o, "<FEFF");
  while ((c = u8_get(&s))) {
    if (c >= 0x10000) {
      c -= 0x10000;
      buf_fmt(o, "%04X%04X", 0xD800 + (c >> 10), 0xDC00 + (c & 1023));
    }
    else buf_fmt(o, "%04X", c);
  }
  buf_str(o, ">");
}

void pdf_write(const Deck *d, int notes, Buf *o) {
  Pdf p;
  int i, k, pg, n = 0, *cont, *pobj, *fobj, *idx, cat, pages, res, info;
  size_t x;
  Buf t = {0};
  float W = notes ? 595 : d->s.w, H = notes ? 842 : d->s.h;
  memset(&p, 0, sizeof p);
  p.o = o;
  buf_str(o, "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n");
  cat = obj_new(&p);
  pages = obj_new(&p);
  res = obj_new(&p);
  info = obj_new(&p);
  cont = xalloc(sizeof(int) * (size_t)(d->s.n + 1));
  pobj = xalloc(sizeof(int) * (size_t)(d->s.n + 1));
  idx = xalloc(sizeof(int) * (size_t)(d->s.n + 1));
  for (i = 0; i < d->s.n; i++) if (!d->s.s[i]->hidden) idx[n++] = i;
  for (pg = 0; pg < n; pg++) {
    Dev v;
    const Slide *s = d->s.s[idx[pg]];
    memset(&v, 0, sizeof v);
    v.pdf = &p;
    v.m = mat_id();
    p.page = pg;
    p.c.n = 0;
    buf_fmt(&p.c, "1 0 0 -1 0 %.2f cm\n", H);
    if (notes) {
      float sc = fminf(495 / d->s.w, 340 / d->s.h);
      TBox b;
      char no[32];
      Body f;
      Theme th = d->s.th;
      memset(&b, 0, sizeof b);
      th.c[TC_DK1] = 0x202020;
      v.m = (Mat) {
        sc, 0, 0, sc, (W - d->s.w * sc) / 2, 50
      };
      buf_fmt(&p.c, "q %.2f %.2f %.2f %.2f re W n\n", v.m.e, v.m.f, d->s.w * sc, d->s.h * sc);
      draw_slide(&v, &d->s, s, idx[pg] + 1, 0);
      buf_fmt(&p.c, "Q /G100 gs .6 G .5 w %.2f %.2f %.2f %.2f re S\n", v.m.e, v.m.f, d->s.w * sc, d->s.h * sc);
      p.gs[100] = 1;
      v.m = mat_id();
      State q = d->s;
      q.th = th;
      f = body_dup(&s->notes);
      f.fit = FIT_SHRINK;
      b.b = &f;
      b.m = (Mat) {
        1, 0, 0, 1, 55, 80 + d->s.h * sc
      };
      b.w = W - 110;
      b.h = H - 130 - d->s.h * sc;
      b.lay = text_layout(&th, &f, b.w, b.h, idx[pg] + 1);
      draw_body(&v, &q, &b, idx[pg] + 1, -1);
      tlay_free(b.lay);
      snprintf(no, sizeof no, "%d", idx[pg] + 1);
      body_set(&f, no);
      b.m.f = H - 45;
      b.m.e = W - 70;
      b.lay = text_layout(&th, &f, 40, 0, 1);
      draw_body(&v, &q, &b, 1, -1);
      tlay_free(b.lay);
      body_free(&f);
    }
    else draw_slide(&v, &d->s, s, idx[pg] + 1, 0);
    cont[pg] = obj_new(&p);
    pobj[pg] = obj_new(&p);
    obj_stream(&p, cont[pg], "", p.c.p, p.c.n, 1);
  }
  for (pg = 0; pg < n; pg++) {
    obj_begin(&p, pobj[pg]);
    buf_fmt(o, "<</Type/Page/Parent %d 0 R/MediaBox[0 0 %.2f %.2f]/Resources %d 0 R/Contents %d 0 R/Group<</S/Transparency/CS/DeviceRGB>>/Annots[", pages, W, H, res, cont[pg]);
    for (i = 0; i < p.nlk; i++) if (p.lk[i].page == pg) {
        const char *u = p.lk[i].url;
        Rect r = p.lk[i].r;
        if (*u == '#') {
          int id = atoi(u + 1);
          for (k = 0; k < n && d->s.s[idx[k]]->id != id; k++) {} if (k == n) continue;
        }
        else if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8) && strncmp(u, "mailto:", 7)) continue;
        buf_fmt(o, "<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[%.2f %.2f %.2f %.2f]", r.x, H - r.y - r.h, r.x + r.w, H - r.y);
        if (*u == '#') buf_fmt(o, "/Dest[%d 0 R/Fit]>>", pobj[k]);
        else {
          buf_str(o, "/A<</S/URI/URI(");
          for (; *u; u++) {
            if (strchr("()\\", *u)) buf_str(o, "\\");
            if ((unsigned char)*u < 33 || (unsigned char)*u > 126) buf_fmt(o, "%%%02X", (unsigned char)*u);
            else buf_add(o, u, 1);
          }
          buf_str(o, ")>>>>");
        }
      }
    buf_str(o, "]>>\nendobj\n");
  }
  fobj = xalloc(sizeof(int) * (size_t)(p.nf + 1));
  for (i = 0; i < p.nf; i++) {
    PFont *f = &p.f[i];
    int *g = xalloc(sizeof(int) * (size_t)f->n), um = obj_new(&p);
    for (k = 0; k < f->n; k++) {
      const Path *q = glyph_path(&f->g[k].g);
      int j, a = 0, e;
      t.n = 0;
      buf_fmt(&t, "%.1f 0 -1000 -1000 3000 3000 d1\n", f->g[k].g.adv * 1000);
      for (j = 0; j < q->n; j++) {
        int m = q->op[j] == 'C' ? 3 : q->op[j] == 'Z' ? 0 : 1;
        for (e = 0; e < m; e++, a++) buf_fmt(&t, "%.1f %.1f ", q->p[a * 2] * 1000, -q->p[a * 2 + 1] * 1000);
        buf_str(&t, q->op[j] == 'M' ? "m\n" : q->op[j] == 'L' ? "l\n" : q->op[j] == 'C' ? "c\n" : "h\n");
      }
      if (q->n) buf_str(&t, "f");
      g[k] = obj_new(&p);
      obj_stream(&p, g[k], "", t.p, t.n, 1);
    }
    t.n = 0;
    buf_str(&t, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /BP def /CMapType 2 def 1 begincodespacerange <00> <FF> endcodespacerange\n");
    for (k = 0; k < f->n; k++) {
      uint32_t c = f->g[k].cp;
      if (k % 100 == 0) buf_fmt(&t, "%s%d beginbfchar\n", k ? "endbfchar\n" : "", f->n - k > 100 ? 100 : f->n - k);
      if (c < 0x10000) buf_fmt(&t, "<%02X> <%04X>\n", k + 1, c);
      else buf_fmt(&t, "<%02X> <%04X%04X>\n", k + 1, 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 1023));
    }
    buf_str(&t, "endbfchar endcmap CMapName currentdict /CMap defineresource pop end end");
    obj_stream(&p, um, "", t.p, t.n, 1);
    fobj[i] = obj_new(&p);
    obj_begin(&p, fobj[i]);
    buf_fmt(o, "<</Type/Font/Subtype/Type3/FontBBox[-1000 -1000 3000 3000]/FontMatrix[.001 0 0 .001 0 0]/FirstChar 1/LastChar %d/ToUnicode %d 0 R/Resources<<>>/Encoding<</Type/Encoding/Differences[1", f->n, um);
    for (k = 0; k < f->n; k++) buf_fmt(o, "/g%d", k + 1);
    buf_str(o, "]>>/Widths[");
    for (k = 0; k < f->n; k++) buf_fmt(o, "%.1f ", f->g[k].g.adv * 1000);
    buf_str(o, "]/CharProcs<<");
    for (k = 0; k < f->n; k++) buf_fmt(o, "/g%d %d 0 R", k + 1, g[k]);
    buf_str(o, ">>>>\nendobj\n");
    free(g);
    free(f->g);
  }
  obj_begin(&p, res);
  buf_str(o, "<</Font<<");
  for (i = 0; i < p.nf; i++) buf_fmt(o, "/F%d %d 0 R", i, fobj[i]);
  buf_str(o, ">>/XObject<<");
  for (i = 0; i < p.nxo; i++) buf_fmt(o, "/I%d %d 0 R", p.xo[i], p.xo[i]);
  buf_str(o, ">>/Shading<<");
  for (i = 0; i < p.nsh; i++) buf_fmt(o, "/S%d %d 0 R", p.sh[i], p.sh[i]);
  buf_str(o, ">>/ExtGState<<");
  for (i = 0; i <= 100; i++) if (p.gs[i]) buf_fmt(o, "/G%d<</ca %.2f/CA %.2f>>", i, i / 100., i / 100.);
  buf_str(o, ">>>>\nendobj\n");
  obj_begin(&p, pages);
  buf_fmt(o, "<</Type/Pages/Count %d/Kids[", n);
  for (i = 0; i < n; i++) buf_fmt(o, "%d 0 R ", pobj[i]);
  buf_str(o, "]>>\nendobj\n");
  obj_begin(&p, cat);
  buf_fmt(o, "<</Type/Catalog/Pages %d 0 R/Lang(ja)>>\nendobj\n", pages);
  obj_begin(&p, info);
  buf_str(o, "<</Producer(" PRE_NAME ")/Title ");
  pstr(o, str_get(d->s.title));
  buf_str(o, ">>\nendobj\n");
  x = o->n;
  buf_fmt(o, "xref\n0 %d\n0000000000 65535 f \n", p.nobj + 1);
  for (i = 1; i <= p.nobj; i++) buf_fmt(o, "%010zu 00000 n \n", p.off[i]);
  buf_fmt(o, "trailer\n<</Size %d/Root %d 0 R/Info %d 0 R>>\nstartxref\n%zu\n%%%%EOF\n", p.nobj + 1, cat, info, x);
  free(p.off);
  free(p.f);
  free(p.im);
  free(p.xo);
  free(p.sh);
  free(p.lk);
  free(p.hash);
  free(p.c.p);
  free(t.p);
  free(cont);
  free(pobj);
  free(fobj);
  free(idx);
}
