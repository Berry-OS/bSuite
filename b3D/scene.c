/*
 * b3D
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * scene.c - polygon modelling, modifiers, materials, animation, files and the renderer.
 * bCad's engine is a part of this file: solids, fonts, pictures and CAD formats are its work.
 */
#include "../bCad/cad.c"
#undef P_
#undef L_
#undef R_
#undef B
#undef FAIL
#include "scene.h"
#include "../common/tr.h"
#include <stdatomic.h>
#if !defined(__EMSCRIPTEN__)
#include <pthread.h>
#define THREADS 1
#endif
#ifndef _WIN32
#include <unistd.h>
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_PNM
#define STBI_NO_PIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#define FOR(i, n) for (int i = 0; i < (n); i++)
/* the same as in the library, but without a call: they are asked millions of times for each picture */
static inline double max_(double a, double b) { return a > b || b != b ? a : b; }
static inline double min_(double a, double b) { return a < b || b != b ? a : b; }
static inline double sq_(double x) { return x * x; }
#define fmax(a, b) max_(a, b)
#define fmin(a, b) min_(a, b)
#define NO(...) do { snprintf(err, cap, __VA_ARGS__); return 0; } while (0)
#define SET3(d, p) ((d)[0] = (p).x, (d)[1] = (p).y, (d)[2] = (p).z)
#define V3A(a) v3((a)[0], (a)[1], (a)[2])
static unsigned g_stamp;
static unsigned stamp(void) {
  return __atomic_add_fetch(&g_stamp, 1, __ATOMIC_RELAXED);
}
static double comp(V3 v, int i) {
  return i == 0 ? v.x : i == 1 ? v.y : v.z;
}
static double *compp(V3 *v, int i) {
  return i == 0 ? &v->x : i == 1 ? &v->y : &v->z;
}

/* ── JSON ──────────────────────────────────────────────────────────── */
typedef struct { const char *p, *e; int deep, bad; } JP;
static void j_ws(JP *s) {
  while (s->p < s->e && (*s->p == ' ' || *s->p == '\n' || *s->p == '\r' || *s->p == '\t')) s->p++;
}
static int j_hex(JP *s) {
  int v = 0;
  if (s->e - s->p < 4) return s->bad = 1, 0;
  FOR(i, 4) {
    int c = *s->p++;
    v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : (s->bad = 1, 0));
  }
  return v;
}
static char *j_string(JP *s) {
  const char *q = ++s->p;
  char *o, *w;
  while (q < s->e && *q != '"') q += *q == '\\' && q + 1 < s->e ? 2 : 1;
  o = w = xalloc((size_t)(q - s->p) + 1);                    /* never longer than it was written */
  while (s->p < s->e && *s->p != '"') {
    int c = (unsigned char)*s->p++;
    if (c != '\\') {
      *w++ = (char)c;
      continue;
    }
    if (s->p >= s->e) break;
    c = *s->p++;
    if (c == 'u') {
      int u = j_hex(s);
      if (u >= 0xD800 && u < 0xDC00 && s->e - s->p > 6 && s->p[0] == '\\' && s->p[1] == 'u') {
        s->p += 2;
        u = 0x10000 + ((u - 0xD800) << 10) + ((j_hex(s) - 0xDC00) & 0x3FF);
      }
      if (u) w += u8_put(w, (uint32_t)u);
    }
    else *w++ = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : (char)c;
  }
  if (s->p < s->e) s->p++;
  else s->bad = 1;
  return o;
}
static void j_clear(J *j) {
  FOR(i, j->n) {
    free(j->a[i].key);
    j_clear(&j->a[i]);
  }
  free(j->a);
  free(j->s);
}
static void j_value(JP *s, J *o) {
  j_ws(s);
  if (s->p >= s->e || s->deep > 200) {
    s->bad = 1;
    return;
  }
  if (*s->p == '"') {
    o->t = J_STR;
    o->s = j_string(s);
  }
  else if (*s->p == '{' || *s->p == '[') {
    int ob = *s->p++ == '{', end = ob ? '}' : ']';
    o->t = ob ? J_OBJ : J_ARR;
    s->deep++;
    for (j_ws(s); s->p < s->e && *s->p != end && !s->bad;) {
      J k = {0};
      if (ob) {
        if (*s->p != '"') {
          s->bad = 1;
          break;
        }
        k.key = j_string(s);
        j_ws(s);
        if (s->p >= s->e || *s->p++ != ':') s->bad = 1;
      }
      if (!s->bad) j_value(s, &k);
      PUSH(o->a, o->n, k);
      j_ws(s);
      if (s->p < s->e && *s->p == ',') {
        s->p++;
        j_ws(s);
      }
      else if (s->p < s->e && *s->p != end) s->bad = 1;
    }
    if (s->p < s->e) s->p++;
    else s->bad = 1;
    s->deep--;
  }
  else if (s->e - s->p >= 4 && !strncmp(s->p, "true", 4)) o->t = J_BOOL, o->v = 1, s->p += 4;
  else if (s->e - s->p >= 5 && !strncmp(s->p, "false", 5)) o->t = J_BOOL, s->p += 5;
  else if (s->e - s->p >= 4 && !strncmp(s->p, "null", 4)) s->p += 4;
  else {
    char t[64], *q;
    int n = 0;
    while (s->p + n < s->e && n < 63 && strchr("+-0123456789.eEINnafity", s->p[n]) && s->p[n]) n++;
    memcpy(t, s->p, (size_t)n);
    t[n] = 0;
    o->t = J_NUM;
    o->v = strtod(t, &q);
    if (q == t) s->bad = 1;
    if (!isfinite(o->v)) o->v = 0;
    s->p += q - t;
  }
}
J *j_parse(const char *p, size_t n, char *err, size_t cap) {
  JP s = { p, p + n, 0, 0 };
  J *o = xalloc(sizeof *o);
  j_value(&s, o);
  if (s.bad) {
    if (err) snprintf(err, cap, _("Not valid JSON (character %zu)"), (size_t)(s.p - p));
    j_free(o);
    return NULL;
  }
  return o;
}
void j_free(J *j) {
  if (!j) return;
  j_clear(j);
  free(j);
}
const J *j_get(const J *j, const char *key) {
  if (j && j->t == J_OBJ) FOR(i, j->n) if (!strcmp(j->a[i].key, key)) return &j->a[i];
  return NULL;
}
double j_num(const J *j, const char *key, double def) {
  const J *k = j_get(j, key);
  return k && (k->t == J_NUM || k->t == J_BOOL) ? k->v : def;
}
const char *j_str(const J *j, const char *key, const char *def) {
  const J *k = j_get(j, key);
  return k && k->t == J_STR ? k->s : def;
}
static int j_vec(const J *j, const char *key, double *o, int n) {
  const J *k = key ? j_get(j, key) : j;
  if (!k || k->t != J_ARR) return 0;
  FOR(i, MIN(n, k->n)) if (k->a[i].t == J_NUM || k->a[i].t == J_BOOL) o[i] = k->a[i].v;
  return k->n;
}
void j_text(Buf *o, const char *s) {
  buf_str(o, "\"");
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') buf_fmt(o, "\\%c", c);
    else if (c == '\n') buf_str(o, "\\n");
    else if (c < 32) buf_fmt(o, "\\u%04x", c);
    else buf_add(o, s, 1);
  }
  buf_str(o, "\"");
}
static void j_dbl(Buf *o, double v) {
  char t[40];
  snprintf(t, sizeof t, "%.9g", v);
  if (strtod(t, NULL) != v) snprintf(t, sizeof t, "%.17g", v);
  buf_str(o, isfinite(v) ? t : "0");
}
void j_write(Buf *o, const J *j) {
  if (j->t == J_NULL) buf_str(o, "null");
  else if (j->t == J_BOOL) buf_str(o, j->v ? "true" : "false");
  else if (j->t == J_NUM) j_dbl(o, j->v);
  else if (j->t == J_STR) j_text(o, j->s);
  else {
    buf_str(o, j->t == J_OBJ ? "{" : "[");
    FOR(i, j->n) {
      if (i) buf_str(o, ",");
      if (j->t == J_OBJ) {
        j_text(o, j->a[i].key);
        buf_str(o, ":");
      }
      j_write(o, &j->a[i]);
    }
    buf_str(o, j->t == J_OBJ ? "}" : "]");
  }
}
static const char b64c[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64_put(Buf *o, const void *p, size_t n) {
  const unsigned char *s = p;
  char *w;
  size_t i;
  buf_add(o, "", 0);
  if (o->n + n / 3 * 4 + 8 > o->cap) o->p = xrealloc(o->p, o->cap = (o->n + n / 3 * 4 + 8) * 3 / 2);
  w = o->p + o->n;
  for (i = 0; i < n; i += 3) {
    unsigned v = (unsigned)s[i] << 16 | (i + 1 < n ? (unsigned)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
    *w++ = b64c[v >> 18];
    *w++ = b64c[v >> 12 & 63];
    *w++ = i + 1 < n ? b64c[v >> 6 & 63] : '=';
    *w++ = i + 2 < n ? b64c[v & 63] : '=';
  }
  *w = 0;
  o->n = (size_t)(w - o->p);
}
static unsigned char *b64_get(const char *s, size_t *n) {
  signed char t[256];
  size_t l = strlen(s), k = 0;
  unsigned char *o = xalloc(l / 4 * 3 + 4);
  unsigned v = 0;
  int b = 0;
  memset(t, -1, sizeof t);
  FOR(i, 64) t[(unsigned char)b64c[i]] = (signed char)i;
  for (; *s; s++) {
    int c = t[(unsigned char)*s];
    if (c < 0) continue;
    v = v << 6 | (unsigned)c;
    if ((b += 6) >= 8) o[k++] = (unsigned char)(v >> (b -= 8));
  }
  *n = k;
  return o;
}
/* ── threads ───────────────────────────────────────────────────────── */
static int cores(int real) {                                 /* real: two threads on one core count as one */
  int n = 0;
#ifdef _WIN32
  DWORD z = 0;
  SYSTEM_LOGICAL_PROCESSOR_INFORMATION *p;
  GetLogicalProcessorInformation(NULL, &z);
  p = xalloc(z + 1);
  if (GetLogicalProcessorInformation(p, &z)) FOR(i, (int)(z / sizeof *p)) if (p[i].Relationship == RelationProcessorCore) {
        if (real) n++;
        else for (ULONG_PTR k = p[i].ProcessorMask; k; k &= k - 1) n++;
      }
  free(p);
#elif !defined __EMSCRIPTEN__
  FILE *f = real ? fopen("/sys/devices/system/cpu/smt/active", "r") : NULL;      /* Linux; the others have none, or do not say */
  n = (int)sysconf(_SC_NPROCESSORS_ONLN);
  if (f && fgetc(f) == '1') n /= 2;
  if (f) fclose(f);
#endif
  return CLAMP(n, 1, 64);
}
static void run_all(void *(*f)(void *), void *p, int n) {    /* f in n threads; without threads it is done one after the other */
#ifdef __EMSCRIPTEN__
  FOR(i, n) f(p);
#else
  pthread_t t[64];
  int m = 0;
  FOR(i, n) if (pthread_create(&t[m], NULL, f, p)) f(p);
    else m++;
  FOR(i, m) pthread_join(t[i], NULL);
#endif
}
typedef struct { void (*f)(void *, int); void *p; int h; atomic_int y; } Rows;
static void *rows_work(void *p) {
  Rows *r = p;
  int y;
  while ((y = atomic_fetch_add(&r->y, 1)) < r->h) r->f(r->p, y);
  return NULL;
}
void side_by_side(void (*f)(void *, int), void *p, int n) {   /* f for 0 to n - 1, side by side */
  Rows r = { f, p, n, 0 };
  if (n < 2) rows_work(&r);
  else run_all(rows_work, &r, MIN(n, cores(1)));
}
/* ── small files ───────────────────────────────────────────────────── */
/* Numbers of a mesh are close to the ones a few rows before.  "#" + base64 of: bytes per number, numbers per row, rows
   back, how often the difference is taken, exponent of the grid (127: none), count (4 bytes), deflate of the
   differences, first all lowest bytes, then the next ones.  On a grid, doubles become whole numbers of 24 bits and
   a sign, as fine as the floats other programs keep; only big meshes are put on one, all else stays exact.
   The poses of a film: when "how often" has 16 or 32 added, what the pose before, or the way from the one before that,
   lets expect has been taken off first. */
enum { PACK_HEAD = 9, PACK_GRID = 4096, PACK_NONE = 127 };
static uint64_t pack_load(const unsigned char *p, int size) {
  uint64_t v = 0;
  FOR(b, size) v |= (uint64_t)p[b] << 8 * b;
  return v;
}
static uint64_t pack_wide(uint64_t v, int size) { return size == 8 || !(v >> (8 * size - 1) & 1) ? v : v | ~(uint64_t)0 << 8 * size; }
static uint64_t pack_mask(int size) { return size == 8 ? ~(uint64_t)0 : ((uint64_t)1 << 8 * size) - 1; }
static uint64_t pack_diff(const uint64_t *u, size_t i, size_t back, int times) {
  uint64_t d = u[i];
  if (times && i >= back) {
    d -= u[i - back];
    if (times > 1) d -= u[i - back] - (i >= 2 * back ? u[i - 2 * back] : 0);
  }
  return d;
}
static double pack_unit(const double *p, size_t n, int *e) {  /* steps in 1 of the grid for these numbers, or 0 */
  double most = 0;
  for (size_t i = 0; i < n; i++) most = isfinite(p[i]) ? fmax(most, fabs(p[i])) : INFINITY;
  if (!(most > 1e-20 && most < 1e20)) return 0;
  if (frexp(most, e) == .5) --*e;
  return ldexp(1, 24 - *e);
}
/* what the poses before let expect, in steps of the grid; a and b are on grids of their own, as they will be read */
static uint64_t pack_guess(const double *a, const double *b, double ua, double ub, size_t i, double unit) {
  uint64_t x = (uint64_t)llrint((ua ? (double)llrint(a[i] * ua) / ua : a[i]) * unit);
  return b ? 2 * x - (uint64_t)llrint((ub ? (double)llrint(b[i] * ub) / ub : b[i]) * unit) : x;
}
static void pack_put(Buf *o, const char *key, const void *p, size_t bytes, int size, int row, int grid, const double *was, const double *was2) {
  size_t n = bytes / (size_t)size, rows = n / (size_t)row, k = PACK_HEAD, step;
  uint64_t *u = xalloc(8 * (n + 1)), *w = NULL;
  unsigned char *raw, *z;
  double best = 1e300, unit = 0, ua = 0, ub = 0;
  int e = PACK_NONE, back = 1, times = 0, guess = 0;
  buf_fmt(o, ",\"%s\":\"#", key);
  if (grid && size == 8 && rows >= PACK_GRID) {
    if ((unit = pack_unit(p, n, &e))) {
      FOR(i, (int)n) u[i] = (uint64_t)(int64_t)llrint(((const double *)p)[i] * unit);
      size = 4;
    }
    else e = PACK_NONE;
    if (unit && was) {
      int t;
      ua = pack_unit(was, n, &t), ub = was2 ? pack_unit(was2, n, &t) : 0;
      w = ua ? xalloc(8 * (n + 1)) : NULL;
      if (!ub) was2 = NULL;
    }
  }
  if (e == PACK_NONE) FOR(i, (int)n) u[i] = pack_wide(pack_load((const unsigned char *)p + (size_t)i * (size_t)size, size), size);
  step = MAX(1, rows / 20000) * (size_t)row;
  for (int g = 0; g < (w ? was2 ? 3 : 2 : 1); g++) {
    const uint64_t *x = g ? w : u;
    if (g) FOR(i, (int)n) w[i] = u[i] - pack_guess(was, g > 1 ? was2 : NULL, ua, ub, (size_t)i, unit);
    for (int t = 0; t < 3; t++) for (int b = 1; b <= (t ? 16 : 1); b++) {    /* what leaves the fewest bits */
      double c = 0;
      for (size_t i = 0; i < n; i += step) FOR(q, row) if (i + (size_t)q < n) {
        uint64_t d = pack_wide(pack_diff(x, i + (size_t)q, (size_t)(b * row), t) & pack_mask(size), size);
        d = d << 1 ^ (0 - (d >> 63));
        c += d ? 64 - __builtin_clzll(d) : 0;
      }
      if (c < best) best = c, back = b, times = t, guess = g;
    }
  }
  if (guess) FOR(i, (int)n) u[i] -= pack_guess(was, guess > 1 ? was2 : NULL, ua, ub, (size_t)i, unit);
  free(w);
  raw = xalloc(n * (size_t)size + 1);
  FOR(i, (int)n) {
    uint64_t d = pack_wide(pack_diff(u, (size_t)i, (size_t)(back * row), times) & pack_mask(size), size);
    size_t at = (size_t)(i % row) * rows + (size_t)(i / row);
    d = d << 1 ^ (0 - (d >> 63));
    FOR(b, size) raw[(size_t)b * n + at] = (unsigned char)(d >> 8 * b);
  }
  z = xalloc(PACK_HEAD + DF_BOUND(n * (size_t)size));
  z[0] = (unsigned char)size, z[1] = (unsigned char)row, z[2] = (unsigned char)back, z[3] = (unsigned char)(times | guess << 4), z[4] = (unsigned char)(signed char)e;
  FOR(b, 4) z[5 + b] = (unsigned char)(n >> 8 * b);
  k += df_raw(z + k, raw, n * (size_t)size, 1);
  b64_put(o, z, k);
  buf_str(o, "\"");
  free(u), free(raw), free(z);
}
/* guess: NULL, or where to put how many poses before are needed: then these are only the steps to add, as int, and e is their grid */
static void *pack_get(const char *s, int want, int *count, int *guess, int *grid) {
  size_t l, n, rows, k = 0;
  unsigned char *z = b64_get(s, &l), *raw = NULL;
  char *out = NULL;
  int size, row, back, times, e, g;
  *count = 0;
  if (l > PACK_HEAD) {
    size = z[0], row = z[1], back = z[2], times = z[3] & 15, g = z[3] >> 4, e = (signed char)z[4], n = pack_load(z + 5, 4);
    if ((size == 1 || size == 2 || size == 4 || size == 8) && (e == PACK_NONE ? size == want && !g : size == 4 && want == 8) && g <= (guess ? 2 : 0) && row && back && times < 3 && n < 1u << 28 && n % (size_t)row == 0 &&
        (raw = cats_inflate(z + PACK_HEAD, l - PACK_HEAD, 0, n * (size_t)size, n * (size_t)size + 1, &k)) && k == n * (size_t)size) {
      uint64_t *u = xalloc(8 * (n + 1)), m = pack_mask(size);
      double unit = e == PACK_NONE ? 0 : ldexp(1, e - 24);
      out = xalloc(n * (size_t)want + 8);
      rows = n / (size_t)row, back *= row;
      FOR(b, size) for (size_t q = 0; q < (size_t)row; q++) {
        const unsigned char *r = raw + (size_t)b * n + q * rows;
        for (size_t i = 0; i < rows; i++) u[i * (size_t)row + q] |= (uint64_t)r[i] << 8 * b;
      }
      for (size_t i = 0; i < n; i++) {
        uint64_t d = u[i] >> 1 ^ (0 - (u[i] & 1));
        if (times && i >= (size_t)back) d += u[i - (size_t)back] + (times > 1 ? u[i - (size_t)back] - (i >= 2 * (size_t)back ? u[i - 2 * (size_t)back] : 0) : 0);
        u[i] = d = pack_wide(d & m, size);
        if (g) ((int *)(void *)out)[i] = (int)(int64_t)d;
        else if (unit) ((double *)(void *)out)[i] = (double)(int64_t)d * unit;
        else FOR(b, size) out[i * (size_t)size + (size_t)b] = (char)(d >> 8 * b);
      }
      *count = (int)n;
      if (guess) *guess = g, *grid = e;
      free(u);
    }
  }
  free(raw), free(z);
  return out;
}
/* The whole text as a .gz file, and back; anything else stays as it is.  0: damaged. */
static void gz_put(Buf *o, const char *s, size_t n) {
  static const unsigned char head[10] = { 31, 139, 8, 0, 0, 0, 0, 0, 0, 255 };
  uint32_t t[2] = { df_crc32(0, s, n), (uint32_t)n };
  unsigned char *z = xalloc(DF_BOUND(n) + 8);
  size_t k = df_raw(z, (const uint8_t *)s, n, 1);
  FOR(i, 8) z[k++] = (unsigned char)(t[i / 4] >> 8 * (i % 4));
  buf_add(o, head, sizeof head), buf_add(o, z, k);
  free(z);
}
static int gz_open(unsigned char **f, size_t *n) {
  const unsigned char *p = *f;
  unsigned char *o;
  size_t k;
  if (*n < 18 || p[0] != 31 || p[1] != 139) return 1;
  if (p[2] != 8 || p[3] & 0xE6) return 0;
  o = cats_inflate(p, *n, 2, pack_load(p + *n - 4, 4), 1u << 30, &k);
  if (!o || pack_load(p + *n - 8, 4) != df_crc32(0, o, k) || pack_load(p + *n - 4, 4) != (uint32_t)k) return free(o), 0;
  free(*f);
  *f = o, *n = k;
  return 1;
}
/* an array of numbers in a member: base64 of the raw type, packed, or a plain JSON array; every element is counted before use */
static void *j_raw(const J *j, const char *key, int size, int *n) {
  const J *k = j_get(j, key);
  *n = 0;
  if (!k) return NULL;
  if (k->t == J_STR) {
    size_t l;
    unsigned char *p;
    if (*k->s == '#') return pack_get(k->s + 1, size, n, NULL, NULL);
    p = b64_get(k->s, &l);
    *n = (int)(l / (size_t)size);
    return p;
  }
  if (k->t == J_ARR) {
    unsigned char *p = xalloc((size_t)(k->n + 1) * (size_t)size);
    FOR(i, k->n) {
      double v = k->a[i].v;
      if (size == 8) ((double *)(void *)p)[i] = v;
      else if (size == 4) ((int *)(void *)p)[i] = (int)CLAMP(v, -2e9, 2e9);
      else if (size == 2) ((short *)(void *)p)[i] = (short)CLAMP(v, -32768, 32767);
      else p[i] = (unsigned char)CLAMP(v, 0, 255);
    }
    *n = k->n;
    return p;
  }
  return NULL;
}

/* ── polygon meshes ────────────────────────────────────────────────── */
PMesh *pm_new(void) {
  PMesh *m = xalloc(sizeof *m);
  m->ref = 1;
  m->fo = xalloc(sizeof(int) * 2);
  m->gen = stamp();
  return m;
}
PMesh *pm_ref(PMesh *m) {
  if (m) m->ref++;
  return m;
}
static void pm_drop(PMesh *m) {
  free(m->v);
  if (m->from) return pm_free(m->from);
  free(m->vf), free(m->ff), free(m->fo), free(m->c), free(m->fm), free(m->uv), free(m->col), free(m->e);
}
void pm_free(PMesh *m) {
  if (!m || --m->ref) return;
  pm_drop(m);
  free(m);
}
PMesh *pm_copy(const PMesh *a) {
  PMesh *m = xalloc(sizeof *m);
  *m = *a;
  m->ref = 1, m->from = NULL;
  m->cv = a->nv, m->cf = a->nf, m->cc = a->nc, m->cem = a->ne;
  m->v = xdup(a->v, sizeof(V3) * (size_t)a->nv);
  m->vf = xdup(a->vf, (size_t)a->nv);
  m->ff = xdup(a->ff, (size_t)a->nf);
  m->fm = xdup(a->fm, sizeof(short) * (size_t)a->nf);
  m->fo = xdup(a->fo, sizeof(int) * (size_t)(a->nf + 1));
  m->c = xdup(a->c, sizeof(int) * (size_t)a->nc);
  m->uv = a->uv ? xdup(a->uv, sizeof(V2) * (size_t)a->nc) : NULL;
  m->col = a->col ? xdup(a->col, 16 * (size_t)a->nc) : NULL;
  m->e = xdup(a->e, sizeof(Ed) * (size_t)a->ne);
  m->gen = stamp();
  return m;
}
/* the same but for the places of the vertices? */
static int pm_same(const PMesh *a, const PMesh *b) {
  if (a->nv != b->nv || a->nf != b->nf || a->nc != b->nc || a->ne != b->ne || !a->uv != !b->uv || !a->col != !b->col) return 0;
  if (a->c == b->c) return 1;
#define SAME(p, n) !memcmp(a->p, b->p, sizeof *a->p * (size_t)(n))
  if (!(SAME(fo, a->nf + 1) && (!a->nc || SAME(c, a->nc)) && (!a->nf || (SAME(ff, a->nf) && SAME(fm, a->nf))) && (!a->nv || SAME(vf, a->nv)) && (!a->uv || SAME(uv, a->nc)) && (!a->col || SAME(col, 4 * a->nc)))) return 0;
#undef SAME
  FOR(i, a->ne) if (a->e[i].a != b->e[i].a || a->e[i].b != b->e[i].b || a->e[i].f != b->e[i].f || a->e[i].crease != b->e[i].crease) return 0;
  return 1;
}
static void pm_share(PMesh *m, PMesh *with) {                /* m, which is the same, takes over the arrays of the other one */
  PMesh *own = with->from ? with->from : with;
  V3 *v = m->v;
  int ref = m->ref, cv = m->cv;
  unsigned gen = m->gen;
  if (m->c == own->c) return;
  pm_ref(own);
  m->v = NULL;
  pm_drop(m);
  *m = *own;
  m->v = v, m->ref = ref, m->cv = cv, m->gen = gen, m->from = own;
}
/* the contents of b, which is gone afterwards */
static void pm_take(PMesh *m, PMesh *b) {
  int ref = m->ref;
  pm_drop(m);
  *m = *b;
  m->ref = ref;
  m->gen = stamp();
  free(b);
}
int pm_vert(PMesh *m, V3 p, int f) {
  if (m->nv == m->cv) {
    m->cv = m->cv * 2 + 16;
    m->v = xrealloc(m->v, sizeof(V3) * (size_t)m->cv);
    m->vf = xrealloc(m->vf, (size_t)m->cv);
  }
  m->v[m->nv] = p;
  m->vf[m->nv] = (unsigned char)f;
  return m->nv++;
}
static void pm_uv_on(PMesh *m) {
  if (!m->uv) m->uv = xalloc(sizeof(V2) * (size_t)MAX(m->cc, m->nc));
}
static void pm_col_on(PMesh *m) {
  if (!m->col) {
    m->col = xalloc(16 * (size_t)MAX(m->cc, m->nc));
    FOR(i, m->nc * 4) m->col[i] = 1;
  }
}
int pm_face(PMesh *m, int n, const int *v, int mat, int f) {
  if (m->nf == m->cf) {
    m->cf = m->cf * 2 + 16;
    m->ff = xrealloc(m->ff, (size_t)m->cf);
    m->fm = xrealloc(m->fm, sizeof(short) * (size_t)m->cf);
    m->fo = xrealloc(m->fo, sizeof(int) * (size_t)(m->cf + 1));
  }
  if (m->nc + n > m->cc) {
    m->cc = m->cc * 2 + n + 32;
    m->c = xrealloc(m->c, sizeof(int) * (size_t)m->cc);
    if (m->uv) m->uv = xrealloc(m->uv, sizeof(V2) * (size_t)m->cc);
    if (m->col) m->col = xrealloc(m->col, 16 * (size_t)m->cc);
  }
  FOR(i, n) {
    m->c[m->nc + i] = v[i];
    if (m->uv) m->uv[m->nc + i] = v2(0, 0);
    if (m->col) FOR(k, 4) m->col[(m->nc + i) * 4 + k] = 1;
  }
  m->nc += n;
  m->ff[m->nf] = (unsigned char)f;
  m->fm[m->nf] = (short)mat;
  m->fo[m->nf + 1] = m->nc;
  return m->nf++;
}
static int pm_fc(PMesh *m, int n, const int *v, int mat, int f) {             /* a new face: its first corner */
  f = pm_face(m, n, v, mat, f);
  return m->fo[f];
}
/* corner attributes: corner c of m becomes the mix of corners a and b of old */
static void pm_corner(PMesh *m, int c, const PMesh *old, int a, int b, double t) {
  if (a < 0) return;
  if (b < 0) b = a, t = 0;
  if (m->uv && old->uv) m->uv[c] = v2(old->uv[a].x + (old->uv[b].x - old->uv[a].x) * t, old->uv[a].y + (old->uv[b].y - old->uv[a].y) * t);
  if (m->col && old->col) FOR(k, 4) m->col[c * 4 + k] = old->col[a * 4 + k] + (old->col[b * 4 + k] - old->col[a * 4 + k]) * (float)t;
}
/* an empty mesh that will carry the same attributes */
static PMesh *pm_like(const PMesh *a) {
  PMesh *m = pm_new();
  if (a->uv) pm_uv_on(m);
  if (a->col) pm_col_on(m);
  return m;
}
/* edges by their ends */
typedef struct { int *h, cap; } EHash;
static size_t e_slot(int a, int b, int cap) {
  uint64_t k = ((uint64_t)(uint32_t)MIN(a, b) << 32 | (uint32_t)MAX(a, b)) * 0x9E3779B97F4A7C15ull;
  return (size_t)(k >> 32) & (size_t)(cap - 1);
}
static void eh_make(EHash *h, int n) {
  for (h->cap = 16; h->cap < n * 2; h->cap *= 2);
  h->h = xalloc(sizeof(int) * (size_t)h->cap);               /* index + 1 */
}
static int eh_get(const EHash *h, const Ed *e, int a, int b) {
  size_t i;
  for (i = e_slot(a, b, h->cap); h->h[i]; i = (i + 1) & (size_t)(h->cap - 1)) {
    const Ed *q = &e[h->h[i] - 1];
    if ((q->a == a && q->b == b) || (q->a == b && q->b == a)) return h->h[i] - 1;
  }
  return -1;
}
static void eh_put(EHash *h, int a, int b, int v) {
  size_t i;
  for (i = e_slot(a, b, h->cap); h->h[i]; i = (i + 1) & (size_t)(h->cap - 1));
  h->h[i] = v + 1;
}
static int pm_eadd(PMesh *m, int a, int b, int f, double crease) {
  if (m->ne == m->cem) m->e = xrealloc(m->e, sizeof(Ed) * (size_t)(m->cem = m->cem * 2 + 32));
  m->e[m->ne] = (Ed) { a, b, (unsigned char)f, (float)crease };
  return m->ne++;
}
static EHash pm_hash(const PMesh *m) {
  EHash h;
  eh_make(&h, m->ne);
  FOR(i, m->ne) eh_put(&h, m->e[i].a, m->e[i].b, i);
  return h;
}
/* The edges of the faces, in the order of the corners.  What m->e held already (loose edges, marks) and what
   the edges of old carried (through map) is taken over; edges without a face are kept with LOOSE. */
void pm_link(PMesh *m, const PMesh *old, const int *map) {
  Ed *own = m->e;
  int nown = m->ne, most = m->nc + nown + (old ? old->ne : 0), i, k;
  EHash h;
  eh_make(&h, most + 1);
  m->e = xalloc(sizeof(Ed) * (size_t)(most + 1));
  m->cem = most + 1;
  m->ne = 0;
  for (i = 0; i < m->nf; i++) for (k = m->fo[i]; k < m->fo[i + 1]; k++) {
      int a = m->c[k], b = m->c[k + 1 < m->fo[i + 1] ? k + 1 : m->fo[i]];
      if (a == b || eh_get(&h, m->e, a, b) >= 0) continue;
      m->e[m->ne] = (Ed) { a, b, 0, 0 };
      eh_put(&h, a, b, m->ne++);
    }
  for (i = 0; i < nown; i++) {
    Ed q = own[i];
    if (q.a == q.b || q.a < 0 || q.b < 0 || q.a >= m->nv || q.b >= m->nv) continue;
    if ((k = eh_get(&h, m->e, q.a, q.b)) >= 0) {
      m->e[k].f |= q.f & ~LOOSE;
      m->e[k].crease = fmaxf(m->e[k].crease, q.crease);
    }
    else {
      m->e[m->ne] = (Ed) { q.a, q.b, q.f | LOOSE, q.crease };
      eh_put(&h, q.a, q.b, m->ne++);
    }
  }
  if (old) for (i = 0; i < old->ne; i++) {
      const Ed *q = &old->e[i];
      int a = map ? map[q->a] : q->a, b = map ? map[q->b] : q->b;
      if (a < 0 || b < 0 || a == b || !(q->f || q->crease > 0) || (k = eh_get(&h, m->e, a, b)) < 0) continue;
      m->e[k].f |= q->f & ~LOOSE;
      m->e[k].crease = fmaxf(m->e[k].crease, q->crease);
    }
  free(own);
  free(h.h);
  m->gen = stamp();
}
int pm_edge(const PMesh *m, int a, int b) {
  FOR(i, m->ne) if ((m->e[i].a == a && m->e[i].b == b) || (m->e[i].a == b && m->e[i].b == a)) return i;
  return -1;
}
#define FN(m, f) ((m)->fo[(f) + 1] - (m)->fo[f])
#define NEXTC(m, f, k) ((k) + 1 < (m)->fo[(f) + 1] ? (k) + 1 : (m)->fo[f])
#define PREVC(m, f, k) ((k) > (m)->fo[f] ? (k) - 1 : (m)->fo[(f) + 1] - 1)
static V3 pm_area(const PMesh *m, int f) {                   /* twice the area, along the normal */
  V3 n = v3(0, 0, 0), o = m->v[m->c[m->fo[f]]];
  int k;
  for (k = m->fo[f] + 1; k + 1 < m->fo[f + 1]; k++) n = vadd(n, vcross(vsub(m->v[m->c[k]], o), vsub(m->v[m->c[k + 1]], o)));
  return n;
}
V3 pm_normal(const PMesh *m, int f) {
  return vnorm(pm_area(m, f));
}
V3 pm_center(const PMesh *m, int f) {
  V3 s = v3(0, 0, 0);
  int k;
  for (k = m->fo[f]; k < m->fo[f + 1]; k++) s = vadd(s, m->v[m->c[k]]);
  return vmul(s, 1. / MAX(FN(m, f), 1));
}
static double corner_angle(const PMesh *m, int f, int k) {
  V3 p = m->v[m->c[k]], a = vnorm(vsub(m->v[m->c[NEXTC(m, f, k)]], p)), b = vnorm(vsub(m->v[m->c[PREVC(m, f, k)]], p));
  return acos(CLAMP(vdot(a, b), -1, 1));
}
void pm_vnormals(const PMesh *m, V3 *n) {
  int k;
  FOR(i, m->nv) n[i] = v3(0, 0, 0);
  FOR(f, m->nf) {
    V3 q = pm_normal(m, f);
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) n[m->c[k]] = vmad(n[m->c[k]], q, corner_angle(m, f, k));
  }
  FOR(i, m->nv) n[i] = vnorm(n[i]);
}
/* who touches what */
typedef struct {
  int *ce;                                                   /* the edge from corner k to the next one */
  int *cf;                                                   /* the face of a corner */
  int *eo, *ec;                                              /* corners whose side is edge e: ec[eo[e] .. eo[e + 1]] */
  int *vo, *vc;                                              /* corners at a vertex */
  int *wo, *we;                                              /* edges at a vertex */
} Adj;
static void bucket(int n, int m, const int *key, int **at, int **out) {      /* indices 0..m-1 by their key */
  int *o = xalloc(sizeof(int) * (size_t)(n + 2)), *l = xalloc(sizeof(int) * (size_t)(m + 1));
  FOR(i, m) o[key[i] + 1]++;
  FOR(i, n) o[i + 1] += o[i];
  FOR(i, m) l[o[key[i]]++] = i;
  memmove(o + 1, o, sizeof(int) * (size_t)n);
  o[0] = 0;
  *at = o, *out = l;
}
static Adj adj_make(const PMesh *m) {
  Adj a;
  EHash h = pm_hash(m);
  int *key = xalloc(sizeof(int) * (size_t)(m->ne * 2 + 1)), k;
  a.ce = xalloc(sizeof(int) * (size_t)(m->nc + 1));
  a.cf = xalloc(sizeof(int) * (size_t)(m->nc + 1));
  FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
    a.cf[k] = f;
    a.ce[k] = MAX(eh_get(&h, m->e, m->c[k], m->c[NEXTC(m, f, k)]), 0);
  }
  bucket(m->ne, m->nc, a.ce, &a.eo, &a.ec);
  bucket(m->nv, m->nc, m->c, &a.vo, &a.vc);
  FOR(i, m->ne) key[i * 2] = m->e[i].a, key[i * 2 + 1] = m->e[i].b;
  bucket(m->nv, m->ne * 2, key, &a.wo, &a.we);
  FOR(i, m->ne * 2) a.we[i] /= 2;
  free(key);
  free(h.h);
  return a;
}
static void adj_free(Adj *a) {
  free(a->ce), free(a->cf), free(a->eo), free(a->ec), free(a->vo), free(a->vc), free(a->wo), free(a->we);
}
#define EN_(a, e) ((a)->eo[(e) + 1] - (a)->eo[e])            /* faces at an edge */
static void uf_join(int *p, int a, int b) {
  a = uf_find(p, a), b = uf_find(p, b);
  if (a != b) p[MAX(a, b)] = MIN(a, b);
}
static int *uf_new(int n) {
  int *p = xalloc(sizeof(int) * (size_t)(n + 1));
  FOR(i, n) p[i] = i;
  return p;
}
/* normals for shading: smooth faces share them around a vertex, up to a sharp edge */
float *pm_shade(const PMesh *m) {
  float *o = xalloc(12 * (size_t)(m->nc + 1));
  int k, any = 0;
  V3 *fnn = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  FOR(f, m->nf) fnn[f] = pm_normal(m, f), any |= m->ff[f] & SMOOTH;
  if (!any) FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) SET3(o + k * 3, fnn[f]);
  else {
    Adj a = adj_make(m);
    int *u = uf_new(m->nc);
    V3 *n = xalloc(sizeof(V3) * (size_t)(m->nc + 1));
    FOR(e, m->ne) if (EN_(&a, e) == 2 && !(m->e[e].f & SHARP)) {
      int c1 = a.ec[a.eo[e]], c2 = a.ec[a.eo[e] + 1], f1 = a.cf[c1], f2 = a.cf[c2], d1 = NEXTC(m, f1, c1), d2 = NEXTC(m, f2, c2);
      if (!(m->ff[f1] & m->ff[f2] & SMOOTH)) continue;
      if (m->c[c1] == m->c[c2]) uf_join(u, c1, c2), uf_join(u, d1, d2);
      else uf_join(u, c1, d2), uf_join(u, d1, c2);
    }
    FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      int r = uf_find(u, k);
      n[r] = vmad(n[r], fnn[f], corner_angle(m, f, k));
    }
    FOR(i, m->nc) SET3(o + i * 3, vnorm(n[uf_find(u, i)]));
    free(n);
    free(u);
    adj_free(&a);
  }
  free(fnn);
  return o;
}
int pm_tris(const PMesh *m, int (**out)[4]) {
  int (*t)[4] = xalloc(sizeof *t * (size_t)(m->nc + 1)), n = 0, k;
  FOR(f, m->nf) {
    int s = m->fo[f], l = FN(m, f);
    if (l < 3) continue;
    if (l == 3) {
      t[n][0] = s, t[n][1] = s + 1, t[n][2] = s + 2, t[n++][3] = f;
      continue;
    }
    if (l == 4) {                                            /* the diagonal that keeps both halves upright, else the shorter one */
      V3 p[4], a = pm_area(m, f);
      int d;
      FOR(i, 4) p[i] = m->v[m->c[s + i]];
      d = vdot(vcross(vsub(p[1], p[0]), vsub(p[2], p[0])), a) > 0 && vdot(vcross(vsub(p[2], p[0]), vsub(p[3], p[0])), a) > 0;
      if (d && vdist(p[0], p[2]) > vdist(p[1], p[3]) * 1.0001 && vdot(vcross(vsub(p[1], p[0]), vsub(p[3], p[0])), a) > 0 && vdot(vcross(vsub(p[2], p[1]), vsub(p[3], p[1])), a) > 0) d = 0;
      t[n][0] = s, t[n][1] = s + 1, t[n][2] = s + (d ? 2 : 3), t[n++][3] = f;
      t[n][0] = s + (d ? 0 : 1), t[n][1] = s + 2, t[n][2] = s + 3, t[n++][3] = f;
      continue;
    }
    {
      Frame fr = frame_of(m->v[m->c[s]], pm_normal(m, f));
      V2 *p = xalloc(sizeof *p * (size_t)l);
      int (*q)[3] = NULL, nq;
      FOR(i, l) p[i] = fr_uv(&fr, m->v[m->c[s + i]]);
      nq = triangulate(p, &l, 1, &q);
      if (nq == l - 2) FOR(i, nq) {
          FOR(j, 3) t[n][j] = s + q[i][j];
          t[n++][3] = f;
        }
      else for (k = 1; k + 1 < l; k++) t[n][0] = s, t[n][1] = s + k, t[n][2] = s + k + 1, t[n++][3] = f;
      free(q);
      free(p);
    }
  }
  *out = t;
  return n;
}
int pm_bounds(const PMesh *m, V3 *lo, V3 *hi) {
  *lo = v3(1e300, 1e300, 1e300), *hi = vmul(*lo, -1);
  FOR(i, m->nv) FOR(k, 3) {
    double x = comp(m->v[i], k);
    *compp(lo, k) = fmin(comp(*lo, k), x), *compp(hi, k) = fmax(comp(*hi, k), x);
  }
  if (!m->nv) *lo = *hi = v3(0, 0, 0);
  return m->nv > 0;
}
/* selection: one kind leads, the others follow */
void pm_flush(PMesh *m, int mode) {
  int k;
  if (mode == 2) {
    EHash h = pm_hash(m);
    FOR(i, m->nv) m->vf[i] &= ~SEL;
    FOR(i, m->ne) m->e[i].f &= ~SEL;
    FOR(f, m->nf) if (m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      int e = eh_get(&h, m->e, m->c[k], m->c[NEXTC(m, f, k)]);
      m->vf[m->c[k]] |= SEL;
      if (e >= 0) m->e[e].f |= SEL;
    }
    free(h.h);
    return;
  }
  if (mode == 1) {
    FOR(i, m->nv) m->vf[i] &= ~SEL;
    FOR(i, m->ne) if (m->e[i].f & SEL) m->vf[m->e[i].a] |= SEL, m->vf[m->e[i].b] |= SEL;
  }
  else FOR(i, m->ne) m->e[i].f = (unsigned char)((m->e[i].f & ~SEL) | (m->vf[m->e[i].a] & m->vf[m->e[i].b] & SEL));
  if (mode == 1) {
    EHash h = pm_hash(m);
    FOR(f, m->nf) {
      int all = SEL;
      for (k = m->fo[f]; k < m->fo[f + 1] && all; k++) {
        int e = eh_get(&h, m->e, m->c[k], m->c[NEXTC(m, f, k)]);
        if (e >= 0) all &= m->e[e].f;
      }
      m->ff[f] = (unsigned char)((m->ff[f] & ~SEL) | all);
    }
    free(h.h);
  }
  else FOR(f, m->nf) {
    int all = SEL;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) all &= m->vf[m->c[k]];
    m->ff[f] = (unsigned char)((m->ff[f] & ~SEL) | all);
  }
}
static void pm_sel_all(PMesh *m, int on) {
  FOR(i, m->nv) m->vf[i] = (unsigned char)(on ? m->vf[i] | SEL : m->vf[i] & ~SEL);
  FOR(i, m->ne) m->e[i].f = (unsigned char)(on ? m->e[i].f | SEL : m->e[i].f & ~SEL);
  FOR(i, m->nf) m->ff[i] = (unsigned char)(on ? m->ff[i] | SEL : m->ff[i] & ~SEL);
}
/* vertices moved onto others: map holds the new number of each; -1 takes it away with its faces.
   Faces that lose their area go, equal ones are kept once. */
static void pm_remap(PMesh *m, const int *map, int nv, const V3 *pos) {
  PMesh *o = pm_like(m);
  int k, *t = xalloc(sizeof(int) * (size_t)(m->nc + 1)), *src = xalloc(sizeof(int) * (size_t)(m->nc + 1));
  unsigned char *fl = xalloc((size_t)nv + 1);
  uint64_t *seen;
  size_t cap = 64;
  while (cap < (size_t)m->nf * 2 + 2) cap *= 2;
  seen = xalloc(8 * cap);
  FOR(i, m->nv) if (map[i] >= 0) fl[map[i]] |= m->vf[i];
  FOR(i, nv) pm_vert(o, pos[i], fl[i]);
  FOR(f, m->nf) {
    int n = 0, bad = 0, nf;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      int v = map[m->c[k]];
      if (v < 0) bad = 1;
      else if (!n || t[n - 1] != v) t[n] = v, src[n++] = k;
    }
    while (n > 1 && t[n - 1] == t[0]) n--;
    for (int again = 1; again && n > 2 && !bad;) {           /* spikes: a b a */
      again = 0;
      FOR(i, n) if (t[i] == t[(i + 2) % n]) {
        int x = (i + 1) % n, y = (i + 2) % n, w = 0;
        FOR(j, n) if (j != x && j != y) t[w] = t[j], src[w++] = src[j];
        n = w;
        again = 1;
        break;
      }
    }
    if (bad || n < 3) continue;
    if (n < 64) {                                            /* a vertex twice in a small face: leave it out */
      FOR(i, n) FOR(j, i) if (t[i] == t[j]) bad = 1;
      if (bad) continue;
    }
    {
      uint64_t s = 0, x = 0;
      size_t i;
      FOR(j, n) s += (uint64_t)t[j] * 0x9E3779B97F4A7C15ull, x ^= ((uint64_t)t[j] + 77) * 0xC2B2AE3D27D4EB4Full;
      s ^= x * 31 + (uint64_t)n;
      if (!s) s = 1;
      for (i = s & (cap - 1); seen[i] && seen[i] != s; i = (i + 1) & (cap - 1));
      if (seen[i]) continue;
      seen[i] = s;
    }
    nf = pm_face(o, n, t, m->fm[f], m->ff[f]);
    FOR(i, n) pm_corner(o, o->fo[nf] + i, m, src[i], -1, 0);
  }
  FOR(i, m->ne) if (m->e[i].f & LOOSE && map[m->e[i].a] >= 0 && map[m->e[i].b] >= 0) pm_eadd(o, map[m->e[i].a], map[m->e[i].b], m->e[i].f, m->e[i].crease);
  pm_link(o, m, map);
  pm_take(m, o);
  free(t), free(src), free(fl), free(seen);
}
/* what is marked goes: kill holds 1 for each face to remove; lone keeps vertices and edges that lose their faces */
static void pm_cut(PMesh *m, const unsigned char *killv, const unsigned char *kille, const unsigned char *killf, int lone) {
  PMesh *o = pm_like(m);
  int *map = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *use = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *had = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *t = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k;
  unsigned char *kf = xalloc((size_t)m->nf + 1);
  Adj a = adj_make(m);
  FOR(f, m->nf) {
    kf[f] = killf && killf[f];
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      had[m->c[k]] = 1;
      if ((killv && killv[m->c[k]]) || (kille && kille[a.ce[k]])) kf[f] = 1;
    }
  }
  FOR(f, m->nf) if (!kf[f]) for (k = m->fo[f]; k < m->fo[f + 1]; k++) use[m->c[k]] = 1;
  FOR(e, m->ne) {
    int left = 0;
    for (k = a.eo[e]; k < a.eo[e + 1]; k++) left |= !kf[a.cf[a.ec[k]]];
    if (left || (kille && kille[e]) || (killv && (killv[m->e[e].a] || killv[m->e[e].b])) || (!lone && EN_(&a, e))) continue;
    use[m->e[e].a] = use[m->e[e].b] = 1;
    t[0] = 0;
    had[m->e[e].a] |= 2, had[m->e[e].b] |= 2;
  }
  FOR(i, m->nv) map[i] = (killv && killv[i]) || (!use[i] && !lone && (had[i] || a.wo[i + 1] > a.wo[i])) ? -1 : pm_vert(o, m->v[i], m->vf[i]);
  FOR(f, m->nf) if (!kf[f]) {
    int n = 0, nf;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) t[n++] = map[m->c[k]];
    nf = pm_face(o, n, t, m->fm[f], m->ff[f]);
    FOR(i, n) pm_corner(o, o->fo[nf] + i, m, m->fo[f] + i, -1, 0);
  }
  FOR(e, m->ne) {
    int left = 0, x = map[m->e[e].a], y = map[m->e[e].b];
    for (k = a.eo[e]; k < a.eo[e + 1]; k++) left |= !kf[a.cf[a.ec[k]]];
    if (left || x < 0 || y < 0 || (kille && kille[e]) || (!lone && EN_(&a, e))) continue;
    pm_eadd(o, x, y, m->e[e].f, m->e[e].crease);
  }
  pm_link(o, m, map);
  pm_take(m, o);
  adj_free(&a);
  free(map), free(use), free(had), free(t), free(kf);
}
/* vertices nearer than d become one; only selected ones when sel is set */
static int pm_weld(PMesh *m, double d, int sel) {
  int *map = xalloc(sizeof(int) * (size_t)(m->nv + 1)), nv = 0, gone = 0, *head, *next = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  V3 *pos = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  size_t cap = 64;
  double g = fmax(d, 1e-12) * 1.01;
  while (cap < (size_t)m->nv * 2) cap *= 2;
  head = xalloc(sizeof(int) * cap);
#define HC(x, y, z) ((size_t)(((uint64_t)(int64_t)(x) * 73856093u ^ (uint64_t)(int64_t)(y) * 19349663u ^ (uint64_t)(int64_t)(z) * 83492791u) & (cap - 1)))
  FOR(i, m->nv) {
    V3 p = m->v[i];
    double x = CLAMP(floor(p.x / g), -9e15, 9e15), y = CLAMP(floor(p.y / g), -9e15, 9e15), z = CLAMP(floor(p.z / g), -9e15, 9e15);
    int hit = -1;
    map[i] = -1;
    if (!sel || m->vf[i] & SEL) for (int k = 0; k < 27 && hit < 0; k++) for (int j = head[HC(x + k % 3 - 1, y + k / 3 % 3 - 1, z + k / 9 - 1)]; j; j = next[j]) if (vdist(pos[j - 1], p) <= d) {
            hit = j - 1;
            break;
          }
    if (hit >= 0) {
      map[i] = hit;
      gone++;
      continue;
    }
    pos[nv] = p;
    map[i] = nv++;
    if (!sel || m->vf[i] & SEL) {
      size_t c = HC(x, y, z);
      next[nv] = head[c];
      head[c] = nv;
    }
  }
#undef HC
  if (gone) pm_remap(m, map, nv, pos);
  free(map), free(pos), free(head), free(next);
  return gone;
}
/* everything of b at the end of m, moved by x */
static void pm_append(PMesh *m, const PMesh *b, const Mat *x, const int *mats) {
  int v0 = m->nv, *t = xalloc(sizeof(int) * (size_t)(b->nc + 1)), turn = 0;
  if (x) {
    V3 a = mat_dir(x, v3(1, 0, 0)), c = mat_dir(x, v3(0, 1, 0)), d = mat_dir(x, v3(0, 0, 1));
    turn = vdot(vcross(a, c), d) < 0;
  }
  if (b->uv) pm_uv_on(m);
  if (b->col) pm_col_on(m);
  FOR(i, b->nv) pm_vert(m, x ? mat_pt(x, b->v[i]) : b->v[i], b->vf[i]);
  FOR(f, b->nf) {
    int n = FN(b, f), nf;
    FOR(i, n) t[i] = v0 + b->c[b->fo[f] + (turn ? n - 1 - i : i)];
    nf = pm_face(m, n, t, mats ? mats[b->fm[f]] : b->fm[f], b->ff[f]);
    FOR(i, n) pm_corner(m, m->fo[nf] + i, b, b->fo[f] + (turn ? n - 1 - i : i), -1, 0);
  }
  FOR(i, b->ne) pm_eadd(m, b->e[i].a + v0, b->e[i].b + v0, b->e[i].f, b->e[i].crease);
  free(t);
}
static void pm_xform(PMesh *m, const Mat *x) {
  PMesh *o = pm_new();
  pm_append(o, m, x, NULL);
  pm_link(o, NULL, NULL);
  pm_take(m, o);
}
/* solids of the CAD engine: tolerances there are made for millimetres, so small things are made larger for it */
Mesh *pm_solid(const PMesh *m, const Mat *at) {
  int (*t)[4], n = pm_tris(m, &t), g = -1, flat = 0;
  Mesh *s = xalloc(sizeof *s);
  s->ref = 1;
  s->nv = m->nv, s->nt = n, s->ns = m->nf;
  s->v = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  s->t = xalloc(sizeof(Tri) * (size_t)(n + 1));
  s->s = xalloc(sizeof(Surf) * (size_t)(m->nf + 1));
  FOR(i, m->nv) s->v[i] = at ? mat_pt(at, m->v[i]) : m->v[i];
  FOR(i, n) {                                                /* the triangles of a flat face are one piece, others stand alone */
    int f = t[i][3];
    FOR(k, 3) s->t[i].v[k] = m->c[t[i][k]];
    s->t[i].s = f;
    if (!i || t[i - 1][3] != f) {
      V3 q = pm_normal(m, f), p = m->v[m->c[m->fo[f]]];
      double big = 0, off = 0;
      for (int k = m->fo[f]; k < m->fo[f + 1]; k++) off = fmax(off, fabs(vdot(q, vsub(m->v[m->c[k]], p)))), big = fmax(big, vdist(m->v[m->c[k]], p));
      flat = off <= big * 1e-9;
      g++;
    }
    else if (!flat) g++;
    s->t[i].g = g;
  }
  FOR(f, m->nf) {
    s->s[f].kind = SF_FREE;
    s->s[f].feat = (uint32_t)f + 1;
    s->s[f].sub = m->fm[f] * 2 + !!(m->ff[f] & SMOOTH);
  }
  s->lo = v3(1e300, 1e300, 1e300), s->hi = vmul(s->lo, -1);
  FOR(i, s->nv) {
    V3 p = s->v[i];
    s->lo = v3(fmin(s->lo.x, p.x), fmin(s->lo.y, p.y), fmin(s->lo.z, p.z)), s->hi = v3(fmax(s->hi.x, p.x), fmax(s->hi.y, p.y), fmax(s->hi.z, p.z));
  }
  free(t);
  return s;
}
/* triangles of the same surface that lie flat are joined to polygons again */
static void pm_undo_tris(PMesh *m, const int *tag, double flat);
PMesh *pm_from_solid(Mesh *s, int quads) {
  PMesh *m = pm_new();
  int *tag = xalloc(sizeof(int) * (size_t)(s->nt + 1));
  FOR(i, s->nv) pm_vert(m, s->v[i], 0);
  FOR(i, s->nt) {
    const Surf *q = &s->s[s->t[i].s];
    if (s->t[i].v[0] == s->t[i].v[1] || s->t[i].v[1] == s->t[i].v[2] || s->t[i].v[0] == s->t[i].v[2]) continue;
    tag[m->nf] = (int)q->feat * 1000 + s->t[i].s % 1000;
    pm_face(m, 3, s->t[i].v, quads == 2 ? q->sub >> 1 : 0, quads == 2 && q->sub & 1 ? SMOOTH : 0);
  }
  pm_link(m, NULL, NULL);
  if (quads) pm_undo_tris(m, tag, .9999);
  free(tag);
  return m;
}

/* ── joining and taking apart ──────────────────────────────────────── */
/* faces with a marked edge between them become one, where that leaves a single outline */
static void pm_fuse(PMesh *m, const unsigned char *mark) {
  Adj a = adj_make(m);
  int *u = uf_new(m->nf), *cnt, *gat, *gf, *at = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *ep = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *t = xalloc(sizeof(int) * (size_t)(m->nc + 1)), *src = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k;
  PMesh *o = pm_like(m);
  FOR(e, m->ne) if (mark[e] && EN_(&a, e) == 2) uf_join(u, a.cf[a.ec[a.eo[e]]], a.cf[a.ec[a.eo[e] + 1]]);
  FOR(f, m->nf) u[f] = uf_find(u, f);
  bucket(m->nf, m->nf, u, &gat, &gf);
  cnt = u;
  FOR(i, m->nv) pm_vert(o, m->v[i], m->vf[i]);
  FOR(g, m->nf) {
    int n = gat[g + 1] - gat[g], nb = 0, first = -1, ok = 1, w = 0, c, f0;
    if (!n) continue;
    f0 = gf[gat[g]];
    if (n > 1) {
      FOR(i, n) {
        int f = gf[gat[g] + i];
        for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
          int e = a.ce[k];
          if (EN_(&a, e) == 2 && cnt[a.cf[a.ec[a.eo[e]]]] == cnt[a.cf[a.ec[a.eo[e] + 1]]]) continue;
          if (ep[m->c[k]] == g + 1) ok = 0;
          ep[m->c[k]] = g + 1;
          at[m->c[k]] = k;
          nb++;
          first = k;
        }
      }
      if (ok && first >= 0) for (c = first; w <= nb;) {
          int f = a.cf[c], v = m->c[NEXTC(m, f, c)];
          src[w] = c, t[w++] = m->c[c];
          if (ep[v] != g + 1) {
            ok = 0;
            break;
          }
          if ((c = at[v]) == first) break;
        }
      if (first < 0 || w != nb || w < 3) ok = 0;
    }
    else for (k = m->fo[f0]; k < m->fo[f0 + 1]; k++) src[w] = k, t[w++] = m->c[k];
    if (ok) {
      int nf = pm_face(o, w, t, m->fm[f0], m->ff[f0]);
      FOR(i, w) pm_corner(o, o->fo[nf] + i, m, src[i], -1, 0);
    }
    else FOR(i, n) {
      int f = gf[gat[g] + i], l = FN(m, f), nf = pm_face(o, l, m->c + m->fo[f], m->fm[f], m->ff[f]);
      FOR(j, l) pm_corner(o, o->fo[nf] + j, m, m->fo[f] + j, -1, 0);
    }
  }
  FOR(e, m->ne) if (m->e[e].f & LOOSE) pm_eadd(o, m->e[e].a, m->e[e].b, m->e[e].f, m->e[e].crease);
  pm_link(o, m, NULL);
  adj_free(&a);
  free(u), free(gat), free(gf), free(at), free(ep), free(t), free(src);
  pm_take(m, o);
}
/* vertices without any edge go when they had one before; marked ones with two edges are taken out of their faces */
static void pm_tidy(PMesh *m, const unsigned char *lone, const unsigned char *two) {
  Adj a = adj_make(m);
  int *map = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *use = xalloc(sizeof(int) * (size_t)(m->nv + 1)), k;
  PMesh *o = pm_like(m);
  int *t = xalloc(sizeof(int) * (size_t)(m->nc + 1)), *src = xalloc(sizeof(int) * (size_t)(m->nc + 1));
  unsigned char *drop = xalloc((size_t)m->nv + 1);
  FOR(i, m->nv) drop[i] = two && two[i] && a.wo[i + 1] - a.wo[i] == 2;
  FOR(f, m->nf) {                                            /* a face has to keep three corners */
    int n = 0;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) n += !drop[m->c[k]];
    if (n < 3) for (k = m->fo[f]; k < m->fo[f + 1]; k++) drop[m->c[k]] = 0;
  }
  FOR(i, m->nv) map[i] = drop[i] || (lone && lone[i] && a.wo[i + 1] == a.wo[i]) ? -1 : pm_vert(o, m->v[i], m->vf[i]);
  FOR(f, m->nf) {
    int n = 0, nf;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) if (map[m->c[k]] >= 0) src[n] = k, t[n++] = map[m->c[k]];
    if (n < 3) continue;
    nf = pm_face(o, n, t, m->fm[f], m->ff[f]);
    FOR(i, n) pm_corner(o, o->fo[nf] + i, m, src[i], -1, 0);
  }
  FOR(e, m->ne) if (m->e[e].f & LOOSE && map[m->e[e].a] >= 0 && map[m->e[e].b] >= 0) pm_eadd(o, map[m->e[e].a], map[m->e[e].b], m->e[e].f, m->e[e].crease);
  pm_link(o, m, map);
  adj_free(&a);
  free(map), free(use), free(t), free(src), free(drop);
  pm_take(m, o);
}
static void pm_undo_tris(PMesh *m, const int *tag, double flat) {
  Adj a = adj_make(m);
  unsigned char *mk = xalloc((size_t)m->ne + 1);
  FOR(e, m->ne) if (EN_(&a, e) == 2) {
    int f = a.cf[a.ec[a.eo[e]]], g = a.cf[a.ec[a.eo[e] + 1]];
    mk[e] = tag[f] == tag[g] && vdot(pm_normal(m, f), pm_normal(m, g)) > flat;
  }
  adj_free(&a);
  pm_fuse(m, mk);
  free(mk);
  mk = xalloc((size_t)m->nv + 1);                            /* points the triangles needed inside a flat piece or on a straight side */
  a = adj_make(m);
  FOR(i, m->nv) if (a.wo[i + 1] - a.wo[i] == 2) {
    const Ed *p = &m->e[a.we[a.wo[i]]], *q = &m->e[a.we[a.wo[i] + 1]];
    V3 x = m->v[p->a == i ? p->b : p->a], y = m->v[q->a == i ? q->b : q->a];
    mk[i] = vdot(vnorm(vsub(m->v[i], x)), vnorm(vsub(y, m->v[i]))) > .9999999;
  }
  adj_free(&a);
  pm_tidy(m, NULL, mk);
  free(mk);
}
static void pm_triangulate(PMesh *m, int sel, int most) {    /* faces with more corners than most */
  int (*t)[4], n = pm_tris(m, &t);
  PMesh *o = pm_like(m);
  unsigned char *done = xalloc((size_t)m->nf + 1);
  FOR(i, m->nv) pm_vert(o, m->v[i], m->vf[i]);
  FOR(i, n) {
    int f = t[i][3], v[3], nf;
    if ((sel && !(m->ff[f] & SEL)) || FN(m, f) <= most) {
      if (!done[f]) {
        nf = pm_face(o, FN(m, f), m->c + m->fo[f], m->fm[f], m->ff[f]);
        FOR(j, FN(m, f)) pm_corner(o, o->fo[nf] + j, m, m->fo[f] + j, -1, 0);
      }
      done[f] = 1;
      continue;
    }
    FOR(k, 3) v[k] = m->c[t[i][k]];
    nf = pm_face(o, 3, v, m->fm[f], m->ff[f]);
    FOR(k, 3) pm_corner(o, o->fo[nf] + k, m, t[i][k], -1, 0);
  }
  FOR(e, m->ne) if (m->e[e].f & LOOSE) pm_eadd(o, m->e[e].a, m->e[e].b, m->e[e].f, m->e[e].crease);
  pm_link(o, m, NULL);
  pm_take(m, o);
  free(t), free(done);
}
typedef struct { double q; int e; } QE;
static int cmp_qe(const void *a, const void *b) {
  double x = ((const QE *)a)->q, y = ((const QE *)b)->q;
  return x < y ? -1 : x > y ? 1 : ((const QE *)a)->e - ((const QE *)b)->e;
}
static void pm_quads(PMesh *m, int sel, double lim) {        /* pairs of triangles, the squarest first */
  Adj a = adj_make(m);
  QE *q = NULL;
  int n = 0;
  unsigned char *mk = xalloc((size_t)m->ne + 1), *used = xalloc((size_t)m->nf + 1);
  FOR(e, m->ne) if (EN_(&a, e) == 2 && !(m->e[e].f & (SHARP | SEAM))) {
    int c1 = a.ec[a.eo[e]], c2 = a.ec[a.eo[e] + 1], f = a.cf[c1], g = a.cf[c2];
    V3 p[4];
    double w = 0;
    if (FN(m, f) != 3 || FN(m, g) != 3 || m->fm[f] != m->fm[g] || (sel && !(m->ff[f] & m->ff[g] & SEL))) continue;
    if (vdot(pm_normal(m, f), pm_normal(m, g)) < cos(lim)) continue;
    p[0] = m->v[m->c[c1]], p[1] = m->v[m->c[PREVC(m, g, c2)]], p[2] = m->v[m->c[NEXTC(m, f, c1)]], p[3] = m->v[m->c[PREVC(m, f, c1)]];
    FOR(i, 4) w += fabs(vdot(vnorm(vsub(p[(i + 1) & 3], p[i])), vnorm(vsub(p[(i + 3) & 3], p[i]))));
    PUSH(q, n, (QE) { w, e });
  }
  qsort(q, (size_t)n, sizeof *q, cmp_qe);
  FOR(i, n) {
    int e = q[i].e, f = a.cf[a.ec[a.eo[e]]], g = a.cf[a.ec[a.eo[e] + 1]];
    if (used[f] || used[g] || q[i].q > 2.2) continue;
    used[f] = used[g] = mk[e] = 1;
  }
  adj_free(&a);
  pm_fuse(m, mk);
  free(mk), free(used), free(q);
}
/* all faces of a connected piece turned the same way; closed ones outwards */
static void pm_flip(PMesh *m, const unsigned char *which) {
  FOR(f, m->nf) if (!which || which[f]) {
    int i = m->fo[f], k = m->fo[f + 1] - 1;
    for (; i < k; i++, k--) {
      int t = m->c[i];
      m->c[i] = m->c[k], m->c[k] = t;
      if (m->uv) {
        V2 u = m->uv[i];
        m->uv[i] = m->uv[k], m->uv[k] = u;
      }
      if (m->col) FOR(j, 4) {
          float c = m->col[i * 4 + j];
          m->col[i * 4 + j] = m->col[k * 4 + j], m->col[k * 4 + j] = c;
        }
    }
  }
  m->gen = stamp();
}
static void pm_outward(PMesh *m, int sel) {
  Adj a = adj_make(m);
  int *q = xalloc(sizeof(int) * (size_t)(m->nf + 1)), k;
  signed char *side = xalloc((size_t)m->nf + 1);
  unsigned char *turn = xalloc((size_t)m->nf + 1);
  FOR(s, m->nf) if (!side[s]) {
    int h = 0, n = 0, flip;
    double vol = 0;
    V3 mid = v3(0, 0, 0);
    side[s] = 1;
    q[n++] = s;
    while (h < n) {
      int f = q[h++];
      for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
        int e = a.ce[k];
        if (EN_(&a, e) != 2) continue;
        FOR(j, 2) {
          int c = a.ec[a.eo[e] + j], g = a.cf[c];
          if (g == f || side[g]) continue;
          side[g] = (signed char)(m->c[c] == m->c[k] ? -side[f] : side[f]);
          q[n++] = g;
        }
      }
    }
    FOR(i, n) mid = vmad(mid, pm_center(m, q[i]), 1. / n);
    FOR(i, n) vol += side[q[i]] * vdot(vsub(pm_center(m, q[i]), mid), pm_area(m, q[i]));
    flip = vol < 0;
    FOR(i, n) turn[q[i]] = (side[q[i]] < 0) != flip && (!sel || m->ff[q[i]] & SEL);
  }
  adj_free(&a);
  pm_flip(m, turn);
  free(q), free(side), free(turn);
}

/* ── shapes to start from ──────────────────────────────────────────── */
static void uv4(PMesh *m, int f, double u0, double v0, double u1, double v1) {
  int c = m->fo[f];
  if (!m->uv) return;
  m->uv[c] = v2(u0, v0), m->uv[c + 1] = v2(u1, v0), m->uv[c + 2] = v2(u1, v1), m->uv[c + 3] = v2(u0, v1);
}
static PMesh *prim_grid(int nx, int ny, double sx, double sy) {
  PMesh *m = pm_new();
  pm_uv_on(m);
  FOR(j, ny + 1) FOR(i, nx + 1) pm_vert(m, v3(sx * ((double)i / nx - .5), sy * ((double)j / ny - .5), 0), 0);
  FOR(j, ny) FOR(i, nx) {
    int a = j * (nx + 1) + i, v[4] = { a, a + 1, a + nx + 2, a + nx + 1 };
    uv4(m, pm_face(m, 4, v, 0, 0), (double)i / nx, (double)j / ny, (double)(i + 1) / nx, (double)(j + 1) / ny);
  }
  return m;
}
static PMesh *prim_cube(double s) {
  static const int f[6][4] = { {0,4,6,2}, {3,2,6,7}, {7,6,4,5}, {5,1,3,7}, {1,0,2,3}, {5,4,0,1} };
  static const double u[6][2] = { {.625,.5}, {.375,.5}, {.375,.25}, {.125,.5}, {.375,0}, {.375,.75} };
  PMesh *m = pm_new();
  pm_uv_on(m);
  FOR(i, 8) pm_vert(m, v3(i & 4 ? -s / 2 : s / 2, i & 2 ? -s / 2 : s / 2, i & 1 ? -s / 2 : s / 2), 0);
  FOR(i, 6) uv4(m, pm_face(m, 4, f[i], 0, 0), u[i][0], u[i][1], u[i][0] + .25, u[i][1] + .25);
  return m;
}
static PMesh *prim_cone(int n, double r1, double r2, double h, int cap) {      /* cap: 0 none, 1 a polygon, 2 triangles */
  PMesh *m = pm_new();
  int a[2] = { -1, -1 };
  pm_uv_on(m);
  FOR(k, 2) {
    double r = k ? r2 : r1, z = k ? h / 2 : -h / 2;
    a[k] = m->nv;
    if (r <= 0) pm_vert(m, v3(0, 0, z), 0);
    else FOR(i, n) pm_vert(m, v3(r * sin(2 * M_PI * i / n), r * cos(2 * M_PI * i / n), z), 0);
  }
  FOR(i, n) {
    int j = (i + 1) % n, v[4], f;
    double u0 = 1 - (double)i / n, u1 = 1 - (double)(i + 1) / n;
    if (r1 > 0 && r2 > 0) {
      v[0] = a[0] + j, v[1] = a[0] + i, v[2] = a[1] + i, v[3] = a[1] + j;
      uv4(m, pm_face(m, 4, v, 0, 0), u1, .5, u0, 1);
    }
    else if (r1 > 0 || r2 > 0) {
      if (r1 > 0) v[0] = a[0] + j, v[1] = a[0] + i, v[2] = a[1];
      else v[0] = a[0], v[1] = a[1] + i, v[2] = a[1] + j;
      f = pm_fc(m, 3, v, 0, 0);
      m->uv[f] = v2(u1, r1 > 0 ? .5 : 1), m->uv[f + 1] = v2(u0, r1 > 0 ? .5 : 1), m->uv[f + 2] = v2((u0 + u1) / 2, r1 > 0 ? 1 : .5);
    }
  }
  if (cap) FOR(k, 2) if ((k ? r2 : r1) > 0) {
        int *v = xalloc(sizeof(int) * (size_t)n), c = cap == 2 ? pm_vert(m, v3(0, 0, k ? h / 2 : -h / 2), 0) : -1;
        FOR(i, n) v[i] = a[k] + (k ? n - 1 - i : i);
        if (cap == 1) {
          int f = pm_fc(m, n, v, 0, 0);
          FOR(i, n) m->uv[f + i] = v2((k ? .25 : .75) + .24 * sin(2 * M_PI * (v[i] - a[k]) / n), .25 + .24 * cos(2 * M_PI * (v[i] - a[k]) / n));
        }
        else FOR(i, n) {
          int t[3] = { v[i], v[(i + 1) % n], c };
          pm_face(m, 3, t, 0, 0);
        }
        free(v);
      }
  return m;
}
static PMesh *prim_circle(int n, double r, int cap) {
  PMesh *m = pm_new();
  int *v = xalloc(sizeof(int) * (size_t)n);
  pm_uv_on(m);
  FOR(i, n) pm_vert(m, v3(-r * sin(2 * M_PI * i / n), r * cos(2 * M_PI * i / n), 0), 0), v[i] = i;
  if (cap == 1) {
    int f = pm_fc(m, n, v, 0, 0);
    FOR(i, n) m->uv[f + i] = v2(.5 - .5 * sin(2 * M_PI * i / n), .5 + .5 * cos(2 * M_PI * i / n));
  }
  else if (cap == 2) {
    int c = pm_vert(m, v3(0, 0, 0), 0);
    FOR(i, n) {
      int t[3] = { i, (i + 1) % n, c };
      pm_face(m, 3, t, 0, 0);
    }
  }
  else FOR(i, n) pm_eadd(m, i, (i + 1) % n, LOOSE, 0);
  free(v);
  return m;
}
static PMesh *prim_sphere(int seg, int ring, double r) {
  PMesh *m = pm_new();
  int top, bot;
  pm_uv_on(m);
  for (int j = 1; j < ring; j++) FOR(i, seg) {
    double t = M_PI * j / ring, p = 2 * M_PI * i / seg;
    pm_vert(m, v3(r * sin(t) * cos(p), r * sin(t) * sin(p), r * cos(t)), 0);
  }
  top = pm_vert(m, v3(0, 0, r), 0), bot = pm_vert(m, v3(0, 0, -r), 0);
  FOR(j, ring) FOR(i, seg) {
    int k = (i + 1) % seg, v[4], f;
    double u0 = (double)i / seg, u1 = (double)(i + 1) / seg, w0 = 1 - (double)j / ring, w1 = 1 - (double)(j + 1) / ring;
    if (j && j < ring - 1) {
      v[0] = j * seg + i, v[1] = j * seg + k, v[2] = (j - 1) * seg + k, v[3] = (j - 1) * seg + i;
      uv4(m, pm_face(m, 4, v, 0, 0), u0, w1, u1, w0);
      continue;
    }
    if (!j) v[0] = i, v[1] = k, v[2] = top;
    else v[0] = (j - 1) * seg + k, v[1] = (j - 1) * seg + i, v[2] = bot;
    f = pm_fc(m, 3, v, 0, 0);
    m->uv[f] = v2(j ? u1 : u0, j ? w0 : w1), m->uv[f + 1] = v2(j ? u0 : u1, j ? w0 : w1), m->uv[f + 2] = v2((u0 + u1) / 2, j ? 0 : 1);
  }
  return m;
}
static PMesh *prim_ico(int sub, double r) {
  static const int f[20][3] = { {0,1,2}, {1,0,5}, {0,2,3}, {0,3,4}, {0,4,5}, {1,5,10}, {2,1,6}, {3,2,7}, {4,3,8}, {5,4,9}, {1,10,6}, {2,6,7}, {3,7,8}, {4,8,9}, {5,9,10}, {6,10,11}, {7,6,11}, {8,7,11}, {9,8,11}, {10,9,11} };
  PMesh *m = pm_new();
  double z = 1 / sqrt(5), q = 2 / sqrt(5);
  int n = 1 << MAX(sub - 1, 0);
  pm_vert(m, v3(0, 0, -1), 0);
  FOR(i, 5) pm_vert(m, v3(q * cos(2 * M_PI * i / 5 + .62831853), -q * sin(2 * M_PI * i / 5 + .62831853), -z), 0);
  FOR(i, 5) pm_vert(m, v3(q * cos(2 * M_PI * i / 5), -q * sin(2 * M_PI * i / 5), z), 0);
  pm_vert(m, v3(0, 0, 1), 0);
  FOR(i, 20) pm_face(m, 3, f[i], 0, 0);
  if (n > 1) {
    PMesh *o = pm_new();
    FOR(k, 20) {
      V3 a = m->v[f[k][0]], b = m->v[f[k][1]], c = m->v[f[k][2]];
      int v0 = o->nv;
#define AT_(i, j) (v0 + (i) * (i + 1) / 2 + (j))
      FOR(i, n + 1) FOR(j, i + 1) pm_vert(o, vadd(a, vadd(vmul(vsub(b, a), (double)(i - j) / n), vmul(vsub(c, a), (double)j / n))), 0);
      FOR(i, n) FOR(j, i + 1) {
        int t[3] = { AT_(i, j), AT_((i + 1), j), AT_((i + 1), j + 1) }, w[3] = { AT_(i, j), AT_((i + 1), j + 1), AT_(i, j + 1) };
        pm_face(o, 3, t, 0, 0);
        if (j < i) pm_face(o, 3, w, 0, 0);
      }
#undef AT_
    }
    pm_link(o, NULL, NULL);
    pm_weld(o, 1e-6, 0);
    pm_take(m, o);
  }
  FOR(i, m->nv) m->v[i] = vmul(vnorm(m->v[i]), r);
  m->ne = 0;
  pm_link(m, NULL, NULL);
  {                                                          /* outwards, whatever the table says */
    unsigned char *t = xalloc((size_t)m->nf);
    FOR(i, m->nf) t[i] = vdot(pm_normal(m, i), pm_center(m, i)) < 0;
    pm_flip(m, t);
    free(t);
  }
  return m;
}
static PMesh *prim_torus(int seg, int ring, double R, double r) {
  PMesh *m = pm_new();
  pm_uv_on(m);
  FOR(i, seg) FOR(j, ring) {
    double p = 2 * M_PI * i / seg, t = 2 * M_PI * j / ring, d = R + r * cos(t);
    pm_vert(m, v3(d * cos(p), d * sin(p), r * sin(t)), 0);
  }
  FOR(i, seg) FOR(j, ring) {
    int a = (i + 1) % seg, b = (j + 1) % ring, v[4] = { i * ring + j, a * ring + j, a * ring + b, i * ring + b };
    uv4(m, pm_face(m, 4, v, 0, 0), (double)i / seg, (double)j / ring, (double)(i + 1) / seg, (double)(j + 1) / ring);
  }
  return m;
}
static PMesh *prim_monkey(void) {                            /* a head of our own: the scene that greets needs a face */
  static const double b[][7] = { {0,.05,.12,.72,.66,.74,0}, {0,-.28,-.32,.5,.5,.42,0}, {.86,.12,.2,.3,.09,.36,.35}, {-.86,.12,.2,.3,.09,.36,-.35}, {.27,-.5,.26,.19,.16,.2,0}, {-.27,-.5,.26,.19,.16,.2,0}, {0,-.74,-.1,.16,.12,.11,0} };
  PMesh *m = pm_new();
  FOR(i, COUNT(b)) {
    PMesh *s = prim_sphere(24, 12, 1);
    Mat x = mat_rot(v3(0, 0, 0), v3(0, 1, 0), b[i][6] / DEG);
    FOR(r, 3) FOR(c, 3) x.m[r][c] *= b[i][3 + c];
    FOR(r, 3) x.m[r][3] = b[i][r];
    pm_append(m, s, &x, NULL);
    pm_free(s);
  }
  return m;
}

/* ── growing: extrude, inset, subdivide ────────────────────────────── */
/* The selected faces move onto new vertices and stay joined to the rest by a band; without faces the selected
   edges, and without those the selected vertices, are drawn out.  The new part is what is selected afterwards. */
static int pm_extrude(PMesh *m) {
  int anyf = 0, anye = 0, *nv, k, nf0 = m->nf, ne0 = m->ne;
  Adj a;
  FOR(f, m->nf) anyf |= m->ff[f] & SEL;
  FOR(e, m->ne) anye |= m->e[e].f & SEL;
  if (!anyf && !anye) {
    int n = m->nv, any = 0;
    FOR(i, n) if (m->vf[i] & SEL) {
      int j = pm_vert(m, m->v[i], SEL);
      m->vf[i] &= ~SEL;
      pm_eadd(m, i, j, LOOSE, 0);
      any = 1;
    }
    m->gen = stamp();
    return any;
  }
  a = adj_make(m);
  nv = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  FOR(i, m->nv) nv[i] = -1;
  if (!anyf) {
    int n = m->nv;
    unsigned char *was = xalloc((size_t)n + 1);
    FOR(e, ne0) if (m->e[e].f & SEL) was[m->e[e].a] = was[m->e[e].b] = 1;
    FOR(i, n) {
      if (was[i]) nv[i] = pm_vert(m, m->v[i], SEL);
      m->vf[i] &= ~SEL;
    }
    free(was);
    FOR(e, ne0) if (m->e[e].f & SEL) {
      Ed q = m->e[e];
      int v[4] = { q.a, q.b, nv[q.b], nv[q.a] }, mat = 0, f;
      if (EN_(&a, e)) {                                      /* turned like the face beside it */
        int c = a.ec[a.eo[e]];
        mat = m->fm[a.cf[c]];
        if (m->c[c] == q.a) v[0] = q.b, v[1] = q.a, v[2] = nv[q.a], v[3] = nv[q.b];
      }
      f = pm_face(m, 4, v, mat, EN_(&a, e) ? m->ff[a.cf[a.ec[a.eo[e]]]] & SMOOTH : 0);
      uv4(m, f, 0, 0, 1, 1);
      m->e[e].f &= ~(SEL | LOOSE);
    }
  }
  else {
    unsigned char *in = xalloc((size_t)m->nv + 1), *rim = xalloc((size_t)m->ne + 1);
    int n = m->nv, bord = 0;
    FOR(e, m->ne) {                                          /* the outline of the selection */
      int s = 0;
      for (k = a.eo[e]; k < a.eo[e + 1]; k++) s += m->ff[a.cf[a.ec[k]]] & SEL;
      rim[e] = s && (s < EN_(&a, e) || s == 1);
      bord |= s && s < EN_(&a, e);
    }
    FOR(i, n) {                                              /* the old vertex stays where another face or a side needs it */
      int s = 0, o = 0;
      for (k = a.vo[i]; k < a.vo[i + 1]; k++) if (m->ff[a.cf[a.vc[k]]] & SEL) s++;
        else o++;
      for (k = a.wo[i]; k < a.wo[i + 1]; k++) if (rim[a.we[k]] || !EN_(&a, a.we[k])) o++;
      if (s && (o || !bord)) {
        nv[i] = pm_vert(m, m->v[i], SEL);
        m->vf[i] &= ~SEL;
      }
      else if (!s) m->vf[i] &= ~SEL;
    }
    FOR(e, ne0) if (rim[e]) for (k = a.eo[e]; k < a.eo[e + 1]; k++) if (m->ff[a.cf[a.ec[k]]] & SEL) {
            int c = a.ec[k], f = a.cf[c], x = m->c[c], y = m->c[NEXTC(m, f, c)], v[4] = { x, y, nv[y], nv[x] }, g = pm_face(m, 4, v, m->fm[f], m->ff[f] & SMOOTH);
            if (m->uv) {
              V2 p = m->uv[c], q = m->uv[NEXTC(m, f, c)];
              int o = m->fo[g];
              m->uv[o] = p, m->uv[o + 1] = q, m->uv[o + 2] = q, m->uv[o + 3] = p;
            }
          }
    if (!bord) {                                             /* a sheet on its own: what it leaves becomes the bottom */
      int *t = xalloc(sizeof(int) * (size_t)(m->nc + 1));
      FOR(f, nf0) if (m->ff[f] & SEL) {
        int l = FN(m, f), g;
        FOR(i, l) t[i] = m->c[m->fo[f] + l - 1 - i];
        g = pm_face(m, l, t, m->fm[f], m->ff[f] & SMOOTH);
        FOR(i, l) pm_corner(m, m->fo[g] + i, m, m->fo[f] + l - 1 - i, -1, 0);
      }
      free(t);
    }
    FOR(f, nf0) if (m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) if (nv[m->c[k]] >= 0) m->c[k] = nv[m->c[k]];
    FOR(e, ne0) {                                            /* marks go with the part that moves */
      Ed *q = &m->e[e];
      int s = 0;
      for (k = a.eo[e]; k < a.eo[e + 1]; k++) s |= m->ff[a.cf[a.ec[k]]] & SEL;
      q->f &= ~SEL;
      if (s) {
        if (nv[q->a] >= 0 && nv[q->b] >= 0 && !rim[e]) q->a = nv[q->a], q->b = nv[q->b];
        else if (!rim[e]) q->a = nv[q->a] >= 0 ? nv[q->a] : q->a, q->b = nv[q->b] >= 0 ? nv[q->b] : q->b;
      }
    }
    free(in), free(rim);
  }
  adj_free(&a);
  free(nv);
  {
    PMesh *o = pm_copy(m);
    FOR(e, o->ne) o->e[e].f &= ~SEL;
    k = 0;
    FOR(e, o->ne) if (o->e[e].f & LOOSE) o->e[k++] = o->e[e];
    o->ne = k;
    pm_link(o, m, NULL);
    pm_take(m, o);
  }
  pm_flush(m, anyf ? 2 : 0);
  return 1;
}
static int pm_extrude_each(PMesh *m) {
  int n = m->nf, k, any = 0, v[4];
  FOR(i, m->nv) m->vf[i] &= ~SEL;
  FOR(f, n) if (m->ff[f] & SEL) {
    int l = FN(m, f), v0 = m->nv;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) pm_vert(m, m->v[m->c[k]], SEL);
    FOR(i, l) {
      int j = (i + 1) % l;
      v[0] = m->c[m->fo[f] + i], v[1] = m->c[m->fo[f] + j], v[2] = v0 + j, v[3] = v0 + i;
      uv4(m, pm_face(m, 4, v, m->fm[f], m->ff[f] & SMOOTH), 0, 0, 1, 1);
    }
    FOR(i, l) m->c[m->fo[f] + i] = v0 + i;
    any = 1;
  }
  FOR(e, m->ne) m->e[e].f &= ~SEL;
  pm_link(m, NULL, NULL);
  {                                                          /* edges that are no longer a side of anything */
    unsigned char *kill = xalloc((size_t)m->ne + 1);
    PMesh *o = pm_copy(m);
    FOR(e, o->ne) kill[e] = 0;
    pm_take(m, o);
    free(kill);
  }
  pm_flush(m, 2);
  return any;
}
/* moves each vertex of the selected region inwards by t, after pm_extrude made the band */
static int pm_inset(PMesh *m, double t, double depth, int each, int even) {
  V3 *d, *fnn;
  Adj a;
  int k, any = 0;
  FOR(f, m->nf) any |= m->ff[f] & SEL;
  if (!any) return 0;
  if (each) pm_extrude_each(m);
  else pm_extrude(m);
  a = adj_make(m);
  d = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  fnn = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  FOR(f, m->nf) fnn[f] = pm_normal(m, f);
  FOR(i, m->nv) if (m->vf[i] & SEL) {
    /* the sides of the region at this vertex: each asks to be left by t, in the plane of its face */
    V3 g[8], nn = v3(0, 0, 0), q;
    int n = 0;
    for (k = a.vo[i]; k < a.vo[i + 1]; k++) {
      int c = a.vc[k], f = a.cf[c], e[2] = { a.ce[c], a.ce[PREVC(m, f, c)] };
      if (!(m->ff[f] & SEL)) continue;
      nn = vadd(nn, fnn[f]);
      FOR(j, 2) {
        int out = 0;
        for (int z = a.eo[e[j]]; z < a.eo[e[j] + 1]; z++) out |= !(m->ff[a.cf[a.ec[z]]] & SEL);
        if (!out || n > 7) continue;
        {
          V3 p = m->v[m->c[j ? PREVC(m, f, c) : c]], r = m->v[m->c[j ? c : NEXTC(m, f, c)]];
          g[n++] = vnorm(vcross(fnn[f], vsub(r, p)));
        }
      }
    }
    nn = vnorm(nn);
    if (n == 1) q = vmul(g[0], t);
    else if (n >= 2) {
      V3 s = v3(0, 0, 0);
      double lo = 1;
      FOR(j, n) s = vadd(s, g[j]);
      s = vnorm(s);
      FOR(j, n) lo = fmin(lo, vdot(s, g[j]));
      q = vmul(s, even && lo > .1 ? t / lo : t);
      if (n > 1 && vlen(s) < .5) q = vmul(g[0], t);
    }
    else q = v3(0, 0, 0);
    d[i] = vmad(q, nn, depth);
  }
  FOR(i, m->nv) m->v[i] = vadd(m->v[i], d[i]);
  adj_free(&a);
  free(d), free(fnn);
  m->gen = stamp();
  return 1;
}
/* cut[e]: how many new points on edge e; slide moves them (-1 .. 1); smooth bulges */
static void pm_split(PMesh *m, const int *cut, double slide, double smooth) {
  PMesh *o = pm_like(m);
  Adj a = adj_make(m);
  V3 *n = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  int *at = xalloc(sizeof(int) * (size_t)(m->ne + 1)), *t = NULL, *cs = NULL, ct = 0;
  pm_vnormals(m, n);
  FOR(i, m->nv) pm_vert(o, m->v[i], m->vf[i]);
#define BULGE(p, a_, n_, w) ((w) > 0 ? vmul(n_, vdot(vsub(a_, p), n_) * (w) * smooth) : v3(0, 0, 0))
  FOR(e, m->ne) {
    const Ed *q = &m->e[e];
    at[e] = o->nv;
    FOR(i, cut[e]) {
      double u = (i + 1.) / (cut[e] + 1), w = slide > 0 ? u + (1 - u) * slide : u * (1 + slide);
      V3 p = vmix(m->v[q->a], m->v[q->b], w);
      if (smooth != 0) p = vadd(p, vadd(BULGE(p, m->v[q->a], n[q->a], 1 - w), BULGE(p, m->v[q->b], n[q->b], w)));
      pm_vert(o, p, SEL);
    }
    if (cut[e] || q->f & LOOSE) {
      int was = q->a;
      FOR(i, cut[e]) {
        pm_eadd(o, was, at[e] + i, (q->f & ~LOOSE) | (EN_(&a, e) ? 0 : LOOSE), q->crease);
        was = at[e] + i;
      }
      pm_eadd(o, was, q->b, (q->f & ~LOOSE) | (EN_(&a, e) ? 0 : LOOSE), q->crease);
    }
  }
#define SIDE_(k, i) (m->e[a.ce[k]].a == m->c[k] ? at[a.ce[k]] + (i) : at[a.ce[k]] + cut[a.ce[k]] - 1 - (i))      /* i-th point on the side that starts at corner k */
  FOR(f, m->nf) {
    int s = m->fo[f], l = FN(m, f), c[4] = {0}, nf, tot = l, all = 1;
    FOR(i, l) {
      if (i < 4) c[i] = cut[a.ce[s + i]];
      tot += cut[a.ce[s + i]];
      if (cut[a.ce[s + i]] != cut[a.ce[s]]) all = 0;
    }
    if (tot > ct) t = xrealloc(t, sizeof(int) * (size_t)(ct = tot * 2)), cs = xrealloc(cs, sizeof(int) * (size_t)ct);
    if (l == 4 && (all || (c[0] == c[2] && !c[1] && !c[3]) || (c[1] == c[3] && !c[0] && !c[2])) && tot > l) {
      int nx = c[0] + 1, ny = c[1] + 1, *g = xalloc(sizeof(int) * (size_t)((nx + 1) * (ny + 1)));
#define G_(x, y) g[(y) * (nx + 1) + (x)]
      G_(0, 0) = m->c[s], G_(nx, 0) = m->c[s + 1], G_(nx, ny) = m->c[s + 2], G_(0, ny) = m->c[s + 3];
      for (int i = 1; i < nx; i++) G_(i, 0) = SIDE_(s, i - 1), G_(i, ny) = SIDE_(s + 2, nx - 1 - i);
      for (int i = 1; i < ny; i++) G_(nx, i) = SIDE_(s + 1, i - 1), G_(0, i) = SIDE_(s + 3, ny - 1 - i);
      for (int y = 1; y < ny; y++) for (int x = 1; x < nx; x++) {
          double u = (double)x / nx, v = (double)y / ny, w[4] = { (1 - u) * (1 - v), u * (1 - v), u * v, (1 - u) * v };
          V3 p = v3(0, 0, 0), z = v3(0, 0, 0);
          FOR(i, 4) p = vmad(p, m->v[m->c[s + i]], w[i]);
          if (smooth != 0) FOR(i, 4) z = vadd(z, BULGE(p, m->v[m->c[s + i]], n[m->c[s + i]], w[i]));
          G_(x, y) = pm_vert(o, vadd(p, z), SEL);
        }
      FOR(y, ny) FOR(x, nx) {
        int v[4] = { G_(x, y), G_(x + 1, y), G_(x + 1, y + 1), G_(x, y + 1) };
        nf = pm_face(o, 4, v, m->fm[f], m->ff[f]);
        FOR(i, 4) {
          double u = (double)(x + (i == 1 || i == 2)) / nx, w = (double)(y + (i > 1)) / ny;
          int k = o->fo[nf] + i;
          if (c[0] && !c[1] && slide != 0 && x + (i == 1 || i == 2) && x + (i == 1 || i == 2) < nx) u = CLAMP(u + (m->e[a.ce[s]].a == m->c[s] ? slide : -slide) * .5, 0, 1);
          if (m->uv) m->uv ? (o->uv[k] = v2((m->uv[s].x * (1 - u) + m->uv[s + 1].x * u) * (1 - w) + (m->uv[s + 3].x * (1 - u) + m->uv[s + 2].x * u) * w, (m->uv[s].y * (1 - u) + m->uv[s + 1].y * u) * (1 - w) + (m->uv[s + 3].y * (1 - u) + m->uv[s + 2].y * u) * w)) : v2(0, 0);
          if (m->col) FOR(j, 4) o->col[k * 4 + j] = (float)((m->col[s * 4 + j] * (1 - u) + m->col[(s + 1) * 4 + j] * u) * (1 - w) + (m->col[(s + 3) * 4 + j] * (1 - u) + m->col[(s + 2) * 4 + j] * u) * w);
        }
      }
#undef G_
      free(g);
      continue;
    }
    if (l == 3 && all && c[0]) {
      int N = c[0] + 1, *g = xalloc(sizeof(int) * (size_t)((N + 1) * (N + 2) / 2));
#define G_(i, j) g[(i) * ((i) + 1) / 2 + (j)]                /* row i from corner 0, j from side 0-1 towards 0-2 */
      G_(0, 0) = m->c[s], G_(N, 0) = m->c[s + 1], G_(N, N) = m->c[s + 2];
      for (int i = 1; i < N; i++) G_(i, 0) = SIDE_(s, i - 1), G_(N, i) = SIDE_(s + 1, i - 1), G_(i, i) = SIDE_(s + 2, N - 1 - i);
      for (int i = 2; i < N; i++) for (int j = 1; j < i; j++) {
          double w[3] = { 1 - (double)i / N, (double)(i - j) / N, (double)j / N };
          V3 p = v3(0, 0, 0), z = v3(0, 0, 0);
          FOR(k, 3) p = vmad(p, m->v[m->c[s + k]], w[k]);
          if (smooth != 0) FOR(k, 3) z = vadd(z, BULGE(p, m->v[m->c[s + k]], n[m->c[s + k]], w[k]));
          G_(i, j) = pm_vert(o, vadd(p, z), SEL);
        }
      FOR(i, N) FOR(j, i + 1) FOR(z, j < i ? 2 : 1) {
        int ij[3][2] = { {i, j}, {i + 1, z ? j + 1 : j}, {z ? i : i + 1, j + 1} }, v[3];
        FOR(k, 3) v[k] = G_(ij[k][0], ij[k][1]);
        nf = pm_face(o, 3, v, m->fm[f], m->ff[f]);
        FOR(k, 3) {
          double w[3] = { 1 - (double)ij[k][0] / N, (double)(ij[k][0] - ij[k][1]) / N, (double)ij[k][1] / N };
          int q = o->fo[nf] + k;
          if (m->uv) o->uv[q] = v2(m->uv[s].x * w[0] + m->uv[s + 1].x * w[1] + m->uv[s + 2].x * w[2], m->uv[s].y * w[0] + m->uv[s + 1].y * w[1] + m->uv[s + 2].y * w[2]);
          if (m->col) FOR(h, 4) o->col[q * 4 + h] = (float)(m->col[s * 4 + h] * w[0] + m->col[(s + 1) * 4 + h] * w[1] + m->col[(s + 2) * 4 + h] * w[2]);
        }
      }
#undef G_
      free(g);
      continue;
    }
    if (l > 4 && all && c[0] == 1) {                         /* a quad at every corner */
      V3 p = pm_center(m, f);
      int mid = pm_vert(o, p, SEL);
      FOR(i, l) {
        int h = (i + l - 1) % l, v[4] = { m->c[s + i], SIDE_(s + i, 0), mid, SIDE_(s + h, 0) };
        nf = pm_face(o, 4, v, m->fm[f], m->ff[f]);
        pm_corner(o, o->fo[nf], m, s + i, -1, 0);
        pm_corner(o, o->fo[nf] + 1, m, s + i, s + (i + 1) % l, .5);
        pm_corner(o, o->fo[nf] + 2, m, s, s + l / 2, .5);
        pm_corner(o, o->fo[nf] + 3, m, s + i, s + h, .5);
      }
      continue;
    }
    {                                                        /* the new points only sit on the outline; two on opposite or neighbouring sides are joined */
      int w = 0, one[2] = { -1, -1 }, no = 0;
      FOR(i, l) {
        int k = s + i, nn = cut[a.ce[k]];
        t[w] = m->c[k], cs[w++] = k;
        FOR(j, nn) {
          if (no < 2) one[no] = w;
          no++;
          t[w] = SIDE_(k, j), cs[w++] = -1 - k;
        }
      }
      if (no == 2 && l > 3 && one[1] - one[0] > 1 && one[0] + w - one[1] > 1) {
        int x = one[1] - one[0] + 1, y = w - x + 2, *q = xalloc(sizeof(int) * (size_t)(y + 1)), *qs = xalloc(sizeof(int) * (size_t)(y + 1));
        nf = pm_face(o, x, t + one[0], m->fm[f], m->ff[f]);
        FOR(i, x) if (cs[one[0] + i] >= 0) pm_corner(o, o->fo[nf] + i, m, cs[one[0] + i], -1, 0);
          else pm_corner(o, o->fo[nf] + i, m, -1 - cs[one[0] + i], NEXTC(m, f, -1 - cs[one[0] + i]), .5);
        FOR(i, y) q[i] = t[(one[1] + i) % w], qs[i] = cs[(one[1] + i) % w];
        nf = pm_face(o, y, q, m->fm[f], m->ff[f]);
        FOR(i, y) if (qs[i] >= 0) pm_corner(o, o->fo[nf] + i, m, qs[i], -1, 0);
          else pm_corner(o, o->fo[nf] + i, m, -1 - qs[i], NEXTC(m, f, -1 - qs[i]), .5);
        free(q), free(qs);
        continue;
      }
      nf = pm_face(o, w, t, m->fm[f], m->ff[f]);
      FOR(i, w) if (cs[i] >= 0) pm_corner(o, o->fo[nf] + i, m, cs[i], -1, 0);
        else pm_corner(o, o->fo[nf] + i, m, -1 - cs[i], NEXTC(m, f, -1 - cs[i]), .5);
    }
  }
#undef SIDE_
#undef BULGE
  pm_link(o, m, NULL);
  adj_free(&a);
  free(n), free(at), free(t), free(cs);
  pm_take(m, o);
}
/* edges across quads from e (what a loop cut goes through), or along the grid (an edge loop) */
static void pm_ring(PMesh *m, const Adj *a, int e, unsigned char *mk) {     /* turns the edges it finds the same way */
  FOR(dir, 2) {
    int c = e, f = -1;
    if (dir >= EN_(a, e)) break;
    f = a->cf[a->ec[a->eo[e] + dir]];
    mk[e] = 1;
    while (f >= 0 && FN(m, f) == 4) {
      int k = -1, n, g = -1;
      for (int q = m->fo[f]; q < m->fo[f + 1]; q++) if (a->ce[q] == c) k = q - m->fo[f];
      if (k < 0) break;
      n = a->ce[m->fo[f] + (k + 2) % 4];
      if (mk[n]) break;
      mk[n] = 1;
      {
        int same = m->e[c].a == m->c[m->fo[f] + k], x = m->c[m->fo[f] + (k + 2) % 4], y = m->c[m->fo[f] + (k + 3) % 4];
        m->e[n].a = same ? y : x, m->e[n].b = same ? x : y;
      }
      FOR(j, EN_(a, n)) if (a->cf[a->ec[a->eo[n] + j]] != f) g = a->cf[a->ec[a->eo[n] + j]];
      c = n, f = EN_(a, n) == 2 ? g : -1;
    }
  }
}
static void pm_loop(const PMesh *m, const Adj *a, int e, unsigned char *mk) {
  FOR(dir, 2) {
    int c = e, v = dir ? m->e[e].a : m->e[e].b, rim = EN_(a, e) < 2;
    mk[e] = 1;
    for (;;) {
      int next = -1, n = a->wo[v + 1] - a->wo[v];
      if (!rim && n != 4) break;
      FOR(i, n) {
        int q = a->we[a->wo[v] + i], share = 0;
        if (q == c) continue;
        if (rim) {
          if (EN_(a, q) < 2) next = q;
          continue;
        }
        FOR(x, EN_(a, q)) FOR(y, EN_(a, c)) share |= a->cf[a->ec[a->eo[q] + x]] == a->cf[a->ec[a->eo[c] + y]];
        if (!share) next = q;
      }
      if (next < 0 || mk[next]) break;
      mk[next] = 1;
      v = m->e[next].a == v ? m->e[next].b : m->e[next].a;
      c = next;
    }
  }
}

/* ── bevel ─────────────────────────────────────────────────────────── */
typedef struct {                                             /* one edge at a vertex, in order around it */
  int e, fa, ca;                                             /* fa: the face after it (towards the next edge) and its corner here */
  int bev, gapL, gapR;                                       /* points of the bevel on its sides */
  int *arc;                                                  /* seg + 1 vertices from the left point to the right one */
  V3 d;                                                      /* along the edge, away from the vertex */
  double len;
} Spoke;
static V3 arc_pt(V3 a, V3 b, V3 c, double t, double prof) {  /* from a to b; c: where both sides would meet */
  V3 u = vsub(a, c), v = vsub(b, c);
  double lu = vlen(u), lv = vlen(v), cs = lu > 0 && lv > 0 ? vdot(u, v) / (lu * lv) : 1;
  if (fabs(prof - .5) < 1e-6 && fabs(lu - lv) < 1e-4 * (lu + lv) && fabs(cs) < .9999) {      /* a true circle */
    V3 h = vnorm(vadd(u, v)), o;
    double half = acos(CLAMP(cs, -1, 1)) / 2, R = lu * tan(half), al = M_PI / 2 - half;
    V3 x = vnorm(vsub(b, a));
    o = vmad(c, h, lu / cos(half));
    al *= 2 * t - 1;
    return vadd(vmad(o, h, -R * cos(al)), vmul(x, R * sin(al)));
  }
  {
    double r = prof <= 0 ? 1e-3 : -log(2) / log(sqrt(CLAMP(prof, .01, .99))), w = t * M_PI / 2, s = 1 - pow(sin(w), 2 / r), q = 1 - pow(cos(w), 2 / r);
    if (prof >= .99) s = t < .5 ? 1 - 2 * t : 0, q = t > .5 ? 2 * t - 1 : 0;
    return vadd(c, vadd(vmul(u, s), vmul(v, q)));
  }
}
/* fills the outline ring (k sides of n steps each, first point of side i at ring[i * n]) with quads and a middle */
static void bev_patch(PMesh *o, const int *ring, int k, int n, int mat, int ff, V3 apex) {
  int *r = xdup(ring, sizeof(int) * (size_t)(k * n)), m = n, v[4], v0 = o->nv;
  V3 c = v3(0, 0, 0), ctr = v3(0, 0, 0);
  double R = 0;
  int ball = 0;
  if (n > 1) {                                               /* do all points lie on a ball? */
    double A[4][5] = {{0}};
    V3 z = o->v[ring[0]];
    FOR(i, k * n) {
      V3 p = vsub(o->v[ring[i]], z);
      double w[5] = { p.x, p.y, p.z, 1, vdot(p, p) / 2 };
      FOR(a, 4) FOR(b, 5) A[a][b] += w[a] * w[b];
    }
    ball = 1;
    FOR(i, 4) {
      int p = i;
      for (int j = i + 1; j < 4; j++) if (fabs(A[j][i]) > fabs(A[p][i])) p = j;
      if (fabs(A[p][i]) < 1e-14) {
        ball = 0;
        break;
      }
      FOR(b, 5) {
        double t = A[i][b];
        A[i][b] = A[p][b], A[p][b] = t;
      }
      FOR(j, 4) if (j != i) {
        double f = A[j][i] / A[i][i];
        for (int b = i; b < 5; b++) A[j][b] -= f * A[i][b];
      }
    }
    if (ball) {
      double worst = 0;
      ctr = vadd(z, v3(A[0][4] / A[0][0], A[1][4] / A[1][1], A[2][4] / A[2][2]));
      FOR(i, k * n) R += vdist(ctr, o->v[ring[i]]) / (k * n);
      FOR(i, k * n) worst = fmax(worst, fabs(vdist(ctr, o->v[ring[i]]) - R));
      if (worst > R * .02 || !isfinite(R)) ball = 0;
    }
  }
  FOR(i, k * n) c = vmad(c, o->v[ring[i]], 1. / (k * n));
  if (ball) c = vmad(ctr, vnorm(vsub(vdist(apex, ctr) > R * .05 ? apex : c, ctr)), R);
  else if (n > 1) c = vmix(c, apex, .35);
  while (m > 2) {
    int q = m - 2, *in = xalloc(sizeof(int) * (size_t)(k * q));
    double t = 2. / m;
    FOR(i, k) FOR(j, q) {
      V3 p = o->v[r[i * m + j + 1]];                         /* straight towards the middle, more at the corners */
      if (!j) p = vmul(vadd(o->v[r[i * m + 1]], o->v[r[(i * m + k * m - 1) % (k * m)]]), .5);
      p = vmix(p, c, j ? t : t * .5);
      if (ball) p = vmad(ctr, vnorm(vsub(p, ctr)), R);
      in[i * q + j] = pm_vert(o, p, SEL);
    }
    FOR(i, k) {
      int i1 = (i + 1) % k;
      v[0] = r[i * m], v[1] = r[i * m + 1], v[2] = in[i * q], v[3] = r[(i * m + k * m - 1) % (k * m)];
      pm_face(o, 4, v, mat, ff);
      FOR(j, q) {
        int e = j + 1 < q ? in[i * q + j + 1] : in[i1 * q];
        v[0] = r[i * m + j + 1], v[1] = r[i * m + j + 2 < (i + 1) * m ? i * m + j + 2 : i1 * m], v[2] = e, v[3] = in[i * q + j];
        if (j + 2 <= m - 1) pm_face(o, 4, v, mat, ff);
      }
    }
    free(r);
    r = in;
    m = q;
  }
  if (m == 1) pm_face(o, k, r, mat, ff);
  else {
    int mid = pm_vert(o, c, SEL);
    FOR(i, k) {
      v[0] = r[i * 2], v[1] = r[i * 2 + 1], v[2] = mid, v[3] = r[(i * 2 + k * 2 - 1) % (k * 2)];
      pm_face(o, 4, v, mat, ff);
    }
  }
  if (o->nv - v0 > 1) {                                      /* even it out */
    int cnt = o->nv - v0, n1 = o->nf, f0 = n1;
    V3 *s = xalloc(sizeof(V3) * (size_t)cnt);
    int *w = xalloc(sizeof(int) * (size_t)cnt);
    while (f0 > 0 && o->fo[f0 - 1] >= 0 && f0 > n1 - k * n * n) f0--;
    FOR(it, 12) {
      memset(s, 0, sizeof(V3) * (size_t)cnt), memset(w, 0, sizeof(int) * (size_t)cnt);
      for (int f = f0; f < n1; f++) for (int q = o->fo[f]; q < o->fo[f + 1]; q++) {
          int x = o->c[q] - v0, y = o->c[NEXTC(o, f, q)];
          if (x >= 0) s[x] = vadd(s[x], o->v[y]), w[x]++;
          x = y - v0, y = o->c[q];
          if (x >= 0) s[x] = vadd(s[x], o->v[y]), w[x]++;
        }
      FOR(i, cnt) if (w[i]) {
        V3 p = vmul(s[i], 1. / w[i]);
        o->v[v0 + i] = ball ? vmad(ctr, vnorm(vsub(p, ctr)), R) : vmix(o->v[v0 + i], p, .5);
      }
    }
    free(s), free(w);
  }
  free(r);
}
/* mk: edges to bevel, or vertices when verts is set */
static int pm_bevel(PMesh *m, const unsigned char *mk0, double w, int seg, double prof, int verts, int clamp) {
  Adj a = adj_make(m);
  PMesh *o = pm_like(m);
  int *vat = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *nsp = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *cl = xalloc(sizeof(int) * (size_t)(m->nc + 1)), *cn = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k, any = 0, *t, *lst = NULL, nl = 0;      /* cl, cn: the run of vertices that replaces a corner */
  Spoke **sp = xalloc(sizeof *sp * (size_t)(m->nv + 1));
  unsigned char *mk = xalloc((size_t)(verts ? m->nv : m->ne) + 1);
  V3 *fnn = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  seg = CLAMP(seg, 1, 64);
  FOR(i, verts ? m->nv : m->ne) if (mk0[i] && (verts || EN_(&a, i) == 2)) mk[i] = 1, any = 1;
  if (!any || w <= 0) {
    pm_free(o), adj_free(&a);
    free(vat), free(nsp), free(cl), free(cn), free(sp), free(mk), free(fnn);
    return 0;
  }
  FOR(f, m->nf) fnn[f] = pm_normal(m, f);
  FOR(i, m->nv) {                                            /* the edges around each vertex in order */
    int d = a.wo[i + 1] - a.wo[i], hot = verts ? mk[i] : 0, n = 0, start = -1, c, open = 0, nfc = a.vo[i + 1] - a.vo[i];
    vat[i] = -1;
    if (!verts) for (k = a.wo[i]; k < a.wo[i + 1]; k++) hot |= mk[a.we[k]];
    if (hot && nfc) {
      Spoke *s = xalloc(sizeof *s * (size_t)(d + 1));
      start = a.vc[a.vo[i]];
      for (k = a.vo[i]; k < a.vo[i + 1]; k++) if (EN_(&a, a.ce[a.vc[k]]) == 1) start = a.vc[k], open = 1;
      /* the corner's own side is the edge out of it; the previous side is the next spoke (counterclockwise seen from outside) */
      for (c = start; n < d;) {
        int f = a.cf[c], pe = a.ce[PREVC(m, f, c)], next = -1;
        s[n].e = a.ce[c], s[n].fa = f, s[n].ca = c, n++;
        FOR(j, EN_(&a, pe)) {
          int q = a.ec[a.eo[pe] + j], g = a.cf[q];
          if (g != f) next = m->c[q] == i ? q : NEXTC(m, g, q);
        }
        if (next < 0 || EN_(&a, pe) != 2 || a.ce[next] != pe) {
          if (n < d) s[n].e = pe, s[n].fa = -1, s[n].ca = -1, n++;
          open = 1;
          break;
        }
        if (next == start) break;
        c = next;
      }
      if (n == d && (nfc == d || (open && nfc == d - 1))) {
        FOR(j, n) {
          const Ed *q = &m->e[s[j].e];
          V3 z = vsub(m->v[q->a == i ? q->b : q->a], m->v[i]);
          s[j].len = vlen(z);
          s[j].d = vnorm(z);
          s[j].bev = !verts && mk[s[j].e];
        }
        sp[i] = s, nsp[i] = n;
      }
      else free(s);
    }
    if (!sp[i]) vat[i] = pm_vert(o, m->v[i], m->vf[i] & ~SEL);
  }
  if (!verts) FOR(e, m->ne) if (mk[e] && (!sp[m->e[e].a] || !sp[m->e[e].b])) mk[e] = 0;      /* next to something not made of simple faces */
  if (!verts) FOR(i, m->nv) if (sp[i]) {
        int n = 0;
        FOR(j, nsp[i]) n += sp[i][j].bev = mk[sp[i][j].e];
        if (!n) {
          free(sp[i]);
          sp[i] = NULL;
          vat[i] = pm_vert(o, m->v[i], m->vf[i] & ~SEL);
        }
      }
  if (clamp) {                                               /* no wider than the shortest side allows */
    FOR(i, m->nv) FOR(j, nsp[i]) if (sp[i]) {
      const Spoke *s = &sp[i][j];
      int other = m->e[s->e].a == i ? m->e[s->e].b : m->e[s->e].a, nb = 0, y = (j + 1) % nsp[i], z = (j + nsp[i] - 1) % nsp[i];
      double sn;
      if (s->bev) continue;
      nb = verts ? 1 : sp[i][y].bev || sp[i][z].bev;
      sn = 1;
      if (!verts) {
        if (sp[i][y].bev) sn = fmin(sn, vlen(vcross(s->d, sp[i][y].d)));
        if (sp[i][z].bev) sn = fmin(sn, vlen(vcross(s->d, sp[i][z].d)));
      }
      if (nb && sn > 1e-3) w = fmin(w, s->len * sn * (sp[other] ? .4999 : .9999));
    }
  }
  t = xalloc(sizeof(int) * (size_t)(m->nc * 2 + 64));
#define RUN(c, ...) do { int q_[] = { __VA_ARGS__ }; cl[c] = nl; cn[c] = COUNT(q_); FOR(z_, COUNT(q_)) PUSH(lst, nl, q_[z_]); } while (0)
  FOR(i, m->nv) if (sp[i]) {
    Spoke *s = sp[i];
    int n = nsp[i], open = s[n - 1].fa < 0, nb = 0, first = -1, *pt = xalloc(sizeof(int) * (size_t)(n + 1));      /* pt[j]: the new vertex on spoke j */
    V3 p = m->v[i];
    FOR(j, n) if (s[j].bev) nb++, first = first < 0 ? j : first;
    FOR(j, n) pt[j] = -1, s[j].gapL = s[j].gapR = -1;
    if (verts) {
      FOR(j, n) pt[j] = pm_vert(o, vmad(p, s[j].d, fmin(w, s[j].len * .4999)), SEL);
      if (seg > 1 && !open && n >= 3) {
        int *ring = xalloc(sizeof(int) * (size_t)(n * seg));
        FOR(j, n) {
          int h = (j + 1) % n, c = s[j].ca;
          cl[c] = nl, cn[c] = 0;
          FOR(z, seg + 1) {                                  /* the corner of face j runs from spoke j+1 to spoke j */
            int v = !z ? pt[j] : z == seg ? pt[h] : pm_vert(o, arc_pt(o->v[pt[j]], o->v[pt[h]], p, (double)z / seg, prof), SEL);
            if (z < seg) ring[j * seg + z] = v;
            t[z] = v;
          }
          for (int z = seg; z >= 0; z--) {
            PUSH(lst, nl, t[z]);
            cn[c]++;
          }
        }
        bev_patch(o, ring, n, seg, m->fm[s[0].fa], m->ff[s[0].fa] & SMOOTH, p);
        free(ring);
      }
      else {
        FOR(j, n) if (s[j].fa >= 0) RUN(s[j].ca, pt[(j + 1) % n], pt[j]);
        if (!open && n > 2) pm_face(o, n, pt, m->fm[s[0].fa], m->ff[s[0].fa] & SMOOTH);
      }
      free(pt);
      continue;
    }
    /* between two bevelled spokes: one point for everything in between */
    for (int q = 0; q < nb || (open && q <= nb); q++) {
      int b0, b1, in;
      V3 g;
      if (open) {
        int seen = 0;
        b0 = -1, b1 = n;
        FOR(j, n) if (s[j].bev) {
          if (seen == q - 1) b0 = j;
          if (seen == q) {
            b1 = j;
            break;
          }
          seen++;
        }
      }
      else {
        int seen = 0;
        b0 = first;
        for (int j = first; j < first + n; j++) if (s[j % n].bev && seen++ == q) b0 = j;
        for (b1 = b0 + 1; !s[b1 % n].bev; b1++);
      }
      in = b1 - b0 - 1;
      if (nb == 1 && !open) {                                /* the bevel ends here: a point on every other edge */
        for (int j = b0 + 1; j < b1; j++) {
          const Spoke *z = &s[j % n];
          double sn = 1;
          if (j == b0 + 1) sn = vlen(vcross(z->d, s[b0].d));
          else if (j == b1 - 1) sn = vlen(vcross(z->d, s[b0].d));
          pt[j % n] = pm_vert(o, vmad(p, z->d, fmin(w / fmax(sn, .05), z->len * .9999)), SEL);
        }
        if (in == 1) {                                       /* a corner of two faces only: a second point in the other one */
          pt[(b0 + 1) % n] = pt[(b0 + 1) % n];
        }
        s[b0].gapL = pt[(b0 + 1) % n], s[b0].gapR = pt[(b1 - 1 + n) % n];
        break;
      }
      if (open && (b0 < 0 || b1 >= n)) {                     /* up to the rim of an open mesh */
        const Spoke *b = &s[b0 < 0 ? b1 : b0], *z = &s[b0 < 0 ? 0 : n - 1];
        double sn = vlen(vcross(z->d, b->d));
        if (in) g = vmad(p, z->d, fmin(w / fmax(sn, .05), z->len * .9999));
        else g = p;
      }
      else if (!in) {                                        /* one face: where both offset lines meet */
        const Spoke *x = &s[b0], *y = &s[b1 % n];
        V3 nn = fnn[x->fa], u = vcross(nn, x->d), v = vcross(y->d, nn);
        double sn = vdot(vcross(x->d, y->d), nn);
        g = fabs(sn) > .02 ? vadd(p, vmul(vadd(x->d, y->d), w / sn)) : vmad(p, vnorm(vadd(u, v)), w);
      }
      else if (in == 1) {                                    /* on the edge between them */
        const Spoke *z = &s[(b0 + 1) % n];
        double s1 = vlen(vcross(z->d, s[b0].d)), s2 = vlen(vcross(z->d, s[b1 % n].d));
        g = vmad(p, z->d, fmin(w * 2 / fmax(s1 + s2, .1), z->len * .9999));
      }
      else {
        V3 u = v3(0, 0, 0);
        for (int j = b0 + 1; j < b1; j++) u = vadd(u, s[j % n].d);
        u = vnorm(u);
        g = vmad(p, u, w / fmax(vlen(vcross(u, s[b0].d)), .2));
      }
      {
        int v = pm_vert(o, g, SEL);
        for (int j = b0 + 1; j < b1; j++) pt[(j + n) % n] = v;
        if (b0 >= 0) s[b0].gapL = v;
        if (b1 < n || !open) s[b1 % n].gapR = v;
      }
    }
    FOR(j, n) if (s[j].bev) {                                /* the profile across the edge */
      V3 A, B, mid, c;
      if (s[j].gapL < 0) s[j].gapL = pm_vert(o, p, SEL);
      if (s[j].gapR < 0) s[j].gapR = pm_vert(o, p, SEL);
      A = o->v[s[j].gapL], B = o->v[s[j].gapR];
      mid = vmul(vadd(A, B), .5);
      c = vmad(p, s[j].d, vdot(vsub(mid, p), s[j].d));
      s[j].arc = xalloc(sizeof(int) * (size_t)(seg + 1));
      if (nb == 2 && s[j].arc && j != first) {               /* the bevel goes on: the same points as on the other side */
        FOR(z, seg + 1) s[j].arc[z] = s[first].arc[seg - z];
        continue;
      }
      if (nb == 2) {                                         /* on both edges' side of the bend: halfway */
        int h = -1;
        FOR(x, n) if (s[x].bev && x != j) h = x;
        c = vmul(vadd(vmad(p, s[j].d, vdot(vsub(mid, p), s[j].d)), vmad(p, s[h].d, vdot(vsub(mid, p), s[h].d))), .5);
        if (vdot(s[j].d, s[h].d) < -.999) c = vmad(p, s[j].d, vdot(vsub(mid, p), s[j].d));
        else c = p;
      }
      FOR(z, seg + 1) s[j].arc[z] = !z ? s[j].gapL : z == seg ? s[j].gapR : pm_vert(o, arc_pt(A, B, c, (double)z / seg, prof), SEL);
    }
    FOR(j, n) if (s[j].fa >= 0) {                            /* corners of the old faces */
      int h = (j + 1) % n, x = s[j].bev ? s[j].gapL : pt[j], y = s[h].bev ? s[h].gapR : pt[h];
      if (nb == 1 && !open && n - 1 == 2 && !s[j].bev && !s[h].bev) {        /* the face at the end takes the profile */
        int b = first;
        cl[s[j].ca] = nl, cn[s[j].ca] = 0;
        for (int z = seg; z >= 0; z--) {
          PUSH(lst, nl, s[b].arc[z]);
          cn[s[j].ca]++;
        }
        if (s[b].gapR != y) {                                /* it runs from spoke h to spoke j */
          int *q = lst + cl[s[j].ca];
          FOR(z, (seg + 1) / 2) {
            int r = q[z];
            q[z] = q[seg - z], q[seg - z] = r;
          }
        }
        continue;
      }
      if (x == y) RUN(s[j].ca, x);
      else RUN(s[j].ca, y, x);
    }
    if (nb == 1 && !open && n - 1 != 2) {                    /* a cap between the profile and the points on the other edges */
      int b = first, q = 0;
      FOR(z, seg + 1) t[q++] = s[b].arc[seg - z];
      for (int j = b + 2; j < b + n - 1; j++) if (pt[j % n] >= 0) t[q++] = pt[j % n];
      if (q > 2) pm_face(o, q, t, m->fm[s[b].fa], m->ff[s[b].fa] & SMOOTH);
    }
    if (nb >= 3 || (open && nb == 2)) {
      if (open) {
        int q = 0;
        FOR(j, n) if (s[j].bev) FOR(z, seg) t[q++] = s[j].arc[seg - z];
        for (int j = n - 1; j >= 0; j--) if (s[j].bev) {
            t[q++] = s[j].arc[0];
            break;
          }
        if (q > 2) pm_face(o, q, t, m->fm[s[first].fa], m->ff[s[first].fa] & SMOOTH);
      }
      else {
        int *ring = xalloc(sizeof(int) * (size_t)(nb * seg)), q = 0;
        FOR(j, n) if (s[j].bev) FOR(z, seg) ring[q++] = s[j].arc[seg - z];
        bev_patch(o, ring, nb, seg, m->fm[s[first].fa], m->ff[s[first].fa] & SMOOTH, p);
        free(ring);
      }
    }
    free(pt);
  }
#undef RUN
  FOR(f, m->nf) {                                            /* the old faces, smaller */
    int n = 0, nf;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) n += sp[m->c[k]] ? cn[k] : 1;
    {
      int *q = xalloc(sizeof(int) * (size_t)(n + 1)), *src = xalloc(sizeof(int) * (size_t)(n + 1));
      n = 0;
      for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
        if (!sp[m->c[k]]) src[n] = k, q[n++] = vat[m->c[k]];
        else FOR(j, cn[k]) {
          int v = lst[cl[k] + j];
          if (n && q[n - 1] == v) continue;
          src[n] = k, q[n++] = v;
        }
      }
      while (n > 1 && q[0] == q[n - 1]) n--;
      if (n > 2) {
        nf = pm_face(o, n, q, m->fm[f], m->ff[f] & ~SEL);
        if (m->uv) {                                         /* the picture stays where it was: from the place in the face */
          int s = m->fo[f];
          V3 O = m->v[m->c[s]], U = vsub(m->v[m->c[s + 1]], O), V = vsub(m->v[m->c[m->fo[f + 1] - 1]], O);
          double uu = vdot(U, U), vv = vdot(V, V), uv = vdot(U, V), dt = uu * vv - uv * uv;
          V2 q0 = m->uv[s], qu = m->uv[s + 1], qv = m->uv[m->fo[f + 1] - 1];
          FOR(i, n) {
            V3 d = vsub(o->v[q[i]], O);
            double x = vdot(d, U), y = vdot(d, V), r = dt > 0 ? (x * vv - y * uv) / dt : 0, z = dt > 0 ? (y * uu - x * uv) / dt : 0;
            o->uv[o->fo[nf] + i] = v2(q0.x + (qu.x - q0.x) * r + (qv.x - q0.x) * z, q0.y + (qu.y - q0.y) * r + (qv.y - q0.y) * z);
          }
        }
        if (m->col) FOR(i, n) FOR(j, 4) o->col[(o->fo[nf] + i) * 4 + j] = m->col[src[i] * 4 + j];
      }
      free(q), free(src);
    }
  }
  if (!verts) FOR(e, m->ne) if (mk[e]) {                     /* the strips along the edges */
        const Ed *q = &m->e[e];
        const Spoke *x = NULL, *y = NULL;
        int mat = m->fm[a.cf[a.ec[a.eo[e]]]], ff = m->ff[a.cf[a.ec[a.eo[e]]]] & SMOOTH;
        FOR(j, nsp[q->a]) if (sp[q->a][j].e == e) x = &sp[q->a][j];
        FOR(j, nsp[q->b]) if (sp[q->b][j].e == e) y = &sp[q->b][j];
        if (!x || !y || !x->arc || !y->arc) continue;
        FOR(z, seg) {                                        /* the left side of one end is the right side of the other */
          int v[4] = { x->arc[z + 1], x->arc[z], y->arc[seg - z], y->arc[seg - z - 1] }, w4[4], n = 0;
          FOR(i, 4) if (!n || w4[n - 1] != v[3 - i]) w4[n++] = v[3 - i];
          while (n > 1 && w4[0] == w4[n - 1]) n--;
          if (n > 2) pm_face(o, n, w4, mat, ff | SEL);
        }
      }
  FOR(e, m->ne) if (m->e[e].f & LOOSE && vat[m->e[e].a] >= 0 && vat[m->e[e].b] >= 0) pm_eadd(o, vat[m->e[e].a], vat[m->e[e].b], m->e[e].f & ~SEL, 0);
  FOR(i, m->nv) if (sp[i]) {
    FOR(j, nsp[i]) free(sp[i][j].arc);
    free(sp[i]);
  }
  FOR(i, m->nv) if (vat[i] < 0) vat[i] = -1;
  pm_link(o, m, vat);
  adj_free(&a);
  free(vat), free(nsp), free(cl), free(cn), free(sp), free(mk), free(fnn), free(t), free(lst);
  pm_take(m, o);
  return 1;
}

/* ── whole-mesh operations, also used by the modifiers ─────────────── */
static void pm_subsurf(PMesh *m, int simple) {               /* Catmull-Clark; creased and open edges stay */
  Adj a = adj_make(m);
  PMesh *o = pm_like(m);
  V3 *fp = xalloc(sizeof(V3) * (size_t)(m->nf + 1)), *ep = xalloc(sizeof(V3) * (size_t)(m->ne + 1));
  int k;
  FOR(f, m->nf) fp[f] = pm_center(m, f);
  FOR(e, m->ne) {
    V3 mid = vmul(vadd(m->v[m->e[e].a], m->v[m->e[e].b]), .5), q;
    double cr = m->e[e].crease;
    if (simple || EN_(&a, e) != 2) {
      ep[e] = mid;
      continue;
    }
    q = vmul(vadd(vmul(mid, 2), vadd(fp[a.cf[a.ec[a.eo[e]]]], fp[a.cf[a.ec[a.eo[e] + 1]]])), .25);
    ep[e] = vmix(q, mid, CLAMP(cr, 0, 1));
  }
  FOR(i, m->nv) {
    V3 p = m->v[i], F = v3(0, 0, 0), R = v3(0, 0, 0), S = v3(0, 0, 0), q;
    int nf = a.vo[i + 1] - a.vo[i], ne = a.wo[i + 1] - a.wo[i], ns = 0, rim = 0;
    double w = 0;
    if (!simple && ne) {
      for (k = a.vo[i]; k < a.vo[i + 1]; k++) F = vmad(F, fp[a.cf[a.vc[k]]], 1. / MAX(nf, 1));
      for (k = a.wo[i]; k < a.wo[i + 1]; k++) {
        const Ed *e = &m->e[a.we[k]];
        V3 other = m->v[e->a == i ? e->b : e->a];
        double c = EN_(&a, a.we[k]) != 2 ? 1 : e->crease;
        R = vmad(R, vmul(vadd(p, other), .5), 1. / ne);
        if (c > 0) S = vadd(S, other), ns++, w += c;
        if (EN_(&a, a.we[k]) != 2) rim = 1;
      }
      q = nf ? vmul(vadd(vadd(F, vmul(R, 2)), vmul(p, nf - 3.)), 1. / nf) : p;
      if (nf < 3 && !rim) q = vmul(vadd(vadd(F, vmul(R, 2)), p), .25);
      if (ns == 2) {
        V3 c = vadd(vmul(p, .75), vmul(S, .125));
        p = vmix(rim ? c : q, c, CLAMP(w / 2, 0, 1));
      }
      else if (ns > 2) p = vmix(rim ? p : q, p, CLAMP(w / ns, 0, 1));
      else if (!rim) p = q;
    }
    pm_vert(o, p, m->vf[i]);
  }
  FOR(e, m->ne) {
    const Ed *q = &m->e[e];
    pm_vert(o, ep[e], q->f & SEL);
    if (q->f || q->crease > 0) FOR(z, 2) pm_eadd(o, z ? q->b : q->a, m->nv + e, q->f, fmax(q->crease - (q->crease < 1 ? .25 : 0), 0));
  }
  FOR(f, m->nf) pm_vert(o, fp[f], m->ff[f] & SEL);
  FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
    int pr = PREVC(m, f, k), nx = NEXTC(m, f, k), v[4] = { m->c[k], m->nv + a.ce[k], m->nv + m->ne + f, m->nv + a.ce[pr] }, c = pm_fc(o, 4, v, m->fm[f], m->ff[f]);
    if (m->uv || m->col) {
      double u = 0, w = 0;
      pm_corner(o, c, m, k, -1, 0);
      pm_corner(o, c + 1, m, k, nx, .5);
      pm_corner(o, c + 3, m, k, pr, .5);
      if (m->uv) {
        for (int j = m->fo[f]; j < m->fo[f + 1]; j++) u += m->uv[j].x / FN(m, f), w += m->uv[j].y / FN(m, f);
        o->uv[c + 2] = v2(u, w);
      }
      if (m->col) FOR(z, 4) {
          float s = 0;
          for (int j = m->fo[f]; j < m->fo[f + 1]; j++) s += m->col[j * 4 + z] / (float)FN(m, f);
          o->col[(c + 2) * 4 + z] = s;
        }
    }
  }
  pm_link(o, NULL, NULL);
  adj_free(&a);
  free(fp), free(ep);
  pm_take(m, o);
}
static void pm_smooth(PMesh *m, double fac, int times, int sel, int axes) {
  V3 *s = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  int *n = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  FOR(t, times) {
    memset(s, 0, sizeof(V3) * (size_t)m->nv), memset(n, 0, sizeof(int) * (size_t)m->nv);
    FOR(e, m->ne) {
      int a = m->e[e].a, b = m->e[e].b;
      s[a] = vadd(s[a], m->v[b]), n[a]++, s[b] = vadd(s[b], m->v[a]), n[b]++;
    }
    FOR(i, m->nv) if (n[i] && (!sel || m->vf[i] & SEL)) FOR(k, 3) if (axes >> k & 1) *compp(&m->v[i], k) += (comp(s[i], k) / n[i] - comp(m->v[i], k)) * fac;
  }
  free(s), free(n);
  m->gen = stamp();
}
static void pm_solidify(PMesh *m, double t, double off, int even, int rim, int only) {
  V3 *n = xalloc(sizeof(V3) * (size_t)(m->nv + 1)), *fnn = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  Adj a = adj_make(m);
  PMesh *o = pm_like(m);
  int nv = m->nv, k, *q = xalloc(sizeof(int) * (size_t)(m->nc + 1));
  double in = -t * (1 - off) / 2, out = t * (1 + off) / 2;
  pm_vnormals(m, n);
  FOR(f, m->nf) fnn[f] = pm_normal(m, f);
  if (even) FOR(i, nv) {
      double c = 0;
      for (k = a.vo[i]; k < a.vo[i + 1]; k++) c += fmax(vdot(n[i], fnn[a.cf[a.vc[k]]]), .1) / (a.vo[i + 1] - a.vo[i]);
      if (c > 0) n[i] = vmul(n[i], 1 / c);
    }
  FOR(s, 2) FOR(i, nv) pm_vert(o, vmad(m->v[i], n[i], s ? in : out), m->vf[i]);
  FOR(s, 2) if (!(s == 0 && only)) FOR(f, m->nf) {
      int l = FN(m, f), c;
      FOR(i, l) q[i] = m->c[m->fo[f] + (s ? l - 1 - i : i)] + s * nv;
      c = pm_fc(o, l, q, m->fm[f], m->ff[f]);
      FOR(i, l) pm_corner(o, c + i, m, m->fo[f] + (s ? l - 1 - i : i), -1, 0);
    }
  if (rim) FOR(e, m->ne) if (EN_(&a, e) == 1) {
        int c = a.ec[a.eo[e]], f = a.cf[c], x = m->c[c], y = m->c[NEXTC(m, f, c)], v[4] = { y, x, x + nv, y + nv }, w = pm_fc(o, 4, v, m->fm[f], m->ff[f] & SMOOTH);
        pm_corner(o, w, m, NEXTC(m, f, c), -1, 0), pm_corner(o, w + 1, m, c, -1, 0), pm_corner(o, w + 2, m, c, -1, 0), pm_corner(o, w + 3, m, NEXTC(m, f, c), -1, 0);
        pm_eadd(o, x, y, SHARP, 0), pm_eadd(o, x + nv, y + nv, SHARP, 0);
      }
  pm_link(o, m, NULL);
  adj_free(&a);
  free(n), free(fnn), free(q);
  {
    unsigned char *lone = xalloc((size_t)o->nv + 1);
    memset(lone, 1, (size_t)o->nv);
    pm_tidy(o, lone, NULL);
    free(lone);
  }
  pm_take(m, o);
}
static void pm_wireframe(PMesh *m, double t, int keep) {
  V3 *n = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  PMesh *o = pm_new();
  int nv = m->nv, k;
  pm_vnormals(m, n);
  FOR(s, 2) FOR(i, nv) pm_vert(o, vmad(m->v[i], n[i], s ? -t / 2 : t / 2), 0);
  FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
    V3 p = m->v[m->c[k]], a = vnorm(vsub(m->v[m->c[NEXTC(m, f, k)]], p)), b = vnorm(vsub(m->v[m->c[PREVC(m, f, k)]], p)), d = vnorm(vadd(a, b));
    double s = vlen(vcross(d, a));
    pm_vert(o, vmad(p, d, t / 2 / fmax(s, .2)), 0);
  }
  FOR(f, m->nf) {
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      int d = NEXTC(m, f, k), x = m->c[k], y = m->c[d], v[4] = { x, y, 2 * nv + d, 2 * nv + k }, w[4] = { y + nv, x + nv, 2 * nv + k, 2 * nv + d };
      pm_face(o, 4, v, m->fm[f], m->ff[f]);
      pm_face(o, 4, w, m->fm[f], m->ff[f]);
    }
  }
  if (keep) pm_append(o, m, NULL, NULL);
  pm_link(o, NULL, NULL);
  free(n);
  pm_take(m, o);
}
static void pm_mirror(PMesh *m, int ax, double weld, const Mat *at, const Mat *inv) {      /* at: the frame of the mirror, from local */
  PMesh *b = pm_copy(m);
  int n = m->nv, *map = xalloc(sizeof(int) * (size_t)(n * 2 + 1)), nv = 0;
  V3 *pos = xalloc(sizeof(V3) * (size_t)(n * 2 + 1));
  unsigned char *t = xalloc((size_t)b->nf + 1);
  FOR(i, n) {
    V3 p = at ? mat_pt(at, b->v[i]) : b->v[i];
    *compp(&p, ax) *= -1;
    b->v[i] = inv ? mat_pt(inv, p) : p;
  }
  memset(t, 1, (size_t)b->nf);
  pm_flip(b, t);
  pm_append(m, b, NULL, NULL);
  pm_link(m, NULL, NULL);
  if (weld > 0) {
    FOR(i, n * 2) map[i] = -1;
    FOR(i, n) {
      pos[nv] = m->v[i];
      map[i] = nv;
      if (vdist(m->v[i], m->v[i + n]) <= weld) pos[nv] = vmul(vadd(m->v[i], m->v[i + n]), .5), map[i + n] = nv;
      nv++;
    }
    FOR(i, n) if (map[i + n] < 0) pos[nv] = m->v[i + n], map[i + n] = nv++;
    if (nv < n * 2) pm_remap(m, map, nv, pos);
  }
  pm_free(b);
  free(map), free(pos), free(t);
}
/* a plane through the mesh; keep: 0 both sides, 1 what lies in front, -1 what lies behind */
static void pm_bisect(PMesh *m, V3 o_, V3 n, int keep, int fill, int sel) {
  double *d = xalloc(sizeof(double) * (size_t)(m->nv + 1));
  int *at = xalloc(sizeof(int) * (size_t)(m->ne + 1)), k, *t = xalloc(sizeof(int) * (size_t)(m->nc * 2 + 8)), *src = xalloc(sizeof(int) * (size_t)(m->nc * 2 + 8));
  Adj a;
  PMesh *o;
  n = vnorm(n);
  FOR(i, m->nv) {
    d[i] = vdot(vsub(m->v[i], o_), n);
    if (fabs(d[i]) < 1e-7) d[i] = 0;
  }
  {                                                          /* bent outlines may cross more than twice: as triangles they cannot */
    int bad = 0;
    FOR(f, m->nf) {
      int x = 0;
      for (k = m->fo[f]; k < m->fo[f + 1]; k++) x += d[m->c[k]] * d[m->c[NEXTC(m, f, k)]] < 0 || d[m->c[k]] == 0;
      bad |= x > 2;
    }
    if (bad) pm_triangulate(m, 0, 4);
  }
  a = adj_make(m);
  o = pm_like(m);
  free(at);
  at = xalloc(sizeof(int) * (size_t)(m->ne + 1));
  FOR(i, m->nv) pm_vert(o, m->v[i], d[i] == 0 ? SEL : 0);
  FOR(e, m->ne) {
    const Ed *q = &m->e[e];
    at[e] = -1;
    if (d[q->a] * d[q->b] < 0) at[e] = pm_vert(o, vmix(m->v[q->a], m->v[q->b], d[q->a] / (d[q->a] - d[q->b])), SEL);
    if (q->f & LOOSE) {
      if (at[e] < 0) {
        if (!keep || (d[q->a] + d[q->b]) * keep >= 0) pm_eadd(o, q->a, q->b, q->f & ~SEL, q->crease);
      }
      else FOR(z, 2) {
        int v = z ? q->b : q->a;
        if (!keep || d[v] * keep > 0) pm_eadd(o, v, at[e], q->f & ~SEL, q->crease);
      }
    }
  }
  FOR(f, m->nf) FOR(side, 2) {
    int s = side ? -1 : 1, w = 0, in = 0, flat = 1;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
      int v = m->c[k], x = m->c[NEXTC(m, f, k)], e = a.ce[k];
      if (d[v] != 0) flat = 0;
      if (d[v] * s > 0) in = 1;
      if (d[v] * s >= 0) src[w] = k, t[w++] = v;
      if (d[v] * d[x] < 0) src[w] = -1 - k, t[w++] = at[e];
    }
    if (sel && !(m->ff[f] & SEL)) {
      if (side) continue;
      w = 0, in = 1;
      for (k = m->fo[f]; k < m->fo[f + 1]; k++) src[w] = k, t[w++] = m->c[k];
    }
    else if (flat ? side : !in) continue;
    else if (keep && !flat && s != keep) continue;
    if (w < 3) continue;
    k = pm_fc(o, w, t, m->fm[f], m->ff[f] & ~SEL);
    FOR(i, w) if (src[i] >= 0) pm_corner(o, k + i, m, src[i], -1, 0);
      else {
        int c = -1 - src[i], b = NEXTC(m, f, c);
        double x = d[m->c[c]], y = d[m->c[b]];
        pm_corner(o, k + i, m, c, b, x / (x - y));
      }
  }
  pm_link(o, m, NULL);
  adj_free(&a);
  free(d), free(at), free(t), free(src);
  {
    unsigned char *lone = xalloc((size_t)o->nv + 1);
    memset(lone, 1, (size_t)o->nv);
    pm_tidy(o, lone, NULL);
    free(lone);
  }
  pm_take(m, o);
  FOR(e, m->ne) m->e[e].f = (unsigned char)((m->e[e].f & ~SEL) | (m->vf[m->e[e].a] & m->vf[m->e[e].b] & SEL));
  if (fill) {                                                /* the open rim in the plane */
    const J none = {0};
    char err[100];
    (void)none;
    a = adj_make(m);
    FOR(e, m->ne) if (EN_(&a, e) != 1) m->e[e].f &= ~SEL;
    adj_free(&a);
    mesh_op(m, "edge_face_add", NULL, err, sizeof err);
  }
}
/* the selected edges as chains of vertices; the length is negative for closed ones */
static int pm_chains(const PMesh *m, const Adj *a, int **out, int **len) {
  int *o = xalloc(sizeof(int) * (size_t)(m->ne * 2 + 2)), *l = NULL, n = 0, w = 0, k;
  unsigned char *used = xalloc((size_t)m->ne + 1);
  FOR(pass, 2) FOR(e, m->ne) if (m->e[e].f & SEL && !used[e]) {
      int v = -1, s = w, closed = 0;
      FOR(z, 2) {
        int u = z ? m->e[e].b : m->e[e].a, d = 0;
        for (k = a->wo[u]; k < a->wo[u + 1]; k++) d += m->e[a->we[k]].f & SEL && !used[a->we[k]];
        if (d == 1 && v < 0) v = u;
      }
      if (v < 0 && !pass) continue;                          /* open ones first, from an end */
      if (v < 0) v = m->e[e].a, closed = 1;
      o[w++] = v;
      for (;;) {
        int next = -1;
        for (k = a->wo[v]; k < a->wo[v + 1] && next < 0; k++) if (m->e[a->we[k]].f & SEL && !used[a->we[k]]) next = a->we[k];
        if (next < 0) break;
        used[next] = 1;
        v = m->e[next].a == v ? m->e[next].b : m->e[next].a;
        if (closed && v == o[s]) {
          closed = 2;
          break;
        }
        o[w++] = v;
      }
      PUSH(l, n, closed == 2 ? s - w : w - s);
    }
  free(used);
  *out = o, *len = l;
  return n;
}
static int pm_fill(PMesh *m) {
  Adj a = adj_make(m);
  int *ch, *len, n = pm_chains(m, &a, &ch, &len), at = 0, any = 0, nsel = 0, lim = m->nf;
  FOR(i, n) {
    int l = abs(len[i]);
    if (len[i] < 0 && l > 2) {
      int e = -1, turn = 0, k;
      FOR(j, l) for (k = a.wo[ch[at + j]]; k < a.wo[ch[at + j] + 1] && e < 0; k++) {
        const Ed *q = &m->e[a.we[k]];
        if ((q->a == ch[at + j] && q->b == ch[at + (j + 1) % l]) || (q->b == ch[at + j] && q->a == ch[at + (j + 1) % l])) if (EN_(&a, a.we[k]) == 1) {
            int c = a.ec[a.eo[a.we[k]]];
            e = a.we[k];
            turn = m->c[c] == ch[at + j];
          }
      }
      if (turn) FOR(j, l / 2) {
          int x = ch[at + j];
          ch[at + j] = ch[at + l - 1 - j], ch[at + l - 1 - j] = x;
        }
      pm_face(m, l, ch + at, e >= 0 ? m->fm[a.cf[a.ec[a.eo[e]]]] : 0, SEL | (e >= 0 ? m->ff[a.cf[a.ec[a.eo[e]]]] & SMOOTH : 0));
      any = 1;
    }
    at += l;
  }
  adj_free(&a);
  free(ch), free(len);
  if (!any) {                                                /* loose points: in order around their middle */
    int *v = NULL;
    V3 c = v3(0, 0, 0), nn = v3(0, 0, 0);
    FOR(i, m->nv) if (m->vf[i] & SEL) PUSH(v, nsel, i);
    if (nsel == 2) pm_eadd(m, v[0], v[1], LOOSE | SEL, 0), any = 1;
    else if (nsel > 2 && nsel < 2000) {
      Frame fr;
      QE *q = xalloc(sizeof *q * (size_t)nsel);
      FOR(i, nsel) c = vmad(c, m->v[v[i]], 1. / nsel);
      FOR(i, nsel) FOR(j, i) {
        V3 x = vcross(vsub(m->v[v[i]], c), vsub(m->v[v[j]], c));
        if (vlen(x) > vlen(nn)) nn = x;
      }
      if (vlen(nn) > 1e-14) {
        fr = frame_of(c, vnorm(nn));
        FOR(i, nsel) {
          V2 p = fr_uv(&fr, m->v[v[i]]);
          q[i].q = atan2(p.y, p.x), q[i].e = v[i];
        }
        qsort(q, (size_t)nsel, sizeof *q, cmp_qe);
        FOR(i, nsel) v[i] = q[i].e;
        pm_face(m, nsel, v, 0, SEL);
        any = 1;
      }
      free(q);
    }
    free(v);
  }
  if (any) pm_link(m, NULL, NULL);
  if (any && m->nf == lim + 1) {                             /* agree with a neighbour */
    a = adj_make(m);
    for (int k = m->fo[lim]; k < m->fo[lim + 1]; k++) if (EN_(&a, a.ce[k]) == 2) {
        int c = a.ec[a.eo[a.ce[k]]], d = a.ec[a.eo[a.ce[k]] + 1];
        if (m->c[c] == m->c[d]) {
          unsigned char *t = xalloc((size_t)m->nf);
          t[lim] = 1;
          pm_flip(m, t);
          free(t);
        }
        break;
      }
    adj_free(&a);
  }
  return any;
}
static int pm_bridge(PMesh *m) {
  Adj a = adj_make(m);
  int *ch, *len, n = pm_chains(m, &a, &ch, &len), at = 0, done = 0, *A, *B, na, nb, closed, f0;
  if (n == 1 && 0) done = 0;
  for (int i = 0; i + 1 < n; i += 2) {
    double best = 1e300;
    int sh = 0, rev = 0, x = 0, y = 0;
    A = ch + at, na = abs(len[i]), B = A + na, nb = abs(len[i + 1]);
    at += na + nb;
    closed = len[i] < 0 && len[i + 1] < 0;
    if (na < 2 || nb < 2) continue;
    FOR(r, 2) FOR(s, closed ? nb : 1) {
      double d = 0;
      FOR(j, na) {
        int q = closed ? j * nb / na : na > 1 ? j * (nb - 1) / (na - 1) : 0;
        q = r ? nb - 1 - q : q;
        d += vdist(m->v[A[j]], m->v[B[(q + s) % nb]]);
      }
      if (d < best) best = d, sh = s, rev = r;
    }
#define B_(j) B[((rev ? nb - 1 - (j) % nb : (j) % nb) + sh) % nb]
    f0 = m->nf;
    {
      int ea = closed ? na : na - 1, eb = closed ? nb : nb - 1, v[4];
      while (x < ea || y < eb) {
        double p = ea ? (double)x / ea : 1, q = eb ? (double)y / eb : 1;
        if (na == nb || (x < ea && y < eb && fabs(p - q) < .5 / MAX(ea, eb) && fabs((double)(x + 1) / ea - (double)(y + 1) / eb) < .5 / MAX(ea, eb))) {
          v[0] = A[x % na], v[1] = A[(x + 1) % na], v[2] = B_(y + 1), v[3] = B_(y);
          pm_face(m, 4, v, 0, SEL), x++, y++;
        }
        else if (y >= eb || (x < ea && p <= q)) v[0] = A[x % na], v[1] = A[(x + 1) % na], v[2] = B_(y), pm_face(m, 3, v, 0, SEL), x++;
        else v[0] = A[x % na], v[1] = B_(y + 1), v[2] = B_(y), pm_face(m, 3, v, 0, SEL), y++;
      }
    }
#undef B_
    {                                                        /* turned like what they touch */
      int turn = 0, c;
      FOR(k, a.wo[A[0] + 1] - a.wo[A[0]]) {
        int e = a.we[a.wo[A[0]] + k];
        const Ed *q = &m->e[e];
        if (EN_(&a, e) != 1 || !((q->a == A[0] && q->b == A[1]) || (q->b == A[0] && q->a == A[1]))) continue;
        c = a.ec[a.eo[e]];
        turn = m->c[c] == A[0];
      }
      if (turn) {
        unsigned char *t = xalloc((size_t)m->nf);
        for (int f = f0; f < m->nf; f++) t[f] = 1;
        pm_flip(m, t);
        free(t);
      }
    }
    done = 1;
  }
  adj_free(&a);
  free(ch), free(len);
  if (done) pm_link(m, NULL, NULL);
  return done;
}
static void pm_edge_split(PMesh *m, double ang, int sharp) {
  Adj a = adj_make(m);
  int *u = uf_new(m->nc), *map = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k;
  PMesh *o = pm_like(m);
  FOR(e, m->ne) if (EN_(&a, e) == 2) {
    int c1 = a.ec[a.eo[e]], c2 = a.ec[a.eo[e] + 1], f = a.cf[c1], g = a.cf[c2];
    if ((sharp && m->e[e].f & SHARP) || vdot(pm_normal(m, f), pm_normal(m, g)) < cos(ang)) continue;
    if (m->c[c1] == m->c[c2]) uf_join(u, c1, c2), uf_join(u, NEXTC(m, f, c1), NEXTC(m, g, c2));
    else uf_join(u, c1, NEXTC(m, g, c2)), uf_join(u, NEXTC(m, f, c1), c2);
  }
  FOR(i, m->nc) if (uf_find(u, i) == i) map[i] = pm_vert(o, m->v[m->c[i]], m->vf[m->c[i]]);
  FOR(f, m->nf) {
    int *t = xalloc(sizeof(int) * (size_t)FN(m, f)), c;
    for (k = m->fo[f]; k < m->fo[f + 1]; k++) t[k - m->fo[f]] = map[uf_find(u, k)];
    c = pm_fc(o, FN(m, f), t, m->fm[f], m->ff[f]);
    FOR(i, FN(m, f)) pm_corner(o, c + i, m, m->fo[f] + i, -1, 0);
    free(t);
  }
  pm_link(o, NULL, NULL);
  adj_free(&a);
  free(u), free(map);
  pm_take(m, o);
}
/* fewer triangles: the edges that change the shape least are collapsed (Garland and Heckbert) */
static void pm_decimate(PMesh *m, double ratio) {
  int want;
  pm_triangulate(m, 0, 3);
  want = (int)(m->nf * CLAMP(ratio, 0, 1));
  FOR(pass, 60) {
    typedef struct { double q[10]; } Q;
    Q *Qv;
    QE *l;
    V3 *best;
    Adj a;
    int *map, nv = 0, left = m->nf, did = 0, n = 0;
    unsigned char *busy;
    if (m->nf <= want || m->nf < 5) break;
    a = adj_make(m);
    Qv = xalloc(sizeof(Q) * (size_t)m->nv), l = xalloc(sizeof *l * (size_t)(m->ne + 1)), best = xalloc(sizeof(V3) * (size_t)(m->ne + 1)), map = xalloc(sizeof(int) * (size_t)m->nv), busy = xalloc((size_t)m->nv);
#define ADDP(q_, n_, d_, w_) do { double p_[4] = { (n_).x, (n_).y, (n_).z, (d_) }; int z_ = 0; FOR(i_, 4) for (int j_ = i_; j_ < 4; j_++) (q_).q[z_++] += p_[i_] * p_[j_] * (w_); } while (0)
    FOR(f, m->nf) {
      V3 N = pm_area(m, f), u = vnorm(N);
      double A = vlen(N), d = -vdot(u, m->v[m->c[m->fo[f]]]);
      for (int k = m->fo[f]; k < m->fo[f + 1]; k++) {
        ADDP(Qv[m->c[k]], u, d, A);
        if (EN_(&a, a.ce[k]) == 1) {                         /* hold the rim */
          V3 p = m->v[m->c[k]], q = m->v[m->c[NEXTC(m, f, k)]], w = vnorm(vcross(vsub(q, p), u));
          double L = vdist(p, q);
          ADDP(Qv[m->c[k]], w, -vdot(w, p), L * L * 10);
          ADDP(Qv[m->c[NEXTC(m, f, k)]], w, -vdot(w, p), L * L * 10);
        }
      }
    }
#undef ADDP
    FOR(e, m->ne) if (!(m->e[e].f & LOOSE)) {
      Q s;
      V3 p[4];
      double lo = 1e300, *q = s.q, D;
      int np = 3;
      FOR(i, 10) q[i] = Qv[m->e[e].a].q[i] + Qv[m->e[e].b].q[i];
      p[0] = m->v[m->e[e].a], p[1] = m->v[m->e[e].b], p[2] = vmul(vadd(p[0], p[1]), .5);
      D = q[0] * (q[4] * q[7] - q[5] * q[5]) - q[1] * (q[1] * q[7] - q[5] * q[2]) + q[2] * (q[1] * q[5] - q[4] * q[2]);
      if (fabs(D) > 1e-9 * pow(q[0] + q[4] + q[7], 3)) {
        V3 b = v3(-q[3], -q[6], -q[8]);
        p[3] = v3((b.x * (q[4] * q[7] - q[5] * q[5]) - q[1] * (b.y * q[7] - q[5] * b.z) + q[2] * (b.y * q[5] - q[4] * b.z)) / D, (q[0] * (b.y * q[7] - b.z * q[5]) - b.x * (q[1] * q[7] - q[5] * q[2]) + q[2] * (q[1] * b.z - b.y * q[2])) / D, (q[0] * (q[4] * b.z - q[5] * b.y) - q[1] * (q[1] * b.z - b.y * q[2]) + b.x * (q[1] * q[5] - q[4] * q[2])) / D);
        if (vdist(p[3], p[2]) < vdist(p[0], p[1]) * 2) np = 4;
      }
      FOR(i, np) {
        V3 z = p[i];
        double c = q[0] * z.x * z.x + 2 * q[1] * z.x * z.y + 2 * q[2] * z.x * z.z + 2 * q[3] * z.x + q[4] * z.y * z.y + 2 * q[5] * z.y * z.z + 2 * q[6] * z.y + q[7] * z.z * z.z + 2 * q[8] * z.z + q[9];
        if (c < lo - 1e-15) lo = c, best[e] = z;
      }
      l[n].q = fmax(lo, 0) + 1e-12 * vdist(p[0], p[1]);
      l[n++].e = e;
    }
    qsort(l, (size_t)n, sizeof *l, cmp_qe);
    FOR(i, m->nv) map[i] = -1;
    FOR(i, n) {
      int e = l[i].e, x = m->e[e].a, y = m->e[e].b, ok = !busy[x] && !busy[y], common = 0;
      if (left <= want || i > n / 3 + 4) break;
      if (!ok) continue;
      for (int k = a.wo[x]; k < a.wo[x + 1]; k++) for (int j = a.wo[y]; j < a.wo[y + 1]; j++) {
          const Ed *p = &m->e[a.we[k]], *q = &m->e[a.we[j]];
          common += (p->a == x ? p->b : p->a) == (q->a == y ? q->b : q->a);
        }
      if (common != EN_(&a, e)) continue;                    /* would fold the surface onto itself */
      FOR(z, 2) for (int k = a.vo[z ? y : x]; k < a.vo[(z ? y : x) + 1] && ok; k++) {
        int f = a.cf[a.vc[k]];
        V3 p[3], N = pm_normal(m, f);
        int both = 0;
        FOR(j, 3) {
          int v = m->c[m->fo[f] + j];
          both += v == x || v == y;
          p[j] = v == x || v == y ? best[e] : m->v[v];
        }
        if (both < 2 && vdot(vnorm(vcross(vsub(p[1], p[0]), vsub(p[2], p[0]))), N) < .2) ok = 0;
      }
      if (!ok) continue;
      FOR(z, 2) for (int k = a.wo[z ? y : x]; k < a.wo[(z ? y : x) + 1]; k++) busy[m->e[a.we[k]].a] = busy[m->e[a.we[k]].b] = 1;
      m->v[x] = best[e];
      map[y] = x;
      left -= EN_(&a, e);
      did++;
    }
    {
      V3 *pos = xalloc(sizeof(V3) * (size_t)m->nv);
      int *to = xalloc(sizeof(int) * (size_t)m->nv);
      FOR(i, m->nv) if (map[i] < 0) pos[nv] = m->v[i], to[i] = nv++;
      FOR(i, m->nv) if (map[i] >= 0) to[i] = to[map[i]];
      if (did) pm_remap(m, to, nv, pos);
      free(pos), free(to);
    }
    adj_free(&a);
    free(Qv), free(l), free(best), free(map), free(busy);
    if (!did) break;
  }
}
/* a new skin of even quads around everything that is inside: crossings of a grid with the surface */
typedef struct { double t; int up; } Cross;
static int cmp_cross(const void *a, const void *b) {
  double x = ((const Cross *)a)->t, y = ((const Cross *)b)->t;
  return x < y ? -1 : x > y;
}
static int pm_remesh(PMesh *m, double h) {
  int (*t)[4], nt, N[3], *cell;
  V3 lo, hi;
  unsigned char *in;
  float *cr[3];
  PMesh *o;
  size_t tot;
  if (!pm_bounds(m, &lo, &hi) || !m->nf) return 0;
  h = fmax(h, fmax(hi.x - lo.x, fmax(hi.y - lo.y, hi.z - lo.z)) / 300);
  if (h <= 0) return 0;
  lo = vsub(lo, vmul(v3(1.37, 1.41, 1.33), h));
  FOR(k, 3) N[k] = (int)((comp(hi, k) - comp(lo, k)) / h) + 3;
  tot = (size_t)N[0] * (size_t)N[1] * (size_t)N[2];
#define VX(x, y, z) (((size_t)(z) * (size_t)N[1] + (size_t)(y)) * (size_t)N[0] + (size_t)(x))
  in = xalloc(tot);
  FOR(k, 3) {
    cr[k] = xalloc(tot * 4);
    for (size_t i = 0; i < tot; i++) cr[k][i] = -1;
  }
  nt = pm_tris(m, &t);
  FOR(ax, 3) {                                               /* lines along each axis */
    int u = (ax + 1) % 3, v = (ax + 2) % 3;
    Cross **row = xalloc(sizeof *row * (size_t)(N[u] * N[v]));
    int *nr = xalloc(sizeof(int) * (size_t)(N[u] * N[v]));
    FOR(i, nt) {
      double p[3][3], a0 = 1e300, a1 = -1e300, b0 = 1e300, b1 = -1e300, D;
      FOR(j, 3) {
        V3 q = vmul(vsub(m->v[m->c[t[i][j]]], lo), 1 / h);
        p[j][0] = comp(q, u), p[j][1] = comp(q, v), p[j][2] = comp(q, ax);
        a0 = fmin(a0, p[j][0]), a1 = fmax(a1, p[j][0]), b0 = fmin(b0, p[j][1]), b1 = fmax(b1, p[j][1]);
      }
      D = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
      if (fabs(D) < 1e-14) continue;
      for (int y = MAX((int)ceil(b0), 0); y <= MIN((int)floor(b1), N[v] - 1); y++) for (int x = MAX((int)ceil(a0), 0); x <= MIN((int)floor(a1), N[u] - 1); x++) {
          double w0 = ((p[1][0] - x) * (p[2][1] - y) - (p[1][1] - y) * (p[2][0] - x)) / D, w1 = ((p[2][0] - x) * (p[0][1] - y) - (p[2][1] - y) * (p[0][0] - x)) / D, w2 = 1 - w0 - w1;
          if (w0 < 0 || w1 < 0 || w2 < 0) continue;
          PUSH(row[y * N[u] + x], nr[y * N[u] + x], (Cross) { w0 * p[0][2] + w1 * p[1][2] + w2 * p[2][2], D > 0 });
        }
    }
    FOR(y, N[v]) FOR(x, N[u]) {
      Cross *q = row[y * N[u] + x];
      int n = nr[y * N[u] + x], deep = 0, at = 0;
      if (n > 1) qsort(q, (size_t)n, sizeof *q, cmp_cross);
      FOR(z, N[ax]) {
        int c[3];
        size_t i;
        c[ax] = z, c[u] = x, c[v] = y;
        i = VX(c[0], c[1], c[2]);
        while (at < n && q[at].t <= z) deep += q[at++].up ? -1 : 1;
        if (ax == 2) in[i] = deep > 0;
        if (at < n && q[at].t <= z + 1) cr[ax][i] = (float)(q[at].t - z);
      }
      free(q);
    }
    free(row), free(nr);
  }
  cell = xalloc(sizeof(int) * tot);
  o = pm_new();
  FOR(z, N[2] - 1) FOR(y, N[1] - 1) FOR(x, N[0] - 1) {
    V3 s = v3(0, 0, 0);
    int n = 0;
    FOR(ax, 3) FOR(j, 4) {
      int c[3] = { x, y, z }, d[3];
      size_t p, q;
      c[(ax + 1) % 3] += j & 1, c[(ax + 2) % 3] += j >> 1;
      memcpy(d, c, sizeof d);
      d[ax]++;
      p = VX(c[0], c[1], c[2]), q = VX(d[0], d[1], d[2]);
      if (in[p] != in[q]) {
        V3 w = v3(c[0], c[1], c[2]);
        *compp(&w, ax) += cr[ax][p] >= 0 ? cr[ax][p] : .5;
        s = vadd(s, w), n++;
      }
    }
    if (n) cell[VX(x, y, z)] = pm_vert(o, vmad(lo, s, h / n), 0) + 1;
  }
  FOR(z, N[2] - 1) FOR(y, N[1] - 1) FOR(x, N[0] - 1) FOR(ax, 3) {
    int c[3] = { x, y, z }, d[3] = { x, y, z }, v[4], u = (ax + 1) % 3, w = (ax + 2) % 3, ok = 1;
    d[ax]++;
    if (in[VX(c[0], c[1], c[2])] == in[VX(d[0], d[1], d[2])] || !c[u] || !c[w]) continue;
    FOR(j, 4) {
      static const int k[4][2] = { {0,0}, {1,0}, {1,1}, {0,1} };
      int q[3] = { x, y, z }, jj = in[VX(c[0], c[1], c[2])] ? 3 - j : j;
      q[u] -= !k[jj][0], q[w] -= !k[jj][1];
      v[j] = cell[VX(q[0], q[1], q[2])] - 1;
      if (v[j] < 0) ok = 0;
    }
    if (ok) {
      int r[4] = { v[3], v[2], v[1], v[0] };
      pm_face(o, 4, r, 0, SMOOTH);
    }
  }
#undef VX
  pm_link(o, NULL, NULL);
  free(in), free(cell), free(t);
  FOR(k, 3) free(cr[k]);
  pm_take(m, o);
  return m->nf > 0;
}
static int pm_hull(PMesh *m) {                               /* of the selected vertices, or all when none is */
  int *id = NULL, n = 0, s[4] = { 0, -1, -1, -1 }, any = 0, (*f)[3] = NULL, nf = 0;
  double best = 0, size;
  PMesh *o;
  FOR(i, m->nv) any |= m->vf[i] & SEL;
  FOR(i, m->nv) if (!any || m->vf[i] & SEL) PUSH(id, n, i);
#define P_(i) m->v[id[i]]
  FOR(i, n) if (vdist(P_(i), P_(0)) > best) best = vdist(P_(i), P_(0)), s[1] = i;
  size = best, best = 0;
  if (s[1] > 0) FOR(i, n) {
      double d = vlen(vcross(vsub(P_(i), P_(0)), vsub(P_(s[1]), P_(0))));
      if (d > best) best = d, s[2] = i;
    }
  best = 0;
  if (s[2] >= 0) FOR(i, n) {
      double d = fabs(vdot(vcross(vsub(P_(s[1]), P_(0)), vsub(P_(s[2]), P_(0))), vsub(P_(i), P_(0))));
      if (d > best) best = d, s[3] = i;
    }
  if (s[3] < 0 || best < size * size * size * 1e-10) {
    free(id);
    return 0;
  }
  {
    static const int k[4][3] = { {0,1,2}, {0,3,1}, {1,3,2}, {2,3,0} };
    int in = vdot(vcross(vsub(P_(s[1]), P_(0)), vsub(P_(s[2]), P_(0))), vsub(P_(s[3]), P_(0))) > 0;
    FOR(i, 4) {
      GROW(f, nf);
      FOR(j, 3) f[nf][j] = s[k[i][in ? 2 - j : j]];
      nf++;
    }
  }
  FOR(i, n) {
    int (*e)[2] = NULL, ne = 0, w = 0, hit = 0;
    unsigned char *see = xalloc((size_t)nf);
    FOR(j, nf) {
      V3 N = vcross(vsub(P_(f[j][1]), P_(f[j][0])), vsub(P_(f[j][2]), P_(f[j][0])));
      hit |= see[j] = vdot(vnorm(N), vsub(P_(i), P_(f[j][0]))) > size * 1e-9;
    }
    if (hit) {
      FOR(j, nf) if (see[j]) FOR(z, 3) {
          int a = f[j][z], b = f[j][(z + 1) % 3], in = 0;
          FOR(y, nf) if (see[y]) FOR(x, 3) in |= f[y][x] == b && f[y][(x + 1) % 3] == a;
          if (!in) {
            GROW(e, ne);
            e[ne][0] = a, e[ne++][1] = b;
          }
        }
      FOR(j, nf) if (!see[j]) memmove(f[w++], f[j], sizeof *f);
      f = xrealloc(f, sizeof *f * (size_t)((w + ne + 1) * 2));
      FOR(j, ne) f[w][0] = e[j][0], f[w][1] = e[j][1], f[w++][2] = i;
      nf = w;
      {                                                      /* GROW counts on powers of two */
        int c = 1;
        while (c < nf + 1) c *= 2;
        f = xrealloc(f, sizeof *f * (size_t)c);
      }
    }
    free(e), free(see);
  }
  o = pm_new();
  {
    int *at = xalloc(sizeof(int) * (size_t)n), *tag;
    FOR(j, nf) {
      int v[3];
      FOR(z, 3) {
        if (!at[f[j][z]]) at[f[j][z]] = pm_vert(o, P_(f[j][z]), SEL) + 1;
        v[z] = at[f[j][z]] - 1;
      }
      pm_face(o, 3, v, 0, SEL);
    }
    pm_link(o, NULL, NULL);
    tag = xalloc(sizeof(int) * (size_t)(o->nf + 1));
    pm_undo_tris(o, tag, .999999);
    free(at), free(tag);
  }
#undef P_
  free(f), free(id);
  if (any) {
    unsigned char *kf = xalloc((size_t)m->nf + 1);
    FOR(j, m->nf) kf[j] = (m->ff[j] & SEL) != 0;
    pm_cut(m, NULL, NULL, kf, 0);
    free(kf);
    pm_append(m, o, NULL, NULL);
    pm_link(m, NULL, NULL);
    pm_free(o);
  }
  else pm_take(m, o);
  return 1;
}

/* ── texture coordinates ───────────────────────────────────────────── */
static void uv_pack(PMesh *m, const int *isl, double gap, int sel) {         /* islands side by side in the unit square; isl: by corner */
  typedef struct { V2 lo, hi, at; int id; } Box2;
  Box2 *b = NULL;
  QE *q;
  int n = 0, *no = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k;
  double area = 0, W, x = 0, y = 0, row = 0, most = 0, s;
  FOR(f, m->nf) if (!sel || m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
        int r = isl[k];
        if (!no[r]) {
          PUSH(b, n, (Box2) { { 1e300, 1e300 }, { -1e300, -1e300 }, { 0, 0 }, r });
          no[r] = n;
        }
        b[no[r] - 1].lo = v2(fmin(b[no[r] - 1].lo.x, m->uv[k].x), fmin(b[no[r] - 1].lo.y, m->uv[k].y));
        b[no[r] - 1].hi = v2(fmax(b[no[r] - 1].hi.x, m->uv[k].x), fmax(b[no[r] - 1].hi.y, m->uv[k].y));
      }
  if (!n) {
    free(no);
    return;
  }
  q = xalloc(sizeof *q * (size_t)n);
  FOR(i, n) {
    area += (b[i].hi.x - b[i].lo.x) * (b[i].hi.y - b[i].lo.y);
    q[i].q = -(b[i].hi.y - b[i].lo.y), q[i].e = i;
  }
  qsort(q, (size_t)n, sizeof *q, cmp_qe);
  W = sqrt(fmax(area, 1e-30)) * 1.12;
  FOR(i, n) W = fmax(W, b[i].hi.x - b[i].lo.x);
  gap *= W;
  FOR(i, n) {
    Box2 *z = &b[q[i].e];
    double w = z->hi.x - z->lo.x, h = z->hi.y - z->lo.y;
    if (x > 0 && x + w > W * 1.0001) x = 0, y += row + gap, row = 0;
    z->at = v2(x, y);
    x += w + gap;
    most = fmax(most, x - gap);
    row = fmax(row, h);
  }
  s = 1 / fmax(fmax(most, y + row), 1e-30);
  FOR(f, m->nf) if (!sel || m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
        const Box2 *z = &b[no[isl[k]] - 1];
        m->uv[k] = v2((m->uv[k].x - z->lo.x + z->at.x) * s, (m->uv[k].y - z->lo.y + z->at.y) * s);
      }
  free(b), free(q), free(no);
}
static void uv_smart(PMesh *m, double lim, int sel, double gap) {            /* pieces that look the same way, flattened along their normal */
  Adj a = adj_make(m);
  int *u = uf_new(m->nf), *isl = xalloc(sizeof(int) * (size_t)(m->nc + 1)), *st = xalloc(sizeof(int) * (size_t)(m->nf + 1)), *own = xalloc(sizeof(int) * (size_t)(m->nf + 1)), k;
  V3 *n = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  pm_uv_on(m);
  FOR(f, m->nf) n[f] = pm_normal(m, f);
  FOR(f, m->nf) if (!own[f] && (!sel || m->ff[f] & SEL)) {   /* grow from the first face as long as the direction is kept */
    int h = 0, t = 0;
    V3 sum = pm_area(m, f), dir = n[f];
    Frame fr;
    own[f] = f + 1;
    st[t++] = f;
    while (h < t) {
      int g = st[h++];
      for (k = m->fo[g]; k < m->fo[g + 1]; k++) FOR(j, EN_(&a, a.ce[k])) {
        int o = a.cf[a.ec[a.eo[a.ce[k]] + j]];
        if (own[o] || (sel && !(m->ff[o] & SEL)) || m->e[a.ce[k]].f & SEAM || vdot(n[o], dir) < cos(lim)) continue;
        own[o] = f + 1;
        st[t++] = o;
        sum = vadd(sum, pm_area(m, o));
        if (vlen(sum) > 1e-12) dir = vdot(vnorm(sum), n[f]) > cos(lim) ? vnorm(sum) : dir;
      }
    }
    fr = frame_of(v3(0, 0, 0), dir);
    {                                                        /* turned to the box of least area */
      double best = 1e300, turn = 0;
      FOR(z, 18) {
        double c = cos(z * M_PI / 36), s = sin(z * M_PI / 36), x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300, A;
        FOR(i, t) for (k = m->fo[st[i]]; k < m->fo[st[i] + 1]; k++) {
          V2 p = fr_uv(&fr, m->v[m->c[k]]);
          double x = p.x * c - p.y * s, y = p.x * s + p.y * c;
          x0 = fmin(x0, x), x1 = fmax(x1, x), y0 = fmin(y0, y), y1 = fmax(y1, y);
        }
        A = (x1 - x0) * (y1 - y0);
        if (A < best * .9999) best = A, turn = z * M_PI / 36;
      }
      FOR(i, t) for (k = m->fo[st[i]]; k < m->fo[st[i] + 1]; k++) {
        V2 p = fr_uv(&fr, m->v[m->c[k]]);
        m->uv[k] = v2(p.x * cos(turn) - p.y * sin(turn), p.x * sin(turn) + p.y * cos(turn));
        isl[k] = f;
      }
    }
  }
  uv_pack(m, isl, gap, sel);
  adj_free(&a);
  free(u), free(isl), free(st), free(own), free(n);
}
/* least squares conformal maps (Levy and others 2002) of every piece between seams, by conjugate gradients */
static void uv_unwrap(PMesh *m, int sel, double gap) {
  Adj a = adj_make(m);
  int *u = uf_new(m->nc), *pc = uf_new(m->nf), *id = xalloc(sizeof(int) * (size_t)(m->nc + 1)), nv = 0, (*t)[4], nt = pm_tris(m, &t), *isl = xalloc(sizeof(int) * (size_t)(m->nc + 1)), k;
  double *x, *r, *p, *q, (*co)[6], rr;
  unsigned char *pin;
  V3 *P;
  pm_uv_on(m);
  FOR(e, m->ne) if (EN_(&a, e) == 2 && !(m->e[e].f & SEAM)) {
    int c1 = a.ec[a.eo[e]], c2 = a.ec[a.eo[e] + 1], f = a.cf[c1], g = a.cf[c2];
    if (sel && !(m->ff[f] & m->ff[g] & SEL)) continue;
    uf_join(pc, f, g);
    if (m->c[c1] == m->c[c2]) uf_join(u, c1, c2), uf_join(u, NEXTC(m, f, c1), NEXTC(m, g, c2));
    else uf_join(u, c1, NEXTC(m, g, c2)), uf_join(u, NEXTC(m, f, c1), c2);
  }
  FOR(i, m->nc) if (uf_find(u, i) == i) id[i] = nv++;
  FOR(i, m->nc) id[i] = id[uf_find(u, i)], isl[i] = uf_find(pc, a.cf[i]);
  x = xalloc(16 * (size_t)(nv + 1)), r = xalloc(16 * (size_t)(nv + 1)), p = xalloc(16 * (size_t)(nv + 1)), q = xalloc(16 * (size_t)(nv + 1)), pin = xalloc((size_t)nv + 1), P = xalloc(sizeof(V3) * (size_t)(nv + 1)), co = xalloc(sizeof *co * (size_t)(nt + 1));
  FOR(i, m->nc) P[id[i]] = m->v[m->c[i]];
  {                                                          /* two pins in every piece: its ends along the longest axis */
    int *lo = xalloc(sizeof(int) * (size_t)(m->nf + 1)), *hi = xalloc(sizeof(int) * (size_t)(m->nf + 1));
    V3 *bl = xalloc(sizeof(V3) * (size_t)(m->nf + 1)), *bh = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
    FOR(f, m->nf) bl[f] = v3(1e300, 1e300, 1e300), bh[f] = vmul(bl[f], -1), lo[f] = hi[f] = -1;
    FOR(i, m->nc) FOR(z, 3) *compp(&bl[isl[i]], z) = fmin(comp(bl[isl[i]], z), comp(P[id[i]], z)), *compp(&bh[isl[i]], z) = fmax(comp(bh[isl[i]], z), comp(P[id[i]], z));
    FOR(i, m->nc) {
      int f = isl[i], ax = 0;
      V3 d = vsub(bh[f], bl[f]);
      if (d.y > comp(d, ax)) ax = 1;
      if (d.z > comp(d, ax)) ax = 2;
      if (lo[f] < 0 || comp(P[id[i]], ax) < comp(P[lo[f]], ax)) lo[f] = id[i];
      if (hi[f] < 0 || comp(P[id[i]], ax) > comp(P[hi[f]], ax)) hi[f] = id[i];
    }
    FOR(f, m->nf) if (lo[f] >= 0) {
      pin[lo[f]] = pin[hi[f]] = 1;
      x[hi[f] * 2] = vdist(P[lo[f]], P[hi[f]]);
    }
    free(lo), free(hi), free(bl), free(bh);
  }
  FOR(i, nt) {                                               /* rows: complex weight of each corner over the root of the area */
    V3 A = P[id[t[i][0]]], B = P[id[t[i][1]]], C = P[id[t[i][2]]], X = vnorm(vsub(B, A)), N = vcross(X, vsub(C, A)), Y = vcross(vnorm(N), X);
    double x1 = vdist(B, A), x2 = vdot(vsub(C, A), X), y2 = vdot(vsub(C, A), Y), s = 1 / sqrt(fmax(x1 * y2, 1e-20));
    co[i][0] = (x2 - x1) * s, co[i][1] = y2 * s, co[i][2] = -x2 * s, co[i][3] = -y2 * s, co[i][4] = x1 * s, co[i][5] = 0;
    if (x1 * y2 < 1e-18) memset(co[i], 0, sizeof co[i]);
  }
#define APPLY(in, out) do { memset(out, 0, 16 * (size_t)nv); FOR(i_, nt) { double re = 0, im = 0; FOR(j_, 3) { const double *w_ = co[i_] + j_ * 2, *z_ = (in) + 2 * id[t[i_][j_]]; re += w_[0] * z_[0] - w_[1] * z_[1], im += w_[0] * z_[1] + w_[1] * z_[0]; } FOR(j_, 3) { const double *w_ = co[i_] + j_ * 2; double *z_ = (out) + 2 * id[t[i_][j_]]; z_[0] += w_[0] * re + w_[1] * im, z_[1] += w_[0] * im - w_[1] * re; } } FOR(i_, nv) if (pin[i_]) (out)[i_ * 2] = (out)[i_ * 2 + 1] = 0; } while (0)
  APPLY(x, r);
  rr = 0;
  FOR(i, nv * 2) r[i] = -r[i], p[i] = r[i], rr += r[i] * r[i];
  {
    double r0 = rr;
    FOR(it, MIN(nv * 4 + 50, 4000)) {
      double pq = 0, al, rn = 0;
      if (rr <= r0 * 1e-16 || rr < 1e-28) break;
      APPLY(p, q);
      FOR(i, nv * 2) pq += p[i] * q[i];
      if (pq <= 0) break;
      al = rr / pq;
      FOR(i, nv * 2) x[i] += al * p[i], r[i] -= al * q[i], rn += r[i] * r[i];
      FOR(i, nv * 2) p[i] = r[i] + p[i] * rn / rr;
      rr = rn;
    }
  }
#undef APPLY
  {                                                          /* every piece at its true size */
    double *A3 = xalloc(8 * (size_t)(m->nf + 1)), *A2 = xalloc(8 * (size_t)(m->nf + 1));
    FOR(i, nt) {
      const double *A = x + 2 * id[t[i][0]], *B = x + 2 * id[t[i][1]], *C = x + 2 * id[t[i][2]];
      A3[isl[t[i][0]]] += vlen(vcross(vsub(P[id[t[i][1]]], P[id[t[i][0]]]), vsub(P[id[t[i][2]]], P[id[t[i][0]]])));
      A2[isl[t[i][0]]] += fabs((B[0] - A[0]) * (C[1] - A[1]) - (B[1] - A[1]) * (C[0] - A[0]));
    }
    FOR(f, m->nf) if (!sel || m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) {
          double s = sqrt(A3[isl[k]] / fmax(A2[isl[k]], 1e-30));
          m->uv[k] = v2(x[id[k] * 2] * s, x[id[k] * 2 + 1] * s);
        }
    free(A3), free(A2);
  }
  uv_pack(m, isl, gap, sel);
  adj_free(&a);
  free(u), free(pc), free(id), free(t), free(isl), free(x), free(r), free(p), free(q), free(pin), free(P), free(co);
}

/* ── editing by name ───────────────────────────────────────────────── */
static uint32_t rnd_(uint32_t *s) {
  *s ^= *s << 13, *s ^= *s >> 17, *s ^= *s << 5;
  return *s;
}
static double rnd01(uint32_t *s) {
  return rnd_(s) / 4294967296.;
}
static int j_mat(const J *j, const char *key, Mat *m) {      /* 12 or 16 numbers, row by row */
  double v[16];
  if (j_vec(j, key, v, 16) < 12) return 0;
  memcpy(m->m, v, sizeof m->m);
  return 1;
}
static double falloff(double t, int kind) {                  /* 1 at the middle, 0 at the rim */
  t = CLAMP(1 - t, 0, 1);
  return kind == 1 ? sqrt(t * (2 - t)) : kind == 2 ? sqrt(t) : kind == 3 ? t * t : kind == 4 ? t : kind == 5 ? 1 : t * t * (3 - 2 * t);
}
static int count_sel(const PMesh *m) {
  int n = 0;
  FOR(i, m->nv) n += m->vf[i] & SEL;
  return n;
}
static void sel_grow(PMesh *m, int more) {
  unsigned char *t = xdup(m->vf, (size_t)m->nv);
  FOR(e, m->ne) {
    int a = m->e[e].a, b = m->e[e].b;
    if (more && (m->vf[a] | m->vf[b]) & SEL) t[a] |= SEL, t[b] |= SEL;
    if (!more && !(m->vf[a] & m->vf[b] & SEL)) t[a] &= ~SEL, t[b] &= ~SEL;
  }
  memcpy(m->vf, t, (size_t)m->nv);
  free(t);
  pm_flush(m, 0);
}
static void merge_to(PMesh *m, const int *grp, const V3 *co) {               /* vertices with the same group (>= 0) become one at co[group] */
  int *map = xalloc(sizeof(int) * (size_t)(m->nv + 1)), nv = 0, *at = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  V3 *pos = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  FOR(i, m->nv) if (grp[i] < 0) pos[nv] = m->v[i], map[i] = nv++;
    else {
      if (!at[grp[i]]) pos[nv] = co[grp[i]], at[grp[i]] = ++nv;
      map[i] = at[grp[i]] - 1;
    }
  pm_remap(m, map, nv, pos);
  free(map), free(at), free(pos);
}
int mesh_op(PMesh *m, const char *op, const J *g, char *err, size_t cap) {
#define IS(x) (!strcmp(op, x))
  int mode = (int)j_num(g, "mode", 0), n = 0, k, ok = 1, ns = count_sel(m);
  Adj a;
  if (cap) *err = 0;
  if (IS("select_all")) {
    const char *q = j_str(g, "action", "SELECT");
    if (!strcmp(q, "TOGGLE")) q = ns ? "DESELECT" : "SELECT";
    if (!strcmp(q, "INVERT")) {
      if (mode == 2) FOR(i, m->nf) m->ff[i] ^= SEL;
      else if (mode == 1) FOR(i, m->ne) m->e[i].f ^= SEL;
      else FOR(i, m->nv) m->vf[i] ^= SEL;
      pm_flush(m, mode);
    }
    else pm_sel_all(m, !strcmp(q, "SELECT"));
    return 1;
  }
  if (IS("select_linked")) {
    int *u = uf_new(m->nv);
    unsigned char *on = xalloc((size_t)m->nv + 1);
    FOR(e, m->ne) uf_join(u, m->e[e].a, m->e[e].b);
    FOR(i, m->nv) if (m->vf[i] & SEL) on[uf_find(u, i)] = 1;
    FOR(i, m->nv) if (on[uf_find(u, i)]) m->vf[i] |= SEL;
    free(u), free(on);
    pm_flush(m, 0);
    return 1;
  }
  if (IS("select_more") || IS("select_less")) {
    sel_grow(m, op[7] == 'm');
    return 1;
  }
  if (IS("select_loop") || IS("select_ring")) {              /* from edge e, or from all selected ones */
    unsigned char *mk = xalloc((size_t)m->ne + 1);
    int e = (int)j_num(g, "edge", -1);
    a = adj_make(m);
    FOR(i, m->ne) if (e >= 0 ? i == e : m->e[i].f & SEL) {
      if (op[7] == 'l') pm_loop(m, &a, i, mk);
      else pm_ring(m, &a, i, mk);
    }
    if (!j_num(g, "extend", 0)) pm_sel_all(m, 0);
    FOR(i, m->ne) if (mk[i]) m->e[i].f |= SEL, n++;
    adj_free(&a);
    free(mk);
    pm_flush(m, 1);
    return n > 0;
  }
  if (IS("select_non_manifold")) {
    a = adj_make(m);
    pm_sel_all(m, 0);
    FOR(i, m->ne) if (EN_(&a, i) != 2) m->e[i].f |= SEL, n++;
    adj_free(&a);
    pm_flush(m, 1);
    return 1;
  }
  if (IS("select_random")) {
    uint32_t s = (uint32_t)j_num(g, "seed", 0) * 7919 + 12345;
    double r = j_num(g, "ratio", .5);
    if (mode == 2) FOR(i, m->nf) m->ff[i] = (unsigned char)(rnd01(&s) < r ? m->ff[i] | SEL : m->ff[i] & ~SEL);
    else FOR(i, m->nv) m->vf[i] = (unsigned char)(rnd01(&s) < r ? m->vf[i] | SEL : m->vf[i] & ~SEL);
    pm_flush(m, mode == 2 ? 2 : 0);
    return 1;
  }
  if (IS("select_face_by_sides")) {
    n = (int)j_num(g, "number", 4);
    FOR(f, m->nf) if (FN(m, f) == n) m->ff[f] |= SEL;
      else m->ff[f] &= ~SEL;
    pm_flush(m, 2);
    return 1;
  }
  if (IS("select_coplanar") || IS("select_similar")) {
    double c = cos(j_num(g, "angle", .02));
    V3 *nn = NULL;
    FOR(f, m->nf) if (m->ff[f] & SEL) PUSH(nn, n, pm_normal(m, f));
    FOR(f, m->nf) FOR(i, MIN(n, 64)) if (vdot(nn[i], pm_normal(m, f)) >= c) m->ff[f] |= SEL;
    free(nn);
    pm_flush(m, 2);
    return n > 0;
  }
  if (IS("shade_smooth") || IS("shade_flat") || IS("shade_auto")) {
    double c = cos(j_num(g, "angle", 30 * DEG));
    FOR(f, m->nf) m->ff[f] = (unsigned char)(op[6] == 'f' ? m->ff[f] & ~SMOOTH : m->ff[f] | SMOOTH);
    if (op[6] == 'a') {
      a = adj_make(m);
      FOR(e, m->ne) if (EN_(&a, e) == 2) {
        if (vdot(pm_normal(m, a.cf[a.ec[a.eo[e]]]), pm_normal(m, a.cf[a.ec[a.eo[e] + 1]])) < c) m->e[e].f |= SHARP;
        else m->e[e].f &= ~SHARP;
      }
      adj_free(&a);
    }
    m->gen = stamp();
    return 1;
  }
  if (IS("edge_face_add")) return pm_fill(m) ? 1 : (snprintf(err, cap, _("Select 2 or more vertices, or a closed row of edges")), 0);
  if (IS("uv_smart_project") || IS("uv_unwrap") || IS("uv_pack")) {
    int sel = (int)j_num(g, "selected", 0);
    if (!m->nf) NO(_("There are no faces"));
    if (op[3] == 's') uv_smart(m, j_num(g, "angle", 66 * DEG), sel, j_num(g, "margin", .01));
    else if (op[3] == 'u') uv_unwrap(m, sel, j_num(g, "margin", .01));
    else {
      int *u = uf_new(m->nc), *isl = xalloc(sizeof(int) * (size_t)(m->nc + 1));
      pm_uv_on(m);
      a = adj_make(m);
      FOR(e, m->ne) if (EN_(&a, e) == 2) {
        int c1 = a.ec[a.eo[e]], c2 = a.ec[a.eo[e] + 1], d1 = NEXTC(m, a.cf[c1], c1), d2 = NEXTC(m, a.cf[c2], c2);
        if (m->c[c1] != m->c[c2] && fabs(m->uv[c1].x - m->uv[d2].x) + fabs(m->uv[c1].y - m->uv[d2].y) + fabs(m->uv[d1].x - m->uv[c2].x) + fabs(m->uv[d1].y - m->uv[c2].y) < 1e-6) uf_join(u, c1, c2);
      }
      FOR(f, m->nf) for (k = m->fo[f] + 1; k < m->fo[f + 1]; k++) uf_join(u, k, m->fo[f]);
      FOR(i, m->nc) isl[i] = uf_find(u, i);
      uv_pack(m, isl, j_num(g, "margin", .01), sel);
      adj_free(&a);
      free(u), free(isl);
    }
    m->gen = stamp();
    return 1;
  }
  if (IS("uv_cube") || IS("uv_cylinder") || IS("uv_sphere") || IS("uv_reset")) {
    int sel = (int)j_num(g, "selected", 0);
    double s = fmax(j_num(g, "size", 1), 1e-9);
    V3 lo, hi, c;
    pm_uv_on(m);
    pm_bounds(m, &lo, &hi);
    c = vmul(vadd(lo, hi), .5);
    FOR(f, m->nf) if (!sel || m->ff[f] & SEL) {
      V3 q = pm_normal(m, f), mid = vsub(pm_center(m, f), c);
      int ax = fabs(q.x) > fabs(q.y) ? fabs(q.x) > fabs(q.z) ? 0 : 2 : fabs(q.y) > fabs(q.z) ? 1 : 2, i = 0, l = FN(m, f);
      double am = atan2(mid.y, mid.x);
      for (k = m->fo[f]; k < m->fo[f + 1]; k++, i++) {
        V3 p = m->v[m->c[k]], d = vsub(p, c);
        if (op[3] == 'r') m->uv[k] = l == 4 ? v2(i == 1 || i == 2, i > 1) : v2(.5 + .5 * cos(2 * M_PI * i / l), .5 + .5 * sin(2 * M_PI * i / l));
        else if (op[4] == 'u') m->uv[k] = ax == 0 ? v2((q.x > 0 ? p.y : -p.y) / s, p.z / s) : ax == 1 ? v2((q.y > 0 ? -p.x : p.x) / s, p.z / s) : v2(p.x / s, (q.z > 0 ? p.y : -p.y) / s);
        else {
          double t = hypot(d.x, d.y) < 1e-9 ? am : atan2(d.y, d.x);
          while (t - am > M_PI) t -= 2 * M_PI;
          while (t - am < -M_PI) t += 2 * M_PI;
          m->uv[k] = v2(t / (2 * M_PI) + .5, op[3] == 's' ? acos(CLAMP(-d.z / fmax(vlen(d), 1e-12), -1, 1)) / M_PI : (p.z - lo.z) / fmax(hi.z - lo.z, 1e-12));
        }
      }
    }
    m->gen = stamp();
    return 1;
  }
  if (IS("convex_hull")) return pm_hull(m) ? 1 : (snprintf(err, cap, _("There are no points that make a solid")), 0);
  if (IS("decimate")) {
    pm_decimate(m, j_num(g, "ratio", .5));
    return 1;
  }
  if (IS("remesh")) return pm_remesh(m, j_num(g, "voxel_size", .1)) ? 1 : (snprintf(err, cap, _("There is no closed shape")), 0);
  if (IS("subsurf")) {
    FOR(i, (int)CLAMP(j_num(g, "levels", 1), 0, 6)) pm_subsurf(m, (int)j_num(g, "simple", 0));
    return 1;
  }
  if (IS("triangulate")) {
    pm_triangulate(m, 0, 3);
    return 1;
  }
  if (IS("solidify")) {
    pm_solidify(m, j_num(g, "thickness", .01), j_num(g, "offset", -1), 1, 1, 0);
    return 1;
  }
  if (IS("wireframe")) {
    pm_wireframe(m, j_num(g, "thickness", .02), 0);
    return 1;
  }
  if (IS("reveal")) {
    FOR(i, m->nv) if (m->vf[i] & HIDE) m->vf[i] = (unsigned char)((m->vf[i] & ~HIDE) | SEL);
    FOR(i, m->nf) m->ff[i] &= ~HIDE;
    pm_flush(m, 0);
    return 1;
  }
  if (IS("bisect")) {
    double co[3] = {0}, no[3] = { 0, 0, 1 };
    j_vec(g, "co", co, 3), j_vec(g, "no", no, 3);
    pm_bisect(m, V3A(co), V3A(no), j_num(g, "clear_outer", 0) ? -1 : j_num(g, "clear_inner", 0) ? 1 : 0, (int)j_num(g, "fill", 0), (int)j_num(g, "selected", 0));
    return 1;
  }
  if (IS("symmetrize")) {
    int ax = (int)CLAMP(j_num(g, "axis", 0), 0, 2), neg = (int)j_num(g, "negative", 0);
    V3 z = v3(0, 0, 0);
    *compp(&z, ax) = neg ? -1 : 1;
    pm_bisect(m, v3(0, 0, 0), z, 1, 0, 0);
    pm_mirror(m, ax, 1e-6, NULL, NULL);
    pm_sel_all(m, 1);
    return 1;
  }
  if (IS("loopcut")) {
    int e = (int)j_num(g, "edge", -1), *cut, v0 = m->nv, nc = (int)CLAMP(j_num(g, "cuts", 1), 1, 100);
    unsigned char *mk;
    if (e < 0 || e >= m->ne) NO(_("There are no edges to cut"));
    a = adj_make(m);
    mk = xalloc((size_t)m->ne + 1), cut = xalloc(sizeof(int) * (size_t)(m->ne + 1));
    if (EN_(&a, e)) pm_ring(m, &a, e, mk);
    mk[e] = 1;
    FOR(i, m->ne) if (mk[i]) cut[i] = nc;
    adj_free(&a);
    pm_sel_all(m, 0);
    pm_split(m, cut, CLAMP(j_num(g, "slide", 0), -.999, .999), j_num(g, "smoothness", 0));
    FOR(i, m->ne) {                                          /* the new loops, without the steps between them */
      int p = m->e[i].a, q = m->e[i].b;
      m->e[i].f = (unsigned char)((m->e[i].f & ~SEL) | (p >= v0 && q >= v0 && (p - v0) / nc != (q - v0) / nc ? SEL : 0));
    }
    FOR(f, m->nf) m->ff[f] &= ~SEL;
    free(mk), free(cut);
    return 1;
  }
  if (IS("remove_doubles") && !j_num(g, "selected", 1)) return pm_weld(m, j_num(g, "threshold", 1e-4), 0) || 1;
  if (!ns) NO(_("Nothing is selected"));
  if (IS("extrude") || IS("extrude_faces")) {
    double d[3] = {0};
    V3 q = v3(0, 0, 0), *vn;
    j_vec(g, "value", d, 3);
    ok = IS("extrude") ? pm_extrude(m) : pm_extrude_each(m);
    if (j_num(g, "shrink", 0) != 0) {
      vn = xalloc(sizeof(V3) * (size_t)m->nv);
      FOR(f, m->nf) if (m->ff[f] & SEL) for (k = m->fo[f]; k < m->fo[f + 1]; k++) vn[m->c[k]] = vmad(vn[m->c[k]], pm_normal(m, f), corner_angle(m, f, k));
      FOR(i, m->nv) if (m->vf[i] & SEL) m->v[i] = vmad(m->v[i], vnorm(vn[i]), j_num(g, "shrink", 0));
      free(vn);
    }
    if (j_num(g, "normal", 0) != 0) {                        /* along the mean direction of the faces */
      FOR(f, m->nf) if (m->ff[f] & SEL) q = vadd(q, pm_area(m, f));
      q = vmul(vnorm(q), j_num(g, "normal", 0));
    }
    FOR(i, m->nv) if (m->vf[i] & SEL) m->v[i] = vadd(m->v[i], vadd(q, V3A(d)));
  }
  else if (IS("inset")) {
    FOR(f, m->nf) n += m->ff[f] & SEL;
    if (!n) NO(_("Select faces"));
    pm_inset(m, j_num(g, "thickness", .1), j_num(g, "depth", 0), (int)j_num(g, "use_individual", 0), (int)j_num(g, "use_even_offset", 1));
  }
  else if (IS("bevel")) {
    int verts = !strcmp(j_str(g, "affect", "EDGES"), "VERTICES");
    unsigned char *mk = xalloc((size_t)MAX(m->ne, m->nv) + 1);
    if (verts) FOR(i, m->nv) mk[i] = m->vf[i] & SEL;
    else FOR(i, m->ne) mk[i] = m->e[i].f & SEL;
    ok = pm_bevel(m, mk, j_num(g, "offset", .1), (int)j_num(g, "segments", 1), j_num(g, "profile", .5), verts, (int)j_num(g, "clamp_overlap", 1));
    free(mk);
    if (!ok) NO(_("Select edges between faces"));
  }
  else if (IS("subdivide")) {
    int *cut = xalloc(sizeof(int) * (size_t)(m->ne + 1));
    FOR(e, m->ne) if (m->e[e].f & SEL) cut[e] = (int)CLAMP(j_num(g, "number_cuts", 1), 1, 100), n++;
    if (n) {
      pm_split(m, cut, 0, j_num(g, "smoothness", 0));
      pm_flush(m, 0);
    }
    free(cut);
    if (!n) NO(_("Select edges"));
  }
  else if (IS("merge") || IS("edge_collapse")) {
    const char *t = IS("merge") ? j_str(g, "type", "CENTER") : "COLLAPSE";
    int *grp = xalloc(sizeof(int) * (size_t)m->nv);
    V3 *co = xalloc(sizeof(V3) * (size_t)m->nv);
    double c[3] = {0};
    if (!strcmp(t, "COLLAPSE")) {
      int *u = uf_new(m->nv), *cn = xalloc(sizeof(int) * (size_t)m->nv);
      FOR(e, m->ne) if (m->e[e].f & SEL) uf_join(u, m->e[e].a, m->e[e].b);
      FOR(i, m->nv) if (m->vf[i] & SEL) grp[i] = uf_find(u, i), co[grp[i]] = vadd(co[grp[i]], m->v[i]), cn[grp[i]]++;
        else grp[i] = -1;
      FOR(i, m->nv) if (cn[i]) co[i] = vmul(co[i], 1. / cn[i]);
      free(u), free(cn);
    }
    else {
      V3 s = v3(0, 0, 0);
      int first = -1, last = -1;
      FOR(i, m->nv) {
        grp[i] = m->vf[i] & SEL ? 0 : -1;
        if (grp[i] < 0) continue;
        s = vmad(s, m->v[i], 1. / ns);
        if (first < 0) first = i;
        last = i;
      }
      if (g && j_num(g, "vertex", -1) >= 0) last = first = (int)CLAMP(j_num(g, "vertex", 0), 0, m->nv - 1);
      if (!strcmp(t, "FIRST")) s = m->v[first];
      if (!strcmp(t, "LAST")) s = m->v[last];
      if (!strcmp(t, "CURSOR") && j_vec(g, "co", c, 3)) s = V3A(c);
      co[0] = s;
    }
    merge_to(m, grp, co);
    free(grp), free(co);
    pm_flush(m, 0);
  }
  else if (IS("remove_doubles")) {
    n = pm_weld(m, j_num(g, "threshold", 1e-4), 1);
    pm_flush(m, 0);
    snprintf(err, cap, _("Vertices merged: %d"), n);
  }
  else if (IS("delete")) {
    const char *t = j_str(g, "type", "VERT");
    unsigned char *kv = xalloc((size_t)m->nv + 1), *ke = xalloc((size_t)m->ne + 1), *kf = xalloc((size_t)m->nf + 1);
    FOR(i, m->nv) kv[i] = m->vf[i] & SEL;
    FOR(i, m->ne) ke[i] = m->e[i].f & SEL;
    FOR(i, m->nf) kf[i] = m->ff[i] & SEL;
    if (!strcmp(t, "VERT")) pm_cut(m, kv, NULL, NULL, 0);
    else if (!strcmp(t, "EDGE")) pm_cut(m, NULL, ke, NULL, 0);
    else if (!strcmp(t, "ONLY_FACE")) pm_cut(m, NULL, NULL, kf, 1);
    else if (!strcmp(t, "EDGE_FACE")) pm_cut(m, NULL, ke, kf, 1);
    else pm_cut(m, NULL, NULL, kf, 0);
    free(kv), free(ke), free(kf);
    pm_sel_all(m, 0);
  }
  else if (IS("dissolve_verts") || IS("dissolve_edges") || IS("dissolve_faces") || IS("dissolve_limited")) {
    unsigned char *mk = xalloc((size_t)m->ne + 1), *two = xalloc((size_t)m->nv + 1), *lone = xalloc((size_t)m->nv + 1);
    double c = cos(j_num(g, "angle_limit", 5 * DEG));
    a = adj_make(m);
    FOR(e, m->ne) if (EN_(&a, e) == 2) {
      int f = a.cf[a.ec[a.eo[e]]], h = a.cf[a.ec[a.eo[e] + 1]];
      const Ed *q = &m->e[e];
      if (IS("dissolve_verts")) mk[e] = (m->vf[q->a] | m->vf[q->b]) & SEL;
      else if (IS("dissolve_edges")) mk[e] = q->f & SEL;
      else if (IS("dissolve_faces")) mk[e] = m->ff[f] & m->ff[h] & SEL;
      else mk[e] = (q->f & SEL) && m->fm[f] == m->fm[h] && vdot(pm_normal(m, f), pm_normal(m, h)) >= c;
      if (mk[e]) lone[q->a] = lone[q->b] = 1;
    }
    adj_free(&a);
    pm_fuse(m, mk);
    if (IS("dissolve_verts")) FOR(i, m->nv) two[i] = m->vf[i] & SEL;
    else if (IS("dissolve_edges")) memcpy(two, lone, (size_t)m->nv);
    else if (IS("dissolve_limited")) {
      a = adj_make(m);
      FOR(i, m->nv) if (lone[i] && a.wo[i + 1] - a.wo[i] == 2) {
        const Ed *p = &m->e[a.we[a.wo[i]]], *q = &m->e[a.we[a.wo[i] + 1]];
        two[i] = vdot(vnorm(vsub(m->v[i], m->v[p->a == i ? p->b : p->a])), vnorm(vsub(m->v[q->a == i ? q->b : q->a], m->v[i]))) >= c;
      }
      adj_free(&a);
    }
    pm_tidy(m, lone, two);
    free(mk), free(two), free(lone);
    pm_flush(m, IS("dissolve_faces") ? 2 : 0);
  }
  else if (IS("bridge_edge_loops")) {
    if (!pm_bridge(m)) NO(_("Select 2 rows of edges"));
    pm_flush(m, 0);
  }
  else if (IS("quads_convert_to_tris")) pm_triangulate(m, 1, 3), pm_flush(m, 2);
  else if (IS("tris_convert_to_quads")) pm_quads(m, 1, j_num(g, "face_threshold", 40 * DEG)), pm_flush(m, 2);
  else if (IS("normals_make_consistent") || IS("flip_normals")) {
    unsigned char *t = xalloc((size_t)m->nf + 1);
    FOR(f, m->nf) t[f] = m->ff[f] & SEL;
    if (op[0] == 'n') pm_outward(m, 1);
    if (op[0] == 'f' || j_num(g, "inside", 0)) pm_flip(m, t);
    free(t);
  }
  else if (IS("duplicate") || IS("split")) {
    PMesh *b = pm_copy(m);
    unsigned char *kv = xalloc((size_t)m->nv + 1), *kf = xalloc((size_t)m->nf + 1), *ke = xalloc((size_t)m->ne + 1);
    FOR(f, m->nf) kf[f] = !(m->ff[f] & SEL);
    FOR(i, m->nv) kv[i] = !(m->vf[i] & SEL);
    FOR(i, m->ne) ke[i] = !(m->e[i].f & SEL);
    pm_cut(b, kv, NULL, kf, 1);
    if (IS("split")) {
      FOR(f, m->nf) kf[f] = !kf[f];
      pm_cut(m, NULL, NULL, kf, 0);
    }
    pm_sel_all(m, 0);
    pm_append(m, b, NULL, NULL);
    pm_link(m, NULL, NULL);
    pm_flush(m, 0);
    pm_free(b);
    free(kv), free(kf), free(ke);
  }
  else if (IS("vertices_smooth")) pm_smooth(m, j_num(g, "factor", .5), (int)CLAMP(j_num(g, "repeat", 1), 1, 1000), 1, 7);
  else if (IS("shrink_fatten") || IS("randomize")) {
    V3 *q = xalloc(sizeof(V3) * (size_t)m->nv);
    uint32_t s = (uint32_t)j_num(g, "seed", 0) * 7919 + 4711;
    double v = j_num(g, "value", 0);
    pm_vnormals(m, q);
    FOR(i, m->nv) if (m->vf[i] & SEL) m->v[i] = IS("randomize") ? vadd(m->v[i], v3((rnd01(&s) * 2 - 1) * v, (rnd01(&s) * 2 - 1) * v, (rnd01(&s) * 2 - 1) * v)) : vmad(m->v[i], q[i], v);
    free(q);
  }
  else if (IS("transform")) {                                /* m: a matrix; with radius the neighbourhood follows */
    Mat x;
    double r = j_num(g, "radius", 0);
    int kind = (int)j_num(g, "falloff", 0);
    if (!j_mat(g, "m", &x)) NO(_("The matrix is missing"));
    if (r > 0) {
      V3 *sp = NULL;
      FOR(i, m->nv) if (m->vf[i] & SEL) PUSH(sp, n, m->v[i]);
      FOR(i, m->nv) {
        double d = 1e300;
        if (m->vf[i] & SEL) d = 0;
        else FOR(j, n) d = fmin(d, vdist(sp[j], m->v[i]));
        if (d < r) m->v[i] = vmix(m->v[i], mat_pt(&x, m->v[i]), falloff(d / r, kind));
      }
      free(sp);
    }
    else FOR(i, m->nv) if (m->vf[i] & SEL) m->v[i] = mat_pt(&x, m->v[i]);
  }
  else if (IS("spin")) {
    double c[3] = {0}, ax[3] = { 0, 0, 1 }, ang = j_num(g, "angle", M_PI / 2);
    int steps = (int)CLAMP(j_num(g, "steps", 12), 1, 1000), dup = (int)j_num(g, "dupli", 0), v0 = m->nv;
    Mat x;
    j_vec(g, "center", c, 3), j_vec(g, "axis", ax, 3);
    x = mat_rot(V3A(c), vnorm(V3A(ax)), ang / steps / DEG);
    FOR(i, steps) {
      if (dup) mesh_op(m, "duplicate", NULL, err, cap);
      else pm_extrude(m);
      FOR(j, m->nv) if (m->vf[j] & SEL) m->v[j] = mat_pt(&x, m->v[j]);
    }
    (void)v0;
    if (!dup && fabs(fabs(ang) - 2 * M_PI) < 1e-6) {
      pm_sel_all(m, 1);
      pm_weld(m, 1e-5, 0);
      pm_flush(m, 0);
    }
  }
  else if (IS("poke")) {
    int nf = m->nf;
    unsigned char *kf = xalloc((size_t)m->nf + 1);
    FOR(f, nf) if (m->ff[f] & SEL) {
      int l = FN(m, f), c = pm_vert(m, vmad(pm_center(m, f), pm_normal(m, f), j_num(g, "offset", 0)), SEL);
      kf[f] = 1;
      FOR(i, l) {
        int t[3] = { m->c[m->fo[f] + i], m->c[m->fo[f] + (i + 1) % l], c }, o = pm_fc(m, 3, t, m->fm[f], m->ff[f]);
        pm_corner(m, o, m, m->fo[f] + i, -1, 0), pm_corner(m, o + 1, m, m->fo[f] + (i + 1) % l, -1, 0), pm_corner(m, o + 2, m, m->fo[f], m->fo[f] + l / 2, .5);
      }
      n++;
    }
    if (n) {
      pm_link(m, NULL, NULL);
      kf = xrealloc(kf, (size_t)m->nf + 1);
      memset(kf + nf, 0, (size_t)(m->nf - nf));
      pm_cut(m, NULL, NULL, kf, 1);
      pm_flush(m, 0);
    }
    free(kf);
    if (!n) NO(_("Select faces"));
  }
  else if (IS("vert_connect_path")) {                        /* two selected corners of a face that are no neighbours */
    int nf = m->nf;
    PMesh *o = pm_like(m);
    FOR(i, m->nv) pm_vert(o, m->v[i], m->vf[i]);
    FOR(f, nf) {
      int at[2] = {0}, c = 0, l = FN(m, f), s = m->fo[f];
      FOR(i, l) if (m->vf[m->c[s + i]] & SEL) {
        if (c < 2) at[c] = i;
        c++;
      }
      if (c == 2 && at[1] - at[0] > 1 && at[0] + l - at[1] > 1) {
        FOR(z, 2) {
          int from = at[z], to = at[!z] + (z ? l : 0), w = to - from + 1, *t = xalloc(sizeof(int) * (size_t)w), q;
          FOR(i, w) t[i] = m->c[s + (from + i) % l];
          q = pm_fc(o, w, t, m->fm[f], m->ff[f]);
          FOR(i, w) pm_corner(o, q + i, m, s + (from + i) % l, -1, 0);
          free(t);
        }
        n++;
      }
      else {
        int q = pm_fc(o, l, m->c + s, m->fm[f], m->ff[f]);
        FOR(i, l) pm_corner(o, q + i, m, s + i, -1, 0);
      }
    }
    FOR(e, m->ne) if (m->e[e].f & LOOSE) pm_eadd(o, m->e[e].a, m->e[e].b, m->e[e].f, 0);
    pm_link(o, m, NULL);
    pm_take(m, o);
    pm_flush(m, 0);
    if (!n) NO(_("Select 2 vertices of the same face that are not neighbours"));
  }
  else if (IS("mark_seam") || IS("mark_sharp")) {
    int bit = op[6] == 'e' ? SEAM : SHARP;
    bit = IS("mark_seam") ? SEAM : SHARP;
    FOR(e, m->ne) if (m->e[e].f & SEL) m->e[e].f = (unsigned char)(j_num(g, "clear", 0) ? m->e[e].f & ~bit : m->e[e].f | bit);
  }
  else if (IS("edge_crease")) {
    FOR(e, m->ne) if (m->e[e].f & SEL) m->e[e].crease = (float)CLAMP(j_num(g, "value", 1), 0, 1);
  }
  else if (IS("material_slot_assign")) {
    FOR(f, m->nf) if (m->ff[f] & SEL) m->fm[f] = (short)CLAMP(j_num(g, "slot", 0), 0, 32767);
  }
  else if (IS("faces_shade_smooth") || IS("faces_shade_flat")) {
    FOR(f, m->nf) if (m->ff[f] & SEL) m->ff[f] = (unsigned char)(op[12] == 's' ? m->ff[f] | SMOOTH : m->ff[f] & ~SMOOTH);
  }
  else if (IS("hide")) {
    FOR(i, m->nv) if (m->vf[i] & SEL) m->vf[i] |= HIDE;
    FOR(f, m->nf) for (k = m->fo[f]; k < m->fo[f + 1]; k++) if (m->vf[m->c[k]] & HIDE) m->ff[f] |= HIDE;
    pm_sel_all(m, 0);
  }
  else NO(_("Unknown operation: %s"), op);
#undef IS
  m->gen = stamp();
  return ok;
}

/* ── tables ────────────────────────────────────────────────────────── */
#define AXES3 "X|Y|Z"
const TypeD mod_def[] = {
  { "SUBSURF", "Subdivision", { { "levels", "Viewport", P_INT, 1, 0 }, { "render_levels", "Render", P_INT, 2, 0 }, { "subdivision_type", "Kind", P_ENUM, 0, "CATMULL_CLARK|SIMPLE" } } },
  { "MIRROR", "Mirrored repeat", { { "use_axis[0]", "X", P_BOOL, 1, 0 }, { "use_axis[1]", "Y", P_BOOL, 0, 0 }, { "use_axis[2]", "Z", P_BOOL, 0, 0 }, { "mirror_object", "Target", P_OBJ, 0, 0 }, { "use_mirror_merge", "Join by distance", P_BOOL, 1, 0 }, { "merge_threshold", "Merge distance", P_FLOAT, .001, 0 }, { "use_bisect_axis[0]", "Bisect X", P_BOOL, 0, 0 }, { "use_bisect_axis[1]", "Bisect Y", P_BOOL, 0, 0 }, { "use_bisect_axis[2]", "Bisect Z", P_BOOL, 0, 0 }, { "use_clip", "Clip at the mirror", P_BOOL, 0, 0 } } },
  { "ARRAY", "Array", { { "count", "How many", P_INT, 2, 0 }, { "use_relative_offset", "Relative", P_BOOL, 1, 0 }, { "relative_offset_displace[0]", "Relative X", P_FLOAT, 1, 0 }, { "relative_offset_displace[1]", "Relative Y", P_FLOAT, 0, 0 }, { "relative_offset_displace[2]", "Relative Z", P_FLOAT, 0, 0 }, { "use_constant_offset", "Constant", P_BOOL, 0, 0 }, { "constant_offset_displace[0]", "Constant X", P_FLOAT, 1, 0 }, { "constant_offset_displace[1]", "Constant Y", P_FLOAT, 0, 0 }, { "constant_offset_displace[2]", "Constant Z", P_FLOAT, 0, 0 }, { "use_object_offset", "Object", P_BOOL, 0, 0 }, { "offset_object", "Target", P_OBJ, 0, 0 }, { "use_merge_vertices", "Join by distance", P_BOOL, 0, 0 }, { "merge_threshold", "Merge distance", P_FLOAT, .01, 0 } } },
  { "BEVEL", "Bevel", { { "width", "Width", P_FLOAT, .1, 0 }, { "segments", "Segments", P_INT, 1, 0 }, { "limit_method", "Affected edges", P_ENUM, 1, "NONE|ANGLE|WEIGHT|VGROUP" }, { "angle_limit", "Angle", P_ANGLE, .523599, 0 }, { "affect", "Kind", P_ENUM, 1, "VERTICES|EDGES" }, { "profile", "Form", P_FLOAT, .5, 0 }, { "use_clamp_overlap", "Prevent overlap", P_BOOL, 1, 0 } } },
  { "SOLIDIFY", "Solidify", { { "thickness", "Wall thickness", P_FLOAT, .01, 0 }, { "offset", "Offset", P_FLOAT, -1, 0 }, { "use_even_offset", "Even", P_BOOL, 0, 0 }, { "use_rim", "Rim", P_BOOL, 1, 0 }, { "use_rim_only", "Only the rim", P_BOOL, 0, 0 } } },
  { "BOOLEAN", "Boolean", { { "operation", "Boolean operation", P_ENUM, 2, "INTERSECT|UNION|DIFFERENCE" }, { "object", "Target", P_OBJ, 0, 0 } } },
  { "DECIMATE", "Decimate", { { "decimate_type", "How", P_ENUM, 0, "COLLAPSE|DISSOLVE" }, { "ratio", "Share", P_FLOAT, 1, 0 }, { "angle_limit", "Angle", P_ANGLE, .087266, 0 } } },
  { "TRIANGULATE", "Triangulation", { { "min_vertices", "Minimum vertices", P_INT, 4, 0 } } },
  { "SMOOTH", "Smooth", { { "factor", "Factor", P_FLOAT, .5, 0 }, { "iterations", "Iterations", P_INT, 1, 0 }, { "use_x", "X", P_BOOL, 1, 0 }, { "use_y", "Y", P_BOOL, 1, 0 }, { "use_z", "Z", P_BOOL, 1, 0 } } },
  { "DISPLACE", "Displace", { { "strength", "Strength", P_FLOAT, 1, 0 }, { "mid_level", "Mid level", P_FLOAT, .5, 0 }, { "direction", "Direction", P_ENUM, 3, "X|Y|Z|NORMAL|RGB_TO_XYZ" }, { "texture_type", "Texture pattern", P_ENUM, 0, "NONE|CLOUDS|VORONOI|WOOD|MARBLE|MUSGRAVE|STUCCI" }, { "texture_size", "Size", P_FLOAT, .25, 0 }, { "texture_depth", "Fineness", P_INT, 2, 0 }, { "texture_coords", "Coordinates", P_ENUM, 0, "LOCAL|GLOBAL" } } },
  { "SIMPLE_DEFORM", "Simple deform", { { "deform_method", "How", P_ENUM, 0, "TWIST|BEND|TAPER|STRETCH" }, { "angle", "Angle", P_ANGLE, .785398, 0 }, { "factor", "Factor", P_FLOAT, .785398, 0 }, { "deform_axis", "Axis", P_ENUM, 0, AXES3 }, { "limits[0]", "Lower limit", P_FLOAT, 0, 0 }, { "limits[1]", "Upper limit", P_FLOAT, 1, 0 } } },
  { "SCREW", "Screw", { { "angle", "Angle", P_ANGLE, 6.283185, 0 }, { "steps", "Segments", P_INT, 16, 0 }, { "screw_offset", "Advance", P_FLOAT, 0, 0 }, { "axis", "Axis", P_ENUM, 2, AXES3 }, { "iterations", "Times to repeat", P_INT, 1, 0 }, { "use_merge_vertices", "Join by distance", P_BOOL, 1, 0 } } },
  { "WELD", "Weld", { { "merge_threshold", "Distance", P_FLOAT, .001, 0 } } },
  { "REMESH", "Remesh", { { "mode", "How", P_ENUM, 3, "BLOCKS|SMOOTH|SHARP|VOXEL" }, { "voxel_size", "Voxel", P_FLOAT, .1, 0 }, { "use_smooth_shade", "Smoothed", P_BOOL, 0, 0 } } },
  { "WIREFRAME", "Wireframe", { { "thickness", "Wall thickness", P_FLOAT, .02, 0 }, { "use_replace", "Remove the original faces", P_BOOL, 1, 0 } } },
  { "CAST", "Cast", { { "cast_type", "Form", P_ENUM, 0, "SPHERE|CYLINDER|CUBOID" }, { "factor", "Factor", P_FLOAT, .5, 0 }, { "radius", "Range", P_FLOAT, 0, 0 }, { "size", "Extent", P_FLOAT, 0, 0 } } },
  { "WAVE", "Wave", { { "height", "Height", P_FLOAT, .5, 0 }, { "width", "Width", P_FLOAT, 1.5, 0 }, { "narrowness", "Narrowness", P_FLOAT, 1.5, 0 }, { "speed", "Speed", P_FLOAT, .25, 0 }, { "time_offset", "Start", P_FLOAT, 0, 0 }, { "use_x", "X", P_BOOL, 1, 0 }, { "use_y", "Y", P_BOOL, 1, 0 } } },
  { "EDGE_SPLIT", "Edge split", { { "split_angle", "Angle", P_ANGLE, .523599, 0 }, { "use_edge_angle", "By angle", P_BOOL, 1, 0 }, { "use_edge_sharp", "By sharp edges", P_BOOL, 1, 0 } } },
  { "CURVE", "Curve deform", { { "object", "Curve", P_OBJ, 0, 0 }, { "deform_axis", "Axis", P_ENUM, 0, "POS_X|POS_Y|POS_Z|NEG_X|NEG_Y|NEG_Z" } } },
  { "SHRINKWRAP", "Shrinkwrap", { { "target", "Target", P_OBJ, 0, 0 }, { "offset", "Gap", P_FLOAT, 0, 0 } } },
  { "CLOTH", "Swinging cloth and hair", { { "stiffness", "Stiffness", P_FLOAT, 9, 0 }, { "damping", "Damping", P_FLOAT, .3, 0 }, { "gravity", "Gravity", P_FLOAT, 1, 0 }, { "air_damping", "Air", P_FLOAT, .6, 0 }, { "wind[0]", "Wind X", P_FLOAT, 0, 0 }, { "wind[1]", "Wind Y", P_FLOAT, 0, 0 }, { "wind[2]", "Wind Z", P_FLOAT, 0, 0 }, { "turbulence", "Gusts", P_FLOAT, .6, 0 }, { "pin_top", "Fixed above", P_FLOAT, 1, 0 }, { "pin_bottom", "Free below", P_FLOAT, 0, 0 }, { "pin_both", "Fix the lower end", P_BOOL, 0, 0 }, { "use_collision", "Collide with the body", P_BOOL, 1, 0 }, { "resolution", "Fineness", P_INT, 14, 0 }, { "use_fit", "Collide closely with the body", P_BOOL, 0, 0 } } }
};
const int n_mod_def = COUNT(mod_def);
#define TRACK "TRACK_X|TRACK_Y|TRACK_Z|TRACK_NEGATIVE_X|TRACK_NEGATIVE_Y|TRACK_NEGATIVE_Z"
const TypeD con_def[] = {
  { "TRACK_TO", "Track to", { { "target", "Target", P_OBJ, 0, 0 }, { "track_axis", "Axis to point", P_ENUM, 5, TRACK }, { "up_axis", "Up axis", P_ENUM, 1, "UP_X|UP_Y|UP_Z" }, { "influence", "Influence", P_FLOAT, 1, 0 } } },
  { "DAMPED_TRACK", "Damped track", { { "target", "Target", P_OBJ, 0, 0 }, { "track_axis", "Axis to point", P_ENUM, 1, TRACK }, { "influence", "Influence", P_FLOAT, 1, 0 } } },
  { "COPY_LOCATION", "Copy location", { { "target", "Target", P_OBJ, 0, 0 }, { "use_x", "X", P_BOOL, 1, 0 }, { "use_y", "Y", P_BOOL, 1, 0 }, { "use_z", "Z", P_BOOL, 1, 0 }, { "use_offset", "Offset", P_BOOL, 0, 0 }, { "influence", "Influence", P_FLOAT, 1, 0 } } },
  { "COPY_ROTATION", "Copy rotation", { { "target", "Target", P_OBJ, 0, 0 }, { "influence", "Influence", P_FLOAT, 1, 0 } } },
  { "COPY_SCALE", "Copy scale", { { "target", "Target", P_OBJ, 0, 0 }, { "influence", "Influence", P_FLOAT, 1, 0 } } },
  { "FOLLOW_PATH", "Follow path", { { "target", "Curve", P_OBJ, 0, 0 }, { "offset", "Offset", P_FLOAT, 0, 0 }, { "offset_factor", "Position 0-1", P_FLOAT, 0, 0 }, { "use_fixed_location", "Fixed position", P_BOOL, 0, 0 }, { "use_curve_follow", "Follow the direction", P_BOOL, 0, 0 }, { "influence", "Influence", P_FLOAT, 1, 0 } } }
};
const int n_con_def = COUNT(con_def);
#define BLEND "MIX|DARKEN|MULTIPLY|BURN|LIGHTEN|SCREEN|DODGE|ADD|OVERLAY|SOFT_LIGHT|LINEAR_LIGHT|DIFFERENCE|EXCLUSION|SUBTRACT|DIVIDE|HUE|SATURATION|COLOR|VALUE"
#define GREY(v) { v, v, v, 1 }
#define VEC_ { "Vector", P_VEC, {0} }
#define NRM_ { "Normal", P_VEC, {0} }
const NodeD node_def[] = {
  { "ShaderNodeOutputMaterial", "OUTPUT_MATERIAL", "Material output", "", { { "Surface", P_SHADER, {0} }, { "Volume", P_SHADER, {0} }, { "Displacement", P_VEC, {0} } }, {{0}} },
  { "ShaderNodeOutputWorld", "OUTPUT_WORLD", "World output", "", { { "Surface", P_SHADER, {0} }, { "Volume", P_SHADER, {0} } }, {{0}} },
  { "ShaderNodeBsdfPrincipled", "BSDF_PRINCIPLED", "Principled BSDF", "BSDF", { { "Base Color", P_COLOR, GREY(.8) }, { "Metallic", P_FLOAT, {0} }, { "Roughness", P_FLOAT, { .5 } }, { "IOR", P_FLOAT, { 1.5 } }, { "Alpha", P_FLOAT, { 1 } }, NRM_, { "Diffuse Roughness", P_FLOAT, {0} }, { "Subsurface Weight", P_FLOAT, {0} }, { "Subsurface Radius", P_VEC, { 1, .2, .1 } }, { "Subsurface Scale", P_FLOAT, { .05 } }, { "Specular IOR Level", P_FLOAT, { .5 } }, { "Specular Tint", P_COLOR, GREY(1) }, { "Anisotropic", P_FLOAT, {0} }, { "Anisotropic Rotation", P_FLOAT, {0} }, { "Transmission Weight", P_FLOAT, {0} }, { "Coat Weight", P_FLOAT, {0} }, { "Coat Roughness", P_FLOAT, { .03 } }, { "Coat IOR", P_FLOAT, { 1.5 } }, { "Coat Tint", P_COLOR, GREY(1) }, { "Sheen Weight", P_FLOAT, {0} }, { "Sheen Roughness", P_FLOAT, { .5 } }, { "Sheen Tint", P_COLOR, GREY(1) }, { "Emission Color", P_COLOR, GREY(1) }, { "Emission Strength", P_FLOAT, {0} } }, {{0}} },
  { "ShaderNodeEmission", "EMISSION", "Emission", "Emission", { { "Color", P_COLOR, GREY(1) }, { "Strength", P_FLOAT, { 1 } } }, {{0}} },
  { "ShaderNodeBackground", "BACKGROUND", "Background", "Background", { { "Color", P_COLOR, GREY(.8) }, { "Strength", P_FLOAT, { 1 } } }, {{0}} },
  { "ShaderNodeBsdfDiffuse", "BSDF_DIFFUSE", "Diffuse", "BSDF", { { "Color", P_COLOR, GREY(.8) }, { "Roughness", P_FLOAT, {0} }, NRM_ }, {{0}} },
  { "ShaderNodeBsdfAnisotropic", "BSDF_GLOSSY", "Glossy", "BSDF", { { "Color", P_COLOR, GREY(.8) }, { "Roughness", P_FLOAT, { .5 } }, { "Anisotropy", P_FLOAT, {0} }, { "Rotation", P_FLOAT, {0} }, NRM_ }, {{0}} },
  { "ShaderNodeBsdfGlass", "BSDF_GLASS", "Glass", "BSDF", { { "Color", P_COLOR, GREY(1) }, { "Roughness", P_FLOAT, {0} }, { "IOR", P_FLOAT, { 1.5 } }, NRM_ }, {{0}} },
  { "ShaderNodeBsdfRefraction", "BSDF_REFRACTION", "Refraction", "BSDF", { { "Color", P_COLOR, GREY(1) }, { "Roughness", P_FLOAT, {0} }, { "IOR", P_FLOAT, { 1.5 } }, NRM_ }, {{0}} },
  { "ShaderNodeBsdfTranslucent", "BSDF_TRANSLUCENT", "Translucent", "BSDF", { { "Color", P_COLOR, GREY(.8) }, NRM_ }, {{0}} },
  { "ShaderNodeBsdfTransparent", "BSDF_TRANSPARENT", "Transmission", "BSDF", { { "Color", P_COLOR, GREY(1) } }, {{0}} },
  { "ShaderNodeSubsurfaceScattering", "SUBSURFACE_SCATTERING", "SSS", "BSSRDF", { { "Color", P_COLOR, GREY(.8) }, { "Scale", P_FLOAT, { .05 } }, { "Radius", P_VEC, { 1, .2, .1 } }, NRM_ }, {{0}} },
  { "ShaderNodeMixShader", "MIX_SHADER", "Mix shader", "Shader", { { "Fac", P_FLOAT, { .5 } }, { "Shader", P_SHADER, {0} }, { "Shader", P_SHADER, {0} } }, {{0}} },
  { "ShaderNodeAddShader", "ADD_SHADER", "Add shader", "Shader", { { "Shader", P_SHADER, {0} }, { "Shader", P_SHADER, {0} } }, {{0}} },
  { "ShaderNodeTexImage", "TEX_IMAGE", "Image texture", "Color|Alpha", { VEC_ }, { { "interpolation", "Interpolation", P_ENUM, 0, "Linear|Closest|Cubic|Smart" }, { "extension", "Out of range", P_ENUM, 0, "REPEAT|EXTEND|CLIP|MIRROR" }, { "projection", "Projection", P_ENUM, 0, "FLAT|BOX|SPHERE|TUBE" }, { "non_color", "Read as data", P_BOOL, 0, 0 } } },
  { "ShaderNodeTexEnvironment", "TEX_ENVIRONMENT", "Environment texture", "Color", { VEC_ }, { { "projection", "Projection", P_ENUM, 0, "EQUIRECTANGULAR|MIRROR_BALL" } } },
  { "ShaderNodeTexSky", "TEX_SKY", "Sky", "Color", { VEC_ }, { { "sky_type", "Kind", P_ENUM, 0, "NISHITA|PREETHAM|HOSEK_WILKIE" }, { "sun_elevation", "Sun elevation", P_ANGLE, .261799, 0 }, { "sun_rotation", "Sun direction", P_ANGLE, 0, 0 }, { "sun_intensity", "Sun strength", P_FLOAT, 1, 0 }, { "sun_disc", "Draw the sun", P_BOOL, 1, 0 }, { "sun_size", "Sun size", P_ANGLE, .009512, 0 } } },
  { "ShaderNodeTexNoise", "TEX_NOISE", "Noise", "Fac|Color", { VEC_, { "W", P_FLOAT, {0} }, { "Scale", P_FLOAT, { 5 } }, { "Detail", P_FLOAT, { 2 } }, { "Roughness", P_FLOAT, { .5 } }, { "Lacunarity", P_FLOAT, { 2 } }, { "Distortion", P_FLOAT, {0} } }, { { "noise_dimensions", "Dimensions", P_ENUM, 2, "1D|2D|3D|4D" }, { "normalize", "Normalise", P_BOOL, 1, 0 }, { "noise_type", "Kind", P_ENUM, 0, "FBM|MULTIFRACTAL|HYBRID_MULTIFRACTAL|RIDGED_MULTIFRACTAL|HETERO_TERRAIN" } } },
  { "ShaderNodeTexVoronoi", "TEX_VORONOI", "Voronoi", "Distance|Color|Position", { VEC_, { "W", P_FLOAT, {0} }, { "Scale", P_FLOAT, { 5 } }, { "Detail", P_FLOAT, {0} }, { "Roughness", P_FLOAT, { .5 } }, { "Randomness", P_FLOAT, { 1 } } }, { { "feature", "Feature", P_ENUM, 0, "F1|F2|SMOOTH_F1|DISTANCE_TO_EDGE|N_SPHERE_RADIUS" }, { "distance", "Distance", P_ENUM, 0, "EUCLIDEAN|MANHATTAN|CHEBYCHEV|MINKOWSKI" }, { "voronoi_dimensions", "Dimensions", P_ENUM, 2, "1D|2D|3D|4D" } } },
  { "ShaderNodeTexWave", "TEX_WAVE", "Wave", "Color|Fac", { VEC_, { "Scale", P_FLOAT, { 5 } }, { "Distortion", P_FLOAT, {0} }, { "Detail", P_FLOAT, { 2 } }, { "Detail Scale", P_FLOAT, { 1 } }, { "Detail Roughness", P_FLOAT, { .5 } }, { "Phase Offset", P_FLOAT, {0} } }, { { "wave_type", "Kind", P_ENUM, 0, "BANDS|RINGS" }, { "bands_direction", "Orientation", P_ENUM, 0, "X|Y|Z|DIAGONAL" }, { "rings_direction", "Ring axis", P_ENUM, 0, "X|Y|Z|SPHERICAL" }, { "wave_profile", "Form", P_ENUM, 0, "SIN|SAW|TRI" } } },
  { "ShaderNodeTexChecker", "TEX_CHECKER", "Checker", "Color|Fac", { VEC_, { "Color1", P_COLOR, GREY(.8) }, { "Color2", P_COLOR, GREY(.2) }, { "Scale", P_FLOAT, { 5 } } }, {{0}} },
  { "ShaderNodeTexGradient", "TEX_GRADIENT", "Gradient", "Color|Fac", { VEC_ }, { { "gradient_type", "Kind", P_ENUM, 0, "LINEAR|QUADRATIC|EASING|DIAGONAL|SPHERICAL|QUADRATIC_SPHERE|RADIAL" } } },
  { "ShaderNodeTexBrick", "TEX_BRICK", "Bricks", "Color|Fac", { VEC_, { "Color1", P_COLOR, GREY(.8) }, { "Color2", P_COLOR, GREY(.2) }, { "Mortar", P_COLOR, { 0, 0, 0, 1 } }, { "Scale", P_FLOAT, { 5 } }, { "Mortar Size", P_FLOAT, { .02 } }, { "Mortar Smooth", P_FLOAT, { .1 } }, { "Bias", P_FLOAT, {0} }, { "Brick Width", P_FLOAT, { .5 } }, { "Row Height", P_FLOAT, { .25 } } }, { { "offset", "Row shift", P_FLOAT, .5, 0 } } },
  { "ShaderNodeTexMagic", "TEX_MAGIC", "Magic", "Color|Fac", { VEC_, { "Scale", P_FLOAT, { 5 } }, { "Distortion", P_FLOAT, { 1 } } }, { { "turbulence_depth", "Depth", P_INT, 2, 0 } } },
  { "ShaderNodeTexWhiteNoise", "TEX_WHITE_NOISE", "White noise", "Value|Color", { VEC_ }, {{0}} },
  { "ShaderNodeTexCoord", "TEX_COORD", "Texture coordinate", "Generated|Normal|UV|Object|Camera|Window|Reflection", {{0}}, {{0}} },
  { "ShaderNodeUVMap", "UVMAP", "UV map", "UV", {{0}}, {{0}} },
  { "ShaderNodeMapping", "MAPPING", "Mapping", "Vector", { VEC_, { "Location", P_VEC, {0} }, { "Rotation", P_VEC, {0} }, { "Scale", P_VEC, { 1, 1, 1 } } }, { { "vector_type", "Kind", P_ENUM, 0, "POINT|TEXTURE|VECTOR|NORMAL" } } },
  { "ShaderNodeValToRGB", "VALTORGB", "Colour ramp", "Color|Alpha", { { "Fac", P_FLOAT, { .5 } } }, { { "interpolation", "Interpolation", P_ENUM, 0, "LINEAR|EASE|CONSTANT|B_SPLINE|CARDINAL" } } },
  { "ShaderNodeMix", "MIX", "Mix", "Result|Result|Result", { { "Factor", P_FLOAT, { .5 } }, { "Factor", P_VEC, { .5, .5, .5 } }, { "A", P_FLOAT, {0} }, { "B", P_FLOAT, {0} }, { "A", P_VEC, {0} }, { "B", P_VEC, {0} }, { "A", P_COLOR, GREY(.5) }, { "B", P_COLOR, GREY(.5) } }, { { "data_type", "Data type", P_ENUM, 0, "FLOAT|VECTOR|RGBA|ROTATION" }, { "blend_type", "Blending", P_ENUM, 0, BLEND }, { "clamp_factor", "Clamp the factor", P_BOOL, 1, 0 }, { "clamp_result", "Clamp the result", P_BOOL, 0, 0 } } },
  { "ShaderNodeMixRGB", "MIX_RGB", "Colour mix", "Color", { { "Fac", P_FLOAT, { .5 } }, { "Color1", P_COLOR, GREY(.5) }, { "Color2", P_COLOR, GREY(.5) } }, { { "blend_type", "Blending", P_ENUM, 0, BLEND }, { "use_clamp", "Clamp", P_BOOL, 0, 0 } } },
  { "ShaderNodeMath", "MATH", "Arithmetic", "Value", { { "Value", P_FLOAT, { .5 } }, { "Value", P_FLOAT, { .5 } }, { "Value", P_FLOAT, { .5 } } }, { { "operation", "Boolean operation", P_ENUM, 0, "ADD|SUBTRACT|MULTIPLY|DIVIDE|MULTIPLY_ADD|POWER|LOGARITHM|SQRT|INVERSE_SQRT|ABSOLUTE|EXPONENT|MINIMUM|MAXIMUM|LESS_THAN|GREATER_THAN|SIGN|COMPARE|SMOOTH_MIN|SMOOTH_MAX|ROUND|FLOOR|CEIL|TRUNC|FRACT|MODULO|WRAP|SNAP|PINGPONG|SINE|COSINE|TANGENT|ARCSINE|ARCCOSINE|ARCTANGENT|ARCTAN2|SINH|COSH|TANH|RADIANS|DEGREES" }, { "use_clamp", "Clamp", P_BOOL, 0, 0 } } },
  { "ShaderNodeVectorMath", "VECT_MATH", "Vector math", "Vector|Value", { VEC_, VEC_, VEC_, { "Scale", P_FLOAT, { 1 } } }, { { "operation", "Boolean operation", P_ENUM, 0, "ADD|SUBTRACT|MULTIPLY|DIVIDE|CROSS_PRODUCT|DOT_PRODUCT|DISTANCE|LENGTH|SCALE|NORMALIZE|ABSOLUTE|MINIMUM|MAXIMUM|FLOOR|CEIL|FRACTION|MODULO|SINE|COSINE|REFLECT|MULTIPLY_ADD" } } },
  { "ShaderNodeMapRange", "MAP_RANGE", "Map range", "Result", { { "Value", P_FLOAT, { 1 } }, { "From Min", P_FLOAT, {0} }, { "From Max", P_FLOAT, { 1 } }, { "To Min", P_FLOAT, {0} }, { "To Max", P_FLOAT, { 1 } }, { "Steps", P_FLOAT, { 4 } } }, { { "clamp", "Clamp", P_BOOL, 1, 0 }, { "interpolation_type", "Interpolation", P_ENUM, 0, "LINEAR|STEPPED|SMOOTHSTEP|SMOOTHERSTEP" } } },
  { "ShaderNodeClamp", "CLAMP", "Clamp range", "Result", { { "Value", P_FLOAT, { 1 } }, { "Min", P_FLOAT, {0} }, { "Max", P_FLOAT, { 1 } } }, {{0}} },
  { "ShaderNodeRGB", "RGB", "RGB", "Color", { { "Color", P_COLOR, GREY(.5) } }, {{0}} },
  { "ShaderNodeValue", "VALUE", "Value", "Value", { { "Value", P_FLOAT, { .5 } } }, {{0}} },
  { "ShaderNodeRGBToBW", "RGBTOBW", "RGB to grey", "Val", { { "Color", P_COLOR, GREY(.5) } }, {{0}} },
  { "ShaderNodeSeparateXYZ", "SEPXYZ", "Separate XYZ", "X|Y|Z", { VEC_ }, {{0}} },
  { "ShaderNodeCombineXYZ", "COMBXYZ", "Combine XYZ", "Vector", { { "X", P_FLOAT, {0} }, { "Y", P_FLOAT, {0} }, { "Z", P_FLOAT, {0} } }, {{0}} },
  { "ShaderNodeSeparateColor", "SEPARATE_COLOR", "Separate colour", "Red|Green|Blue", { { "Color", P_COLOR, GREY(.8) } }, { { "mode", "Method", P_ENUM, 0, "RGB|HSV|HSL" } } },
  { "ShaderNodeCombineColor", "COMBINE_COLOR", "Combine colour", "Color", { { "Red", P_FLOAT, {0} }, { "Green", P_FLOAT, {0} }, { "Blue", P_FLOAT, {0} } }, { { "mode", "Method", P_ENUM, 0, "RGB|HSV|HSL" } } },
  { "ShaderNodeSeparateRGB", "SEPRGB", "Separate RGB", "R|G|B", { { "Image", P_COLOR, GREY(.8) } }, {{0}} },
  { "ShaderNodeCombineRGB", "COMBRGB", "Combine RGB", "Image", { { "R", P_FLOAT, {0} }, { "G", P_FLOAT, {0} }, { "B", P_FLOAT, {0} } }, {{0}} },
  { "ShaderNodeHueSaturation", "HUE_SAT", "Hue/saturation", "Color", { { "Hue", P_FLOAT, { .5 } }, { "Saturation", P_FLOAT, { 1 } }, { "Value", P_FLOAT, { 1 } }, { "Fac", P_FLOAT, { 1 } }, { "Color", P_COLOR, GREY(.8) } }, {{0}} },
  { "ShaderNodeInvert", "INVERT", "Invert", "Color", { { "Fac", P_FLOAT, { 1 } }, { "Color", P_COLOR, { 0, 0, 0, 1 } } }, {{0}} },
  { "ShaderNodeBrightContrast", "BRIGHTCONTRAST", "Bright/contrast", "Color", { { "Color", P_COLOR, GREY(1) }, { "Bright", P_FLOAT, {0} }, { "Contrast", P_FLOAT, {0} } }, {{0}} },
  { "ShaderNodeGamma", "GAMMA", "Gamma", "Color", { { "Color", P_COLOR, GREY(1) }, { "Gamma", P_FLOAT, { 1 } } }, {{0}} },
  { "ShaderNodeRGBCurve", "CURVE_RGB", "RGB curves", "Color", { { "Fac", P_FLOAT, { 1 } }, { "Color", P_COLOR, GREY(1) } }, {{0}} },
  { "ShaderNodeBlackbody", "BLACKBODY", "Blackbody", "Color", { { "Temperature", P_FLOAT, { 1500 } } }, {{0}} },
  { "ShaderNodeBump", "BUMP", "Bump", "Normal", { { "Strength", P_FLOAT, { 1 } }, { "Distance", P_FLOAT, { 1 } }, { "Filter Width", P_FLOAT, { .1 } }, { "Height", P_FLOAT, { 1 } }, NRM_ }, { { "invert", "Invert", P_BOOL, 0, 0 } } },
  { "ShaderNodeNormalMap", "NORMAL_MAP", "Normal map", "Normal", { { "Strength", P_FLOAT, { 1 } }, { "Color", P_COLOR, { .5, .5, 1, 1 } } }, { { "space", "Space", P_ENUM, 0, "TANGENT|OBJECT|WORLD" } } },
  { "ShaderNodeDisplacement", "DISPLACEMENT", "Displacement", "Displacement", { { "Height", P_FLOAT, {0} }, { "Midlevel", P_FLOAT, { .5 } }, { "Scale", P_FLOAT, { 1 } }, NRM_ }, {{0}} },
  { "ShaderNodeFresnel", "FRESNEL", "Fresnel", "Fac", { { "IOR", P_FLOAT, { 1.5 } }, NRM_ }, {{0}} },
  { "ShaderNodeLayerWeight", "LAYER_WEIGHT", "Layer weight", "Fresnel|Facing", { { "Blend", P_FLOAT, { .5 } }, NRM_ }, {{0}} },
  { "ShaderNodeNewGeometry", "NEW_GEOMETRY", "Geometry", "Position|Normal|Tangent|True Normal|Incoming|Parametric|Backfacing|Pointiness|Random Per Island", {{0}}, {{0}} },
  { "ShaderNodeObjectInfo", "OBJECT_INFO", "Object info", "Location|Color|Alpha|Object Index|Material Index|Random", {{0}}, {{0}} },
  { "ShaderNodeVertexColor", "VERTEX_COLOR", "Colour attribute", "Color|Alpha", {{0}}, {{0}} },
  { "ShaderNodeAttribute", "ATTRIBUTE", "Attribute", "Color|Vector|Fac|Alpha", {{0}}, {{0}} },
  { "ShaderNodeLightPath", "LIGHT_PATH", "Light path", "Is Camera Ray|Is Shadow Ray|Is Diffuse Ray|Is Glossy Ray", {{0}}, {{0}} },
  { "NodeReroute", "REROUTE", "Reroute", "Output", { { "Input", P_COLOR, {0} } }, {{0}} }
};
const int n_node_def = COUNT(node_def);
enum { N_OUTPUT, N_WOUTPUT, N_PRINCIPLED, N_EMISSION, N_BACKGROUND, N_DIFFUSE, N_GLOSSY, N_GLASS, N_REFRACT, N_TRANSLUCENT, N_TRANSPARENT, N_SSS, N_MIXSH, N_ADDSH, N_IMAGE, N_ENV, N_SKY, N_NOISE, N_VORONOI, N_WAVE, N_CHECKER, N_GRADIENT, N_BRICK, N_MAGIC, N_WHITE, N_COORD, N_UVMAP, N_MAPPING, N_RAMP, N_MIX, N_MIXRGB, N_MATH, N_VMATH, N_RANGE, N_CLAMP, N_RGB, N_VALUE, N_BW, N_SEPXYZ, N_COMBXYZ, N_SEPCOL, N_COMBCOL, N_SEPRGB, N_COMBRGB, N_HSV, N_INVERT, N_BRIGHT, N_GAMMA, N_CURVES, N_BLACKBODY, N_BUMP, N_NORMALMAP, N_DISPLACEMENT, N_FRESNEL, N_LAYER, N_GEOMETRY, N_OBJINFO, N_VCOLOR, N_ATTRIBUTE, N_PATH, N_REROUTE };
enum { KS_BASE, KS_METAL, KS_ROUGH, KS_IOR, KS_ALPHA, KS_NORMAL, KS_DROUGH, KS_SUBS, KS_SUBR, KS_SUBSC, KS_SPEC, KS_SPECT, KS_ANISO, KS_ANISOR, KS_TRANS, KS_COAT, KS_COATR, KS_COATI, KS_COATT, KS_SHEEN, KS_SHEENR, KS_SHEENT, KS_EMIT, KS_EMITS };
static int item_at(const char *items, const char *w) {       /* the place of a word in a|b|c, or -1 */
  size_t n = strlen(w);
  int i = 0;
  for (; items && *items; i++) {
    size_t l = strcspn(items, "|");
    if (l == n && !strncmp(items, w, n)) return i;
    items += l + (items[l] == '|');
  }
  return -1;
}
static void item_word(const char *items, int k, char *o, size_t cap) {
  *o = 0;
  for (; items && *items; k--) {
    size_t l = strcspn(items, "|");
    if (!k) {
      snprintf(o, cap, "%.*s", (int)l, items);
      return;
    }
    items += l + (items[l] == '|');
  }
}
int type_find(const TypeD *t, int n, const char *id) {
  FOR(i, n) if (!strcmp(t[i].id, id)) return i;
  return -1;
}
int node_find(const char *id) {
  FOR(i, n_node_def) if (!strcmp(node_def[i].id, id) || !strcmp(node_def[i].type, id)) return i;
  return !strcmp(id, "ShaderNodeBsdfGlossy") ? N_GLOSSY : !strcmp(id, "ShaderNodeSeparateHSV") ? N_SEPRGB : -1;
}
int sock_find(int type, const char *key) {
  FOR(i, NIN) if (node_def[type].in[i].key && !strcmp(node_def[type].in[i].key, key)) return i;
  return -1;
}
int node_add(Mtl *m, int type) {
  Node n = {0};
  const NodeD *d = &node_def[type];
  int k = 0;
  n.type = type;
  snprintf(n.name, sizeof n.name, "%s", !strcmp(d->type, "BSDF_PRINCIPLED") ? "Principled BSDF" : !strcmp(d->type, "OUTPUT_MATERIAL") ? "Material Output" : !strcmp(d->type, "OUTPUT_WORLD") ? "World Output" : !strcmp(d->type, "BACKGROUND") ? "Background" : d->id + 10);
  for (int again = 1; again;) {
    again = 0;
    FOR(i, m->nn) if (!strcmp(m->n[i].name, n.name)) {
      size_t l = strcspn(n.name, ".");
      snprintf(n.name + l, sizeof n.name - l, ".%03d", ++k);
      again = 1;
      break;
    }
  }
  FOR(i, NIN) {
    FOR(j, 4) n.in[i].v[j] = (float)d->in[i].def[j];
    n.in[i].from = -1;
  }
  FOR(i, 6) n.v[i] = d->p[i].def;
  if (type == N_RAMP) {
    n.nramp = 2;
    n.ramp[0][4] = 1;
    FOR(j, 5) n.ramp[1][j] = 1;
  }
  PUSH(m->n, m->nn, n);
  return m->nn - 1;
}

/* ── the scene ─────────────────────────────────────────────────────── */
#define BYID(T, name, arr, cnt) T *name(const Scene *s, int id) { FOR(i, s->cnt) if (s->arr[i].id == id && id) return &s->arr[i]; return NULL; }
BYID(Obj, obj_get, o, no)
BYID(Data, data_get, d, nd)
BYID(Mtl, mat_get, m, nm)
BYID(Coll, coll_get, c, nc)
Img *img_get(const Scene *s, int id) {
  FOR(i, s->nim) if (s->im[i]->id == id) return s->im[i];
  return NULL;
}
Obj *obj_named(const Scene *s, const char *name) {
  FOR(i, s->no) if (!strcmp(s->o[i].name, name)) return &s->o[i];
  return NULL;
}
int coll_shown(const Scene *s, int id, int render) {
  const Coll *c;
  if (id < 0) return 0;                                      /* in no collection at all */
  for (int n = 0; (c = coll_get(s, id)) && n < 100; id = c->parent, n++) if (render ? c->hide_render : c->hide) return 0;
  return 1;
}
int obj_shown(const Scene *s, const Obj *o, int render) {
  return !(render ? o->hide_render : o->hide) && coll_shown(s, o->coll, render);
}
void unique_name(const Scene *s, int own, int id, char *name) {
  char base[64], *dot;
  int k = 1;
  if (!*name) strcpy(name, own == O_OBJ ? "Object" : own == O_MAT ? "Material" : "Data");
  snprintf(base, sizeof base, "%s", name);
  if ((dot = strrchr(base, '.')) && strlen(dot) == 4 && strspn(dot + 1, "0123456789") == 3) *dot = 0;
  for (;;) {
    int hit = 0;
    if (own == O_OBJ) FOR(i, s->no) hit |= s->o[i].id != id && !strcmp(s->o[i].name, name);
    else if (own == O_MAT) FOR(i, s->nm) hit |= s->m[i].id != id && !strcmp(s->m[i].name, name);
    else if (own == O_DATA) {
      const Data *d = data_get(s, id);
      FOR(i, s->nd) hit |= s->d[i].id != id && d && s->d[i].kind == d->kind && !strcmp(s->d[i].name, name);
    }
    else FOR(i, s->nc) hit |= s->c[i].id != id && !strcmp(s->c[i].name, name);
    if (!hit) return;
    snprintf(name, 64, "%.55s.%03d", base, k++);
  }
}
Obj *obj_add(Scene *s, const char *name, int data) {
  Obj o = {0};
  o.id = ++s->next;
  o.data = data;
  o.coll = s->coll;
  snprintf(o.name, sizeof o.name, "%s", name);
  FOR(i, 3) o.scale[i] = 1;
  FOR(i, 4) o.color[i] = 1;
  o.quat[0] = 1;
  o.pinv = o.world = mat_id();
  PUSH(s->o, s->no, o);
  unique_name(s, O_OBJ, o.id, s->o[s->no - 1].name);
  s->gen = stamp();
  return &s->o[s->no - 1];
}
Data *data_add(Scene *s, int kind, const char *name) {
  Data d = {0};
  d.id = ++s->next;
  d.kind = kind;
  snprintf(d.name, sizeof d.name, "%s", name);
  FOR(i, 3) d.color[i] = 1;
  d.energy = 10, d.spot = 45 * DEG, d.blend = .15, d.sizex = d.sizey = .25, d.angle = .009180, d.radius = kind == D_LIGHT ? .1 : 1;
  d.lens = 50, d.sensor = 36, d.ortho_scale = 6, d.clip0 = .1, d.clip1 = 1000, d.focus = 10, d.fstop = 2.8;
  d.res = 12, d.bevel_res = 4, d.size = 1, d.caps = 0, d.dim3 = 0;
  if (kind == D_MESH) d.m = pm_new();
  if (kind == D_TEXT) d.text = sdup("Text");
  PUSH(s->d, s->nd, d);
  unique_name(s, O_DATA, d.id, s->d[s->nd - 1].name);
  s->gen = stamp();
  return &s->d[s->nd - 1];
}
Mtl *mat_add(Scene *s, const char *name) {
  Mtl m = {0};
  int a, b;
  m.id = ++s->next;
  snprintf(m.name, sizeof m.name, "%s", name);
  FOR(i, 3) m.view[i] = .8;
  m.view[3] = 1;
  a = node_add(&m, N_PRINCIPLED), b = node_add(&m, N_OUTPUT);
  m.n[a].x = 10, m.n[a].y = 300, m.n[b].x = 300, m.n[b].y = 300;
  m.n[b].in[0].from = a;
  PUSH(s->m, s->nm, m);
  unique_name(s, O_MAT, m.id, s->m[s->nm - 1].name);
  s->gen = stamp();
  return &s->m[s->nm - 1];
}
int mat_shader(const Mtl *m) {
  FOR(i, m->nn) if (m->n[i].type == N_PRINCIPLED) return i;
  return -1;
}
static void mtl_free(Mtl *m) {
  free(m->n), free(m->extra);
}
static void data_free(Data *d) {
  pm_free(d->m);
  FOR(i, d->nsp) free(d->sp[i].p);
  free(d->sp), free(d->mat), free(d->text), free(d->extra);
}
static void obj_free(Obj *o) {
  free(o->mod), free(o->con), free(o->extra);
  pm_free(o->ev);
}
static void img_free(Img *m) {
  if (--m->refs > 0) return;
  free(m->px), free(m->file), free(m);
}
void scene_free(Scene *s) {
  if (!s) return;
  FOR(i, s->no) obj_free(&s->o[i]);
  FOR(i, s->nd) data_free(&s->d[i]);
  FOR(i, s->nm) mtl_free(&s->m[i]);
  FOR(i, s->nim) img_free(s->im[i]);
  FOR(i, s->nfc) free(s->fc[i].k);
  mtl_free(&s->world);
  free(s->o), free(s->d), free(s->m), free(s->im), free(s->c), free(s->fc), free(s->extra);
  free(s);
}
static void *arr_dup(const void *p, size_t size, int n) {       /* with the room that PUSH expects */
  int c = 1;
  void *q;
  if (!n) return NULL;
  while (c < n) c *= 2;
  q = xalloc(size * (size_t)c);
  memcpy(q, p, size * (size_t)n);
  return q;
}
static char *sdup0(const char *s) {
  return s ? sdup(s) : NULL;
}
static void mtl_copy(Mtl *m) {
  m->n = arr_dup(m->n, sizeof(Node), m->nn);
  m->extra = sdup0(m->extra);
}
static void data_copy(Data *d) {
  pm_ref(d->m);
  d->mat = arr_dup(d->mat, sizeof(int), d->nmat);
  d->sp = arr_dup(d->sp, sizeof(Spline), d->nsp);
  FOR(i, d->nsp) d->sp[i].p = arr_dup(d->sp[i].p, sizeof(BP), d->sp[i].n);
  d->text = sdup0(d->text), d->extra = sdup0(d->extra);
}
static void obj_copy(Obj *o) {
  o->mod = arr_dup(o->mod, sizeof(Mod), o->nmod);
  o->con = arr_dup(o->con, sizeof(Mod), o->ncon);
  o->extra = sdup0(o->extra);
  pm_ref(o->ev);
}
Scene *scene_copy(const Scene *a) {
  Scene *s = xalloc(sizeof *s);
  *s = *a;
  s->o = arr_dup(a->o, sizeof(Obj), a->no), s->d = arr_dup(a->d, sizeof(Data), a->nd), s->m = arr_dup(a->m, sizeof(Mtl), a->nm);
  s->im = arr_dup(a->im, sizeof(Img *), a->nim), s->c = arr_dup(a->c, sizeof(Coll), a->nc), s->fc = arr_dup(a->fc, sizeof(FCurve), a->nfc);
  FOR(i, s->no) obj_copy(&s->o[i]);
  FOR(i, s->nd) data_copy(&s->d[i]);
  FOR(i, s->nm) mtl_copy(&s->m[i]);
  FOR(i, s->nim) s->im[i]->refs++;
  FOR(i, s->nfc) s->fc[i].k = arr_dup(a->fc[i].k, sizeof(Key), a->fc[i].nk);
  mtl_copy(&s->world);
  s->extra = sdup0(a->extra);
  return s;
}
static void world_new(Mtl *w) {
  int a, b;
  memset(w, 0, sizeof *w);
  strcpy(w->name, "World");
  a = node_add(w, N_BACKGROUND), b = node_add(w, N_WOUTPUT);
  FOR(i, 3) w->n[a].in[0].v[i] = .05f;
  w->n[a].x = 10, w->n[a].y = 300, w->n[b].x = 300, w->n[b].y = 300;
  w->n[b].in[0].from = a;
}
static void look_at(Obj *o, V3 at) {                         /* a camera or a lamp towards a point */
  V3 z = vnorm(vsub(V3A(o->loc), at)), x = vcross(v3(0, 0, 1), z), y;
  Mat m = mat_id();
  double sc[3], l[3];
  x = vlen(x) < 1e-6 ? v3(1, 0, 0) : vnorm(x);
  y = vcross(z, x);
  FOR(r, 3) m.m[r][0] = comp(x, r), m.m[r][1] = comp(y, r), m.m[r][2] = comp(z, r);
  mat_split(&m, l, o->quat, sc);
  quat_euler(o->quat, o->rotmode < 6 ? o->rotmode : 0, o->rot);
}
Scene *scene_new(int start) {
  Scene *s = xalloc(sizeof *s);
  strcpy(s->name, "Scene");
  s->set = (Set) { 1920, 1080, 100, 128, 8, 1, 0, 0, 1, 0, 1, 1, 250, 1, 24, "" };
  world_new(&s->world);
  PUSH(s->c, s->nc, (Coll) { ++s->next, 0, 0, 0, "Collection" });
  s->coll = s->c[0].id;
  if (start) {
    Data *d = data_add(s, D_MESH, "Cube");
    Obj *o;
    int id = d->id, m = mat_add(s, "Material")->id;
    PMesh *c = prim_cube(2);
    d = data_get(s, id);
    pm_link(c, NULL, NULL);
    pm_free(d->m);
    d->m = c;
    PUSH(d->mat, d->nmat, m);
    o = obj_add(s, "Cube", id);
    o->sel = 1;
    s->active = o->id;
    d = data_add(s, D_LIGHT, "Light");
    d->energy = 1000;
    o = obj_add(s, "Light", d->id);
    SET3(o->loc, v3(4.07625, 1.00545, 5.90386));
    d = data_add(s, D_CAMERA, "Camera");
    o = obj_add(s, "Camera", d->id);
    SET3(o->loc, v3(7.35889, -6.92579, 4.95831));
    SET3(o->rot, v3(1.109319, 0, .8149282));
    s->camera = o->id;
  }
  s->gen = stamp();
  return s;
}
int data_users(const Scene *s, int id) {
  int n = 0;
  FOR(i, s->no) n += s->o[i].data == id;
  return n;
}
void obj_del(Scene *s, int id) {
  Obj *o = obj_get(s, id);
  int w = 0;
  if (!o) return;
  FOR(i, s->no) {
    Obj *c = &s->o[i];
    if (c->parent == id) {                                   /* children stay where they are */
      Mat m = c->world;
      c->parent = 0;
      c->pinv = mat_id();
      obj_set_world(s, c, &m);
    }
    FOR(k, c->nmod) if (c->mod[k].obj == id) c->mod[k].obj = 0;
    FOR(k, c->ncon) if (c->con[k].obj == id) c->con[k].obj = 0;
  }
  if (s->active == id) s->active = 0;
  if (s->camera == id) s->camera = 0;
  FOR(i, s->nfc) if (s->fc[i].own == O_OBJ && s->fc[i].id == id) free(s->fc[i].k);
    else s->fc[w++] = s->fc[i];
  s->fc = xrealloc(s->fc, sizeof(FCurve) * (size_t)MAX(s->nfc, 1));
  s->nfc = w;
  o = obj_get(s, id);
  obj_free(o);
  memmove(o, o + 1, sizeof *o * (size_t)(s->o + s->no - o - 1));
  s->no--;
  s->gen = stamp();
}
void scene_purge(Scene *s) {
  int w = 0;
  FOR(i, s->nd) if (data_users(s, s->d[i].id)) s->d[w++] = s->d[i];
    else data_free(&s->d[i]);
  s->nd = w;
  w = 0;
  FOR(i, s->nm) {
    int used = 0;
    FOR(j, s->nd) FOR(k, s->d[j].nmat) used |= s->d[j].mat[k] == s->m[i].id;
    if (used) s->m[w++] = s->m[i];
    else mtl_free(&s->m[i]);
  }
  s->nm = w;
  w = 0;
  FOR(i, s->nim) {
    int used = 0;
    FOR(j, s->nm) FOR(k, s->m[j].nn) used |= s->m[j].n[k].img == s->im[i]->id;
    FOR(k, s->world.nn) used |= s->world.n[k].img == s->im[i]->id;
    if (used) s->im[w++] = s->im[i];
    else img_free(s->im[i]);
  }
  s->nim = w;
  s->gen = stamp();
}
PMesh *data_own(Data *d) {
  if (d->m->ref > 1 || d->m->from) {
    PMesh *m = pm_copy(d->m);
    pm_free(d->m);
    d->m = m;
  }
  return d->m;
}
Mod *mod_add(Obj *o, int type, int con) {
  Mod m = {0};
  const TypeD *t = con ? &con_def[type] : &mod_def[type];
  char w[64];
  int k = 0;
  m.type = type;
  m.show = 1;
  if (!strcmp(t->id, "SUBSURF")) strcpy(m.name, "Subdivision");
  else {                                                     /* the names of Blender: SimpleDeform, Track To */
    int up = 1, n = 0;
    for (const char *p = t->id; *p && n < 60; p++) if (*p == '_') {
        up = 1;
        if (con) m.name[n++] = ' ';
      }
      else m.name[n++] = (char)(up ? *p : *p | 32), up = 0;
  }
  strcpy(w, m.name);
  FOR(i, NPAR) m.v[i] = t->p[i].def;
  for (int again = 1; again;) {
    again = 0;
    FOR(i, con ? o->ncon : o->nmod) if (!strcmp((con ? o->con : o->mod)[i].name, m.name)) {
      snprintf(m.name, sizeof m.name, "%.50s.%03d", w, ++k);
      again = 1;
      break;
    }
  }
  if (con) {
    PUSH(o->con, o->ncon, m);
    return &o->con[o->ncon - 1];
  }
  PUSH(o->mod, o->nmod, m);
  return &o->mod[o->nmod - 1];
}
static float to_lin(float c) {
  return c <= .04045f ? c / 12.92f : powf((c + .055f) / 1.055f, 2.4f);
}
static float to_srgb(float c) {
  return c <= .0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - .055f;
}
static int img_decode(Img *m) {
  int w, h, n;
  free(m->px);
  m->px = NULL;
  if (!m->nfile) return 0;
  if (stbi_is_hdr_from_memory(m->file, (int)m->nfile)) {
    m->px = stbi_loadf_from_memory(m->file, (int)m->nfile, &w, &h, &n, 4);
    m->hdr = 1;
  }
  else {
    unsigned char *p = stbi_load_from_memory(m->file, (int)m->nfile, &w, &h, &n, 4);
    float t[256];
    if (p) {
      FOR(i, 256) t[i] = to_lin((float)i / 255);
      m->px = xalloc(16 * (size_t)w * (size_t)h);
      FOR(i, w * h) {
        FOR(k, 3) m->px[i * 4 + k] = t[p[i * 4 + k]];
        m->px[i * 4 + 3] = (float)p[i * 4 + 3] / 255;
      }
      stbi_image_free(p);
    }
  }
  if (!m->px) return 0;
  m->w = w, m->h = h;
  return 1;
}
static int img_add(Scene *s, const char *name, const char *path, unsigned char *file, size_t n) {
  Img *m = xalloc(sizeof *m);
  m->file = file, m->nfile = n;
  m->refs = 1;
  if (!img_decode(m)) {
    img_free(m);
    return 0;
  }
  m->id = ++s->next;
  snprintf(m->name, sizeof m->name, "%s", name);
  snprintf(m->path, sizeof m->path, "%s", path);
  PUSH(s->im, s->nim, m);
  s->gen = stamp();
  return m->id;
}
static const char *base_of(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
int img_load(Scene *s, const char *path, char *err, size_t cap) {
  size_t n = 0;
  unsigned char *f;
  int id;
  FOR(i, s->nim) if (!strcmp(s->im[i]->path, path)) return s->im[i]->id;
  if (!(f = file_read(path, &n))) NO(_("Cannot open the image: %s"), path);
  if (!(id = img_add(s, base_of(path), path, f, n))) NO(_("Not an image: %s"), path);
  return id;
}
void mat_texture(Mtl *m, int type, double scale, int img) {
  int p = mat_shader(m), n;
  if (p < 0) return;
  if (type < 0) {
    m->n[p].in[KS_BASE].from = -1;
    return;
  }
  n = node_add(m, type);
  m->n[n].x = -300, m->n[n].y = 300;
  m->n[n].img = img;
  if (sock_find(type, "Scale") >= 0) m->n[n].in[sock_find(type, "Scale")].v[0] = (float)scale;
  p = mat_shader(m);
  m->n[p].in[KS_BASE].from = n;
  m->n[p].in[KS_BASE].out = type == N_NOISE || type == N_VORONOI;
}

/* ── transforms ────────────────────────────────────────────────────── */
static const char ord_ax[6][3] = { {0,1,2}, {0,2,1}, {1,0,2}, {1,2,0}, {2,0,1}, {2,1,0} };      /* the first one turns first */
void mat_quat(const double q0[4], Mat *m) {
  double l = sqrt(q0[0] * q0[0] + q0[1] * q0[1] + q0[2] * q0[2] + q0[3] * q0[3]), w, x, y, z;
  if (l < 1e-12) {
    *m = mat_id();
    return;
  }
  w = q0[0] / l, x = q0[1] / l, y = q0[2] / l, z = q0[3] / l;
  *m = (Mat) {{ { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 0 }, { 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 0 }, { 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y), 0 } }};
}
static void mat_euler(const double e[3], int order, Mat *m) {
  *m = mat_id();
  FOR(i, 3) {
    int a = ord_ax[order][i];
    Mat r = mat_rot(v3(0, 0, 0), v3(a == 0, a == 1, a == 2), e[a] / DEG);
    *m = mat_mul(&r, m);
  }
}
static void mat_q(const Mat *m, double q[4]) {
  double t = m->m[0][0] + m->m[1][1] + m->m[2][2], s;
  if (t > 0) s = sqrt(t + 1) * 2, q[0] = s / 4, q[1] = (m->m[2][1] - m->m[1][2]) / s, q[2] = (m->m[0][2] - m->m[2][0]) / s, q[3] = (m->m[1][0] - m->m[0][1]) / s;
  else {
    int i = m->m[1][1] > m->m[0][0] ? 1 : 0, j, k;
    if (m->m[2][2] > m->m[i][i]) i = 2;
    j = (i + 1) % 3, k = (i + 2) % 3;
    s = sqrt(fmax(m->m[i][i] - m->m[j][j] - m->m[k][k] + 1, 1e-30)) * 2;
    q[0] = (m->m[k][j] - m->m[j][k]) / s;
    q[1 + i] = s / 4, q[1 + j] = (m->m[j][i] + m->m[i][j]) / s, q[1 + k] = (m->m[k][i] + m->m[i][k]) / s;
  }
}
void euler_quat(const double e[3], int order, double q[4]) {
  Mat m;
  mat_euler(e, MIN(order, 5), &m);
  mat_q(&m, q);
}
void quat_euler(const double q[4], int order, double e[3]) {
  Mat m;
  int i, j, k, odd;
  double c;
  order = MIN(order, 5);
  mat_quat(q, &m);
  i = ord_ax[order][0], j = ord_ax[order][1], k = ord_ax[order][2];
  odd = (i + 1) % 3 != j;
  c = hypot(m.m[i][i], m.m[j][i]);
  if (c > 1e-9) e[i] = atan2(m.m[k][j], m.m[k][k]), e[j] = atan2(-m.m[k][i], c), e[k] = atan2(m.m[j][i], m.m[i][i]);
  else e[i] = atan2(-m.m[j][k], m.m[j][j]), e[j] = atan2(-m.m[k][i], c), e[k] = 0;
  if (odd) FOR(z, 3) e[z] = -e[z];
}
void mat_split(const Mat *a, double loc[3], double q[4], double sc[3]) {
  Mat m = *a;
  V3 c[3];
  FOR(i, 3) loc[i] = a->m[i][3];
  FOR(i, 3) c[i] = v3(a->m[0][i], a->m[1][i], a->m[2][i]), sc[i] = vlen(c[i]);
  if (vdot(vcross(c[0], c[1]), c[2]) < 0) FOR(i, 3) sc[i] = -sc[i];
  c[0] = sc[0] ? vmul(c[0], 1 / sc[0]) : v3(1, 0, 0);
  c[1] = vnorm(vsub(sc[1] ? vmul(c[1], 1 / sc[1]) : v3(0, 1, 0), vmul(c[0], sc[1] ? vdot(c[0], c[1]) / sc[1] : 0)));
  if (vlen(c[1]) < .5) c[1] = frame_of(v3(0, 0, 0), c[0]).x;
  c[2] = vcross(c[0], c[1]);
  FOR(i, 3) FOR(r, 3) m.m[r][i] = comp(c[i], r);
  mat_q(&m, q);
}
int mat_inv(const Mat *a, Mat *o) {
  double d, (*m)[4] = (double (*)[4])a->m;
  Mat r;
  FOR(i, 3) FOR(j, 3) {
    int a1 = (j + 1) % 3, a2 = (j + 2) % 3, b1 = (i + 1) % 3, b2 = (i + 2) % 3;
    r.m[i][j] = m[a1][b1] * m[a2][b2] - m[a1][b2] * m[a2][b1];
  }
  d = m[0][0] * r.m[0][0] + m[0][1] * r.m[1][0] + m[0][2] * r.m[2][0];
  if (fabs(d) < 1e-60) {
    *o = mat_id();
    return 0;
  }
  FOR(i, 3) FOR(j, 3) r.m[i][j] /= d;
  FOR(i, 3) r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
  *o = r;
  return 1;
}
void mat_local(const Obj *o, Mat *m) {
  if (o->rotmode == 6) mat_quat(o->quat, m);
  else mat_euler(o->rot, o->rotmode, m);
  FOR(r, 3) {
    FOR(c, 3) m->m[r][c] *= o->scale[c];
    m->m[r][3] = o->loc[r];
  }
}
void obj_set_world(Scene *s, Obj *o, const Mat *w) {
  const Obj *p = obj_get(s, o->parent);
  Mat l = *w, i;
  if (p) {
    i = mat_mul(&p->world, &o->pinv);
    mat_inv(&i, &i);
    l = mat_mul(&i, w);
  }
  mat_split(&l, o->loc, o->quat, o->scale);
  if (o->rotmode != 6) quat_euler(o->quat, o->rotmode, o->rot);
  o->world = *w;
  s->gen = stamp();
}

/* ── curves and texts ──────────────────────────────────────────────── */
typedef struct { V3 p, t, n; double r; } CP;                 /* place, direction, up, thickness */
static void spline_auto(Spline *s) {                         /* handles that are not free */
  FOR(i, s->n) {
    BP *b = &s->p[i];
    const BP *p = i ? b - 1 : s->cyclic ? &s->p[s->n - 1] : NULL, *q = i + 1 < s->n ? b + 1 : s->cyclic ? s->p : NULL;
    if (b->hl == 1 && p) b->l = vmix(b->p, p->p, 1 / 3.);
    if (b->hr == 1 && q) b->r = vmix(b->p, q->p, 1 / 3.);
    if (b->hl == 3 || b->hr == 3) {
      V3 a = p ? vsub(b->p, p->p) : vsub(q ? q->p : b->p, b->p), c = q ? vsub(q->p, b->p) : a, t;
      double la = vlen(a), lc = vlen(c);
      t = vadd(la > 0 ? vmul(a, 1 / la) : a, lc > 0 ? vmul(c, 1 / lc) : c);
      t = vmul(t, 1 / 2.5614);
      if (b->hl == 3) b->l = vmad(b->p, t, -la);
      if (b->hr == 3) b->r = vmad(b->p, t, lc);
    }
  }
}
static int spline_pts(const Spline *s0, int res, CP **out) { /* a polyline with steady frames; closed ones do not repeat the start */
  Spline s = *s0;
  CP *o = NULL;
  int n = 0, seg, k = MAX(s.res > 0 ? s.res : res, 1);
  if (s.n < 1) return *out = NULL, 0;
  s.p = xdup(s0->p, sizeof(BP) * (size_t)s.n);
  seg = s.cyclic ? s.n : s.n - 1;
  if (s.kind == 1) {
    spline_auto(&s);
    FOR(i, seg) {
      const BP *a = &s.p[i], *b = &s.p[(i + 1) % s.n];
      FOR(j, k + (i == seg - 1 && !s.cyclic)) {
        double t = (double)j / k, u = 1 - t;
        V3 p = vadd(vadd(vmul(a->p, u * u * u), vmul(a->r, 3 * u * u * t)), vadd(vmul(b->l, 3 * u * t * t), vmul(b->p, t * t * t)));
        PUSH(o, n, (CP) { p, { 0, 0, 0 }, { 0, 0, 0 }, a->radius * u + b->radius * t });
      }
    }
  }
  else if (s.kind == 2 && s.n > 2) {                         /* de Boor with weights; open ones reach their ends */
    int ord = CLAMP(s.order, 2, MIN(s.n, 6)), deg = ord - 1, spans = s.cyclic ? s.n : s.n - deg;
    FOR(i, spans * k + !s.cyclic) {
      double t = (double)i / k, d[6][5];
      int at = MIN((int)t, spans - 1);
      FOR(j, ord) {
        const BP *b = &s.p[(at + j) % s.n];
        double w = b->w > 0 ? b->w : 1;
        d[j][0] = b->p.x * w, d[j][1] = b->p.y * w, d[j][2] = b->p.z * w, d[j][3] = w, d[j][4] = b->radius;
      }
      for (int r = 1; r <= deg; r++) for (int j = deg; j >= r; j--) {
          double k0 = at + j - deg, k1 = at + j + 1 - r, a;
          if (!s.cyclic) k0 = fmax(k0, 0), k1 = fmin(k1, spans);
          a = k1 > k0 ? (t - k0) / (k1 - k0) : 0;
          FOR(z, 5) d[j][z] = d[j - 1][z] * (1 - a) + d[j][z] * a;
        }
      PUSH(o, n, (CP) { v3(d[deg][0] / d[deg][3], d[deg][1] / d[deg][3], d[deg][2] / d[deg][3]), { 0, 0, 0 }, { 0, 0, 0 }, d[deg][4] });
    }
  }
  else FOR(i, s.n) PUSH(o, n, (CP) { s.p[i].p, { 0, 0, 0 }, { 0, 0, 0 }, s.p[i].radius });
  FOR(i, n) {
    V3 a = i || s.cyclic ? vnorm(vsub(o[i].p, o[(i + n - 1) % n].p)) : v3(0, 0, 0), b = i + 1 < n || s.cyclic ? vnorm(vsub(o[(i + 1) % n].p, o[i].p)) : a;
    if (!i && !s.cyclic) a = b;
    o[i].t = vnorm(vadd(a, b));
    if (vlen(o[i].t) < .5) o[i].t = b;
  }
  if (n) {                                                   /* the up direction follows without twisting */
    V3 u = vsub(v3(0, 0, 1), vmul(o[0].t, o[0].t.z));
    if (vlen(u) < 1e-3) u = vcross(o[0].t, v3(1, 0, 0));
    o[0].n = vnorm(u);
    for (int i = 1; i < n; i++) {
      V3 x = vcross(o[i - 1].t, o[i].t);
      u = o[i - 1].n;
      if (vlen(x) > 1e-9) {
        Mat r = mat_rot(v3(0, 0, 0), vnorm(x), atan2(vlen(x), vdot(o[i - 1].t, o[i].t)) / DEG);
        u = mat_dir(&r, u);
      }
      o[i].n = vnorm(vmad(u, o[i].t, -vdot(u, o[i].t)));
    }
    if (s.cyclic && n > 2) {                                 /* the rest of the turn is spread out */
      V3 x = vcross(o[n - 1].t, o[0].t), v = o[n - 1].n;
      double a;
      if (vlen(x) > 1e-9) {
        Mat r = mat_rot(v3(0, 0, 0), vnorm(x), atan2(vlen(x), vdot(o[n - 1].t, o[0].t)) / DEG);
        v = mat_dir(&r, v);
      }
      a = atan2(vdot(vcross(v, o[0].n), o[0].t), vdot(v, o[0].n));
      FOR(i, n) {
        Mat r = mat_rot(v3(0, 0, 0), o[i].t, a * i / n / DEG);
        o[i].n = mat_dir(&r, o[i].n);
      }
    }
  }
  free(s.p);
  *out = o;
  return n;
}
static V3 path_at(const Data *d, double t, V3 *dir) {        /* t: 0 to 1 along the first spline */
  CP *c;
  int n = d && d->nsp ? spline_pts(&d->sp[0], d->res, &c) : 0, cyc = n && d->sp[0].cyclic, m = cyc ? n : n - 1;
  double L = 0, at = 0;
  V3 p = v3(0, 0, 0);
  if (dir) *dir = v3(0, 1, 0);
  if (n < 2) {
    if (n) p = c[0].p, free(c);
    return p;
  }
  FOR(i, m) L += vdist(c[i].p, c[(i + 1) % n].p);
  t = (cyc ? t - floor(t) : CLAMP(t, 0, 1)) * L;
  FOR(i, m) {
    double l = vdist(c[i].p, c[(i + 1) % n].p);
    if (at + l >= t || i == m - 1) {
      double u = l > 0 ? CLAMP((t - at) / l, 0, 1) : 0;
      p = vmix(c[i].p, c[(i + 1) % n].p, u);
      if (dir) *dir = vnorm(vmix(c[i].t, c[(i + 1) % n].t, u));
      break;
    }
    at += l;
  }
  free(c);
  return p;
}
static void flat_area(PMesh *m, const Pts *l, int n, double ext, double bev, int bres) {       /* closed outlines, filled, with depth and round rims */
  FOR(i, n) {                                                /* outer ones with their holes */
    int in = 0, lens[256], nl = 0, tot = 0, (*t)[3], nt, v0;
    const Pts *pick[256];
    V2 *p;
#define INSIDE(q, z) ({ int c_ = 0; FOR(a_, (z)->n) { V2 u_ = (z)->p[a_], w_ = (z)->p[(a_ + 1) % (z)->n]; if ((u_.y > (q).y) != (w_.y > (q).y) && (q).x < (w_.x - u_.x) * ((q).y - u_.y) / (w_.y - u_.y) + u_.x) c_ = !c_; } c_; })
    FOR(j, n) if (j != i) in += INSIDE(l[i].p[0], &l[j]);
    if (in & 1) continue;
    pick[nl] = &l[i], lens[nl++] = l[i].n;
    FOR(j, n) if (j != i && nl < 256) {
      int deep = 0;
      if (!INSIDE(l[j].p[0], &l[i])) continue;
      FOR(k, n) if (k != j) deep += INSIDE(l[j].p[0], &l[k]);
      if (deep == in + 1) pick[nl] = &l[j], lens[nl++] = l[j].n;
    }
#undef INSIDE
    FOR(j, nl) tot += lens[j];
    p = xalloc(sizeof *p * (size_t)tot);
    tot = 0;
    FOR(j, nl) {                                             /* outline left around, holes right around */
      double A = 0;
      int rev;
      FOR(k, lens[j]) A += pick[j]->p[k].x * pick[j]->p[(k + 1) % lens[j]].y - pick[j]->p[(k + 1) % lens[j]].x * pick[j]->p[k].y;
      rev = (A < 0) != (j > 0);
      FOR(k, lens[j]) p[tot++] = pick[j]->p[rev ? lens[j] - 1 - k : k];
    }
    nt = triangulate(p, lens, nl, &t);
    v0 = m->nv;
    if (ext <= 0 && bev <= 0) {
      FOR(k, tot) pm_vert(m, v3(p[k].x, p[k].y, 0), 0);
      FOR(k, nt) {
        int q[3] = { v0 + t[k][0], v0 + t[k][1], v0 + t[k][2] };
        pm_face(m, 3, q, 0, 0);
      }
    }
    else {
      int rows = bev > 0 ? 2 * (bres + 1) : 2, s = 0;        /* from the front to the back */
      V2 *out = xalloc(sizeof *out * (size_t)tot);
      FOR(j, nl) {
        FOR(k, lens[j]) {
          V2 a = p[s + (k + lens[j] - 1) % lens[j]], b = p[s + k], c = p[s + (k + 1) % lens[j]];
          double l1 = hypot(b.x - a.x, b.y - a.y), l2 = hypot(c.x - b.x, c.y - b.y), nx, ny, q;
          V2 n1 = v2((b.y - a.y) / fmax(l1, 1e-12), -(b.x - a.x) / fmax(l1, 1e-12)), n2 = v2((c.y - b.y) / fmax(l2, 1e-12), -(c.x - b.x) / fmax(l2, 1e-12));
          nx = n1.x + n2.x, ny = n1.y + n2.y, q = hypot(nx, ny);
          if (q < 1e-6) nx = n1.x, ny = n1.y, q = 1;
          q = fmin(2 / (q * q), 1.6);
          out[s + k] = v2(nx * q, ny * q);
        }
        s += lens[j];
      }
      FOR(r, rows) {
        double z, o = 0;
        if (bev > 0) {
          int h = rows / 2, front = r < h, i2 = front ? r : rows - 1 - r;
          double a = M_PI / 2 * i2 / MAX(h - 1, 1);
          z = ext + bev * cos(a), o = bev * sin(a);
          if (h == 1) z = ext, o = 0;
          if (!front) z = -z;
        }
        else z = r ? -ext : ext;
        FOR(k, tot) pm_vert(m, v3(p[k].x + out[k].x * o, p[k].y + out[k].y * o, z), 0);
      }
      FOR(k, nt) {
        int q[3] = { v0 + t[k][0], v0 + t[k][1], v0 + t[k][2] }, w[3] = { q[2] + (rows - 1) * tot, q[1] + (rows - 1) * tot, q[0] + (rows - 1) * tot };
        pm_face(m, 3, q, 0, 0), pm_face(m, 3, w, 0, 0);
      }
      FOR(r, rows - 1) {
        s = 0;
        FOR(j, nl) {
          FOR(k, lens[j]) {
            int a = v0 + r * tot + s + k, b = v0 + r * tot + s + (k + 1) % lens[j], q[4] = { b, a, a + tot, b + tot };
            pm_face(m, 4, q, 0, bev > 0 ? SMOOTH : 0);
          }
          s += lens[j];
        }
      }
      free(out);
    }
    free(p), free(t);
  }
}
PMesh *data_mesh(Scene *s, const Data *d) {
  PMesh *m;
  (void)s;
  if (d->kind == D_MESH) return pm_ref(d->m);
  m = pm_new();
  if (d->kind == D_TEXT) {
    Pts *l = NULL;
    int n = 0, row = 0;
    char *t = sdup(d->text ? d->text : ""), *q = t, *e;
    for (; q; q = e, row++) {
      Pts *a;
      int k;
      double lo = 1e300, hi = -1e300, dx;
      e = strchr(q, '\n');
      if (e) *e++ = 0;
      k = text_loops(q, v2(0, -row * d->size), d->size, &a);
      FOR(i, k) FOR(j, a[i].n) lo = fmin(lo, a[i].p[j].x), hi = fmax(hi, a[i].p[j].x);
      dx = hi < lo || !d->align ? 0 : d->align == 1 ? -(lo + hi) / 2 : -hi;
      FOR(i, k) {
        FOR(j, a[i].n) a[i].p[j].x += dx;
        PUSH(l, n, a[i]);
      }
      free(a);
    }
    flat_area(m, l, n, d->extrude, d->bevel, d->bevel_res);
    FOR(i, n) free(l[i].p);
    free(l), free(t);
  }
  else if (d->kind == D_CURVE) {
    if (!d->dim3 && !(d->bevel > 0 && !d->extrude && 0)) {   /* flat: closed outlines are filled */
      Pts *l = NULL;
      int n = 0;
      FOR(i, d->nsp) if (d->sp[i].cyclic) {
        CP *c;
        int k = spline_pts(&d->sp[i], d->res, &c);
        Pts q = {0};
        FOR(j, k) PUSH(q.p, q.n, v2(c[j].p.x, c[j].p.y));
        free(c);
        if (k > 2) PUSH(l, n, q);
        else free(q.p);
      }
      flat_area(m, l, n, d->extrude, d->bevel, d->bevel_res);
      FOR(i, n) free(l[i].p);
      free(l);
    }
    FOR(i, d->nsp) if (d->dim3 || !d->sp[i].cyclic) {
      CP *c;
      int k = spline_pts(&d->sp[i], d->res, &c), cyc = d->sp[i].cyclic, v0 = m->nv, nr;
      if (k < 2) {
        free(c);
        continue;
      }
      if (d->bevel <= 0 && d->extrude <= 0) {                /* a bare line */
        FOR(j, k) pm_vert(m, c[j].p, 0);
        FOR(j, cyc ? k : k - 1) pm_eadd(m, v0 + j, v0 + (j + 1) % k, LOOSE, 0);
        free(c);
        continue;
      }
      if (d->bevel <= 0) {                                   /* a ribbon */
        FOR(j, k) pm_vert(m, vmad(c[j].p, c[j].n, d->extrude * c[j].r), 0), pm_vert(m, vmad(c[j].p, c[j].n, -d->extrude * c[j].r), 0);
        FOR(j, cyc ? k : k - 1) {
          int a = v0 + j * 2, b = v0 + (j + 1) % k * 2, q[4] = { a, a + 1, b + 1, b };
          pm_face(m, 4, q, 0, SMOOTH);
        }
        free(c);
        continue;
      }
      nr = 4 + 2 * d->bevel_res + (d->extrude > 0 ? 2 : 0);
      FOR(j, k) {
        V3 u = c[j].n, x = vcross(u, c[j].t);
        FOR(z, nr) {
          double a = 2 * M_PI * z / nr, up = sin(a) * d->bevel, si = cos(a) * d->bevel;
          if (d->extrude > 0) {
            int h = nr / 2, y = z % h;
            a = M_PI * y / (h - 1) + (z >= h ? M_PI : 0);
            up = sin(a) * d->bevel + (z >= h ? -d->extrude : d->extrude), si = cos(a) * d->bevel;
          }
          pm_vert(m, vadd(c[j].p, vadd(vmul(x, si * c[j].r), vmul(u, up * c[j].r))), 0);
        }
      }
      FOR(j, cyc ? k : k - 1) FOR(z, nr) {
        int a = v0 + j * nr, b = v0 + (j + 1) % k * nr, y = (z + 1) % nr, q[4] = { a + z, a + y, b + y, b + z };
        pm_face(m, 4, q, 0, SMOOTH);
      }
      if (d->caps && !cyc) FOR(z, 2) {
          int *q = xalloc(sizeof(int) * (size_t)nr);
          FOR(y, nr) q[y] = v0 + (z ? (k - 1) * nr + y : nr - 1 - y);
          pm_face(m, nr, q, 0, 0);
          free(q);
        }
      free(c);
    }
  }
  pm_link(m, NULL, NULL);
  return m;
}

/* ── patterns ──────────────────────────────────────────────────────── */
static uint32_t hash3(int x, int y, int z) {
  uint32_t h = (uint32_t)x * 0x8DA6B343u ^ (uint32_t)y * 0xD8163841u ^ (uint32_t)z * 0xCB1AB31Fu;
  h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
  return h;
}
static double h01(int x, int y, int z, int k) {
  return hash3(x + k * 131, y - k * 57, z + k * 911) / 4294967296.;
}
static double perlin(V3 p) {                                 /* -1 .. 1 */
  int x = (int)floor(p.x), y = (int)floor(p.y), z = (int)floor(p.z);
  double fx = p.x - x, fy = p.y - y, fz = p.z - z, u = fx * fx * fx * (fx * (fx * 6 - 15) + 10), v = fy * fy * fy * (fy * (fy * 6 - 15) + 10), w = fz * fz * fz * (fz * (fz * 6 - 15) + 10), g[8];
  FOR(i, 8) {
    uint32_t h = hash3(x + (i & 1), y + (i >> 1 & 1), z + (i >> 2)) & 15;
    double a = fx - (i & 1), b = fy - (i >> 1 & 1), c = fz - (i >> 2), q = h < 8 ? a : b, r = h < 4 ? b : h == 12 || h == 14 ? a : c;
    g[i] = (h & 1 ? -q : q) + (h & 2 ? -r : r);
  }
#define LP(a, b, t) ((a) + ((b) - (a)) * (t))
  return LP(LP(LP(g[0], g[1], u), LP(g[2], g[3], u), v), LP(LP(g[4], g[5], u), LP(g[6], g[7], u), v), w) * .982;
}
static double fbm(V3 p, double detail, double rough, double lac, int norm) {
  double a = 1, s = 0, m = 0;
  int n = (int)CLAMP(detail, 0, 15);
  FOR(i, n + 1) {
    s += perlin(p) * a, m += a;
    a *= rough, p = vmul(p, lac);
  }
  if (detail - n > 1e-6) s += perlin(p) * a * (detail - n), m += a * (detail - n);
  return norm ? .5 + .5 * s / m : s;
}
static double voronoi(V3 p, int feat, int metric, double rnd, V3 *cell, uint32_t *id) {
  int x = (int)floor(p.x), y = (int)floor(p.y), z = (int)floor(p.z);
  double d1 = 1e9, d2 = 1e9;
  V3 c1 = p;
  for (int k = -1; k <= 1; k++) for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
        V3 q = v3(x + i + .5 + (h01(x + i, y + j, z + k, 1) - .5) * rnd, y + j + .5 + (h01(x + i, y + j, z + k, 2) - .5) * rnd, z + k + .5 + (h01(x + i, y + j, z + k, 3) - .5) * rnd), e = vsub(q, p);
        double d = metric == 1 ? fabs(e.x) + fabs(e.y) + fabs(e.z) : metric == 2 ? fmax(fabs(e.x), fmax(fabs(e.y), fabs(e.z))) : vlen(e);
        if (d < d1) d2 = d1, d1 = d, c1 = q, *id = hash3(x + i, y + j, z + k);
        else if (d < d2) d2 = d;
      }
  *cell = c1;
  return feat == 1 ? d2 : feat == 3 ? (d2 - d1) / 2 : d1;
}

/* ── modifiers ─────────────────────────────────────────────────────── */
static void bool_op(PMesh *m, const PMesh *b, const Mat *x, int op, char *err, size_t cap) {
  V3 lo, hi, l2, h2;
  Mesh *A, *B, *R;
  Mat up = mat_id(), y;
  double k, big;
  PMesh *t = pm_copy(m), *o;
  int off = 0;
  if (!m->nf || !b->nf) {
    pm_free(t);
    if (op == OP_AND) t = pm_new(), pm_take(m, t);
    return;
  }
  pm_bounds(m, &lo, &hi), pm_bounds(b, &l2, &h2);
  big = fmax(vdist(lo, hi), 1e-9);
  k = 100 / big;                                             /* as many millimetres as the engine likes */
  FOR(i, 3) up.m[i][i] = k;
  A = pm_solid(t, &up);
  {
    PMesh *c = pm_new();
    y = mat_mul(&up, x);
    pm_append(c, b, &y, NULL);
    pm_link(c, NULL, NULL);
    off = t->nf;
    B = pm_solid(c, NULL);
    FOR(i, B->ns) B->s[i].feat += (uint32_t)off;
    pm_free(c);
  }
  R = mesh_bool(A, B, op);
  if (R && R->nt) {
    FOR(i, R->nv) R->v[i] = vmul(R->v[i], 1 / k);
    o = pm_from_solid(R, 2);
    pm_take(m, o);
  }
  else if (op == OP_AND || op == OP_CUT) o = pm_new(), pm_take(m, o);
  else if (cap) snprintf(err, cap, _("The boolean failed"));
  if (R) mesh_free(R);
  mesh_free(A), mesh_free(B);
  pm_free(t);
}
static double tex_height(int kind, V3 p, double size, int depth) {
  uint32_t id;
  V3 c;
  p = vmul(p, 1 / fmax(size, 1e-6));
  if (kind == 1 || kind == 6) return fbm(p, depth, .5, 2, 1);
  if (kind == 2) return fmin(voronoi(p, 0, 0, 1, &c, &id), 1);
  if (kind == 3) return .5 + .5 * sin((p.x + p.y + p.z) * 10 / 2);
  if (kind == 4) return .5 + .5 * sin((p.x + p.y + p.z) * 5 + 5 * fbm(p, depth, .5, 2, 0));
  if (kind == 5) return CLAMP(.5 + fbm(p, MAX(depth, 4), .5, 2, 0) * .8, 0, 1);
  return 1;
}
static uint64_t fnv(uint64_t h, const void *p, size_t n) {
  const unsigned char *s = p;
  while (n--) h = (h ^ *s++) * 1099511628211ull;
  return h;
}
/* ── hair and clothes that follow with weight ──────────────────────── */
/* The mesh is carried by a few hundred particles. The modelled shape is how it hangs while the object stands upright; when
   the object leans, moves or stops, gravity and inertia pull the particles away from it, springs and the neighbours hold them,
   and the other parts of the same figure push them out. Every frame from the first one is computed once and kept. */
typedef struct {
  const Scene *s;
  int id, n, count;                                          /* particles, frames */
  uint64_t key, used;
  float *x;                                                  /* how far each is from its place, in the object */
  V3 *st;                                                    /* where they are, how fast, and where they were pulled to: to go on from */
} Cloth;
static Cloth g_cl[48];
static uint64_t g_clused;
enum { CL_SL = 32 };
typedef struct { const Obj *o; double z0, z1, c[CL_SL][4]; Mat inv, w; int off; } Hull;      /* slices along z: middle and half widths */
static uint64_t data_key(const Data *d);
static void obj_when(const Scene *s, const Obj *o, double t, Mat *m) {      /* by its curves and those of its parents */
  *m = mat_id();
  for (int deep = 0; o && deep < 60; deep++) {
    Obj q = *o;
    Mat l;
    FOR(i, s->nfc) {
      const FCurve *f = &s->fc[i];
      double *p;
      if (f->own != O_OBJ || f->id != o->id || !f->nk) continue;
      p = !strcmp(f->path, "location") ? q.loc : !strcmp(f->path, "rotation_euler") ? q.rot : !strcmp(f->path, "rotation_quaternion") ? q.quat : !strcmp(f->path, "scale") ? q.scale : NULL;
      if (p && f->idx >= 0 && f->idx < (p == q.quat ? 4 : 3)) p[f->idx] = fc_at(f, t);
    }
    mat_local(&q, &l);
    *m = mat_mul(&l, m);
    if ((o = obj_get(s, o->parent))) *m = mat_mul(&q.pinv, m);
  }
}
static int root_of(const Scene *s, const Obj *o) {
  for (int k = 0; k < 60 && obj_get(s, o->parent); k++) o = obj_get(s, o->parent);
  return o->id;
}
static int below_of(const Scene *s, const Obj *o, int id) {
  for (int k = 0; k < 60 && o; k++, o = obj_get(s, o->parent)) if (o->id == id) return 1;
  return 0;
}
static void hull_when(const Scene *s, Hull *h, double t) {
  obj_when(s, h->o, t, &h->w);
  h->off = fabs(vdot(mat_dir(&h->w, v3(1, 0, 0)), vcross(mat_dir(&h->w, v3(0, 1, 0)), mat_dir(&h->w, v3(0, 0, 1))))) < 1e-9 || !mat_inv(&h->w, &h->inv);      /* scaled to nothing */
}
static double hull_at(const Hull *h, V3 p, V3 *c, double r[2]) {      /* 1 on the surface, less inside */
  double z = (p.z - h->z0) / (h->z1 - h->z0) * CL_SL - .5, f, x, y;
  int i;
  if (z < -.5 || z > CL_SL - .5) return 1e9;
  z = CLAMP(z, 0, CL_SL - 1.001), i = (int)z, f = z - i;
#define HULL_AT(k) (h->c[i][k] * (1 - f) + h->c[i + 1][k] * f)
  *c = v3(HULL_AT(0), HULL_AT(1), p.z), r[0] = HULL_AT(2), r[1] = HULL_AT(3);
#undef HULL_AT
  if (r[0] < 1e-9 || r[1] < 1e-9) return 1e9;
  x = (p.x - c->x) / r[0], y = (p.y - c->y) / r[1];
  return sqrt(x * x + y * y);
}
static V3 hull_out(V3 p, V3 mid, const double r[2], const float d[2], double al, double part) {      /* p moved towards the side d until it is at al */
  double x = (p.x - mid.x) / r[0], y = (p.y - mid.y) / r[1], b = x * d[0] + y * d[1], t = (sqrt(fmax(b * b + al * al - x * x - y * y, 0)) - b) * part;
  return v3(p.x + t * d[0] * r[0], p.y + t * d[1] * r[1], p.z);
}
static void hull_side(V3 p, V3 mid, const double r[2], double e, float d[2]) {
  d[0] = (float)((p.x - mid.x) / r[0] / fmax(e, 1e-9)), d[1] = (float)((p.y - mid.y) / r[1] / fmax(e, 1e-9));
}
static void cloth_run(Scene *s, Obj *o, PMesh *m, const double *v) {
  V3 lo, hi, *rest;
  double cell, start = s->set.start, dt;
  int g[3], *grid, n = 0, *cnt, (*lk)[2] = NULL, nl = 0, nh = 0, frame = MAX(s->set.frame - s->set.start, 0), sub = 4;
  double *fr, *ln = NULL;
  float *allow = NULL, *push = NULL, (*side)[2] = NULL;
  V3 *bind = NULL;
  Hull *h = NULL;
  uint64_t key;
  Cloth *c = NULL;
  Mat w0;
  if (!m->nv) return;
  pm_bounds(m, &lo, &hi);
  cell = fmax(fmax(hi.x - lo.x, hi.y - lo.y), hi.z - lo.z) / CLAMP(v[12], 2, 40);
  if (!(cell > 1e-9)) return;
  frame = MIN(frame, 100000);
  FOR(k, 3) g[k] = (int)((comp(hi, k) - comp(lo, k)) / cell) + 1;
  grid = xalloc(sizeof(int) * (size_t)(g[0] * g[1] * g[2]));
  FOR(i, g[0] * g[1] * g[2]) grid[i] = -1;
#define CL_CELL(p, k) CLAMP((int)((comp(p, k) - comp(lo, k)) / cell), 0, g[k] - 1)
  FOR(i, m->nv) {
    int *q = &grid[(CL_CELL(m->v[i], 2) * g[1] + CL_CELL(m->v[i], 1)) * g[0] + CL_CELL(m->v[i], 0)];
    if (*q < 0) *q = n++;
  }
  rest = xalloc(sizeof(V3) * (size_t)n), cnt = xalloc(sizeof(int) * (size_t)n), fr = xalloc(sizeof(double) * (size_t)n);
  memset(rest, 0, sizeof(V3) * (size_t)n), memset(cnt, 0, sizeof(int) * (size_t)n);
  FOR(i, m->nv) {
    int q = grid[(CL_CELL(m->v[i], 2) * g[1] + CL_CELL(m->v[i], 1)) * g[0] + CL_CELL(m->v[i], 0)];
    rest[q] = vadd(rest[q], m->v[i]), cnt[q]++;
  }
  FOR(i, n) {
    double u;
    rest[i] = vmul(rest[i], 1. / cnt[i]);
    u = CLAMP((v[8] - (rest[i].z - lo.z) / fmax(hi.z - lo.z, 1e-9)) / fmax(v[8] - v[9], 1e-6), 0, 1);
    fr[i] = v[10] ? sin(M_PI * u) * sin(M_PI * u) : u * u * (3 - 2 * u);
    if (fr[i] < 1e-4) fr[i] = 0;
  }
  obj_when(s, o, start, &w0);
  key = fnv(14695981039346656037ull, v, sizeof(double) * NPAR), key = fnv(key, &w0, sizeof w0), key = fnv(key, &s->set.fps, sizeof s->set.fps), key = fnv(key, &n, sizeof n), key = fnv(key, rest, sizeof(V3) * (size_t)n);
  {                                                          /* the figure it belongs to, and how it moves */
    int root = root_of(s, o);
    FOR(i, s->no) if (root_of(s, &s->o[i]) == root) {
      const Obj *q = &s->o[i];
      const Data *d = data_get(s, q->data);
      FOR(k, s->nfc) if (s->fc[k].own == O_OBJ && s->fc[k].id == q->id && s->fc[k].nk) key = fnv(key, s->fc[k].k, sizeof(Key) * (size_t)s->fc[k].nk), key = fnv(key, s->fc[k].path, strlen(s->fc[k].path)), key = fnv(key, &s->fc[k].idx, sizeof(int));
      if (d && d->kind == D_MESH && d->m->nv >= 50 && v[11] && !below_of(s, q, o->id)) {
        Hull e = { .o = q };
        V3 a, b;
        double x[CL_SL][4];
        Mat w;
        uint64_t dk = data_key(d);
        obj_when(s, q, start, &w);
        key = fnv(key, &w, sizeof w), key = fnv(key, &dk, sizeof dk);
        pm_bounds(d->m, &a, &b);
        e.z0 = a.z, e.z1 = fmax(b.z, a.z + 1e-6);
        FOR(z, CL_SL) x[z][0] = x[z][2] = 1e30, x[z][1] = x[z][3] = -1e30;
        FOR(z, d->m->nv) {
          V3 p = d->m->v[z];
          double *y = x[CLAMP((int)((p.z - e.z0) / (e.z1 - e.z0) * CL_SL), 0, CL_SL - 1)];
          y[0] = fmin(y[0], p.x), y[1] = fmax(y[1], p.x), y[2] = fmin(y[2], p.y), y[3] = fmax(y[3], p.y);
        }
        FOR(z, CL_SL) {
          int y = z, u = z;                                  /* long faces leave slices without a point: those between their neighbours */
          double g[4];
          while (y > 0 && x[y][0] > x[y][1]) y--;
          while (u < CL_SL - 1 && x[u][0] > x[u][1]) u++;
          if (x[y][0] > x[y][1]) y = u;
          if (x[u][0] > x[u][1]) u = y;
          FOR(k, 4) g[k] = u > y ? x[y][k] + (x[u][k] - x[y][k]) * (z - y) / (u - y) : x[y][k];
          e.c[z][0] = (g[0] + g[1]) / 2, e.c[z][1] = (g[2] + g[3]) / 2, e.c[z][2] = (g[1] - g[0]) / 2, e.c[z][3] = (g[3] - g[2]) / 2;
        }
        PUSH(h, nh, e);
      }
    }
  }
  FOR(i, COUNT(g_cl)) if (g_cl[i].x && g_cl[i].s == s && g_cl[i].id == o->id && g_cl[i].key == key) c = &g_cl[i];
  if (!c || frame >= c->count) {                             /* from the first frame */
    int keep = frame + 1, from = -1;
    V3 *x = xalloc(sizeof(V3) * (size_t)n), *vel = xalloc(sizeof(V3) * (size_t)n), *was = xalloc(sizeof(V3) * (size_t)n), *to = xalloc(sizeof(V3) * (size_t)n), *to0 = xalloc(sizeof(V3) * (size_t)n);
    Mat w = w0;
    if (!c) {
      c = &g_cl[0];
      FOR(i, COUNT(g_cl)) if (!g_cl[i].x || g_cl[i].used < c->used) {
          c = &g_cl[i];
          if (!c->x) break;
        }
    }
    if (c->x && c->s == s && c->id == o->id && c->key == key && c->n == n) {      /* on from the last one known */
      from = c->count;
      c->x = xrealloc(c->x, sizeof(float) * 3 * (size_t)n * (size_t)keep), c->count = keep;
      obj_when(s, o, start + from - 1, &w);
    }
    else {
      free(c->x), free(c->st);
      *c = (Cloth) { s, o->id, n, keep, key, 0, xalloc(sizeof(float) * 3 * (size_t)n * (size_t)keep), xalloc(sizeof(V3) * 3 * (size_t)n) };
    }
    FOR(z, g[2]) FOR(y, g[1]) FOR(q, g[0]) {                 /* neighbours */
          int a = grid[(z * g[1] + y) * g[0] + q];
          if (a >= 0) FOR(k, 27) if (k > 13) {
              int X = q + k % 3 - 1, Y = y + k / 3 % 3 - 1, Z = z + k / 9 - 1, b;
              if (X < 0 || Y < 0 || Z < 0 || X >= g[0] || Y >= g[1] || Z >= g[2] || (b = grid[(Z * g[1] + Y) * g[0] + X]) < 0 || (fr[a] == 0 && fr[b] == 0)) continue;
              {
                int e[2] = { a, b }, was_ = nl;
                lk = xrealloc(lk, sizeof *lk * (size_t)(nl + 1)), memcpy(lk[nl++], e, sizeof e);
                ln = xrealloc(ln, sizeof *ln * (size_t)nl), ln[was_] = vdist(mat_pt(&w0, rest[a]), mat_pt(&w0, rest[b]));
              }
            }
        }
    allow = xalloc(sizeof(float) * (size_t)(n * nh + 1)), side = xalloc(sizeof *side * (size_t)(n * nh + 1));
    FOR(k, nh) {                                             /* what lies inside something from the start is left alone there */
      Mat q;
      hull_when(s, &h[k], start);
      q = mat_mul(&h[k].inv, &w0);
      FOR(i, n) {
        V3 a;
        double r[2], e = h[k].off ? 0 : hull_at(&h[k], mat_pt(&q, rest[i]), &a, r);
        if (v[13] && e >= .75 && e < 1e8) hull_side(mat_pt(&q, rest[i]), a, r, e, side[k * n + i]);
        else side[k * n + i][0] = side[k * n + i][1] = 0;
        allow[k * n + i] = (float)(e < .75 ? 0 : fmin(e, v[13] ? 1.15 : 1.03));
      }
    }
    FOR(i, n) x[i] = to0[i] = mat_pt(&w0, rest[i]), vel[i] = v3(0, 0, 0);
    if (from >= 0) memcpy(x, c->st, sizeof(V3) * (size_t)n), memcpy(vel, c->st + n, sizeof(V3) * (size_t)n), memcpy(to0, c->st + 2 * n, sizeof(V3) * (size_t)n);
    dt = 1. / (MAX(s->set.fps, 1) * sub);
    for (int f = from; f < keep; f++) {
      int steps = f < 0 ? 120 : f == 0 ? 0 : sub;            /* first it comes to rest */
      FOR(q, steps) {
        double t = f < 0 ? 0 : f - 1 + (q + 1.) / sub, gust;
        V3 G, W;
        if (f >= 0) obj_when(s, o, start + t, &w);
        FOR(k, nh) if (f >= 0) hull_when(s, &h[k], start + t);
        G = vmul(vnorm(mat_dir(&w, v3(0, 0, 1))), 9.81 * v[2]), G.z -= 9.81 * v[2];
        FOR(i, n) {
          double om = v[0] * (1 + 5 * (1 - fr[i])), cd = 2 * v[1] * om;
          V3 a, vt;
          to[i] = mat_pt(&w, rest[i]), was[i] = x[i];
          if (fr[i] < 1e-4) {
            x[i] = to[i], vel[i] = v3(0, 0, 0);
            continue;
          }
          vt = vmul(vsub(to[i], to0[i]), 1 / dt);
          gust = 1 + v[7] * (sin(t * .21 + x[i].x * 3) * .6 + sin(t * .47 + 1.7 + x[i].z * 5) * .4);
          W = v3(v[4] * gust, v[5] * gust, v[6] * gust);
          a = vadd(vmul(G, fr[i]), vmul(vsub(W, vel[i]), v[3] * fr[i]));
          a = vadd(a, vadd(vmul(vsub(to[i], x[i]), om * om), vmul(vt, cd)));
          vel[i] = vmul(vmad(vel[i], a, dt), 1 / (1 + cd * dt + om * om * dt * dt));
          x[i] = vmad(x[i], vel[i], dt);
        }
        FOR(z, 3) {
          FOR(k, nl) {
            int a = lk[k][0], b = lk[k][1];
            double fa = fr[a] < 1e-4 ? 0 : 1, fb = fr[b] < 1e-4 ? 0 : 1, l = vdist(x[a], x[b]);
            V3 e = vmul(vsub(x[b], x[a]), .55 * (l - ln[k]) / fmax(l, 1e-12) / (fa + fb));
            x[a] = vmad(x[a], e, fa), x[b] = vmad(x[b], e, -fb);
          }
          if (z == 1 || (z == 2 && v[13])) FOR(k, nh) if (!h[k].off) FOR(i, n) {
              float al = allow[k * n + i];
              V3 p, mid;
              double r[2], e, hz;
              const double *q = h[k].inv.m[2];
              if (al <= 0 || fr[i] < 1e-4) continue;
              hz = q[0] * x[i].x + q[1] * x[i].y + q[2] * x[i].z + q[3];
              if (hz < h[k].z0 || hz > h[k].z1) continue;
              p = mat_pt(&h[k].inv, x[i]), e = hull_at(&h[k], p, &mid, r);
              if (e >= al) continue;
              if (side[k * n + i][0] || side[k * n + i][1]) p = hull_out(p, mid, r, side[k * n + i], al, 1);
              else if (e < .3) continue;
              else p.x = mid.x + (p.x - mid.x) * al / e, p.y = mid.y + (p.y - mid.y) * al / e;
              x[i] = mat_pt(&h[k].w, p);
            }
        }
        FOR(i, n) {
          V3 u = vmul(vsub(x[i], was[i]), 1 / dt);
          double l = vlen(u);
          if (fr[i] >= 1e-4) vel[i] = l > 40 ? vmul(u, 40 / l) : u;
        }
        { V3 *y = to0; to0 = to, to = y; }
      }
      if (f < 0) {                                           /* and then it is already on its way */
        Mat a;
        obj_when(s, o, start + 1. / sub, &a);
        FOR(i, n) vel[i] = vmul(vsub(mat_pt(&a, rest[i]), mat_pt(&w0, rest[i])), 1 / dt);
      }
      else {
        Mat inv;
        int ok = mat_inv(&w, &inv);
        FOR(i, n) {
          V3 p = !ok ? v3(0, 0, 0) : vsub(mat_pt(&inv, x[i]), rest[i]);
          FOR(k, 3) c->x[((size_t)f * (size_t)n + (size_t)i) * 3 + (size_t)k] = (float)(fr[i] < 1e-4 ? 0 : comp(p, k));
        }
      }
    }
    memcpy(c->st, x, sizeof(V3) * (size_t)n), memcpy(c->st + n, vel, sizeof(V3) * (size_t)n), memcpy(c->st + 2 * n, to0, sizeof(V3) * (size_t)n);
    free(x), free(vel), free(was), free(to), free(to0), free(lk), free(ln), free(allow), free(side);
  }
  c->used = ++g_clused;
  if (v[13]) push = xalloc(sizeof(float) * (size_t)m->nv), bind = xdup(m->v, sizeof(V3) * (size_t)m->nv);
  {
    const float *x = c->x + (size_t)frame * (size_t)n * 3;
    FOR(i, m->nv) {
      V3 p = m->v[i], e = v3(0, 0, 0);
      int q[3] = { CL_CELL(p, 0), CL_CELL(p, 1), CL_CELL(p, 2) };
      double sum = 0;
      FOR(k, 27) {
        int X = q[0] + k % 3 - 1, Y = q[1] + k / 3 % 3 - 1, Z = q[2] + k / 9 - 1, b;
        double a;
        if (X < 0 || Y < 0 || Z < 0 || X >= g[0] || Y >= g[1] || Z >= g[2] || (b = grid[(Z * g[1] + Y) * g[0] + X]) < 0) continue;
        a = fmax(1 - vdist(p, rest[b]) / (1.6 * cell), 1e-6), a *= a;
        e = vmad(e, v3(x[b * 3], x[b * 3 + 1], x[b * 3 + 2]), a), sum += a;
      }
      m->v[i] = vmad(p, e, 1 / sum);
      if (v[13]) p.x = (v[8] - (p.z - lo.z) / fmax(hi.z - lo.z, 1e-9)) * 8, push[i] = (float)CLAMP(p.x, 0, 1);
    }
  }
  if (v[13]) {                                               /* every point stays outside of what it was outside of, such as a skirt around the thighs; what lies over another layer stays over it */
    Mat w, a, b;
    float *e0 = xalloc(sizeof(float) * (size_t)m->nv), (*sd)[2] = xalloc(sizeof *sd * (size_t)m->nv);
    obj_when(s, o, start + frame, &w);
    for (int k = nh - 1; k >= 0; k--) {                      /* the body, which comes first, has the last word over what it carries */
      V3 mid;
      double q[2];
      hull_when(s, &h[k], start);
      if (h[k].off) continue;
      a = mat_mul(&h[k].inv, &w0);
      FOR(i, m->nv) {
        V3 p = mat_pt(&a, bind[i]);
        double e = hull_at(&h[k], p, &mid, q);
        e0[i] = e < 1e8 ? (float)fmin(e, 4) : 0;
        if (e0[i] > 0) hull_side(p, mid, q, e, sd[i]);
      }
      hull_when(s, &h[k], start + frame);
      if (h[k].off) continue;
      a = mat_mul(&h[k].inv, &w), mat_inv(&a, &b);
      FOR(i, m->nv) {
        V3 p = mat_pt(&a, m->v[i]);
        double e = hull_at(&h[k], p, &mid, q), al = 1.1 + .12 * (e0[i] - 1);      /* layers keep a distance, or a ray slips through both */
        if (e0[i] < 1 || e >= al || push[i] <= 0) continue;
        m->v[i] = mat_pt(&b, hull_out(p, mid, q, sd[i], al, push[i] * CLAMP((h[k].z1 - p.z) / (h[k].z1 - h[k].z0) * 24, 0, 1)));
      }
    }
    free(e0), free(sd), free(push), free(bind);
  }
#undef CL_CELL
  free(grid), free(rest), free(cnt), free(fr), free(h);
}
static void mod_run(Scene *s, Obj *o, PMesh *m, const Mod *d, int render, char *err, size_t cap) {
  const double *v = d->v;
  const Obj *t = obj_get(s, d->obj);
  Mat inv, rel = mat_id();
  if (t) {
    mat_inv(&o->world, &inv);
    rel = mat_mul(&inv, &t->world);                          /* from the other object into this one */
  }
#define MT(x) (!strcmp(mod_def[d->type].id, x))
  if (MT("SUBSURF")) FOR(i, (int)CLAMP(render ? v[1] : v[0], 0, 6)) {
      if (m->nf > 2000000) break;
      pm_subsurf(m, v[2] == 1);
    }
  else if (MT("MIRROR")) FOR(ax, 3) {
      Mat ri;
      if (!v[ax]) continue;
      mat_inv(&rel, &ri);
      if (v[6 + ax] && !t) {
        V3 n = v3(ax == 0, ax == 1, ax == 2);
        pm_bisect(m, v3(0, 0, 0), n, 1, 0, 0);
      }
      pm_mirror(m, ax, v[4] ? fmax(v[5], 1e-9) : 0, t ? &ri : NULL, t ? &rel : NULL);
    }
  else if (MT("ARRAY")) {
    PMesh *b = pm_copy(m);
    V3 lo, hi, off = v3(0, 0, 0);
    Mat x = mat_id(), step = mat_id();
    int n = (int)CLAMP(v[0], 1, 10000);
    pm_bounds(m, &lo, &hi);
    if (v[1]) off = v3((hi.x - lo.x) * v[2], (hi.y - lo.y) * v[3], (hi.z - lo.z) * v[4]);
    if (v[5]) off = vadd(off, v3(v[6], v[7], v[8]));
    if (v[9] && t) step = rel;
    FOR(r, 3) step.m[r][3] += comp(off, r);
    if ((double)n * m->nf > 6e6) n = (int)(6e6 / MAX(m->nf, 1)) + 1;
    for (int i = 1; i < n; i++) {
      x = mat_mul(&step, &x);
      pm_append(m, b, &x, NULL);
    }
    pm_link(m, NULL, NULL);
    if (v[11]) pm_weld(m, v[12], 0);
    pm_free(b);
  }
  else if (MT("BEVEL")) {
    Adj a = adj_make(m);
    unsigned char *mk = xalloc((size_t)MAX(m->ne, m->nv) + 1);
    double c = cos(v[3]);
    if (v[4] == 0) memset(mk, 1, (size_t)m->nv);
    else FOR(e, m->ne) if (EN_(&a, e) == 2) mk[e] = v[2] != 1 || vdot(pm_normal(m, a.cf[a.ec[a.eo[e]]]), pm_normal(m, a.cf[a.ec[a.eo[e] + 1]])) < c;
    adj_free(&a);
    pm_bevel(m, mk, v[0], (int)v[1], v[5], v[4] == 0, (int)v[6]);
    free(mk);
  }
  else if (MT("SOLIDIFY")) pm_solidify(m, v[0], v[1], (int)v[2], (int)v[3], (int)v[4]);
  else if (MT("BOOLEAN")) {
    if (t && t->ev && t->id != o->id) bool_op(m, t->ev, &rel, v[0] == 0 ? OP_AND : v[0] == 1 ? OP_JOIN : OP_CUT, err, cap);
  }
  else if (MT("DECIMATE")) {
    if (v[0] == 0) {
      if (v[1] < 1) pm_decimate(m, v[1]);
    }
    else {
      int *tag = xalloc(sizeof(int) * (size_t)(m->nf + 1));
      FOR(f, m->nf) tag[f] = m->fm[f];
      pm_undo_tris(m, tag, cos(v[2]));
      free(tag);
    }
  }
  else if (MT("TRIANGULATE")) pm_triangulate(m, 0, MAX((int)v[0], 4) - 1);
  else if (MT("SMOOTH")) pm_smooth(m, v[0], (int)CLAMP(v[1], 0, 500), 0, (!!v[2]) | (!!v[3]) << 1 | (!!v[4]) << 2);
  else if (MT("DISPLACE")) {
    V3 *n = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
    pm_vnormals(m, n);
    FOR(i, m->nv) {
      V3 q = v[6] ? mat_pt(&o->world, m->v[i]) : m->v[i];
      double h = ((v[3] ? tex_height((int)v[3], q, v[4], (int)v[5]) : 1) - v[1]) * v[0];
      m->v[i] = v[2] < 3 ? vmad(m->v[i], v3(v[2] == 0, v[2] == 1, v[2] == 2), h) : vmad(m->v[i], n[i], h);
    }
    free(n);
  }
  else if (MT("SIMPLE_DEFORM")) {
    V3 lo, hi;
    int ax = (int)CLAMP(v[3], 0, 2), a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
    double L, l0, l1;
    pm_bounds(m, &lo, &hi);
    L = fmax(comp(hi, ax) - comp(lo, ax), 1e-9);
    l0 = comp(lo, ax) + L * CLAMP(v[4], 0, 1), l1 = comp(lo, ax) + L * CLAMP(v[5], 0, 1);
    FOR(i, m->nv) {
      V3 p = m->v[i];
      double x = comp(p, a1), y = comp(p, a2), z = comp(p, ax), c = CLAMP(z, l0, l1), t = (c - (comp(lo, ax) + L / 2)) / L, r;
      if (v[0] == 0) r = v[1] * t, *compp(&p, a1) = x * cos(r) - y * sin(r), *compp(&p, a2) = x * sin(r) + y * cos(r);
      else if (v[0] == 2) r = 1 + v[2] * t, *compp(&p, a1) = x * r, *compp(&p, a2) = y * r;
      else if (v[0] == 3) {
        double q = (z - (comp(lo, ax) + L / 2)) / L;
        r = 1 + v[2] * (q * q - .25) * -1;
        *compp(&p, ax) = z * (1 + v[2]), *compp(&p, a1) = x * r, *compp(&p, a2) = y * r;
      }
      else if (fabs(v[1]) > 1e-9) {                          /* bend: around Z for X, in the plane of the next two axes */
        int b0 = ax == 2 ? 0 : ax == 0 ? 0 : 0, b1 = 1;
        double R, th, w;
        if (ax == 2) b0 = 0, b1 = 1;
        else if (ax == 0) b0 = 2, b1 = 1;
        else b0 = 0, b1 = 2;
        L = fmax(comp(hi, b0) - comp(lo, b0), 1e-9);
        R = L / v[1];
        w = comp(p, b0) - (comp(lo, b0) + comp(hi, b0)) / 2;
        th = w / R;
        y = comp(p, b1);
        *compp(&p, b0) = (comp(lo, b0) + comp(hi, b0)) / 2 + sin(th) * (R - y);
        *compp(&p, b1) = R - cos(th) * (R - y);
      }
      m->v[i] = p;
    }
  }
  else if (MT("SCREW")) {
    int st = (int)CLAMP(v[1], 2, 512), it = (int)CLAMP(v[4], 1, 100), nv = m->nv, ax = (int)CLAMP(v[3], 0, 2), ring = fabs(fabs(v[0]) - 2 * M_PI) < 1e-5 && fabs(v[2]) < 1e-12, n = ring ? st : st * it + 1;
    V3 A = v3(ax == 0, ax == 1, ax == 2);
    PMesh *q = pm_new();
    FOR(j, n) {
      Mat r = mat_rot(v3(0, 0, 0), A, v[0] * j / st / DEG);
      FOR(i, nv) pm_vert(q, vmad(mat_pt(&r, m->v[i]), A, v[2] * j / st), 0);
    }
    {
      Adj a = adj_make(m);
      FOR(e, m->ne) if (EN_(&a, e) < 2) FOR(j, ring ? n : n - 1) {
          int x = m->e[e].a, y = m->e[e].b, k = (j + 1) % n, w[4] = { j * nv + x, k * nv + x, k * nv + y, j * nv + y };
          pm_face(q, 4, w, 0, SMOOTH);
        }
      adj_free(&a);
    }
    pm_link(q, NULL, NULL);
    if (v[5]) pm_weld(q, 1e-5, 0);
    pm_outward(q, 0);
    pm_take(m, q);
  }
  else if (MT("WELD")) pm_weld(m, v[0], 0);
  else if (MT("REMESH")) {
    pm_remesh(m, v[1]);
    if (!v[2]) FOR(f, m->nf) m->ff[f] &= ~SMOOTH;
  }
  else if (MT("WIREFRAME")) pm_wireframe(m, v[0], !v[1]);
  else if (MT("CAST")) {
    double L = 0;
    FOR(i, m->nv) L += (v[0] == 1 ? hypot(m->v[i].x, m->v[i].y) : vlen(m->v[i])) / m->nv;
    if (v[3] > 0) L = v[3];
    FOR(i, m->nv) {
      V3 p = m->v[i], q = p;
      double r = vlen(p), c = hypot(p.x, p.y), b = fmax(fabs(p.x), fmax(fabs(p.y), fabs(p.z)));
      if (r < 1e-9 || (v[2] > 0 && r > v[2])) continue;
      if (v[0] == 0) q = vmul(p, L / r);
      else if (v[0] == 1) {
        if (c < 1e-9) continue;
        q = v3(p.x * L / c, p.y * L / c, p.z);
      }
      else q = vmul(p, L / b);
      m->v[i] = vmix(p, q, v[1]);
    }
  }
  else if (MT("WAVE")) {
    double t = (s->set.frame - v[4]) * v[3];
    FOR(i, m->nv) {
      V3 *p = &m->v[i];
      double x = v[5] && v[6] ? hypot(p->x, p->y) : v[5] ? p->x : p->y, u = x - t, w = fmax(v[1], 1e-6);
      u = u - w * 2 * floor(u / (w * 2) + .5);
      if (fabs(u) < w) p->z += v[0] * fmax(exp(-pow(u * v[2], 2)) - exp(-pow(w * v[2], 2)), 0);
    }
  }
  else if (MT("EDGE_SPLIT")) pm_edge_split(m, v[1] ? v[0] : M_PI * 2, (int)v[2]);
  else if (MT("CURVE") && t) {
    const Data *c = data_get(s, t->data);
    int ax = (int)v[1] % 3, neg = v[1] > 2, a1 = (ax + 1) % 3, a2 = (ax + 2) % 3, n, cyc;
    CP *q;
    V3 lo, hi;
    double L = 0, *at;
    Mat ri;
    if (!c || c->kind != D_CURVE || !c->nsp || (n = spline_pts(&c->sp[0], c->res, &q)) < 2) return;
    cyc = c->sp[0].cyclic;
    at = xalloc(sizeof(double) * (size_t)(n + 1));
    for (int i = 1; i <= n; i++) at[i] = L += i < n || cyc ? vdist(q[i - 1].p, q[i % n].p) : 0;
    pm_bounds(m, &lo, &hi);
    mat_inv(&rel, &ri);
    FOR(i, m->nv) {
      V3 p = mat_pt(&ri, m->v[i]), x;
      double u = neg ? L - comp(p, ax) : comp(p, ax), w = u;
      int k = 0, e = cyc ? n : n - 1;
      if (cyc) u -= L * floor(u / L), w = u;
      u = CLAMP(u, 0, L);
      while (k < e - 1 && at[k + 1] < u) k++;
      {
        double f = at[k + 1] > at[k] ? (u - at[k]) / (at[k + 1] - at[k]) : 0;
        CP a = q[k], b = q[(k + 1) % n];
        V3 P = vmix(a.p, b.p, f), T = vnorm(vmix(a.t, b.t, f)), N = vnorm(vmix(a.n, b.n, f));
        P = vmad(P, T, w - u);
        x = vcross(N, T);
        if (ax == 0) p = vadd(P, vadd(vmul(x, p.y), vmul(N, p.z)));
        else p = vadd(P, vadd(vmul(x, comp(p, a1)), vmul(N, comp(p, a2))));
      }
      m->v[i] = mat_pt(&rel, p);
    }
    free(q), free(at);
  }
  else if (MT("CLOTH")) cloth_run(s, o, m, v);
  else if (MT("SHRINKWRAP") && t && t->ev && t->ev->nf) {    /* the nearest point of the other surface */
    int (*q)[4], n = pm_tris(t->ev, &q);
    V3 *w = xalloc(sizeof(V3) * (size_t)t->ev->nv);
    FOR(i, t->ev->nv) w[i] = mat_pt(&rel, t->ev->v[i]);
    if ((double)n * m->nv < 4e8) FOR(i, m->nv) {
        double best = 1e300;
        V3 p = m->v[i], r = p, N = v3(0, 0, 1);
        FOR(k, n) {
          V3 a = w[t->ev->c[q[k][0]]], b = w[t->ev->c[q[k][1]]], c = w[t->ev->c[q[k][2]]], ab = vsub(b, a), ac = vsub(c, a), ap = vsub(p, a), z;
          double d1 = vdot(ab, ap), d2 = vdot(ac, ap), d3 = vdot(ab, vsub(p, b)), d4 = vdot(ac, vsub(p, b)), d5 = vdot(ab, vsub(p, c)), d6 = vdot(ac, vsub(p, c)), va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6, vc = d1 * d4 - d3 * d2;
          if (d1 <= 0 && d2 <= 0) z = a;
          else if (d3 >= 0 && d4 <= d3) z = b;
          else if (d6 >= 0 && d5 <= d6) z = c;
          else if (vc <= 0 && d1 >= 0 && d3 <= 0) z = vmad(a, ab, d1 / (d1 - d3));
          else if (vb <= 0 && d2 >= 0 && d6 <= 0) z = vmad(a, ac, d2 / (d2 - d6));
          else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) z = vmad(b, vsub(c, b), (d4 - d3) / (d4 - d3 + d5 - d6));
          else z = vadd(a, vadd(vmul(ab, vb / (va + vb + vc)), vmul(ac, vc / (va + vb + vc))));
          if (vdist(z, p) < best) best = vdist(z, p), r = z, N = vnorm(vcross(ab, ac));
        }
        m->v[i] = vmad(r, N, v[1]);
      }
    free(q), free(w);
  }
#undef MT
  m->gen = stamp();
}
static uint64_t data_key(const Data *d) {
  uint64_t h = 14695981039346656037ull;
  if (!d) return 0;
  if (d->kind == D_MESH) return fnv(fnv(h, &d->m, sizeof d->m), &d->m->gen, sizeof d->m->gen);
  h = fnv(h, &d->dim3, sizeof d->dim3), h = fnv(h, &d->res, sizeof d->res), h = fnv(h, &d->bevel_res, 4), h = fnv(h, &d->caps, 4), h = fnv(h, &d->align, 4);
  h = fnv(h, &d->extrude, 8), h = fnv(h, &d->bevel, 8), h = fnv(h, &d->size, 8);
  FOR(i, d->nsp) {
    const Spline *s = &d->sp[i];
    h = fnv(h, &s->kind, 4), h = fnv(h, &s->n, 4), h = fnv(h, &s->cyclic, 4), h = fnv(h, &s->order, 4), h = fnv(h, &s->res, 4);
    h = fnv(h, s->p, sizeof(BP) * (size_t)s->n);
  }
  if (d->text) h = fnv(h, d->text, strlen(d->text));
  return h;
}
static int g_render;                                         /* modifiers use their values for the render */
static void eval_obj(Scene *s, Obj *o, int deep) {
  Data *d = data_get(s, o->data);
  uint64_t h = data_key(d);
  PMesh *m;
  char err[200];
  if (!d || d->kind == D_LIGHT || d->kind == D_CAMERA) {
    pm_free(o->ev);
    o->ev = NULL;
    return;
  }
  h = fnv(h, &g_render, sizeof g_render);
  FOR(i, o->nmod) if (o->mod[i].show) {
    const Mod *q = &o->mod[i];
    Obj *t = obj_get(s, q->obj);
    h = fnv(h, &q->type, 4), h = fnv(h, q->v, sizeof q->v);
    if (!strcmp(mod_def[q->type].id, "WAVE")) h = fnv(h, &s->set.frame, 4);
    if (!strcmp(mod_def[q->type].id, "CLOTH")) h = fnv(h, &s->set.frame, 4), h = fnv(h, &s->gen, sizeof s->gen), h = fnv(h, &o->world, sizeof(Mat));
    if (t && deep < 8) {
      const Data *td = data_get(s, t->data);
      if (t != o) eval_obj(s, t, deep + 1);
      h = fnv(h, &t->evkey, 8), h = fnv(h, &t->world, sizeof(Mat)), h = fnv(h, &o->world, sizeof(Mat));
      if (td && td->kind == D_CURVE) {
        uint64_t k = data_key(td);
        h = fnv(h, &k, 8);
      }
    }
  }
  if (o->ev && o->evkey == h) return;
  m = data_mesh(s, d);
  FOR(i, o->nmod) if (o->mod[i].show) {
    if (m->ref > 1) {
      PMesh *c = pm_copy(m);
      pm_free(m);
      m = c;
    }
    mod_run(s, o, m, &o->mod[i], g_render, err, sizeof err);
  }
  pm_free(o->ev);
  o->ev = m;
  o->evkey = h;
}
static void world_of(Scene *s, Obj *o, unsigned char *done, int deep);
static void constrain(Scene *s, Obj *o, unsigned char *done, int deep) {
  FOR(i, o->ncon) if (o->con[i].show && o->con[i].obj) {
    const Mod *c = &o->con[i];
    Obj *t = obj_get(s, c->obj);
    const char *k = con_def[c->type].id;
    double inf = 1, loc[3], q[4], sc[3], tl[3], tq[4], ts[3];
    Mat r;
    if (!t || t == o) continue;
    if (deep < 50) world_of(s, t, done, deep + 1);
    FOR(z, NPAR) if (con_def[c->type].p[z].key && !strcmp(con_def[c->type].p[z].key, "influence")) inf = CLAMP(c->v[z], 0, 1);
    mat_split(&o->world, loc, q, sc), mat_split(&t->world, tl, tq, ts);
    if (!strcmp(k, "TRACK_TO") || !strcmp(k, "DAMPED_TRACK")) {
      int ax = (int)c->v[1] % 3, neg = c->v[1] > 2, up = k[0] == 'T' ? (int)c->v[2] : ax == 2 ? 1 : 2, third;
      V3 d = vnorm(vsub(V3A(tl), V3A(loc))), a[3], u;
      if (up == ax) up = (ax + 1) % 3;
      if (vlen(d) < .5) continue;
      third = 3 - ax - up;
      a[ax] = neg ? vmul(d, -1) : d;
      u = vsub(v3(0, 0, 1), vmul(a[ax], a[ax].z));
      if (vlen(u) < 1e-6) u = v3(0, 1, 0);
      a[up] = vnorm(u);
      a[third] = (third + 1) % 3 == ax ? vcross(a[ax], a[up]) : vcross(a[up], a[ax]);
      r = mat_id();
      FOR(x, 3) FOR(y, 3) r.m[y][x] = comp(a[x], y);
      mat_q(&r, tq);
    }
    else if (!strcmp(k, "COPY_LOCATION")) FOR(z, 3) {
        if (c->v[1 + z]) loc[z] = c->v[4] ? loc[z] + tl[z] * inf : loc[z] + (tl[z] - loc[z]) * inf;
      }
    else if (!strcmp(k, "COPY_SCALE")) FOR(z, 3) sc[z] += (ts[z] - sc[z]) * inf;
    else if (!strcmp(k, "FOLLOW_PATH")) {
      const Data *d = data_get(s, t->data);
      V3 dir, p;
      double f = c->v[3] ? c->v[2] : -c->v[1] / 100;
      if (!d || d->kind != D_CURVE) continue;
      if (!c->v[3]) f += (s->set.frame - 1) / 100.;          /* Blender's paths take 100 frames unless told otherwise */
      p = mat_pt(&t->world, path_at(d, f, &dir));
      FOR(z, 3) loc[z] = (o->loc[z] + comp(p, z)) * inf + loc[z] * (1 - inf);
      if (c->v[4]) {
        double e[3] = { 0, 0, 0 };
        dir = vnorm(mat_dir(&t->world, dir));
        e[2] = atan2(-dir.x, dir.y), e[0] = asin(CLAMP(dir.z, -1, 1));
        euler_quat(e, 0, tq);
      }
      else memcpy(tq, q, sizeof tq);
    }
    if (strcmp(k, "COPY_LOCATION") && strcmp(k, "COPY_SCALE")) {
      double dt = 0;
      FOR(z, 4) dt += q[z] * tq[z];
      FOR(z, 4) q[z] = q[z] * (1 - inf) + (dt < 0 ? -tq[z] : tq[z]) * inf;
    }
    mat_quat(q, &r);
    FOR(y, 3) {
      FOR(x, 3) r.m[y][x] *= sc[x];
      r.m[y][3] = loc[y];
    }
    o->world = r;
  }
}
static void world_of(Scene *s, Obj *o, unsigned char *done, int deep) {
  Obj *p = obj_get(s, o->parent);
  if (done[o - s->o]) return;
  done[o - s->o] = 1;
  mat_local(o, &o->world);
  if (p && deep < 100) {
    Mat m;
    world_of(s, p, done, deep + 1);
    m = mat_mul(&p->world, &o->pinv);
    o->world = mat_mul(&m, &o->world);
  }
  constrain(s, o, done, deep);
}
void scene_update(Scene *s) {
  unsigned char *done = xalloc((size_t)s->no + 1);
  FOR(i, s->no) world_of(s, &s->o[i], done, 0);
  free(done);
  FOR(i, s->no) eval_obj(s, &s->o[i], 0);
}

/* ── values by name, and their animation ───────────────────────────── */
typedef struct { const char *name; char t; int n; size_t at; } Fld;           /* i int, d double, s text of 64 */
#define FD(T, m, n) { #m, 'd', n, offsetof(T, m) }
#define FI(T, m) { #m, 'i', 1, offsetof(T, m) }
static const Fld f_obj[] = { { "location", 'd', 3, offsetof(Obj, loc) }, { "rotation_euler", 'd', 3, offsetof(Obj, rot) }, { "rotation_quaternion", 'd', 4, offsetof(Obj, quat) }, FD(Obj, scale, 3), FD(Obj, color, 4), { "rotation_mode", 'i', 1, offsetof(Obj, rotmode) }, { "hide_viewport", 'i', 1, offsetof(Obj, hide) }, FI(Obj, hide_render), { "select", 'i', 1, offsetof(Obj, sel) }, FI(Obj, display), { "data", 'i', 1, offsetof(Obj, data) }, { "parent", 'i', 1, offsetof(Obj, parent) }, { "collection", 'i', 1, offsetof(Obj, coll) } };
static const Fld f_light[] = { { "type", 'i', 1, offsetof(Data, light) }, FD(Data, color, 3), FD(Data, energy, 1), { "shadow_soft_size", 'd', 1, offsetof(Data, radius) }, { "spot_size", 'd', 1, offsetof(Data, spot) }, { "spot_blend", 'd', 1, offsetof(Data, blend) }, { "size", 'd', 1, offsetof(Data, sizex) }, { "size_y", 'd', 1, offsetof(Data, sizey) }, FD(Data, angle, 1), FI(Data, shape) };
static const Fld f_cam[] = { FI(Data, ortho), FD(Data, lens, 1), { "sensor_width", 'd', 1, offsetof(Data, sensor) }, FD(Data, ortho_scale, 1), { "clip_start", 'd', 1, offsetof(Data, clip0) }, { "clip_end", 'd', 1, offsetof(Data, clip1) }, { "shift", 'd', 2, offsetof(Data, shift) }, { "use_dof", 'i', 1, offsetof(Data, dof) }, { "focus_object", 'i', 1, offsetof(Data, focus_obj) }, { "focus_distance", 'd', 1, offsetof(Data, focus) }, { "aperture_fstop", 'd', 1, offsetof(Data, fstop) } };
static const Fld f_curve[] = { FI(Data, dim3), { "resolution_u", 'i', 1, offsetof(Data, res) }, { "bevel_resolution", 'i', 1, offsetof(Data, bevel_res) }, { "use_fill_caps", 'i', 1, offsetof(Data, caps) }, { "align", 'i', 1, offsetof(Data, align) }, FD(Data, extrude, 1), { "bevel_depth", 'd', 1, offsetof(Data, bevel) }, FD(Data, size, 1), FD(Data, offset, 1) };
static const Fld f_mat[] = { FI(Mtl, blend), { "diffuse_color", 'd', 4, offsetof(Mtl, view) } };
static const Fld f_set[] = { { "resolution_x", 'i', 1, offsetof(Set, w) }, { "resolution_y", 'i', 1, offsetof(Set, h) }, { "resolution_percentage", 'i', 1, offsetof(Set, percent) }, FI(Set, samples), FI(Set, bounces), FI(Set, denoise), { "film_transparent", 'i', 1, offsetof(Set, transparent) }, FI(Set, engine), { "view_transform", 'i', 1, offsetof(Set, view) }, FD(Set, exposure, 1), FD(Set, gamma, 1), { "frame_start", 'i', 1, offsetof(Set, start) }, { "frame_end", 'i', 1, offsetof(Set, end) }, { "frame_current", 'i', 1, offsetof(Set, frame) }, FI(Set, fps) };
static const Fld *fields_of(int kind, int *n) {
#define FT(x) (*n = COUNT(x), x)
  return kind == D_LIGHT ? FT(f_light) : kind == D_CAMERA ? FT(f_cam) : kind == D_CURVE || kind == D_TEXT ? FT(f_curve) : (*n = 0, NULL);
}
/* the place of a value: a double, a float or an int */
static void *prop_at(Scene *s, int own, int id, const char *path, int idx, char *t) {
  const Fld *f = NULL;
  int n = 0;
  char *base = NULL;
  const char *q;
  idx = MAX(idx, 0);
  if (own == O_OBJ) {
    Obj *o = obj_get(s, id);
    if (!o) return NULL;
    if (!strncmp(path, "modifiers[\"", 11) || !strncmp(path, "constraints[\"", 13)) {
      int con = path[0] == 'c', k = con ? o->ncon : o->nmod;
      q = path + (con ? 13 : 11);
      FOR(i, k) {
        Mod *m = con ? &o->con[i] : &o->mod[i];
        const TypeD *d = con ? &con_def[m->type] : &mod_def[m->type];
        size_t l = strlen(m->name);
        if (strncmp(q, m->name, l) || strncmp(q + l, "\"].", 3)) continue;
        FOR(j, NPAR) if (d->p[j].key) {
          char key[80];
          snprintf(key, sizeof key, "%s[%d]", q + l + 3, idx);
          if (!strcmp(d->p[j].key, q + l + 3) || !strcmp(d->p[j].key, key)) return *t = 'd', &m->v[j];
        }
        if (!strcmp(q + l + 3, "show_viewport")) return *t = 'i', &m->show;
      }
      return NULL;
    }
    base = (char *)o, f = f_obj, n = COUNT(f_obj);
  }
  else if (own == O_DATA) {
    Data *d = data_get(s, id);
    if (!d) return NULL;
    if (!strcmp(path, "dof.focus_distance") || !strcmp(path, "dof.aperture_fstop")) path += 4;
    if (d->kind == D_CAMERA && (!strcmp(path, "shift_x") || !strcmp(path, "shift_y"))) return *t = 'd', &d->shift[path[6] == 'y'];
    base = (char *)d, f = fields_of(d->kind, &n);
  }
  else if (own == O_SCENE) base = (char *)&s->set, f = f_set, n = COUNT(f_set);
  else {
    Mtl *m = own == O_MAT ? mat_get(s, id) : &s->world;
    if (!m) return NULL;
    if (!strncmp(path, "node_tree.", 10)) path += 10;
    if (!strncmp(path, "nodes[\"", 7)) FOR(i, m->nn) {
        size_t l = strlen(m->n[i].name);
        q = path + 7;
        if (strncmp(q, m->n[i].name, l) || strncmp(q + l, "\"].", 3)) continue;
        q += l + 3;
        if (!strncmp(q, "inputs[", 7)) {
          int k = q[7] == '"' ? -1 : atoi(q + 7);
          if (k < 0) FOR(j, NIN) if (node_def[m->n[i].type].in[j].key && !strncmp(q + 8, node_def[m->n[i].type].in[j].key, strlen(node_def[m->n[i].type].in[j].key)) && q[8 + strlen(node_def[m->n[i].type].in[j].key)] == '"') {
                k = j;
                break;
              }
          if (k >= 0 && k < NIN) return *t = 'f', &m->n[i].in[k].v[MIN(idx, 3)];
        }
        else if (!strncmp(q, "outputs[", 8)) return *t = 'f', &m->n[i].in[0].v[MIN(idx, 3)];
        else FOR(j, 6) if (node_def[m->n[i].type].p[j].key && !strcmp(node_def[m->n[i].type].p[j].key, q)) return *t = 'd', &m->n[i].v[j];
      }
    if (own == O_WORLD) return NULL;
    base = (char *)m, f = f_mat, n = COUNT(f_mat);
  }
  FOR(i, n) if (!strcmp(f[i].name, path) && idx < f[i].n) {
    *t = f[i].t;
    return base + f[i].at + (size_t)idx * (f[i].t == 'd' ? sizeof(double) : sizeof(int));
  }
  return NULL;
}
int prop_get(Scene *s, int own, int id, const char *path, int idx, double *v) {
  char t = 0;
  void *p = prop_at(s, own, id, path, idx, &t);
  if (!p) return 0;
  *v = t == 'd' ? *(double *)p : t == 'f' ? *(float *)p : *(int *)p;
  return 1;
}
int prop_set(Scene *s, int own, int id, const char *path, int idx, double v) {
  char t = 0;
  void *p = prop_at(s, own, id, path, idx, &t);
  if (!p || !isfinite(v)) return 0;
  if (t == 'd') *(double *)p = v;
  else if (t == 'f') *(float *)p = (float)v;
  else *(int *)p = (int)CLAMP(v, -2e9, 2e9);
  return 1;
}
FCurve *anim_curve(Scene *s, int own, int id, const char *path, int idx, int make) {
  FOR(i, s->nfc) if (s->fc[i].own == own && s->fc[i].id == id && s->fc[i].idx == idx && !strcmp(s->fc[i].path, path)) return &s->fc[i];
  if (make) {
    FCurve f = {0};
    f.own = own, f.id = id, f.idx = idx;
    snprintf(f.path, sizeof f.path, "%s", path);
    PUSH(s->fc, s->nfc, f);
    return &s->fc[s->nfc - 1];
  }
  return NULL;
}
void fc_key(FCurve *f, double t, double v, int ip) {
  int i;
  for (i = 0; i < f->nk; i++) if (fabs(f->k[i].t - t) < 1e-6) {
      f->k[i].v = v;
      if (ip >= 0) f->k[i].ip = ip;
      return;
    }
  PUSH(f->k, f->nk, (Key) {0});
  for (i = f->nk - 1; i > 0 && f->k[i - 1].t > t; i--) f->k[i] = f->k[i - 1];
  f->k[i] = (Key) { t, v, { 0, 0 }, { 0, 0 }, ip >= 0 ? ip : 2 };
}
static double fc_slope(const FCurve *f, int i) {             /* flat at the ends and at extremes */
  const Key *k = f->k;
  double a, b;
  if (i <= 0 || i >= f->nk - 1) return 0;
  a = k[i].v - k[i - 1].v, b = k[i + 1].v - k[i].v;
  if (a * b <= 0) return 0;
  return (k[i + 1].v - k[i - 1].v) / fmax(k[i + 1].t - k[i - 1].t, 1e-9);
}
double fc_at(const FCurve *f, double t) {
  const Key *k = f->k;
  int i = 0, n = f->nk;
  double L, u, a, b, c, d, dt;
  if (!n) return 0;
  if (f->cyclic && n > 1 && (t < k[0].t || t > k[n - 1].t)) {
    L = k[n - 1].t - k[0].t;
    t = k[0].t + fmod(fmod(t - k[0].t, L) + L, L);
  }
  if (t <= k[0].t) return k[0].v;
  if (t >= k[n - 1].t) return k[n - 1].v;
  while (i + 1 < n && k[i + 1].t <= t) i++;
  if (k[i].ip == 0) return k[i].v;
  dt = k[i + 1].t - k[i].t, u = (t - k[i].t) / dt;
  if (k[i].ip == 1) return k[i].v + (k[i + 1].v - k[i].v) * u;
  a = k[i].v, d = k[i + 1].v;                                /* handles a third of the way: the time runs evenly along the curve */
  b = a + fc_slope(f, i) * dt / 3, c = d - fc_slope(f, i + 1) * dt / 3;
  return a * (1 - u) * (1 - u) * (1 - u) + 3 * b * u * (1 - u) * (1 - u) + 3 * c * u * u * (1 - u) + d * u * u * u;
}
void scene_frame(Scene *s, double t) {
  s->set.frame = (int)floor(t + .5);
  FOR(i, s->nfc) if (s->fc[i].nk) prop_set(s, s->fc[i].own, s->fc[i].id, s->fc[i].path, s->fc[i].idx, fc_at(&s->fc[i], t));
  s->gen = stamp();
}

/* ── the scene as JSON: files, and the way to the bpy layer ────────── */
static const char *const kind_name[] = { "EMPTY", "MESH", "CURVE", "FONT", "LIGHT", "CAMERA" };
static void put_flds(Buf *o, const void *base, const Fld *f, int n) {
  FOR(i, n) {
    const char *p = (const char *)base + f[i].at;
    buf_fmt(o, ",\"%s\":", f[i].name);
    if (f[i].n > 1) buf_str(o, "[");
    FOR(k, f[i].n) {
      if (k) buf_str(o, ",");
      if (f[i].t == 'd') j_dbl(o, ((const double *)(const void *)p)[k]);
      else buf_fmt(o, "%d", ((const int *)(const void *)p)[k]);
    }
    if (f[i].n > 1) buf_str(o, "]");
  }
}
static void get_flds(void *base, const Fld *f, int n, const J *j) {
  FOR(i, n) {
    const J *v = j_get(j, f[i].name);
    char *p = (char *)base + f[i].at;
    if (!v) continue;
    FOR(k, f[i].n) {
      const J *e = f[i].n > 1 ? (v->t == J_ARR && k < v->n ? &v->a[k] : NULL) : v;
      if (!e || (e->t != J_NUM && e->t != J_BOOL)) continue;
      if (f[i].t == 'd') ((double *)(void *)p)[k] = e->v;
      else ((int *)(void *)p)[k] = (int)CLAMP(e->v, -2e9, 2e9);
    }
  }
}
static void put_nums(Buf *o, const char *key, const double *v, int n) {
  buf_fmt(o, ",\"%s\":[", key);
  FOR(i, n) {
    if (i) buf_str(o, ",");
    j_dbl(o, v[i]);
  }
  buf_str(o, "]");
}
static void put_name(Buf *o, int id, const char *name) {
  buf_fmt(o, "{\"id\":%d,\"name\":", id);
  j_text(o, name);
}
static void put_raw(Buf *o, const char *key, const void *p, size_t n) {
  buf_fmt(o, ",\"%s\":\"", key);
  b64_put(o, p, n);
  buf_str(o, "\"");
}
/* Meshes of a file that are the same but for the places of their vertices, as the poses of a film, are written once: the others
   say "like" whom they are, by the id of the data, which come before them. */
static void mesh_text(Buf *o, const PMesh *m, int small, int like, const PMesh *was, const PMesh *was2) {
  if (like) {
    buf_fmt(o, "{\"gen\":%u,\"like\":%d", m->gen, like);
    if (memcmp(m->v, was->v, sizeof(V3) * (size_t)m->nv)) pack_put(o, "v", m->v, sizeof(V3) * (size_t)m->nv, 8, 3, 1, &was->v->x, was2 ? &was2->v->x : NULL);
    buf_str(o, "}");
    return;
  }
  int *e = xalloc(8 * (size_t)(m->ne + 1));
  unsigned char *ef = xalloc((size_t)m->ne + 1);
  float *cr = xalloc(4 * (size_t)(m->ne + 1));
  FOR(i, m->ne) e[i * 2] = m->e[i].a, e[i * 2 + 1] = m->e[i].b, ef[i] = m->e[i].f, cr[i] = m->e[i].crease;
  buf_fmt(o, "{\"gen\":%u", m->gen);
#define NUMS(key, p, count, size, row, grid) do { if (small) pack_put(o, key, p, (size_t)(size) * (size_t)(count), size, row, grid, NULL, NULL); else put_raw(o, key, p, (size_t)(size) * (size_t)(count)); } while (0)
  NUMS("v", m->v, m->nv * 3, 8, 3, 1); NUMS("vf", m->vf, m->nv, 1, 1, 0);
  NUMS("fo", m->fo, m->nf + 1, 4, 1, 0); NUMS("c", m->c, m->nc, 4, 1, 0); NUMS("fm", m->fm, m->nf, 2, 1, 0); NUMS("ff", m->ff, m->nf, 1, 1, 0);
  if (m->uv) NUMS("uv", m->uv, m->nc * 2, 8, 2, 0);
  if (m->col) NUMS("col", m->col, m->nc * 4, 4, 4, 0);
  NUMS("e", e, m->ne * 2, 4, 2, 0); NUMS("ef", ef, m->ne, 1, 1, 0); NUMS("ec", cr, m->ne, 4, 1, 0);
#undef NUMS
  buf_str(o, "}");
  free(e), free(ef), free(cr);
}
static PMesh *mesh_read(const J *j) {                        /* everything is checked: files may hold anything */
  PMesh *m = pm_new();
  int nv, nvf, nfo, nc, nfm, nff, nuv, ncol, ne, nef, nec, *t = NULL, ct = 0;
  double *v = j_raw(j, "v", 8, &nv), *uv = j_raw(j, "uv", 8, &nuv);
  unsigned char *vf = j_raw(j, "vf", 1, &nvf), *ff = j_raw(j, "ff", 1, &nff), *ef = j_raw(j, "ef", 1, &nef);
  int *fo = j_raw(j, "fo", 4, &nfo), *c = j_raw(j, "c", 4, &nc), *e = j_raw(j, "e", 4, &ne);
  short *fm = j_raw(j, "fm", 2, &nfm);
  float *col = j_raw(j, "col", 4, &ncol), *ec = j_raw(j, "ec", 4, &nec);
  nv /= 3;
  if (nuv < nc * 2) nuv = 0;
  if (ncol < nc * 4) ncol = 0;
  if (nuv) pm_uv_on(m);
  if (ncol) pm_col_on(m);
  FOR(i, nv) {
    V3 p = V3A(v + i * 3);
    if (!isfinite(p.x + p.y + p.z)) p = v3(0, 0, 0);
    pm_vert(m, p, i < nvf ? vf[i] : 0);
  }
  FOR(f, nfo - 1) {
    int a = fo[f], b = fo[f + 1], n = 0, q;
    if (a < 0 || b > nc || b - a < 3) continue;
    if (b - a > ct) t = xrealloc(t, 4 * (size_t)(ct = (b - a) * 2));
    for (q = a; q < b && c[q] >= 0 && c[q] < nv; q++) t[n++] = c[q];
    if (n < b - a) continue;
    q = pm_fc(m, n, t, f < nfm ? MAX(fm[f], 0) : 0, f < nff ? ff[f] : 0);
    FOR(i, n) {
      if (nuv) m->uv[q + i] = v2(isfinite(uv[(a + i) * 2]) ? uv[(a + i) * 2] : 0, isfinite(uv[(a + i) * 2 + 1]) ? uv[(a + i) * 2 + 1] : 0);
      if (ncol) FOR(k, 4) m->col[(q + i) * 4 + k] = isfinite(col[(a + i) * 4 + k]) ? col[(a + i) * 4 + k] : 0;
    }
  }
  FOR(i, ne / 2) if (e[i * 2] >= 0 && e[i * 2] < nv && e[i * 2 + 1] >= 0 && e[i * 2 + 1] < nv) pm_eadd(m, e[i * 2], e[i * 2 + 1], i < nef ? ef[i] & ~LOOSE : 0, i < nec && ec[i] > 0 ? fminf(ec[i], 1) : 0);
  pm_link(m, NULL, NULL);
  free(v), free(uv), free(vf), free(ff), free(ef), free(fo), free(c), free(e), free(fm), free(col), free(ec), free(t);
  return m;
}
/* the meshes of a file: each for itself in all threads, then what needs the ones before */
typedef struct {
  const J *j;                                                /* read from */
  const PMesh *src;                                          /* or written */
  int id, like;                                              /* like: which one of these, or -1 */
  PMesh *m;
  int *step, n, guess, grid;                                 /* the way from the pose before */
  Buf o;
} MeshIO;
static void mesh_in(void *p, int i) {
  MeshIO *q = (MeshIO *)p + i;
  const J *v = j_get(q->j, "v");
  if (!j_get(q->j, "like")) q->m = mesh_read(q->j);
  else if (v && v->t == J_STR && *v->s == '#') {
    q->step = pack_get(v->s + 1, 8, &q->n, &q->guess, &q->grid);
    if (!q->step) q->n = -1;
  }
  else if (v) q->n = -1;
}
static int mesh_join(MeshIO *a, int i) {                     /* 0: damaged */
  MeshIO *q = &a[i];
  int like = (int)j_num(q->j, "like", 0);
  const PMesh *b, *b2 = NULL;
  q->like = -1;
  if (q->m) {                                                /* files of older versions repeat everything */
    if (q->m->nc >= PACK_GRID) for (int k = i - 1; k >= 0; k--) if (a[k].m && pm_same(q->m, a[k].m)) {
          pm_share(q->m, a[k].m);
          break;
        }
    return 1;
  }
  q->m = pm_new();
  for (int k = i - 1; k >= 0 && q->like < 0; k--) if (a[k].id == like) q->like = k;
  if (q->like < 0 || q->n < 0 || !(b = a[q->like].m) || (q->step && q->n != b->nv * 3)) return 0;
  if (q->guess > 1) b2 = a[q->like].like >= 0 ? a[a[q->like].like].m : NULL;
  if (q->guess > 1 && (!b2 || b2->nv != b->nv)) return 0;
  q->m->v = xalloc(sizeof(V3) * (size_t)(b->nv + 1)), q->m->cv = b->nv;
  if (!b->nv) return 1;
  if (!q->step) memcpy(q->m->v, b->v, sizeof(V3) * (size_t)b->nv);
  else if (!q->guess) FOR(k, b->nv) {
      V3 p = V3A((const double *)(const void *)q->step + k * 3);
      q->m->v[k] = isfinite(p.x + p.y + p.z) ? p : v3(0, 0, 0);
    }
  else {
    double unit = ldexp(1, 24 - q->grid), back = ldexp(1, q->grid - 24), *w = &q->m->v->x;
    FOR(k, q->n) w[k] = (double)(int)((uint32_t)q->step[k] + (uint32_t)pack_guess(&b->v->x, b2 ? &b2->v->x : NULL, 0, 0, (size_t)k, unit)) * back;
  }
  pm_share(q->m, a[q->like].m);
  return 1;
}
static void mesh_out(void *p, int i) {
  MeshIO *q = (MeshIO *)p + i, *b = q->like >= 0 ? q - i + q->like : NULL;
  mesh_text(&q->o, q->src, 1, b ? b->id : 0, b ? b->src : NULL, b && b->like >= 0 ? (q - i + b->like)->src : NULL);
}
static void mesh_likes(MeshIO *a, int n) {                   /* only big ones: small ones are not worth it */
  FOR(i, n) {
    a[i].like = -1;
    if (a[i].src->nc >= PACK_GRID) for (int k = i - 1; k >= 0 && a[i].like < 0; k--) if (pm_same(a[i].src, a[k].src)) a[i].like = k;
  }
}
static void mtl_text(Buf *o, const Mtl *m) {
  put_name(o, m->id, m->name);
  put_flds(o, m, f_mat, COUNT(f_mat));
  buf_str(o, ",\"nodes\":[");
  FOR(i, m->nn) {
    const Node *n = &m->n[i];
    const NodeD *d = &node_def[n->type];
    buf_fmt(o, "%s{\"type\":\"%s\",\"name\":", i ? "," : "", d->id);
    j_text(o, n->name);
    buf_fmt(o, ",\"x\":%.1f,\"y\":%.1f,\"img\":%d,\"in\":[", n->x, n->y, n->img);
    for (int k = 0; k < NIN && d->in[k].key; k++) {
      buf_str(o, k ? ",[" : "[");
      FOR(z, 4) {
        char t[32];
        snprintf(t, sizeof t, "%.7g,", isfinite(n->in[k].v[z]) ? n->in[k].v[z] : 0);
        buf_str(o, t);
      }
      buf_fmt(o, "%d,%d]", n->in[k].from, n->in[k].out);
    }
    buf_str(o, "]");
    put_nums(o, "p", n->v, 6);
    if (n->nramp) {
      buf_str(o, ",\"ramp\":[");
      FOR(k, n->nramp) buf_fmt(o, "%s[%.7g,%.7g,%.7g,%.7g,%.7g]", k ? "," : "", n->ramp[k][0], n->ramp[k][1], n->ramp[k][2], n->ramp[k][3], n->ramp[k][4]);
      buf_str(o, "]");
    }
    buf_str(o, "}");
  }
  buf_str(o, "]");
  if (m->extra) buf_fmt(o, ",\"extra\":%s", m->extra);
  buf_str(o, "}");
}
static void mods_text(Buf *o, const char *key, const TypeD *t, const Mod *m, int n) {
  buf_fmt(o, ",\"%s\":[", key);
  FOR(i, n) {
    buf_fmt(o, "%s{\"type\":\"%s\",\"name\":", i ? "," : "", t[m[i].type].id);
    j_text(o, m[i].name);
    buf_fmt(o, ",\"show\":%d,\"obj\":%d", m[i].show, m[i].obj);
    put_nums(o, "v", m[i].v, NPAR);
    buf_str(o, "}");
  }
  buf_str(o, "]");
}
void scene_text(Buf *o, const Scene *s, int whole) {
  MeshIO *ms = whole > 1 ? xalloc(sizeof *ms * (size_t)(s->nd + 1)) : NULL;
  int nms = 0, like = 0;
  if (ms) {
    FOR(i, s->nd) if (s->d[i].kind == D_MESH) ms[nms].id = s->d[i].id, ms[nms++].src = s->d[i].m;
    mesh_likes(ms, nms);
    FOR(i, nms) like |= ms[i].like >= 0;
    side_by_side(mesh_out, ms, nms);
    nms = 0;
  }
  buf_fmt(o, "{\"%s\":1,\"gen\":%u,\"next\":%d,\"active\":%d,\"camera\":%d,\"coll\":%d,\"name\":", like ? "b3d2" : "b3d", s->gen, s->next, s->active, s->camera, s->coll);
  j_text(o, s->name);
  if (!whole) {
    buf_str(o, ",\"filepath\":");
    j_text(o, s->path);
  }
  put_nums(o, "cursor", s->cursor, 3);
  buf_str(o, ",\"set\":{\"path\":");
  j_text(o, s->set.path);
  put_flds(o, &s->set, f_set, COUNT(f_set));
  buf_str(o, "},\n\"collections\":[");
  FOR(i, s->nc) {
    if (i) buf_str(o, ",");
    put_name(o, s->c[i].id, s->c[i].name);
    buf_fmt(o, ",\"parent\":%d,\"hide_viewport\":%d,\"hide_render\":%d}", s->c[i].parent, s->c[i].hide, s->c[i].hide_render);
  }
  buf_str(o, "],\n\"images\":[");
  FOR(i, s->nim) {
    const Img *m = s->im[i];
    if (i) buf_str(o, ",\n");
    put_name(o, m->id, m->name);
    buf_str(o, ",\"path\":");
    j_text(o, m->path);
    buf_fmt(o, ",\"w\":%d,\"h\":%d,\"hdr\":%d", m->w, m->h, m->hdr);
    if (whole) {                                             /* the same picture under another name goes in once */
      int k = 0;
      while (k < i && (s->im[k]->nfile != m->nfile || memcmp(s->im[k]->file, m->file, m->nfile))) k++;
      if (k < i && m->nfile) buf_fmt(o, ",\"same\":%d", s->im[k]->id);
      else put_raw(o, "file", m->file, m->nfile);
    }
    buf_str(o, "}");
  }
  buf_str(o, "],\n\"materials\":[");
  FOR(i, s->nm) {
    if (i) buf_str(o, ",\n");
    mtl_text(o, &s->m[i]);
  }
  buf_str(o, "],\n\"world\":");
  mtl_text(o, &s->world);
  buf_str(o, ",\n\"data\":[");
  FOR(i, s->nd) {
    const Data *d = &s->d[i];
    int n;
    const Fld *f = fields_of(d->kind, &n);
    if (i) buf_str(o, ",\n");
    put_name(o, d->id, d->name);
    buf_fmt(o, ",\"kind\":\"%s\",\"materials\":[", kind_name[d->kind]);
    FOR(k, d->nmat) buf_fmt(o, "%s%d", k ? "," : "", d->mat[k]);
    buf_str(o, "]");
    put_flds(o, d, f, n);
    if (d->kind == D_MESH) {
      if (whole) {
        buf_str(o, ",\"mesh\":");
        if (ms) buf_add(o, ms[nms].o.p, ms[nms].o.n), free(ms[nms++].o.p);
        else mesh_text(o, d->m, 0, 0, NULL, NULL);
      }
      else buf_fmt(o, ",\"mesh_gen\":%u,\"counts\":[%d,%d,%d]", d->m->gen, d->m->nv, d->m->ne, d->m->nf);
    }
    if (d->kind == D_CURVE) {
      buf_str(o, ",\"splines\":[");
      FOR(k, d->nsp) {
        const Spline *q = &d->sp[k];
        buf_fmt(o, "%s{\"kind\":%d,\"cyclic\":%d,\"order\":%d,\"res\":%d,\"p\":[", k ? "," : "", q->kind, q->cyclic, q->order, q->res);
        FOR(z, q->n) {
          const BP *b = &q->p[z];
          double v[12] = { b->p.x, b->p.y, b->p.z, b->l.x, b->l.y, b->l.z, b->r.x, b->r.y, b->r.z, b->tilt, b->radius, b->w };
          buf_str(o, z ? ",[" : "[");
          FOR(y, 12) {
            j_dbl(o, v[y]);
            buf_str(o, ",");
          }
          buf_fmt(o, "%d,%d]", b->hl, b->hr);
        }
        buf_str(o, "]}");
      }
      buf_str(o, "]");
    }
    if (d->text) {
      buf_str(o, ",\"text\":");
      j_text(o, d->text);
    }
    if (d->extra) buf_fmt(o, ",\"extra\":%s", d->extra);
    buf_str(o, "}");
  }
  buf_str(o, "],\n\"objects\":[");
  FOR(i, s->no) {
    const Obj *q = &s->o[i];
    if (i) buf_str(o, ",\n");
    put_name(o, q->id, q->name);
    put_flds(o, q, f_obj, COUNT(f_obj));
    put_nums(o, "pinv", &q->pinv.m[0][0], 12);
    mods_text(o, "modifiers", mod_def, q->mod, q->nmod);
    mods_text(o, "constraints", con_def, q->con, q->ncon);
    if (!whole) {
      V3 lo = v3(0, 0, 0), hi = lo;
      double b[6];
      if (q->ev) pm_bounds(q->ev, &lo, &hi);
      SET3(b, lo), SET3(b + 3, hi);
      put_nums(o, "world", &q->world.m[0][0], 12);
      put_nums(o, "bounds", b, 6);
    }
    if (q->extra) buf_fmt(o, ",\"extra\":%s", q->extra);
    buf_str(o, "}");
  }
  buf_str(o, "],\n\"fcurves\":[");
  FOR(i, s->nfc) {
    const FCurve *f = &s->fc[i];
    buf_fmt(o, "%s{\"own\":%d,\"id\":%d,\"idx\":%d,\"cyclic\":%d,\"path\":", i ? ",\n" : "", f->own, f->id, f->idx, f->cyclic);
    j_text(o, f->path);
    buf_str(o, ",\"k\":[");
    FOR(k, f->nk) {
      buf_str(o, k ? ",[" : "[");
      j_dbl(o, f->k[k].t);
      buf_str(o, ",");
      j_dbl(o, f->k[k].v);
      buf_fmt(o, ",%d]", f->k[k].ip);
    }
    buf_str(o, "]}");
  }
  buf_str(o, "]");
  if (s->extra) buf_fmt(o, ",\"extra\":%s", s->extra);
  buf_str(o, "}\n");
  free(ms);
}
static void get_name(char *o, const J *j) {
  const char *n = j_str(j, "name", NULL);
  if (n) {
    snprintf(o, 64, "%s", n);
    n = o + strlen(o);                                       /* no half letters at the end */
    while (n > o && ((unsigned char)n[-1] & 0xC0) == 0x80) n--;
    if (n > o && (unsigned char)n[-1] >= 0xC0 && strlen(n - 1) < (size_t)((unsigned char)n[-1] >= 0xF0 ? 4 : (unsigned char)n[-1] >= 0xE0 ? 3 : 2)) o[n - 1 - o] = 0;
  }
}
static void get_extra(char **o, const J *j) {
  const J *e = j_get(j, "extra");
  Buf b = {0};
  if (!e) return;
  free(*o);
  *o = NULL;
  if (e->t != J_OBJ || !e->n) return;
  j_write(&b, e);
  *o = b.p;
}
static void mtl_apply(Mtl *m, const J *j) {
  const J *q = j_get(j, "nodes");
  get_name(m->name, j);
  get_flds(m, f_mat, COUNT(f_mat), j);
  get_extra(&m->extra, j);
  if (!q || q->t != J_ARR) return;
  free(m->n);
  m->n = NULL, m->nn = 0;
  FOR(i, MIN(q->n, 4000)) {
    const J *n = &q->a[i], *in = j_get(n, "in"), *r = j_get(n, "ramp");
    int t = node_find(j_str(n, "type", "")), k;
    Node *o;
    if (t < 0) t = N_REROUTE;                                /* what is not known passes its input on */
    k = node_add(m, t);
    o = &m->n[k];
    get_name(o->name, n);
    o->x = j_num(n, "x", 0), o->y = j_num(n, "y", 0), o->img = (int)j_num(n, "img", 0);
    j_vec(n, "p", o->v, 6);
    if (in && in->t == J_ARR) FOR(z, MIN(in->n, NIN)) {
        double v[6] = { 0, 0, 0, 0, -1, 0 };
        j_vec(&in->a[z], NULL, v, 6);
        FOR(y, 4) o->in[z].v[y] = (float)v[y];
        o->in[z].from = v[4] >= 0 && v[4] < q->n ? (int)v[4] : -1;
        o->in[z].out = (int)CLAMP(v[5], 0, 15);
      }
    if (r && r->t == J_ARR && r->n) {
      o->nramp = MIN(r->n, 12);
      FOR(z, o->nramp) {
        double v[5] = { 0, 0, 0, 0, 1 };
        j_vec(&r->a[z], NULL, v, 5);
        FOR(y, 5) o->ramp[z][y] = (float)v[y];
      }
    }
  }
  FOR(i, m->nn) FOR(k, NIN) if (m->n[i].in[k].from >= m->nn) m->n[i].in[k].from = -1;
}
static void mods_apply(Mod **out, int *nout, const TypeD *t, int nt, const J *a) {
  if (!a || a->t != J_ARR) return;
  free(*out);
  *out = NULL, *nout = 0;
  FOR(i, MIN(a->n, 200)) {
    Mod m = {0};
    int k = type_find(t, nt, j_str(&a->a[i], "type", ""));
    if (k < 0) continue;
    m.type = k;
    get_name(m.name, &a->a[i]);
    m.show = (int)j_num(&a->a[i], "show", 1), m.obj = (int)j_num(&a->a[i], "obj", 0);
    FOR(z, NPAR) m.v[z] = t[k].p[z].def;
    j_vec(&a->a[i], "v", m.v, NPAR);
    PUSH(*out, *nout, m);
  }
}
static void drop_ids(Scene *s, const J *j) {
  const J *a;
  if ((a = j_get(j, "objects"))) FOR(i, a->n) obj_del(s, (int)a->a[i].v);
  if ((a = j_get(j, "data"))) FOR(i, a->n) {
      Data *d = data_get(s, (int)a->a[i].v);
      if (!d) continue;
      FOR(k, s->no) if (s->o[k].data == d->id) s->o[k].data = 0;
      data_free(d);
      memmove(d, d + 1, sizeof *d * (size_t)(s->d + s->nd - d - 1));
      s->nd--;
    }
  if ((a = j_get(j, "materials"))) FOR(i, a->n) {
      Mtl *m = mat_get(s, (int)a->a[i].v);
      if (!m) continue;
      FOR(k, s->nd) FOR(z, s->d[k].nmat) if (s->d[k].mat[z] == m->id) s->d[k].mat[z] = 0;
      mtl_free(m);
      memmove(m, m + 1, sizeof *m * (size_t)(s->m + s->nm - m - 1));
      s->nm--;
    }
  if ((a = j_get(j, "collections"))) FOR(i, a->n) {
      Coll *c = coll_get(s, (int)a->a[i].v);
      if (!c || s->nc < 2) continue;
      FOR(k, s->no) if (s->o[k].coll == c->id) s->o[k].coll = c->parent;
      FOR(k, s->nc) if (s->c[k].parent == c->id) s->c[k].parent = c->parent;
      if (s->coll == c->id) s->coll = 0;
      memmove(c, c + 1, sizeof *c * (size_t)(s->c + s->nc - c - 1));
      s->nc--;
    }
  if ((a = j_get(j, "images"))) FOR(i, a->n) FOR(k, s->nim) if (s->im[k]->id == (int)a->a[i].v) {
        img_free(s->im[k]);
        s->im[k--] = s->im[--s->nim];
      }
}
int scene_apply(Scene *s, const J *j, char *err, size_t cap) {
  const J *a;
  MeshIO *ms = NULL;
  int nms = 0;
  if (!j || j->t != J_OBJ) NO(_("Not scene data"));
  if ((a = j_get(j, "delete"))) drop_ids(s, a);
  get_name(s->name, j);
  s->next = MAX(s->next, (int)CLAMP(j_num(j, "next", 0), 0, 1e9));
  if ((a = j_get(j, "set"))) {
    Set *q = &s->set;
    get_flds(q, f_set, COUNT(f_set), a);
    if (j_str(a, "path", NULL)) snprintf(q->path, sizeof q->path, "%s", j_str(a, "path", ""));
    q->w = CLAMP(q->w, 4, 16384), q->h = CLAMP(q->h, 4, 16384), q->percent = CLAMP(q->percent, 1, 1000), q->samples = CLAMP(q->samples, 1, 65536), q->bounces = CLAMP(q->bounces, 0, 64), q->fps = CLAMP(q->fps, 1, 1000);
    q->end = CLAMP(q->end, q->start, q->start + 1000000);
  }
  j_vec(j, "cursor", s->cursor, 3);
#define EACH(key) if ((a = j_get(j, key)) && a->t == J_ARR) FOR(i, a->n)
#define FRESH(id_) if (id <= 0 || id > 2000000000) id = ++s->next; else s->next = MAX(s->next, id)
  EACH("collections") {
    int id = (int)j_num(&a->a[i], "id", 0);
    Coll *c = coll_get(s, id);
    if (!c) {
      FRESH(id);
      PUSH(s->c, s->nc, (Coll) { id, 0, 0, 0, "Collection" });
      c = &s->c[s->nc - 1];
    }
    get_name(c->name, &a->a[i]);
    c->parent = (int)j_num(&a->a[i], "parent", c->parent), c->hide = (int)j_num(&a->a[i], "hide_viewport", c->hide), c->hide_render = (int)j_num(&a->a[i], "hide_render", c->hide_render);
    if (c->parent == c->id) c->parent = 0;
  }
  EACH("images") {
    int id = (int)j_num(&a->a[i], "id", 0), k;
    const char *f = j_str(&a->a[i], "file", NULL);
    Img *m = img_get(s, id);
    char e[300];
    if (m) {
      get_name(m->name, &a->a[i]);
      if (f) {                                               /* other points: a new picture in its place, as older steps may still show this one */
        size_t n;
        unsigned char *p = b64_get(f, &n);
        k = img_add(s, m->name, m->path, p, n);
        if (k) {
          Img *w = s->im[--s->nim];
          w->id = id;
          FOR(z, s->nim) if (s->im[z] == m) s->im[z] = w;
          img_free(m);
        }
      }
      continue;
    }
    if (f) {
      size_t n;
      unsigned char *p = b64_get(f, &n);
      k = img_add(s, j_str(&a->a[i], "name", "Image"), j_str(&a->a[i], "path", ""), p, n);
    }
    else if ((m = img_get(s, (int)j_num(&a->a[i], "same", 0))) && m->nfile) k = img_add(s, j_str(&a->a[i], "name", "Image"), j_str(&a->a[i], "path", ""), xdup(m->file, m->nfile), m->nfile);
    else k = img_load(s, j_str(&a->a[i], "path", ""), e, sizeof e);
    if (k && id > 0) img_get(s, k)->id = id, s->next = MAX(s->next, id);
    if (k) get_name(img_get(s, id > 0 ? id : k)->name, &a->a[i]);
  }
  EACH("materials") {
    int id = (int)j_num(&a->a[i], "id", 0);
    Mtl *m = mat_get(s, id);
    if (!m) {
      FRESH(id);
      m = mat_add(s, "Material");
      m->id = id;
    }
    mtl_apply(m, &a->a[i]);
  }
  if ((a = j_get(j, "world"))) mtl_apply(&s->world, a);
  if ((a = j_get(j, "data")) && a->t == J_ARR) {
    ms = xalloc(sizeof *ms * (size_t)(a->n + 1));
    FOR(i, a->n) if ((ms[nms].j = j_get(&a->a[i], "mesh"))) ms[nms++].id = (int)j_num(&a->a[i], "id", 0);
    side_by_side(mesh_in, ms, nms);
    FOR(i, nms) {
      if (!mesh_join(ms, i)) snprintf(err, cap, _("The file is damaged: %s"), "mesh");
      free(ms[i].step), ms[i].step = NULL;
    }
    nms = 0;
  }
  EACH("data") {
    const J *q = &a->a[i], *k;
    int id = (int)j_num(q, "id", 0), kind = D_MESH, n;
    Data *d = data_get(s, id);
    const Fld *f;
    FOR(z, D_KINDS) if (!strcmp(kind_name[z], j_str(q, "kind", ""))) kind = z;
    PMesh *got = j_get(q, "mesh") ? ms[nms++].m : NULL;
    if (!d) {
      FRESH(id);
      if (kind == D_NONE) {
        pm_free(got);
        continue;
      }
      d = data_add(s, kind, "Data");
      d->id = id;
    }
    get_name(d->name, q);
    f = fields_of(d->kind, &n);
    get_flds(d, f, n, q);
    d->res = CLAMP(d->res, 1, 64), d->bevel_res = CLAMP(d->bevel_res, 0, 32), d->light = CLAMP(d->light, 0, 3);
    if ((k = j_get(q, "materials")) && k->t == J_ARR) {
      free(d->mat);
      d->mat = NULL, d->nmat = 0;
      FOR(z, k->n) PUSH(d->mat, d->nmat, (int)k->a[z].v);
    }
    if (d->kind == D_MESH && got) pm_free(d->m), d->m = got;
    else pm_free(got);
    if (d->kind == D_CURVE && (k = j_get(q, "splines")) && k->t == J_ARR) {
      FOR(z, d->nsp) free(d->sp[z].p);
      free(d->sp);
      d->sp = NULL, d->nsp = 0;
      FOR(z, k->n) {
        Spline sp = {0};
        const J *p = j_get(&k->a[z], "p");
        sp.kind = (int)CLAMP(j_num(&k->a[z], "kind", 0), 0, 2), sp.cyclic = (int)j_num(&k->a[z], "cyclic", 0), sp.order = (int)CLAMP(j_num(&k->a[z], "order", 4), 2, 6), sp.res = (int)CLAMP(j_num(&k->a[z], "res", 0), 0, 64);
        if (p && p->t == J_ARR) FOR(y, p->n) {
            double v[14] = {0};
            BP b;
            v[10] = v[11] = 1;
            j_vec(&p->a[y], NULL, v, 14);
            b = (BP) { V3A(v), V3A(v + 3), V3A(v + 6), v[9], v[10], v[11], (int)CLAMP(v[12], 0, 3), (int)CLAMP(v[13], 0, 3) };
            PUSH(sp.p, sp.n, b);
          }
        PUSH(d->sp, d->nsp, sp);
      }
    }
    if (d->kind == D_TEXT && j_str(q, "text", NULL)) {
      free(d->text);
      d->text = sdup(j_str(q, "text", ""));
    }
    get_extra(&d->extra, q);
  }
  free(ms);
  EACH("objects") {
    const J *q = &a->a[i];
    int id = (int)j_num(q, "id", 0);
    double v[12];
    Obj *o = obj_get(s, id);
    if (!o) {
      FRESH(id);
      o = obj_add(s, "Object", 0);
      o->id = id;
    }
    get_name(o->name, q);
    get_flds(o, f_obj, COUNT(f_obj), q);
    o->rotmode = CLAMP(o->rotmode, 0, 6);
    if (j_vec(q, "pinv", v, 12) == 12) memcpy(o->pinv.m, v, sizeof v);
    mods_apply(&o->mod, &o->nmod, mod_def, n_mod_def, j_get(q, "modifiers"));
    mods_apply(&o->con, &o->ncon, con_def, n_con_def, j_get(q, "constraints"));
    get_extra(&o->extra, q);
  }
  FOR(i, s->no) {                                            /* parents that are their own children */
    Obj *o = &s->o[i];
    const Obj *p = o;
    FOR(n, s->no + 1) {
      p = obj_get(s, p->parent);
      if (!p) break;
      if (p == o || n == s->no) {
        o->parent = 0;
        break;
      }
    }
    if (o->parent && !obj_get(s, o->parent)) o->parent = 0;
  }
  FOR(i, s->nc) {
    int p = s->c[i].parent;
    FOR(n, s->nc + 1) {
      const Coll *c = coll_get(s, p);
      if (!c) break;
      if (c->id == s->c[i].id || n == s->nc) {
        s->c[i].parent = 0;
        break;
      }
      p = c->parent;
    }
  }
  if ((a = j_get(j, "fcurves")) && a->t == J_ARR) {
    FOR(i, s->nfc) free(s->fc[i].k);
    free(s->fc);
    s->fc = NULL, s->nfc = 0;
    FOR(i, a->n) {
      const J *q = &a->a[i], *k = j_get(q, "k");
      FCurve *f = anim_curve(s, (int)j_num(q, "own", 0), (int)j_num(q, "id", 0), j_str(q, "path", ""), (int)j_num(q, "idx", 0), 1);
      f->cyclic = (int)j_num(q, "cyclic", 0);
      if (k && k->t == J_ARR) FOR(z, k->n) {
          double v[3] = { 0, 0, 2 };
          j_vec(&k->a[z], NULL, v, 3);
          fc_key(f, v[0], v[1], (int)CLAMP(v[2], 0, 2));
        }
    }
  }
  s->active = (int)j_num(j, "active", s->active), s->camera = (int)j_num(j, "camera", s->camera), s->coll = (int)j_num(j, "coll", s->coll);
  if (!obj_get(s, s->active)) s->active = 0;
  if (!obj_get(s, s->camera)) s->camera = 0;
  get_extra(&s->extra, j);
  s->gen = stamp();
  return 1;
#undef EACH
#undef FRESH
}
static void pars_text(Buf *o, const ParD *p, int n) {
  buf_str(o, "[");
  for (int i = 0; i < n && p[i].key; i++) {
    buf_fmt(o, "%s{\"key\":\"%s\",\"kind\":%d,\"def\":", i ? "," : "", p[i].key, p[i].kind);
    j_dbl(o, p[i].def);
    buf_fmt(o, ",\"items\":\"%s\"}", p[i].items ? p[i].items : "");
  }
  buf_str(o, "]");
}
void defs_text(Buf *o) {
  FOR(z, 2) {
    buf_str(o, z ? "],\"constraints\":[" : "{\"modifiers\":[");
    FOR(i, z ? n_con_def : n_mod_def) {
      const TypeD *t = z ? &con_def[i] : &mod_def[i];
      buf_fmt(o, "%s{\"id\":\"%s\",\"p\":", i ? "," : "", t->id);
      pars_text(o, t->p, NPAR);
      buf_str(o, "}");
    }
  }
  buf_str(o, "],\"nodes\":[");
  FOR(i, n_node_def) {
    const NodeD *d = &node_def[i];
    buf_fmt(o, "%s{\"id\":\"%s\",\"type\":\"%s\",\"out\":\"%s\",\"in\":[", i ? "," : "", d->id, d->type, d->out);
    for (int k = 0; k < NIN && d->in[k].key; k++) buf_fmt(o, "%s[\"%s\",%d,%g,%g,%g,%g]", k ? "," : "", d->in[k].key, d->in[k].kind, d->in[k].def[0], d->in[k].def[1], d->in[k].def[2], d->in[k].def[3]);
    buf_str(o, "],\"p\":");
    pars_text(o, d->p, 6);
    buf_str(o, "}");
  }
  buf_str(o, "]}");
}

/* ── other formats ─────────────────────────────────────────────────── */
static Obj *add_mesh_obj(Scene *s, const char *name, PMesh *m) {             /* takes the mesh */
  Data *d = data_add(s, D_MESH, name);
  pm_free(d->m);
  d->m = m;
  return obj_add(s, name, d->id);
}
static void path_join(char *o, size_t cap, const char *base, const char *rel) {
  size_t n = (size_t)(base_of(base) - base);
  if (*rel == '/' || (*rel && rel[1] == ':')) snprintf(o, cap, "%s", rel);
  else snprintf(o, cap, "%.*s%s", (int)n, base, rel);
}
static void mat_simple(Mtl *m, const float col[4], double metal, double rough) {
  int p = mat_shader(m);
  FOR(i, 3) m->n[p].in[KS_BASE].v[i] = col[i], m->view[i] = col[i];
  m->n[p].in[KS_ALPHA].v[0] = col[3];
  m->n[p].in[KS_METAL].v[0] = (float)metal, m->n[p].in[KS_ROUGH].v[0] = (float)rough;
}
/* glTF 2.0: text or binary */
typedef struct { const J *j; unsigned char **buf; size_t *nb; int n; } Glt;
static double gl_num(const unsigned char *p, int ct, int norm) {
  if (ct == 5120) return norm ? fmax((signed char)*p / 127., -1) : (signed char)*p;
  if (ct == 5121) return norm ? *p / 255. : *p;
  if (ct == 5122) {
    int16_t t;
    memcpy(&t, p, 2);
    return norm ? fmax(t / 32767., -1) : t;
  }
  if (ct == 5123) {
    uint16_t t;
    memcpy(&t, p, 2);
    return norm ? t / 65535. : t;
  }
  if (ct == 5125) {
    uint32_t t;
    memcpy(&t, p, 4);
    return t;
  }
  {
    float t;
    memcpy(&t, p, 4);
    return isfinite(t) ? t : 0;
  }
}
static const unsigned char *gl_view(const Glt *g, const J *a, size_t row, int n, size_t *stride) {      /* where n rows begin that a names, or NULL if they are not all there */
  const J *v = j_get(g->j, "bufferViews");
  int k = (int)j_num(a, "bufferView", -1), b;
  size_t off;
  if (!v || k < 0 || k >= v->n || n < 1) return NULL;
  v = &v->a[k], b = (int)j_num(v, "buffer", 0);
  if (b < 0 || b >= g->n || !g->buf[b]) return NULL;
  off = (size_t)CLAMP(j_num(v, "byteOffset", 0), 0, 4e9) + (size_t)CLAMP(j_num(a, "byteOffset", 0), 0, 4e9);
  *stride = (size_t)CLAMP(j_num(v, "byteStride", 0), 0, 1e6);
  if (!*stride) *stride = row;
  return off + *stride * (size_t)(n - 1) + row > g->nb[b] ? NULL : g->buf[b] + off;
}
static double *gl_acc(const Glt *g, int k, int *cnt, int *comps) {           /* an accessor as doubles */
  const J *a = j_get(g->j, "accessors"), *sp;
  static const char *const ty[] = { "SCALAR", "VEC2", "VEC3", "VEC4", "MAT2", "MAT3", "MAT4" };
  static const int tn[] = { 1, 2, 3, 4, 4, 9, 16 };
  int c = 1, size, ct, n, norm, ns = 0, it = 0, is = 0;
  size_t stride = 0, si = 0, sv = 0;
  const unsigned char *p, *pi = NULL, *pv = NULL;
  double *o;
  *cnt = 0;
  if (!a || k < 0 || k >= a->n) return NULL;
  a = &a->a[k];
  FOR(i, 7) if (!strcmp(j_str(a, "type", ""), ty[i])) c = tn[i];
  *comps = c;
  ct = (int)j_num(a, "componentType", 5126), n = (int)CLAMP(j_num(a, "count", 0), 0, 5e7), norm = (int)j_num(a, "normalized", 0);
  size = ct == 5120 || ct == 5121 ? 1 : ct == 5122 || ct == 5123 ? 2 : 4;
  if ((sp = j_get(a, "sparse"))) {                           /* only the rows that differ from the view, or from 0 if there is none */
    const J *x = j_get(sp, "indices");
    ns = (int)CLAMP(j_num(sp, "count", 0), 0, n), it = (int)j_num(x, "componentType", 5123), is = it == 5121 ? 1 : it == 5123 ? 2 : 4;
    pi = gl_view(g, x, (size_t)is, ns, &si), pv = gl_view(g, j_get(sp, "values"), (size_t)(c * size), ns, &sv);
    if (!pi || !pv) return NULL;
  }
  p = gl_view(g, a, (size_t)(c * size), n, &stride);
  if (!p && (!sp || !n || n > 10000000 || j_get(a, "bufferView"))) return NULL;
  o = xalloc(8 * (size_t)n * (size_t)c);
  if (p) FOR(i, n) FOR(z, c) o[i * c + z] = gl_num(p + stride * (size_t)i + (size_t)(z * size), ct, norm);
  FOR(i, ns) {
    double at = gl_num(pi + si * (size_t)i, it, 0);
    if (at >= 0 && at < n) FOR(z, c) o[(int)at * c + z] = gl_num(pv + sv * (size_t)i + (size_t)(z * size), ct, norm);
  }
  *cnt = n;
  return o;
}
static const J *j_at(const J *a, int i) {
  return a && a->t == J_ARR && i >= 0 && i < a->n ? &a->a[i] : NULL;
}
static int gl_tex(const J *j, const J *t, const int *img, int nimg) {        /* the picture of a texture reference */
  const J *x = j_at(j_get(j, "textures"), t ? (int)j_num(t, "index", -1) : -1);
  int k = x ? (int)j_num(x, "source", -1) : -1;
  return k >= 0 && k < nimg ? img[k] : 0;
}
static void pm_sharp(PMesh *m, const float *nrm) {           /* edges where the normals of the corners (3 each) differ between two smooth faces */
  Adj ad = adj_make(m);
  FOR(e, m->ne) if (EN_(&ad, e) == 2) {
    int c1 = ad.ec[ad.eo[e]], c2 = ad.ec[ad.eo[e] + 1], d1 = NEXTC(m, ad.cf[c1], c1), d2 = NEXTC(m, ad.cf[c2], c2);
    const float *x = nrm + c1 * 3, *y = nrm + d2 * 3, *u = nrm + d1 * 3, *w = nrm + c2 * 3;
    if (m->ff[ad.cf[c1]] & m->ff[ad.cf[c2]] & SMOOTH && (x[0] * y[0] + x[1] * y[1] + x[2] * y[2] < .999f || u[0] * w[0] + u[1] * w[1] + u[2] * w[2] < .999f)) m->e[e].f |= SHARP;
  }
  adj_free(&ad);
}
static int link_tex(Mtl *m, int img, int sock, int out, double y) {
  int n = node_add(m, N_IMAGE), p = mat_shader(m);
  m->n[n].img = img, m->n[n].x = -400, m->n[n].y = y;
  if (sock >= 0) m->n[p].in[sock].from = n, m->n[p].in[sock].out = out;
  else m->n[n].v[3] = 1;                                     /* numbers, not colours */
  return n;
}
static void gl_weld(PMesh *m, const float *nrm, const V3 *rest) {            /* the same place is the same vertex, without losing a face; sharp where the normals of two corners differ. rest: where the vertices were before they moved */
  int *own = xalloc(sizeof(int) * (size_t)(m->nv + 1)), nv = 0;
  V3 *pos = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  const V3 *at = rest ? rest : m->v;
  QE *w = xalloc(sizeof *w * (size_t)(m->nv + 1));
  FOR(y, m->nv) w[y].q = at[y].x * 1.1 + at[y].y * 2.3 + at[y].z * 3.7, w[y].e = y;
  qsort(w, (size_t)m->nv, sizeof *w, cmp_qe);
  FOR(y, m->nv) own[y] = -1;
  FOR(y, m->nv) {
    int e = w[y].e;
    for (int x = y - 1; x >= 0 && w[x].q == w[y].q; x--) if (vdist(at[w[x].e], at[e]) == 0 && (!rest || vdist(m->v[w[x].e], m->v[e]) < 1e-6)) {
        own[e] = own[w[x].e];
        break;
      }
    if (own[e] < 0) pos[nv] = m->v[e], own[e] = nv++;
  }
  FOR(y, m->nc) m->c[y] = own[m->c[y]];
  FOR(y, nv) m->v[y] = pos[y];
  m->nv = nv, m->ne = 0;
  pm_link(m, NULL, NULL);
  pm_sharp(m, nrm);
  free(w), free(own), free(pos);
}
static void pm_drop_loose(PMesh *m) {                        /* vertices of no face */
  int *to = xalloc(sizeof(int) * (size_t)(m->nv + 1)), n = 0;
  FOR(i, m->nv) to[i] = -1;
  FOR(i, m->nc) to[m->c[i]] = 0;
  FOR(i, m->nv) if (!to[i]) m->v[n] = m->v[i], m->vf[n] = m->vf[i], to[i] = n++;
  FOR(i, m->nc) m->c[i] = to[m->c[i]];
  FOR(i, m->ne) m->e[i].a = to[m->e[i].a], m->e[i].b = to[m->e[i].b];
  m->nv = n;
  free(to);
}
static double vrm_width(const J *mats, const J *x0, int i) {
  const J *mt = j_get(j_get(j_at(mats, i), "extensions"), "VRMC_materials_mtoon");
  return mt ? j_num(mt, "outlineWidthFactor", 0) : j_num(j_get(j_at(j_get(x0, "materialProperties"), i), "floatProperties"), "_OutlineWidth", 0) * .01;
}
static void vrm_line(PMesh *m, int **slots, int *ns, const int *ink, int nm, const J *mats, const J *x0) {      /* a slightly larger skin of which only the far side is seen */
  int nv = m->nv, nf = m->nf, had = *ns;
  V3 *n = xalloc(sizeof(V3) * (size_t)(nv + 1));
  double *e = xalloc(sizeof(double) * (size_t)(nv + 1));
  FOR(i, nv) e[i] = 0;
  pm_vnormals(m, n);
  FOR(f, nf) {
    int k = (*slots)[m->fm[f]];
    if (k >= 0 && k < nm && ink[k]) for (int c = m->fo[f]; c < m->fo[f + 1]; c++) e[m->c[c]] = MAX(e[m->c[c]], vrm_width(mats, x0, k));
  }
  FOR(i, nv) pm_vert(m, vmad(m->v[i], n[i], e[i]), 0);
  FOR(f, nf) {
    int k = (*slots)[m->fm[f]], c = m->fo[f], q[3], sl, o;
    if (k < 0 || k >= nm || !ink[k]) continue;
    FOR(i, 3) q[i] = m->c[c + i] + nv;
    for (sl = had; sl < *ns && (*slots)[sl] != nm + k; sl++);
    if (sl == *ns) PUSH(*slots, *ns, nm + k);
    o = pm_fc(m, 3, q, sl, SMOOTH);
    if (m->uv) FOR(i, 3) m->uv[o + i] = m->uv[c + i];
  }
  pm_link(m, NULL, NULL);
  pm_drop_loose(m);
  free(n), free(e);
}
/* ── VRM: a character on a glTF skeleton, 0.x and 1.0 ──────────────────
   b3D has no bones: the pose and the face are worked into the shape while it is read. */
typedef struct { const char *pose, *bone; double r[3]; } VPose;             /* degrees about X (her left), Y (up) and Z (the front), from arms held out */
static const VPose vrm_pose[] = {
  { "a", "leftUpperArm", { 0, 0, -45 } }, { "a", "rightUpperArm", { 0, 0, 45 } },
  { "stand", "leftUpperArm", { 0, 6, -70 } }, { "stand", "rightUpperArm", { 0, -6, 70 } }, { "stand", "leftLowerArm", { 0, -14, 0 } }, { "stand", "rightLowerArm", { 0, 14, 0 } }, { "stand", "leftHand", { 0, 0, -4 } }, { "stand", "rightHand", { 0, 0, 4 } }, { "stand", "leftFingers", { 0, 0, -13 } }, { "stand", "rightFingers", { 0, 0, 13 } },
  { "wave", "leftUpperArm", { 0, 6, -70 } }, { "wave", "leftLowerArm", { 0, -14, 0 } }, { "wave", "leftFingers", { 0, 0, -13 } }, { "wave", "rightUpperArm", { 0, 14, 38 } }, { "wave", "rightLowerArm", { 0, 19, -130 } }, { "wave", "rightHand", { 0, 0, -8 } }, { "wave", "head", { 0, 0, 5 } },
  { "chest", "leftUpperArm", { 0, 4, -58 } }, { "chest", "leftLowerArm", { 0, -16, -4 } }, { "chest", "leftFingers", { 0, 0, -16 } }, { "chest", "rightUpperArm", { 0, 13, 62 } }, { "chest", "rightLowerArm", { 0, 141, -13 } }, { "chest", "rightHand", { 0, 10, 0 } }, { "chest", "rightFingers", { 0, 0, 62 } }, { "chest", "rightThumb", { 0, 24, 0 } }, { "chest", "head", { 0, 0, -5 } },
  { "sit", "leftUpperLeg", { -84, 0, 0 } }, { "sit", "rightUpperLeg", { -84, 0, 0 } }, { "sit", "leftLowerLeg", { 82, 0, 0 } }, { "sit", "rightLowerLeg", { 82, 0, 0 } }, { "sit", "leftUpperArm", { 0, -16, -66 } }, { "sit", "rightUpperArm", { 0, 16, 66 } }, { "sit", "leftLowerArm", { 0, -40, 0 } }, { "sit", "rightLowerArm", { 0, 40, 0 } }, { "sit", "leftFingers", { 0, 0, -10 } }, { "sit", "rightFingers", { 0, 0, 10 } },
};
static const char *vrm_old(const char *n) {                  /* the names of 0.x */
  static const char *const w[][2] = { { "joy", "happy" }, { "sorrow", "sad" }, { "fun", "relaxed" }, { "a", "aa" }, { "i", "ih" }, { "u", "ou" }, { "e", "ee" }, { "o", "oh" }, { "blink_l", "blinkLeft" }, { "blink_r", "blinkRight" } };
  FOR(i, COUNT(w)) if (!strcasecmp(n, w[i][0])) return w[i][1];
  return n;
}
static void vrm_name(char *o, size_t cap, const char *m) {   /* N00_002_03_Tops_01_CLOTH (Instance) -> Tops */
  const char *p = m;
  if (!strncmp(p, "Accessory_", 10)) p += 10;
  else if (*p == 'N' && isdigit((unsigned char)p[1])) for (p++; isdigit((unsigned char)*p) || *p == '_'; p++);
  else {
    snprintf(o, cap, "%.*s", (int)strcspn(p, "("), p);
    return;
  }
  snprintf(o, cap, "%.*s", (int)strcspn(p, "_ ("), p);
}
static void line_mat(Mtl *m, const double *c, int img, double cut) {         /* seen by the camera only, and only from inside; img: not where that picture is clear */
  int d = node_add(m, N_DIFFUSE), t = node_add(m, N_TRANSPARENT), g = node_add(m, N_GEOMETRY), p = node_add(m, N_PATH), x = node_add(m, N_MATH), y = node_add(m, N_MIXSH);
  m->n[x].v[0] = 2;
  m->n[x].in[0].from = g, m->n[x].in[0].out = 6;
  m->n[x].in[1].from = p, m->n[x].in[1].out = 0;
  m->n[y].in[0].from = x, m->n[y].in[1].from = t, m->n[y].in[2].from = d;
  FOR(k, 3) m->n[d].in[0].v[k] = (float)c[k];
  FOR(k, m->nn) if (m->n[k].type == N_OUTPUT) m->n[k].in[0].from = y;
  m->n[d].x = -300, m->n[d].y = -300, m->n[t].x = -300, m->n[t].y = -120, m->n[g].x = -700, m->n[g].y = 200, m->n[p].x = -700, m->n[p].y = -100, m->n[x].x = -500, m->n[x].y = 120, m->n[y].x = -60;
  m->view[3] = 0;
  if (img) {
    int q = node_add(m, N_IMAGE), a = node_add(m, N_MATH), b = node_add(m, N_MATH);
    m->n[q].img = img, m->n[q].x = -900, m->n[q].y = 420;
    m->n[a].v[0] = 14, m->n[a].in[0].from = q, m->n[a].in[0].out = 1, m->n[a].in[1].v[0] = (float)cut, m->n[a].x = -600, m->n[a].y = 420;
    m->n[b].v[0] = 2, m->n[b].in[0].from = x, m->n[b].in[1].from = a, m->n[b].x = -300, m->n[b].y = 260;
    m->n[y].in[0].from = b;
  }
}
static void vrm_toon(Mtl *o, const J *j, const J *m, const int *img, int nimg, double light) {      /* light: how much of the picture shines by itself, as in a drawing */
  const J *p = j_get(m, "pbrMetallicRoughness");
  const char *al = j_str(m, "alphaMode", "OPAQUE");
  double b[4] = { 1, 1, 1, 1 }, e[3] = {0};
  int t = gl_tex(j, j_get(p, "baseColorTexture"), img, nimg), et = gl_tex(j, j_get(m, "emissiveTexture"), img, nimg), r = mat_shader(o), q = -1, h;
  float cf[4];
  j_vec(p, "baseColorFactor", b, 4), j_vec(m, "emissiveFactor", e, 3);
  if (!strcmp(al, "OPAQUE")) b[3] = 1;
  FOR(z, 4) cf[z] = (float)b[z];
  mat_simple(o, cf, 0, .9);
  o->n[r].in[KS_SPEC].v[0] = .1f, o->n[r].in[KS_EMITS].v[0] = (float)light;
  if (t) {
    q = node_add(o, N_IMAGE), o->n[q].img = t, o->n[q].x = -900, o->n[q].y = 300;
    if (strcmp(al, "OPAQUE")) {
      o->n[r].in[KS_ALPHA].from = q, o->n[r].in[KS_ALPHA].out = 1;
      if (!strcmp(al, "MASK")) {
        int c = node_add(o, N_MATH);
        o->n[c].v[0] = 14, o->n[c].in[0].from = q, o->n[c].in[0].out = 1, o->n[c].in[1].v[0] = (float)j_num(m, "alphaCutoff", .5), o->n[c].x = -500, o->n[c].y = -100;
        o->n[r].in[KS_ALPHA].from = c, o->n[r].in[KS_ALPHA].out = 0;
      }
      else o->blend = 1;
    }
    if (b[0] + b[1] + b[2] < 2.999) {
      int c = node_add(o, N_MIXRGB);
      o->n[c].v[0] = 2, o->n[c].in[0].v[0] = 1, o->n[c].in[1].from = q, o->n[c].x = -700, o->n[c].y = 300;
      FOR(z, 3) o->n[c].in[2].v[z] = cf[z];
      q = c;
    }
  }
  h = node_add(o, N_HSV);                                    /* what is left for the lamps */
  o->n[h].in[2].v[0] = (float)(1 - light * .85), o->n[h].x = -350, o->n[h].y = 300;
  o->n[h].in[4].from = q;
  FOR(z, 3) o->n[h].in[4].v[z] = cf[z], o->n[r].in[KS_EMIT].v[z] = cf[z];
  o->n[r].in[KS_BASE].from = h, o->n[r].in[KS_EMIT].from = q;
  if (et && e[0] + e[1] + e[2] > 0 && light > 0) {           /* the gloss of hair */
    int c = node_add(o, N_MIXRGB), d = node_add(o, N_MIXRGB), i = node_add(o, N_IMAGE);
    o->n[i].img = et, o->n[i].x = -900, o->n[i].y = -300;
    o->n[c].v[0] = 2, o->n[c].in[0].v[0] = 1, o->n[c].in[1].from = i, o->n[c].x = -700, o->n[c].y = -300;
    FOR(z, 3) o->n[c].in[2].v[z] = (float)(e[z] / light);
    o->n[d].v[0] = 7, o->n[d].in[0].v[0] = 1, o->n[d].in[1].from = q, o->n[d].in[2].from = c, o->n[d].x = -500, o->n[d].y = -300;
    FOR(z, 3) o->n[d].in[1].v[z] = cf[z];
    o->n[r].in[KS_EMIT].from = d;
  }
}
static int vrm_bone(const J *bones, int old, const char *name) {             /* the node of a bone */
  if (!old) return (int)j_num(j_get(bones, name), "node", -1);
  if (bones) FOR(i, bones->n) if (!strcasecmp(j_str(&bones->a[i], "bone", ""), name)) return (int)j_num(&bones->a[i], "node", -1);
  return -1;
}
static int vrm_turn(const J *bones, int old, Mat *q, int nn, const char *bone, const double *r) {      /* bone, or leftFingers, rightThumb ... */
  static const char *const fg[] = { "Index", "Middle", "Ring", "Little" }, *const pt[] = { "Proximal", "Intermediate", "Distal" }, *const th[2][3] = { { "Metacarpal", "Proximal", "Distal" }, { "Proximal", "Intermediate", "Distal" } };
  const char *f = strstr(bone, "Fingers"), *t = strstr(bone, "Thumb");
  char nm[80];
  int got = 0, k;
  Mat m = mat_id(), a;
  FOR(i, 3) {
    V3 ax = { i == 0, i == 1, i == 2 };
    a = mat_rot(v3(0, 0, 0), ax, r[i]), m = mat_mul(&a, &m);
  }
  if (f && !f[7]) {
    FOR(i, 4) FOR(z, 3) {
        snprintf(nm, sizeof nm, "%.*s%s%s", (int)(f - bone), bone, fg[i], pt[z]);
        if ((k = vrm_bone(bones, old, nm)) >= 0 && k < nn) q[k] = m, got = 1;
      }
    return got;
  }
  if (t && !t[5]) {
    FOR(z, 3) {
      snprintf(nm, sizeof nm, "%.*sThumb%s", (int)(t - bone), bone, th[old][z]);
      if ((k = vrm_bone(bones, old, nm)) >= 0 && k < nn) q[k] = m, got = 1;
    }
    return got;
  }
  if ((k = vrm_bone(bones, old, bone)) < 0 || k >= nn) return 0;
  q[k] = m;
  return 1;
}
static void vrm_world(const J *nodes, const int *par, const Mat *turn, int i, Mat *w, Mat *w0, char *done) {      /* where a node is, turned and at rest */
  const J *k = &nodes->a[i];
  double t[3] = {0}, r[4] = { 0, 0, 0, 1 }, s[3] = { 1, 1, 1 }, q[4], mt[16];
  Mat l, p = mat_id(), p0 = mat_id(), z;
  if (done[i]) return;
  done[i] = 1;                                               /* also what ends a ring */
  if (par[i] >= 0) vrm_world(nodes, par, turn, par[i], w, w0, done), p = w[par[i]], p0 = w0[par[i]];
  if (j_vec(k, "matrix", mt, 16) == 16) FOR(x, 3) FOR(y, 4) l.m[x][y] = mt[y * 4 + x];
  else {
    j_vec(k, "translation", t, 3), j_vec(k, "rotation", r, 4), j_vec(k, "scale", s, 3);
    q[0] = r[3], q[1] = r[0], q[2] = r[1], q[3] = r[2];
    mat_quat(q, &l);
    FOR(x, 3) {
      FOR(y, 3) l.m[x][y] *= s[y];
      l.m[x][3] = t[x];
    }
  }
  w0[i] = mat_mul(&p0, &l);
  z = l;
  if (turn) {                                                /* about the axes of the figure at rest */
    Mat a = p0, b, c;
    FOR(y, 3) {
      double n = sqrt(a.m[0][y] * a.m[0][y] + a.m[1][y] * a.m[1][y] + a.m[2][y] * a.m[2][y]);
      FOR(x, 3) a.m[x][y] /= n > 0 ? n : 1;
    }
    FOR(x, 3) a.m[x][3] = 0;
    b = mat_id();
    FOR(x, 3) FOR(y, 3) b.m[x][y] = a.m[y][x];
    c = mat_mul(&turn[i], &a), b = mat_mul(&b, &c);
    FOR(x, 3) l.m[x][3] = 0;
    l = mat_mul(&b, &l);
    FOR(x, 3) l.m[x][3] = z.m[x][3];
  }
  w[i] = mat_mul(&p, &l);
}
static double vrm_weight(const J *face, const char *name) {
  if (!face) return 0;
  if (face->t == J_STR) return !strcasecmp(vrm_old(face->s), name);
  if (face->t == J_OBJ) FOR(i, face->n) if (!strcasecmp(vrm_old(face->a[i].key), name)) return CLAMP(face->a[i].v, 0, 1);
  return 0;
}
static void vrm_springs(const J *x, const J *x0, const J *nodes, int nn, char *sec) {      /* the bones of hair and clothes: 1 */
  const J *q = j_get(x, "springs"), *c;
  if (q) FOR(i, q->n) if ((c = j_get(&q->a[i], "joints"))) FOR(k, c->n) {
        int n = (int)j_num(&c->a[k], "node", -1);
        if (n >= 0 && n < nn) sec[n] = 1;
      }
  if ((q = j_get(j_get(x0, "secondaryAnimation"), "boneGroups"))) {
    FOR(i, q->n) if ((c = j_get(&q->a[i], "bones"))) FOR(k, c->n) if (c->a[k].t == J_NUM && c->a[k].v >= 0 && c->a[k].v < nn) sec[(int)c->a[k].v] = 1;
    for (int more = 1; more;) {                              /* and what hangs from them */
      more = 0;
      FOR(i, nn) if (sec[i] && (c = j_get(&nodes->a[i], "children"))) FOR(k, c->n) {
            int n = (int)c->a[k].v;
            if (n >= 0 && n < nn && !sec[n]) sec[n] = 1, more = 1;
          }
    }
  }
  FOR(i, nn) if (strstr(j_str(&nodes->a[i], "name", ""), "Bust")) sec[i] = 0;
}
enum { VRM_BAND = 24 };
static int vrm_hang(const PMesh *m, const float *hang, double v[3]) {      /* what hangs from such bones; v: how stiff (what follows them by half swings less), held from (0 to 1 of the height), held below too */
  double sum[VRM_BAND] = {0}, cnt[VRM_BAND] = {0}, u[VRM_BAND], all = 0, most = 0;
  V3 lo, hi;
  int k;
  if (!m->nc) return 0;
  pm_bounds(m, &lo, &hi);
  if (hi.z - lo.z < 1e-6) return 0;
  FOR(i, m->nc) {
    int q = m->c[i];
    k = CLAMP((int)((m->v[q].z - lo.z) / (hi.z - lo.z) * VRM_BAND), 0, VRM_BAND - 1), sum[k] += hang[q], cnt[k]++, all += hang[q];
  }
  if (all / m->nc < .01) return 0;
  for (k = 0; !cnt[k]; k++);
  FOR(i, VRM_BAND) u[i] = cnt[i] ? sum[i] / cnt[i] : i > k ? u[i - 1] : sum[k] / cnt[k], most = fmax(most, u[i]);      /* long faces leave bands without a corner */
  v[0] = CLAMP(8.5 / sqrt(fmin(most, 1)), 8.5, 22), v[1] = 1;
  if ((v[2] = (u[0] + u[1] + u[2]) / 3 <= .5 * most)) return 1;      /* sleeves; hair and skirts are free at the lower end */
  for (k = VRM_BAND / 8; k < VRM_BAND - 1 && u[k] > .08 * most; k++);
  v[1] = (k + 1.) / VRM_BAND;
  return 1;
}
static int vrm_import(Scene *s, Glt *g, const int *img, int nimg, const J *opt, char *err, size_t cap) {
  const J *j = g->j, *x = j_get(j_get(j, "extensions"), "VRMC_vrm"), *x0 = j_get(j_get(j, "extensions"), "VRM"), *nodes = j_get(j, "nodes"), *meshes = j_get(j, "meshes"), *mats = j_get(j, "materials"), *q, *bones, *pose = j_get(opt, "pose"), *face = j_get(opt, "face"), *base;
  int old = !x, nn = nodes ? nodes->n : 0, nm = mats ? mats->n : 0, line = (int)j_num(opt, "outline", 1), *par = xalloc(sizeof(int) * (size_t)(nn + 1)), *mat = xalloc(sizeof(int) * (size_t)(nm + 1)), *ink = xalloc(sizeof(int) * (size_t)(nm + 1)), made = 0, ok = 0, root, c, cnt;
  double light = CLAMP(j_num(opt, "light", .7), 0, 1), high = 0, tall = j_num(opt, "height", 0);
  Mat *turn = xalloc(sizeof(Mat) * (size_t)(nn + 1)), *w = xalloc(sizeof(Mat) * (size_t)(nn + 1)), *w0 = xalloc(sizeof(Mat) * (size_t)(nn + 1));
  char *done = xalloc((size_t)nn + 1), *sec = xalloc((size_t)nn + 1), nam[64];
  int sway = (int)j_num(opt, "sway", 1);
  double wind = j_num(opt, "wind", 2);
  const char *pn = pose && pose->t == J_STR ? pose->s : j_str(pose, "base", "stand");
  Buf bad = {0};
  bones = j_get(j_get(old ? x0 : x, "humanoid"), "humanBones");
  FOR(i, nn) par[i] = -1, turn[i] = mat_id(), done[i] = sec[i] = 0;
  if (nodes && sway) vrm_springs(j_get(j_get(j, "extensions"), "VRMC_springBone"), x0, nodes, nn, sec);
  FOR(i, nn) if ((q = j_get(&nodes->a[i], "children"))) FOR(k, q->n) if ((c = (int)q->a[k].v) >= 0 && c < nn && c != i) par[c] = i;
  if (strcmp(pn, "t")) {
    int any = 0;
    FOR(i, COUNT(vrm_pose)) if (!strcmp(vrm_pose[i].pose, pn)) {
      double r[3] = { vrm_pose[i].r[0], vrm_pose[i].r[1], vrm_pose[i].r[2] };
      any = 1, vrm_turn(bones, old, turn, nn, vrm_pose[i].bone, r);
    }
    if (!any) {
      snprintf(err, cap, _("pose: %s must be one of: t, a, stand, wave, chest, sit"), pn);
      goto end;
    }
  }
  if (pose && pose->t == J_OBJ) FOR(i, pose->n) if (strcmp(pose->a[i].key, "base")) {
        double r[3] = {0};
        j_vec(&pose->a[i], NULL, r, 3);
        if (!vrm_turn(bones, old, turn, nn, pose->a[i].key, r)) buf_fmt(&bad, "%s%s", bad.n ? ", " : _("bones missing in pose: "), pose->a[i].key);
      }
  if (old) FOR(i, nn) {                                      /* 0.x looks the other way: X and Z of the figure are the opposite ones */
      FOR(a, 3) FOR(b, 3) if ((a == 1) != (b == 1)) turn[i].m[a][b] = -turn[i].m[a][b];
    }
  FOR(i, nn) vrm_world(nodes, par, turn, i, w, w0, done);
  /* materials, each with the line that is drawn around it */
  FOR(i, nm) {
    const J *m = &mats->a[i], *mt = j_get(j_get(m, "extensions"), "VRMC_materials_mtoon"), *mp = old ? j_at(j_get(x0, "materialProperties"), i) : NULL, *fl = j_get(mp, "floatProperties");
    double wd = mt ? (!strcmp(j_str(mt, "outlineWidthMode", "none"), "none") ? 0 : j_num(mt, "outlineWidthFactor", 0)) : j_num(fl, "_OutlineWidthMode", 0) ? j_num(fl, "_OutlineWidth", 0) * .01 : 0, col[4] = { 0, 0, 0, 1 };
    Mtl *o;
    snprintf(nam, sizeof nam, "%.*s", (int)MIN(strcspn(j_str(m, "name", "Material"), "("), 60), j_str(m, "name", "Material"));
    while (*nam && nam[strlen(nam) - 1] == ' ') nam[strlen(nam) - 1] = 0;
    mat[i] = mat_add(s, nam)->id, ink[i] = 0;
    vrm_toon(mat_get(s, mat[i]), j, m, img, nimg, light);
    if (!line || wd <= 0) continue;
    if (!mt || j_vec(mt, "outlineColorFactor", col, 3) < 3) {
      j_vec(j_get(mp, "vectorProperties"), "_OutlineColor", col, 4);
      if (!mt) FOR(z, 3) col[z] = to_lin((float)col[z]);
    }
    strncat(nam, _(" Lines"), sizeof nam - strlen(nam) - 1);
    ink[i] = mat_add(s, nam)->id;
    o = mat_get(s, ink[i]);
    line_mat(o, col, strcmp(j_str(m, "alphaMode", "OPAQUE"), "OPAQUE") ? gl_tex(j, j_get(j_get(m, "pbrMetallicRoughness"), "baseColorTexture"), img, nimg) : 0, j_num(m, "alphaCutoff", .5));
  }
  q = j_get(old ? x0 : x, "meta");
  snprintf(nam, sizeof nam, "%.60s", j_str(q, old ? "title" : "name", "VRM"));
  root = obj_add(s, *nam ? nam : "VRM", 0)->id;
  if (nodes) FOR(i, nn) {
      const J *me = j_at(meshes, (int)j_num(&nodes->a[i], "mesh", -1)), *pr = j_get(me, "primitives"), *sk = j_at(j_get(j, "skins"), (int)j_num(&nodes->a[i], "skin", -1)), *jo = j_get(sk, "joints"), *tn = j_get(j_get(me, "extras"), "targetNames");
      int nib = 0, nt, mi = (int)j_num(&nodes->a[i], "mesh", -1), from = 0;
      double *ib, *wt;
      if (!me || !pr || !pr->n) continue;
      if (!tn) tn = j_get(j_get(&pr->a[0], "extras"), "targetNames");
      ib = gl_acc(g, (int)j_num(sk, "inverseBindMatrices", -1), &nib, &c);
      if (ib && c != 16) free(ib), ib = NULL;
      /* how much of each shape the face wants */
      nt = (q = j_get(&pr->a[0], "targets")) ? q->n : 0;
      wt = xalloc(sizeof(double) * (size_t)(nt + 1));
      FOR(z, nt) wt[z] = 0;
      if (face && nt) {
        if (!old) FOR(gr, 2) if ((base = j_get(j_get(x, "expressions"), gr ? "custom" : "preset"))) FOR(z, base->n) {
                double u = vrm_weight(face, base->a[z].key);
                if (u > 0 && (q = j_get(&base->a[z], "morphTargetBinds"))) FOR(y, q->n) if ((int)j_num(&q->a[y], "node", -1) == i && (c = (int)j_num(&q->a[y], "index", -1)) >= 0 && c < nt) wt[c] += u * j_num(&q->a[y], "weight", 1);
              }
        if (old && (base = j_get(j_get(x0, "blendShapeMaster"), "blendShapeGroups"))) FOR(z, base->n) {
              const char *nn_ = j_str(&base->a[z], "presetName", "");
              double u = vrm_weight(face, vrm_old(*nn_ && strcmp(nn_, "unknown") ? nn_ : j_str(&base->a[z], "name", "")));
              if (u > 0 && (q = j_get(&base->a[z], "binds"))) FOR(y, q->n) if ((int)j_num(&q->a[y], "mesh", -1) == mi && (c = (int)j_num(&q->a[y], "index", -1)) >= 0 && c < nt) wt[c] += u * j_num(&q->a[y], "weight", 100) / 100;
            }
        if (tn && face->t == J_OBJ) FOR(z, MIN(nt, tn->n)) if (tn->a[z].t == J_STR) FOR(y, face->n) if (!strcmp(face->a[y].key, tn->a[z].s)) wt[z] += face->a[y].v;
      }
      while (from < pr->n) {                                 /* a face stays one object, the rest is taken apart by material */
        int to = nt ? pr->n : from + 1, *slots = NULL, ns = 0, nr = 0;
        PMesh *m = pm_new();
        V3 *rest = NULL;
        float *nrm = NULL, *hang = NULL;
        double held[3] = {0};
        Obj *o;
        int hangs;
        for (; from < to; from++) {
          const J *p = &pr->a[from], *at = j_get(p, "attributes"), *tg = j_get(p, "targets");
          int np, nu, nno, nj, nw, ni, uc = 2, cc = 3, cj = 4, cw = 4, v0 = m->nv, tnn, k = (int)j_num(p, "material", -1), slot = 0;
          double *P = gl_acc(g, (int)j_num(at, "POSITION", -1), &np, &c), *U = gl_acc(g, (int)j_num(at, "TEXCOORD_0", -1), &nu, &uc), *N = gl_acc(g, (int)j_num(at, "NORMAL", -1), &nno, &cc), *JO = gl_acc(g, (int)j_num(at, "JOINTS_0", -1), &nj, &cj), *W = gl_acc(g, (int)j_num(at, "WEIGHTS_0", -1), &nw, &cw), *I = gl_acc(g, (int)j_num(p, "indices", -1), &ni, &cnt);
          if (P && c == 3 && (int)j_num(p, "mode", 4) == 4) {
            V3 *n1 = xalloc(sizeof(V3) * (size_t)(np + 1));
            rest = xrealloc(rest, sizeof(V3) * (size_t)(m->nv + np + 1));
            hang = xrealloc(hang, sizeof(float) * (size_t)(m->nv + np + 1));
            FOR(z, np) rest[v0 + z] = v3(P[z * 3], P[z * 3 + 1], P[z * 3 + 2]), hang[v0 + z] = 0;
            if (tg) FOR(z, MIN(tg->n, nt)) if (wt[z] > 0) {
                  int nd, cd;
                  double *D = gl_acc(g, (int)j_num(&tg->a[z], "POSITION", -1), &nd, &cd);
                  if (D && cd == 3 && nd >= np) FOR(y, np * 3) P[y] += D[y] * wt[z];
                  free(D);
                  D = gl_acc(g, (int)j_num(&tg->a[z], "NORMAL", -1), &nd, &cd);
                  if (D && N && cd == 3 && nd >= np && nno >= np) FOR(y, np * 3) N[y] += D[y] * wt[z];
                  free(D);
                }
            FOR(z, np) {
              V3 a = v3(P[z * 3], P[z * 3 + 1], P[z * 3 + 2]), b = N && nno >= np && cc == 3 ? v3(N[z * 3], N[z * 3 + 1], N[z * 3 + 2]) : v3(0, 0, 0), a1 = { 0, 0, 0 }, b1 = { 0, 0, 0 }, r0 = rest[v0 + z], r1 = { 0, 0, 0 };
              double sum = 0;
              if (jo && JO && W && cj == 4 && cw == 4 && nj >= np && nw >= np) FOR(y, 4) {
                  int b_ = (int)JO[z * 4 + y], nd = b_ >= 0 && b_ < jo->n ? (int)jo->a[b_].v : -1;
                  double u = W[z * 4 + y];
                  V3 a2 = a, b2 = b, r2 = r0;
                  if (u <= 0 || nd < 0 || nd >= nn) continue;
                  if (ib && b_ < nib) {
                    Mat q_;
                    FOR(e, 3) FOR(f, 4) q_.m[e][f] = ib[b_ * 16 + f * 4 + e];
                    a2 = mat_pt(&q_, a), b2 = mat_dir(&q_, b), r2 = mat_pt(&q_, r0);
                  }
                  a1 = vmad(a1, mat_pt(&w[nd], a2), u), b1 = vmad(b1, mat_dir(&w[nd], b2), u), r1 = vmad(r1, mat_pt(&w0[nd], r2), u), sum += u, hang[v0 + z] += (float)(sec[nd] ? u : 0);
                }
              if (sum > 1e-6) a1 = vmul(a1, 1 / sum), r1 = vmul(r1, 1 / sum);
              else a1 = mat_pt(&w[i], a), b1 = mat_dir(&w[i], b), r1 = mat_pt(&w0[i], r0);
              if (old) a1.x = -a1.x, a1.z = -a1.z, b1.x = -b1.x, b1.z = -b1.z;
              high = MAX(high, r1.y);
              n1[z] = vlen(b1) > 1e-12 ? vnorm(v3(b1.x, -b1.z, b1.y)) : v3(0, 0, 0);
              pm_vert(m, v3(a1.x, -a1.z, a1.y), 0);
            }
            nr = m->nv;
            if (U && nu >= np && uc == 2) pm_uv_on(m);
            for (slot = 0; slot < ns && slots[slot] != k; slot++);
            if (slot == ns) PUSH(slots, ns, k);
            tnn = (I ? ni : np) / 3;
            FOR(z, tnn) {
              int t[3], good = 1, f;
              FOR(y, 3) {
                double v = I ? I[z * 3 + y] : z * 3 + y;
                if (v < 0 || v >= np) good = 0;
                else t[y] = v0 + (int)v;
              }
              if (!good || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) continue;
              f = pm_fc(m, 3, t, slot, SMOOTH);
              nrm = xrealloc(nrm, 12 * (size_t)m->cc);
              FOR(y, 3) {
                int v = t[y] - v0;
                if (m->uv && U && nu >= np) m->uv[f + y] = v2(U[v * 2], 1 - U[v * 2 + 1]);
                nrm[(f + y) * 3] = (float)n1[v].x, nrm[(f + y) * 3 + 1] = (float)n1[v].y, nrm[(f + y) * 3 + 2] = (float)n1[v].z;
              }
            }
            free(n1);
          }
          free(P), free(U), free(N), free(JO), free(W), free(I);
        }
        if (!m->nf || !nr) {
          pm_free(m), free(slots), free(rest), free(nrm), free(hang);
          continue;
        }
        hangs = vrm_hang(m, hang, held);
        gl_weld(m, nrm, rest);
        pm_drop_loose(m);
        if (nt) snprintf(nam, sizeof nam, "%.60s", j_str(&nodes->a[i], "name", "Face"));
        else vrm_name(nam, sizeof nam, slots[0] >= 0 && slots[0] < nm ? j_str(&mats->a[slots[0]], "name", "Mesh") : "Mesh");
        if (line) vrm_line(m, &slots, &ns, ink, nm, mats, x0);
        o = add_mesh_obj(s, *nam ? nam : "Mesh", m);
        o->parent = root, o->sel = 1, made++;
        {
          Data *d = data_get(s, o->data);
          FOR(z, ns) PUSH(d->mat, d->nmat, slots[z] >= nm ? ink[slots[z] - nm] : slots[z] >= 0 ? mat[slots[z]] : 0);
        }
        if (hangs) {                                         /* it follows with its weight, in a light breeze. Without collision: the body is one mesh, so its slices reach from arm to arm */
          Mod *d = mod_add(o, type_find(mod_def, n_mod_def, "CLOTH"), 0);
          d->v[0] = held[2] ? 22 : held[0], d->v[1] = .35, d->v[4] = wind * .8, d->v[5] = wind * .6, d->v[8] = held[1], d->v[10] = held[2], d->v[11] = 0, d->v[12] = held[2] ? 12 : 16;
        }
        free(slots), free(rest), free(nrm), free(hang);
      }
      free(ib), free(wt);
    }
  if (tall > 0 && high > 0) SET3(obj_get(s, root)->scale, v3(tall / high, tall / high, tall / high));
  obj_get(s, root)->sel = 1, s->active = root;
  ok = made > 0;
  if (!ok) snprintf(err, cap, _("The VRM has no shapes"));
  else if (bad.n) snprintf(err, cap, "%s", bad.p);
end:
  free(par), free(mat), free(ink), free(turn), free(w), free(w0), free(done), free(sec), free(bad.p);
  return ok;
}
static int gltf_import(Scene *s, const char *path, unsigned char *f, size_t n, const J *opt, char *err, size_t cap) {
  Glt g = {0};
  J *j = NULL;
  const J *a, *q;
  int *img = NULL, nimg = 0, *mat = NULL, nmat = 0, *msh = NULL, nmsh = 0, *node = NULL, nn = 0, c, cc;
  unsigned char *bin = NULL;
  size_t nbin = 0;
  uint32_t h[3];
  if (n >= 20 && !memcmp(f, "glTF", 4)) {
    size_t at = 12;
    while (at + 8 <= n) {
      memcpy(h, f + at, 8);
      if (h[0] > n - at - 8) break;
      if (h[1] == 0x4E4F534A && !j) j = j_parse((const char *)f + at + 8, h[0], err, cap);
      if (h[1] == 0x004E4942 && !bin) bin = f + at + 8, nbin = h[0];
      at += 8 + ((size_t)h[0] + 3) / 4 * 4;
    }
  }
  else j = j_parse((const char *)f, n, err, cap);
  if (!j) {
    if (!*err) snprintf(err, cap, _("Cannot be read as glTF"));
    return 0;
  }
  g.j = j;
  if ((a = j_get(j, "buffers"))) {
    g.n = a->n;
    g.buf = xalloc(sizeof *g.buf * (size_t)(a->n + 1)), g.nb = xalloc(sizeof(size_t) * (size_t)(a->n + 1));
    FOR(i, a->n) {
      const char *u = j_str(&a->a[i], "uri", NULL), *b;
      if (!u) g.buf[i] = xdup(bin, nbin), g.nb[i] = nbin;
      else if (!strncmp(u, "data:", 5) && (b = strstr(u, "base64,"))) g.buf[i] = b64_get(b + 7, &g.nb[i]);
      else {
        char p[1100];
        path_join(p, sizeof p, path, u);
        g.buf[i] = file_read(p, &g.nb[i]);
      }
    }
  }
  if ((a = j_get(j, "images"))) FOR(i, a->n) {
      const char *u = j_str(&a->a[i], "uri", NULL), *b;
      int v = (int)j_num(&a->a[i], "bufferView", -1), id = 0;
      char name[64], er[200];
      snprintf(name, sizeof name, "%.60s", j_str(&a->a[i], "name", "Image"));
      if ((q = j_at(j_get(j, "bufferViews"), v))) {
        int bi = (int)j_num(q, "buffer", 0);
        size_t off = (size_t)CLAMP(j_num(q, "byteOffset", 0), 0, 4e9), len = (size_t)CLAMP(j_num(q, "byteLength", 0), 0, 4e9);
        if (bi >= 0 && bi < g.n && off + len <= g.nb[bi]) id = img_add(s, name, "", xdup(g.buf[bi] + off, len), len);
      }
      else if (u && !strncmp(u, "data:", 5) && (b = strstr(u, "base64,"))) {
        size_t len;
        unsigned char *p = b64_get(b + 7, &len);
        id = img_add(s, name, "", p, len);
      }
      else if (u) {
        char p[1100];
        path_join(p, sizeof p, path, u);
        id = img_load(s, p, er, sizeof er);
      }
      PUSH(img, nimg, id);
    }
  if (ext_is(path, "vrm") && (q = j_get(j, "extensions")) && (j_get(q, "VRMC_vrm") || j_get(q, "VRM"))) {
    int ok = vrm_import(s, &g, img, nimg, opt, err, cap);
    FOR(i, g.n) free(g.buf[i]);
    free(g.buf), free(g.nb), free(img);
    j_free(j);
    return ok;
  }
  if ((a = j_get(j, "materials"))) FOR(i, a->n) {
      const J *m = &a->a[i], *p = j_get(m, "pbrMetallicRoughness"), *x = j_get(m, "extensions");
      double b[4] = { 1, 1, 1, 1 }, e[3] = {0}, k;
      float cf[4];
      int t, id = mat_add(s, j_str(m, "name", "Material"))->id;
      Mtl *o = mat_get(s, id);
      j_vec(p, "baseColorFactor", b, 4);
      FOR(z, 4) cf[z] = (float)b[z];
      mat_simple(o, cf, j_num(p, "metallicFactor", 1), j_num(p, "roughnessFactor", 1));
      if (!strcmp(j_str(m, "alphaMode", "OPAQUE"), "OPAQUE")) o->n[mat_shader(o)].in[KS_ALPHA].v[0] = 1;
      else o->blend = 1;
      if ((t = gl_tex(j, j_get(p, "baseColorTexture"), img, nimg))) {
        int y = link_tex(o, t, KS_BASE, 0, 300);
        if (b[0] < 1 && b[0] == b[1] && b[1] == b[2]) {      /* the picture made darker */
          int h = node_add(o, N_HSV), r = mat_shader(o);
          o->n[h].in[2].v[0] = (float)b[0], o->n[h].in[4].from = y, o->n[h].x = -200, o->n[h].y = 300;
          o->n[r].in[KS_BASE].from = h, o->n[r].in[KS_BASE].out = 0;
        }
        if (o->blend) o->n[mat_shader(o)].in[KS_ALPHA].from = y, o->n[mat_shader(o)].in[KS_ALPHA].out = 1;
      }
      if ((t = gl_tex(j, j_get(p, "metallicRoughnessTexture"), img, nimg))) {
        int y = link_tex(o, t, -1, 0, 0), sp = node_add(o, N_SEPCOL), r = mat_shader(o);
        o->n[sp].in[0].from = y, o->n[sp].x = -150;
        o->n[r].in[KS_ROUGH].from = sp, o->n[r].in[KS_ROUGH].out = 1, o->n[r].in[KS_METAL].from = sp, o->n[r].in[KS_METAL].out = 2;
      }
      if ((t = gl_tex(j, j_get(m, "normalTexture"), img, nimg))) {
        int y = link_tex(o, t, -1, 0, -300), nm = node_add(o, N_NORMALMAP), r = mat_shader(o);
        o->n[nm].in[1].from = y, o->n[nm].x = -150, o->n[nm].y = -300, o->n[r].in[KS_NORMAL].from = nm;
      }
      j_vec(m, "emissiveFactor", e, 3);
      k = j_num(j_get(x, "KHR_materials_emissive_strength"), "emissiveStrength", 1);
      if (e[0] + e[1] + e[2] > 0) {
        FOR(z, 3) o->n[mat_shader(o)].in[KS_EMIT].v[z] = (float)e[z];
        o->n[mat_shader(o)].in[KS_EMITS].v[0] = (float)k;
        if ((t = gl_tex(j, j_get(m, "emissiveTexture"), img, nimg))) link_tex(o, t, KS_EMIT, 0, -600), o->n[mat_shader(o)].in[KS_EMITS].v[0] = (float)(k * fmax(e[0], fmax(e[1], e[2])));
      }
      o->n[mat_shader(o)].in[KS_TRANS].v[0] = (float)j_num(j_get(x, "KHR_materials_transmission"), "transmissionFactor", 0);
      o->n[mat_shader(o)].in[KS_IOR].v[0] = (float)j_num(j_get(x, "KHR_materials_ior"), "ior", 1.5);
      o->n[mat_shader(o)].in[KS_COAT].v[0] = (float)j_num(j_get(x, "KHR_materials_clearcoat"), "clearcoatFactor", 0);
      PUSH(mat, nmat, id);
    }
  if ((a = j_get(j, "meshes"))) FOR(i, a->n) {
      const J *pr = j_get(&a->a[i], "primitives");
      PMesh *m = pm_new();
      Data *d;
      int *slots = NULL, ns = 0;
      float *nrm = NULL;
      if (pr) FOR(k, pr->n) {
          const J *at = j_get(&pr->a[k], "attributes");
          int np, nu, nc_, ni, nno, v0 = m->nv, mode = (int)j_num(&pr->a[k], "mode", 4), mi = (int)j_num(&pr->a[k], "material", -1), slot = 0, uc = 2, cl = 4;
          double *P = gl_acc(&g, (int)j_num(at, "POSITION", -1), &np, &c), *U = gl_acc(&g, (int)j_num(at, "TEXCOORD_0", -1), &nu, &uc), *C = gl_acc(&g, (int)j_num(at, "COLOR_0", -1), &nc_, &cl), *N = gl_acc(&g, (int)j_num(at, "NORMAL", -1), &nno, &cc), *I = gl_acc(&g, (int)j_num(&pr->a[k], "indices", -1), &ni, &cc);
          if (P && c == 3 && mode >= 4) {
            int cntv = I ? ni : np, tn = mode == 4 ? cntv / 3 : cntv - 2;
            if (U && nu >= np && uc == 2) pm_uv_on(m);
            if (C && nc_ >= np && cl >= 3) pm_col_on(m);
            for (slot = 0; slot < ns && slots[slot] != mi; slot++);
            if (slot == ns) PUSH(slots, ns, mi);
            FOR(z, np) pm_vert(m, v3(P[z * 3], -P[z * 3 + 2], P[z * 3 + 1]), 0);
            FOR(z, tn) {
              int t[3], ok = 1, o;
              FOR(y, 3) {
                int x = mode == 4 ? z * 3 + y : mode == 6 ? (y ? z + y : 0) : z + (z & 1 && y ? 3 - y : y);
                double w = I ? I[x] : x;
                if (w < 0 || w >= np) ok = 0;
                else t[y] = v0 + (int)w;
              }
              if (!ok) continue;
              o = pm_fc(m, 3, t, slot, 0);
              nrm = xrealloc(nrm, 12 * (size_t)m->cc);
              FOR(y, 3) {
                int w = t[y] - v0;
                if (m->uv && U && nu >= np) m->uv[o + y] = v2(U[w * 2], 1 - U[w * 2 + 1]);
                if (m->col && C && nc_ >= np) FOR(u, 4) m->col[(o + y) * 4 + u] = u < cl ? (float)C[w * cl + u] : 1;
                if (N && nno >= np) nrm[(o + y) * 3] = (float)N[w * 3], nrm[(o + y) * 3 + 1] = (float)-N[w * 3 + 2], nrm[(o + y) * 3 + 2] = (float)N[w * 3 + 1];
                else memset(nrm + (o + y) * 3, 0, 12);
              }
            }
          }
          free(P), free(U), free(C), free(N), free(I);
        }
      if (nrm && m->nf) {                                    /* smooth where the corners do not look straight up; sharp where two of them differ */
        FOR(y, m->nf) {
          V3 fnn = pm_normal(m, y);
          FOR(x, 3) if (vdot(fnn, v3(nrm[(y * 3 + x) * 3], nrm[(y * 3 + x) * 3 + 1], nrm[(y * 3 + x) * 3 + 2])) < .9998 && fabsf(nrm[(y * 3 + x) * 3]) + fabsf(nrm[(y * 3 + x) * 3 + 1]) + fabsf(nrm[(y * 3 + x) * 3 + 2]) > 0) m->ff[y] |= SMOOTH;
        }
        gl_weld(m, nrm, NULL);
      }
      else pm_link(m, NULL, NULL);
      free(nrm);
      d = data_add(s, D_MESH, j_str(&a->a[i], "name", "Mesh"));
      pm_free(d->m);
      d->m = m;
      FOR(k, ns) PUSH(d->mat, d->nmat, slots[k] >= 0 && slots[k] < nmat ? mat[slots[k]] : 0);
      free(slots);
      PUSH(msh, nmsh, d->id);
    }
  if ((a = j_get(j, "nodes"))) {
    FOR(i, a->n) {
      const J *k = &a->a[i], *li = j_get(j_get(k, "extensions"), "KHR_lights_punctual"), *cam;
      int mi = (int)j_num(k, "mesh", -1), data = mi >= 0 && mi < nmsh ? msh[mi] : 0, turn = 0;
      double t[3] = {0}, r[4] = { 0, 0, 0, 1 }, sc[3] = { 1, 1, 1 }, mt[16];
      Obj *o;
      const char *nm = j_str(k, "name", data ? data_get(s, data)->name : "Node");
      if (li && (q = j_at(j_get(j_get(j_get(j, "extensions"), "KHR_lights_punctual"), "lights"), (int)j_num(li, "light", -1)))) {
        Data *d = data_add(s, D_LIGHT, j_str(q, "name", nm));
        const char *ty = j_str(q, "type", "point");
        const J *sp = j_get(q, "spot");
        d->light = !strcmp(ty, "directional") ? L_SUN : !strcmp(ty, "spot") ? L_SPOT : L_POINT;
        j_vec(q, "color", d->color, 3);
        d->energy = j_num(q, "intensity", 1) * (d->light == L_SUN ? 1 / 683. : 4 * M_PI / 683);
        if (sp) d->spot = 2 * j_num(sp, "outerConeAngle", M_PI / 4), d->blend = 1 - j_num(sp, "innerConeAngle", 0) / fmax(d->spot / 2, 1e-6);
        data = d->id, turn = 1;
      }
      else if ((cam = j_at(j_get(j, "cameras"), (int)j_num(k, "camera", -1)))) {
        Data *d = data_add(s, D_CAMERA, nm);
        const J *p = j_get(cam, "perspective"), *oj = j_get(cam, "orthographic");
        double y = j_num(p, "yfov", .8), as = j_num(p, "aspectRatio", 16 / 9.);
        if (p) d->lens = d->sensor / 2 / (tan(y / 2) * fmax(as, 1));
        if (oj) d->ortho = 1, d->ortho_scale = 2 * j_num(oj, "xmag", 1);
        data = d->id, turn = 1;
      }
      o = obj_add(s, nm, data);
      if (turn && data_get(s, data)->kind == D_CAMERA && !s->camera) s->camera = o->id;
      if (j_vec(k, "matrix", mt, 16) == 16) {
        Mat m;
        FOR(x, 3) FOR(y, 4) m.m[x][y] = mt[y * 4 + x];
        mat_split(&m, t, r, sc);
        {
          double w = r[0];
          r[0] = r[1], r[1] = r[2], r[2] = r[3], r[3] = w;
        }
      }
      j_vec(k, "translation", t, 3), j_vec(k, "rotation", r, 4), j_vec(k, "scale", sc, 3);
      SET3(o->loc, v3(t[0], -t[2], t[1]));
      o->quat[0] = r[3], o->quat[1] = r[0], o->quat[2] = -r[2], o->quat[3] = r[1];
      SET3(o->scale, v3(sc[0], sc[2], sc[1]));
      if (turn) {                                            /* they look down -Z of a world with Y up */
        double e[3] = { M_PI / 2, 0, 0 }, qq[4], p[4], w[4];
        memcpy(p, o->quat, sizeof p);
        euler_quat(e, 0, qq);
        w[0] = p[0] * qq[0] - p[1] * qq[1] - p[2] * qq[2] - p[3] * qq[3];
        w[1] = p[0] * qq[1] + p[1] * qq[0] + p[2] * qq[3] - p[3] * qq[2];
        w[2] = p[0] * qq[2] - p[1] * qq[3] + p[2] * qq[0] + p[3] * qq[1];
        w[3] = p[0] * qq[3] + p[1] * qq[2] - p[2] * qq[1] + p[3] * qq[0];
        memcpy(o->quat, w, sizeof w);
      }
      o->rotmode = 6;
      quat_euler(o->quat, 0, o->rot);
      o->sel = 1;
      PUSH(node, nn, o->id);
    }
    FOR(i, a->n) if ((q = j_get(&a->a[i], "children"))) FOR(k, q->n) {
          int ch = (int)q->a[k].v;
          if (ch >= 0 && ch < nn && ch != i) obj_get(s, node[ch])->parent = node[i];
        }
    if (nn) s->active = node[0];
    FOR(i, nn) {                                             /* no rings */
      const Obj *p = obj_get(s, node[i]);
      FOR(k, nn + 1) {
        p = obj_get(s, p->parent);
        if (!p) break;
        if (k == nn || p->id == node[i]) {
          obj_get(s, node[i])->parent = 0;
          break;
        }
      }
    }
  }
  if ((a = j_get(j, "animations"))) FOR(i, a->n) {
      const J *ch = j_get(&a->a[i], "channels"), *sm = j_get(&a->a[i], "samplers");
      if (ch) FOR(k, ch->n) {
          const J *t = j_get(&ch->a[k], "target"), *sa = j_at(sm, (int)j_num(&ch->a[k], "sampler", -1));
          const char *p = j_str(t, "path", ""), *ip = j_str(sa, "interpolation", "LINEAR");
          int no = (int)j_num(t, "node", -1), nt, nv, cv = 0, w = !strcmp(p, "rotation") ? 4 : 3, cub = !strcmp(ip, "CUBICSPLINE");
          double *T, *V;
          if (no < 0 || no >= nn || !sa || !strcmp(p, "weights")) continue;
          T = gl_acc(&g, (int)j_num(sa, "input", -1), &nt, &c), V = gl_acc(&g, (int)j_num(sa, "output", -1), &nv, &cv);
          if (T && V && cv == w && nv >= nt * (cub ? 3 : 1)) FOR(z, nt) {
              const double *v = V + (cub ? z * 3 + 1 : z) * w;
              double u[4], fr = T[z] * s->set.fps + s->set.start;
              if (w == 4) u[0] = v[3], u[1] = v[0], u[2] = -v[2], u[3] = v[1];
              else if (*p == 't') u[0] = v[0], u[1] = -v[2], u[2] = v[1];
              else u[0] = v[0], u[1] = v[2], u[2] = v[1];
              FOR(y, w) fc_key(anim_curve(s, O_OBJ, node[no], w == 4 ? "rotation_quaternion" : *p == 't' ? "location" : "scale", y, 1), fr, u[y], !strcmp(ip, "STEP") ? 0 : cub ? 2 : 1);
              s->set.end = MAX(s->set.end, 1);
            }
          free(T), free(V);
        }
    }
  FOR(i, g.n) free(g.buf[i]);
  free(g.buf), free(g.nb), free(img), free(mat), free(msh), free(node);
  j_free(j);
  if (!nn) NO(_("The glTF is empty"));
  return 1;
}
static int mod_type(const char *id) {
  FOR(i, n_mod_def) if (!strcmp(mod_def[i].id, id)) return i;
  return 0;
}
static PMesh *pm_from_cats(const cats_mesh *q, int *slots, int *ns) {        /* slots: the materials it uses, in the order of its slots */
  PMesh *m = pm_new();
  int *v = xalloc(sizeof(int) * cats_mesh_most(q));
  *ns = 0;
  FOR(i, (int)q->nv) {
    const double *p = q->pos + (size_t)i * 3;
    pm_vert(m, isfinite(p[0] + p[1] + p[2]) ? v3(p[0], p[1], p[2]) : v3(0, 0, 0), 0);
  }
  if (q->uv) pm_uv_on(m);
  if (q->color) pm_col_on(m);
  FOR(f, (int)q->nf) {
    int a = (int)q->face[f], n = (int)q->face[f + 1] - a, sl = 0, o;
    FOR(k, n) v[k] = (int)q->corner[a + k];
    while (sl < *ns && slots[sl] != q->mat[f]) sl++;
    if (sl == *ns && *ns < 32000) slots[(*ns)++] = q->mat[f];
    o = pm_fc(m, n, v, MIN(sl, 31999), q->smooth[f] ? SMOOTH : 0);
    FOR(k, n) {
      if (q->uv) m->uv[o + k] = v2(q->uv[(a + k) * 2], q->uv[(a + k) * 2 + 1]);
      if (q->color) memcpy(m->col + (o + k) * 4, q->color + (size_t)(a + k) * 4, 16);
    }
  }
  if (*ns == 1 && slots[0] < 0) *ns = 0;
  pm_link(m, NULL, NULL);
  if (q->normal) pm_sharp(m, q->normal);
  free(v);
  return m;
}
static int cats_import(Scene *s, const char *path, const unsigned char *f, size_t n, char *err, size_t cap) {      /* all the formats of common/cats_*.h */
  cats_scene q;
  int *mat, *im, *dat, *ob, *sl, got = 0, plain = !strcmp(path_ext(path), "stl") || !strcmp(path_ext(path), "ply") || !strcmp(path_ext(path), "off"), at = s->no;
  char stem[256];
  if (!mesh_load(path, f, n, &q, err, cap)) return 0;
  mesh_io(path, stem);
  if (q.up == CATS_UP_UNKNOWN && ext_is(path, "obj")) q.up = CATS_UP_Y;      /* what most programs write */
  if (ext_is(path, "blend")) q.unit = 1;                     /* the numbers stay the ones Blender shows */
  cats_scene_convert(&q, CATS_UP_Z, 1);
  mat = xalloc(sizeof(int) * ((size_t)q.nmaterial + 1)), im = xalloc(sizeof(int) * ((size_t)q.npicture + 1)), dat = xalloc(sizeof(int) * ((size_t)q.nmesh + 1)), ob = xalloc(sizeof(int) * ((size_t)q.nnode + 1));
  sl = xalloc(sizeof(int) * ((size_t)q.nmaterial + 2));
  FOR(i, (int)q.npicture) if (q.picture[i].data && q.picture[i].size) {
    unsigned char *d = xdup(q.picture[i].data, q.picture[i].size);
    im[i] = img_add(s, *q.picture[i].name ? q.picture[i].name : base_of(q.picture[i].path), q.picture[i].path, d, q.picture[i].size);
  }
  FOR(i, (int)q.nmaterial) {
    const cats_material *a = &q.material[i];
    Mtl *m = mat_add(s, *a->name ? a->name : "Material");
    double k = fmax(a->emission[0], fmax(a->emission[1], a->emission[2]));
    int p;
    mat[i] = m->id;
    mat_simple(m, a->color, a->metallic, a->roughness);
    p = mat_shader(m);
    if (k > 0) {
      FOR(z, 3) m->n[p].in[KS_EMIT].v[z] = (float)(a->emission[z] / k);
      m->n[p].in[KS_EMITS].v[0] = (float)k;
    }
    if (a->picture >= 0 && im[a->picture]) mat_texture(m, N_IMAGE, 1, im[a->picture]);
  }
  FOR(i, (int)q.nnode) {
    const cats_node *a = &q.node[i];
    const char *name = plain ? stem : *a->name ? a->name : a->mesh >= 0 && *q.mesh[a->mesh].name ? q.mesh[a->mesh].name : stem;
    char t[64];
    Mat w, l, r;
    Obj *o;
    double slant = 0, big = 0;
    cats__name(t, sizeof t, name, strlen(name));
    if (a->mesh >= 0 && !dat[a->mesh]) {
      const cats_mesh *b = &q.mesh[a->mesh];
      const char *mn = plain || !*b->name ? t : b->name;
      char u[64];
      int ns;
      PMesh *m = pm_from_cats(b, sl, &ns);
      Data *d;
      cats__name(u, sizeof u, mn, strlen(mn));
      d = data_add(s, D_MESH, u);
      pm_free(d->m);
      d->m = m;
      FOR(k, ns) PUSH(d->mat, d->nmat, sl[k] < 0 ? 0 : mat[sl[k]]);
      dat[a->mesh] = d->id;
    }
    o = obj_add(s, t, a->mesh < 0 ? 0 : dat[a->mesh]);
    ob[i] = o->id;
    memcpy(w.m, a->m, sizeof a->m);
    mat_split(&w, o->loc, o->quat, o->scale);
    o->rotmode = 6, mat_local(o, &l), o->rotmode = 0;
    quat_euler(o->quat, 0, o->rot);
    FOR(x, 3) FOR(y, 3) slant = fmax(slant, fabs(l.m[x][y] - w.m[x][y])), big = fmax(big, fabs(w.m[x][y]));
    if (a->parent >= 0 && slant > big * 1e-6) {                /* slanted: no place, turn and size say that */
      r = mat_id(), o->pinv = w;
      mat_split(&r, o->loc, o->quat, o->scale), quat_euler(o->quat, 0, o->rot);
    }
    o->hide = o->hide_render = a->hidden, o->sel = !a->hidden;
    if (a->mirror) {
      Mod *m = mod_add(o, mod_type("MIRROR"), 0);
      FOR(k, 3) m->v[k] = a->mirror >> k & 1;
      m->v[4] = a->mirror_merge > 0;
      if (a->mirror_merge > 0) m->v[5] = a->mirror_merge;
    }
    if (a->subdiv) {
      Mod *m = mod_add(o, mod_type("SUBSURF"), 0);
      m->v[0] = m->v[1] = a->subdiv;
    }
    if (a->mesh >= 0) {
      if (!got++ || !a->hidden) s->active = o->id;
    }
  }
  FOR(i, (int)q.nnode) if (q.node[i].parent >= 0) s->o[at + i].parent = ob[q.node[i].parent];
  if (!got) snprintf(err, cap, _("There are no shapes in it"));
  else if (q.skipped) snprintf(err, cap, _("Objects that are not faces, such as curves and text, not read: %u"), (unsigned)q.skipped);
  free(mat), free(im), free(dat), free(ob), free(sl);
  cats_scene_free(&q);
  return got > 0;
}
int scene_import(Scene *s, const char *path, char *err, size_t cap) { return scene_import_as(s, path, NULL, err, cap); }
int scene_import_as(Scene *s, const char *path, const J *opt, char *err, size_t cap) {
  size_t n = 0;
  char e[16];
  unsigned char *f;
  int ok = 1;
  if (cap) *err = 0;
  FOR(i, 16) {
    e[i] = (char)tolower((unsigned char)path_ext(path)[i]);
    if (!e[i] || i == 15) {
      e[i] = 0;
      break;
    }
  }
  if (!strcmp(e, "vroid")) {                                 /* sliders and pictures, not the shape: that is in the .vrm that VRoid Studio wrote next to it */
    char p[1100];
    int l = (int)(path_ext(path) - path);
    if (!(f = file_read(path, &n))) NO(_("Cannot open the file: %s"), path);
    ok = n > 4 && !memcmp(f, "PK\3\4", 4);
    free(f);
    if (!ok) NO(_("Not a VRoid Studio file: %s"), path);
    if (snprintf(p, sizeof p, "%.*svrm", l, path) >= (int)sizeof p) NO(_("The file name is too long"));
    if (!(f = file_read(p, &n)) && snprintf(p, sizeof p, "%.*sVRM", l, path) && !(f = file_read(p, &n)))
      NO(_("Shapes cannot be taken from a .vroid file. Export it as VRM with VRoid Studio and put it next to this file with the same name (extension .vrm)"));
    free(f);
    ok = scene_import_as(s, p, opt, err, cap);
    if (ok && cap && !*err) snprintf(err, cap, _("Opened the .vrm next to it, exported by VRoid Studio"));
    return ok;
  }
  FOR(i, s->no) s->o[i].sel = 0;
  if (!strcmp(e, "bcad") || !strcmp(e, "step") || !strcmp(e, "stp") || !strcmp(e, "fcstd") || !strcmp(e, "brep") || !strcmp(e, "brp")) {
    Doc *d = doc_open(path, err, cap);                       /* bCad's solids: millimetres become metres */
    const State *st;
    Mat k = mat_id();
    int got = 0;
    if (!d) return 0;
    doc_rebuild(d);
    st = doc_state(d);
    FOR(i, 3) k.m[i][i] = .001;
    FOR(i, st->n) {
      const Look *l = doc_look(d, st->b[i].id);
      PMesh *m;
      Obj *o;
      int mt = 0;
      float col[4] = { to_lin((float)(l->color >> 16 & 255) / 255), to_lin((float)(l->color >> 8 & 255) / 255), to_lin((float)(l->color & 255) / 255), 1 };
      if (l->hide || !st->b[i].m->nt) continue;
      m = pm_from_solid(st->b[i].m, 1);
      pm_xform(m, &k);
      mesh_op(m, "shade_auto", NULL, err, cap);
      FOR(q, s->nm) if (!strncmp(s->m[q].name, "CAD ", 4) && fabs(s->m[q].view[0] - col[0]) + fabs(s->m[q].view[1] - col[1]) + fabs(s->m[q].view[2] - col[2]) < 1e-4) mt = s->m[q].id;
      if (!mt) {
        char mn[64];
        Mtl *q;
        snprintf(mn, sizeof mn, "CAD %06X", l->color & 0xFFFFFF);
        q = mat_add(s, mn);
        mat_simple(q, col, 0, .45);
        mt = q->id;
      }
      o = add_mesh_obj(s, l->name, m);
      o->sel = 1;
      s->active = o->id;
      {
        Data *q = data_get(s, o->data);
        PUSH(q->mat, q->nmat, mt);
      }
      got++;
    }
    doc_free(d);
    if (!got) NO(_("There is no shape that can be read"));
    if (cap) *err = 0;
    return 1;
  }
  if (!(f = file_read(path, &n))) NO(_("Cannot open the file: %s"), path);
  if (!strcmp(e, "glb") || !strcmp(e, "gltf") || !strcmp(e, "vrm")) ok = gltf_import(s, path, f, n, opt, err, cap);
  else if (!strcmp(e, "b3d")) {                              /* the objects of another scene, with new numbers */
    J *j = gz_open(&f, &n) ? j_parse((char *)f, n, err, cap) : (snprintf(err, cap, _("The file is damaged: %s"), path), NULL);
    Scene *t = scene_new(0);
    int base;
    ok = j && scene_apply(t, j, err, cap);
    j_free(j);
    base = s->next;
#define UP(x) do { if (x) (x) += base; } while (0)
    if (ok) {
      FOR(i, t->nim) {
        Img *m = xalloc(sizeof *m);
        *m = *t->im[i];
        m->file = xdup(m->file, m->nfile), m->px = NULL, m->refs = 1;
        img_decode(m);
        m->id += base;
        PUSH(s->im, s->nim, m);
      }
      FOR(i, t->nm) {
        Mtl m = t->m[i];
        mtl_copy(&m);
        m.id += base;
        FOR(k, m.nn) UP(m.n[k].img);
        PUSH(s->m, s->nm, m);
        unique_name(s, O_MAT, m.id, s->m[s->nm - 1].name);
      }
      FOR(i, t->nd) {
        Data d = t->d[i];
        data_copy(&d);
        d.id += base;
        UP(d.focus_obj);
        FOR(k, d.nmat) UP(d.mat[k]);
        PUSH(s->d, s->nd, d);
        unique_name(s, O_DATA, d.id, s->d[s->nd - 1].name);
      }
      FOR(i, t->no) {
        Obj o = t->o[i];
        obj_copy(&o);
        pm_free(o.ev);
        o.ev = NULL;
        o.id += base;
        UP(o.data);
        UP(o.parent);
        FOR(k, o.nmod) UP(o.mod[k].obj);
        FOR(k, o.ncon) UP(o.con[k].obj);
        o.coll = s->coll, o.sel = 1;
        PUSH(s->o, s->no, o);
        unique_name(s, O_OBJ, o.id, s->o[s->no - 1].name);
      }
      FOR(i, t->nfc) if (t->fc[i].own <= O_MAT) {
        FCurve c = t->fc[i];
        c.k = arr_dup(c.k, sizeof(Key), c.nk);
        c.id += base;
        PUSH(s->fc, s->nfc, c);
      }
      s->next = base + t->next;
    }
#undef UP
    scene_free(t);
  }
  else if (mesh_format(path, 0) >= 0) ok = cats_import(s, path, f, n, err, cap);
  else {
    snprintf(err, cap, _("This format is not supported: .%s"), e);
    ok = 0;
  }
  free(f);
  s->gen = stamp();
  return ok;
}
Scene *scene_open(const char *path, char *err, size_t cap) {
  Scene *s;
  size_t n = 0;
  unsigned char *f;
  J *j;
  if (cap) *err = 0;
  if (strcmp(path_ext(path), "b3d")) {
    s = scene_new(0);
    if (scene_import(s, path, err, cap)) return s;
    scene_free(s);
    return NULL;
  }
  if (!(f = file_read(path, &n))) {
    snprintf(err, cap, _("Cannot open the file: %s"), path);
    return NULL;
  }
  if (!gz_open(&f, &n)) {
    free(f);
    snprintf(err, cap, _("The file is damaged: %s"), path);
    return NULL;
  }
  j = j_parse((char *)f, n, err, cap);
  free(f);
  if (!j) return NULL;
  if (!j_get(j, "b3d") && !j_get(j, "b3d2")) {
    j_free(j);
    snprintf(err, cap, _("Not a b3D file"));
    return NULL;
  }
  s = scene_new(0);
  free(s->c);
  s->c = NULL, s->nc = 0, s->next = 0;
  scene_apply(s, j, err, cap);
  j_free(j);
  if (!s->nc) PUSH(s->c, s->nc, (Coll) { ++s->next, 0, 0, 0, "Collection" });
  if (!coll_get(s, s->coll)) s->coll = s->c[0].id;
  FOR(i, s->no) if (!coll_get(s, s->o[i].coll)) s->o[i].coll = 0;
  snprintf(s->path, sizeof s->path, "%s", path);
  return s;
}
int scene_save(Scene *s, const char *path, char *err, size_t cap) {
  Buf t = {0}, o = {0};
  int ok;
  scene_text(&t, s, 2);
  gz_put(&o, t.p, t.n);
  ok = file_write(path, o.p, o.n);
  free(t.p), free(o.p);
  if (!ok) NO(_("Cannot write: %s"), path);
  snprintf(s->path, sizeof s->path, "%s", path);
  return 1;
}
static float *flat_col(const Scene *s, const Mtl *m, float *c, double *metal, double *rough, double *emit) {  /* one colour for formats without nodes */
  int p = m ? mat_shader(m) : -1;
  FOR(i, 4) c[i] = i < 3 ? .8f : 1;
  *metal = 0, *rough = .5;
  FOR(i, 3) emit[i] = 0;
  if (!m) return c;
  FOR(i, 3) c[i] = (float)m->view[i];
  if (p < 0) return c;
  if (m->n[p].in[KS_BASE].from < 0) FOR(i, 3) c[i] = m->n[p].in[KS_BASE].v[i];
  else {
    float t[4], e[3], mt, r;
    mat_preview((Scene *)s, m, v3(.3, .3, .3), v3(0, 0, 1), v2(.3, .3), t, &mt, &r, e);
    FOR(i, 3) c[i] = t[i];
  }
  c[3] = m->n[p].in[KS_ALPHA].v[0];
  *metal = m->n[p].in[KS_METAL].v[0], *rough = m->n[p].in[KS_ROUGH].v[0];
  FOR(i, 3) emit[i] = m->n[p].in[KS_EMIT].v[i] * m->n[p].in[KS_EMITS].v[0];
  return c;
}
static const Img *base_img(const Scene *s, const Mtl *m) {
  int p = m ? mat_shader(m) : -1, f = p < 0 ? -1 : m->n[p].in[KS_BASE].from;
  if (f >= 0 && m->n[f].type == N_HSV) f = m->n[f].in[4].from;     /* the same picture, only darker or paler */
  return f >= 0 && m->n[f].type == N_IMAGE ? img_get(s, m->n[f].img) : NULL;
}
static const Img *glow_img(const Scene *s, const Mtl *m) {      /* the picture that shines */
  int p = m ? mat_shader(m) : -1, f = p < 0 ? -1 : m->n[p].in[KS_EMIT].from;
  if (f >= 0 && m->n[f].type == N_MIXRGB) f = m->n[f].in[1].from;
  return f >= 0 && m->n[f].type == N_IMAGE ? img_get(s, m->n[f].img) : NULL;
}
static int wanted_obj(const Scene *s, const Obj *o, int selected) {
  return o->ev && o->ev->nv && (selected ? o->sel : obj_shown(s, o, 0));
}
static void glb_make(Buf *o, Scene *s, int selected) {
  Buf j = {0}, b = {0}, acc = {0}, bv = {0}, me = {0}, no = {0}, ca = {0}, li = {0}, an = {0}, as = {0}, ac = {0}, im = {0};
  int na = 0, nv = 0, nm = 0, nl = 0, ncam = 0, nim = 0, *node = xalloc(sizeof(int) * (size_t)(s->no + 1)), n = 0, first = 1, nas = 0;
  uint32_t h[5];
#define PAD(x, c) while ((x).n & 3) buf_add(&(x), c, 1)
#define VIEW_(len, tgt) do { buf_fmt(&bv, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu%s}", nv ? "," : "", b.n - (size_t)(len), (size_t)(len), tgt); nv++; } while (0)
#define ACC(cnt, ct, ty, more) (buf_fmt(&acc, "%s{\"bufferView\":%d,\"componentType\":%d,\"count\":%d,\"type\":\"%s\"%s}", na ? "," : "", nv - 1, ct, cnt, ty, more), na++)
  buf_str(&acc, ""), buf_str(&bv, ""), buf_str(&me, ""), buf_str(&no, ""), buf_str(&ca, ""), buf_str(&li, ""), buf_str(&an, ""), buf_str(&as, ""), buf_str(&ac, ""), buf_str(&im, "");
  FOR(i, s->no) {
    const Data *d = data_get(s, s->o[i].data);
    int keep = d && (d->kind == D_LIGHT || d->kind == D_CAMERA || d->kind == D_NONE) ? !selected || s->o[i].sel : !d ? !selected || s->o[i].sel : wanted_obj(s, &s->o[i], selected);
    node[i] = keep ? n++ : -1;
  }
  FOR(i, s->no) if (node[i] >= 0) {
    const Obj *q = &s->o[i];
    const Data *d = data_get(s, q->data);
    Obj *p = obj_get(s, q->parent);
    int kids = 0, pi = p ? (int)(p - s->o) : -1;
    Mat w = q->world;
    double l[3], r[4], c[3];
    if (p && node[pi] >= 0) {
      Mat t;
      mat_inv(&p->world, &t);
      w = mat_mul(&t, &w);
    }
    if (d && (d->kind == D_LIGHT || d->kind == D_CAMERA)) {  /* theirs look along -Z with Y up in that world */
      Mat t = mat_rot(v3(0, 0, 0), v3(1, 0, 0), -90);
      w = mat_mul(&w, &t);
    }
    mat_split(&w, l, r, c);
    buf_fmt(&no, "%s{\"name\":", first ? "" : ",");
    first = 0;
    j_text(&no, q->name);
    buf_fmt(&no, ",\"translation\":[%.9g,%.9g,%.9g],\"rotation\":[%.9g,%.9g,%.9g,%.9g],\"scale\":[%.9g,%.9g,%.9g]", l[0], l[2], -l[1], r[1], r[3], -r[2], r[0], c[0], c[2], c[1]);
    FOR(k, s->no) if (s->o[k].parent == q->id && node[k] >= 0) buf_fmt(&no, "%s%d", kids++ ? "," : ",\"children\":[", node[k]);
    if (kids) buf_str(&no, "]");
    if (d && d->kind == D_CAMERA) {
      double as_ = (double)s->set.w / s->set.h, half = d->sensor / 2 / d->lens, y = 2 * atan(as_ >= 1 ? half / as_ : half);
      if (d->ortho) buf_fmt(&ca, "%s{\"type\":\"orthographic\",\"orthographic\":{\"xmag\":%g,\"ymag\":%g,\"znear\":%g,\"zfar\":%g}}", ncam ? "," : "", d->ortho_scale / 2, d->ortho_scale / 2 / as_, d->clip0, d->clip1);
      else buf_fmt(&ca, "%s{\"type\":\"perspective\",\"perspective\":{\"yfov\":%g,\"aspectRatio\":%g,\"znear\":%g,\"zfar\":%g}}", ncam ? "," : "", y, as_, d->clip0, d->clip1);
      buf_fmt(&no, ",\"camera\":%d", ncam++);
    }
    else if (d && d->kind == D_LIGHT) {
      buf_fmt(&li, "%s{\"type\":\"%s\",\"color\":[%g,%g,%g],\"intensity\":%g", nl ? "," : "", d->light == L_SUN ? "directional" : d->light == L_SPOT ? "spot" : "point", d->color[0], d->color[1], d->color[2], d->energy * (d->light == L_SUN ? 683 : 683 / (4 * M_PI)));
      if (d->light == L_SPOT) buf_fmt(&li, ",\"spot\":{\"innerConeAngle\":%g,\"outerConeAngle\":%g}", d->spot / 2 * (1 - d->blend) * .999, d->spot / 2);
      buf_str(&li, "}");
      buf_fmt(&no, ",\"extensions\":{\"KHR_lights_punctual\":{\"light\":%d}}", nl++);
    }
    else if (q->ev && q->ev->nf) {
      const PMesh *m = q->ev;
      float *nr = pm_shade(m);
      int (*t)[4], nt = pm_tris(m, &t), most = 0, prim = 0;
      FOR(f, m->nf) most = MAX(most, m->fm[f]);
      buf_fmt(&no, ",\"mesh\":%d", nm);
      buf_fmt(&me, "%s{\"name\":", nm ? "," : "");
      j_text(&me, d->name);
      buf_str(&me, ",\"primitives\":[");
      FOR(sl, most + 1) {                                    /* one part for each material; equal corners are shared */
        int nt2 = 0, *idx, cnt = 0, *head, *next, cap = 1024;
        float *vb, lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        int st = 6 + (m->uv ? 2 : 0) + (m->col ? 4 : 0), pa, nr_, uv_ = -1, co_ = -1;
        char more[200];
        FOR(k, nt) nt2 += m->fm[t[k][3]] == sl;
        if (!nt2) continue;
        while (cap < nt2 * 3) cap *= 2;
        idx = xalloc(sizeof(int) * (size_t)(nt2 * 3)), vb = xalloc(4 * (size_t)st * (size_t)(nt2 * 3)), head = xalloc(sizeof(int) * (size_t)cap), next = xalloc(sizeof(int) * (size_t)(nt2 * 3 + 1));
        nt2 = 0;
        FOR(k, nt) if (m->fm[t[k][3]] == sl) FOR(z, 3) {
            int cr = t[k][z], hit;
            float v[12];
            V3 x = m->v[m->c[cr]];
            size_t hs;
            v[0] = (float)x.x, v[1] = (float)x.z, v[2] = (float)-x.y, v[3] = nr[cr * 3], v[4] = nr[cr * 3 + 2], v[5] = -nr[cr * 3 + 1];
            if (m->uv) v[6] = (float)m->uv[cr].x, v[7] = (float)(1 - m->uv[cr].y);
            if (m->col) FOR(y, 4) v[st - 4 + y] = m->col[cr * 4 + y];
            hs = (size_t)fnv(1469598103934665603ull, v, 4 * (size_t)st) & (size_t)(cap - 1);
            for (hit = head[hs]; hit && memcmp(vb + (size_t)(hit - 1) * (size_t)st, v, 4 * (size_t)st); hit = next[hit]);
            if (!hit) {
              memcpy(vb + (size_t)cnt * (size_t)st, v, 4 * (size_t)st);
              hit = ++cnt;
              next[hit] = head[hs], head[hs] = hit;
              FOR(y, 3) lo[y] = fminf(lo[y], v[y]), hi[y] = fmaxf(hi[y], v[y]);
            }
            idx[nt2++] = hit - 1;
          }
        FOR(k, cnt) buf_add(&b, vb + k * st, 12);
        VIEW_(cnt * 12, ",\"target\":34962");
        snprintf(more, sizeof more, ",\"min\":[%.9g,%.9g,%.9g],\"max\":[%.9g,%.9g,%.9g]", lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
        pa = na, ACC(cnt, 5126, "VEC3", more);
        FOR(k, cnt) buf_add(&b, vb + k * st + 3, 12);
        VIEW_(cnt * 12, ",\"target\":34962");
        nr_ = na, ACC(cnt, 5126, "VEC3", "");
        if (m->uv) {
          FOR(k, cnt) buf_add(&b, vb + k * st + 6, 8);
          VIEW_(cnt * 8, ",\"target\":34962");
          uv_ = na, ACC(cnt, 5126, "VEC2", "");
        }
        if (m->col) {
          FOR(k, cnt) buf_add(&b, vb + k * st + st - 4, 16);
          VIEW_(cnt * 16, ",\"target\":34962");
          co_ = na, ACC(cnt, 5126, "VEC4", "");
        }
        buf_add(&b, idx, 4 * (size_t)nt2);
        VIEW_(nt2 * 4, ",\"target\":34963");
        buf_fmt(&me, "%s{\"attributes\":{\"POSITION\":%d,\"NORMAL\":%d", prim++ ? "," : "", pa, nr_);
        if (uv_ >= 0) buf_fmt(&me, ",\"TEXCOORD_0\":%d", uv_);
        if (co_ >= 0) buf_fmt(&me, ",\"COLOR_0\":%d", co_);
        buf_fmt(&me, "},\"indices\":%d", na);
        ACC(nt2, 5125, "SCALAR", "");
        if (sl < d->nmat) FOR(k, s->nm) if (s->m[k].id == d->mat[sl]) buf_fmt(&me, ",\"material\":%d", k);
        buf_str(&me, "}");
        free(idx), free(vb), free(head), free(next);
      }
      buf_str(&me, "]}");
      nm++;
      free(nr), free(t);
    }
    buf_str(&no, "}");
    FOR(z, 3) {                                              /* movement, one key for every frame that has one */
      static const char *const pn[] = { "location", "rotation", "scale" }, *const gn[] = { "translation", "rotation", "scale" };
      int fr0 = 1 << 30, fr1 = -(1 << 30), c4 = z == 1 ? 4 : 3, cnt = 0;
      FOR(k, s->nfc) if (s->fc[k].own == O_OBJ && s->fc[k].id == q->id && s->fc[k].nk && !strncmp(s->fc[k].path, pn[z], strlen(pn[z]))) fr0 = MIN(fr0, (int)s->fc[k].k[0].t), fr1 = MAX(fr1, (int)ceil(s->fc[k].k[s->fc[k].nk - 1].t));
      if (fr1 < fr0 || (d && (d->kind == D_LIGHT || d->kind == D_CAMERA) && z == 1) || q->pinv.m[0][0] != 1 || q->pinv.m[0][3] != 0 || fr1 - fr0 > 20000) continue;
      {
        Scene *t = scene_copy(s);
        Buf tm = {0}, va = {0};
        for (int f = fr0; f <= fr1; f++, cnt++) {
          float x = (float)(f - s->set.start) / (float)s->set.fps, v[4];
          Obj *u;
          double lo[3], ro[4], sc[3];
          Mat mm;
          scene_frame(t, f);
          u = obj_get(t, q->id);
          mat_local(u, &mm);
          mat_split(&mm, lo, ro, sc);
          buf_add(&tm, &x, 4);
          if (z == 0) v[0] = (float)lo[0], v[1] = (float)lo[2], v[2] = (float)-lo[1];
          else if (z == 1) v[0] = (float)ro[1], v[1] = (float)ro[3], v[2] = (float)-ro[2], v[3] = (float)ro[0];
          else v[0] = (float)sc[0], v[1] = (float)sc[2], v[2] = (float)sc[1];
          buf_add(&va, v, 4 * (size_t)c4);
        }
        scene_free(t);
        buf_add(&b, tm.p, tm.n);
        VIEW_(tm.n, "");
        {
          char more[100];
          snprintf(more, sizeof more, ",\"min\":[%.9g],\"max\":[%.9g]", (double)(fr0 - s->set.start) / s->set.fps, (double)(fr1 - s->set.start) / s->set.fps);
          ACC(cnt, 5126, "SCALAR", more);
        }
        buf_add(&b, va.p, va.n);
        VIEW_(va.n, "");
        ACC(cnt, 5126, z == 1 ? "VEC4" : "VEC3", "");
        buf_fmt(&as, "%s{\"input\":%d,\"output\":%d}", nas ? "," : "", na - 2, na - 1);
        buf_fmt(&ac, "%s{\"sampler\":%d,\"target\":{\"node\":%d,\"path\":\"%s\"}}", nas ? "," : "", nas, node[i], gn[z]);
        nas++;
        free(tm.p), free(va.p);
      }
    }
  }
  buf_str(&j, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"b3D\"},\"scene\":0,\"scenes\":[{\"nodes\":[");
  first = 1;
  FOR(i, s->no) if (node[i] >= 0) {
    const Obj *p = obj_get(s, s->o[i].parent);
    if (p && node[p - s->o] >= 0) continue;
    buf_fmt(&j, "%s%d", first ? "" : ",", node[i]);
    first = 0;
  }
  buf_fmt(&j, "]}],\"nodes\":[%s]", no.p);
  if (nm) buf_fmt(&j, ",\"meshes\":[%s]", me.p);
  if (ncam) buf_fmt(&j, ",\"cameras\":[%s]", ca.p);
  if (nl) buf_fmt(&j, ",\"extensionsUsed\":[\"KHR_lights_punctual\"],\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[%s]}}", li.p);
  if (nas) buf_fmt(&j, ",\"animations\":[{\"samplers\":[%s],\"channels\":[%s]}]", as.p, ac.p);
  if (s->nm) {
    int *it = xalloc(sizeof(int) * (size_t)(s->nim + 1));
    buf_str(&j, ",\"materials\":[");
    FOR(i, s->nm) {
      const Mtl *m = &s->m[i];
      const Img *t = base_img(s, m);
      float c[4];
      double mt, r, e[3];
      int p = mat_shader(m);
      flat_col(s, m, c, &mt, &r, e);
      buf_str(&j, i ? ",{\"name\":" : "{\"name\":");
      j_text(&j, m->name);
      buf_str(&j, ",\"pbrMetallicRoughness\":{");
      int at[2] = { 0, 0 }, al = p < 0 ? -1 : m->n[p].in[KS_ALPHA].from, hs = p < 0 ? -1 : m->n[p].in[KS_BASE].from;
      FOR(z, 2) {
        const Img *q = z ? glow_img(s, m) : t;
        int k;
        if (!q || !q->nfile || (memcmp(q->file, "\x89PNG", 4) && memcmp(q->file, "\xff\xd8", 2))) continue;
        for (k = 0; k < s->nim && s->im[k] != q; k++);
        if (!it[k]) {
          PAD(b, "\0");
          buf_add(&b, q->file, q->nfile);
          VIEW_(q->nfile, "");
          buf_fmt(&im, "%s{\"bufferView\":%d,\"mimeType\":\"image/%s\"}", nim ? "," : "", nv - 1, q->file[0] == 0x89 ? "png" : "jpeg");
          PAD(b, "\0");
          it[k] = ++nim;
        }
        at[z] = it[k];
      }
      if (at[0]) {
        double v = m->n[hs].type == N_HSV ? CLAMP(m->n[hs].in[2].v[0], 0, 1) : 1;
        buf_fmt(&j, "\"baseColorTexture\":{\"index\":%d},", at[0] - 1);
        if (v < 1) buf_fmt(&j, "\"baseColorFactor\":[%g,%g,%g,1],", v, v, v);
      }
      else buf_fmt(&j, "\"baseColorFactor\":[%g,%g,%g,%g],", c[0], c[1], c[2], c[3]);
      buf_fmt(&j, "\"metallicFactor\":%g,\"roughnessFactor\":%g}", CLAMP(mt, 0, 1), CLAMP(r, 0, 1));
      if (al >= 0 && m->n[al].type == N_MATH && (int)m->n[al].v[0] == 14) buf_fmt(&j, ",\"alphaMode\":\"MASK\",\"alphaCutoff\":%g,\"doubleSided\":true", CLAMP(m->n[al].in[1].v[0], 0, 1));
      else if (c[3] < 1 || (at[0] && al >= 0)) buf_str(&j, ",\"alphaMode\":\"BLEND\",\"doubleSided\":true");
      if (at[1]) {
        double k = CLAMP(m->n[p].in[KS_EMITS].v[0], 0, 1);
        buf_fmt(&j, ",\"emissiveFactor\":[%g,%g,%g],\"emissiveTexture\":{\"index\":%d}", k, k, k, at[1] - 1);
      }
      else if (e[0] + e[1] + e[2] > 0) {
        double k = fmax(fmax(e[0], fmax(e[1], e[2])), 1);
        buf_fmt(&j, ",\"emissiveFactor\":[%g,%g,%g]", e[0] / k, e[1] / k, e[2] / k);
      }
      if (p >= 0 && m->n[p].in[KS_TRANS].v[0] > 0) buf_fmt(&j, ",\"extensions\":{\"KHR_materials_transmission\":{\"transmissionFactor\":%g},\"KHR_materials_ior\":{\"ior\":%g}}", m->n[p].in[KS_TRANS].v[0], m->n[p].in[KS_IOR].v[0]);
      buf_str(&j, "}");
    }
    buf_str(&j, "]");
    if (nim) {
      buf_fmt(&j, ",\"images\":[%s],\"textures\":[", im.p);
      FOR(i, nim) buf_fmt(&j, "%s{\"source\":%d}", i ? "," : "", i);
      buf_str(&j, "]");
    }
    free(it);
  }
  PAD(b, "\0");
  if (nv) buf_fmt(&j, ",\"bufferViews\":[%s],\"accessors\":[%s]", bv.p, acc.p);
  if (b.n) buf_fmt(&j, ",\"buffers\":[{\"byteLength\":%zu}]", b.n);
  buf_str(&j, "}");
  PAD(j, " ");
#undef PAD
#undef VIEW_
#undef ACC
  h[0] = 0x46546C67, h[1] = 2, h[2] = (uint32_t)(12 + 8 + j.n + (b.n ? 8 + b.n : 0)), h[3] = (uint32_t)j.n, h[4] = 0x4E4F534A;
  buf_add(o, h, 20);
  buf_add(o, j.p, j.n);
  if (b.n) {
    h[0] = (uint32_t)b.n, h[1] = 0x004E4942;
    buf_add(o, h, 8);
    buf_add(o, b.p, b.n);
  }
  free(j.p), free(b.p), free(acc.p), free(bv.p), free(me.p), free(no.p), free(ca.p), free(li.p), free(an.p), free(as.p), free(ac.p), free(im.p), free(node);
}
static void scene_cats(const Scene *s, int selected, cats_scene *q) {        /* meshes with their modifiers, and who carries whom */
  int *to = xalloc(sizeof(int) * (size_t)(s->no + 1)), *im = xalloc(sizeof(int) * (size_t)(s->nim + 1)), n = 0;
  cats_scene_init(q);
  q->up = CATS_UP_Z, q->unit = 1;
  FOR(i, s->nim) im[i] = -1;
  FOR(i, s->nm) {
    float c[4];
    double mt, r, em[3];
    const Img *t = base_img(s, &s->m[i]);
    int32_t k = cats_scene_material(q, s->m[i].name);
    int z = 0;
    if (k < 0) break;
    flat_col(s, &s->m[i], c, &mt, &r, em);
    memcpy(q->material[k].color, c, sizeof c), q->material[k].metallic = (float)mt, q->material[k].roughness = (float)r;
    FOR(j, 3) q->material[k].emission[j] = (float)em[j];
    while (z < s->nim && s->im[z] != t) z++;
    if (!t || z == s->nim) continue;
    if (im[z] < 0) {
      uint8_t *d = t->nfile ? (uint8_t *)malloc(t->nfile) : NULL;
      if (d) memcpy(d, t->file, t->nfile);
      im[z] = cats_scene_picture(q, t->name, t->path, d, d ? t->nfile : 0);
    }
    q->material[k].picture = im[z];
    FOR(j, 3) q->material[k].color[j] = 1;
  }
  FOR(i, s->no) to[i] = wanted_obj(s, &s->o[i], selected) ? n++ : -1;
  FOR(i, s->no) if (to[i] >= 0 && !q->err) {
    const Obj *o = &s->o[i], *p = obj_get((Scene *)s, o->parent);
    const Data *d = data_get(s, o->data);
    const PMesh *m = o->ev;
    int32_t k = cats_scene_mesh(q, d ? d->name : o->name), node;
    Mat w = o->world, v;
    float *nr = pm_shade(m);
    uint32_t *x = xalloc(sizeof *x * (size_t)(m->nc + 1));
    while (p && to[p - s->o] < 0) p = obj_get((Scene *)s, p->parent);
    node = cats_scene_node(q, o->name, p ? to[p - s->o] : -1, k);
    if (k >= 0 && node >= 0) {
      if (p && mat_inv(&p->world, &v)) w = mat_mul(&v, &o->world);
      else q->node[node].parent = -1;
      memcpy(q->node[node].m, w.m, sizeof w.m);
      FOR(j, m->nv) cats_mesh_vertex(q, k, m->v[j].x, m->v[j].y, m->v[j].z);
      cats_mesh_attr(q, k, CATS_NORMAL);
      if (m->uv) cats_mesh_attr(q, k, CATS_UV);
      if (m->col) cats_mesh_attr(q, k, CATS_COLOR);
      FOR(f, m->nf) {
        int a = m->fo[f], cn = FN(m, f), sl = d && m->fm[f] >= 0 && m->fm[f] < d->nmat ? d->mat[m->fm[f]] : 0, mi = -1;
        int64_t b;
        cats_mesh *z = &q->mesh[k];
        FOR(j, s->nm) if (sl && s->m[j].id == sl) mi = j;
        FOR(j, cn) x[j] = (uint32_t)m->c[a + j];
        if ((b = cats_mesh_face(q, k, (uint32_t)cn, x, mi, m->ff[f] & SMOOTH)) < 0) continue;
        z = &q->mesh[k];
        if ((int)(z->nc - (uint32_t)b) != cn) continue;
        memcpy(z->normal + b * 3, nr + a * 3, sizeof(float) * 3 * (size_t)cn);
        if (m->uv) FOR(j, cn) z->uv[(b + j) * 2] = (float)m->uv[a + j].x, z->uv[(b + j) * 2 + 1] = (float)m->uv[a + j].y;
        if (m->col) memcpy(z->color + b * 4, m->col + a * 4, sizeof(float) * 4 * (size_t)cn);
      }
    }
    free(nr), free(x);
  }
  free(to), free(im);
}
static int gltf_text(Buf *o, const Buf *glb) {               /* the same scene as one text file, the numbers in base64 */
  static const char d64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", key[] = ",\"buffers\":[{";
  const unsigned char *g = (const unsigned char *)glb->p, *b;
  uint32_t jn = cats__u32(g + 12), bn = glb->n >= 28 + (size_t)jn ? cats__u32(g + 20 + jn) : 0;
  const char *j = glb->p + 20, *at = NULL;
  for (const char *p = j; p + sizeof key < j + jn; p++) if (!memcmp(p, key, sizeof key - 1)) at = p + sizeof key - 1;       /* the last one: names cannot hold a bare quote */
  if (!at || !bn) return buf_add(o, j, jn), 1;
  buf_add(o, j, (size_t)(at - j));
  buf_str(o, "\"uri\":\"data:application/octet-stream;base64,");
  b = g + 28 + jn;
  for (uint32_t i = 0; i < bn; i += 3) {
    uint32_t v = (uint32_t)b[i] << 16 | (i + 1 < bn ? (uint32_t)b[i + 1] << 8 : 0) | (i + 2 < bn ? b[i + 2] : 0u);
    char t[4] = { d64[v >> 18], d64[v >> 12 & 63], i + 1 < bn ? d64[v >> 6 & 63] : '=', i + 2 < bn ? d64[v & 63] : '=' };
    buf_add(o, t, 4);
  }
  buf_str(o, "\",");
  buf_add(o, at, jn - (size_t)(at - j));
  return 1;
}
int scene_export(Scene *s, const char *path, int selected, char *err, size_t cap) {
  Buf o = {0};
  char e[16] = "";
  int ok, any = 0;
  if (cap) *err = 0;
  FOR(i, 15) if (!(e[i] = (char)tolower((unsigned char)path_ext(path)[i]))) break;
  scene_update(s);
  FOR(i, s->no) any |= wanted_obj(s, &s->o[i], selected);
  if (!strcmp(e, "b3d")) return scene_save(s, path, err, cap);
  if (!any) NO(_("There is nothing to export"));
  if (!strcmp(e, "glb")) glb_make(&o, s, selected);
  else if (!strcmp(e, "gltf")) {
    Buf g = {0};
    glb_make(&g, s, selected);
    gltf_text(&o, &g);
    free(g.p);
  }
  else if (mesh_format(path, 1) >= 0) {
    cats_scene q;
    scene_cats(s, selected, &q);
    if (!strcmp(e, "obj")) cats_scene_convert(&q, CATS_UP_Y, 1);             /* Y up, as others expect */
    ok = !q.err && mesh_save(path, &q, err, cap);
    if (q.err) snprintf(err, cap, _("Out of memory"));
    cats_scene_free(&q);
    return ok;
  }
  else NO(_("This format cannot be written: .%s (glb gltf obj stl ply off 3mf fbx dae blend b3d)"), e);
  ok = file_write(path, o.p, o.n);
  free(o.p);
  if (!ok) NO(_("Cannot write: %s"), path);
  return 1;
}

/* ── tracing rays ──────────────────────────────────────────────────── */
#ifdef __SSE2__
#include <emmintrin.h>
#endif
typedef struct { float p[3], a[3], b[3]; int id; } RT;       /* a corner and two sides */
typedef struct { float lo[3]; int at; float hi[3]; int n; } BN;             /* n > 0: triangles from at; else children at, at + 1 */
typedef struct { float lo[3][4], hi[3][4]; int at[4], n[4]; } B4;            /* four children side by side; n: -1 nothing, 0 inside, else triangles */
typedef struct { RT *t; BN *n; B4 *q; int nt, nq, deep2, lit, litq; atomic_int nn; unsigned char *op, *skip; } BV;       /* op: triangles that stop all light; skip: that are not there for a ray, see skips(); lit, litq: where rays that are not from the camera begin */
typedef struct { float lo[3], hi[3], c[3]; int i; } Bx;
static void bv_split(BV *b, Bx *x, int node, int at, int n, int deep);
typedef struct { BV *b; Bx *x; int node, at, n, deep; } BJ;
static void *bv_job(void *p) {
  BJ *j = p;
  bv_split(j->b, j->x, j->node, j->at, j->n, j->deep);
  return NULL;
}
#define FMIN(a, b) ((a) < (b) ? (a) : (b))                  /* fminf() is a call into the library: a third of the time went there */
#define FMAX(a, b) ((a) > (b) ? (a) : (b))
static void bv_split(BV *b, Bx *x, int node, int at, int n, int deep) {
  float lo[3], hi[3], cl[3], ch[3];
  int ax = 0, best = -1, m;
  float bc = 1e30f;
  FOR(k, 3) lo[k] = cl[k] = 1e30f, hi[k] = ch[k] = -1e30f;
  FOR(i, n) FOR(k, 3) {
    lo[k] = FMIN(lo[k], x[at + i].lo[k]), hi[k] = FMAX(hi[k], x[at + i].hi[k]);
    cl[k] = FMIN(cl[k], x[at + i].c[k]), ch[k] = FMAX(ch[k], x[at + i].c[k]);
  }
  memcpy(b->n[node].lo, lo, 12), memcpy(b->n[node].hi, hi, 12);
  b->n[node].at = at, b->n[node].n = n;
  if (n <= 2 || deep > 60) return;
#define AREA_(l, h) (((h)[0] - (l)[0]) * ((h)[1] - (l)[1]) + ((h)[1] - (l)[1]) * ((h)[2] - (l)[2]) + ((h)[2] - (l)[2]) * ((h)[0] - (l)[0]))
  FOR(k, 3) if (ch[k] > cl[k]) {                             /* sixteen bins, and the cheapest cut between them */
    float bl[16][3], bh[16][3], r[16], l2[3], h2[3], sc = 16 / (ch[k] - cl[k]);
    int bn[16] = {0}, c = 0;
    FOR(q, 16) FOR(z, 3) bl[q][z] = 1e30f, bh[q][z] = -1e30f;
    FOR(i, n) {
      const Bx *e = &x[at + i];
      int q = MIN((int)((e->c[k] - cl[k]) * sc), 15);
      bn[q]++;
      FOR(z, 3) bl[q][z] = FMIN(bl[q][z], e->lo[z]), bh[q][z] = FMAX(bh[q][z], e->hi[z]);
    }
    FOR(z, 3) l2[z] = 1e30f, h2[z] = -1e30f;
    for (int q = 15; q > 0; q--) {
      c += bn[q];
      FOR(z, 3) l2[z] = FMIN(l2[z], bl[q][z]), h2[z] = FMAX(h2[z], bh[q][z]);
      r[q] = c ? AREA_(l2, h2) * (float)c : 0;
    }
    c = 0;
    FOR(z, 3) l2[z] = 1e30f, h2[z] = -1e30f;
    FOR(q, 15) {
      float v;
      c += bn[q];
      FOR(z, 3) l2[z] = FMIN(l2[z], bl[q][z]), h2[z] = FMAX(h2[z], bh[q][z]);
      if (!c || c == n) continue;
      v = AREA_(l2, h2) * (float)c + r[q + 1];
      if (v < bc) bc = v, best = q, ax = k;
    }
  }
  if (best < 0) m = n / 2;
  else {
    int i = at, j = at + n - 1;
    float sc = 16 / (ch[ax] - cl[ax]);
    if (n <= 4 && bc >= AREA_(lo, hi) * (float)n) return;
    while (i <= j) if (MIN((int)((x[i].c[ax] - cl[ax]) * sc), 15) <= best) i++;
      else {
        Bx t = x[i];
        x[i] = x[j], x[j--] = t;
      }
    m = i - at;
    if (!m || m == n) m = n / 2;
  }
#undef AREA_
  {
    int c = atomic_fetch_add(&b->nn, 2);
    b->n[node].at = c, b->n[node].n = 0;
#ifndef __EMSCRIPTEN__
    if (deep < 5 && MIN(m, n - m) > 4000) {
      BJ j = { b, x, c, at, m, deep + 1 };
      pthread_t t;
      if (!pthread_create(&t, NULL, bv_job, &j)) {
        bv_split(b, x, c + 1, at + m, n - m, deep + 1);
        pthread_join(t, NULL);
        return;
      }
    }
#endif
    bv_split(b, x, c, at, m, deep + 1);
    bv_split(b, x, c + 1, at + m, n - m, deep + 1);
  }
}
static int bv_four(BV *b, int node, int deep) {              /* children and grandchildren become one */
  int c[4], n = 1, me = b->nq++;
  c[0] = node;
  while (n < 4) {                                            /* the largest is opened first */
    int big = -1;
    float s = -1;
    FOR(i, n) if (!b->n[c[i]].n) {
      const BN *q = &b->n[c[i]];
      float d[3] = { q->hi[0] - q->lo[0], q->hi[1] - q->lo[1], q->hi[2] - q->lo[2] }, a = d[0] * d[1] + d[1] * d[2] + d[2] * d[0];
      if (a > s) s = a, big = i;
    }
    if (big < 0) break;
    c[n++] = b->n[c[big]].at + 1, c[big] = b->n[c[big]].at;
  }
  FOR(i, 4) {
    const BN *q = i < n ? &b->n[c[i]] : NULL;
    int at = q ? q->n ? q->at : bv_four(b, c[i], deep + 1) : 0;
    B4 *o = &b->q[me];
    FOR(k, 3) o->lo[k][i] = q ? q->lo[k] : 1e30f, o->hi[k][i] = q ? q->hi[k] : -1e30f;
    o->at[i] = at, o->n[i] = q ? q->n : -1;
  }
  return me;
}
static int bv_deep(const BV *b, int i) {
  int x, y;
  if (b->n[i].n) return 1;
  x = bv_deep(b, b->n[i].at), y = bv_deep(b, b->n[i].at + 1);
  return 1 + MAX(x, y);
}
static void bv_make(BV *b) {
  Bx *x = xalloc(sizeof *x * (size_t)(b->nt + 1));
  RT *t = xalloc(sizeof *t * (size_t)(b->nt + 1));
  b->n = xalloc(sizeof(BN) * (size_t)(2 * b->nt + 2));
  FOR(i, b->nt) {
    RT *q = &b->t[i];
    FOR(k, 3) if (!isfinite(q->p[k] + q->a[k] + q->b[k])) q->p[k] = q->a[k] = q->b[k] = 0;      /* a broken place must not break the tree */
    FOR(k, 3) {
      float p = q->p[k], a = p + q->a[k], c = p + q->b[k];
      x[i].lo[k] = FMIN(p, FMIN(a, c)), x[i].hi[k] = FMAX(p, FMAX(a, c));
      x[i].c[k] = (x[i].lo[k] + x[i].hi[k]) / 2;
      x[i].lo[k] -= fabsf(x[i].lo[k]) * 2e-7f, x[i].hi[k] += fabsf(x[i].hi[k]) * 2e-7f;
    }
    x[i].i = i;
  }
  atomic_store(&b->nn, 1);
  if (b->skip) {                                             /* outlines go into a branch of their own: only rays of the camera look into it */
    int i = 0, j = b->nt - 1;
    while (i <= j) if ((b->skip[x[i].i] & 0xEE) != 0xEE) i++;
      else {
        Bx t = x[i];
        x[i] = x[j], x[j--] = t;
      }
    if (i && i < b->nt) {
      BN *n = b->n;
      atomic_store(&b->nn, 3), n[0].at = 1, n[0].n = 0, b->lit = 1;
#ifndef __EMSCRIPTEN__
      {
        BJ j2 = { b, x, 2, i, b->nt - i, 1 };
        pthread_t t2;
        int ok = !pthread_create(&t2, NULL, bv_job, &j2);
        bv_split(b, x, 1, 0, i, 1);
        if (ok) pthread_join(t2, NULL);
        else bv_job(&j2);
      }
#else
      bv_split(b, x, 1, 0, i, 1), bv_split(b, x, 2, i, b->nt - i, 1);
#endif
      FOR(k, 3) n[0].lo[k] = FMIN(n[1].lo[k], n[2].lo[k]), n[0].hi[k] = FMAX(n[1].hi[k], n[2].hi[k]);
    }
  }
  if (b->nt && !b->lit) bv_split(b, x, 0, 0, b->nt, 0);
  b->q = xalloc(sizeof(B4) * (size_t)(b->nn * (b->lit ? 2 : 1) + 2));
  if (b->nt) bv_four(b, 0, 0), b->deep2 = bv_deep(b, 0);
  if (b->lit) b->litq = bv_four(b, 1, 0);
  FOR(i, b->nt) t[i] = b->t[x[i].i];
  if (b->skip) {
    unsigned char *k = xalloc((size_t)b->nt + 1);
    FOR(i, b->nt) k[i] = b->skip[x[i].i];
    free(b->skip), b->skip = k;
  }
  free(b->t), free(x);
  b->t = t;
}
static int bv_hit(const BV *b, V3 o, V3 d, double tmin, double *tmax, double *u, double *v, int any, int ray) {        /* the index of the nearest triangle, or -1; any: of one that stops light, if there is one; ray: its kind, or -1 */
  float O[3] = { (float)o.x, (float)o.y, (float)o.z }, I[3], D[3] = { (float)d.x, (float)d.y, (float)d.z }, best = (float) * tmax;
  struct { int at, n; float t; } st[128];
  int sp = 0, hit = -1, cur = ray > 0 ? b->litq : 0, neg[3];
  if (!b->nt) return -1;
  FOR(k, 3) I[k] = 1 / (fabsf(D[k]) < 1e-20f ? 1e-20f : D[k]), neg[k] = I[k] < 0;
  for (;;) {
    const B4 *q = &b->q[cur];
    float tn[4];
    int in[4], m = 0, go = -1;
#ifdef __SSE2__
    __m128 a = _mm_setzero_ps(), z = _mm_set1_ps(best);
    FOR(k, 3) {                                              /* neg: which side comes first */
      __m128 ok = _mm_set1_ps(O[k]), ik = _mm_set1_ps(I[k]);
      a = _mm_max_ps(_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(neg[k] ? q->hi[k] : q->lo[k]), ok), ik), a);
      z = _mm_min_ps(_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(neg[k] ? q->lo[k] : q->hi[k]), ok), ik), z);
    }
    _mm_storeu_ps(tn, a);
    m = _mm_movemask_ps(_mm_cmple_ps(a, _mm_mul_ps(z, _mm_set1_ps(1.0000005f))));
#else
    float z[4];
    FOR(i, 4) tn[i] = 0, z[i] = best;
    FOR(k, 3) {
      const float *e = neg[k] ? q->hi[k] : q->lo[k], *g = neg[k] ? q->lo[k] : q->hi[k];
      FOR(i, 4) {
        float t0 = (e[i] - O[k]) * I[k], t1 = (g[i] - O[k]) * I[k];
        tn[i] = t0 > tn[i] ? t0 : tn[i], z[i] = t1 < z[i] ? t1 : z[i];
      }
    }
    FOR(i, 4) m |= (tn[i] <= z[i] * 1.0000005f) << i;
#endif
    {
      int n = 0;
      FOR(i, 4) if (m >> i & 1 && q->n[i] >= 0) {            /* the near ones first */
        int j = n++;
        while (j > 0 && tn[in[j - 1]] < tn[i]) in[j] = in[j - 1], j--;
        in[j] = i;
      }
      FOR(i, n) if (sp < 128) st[sp].at = q->at[in[i]], st[sp].n = q->n[in[i]], st[sp++].t = tn[in[i]];
    }
    while (sp && go < 0) {
      int at, n;
      sp--;
      if (st[sp].t > best) continue;
      at = st[sp].at, n = st[sp].n;
      if (!n) go = at;
      else FOR(i, n) {
        const RT *t = &b->t[at + i];
        float px = D[1] * t->b[2] - D[2] * t->b[1], py = D[2] * t->b[0] - D[0] * t->b[2], pz = D[0] * t->b[1] - D[1] * t->b[0], det = t->a[0] * px + t->a[1] * py + t->a[2] * pz, inv, sx, sy, sz, uu, qx, qy, qz, vv, tt;
        if (det == 0 || (ray >= 0 && b->skip && b->skip[at + i] >> ((det < 0 ? 4 : 0) + ray) & 1)) continue;
        inv = 1 / det;
        sx = O[0] - t->p[0], sy = O[1] - t->p[1], sz = O[2] - t->p[2];
        uu = (sx * px + sy * py + sz * pz) * inv;
        if (!(uu >= 0 && uu <= 1)) continue;
        qx = sy * t->a[2] - sz * t->a[1], qy = sz * t->a[0] - sx * t->a[2], qz = sx * t->a[1] - sy * t->a[0];
        vv = (D[0] * qx + D[1] * qy + D[2] * qz) * inv;
        if (!(vv >= 0 && uu + vv <= 1.000001f)) continue;
        tt = (t->b[0] * qx + t->b[1] * qy + t->b[2] * qz) * inv;
        if (tt > (float)tmin && tt < best) {
          best = tt, hit = at + i, *u = uu, *v = vv;
          if (any && b->op[hit]) return *tmax = best, hit;
        }
      }
    }
    if (go < 0) break;
    cur = go;
  }
  if (hit >= 0) *tmax = best;
  return hit;
}

/* ── evaluating shader nodes ───────────────────────────────────────── */
typedef struct { unsigned at; int out; float v[4]; } Memo;
typedef struct { const Node *key; float *t; V3 sun; double isun[3]; } SkyT;
typedef struct {
  const Scene *s;
  const Mtl *m;
  const Obj *o;
  const Mat *inv;                                            /* of the object, and one by its size */
  V3 span;
  V3 P, N, Ng, I, T, L, G;                                   /* place, normals, to the eye, tangent, local place, generated */
  V2 uv;
  float col[4];
  double hand;                                               /* of the texture coordinates */
  int back, ray, isl;                                        /* ray: 0 camera, 1 shadow, 2 diffuse, 3 glossy */
  const SkyT *sky;
  Memo *memo;
  unsigned at, next;
  int deep;
} Cx;
static void nd(Cx *c, int k, int out, float o[4]);
static void in4(Cx *c, const Node *n, int i, float o[4]) {
  if (n->in[i].from >= 0) nd(c, n->in[i].from, n->in[i].out, o);
  else memcpy(o, n->in[i].v, 16);
}
static int is_vec(int t, int out) {
  return t == N_MAPPING || t == N_COORD || t == N_COMBXYZ || t == N_VMATH || t == N_GEOMETRY || t == N_BUMP || t == N_NORMALMAP || t == N_UVMAP || (t == N_VORONOI && out == 2);
}
static double in1(Cx *c, const Node *n, int i) {
  float o[4];
  const Sock *s = &n->in[i];
  if (s->from < 0) return s->v[0];
  nd(c, s->from, s->out, o);
  return is_vec(c->m->n[s->from].type, s->out) ? (o[0] + o[1] + o[2]) / 3 : .2126 * o[0] + .7152 * o[1] + .0722 * o[2];
}
static V3 inv3(Cx *c, const Node *n, int i, V3 def) {        /* a vector; what is not connected stands for def */
  float o[4];
  if (n->in[i].from < 0) return def;
  nd(c, n->in[i].from, n->in[i].out, o);
  return v3(o[0], o[1], o[2]);
}
static void hsv_rgb(const double h[3], double o[3]) {
  double H = (h[0] - floor(h[0])) * 6, S = CLAMP(h[1], 0, 1), V = h[2], f = H - floor(H), p = V * (1 - S), q = V * (1 - S * f), t = V * (1 - S * (1 - f));
  int i = (int)H % 6;
  o[0] = i == 0 || i == 5 ? V : i == 1 ? q : i == 4 ? t : p, o[1] = i == 1 || i == 2 ? V : i == 0 ? t : i == 3 ? q : p, o[2] = i == 3 || i == 4 ? V : i == 2 ? t : i == 5 ? q : p;
}
static void rgb_hsv(const double c[3], double o[3]) {
  double a = fmax(c[0], fmax(c[1], c[2])), b = fmin(c[0], fmin(c[1], c[2])), d = a - b;
  o[2] = a, o[1] = a > 0 ? d / a : 0;
  o[0] = d <= 0 ? 0 : a == c[0] ? (c[1] - c[2]) / d / 6 : a == c[1] ? (2 + (c[2] - c[0]) / d) / 6 : (4 + (c[0] - c[1]) / d) / 6;
  if (o[0] < 0) o[0] += 1;
}
static void blend_(int t, double f, const float *a, const float *b, float *o) {
  double r[3], x[3], y[3];
  FOR(i, 3) {
    double A = a[i], B = b[i], v = B;
    switch (t) {
    case 1: v = fmin(A, B); break;
    case 2: v = A * B; break;
    case 3: v = B <= 0 ? 0 : CLAMP(1 - (1 - A) / B, 0, 1); break;
    case 4: v = fmax(A, B); break;
    case 5: v = 1 - (1 - A) * (1 - B); break;
    case 6: v = A <= 0 ? 0 : B >= 1 ? 1 : fmin(A / (1 - B), 1); break;
    case 7: v = A + B; break;
    case 8: v = A < .5 ? 2 * A * B : 1 - 2 * (1 - A) * (1 - B); break;
    case 9: v = (1 - A) * B * A + A * (1 - (1 - A) * (1 - B)); break;
    case 10: v = A + 2 * B - 1; break;
    case 11: v = fabs(A - B); break;
    case 12: v = A + B - 2 * A * B; break;
    case 13: v = A - B; break;
    case 14: v = B != 0 ? A / B : 0; break;
    }
    r[i] = v, x[i] = A, y[i] = B;
  }
  if (t >= 15) {
    double p[3], q[3];
    rgb_hsv(x, p), rgb_hsv(y, q);
    if (t == 15 || t == 17) p[0] = q[0];
    if (t == 16 || t == 17) p[1] = q[1];
    if (t == 18) p[2] = q[2];
    if (t == 15 && q[1] <= 0) p[0] = p[0];
    hsv_rgb(p, r);
  }
  FOR(i, 3) o[i] = (float)(a[i] + (r[i] - a[i]) * f);
  o[3] = a[3];
}
static void img_px(const Img *m, int x, int y, int ext, float o[4]) {
  if (ext == 2 && (x < 0 || y < 0 || x >= m->w || y >= m->h)) {
    memset(o, 0, 16);
    return;
  }
  if (ext == 1) x = CLAMP(x, 0, m->w - 1), y = CLAMP(y, 0, m->h - 1);
  else if (ext == 3) {
    x = ((x % (2 * m->w)) + 2 * m->w) % (2 * m->w), y = ((y % (2 * m->h)) + 2 * m->h) % (2 * m->h);
    if (x >= m->w) x = 2 * m->w - 1 - x;
    if (y >= m->h) y = 2 * m->h - 1 - y;
  }
  else x = ((x % m->w) + m->w) % m->w, y = ((y % m->h) + m->h) % m->h;
  memcpy(o, m->px + ((size_t)y * (size_t)m->w + (size_t)x) * 4, 16);
}
static void img_at(const Img *m, double u, double v, int ip, int ext, float o[4]) {
  double x = CLAMP(u, -1e6, 1e6) * m->w - .5, y = (1 - CLAMP(v, -1e6, 1e6)) * m->h - .5;
  int a = (int)floor(x), b = (int)floor(y);
  float q[4][4], f = (float)(x - a), g = (float)(y - b);
  if (ip == 1) {
    img_px(m, (int)floor(x + .5), (int)floor(y + .5), ext, o);
    return;
  }
  FOR(i, 4) img_px(m, a + (i & 1), b + (i >> 1), ext, q[i]);
  FOR(k, 4) o[k] = (q[0][k] * (1 - f) + q[1][k] * f) * (1 - g) + (q[2][k] * (1 - f) + q[3][k] * f) * g;
}
static void ramp_at(const Node *n, double f, float o[4]) {
  int ip = (int)n->v[0], i = 0;
  double u;
  if (n->nramp < 1) {
    FOR(k, 4) o[k] = (float)f;
    return;
  }
  while (i < n->nramp && n->ramp[i][0] <= f) i++;
  if (!i || i == n->nramp || ip == 2) {
    memcpy(o, &n->ramp[MAX(i - 1, 0)][1], 16);
    return;
  }
  u = (f - n->ramp[i - 1][0]) / fmax(n->ramp[i][0] - n->ramp[i - 1][0], 1e-9);
  if (ip == 1 || ip > 2) u = u * u * (3 - 2 * u);
  FOR(k, 4) o[k] = (float)(n->ramp[i - 1][k + 1] + (n->ramp[i][k + 1] - n->ramp[i - 1][k + 1]) * u);
}
static double math_(int op, double a, double b, double c) {
  switch (op) {
  case 0: return a + b;
  case 1: return a - b;
  case 2: return a * b;
  case 3: return b != 0 ? a / b : 0;
  case 4: return a * b + c;
  case 5: return pow(a, b);
  case 6: return a > 0 && b > 0 && b != 1 ? log(a) / log(b) : 0;
  case 7: return a > 0 ? sqrt(a) : 0;
  case 8: return a > 0 ? 1 / sqrt(a) : 0;
  case 9: return fabs(a);
  case 10: return exp(a);
  case 11: return fmin(a, b);
  case 12: return fmax(a, b);
  case 13: return a < b;
  case 14: return a > b;
  case 15: return (a > 0) - (a < 0);
  case 16: return fabs(a - b) <= fmax(c, 1e-5);
  case 17: case 18: {
    double s = op == 18 ? -1 : 1, h;
    a *= s, b *= s;
    if (c <= 0) return s * fmin(a, b);
    h = fmax(c - fabs(a - b), 0) / c;
    return s * (fmin(a, b) - h * h * h * c / 6);
  }
  case 19: return floor(a + .5);
  case 20: return floor(a);
  case 21: return ceil(a);
  case 22: return trunc(a);
  case 23: return a - floor(a);
  case 24: return b != 0 ? fmod(a, b) : 0;
  case 25: return b != c ? a - (b - c) * floor((a - c) / (b - c)) : c;
  case 26: return b != 0 ? floor(a / b) * b : 0;
  case 27: return b != 0 ? fabs(a / (2 * b) - floor(a / (2 * b)) - .5) * -2 * fabs(b) + fabs(b) : 0;
  case 28: return sin(a);
  case 29: return cos(a);
  case 30: return tan(a);
  case 31: return asin(CLAMP(a, -1, 1));
  case 32: return acos(CLAMP(a, -1, 1));
  case 33: return atan(a);
  case 34: return atan2(a, b);
  case 35: return sinh(a);
  case 36: return cosh(a);
  case 37: return tanh(a);
  case 38: return a * DEG;
  default: return a / DEG;
  }
}
static void blackbody(double t, float o[4]) {                /* the usual fit, made linear and as bright as white */
  double T = CLAMP(t, 800, 20000) / 100, r, g, b, y;
  r = T <= 66 ? 1 : 1.292936 * pow(T - 60, -.1332047592);
  g = T <= 66 ? .3900815788 * log(T) - .6318414438 : 1.129890861 * pow(T - 60, -.0755148492);
  b = T >= 66 ? 1 : T <= 19 ? 0 : .5432067891 * log(T - 10) - 1.19625408914;
  o[0] = to_lin((float)CLAMP(r, 0, 1)), o[1] = to_lin((float)CLAMP(g, 0, 1)), o[2] = to_lin((float)CLAMP(b, 0, 1)), o[3] = 1;
  y = .2126 * o[0] + .7152 * o[1] + .0722 * o[2];
  FOR(k, 3) o[k] = (float)(o[k] / fmax(y, 1e-3));
}
#define SKYW 128
#define SKYH 96
static void sky_ray(V3 d, V3 sun, double o[3]) {             /* light scattered once in the air, and a little more for the rest */
  static const double br[3] = { 5.8e-6, 13.5e-6, 33.1e-6 }, bo[3] = { .65e-6, 1.88e-6, .085e-6 };
  const double R = 6360e3, H = 6420e3, bm = 4e-6, g = .76;
  double y0 = R + 200, B, C, L, ds, mu = vdot(d, sun), pr, pm, or_ = 0, om = 0, oo = 0;
  o[0] = o[1] = o[2] = 0;
  B = y0 * d.z, C = y0 * y0 - H * H;
  L = -B + sqrt(fmax(B * B - C, 0));
  C = y0 * y0 - R * R;
  if (B < 0 && B * B - C > 0) L = -B - sqrt(B * B - C);
  ds = L / 24;
  pr = 3 / (16 * M_PI) * (1 + mu * mu), pm = 3 / (8 * M_PI) * (1 - g * g) * (1 + mu * mu) / ((2 + g * g) * pow(1 + g * g - 2 * g * mu, 1.5));
  FOR(i, 24) {
    V3 p = vadd(v3(0, 0, y0), vmul(d, (i + .5) * ds));
    double r = vlen(p), h = r - R, hr = exp(-h / 8000) * ds, hm = exp(-h / 1200) * ds, ho = fmax(1 - fabs(h - 25000) / 15000, 0) * ds, b, l, dl, tr = 0, tm = 0, to = 0;
    int dark = 0;
    or_ += hr, om += hm, oo += ho;
    b = vdot(p, sun), l = -b + sqrt(fmax(b * b - r * r + H * H, 0)), dl = l / 8;
    if (b < 0 && b * b - r * r + R * R > 0) dark = 1;
    if (dark) continue;
    FOR(k, 8) {
      double z = vlen(vmad(p, sun, (k + .5) * dl)) - R;
      tr += exp(-z / 8000) * dl, tm += exp(-z / 1200) * dl, to += fmax(1 - fabs(z - 25000) / 15000, 0) * dl;
    }
    FOR(k, 3) o[k] += exp(-(br[k] * (or_ + tr) + bm * 1.1 * (om + tm) + bo[k] * (oo + to))) * (br[k] * hr * (pr + .03) + bm * hm * (pm + .01));
  }
  FOR(k, 3) o[k] *= 100;
}
static void sky_make(SkyT *t, const Node *n) {
  double el = n->v[1], az = n->v[2], b[3];
  t->key = n;
  t->sun = v3(sin(az) * cos(el), cos(az) * cos(el), sin(el));
  t->t = xalloc(sizeof(float) * 3 * SKYW * SKYH);
  FOR(y, SKYH) FOR(x, SKYW) {
    double v = (double)y / (SKYH - 1), e = v * v * M_PI / 2, a = M_PI * x / (SKYW - 1);      /* finer towards the horizon; the angle from the sun */
    sky_ray(v3(sin(az + a) * cos(e), cos(az + a) * cos(e), sin(e) + 1e-4), t->sun, b);
    FOR(k, 3) t->t[(y * SKYW + x) * 3 + k] = (float)b[k];
  }
  {                                                          /* what is left of the sun itself */
    static const double br[3] = { 5.8e-6, 13.5e-6, 33.1e-6 }, bo[3] = { .65e-6, 1.88e-6, .085e-6 };
    double R = 6360e3, y0 = R + 200, B = y0 * t->sun.z, L = -B + sqrt(B * B - y0 * y0 + 6420e3 * 6420e3), dl = L / 64, tr = 0, tm = 0, to = 0;
    FOR(k, 64) {
      double z = vlen(vadd(v3(0, 0, y0), vmul(t->sun, (k + .5) * dl))) - R;
      tr += exp(-fmax(z, 0) / 8000) * dl, tm += exp(-fmax(z, 0) / 1200) * dl, to += fmax(1 - fabs(z - 25000) / 15000, 0) * dl;
    }
    FOR(k, 3) t->isun[k] = el < -.01 ? 0 : 100 * n->v[3] * exp(-(br[k] * tr + 4.4e-6 * tm + bo[k] * to));
  }
}
static void sky_at(const SkyT *t, V3 d, float o[4]) {
  double az = atan2(t->sun.x, t->sun.y), a = fabs(atan2(d.x, d.y) - az), v = sqrt(asin(CLAMP(d.z, 0, 1)) / (M_PI / 2)) * (SKYH - 1), u, f, g, dim = d.z < 0 ? exp(d.z * 20) : 1;
  int x, y;
  if (a > M_PI) a = 2 * M_PI - a;
  u = a / M_PI * (SKYW - 1);
  x = CLAMP((int)u, 0, SKYW - 2), y = CLAMP((int)v, 0, SKYH - 2);
  f = u - x, g = v - y;
  FOR(k, 3) {
    const float *p = t->t + (y * SKYW + x) * 3 + k;
    o[k] = (float)(((p[0] * (1 - f) + p[3] * f) * (1 - g) + (p[SKYW * 3] * (1 - f) + p[SKYW * 3 + 3] * f) * g) * dim);
  }
  o[3] = 1;
}
static double fresnel(double ci, double eta) {               /* eta: inside over outside, seen from the side of the ray */
  double c = fabs(ci), g = eta * eta - 1 + c * c, a;
  if (g <= 0) return 1;
  g = sqrt(g);
  a = (g - c) / (g + c);
  return .5 * a * a * (1 + sq_((c * (g + c) - 1) / (c * (g - c) + 1)));
}
static V3 toward(const Cx *c, V3 n) {                        /* a changed normal must still face the eye */
  double d;
  n = vnorm(n);
  d = vdot(n, c->I);
  if (d < .02) n = vnorm(vmad(n, c->I, .02 - d));
  return n;
}
static void nd(Cx *c, int k, int out, float o[4]) {
  const Node *n = &c->m->n[k];
  Memo *mm = c->memo ? &c->memo[k] : NULL;
  double f, g;
  V3 v;
  float a[4], b[4];
  if (mm && mm->at == c->at && mm->out == out) {
    memcpy(o, mm->v, 16);
    return;
  }
  if (c->deep > 60) {
    memset(o, 0, 16);
    return;
  }
  c->deep++;
#define F_(q_) do { double f_ = (q_); o[0] = o[1] = o[2] = (float)f_, o[3] = 1; } while (0)
#define V_(q_) do { V3 v_ = (q_); o[0] = (float)v_.x, o[1] = (float)v_.y, o[2] = (float)v_.z, o[3] = 1; } while (0)
  switch (n->type) {
  case N_IMAGE: {
    const Img *m = img_get(c->s, n->img);
    v = inv3(c, n, 0, v3(c->uv.x, c->uv.y, 0));
    if (!m || !m->px) {
      o[0] = o[2] = n->img ? 1 : 0, o[1] = 0, o[3] = 1;
      break;
    }
    if (n->v[2] == 1) {                                      /* from three sides */
      V3 l = vnorm(c->N), q = v3(fabs(l.x), fabs(l.y), fabs(l.z));
      if (n->in[0].from < 0) v = c->G;
      if (q.x > q.y && q.x > q.z) v = v3(l.x > 0 ? v.y : -v.y, v.z, 0);
      else if (q.y > q.z) v = v3(l.y > 0 ? -v.x : v.x, v.z, 0);
    }
    else if (n->v[2] >= 2) {
      V3 q = n->in[0].from < 0 ? c->G : v;
      q = vsub(q, v3(.5, .5, .5));
      v = v3(atan2(q.x, -q.y) / (2 * M_PI) + .5, n->v[2] == 2 ? asin(CLAMP(q.z / fmax(vlen(q), 1e-9), -1, 1)) / M_PI + .5 : q.z + .5, 0);
    }
    img_at(m, v.x, v.y, (int)n->v[0], (int)n->v[1], o);
    if (n->v[3]) FOR(i, 3) o[i] = to_srgb(o[i]);
    if (out == 1) F_(o[3]);
    break;
  }
  case N_ENV: {
    const Img *m = img_get(c->s, n->img);
    v = vnorm(inv3(c, n, 0, c->P));
    if (!m || !m->px) {
      F_(0);
      break;
    }
    img_at(m, -atan2(v.y, v.x) / (2 * M_PI) + .5, asin(CLAMP(v.z, -1, 1)) / M_PI + .5, 0, 0, o);
    break;
  }
  case N_SKY:
    F_(0);
    if (c->sky && c->sky->key == n) sky_at(c->sky, vnorm(inv3(c, n, 0, c->P)), o);
    else o[0] = .3f, o[1] = .5f, o[2] = 1;
    break;
  case N_NOISE: {
    double ds = in1(c, n, 6), de = in1(c, n, 3), ro = in1(c, n, 4), la = in1(c, n, 5);
    int di = (int)n->v[0], no = (int)n->v[1];
    v = inv3(c, n, 0, c->G);
    if (di == 0) v = v3(in1(c, n, 1), 0, 0);
    if (di == 1) v.z = 0;
    v = vmul(v, in1(c, n, 2));
    if (di == 3) v = vadd(v, vmul(v3(1, 1.31, .73), in1(c, n, 1)));
    if (ds != 0) v = vadd(v, vmul(v3(perlin(vadd(v, v3(13.5, 13.5, 13.5))), perlin(v), perlin(vsub(v, v3(13.5, 13.5, 13.5)))), ds));
    if (n->v[2] == 3) {
      double am = 1, s = 0, q = 0;
      V3 p = v;
      FOR(i, (int)CLAMP(de, 0, 15) + 1) s += am * pow(1 - fabs(perlin(p)), 2), q += am, am *= ro, p = vmul(p, la);
      f = s / q;
    }
    else f = fbm(v, de, ro, la, no);
    if (out == 0) F_(f);
    else o[0] = (float)f, o[1] = (float)fbm(vadd(v, v3(33.7, 11.1, 7.9)), de, ro, la, no), o[2] = (float)fbm(vadd(v, v3(-17.3, 41.9, 23.3)), de, ro, la, no), o[3] = 1;
    break;
  }
  case N_VORONOI: {
    uint32_t id = 0;
    V3 cell;
    v = inv3(c, n, 0, c->G);
    if (n->v[2] < 2) v.z = 0;
    v = vmul(v, in1(c, n, 2));
    if (n->v[2] == 3) v = vadd(v, vmul(v3(1, 1.31, .73), in1(c, n, 1)));
    f = voronoi(v, (int)n->v[0], (int)n->v[1], CLAMP(in1(c, n, 5), 0, 1), &cell, &id);
    if (out == 0) F_(f);
    else if (out == 1) o[0] = (float)(id >> 24) / 255, o[1] = (float)(id >> 12 & 255) / 255, o[2] = (float)(id & 255) / 255, o[3] = 1;
    else V_(vmul(cell, 1 / fmax(in1(c, n, 2), 1e-9)));
    break;
  }
  case N_WAVE: {
    double ds = in1(c, n, 2), q;
    int d;
    v = vmul(inv3(c, n, 0, c->G), in1(c, n, 1));
    if (n->v[0] == 0) d = (int)n->v[1], q = d < 3 ? comp(v, d) * 20 : (v.x + v.y + v.z) * 10;
    else {
      d = (int)n->v[2];
      if (d < 3) *compp(&v, d) = 0;
      q = vlen(v) * 20;
    }
    q += in1(c, n, 6);
    if (ds != 0) q += ds * (fbm(vmul(v, in1(c, n, 4)), in1(c, n, 3), in1(c, n, 5), 2, 1) * 2 - 1);
    f = n->v[3] == 0 ? .5 + .5 * sin(q - M_PI / 2) : n->v[3] == 1 ? q / (2 * M_PI) - floor(q / (2 * M_PI)) : fabs(q / (2 * M_PI) - floor(q / (2 * M_PI) + .5)) * 2;
    F_(f);
    break;
  }
  case N_CHECKER:
    v = vmul(inv3(c, n, 0, c->G), in1(c, n, 3));
    f = ((long long)floor(v.x * .999999 + 1e-6) + (long long)floor(v.y * .999999 + 1e-6) + (long long)floor(v.z * .999999 + 1e-6)) & 1;
    if (out == 1) F_(!f);
    else in4(c, n, f ? 2 : 1, o);
    break;
  case N_GRADIENT:
    v = inv3(c, n, 0, c->G);
    k = (int)n->v[0];
    f = CLAMP(v.x, 0, 1);
    F_(CLAMP(k == 0 ? v.x : k == 1 ? f * f : k == 2 ? f * f * (3 - 2 * f) : k == 3 ? (v.x + v.y) / 2 : k == 6 ? atan2(v.y, v.x) / (2 * M_PI) + .5 : k == 4 ? fmax(1 - vlen(v), 0) : pow(fmax(1 - vlen(v), 0), 2), 0, 1));
    k = (int)(n - c->m->n);
    break;
  case N_BRICK: {
    double w = fmax(in1(c, n, 8), 1e-6), h = fmax(in1(c, n, 9), 1e-6), ms = in1(c, n, 5), sm = in1(c, n, 6), x, y, d;
    int row, col;
    v = vmul(inv3(c, n, 0, c->G), in1(c, n, 4));
    row = (int)floor(v.y / h);
    x = v.x + (row & 1 ? n->v[0] * w : 0);
    col = (int)floor(x / w);
    x -= col * w, y = v.y - row * h;
    d = fmin(fmin(x, y), fmin(w - x, h - y));
    f = d >= ms ? 0 : sm <= 0 ? 1 : CLAMP((1 - d / fmax(ms, 1e-9)) / sm, 0, 1);
    if (out == 1) F_(f);
    else {
      float m[4];
      in4(c, n, 1, a), in4(c, n, 2, b), in4(c, n, 3, m);
      g = CLAMP(h01(col, row, 0, 5) + in1(c, n, 7), 0, 1);
      FOR(i, 3) o[i] = (float)((a[i] + (b[i] - a[i]) * g) * (1 - f) + m[i] * f);
      o[3] = 1;
    }
    break;
  }
  case N_MAGIC: {
    double x, y, z, d = in1(c, n, 2);
    int e = (int)n->v[0];
    v = vmul(inv3(c, n, 0, c->G), in1(c, n, 1));
    v = v3(fmod(v.x, 2 * M_PI), fmod(v.y, 2 * M_PI), fmod(v.z, 2 * M_PI));
    x = sin((v.x + v.y + v.z) * 5), y = cos((-v.x + v.y - v.z) * 5), z = -cos((-v.x - v.y + v.z) * 5);
    FOR(i, CLAMP(e, 0, 10)) if (i % 3 == 0) y = -cos(x - y + z) * d;
      else if (i % 3 == 1) x = cos(x - y - z) * d;
      else z = sin(-x - y - z) * d;
    if (d != 0) x /= d * 2, y /= d * 2, z /= d * 2;
    o[0] = (float)(.5 - x), o[1] = (float)(.5 - y), o[2] = (float)(.5 - z), o[3] = 1;
    if (out == 1) F_((o[0] + o[1] + o[2]) / 3);
    break;
  }
  case N_WHITE: {
    uint32_t h;
    float q[3];
    v = inv3(c, n, 0, c->G);
    q[0] = (float)v.x, q[1] = (float)v.y, q[2] = (float)v.z;
    h = (uint32_t)fnv(1469598103934665603ull, q, 12);
    if (out == 0) F_(h01((int)h, 1, 2, 3));
    else o[0] = (float)h01((int)h, 1, 2, 3), o[1] = (float)h01((int)h, 4, 5, 6), o[2] = (float)h01((int)h, 7, 8, 9), o[3] = 1;
    break;
  }
  case N_COORD: {
    V_(out == 0 ? c->G : out == 1 ? c->N : out == 2 ? v3(c->uv.x, c->uv.y, 0) : out == 3 ? c->L : out == 6 ? vsub(vmul(c->N, 2 * vdot(c->N, c->I)), c->I) : c->P);
    break;
  }
  case N_UVMAP:
    o[0] = (float)c->uv.x, o[1] = (float)c->uv.y, o[2] = 0, o[3] = 1;
    break;
  case N_MAPPING: {
    double e[3];
    Mat r;
    float s[4], l[4], q[4];
    int t = (int)n->v[0];
    v = inv3(c, n, 0, v3(0, 0, 0));
    in4(c, n, 1, l), in4(c, n, 2, q), in4(c, n, 3, s);
    FOR(i, 3) e[i] = q[i];
    mat_euler(e, 0, &r);
    if (t == 1) {
      Mat i;
      mat_inv(&r, &i);
      v = mat_dir(&i, vsub(v, v3(l[0], l[1], l[2])));
      v = v3(s[0] ? v.x / s[0] : 0, s[1] ? v.y / s[1] : 0, s[2] ? v.z / s[2] : 0);
    }
    else {
      v = mat_dir(&r, v3(v.x * s[0], v.y * s[1], v.z * s[2]));
      if (t == 0) v = vadd(v, v3(l[0], l[1], l[2]));
      if (t == 3) v = vnorm(v);
    }
    V_(v);
    break;
  }
  case N_RAMP:
    ramp_at(n, CLAMP(in1(c, n, 0), 0, 1), o);
    if (out == 1) F_(o[3]);
    break;
  case N_MIX: {
    int t = (int)n->v[0], at = t == 2 ? 6 : t == 0 ? 2 : 4;
    f = in1(c, n, 0);
    if (n->v[2]) f = CLAMP(f, 0, 1);
    if (t == 0) {
      g = in1(c, n, 2);
      F_(g + (in1(c, n, 3) - g) * f);
      break;
    }
    in4(c, n, at, a), in4(c, n, at + 1, b);
    blend_(t == 2 ? (int)n->v[1] : 0, f, a, b, o);
    if (n->v[3]) FOR(i, 3) o[i] = CLAMP(o[i], 0, 1);
    break;
  }
  case N_MIXRGB:
    in4(c, n, 1, a), in4(c, n, 2, b);
    blend_((int)n->v[0], CLAMP(in1(c, n, 0), 0, 1), a, b, o);
    if (n->v[1]) FOR(i, 3) o[i] = CLAMP(o[i], 0, 1);
    break;
  case N_MATH:
    f = math_((int)n->v[0], in1(c, n, 0), in1(c, n, 1), in1(c, n, 2));
    if (!isfinite(f)) f = 0;
    F_(n->v[1] ? CLAMP(f, 0, 1) : f);
    break;
  case N_VMATH: {
    V3 x, y, z;
    int t = (int)n->v[0];
    in4(c, n, 0, a), x = v3(a[0], a[1], a[2]);
    in4(c, n, 1, a), y = v3(a[0], a[1], a[2]);
    in4(c, n, 2, a), z = v3(a[0], a[1], a[2]);
    if (t == 5) F_(vdot(x, y));
    else if (t == 6) F_(vdist(x, y));
    else if (t == 7) F_(vlen(x));
    else if (t == 4) V_(vcross(x, y));
    else if (t == 8) V_(vmul(x, in1(c, n, 3)));
    else if (t == 9) V_(vnorm(x));
    else if (t == 19) V_(vsub(x, vmul(vnorm(y), 2 * vdot(x, vnorm(y)))));
    else {
      static const char map[] = { 0, 1, 2, 3, 0, 0, 0, 0, 0, 0, 9, 11, 12, 20, 21, 23, 24, 28, 29, 0, 4 };
      v = v3(math_(map[t], x.x, y.x, z.x), math_(map[t], x.y, y.y, z.y), math_(map[t], x.z, y.z, z.z));
      V_(v);
    }
    break;
  }
  case N_RANGE: {
    double x = in1(c, n, 0), a0 = in1(c, n, 1), a1 = in1(c, n, 2), b0 = in1(c, n, 3), b1 = in1(c, n, 4), t = a1 != a0 ? (x - a0) / (a1 - a0) : 0;
    int ip = (int)n->v[1];
    if (ip == 1) g = in1(c, n, 5), t = g > 0 ? floor(t * (g + 1)) / g : 0;
    if (ip >= 2) t = CLAMP(t, 0, 1), t = ip == 2 ? t * t * (3 - 2 * t) : t * t * t * (t * (t * 6 - 15) + 10);
    f = b0 + (b1 - b0) * t;
    if (n->v[0]) f = b0 < b1 ? CLAMP(f, b0, b1) : CLAMP(f, b1, b0);
    F_(f);
    break;
  }
  case N_CLAMP: f = in1(c, n, 1), g = in1(c, n, 2); F_(fmin(fmax(in1(c, n, 0), f), g)); break;
  case N_RGB: memcpy(o, n->in[0].v, 16); break;
  case N_VALUE: F_(n->in[0].v[0]); break;
  case N_BW: F_(in1(c, n, 0)); break;
  case N_SEPXYZ: in4(c, n, 0, a); F_(a[MIN(out, 2)]); break;
  case N_COMBXYZ: V_(v3(in1(c, n, 0), in1(c, n, 1), in1(c, n, 2))); break;
  case N_SEPCOL: case N_SEPRGB: {
    double x[3], y[3];
    in4(c, n, 0, a);
    FOR(i, 3) x[i] = y[i] = a[i];
    if (n->type == N_SEPCOL && n->v[0]) rgb_hsv(x, y);
    F_(y[MIN(out, 2)]);
    break;
  }
  case N_COMBCOL: case N_COMBRGB: {
    double x[3], y[3];
    FOR(i, 3) x[i] = y[i] = in1(c, n, i);
    if (n->type == N_COMBCOL && n->v[0]) hsv_rgb(x, y);
    V_(V3A(y));
    break;
  }
  case N_HSV: {
    double x[3], h[3];
    in4(c, n, 4, a);
    FOR(i, 3) x[i] = a[i];
    rgb_hsv(x, h);
    h[0] += in1(c, n, 0) - .5, h[1] = CLAMP(h[1] * in1(c, n, 1), 0, 1), h[2] *= in1(c, n, 2);
    hsv_rgb(h, x);
    f = in1(c, n, 3);
    FOR(i, 3) o[i] = (float)(a[i] + (x[i] - a[i]) * f);
    o[3] = a[3];
    break;
  }
  case N_INVERT:
    f = in1(c, n, 0), in4(c, n, 1, a);
    FOR(i, 3) o[i] = (float)(a[i] + (1 - 2 * a[i]) * f);
    o[3] = a[3];
    break;
  case N_BRIGHT:
    in4(c, n, 0, a), f = in1(c, n, 1), g = in1(c, n, 2);
    FOR(i, 3) o[i] = (float)fmax((1 + g) * a[i] + f - g * .5, 0);
    o[3] = a[3];
    break;
  case N_GAMMA:
    in4(c, n, 0, a), f = in1(c, n, 1);
    FOR(i, 3) o[i] = (float)pow(fmax(a[i], 0), f);
    o[3] = a[3];
    break;
  case N_CURVES: in4(c, n, 1, o); break;
  case N_BLACKBODY: blackbody(in1(c, n, 0), o); break;
  case N_BUMP: {                                             /* the slope of the height, from three evaluations close by */
    Cx d = *c;
    double h0, hx, hy, s = in1(c, n, 0) * (n->v[0] ? -1 : 1), e = 1e-3, di = in1(c, n, 1);
    V3 N = inv3(c, n, 4, c->N), x = c->T, y;
    if (n->in[3].from < 0) {
      V_(N);
      break;
    }
    x = vnorm(vmad(x, N, -vdot(x, N)));
    y = vcross(N, x);
    if (c->o) e = 1e-3 * fmax(vlen(mat_dir(&c->o->world, v3(1, 1, 1))) * .5, 1e-6);
    h0 = in1(c, n, 3);
    FOR(i, 2) {
      V3 q = vmul(i ? y : x, e);
      d = *c;
      d.at = ++c->next, d.next = c->next;
      d.P = vadd(c->P, q);
      if (c->o) {
        V3 l = mat_dir(c->inv, q);
        d.L = vadd(c->L, l), d.G = vadd(c->G, v3(l.x * c->span.x, l.y * c->span.y, l.z * c->span.z));
      }
      d.uv = v2(c->uv.x + (i ? 0 : e), c->uv.y + (i ? e * c->hand : 0));
      *(i ? &hy : &hx) = in1(&d, &d.m->n[k], 3);
      c->next = d.next;
    }
    V_(vnorm(vsub(N, vmul(vadd(vmul(x, (hx - h0) / e), vmul(y, (hy - h0) / e)), s * di))));
    break;
  }
  case N_NORMALMAP: {
    V3 y = vmul(vcross(c->N, c->T), c->hand);
    f = in1(c, n, 0);
    in4(c, n, 1, a);
    v = v3(a[0] * 2 - 1, a[1] * 2 - 1, a[2] * 2 - 1);
    if (n->v[0] == 0) v = vadd(vadd(vmul(c->T, v.x), vmul(y, v.y)), vmul(c->N, fmax(v.z, 1e-3)));
    else if (n->v[0] == 1 && c->o) v = mat_dir(&c->o->world, v);
    V_(vnorm(vmix(c->N, vnorm(v), f)));
    break;
  }
  case N_FRESNEL:
    f = fmax(in1(c, n, 0), 1.00001);
    F_(fresnel(vdot(c->I, inv3(c, n, 1, c->N)), c->back ? 1 / f : f));
    break;
  case N_LAYER:
    f = CLAMP(in1(c, n, 0), 0, 1 - 1e-5);
    g = fabs(vdot(c->I, inv3(c, n, 1, c->N)));
    if (out == 0) F_(fresnel(g, c->back ? 1 - f : 1 / (1 - f)));
    else {
      if (f != .5) g = pow(g, f < .5 ? 2 * f : .5 / (1 - f));
      F_(1 - g);
    }
    break;
  case N_GEOMETRY:
    if (out == 0) V_(c->P);
    else if (out == 1) V_(c->N);
    else if (out == 2) V_(c->T);
    else if (out == 3) V_(c->Ng);
    else if (out == 4) V_(c->I);
    else if (out == 6) F_(c->back);
    else if (out == 8) F_(h01(c->isl, c->o ? c->o->id : 0, 3, 1));
    else F_(.5);
    break;
  case N_OBJINFO:
    if (!c->o) F_(0);
    else if (out == 0) V_(v3(c->o->world.m[0][3], c->o->world.m[1][3], c->o->world.m[2][3]));
    else if (out == 1) V_(V3A(c->o->color));
    else if (out == 2) F_(c->o->color[3]);
    else F_(out == 5 ? h01(c->o->id, 1, 2, 3) : 0);
    break;
  case N_VCOLOR: case N_ATTRIBUTE:
    memcpy(o, c->col, 16);
    if ((n->type == N_VCOLOR && out == 1) || out == 3) F_(o[3]);
    break;
  case N_PATH: F_(c->ray == out); break;
  case N_REROUTE: in4(c, n, 0, o); break;
  case N_DISPLACEMENT: F_(0); break;
  default: F_(0);
  }
#undef F_
#undef V_
  c->deep--;
  if (mm) {
    mm = &c->memo[n - c->m->n];
    mm->at = c->at, mm->out = out;
    memcpy(mm->v, o, 16);
  }
}

/* ── how surfaces scatter light ────────────────────────────────────── */
enum { LB_DIFF, LB_GGX, LB_GLASS, LB_CLEAR, LB_BACK, LB_SHEEN };
typedef struct {
  int k;
  double c[3], f0[3], f90, a, eta, w;                        /* colour, reflection straight on and at the rim, roughness squared, chance */
  V3 n;
  int refl;                                                  /* glass: 1 both ways, 0 only through */
} Lobe;
#define NLOBE 24
typedef struct { Lobe l[NLOBE]; int n; double e[3]; } Bsdf;
static void env_fit(double r, double c, double *a, double *b) {              /* how much a rough mirror reflects in all */
  double x = 1 - r, y = r * -.0275 + .0425, z = r * -.572 + 1.04, w = r * .022 - .04, q = fmin(x * x, exp2(-9.28 * c)) * x + y;
  *a = CLAMP(-1.04 * q + z, 0, 1), *b = CLAMP(1.04 * q + w, 0, 1);
}
static Lobe *lobe(Bsdf *b, int k, const double w[3], const double c[3], V3 n) {
  Lobe *l;
  if (b->n >= NLOBE || w[0] * c[0] + w[1] * c[1] + w[2] * c[2] <= 1e-9) return NULL;
  l = &b->l[b->n++];
  memset(l, 0, sizeof *l);
  l->k = k, l->n = n, l->eta = 1, l->f90 = 1, l->refl = 1;
  FOR(i, 3) l->c[i] = fmax(w[i] * c[i], 0);
  return l;
}
static const double one3[3] = { 1, 1, 1 };
#define ROUGH(x) fmax((x) * (x), 2e-4)
static void spec_lobe(Bsdf *b, Cx *c, const double w[3], const double f0[3], double f90, double rough, V3 n, double *e) {       /* e: what it takes away from the layers below */
  double A, B, r = CLAMP(rough, 0, 1), ess;
  Lobe *l = lobe(b, LB_GGX, w, one3, n);
  env_fit(r, fabs(vdot(n, c->I)), &A, &B);
  ess = fmax(A + B, .1);
  if (l) {
    l->a = ROUGH(r);
    l->f90 = f90;
    FOR(i, 3) l->f0[i] = f0[i], l->c[i] *= 1 + f0[i] * (1 / ess - 1);
  }
  *e = 0;
  FOR(i, 3) *e = fmax(*e, (f0[i] * A + B * f90) * (1 + f0[i] * (1 / ess - 1)));
}
static void shade_(Cx *c, int k, const double w0[3], Bsdf *b, int deep) {
  const Node *n;
  double w[3], col[3], f;
  float t[4];
  V3 N;
  if (k < 0 || k >= c->m->nn || deep > 20 || w0[0] + w0[1] + w0[2] <= 1e-7) return;
  n = &c->m->n[k];
  memcpy(w, w0, sizeof w);
#define COL(i) (in4(c, n, i, t), col[0] = fmax(t[0], 0), col[1] = fmax(t[1], 0), col[2] = fmax(t[2], 0))
#define SCALE(x) do { double x_ = (x); FOR(z_, 3) w[z_] *= x_; } while (0)
  switch (n->type) {
  case N_REROUTE: shade_(c, n->in[0].from, w, b, deep + 1); return;
  case N_MIXSH:
    f = CLAMP(in1(c, n, 0), 0, 1);
    SCALE(1 - f);
    shade_(c, n->in[1].from, w, b, deep + 1);
    memcpy(w, w0, sizeof w);
    SCALE(f);
    shade_(c, n->in[2].from, w, b, deep + 1);
    return;
  case N_ADDSH:
    shade_(c, n->in[0].from, w, b, deep + 1), shade_(c, n->in[1].from, w, b, deep + 1);
    return;
  case N_EMISSION: case N_BACKGROUND:
    COL(0), f = in1(c, n, 1);
    FOR(i, 3) b->e[i] += w[i] * col[i] * f;
    return;
  case N_DIFFUSE: case N_SSS:
    COL(0);
    N = toward(c, inv3(c, n, n->type == N_SSS ? 3 : 2, c->N));
    lobe(b, LB_DIFF, w, col, N);
    return;
  case N_TRANSLUCENT:
    COL(0);
    lobe(b, LB_BACK, w, col, toward(c, inv3(c, n, 1, c->N)));
    return;
  case N_TRANSPARENT:
    COL(0);
    lobe(b, LB_CLEAR, w, col, c->N);
    return;
  case N_GLOSSY:
    COL(0);
    spec_lobe(b, c, w, col, 1, in1(c, n, 1), toward(c, inv3(c, n, 4, c->N)), &f);
    if (b->n && b->l[b->n - 1].k == LB_GGX) b->l[b->n - 1].f90 = -1;       /* one colour from every side */
    return;
  case N_GLASS: case N_REFRACT: {
    Lobe *l;
    COL(0);
    l = lobe(b, LB_GLASS, w, col, toward(c, inv3(c, n, 3, c->N)));
    f = fmax(in1(c, n, 2), 1.0001);
    if (l) l->a = ROUGH(CLAMP(in1(c, n, 1), 0, 1)), l->eta = c->back ? 1 / f : f, l->refl = n->type == N_GLASS;
    return;
  }
  case N_PRINCIPLED: {
    double al = CLAMP(in1(c, n, KS_ALPHA), 0, 1), me = CLAMP(in1(c, n, KS_METAL), 0, 1), tr = CLAMP(in1(c, n, KS_TRANS), 0, 1), ro = CLAMP(in1(c, n, KS_ROUGH), 0, 1), ior = fmax(in1(c, n, KS_IOR), 1), co = CLAMP(in1(c, n, KS_COAT), 0, 1), sh = CLAMP(in1(c, n, KS_SHEEN), 0, 1), es = in1(c, n, KS_EMITS), base[3], f0[3], e, v[3], tint[3];
    N = toward(c, inv3(c, n, KS_NORMAL, c->N));
    if (al < 1) {
      SCALE(1 - al);
      lobe(b, LB_CLEAR, w, one3, c->N);
      memcpy(w, w0, sizeof w);
      SCALE(al);
    }
    if (es > 0) {
      COL(KS_EMIT);
      FOR(i, 3) b->e[i] += w[i] * col[i] * es;
    }
    COL(KS_BASE);
    memcpy(base, col, sizeof base);
    if (co > 0) {
      double q = fmax(in1(c, n, KS_COATI), 1), r = in1(c, n, KS_COATR);
      q = sq_((q - 1) / (q + 1));
      FOR(i, 3) f0[i] = q, v[i] = w[i] * co;
      spec_lobe(b, c, v, f0, 1, r, c->N, &e);
      COL(KS_COATT);
      FOR(i, 3) w[i] *= (1 - co * e) * (1 - co + co * col[i]);
    }
    if (sh > 0) {
      Lobe *l;
      COL(KS_SHEENT);
      FOR(i, 3) v[i] = w[i] * sh;
      l = lobe(b, LB_SHEEN, v, col, N);
      if (l) l->a = CLAMP(in1(c, n, KS_SHEENR), .07, 1);
      SCALE(1 - sh * .35 * pow(1 - fabs(vdot(N, c->I)), 2));
    }
    COL(KS_SPECT);
    memcpy(tint, col, sizeof tint);
    if (me > 0) {
      FOR(i, 3) v[i] = w[i] * me;
      spec_lobe(b, c, v, base, 1, ro, N, &e);
    }
    SCALE(1 - me);
    if (tr > 0) {
      Lobe *l;
      FOR(i, 3) v[i] = w[i] * tr, col[i] = sqrt(base[i]);
      l = lobe(b, LB_GLASS, v, col, N);
      if (l) l->a = ROUGH(ro), l->eta = c->back ? 1 / fmax(ior, 1.0001) : fmax(ior, 1.0001);
    }
    SCALE(1 - tr);
    if (w[0] + w[1] + w[2] > 1e-7) {
      double q = sq_((ior - 1) / (ior + 1)) * 2 * CLAMP(in1(c, n, KS_SPEC), 0, 1);
      e = 0;
      if (q > 0) {
        FOR(i, 3) f0[i] = CLAMP(q * tint[i], 0, 1);
        spec_lobe(b, c, w, f0, CLAMP(q * 50, 0, 1), ro, N, &e);
      }
      SCALE(1 - CLAMP(e, 0, 1));
      lobe(b, LB_DIFF, w, base, N);
    }
    return;
  }
  default:                                                   /* a colour shines, as in the original */
    nd(c, k, 0, t);
    FOR(i, 3) b->e[i] += w[i] * fmax(t[i], 0);
  }
#undef COL
#undef SCALE
}
static int out_node(const Mtl *m, int type) {
  FOR(i, m->nn) if (m->n[i].type == type && m->n[i].in[0].from >= 0) return m->n[i].in[0].from;
  return -1;
}
static void bsdf_of(Cx *c, Bsdf *b) {
  static const double g[3] = { .8, .8, .8 };
  double sum = 0;
  b->n = 0;
  b->e[0] = b->e[1] = b->e[2] = 0;
  c->at = ++c->next;
  c->deep = 0;
  if (c->m) shade_(c, out_node(c->m, N_OUTPUT), one3, b, 0);
  else {
    double f0[3] = { .04, .04, .04 }, e, w[3];
    spec_lobe(b, c, one3, f0, 1, .5, c->N, &e);
    FOR(i, 3) w[i] = 1 - e;
    lobe(b, LB_DIFF, w, g, c->N);
  }
  FOR(i, b->n) {
    Lobe *l = &b->l[i];
    double lum = .2126 * l->c[0] + .7152 * l->c[1] + .0722 * l->c[2];
    if (l->k == LB_GGX) {
      double A, B, f = .2126 * l->f0[0] + .7152 * l->f0[1] + .0722 * l->f0[2];
      env_fit(sqrt(l->a), fabs(vdot(l->n, c->I)), &A, &B);
      lum *= l->f90 < 0 ? f : fmax(f * A + B * l->f90, .02);
    }
    sum += l->w = lum;
  }
  FOR(i, b->n) b->l[i].w = sum > 0 ? b->l[i].w / sum : 0;
}
static V3 to_local(V3 v, V3 x, V3 y, V3 z) {
  return v3(vdot(v, x), vdot(v, y), vdot(v, z));
}
static void onb(V3 n, V3 *x, V3 *y) {
  double s = n.z >= 0 ? 1 : -1, a = -1 / (s + n.z), b = n.x * n.y * a;
  *x = v3(1 + s * n.x * n.x * a, s * b, -s * n.x), *y = v3(b, s + n.y * n.y * a, -n.y);
}
static double ggx_d(double a, double c) {
  double t = c * c * (a * a - 1) + 1;
  return c <= 0 ? 0 : a * a / (M_PI * t * t);
}
static double ggx_l(double a, double c) {                    /* Smith's lambda */
  double c2 = c * c;
  return c2 <= 0 ? 1e9 : (sqrt(1 + a * a * (1 - c2) / c2) - 1) / 2;
}
static V3 ggx_vndf(V3 v, double a, double u1, double u2) {   /* a facet that can be seen from v, all in the frame of the normal */
  V3 h = vnorm(v3(a * v.x, a * v.y, v.z)), t1, t2;
  double l = h.x * h.x + h.y * h.y, r = sqrt(u1), p = 2 * M_PI * u2, x = r * cos(p), y = r * sin(p), s = .5 * (1 + h.z);
  t1 = l > 0 ? vmul(v3(-h.y, h.x, 0), 1 / sqrt(l)) : v3(1, 0, 0);
  t2 = vcross(h, t1);
  y = (1 - s) * sqrt(fmax(1 - x * x, 0)) + s * y;
  h = vadd(vadd(vmul(t1, x), vmul(t2, y)), vmul(h, sqrt(fmax(1 - x * x - y * y, 0))));
  return vnorm(v3(a * h.x, a * h.y, fmax(h.z, 0)));
}
/* value times cosine for light from direction i, and the chance to have picked it */
static double bsdf_at(const Bsdf *b, V3 o, V3 i, V3 ng, double f[3]) {
  double pdf = 0;
  int side = (vdot(ng, o) > 0) == (vdot(ng, i) > 0);
  f[0] = f[1] = f[2] = 0;
  FOR(q, b->n) {
    const Lobe *l = &b->l[q];
    double ci = vdot(l->n, i), co = vdot(l->n, o), p = 0, v = 0;
    if (l->k == LB_CLEAR || co <= 0) continue;
    if (l->k == LB_DIFF) {
      if (ci <= 0 || !side) continue;
      p = v = ci / M_PI;
    }
    else if (l->k == LB_BACK) {
      if (ci >= 0 || side) continue;
      p = v = -ci / M_PI;
    }
    else if (l->k == LB_SHEEN) {
      V3 h = vnorm(vadd(o, i));
      double s, r = 1 / l->a;
      if (ci <= 0 || !side) continue;
      s = sqrt(fmax(1 - pow(vdot(l->n, h), 2), 0));
      v = (2 + r) * pow(s, r) / (2 * M_PI) / (4 * (ci + co - ci * co)) * ci;
      p = ci / M_PI;
    }
    else if (l->k == LB_GGX || ci > 0) {                     /* reflection */
      V3 h = vnorm(vadd(o, i));
      double hn = vdot(h, l->n), ho = vdot(h, o), D, lo, F;
      if (ci <= 0 || !side || ho <= 0 || (l->k == LB_GLASS && !l->refl)) continue;
      D = ggx_d(l->a, hn), lo = ggx_l(l->a, co);
      v = D / (4 * co) / (1 + lo + ggx_l(l->a, ci));
      p = D / (1 + lo) / (4 * co);
      if (l->k == LB_GGX) {
        double t = l->f90 < 0 ? 0 : sq_(sq_(CLAMP(1 - ho, 0, 1))) * CLAMP(1 - ho, 0, 1);
        FOR(k, 3) f[k] += l->c[k] * (l->f0[k] + (fmax(l->f90, 0) - l->f0[k]) * t) * v;
        pdf += l->w * p;
        continue;
      }
      F = fresnel(ho, l->eta);
      v *= F, p *= F;
      FOR(k, 3) f[k] += (l->c[k] > 0 ? fmax(l->c[0], fmax(l->c[1], l->c[2])) : 0) * v;       /* mirrored light keeps its colour */
      pdf += l->w * p;
      continue;
    }
    else {                                                   /* through */
      V3 h = vnorm(vadd(o, vmul(i, l->eta)));
      double hn, ho, hi, F, D, lo, dn;
      if (side) continue;
      if (vdot(h, l->n) < 0) h = vmul(h, -1);
      hn = vdot(h, l->n), ho = vdot(h, o), hi = vdot(h, i);
      if (ho <= 0 || hi >= 0) continue;
      F = l->refl ? fresnel(ho, l->eta) : 0;
      D = ggx_d(l->a, hn), lo = ggx_l(l->a, co);
      dn = sq_(ho + l->eta * hi);
      if (dn < 1e-12) continue;
      v = (1 - F) * D * fabs(ho * hi) * l->eta * l->eta / dn / co / (1 + lo + ggx_l(l->a, -ci));
      p = (1 - F) * D * ho / (1 + lo) / co * l->eta * l->eta * fabs(hi) / dn;
      v /= l->eta * l->eta;                                  /* radiance is squeezed at the border */
      v *= l->eta * l->eta;
    }
    FOR(k, 3) f[k] += l->c[k] * v;
    pdf += l->w * p;
  }
  return pdf;
}
static int bsdf_pick(const Bsdf *b, V3 o, double u, double u1, double u2, V3 *i) {      /* the kind of lobe, or -1 */
  int q = 0;
  const Lobe *l;
  V3 x, y, h, v;
  double c;
  if (!b->n) return -1;
  while (q < b->n - 1 && u >= b->l[q].w) u -= b->l[q++].w;
  l = &b->l[q];
  if (l->w <= 0) return -1;
  if (l->k == LB_CLEAR) {
    *i = vmul(o, -1);
    return l->k;
  }
  onb(l->n, &x, &y);
  if (l->k == LB_DIFF || l->k == LB_SHEEN || l->k == LB_BACK) {
    double r = sqrt(u1), p = 2 * M_PI * u2;
    c = sqrt(fmax(1 - u1, 0)) * (l->k == LB_BACK ? -1 : 1);
    *i = vadd(vadd(vmul(x, r * cos(p)), vmul(y, r * sin(p))), vmul(l->n, c));
    return l->k;
  }
  v = to_local(o, x, y, l->n);
  if (v.z <= 0) return -1;
  h = ggx_vndf(v, l->a, u1, u2);
  h = vadd(vadd(vmul(x, h.x), vmul(y, h.y)), vmul(l->n, h.z));
  c = vdot(o, h);
  if (l->k == LB_GLASS) {
    double F = l->refl ? fresnel(c, l->eta) : 0, t;
    u = CLAMP(u / l->w, 0, .999999);
    if (u >= F) {
      t = 1 - (1 - c * c) / (l->eta * l->eta);
      if (t <= 0) return -1;
      *i = vnorm(vsub(vmul(h, c / l->eta - sqrt(t)), vmul(o, 1 / l->eta)));
      return l->k;
    }
  }
  *i = vsub(vmul(h, 2 * c), o);
  return l->k;
}

/* ── the renderer ──────────────────────────────────────────────────── */
#ifndef __EMSCRIPTEN__
#include <pthread.h>
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <time.h>
#endif
double clock_s(void) {
#ifdef _WIN32
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a), QueryPerformanceFrequency(&b);
  return (double)a.QuadPart / (double)b.QuadPart;
#else
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
#endif
}
typedef struct { float n[9]; int o, m, f, e; float uv[6]; unsigned char edge, smooth; short isl; } TX;     /* the rest of a triangle: normals, object, material, face, light */
typedef struct {
  int k, disc, seen;                                         /* L_*, disk or square */
  V3 p, x, y, n;                                             /* place, sides, where it shines */
  double c[3], area, r, cr, cs, bl, pw;                      /* cr: cosine of r */
} Lamp;
typedef struct { double a; int t; } ET;                      /* a glowing triangle and the sum of areas up to it */
#define EW 256
#define EH 128
#define TILE 32
struct Past { View v; int w, h, no, *gi, *id; Mat *at; float *a, *n, *gp, *k; };      /* light, normals, places and how many paths are in it */
struct Render {
  Scene *s;
  View v;
  int w, h, style, samples, overlay, tx, ty;
  BV b;
  TX *x;
  Mat *inv;
  V3 *lo, *span;                                             /* where each object begins, and one by its size */
  int *mat;                                                  /* of the scene, for each slot of each object: mat[slot0[obj] + slot] */
  Lamp *l;
  int nl, ne;
  ET *et;
  int *te;                                                   /* for each triangle in the order of the tree: its index in et, or -1 */
  double epw;                                                /* how bright the glowing triangles are together */
  int envk;                                                  /* 1: the surroundings are worth aiming at */
  float *ec, *er;                                            /* sums over columns and rows */
  double esum, econ[3];
  SkyT sky;
  int maxn;                                                  /* nodes of the largest material */
  unsigned char *clear;                                      /* materials that let light through */
  float *acc, *alb, *nor;                                    /* sums */
  int lit, turn;                                             /* paths of each pixel that look for light (the others only see what is there), and the number of the picture in a film */
  float *albl, *gp;                                          /* in a film: colours met by those with light, and the place seen */
  int *gi;                                                   /* and its object */
  Past **past;                                               /* the picture before */
  int *ids;
  int *cnt;                                                  /* paths that are done in each tile */
  struct Wave *wv;                                           /* while the graphics card helps */
  int gpu;                                                   /* 0 not asked yet, 1 yes, -1 no */
  atomic_int job;
  double until, diag;
  int nth;
};
typedef struct { uint32_t i, seed; int d; } Rnd;
static uint32_t rev32(uint32_t x) {
#ifdef __GNUC__
  x = __builtin_bswap32(x);
#else
  x = x >> 16 | x << 16, x = (x & 0x00FF00FFu) << 8 | (x & 0xFF00FF00u) >> 8;
#endif
  x = (x & 0x0F0F0F0Fu) << 4 | (x & 0xF0F0F0F0u) >> 4, x = (x & 0x33333333u) << 2 | (x & 0xCCCCCCCCu) >> 2;
  return (x & 0x55555555u) << 1 | (x & 0xAAAAAAAAu) >> 1;
}
static uint32_t owen_(uint32_t x, uint32_t s) {              /* Owen's scrambling of a number whose bits are in reverse */
  return x += s, x ^= x * 0x6C50B47Cu, x ^= x * 0xB82F1E52u, x ^= x * 0xC7AFE638u, x ^ x * 0x8D22F6E6u;
}
static const uint32_t sobol2[8][16] = {      /* the second dimension, four bits at a time, in reverse as well */
{ 0x0, 0x1, 0x3, 0x2, 0x5, 0x4, 0x6, 0x7, 0xf, 0xe, 0xc, 0xd, 0xa, 0xb, 0x9, 0x8 },
{ 0x0, 0x11, 0x33, 0x22, 0x55, 0x44, 0x66, 0x77, 0xff, 0xee, 0xcc, 0xdd, 0xaa, 0xbb, 0x99, 0x88 },
{ 0x0, 0x101, 0x303, 0x202, 0x505, 0x404, 0x606, 0x707, 0xf0f, 0xe0e, 0xc0c, 0xd0d, 0xa0a, 0xb0b, 0x909, 0x808 },
{ 0x0, 0x1111, 0x3333, 0x2222, 0x5555, 0x4444, 0x6666, 0x7777, 0xffff, 0xeeee, 0xcccc, 0xdddd, 0xaaaa, 0xbbbb, 0x9999, 0x8888 },
{ 0x0, 0x10001, 0x30003, 0x20002, 0x50005, 0x40004, 0x60006, 0x70007, 0xf000f, 0xe000e, 0xc000c, 0xd000d, 0xa000a, 0xb000b, 0x90009, 0x80008 },
{ 0x0, 0x110011, 0x330033, 0x220022, 0x550055, 0x440044, 0x660066, 0x770077, 0xff00ff, 0xee00ee, 0xcc00cc, 0xdd00dd, 0xaa00aa, 0xbb00bb, 0x990099, 0x880088 },
{ 0x0, 0x1010101, 0x3030303, 0x2020202, 0x5050505, 0x4040404, 0x6060606, 0x7070707, 0xf0f0f0f, 0xe0e0e0e, 0xc0c0c0c, 0xd0d0d0d, 0xa0a0a0a, 0xb0b0b0b, 0x9090909, 0x8080808 },
{ 0x0, 0x11111111, 0x33333333, 0x22222222, 0x55555555, 0x44444444, 0x66666666, 0x77777777, 0xffffffff, 0xeeeeeeee, 0xcccccccc, 0xdddddddd, 0xaaaaaaaa, 0xbbbbbbbb, 0x99999999, 0x88888888 }
};
static double rnd_a(Rnd *r, uint32_t *s, uint32_t *i) {
  *s = hash3((int)r->seed, r->d++, 77), *i = rev32(owen_(rev32(r->i), *s));
  return rev32(owen_(*i, *s * 0x9E3779B9u + 1)) / 4294967296.;
}
static void rnd2(Rnd *r, double *a, double *b) {             /* well spread pairs: Sobol's first two dimensions, scrambled */
  uint32_t s, i, y = 0;
  *a = rnd_a(r, &s, &i);
  FOR(q, 8) y ^= sobol2[q][i >> 4 * q & 15];
  *b = rev32(owen_(y, s * 0x85EBCA6Bu + 7)) / 4294967296.;
}
static double rnd1(Rnd *r) {
  uint32_t s, i;
  return rnd_a(r, &s, &i);
}
static double lum3(const double *c) {
  return .2126 * c[0] + .7152 * c[1] + .0722 * c[2];
}
static void world_at(const Render *r, Memo *mm, unsigned *next, V3 d, int ray, double o[3]) {
  Bsdf b = { .n = 0 };
  Cx c = {0};
  c.s = r->s, c.m = &r->s->world, c.P = c.G = c.L = d, c.N = c.Ng = vmul(d, -1), c.I = vmul(d, -1), c.T = v3(1, 0, 0), c.ray = ray, c.sky = r->sky.t ? &r->sky : NULL, c.memo = mm, c.next = *next, c.hand = 1;
  c.at = ++c.next;
  shade_(&c, out_node(c.m, N_WOUTPUT), one3, &b, 0);
  *next = c.next;
  memcpy(o, b.e, sizeof b.e);
}
static double env_pdf(const Render *r, V3 d) {
  double u = atan2(d.y, d.x) / (2 * M_PI) + .5, v = acos(CLAMP(d.z, -1, 1)) / M_PI, s = sqrt(fmax(1 - d.z * d.z, 0)), p;
  int x = CLAMP((int)(u * EW), 0, EW - 1), y = CLAMP((int)(v * EH), 0, EH - 1);
  if (!r->envk || s < 1e-6) return 0;
  p = (r->ec[y * (EW + 1) + x + 1] - r->ec[y * (EW + 1) + x]) * EW * (r->er[y + 1] - r->er[y]) * EH;
  return p / (2 * M_PI * M_PI * s);
}
static int cdf_find(const float *c, int n, double u) {
  int a = 0, b = n;
  while (b - a > 1) {
    int m = (a + b) / 2;
    if (c[m] <= u) a = m;
    else b = m;
  }
  return a;
}
static V3 env_pick(const Render *r, double u, double v) {
  int y = cdf_find(r->er, EH, v), x = cdf_find(r->ec + y * (EW + 1), EW, u);
  const float *c = r->ec + y * (EW + 1);
  double fy = (v - r->er[y]) / fmax(r->er[y + 1] - r->er[y], 1e-12), fx = (u - c[x]) / fmax(c[x + 1] - c[x], 1e-12), p = ((x + fx) / EW - .5) * 2 * M_PI, t = (y + fy) / EH * M_PI;
  return v3(cos(p) * sin(t), sin(p) * sin(t), cos(t));
}
static void light_chances(const Render *r, V3 p, double *c, double *all) {                   /* how likely each source is picked here: lamps, then glowing triangles, then surroundings */
  double s = 0;
  FOR(i, r->nl) {
    const Lamp *l = &r->l[i];
    double d = vdist(p, l->p);
    s += c[i] = l->k == L_SUN ? l->pw : l->pw / fmax(d * d, l->r * l->r + 1e-6);
  }
  s += c[r->nl] = r->ne ? r->epw : 0;
  s += c[r->nl + 1] = r->envk ? r->esum : 0;
  *all = s;
}
static double lamp_hit(const Lamp *l, V3 o, V3 d, double *t, double e[3]) {                  /* chance per solid angle when a ray meets a lamp; e: its light */
  double k = 1, pdf = 0;
  if (l->k == L_SUN) {
    double c = -vdot(d, l->n), m = l->cr;
    if (l->r <= 0 || c < m) return 0;
    *t = 1e30;
    pdf = 1 / (2 * M_PI * (1 - m));
  }
  else if (l->k == L_AREA) {
    double c = -vdot(d, l->n), q, u, v;
    V3 h;
    if (c <= 1e-6) return 0;
    q = vdot(vsub(l->p, o), l->n) / -c;
    if (q <= 1e-9 || q >= *t) return 0;
    h = vsub(vmad(o, d, q), l->p);
    u = vdot(h, l->x) / fmax(vdot(l->x, l->x), 1e-20), v = vdot(h, l->y) / fmax(vdot(l->y, l->y), 1e-20);
    if (l->disc ? u * u + v * v > 1 : fabs(u) > 1 || fabs(v) > 1) return 0;
    *t = q;
    pdf = q * q / (l->area * c);
  }
  else {
    V3 q = vsub(l->p, o);
    double b = vdot(q, d), D = vdot(q, q), x = b * b - D + l->r * l->r, s2;
    if (l->r <= 0 || x < 0 || D <= l->r * l->r) return 0;
    x = b - sqrt(x);
    if (x <= 1e-9 || x >= *t) return 0;
    *t = x;
    s2 = l->r * l->r / D;
    pdf = 1 / (2 * M_PI * (s2 < 1e-4 ? s2 / 2 : 1 - sqrt(1 - s2)));
    if (l->k == L_SPOT) k = CLAMP((vdot(l->n, vmul(q, -1 / sqrt(D))) - l->cs) / l->bl, 0, 1), k = k * k * (3 - 2 * k);
  }
  FOR(i, 3) e[i] = l->c[i] * k;
  return pdf;
}
static double lamp_pick(const Lamp *l, V3 p, double u, double v, V3 *d, double *t, double e[3]) {            /* a direction to a lamp; for tiny ones the light is divided already */
  V3 x, y;
  if (l->k == L_SUN || l->k == L_POINT || l->k == L_SPOT) {
    V3 q = l->k == L_SUN ? vmul(l->n, -1) : vsub(l->p, p);
    double D = l->k == L_SUN ? 1 : vlen(q), m, a, s2;
    if (D < 1e-9) return 0;
    q = vmul(q, 1 / D);
    if (l->k == L_SUN) m = l->cr;
    else {
      if (l->r >= D) return 0;
      s2 = l->r * l->r / (D * D), m = sqrt(1 - s2);
      if (s2 < 1e-4) m = 1 - s2 / 2;
    }
    if (l->r <= 0) {                                         /* a point */
      double k = 1;
      *d = q, *t = l->k == L_SUN ? 1e30 : D;
      if (l->k == L_SPOT) k = CLAMP((-vdot(l->n, q) - l->cs) / l->bl, 0, 1), k = k * k * (3 - 2 * k);
      FOR(i, 3) e[i] = l->c[i] * k / (l->k == L_SUN ? 1 : D * D);
      return -1;
    }
    onb(q, &x, &y);
    a = 1 - u * (1 - m);
    s2 = sqrt(fmax(1 - a * a, 0)), v *= 2 * M_PI;
    *d = vnorm(vadd(vadd(vmul(x, s2 * cos(v)), vmul(y, s2 * sin(v))), vmul(q, a)));
    *t = 1e30;
    a = lamp_hit(l, p, *d, t, e);
    if (a <= 0) {                                            /* the very rim */
      *d = q, *t = 1e30;
      a = lamp_hit(l, p, *d, t, e);
    }
    return a;
  }
  u = u * 2 - 1, v = v * 2 - 1;
  if (l->disc) {
    double r = sqrt((u + 1) / 2), a = (v + 1) * M_PI;
    u = r * cos(a) * .9999, v = r * sin(a) * .9999;
  }
  x = vsub(vadd(l->p, vadd(vmul(l->x, u * .9999), vmul(l->y, v * .9999))), p);
  *d = vnorm(x);
  *t = 1e30;
  return lamp_hit(l, p, *d, t, e);
}
typedef struct {
  const Render *r;
  Memo *mm;
  unsigned next;
  double *ch;
} Th;
static void hit_cx(Th *h, int ti, double u, double v, V3 d, int ray, Cx *c) {
  const Render *r = h->r;
  const RT *q = &r->b.t[ti];
  const TX *x = &r->x[q->id];
  double w = 1 - u - v;
  V3 a = v3(q->a[0], q->a[1], q->a[2]), b = v3(q->b[0], q->b[1], q->b[2]), n;
  int k;
  memset(c, 0, sizeof *c);
  c->s = r->s, c->o = &r->s->o[x->o], c->memo = h->mm, c->next = h->next, c->ray = ray;
  c->m = x->m >= 0 ? &r->s->m[x->m] : NULL;
  c->P = vadd(v3(q->p[0], q->p[1], q->p[2]), vadd(vmul(a, u), vmul(b, v)));
  c->I = vmul(d, -1);
  c->Ng = vnorm(vcross(a, b));
  n = vnorm(v3(x->n[0] * w + x->n[3] * u + x->n[6] * v, x->n[1] * w + x->n[4] * u + x->n[7] * v, x->n[2] * w + x->n[5] * u + x->n[8] * v));
  if (vdot(c->Ng, n) < 0) c->Ng = vmul(c->Ng, -1);           /* mirrored objects */
  c->back = vdot(c->Ng, c->I) < 0;
  if (c->back) c->Ng = vmul(c->Ng, -1), n = vmul(n, -1);
  k = vdot(n, c->I) < .001;
  c->N = k ? vnorm(vmad(n, c->I, .001 - vdot(n, c->I))) : n;
  c->uv = v2(x->uv[0] * w + x->uv[2] * u + x->uv[4] * v, x->uv[1] * w + x->uv[3] * u + x->uv[5] * v);
  c->inv = &r->inv[x->o], c->span = r->span[x->o];
  c->L = mat_pt(c->inv, c->P);
  c->G = vsub(c->L, r->lo[x->o]), c->G = v3(c->G.x * c->span.x, c->G.y * c->span.y, c->G.z * c->span.z);
  FOR(i, 4) c->col[i] = 1;
  if (c->o->ev->col) {
    const PMesh *m = c->o->ev;                               /* the corner colours are looked up in the face */
    const float *f = m->col;
    double tot = 0, sum[4] = {0};
    for (int z = m->fo[x->f]; z < m->fo[x->f + 1]; z++) {
      double g = 1 / (1e-9 + sq_(vdist(m->v[m->c[z]], c->L)));
      tot += g;
      FOR(i, 4) sum[i] += g * f[z * 4 + i];
    }
    FOR(i, 4) c->col[i] = (float)(sum[i] / tot);
  }
  {                                                          /* the direction in which u grows */
    double du1 = x->uv[2] - x->uv[0], dv1 = x->uv[3] - x->uv[1], du2 = x->uv[4] - x->uv[0], dv2 = x->uv[5] - x->uv[1], det = du1 * dv2 - du2 * dv1;
    c->hand = det < 0 ? -1 : 1;
    if (fabs(det) > 1e-14) c->T = vmul(vsub(vmul(a, dv2), vmul(b, dv1)), 1 / det);
    else c->T = a;
    c->T = vmad(c->T, c->N, -vdot(c->T, c->N));
    if (vlen(c->T) < 1e-12) {
      V3 y;
      onb(c->N, &c->T, &y);
    }
    c->T = vnorm(c->T);
    if (c->back) c->hand = -c->hand;
  }
  c->isl = x->isl;
}
static double eps_at(const Render *r, V3 p, int i) {         /* how exactly a point on triangle i is known. Not by the size of the scene: with hills outside of the window a ray would step over what lies a millimetre behind */
  const RT *q = &r->b.t[i];
  double e = fmax(fabs(p.x), fmax(fabs(p.y), fabs(p.z)));
  FOR(k, 3) e = fmax(e, fmax(fabs(q->a[k]), fabs(q->b[k])));
  return e * 1e-6 + 1e-9;
}
static int seen_through(Th *h, V3 o, V3 d, double t, double k[3]) {      /* what arrives of light on its way; 0: nothing */
  const Render *r = h->r;
  double at = 0;
  int i = -1;
  FOR(n, 64) {
    double q = t - at, u, v;
    int m;
    Cx c;
    Bsdf b;
    double a[3] = {0};
    i = bv_hit(&r->b, vmad(o, d, at), d, n ? eps_at(r, o, i) + at * 2e-7 : 0, &q, &u, &v, 1, 1);
    if (i < 0) return 1;
    if (r->b.op[i]) return 0;
    m = r->x[r->b.t[i].id].m;
    if (m < 0 || !r->clear[m]) return 0;
    hit_cx(h, i, u, v, d, 1, &c);
    bsdf_of(&c, &b);
    h->next = c.next;
    FOR(z, b.n) if (b.l[z].k == LB_CLEAR) FOR(y, 3) a[y] += b.l[z].c[y];
    FOR(y, 3) k[y] *= a[y];
    if (k[0] + k[1] + k[2] < 1e-5) return 0;
    at += q;
  }
  return 0;
}
typedef struct {                                             /* a path under way */
  Rnd rn;
  V3 o, d, from, nor;
  double T[3], out[4], alb[3], pdf, tmin;
  int x, y, pass, id, ray, clear, first, b, gi;
  float gp[3];
} Path;
static int path_step(Th *h, Path *P, int i, double t, double u, double v) {      /* what happens where it arrived; 0: it ends */
  const Render *r = h->r;
  if (P->b >= r->s->set.bounces + 1 + 32) return 0;
  double f[3], e[3], all, lt, best = 1e30, ua, ub, off;
  int hl = -1;
  Cx c;
  Bsdf q;
  V3 w;
#define ADD(e_, k_) do { double m_ = 0, s_ = (k_); FOR(z, 3) m_ = fmax(m_, P->T[z] * (e_)[z] * s_); if (isfinite(m_)) { double cl_ = !P->first && m_ > 10 ? 10 / m_ : 1; FOR(z, 3) P->out[z] += P->T[z] * (e_)[z] * s_ * cl_; } } while (0)
  /* lamps cannot be seen by the camera, but in mirrors */
  if (P->ray || r->sky.t) FOR(k, r->nl) {
      double z = t;
      if (!P->ray && !r->l[k].seen) continue;
      lt = lamp_hit(&r->l[k], P->o, P->d, &z, e);
      if (lt > 0 && (z < best || hl < 0)) {
        double p = 1;
        best = z, hl = k;
        if (P->pdf > 0) light_chances(r, P->from, h->ch, &all), lt *= h->ch[k] / all, p = P->pdf * P->pdf / (P->pdf * P->pdf + lt * lt);
        FOR(y, 3) f[y] = e[y] * p;
      }
    }
  if (hl >= 0 && (r->l[hl].k != L_SUN || i < 0)) {
    ADD(f, 1);
    if (r->l[hl].k != L_SUN) {
      P->out[3] = 1;
      return 0;
    }
  }
  if (i < 0) {
    double p = 1;
    world_at(r, h->mm, &h->next, P->d, P->ray, e);
    if (P->pdf > 0 && r->envk) light_chances(r, P->from, h->ch, &all), lt = env_pdf(r, P->d) * h->ch[r->nl + 1] / all, p = P->pdf * P->pdf / (P->pdf * P->pdf + lt * lt);
    if (!P->ray && r->s->set.transparent) return 0;
    ADD(e, p);
    if (!P->ray) {
      if (P->first == 1 && !P->clear) FOR(z, 3) P->alb[z] = fmin(e[z], 1);
      P->out[3] = 1;
    }
    return 0;
  }
  hit_cx(h, i, u, v, P->d, P->ray, &c);
  off = eps_at(r, c.P, i) * 4;
  bsdf_of(&c, &q);
  h->next = c.next;
  if (P->id < 0) P->id = r->x[r->b.t[i].id].o;
  if (q.e[0] + q.e[1] + q.e[2] > 0) {
    double p = 1;
    if (P->pdf > 0 && r->te && r->te[i] >= 0) {
      double cs = fabs(vdot(c.Ng, P->d));
      light_chances(r, P->from, h->ch, &all);
      lt = vdist(c.P, P->from), lt = lt * lt / fmax(cs, 1e-9) / r->et[r->ne - 1].a * h->ch[r->nl] / all;
      p = P->pdf * P->pdf / (P->pdf * P->pdf + lt * lt);
    }
    ADD(q.e, p);
  }
  if (P->first == 1) {
    double s = 0;
    FOR(k, q.n) if (q.l[k].k != LB_CLEAR) {
      s += q.l[k].w;
      FOR(z, 3) P->alb[z] += q.l[k].c[z] * (q.l[k].k == LB_GGX ? q.l[k].f0[z] : 1);
    }
    FOR(z, 3) P->alb[z] = fmin(P->alb[z] + q.e[z], 1);
    if (s > .5) P->nor = c.N, P->first = 0, P->gi = r->x[r->b.t[i].id].o, SET3(P->gp, c.P);
    if (s > 0) P->out[3] = 1;
    else P->first = 1;
  }
  if (P->pass >= r->lit && !P->first) return 0;              /* it has seen what it came for */
  if (P->b - P->clear >= r->s->set.bounces) {
    P->out[3] = 1;
    return 0;
  }
  /* light straight P->from a source */
  light_chances(r, c.P, h->ch, &all);
  {
    int rough = 0;
    FOR(k, q.n) rough |= q.l[k].k != LB_CLEAR;
    rnd2(&P->rn, &ua, &ub);
    u = rnd1(&P->rn) * all;
    if (rough && all > 0) {
      int k = 0, n = r->nl + 2;
      double pb, mis;
      while (k < n - 1 && u >= h->ch[k]) u -= h->ch[k++];
      all = h->ch[k] / all;
      lt = 0, t = 1e30;
      if (all > 0) {
        if (k < r->nl) lt = lamp_pick(&r->l[k], c.P, ua, ub, &w, &t, e);
        else if (k == r->nl) {
          int a = 0, z = r->ne - 1;
          double at = u / h->ch[k] * r->et[r->ne - 1].a, s = sqrt(ua);
          const RT *y;
          Cx lc;
          Bsdf lb;
          V3 pt;
          while (a < z) {
            int m = (a + z) / 2;
            if (r->et[m].a <= at) a = m + 1;
            else z = m;
          }
          y = &r->b.t[r->et[a].t];
          pt = vadd(v3(y->p[0], y->p[1], y->p[2]), vadd(vmul(v3(y->a[0], y->a[1], y->a[2]), s * (1 - ub)), vmul(v3(y->b[0], y->b[1], y->b[2]), s * ub)));
          w = vsub(pt, c.P), t = vlen(w);
          if (t > 1e-9) {
            w = vmul(w, 1 / t);
            hit_cx(h, r->et[a].t, s * (1 - ub), s * ub, w, 1, &lc);
            bsdf_of(&lc, &lb);
            h->next = lc.next;
            memcpy(e, lb.e, sizeof e);
            lt = t * t / fmax(fabs(vdot(lc.Ng, w)), 1e-9) / r->et[r->ne - 1].a;
            t *= .99999;
          }
        }
        else {
          w = env_pick(r, ua, ub);
          lt = env_pdf(r, w);
          if (lt > 0) world_at(r, h->mm, &h->next, w, 1, e);
        }
      }
      if (lt != 0) {
        pb = bsdf_at(&q, c.I, w, c.Ng, f);
        if (f[0] + f[1] + f[2] > 0) {
          V3 s = vmad(c.P, c.Ng, vdot(w, c.Ng) > 0 ? off : -off);
          mis = lt < 0 ? 1 / all : (lt *= all, lt / (lt * lt + pb * pb));
          FOR(z, 3) e[z] *= f[z];
          if (seen_through(h, s, w, t, e)) ADD(e, mis);
        }
      }
    }
  }
  rnd2(&P->rn, &ua, &ub);
  i = bsdf_pick(&q, c.I, rnd1(&P->rn), ua, ub, &w);
  if (i < 0) return 0;
  if (i == LB_CLEAR) {
    double k = 0, s[3] = {0};
    FOR(z, q.n) if (q.l[z].k == LB_CLEAR) {
      k += q.l[z].w;
      FOR(y, 3) s[y] += q.l[z].c[y];
    }
    FOR(y, 3) P->T[y] *= s[y] / k;
    P->o = vmad(c.P, c.Ng, -off);
    if (++P->clear > 32) return 0;
  }
  else {
    double p = bsdf_at(&q, c.I, w, c.Ng, f);
    if (p <= 0) return 0;
    FOR(z, 3) P->T[z] *= f[z] / p;
    P->pdf = p;
    P->from = c.P;
    P->ray = i == LB_DIFF || i == LB_BACK || i == LB_SHEEN ? 2 : 3;
    if (P->first == 1) P->first = 0;
    P->o = vmad(c.P, c.Ng, vdot(w, c.Ng) > 0 ? off : -off);
  }
  P->d = w;
  P->tmin = 0;
  if (P->b > 2) {                                             /* faint paths end early */
    double p = fmin(fmax(P->T[0], fmax(P->T[1], P->T[2])), 1);
    if (rnd1(&P->rn) >= p) return 0;
    FOR(z, 3) P->T[z] /= p;
  }
  P->b++;
  return 1;
#undef ADD
}
static void path(Th *h, Path *P) {
  const Render *r = h->r;
  for (int go = 1; go;) {
    double t = 1e30, u = 0, v = 0;
    int i = bv_hit(&r->b, P->o, P->d, P->tmin, &t, &u, &v, 0, P->ray);
    go = path_step(h, P, i, t, u, v);
  }
}
static void cam_ray(const View *v, int w, int h, double px, double py, double lu, double lv, V3 *o, V3 *d) {
  double x = (px / w * 2 - 1) * v->tx + v->ox, y = (1 - py / h * 2) * v->ty + v->oy;
  V3 p, q;
  if (v->ortho) {
    *o = mat_pt(&v->eye, v3(x, y, 0));
    *d = vnorm(mat_dir(&v->eye, v3(0, 0, -1)));
    return;
  }
  p = v3(0, 0, 0), q = v3(x, y, -1);
  if (v->lensr > 0) {
    double r = sqrt(lu) * v->lensr, a = lv * 2 * M_PI;
    p = v3(r * cos(a), r * sin(a), 0);
    q = vsub(vmul(q, v->focus), p);
  }
  *o = mat_pt(&v->eye, p), *d = vnorm(mat_dir(&v->eye, q));
}
void mat_preview(Scene *s, const Mtl *m, V3 p, V3 n, V2 uv, float col[4], float *metal, float *rough, float emit[3]) {
  Cx c = {0};
  Bsdf b;
  double w = 0;
  Memo *mm = xalloc(sizeof *mm * (size_t)(m->nn + 1));
  c.s = s, c.m = m, c.P = c.L = c.G = p, c.N = c.Ng = c.I = n, c.uv = uv, c.memo = mm, c.hand = 1;
  if (!s) c.s = &(Scene) { .nim = 0 };
  onb(n, &c.T, &(V3) { 0, 0, 0 });
  FOR(i, 4) c.col[i] = 1;
  bsdf_of(&c, &b);
  FOR(i, 4) col[i] = 0;
  *metal = 0, *rough = .5f;
  FOR(i, b.n) {
    const Lobe *l = &b.l[i];
    if (l->k == LB_CLEAR) {
      col[3] += (float)((l->c[0] + l->c[1] + l->c[2]) / 3);
      continue;
    }
    if (l->k == LB_GGX) {
      double g = (l->f0[0] + l->f0[1] + l->f0[2]) / 3;
      if (l->w > w) w = l->w, *rough = (float)sqrt(l->a);
      if (g > .15) *metal = (float)fmax(*metal, (l->c[0] + l->c[1] + l->c[2]) / 3);
      if (g > .06) FOR(k, 3) col[k] += (float)(l->c[k] * l->f0[k]);
    }
    else if (l->k == LB_GLASS) {
      FOR(k, 3) col[k] += (float)l->c[k];
      col[3] += .6f;
      *rough = (float)sqrt(l->a);
    }
    else FOR(k, 3) col[k] += (float)l->c[k];
  }
  col[3] = CLAMP(1 - col[3], 0, 1);
  FOR(i, 3) emit[i] = (float)b.e[i], col[i] = fminf(col[i], 1);
  free(mm);
}
/* the views without real light: one ray for each point, shaded from the eye */
static void plain(Th *h, V3 o, V3 d, double px, double out[4], int *id) {
  const Render *r = h->r;
  double t = 1e30, u, v, bg[3], at = r->v.near_, cov = 0, line[3] = {0};
  int i = -1, wire = r->style == ST_WIRE;
  Cx c;
  FOR(k, 3) bg[k] = .045;
  FOR(n, wire ? 48 : 1) {
    t = 1e30;
    i = bv_hit(&r->b, o, d, n ? at + eps_at(r, o, i) + at * 2e-7 : at, &t, &u, &v, 0, -1);
    if (i < 0) break;
    {
      const RT *q = &r->b.t[i];
      const TX *x = &r->x[q->id];
      V3 a = v3(q->a[0], q->a[1], q->a[2]), b = v3(q->b[0], q->b[1], q->b[2]);
      double A = vlen(vcross(a, b)), w = 1e30, pix = (r->v.ortho ? r->v.ty * 2 / r->h : t * r->v.ty * 2 / r->h) * px, sl = fmax(fabs(vdot(vnorm(vcross(a, b)), d)), .15);
      int sel = r->s->o[x->o].sel;
      if (*id < 0) *id = x->o;
      if (x->edge & 1) w = fmin(w, v * A / vlen(a));
      if (x->edge & 2) w = fmin(w, (1 - u - v) * A / vlen(vsub(b, a)));
      if (x->edge & 4) w = fmin(w, u * A / vlen(b));
      if (wire || (r->overlay == 2 && w < 1e29) || r->s->o[x->o].display == 1) {
        double l = CLAMP(1.1 - w / pix * sl, 0, 1);
        if (wire) {
          FOR(k, 3) line[k] += (1 - cov) * l * (sel ? (k == 0 ? .95 : k == 1 ? .35 : .05) : .55);
          cov += (1 - cov) * l;
          at = t;
          if (cov > .98) break;
          continue;
        }
      }
      hit_cx(h, i, u, v, d, 0, &c);
      {
        V3 L1 = vnorm(vadd(mat_dir(&r->v.eye, v3(-.45, .6, .65)), v3(0, 0, .25))), L2 = vnorm(mat_dir(&r->v.eye, v3(.8, -.1, .35)));
        double k1 = fmax(vdot(c.N, L1), 0), k2 = fmax(vdot(c.N, L2), 0), nv = fmax(vdot(c.N, c.I), 0), col[3] = { .8, .8, .8 }, rough = .5, me = 0, em[3] = {0}, al = 1;
        if (r->style == ST_MATERIAL && c.m) {
          float q4[4], m1, r1, e1[3];
          Bsdf bs;
          double sp = 0;
          bsdf_of(&c, &bs);
          h->next = c.next;
          col[0] = col[1] = col[2] = 0;
          (void)q4, (void)m1, (void)r1, (void)e1;
          FOR(z, bs.n) {
            const Lobe *l = &bs.l[z];
            if (l->k == LB_CLEAR) al -= l->c[1];
            else FOR(k, 3) col[k] += l->c[k] * (l->k == LB_GGX ? l->f0[k] : 1);
            if (l->k == LB_GGX && l->w > sp) sp = l->w, rough = sqrt(l->a), me = (l->f0[0] + l->f0[1] + l->f0[2]) / 3 > .15;
            if (l->k != LB_CLEAR && l->k != LB_GGX) c.N = l->n;
          }
          memcpy(em, bs.e, sizeof em);
          k1 = fmax(vdot(c.N, L1), 0), k2 = fmax(vdot(c.N, L2), 0);
          al = CLAMP(al, 0, 1);
        }
        else if (c.m) FOR(k, 3) col[k] = c.m->view[k];
        else FOR(k, 3) col[k] = .8 * c.o->color[k];
        {
          V3 H = vnorm(vadd(L1, c.I));
          double a2 = fmax(rough * rough, .02), s = ggx_d(a2, vdot(c.N, H)) * k1 * .35 * (me ? 1.6 : .04 / fmax(col[1], .04)), base = .16 + .72 * k1 + .22 * k2 + .12 * nv;
          if (me) base = .12 + .35 * k1 + .1 * k2 + .5 * pow(1 - nv, 3) + .25 * fmax(vdot(c.N, v3(0, 0, 1)), 0);
          FOR(k, 3) out[k] = (col[k] * (base + s) + em[k]) * al + bg[k] * (1 - al);
        }
        if (r->overlay && w < 1e29 && (r->overlay == 2 || r->s->o[x->o].display == 1)) {
          double l = CLAMP(1.1 - w / pix * sl, 0, 1) * .75;
          FOR(k, 3) out[k] = out[k] * (1 - l) + .01 * l;
        }
      }
      out[3] = 1;
      return;
    }
  }
  FOR(k, 3) out[k] = bg[k];
  if (r->overlay && fabs(d.z) > 1e-6) {                      /* the floor */
    double q = -o.z / d.z, g = 0;
    if (q > r->v.near_ && q < t) {
      V3 p = vmad(o, d, q);
      double pix = (r->v.ortho ? r->v.ty * 2 / r->h : q * r->v.ty * 2 / r->h) * px, st = pow(10, ceil(log10(fmax(pix * 12, 1e-6)))), gz = fabs(d.z), fade = exp(-q / (r->diag * 6 + 40));
      FOR(z, 2) {
        double s = z ? st * 10 : st;
        double ax = fabs(p.x / s - floor(p.x / s + .5)) * s / pix, ay = fabs(p.y / s - floor(p.y / s + .5)) * s / pix;
        g = fmax(g, fmax(CLAMP(1.2 - ax * sqrt(gz), 0, 1), CLAMP(1.2 - ay * sqrt(gz), 0, 1)) * (z ? 1 : CLAMP(st / pix / 12 - 1, 0, 1)) * .06);
      }
      FOR(k, 3) out[k] += g * fade;
      if (fabs(p.y) < pix * 1.2) out[0] += .35 * fade, out[1] += .02;
      if (fabs(p.x) < pix * 1.2) out[1] += .25 * fade, out[0] += .04;
    }
  }
  FOR(k, 3) out[k] = out[k] * (1 - cov) + line[k];
  out[3] = 1;
}
static void path_new(const Render *r, Path *P, int x, int y, int pass) {
  double u, v, a, b;
  memset(P, 0, sizeof *P);
  P->rn = (Rnd) { (uint32_t)pass, hash3(x, y, 12345), 0 };
  P->x = x, P->y = y, P->pass = pass, P->id = P->gi = -1, P->first = 1, P->pdf = -1;
  P->T[0] = P->T[1] = P->T[2] = 1;
  rnd2(&P->rn, &u, &v), rnd2(&P->rn, &a, &b);
  if (r->style == ST_RENDER) {                               /* a soft edge between the points of the picture */
    u = u < .5 ? sqrt(2 * u) - 1 : 1 - sqrt(2 - 2 * u), v = v < .5 ? sqrt(2 * v) - 1 : 1 - sqrt(2 - 2 * v);
    u = .5 + u * .8, v = .5 + v * .8;
  }
  cam_ray(&r->v, r->w, r->h, x + u, y + v, a, b, &P->o, &P->d);
  P->from = P->o, P->tmin = r->v.near_;
  P->rn.i += (uint32_t)(r->turn * r->samples);                    /* other light in each picture of a film, so that they add up */
}
static void path_done(Render *r, const Path *P) {
  size_t at = (size_t)P->y * (size_t)r->w + (size_t)P->x;
  if (P->pass < r->lit) {
    FOR(k, 4) if (isfinite(P->out[k])) r->acc[at * 4 + (size_t)k] += (float)P->out[k];
    if (r->albl) FOR(k, 3) r->albl[at * 3 + (size_t)k] += (float)P->alb[k];
  }
  if (r->alb) {
    FOR(k, 3) r->alb[at * 3 + (size_t)k] += (float)P->alb[k];
    r->nor[at * 3] += (float)P->nor.x, r->nor[at * 3 + 1] += (float)P->nor.y, r->nor[at * 3 + 2] += (float)P->nor.z;
  }
  if (!P->pass) {
    r->ids[at] = P->id;
    if (r->gi) r->gi[at] = P->gi, memcpy(r->gp + at * 3, P->gp, 12);
  }
}
static Th th_new(Render *r) {
  return (Th) { r, xalloc(sizeof(Memo) * (size_t)(r->maxn + 1)), 0, xalloc(sizeof(double) * (size_t)(r->nl + 3)) };
}
static int tile_n(const Render *r, int t) {                  /* points in a tile */
  int x = t % r->tx * TILE, y = t / r->tx * TILE;
  return (MIN(x + TILE, r->w) - x) * (MIN(y + TILE, r->h) - y);
}
static void *worker(void *p) {
  Render *r = p;
  Th h = th_new(r);
  int nt = r->tx * r->ty, j, total = nt * r->samples;
  while (clock_s() < r->until && (j = atomic_fetch_add(&r->job, 1)) < total) {
    int pass = j / nt, t = j % nt, x0 = t % r->tx * TILE, y0 = t / r->tx * TILE;
    for (int y = y0; y < MIN(y0 + TILE, r->h); y++) for (int x = x0; x < MIN(x0 + TILE, r->w); x++) {
        Path P;
        path_new(r, &P, x, y, pass);
        if (r->style == ST_RENDER) path(&h, &P);
        else plain(&h, P.o, P.d, 1, P.out, &P.id);
        path_done(r, &P);
      }
    atomic_fetch_add((atomic_int *)(void *)&r->cnt[t], tile_n(r, t));
  }
  free(h.mm), free(h.ch);
  return NULL;
}
static float tile_k(const Render *r, int t) {                /* from the sum to the mean */
  return r->cnt[t] ? (float)tile_n(r, t) / (float)r->cnt[t] : 0;
}
static int g_threads;                                        /* 0: a film takes one for each core, a still all there are */
void render_threads(int n) {
  g_threads = CLAMP(n, 0, 64);
}
static int g_device;                                         /* 1: only the processor */
void render_device(const char *name) {
  g_device = !strcmp(name, "cpu") || !strcmp(name, "CPU");
}
static void rows(const Render *r, void (*f)(void *, int), void *p) {      /* every row of the picture, by all threads */
  run_all(rows_work, &(Rows) { f, p, r->h, 0 }, r->nth);
}
/* ── the graphics card ─────────────────────────────────────────────── */
/* It follows whole paths (trace.h). The nodes of the materials are written as functions of its language, their numbers go into a
   table: materials that differ in numbers only share a function, and a film needs one program for all its pictures. Compute shaders
   need OpenGL 4.3: Linux (EGL, no window needed) and Windows. Everywhere else, and when anything goes wrong, the processor does it. */
#if (defined __linux__ && !defined __ANDROID__) || defined _WIN32
#define HAS_GPU 1
#include "trace.h"
#ifndef _WIN32
#include <dlfcn.h>
#define GLA
#else
#define GLA __stdcall
#endif
#define GL_FNS(F) \
  F(const unsigned char *, GetString, (unsigned)) F(void, GetInteger64v, (unsigned, int64_t *)) F(unsigned, GetError, (void)) F(unsigned, CreateShader, (unsigned)) \
  F(void, ShaderSource, (unsigned, int, const char *const *, const int *)) F(void, CompileShader, (unsigned)) F(void, DeleteShader, (unsigned)) F(unsigned, CreateProgram, (void)) \
  F(void, AttachShader, (unsigned, unsigned)) F(void, LinkProgram, (unsigned)) F(void, GetProgramiv, (unsigned, unsigned, int *)) F(void, GetProgramInfoLog, (unsigned, int, int *, char *)) \
  F(void, GetShaderInfoLog, (unsigned, int, int *, char *)) F(void, DeleteProgram, (unsigned)) F(void, UseProgram, (unsigned)) F(void, Uniform1i, (int, int)) F(void, GenBuffers, (int, unsigned *)) \
  F(void, BindBuffer, (unsigned, unsigned)) F(void, BufferData, (unsigned, ptrdiff_t, const void *, unsigned)) F(void, GetBufferSubData, (unsigned, ptrdiff_t, ptrdiff_t, void *)) \
  F(void, ClearBufferData, (unsigned, unsigned, unsigned, unsigned, const void *)) F(void, BindBufferBase, (unsigned, unsigned, unsigned)) F(void, DispatchCompute, (unsigned, unsigned, unsigned)) \
  F(void, MemoryBarrier_, (unsigned)) F(void, Finish, (void))
#define F(r, n, a) static r (GLA *gl_##n) a;
GL_FNS(F)
#undef F
enum { GPU_MAX = 4, SSBO = 0x90D2 };
typedef struct { void *dpy, *ctx, *win; unsigned prog, buf[6]; char *src, name[128]; uint64_t pix; double per; } Gpu;      /* pix: the pictures it holds; per: seconds for a tile */
static Gpu g_gpu[GPU_MAX];
static double g_gpu_least = 4e5;                             /* paths of a picture that is worth the way to the card */
static int g_ngpu = -1, g_gpu_done;                      /* g_gpu_done: pictures made */
static atomic_flag g_gpu_busy = ATOMIC_FLAG_INIT;            /* one picture at a time */

/* materials as functions */
typedef struct { uint32_t *p; int n; } Tab;                  /* numbers for the card */
static void tab_i(Tab *t, uint32_t x) {
  PUSH(t->p, t->n, x);
}
static void tab_f(Tab *t, double x) {
  float f = (float)x;
  uint32_t u;
  memcpy(&u, &f, 4), tab_i(t, u);
}
static void tab_v(Tab *t, V3 v) {
  tab_f(t, v.x), tab_f(t, v.y), tab_f(t, v.z);
}
static void tab_m(Tab *t, const Mat *m) {
  FOR(i, 12) tab_f(t, m->m[i / 4][i % 4]);
}
enum { G_CLEAR = 1, G_GLASS = 2, G_COAT = 4, G_SHEEN = 8, G_BACK = 16, G_IMAGES = 64 };       /* the table of pictures is at G_IMAGES of D */
typedef struct {
  const Scene *s;
  const Mtl *m;
  Tab par;                                                   /* its numbers */
  Buf fn, code;                                              /* functions it calls, and its own lines; @ stands for its number */
  int nv, nw, nb, uses, lobes, (*memo)[8];                   /* memo: 1 + the variable of each output, -1 while it is being written */
  const SkyT *sky;
  char *img;                                                 /* pictures that are needed */
} Gen;
typedef struct { char s[48]; } Expr;                           /* an expression */
static int gen_nd(Gen *g, int k, int out);
static Expr ex(const char *f, int i) {
  Expr e;
  snprintf(e.s, sizeof e.s, f, i);
  return e;
}
static Expr ex_num(Gen *g, double v) {
  tab_f(&g->par, v);
  return ex("P(%d)", g->par.n - 1);
}
static Expr ex4(Gen *g, const Node *n, int i) {
  if (n->in[i].from >= 0) return ex("v%d", gen_nd(g, n->in[i].from, n->in[i].out));
  FOR(k, 4) tab_f(&g->par, n->in[i].v[k]);
  return ex("P4(%d)", g->par.n - 4);
}
static Expr ex1(Gen *g, const Node *n, int i) {
  const Sock *s = &n->in[i];
  if (s->from < 0) return ex_num(g, s->v[0]);
  return ex(is_vec(g->m->n[s->from].type, s->out) ? "dot(v%d.xyz, vec3(1. / 3.))" : "dot(v%d.xyz, LUM)", gen_nd(g, s->from, s->out));
}
static Expr ex3(Gen *g, const Node *n, int i, const char *def) {
  return n->in[i].from < 0 ? ex(def, 0) : ex("v%d.xyz", gen_nd(g, n->in[i].from, n->in[i].out));
}
static int gen_nd(Gen *g, int k, int out) {                  /* the lines for one output of a node (see nd); the number of its variable */
  const Node *n = &g->m->n[k];
  int *mm = &g->memo[k][CLAMP(out, 0, 7)], id, o3 = MIN(out, 2);
  Buf t = {0};
#define E4(i) ex4(g, n, i).s
#define E1(i) ex1(g, n, i).s
#define E3(i, def) ex3(g, n, i, def).s
#define V(i) (int)n->v[i]
#define ALL(...) do { buf_str(&t, "vec4(vec3("), buf_fmt(&t, __VA_ARGS__), buf_str(&t, "), 1.)"); } while (0)
  if (*mm > 0) return *mm - 1;
  if (*mm < 0 || g->nv > 600) {                              /* a circle */
    buf_fmt(&g->code, "  vec4 v%d = vec4(0.);\n", g->nv);
    return g->nv++;
  }
  *mm = -1;
  switch (n->type) {
  case N_IMAGE: case N_ENV: {
    const Img *m = img_get(g->s, n->img);
    int i = 0, q;
    if (!m || !m->px) {
      buf_str(&t, n->type == N_IMAGE && n->img ? "vec4(1., 0., 1., 1.)" : "vec4(0., 0., 0., 1.)");
      break;
    }
    while (g->s->im[i] != m) i++;
    g->img[i] = 1;
    tab_i(&g->par, (uint32_t)(G_IMAGES + i * 3)), q = g->par.n - 1;
    if (n->type == N_ENV) buf_fmt(&t, "img_at(PI_(%d), env_uv(%s), 0, 0)", q, E3(0, "c.P"));
    else {
      Expr at = ex3(g, n, 0, V(2) ? "c.G" : "vec3(c.uv, 0.)");
      buf_fmt(&t, "img_at(PI_(%d), %s%s%s, %d, %d)", q, V(2) == 1 ? "box_uv(norm(c.N), " : V(2) >= 2 ? "round_uv(" : "(", at.s, V(2) == 1 ? ")" : V(2) == 2 ? ", true)" : V(2) > 2 ? ", false)" : ").xy", V(0), V(1));
      if (out == 1) buf_str(&t, ".wwww * vec4(1., 1., 1., 0.) + vec4(0., 0., 0., 1.)");
      else if (n->v[3]) {
        Buf z = {0};
        buf_fmt(&z, "srgb4(%s)", t.p), free(t.p), t = z;
      }
    }
    break;
  }
  case N_SKY: buf_fmt(&t, g->sky && g->sky->key == n ? "sky_at(norm(%s))" : "vec4(.3, .5, 1., 1.)", E3(0, "c.P")); break;
  case N_NOISE: {
    Expr a = ex3(g, n, 0, "c.G"), b = ex1(g, n, 1), c = ex1(g, n, 2), d = ex1(g, n, 3), e = ex1(g, n, 4), f = ex1(g, n, 5), h = ex1(g, n, 6);
    buf_fmt(&t, "noise(%s, %s, %s, %s, %s, %s, %s, %d, %s, %s, %d)", a.s, b.s, c.s, d.s, e.s, f.s, h.s, V(0), V(1) ? "true" : "false", V(2) == 3 ? "true" : "false", out);
    break;
  }
  case N_VORONOI: {
    Expr a = ex3(g, n, 0, "c.G"), b = ex1(g, n, 1), c = ex1(g, n, 2), d = ex1(g, n, 5);
    buf_fmt(&t, "voronoi(%s, %s, %s, sat(%s), %d, %d, %d, %d)", a.s, b.s, c.s, d.s, V(2), V(0), V(1), out);
    break;
  }
  case N_WAVE: {
    Expr a = ex3(g, n, 0, "c.G"), b = ex1(g, n, 1), c = ex1(g, n, 2), d = ex1(g, n, 3), e = ex1(g, n, 4), f = ex1(g, n, 5), h = ex1(g, n, 6);
    ALL("wave(%s, %s, %s, %s, %s, %s, %s, %d, %d, %d)", a.s, b.s, c.s, d.s, e.s, f.s, h.s, V(0), V(0) ? V(2) : V(1), V(3));
    break;
  }
  case N_CHECKER: {
    Expr a = ex3(g, n, 0, "c.G"), b = ex1(g, n, 3);
    if (out == 1) ALL("checker(%s * %s) ? 0. : 1.", a.s, b.s);
    else {
      Expr c = ex4(g, n, 1), d = ex4(g, n, 2);
      buf_fmt(&t, "checker(%s * %s) ? %s : %s", a.s, b.s, d.s, c.s);
    }
    break;
  }
  case N_GRADIENT: ALL("gradient(%s, %d)", E3(0, "c.G"), V(0)); break;
  case N_BRICK: {
    Expr v = ex3(g, n, 0, "c.G"), a = ex4(g, n, 1), b = ex4(g, n, 2), m = ex4(g, n, 3), sc = ex1(g, n, 4), ms = ex1(g, n, 5), sm = ex1(g, n, 6), bi = ex1(g, n, 7), w = ex1(g, n, 8), h = ex1(g, n, 9), of = ex_num(g, n->v[0]);
    buf_fmt(&t, "brick(%s * %s, %s.xyz, %s.xyz, %s.xyz, %s, %s, %s, %s, %s, %s, %d)", v.s, sc.s, a.s, b.s, m.s, ms.s, sm.s, bi.s, w.s, h.s, of.s, out);
    break;
  }
  case N_MAGIC: {
    Expr a = ex3(g, n, 0, "c.G"), b = ex1(g, n, 1), c = ex1(g, n, 2);
    buf_fmt(&t, "magic(%s * %s, %s, %d, %d)", a.s, b.s, c.s, V(0), out);
    break;
  }
  case N_WHITE: buf_fmt(&t, "white(%s, %d)", E3(0, "c.G"), out); break;
  case N_COORD: buf_str(&t, out == 0 ? "vec4(c.G, 1.)" : out == 1 ? "vec4(c.N, 1.)" : out == 2 ? "vec4(c.uv, 0., 1.)" : out == 3 ? "vec4(c.L, 1.)" : out == 6 ? "vec4(reflect(-c.I, c.N), 1.)" : "vec4(c.P, 1.)"); break;
  case N_UVMAP: buf_str(&t, "vec4(c.uv, 0., 1.)"); break;
  case N_MAPPING: {
    Expr v = ex3(g, n, 0, "vec3(0.)"), a = ex4(g, n, 1), b = ex4(g, n, 2), c = ex4(g, n, 3);
    buf_fmt(&t, "vec4(mapping(%s, %s.xyz, %s.xyz, %s.xyz, %d), 1.)", v.s, a.s, b.s, c.s, V(0));
    break;
  }
  case N_RAMP: {
    Expr a = ex1(g, n, 0);
    if (n->nramp < 1) buf_fmt(&t, "vec4(sat(%s))", a.s);
    else {
      buf_fmt(&t, "ramp(q + %d, %d, %d, sat(%s))", g->par.n, n->nramp, V(0), a.s);
      FOR(i, n->nramp) FOR(j, 5) tab_f(&g->par, n->ramp[i][j]);
    }
    if (out == 1) buf_str(&t, ".wwww * vec4(1., 1., 1., 0.) + vec4(0., 0., 0., 1.)");
    break;
  }
  case N_MIX: case N_MIXRGB: {
    int rgb = n->type == N_MIXRGB, ty = rgb ? 2 : V(0), at = rgb ? 1 : ty == 2 ? 6 : ty == 0 ? 2 : 4;
    Expr f = ex1(g, n, 0), a = ty ? ex4(g, n, at) : ex1(g, n, 2), b = ty ? ex4(g, n, at + 1) : ex1(g, n, 3);
    const char *cl = rgb || V(2) ? "sat" : "";
    if (!ty) ALL("mix(%s, %s, %s(%s))", a.s, b.s, cl, f.s);
    else buf_fmt(&t, n->v[rgb ? 1 : 3] ? "sat3(blend(%d, %s(%s), %s, %s))" : "blend(%d, %s(%s), %s, %s)", rgb ? V(0) : ty == 2 ? V(1) : 0, cl, f.s, a.s, b.s);
    break;
  }
  case N_MATH: {
    Expr a = ex1(g, n, 0), b = ex1(g, n, 1), c = ex1(g, n, 2);
    ALL("%s(finite(math(%d, %s, %s, %s)))", V(1) ? "sat" : "", V(0), a.s, b.s, c.s);
    break;
  }
  case N_VMATH: {
    static const char map[] = { 0, 1, 2, 3, 0, 0, 0, 0, 0, 0, 9, 11, 12, 20, 21, 23, 24, 28, 29, 0, 4 };
    Expr x = ex4(g, n, 0), y = ex4(g, n, 1), z = ex4(g, n, 2);
    int o = V(0);
    if (o == 5) ALL("dot(%s.xyz, %s.xyz)", x.s, y.s);
    else if (o == 6) ALL("distance(%s.xyz, %s.xyz)", x.s, y.s);
    else if (o == 7) ALL("length(%s.xyz)", x.s);
    else if (o == 4) buf_fmt(&t, "vec4(cross(%s.xyz, %s.xyz), 1.)", x.s, y.s);
    else if (o == 8) buf_fmt(&t, "vec4(%s.xyz * %s, 1.)", x.s, E1(3));
    else if (o == 9) buf_fmt(&t, "vec4(norm(%s.xyz), 1.)", x.s);
    else if (o == 19) buf_fmt(&t, "vec4(reflect(%s.xyz, norm(%s.xyz)), 1.)", x.s, y.s);
    else {
      buf_str(&t, "vec4(");
      FOR(i, 3) buf_fmt(&t, "math(%d, %s.%c, %s.%c, %s.%c), ", map[CLAMP(o, 0, COUNT(map) - 1)], x.s, 'x' + i, y.s, 'x' + i, z.s, 'x' + i);
      buf_str(&t, "1.)");
    }
    break;
  }
  case N_RANGE: {
    Expr e[6];
    FOR(i, 6) e[i] = ex1(g, n, i);
    ALL("range(%s, %s, %s, %s, %s, %s, %d, %s)", e[0].s, e[1].s, e[2].s, e[3].s, e[4].s, e[5].s, V(1), V(0) ? "true" : "false");
    break;
  }
  case N_CLAMP: {
    Expr a = ex1(g, n, 0), b = ex1(g, n, 1), c = ex1(g, n, 2);
    ALL("min(max(%s, %s), %s)", a.s, b.s, c.s);
    break;
  }
  case N_RGB: {
    Sock z = n->in[0];
    FOR(k_, 4) tab_f(&g->par, z.v[k_]);
    buf_fmt(&t, "P4(%d)", g->par.n - 4);
    break;
  }
  case N_VALUE: ALL("%s", ex_num(g, n->in[0].v[0]).s); break;
  case N_BW: ALL("%s", E1(0)); break;
  case N_SEPXYZ: ALL("%s.%c", E4(0), 'x' + o3); break;
  case N_COMBXYZ: case N_COMBCOL: case N_COMBRGB: {
    Expr a = ex1(g, n, 0), b = ex1(g, n, 1), c = ex1(g, n, 2);
    buf_fmt(&t, "vec4(%s(vec3(%s, %s, %s)), 1.)", n->type == N_COMBCOL && n->v[0] ? "hsv_rgb" : "", a.s, b.s, c.s);
    break;
  }
  case N_SEPCOL: case N_SEPRGB: ALL("%s(%s.xyz).%c", n->type == N_SEPCOL && n->v[0] ? "rgb_hsv" : "", E4(0), 'x' + o3); break;
  case N_HSV: {
    Expr h = ex1(g, n, 0), s = ex1(g, n, 1), v = ex1(g, n, 2), f = ex1(g, n, 3), a = ex4(g, n, 4);
    buf_fmt(&t, "hsv_node(%s, %s, %s, %s, %s)", a.s, h.s, s.s, v.s, f.s);
    break;
  }
  case N_INVERT: {
    Expr f = ex1(g, n, 0), a = ex4(g, n, 1);
    buf_fmt(&t, "vec4(mix(%s.xyz, 1. - %s.xyz, %s), %s.w)", a.s, a.s, f.s, a.s);
    break;
  }
  case N_BRIGHT: {
    Expr a = ex4(g, n, 0), f = ex1(g, n, 1), h = ex1(g, n, 2);
    buf_fmt(&t, "vec4(max((1. + %s) * %s.xyz + %s - %s * .5, 0.), %s.w)", h.s, a.s, f.s, h.s, a.s);
    break;
  }
  case N_GAMMA: {
    Expr a = ex4(g, n, 0), f = ex1(g, n, 1);
    buf_fmt(&t, "vec4(pow(max(%s.xyz, 0.), vec3(%s)), %s.w)", a.s, f.s, a.s);
    break;
  }
  case N_CURVES: buf_str(&t, E4(1)); break;
  case N_REROUTE: buf_str(&t, E4(0)); break;
  case N_BLACKBODY: buf_fmt(&t, "vec4(blackbody(%s), 1.)", E1(0)); break;
  case N_BUMP: {                                             /* the height is a function of its own, asked at three places */
    Expr N = ex3(g, n, 4, "c.N");
    if (n->in[3].from < 0) buf_fmt(&t, "vec4(%s, 1.)", N.s);
    else {
      Expr s = ex1(g, n, 0), d = ex1(g, n, 1), h;
      Gen in = *g;
      int i = in.nb++;
      in.code = (Buf) {0}, in.memo = xalloc(sizeof *in.memo * (size_t)g->m->nn);
      FOR(z, g->m->nn) FOR(y, 8) if (g->memo[z][y] < 0) in.memo[z][y] = -1;
      h = ex1(&in, n, 3);
      buf_fmt(&in.fn, "float b@_%d(in Cx c, int q) {\n%s  return %s;\n}\n", i, in.code.p ? in.code.p : "", h.s);
      free(in.code.p), free(in.memo);
      g->fn = in.fn, g->par = in.par, g->nb = in.nb, g->nv = in.nv;
      buf_fmt(&t, "vec4(bent(%s, c.T, %s * %s * %s, bump_e(c), b@_%d(c, q)", N.s, s.s, d.s, n->v[0] ? "-1." : "1.", i);
      FOR(z, 2) buf_fmt(&t, ", b@_%d(nudge(c, bump_%c(%s, c.T) * bump_e(c), vec2(%s)), q)", i, 'x' + z, N.s, z ? "0., bump_e(c) * c.hand" : "bump_e(c), 0.");
      buf_str(&t, "), 1.)");
    }
    break;
  }
  case N_NORMALMAP: {
    Expr f = ex1(g, n, 0), a = ex4(g, n, 1);
    buf_fmt(&t, "vec4(nmap(c, %s.xyz, %s, %d), 1.)", a.s, f.s, V(0));
    break;
  }
  case N_FRESNEL: {
    Expr f = ex1(g, n, 0), a = ex3(g, n, 1, "c.N");
    ALL("fresnel(dot(c.I, %s), c.back != 0 ? 1. / max(%s, 1.00001) : max(%s, 1.00001))", a.s, f.s, f.s);
    break;
  }
  case N_LAYER: {
    Expr f = ex1(g, n, 0), a = ex3(g, n, 1, "c.N");
    buf_fmt(&t, "layer(%s, dot(c.I, %s), c.back, %d)", f.s, a.s, out);
    break;
  }
  case N_GEOMETRY:
    if (out < 5) buf_fmt(&t, "vec4(c.%s, 1.)", (const char *[]) { "P", "N", "T", "Ng", "I" }[out]);
    else ALL("%s", out == 6 ? "float(c.back)" : out == 8 ? "h01(c.isl, c.o < 0 ? 0 : H(H(12) + c.o * 40 + 22), 3, 1)" : ".5");
    break;
  case N_OBJINFO: buf_fmt(&t, "obj_info(c, %d)", out); break;
  case N_VCOLOR: case N_ATTRIBUTE: buf_str(&t, (n->type == N_VCOLOR && out == 1) || out == 3 ? "vec4(c.col.www, 1.)" : "c.col"); break;
  case N_PATH: ALL("c.ray == %d ? 1. : 0.", out); break;
  default: buf_str(&t, "vec4(0., 0., 0., 1.)");
  }
  id = g->nv++;
  buf_fmt(&g->code, "  vec4 v%d = %s;\n", id, t.p);
  free(t.p);
  *mm = id + 1;
  return id;
}
static void gen_sh(Gen *g, int k, int w, int deep) {         /* a shader (see shade_); w: the variable of its weight */
  const Node *n;
  Buf *o = &g->code;
  if (k < 0 || k >= g->m->nn || deep > 20) return;
  n = &g->m->n[k];
#define NOT(i, x) (n->in[i].from >= 0 || n->in[i].v[0] != (x))
  switch (n->type) {
  case N_REROUTE: gen_sh(g, n->in[0].from, w, deep + 1); return;
  case N_MIXSH: {
    Expr f = ex1(g, n, 0);
    int a = ++g->nw, b = ++g->nw;
    buf_fmt(o, "  vec3 w%d = w%d * (1. - sat(%s)), w%d = w%d * sat(%s);\n", a, w, f.s, b, w, f.s);
    gen_sh(g, n->in[1].from, a, deep + 1), gen_sh(g, n->in[2].from, b, deep + 1);
    return;
  }
  case N_ADDSH: gen_sh(g, n->in[0].from, w, deep + 1), gen_sh(g, n->in[1].from, w, deep + 1); return;
  case N_EMISSION: case N_BACKGROUND: {
    Expr a = ex4(g, n, 0), f = ex1(g, n, 1);
    buf_fmt(o, "  em += w%d * max(%s.xyz, 0.) * %s;\n", w, a.s, f.s);
    return;
  }
  case N_DIFFUSE: case N_SSS: case N_TRANSLUCENT: case N_TRANSPARENT: {
    int ty = n->type;
    Expr a = ex4(g, n, 0), N = ty == N_TRANSPARENT ? ex("c.N", 0) : ex3(g, n, ty == N_SSS ? 3 : ty == N_DIFFUSE ? 2 : 1, "c.N");
    g->lobes++, g->uses |= ty == N_TRANSPARENT ? G_CLEAR : ty == N_TRANSLUCENT ? G_BACK : 0;
    buf_fmt(o, ty == N_TRANSPARENT ? "  lobe(%d, w%d, max(%s.xyz, 0.), %s);\n" : "  lobe(%d, w%d, max(%s.xyz, 0.), toward(c, %s));\n", ty == N_TRANSPARENT ? 3 : ty == N_TRANSLUCENT ? 4 : 0, w, a.s, N.s);
    return;
  }
  case N_GLOSSY: {
    Expr a = ex4(g, n, 0), r = ex1(g, n, 1), N = ex3(g, n, 4, "c.N");
    g->lobes++;
    buf_fmt(o, "  glossy(c, w%d, max(%s.xyz, 0.), %s, toward(c, %s));\n", w, a.s, r.s, N.s);
    return;
  }
  case N_GLASS: case N_REFRACT: {
    Expr a = ex4(g, n, 0), r = ex1(g, n, 1), i = ex1(g, n, 2), N = ex3(g, n, 3, "c.N");
    g->lobes++, g->uses |= G_GLASS;
    buf_fmt(o, "  glass(c, w%d, max(%s.xyz, 0.), sat(%s), %s, toward(c, %s), %d);\n", w, a.s, r.s, i.s, N.s, n->type == N_GLASS);
    return;
  }
  case N_PRINCIPLED: {
    static const struct { signed char k, col; } a[] = { { KS_BASE, 1 }, { KS_METAL }, { KS_ROUGH }, { KS_IOR }, { KS_ALPHA }, { KS_SPEC }, { KS_SPECT, 1 }, { KS_TRANS }, { KS_COAT }, { KS_COATR }, { KS_COATI }, { KS_COATT, 1 }, { KS_SHEEN }, { KS_SHEENR }, { KS_SHEENT, 1 }, { KS_EMIT, 1 }, { KS_EMITS } };
    Expr N = ex3(g, n, KS_NORMAL, "c.N"), e[COUNT(a)];
    int cl = NOT(KS_ALPHA, 1), gl = NOT(KS_TRANS, 0), co = NOT(KS_COAT, 0), sh = NOT(KS_SHEEN, 0);
    g->lobes += 2 + NOT(KS_METAL, 0) + cl + gl + co + sh;
    g->uses |= (cl ? G_CLEAR : 0) | (gl ? G_GLASS : 0) | (co ? G_COAT : 0) | (sh ? G_SHEEN : 0);
    FOR(i, (int)COUNT(a)) e[i] = a[i].col ? ex4(g, n, a[i].k) : ex1(g, n, a[i].k);
    buf_fmt(o, "  principled(c, w%d, toward(c, %s)", w, N.s);
    FOR(i, (int)COUNT(a)) buf_fmt(o, a[i].col ? ", max(%s.xyz, 0.)" : ", %s", e[i].s);
    buf_str(o, ");\n");
    return;
  }
  default: buf_fmt(o, "  em += w%d * max(v%d.xyz, 0.);\n", w, gen_nd(g, k, 0));
  }
#undef NOT
}
#undef E4
#undef E1
#undef E3
#undef V
#undef ALL
static uint16_t half_(float f) {
  uint32_t u, s;
  int e;
  memcpy(&u, &f, 4), s = u >> 16 & 0x8000, e = (int)(u >> 23 & 255) - 112, u &= 0x7FFFFF;
  if (e >= 31) return (uint16_t)(s | 0x7BFF);                /* the brightest there is */
  if (e < -10) return (uint16_t)s;
  if (e <= 0) return (uint16_t)(s + ((u | 0x800000) >> (14 - e)) + ((u | 0x800000) >> (13 - e) & 1));
  s |= (uint32_t)e << 10 | u >> 13;
  return (uint16_t)MIN(s + (u >> 12 & 1), (s & 0x8000) | 0x7BFFu);
}
typedef struct { char *src; Tab d; float *t, *x; uint16_t *pix; size_t npix; uint64_t key; } GScene;       /* what the card gets */
static void gscene_free(GScene *g) {
  free(g->src), free(g->d.p), free(g->t), free(g->x), free(g->pix);
  memset(g, 0, sizeof *g);
}
static void gpu_scene(const Render *r, GScene *g) {
  static const struct { int f; const char *w; } use[] = { { G_CLEAR, "CLEAR" }, { G_GLASS, "GLASS" }, { G_COAT, "COAT" }, { G_SHEEN, "SHEEN" }, { G_BACK, "BACK" } };
  const Scene *s = r->s;
  Tab d = {0}, mat = {0}, par = {0};
  Buf fn = {0}, sw = {0}, o = {0}, *body = xalloc(sizeof *body * (size_t)(s->nm + 2));
  int nb = 0, uses = 0, most = 2, col = 0, at[8], nt = r->b.nt;
  char *img = xalloc((size_t)s->nim + 1);
  memset(g, 0, sizeof *g);
  for (int i = -2; i < s->nm; i++) if (i == -1) tab_i(&mat, 0), tab_i(&mat, 0);
    else {                                                   /* a function for each kind of material */
      Gen q = { .s = s, .m = i < 0 ? &s->world : &s->m[i], .img = img, .sky = i < 0 && r->sky.t ? &r->sky : NULL };
      Buf b = {0};
      int k = 0;
      q.memo = xalloc(sizeof *q.memo * (size_t)(q.m->nn + 1));
      gen_sh(&q, out_node(q.m, i < 0 ? N_WOUTPUT : N_OUTPUT), 0, 0);
      buf_fmt(&b, "%svoid m@(in Cx c, int q) {\n  vec3 w0 = vec3(1.);\n%s}\n", q.fn.p ? q.fn.p : "", q.code.p ? q.code.p : "");
      while (k < nb && (!k || strcmp(body[k].p, b.p))) k++;
      if (k == nb) body[nb++] = b;
      else free(b.p);
      tab_i(&mat, (uint32_t)k + 1), tab_i(&mat, (uint32_t)par.n);
      FOR(z, q.par.n) tab_i(&par, q.par.p[z]);
      if (i >= 0) uses |= q.uses, most = MAX(most, q.lobes);
      free(q.memo), free(q.fn.p), free(q.code.p), free(q.par.p);
    }
  FOR(k, nb) {                                               /* the first one is the world */
    for (const char *p = body[k].p; *p; p++) if (*p == '@') buf_fmt(&fn, "%d", k + 1);
      else buf_add(&fn, p, 1);
    if (k) buf_fmt(&sw, "  case %d: m%d(c, q); break;\n", k + 1, k + 1);
    free(body[k].p);
  }
  buf_fmt(&o, "#version 430\n#define NL %d\n#define DEEP %d\n", MIN(most, NLOBE), (MAX(r->b.deep2, 1) + 9) & ~7);
  FOR(i, (int)COUNT(use)) if (uses & use[i].f) buf_fmt(&o, "#define %s\n", use[i].w);
  if (r->ne) buf_str(&o, "#define LTRI\n");
  if (r->envk) buf_str(&o, "#define ENVK\n");
  buf_str(&o, trace_head), buf_str(&o, "#define P(i) F(q + (i))\n#define P4(i) vec4(F3(q + (i)), F(q + (i) + 3))\n#define PI_(i) H(q + (i))\n"), buf_str(&o, trace_nodes), buf_str(&o, fn.p ? fn.p : "");
  buf_str(&o, "#define mat_world m1\n");
  buf_fmt(&o, "void mat_eval(in Cx c, int k, int q) {\n  switch (k) {\n  case 0: lobe(0, vec3(1. - spec_lobe(c, vec3(1.), vec3(.04), 1., .5, c.N)), vec3(.8), c.N); break;\n%s  }\n}\n", sw.p ? sw.p : "");
  buf_str(&o, trace_main);
  g->src = o.p;
  free(fn.p), free(sw.p), free(body);
  /* the numbers: G_IMAGES of them are the head, see H() in trace.h */
  FOR(i, G_IMAGES + s->nim * 3) tab_i(&d, 0);
  at[0] = d.n;                                               /* objects, 40 each */
  FOR(i, s->no) {
    const Obj *b = &s->o[i];
    tab_m(&d, &r->inv[i]), tab_v(&d, r->lo[i]), tab_v(&d, r->span[i]);
    FOR(k, 4) tab_f(&d, b->color[k]);
    tab_i(&d, (uint32_t)b->id), tab_i(&d, 0), tab_m(&d, &b->world);
    FOR(k, 4) tab_i(&d, 0);
  }
  at[1] = d.n;                                               /* lamps, 24 each */
  FOR(i, r->nl) {
    const Lamp *l = &r->l[i];
    tab_i(&d, (uint32_t)l->k), tab_i(&d, (uint32_t)l->disc), tab_i(&d, (uint32_t)l->seen), tab_v(&d, l->p), tab_v(&d, l->x), tab_v(&d, l->y), tab_v(&d, l->n);
    FOR(k, 3) tab_f(&d, l->c[k]);
    tab_f(&d, l->area), tab_f(&d, l->r), tab_f(&d, 2 * sq_(sin(l->r / 2))), tab_f(&d, l->cs), tab_f(&d, l->bl), tab_f(&d, l->pw);
  }
  at[2] = d.n;                                               /* glowing triangles */
  FOR(i, r->ne) tab_f(&d, r->et[i].a), tab_i(&d, (uint32_t)r->et[i].t);
  at[3] = d.n;                                               /* the surroundings: where it is bright */
  if (r->ec) FOR(i, EH * (EW + 1)) tab_f(&d, r->ec[i]);
  at[4] = d.n;
  if (r->er) FOR(i, EH + 1) tab_f(&d, r->er[i]);
  at[5] = d.n;                                               /* materials: function, numbers */
  FOR(i, mat.n / 2) tab_i(&d, mat.p[i * 2]), tab_i(&d, mat.p[i * 2 + 1] + (uint32_t)(at[5] + mat.n));
  FOR(i, par.n) tab_i(&d, par.p[i]);
  at[6] = d.n;
  if (r->sky.t) FOR(i, 3 * SKYW * SKYH) tab_f(&d, r->sky.t[i]);
  at[7] = d.n;
  FOR(i, 128) tab_i(&d, sobol2[i / 16][i % 16]);
  FOR(i, nt) col |= s->o[r->x[r->b.t[i].id].o].ev->col != NULL;
  if (col) {                                                 /* where the corners of the face of each triangle are, 7 each: place, colour */
    int c0 = col = d.n, *seen = xalloc(sizeof(int) * (size_t)(s->no + 1)), tot = 0;
    FOR(i, s->no) if (s->o[i].ev && s->o[i].ev->col) seen[i] = tot, tot += s->o[i].ev->nc;
    FOR(i, nt) {
      const TX *x = &r->x[r->b.t[i].id];
      const PMesh *m = s->o[x->o].ev;
      tab_i(&d, m->col ? (uint32_t)(c0 + nt * 2 + (seen[x->o] + m->fo[x->f]) * 7) : 0), tab_i(&d, m->col ? (uint32_t)FN(m, x->f) : 0);
    }
    FOR(i, s->no) if (s->o[i].ev && s->o[i].ev->col) FOR(c, s->o[i].ev->nc) {
      tab_v(&d, s->o[i].ev->v[s->o[i].ev->c[c]]);
      FOR(k, 4) tab_f(&d, s->o[i].ev->col[c * 4 + k]);
    }
    free(seen);
  }
  {
    const View *v = &r->v;
    Tab h = {0};
    const int head[] = { r->w, r->h, r->tx, r->samples, r->lit, s->set.bounces, r->turn, r->nl, r->ne, r->envk, s->set.transparent, r->albl ? 20 : 12, at[0], at[1], at[2], at[3], at[4], at[5], col, at[6] };
    FOR(i, (int)COUNT(head)) tab_i(&h, (uint32_t)head[i]);
    tab_f(&h, v->tx), tab_f(&h, v->ty), tab_i(&h, (uint32_t)at[7]), tab_f(&h, v->ox), tab_f(&h, v->oy), tab_i(&h, v->ortho != 0), tab_f(&h, v->lensr), tab_f(&h, v->focus), tab_m(&h, &v->eye);
    tab_f(&h, r->ne ? r->epw : 0), tab_f(&h, r->envk ? r->esum : 0), tab_i(&h, r->sky.t != NULL), tab_v(&h, r->sky.sun), tab_i(&h, r->albl != NULL), tab_f(&h, v->near_), tab_f(&h, r->ne ? r->et[r->ne - 1].a : 1), tab_i(&h, (uint32_t)r->b.lit);
    memcpy(d.p, h.p, 4 * (size_t)h.n), free(h.p);
  }
  g->key = 1;                                                /* pictures as half floats */
  FOR(i, s->nim) if (img[i]) {
    const Img *m = s->im[i];
    size_t n = (size_t)m->w * (size_t)m->h * 4;
    const uint32_t *p = (const uint32_t *)(const void *)m->px;
    d.p[G_IMAGES + i * 3] = (uint32_t)(g->npix / 4), d.p[G_IMAGES + i * 3 + 1] = (uint32_t)m->w, d.p[G_IMAGES + i * 3 + 2] = (uint32_t)m->h;
    g->pix = xrealloc(g->pix, 2 * (g->npix + n));
    for (size_t k = 0; k < n; k++) g->key = (g->key ^ p[k]) * 0x9E3779B97F4A7C15ull, g->key ^= g->key >> 29, g->pix[g->npix + k] = half_(m->px[k]);
    g->npix += n;
  }
  g->d = d;
  g->t = xalloc(48 * (size_t)(nt + 1)), g->x = xalloc(64 * (size_t)(nt + 1));
  FOR(i, nt) {
    const RT *q = &r->b.t[i];
    const TX *x = &r->x[q->id];
    float *t = g->t + i * 12, *y = g->x + i * 16;
    int k[3] = { (r->b.op[i] ? 1 : 0) | (r->te[i] >= 0 ? 2 : 0) | (r->b.skip ? r->b.skip[i] << 2 : 0), x->o, x->m };
    FOR(z, 3) t[z] = q->p[z], t[4 + z] = q->a[z], t[8 + z] = q->b[z], memcpy(t + z * 4 + 3, &k[z], 4);
    memcpy(y, x->n, 36), memcpy(y + 9, x->uv, 24), y[15] = x->isl;
  }
  free(mat.p), free(par.p), free(img);
}
static int gpu_on(Gpu *g);
static void gpu_off(Gpu *g);
static int gpu_make(Gpu *g, void *(*get)(const char *)) {
#define F(r, n, a) if (!(*(void **)&gl_##n = get(!strcmp(#n, "MemoryBarrier_") ? "glMemoryBarrier" : "gl" #n))) return 0;
  GL_FNS(F)
#undef F
  snprintf(g->name, sizeof g->name, "%s", (const char *)gl_GetString(0x1F01));
  if (strstr(g->name, "llvmpipe") || strstr(g->name, "softpipe") || strstr(g->name, "SwiftShader") || strstr(g->name, "GDI Generic")) return 0;      /* no card at all */
  gl_GenBuffers(6, g->buf);
  return !gl_GetError();
}
static int gpu_prog(Gpu *g, const char *src) {               /* the program for these materials, kept for the next picture */
  int ok = 0;
  unsigned sh;
  if (g->src && !strcmp(g->src, src)) return 1;
  if (g->prog) gl_DeleteProgram(g->prog);
  sh = gl_CreateShader(0x91B9), gl_ShaderSource(sh, 1, &src, NULL), gl_CompileShader(sh);
  g->prog = gl_CreateProgram(), gl_AttachShader(g->prog, sh), gl_LinkProgram(g->prog), gl_GetProgramiv(g->prog, 0x8B82, &ok);
  if (!ok && getenv("B3D_LOG")) {
    char t[2000] = "";
    gl_GetShaderInfoLog(sh, sizeof t, NULL, t);
    fprintf(stderr, "b3D: %s\n%s\n", g->name, t);
  }
  gl_DeleteShader(sh);
  free(g->src), g->src = NULL;
  if (ok) g->src = strcpy(xalloc(strlen(src) + 1), src);
  return ok;
}
#ifndef _WIN32
static struct { void *(*addr)(const char *); unsigned (*current)(void *, void *, void *, void *); unsigned (*api)(unsigned); } egl;
static int gpu_on(Gpu *g) { return egl.api(0x30A2) && egl.current(g->dpy, NULL, NULL, g->ctx); }
static void gpu_off(Gpu *g) { egl.current(g->dpy, NULL, NULL, NULL); }
static void gpu_find(void) {
  void *so = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL), *dev[16];
  int nd = 0;
  unsigned (*devs)(int, void **, int *), (*init)(void *, int *, int *);
  void *(*disp)(unsigned, void *, const int *), *(*make)(void *, void *, void *, const int *);
  if (!so) return;
  *(void **)&egl.addr = dlsym(so, "eglGetProcAddress"), *(void **)&egl.current = dlsym(so, "eglMakeCurrent"), *(void **)&egl.api = dlsym(so, "eglBindAPI");
  *(void **)&init = dlsym(so, "eglInitialize"), *(void **)&make = dlsym(so, "eglCreateContext");
  if (!egl.addr || !egl.current || !egl.api || !init || !make) return;
  *(void **)&devs = egl.addr("eglQueryDevicesEXT"), *(void **)&disp = egl.addr("eglGetPlatformDisplayEXT");
  if (!devs || !disp || !devs(16, dev, &nd)) return;
  FOR(i, nd) if (g_ngpu < GPU_MAX) {
    static const int at[] = { 0x3098, 4, 0x30FB, 3, 0x30FD, 1, 0x3038 };
    Gpu *g = &g_gpu[g_ngpu];
    memset(g, 0, sizeof *g);
    if (!(g->dpy = disp(0x313F, dev[i], NULL)) || !init(g->dpy, NULL, NULL) || !egl.api(0x30A2) || !(g->ctx = make(g->dpy, NULL, NULL, at)) || !gpu_on(g)) continue;
    if (gpu_make(g, egl.addr)) g_ngpu++;
    gpu_off(g);
  }
}
#else
static HMODULE g_gl32;
static int gpu_on(Gpu *g) { return wglMakeCurrent(g->dpy, g->ctx); }
static void gpu_off(Gpu *g) { (void)g, wglMakeCurrent(NULL, NULL); }
static void *wgl_addr(const char *n) {
  void *p = (void *)wglGetProcAddress(n);
  return p ? p : (void *)GetProcAddress(g_gl32, n);
}
static void gpu_find(void) {                                 /* the card of the desktop, with a window nobody sees */
  static const int at[] = { 0x2091, 4, 0x2092, 3, 0x9126, 1, 0 };
  PIXELFORMATDESCRIPTOR f = { sizeof f, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL, PFD_TYPE_RGBA, 24 };
  Gpu *g = &g_gpu[0];
  HGLRC a, (WINAPI *make)(HDC, HGLRC, const int *);
  memset(g, 0, sizeof *g);
  g_gl32 = LoadLibraryA("opengl32.dll");
  g->win = CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 8, 8, NULL, NULL, NULL, NULL);
  if (!g_gl32 || !g->win || !(g->dpy = GetDC(g->win)) || !SetPixelFormat(g->dpy, ChoosePixelFormat(g->dpy, &f), &f) || !(a = wglCreateContext(g->dpy))) return;
  wglMakeCurrent(g->dpy, a);
  *(void **)&make = (void *)wglGetProcAddress("wglCreateContextAttribsARB");
  g->ctx = make ? make(g->dpy, NULL, at) : NULL;
  wglMakeCurrent(NULL, NULL), wglDeleteContext(a);
  if (!g->ctx || !gpu_on(g)) return;
  if (gpu_make(g, wgl_addr)) g_ngpu++;
  gpu_off(g);
}
#endif
typedef struct Wave {
  GScene g;
  Render *r;
  atomic_int bad;
  int what;                                             /* what: 0 give the scene to the cards, 1 trace, 2 fetch the picture */
  atomic_int id, ready;
  pthread_t th;                                              /* for the first of it: a new program takes seconds, and the window has to go on */
  pthread_mutex_t mx;
} Wave;
static int gpu_load(Gpu *g, Wave *w) {                       /* the scene, to a card */
  const Render *r = w->r;
  const struct { const void *p; size_t n; } b[] = { { r->b.n, 32 * (size_t)r->b.nn }, { w->g.t, 48 * (size_t)r->b.nt }, { w->g.x, 64 * (size_t)r->b.nt }, { w->g.d.p, 4 * (size_t)w->g.d.n }, { w->g.pix, 2 * w->g.npix }, { NULL, (size_t)r->w * (size_t)r->h * (r->albl ? 80 : 48) } };
  int64_t cap = 0;
  if (!gpu_prog(g, w->g.src)) return 0;
  gl_GetInteger64v(0x90DE, &cap);
  FOR(i, 6) {
    if (i == 4 && g->pix == w->g.key) continue;
    if ((int64_t)b[i].n > cap) return 0;
    gl_BindBuffer(SSBO, g->buf[i]), gl_BufferData(SSBO, (ptrdiff_t)MAX(b[i].n, 16), b[i].n ? b[i].p : NULL, i == 5 ? 0x88EA : 0x88E4);
  }
  g->pix = w->g.key;
  gl_ClearBufferData(SSBO, 0x8236, 0x8D94, 0x1405, &(uint32_t) { 0 });      /* the last one bound: the picture */
  return !gl_GetError();
}
static void gpu_trace(Gpu *g, Render *r) {                   /* until the time is over, in pieces, so that the screen does not wait */
  int nt = r->tx * r->ty, all = nt * r->samples, j, k;
  double piece = r->until > 1e200 ? .15 : .03;               /* nobody waits at a window: longer pieces, as the card runs dry at the end of each. Never more than the tiles of the picture: sums are not atomic */
  gl_UseProgram(g->prog);
  FOR(i, 6) gl_BindBufferBase(SSBO, (unsigned)i, g->buf[i]);
  while (clock_s() < r->until && (j = atomic_fetch_add(&r->job, k = g->per > 0 ? (int)CLAMP(piece / g->per, 1, MIN(nt, 4000)) : MIN(nt, 8))) < all) {
    double t = clock_s();
    gl_Uniform1i(0, j), gl_DispatchCompute((unsigned)k * 16, 1, 1), gl_MemoryBarrier_(0x2000), gl_Finish();
    t = (clock_s() - t) / k;
    g->per = g->per > 0 ? g->per * .7 + t * .3 : t;
    for (int i = j; i < MIN(j + k, all); i++) atomic_fetch_add((atomic_int *)(void *)&r->cnt[i % nt], tile_n(r, i % nt));
  }
}
static void gpu_read(Gpu *g, Render *r, pthread_mutex_t *mx) {      /* what a card found is added to the picture, some rows at a time */
  int st = r->albl ? 20 : 12;
  size_t row = (size_t)r->w * (size_t)st;
  float *o = xalloc(4 * row * TILE);
  gl_BindBuffer(SSBO, g->buf[5]);
  for (int y = 0; y < r->h; y += TILE) {
    int m = MIN(TILE, r->h - y);
    gl_GetBufferSubData(SSBO, (ptrdiff_t)(4 * row * (size_t)y), (ptrdiff_t)(4 * row * (size_t)m), o);
    pthread_mutex_lock(mx);
    FOR(i, m * r->w) {
      const float *p = o + i * st;
      size_t at = (size_t)y * (size_t)r->w + (size_t)i;
      int id[2];
      FOR(k, 4) r->acc[at * 4 + (size_t)k] += p[k];
      FOR(k, 3) r->alb[at * 3 + (size_t)k] += p[4 + k], r->nor[at * 3 + (size_t)k] += p[8 + k];
      memcpy(id, p + 7, 4), memcpy(id + 1, p + 11, 4);
      if (id[0]) r->ids[at] = id[0] < 0 ? -1 : id[0] - 1;    /* 0: another one has the first pass */
      if (r->albl) FOR(k, 3) r->albl[at * 3 + (size_t)k] += p[12 + k];
      if (r->gi && id[1]) r->gi[at] = id[1] < 0 ? -1 : id[1] - 1, memcpy(r->gp + at * 3, p + 16, 12);
    }
    pthread_mutex_unlock(mx);
  }
  gl_ClearBufferData(SSBO, 0x8236, 0x8D94, 0x1405, &(uint32_t) { 0 });
  free(o);
}
static void *gpu_work(void *p) {                             /* a thread for each card, so that the contexts of the window are left alone */
  Wave *w = p;
  int i = atomic_fetch_add(&w->id, 1);
  Gpu *g = &g_gpu[i];
  if (!gpu_on(g)) {
    w->bad = 1;
    return NULL;
  }
  if (!w->what) w->bad = w->bad || !gpu_load(g, w);
  else if (w->what == 1) gpu_trace(g, w->r);
  else gpu_read(g, w->r, &w->mx);
  if (gl_GetError()) w->bad = 1;
  gpu_off(g);
  return NULL;
}
static void *gpu_look(void *p) {
  if (g_ngpu < 0) g_ngpu = 0, gpu_find();
  if (getenv("B3D_LOG")) FOR(i, g_ngpu) fprintf(stderr, "b3D: %s\n", g_gpu[i].name);
  return p;
}
static void wave_run(Wave *w, int what) {
  w->what = what, atomic_store(&w->id, 0);
  run_all(gpu_work, w, g_ngpu);
}
static void *wave_load(void *p) {
  Wave *w = p;
  wave_run(w, 0);
  gscene_free(&w->g);
  atomic_store(&w->ready, 1);
  return NULL;
}
static void wave_end(Render *r) {
  if (!r->wv) return;
  pthread_join(r->wv->th, NULL), pthread_mutex_destroy(&r->wv->mx);
  free(r->wv);
  r->wv = NULL, r->gpu = -1, atomic_flag_clear(&g_gpu_busy);
}
static void wave_sync(Render *r) {                           /* the picture as far as it is */
  if (r->wv && atomic_load(&r->wv->ready) && !r->wv->bad) wave_run(r->wv, 2);
}
static int wave_step(Render *r) {                            /* 0: not with a card */
  size_t n = (size_t)r->w * (size_t)r->h;
  int all = r->tx * r->ty * r->samples;
  Wave *w = r->wv;
  if (!r->gpu) {
    r->gpu = -1;
    if (r->style != ST_RENDER || !r->b.nt || (double)n * r->samples < g_gpu_least || g_device == 1 || g_ngpu == 0 || r->b.deep2 > 38 || atomic_flag_test_and_set(&g_gpu_busy)) return 0;
    if (g_ngpu < 0) run_all(gpu_look, NULL, 1);
    if (!g_ngpu) return atomic_flag_clear(&g_gpu_busy), 0;
    w = xalloc(sizeof *w);
    w->r = r, gpu_scene(r, &w->g), pthread_mutex_init(&w->mx, NULL);
    if (pthread_create(&w->th, NULL, wave_load, w)) return gscene_free(&w->g), free(w), atomic_flag_clear(&g_gpu_busy), 0;
    r->gpu = 1, r->wv = w;
  }
  if (r->gpu < 0) return 0;
  while (!atomic_load(&w->ready)) {
    if (clock_s() >= r->until) return 1;
#ifdef _WIN32
    Sleep(2);
#else
    usleep(2000);
#endif
  }
  if (!w->bad) wave_run(w, 1);
  if (!w->bad && atomic_load(&r->job) >= all) wave_sync(r);
  if (w->bad) {                                              /* once more from the start, without it */
    wave_end(r);
    memset(r->acc, 0, 16 * n), memset(r->alb, 0, 12 * n), memset(r->nor, 0, 12 * n), memset(r->cnt, 0, 4 * (size_t)(r->tx * r->ty));
    if (r->albl) memset(r->albl, 0, 12 * n);
    atomic_store(&r->job, 0);
    return 0;
  }
  if (atomic_load(&r->job) >= all) atomic_store(&r->job, all), g_gpu_done++, wave_end(r);      /* free for the next picture */
  return 1;
}
#else
static int wave_step(Render *r) { return (void)r, (void)g_device, 0; }
static void wave_end(Render *r) { (void)r; }
static void wave_sync(Render *r) { (void)r; }
#endif
void view_camera(Scene *s, const Obj *cam, int w, int h, View *v) {
  const Data *d = cam ? data_get(s, cam->data) : NULL;
  double a = (double)w / h, big;
  Mat m = cam ? cam->world : mat_id();
  V3 x = vnorm(v3(m.m[0][0], m.m[1][0], m.m[2][0])), y, z = vnorm(v3(m.m[0][2], m.m[1][2], m.m[2][2]));
  memset(v, 0, sizeof *v);
  y = vnorm(vcross(z, x)), x = vcross(y, z);
  FOR(r, 3) v->eye.m[r][0] = comp(x, r), v->eye.m[r][1] = comp(y, r), v->eye.m[r][2] = comp(z, r), v->eye.m[r][3] = m.m[r][3];
  if (!d || d->kind != D_CAMERA) {
    v->tx = .36 * fmin(a, 1), v->ty = v->tx / a, v->near_ = .001, v->far_ = 1000;
    return;
  }
  big = d->ortho ? d->ortho_scale / 2 : d->sensor / 2 / fmax(d->lens, .1);
  v->tx = a >= 1 ? big : big * a, v->ty = a >= 1 ? big / a : big;
  v->ox = d->shift[0] * 2 * big, v->oy = d->shift[1] * 2 * big;
  v->ortho = d->ortho, v->near_ = d->clip0, v->far_ = d->clip1;
  if (d->dof) {
    const Obj *f = obj_get(s, d->focus_obj);
    v->lensr = d->lens / 1000 / 2 / fmax(d->fstop, .1);
    v->focus = d->focus;
    if (f) v->focus = -vdot(z, vsub(v3(f->world.m[0][3], f->world.m[1][3], f->world.m[2][3]), v3(m.m[0][3], m.m[1][3], m.m[2][3])));
    v->focus = fmax(v->focus, .01);
  }
}
/* An outline is a second skin that only shows its back, and only to the camera: a mix of "transparent" and something else by numbers that
   are known beforehand. Light need not stop at it to find out that it is not there. */
static int known(const Mtl *m, const Sock *k, int back, int ray, int deep, double *v) {      /* the number that comes in, if it only hangs on the side and the ray */
  const Node *n;
  double a[3];
  *v = k->v[0];
  if (k->from < 0) return 1;
  if (k->from >= m->nn || deep > 8) return 0;
  n = &m->n[k->from];
  if (n->type == N_REROUTE) return known(m, &n->in[0], back, ray, deep + 1, v);
  if (n->type == N_GEOMETRY && k->out == 6) return *v = back, 1;
  if (n->type == N_PATH) return *v = ray == k->out, 1;
  if (n->type != N_MATH) return 0;
  if (n->v[0] == 2) FOR(i, 2) if (known(m, &n->in[i], back, ray, deep + 1, v) && *v == 0) return 1;      /* nothing times whatever a picture says */
  FOR(i, 3) if (!known(m, &n->in[i], back, ray, deep + 1, &a[i])) return 0;
  *v = math_((int)n->v[0], a[0], a[1], a[2]);
  if (!isfinite(*v)) *v = 0;
  if (n->v[1]) *v = CLAMP(*v, 0, 1);
  return 1;
}
static int not_there(const Mtl *m, int k, int back, int ray, int deep) {      /* nothing but clear, whatever else is in the material */
  const Node *n;
  double f;
  if (k < 0 || k >= m->nn || deep > 8) return 0;
  n = &m->n[k];
  if (n->type == N_REROUTE) return not_there(m, n->in[0].from, back, ray, deep + 1);
  if (n->type == N_TRANSPARENT) return n->in[0].from < 0 && n->in[0].v[0] == 1 && n->in[0].v[1] == 1 && n->in[0].v[2] == 1;
  if (n->type != N_MIXSH || !known(m, &n->in[0], back, ray, 0, &f)) return 0;
  return (f >= 1 || not_there(m, n->in[1].from, back, ray, deep + 1)) && (f <= 0 || not_there(m, n->in[2].from, back, ray, deep + 1));
}
static int skips(const Mtl *m) {                             /* a bit for each kind of ray (camera, shadow, diffuse, glossy): seen from the front, and 4 more from behind */
  int o = 0, k = out_node(m, N_OUTPUT);
  FOR(b, 2) FOR(q, 4) o |= not_there(m, k, b, q, 0) << (b * 4 + q);
  return o;
}
static int uses_clear(const Mtl *m) {
  FOR(i, m->nn) if (m->n[i].type == N_TRANSPARENT || (m->n[i].type == N_PRINCIPLED && (m->n[i].in[KS_ALPHA].from >= 0 || m->n[i].in[KS_ALPHA].v[0] < 1))) return 1;
  return 0;
}
Render *render_new(Scene *s0, const View *v, int w, int h, int style, int samples, int overlay) {
  Render *r = xalloc(sizeof *r);
  Scene *s;
  int nt = 0, *slot0, ns = 0;
  V3 blo = v3(1e300, 1e300, 1e300), bhi = vmul(blo, -1);
  double *em;
  g_render = style == ST_RENDER;
  s = r->s = scene_copy(s0);
  scene_update(s);
  g_render = 0;
  r->v = *v, r->w = w, r->h = h, r->style = style, r->samples = r->lit = MAX(samples, 1), r->overlay = overlay;
  r->tx = (w + TILE - 1) / TILE, r->ty = (h + TILE - 1) / TILE;
  r->acc = xalloc(16 * (size_t)w * (size_t)h), r->ids = xalloc(4 * (size_t)w * (size_t)h), r->cnt = xalloc(4 * (size_t)(r->tx * r->ty));
  if (style == ST_RENDER) r->alb = xalloc(12 * (size_t)w * (size_t)h), r->nor = xalloc(12 * (size_t)w * (size_t)h);
  r->inv = xalloc(sizeof(Mat) * (size_t)(s->no + 1)), r->lo = xalloc(sizeof(V3) * (size_t)(s->no + 1)), r->span = xalloc(sizeof(V3) * (size_t)(s->no + 1));
  r->clear = xalloc((size_t)s->nm + 1);
  slot0 = xalloc(sizeof(int) * (size_t)(s->no + 1));
  em = xalloc(sizeof(double) * (size_t)(s->nm + 1));
  r->maxn = s->world.nn;
  FOR(i, s->nm) {
    r->maxn = MAX(r->maxn, s->m[i].nn);
    r->clear[i] = (unsigned char)uses_clear(&s->m[i]);
    FOR(k, s->m[i].nn) {                                     /* how much it glows, roughly */
      const Node *n = &s->m[i].n[k];
      double c[3], st = 0;
      int a = n->type == N_EMISSION ? 0 : KS_EMIT, b = n->type == N_EMISSION ? 1 : KS_EMITS;
      if (n->type != N_EMISSION && n->type != N_PRINCIPLED) continue;
      FOR(z, 3) c[z] = n->in[a].from >= 0 ? .5 : n->in[a].v[z];
      st = n->in[b].from >= 0 ? 1 : n->in[b].v[0];
      em[i] += fmax(st, 0) * lum3(c);
    }
  }
  (void)ns;
  FOR(i, s->no) {
    const Obj *o = &s->o[i];
    const Data *d = data_get(s, o->data);
    int (*t)[4], n;
    float *nr;
    Mat it;
    V3 c[3], e;
    int *u;
    if (!o->ev || !o->ev->nf || !obj_shown(s, o, style == ST_RENDER)) continue;
    if (o->display == 2 && style != ST_RENDER) continue;
    mat_inv(&o->world, &r->inv[i]);
    it = r->inv[i];
    pm_bounds(o->ev, &r->lo[i], &e), e = vsub(e, r->lo[i]);
    r->span[i] = v3(e.x > 0 ? 1 / e.x : 0, e.y > 0 ? 1 / e.y : 0, e.z > 0 ? 1 / e.z : 0);
    n = pm_tris(o->ev, &t), nr = pm_shade(o->ev);
    r->b.t = xrealloc(r->b.t, sizeof(RT) * (size_t)(nt + n + 1)), r->x = xrealloc(r->x, sizeof(TX) * (size_t)(nt + n + 1));
    u = uf_new(o->ev->nv);
    FOR(e, o->ev->ne) uf_join(u, o->ev->e[e].a, o->ev->e[e].b);
    FOR(k, n) {
      RT *q = &r->b.t[nt];
      TX *x = &r->x[nt];
      const PMesh *m = o->ev;
      int f = t[k][3], sl = m->fm[f];
      if (m->ff[f] & HIDE && style != ST_RENDER) continue;
      memset(x, 0, sizeof *x);
      FOR(z, 3) {
        int cr = t[k][z];
        V3 a = v3(nr[cr * 3], nr[cr * 3 + 1], nr[cr * 3 + 2]);
        c[z] = mat_pt(&o->world, m->v[m->c[cr]]);
        a = vnorm(v3(it.m[0][0] * a.x + it.m[1][0] * a.y + it.m[2][0] * a.z, it.m[0][1] * a.x + it.m[1][1] * a.y + it.m[2][1] * a.z, it.m[0][2] * a.x + it.m[1][2] * a.y + it.m[2][2] * a.z));
        SET3(x->n + z * 3, a);
        if (m->uv) x->uv[z * 2] = (float)m->uv[cr].x, x->uv[z * 2 + 1] = (float)m->uv[cr].y;
        if (NEXTC(m, f, cr) == t[k][(z + 1) % 3]) x->edge |= (unsigned char)(z == 0 ? 1 : z == 1 ? 2 : 4);
      }
      if (vlen(vcross(vsub(c[1], c[0]), vsub(c[2], c[0]))) <= 0) continue;
      SET3(q->p, c[0]);
      SET3(q->a, vsub(c[1], c[0]));
      SET3(q->b, vsub(c[2], c[0]));
      FOR(z, 3) blo = v3(fmin(blo.x, c[z].x), fmin(blo.y, c[z].y), fmin(blo.z, c[z].z)), bhi = v3(fmax(bhi.x, c[z].x), fmax(bhi.y, c[z].y), fmax(bhi.z, c[z].z));
      q->id = nt;
      x->o = i, x->f = f, x->m = -1, x->isl = (short)uf_find(u, m->c[t[k][0]]);
      x->smooth = (m->ff[f] & SMOOTH) != 0;
      if (d && d->nmat) {
        const Mtl *mt = mat_get(s, d->mat[CLAMP(sl, 0, d->nmat - 1)]);
        if (mt) x->m = (int)(mt - s->m);
      }
      nt++;
    }
    free(t), free(nr), free(u);
  }
  free(slot0);
  r->b.nt = nt;
  r->diag = nt ? vdist(blo, bhi) : 1;
  if (style == ST_RENDER) {
    int *sk = xalloc(sizeof(int) * (size_t)(s->nm + 1)), some = 0;
    FOR(i, s->nm) some |= sk[i] = r->clear[i] ? skips(&s->m[i]) : 0;
    if (some) r->b.skip = xalloc((size_t)nt + 1);
    if (some) FOR(i, nt) {                                   /* which side is the front is said by the normals of the corners */
      const RT *q = &r->b.t[i];
      const TX *x = &r->x[q->id];
      int k = x->m < 0 ? 0 : sk[x->m], up = 0;
      V3 g;
      if (!k) continue;
      g = vcross(v3(q->a[0], q->a[1], q->a[2]), v3(q->b[0], q->b[1], q->b[2]));
      FOR(z, 3) {
        double d = g.x * x->n[z * 3] + g.y * x->n[z * 3 + 1] + g.z * x->n[z * 3 + 2];
        up += d > 0 ? 1 : d < 0 ? -1 : 0;
      }
      k = up == 3 ? k : up == -3 ? (k >> 4 & 15) | (k & 15) << 4 : (k & k >> 4 & 15) * 17;
      r->b.skip[i] = (unsigned char)k;
    }
    free(sk);
  }
  bv_make(&r->b);
  r->b.op = xalloc((size_t)nt + 1);
  FOR(i, nt) r->b.op[i] = (unsigned char)(r->x[r->b.t[i].id].m < 0 || !r->clear[r->x[r->b.t[i].id].m]);
  if (style == ST_RENDER) {
    double sum = 0;
    r->te = xalloc(sizeof(int) * (size_t)(nt + 1));
    FOR(i, nt) {
      const RT *q = &r->b.t[i];
      int m = r->x[q->id].m;
      ET e;
      r->te[i] = -1;
      if (m < 0 || em[m] <= 0) continue;
      sum += vlen(vcross(v3(q->a[0], q->a[1], q->a[2]), v3(q->b[0], q->b[1], q->b[2]))) / 2;
      r->epw += em[m] * vlen(vcross(v3(q->a[0], q->a[1], q->a[2]), v3(q->b[0], q->b[1], q->b[2]))) / 2;
      e = (ET) { sum, i };
      r->te[i] = r->ne;
      PUSH(r->et, r->ne, e);
    }
    r->epw = r->epw / fmax(r->diag * r->diag * .1, 1e-9) + (r->ne ? .05 : 0);
    FOR(i, s->no) {
      const Obj *o = &s->o[i];
      const Data *d = data_get(s, o->data);
      Lamp l = {0};
      V3 x, y, z;
      double k;
      if (!d || d->kind != D_LIGHT || !obj_shown(s, o, 1) || d->energy <= 0) continue;
      x = v3(o->world.m[0][0], o->world.m[1][0], o->world.m[2][0]), y = v3(o->world.m[0][1], o->world.m[1][1], o->world.m[2][1]), z = v3(o->world.m[0][2], o->world.m[1][2], o->world.m[2][2]);
      l.k = d->light, l.p = v3(o->world.m[0][3], o->world.m[1][3], o->world.m[2][3]), l.n = vnorm(vmul(z, -1));
      if (l.k == L_SUN) {
        l.r = d->angle / 2;
        k = l.r > 0 ? d->energy / (M_PI * pow(sin(l.r), 2)) : d->energy;
        l.pw = d->energy;
      }
      else if (l.k == L_AREA) {
        double a = d->sizex / 2, b = (d->shape == 1 || d->shape == 3 ? d->sizey : d->sizex) / 2;
        l.x = vmul(x, a), l.y = vmul(y, b), l.disc = d->shape >= 2;
        l.area = vlen(vcross(l.x, l.y)) * (l.disc ? M_PI : 4);
        l.r = fmax(vlen(l.x), vlen(l.y));
        if (l.area <= 0) continue;
        k = d->energy / (4 * fmax(d->sizex * (d->shape == 1 || d->shape == 3 ? d->sizey : d->sizex) * (l.disc ? M_PI / 4 : 1), 1e-12));
        l.pw = d->energy * .1;
      }
      else {
        l.r = d->radius;
        k = d->energy / (4 * M_PI);
        if (l.r > 0) k /= M_PI * l.r * l.r;
        l.cs = cos(d->spot / 2), l.bl = fmax((1 - l.cs) * d->blend, 1e-4);
        l.pw = d->energy * .08;
      }
      FOR(q, 3) l.c[q] = fmax(d->color[q], 0) * k;
      l.cr = cos(l.r);
      PUSH(r->l, r->nl, l);
    }
    FOR(i, s->world.nn) if (s->world.n[i].type == N_SKY && !r->sky.t) {
      Lamp l = {0};
      sky_make(&r->sky, &s->world.n[i]);
      if (!s->world.n[i].v[4] || r->sky.isun[0] <= 0) continue;
      l.k = L_SUN, l.r = fmax(s->world.n[i].v[5] / 2, 1e-4), l.n = vmul(r->sky.sun, -1), l.seen = 1, l.cr = cos(l.r);
      {
        int b = out_node(&s->world, N_WOUTPUT);              /* as strong as the background that shows the sky */
        double st = b >= 0 && s->world.n[b].type == N_BACKGROUND && s->world.n[b].in[1].from < 0 ? s->world.n[b].in[1].v[0] : 1;
        FOR(q, 3) l.c[q] = r->sky.isun[q] * st / (M_PI * pow(sin(l.r), 2));
        l.pw = lum3(r->sky.isun) * st;
      }
      PUSH(r->l, r->nl, l);
    }
    {
      Memo *mm = xalloc(sizeof *mm * (size_t)(r->maxn + 1));
      unsigned nx = 0;
      int flat = 1;
      FOR(i, s->world.nn) flat &= s->world.n[i].type != N_ENV && s->world.n[i].type != N_SKY && s->world.n[i].type != N_IMAGE && s->world.n[i].type != N_COORD && s->world.n[i].type != N_NOISE && s->world.n[i].type != N_GRADIENT;
      if (!flat) {
        double tot = 0;
        r->ec = xalloc(4 * EH * (EW + 1)), r->er = xalloc(4 * (EH + 1));
        FOR(y, EH) {
          double t = (y + .5) / EH * M_PI, row = 0;
          FOR(x, EW) {
            double p = ((x + .5) / EW - .5) * 2 * M_PI, e[3];
            world_at(r, mm, &nx, v3(cos(p) * sin(t), sin(p) * sin(t), cos(t)), 1, e);
            row += fmin(lum3(e), 1e6) * sin(t) + 1e-6;
            r->ec[y * (EW + 1) + x + 1] = (float)row;
          }
          FOR(x, EW) r->ec[y * (EW + 1) + x + 1] /= (float)row;
          tot += row;
          r->er[y + 1] = (float)tot;
        }
        FOR(y, EH) r->er[y + 1] /= (float)tot;
        r->esum = tot / (EW * EH) * M_PI * M_PI * 2;
        r->envk = r->esum > 1e-4;
      }
      free(mm);
    }
  }
  free(em);
  r->nth = g_threads ? g_threads : cores(0);
  return r;
}
int render_step(Render *r, double seconds) {
  int all = r->tx * r->ty * r->samples;
  if (atomic_load(&r->job) >= all) return 1;
  r->until = seconds > 0 ? clock_s() + seconds : 1e300;
  if ((seconds <= 0 || seconds > .05 || r->gpu > 0) && wave_step(r)) return atomic_load(&r->job) >= all;
  run_all(worker, r, r->nth);
  if (atomic_load(&r->job) > all) atomic_store(&r->job, all);
  return atomic_load(&r->job) >= all;
}
void render_size(const Render *r, int *w, int *h) {
  *w = r->w, *h = r->h;
}
double render_part(const Render *r) {
  return (double)atomic_load(&((Render *)r)->job) / (r->tx * r->ty * r->samples);
}
typedef struct { const Render *r; float *c, *a, *b, *g, *var, *k; int pass; Mat eye, *to; unsigned char *o; const Set *set; } Dn;      /* c: the picture, a: its light alone, b: what a becomes, g: colour of the surface, var: noise, k: pictures that a stands for */
#define LU(p) (.2126f * (p)[0] + .7152f * (p)[1] + .0722f * (p)[2])
/* a film: light that was found for the picture before is used once more where the same thing is still seen */
static void past_row(void *p_, int y) {
  const Dn *d = p_;
  const Render *r = d->r;
  const Past *p = *r->past;
  FOR(x, r->w) {
    size_t i = (size_t)(y * r->w + x);
    int g = r->gi[i], x0, y0;
    float h[3] = {0}, w = 0, k = 0, s[3] = {0}, q[3] = {0}, m = 0, mine = (float)r->lit;
    double fx, fy, far_;
    V3 at, n, l;
    FOR(z, 3) d->b[i * 3 + (size_t)z] = d->a[i * 3 + (size_t)z];
    d->k[i] = mine;
    if (!p || g < 0 || g >= p->no || p->id[g] != r->s->o[g].id) continue;
    at = mat_pt(&d->to[g], V3A(r->gp + i * 3)), n = vnorm(mat_dir(&d->to[g], V3A(r->nor + i * 3)));      /* where it was */
    l = mat_pt(&d->eye, at);
    if (l.z >= 0) continue;
    fx = ((l.x / -l.z - p->v.ox) / p->v.tx + 1) / 2 * p->w - .5, fy = (1 - (l.y / -l.z - p->v.oy) / p->v.ty) / 2 * p->h - .5;
    if (!(fx > -1 && fy > -1 && fx < p->w && fy < p->h)) continue;
    x0 = (int)floor(fx), y0 = (int)floor(fy), fx -= x0, fy -= y0, far_ = -l.z * .006 + 4 * -l.z * p->v.ty / p->h;
    FOR(c, 4) {
      int X = x0 + (c & 1), Y = y0 + (c >> 1);
      size_t o = (size_t)(Y * p->w + X);
      float ww = (float)((c & 1 ? fx : 1 - fx) * (c >> 1 ? fy : 1 - fy));
      V3 e, pn;
      if (X < 0 || Y < 0 || X >= p->w || Y >= p->h || p->gi[o] != g || ww < 1e-4f) continue;
      e = vsub(V3A(p->gp + o * 3), at), pn = vnorm(V3A(p->n + o * 3));
      if (fabs(vdot(e, n)) > far_ || vdot(pn, n) < .85) continue;
      FOR(z, 3) h[z] += p->a[o * 3 + (size_t)z] * ww;
      k += p->k[o] * ww, w += ww;
    }
    if (w < .2f) continue;
    for (int j = MAX(y - 3, 0); j <= MIN(y + 3, r->h - 1); j++) for (int e = MAX(x - 3, 0); e <= MIN(x + 3, r->w - 1); e++) {
        size_t o = (size_t)(j * r->w + e);
        if (r->gi[o] != g) continue;
        FOR(z, 3) s[z] += d->a[o * 3 + (size_t)z], q[z] += d->a[o * 3 + (size_t)z] * d->a[o * 3 + (size_t)z];
        m++;
      }
    k = fminf(k / w, mine * 7);
    {                                                        /* a shadow that moves: around here it is not as bright as it was, and what was found then is of no use */
      float now = 0, was = 0, mn = 0, sn = 0, dn = 0, l0 = 0, l1 = 0, l, m0, noise;
      int last;
      int X = (int)floor(fx + x0 + .5), Y = (int)floor(fy + y0 + .5);
      for (int j = -3; j <= 3; j++) for (int e = (last = -9, -3); e <= 3; e++) {
          int a0 = x + e, b0 = y + j, a1 = X + e, b1 = Y + j;
          if (a0 < 0 || b0 < 0 || a0 >= r->w || b0 >= r->h || a1 < 0 || b1 < 0 || a1 >= p->w || b1 >= p->h || r->gi[b0 * r->w + a0] != g || p->gi[b1 * p->w + a1] != g) continue;
          l = LU(d->a + (b0 * r->w + a0) * 3), m0 = LU(p->a + (b1 * p->w + a1) * 3), now += l, was += m0, mn++;
          if (last == e - 1) sn += (l - l0) * (l - l0) + (m0 - l1) * (m0 - l1), dn++;      /* noise is what differs from one point to the next; the edge of a shadow is not */
          l0 = l, l1 = m0, last = e;
        }
      if (mn > 0) {                                          /* a difference that noise alone may make says nothing */
        now /= mn, was /= mn, noise = sqrtf(sn / (2 * fmaxf(dn, 1) * mn));
        k *= CLAMP(1.5f - fmaxf(fabsf(now - was) - 2 * noise, 0) / (fmaxf(now, was) + 1e-4f) * 20, 0, 1);
      }
    }
    FOR(z, 3) {                                              /* light that changes: what is remembered stays near to what is seen now */
      float av = s[z] / m, sd = sqrtf(fmaxf(q[z] / m - av * av, 0)) * (1 / sqrtf(m) * 3 + .5f) + .01f * av, v = CLAMP(h[z] / w, av - sd, av + sd);
      d->b[i * 3 + (size_t)z] = (v * k + d->a[i * 3 + (size_t)z] * mine) / (k + mine);
    }
    d->k[i] = k + mine;
  }
}
static void past_free(Past *p) {
  if (p) free(p->gi), free(p->id), free(p->at), free(p->a), free(p->n), free(p->gp), free(p->k), free(p);
}
void render_follow(Render *r, Past **past, int turn) {       /* before it starts: it is one picture of a film */
  size_t n = (size_t)r->w * (size_t)r->h;
  if (!g_threads) r->nth = cores(1);                         /* three pictures are under way at a time: leave some for the others */
  if (r->style != ST_RENDER || r->v.ortho || !r->s->set.denoise || r->samples < 4) return;
  r->past = past, r->turn = turn;
  if (turn) r->lit = (r->samples + 2) / 3;
  r->albl = xalloc(12 * n), r->gp = xalloc(12 * n), r->gi = xalloc(4 * n);
}
void render_forget(Past **past) {
  past_free(*past), *past = NULL;
}
static void dn_row(void *p, int y) {
  const Dn *d = p;
  static const float ker[3] = { .375f, .25f, .0625f };
  const Render *r = d->r;
  const float *a = d->a, *g = d->g;
  int st = 1 << d->pass;
  FOR(x, r->w) {
    size_t i = (size_t)(y * r->w + x);
    float sum[3] = {0}, w = 0, l0 = LU(a + i * 3), sg = d->var[i] * (d->pass ? 2.4f : 4) / (float)st + 1e-4f;
    const float *n0 = r->nor + i * 3;
    float nl = sqrtf(n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2]) + 1e-9f;
    if (r->ids[i] < 0 && nl < 1e-6f) {
      memcpy(d->b + i * 3, a + i * 3, 12);
      continue;
    }
    for (int j = -2; j <= 2; j++) for (int k = -2; k <= 2; k++) {
        int X = x + k * st, Y = y + j * st;
        size_t o = (size_t)(Y * r->w + X);
        const float *n1;
        float q, ww, m2;
        if (X < 0 || Y < 0 || X >= r->w || Y >= r->h || r->ids[o] != r->ids[i]) continue;
        n1 = r->nor + o * 3, m2 = sqrtf(n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]) + 1e-9f;
        q = (n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2]) / (nl * m2);
        if (q <= .7f) continue;
        FOR(z, 6) q *= q;
        ww = ker[abs(j)] * ker[abs(k)] * q;
        q = fabsf(LU(a + o * 3) - l0) / sg;
        q += 6 * (fabsf(g[o * 3] - g[i * 3]) + fabsf(g[o * 3 + 1] - g[i * 3 + 1]) + fabsf(g[o * 3 + 2] - g[i * 3 + 2]));
        ww *= expf(-q);
        FOR(z, 3) sum[z] += a[o * 3 + (size_t)z] * ww;
        w += ww;
      }
    FOR(z, 3) d->b[i * 3 + (size_t)z] = w > 0 ? sum[z] / w : a[i * 3 + (size_t)z];
  }
}
static void light_row(void *p, int y) {                      /* the light alone: the pattern of the surface stays out of it */
  const Dn *d = p;
  const Render *r = d->r;
  float low = r->past ? .004f : .02f;                        /* black has no light to be divided by */
  FOR(x, r->w) {
    int i = y * r->w + x;
    float k = tile_k(r, y / TILE * r->tx + x / TILE);
    FOR(z, 3) {
      d->g[i * 3 + z] = fmaxf(r->alb[i * 3 + z] * k, low);
      d->a[i * 3 + z] = d->c[i * 4 + z] / (r->albl ? fmaxf(r->albl[i * 3 + z] / (float)r->lit, low) : d->g[i * 3 + z]);
    }
  }
}
static void var_row(void *p, int y) {                        /* how noisy it is around here */
  const Dn *d = p;
  const Render *r = d->r;
  FOR(x, r->w) {
    float s = 0, q = 0;
    int m = 0;
    for (int j = MAX(y - 2, 0); j <= MIN(y + 2, r->h - 1); j++) for (int i = MAX(x - 2, 0); i <= MIN(x + 2, r->w - 1); i++) {
        float l = LU(d->a + (j * r->w + i) * 3);
        s += l, q += l * l, m++;
      }
    d->var[y * r->w + x] = sqrtf(fmaxf(q / (float)m - s * s / (float)(m * m), 0));
  }
}
static void colour_row(void *p, int y) {
  const Dn *d = p;
  for (int i = y * d->r->w * 3; i < (y + 1) * d->r->w * 3; i++) d->a[i] *= d->g[i];
}
static void dots_row(void *p, int y) {                       /* single dots that are left: no pixel stands out from all around it but one */
  const Dn *d = p;
  const Render *r = d->r;
  FOR(x, r->w) FOR(z, 3) {
    size_t i = (size_t)y * (size_t)r->w + (size_t)x;
    float v = d->a[i * 3 + (size_t)z], a[2] = { 1e30f, 1e30f }, b[2] = { -1, -1 };
    if (x && y && x < r->w - 1 && y < r->h - 1) {
      FOR(k, 9) if (k != 4) {
          float q = d->a[((size_t)(y + k / 3 - 1) * (size_t)r->w + (size_t)(x + k % 3 - 1)) * 3 + (size_t)z];
          if (q < a[0]) a[1] = a[0], a[0] = q;
          else if (q < a[1]) a[1] = q;
          if (q > b[0]) b[1] = b[0], b[0] = q;
          else if (q > b[1]) b[1] = q;
        }
      v = CLAMP(v, a[1], b[1]);
    }
    d->c[i * 4 + (size_t)z] = v;
  }
}
static void dn_all(Dn *d, void (*f)(void *, int)) {          /* one step of it; the result is in a */
  float *t;
  rows(d->r, f, d);
  t = d->a, d->a = d->b, d->b = t;
}
static void denoise(const Render *r, float *c) {             /* a filter with growing holes that stops at edges of shape and colour */
  size_t n = (size_t)r->w * (size_t)r->h;
  Dn d = { .r = r, .c = c, .a = xalloc(12 * n), .b = xalloc(12 * n), .g = xalloc(12 * n), .var = xalloc(4 * n) };
  rows(r, light_row, &d);
  if (r->past) {
    Past *p = xalloc(sizeof *p);
    int no = r->s->no;
    d.k = xalloc(4 * n), d.to = xalloc(sizeof(Mat) * (size_t)(no + 1));
    if (*r->past) {
      mat_inv(&(*r->past)->v.eye, &d.eye);
      FOR(i, MIN(no, (*r->past)->no)) d.to[i] = mat_mul(&(*r->past)->at[i], &r->inv[i]);
    }
    dn_all(&d, past_row);
    *p = (Past) { .v = r->v, .w = r->w, .h = r->h, .no = no, .gi = r->gi, .gp = r->gp, .n = xalloc(12 * n), .a = xalloc(12 * n), .k = d.k, .id = xalloc(4 * (size_t)(no + 1)), .at = xalloc(sizeof(Mat) * (size_t)(no + 1)) };
    memcpy(p->n, r->nor, 12 * n), memcpy(p->a, d.a, 12 * n);
    FOR(i, no) p->id[i] = r->s->o[i].id, p->at[i] = r->s->o[i].world;
    free(d.to), past_free(*r->past), *r->past = p;
    ((Render *)r)->gi = NULL, ((Render *)r)->gp = NULL;
  }
  rows(r, var_row, &d);
  for (; d.pass < 5; d.pass++) dn_all(&d, dn_row);
  rows(r, colour_row, &d), rows(r, dots_row, &d);
  free(d.a), free(d.b), free(d.g), free(d.var);
}
#undef LU
static void tone(const Set *s, const float *c, float *o) {
  float e = (float)exp2(s->exposure), v[3], ga = (float)(1 / fmax(s->gamma, .01));
  FOR(k, 3) v[k] = fmaxf(c[k] * e, 0);
  if (s->view) {                                             /* a camera's curve: light areas lose their colour gently */
    static const float in[3][3] = { { .842479062253094f, .0784335999999992f, .0792237451477643f }, { .0423282422610123f, .878468636469772f, .0791661274605434f }, { .0423756549057051f, .0784336f, .879142973793104f } };
    static const float ou[3][3] = { { 1.19687900512017f, -.0980208811401368f, -.0990297440797205f }, { -.0528968517574562f, 1.15190312990417f, -.0989611768448433f }, { -.0529716355144438f, -.0980434501171241f, 1.15107367264116f } };
    float t[3];
    FOR(k, 3) t[k] = s->view == 1 ? in[k][0] * v[0] + in[k][1] * v[1] + in[k][2] * v[2] : v[k];
    FOR(k, 3) {
      float x = CLAMP((log2f(fmaxf(t[k], 1e-10f)) + 12.47393f) / 16.5f, 0, 1), x2 = x * x, x4 = x2 * x2;
      t[k] = 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + .4298f * x2 + .1191f * x - .00232f;
    }
    FOR(k, 3) v[k] = s->view == 1 ? ou[k][0] * t[0] + ou[k][1] * t[1] + ou[k][2] * t[2] : t[k];
    FOR(k, 3) o[k] = ga == 1 ? CLAMP(v[k], 0, 1) : powf(CLAMP(v[k], 0, 1), ga);
    return;
  }
  FOR(k, 3) o[k] = powf(to_srgb(CLAMP(v[k], 0, 1)), ga);
}
static void sum_row(void *p, int y) {                        /* from the sums to the mean */
  const Dn *d = p;
  const Render *r = d->r;
  FOR(x, r->w) {
    int i = (y * r->w + x) * 4;
    float k = tile_k(r, y / TILE * r->tx + x / TILE) * (float)r->samples / (float)r->lit;
    FOR(z, 4) d->c[i + z] = r->acc[i + z] * k;
  }
}
static void tone_row(void *p, int y) {
  const Dn *d = p;
  int real = d->r->style == ST_RENDER, clear = d->set->transparent;
  FOR(x, d->r->w) {
    const float *c = d->c + (y * d->r->w + x) * 4;
    unsigned char *o = d->o + (y * d->r->w + x) * 4;
    float t[3], a = CLAMP(c[3], 0, 1), q[3];
    FOR(z, 3) q[z] = a > 0 && real && clear ? c[z] / a : c[z];
    tone(d->set, q, t);
    FOR(z, 3) o[z] = (unsigned char)(CLAMP(t[z], 0, 1) * 255 + .5f);
    o[3] = real && !clear ? 255 : (unsigned char)(a * 255 + .5f);
  }
}
unsigned char *render_rgba(Render *r, int final) {
  size_t n = (size_t)r->w * (size_t)r->h;
  float *c = xalloc(16 * n);
  unsigned char *o = xalloc(4 * n + 1);
  Dn d = { .r = r, .c = c, .o = o, .set = r->style == ST_RENDER ? &r->s->set : &(Set) { .gamma = 1 } };
  wave_sync(r);
  rows(r, sum_row, &d);
  if (final && r->style == ST_RENDER && r->s->set.denoise) denoise(r, c);
  rows(r, tone_row, &d);
  if (r->overlay && r->style != ST_RENDER) {                 /* a line around what is selected */
    FOR(y, r->h) FOR(x, r->w) {
      int id = r->ids[y * r->w + x], hit = -1;
      if (id >= 0 && r->s->o[id].sel) continue;
      for (int j = -2; j <= 2 && hit < 0; j++) for (int k = -2; k <= 2; k++) {
          int X = x + k, Y = y + j, q;
          if (X < 0 || Y < 0 || X >= r->w || Y >= r->h || j * j + k * k > 4) continue;
          q = r->ids[Y * r->w + X];
          if (q >= 0 && r->s->o[q].sel) {
            hit = q;
            break;
          }
        }
      if (hit >= 0) {
        int act = r->s->o[hit].id == r->s->active;
        unsigned char *p = o + (y * r->w + x) * 4;
        p[0] = 255, p[1] = act ? 170 : 110, p[2] = act ? 64 : 10, p[3] = 255;
      }
    }
  }
  free(c);
  return o;
}
void render_free(Render *r) {
  if (!r) return;
  wave_end(r);
  scene_free(r->s);
  free(r->b.t), free(r->b.n), free(r->b.q), free(r->b.op), free(r->b.skip), free(r->x), free(r->inv), free(r->lo), free(r->span), free(r->mat), free(r->l), free(r->et), free(r->te), free(r->ec), free(r->er), free(r->sky.t), free(r->clear);
  free(r->acc), free(r->alb), free(r->nor), free(r->ids), free(r->cnt), free(r->albl), free(r->gp), free(r->gi);
  free(r);
}
static void png_buf(void *u, void *d, int n) {
  buf_add(u, d, (size_t)n);
}
int png_save(const char *path, const unsigned char *rgba, int w, int h) {
  Buf b = {0};
  const char *e = path_ext(path);
  int ok;
  if (!strcasecmp(e, "jpg") || !strcasecmp(e, "jpeg")) stbi_write_jpg_to_func(png_buf, &b, w, h, 4, rgba, 92);
  else stbi_write_png_to_func(png_buf, &b, w, h, 4, rgba, w * 4);
  ok = b.n && file_write(path, b.p, b.n);
  free(b.p);
  return ok;
}

/* ── working on the scene by name (after bpy.ops.object) ───────────── */
static int targets(const Scene *s, const J *g, int **out) {  /* ids: the given ones, or what is selected */
  const J *a = j_get(g, "ids");
  int n = 0, id = (int)j_num(g, "id", 0);
  *out = NULL;
  if (id) {
    if (obj_get(s, id)) PUSH(*out, n, id);
  }
  else if (a && a->t == J_ARR) FOR(i, a->n) {
      if (obj_get(s, (int)a->a[i].v)) PUSH(*out, n, (int)a->a[i].v);
    }
  else FOR(i, s->no) if (s->o[i].sel && !s->o[i].hide) PUSH(*out, n, s->o[i].id);
  return n;
}
static void own_data(Scene *s, Obj *o) {                     /* data of its own */
  Data *d = data_get(s, o->data);
  Data c;
  if (!d || data_users(s, d->id) < 2) return;
  c = *d;
  data_copy(&c);
  c.id = ++s->next;
  PUSH(s->d, s->nd, c);
  unique_name(s, O_DATA, c.id, s->d[s->nd - 1].name);
  o->data = c.id;
}
static void to_mesh(Scene *s, Obj *o) {                      /* what is seen becomes the mesh; modifiers are gone */
  Data *d = data_get(s, o->data), n;
  int id;
  PMesh *m;
  if (!d || d->kind == D_LIGHT || d->kind == D_CAMERA || !o->ev) return;
  m = pm_copy(o->ev);
  m->gen = stamp();
  if (d->kind == D_MESH && data_users(s, d->id) == 1) pm_free(d->m), d->m = m;
  else {
    memset(&n, 0, sizeof n);
    n.id = id = ++s->next, n.kind = D_MESH, n.m = m;
    snprintf(n.name, sizeof n.name, "%s", d->name);
    FOR(i, d->nmat) PUSH(n.mat, n.nmat, d->mat[i]);
    PUSH(s->d, s->nd, n);
    unique_name(s, O_DATA, id, s->d[s->nd - 1].name);
    o->data = id;
  }
  free(o->mod);
  o->mod = NULL, o->nmod = 0;
}
static int slot_of(Data *d, int mat) {
  FOR(i, d->nmat) if (d->mat[i] == mat) return i;
  PUSH(d->mat, d->nmat, mat);
  return d->nmat - 1;
}
static int dup_obj(Scene *s, int id, int linked) {
  Obj c = *obj_get(s, id);
  obj_copy(&c);
  c.id = ++s->next;
  PUSH(s->o, s->no, c);
  unique_name(s, O_OBJ, c.id, s->o[s->no - 1].name);
  if (!linked) own_data(s, &s->o[s->no - 1]);
  FOR(i, s->nfc) if (s->fc[i].own == O_OBJ && s->fc[i].id == id) {
    FCurve f = s->fc[i];
    f.k = arr_dup(f.k, sizeof(Key), f.nk);
    f.id = c.id;
    PUSH(s->fc, s->nfc, f);
  }
  return c.id;
}
static void apply_mat(Scene *s, Data *d, const Mat *m) {     /* move what the data hold */
  (void)s;
  if (d->kind == D_MESH) {
    pm_xform(data_own(d), m);
    if (vdot(vcross(v3(m->m[0][0], m->m[1][0], m->m[2][0]), v3(m->m[0][1], m->m[1][1], m->m[2][1])), v3(m->m[0][2], m->m[1][2], m->m[2][2])) < 0) pm_flip(d->m, NULL);
    d->m->gen = stamp();
  }
  FOR(i, d->nsp) FOR(k, d->sp[i].n) {
    BP *b = &d->sp[i].p[k];
    b->p = mat_pt(m, b->p), b->l = mat_pt(m, b->l), b->r = mat_pt(m, b->r);
  }
}
static PMesh *prim_of(const J *g, const char **nm) {         /* a basic shape by name, or NULL */
  const char *t = j_str(g, "type", "cube");
  double sz = j_num(g, "size", 2), r = j_num(g, "radius", 1);
  int seg = (int)CLAMP(j_num(g, "vertices", 32), 3, 10000), cap_ = strcmp(j_str(g, "end_fill_type", "NGON"), "NOTHING") != 0;
  PMesh *m = NULL;
#define T_(x) (!strcmp(t, x))
  if (T_("cube")) m = prim_cube(sz), *nm = "Cube";
  else if (T_("plane")) m = prim_grid(1, 1, sz, sz), *nm = "Plane";
  else if (T_("grid")) m = prim_grid((int)CLAMP(j_num(g, "x_subdivisions", 10), 1, 2000), (int)CLAMP(j_num(g, "y_subdivisions", 10), 1, 2000), sz, sz), *nm = "Grid";
  else if (T_("circle")) m = prim_circle(seg, r, strcmp(j_str(g, "fill_type", "NOTHING"), "NOTHING") != 0), *nm = "Circle";
  else if (T_("uv_sphere")) m = prim_sphere((int)CLAMP(j_num(g, "segments", 32), 3, 2000), (int)CLAMP(j_num(g, "ring_count", 16), 3, 1000), r), *nm = "Sphere";
  else if (T_("ico_sphere")) m = prim_ico((int)CLAMP(j_num(g, "subdivisions", 2), 1, 8), r), *nm = "Icosphere";
  else if (T_("cylinder")) m = prim_cone(seg, r, r, j_num(g, "depth", 2), cap_), *nm = "Cylinder";
  else if (T_("cone")) m = prim_cone(seg, j_num(g, "radius1", 1), j_num(g, "radius2", 0), j_num(g, "depth", 2), cap_), *nm = "Cone";
  else if (T_("torus")) m = prim_torus((int)CLAMP(j_num(g, "major_segments", 48), 3, 2000), (int)CLAMP(j_num(g, "minor_segments", 12), 3, 1000), j_num(g, "major_radius", 1), j_num(g, "minor_radius", .25)), *nm = "Torus";
  else if (T_("monkey")) {
    Mat x = mat_id();
    m = prim_monkey(), *nm = "Suzanne";
    FOR(i, 3) x.m[i][i] = sz / 2;
    pm_xform(m, &x);
  }
  if (m) pm_link(m, NULL, NULL);
  return m;
}
/* ── a little person ───────────────────────────────────────────────── */
/* Drawn for a height of 1, feet at z = 0, looking along -Y.  Every limb is an object of its own whose origin is
   its joint, so that turning the objects is all it takes to pose or animate it. */
enum { HM_SKIN, HM_HAIR, HM_WHITE, HM_IRIS, HM_IRIS2, HM_DARK, HM_GLINT, HM_BLUSH, HM_MOUTH, HM_TOP, HM_BOTTOM, HM_SHOE, HM_SOLE, HM_SOCK, HM_ACCENT, HM_N0, HM_KNIT = HM_N0, HM_BUTTON, HM_LINE, HM_SHINE, HM_TONGUE, HM_BELT, HM_CHAIN, HM_OUTLINE, HM_IRIS3, HM_INNER, HM_SHADE, HM_DIM, HM_CREASE, HM_PLEAT, HM_FOLD, HM_KNOT, HM_N };
typedef struct {
  Scene *s;
  PMesh *m;
  int mat[HM_N], ids[16], n, root;
  double k;                                                  /* height */
  const char *hair, *outfit, *name;
} Hum;
static double smin_(double a, double b, double k) {
  double h = fmax(k - fabs(a - b), 0) / k;
  return fmin(a, b) - h * h * k / 4;
}
static double ell_(V3 p, V3 c, V3 r) {                       /* about the distance to an ellipsoid */
  V3 q = vsub(p, c), a = v3(q.x / r.x, q.y / r.y, q.z / r.z), b = v3(a.x / r.x, a.y / r.y, a.z / r.z);
  double l = vlen(a), g = vlen(b);
  return g > 1e-12 ? l * (l - 1) / g : -fmin(r.x, fmin(r.y, r.z));
}
static double cap_(V3 p, V3 a, V3 b, double r) {
  V3 u = vsub(b, a), q = vsub(p, a);
  return vlen(vsub(q, vmul(u, CLAMP(vdot(q, u) / vdot(u, u), 0, 1)))) - r;
}
static double hum_head(V3 p) {
  double d = ell_(p, v3(0, 0, .715), v3(.198, .188, .186)), x = fabs(p.x);
  d = smin_(d, ell_(p, v3(0, -.028, .618), v3(.142, .128, .098)), .09);            /* cheeks and chin */
  d = smin_(d, ell_(v3(x, p.y, p.z), v3(.196, .012, .66), v3(.02, .032, .042)), .02);     /* ears */
  return smin_(d, ell_(p, v3(0, -.176, .624), v3(.009, .014, .008)), .02);         /* a dot of a nose */
}
static double hum_hand(V3 p) {                               /* hangs down from the origin; the thumb points forward */
  double d = ell_(p, v3(0, 0, -.012), v3(.0145, .021, .022));
  FOR(i, 4) {
    double y = (i - 1.5) * .0098;
    d = smin_(d, cap_(p, v3(0, y, -.02), v3(0, y * 1.12, -.043 + fabs(i - 1.3) * .0035), .0062), .006);
  }
  return smin_(d, cap_(p, v3(-.001, -.012, -.008), v3(-.003, -.031, -.022), .0068), .007);
}
static double hum_shoe(V3 p) {
  double d = ell_(p, v3(0, -.02, -.108), v3(.036, .06, .034));
  d = smin_(d, cap_(p, v3(0, .008, -.085), v3(0, .008, -.11), .03), .02);
  return fmax(d, -.143 - p.z);
}
static int hum_star(Hum *h, V3 c, double (*f)(V3), int seg, int ring, double far_, int mat) {      /* a skin seen from the point c; the first new face */
  int f0 = h->m->nf;
  PMesh *b = prim_sphere(seg, ring, 1);
  FOR(i, b->nv) {
    V3 d = b->v[i];
    double a = 0, e = far_;
    FOR(k, 40) {
      double m = (a + e) / 2;
      if (f(vmad(c, d, m)) < 0) a = m;
      else e = m;
    }
    b->v[i] = vmad(c, d, a);
  }
  pm_append(h->m, b, NULL, NULL);
  pm_free(b);
  for (int i = f0; i < h->m->nf; i++) h->m->fm[i] = (short)mat, h->m->ff[i] |= SMOOTH;
  return f0;
}
typedef struct { double z, rx, ry; int mat; double y; } Ring; /* mat: of the band that ends here */
static void hum_lathe(Hum *h, const Ring *r, int n, int seg, V3 at, int folds, double fold) {      /* rings from one end to the other; a radius of 0 is a point */
  int *p = xalloc(sizeof(int) * (size_t)(n * seg));
  FOR(i, n) FOR(j, seg) {
      double a = 2 * M_PI * j / seg, w = folds ? 1 + fold * cos(a * folds) * CLAMP((.36 - r[i].z) / .15, 0, 1) : 1;
      p[i * seg + j] = r[i].rx <= 0 && j ? p[i * seg] : pm_vert(h->m, vadd(at, v3(r[i].rx * w * sin(a), r[i].y - r[i].ry * w * cos(a), r[i].z)), 0);
    }
  for (int i = 1; i < n; i++) FOR(j, seg) {
      int k = (j + 1) % seg, q[4] = { p[(i - 1) * seg + j], p[(i - 1) * seg + k], p[i * seg + k], p[i * seg + j] }, m = 0, v[4];
      FOR(c, 4) if (!m || (q[c] != v[m - 1] && q[c] != v[0])) v[m++] = q[c];
      if (m > 2) pm_face(h->m, m, v, r[i].mat, SMOOTH);
    }
  free(p);
}
static V3 hum_bez(const V3 p[4], double t) {
  double u = 1 - t;
  return vadd(vadd(vmul(p[0], u * u * u), vmul(p[1], 3 * t * u * u)), vadd(vmul(p[2], 3 * t * t * u), vmul(p[3], t * t * t)));
}
static void hum_lock(Hum *h, const V3 *p, int n, V3 mid, double w, double t, double keep, int mat) {      /* a lock of hair along p, broad across the direction to mid; keep: how far it stays broad; below 0: with a long point */
  enum { K = 8 };
  int *id = xalloc(sizeof(int) * (size_t)n * K), top;
  FOR(i, n) {
    double s = (double)i / (n - 1), a = s < fabs(keep) ? 1 - .25 * (1 - s / fmax(fabs(keep), 1e-9)) : keep < 0 ? 1 - pow((s + keep) / (1 + keep), 1.5) : sqrt(fmax(1 - pow((s - keep) / (1 - keep), 1.7), 0));
    V3 d = vnorm(vsub(p[MIN(i + 1, n - 1)], p[MAX(i - 1, 0)])), o = vsub(p[i], v3(mid.x, mid.y, fmin(p[i].z, mid.z))), x = vcross(d, o), y;
    if (vlen(x) < 1e-9) x = vcross(d, v3(1, 0, .1));
    x = vnorm(x), y = vnorm(vcross(x, d));
    if (i == n - 1) a = .02;
    FOR(j, K) {
      double c = 2 * M_PI * j / K;
      id[i * K + j] = pm_vert(h->m, vadd(p[i], vadd(vmul(x, cos(c) * w * a), vmul(y, sin(c) * t * a))), 0);
    }
  }
  for (int i = 1; i < n; i++) FOR(j, K) {
      int k = (j + 1) % K, q[4] = { id[(i - 1) * K + j], id[i * K + j], id[i * K + k], id[(i - 1) * K + k] };
      pm_face(h->m, 4, q, mat, SMOOTH);
    }
  for (int e = 0; e < 2; e++) {
    int q[K];
    FOR(j, K) top = e ? K - 1 - j : j, q[j] = id[e * (n - 1) * K + top];
    pm_face(h->m, K, q, mat, SMOOTH);
  }
  free(id);
}
static V3 hum_scalp(double phi, double th, double out) {      /* phi: 0 in front, th: from the top */
  return v3(sin(phi) * sin(th) * (.212 + out), .008 - cos(phi) * sin(th) * (.206 + out), .718 + cos(th) * (.204 + out));
}
static void hum_fall(Hum *h, double phi0, double th0, double phi1, double th1, double z1, double curl, double w, double t, double out) {      /* over the head, and from its widest place down to z1 */
  V3 p[18];
  double eq = fmin(th1, M_PI / 2), l1 = .21 * (eq - th0), l2 = th1 > M_PI / 2 - 1e-9 && z1 > 0 ? .718 - z1 : 0;
  FOR(i, 18) {
    double s = (l1 + l2) * i / 17, f = phi0 + (phi1 - phi0) * fmin(s / l1, 1), lift = out * fmin(i / 5., 1);
    if (s <= l1 || l2 <= 0) p[i] = hum_scalp(f, th0 + (eq - th0) * s / l1, lift);
    else {
      double u = (s - l1) / l2, r = 1 - curl * u * u;
      p[i] = hum_scalp(phi1, M_PI / 2, lift);
      p[i].x *= r, p[i].y = .008 + (p[i].y - .008) * r, p[i].z -= s - l1;
    }
  }
  hum_lock(h, p, 18, v3(0, .008, .72), w, t, l2 > 0 ? .62 : .45, HM_HAIR);
}
static double hum_face_y(double x, double z) {               /* the front of the head at x, z */
  double a = -.3, b = 0;
  FOR(k, 40) {
    double m = (a + b) / 2;
    if (hum_head(v3(x, m, z)) < 0) b = m;
    else a = m;
  }
  return b;
}
static V3 hum_on(double x, double z, double off, double (*f)(double, double)) {
  double e = .002;
  V3 n = vnorm(v3((f(x + e, z) - f(x - e, z)) / (2 * e), -1, (f(x, z + e) - f(x, z - e)) / (2 * e)));
  return vmad(v3(x, f(x, z), z), n, off);
}
static void hum_disc(Hum *h, double cx, double cz, double a, double b, double turn, double off, int mat, int mat2, double (*f)(double, double)) {      /* mat2: of the lower half */
  enum { K = 28 };
  int id[4][K], c = pm_vert(h->m, hum_on(cx, cz, off, f), 0);
  double ct = cos(turn), st = sin(turn);
  for (int r = 1; r < 4; r++) FOR(j, K) {
      double t = 2 * M_PI * (j + .5) / K, x = a * r / 3 * cos(t), z = b * r / 3 * sin(t);
      id[r][j] = pm_vert(h->m, hum_on(cx + x * ct - z * st, cz + x * st + z * ct, r == 3 ? off * .6 : off, f), 0);
    }
  for (int r = 1; r < 4; r++) FOR(j, K) {
      int k = (j + 1) % K, q[4] = { id[r][j], id[r][k], r > 1 ? id[r - 1][k] : c, id[r > 1 ? r - 1 : 1][j] };
      if (r == 1) q[0] = id[1][j], q[1] = id[1][k], q[2] = c;
      pm_face(h->m, r == 1 ? 3 : 4, q, j >= K / 2 - 1 && j < K - 1 ? mat2 : mat, SMOOTH);
    }
}
static void hum_line(Hum *h, double cx, double cz, double a, double b, double t0, double t1, double w0, double w1, double off, int mat) {      /* a stroke along part of an ellipse, w0 thick at the ends and w1 in the middle */
  enum { K = 20 };
  int id[K + 1][2];
  FOR(i, K + 1) {
    double s = (double)i / K, t = t0 + (t1 - t0) * s, w = w0 + (w1 - w0) * sin(M_PI * s), nx = cos(t) / a, nz = sin(t) / b, l = hypot(nx, nz);
    FOR(k, 2) id[i][k] = pm_vert(h->m, hum_on(cx + a * cos(t) + nx / l * (k - .5) * w, cz + b * sin(t) + nz / l * (k - .5) * w, off, hum_face_y), 0);
  }
  FOR(i, K) {
    int q[4] = { id[i][0], id[i][1], id[i + 1][1], id[i + 1][0] };
    pm_face(h->m, 4, q, mat, SMOOTH);
  }
}
static double hum_chest_y(double x, double z) {
  (void)z;
  return -.0705 * sqrt(fmax(1 - x * x / (.09 * .09), .05));
}
static int hum_part(Hum *h, const char *name, int parent, V3 joint) {      /* what was built becomes an object that turns about its joint */
  Obj *o;
  Data *d;
  PMesh *m = h->m;
  int slot[HM_N], pi = obj_get(h->s, parent) ? (int)(obj_get(h->s, parent) - h->s->o) : -1;
  char nm[64];
  snprintf(nm, sizeof nm, "%s %s", h->name, name);
  d = data_add(h->s, D_MESH, nm);
  FOR(i, HM_N) slot[i] = -1;
  FOR(i, m->nf) {
    int k = m->fm[i];
    if (slot[k] < 0) {
      slot[k] = d->nmat;
      PUSH(d->mat, d->nmat, h->mat[k]);
    }
    m->fm[i] = (short)slot[k];
  }
  FOR(i, m->nv) m->v[i] = vmul(vsub(m->v[i], joint), h->k);
  pm_link(m, NULL, NULL);
  pm_free(d->m), d->m = m;
  h->m = pm_new();
  o = obj_add(h->s, nm, d->id);
  o->parent = parent, o->sel = 0;
  {
    V3 p = joint, z = v3(0, 0, 0);
    if (h->n) FOR(i, h->n) if (h->ids[i] == parent) z = V3A(h->s->o[pi].color);
    FOR(k, 3) o->color[k] = (&p.x)[k];                       /* for a moment: where the joint is */
    p = vmul(vsub(p, z), h->k);
    FOR(k, 3) o->loc[k] = (&p.x)[k];
  }
  h->ids[h->n++] = o->id;
  return o->id;
}
static void hum_key(Scene *s, int id, int axis, double frame, double v) {
  fc_key(anim_curve(s, O_OBJ, id, "rotation_euler", axis, 1), frame, v, 2);
}
static void hum_turn(Scene *s, int id, double a, double b, double c) {
  Obj *o = obj_get(s, id);
  o->rot[0] = a * DEG, o->rot[1] = b * DEG, o->rot[2] = c * DEG;
  euler_quat(o->rot, o->rotmode, o->quat);
}
/* ── Mai (舞雪) ─────────────────────────────────────────────────────── */
/* After her character sheet: about five heads tall, black bob with a snowflake pin, knitted cardigan, blue blouse,
   pink skirt with a bow, frilled socks, pumps. The same joints as the little person, so poses and motions are shared. */
typedef V3 (*SurfFn)(double u, double v, void *x);
static void mai_surf(Hum *h, int nu, int nv, int closed, SurfFn f, void *x, int mat) {      /* a sheet; seen from outside when u runs counterclockwise from above and v upwards */
  int w = nu + !closed, *p = xalloc(sizeof(int) * (size_t)(w * (nv + 1)));
  FOR(j, nv + 1) FOR(i, w) p[j * w + i] = pm_vert(h->m, f((double)i / nu, (double)j / nv, x), 0);
  FOR(j, nv) FOR(i, nu) {
      int k = (i + 1) % w, q[4] = { p[j * w + i], p[j * w + k], p[(j + 1) * w + k], p[(j + 1) * w + i] };
      pm_face(h->m, 4, q, mat, SMOOTH);
    }
  free(p);
}
static void mai_ball(Hum *h, V3 c, V3 r, int mat) {
  PMesh *b = prim_sphere(14, 8, 1);
  FOR(i, b->nv) b->v[i] = vadd(c, v3(b->v[i].x * r.x, b->v[i].y * r.y, b->v[i].z * r.z));
  FOR(i, b->nf) b->fm[i] = (short)mat, b->ff[i] |= SMOOTH;
  pm_append(h->m, b, NULL, NULL);
  pm_free(b);
}
static void mai_rod(Hum *h, V3 a, V3 b, double r, int mat) {
  V3 p[4] = { a, vmad(a, vsub(b, a), .33), vmad(a, vsub(b, a), .66), b };
  hum_lock(h, p, 4, vadd(vadd(a, b), v3(.3, 1, .2)), r, r, 1, mat);
}
static void mai_flake(Hum *h, V3 c, V3 n, double r, int mat) {      /* a snow crystal facing n */
  V3 x, y;
  n = vnorm(n), x = vnorm(vcross(v3(0, 0, 1), n)), y = vcross(n, x);
  FOR(k, 6) {
    double a = M_PI / 3 * k + M_PI / 6;
    V3 d = vadd(vmul(x, cos(a)), vmul(y, sin(a))), s = vadd(vmul(x, -sin(a)), vmul(y, cos(a)));
    mai_rod(h, c, vmad(c, d, r), r * .085, mat);
    FOR(j, 2) FOR(z, 2) {
        V3 b = vmad(c, d, r * (j ? .74 : .42));
        mai_rod(h, b, vadd(b, vmul(vadd(vmul(d, .75), vmul(s, z ? .75 : -.75)), r * (j ? .32 : .27))), r * .07, mat);
      }
    mai_ball(h, vmad(c, d, r), v3(r * .11, r * .11, r * .11), mat);
  }
}
static void mai_bow(Hum *h, V3 c, double w, double tail, int mat) {      /* at the front; w: of one loop */
  FOR(k, 2) {
    double q = k ? 1 : -1;
    V3 lo[14], tl[8];
    FOR(i, 14) {
      double t = i / 13.;
      lo[i] = vadd(c, v3(q * w * sin(M_PI * t) * .98 + q * .001, -w * .16 * sin(2 * M_PI * t) - .001, w * (.42 * sin(2 * M_PI * t) * (t < .5 ? 1 : .75) - .12 * sin(M_PI * t))));
    }
    hum_lock(h, lo, 14, v3(c.x + q * w * .5, c.y, c.z + 1), w * .2, w * .05, 1, mat);
    if (tail > 0) {
      FOR(i, 8) {
        double t = i / 7.;
        tl[i] = vadd(c, v3(q * (w * .1 + tail * .36 * t), -.002 - tail * .09 * t, -tail * t));
      }
      hum_lock(h, tl, 8, v3(c.x, c.y + 1, c.z), w * .2, w * .045, 1, mat);
    }
  }
  mai_ball(h, vadd(c, v3(0, -w * .08, 0)), v3(w * .19, w * .16, w * .2), mat);
}
static int mai_flat(int m) { return m == HM_LINE || m == HM_CHAIN || m == HM_SHINE || m == HM_BUTTON || m == HM_CREASE || m >= HM_PLEAT; }      /* drawn on something: no line of its own */
static void mai_outline(Hum *h, double w, int fine) {      /* a drawn line around what was built: a slightly larger skin of which only the far side is seen */
  PMesh *m = h->m;
  int nv = m->nv, nf = m->nf;
  V3 *n = xalloc(sizeof *n * (size_t)(nv + 1));
  double *e = xalloc(sizeof *e * (size_t)(nv + 1));
  FOR(i, nv) e[i] = 1;
  memset(n, 0, sizeof *n * (size_t)(nv + 1));
  FOR(f, nf) {
    int c = m->fo[f], k = m->fo[f + 1] - c;
    V3 a = v3(0, 0, 0);
    if (mai_flat(m->fm[f])) continue;
    FOR(i, k) a = vadd(a, vcross(m->v[m->c[c + i]], m->v[m->c[c + (i + 1) % k]]));
    FOR(i, k) {
      int p = m->c[c + i], q = m->c[c + (i + 1) % k];
      double l = vlen(vsub(m->v[p], m->v[q]));
      n[p] = vadd(n[p], a), e[p] = fmin(e[p], l), e[q] = fmin(e[q], l);
    }
  }
  FOR(i, nv) {
    V3 p = m->v[i];
    pm_vert(m, vlen(n[i]) > 1e-15 ? vmad(p, vnorm(n[i]), fmin(w, fine ? e[i] * .9 : w)) : p, 0);
  }
  FOR(f, nf) {
    int c = m->fo[f], k = m->fo[f + 1] - c, q[64];
    if (k > 64 || mai_flat(m->fm[f])) continue;
    FOR(i, k) q[i] = m->c[c + i] + nv;
    pm_face(m, k, q, HM_OUTLINE, SMOOTH);
  }
  free(n), free(e);
}
static double mai_tab(const double (*t)[4], int n, double z, int k) {      /* a table of z, a, b, c, smooth in between */
  int i = 1;
  while (i < n - 1 && z > t[i][0]) i++;
  {
    double s = CLAMP((z - t[i - 1][0]) / (t[i][0] - t[i - 1][0]), 0, 1), a = t[i - 1][k], b = t[i][k], d = t[i][0] - t[i - 1][0];
    double m0 = i > 1 ? (b - t[i - 2][k]) / (t[i][0] - t[i - 2][0]) * d : b - a, m1 = i < n - 1 ? (t[i + 1][k] - a) / (t[i + 1][0] - t[i - 1][0]) * d : b - a;
    if (m0 * (b - a) <= 0) m0 = 0;
    if (m1 * (b - a) <= 0) m1 = 0;
    return a + s * (m0 + s * (3 * (b - a) - 2 * m0 - m1 + s * (m0 + m1 - 2 * (b - a))));
  }
}
static double mai_head(V3 p) {                               /* half width, front and back at each height, measured on the sheet */
  static const double t[][4] = { { .815, .0025, -.043, -.035 }, { .8175, .0095, -.047, -.03 }, { .823, .0195, -.0505, -.023 }, { .832, .0325, -.0555, -.01 }, { .8405, .0435, -.0605, .008 }, { .8495, .0497, -.0645, .03 }, { .8677, .0545, -.0685, .068 }, { .886, .0565, -.0675, .08 }, { .91, .0585, -.0695, .086 }, { .93, .0598, -.071, .085 }, { .95, .056, -.064, .077 }, { .966, .047, -.05, .062 }, { .978, .032, -.032, .044 }, { .986, .015, -.012, .024 }, { .9885, .002, .002, .01 } };
  double a, f, b, y, x = fabs(p.x), d, e;
  if (p.z <= .815 || p.z >= .9885) return .01;
  a = mai_tab(t, COUNT(t), p.z, 1), f = mai_tab(t, COUNT(t), p.z, 2), b = mai_tab(t, COUNT(t), p.z, 3);
  y = p.y - (f + b) / 2;
  e = y < 0 ? 2.4 + .8 * CLAMP((p.z - .835) / .035, 0, 1) : 2.5;
  d = (pow(pow(x / a, e) + pow(fabs(y) / ((b - f) / 2), e), 1 / e) - 1) * .05;
  return smin_(d, ell_(p, v3(0, -.0705, .8605), v3(.0024, .0068, .0032)), .008);
}
static double g_ear;
static double mai_ear(V3 p) {                                /* a leaf that stands off the head, hollow in front */
  V3 c = v3(g_ear * .0628, .003, .8705), q = vsub(p, c);
  double t = g_ear * .4, x = q.x * cos(t) - q.z * sin(t), z = q.x * sin(t) + q.z * cos(t), w = .0104 + z * .26;
  double d = ell_(v3(x, q.y, z), v3(0, 0, 0), v3(w, .0085, .0178));
  return -smin_(-d, ell_(v3(x, q.y, z), v3(g_ear * .0008, -.0085, .001), v3(w * .62, .0052, .0122)), .002);
}
static double mai_face_y(double x, double z) {
  double a = -.2, b = 0;
  FOR(k, 34) {
    double m = (a + b) / 2;
    if (mai_head(v3(x, m, z)) < 0) b = m;
    else a = m;
  }
  return b;
}
static void mai_patch(Hum *h, double cx, double cz, double a, double up, double down, double turn, double off, int mat) {      /* like half ellipses above and below; up < 0: sunk */
  enum { K = 36, R = 4 };
  int id[R + 1][K];
  double ct = cos(turn), st = sin(turn), m = (up - down) / 2;
  int c = pm_vert(h->m, hum_on(cx - m * st, cz + m * ct, off, mai_face_y), 0);
  for (int r = 1; r <= R; r++) FOR(j, K) {
      double t = 2 * M_PI * (j + .5) / K, s = (double)r / R, x = a * cos(t) * s, z = m + ((sin(t) > 0 ? up : down) * sin(t) - m) * s;
      id[r][j] = pm_vert(h->m, hum_on(cx + x * ct - z * st, cz + x * st + z * ct, r == R ? off * .7 : off, mai_face_y), 0);
    }
  for (int r = 1; r <= R; r++) FOR(j, K) {
      int k = (j + 1) % K, q[4] = { id[r][j], id[r][k], r > 1 ? id[r - 1][k] : c, id[r > 1 ? r - 1 : 1][j] };
      if (r == 1) q[0] = id[1][j], q[1] = id[1][k], q[2] = c;
      pm_face(h->m, r == 1 ? 3 : 4, q, mat, SMOOTH);
    }
}
static void mai_stroke(Hum *h, const double (*p)[2], int n, double w0, double w1, double off, int mat) {      /* through points on the face, w1 wide in the middle */
  int id[64][2], m = (n - 1) * 8;
  FOR(i, m + 1) {
    double s = i / 8., f, a[2], b[2], q[2], l, w = w0 + (w1 - w0) * sin(M_PI * i / m);
    int k = MIN((int)s, n - 2);
    f = s - k;
    FOR(c, 2) {
      double p0 = p[MAX(k - 1, 0)][c], p1 = p[k][c], p2 = p[k + 1][c], p3 = p[MIN(k + 2, n - 1)][c];
      q[c] = .5 * (2 * p1 + (p2 - p0) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f * f + (3 * p1 - p0 - 3 * p2 + p3) * f * f * f);
      a[c] = .5 * ((p2 - p0) + 2 * (2 * p0 - 5 * p1 + 4 * p2 - p3) * f + 3 * (3 * p1 - p0 - 3 * p2 + p3) * f * f);
    }
    l = fmax(hypot(a[0], a[1]), 1e-12), b[0] = -a[1] / l, b[1] = a[0] / l;
    FOR(k2, 2) id[i][k2] = pm_vert(h->m, hum_on(q[0] + b[0] * (k2 - .5) * w, q[1] + b[1] * (k2 - .5) * w, off, mai_face_y), 0);
  }
  FOR(i, m) {
    int q[4] = { id[i][0], id[i + 1][0], id[i + 1][1], id[i][1] };
    pm_face(h->m, 4, q, mat, SMOOTH);
  }
}
/* hair */
#define MAI_HW .0765                                         /* half the width of the head with its hair */
static V3 mai_scalp(double phi, double th, double out) {
  return v3(sin(phi) * sin(th) * (MAI_HW + out), .008 - cos(phi) * sin(th) * (.0915 + out), .908 + cos(th) * (.091 + out) + .006 * pow(fmax(cos(th), 0), 5));
}
/* one lock: broad and curved around the head, with a long soft point. wd: half its width; keep: where the point begins; mid: on the axis of the head */
static void mai_lock(Hum *h, const V3 *p, int n, double wd, double th, double keep, int mat) {
  enum { K = 12 };
  int *id = xalloc(sizeof(int) * (size_t)n * K);
  FOR(i, n) {
    double s = (double)i / (n - 1), a = s < keep ? .62 + .38 * sin(M_PI / 2 * s / keep) : 1 - pow((s - keep) / (1 - keep), 1.45), hd = fmax(hypot(p[i].x, p[i].y - .008), .03);
    V3 d = vnorm(vsub(p[MIN(i + 1, n - 1)], p[MAX(i - 1, 0)])), o = vsub(p[i], v3(0, .008, fmin(p[i].z, .9))), x = vcross(d, o), y;
    if (vlen(x) < 1e-9) x = vcross(d, v3(1, 0, .1));
    x = vnorm(x), y = vnorm(vcross(x, d));
    if (vdot(y, o) < 0) y = vmul(y, -1);
    a = fmax(a, .015);
    FOR(j, K) {
      double c = 2 * M_PI * j / K, u = cos(c) * wd * a, v = sin(c) * th * fmin(1, .3 + a) * a - u * u / (2.2 * hd);
      if (vdot(vcross(x, d), y) < 0) u = -u;                  /* the same way round for all */
      id[i * K + j] = pm_vert(h->m, vadd(p[i], vadd(vmul(x, u), vmul(y, v))), 0);
    }
  }
  for (int i = 1; i < n; i++) FOR(j, K) {
      int k = (j + 1) % K, q[4] = { id[(i - 1) * K + j], id[i * K + j], id[i * K + k], id[(i - 1) * K + k] };
      pm_face(h->m, 4, q, mat, SMOOTH);
    }
  FOR(e, 2) {
    int q[K];
    FOR(j, K) q[j] = id[e * (n - 1) * K + (e ? K - 1 - j : j)];
    pm_face(h->m, K, q, mat, SMOOTH);
  }
  free(id);
}
static void mai_shine(Hum *h, const V3 *p, int n, double wd, double th, double zc, double len, double seed) {      /* the light on a lock at the height zc: a few pointed streaks side by side */
  FOR(j, 3) {
    enum { M = 9 };
    double r = fmod(seed * 3.7 + j * .618, 1.), u0 = (j - 1) * .56 * wd, w = wd * (.3 + .1 * r), up = len * (.3 + .3 * r), dn = len * (.6 + 1.3 * fmod(r * 5.3, 1.));
    int id[M][2], m = 0;
    FOR(q, M) {
      double z = zc + up - (up + dn) * q / (M - 1.), s_ = q / (M - 1.), a = fmin(1, pow(s_ * 3.2, .6)) * pow(1 - s_, .62);
      int i = 1;
      while (i < n - 1 && p[i].z > z) i++;
      if (i >= n - 1 || p[i - 1].z < z) break;
      {
        double f = (p[i - 1].z - z) / fmax(p[i - 1].z - p[i].z, 1e-6), hd;
        V3 c = vadd(p[i - 1], vmul(vsub(p[i], p[i - 1]), CLAMP(f, 0, 1))), d = vnorm(vsub(p[i], p[i - 1])), o = vsub(c, v3(0, .008, fmin(c.z, .9))), x = vnorm(vcross(d, o)), y = vnorm(vcross(x, d));
        hd = fmax(hypot(c.x, c.y - .008), .03);
        if (vdot(y, o) < 0) y = vmul(y, -1);
        FOR(k, 2) {
          double u = u0 + (k ? 1 : -1) * w * a, e = CLAMP(u / wd, -1, 1);
          id[m][k] = pm_vert(h->m, vadd(c, vadd(vmul(x, u), vmul(y, th * sqrt(1 - e * e) - u * u / (2.2 * hd) + .0017))), 0);
        }
        m++;
      }
    }
    for (int q = 1; q < m; q++) {
      int f[4] = { id[q - 1][0], id[q][0], id[q][1], id[q - 1][1] };
      pm_face(h->m, 4, f, HM_SHINE, SMOOTH);
    }
  }
}
typedef struct { double f0, t0, f1, z1, full, tip, wave, w, t, out, keep; int mat; double shine; } MaiFall;
static void mai_fall(Hum *h, MaiFall q) {      /* over the head and down to z1; full: how round the hair stands off; tip: how far the end turns outwards; wave: sideways */
  enum { N = 34 };
  V3 p[N];
  double l1 = .09 * (M_PI / 2 - q.t0), l2 = .908 - q.z1;
  FOR(i, N) {
    double s = (l1 + l2) * i / (N - 1), a = fmin(s / l1, 1), lift = (q.out + .004) * fmin(i / 5., 1) - .004, r, u = 0, c = 0, f;
    if (s <= l1) r = 1 + q.full * .3 * a * a, f = q.f0 + (q.f1 - q.f0) * pow(a, .8);
    else {
      u = (s - l1) / l2, c = fmax(u - .62, 0) / .38;
      r = 1 + q.full * (.3 + .52 * sin(u * 1.9)) + q.tip * c * c, f = q.f1 + q.wave * u * u * sin(u * 4.4);
    }
    p[i] = mai_scalp(f, s <= l1 ? q.t0 + (M_PI / 2 - q.t0) * a : M_PI / 2, lift);
    p[i].x *= r, p[i].y = .008 + (p[i].y - .008) * (p[i].y < .008 ? 1 + (r - 1) * .6 : r);
    if (s > l1) p[i].z = .908 - l2 * u + fabs(q.tip) * .15 * c * c * c;
  }
  mai_lock(h, p, N, q.w, q.t, q.keep, q.mat);
  if (q.shine > 0) mai_shine(h, p, N, q.w, q.t, q.shine, .012, q.f0 * 7 + 40);
}
static double mai_ease(double d, double s) { return d < 0 ? 1 - pow(1 - s, 1.75) : pow(s, 1.4); }      /* to her right in a bow, to her left straight down */
static void mai_bang(Hum *h, double x0, double z0, double x1, double z1, double w, double out, double keep, double hook, double shine) {      /* over the forehead, from the parting to x1, z1; hook: the end turns back */
  enum { N = 30 };
  V3 p[N];
  FOR(i, N) {
    double s = i / (N - 1.), x = x0 + (x1 - x0) * mai_ease(x1 - x0, s) + hook * pow(fmax(s - .55, 0) / .45, 2), z = z0 + (z1 - z0) * (.72 * s + .28 * s * s), k = (z - .908) / .091, r = sqrt(fmax(1 - fmax(k, 0) * fmax(k, 0), 0)), out_ = (out + .005) * fmin(s * 5, 1) - .005, y = .008 - (.0915 + out_) * sqrt(fmax(r * r - x * x / (MAI_HW * MAI_HW), .02));
    if (z < .908) y += (.908 - z) * .14;
    p[i] = v3(x, y, z);
  }
  mai_lock(h, p, N, w, .0034, keep, HM_HAIR);
  if (shine > 0) mai_shine(h, p, N, w, .0034, shine, .012, x1 * 90 + 9);
}
/* the fringe, parted on her left: from x, z to x, z, half width, off the head, turn of the end, light */
static const double mai_fringe[][8] = {
  { -.004, .9935, -.0725, .8640, .0125, .0016, .0050, .938 }, { -.001, .992, -.0570, .8800, .0145, .0032, .0065, .944 }, { .002, .990, -.0430, .8925, .0125, .0016, .0060, .946 }, { .005, .988, -.0315, .8890, .0135, .0034, .0070, .948 },
  { .008, .986, -.0185, .8960, .0115, .0018, .0055, .949 }, { .0105, .984, -.0085, .8915, .0110, .0036, .0060, .950 }, { .0135, .982, .0010, .9010, .0090, .0022, .0045, 0 } };
typedef struct { double a0, sit; int sailor; } MaiX;
static V3 mai_skin_(double u, double v, void *x);
static V3 mai_skin_at(double a, double z) { return mai_skin_(fmod(a / (2 * M_PI) + 1, 1), CLAMP((z - .725) / .125, 0, 1), NULL); }
/* the knitting: how much it stands out at s across and z along, both in the size of the body */
static double mai_knit(double s, double z) {
  double c = floor(s / .0215 + .5), d = s - c * .0215, best = 0;
  int wide = ((int)fabs(c) & 1) == 0;
  double A = wide ? .0042 : .0022, w = wide ? .0036 : .0022, k = 2 * M_PI / (wide ? .03 : .017);
  FOR(i, 2) {
    double q = (d - (i ? -1 : 1) * A * sin(k * z)) / w, over = .75 + .25 * (i ? -1 : 1) * cos(k * z);
    if (fabs(q) < 1) best = fmax(best, sqrt(1 - q * q) * over);
  }
  return best * .0026 - .0006 * (fabs(fabs(d) - .0088) < .0011);
}
static const double mai_card[][4] = { { .458, .101, .088, 0 }, { .484, .103, .09, 0 }, { .5, .109, .095, 0 }, { .56, .102, .086, 0 }, { .63, .091, .071, 0 }, { .7, .088, .062, 0 }, { .737, .0785, .053, .002 }, { .749, .068, .0475, .0035 }, { .757, .0572, .0425, .0055 }, { .7638, .0485, .0362, .008 }, { .770, .0385, .030, .0098 } };
static double mai_gap(double z) { return z > .62 ? .034 + .0075 * pow((z - .62) / .15, 1.3) : .034 + (.62 - z) * .13; }
static double mai_cz(double v) { return .458 + .3066 * v; }
static double mai_u0(double z) {                             /* where the front edge is, as an angle */
  return asin(CLAMP(mai_gap(z) / mai_tab(mai_card, COUNT(mai_card), z, 1), -.999, .999));
}
static V3 mai_card_at(double a, double z, double off) {      /* a: 0 in front, towards her left */
  double rx = mai_tab(mai_card, COUNT(mai_card), z, 1), ry = mai_tab(mai_card, COUNT(mai_card), z, 2), y = mai_tab(mai_card, COUNT(mai_card), z, 3);
  return v3(sin(a) * (rx + off), y - cos(a) * (ry + off), z);
}
static V3 mai_cardigan(double u, double v, void *x) {
  double z = mai_cz(v), a0 = mai_u0(z), a = a0 + u * (2 * M_PI - 2 * a0), s = (a - M_PI) * .088, off;
  if (x) off = .0009 + .0014 * CLAMP((fmin(a - a0, 2 * M_PI - a0 - a) * .095 - .017) / .03, 0, 1) * CLAMP((.7646 - z) / .015, 0, 1);                                        /* the drawn line around it does not follow the stitches */
  else if (z < .486) off = .0013 * cos((a - M_PI) * 60) - .001;                          /* the ribbed hem */
  else off = mai_knit(s, z) * CLAMP((z - .486) / .006, 0, 1) * CLAMP((.7646 - z) / .012, 0, 1) * CLAMP((fmin(a - a0, 2 * M_PI - a0 - a) * .095 - .013) / .012, 0, 1);
  return mai_card_at(a, z, off);
}
static V3 mai_placket(double u, double v, void *x) {         /* the band up one side, around the neck and down the other */
  double l = u * 3, w = (.5 - v) * 2, t = .0033 * sqrt(fmax(1 - pow(fabs(w), 4), 0)) + .0002, wd = .0068, z, a;
  double rib = .0005 * cos(u * 2 * M_PI * 105) * (1 - w * w);
  V3 p;
  (void)x;
  if (l <= 1.25 || l >= 1.75) {
    double k = l <= 1.25 ? l / 1.25 : (3 - l) / 1.25, sg = l <= 1.25 ? 1 : -1, r;
    z = .458 + .3054 * k, a = mai_u0(z), r = mai_tab(mai_card, COUNT(mai_card), z, 1);
    a += w * wd / fmax(r * fabs(cos(a)) + .03 * fabs(sin(a)), .02);
    p = mai_card_at(sg * a, z, t + rib);
    p.z += w * .001;
    return p;
  }
  a = mai_u0(.7634), a = a + (l - 1.25) / .5 * (2 * M_PI - 2 * a);
  p = mai_card_at(a, .7634 - w * .0036, t * .7 + rib), p.z += t * .8;
  return p;
}
/* the school uniform: a white blouse with a navy collar, a scarf, a pleated skirt */
static const double mai_uni[][4] = { { .562, .0765, .0605, 0 }, { .6, .0715, .0570, 0 }, { .65, .0690, .0555, 0 }, { .7, .0720, .0555, 0 }, { .737, .0735, .0505, .002 }, { .757, .0605, .0425, .005 }, { .770, .0445, .0350, .008 }, { .779, .0322, .0288, .010 }, { .786, .0252, .0243, .0108 }, { .792, .0222, .0222, .011 } };
static double mai_vee(double a) { return .7885 - .0725 * pow(fmax(1 - fabs(a) / 1.12, 0), .95); }      /* a: from -pi to pi, 0 in front */
static V3 mai_uni_at(double a, double z, double off) {
  int n = COUNT(mai_uni);
  return v3(sin(a) * (mai_tab(mai_uni, n, z, 1) + off), mai_tab(mai_uni, n, z, 3) - cos(a) * (mai_tab(mai_uni, n, z, 2) + off), z + off * CLAMP((z - .735) / .03, 0, 1));
}
static V3 mai_sailor(double u, double v, void *x) {
  double a = remainder(u * 2 * M_PI, 2 * M_PI), z = .562 + (mai_vee(a) - .562) * v, g = CLAMP((.66 - z) / .09, 0, 1);
  (void)x;
  return mai_uni_at(a, z, g * .0011 * cos(a * 13 + sin(a * 3)) + (z < .567 ? .0007 : 0));
}
static double mai_flap(double a, double d) {                 /* how far down the collar reaches: slanting to the shoulder in front, square behind; d: this much inside of its edge */
  double b = fabs(remainder(a, 2 * M_PI)), s = sin(b), w = .0605 - d, lo = .7, hi = .787;
  int n = COUNT(mai_uni);
  if (b > M_PI / 2 && s * mai_tab(mai_uni, n, .737, 1) < w) return .689 + d;
  if (b > 1.45) lo = .737;
  FOR(i, 30) {
    double z = (lo + hi) / 2, x = s * mai_tab(mai_uni, n, z, 1);
    if (b > 1.45 ? x < w : z > .7085 + d * 1.25 + .0505 * pow(x / w, 1.9)) hi = z;
    else lo = z;
  }
  return hi;
}
static V3 mai_collar(double u, double v, void *x) {          /* v: 0 at its edge, 1 around the neck */
  double a = (u - .5) * 2 * M_PI, z0 = mai_flap(a, 0), z1 = fmax(mai_vee(a) + .0012, z0 + .001);
  (void)x;
  return mai_uni_at(a, z0 + (z1 - z0) * v, .0036 - .0012 * v);
}
static void mai_stripes(Hum *h) {                            /* two white lines along the collar */
  FOR(k, 2) {
    V3 p[321];
    FOR(i, 321) {
      double a = -3.3 + i / 320. * 6.6, z = mai_flap(a, .0045 + k * .0036);
      p[i] = mai_uni_at(a, fmin(z, mai_vee(a) - .001), .0046);
    }
    hum_lock(h, p, 321, v3(0, 0, .72), .0009, .0005, 1, HM_SOCK);
  }
}
static V3 mai_insert(double u, double v, void *x) {          /* the cloth behind the opening */
  double a = (u - .5) * 1.9, z = .708 + (.7545 - .708 + .006 * a * a) * v;
  V3 p = mai_uni_at(a, z, -.0042), s = mai_skin_at(a, z);
  (void)x;
  if (hypot(p.x, p.y) < hypot(s.x, s.y) + .0022) p = vadd(s, vmul(vnorm(v3(s.x, s.y, 0)), .0022));
  return p;
}
static double mai_neck(double a) { return .775 - .018 * pow(.5 + .5 * cos(a), 1.5) - .021 * (.5 - .5 * cos(a)); }      /* the neckline is lower in front */
static V3 mai_blouse(double u, double v, void *x) {
  static const double t[][4] = { { .6, .049, .036, 0 }, { .628, .051, .038, 0 }, { .642, .058, .0445, 0 }, { .665, .059, .046, 0 }, { .7, .0615, .0475, 0 }, { .73, .064, .0445, 0 }, { .75, .056, .0395, .002 }, { .764, .043, .0315, .004 }, { .771, .038, .029, .005 } };
  double a = u * 2 * M_PI, z = .6 + (mai_neck(a) - .6) * v, f = cos(a * 46) * .0009 * CLAMP((mai_neck(a) - .012 - z) / .012, 0, 1), d = fabs(sin(a)) * .06;
  (void)x;
  if (cos(a) > 0 && d < .0052) f = .0012;                    /* where the buttons are */
  return v3(sin(a) * (mai_tab(t, COUNT(t), z, 1) + f), mai_tab(t, COUNT(t), z, 3) - cos(a) * (mai_tab(t, COUNT(t), z, 2) + f), z);
}
static V3 mai_lace(double u, double v, void *x) {            /* the scalloped neckline; x: which of the two */
  int in = *(int *)x;
  double a = u * 2 * M_PI, sc = fabs(cos(a * 13)), z = mai_neck(a) - .003 + v * (.0045 + .0028 * sc);
  V3 p = mai_blouse(u, 1, NULL), d = vnorm(v3(p.x, p.y, 0));
  p = vmad(p, d, .0016 - v * .0014 - in * .0022), p.z = z + in * .0035;
  return p;
}
static V3 mai_skin_(double u, double v, void *x) {           /* chest, neck and up into the head */
  static const double t[][4] = { { .725, .06, .042, 0 }, { .745, .054, .0375, .002 }, { .762, .0435, .0315, .004 }, { .773, .03, .0235, .007 }, { .782, .021, .0192, .01 }, { .795, .0168, .0172, .011 }, { .815, .0163, .017, .01 }, { .85, .0185, .0185, .008 } };
  double z = .725 + .125 * v, a = u * 2 * M_PI;
  (void)x;
  return v3(sin(a) * mai_tab(t, COUNT(t), z, 1), mai_tab(t, COUNT(t), z, 3) - cos(a) * mai_tab(t, COUNT(t), z, 2), z);
}
static V3 mai_chin(double u, double v, void *x) {            /* the shadow of the chin on the neck */
  double a = u * 2 * M_PI, z0 = .776 + .011 * pow(fabs(sin(a)), 1.5) + (cos(a) < 0 ? .02 * -cos(a) : 0), z = z0 + (.845 - z0) * v;
  V3 p = mai_skin_(u, (z - .725) / .125, x);
  return vadd(p, vmul(vnorm(v3(p.x, p.y - .01, 0)), .0005));
}
static V3 mai_skirt(double u, double v, void *x) {
  static const double t[][4] = { { .262, .139, .116, 0 }, { .33, .126, .104, 0 }, { .4, .111, .089, 0 }, { .47, .09, .07, 0 }, { .53, .078, .06, 0 }, { .58, .061, .046, 0 }, { .612, .051, .0385, 0 } };
  const MaiX *q = x;
  double z = .262 + .35 * v, y = .298 + .314 * v, a = u * 2 * M_PI, g = pow(1 - v, 1.05), w = cos(a * 9 + .5 * sin(a * 2)), f = 1 + g * .135 * ((w > 0 ? w : -pow(-w, 1.6)) + .35 * cos(a * 5 + 1));
  f *= 1 - .06 * (1 - v);
  if (q->sailor) {                                           /* knife pleats */
    double k = u * 26, r = k - floor(k);
    f = (1 - .1 * (1 - v)) * (1 + (.012 + .07 * (1 - v)) * (r < .86 ? r / .86 - .5 : (1 - r) / .14 - .5)), g = 0;
  }
  V3 p = v3(sin(a) * mai_tab(t, COUNT(t), z, 1) * f, -cos(a) * mai_tab(t, COUNT(t), z, 2) * f, y - .005 * g * (w + .4 * cos(a * 2)));
  if (q->sit > 0 && p.z < .52) {                             /* over the lap */
    double d = CLAMP((.52 - p.z) / .05, 0, 1), an = -q->sit * d * DEG, dy = p.y, dz = p.z - .5, k = 1 - .3 * d;
    p.y = dy * cos(an) * k - dz * sin(an), p.z = .5 + dy * sin(an) * k + dz * cos(an);
    p.x *= 1 - .18 * d;
  }
  return p;
}
static const double mai_arm[2][9][4] = {                     /* half widths of the sleeve: slim, round at the elbow, a little loose above the cuff */
  { { -.1500, .001, 0, 0 }, { -.1465, .0125, 0, 0 }, { -.1375, .0212, 0, 0 }, { -.125, .0246, 0, 0 }, { -.085, .0262, 0, 0 }, { -.035, .0284, 0, 0 }, { -.010, .0284, 0, 0 }, { .008, .0222, 0, 0 }, { .0205, .001, 0, 0 } },
  { { -.1130, .0166, 0, 0 }, { -.1105, .0190, 0, 0 }, { -.1045, .0238, 0, 0 }, { -.0930, .0268, 0, 0 }, { -.0650, .0262, 0, 0 }, { -.0300, .0248, 0, 0 }, { 0, .0244, 0, 0 }, { .0150, .0190, 0, 0 }, { .0246, .001, 0, 0 } } };
static V3 mai_hem(double u, double v, void *x) {             /* a white line above the hem */
  V3 p = mai_skirt(u, .045 + .02 * v, x);
  return vadd(p, vmul(vnorm(v3(p.x, p.y, 0)), .0013));
}
static void mai_folds(Hum *h, MaiX *x) {                     /* drawn along the skirt: the edge of every pleat, or the shade in the valleys */
  int n = x->sailor ? 26 : 9;
  FOR(i, n) {
    V3 p[16];
    double u = (i + .86) / 26, top = x->sailor ? .93 : .62 + .25 * fmod(i * .618 + .2, 1.);
    if (!x->sailor) {
      double a = (2 * i + 1) * M_PI / 9;
      FOR(k, 12) a = ((2 * i + 1) * M_PI - .5 * sin(a * 2)) / 9;
      u = a / (2 * M_PI);
    }
    FOR(j, 16) p[j] = mai_skirt(u, .004 + (top - .004) * j / 15., x), p[j] = vadd(p[j], vmul(vnorm(v3(p[j].x, p[j].y, 0)), .0008));
    hum_lock(h, p, 16, v3(0, 0, 2), x->sailor ? .0011 : .0033, .0006, x->sailor ? .5 : -.05, x->sailor ? HM_PLEAT : HM_FOLD);
  }
}
static void mai_cables(Hum *h, int k) {                      /* the twists of the knitting, drawn; k: 0 cardigan, 1 upper sleeve, 2 lower sleeve */
  for (int c = k ? 0 : -8; c <= (k ? 0 : 8); c += 2) FOR(t, 2) {
    enum { N = 110 };
    V3 p[N];
    double z0 = k == 1 ? -.118 : k ? -.09 : .494, z1 = k == 1 ? -.012 : k ? .002 : .728;
    int n = 0;
    FOR(i, N) {
      double z = z0 + (z1 - z0) * i / (N - 1), s = c * .0215 + (t ? 1 : -1) * .0058 * sin(2 * M_PI / .03 * z), a, r;
      if (!k) {
        double a0 = mai_u0(z);
        a = M_PI + s / .088;
        if (fmin(a - a0, 2 * M_PI - a0 - a) * .095 < .017) break;
        p[n++] = mai_card_at(a, z, .0031);
      }
      else a = M_PI / 2 + s / .029, r = mai_tab(mai_arm[k - 1], 9, z, 1) * (k > 1 ? .92 : .93) + .0029, p[n++] = v3(sin(a) * r, -cos(a) * r, z);
    }
    if (n > 20) hum_lock(h, p, n, v3(0, 0, 2), .0006, .0004, .97, HM_KNOT);
  }
}
static V3 mai_belt(double u, double v, void *x) {
  double a = u * 2 * M_PI, o = .0018 * sqrt(fmax(1 - pow(fabs(2 * v - 1), 6), 0));
  (void)x;
  return v3(sin(a) * (.0525 + o), -cos(a) * (.0395 + o), .604 + .026 * v);
}
static V3 mai_sleeve(double u, double v, void *x) {          /* x: 0 upper, 1 lower; from the joint */
  int k = *(int *)x & 1, line = *(int *)x & 2, plain = *(int *)x & 4;
  const double (*q)[4] = mai_arm[k];
  double a = u * 2 * M_PI, z = q[0][0] + (q[8][0] - q[0][0]) * v, r = mai_tab(q, 9, z, 1) * (k ? .92 : .93), s = remainder(a - M_PI / 2, 2 * M_PI) * .029;
  if (plain) r = r * .93 + (line ? .001 : 0);
  else if (line) r += .0021;
  else r += mai_knit(s, z) * CLAMP((r - .02) / .008, 0, 1) * (fabs(s) < .032 ? .9 : .2);
  if (k) r += .0011 * cos(a * (plain ? 14 : 9)) * CLAMP((-.09 - z) / .012, 0, 1);                  /* gathered at the cuff */
  return v3(sin(a) * r, -cos(a) * r, z);
}
static void mai_crease(Hum *h, int k, double a0, double z0, double a1, double z1, double sag) {      /* a fold drawn on a sleeve */
  V3 p[9], o;
  FOR(i, 9) {
    double t = i / 8., a = a0 + (a1 - a0) * t, z = z0 + (z1 - z0) * t - sag * sin(M_PI * t), r = mai_tab(mai_arm[k], 9, z, 1) * (k ? .92 : .93) + .0014;
    p[i] = v3(sin(a) * r, -cos(a) * r, z);
  }
  o = v3(0, 0, (z0 + z1) / 2);
  hum_lock(h, p, 9, o, .0009, .0004, .3, HM_CREASE);
}
static V3 mai_cuff(double u, double v, void *x) {
  double a = u * 2 * M_PI, z = -.139 + .031 * v, e = fabs(2 * v - 1), r = .0172 + .0025 * sqrt(fmax(1 - pow(e, 6), 0)) + (x ? 0 : .0008 * cos(a * 22));
  return v3(sin(a) * r, -cos(a) * r, z);
}
static V3 mai_frill(double u, double v, void *x) {           /* at the top of the socks */
  double a = u * 2 * M_PI, w = .5 + .5 * cos(a * 11);
  (void)x;
  return v3(sin(a) * (.0184 + .0045 * v * (.6 + .4 * w)), .0037 - cos(a) * (.0194 + .0045 * v * (.6 + .4 * w)), .1285 - .001 * v + v * .0065 * (.5 + .5 * w));
}
static double mai_shoe(V3 p) {
  double d = ell_(p, v3(0, -.058, .012), v3(.0225, .038, .0195)), top = .0295 + fmax(p.y + .046, 0) * .3;
  d = smin_(d, cap_(p, v3(0, .012, .022), v3(0, .012, .04), .0205), .03);
  d = smin_(d, cap_(p, v3(0, -.045, .013), v3(0, .012, .016), .0195), .02);
  return fmax(fmax(d, p.z - top), .004 - p.z);
}
static V3 mai_palm(double u, double v, void *x) {            /* from the wrist (v = 1) to the knuckles, a soft flat shape */
  static const double t[][4] = { { -.0375, .001, .001, 0 }, { -.0365, .0085, .0032, 0 }, { -.034, .0128, .0050, 0 }, { -.028, .0143, .0061, 0 }, { -.018, .0137, .0068, 0 }, { -.008, .0109, .0072, 0 }, { .002, .0092, .0078, 0 }, { .014, .0094, .0082, 0 } };
  double a = u * 2 * M_PI, z = -.0375 + .0515 * v;
  (void)x;
  return v3(sin(a) * mai_tab(t, COUNT(t), z, 2), -cos(a) * mai_tab(t, COUNT(t), z, 1) + .0008, z);
}
static void mai_finger(Hum *h, V3 c, V3 d, V3 bend, double len, double r, const double b[3]) {      /* from c along d, turned towards bend at three joints */
  enum { N = 16 };
  V3 p[N];
  double a = 0;
  FOR(i, N) {
    double s = i / (N - 1.);
    p[i] = c;
    a = b[0] * CLAMP(s / .12, 0, 1) + b[1] * CLAMP((s - .38) / .14, 0, 1) + b[2] * CLAMP((s - .68) / .12, 0, 1);
    c = vadd(c, vmul(vadd(vmul(d, cos(a)), vmul(bend, sin(a))), len / (N - 1)));
  }
  hum_lock(h, p, N, vadd(p[N / 2], vmul(vcross(d, bend), 1)), r, r * .92, .82, HM_SKIN);
}
static void mai_hand(Hum *h, V3 e, double q, const char *how) {  /* below e, the palm towards the body */
  static const struct { const char *n; double f[4][3], th[3], out, fan; } hd[] = {      /* bends of the fingers from the index, of the thumb; how far the thumb stands off; how far the fingers are spread */
    { "relaxed", { { .1, .22, .12 }, { .18, .32, .18 }, { .26, .4, .22 }, { .3, .42, .24 } }, { .1, .15, .1 }, .5, .05 },
    { "fist", { { 1.35, 1.65, .8 }, { 1.4, 1.7, .85 }, { 1.4, 1.7, .85 }, { 1.4, 1.65, .8 } }, { .7, .7, .4 }, .25, 0 },
    { "hold", { { .62, .62, .3 }, { .7, .72, .35 }, { .85, .85, .4 }, { .95, .95, .45 } }, { .55, .25, .1 }, .5, .03 },
    { "flat", { { .02, .05, .03 }, { .02, .05, .03 }, { .03, .06, .04 }, { .05, .08, .05 } }, { .02, .05, .05 }, .55, .06 },
    { "open", { { -.05, .12, .08 }, { -.02, .1, .06 }, { .04, .14, .08 }, { .08, .2, .1 } }, { -.05, .05, .05 }, .85, .17 } };
  static const double ln[] = { .0305, .034, .0315, .0255 }, wd[] = { .0039, .004, .0038, .0034 };
  int k = 0, v0 = h->m->nv;
  FOR(i, COUNT(hd)) if (!strcmp(hd[i].n, how)) k = i;
  mai_surf(h, 28, 16, 1, mai_palm, NULL, HM_SKIN);
  FOR(i, 4) {
    double y = (i - 1.5) * .0068, f = (i - 1.35) * hd[k].fan;
    mai_finger(h, v3(0, y, -.031 + fabs(i - 1.1) * .0014), vnorm(v3(0, sin(f), -cos(f))), v3(-1, 0, 0), ln[i], wd[i], hd[k].f[i]);
  }
  {
    double o = hd[k].out;
    mai_finger(h, v3(-.0012, -.0062, -.0085), vnorm(v3(-.25, -sin(o), -cos(o))), vnorm(v3(-.8, .6, 0)), .0305, .0046, hd[k].th);
  }
  FOR(i, h->m->nv - v0) {
    V3 *p = &h->m->v[v0 + i];
    *p = vadd(v3(p->x * q, p->y, p->z), e);
  }
  if (q < 0) {                                               /* mirrored: turn the faces round */
    PMesh *m = h->m;
    FOR(f, m->nf) if (m->c[m->fo[f]] >= v0) for (int a = m->fo[f], b = m->fo[f + 1] - 1; a < b; a++, b--) { int t = m->c[a]; m->c[a] = m->c[b], m->c[b] = t; }
  }
}
static const double mai_left[][5] = { { .0165, .984, .0590, .8930, .0128 }, { .019, .988, .0660, .8830, .0140 } };
static void mai_hair(Hum *h) {
  enum { K = 72, L = 22 };
  int id[L + 1][K], c = pm_vert(h->m, mai_scalp(0, 0, 0), 0);
  FOR(j, K) {                                                /* what is under the locks */
    double f = 2 * M_PI * j / K, b = f > M_PI ? f - 2 * M_PI : f, a = fabs(b), side = b > 0 ? 1.72 : 1.3, zl = a < side - .25 ? .945 : a < side ? .945 - (a - side + .25) / .25 * .105 : .84;
    if (b > .95 && b < side) zl = fmin(zl, .945 - CLAMP((b - .95) / .2, 0, 1) * .045);
    if (a < .9) zl = .955 + .012 * cos(b * 1.7);
    FOR(i, L + 1) {
      double s = (double)(i + 1) / (L + 1), z = 1 - s * (1 - zl);
      V3 p;
      if (z > .908) p = mai_scalp(f, acos(CLAMP((z - .908) / .091, -1, 1)), 0);
      else {
        double u = (.908 - z) / .118;
        p = mai_scalp(f, M_PI / 2, 0), p.x *= 1 + .2 * u, p.y = .008 + (p.y - .008) * (1 + .08 * u), p.z = z;
      }
      if (i == L) p.x *= .9, p.y = .008 + (p.y - .008) * .9;
      id[i][j] = pm_vert(h->m, p, 0);
    }
  }
  FOR(j, K) {
    int k = (j + 1) % K, t[3] = { c, id[0][j], id[0][k] };
    pm_face(h->m, 3, t, HM_HAIR, SMOOTH);
    FOR(i, L) {
      int q[4] = { id[i][j], id[i + 1][j], id[i + 1][k], id[i][k] };
      pm_face(h->m, 4, q, i > L - 8 ? HM_INNER : HM_HAIR, SMOOTH);
    }
  }
  FOR(i, 15) {                                               /* inside, behind the neck */
    double f = 1.7 + (2 * M_PI - 3.2) * i / 14, j = fmod(i * 4.7, 1.);
    mai_fall(h, (MaiFall){ f, 1.2, f, .797 + .008 * j, .02, -.06, .05, .0195, .006, -.010, .72, HM_INNER, 0 });
  }
  FOR(r, 2) {                                                /* back and sides: broad locks whose ends part and turn */
    int n = r ? 12 : 13;
    FOR(i, n) {
      double a0 = 1.56, a1 = 2 * M_PI - 1.27, f = a0 + (a1 - a0) * (i + r * .5) / (n - r * 0.), j = fmod(i * 7.7 + r * 3.1, 1.), k = fmod(i * 3.37 + r * 1.9, 1.), sg = f > M_PI ? -1 : 1, full = .12 + .17 * fabs(sin(f)), up = .006 * pow(fabs(sin(f)), 1.5), f0 = f + (M_PI - f) * .1;
      mai_fall(h, (MaiFall){ f0, .1 + .05 * r, f, .794 + up + .008 * j - r * .003, full, i % 3 ? -.1 - .08 * k : .14 + .1 * k, sg * .1 * (k - .3), .0245, .0062, .0008 + .003 * r, .56, HM_HAIR, r ? .944 - .012 * fabs(sin(f)) + .004 * k : 0 });
      FOR(z, 1 + (i % 2 == r)) {                            /* the ends beside it */
        double g = f + (z ? .1 : -.1), tt = z == (i & 1) ? .24 + .14 * j : -.2 - .1 * k;
        mai_fall(h, (MaiFall){ f0 + (z ? .05 : -.05), .5, g, .789 + up + .012 * fmod(j + z * .47, 1.), full + .01, tt, sg * (z ? .26 : -.12) * (.6 + k * .5), .0112, .0044, .0016 + .003 * r, .5, HM_HAIR, 0 });
      }
    }
  }
  FOR(i, 9) {                                                /* thin ones in loose curves */
    double f = 1.6 + (2 * M_PI - 2.85) * i / 8, j = fmod(i * 5.3, 1.);
    mai_fall(h, (MaiFall){ f + .03, .5 + .4 * j, f, .8 + .014 * j, .34 + .05 * j, i & 1 ? -.2 : .16, (f > M_PI ? -.3 : .3) * j, .0023, .0018, .005, .5, HM_HAIR, 0 });
  }
  FOR(k, 2) FOR(i, 2) mai_fall(h, (MaiFall){ k ? 1.35 : -1.3, .5, (k ? 1.5 : -1.42) + (k ? .12 : -.12) * i, .812 + .011 * i, .44 - .08 * i, -.26 + .1 * i, 0, .0017, .0014, .005, .45, HM_HAIR, 0 });      /* bowed out beside the cheeks */
  /* her right: over the temple and in front of the ear down to the jaw */
  FOR(i, 3) mai_fall(h, (MaiFall){ -.66 - i * .13, .2, -.86 - i * .13, .872 - i * .022, .0, -.03, .05, .0145, .005, .0004 + i * .0006, .55, HM_HAIR, .941 - i * .003 });
  mai_fall(h, (MaiFall){ -1.0, .2, -1.06, .812, -.08, -.1, .1, .0165, .005, .0024, .5, HM_HAIR, .934 });
  mai_fall(h, (MaiFall){ -1.12, .2, -1.27, .806, .2, .12, -.1, .0205, .0055, .0034, .52, HM_HAIR, .931 });
  mai_fall(h, (MaiFall){ -.95, .3, -.99, .826, -.1, -.12, .08, .0042, .003, .0034, .45, HM_HAIR, 0 });
  /* her left: swept from the parting past the pin; the ear shows, a lock falls in front of it */
  FOR(i, 5) mai_fall(h, (MaiFall){ .8 + i * .14, .2, 1.0 + i * .17, i < 4 ? .884 - i * .004 : .806, i < 4 ? -.02 : .16, 0, 0, .0155, .005, .001 + (i & 1) * .0012, .6, HM_HAIR, i & 1 ? 0 : .938 });
  mai_fall(h, (MaiFall){ .82, .3, .83, .812, .03, .12, .1, .0058, .0034, .0024, .45, HM_HAIR, 0 });
  mai_fall(h, (MaiFall){ .84, .3, .88, .828, .08, .1, .1, .0024, .002, .0034, .45, HM_HAIR, 0 });
  FOR(i, COUNT(mai_fringe)) {
    const double *b = mai_fringe[i];
    mai_bang(h, b[0], b[1], b[2], b[3], b[4], b[5], .56, b[6], b[7]);
  }
  mai_bang(h, .003, .989, -.0500, .8745, .0028, .0055, .4, .007, 0), mai_bang(h, .007, .984, -.0265, .8805, .0026, .0055, .4, .007, 0), mai_bang(h, .012, .976, -.0060, .8890, .0024, .0052, .4, .006, 0);
  FOR(i, COUNT(mai_left)) mai_bang(h, mai_left[i][0], mai_left[i][1], mai_left[i][2], mai_left[i][3], mai_left[i][4], .0018 + .0012 * (i & 1), .6, 0, .95 - .003 * i);
  mai_bang(h, .0155, .976, .0500, .8850, .0024, .0050, .4, -.004, 0);
  {
    double f = .84, z = .912;
    V3 n = v3(sin(f), -cos(f) * .92, .28), p = mai_scalp(f, acos((z - .908) / .091), .0095);
    mai_flake(h, p, n, .0155, HM_ACCENT);
  }
}
static void mai_shadow(Hum *h) {                             /* what the fringe throws on the forehead, drawn with a sharp edge */
  FOR(b, COUNT(mai_fringe) + COUNT(mai_left)) {
    const double *q = b < (int)COUNT(mai_fringe) ? mai_fringe[b] : mai_left[b - COUNT(mai_fringe)];
    double hook = b < (int)COUNT(mai_fringe) ? q[6] : 0;
    enum { N = 26 };
    int id[N][2], m = 0;
    FOR(i, N) {
      double s = i / (N - 1.), x = q[0] + (q[2] - q[0]) * mai_ease(q[2] - q[0], s) + hook * pow(fmax(s - .55, 0) / .45, 2) + .0022, z = q[1] + (q[3] - q[1]) * (.72 * s + .28 * s * s) - .0085, w = q[4] * (s < .56 ? 1 : 1 - pow((s - .56) / .44, 1.45)) * 1.05;
      if (z > .962) continue;
      FOR(k, 2) id[m][k] = pm_vert(h->m, hum_on(CLAMP(x + (k ? w : -w), -.0555, .0555), z, .00035 + b * .00002, mai_face_y), 0);
      m++;
    }
    for (int i = 1; i < m; i++) {
      int f[4] = { id[i - 1][0], id[i][0], id[i][1], id[i - 1][1] };
      pm_face(h->m, 4, f, HM_SHADE, SMOOTH);
    }
  }
}
static void mai_face(Hum *h, const char *face) {
  int happy = !strcmp(face, "happy"), shy = !strcmp(face, "shy"), wow = !strcmp(face, "surprise"), puru = !strcmp(face, "puru"), worry = shy || puru;
  FOR(k, 2) {
    double q = k ? 1 : -1, up = wow ? .006 : happy ? .003 : 0;
    double br[4][2] = { { q * .0165, .9135 + up + (worry ? .004 : 0) }, { q * .025, .9155 + up + (worry ? .001 : 0) }, { q * .0355, .9135 + up - (worry ? .002 : 0) }, { q * .046, .906 + up - (worry ? .005 : 0) } };
    mai_stroke(h, br, 4, .0004, .0014, .0008, HM_DARK);
    mai_patch(h, q * .0345, .8595, .0175 * (shy ? 1.3 : 1), .0098 * (shy ? 1.25 : 1), .0092 * (shy ? 1.3 : 1), 0, .0003, HM_BLUSH);
    FOR(i, 4) {
      double x = q * .0345 + (i - 1.5) * .0034, d = (i & 1) * .0008, l[2][2] = { { x + .0011, .8616 - d }, { x - .0009, .8576 - d } };
      mai_stroke(h, l, 2, .0002, .0005, .0012, HM_LINE);
    }
    if (worry) mai_patch(h, q * (.044), .8725, .002, .0022, .0022, 0, .0024, HM_GLINT);      /* a tear about to fall */
  }
  {
    double n[2][2] = { { -.0004, .8583 }, { .0006, .8578 } };
    mai_stroke(h, n, 2, .0006, .001, .0009, HM_LINE);
  }
  if (puru) {
    double m[5][2] = { { -.0085, .8415 }, { -.0045, .8442 }, { .0003, .8425 }, { .0045, .8445 }, { .0085, .841 } };
    mai_stroke(h, m, 5, .0009, .0016, .0011, HM_LINE);
  }
  else if (!strcmp(face, "smile") || !strcmp(face, "wink") || !strcmp(face, "calm")) {
    double m[3][2] = { { -.0105, .8465 }, { 0, .8425 }, { .0105, .8465 } };
    mai_stroke(h, m, 3, .0007, .0015, .0011, HM_LINE);
  }
  else {
    int glad = !strcmp(face, "happy");
    double a = wow ? .0168 : shy ? .0155 : glad ? .0148 : .0124, z = wow ? .843 : shy ? .8415 : glad ? .846 : .8455, up = wow ? .0122 : shy ? .0045 : -.0008, dn = wow ? .0150 : shy ? .006 : glad ? .0172 : .0134;
    mai_patch(h, 0, z, a + .0008, up + .0008, dn + .0007, 0, .0008, HM_DARK);
    mai_patch(h, 0, z, a, up, dn, 0, .0013, HM_MOUTH);
    mai_patch(h, 0, z - dn * (wow ? .1 : .24), a * .9, wow ? .0078 : dn * .1, dn * (wow ? .82 : .7), 0, .0018, HM_TONGUE);
    if (!shy && !wow) mai_patch(h, 0, z, a * .84, up * .7, .0021, 0, .0021, HM_WHITE);
  }
}
static void mai_eyes(Hum *h, const char *face) {
  int wow = !strcmp(face, "surprise");
  FOR(k, 2) {
    double q = k ? 1 : -1, x = q * .0333, z = .8785, op = wow ? 1.13 : 1, s = wow ? .8 : 1;
    int shut = !strcmp(face, "happy") || !strcmp(face, "calm") || (k && !strcmp(face, "wink"));
    if (shut) {
      double d = strcmp(face, "calm") ? 1 : -1, l[5][2] = { { x - .0142, z - .002 * d }, { x - .007, z + .0032 * d }, { x, z + .005 * d }, { x + .007, z + .0032 * d }, { x + .0142, z - .002 * d } };
      mai_stroke(h, l, 5, .0009, .0032, .0014, HM_DARK);
      FOR(i, 2) {
        double t[2][2] = { { x + q * (.0095 + i * .003), z + (.0015 - i * .002) * d }, { x + q * (.0145 + i * .002), z + (.003 - i * .0035) * d } };
        mai_stroke(h, t, 2, .0006, .0014, .0015, HM_DARK);
      }
      continue;
    }
    {
      double i = x - q * .0040, e = .0126 * op;
      mai_patch(h, x, z, .0146, e, .0122 * op, 0, .0007, HM_WHITE);
      mai_patch(h, x, z + e * .62, .0122, e * .36, e * .2, 0, .0010, HM_DIM);
      mai_patch(h, i, z, .0096 * s, .0130 * s, .0128 * s, 0, .0012, HM_DARK);
      mai_patch(h, i, z, .0090 * s, .0125 * s, .0122 * s, 0, .0016, HM_IRIS);
      mai_patch(h, i, z + .0008, .0038 * s, .0060 * s, .0056 * s, 0, .0025, HM_DARK);
      mai_patch(h, i - .0008 * s, z + .0062 * s, .0027 * s, .0032 * s, .0030 * s, .2, .0029, HM_GLINT);
      mai_patch(h, i + .0040 * s, z + .0024 * s, .0010 * s, .0013 * s, .0013 * s, 0, .0029, HM_GLINT);
      mai_patch(h, i + .0032 * s, z - .0070 * s, .0013 * s, .0014 * s, .0014 * s, 0, .0029, HM_GLINT);
    }
    {
      double e = .0126 * op, w_[4][2] = { { x + q * .0030, z + e * 1.07 }, { x + q * .0090, z + e * .84 }, { x + q * .0140, z + e * .42 }, { x + q * .0182, z + e * .22 } }, l[7][2] = { { x - q * .0148, z + e * .3 }, { x - q * .0122, z + e * .74 }, { x - q * .006, z + e * 1.07 }, { x + q * .0008, z + e * 1.14 }, { x + q * .0078, z + e * .93 }, { x + q * .0132, z + e * .44 }, { x + q * .0165, z - e * .05 } };
      double c[4][2] = { { x - q * .0125, z + e * 1.22 }, { x - q * .006, z + e * 1.52 }, { x + q * .002, z + e * 1.52 }, { x + q * .0085, z + e * 1.3 } }, b[3][2] = { { x + q * .001, z - .0122 * op }, { x + q * .008, z - .0108 * op }, { x + q * .0138, z - .0055 * op } };
      mai_stroke(h, l, 7, .0016, .0062, .0027, HM_DARK);
      mai_stroke(h, w_, 4, .0010, .0046, .00275, HM_DARK);
      mai_stroke(h, c, 4, .0002, .0008, .0012, HM_LINE);
      mai_stroke(h, b, 3, .0002, .0007, .0014, HM_LINE);
      FOR(i, 3) {                                            /* single lashes */
        double u = .0108 + i * .0024, lz = z + e * (.82 - i * .34), t[3][2] = { { x + q * u, lz }, { x + q * (u + .0018), lz + .0003 }, { x + q * (u + .0034), lz + .0015 - i * .0005 } };
        mai_stroke(h, t, 3, .0006, .0018, .0028, HM_DARK);
      }
    }
  }
}
#define MAI_LEG .086                                         /* how much longer her legs are than those the joints were made for */
static void mai_sway(Scene *s, int id, double stiff, double damp, double top, double bottom, int both, int res) {      /* it follows with its weight */
  int t = type_find(mod_def, n_mod_def, "CLOTH");
  Mod *m = mod_add(obj_get(s, id), t, 0);
  m->v[0] = stiff, m->v[1] = damp, m->v[8] = top, m->v[9] = bottom, m->v[10] = both, m->v[12] = res, m->v[13] = !both && top > .8;
}
static void mai_build(Hum *h, const char *pose, const char *face, const char *const hand[2], int id[12]) {      /* body, head, eyes, hair, upper and lower arms, thighs, shins as in op_human */
  static const char *const nm[2][4] = { { "Arm.R", "Forearm.R", "Leg.R", "Shin.R" }, { "Arm.L", "Forearm.L", "Leg.L", "Shin.L" } };
  MaiX x = { .sit = !strcmp(pose, "sit") ? 84 : 0, .sailor = !strcmp(h->outfit, "sailor") };
  int zero = 0, one = 1, sl[4] = { 0, 1, 2, 3 }, cloth = HM_KNIT, body, head;
  if (x.sailor) { FOR(i, 4) sl[i] |= 4; cloth = HM_TOP; }
  mai_surf(h, 96, 60, 1, mai_skin_, NULL, HM_SKIN);
  mai_surf(h, 72, 8, 1, mai_chin, NULL, HM_SHADE);
  if (x.sailor) {
    mai_surf(h, 160, 40, 1, mai_sailor, NULL, HM_TOP);
    mai_surf(h, 24, 10, 0, mai_insert, NULL, HM_TOP);
    mai_surf(h, 320, 16, 0, mai_collar, NULL, HM_KNIT);
  }
  else {
    mai_surf(h, 230, 30, 1, mai_blouse, NULL, HM_TOP);
    mai_surf(h, 156, 2, 1, mai_lace, &zero, HM_TOP), mai_surf(h, 156, 2, 1, mai_lace, &one, HM_SOCK);
    FOR(i, 4) {
      V3 p = mai_blouse(0, (.712 - i * .024 - .6) / .15, NULL);
      mai_ball(h, vadd(p, v3(0, -.0012, 0)), v3(.0026, .0016, .0026), HM_SOCK);
    }
    {                                                          /* the necklace */
      V3 p[14], e;
      FOR(k, 2) {
        FOR(i, 14) {
          double t = i / 13., a = (1 - t) * (1 - .15 * t) * 1.7 * (k ? 1 : -1), z = .7815 - .0425 * pow(t, 1.15), u = fmod(a / (2 * M_PI) + 1, 1), nk = mai_neck(a);
          V3 s = mai_skin_(u, CLAMP((z - .725) / .125, 0, 1), NULL), b = mai_blouse(u, CLAMP((z - .6) / (nk - .6), 0, 1), NULL);
          if (z < nk + .003 && hypot(b.x, b.y) > hypot(s.x, s.y)) s = v3(b.x, b.y, z);
          p[i] = vadd(s, vmul(vnorm(v3(s.x, s.y, 0)), .0016));
        }
        hum_lock(h, p, 14, v3(0, 1, .75), .0007, .0007, 1, HM_CHAIN);
      }
      e = p[13];
      mai_ball(h, e, v3(.0015, .0015, .002), HM_CHAIN);
      mai_flake(h, vadd(e, v3(0, -.0012, -.0108)), v3(0, -1, .05), .0093, HM_ACCENT);
    }
  }
  FOR(k, 2) {                                                /* collar bones */
    V3 p[5];
    FOR(i, 5) { p[i] = mai_skin_(((k ? 1 : -1) * (.03 + i * .024) + 1), (.7665 + i * .0011 - .725) / .125, NULL); }
    hum_lock(h, p, 5, v3(0, 1, .77), .0006, .0005, .5, HM_LINE);
  }
  mai_outline(h, .0011, 0);
  if (x.sailor) {
    V3 k = mai_uni_at(0, .7135, .0075);
    mai_stripes(h);
    mai_bow(h, k, .0325, .066, HM_BELT);
    {                                                        /* a snow crystal sewn on, and folds where the cloth gives */
      static const double cr[][5] = { { .95, .640, .55, .618, .003 }, { -.95, .640, -.55, .618, .003 }, { .75, .604, .25, .592, .002 }, { -.75, .604, -.25, .592, .002 }, { 1.35, .700, .95, .682, .003 }, { -1.35, .700, -.95, .682, .003 }, { 2.4, .625, 2.9, .604, .003 }, { -2.4, .625, -2.9, .604, .003 } };
      V3 e = mai_uni_at(.62, .6905, .0016), p[9];
      mai_flake(h, e, v3(e.x, e.y * 1.6, 0), .0078, HM_KNIT);
      FOR(i, COUNT(cr)) {
        FOR(j, 9) p[j] = mai_uni_at(cr[i][0] + (cr[i][2] - cr[i][0]) * j / 8., cr[i][1] + (cr[i][3] - cr[i][1]) * j / 8. - cr[i][4] * sin(M_PI * j / 8.), .0014);
        hum_lock(h, p, 9, v3(0, 0, 2), .0009, .0004, .3, HM_CREASE);
      }
    }
  }
  id[0] = body = hum_part(h, "Body", h->root, v3(0, 0, .5));
  obj_get(h->s, body)->loc[2] += MAI_LEG * h->k;
  mai_surf(h, x.sailor ? 364 : 144, 40, 1, mai_skirt, &x, HM_BOTTOM);
  if (!x.sailor) mai_surf(h, 64, 8, 1, mai_belt, NULL, HM_BELT), mai_bow(h, v3(0, -.045, .616), .040, .066, HM_BELT);
  mai_outline(h, .0010, 0);
  mai_folds(h, &x);
  if (x.sailor) mai_surf(h, 364, 3, 1, mai_hem, &x, HM_SOCK);
  if (!x.sailor) FOR(i, 14) {                                /* folds from the belt */
    V3 p[12];
    double u = (i + .35 + .3 * fmod(i * .618, 1.)) / 14, l = .3 + .4 * fmod(i * 2.7, 1.);
    FOR(j, 12) { p[j] = mai_skirt(u + .006 * sin(j * .2 + i), .955 - l * j / 11., &x); p[j] = vadd(p[j], vmul(vnorm(v3(p[j].x, p[j].y, 0)), .0007)); }
    hum_lock(h, p, 12, v3(0, 0, 2), .0009, .0005, .2, HM_BELT);
  }
  mai_sway(h->s, hum_part(h, "Skirt", body, v3(0, 0, .5)), x.sit ? 16 : 8, .3, x.sit ? .7 : .88, 0, 0, 16);
  if (!x.sailor) {
    mai_surf(h, 420, 8, 0, mai_placket, NULL, HM_KNIT);
    FOR(i, 4) {
      static const double bz[] = { .692, .619, .549, .482 };
      V3 p = mai_card_at(mai_u0(bz[i]), bz[i], .0045), q = mai_card_at(-mai_u0(bz[i]), bz[i], .0036);
      mai_ball(h, p, v3(.0056, .0032, .0056), HM_BUTTON);
      mai_ball(h, vadd(p, v3(0, -.0028, 0)), v3(.0032, .001, .0032), HM_SOLE);
      mai_rod(h, vadd(q, v3(0, 0, -.0045)), vadd(q, v3(0, 0, .0045)), .0008, HM_BUTTON);
    }
    mai_outline(h, .0011, 0);
    mai_surf(h, 230, 120, 0, mai_cardigan, NULL, HM_KNIT), mai_surf(h, 115, 60, 0, mai_cardigan, &one, HM_OUTLINE), mai_cables(h, 0);
    mai_sway(h->s, hum_part(h, "Cardigan", body, v3(0, 0, .5)), 14, .35, .62, 0, 0, 14);
  }
  hum_star(h, v3(0, -.006, .888), mai_head, 128, 96, .2, HM_SKIN);
  mai_shadow(h);
  mai_outline(h, .0011, 0);
  id[1] = head = hum_part(h, "Head", body, v3(0, .01, .808));
  obj_get(h->s, head)->loc[2] -= .021 * h->k;
  FOR(k, 2) {
    double t = k ? 1 : -1;
    V3 p[9];
    g_ear = t;
    for (int f = hum_star(h, v3(t * .0635, .007, .8695), mai_ear, 64, 48, .05, HM_SKIN); f < h->m->nf; f++) {      /* shaded inside */
      V3 e = pm_center(h->m, f);
      if (e.y < .003 && ell_(e, v3(t * .0634, -.0045, .8712), v3(.0056, .02, .0105)) < 0) h->m->fm[f] = HM_SHADE;
    }
    FOR(i, 9) {                                              /* the fold inside */
      double u = -.9 + i * .36, x = t * .0635 + t * .0046 * cos(u) + t * .001, z = .8705 + .0098 * sin(u), y = -.012;
      while (y < .003 && mai_ear(v3(x, y, z)) > 0) y += .0003;
      p[i] = v3(x, y, z);
    }
    hum_lock(h, p, 9, v3(0, 1, .87), .0007, .0004, .7, HM_LINE);
  }
  mai_face(h, face);
  hum_part(h, "Face", head, v3(0, .01, .808));
  mai_eyes(h, face);
  id[2] = hum_part(h, "Eyes", head, v3(0, -.06, .8785));
  mai_hair(h);
  mai_outline(h, .0008, 1);
  id[3] = hum_part(h, "Hair", head, v3(0, .01, .808));
  mai_sway(h->s, id[3], 8.5, .4, .62, .04, 0, 16);
  FOR(k, 2) {
    double q = k ? 1 : -1;
    V3 a = v3(q * .071, .003, .734), e = v3(a.x, a.y, a.z - .125), l = v3(q * .038, 0, .5), n = v3(q * .038, 0, .31);
    int v0 = h->m->nv;
    mai_surf(h, 72, 80, 1, mai_sleeve, &sl[0], cloth), mai_surf(h, 36, 40, 1, mai_sleeve, &sl[2], HM_OUTLINE);
    if (!x.sailor) mai_cables(h, 1);
    mai_crease(h, 0, -.9, -.118, .5, -.104, .002), mai_crease(h, 0, .2, -.1, 1.3, -.088, .002), mai_crease(h, 0, -1.2, -.02, -.3, -.038, .002);
    for (int i = v0; i < h->m->nv; i++) h->m->v[i].x *= q, h->m->v[i].y *= q, h->m->v[i] = vadd(h->m->v[i], a);      /* half a turn */
    id[4 + k] = hum_part(h, nm[k][0], body, a);
    v0 = h->m->nv;
    mai_surf(h, 132, 7, 1, mai_cuff, x.sailor ? &one : NULL, HM_KNIT);
    if (x.sailor) FOR(j, 2) {                                /* white lines on the cuffs */
      V3 p[41];
      FOR(i, 41) p[i] = v3(sin(i * M_PI / 20) * .0199, -cos(i * M_PI / 20) * .0199, -.1195 - j * .0055);
      hum_lock(h, p, 41, v3(0, 0, -.12), .0008, .0005, 1, HM_SOCK);
    }
    for (int i = v0; i < h->m->nv; i++) h->m->v[i] = vadd(h->m->v[i], e);
    mai_hand(h, vadd(e, v3(0, 0, -.137)), q, hand[k]);
    mai_outline(h, .0009, 0);
    v0 = h->m->nv;
    mai_surf(h, 72, 80, 1, mai_sleeve, &sl[1], cloth), mai_surf(h, 36, 40, 1, mai_sleeve, &sl[3], HM_OUTLINE);
    if (!x.sailor) mai_cables(h, 2);
    mai_crease(h, 1, -.7, -.022, .7, -.03, .002), mai_crease(h, 1, -.2, -.088, .3, -.103, 0), mai_crease(h, 1, .9, -.09, 1.2, -.104, 0), mai_crease(h, 1, -1.4, -.086, -1.1, -.102, 0);
    for (int i = v0; i < h->m->nv; i++) h->m->v[i].x *= q, h->m->v[i].y *= q, h->m->v[i] = vadd(h->m->v[i], e);
    id[6 + k] = hum_part(h, nm[k][1], id[4 + k], e);
    mai_sway(h->s, id[6 + k], 24, .35, .93, .42, 1, 12);
    obj_get(h->s, id[6 + k])->rotmode = 5;
    {
      static const Ring r[] = { { -.3074, 0, 0, HM_SKIN, 0 }, { -.3016, .013, .013, HM_SKIN, 0 }, { -.2842, .0225, .0225, HM_SKIN, 0 }, { -.2436, .0252, .026, HM_SKIN, 0 }, { -.1740, .0312, .0325, HM_SKIN, 0 }, { -.0928, .037, .0392, HM_SKIN, 0 }, { 0, .036, .042, HM_SKIN, 0 }, { .02, .025, .03, HM_SKIN, 0 }, { .03, 0, 0, HM_SKIN, 0 } };
      static const Ring s[] = { { -.2261, 0, 0, HM_SKIN, .003 }, { -.2248, .0145, .0145, HM_SKIN, .003 }, { -.2032, .0148, .0152, HM_SKIN, .003 }, { -.1651, .0176, .0190, HM_SKIN, .004 }, { -.1207, .0221, .0240, HM_SKIN, .005 }, { -.0825, .0238, .0256, HM_SKIN, .0045 }, { -.0381, .0231, .0243, HM_SKIN, .002 }, { 0, .0232, .024, HM_SKIN, 0 }, { .014, .018, .018, HM_SKIN, 0 }, { .021, 0, 0, HM_SKIN, 0 } };
      static const Ring w[] = { { .02, 0, 0, HM_SOCK, 0 }, { .022, .014, .016, HM_SOCK, 0 }, { .036, .0166, .018, HM_SOCK, .002 }, { .056, .0158, .0168, HM_SOCK, .003 }, { .085, .0160, .0166, HM_SOCK, .003 }, { .107, .0167, .0172, HM_SOCK, .003 }, { .130, .0189, .0199, HM_SOCK, .0037 }, { .1315, .0170, .0182, HM_SOCK, .0037 } };
      hum_lathe(h, r, COUNT(r), 32, l, 0, 0);
    mai_outline(h, .0010, 0);
      id[8 + k] = hum_part(h, nm[k][2], body, l);
      hum_lathe(h, s, COUNT(s), 32, n, 0, 0);
      n.z = 0, hum_lathe(h, w, COUNT(w), 32, n, 0, 0);
    }
    v0 = h->m->nv;
    if (!x.sailor) mai_surf(h, 132, 3, 1, mai_frill, NULL, HM_SOCK);
    {
      V3 p[7];
      FOR(i, 7) p[i] = v3(0, .004 - .062 * i / 6., .036 - .016 * pow(i / 6., .8));
      hum_lock(h, p, 7, v3(0, -.03, -1), .0165, .0148, 1, HM_SOCK);
    }
    {
      int f0 = hum_star(h, v3(0, -.02, .018), mai_shoe, 48, 32, .13, HM_SHOE);
      for (int f = f0; f < h->m->nf; f++) if (pm_center(h->m, f).z < .0055) h->m->fm[f] = HM_SOLE;
    }
    { static const Ring o[] = { { 0, 0, 0, HM_SOLE, 0 }, { 0, .0185, .0165, HM_SOLE, 0 }, { .012, .0197, .018, HM_SOLE, 0 }, { .013, 0, 0, HM_SOLE, 0 } }; hum_lathe(h, o, COUNT(o), 28, v3(0, .014, 0), 0, 0); }
    if (!x.sailor) mai_bow(h, v3(0, -.0545, .0305), .0125, .009, HM_BELT);
    for (int i = v0; i < h->m->nv; i++) h->m->v[i] = vadd(h->m->v[i], n);
    mai_outline(h, .0010, 0);
    id[10 + k] = hum_part(h, nm[k][3], id[8 + k], v3(n.x, 0, .31));
    obj_get(h->s, id[10 + k])->loc[2] = (.31 - .5 - MAI_LEG) * h->k;
  }
}
static void mai_aim(Scene *s, int up, int lo, V3 a, V3 b, double roll) {      /* the upper arm along a, the lower along b (both hang down at rest) */
  Mat r = mat_id(), f, z;
  V3 d[2] = { vnorm(a), vnorm(b) };
  double q[4];
  int id[2] = { up, lo };
  FOR(i, 2) {
    V3 t = i ? v3(vdot(d[1], v3(r.m[0][0], r.m[1][0], r.m[2][0])), vdot(d[1], v3(r.m[0][1], r.m[1][1], r.m[2][1])), vdot(d[1], v3(r.m[0][2], r.m[1][2], r.m[2][2]))) : d[0], n = v3(0, 0, -1), ax = vcross(n, t);
    Obj *o = obj_get(s, id[i]);
    f = vlen(ax) < 1e-9 ? mat_id() : mat_rot(v3(0, 0, 0), vnorm(ax), acos(CLAMP(vdot(n, t), -1, 1)) / DEG);
    if (i) z = mat_rot(v3(0, 0, 0), v3(0, 0, 1), roll), f = mat_mul(&f, &z);
    mat_q(&f, q), quat_euler(q, o->rotmode, o->rot), euler_quat(o->rot, o->rotmode, o->quat);
    r = f;
  }
}
static int op_human(Scene *s, const J *g, char *err, size_t cap) {
  static const char *const hairs[] = { "short", "bob", "long", "twin", "pony" }, *const outs[] = { "tee", "dress", "hoodie" }, *const poses[] = { "stand", "wave", "banzai", "walk", "sit" }, *const faces[] = { "smile", "open", "wink", "calm" }, *const who[] = { "chibi", "mai" }, *const mfaces[] = { "open", "smile", "wink", "calm", "happy", "shy", "surprise", "puru" }, *const mposes[] = { "chest", "stand", "wave", "banzai", "walk", "sit", "hands" }, *const mouts[] = { "casual", "sailor" }, *const hands[] = { "relaxed", "fist", "hold", "flat", "open" }, *const mos[] = { "none", "walk", "wave", "bounce", "puru" };
  static const struct { const char *n; double c[3], rough; } mm[HM_N] = {
    { "Skin", { 1, .83, .72 }, .7 }, { "Hair", { .024, .0185, .0195 }, .75 }, { "Eye White", { .95, .94, .94 }, .4 }, { "Iris", { .06, .027, .019 }, .25 }, { "Iris Light", { .36, .18, .112 }, .3 }, { "Lash", { .02, .011, .01 }, .6 }, { "Glint", { 1, 1, 1 }, .2 },
    { "Blush", { .97, .33, .26 }, .7 }, { "Mouth", { .56, .15, .125 }, .5 }, { "Blouse", { .45, .58, .82 }, .8 }, { "Skirt", { .84, .55, .53 }, .85 }, { "Pumps", { .4, .255, .195 }, .35 }, { "Sole", { .19, .105, .07 }, .6 }, { "Socks", { .93, .9, .87 }, .85 }, { "Snow", { .7, .83, .97 }, .25 },
    { "Knit", { .93, .865, .76 }, .9 }, { "Button", { .16, .075, .045 }, .35 }, { "Line", { .55, .18, .13 }, .7 }, { "Hair Shine", { .11, .08, .072 }, .8 }, { "Tongue", { .95, .43, .36 }, .5 }, { "Belt", { .74, .41, .4 }, .8 }, { "Chain", { .5, .38, .33 }, .3 }, { "Outline", { .055, .028, .022 }, 1 }, { "Iris Middle", { .2, .092, .056 }, .3 }, { "Hair Inside", { .021, .023, .034 }, .8 }, { "Skin Shade", { .93, .6, .5 }, .8 }, { "Eye Shade", { .62, .6, .7 }, .6 }, { "Crease", { .52, .36, .25 }, .9 }, { "Pleat Line", { .022, .03, .075 }, .9 }, { "Fold", { .66, .395, .40 }, .9 }, { "Cable", { .60, .455, .32 }, .9 } }, md[HM_N0] = {
    { "Skin", { .93, .62, .47 }, .55 }, { "Hair", { .16, .065, .03 }, .38 }, { "Eye White", { .92, .92, .94 }, .3 }, { "Iris", { .03, .09, .2 }, .2 }, { "Iris Light", { .16, .45, .75 }, .2 }, { "Lash", { .025, .012, .01 }, .5 }, { "Glint", { 1, 1, 1 }, .2 },
    { "Blush", { .95, .36, .3 }, .6 }, { "Mouth", { .42, .045, .05 }, .45 }, { "Top", { .95, .42, .2 }, .8 }, { "Bottom", { .07, .15, .36 }, .85 }, { "Shoes", { .82, .1, .1 }, .5 }, { "Sole", { .9, .9, .88 }, .6 }, { "Socks", { .88, .88, .9 }, .85 }, { "Accent", { 1, .8, .16 }, .5 } };
  static const struct { const char *key; int mat; } ck[] = { { "skin_color", HM_SKIN }, { "hair_color", HM_HAIR }, { "eye_color", HM_IRIS2 }, { "top_color", HM_TOP }, { "bottom_color", HM_BOTTOM }, { "shoe_color", HM_SHOE }, { "accent_color", HM_ACCENT } };
  Hum hh = { .s = s, .k = CLAMP(j_num(g, "height", 1.6), .01, 1000) }, *h = &hh;
  const char *pose = j_str(g, "pose", "stand"), *face = j_str(g, "face", "smile"), *hand[2], *mo = j_str(g, "motion", "none");
  const V3 neck = { 0, .012, .495 };
  V3 hipj = { 0, 0, .27 };
  int mai;
  int body, head, hair, eyes, up[2], lo[2], th[2], sh[2], dress, hoodie;
  Obj *o;
  h->hair = j_str(g, "hair", "bob"), h->outfit = j_str(g, "outfit", "tee");
#define ONE_OF(l, v, what) do { int ok_ = 0; FOR(i_, COUNT(l)) ok_ |= !strcmp(l[i_], v); if (!ok_) { Buf b_ = {0}; FOR(i_, COUNT(l)) buf_fmt(&b_, "%s%s", i_ ? ", " : "", l[i_]); snprintf(err, cap, _("%s: %s must be one of: %s"), what, v, b_.p); free(b_.p); return 0; } } while (0)
  ONE_OF(hairs, h->hair, "hair");
  if (strcmp(j_str(g, "character", "chibi"), "mai")) ONE_OF(outs, h->outfit, "outfit");
  ONE_OF(who, j_str(g, "character", "chibi"), "character");
  ONE_OF(mos, mo, "motion");
  if ((mai = !strcmp(j_str(g, "character", "chibi"), "mai"))) {
    pose = j_str(g, "pose", "chest"), face = j_str(g, "face", "open"), h->k = CLAMP(j_num(g, "height", 1.58), .01, 1000) / 1.066, hipj.z = .586;
    h->outfit = j_str(g, "outfit", "casual");
    if (!strcmp(h->outfit, "tee")) h->outfit = "casual";       /* the first in the list of the others */
    ONE_OF(mouts, h->outfit, "outfit");
    ONE_OF(mposes, pose, "pose");
    ONE_OF(mfaces, face, "face");
    hand[0] = j_str(g, "hand_r", !strcmp(pose, "chest") || !strcmp(pose, "hands") ? "fist" : "relaxed"), hand[1] = j_str(g, "hand_l", !strcmp(pose, "hands") ? "fist" : "relaxed");
    FOR(i, 2) ONE_OF(hands, hand[i], i ? "hand_l" : "hand_r");
  }
  else {
    ONE_OF(poses, pose, "pose");
    ONE_OF(faces, face, "face");
  }
  h->name = mai ? "Mai" : "Human";
  dress = !mai && !strcmp(h->outfit, "dress"), hoodie = !mai && !strcmp(h->outfit, "hoodie");
#define HAIR(x) (!strcmp(h->hair, x))
  FOR(i, mai ? HM_N : HM_N0) {
    char nm[64];
    double c[3], rough = mai ? mm[i].rough : md[i].rough;
    const char *name = mai ? mm[i].n : md[i].n;
    Mtl *m;
    Node *n;
    memcpy(c, mai ? mm[i].c : md[i].c, sizeof c);
    if (mai && !strcmp(h->outfit, "sailor")) {
      static const struct { int m; const char *n; double c[3], r; } u[] = { { HM_TOP, "Sailor Blouse", { .9, .9, .93 }, .8 }, { HM_BOTTOM, "Pleated Skirt", { .062, .083, .17 }, .85 }, { HM_KNIT, "Sailor Collar", { .062, .083, .17 }, .85 }, { HM_BELT, "Scarf", { .72, .1, .12 }, .7 }, { HM_SHOE, "Loafers", { .13, .058, .04 }, .35 }, { HM_CREASE, "Crease", { .4, .42, .55 }, .9 } };
      FOR(k, COUNT(u)) if (u[k].m == i) memcpy(c, u[k].c, sizeof c), rough = u[k].r, name = u[k].n;
    }
    if (dress && i == HM_TOP) c[0] = .93, c[1] = .33, c[2] = .45;
    if (dress && i == HM_BOTTOM) c[0] = .9, c[1] = .9, c[2] = .92;
    if (hoodie && i == HM_TOP) c[0] = .13, c[1] = .5, c[2] = .42;
    FOR(k, COUNT(ck)) if (ck[k].mat == i) j_vec(g, ck[k].key, c, 3);
    if (i == HM_IRIS && j_get(g, "eye_color")) j_vec(g, "eye_color", c, 3), c[0] *= .25, c[1] *= .25, c[2] *= .25;
    snprintf(nm, sizeof nm, "%s %s", h->name, name);
    m = mat_add(s, nm);
    n = &m->n[mat_shader(m)];
    FOR(k, 3) n->in[0].v[k] = (float)CLAMP(c[k], 0, 1), m->view[k] = CLAMP(c[k], 0, 1);
    n->in[2].v[0] = (float)rough;
    if (mai && i != HM_GLINT) {                              /* a little light of its own, like a drawing */
      static const double warm[3] = { 1, .93, .9 };
      double e = i == HM_SKIN || i == HM_BLUSH || i == HM_WHITE || i == HM_TONGUE || i == HM_MOUTH || i == HM_SHADE || i == HM_DIM ? .76 : i == HM_HAIR ? .1 : .36;
      FOR(k, 3) n->in[KS_EMIT].v[k] = (float)(c[k] * warm[k]), n->in[0].v[k] *= (float)(1 - e * .85);
      n->in[KS_EMITS].v[0] = (float)e;
    }
    if (i == HM_GLINT) n->in[sock_find(N_PRINCIPLED, "Emission Strength")].v[0] = 1;
    if (i == HM_BLUSH && !mai) n->in[4].v[0] = .42f, m->view[3] = .42;
    if (i == HM_HAIR && !mai) n->in[sock_find(N_PRINCIPLED, "Coat Weight")].v[0] = .25f;
    if (mai && i == HM_BLUSH) {                              /* the skin, redder towards the middle of the cheeks */
      int p = mat_shader(m), q = node_add(m, N_COORD), v[3], r[2];
      double big = strcmp(face, "shy") ? 1 : 1.32, red = strcmp(face, "shy") ? .5 : .72, sk[3] = { mm[HM_SKIN].c[0], mm[HM_SKIN].c[1], mm[HM_SKIN].c[2] };
      j_vec(g, "skin_color", sk, 3);
      FOR(a, 3) {
        v[a] = node_add(m, N_VMATH);
        m->n[v[a]].v[0] = a == 0 ? 10 : a == 1 ? 1 : 2, m->n[v[a]].in[0].from = a ? v[a - 1] : q, m->n[v[a]].in[0].out = a ? 0 : 3, m->n[v[a]].x = -900 + a * 180;
      }
      m->n[v[1]].in[1].v[0] = (float)(.0345 * h->k), m->n[v[1]].in[1].v[2] = (float)((.8595 - .808) * h->k);
      m->n[v[2]].in[1].v[0] = (float)(1 / (.0155 * big * h->k)), m->n[v[2]].in[1].v[1] = 0, m->n[v[2]].in[1].v[2] = (float)(1 / (.0085 * big * h->k));
      {
        int l = node_add(m, N_VMATH);
        m->n[l].v[0] = 7, m->n[l].in[0].from = v[2], m->n[l].x = -360;
        FOR(a, 2) {
          double w = a ? 1 : 1 - .76 * .85;
          r[a] = node_add(m, N_RAMP);
          m->n[r[a]].in[0].from = l, m->n[r[a]].in[0].out = 1, m->n[r[a]].nramp = 4, m->n[r[a]].x = -200, m->n[r[a]].y = -a * 260;
          FOR(b, 4) {
            double t = b / 3., f = red * (1 - t * t * (3 - 2 * t));
            m->n[r[a]].ramp[b][0] = (float)(t * .98), m->n[r[a]].ramp[b][4] = 1;
            FOR(z, 3) m->n[r[a]].ramp[b][1 + z] = (float)((sk[z] + (c[z] - sk[z]) * f) * w * (a ? (z == 0 ? 1 : z == 1 ? .93 : .9) : 1));
          }
        }
      }
      m->n[p].in[0].from = r[0], m->n[p].in[KS_EMIT].from = r[1], m->n[p].in[2].v[0] = .7f;
      FOR(z, 3) m->view[z] = sk[z] + (c[z] - sk[z]) * .3;
    }
    if (mai && i == HM_IRIS) {                               /* dark above, light below */
      int p = mat_shader(m), q = node_add(m, N_COORD), z = node_add(m, N_SEPXYZ), x = node_add(m, N_MATH), r = node_add(m, N_RAMP);
      static const double at[5][2] = { { .02, 1.25 }, { .2, 1 }, { .42, .5 }, { .62, .17 }, { .9, .06 } };
      double b[3];
      memcpy(b, mm[HM_IRIS2].c, sizeof b), j_vec(g, "eye_color", b, 3);
      m->n[z].in[0].from = q, m->n[z].in[0].out = 3;
      m->n[x].v[0] = 4, m->n[x].in[0].from = z, m->n[x].in[0].out = 2, m->n[x].in[1].v[0] = (float)(1 / (.025 * h->k)), m->n[x].in[2].v[0] = .5f;
      m->n[r].in[0].from = x, m->n[r].nramp = 5;
      FOR(a, 5) {
        m->n[r].ramp[a][0] = (float)at[a][0], m->n[r].ramp[a][4] = 1;
        FOR(k, 3) m->n[r].ramp[a][1 + k] = (float)CLAMP(b[k] * at[a][1], 0, 1);
      }
      m->n[p].in[0].from = r, m->n[p].in[KS_EMIT].from = r;
      m->n[q].x = -900, m->n[z].x = -720, m->n[x].x = -540, m->n[r].x = -320;
    }
    if (i == HM_OUTLINE) line_mat(m, c, 0, 0);
    h->mat[i] = m->id;
  }
  FOR(i, s->no) s->o[i].sel = 0;
  o = obj_add(s, j_str(g, "name", h->name), 0);
  h->root = o->id;
  h->m = pm_new();
  if (mai) {
    int id[12];
    mai_build(h, pose, face, hand, id);
    body = id[0], head = id[1], eyes = id[2], hair = id[3];
    FOR(k, 2) up[k] = id[4 + k], lo[k] = id[6 + k], th[k] = id[8 + k], sh[k] = id[10 + k];
    goto built;
  }
  /* the body with its clothes */
  if (dress) {
    static const Ring r[] = { { .3, 0, 0, HM_TOP, 0 }, { .29, .08, .068, HM_TOP, 0 }, { .222, .134, .12, HM_TOP, 0 }, { .213, .142, .127, HM_ACCENT, 0 }, { .216, .147, .132, HM_ACCENT, 0 }, { .228, .143, .128, HM_ACCENT, 0 }, { .262, .127, .113, HM_TOP, 0 }, { .3, .107, .094, HM_TOP, 0 }, { .335, .086, .075, HM_TOP, 0 }, { .357, .07, .06, HM_TOP, 0 }, { .366, .0685, .0585, HM_ACCENT, 0 }, { .376, .069, .0585, HM_ACCENT, 0 }, { .395, .073, .061, HM_TOP, 0 }, { .425, .077, .061, HM_TOP, 0 }, { .452, .07, .053, HM_TOP, .002 }, { .472, .048, .042, HM_TOP, .006 }, { .482, .036, .035, HM_SOCK, .01 }, { .488, .034, .033, HM_SOCK, .012 }, { .484, .028, .028, HM_SOCK, .012 }, { .52, .027, .027, HM_SKIN, .014 }, { .53, 0, 0, HM_SKIN, .014 } };
    hum_lathe(h, r, COUNT(r), 48, v3(0, 0, 0), 8, .05);
    FOR(k, 2) {                                              /* a bow */
      PMesh *b = prim_sphere(16, 10, 1);
      double sg = k ? 1 : -1;
      FOR(i, b->nv) {
        V3 q = b->v[i];
        double w = .35 + .65 * CLAMP((q.x + 1) / 2, 0, 1);
        b->v[i] = v3(sg * (.018 + q.x * .018), -.058 + q.y * .008 * w, .447 + q.z * .017 * w);
      }
      if (sg < 0) pm_flip(b, NULL);
      FOR(i, b->nf) b->fm[i] = HM_ACCENT, b->ff[i] |= SMOOTH;
      pm_append(h->m, b, NULL, NULL);
      pm_free(b);
    }
    { static const Ring q[] = { { -.008, 0, 0, HM_ACCENT, 0 }, { -.006, .006, .006, HM_ACCENT, 0 }, { 0, .008, .008, HM_ACCENT, 0 }, { .006, .006, .006, HM_ACCENT, 0 }, { .008, 0, 0, HM_ACCENT, 0 } }; hum_lathe(h, q, COUNT(q), 12, v3(0, -.062, .447), 0, 0); }
  }
  else {
    double f = hoodie ? 1.09 : 1;
    Ring r[] = { { .222, 0, 0, HM_BOTTOM, 0 }, { .226, .05, .044, HM_BOTTOM, 0 }, { .245, .08, .063, HM_BOTTOM, 0 }, { .272, .086, .068, HM_BOTTOM, 0 }, { .283, .084, .067, HM_BOTTOM, 0 }, { .275, .087 * f, .07 * f, HM_TOP, 0 }, { .272, .091 * f, .074 * f, HM_TOP, 0 }, { .276, .0935 * f, .0755 * f, HM_TOP, 0 }, { .3, .092 * f, .074 * f, HM_TOP, 0 }, { .35, .087 * f, .071 * f, HM_TOP, 0 }, { .4, .084 * f, .066 * f, HM_TOP, 0 }, { .43, .0805 * f, .061 * f, HM_TOP, 0 }, { .455, .071 * f, .053 * f, HM_TOP, .002 }, { .473, .05 * f, .043 * f, HM_TOP, .006 }, { .482, .038, .0365, HM_TOP, .01 }, { .489, .036, .035, HM_TOP, .012 }, { .484, .028, .028, HM_TOP, .012 }, { .52, .027, .027, HM_SKIN, .014 }, { .53, 0, 0, HM_SKIN, .014 } };
    hum_lathe(h, r, COUNT(r), 40, v3(0, 0, 0), 0, 0);
    if (hoodie) {
      static const Ring q[] = { { .452, 0, 0, HM_TOP, .05 }, { .455, .035, .018, HM_TOP, .052 }, { .468, .062, .034, HM_TOP, .052 }, { .488, .071, .042, HM_TOP, .05 }, { .506, .064, .038, HM_TOP, .05 }, { .511, .052, .028, HM_TOP, .05 }, { .5, .04, .018, HM_TOP, .05 }, { .492, 0, 0, HM_TOP, .05 } };
      static const Ring p[] = { { -.03, 0, 0, HM_TOP, 0 }, { -.029, .044, .006, HM_TOP, 0 }, { -.024, .05, .0105, HM_TOP, 0 }, { 0, .047, .0125, HM_TOP, 0 }, { .024, .033, .0105, HM_TOP, 0 }, { .029, .028, .006, HM_TOP, 0 }, { .03, 0, 0, HM_TOP, 0 } };
      hum_lathe(h, q, COUNT(q), 28, v3(0, 0, 0), 0, 0);
      hum_lathe(h, p, COUNT(p), 28, v3(0, -.072, .325), 0, 0);
      FOR(k, 2) {
        V3 c[6];
        FOR(i, 6) c[i] = v3((k ? 1 : -1) * (.018 + i * .0008), -.0385 - .031 * sqrt(i / 5.), .474 - i * .014);
        hum_lock(h, c, 6, v3(0, 1, .4), .0032, .0032, .95, HM_SOCK);
      }
    }
    else {                                                   /* a star on the shirt */
      int c = pm_vert(h->m, hum_on(0, .375, .003, hum_chest_y), 0), v[40];
      FOR(i, 40) {
        double t = 2 * M_PI * i / 40, a = fmod(t, 2 * M_PI / 5) - M_PI / 5, r1 = .031 * cos(M_PI / 5) / cos(a), r2 = .031 * (.5 + .5 * pow(fabs(a) / (M_PI / 5), 1.15));
        (void)r1;
        v[i] = pm_vert(h->m, hum_on(r2 * sin(t), .375 + r2 * cos(t), .003, hum_chest_y), 0);
      }
      FOR(i, 40) {
        int q[3] = { c, v[(i + 1) % 40], v[i] };
        pm_face(h->m, 3, q, HM_ACCENT, SMOOTH);
      }
    }
  }
  body = hum_part(h, "Body", h->root, hipj);
  /* the head */
  hum_star(h, v3(0, 0, .68), hum_head, 64, 40, .4, HM_SKIN);
  FOR(k, 2) {
    double x = (k ? 1 : -1) * .083;
    hum_line(h, x + (k ? .002 : -.002), .712, .036, .02, .22 * M_PI, .78 * M_PI, .002, .0058, .0016, HM_HAIR);      /* brows */
    hum_disc(h, x * 1.36, .604, .023, .0125, 0, .0012, HM_BLUSH, HM_BLUSH, hum_face_y);
  }
  if (!strcmp(face, "open")) {
    hum_disc(h, 0, .583, .019, .0155, 0, .0014, HM_MOUTH, HM_MOUTH, hum_face_y);
    hum_disc(h, 0, .5755, .0115, .0062, 0, .0024, HM_BLUSH, HM_BLUSH, hum_face_y);
  }
  else hum_line(h, 0, .5945, .0235, .0145, 1.12 * M_PI, 1.88 * M_PI, .0014, .0042, .0014, HM_MOUTH);
  head = hum_part(h, "Head", body, neck);
  /* the eyes: scale them flat for a blink */
  FOR(k, 2) {
    double x = (k ? 1 : -1) * .083, z = .648, out = k ? 1 : -1;
    int shut = !strcmp(face, "calm") || (k && !strcmp(face, "wink"));
    if (shut) {
      int up_ = !strcmp(face, "wink");
      hum_line(h, x, z - (up_ ? .008 : -.004), .036, .017, up_ ? .1 * M_PI : 1.1 * M_PI, up_ ? .9 * M_PI : 1.9 * M_PI, .003, .008, .0018, HM_DARK);
      continue;
    }
    hum_disc(h, x, z, .037, .046, 0, .0014, HM_WHITE, HM_WHITE, hum_face_y);
    hum_disc(h, x - out * .002, z - .002, .0305, .041, 0, .0024, HM_IRIS, HM_IRIS2, hum_face_y);
    hum_disc(h, x - out * .002, z + .001, .0165, .0235, 0, .0032, HM_DARK, HM_DARK, hum_face_y);
    hum_disc(h, x - .012, z + .019, .0095, .0115, .3, .0042, HM_GLINT, HM_GLINT, hum_face_y);
    hum_disc(h, x + .012, z - .021, .0052, .0062, 0, .0042, HM_GLINT, HM_GLINT, hum_face_y);
    hum_line(h, x, z, .038, .047, k ? .06 * M_PI : .12 * M_PI, k ? .88 * M_PI : .94 * M_PI, .004, .0115, .0036, HM_DARK);      /* lashes */
    { double t = k ? .1 * M_PI : .9 * M_PI, ax = x + .038 * cos(t), az = z + .047 * sin(t);
      hum_line(h, ax + out * .004, az + .006, .011, .009, k ? 1.35 * M_PI : 1.65 * M_PI, k ? 1.95 * M_PI : 1.05 * M_PI, .0055, .005, .0036, HM_DARK); }
    hum_line(h, x, z, .0365, .0455, 1.22 * M_PI, 1.78 * M_PI, .001, .0026, .003, HM_DARK);
  }
  eyes = hum_part(h, "Eyes", head, v3(0, -.16, .648));
  /* hair: a cap and locks over it */
  {
    enum { K = 48, L = 12 };
    int id[L + 2][K], c = pm_vert(h->m, hum_scalp(0, 0, 0), 0);
    FOR(j, K) {
      double f = 2 * M_PI * j / K, a = fabs(f > M_PI ? f - 2 * M_PI : f), lim = a < .9 ? .92 : a < 1.7 ? .92 + (a - .9) / .8 * .95 : 1.87 + (a - 1.7) / (M_PI - 1.7) * .3;
      FOR(i, L + 2) id[i][j] = pm_vert(h->m, hum_scalp(f, i > L ? lim * .97 : lim * (i + 1) / (L + 1), i > L ? -.02 : i == L ? -.006 : 0), 0);
    }
    FOR(j, K) {
      int k = (j + 1) % K, t[3] = { c, id[0][j], id[0][k] };
      pm_face(h->m, 3, t, HM_HAIR, SMOOTH);
      FOR(i, L + 1) {
        int q[4] = { id[i][j], id[i + 1][j], id[i + 1][k], id[i][k] };
        pm_face(h->m, 4, q, HM_HAIR, SMOOTH);
      }
    }
  }
  {
    int shrt = HAIR("short"), lng = HAIR("long"), tied = HAIR("twin") || HAIR("pony");
    double zb = shrt ? .548 : lng ? .27 : tied ? .545 : .525, cb = shrt ? .4 : lng ? -.12 : tied ? .46 : .22;
    static const double bang[][4] = { { -1.02, .3, 1.5, .034 }, { -.74, .24, 1.42, .038 }, { -.47, .2, 1.5, .038 }, { -.22, .16, 1.36, .036 }, { .04, .14, 1.47, .038 }, { .3, .16, 1.37, .038 }, { .55, .2, 1.5, .038 }, { .8, .24, 1.41, .036 }, { 1.04, .3, 1.5, .034 } };
    FOR(i, COUNT(bang)) hum_fall(h, bang[i][0] * .55 - .18, bang[i][1], bang[i][0], bang[i][2], 0, 0, bang[i][3], .013, .007 + .002 * (i & 1));
    FOR(k, 2) {                                              /* beside the face */
      double q = k ? 1 : -1;
      hum_fall(h, q * .8, .35, q * 1.3, M_PI / 2, shrt ? .635 : lng ? .44 : tied ? .5 : .55, shrt ? .1 : .13, .034, .015, .009);
      hum_fall(h, q * 1.2, .35, q * 1.62, M_PI / 2, shrt ? .625 : lng ? .36 : tied ? .6 : .535, shrt ? .16 : tied ? .3 : .16, .04, .016, .006);
    }
    FOR(i, 11) {
      double f = 1.75 + (2 * M_PI - 3.5) * i / 10;
      hum_fall(h, M_PI + (f - M_PI) * .8, .25, f, M_PI / 2, zb + (i & 1) * (lng ? .035 : .018), cb, .046, .018, .004 + .004 * (i & 1));
    }
    if (tied) FOR(k, HAIR("twin") ? 2 : 1) {
        double q = HAIR("pony") ? 0 : k ? 1 : -1;
        V3 a = q ? v3(q * .186, .045, .815) : v3(0, .185, .82), e[4];
        FOR(i, 6) {
          double t = 2 * M_PI * i / 6, r = i ? .022 : 0;
          V3 off = q ? v3(0, r * cos(t), r * sin(t)) : v3(r * cos(t), 0, r * sin(t)), p[18];
          e[0] = a, e[1] = vadd(a, vadd(q ? v3(q * .1, .01, .05) : v3(0, .11, .06), off));
          e[2] = vadd(a, vadd(q ? v3(q * .15, .02, -.17) : v3(0, .17, -.17), vmul(off, 1.7)));
          e[3] = vadd(a, vadd(q ? v3(q * .085, .015, -.36 - .02 * (i % 3)) : v3(0, .09, -.4 - .02 * (i % 3)), vmul(off, 1.1)));
          FOR(z, 18) p[z] = hum_bez(e, z / 17.);
          hum_lock(h, p, 18, q ? v3(q * .15, .05, .6) : v3(0, .2, .6), .036, .03, .5, HM_HAIR);
        }
        {                                                    /* the band around it */
          PMesh *t = prim_torus(24, 10, .02, .0105);
          Mat x = q ? mat_rot(v3(0, 0, 0), v3(0, 1, 0), q * 65) : mat_rot(v3(0, 0, 0), v3(1, 0, 0), -62);
          V3 c = vadd(a, q ? v3(q * .014, .001, .007) : v3(0, .016, .009));
          x.m[0][3] = c.x, x.m[1][3] = c.y, x.m[2][3] = c.z;
          FOR(i, t->nf) t->fm[i] = HM_ACCENT, t->ff[i] |= SMOOTH;
          pm_append(h->m, t, &x, NULL);
          pm_free(t);
        }
      }
    if (shrt || HAIR("bob")) {                               /* one hair that will not lie down */
      V3 e[4] = { { 0, .02, .915 }, { .01, .01, .965 }, { .055, -.01, .985 }, { .075, -.02, .945 } }, p[12];
      FOR(z, 12) p[z] = hum_bez(e, z / 11.);
      hum_lock(h, p, 12, v3(0, -1, .7), .011, .007, .4, HM_HAIR);
    }
  }
  hair = hum_part(h, "Hair", head, neck);
  /* arms and legs; k: 0 is the right side (x < 0), as seen by the person */
  FOR(k, 2) {
    double q = k ? 1 : -1, slv = hoodie ? 1.12 : 1;
    V3 a = v3(q * (hoodie ? .08 : .074), .002, .438), e = v3(a.x, a.y, a.z - .083), l = v3(q * .043, 0, .25), n = v3(l.x, 0, l.z - .105);
    const char *const nm[2][4] = { { "Arm.R", "Forearm.R", "Leg.R", "Shin.R" }, { "Arm.L", "Forearm.L", "Leg.L", "Shin.L" } };
    if (hoodie) {
      static const Ring r[] = { { -.106, 0, 0, HM_TOP, 0 }, { -.102, .015, .015, HM_TOP, 0 }, { -.085, .027, .027, HM_TOP, 0 }, { -.05, .031, .031, HM_TOP, 0 }, { 0, .033, .034, HM_TOP, 0 }, { .02, .024, .025, HM_TOP, 0 }, { .03, 0, 0, HM_TOP, 0 } };
      hum_lathe(h, r, COUNT(r), 20, a, 0, 0);
    }
    else {
      double p = dress ? 1.16 : 1;                           /* puffed */
      Ring r[] = { { -.102, 0, 0, HM_SKIN, 0 }, { -.098, .012, .012, HM_SKIN, 0 }, { -.083, .0205, .0205, HM_SKIN, 0 }, { -.04, .0225, .0225, HM_SKIN, 0 }, { -.05, dress ? .0235 : .031, dress ? .0235 : .031, HM_TOP, 0 }, { -.054, dress ? .027 : .0345, dress ? .027 : .0345, HM_TOP, 0 }, { -.05, dress ? .031 : .0355, dress ? .031 : .0355, HM_TOP, 0 }, { -.028, .034 * p, .034 * p, HM_TOP, 0 }, { 0, .031 * p, .032 * p, HM_TOP, 0 }, { .019, .021 * p, .022 * p, HM_TOP, 0 }, { .028, 0, 0, HM_TOP, 0 } };
      hum_lathe(h, r, COUNT(r), 20, a, 0, 0);
    }
    up[k] = hum_part(h, nm[k][0], body, a);
    if (hoodie) {
      static const Ring r[] = { { -.05, 0, 0, HM_SKIN, 0 }, { -.052, .017, .017, HM_TOP, 0 }, { -.074, .0195, .0195, HM_ACCENT, 0 }, { -.074, .0235, .0235, HM_ACCENT, 0 }, { -.063, .0245, .0245, HM_ACCENT, 0 }, { -.058, .028, .028, HM_TOP, 0 }, { -.03, .029, .029, HM_TOP, 0 }, { 0, .0275, .0275, HM_TOP, 0 }, { .018, .018, .018, HM_TOP, 0 }, { .026, 0, 0, HM_TOP, 0 } };
      hum_lathe(h, r, COUNT(r), 20, e, 0, 0);
    }
    else {
      static const Ring r[] = { { -.085, 0, 0, HM_SKIN, 0 }, { -.082, .01, .012, HM_SKIN, 0 }, { -.07, .0145, .0155, HM_SKIN, 0 }, { -.045, .0175, .0175, HM_SKIN, 0 }, { 0, .0205, .0205, HM_SKIN, 0 }, { .014, .0145, .0145, HM_SKIN, 0 }, { .02, 0, 0, HM_SKIN, 0 } };
      hum_lathe(h, r, COUNT(r), 20, e, 0, 0);
    }
    {
      int v0 = h->m->nv;
      hum_star(h, v3(0, -.002, -.014), hum_hand, 36, 24, .08, HM_SKIN);
      for (int i = v0; i < h->m->nv; i++) h->m->v[i] = vadd(v3(h->m->v[i].x * q * 1.3, h->m->v[i].y * 1.3, h->m->v[i].z * 1.3), v3(e.x, e.y, e.z - .08));
      if (q < 0) {
        unsigned char *f = xalloc((size_t)h->m->nf);
        FOR(i, h->m->nf) f[i] = h->m->c[h->m->fo[i]] >= v0;
        pm_flip(h->m, f);
        free(f);
      }
    }
    lo[k] = hum_part(h, nm[k][1], up[k], e);
    obj_get(s, lo[k])->rotmode = 5;                          /* Z first: it turns the hand */
    {
      double w = hoodie ? .9 : 1;
      Ring r[] = { { -.131, 0, 0, HM_SKIN, 0 }, { -.126, .018, .018, HM_SKIN, 0 }, { -.105, .03, .03, HM_SKIN, 0 }, { -.07, .033, .033, HM_SKIN, 0 }, { dress ? -.05 : -.076, dress ? .036 : .043, dress ? .036 : .043, HM_BOTTOM, 0 }, { dress ? -.054 : -.081, dress ? .041 : .0475, dress ? .041 : .0475, HM_BOTTOM, 0 }, { dress ? -.048 : -.074, dress ? .043 : .0485, dress ? .043 : .0485, HM_BOTTOM, 0 }, { -.03, .0465, .0475, HM_BOTTOM, 0 }, { 0, .043, .046, HM_BOTTOM, 0 }, { .018, .03, .034, HM_BOTTOM, 0 }, { .028, 0, 0, HM_BOTTOM, 0 } };
      Ring t[] = { { -.136, 0, 0, HM_BOTTOM, 0 }, { -.131, .02, .02, HM_BOTTOM, 0 }, { -.105, .036, .036, HM_BOTTOM, 0 }, { -.05, .041, .042, HM_BOTTOM, 0 }, { 0, .043, .046, HM_BOTTOM, 0 }, { .018, .03, .034, HM_BOTTOM, 0 }, { .028, 0, 0, HM_BOTTOM, 0 } };
      (void)w, (void)slv;
      if (hoodie) hum_lathe(h, t, COUNT(t), 24, l, 0, 0);
      else hum_lathe(h, r, COUNT(r), 24, l, 0, 0);
    }
    th[k] = hum_part(h, nm[k][2], body, l);
    if (hoodie) {
      static const Ring r[] = { { -.09, 0, 0, HM_SOCK, 0 }, { -.088, .026, .026, HM_BOTTOM, 0 }, { -.093, .031, .031, HM_BOTTOM, 0 }, { -.093, .036, .037, HM_BOTTOM, 0 }, { -.086, .038, .039, HM_BOTTOM, 0 }, { -.04, .036, .036, HM_BOTTOM, 0 }, { 0, .0355, .0355, HM_BOTTOM, 0 }, { .02, .026, .026, HM_BOTTOM, 0 }, { .031, 0, 0, HM_BOTTOM, 0 } };
      hum_lathe(h, r, COUNT(r), 24, n, 0, 0);
    }
    else {
      static const Ring r[] = { { -.115, 0, 0, HM_SOCK, 0 }, { -.112, .02, .02, HM_SOCK, 0 }, { -.075, .0275, .0275, HM_SOCK, 0 }, { -.052, .0305, .0305, HM_SOCK, 0 }, { -.044, .032, .032, HM_SOCK, 0 }, { -.041, .0305, .0305, HM_SOCK, 0 }, { -.045, .028, .028, HM_SOCK, 0 }, { -.02, .0295, .0295, HM_SKIN, 0 }, { 0, .03, .03, HM_SKIN, 0 }, { .018, .021, .021, HM_SKIN, 0 }, { .027, 0, 0, HM_SKIN, 0 } };
      hum_lathe(h, r, COUNT(r), 24, n, 0, 0);
    }
    {
      int v0 = h->m->nv, f0 = hum_star(h, v3(0, -.01, -.112), hum_shoe, 40, 24, .12, HM_SHOE);
      for (int i = v0; i < h->m->nv; i++) h->m->v[i] = vadd(h->m->v[i], n);
      for (int f = f0; f < h->m->nf; f++) if (pm_center(h->m, f).z < .019) h->m->fm[f] = HM_SOLE;
    }
    sh[k] = hum_part(h, nm[k][3], th[k], n);
  }
built:
  pm_free(h->m);
  FOR(i, h->n) FOR(k, 3) obj_get(s, h->ids[i])->color[k] = 1;
  /* the pose: turned about X (back is positive for what hangs down), Y and Z */
#define TURN(id, a, b, c) hum_turn(s, id, a, b, c)
  {
    double out = dress ? 26 : hoodie ? 17 : mai ? 14 : 15;
    FOR(k, 2) TURN(up[k], 0, (k ? -1 : 1) * out, 0), TURN(lo[k], -8, 0, 0);
    if (!strcmp(pose, "wave")) TURN(up[0], 0, 118, 0), TURN(lo[0], 0, 36, -80), TURN(head, 0, 7, 0);
    if (!strcmp(pose, "banzai")) FOR(k, 2) TURN(up[k], 0, (k ? -1 : 1) * 130, 0), TURN(lo[k], 0, (k ? -1 : 1) * 22, k ? 80 : -80);
    if (!strcmp(pose, "walk")) {
      TURN(th[0], 24, 0, 0), TURN(sh[0], 26, 0, 0), TURN(th[1], -26, 0, 0), TURN(sh[1], 6, 0, 0);
      TURN(up[0], -32, out, 0), TURN(up[1], 30, -out, 0), TURN(lo[0], -34, 0, 0), TURN(lo[1], -20, 0, 0), TURN(body, 3, 0, 0);
    }
    if (mai && !strcmp(pose, "walk")) FOR(k, 2) TURN(th[k], k ? -19 : 17, 0, 0), TURN(sh[k], k ? 6 : 24, 0, 0);
    if (!strcmp(pose, "chest") || !strcmp(pose, "hands")) {  /* as on the character sheet */
      int two = pose[0] == 'h';
      mai_aim(s, up[0], lo[0], v3(-.4, .06, -1), v3(.55, -.6, 1), 70);
      if (two) mai_aim(s, up[1], lo[1], v3(.4, .06, -1), v3(-.55, -.6, 1), -70);
      else TURN(up[1], 0, -19, 0), TURN(lo[1], -10, 0, -25);
      TURN(head, 0, two ? 0 : -6, 0), TURN(th[1], 0, two ? 0 : 1.5, 0), TURN(sh[1], two ? 0 : 9, 0, 0);
    }
    if (!strcmp(pose, "sit")) {
      FOR(k, 2) TURN(th[k], -84, 0, k ? -7 : 7), TURN(sh[k], 78, 0, 0), TURN(up[k], -20, (k ? -1 : 1) * out, 0), TURN(lo[k], -34, 0, 0);
    }
  }
  if (strcmp(mo, "none")) {                                  /* a second that repeats */
    double f0 = s->set.start, n = MAX(s->set.fps, 4);
    int seated = !strcmp(pose, "sit");
    FOR(i, 5) {
      double f = f0 + n * i / 4, w = i % 4 == 0 ? 0 : i == 1 ? 1 : i == 3 ? -1 : 0, bob = fabs(w);
      if (!strcmp(mo, "walk") && !seated) FOR(k, 2) {
          double q = k ? -w : w, a = obj_get(s, up[k])->rot[0];
          hum_key(s, th[k], 0, f, q * (mai ? 18 : 26) * DEG), hum_key(s, sh[k], 0, f, (q > 0 ? 26 : 6 + (q == 0) * 14) * DEG), hum_key(s, up[k], 0, f, a - q * 28 * DEG);
        }
      if (!strcmp(mo, "wave")) hum_key(s, up[0], 1, f, 118 * DEG), hum_key(s, lo[0], 1, f, (30 + 24 * w) * DEG), hum_key(s, head, 1, f, (5 + 3 * w) * DEG);
      if (!strcmp(mo, "puru")) FOR(k, 3) {                   /* trembling */
          double t = f + n * k / 12, z = (k & 1 ? 1 : -1) * (i < 4);
          hum_key(s, head, 1, t, 1.6 * z * DEG), hum_key(s, body, 1, t, -.5 * z * DEG);
        }
      if (strcmp(mo, "wave") && strcmp(mo, "puru")) fc_key(anim_curve(s, O_OBJ, body, "location", 2, 1), f, (hipj.z + (mo[0] == 'b' ? .03 : .008) * (bob - (mo[0] == 'w'))) * h->k, 2);
    }
    {
      static const double b[][2] = { { 0, 1 }, { .7, 1 }, { .76, .08 }, { .82, 1 }, { 1, 1 } };      /* and a blink every three */
      FOR(i, COUNT(b)) fc_key(anim_curve(s, O_OBJ, eyes, "scale", 2, 1), f0 + 3 * n * b[i][0], b[i][1], 2);
    }
    FOR(i, s->nfc) if (s->fc[i].own == O_OBJ) {
        FOR(k, h->n) if (s->fc[i].id == h->ids[k]) s->fc[i].cyclic = 1;
      }
  }
  (void)hair;
  o = obj_get(s, h->root);
  {
    double loc[3], rot[3] = {0};
    memcpy(loc, s->cursor, sizeof loc);
    j_vec(g, "location", loc, 3), j_vec(g, "rotation", rot, 3);
    if (!strcmp(pose, "sit")) loc[2] -= (mai ? .276 : .13) * h->k;
    memcpy(o->loc, loc, sizeof loc), memcpy(o->rot, rot, sizeof rot);
    euler_quat(rot, 0, o->quat);
  }
  o->sel = 1, s->active = o->id;
  s->gen = stamp();
  return o->id;
#undef TURN
#undef HAIR
#undef ONE_OF
}
static int op_add(Scene *s, const J *g, char *err, size_t cap) {
  const char *t = j_str(g, "type", "cube");
  double loc[3], rot[3] = {0}, sc[3] = { 1, 1, 1 }, r = j_num(g, "radius", 1);
  int id;
  const char *nm = "Object";
  PMesh *m;
  if (!strcmp(t, "human")) return op_human(s, g, err, cap);
  m = prim_of(g, &nm);
  Obj *o;
  Data *d;
  memcpy(loc, s->cursor, sizeof loc);
  j_vec(g, "location", loc, 3), j_vec(g, "rotation", rot, 3), j_vec(g, "scale", sc, 3);
  FOR(i, s->no) s->o[i].sel = 0;
  if (m) {
    d = data_add(s, D_MESH, nm);
    pm_free(d->m);
    d->m = m;
  }
  else if (T_("empty")) d = NULL, nm = "Empty";
  else if (T_("light")) {
    static const char *const w[] = { "POINT", "SUN", "SPOT", "AREA" }, *const n[] = { "Point", "Sun", "Spot", "Area" };
    int k = 0;
    FOR(i, 4) if (!strcmp(j_str(g, "kind", "POINT"), w[i])) k = i;
    d = data_add(s, D_LIGHT, nm = n[k]);
    d->light = k;
    if (k == L_SUN) d->energy = 1;
    if (k == L_AREA) d->sizex = d->sizey = j_num(g, "radius", 1);
    else if (j_get(g, "radius")) d->radius = r;
    d->energy = j_num(g, "energy", d->energy);
  }
  else if (T_("camera")) d = data_add(s, D_CAMERA, nm = "Camera");
  else if (T_("text")) d = data_add(s, D_TEXT, nm = "Text");
  else if (T_("bezier_curve") || T_("bezier_circle") || T_("nurbs_curve") || T_("nurbs_circle") || T_("nurbs_path") || T_("poly_curve")) {
    Spline sp = { .order = T_("nurbs_path") ? 5 : 4 };
    const J *p = j_get(g, "points");
    double k = r * .5522847498;
    int bz = t[0] == 'b';
    sp.kind = bz ? 1 : t[0] == 'n' ? 2 : 0;
    d = data_add(s, D_CURVE, nm = T_("bezier_circle") ? "BezierCircle" : bz ? "BezierCurve" : T_("nurbs_path") ? "NurbsPath" : T_("nurbs_circle") ? "NurbsCircle" : t[0] == 'n' ? "NurbsCurve" : "Curve");
    d->dim3 = 1;
    if (p && p->t == J_ARR) FOR(i, p->n) {
        double v[3] = {0};
        BP b = { .radius = 1, .w = 1, .hl = 3, .hr = 3 };
        j_vec(&p->a[i], NULL, v, 3);
        b.p = b.l = b.r = V3A(v);
        PUSH(sp.p, sp.n, b);
      }
    else if (T_("bezier_circle")) FOR(i, 4) {
        static const double q[4][4] = { { -1, 0, 0, 1 }, { 0, 1, 1, 0 }, { 1, 0, 0, -1 }, { 0, -1, -1, 0 } };
        V3 c = v3(q[i][0] * r, q[i][1] * r, 0), e = v3(q[i][2] * k, q[i][3] * k, 0);
        PUSH(sp.p, sp.n, ((BP) { c, vsub(c, e), vadd(c, e), 0, 1, 1, 3, 3 }));
      }
    else if (bz) {
      PUSH(sp.p, sp.n, ((BP) { v3(-r, 0, 0), v3(-1.5 * r, -.5 * r, 0), v3(-.5 * r, .5 * r, 0), 0, 1, 1, 2, 2 }));
      PUSH(sp.p, sp.n, ((BP) { v3(r, 0, 0), v3(0, 0, 0), v3(2 * r, 0, 0), 0, 1, 1, 2, 2 }));
    }
    else if (T_("nurbs_circle")) FOR(i, 8) {
        static const double q[8][2] = { { 0, -1 }, { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 }, { 1, 0 }, { 1, -1 } };
        PUSH(sp.p, sp.n, ((BP) { .p = v3(q[i][0] * r, q[i][1] * r, 0), .radius = 1, .w = i & 1 ? .707107 : 1 }));
      }
    else FOR(i, t[6] == 'p' ? 5 : 4) PUSH(sp.p, sp.n, ((BP) { .p = v3(t[6] == 'p' ? (i - 2) * r : (i - 1.5) * r, t[6] == 'p' ? 0 : (i == 1 || i == 2) * r, 0), .radius = 1, .w = 1 }));
    sp.cyclic = strstr(t, "circle") || j_num(g, "cyclic", 0);
    d = data_get(s, s->next);
    PUSH(d->sp, d->nsp, sp);
    d->bevel = j_num(g, "bevel_depth", 0);
    d->extrude = j_num(g, "extrude", 0);
  }
  else NO(_("This kind cannot be added: %s"), t);
#undef T_
  if (d && j_str(g, "text", NULL) && d->kind == D_TEXT) free(d->text), d->text = sdup(j_str(g, "text", ""));
  id = d ? d->id : 0;
  if (d && d->kind == D_MESH) {
    Data *a = data_get(s, id);
    int mt = (int)j_num(g, "material", 0);
    if (mat_get(s, mt)) PUSH(a->mat, a->nmat, mt);
  }
  o = obj_add(s, j_str(g, "name", nm), id);
  memcpy(o->loc, loc, sizeof loc), memcpy(o->rot, rot, sizeof rot), memcpy(o->scale, sc, sizeof sc);
  euler_quat(rot, 0, o->quat);
  o->sel = 1;
  s->active = o->id;
  if (d && d->kind == D_CAMERA && !s->camera) s->camera = o->id;
  return o->id;
}
int scene_ray(Scene *s, V3 o, V3 d, double far_, int only, double *t, V3 *n, int *face) {      /* the object that is hit, or 0; straight through all triangles, but boxes come first */
  int id = 0;
  double best = far_;
  FOR(i, s->no) {
    const Obj *q = &s->o[i];
    Mat inv;
    V3 lo, hi, a, b;
    double t0 = 0, t1 = 1e300;
    int (*tr)[4], nt, out = 0;
    if (!q->ev || !q->ev->nf || (only ? q->id != only : !obj_shown(s, q, 0)) || !mat_inv(&q->world, &inv)) continue;
    a = mat_pt(&inv, o), b = mat_dir(&inv, d);
    pm_bounds(q->ev, &lo, &hi);
    FOR(k, 3) {
      double x = comp(a, k), y = comp(b, k), p = comp(lo, k), r = comp(hi, k), u, v;
      if (fabs(y) < 1e-300) {
        out |= x < p || x > r;
        continue;
      }
      u = (p - x) / y, v = (r - x) / y;
      t0 = fmax(t0, fmin(u, v) - 1e-9), t1 = fmin(t1, fmax(u, v) + 1e-9);
    }
    if (out || t0 > t1 || t0 > best) continue;
    nt = pm_tris(q->ev, &tr);
    FOR(k, nt) {
      V3 A, e1, e2, p, w, x;
      double det, u, v, z;
      if (q->ev->ff[tr[k][3]] & HIDE) continue;
      A = q->ev->v[q->ev->c[tr[k][0]]], e1 = vsub(q->ev->v[q->ev->c[tr[k][1]]], A), e2 = vsub(q->ev->v[q->ev->c[tr[k][2]]], A);
      p = vcross(b, e2), det = vdot(e1, p);
      if (det == 0) continue;
      w = vsub(a, A), u = vdot(w, p) / det;
      if (u < 0 || u > 1) continue;
      x = vcross(w, e1), v = vdot(b, x) / det;
      if (v < 0 || u + v > 1) continue;
      z = vdot(e2, x) / det;
      if (z > 1e-9 && z < best) {
        best = z, id = q->id;
        *face = tr[k][3];
        w = vcross(e1, e2);
        *n = vnorm(v3(inv.m[0][0] * w.x + inv.m[1][0] * w.y + inv.m[2][0] * w.z, inv.m[0][1] * w.x + inv.m[1][1] * w.y + inv.m[2][1] * w.z, inv.m[0][2] * w.x + inv.m[1][2] * w.y + inv.m[2][2] * w.z));
      }
    }
    free(tr);
  }
  *t = best;
  return id;
}
Render *render_open(Scene *s, const J *g, char *err, size_t cap) {      /* a picture for "render": from the camera, or as given in eye */
  int w = (int)CLAMP(j_num(g, "width", s->set.w * s->set.percent / 100.), 4, 16384), h = (int)CLAMP(j_num(g, "height", s->set.h * s->set.percent / 100.), 4, 16384), style;
  const char *st = j_str(g, "style", s->set.engine == 2 ? "SOLID" : "RENDER");
  double e[12], v[4] = { .4, .3, 0, 0 };
  View vw;
  style = !strcmp(st, "SOLID") ? ST_SOLID : !strcmp(st, "MATERIAL") ? ST_MATERIAL : !strcmp(st, "WIREFRAME") ? ST_WIRE : ST_RENDER;
  scene_update(s);
  if (j_vec(g, "eye", e, 12) == 12) {
    memset(&vw, 0, sizeof vw);
    memcpy(vw.eye.m, e, sizeof e);
    j_vec(g, "half", v, 4);
    vw.tx = v[0], vw.ty = v[1], vw.ox = v[2], vw.oy = v[3];
    vw.ortho = (int)j_num(g, "ortho", 0), vw.near_ = j_num(g, "near", .01), vw.far_ = 1e6;
  }
  else {
    const Obj *c = obj_get(s, (int)j_num(g, "camera", s->camera));
    if (!c) return snprintf(err, cap, _("There is no camera")), NULL;
    view_camera(s, c, w, h, &vw);
  }
  return render_new(s, &vw, w, h, style, (int)j_num(g, "samples", style == ST_RENDER ? s->set.engine ? MIN(s->set.samples, 64) : s->set.samples : 4), (int)j_num(g, "overlay", 0));
}
int render_close(Render *r, const J *g, Buf *out, char *err, size_t cap) {
  const char *p = j_str(g, "path", "");
  unsigned char *px = render_rgba(r, 1);
  int w = r->w, h = r->h, ok = !*p || png_save(p, px, w, h);
  if (out) {
    buf_fmt(out, "{\"width\":%d,\"height\":%d,\"done\":%.4f", w, h, render_part(r));
    if (!*p) put_raw(out, "px8", px, 4 * (size_t)w * (size_t)h);
    buf_str(out, "}");
  }
  free(px);
  if (!ok) snprintf(err, cap, _("Cannot write the image: %s"), p);
  return ok;
}
int scene_op(Scene *s, const char *op, const J *g, Buf *out, char *err, size_t cap) {
#ifndef IS
#define IS(x) (!strcmp(op, x))
#endif
  int *t = NULL, n, id;
  if (cap) *err = 0;
#define DONE(r) do { free(t); s->gen = stamp(); return r; } while (0)
  if (IS("add")) {
    if (!(id = op_add(s, g, err, cap))) return 0;
    scene_update(s);
    if (out) buf_fmt(out, "{\"id\":%d}", id);
    s->gen = stamp();
    return 1;
  }
  if (IS("update")) {
    scene_update(s);
    return 1;
  }
  if (IS("pull")) {
    scene_update(s);
    scene_text(out, s, 0);
    return 1;
  }
  if (IS("apply")) return scene_apply(s, g, err, cap);
  if (IS("new") || IS("open")) {
    Scene *q = IS("new") ? scene_new(!j_num(g, "empty", 0)) : scene_open(j_str(g, "path", ""), err, cap), w;
    if (!q) return 0;
    w = *s, *s = *q, *q = w;
    scene_free(q);
    scene_update(s);
    return 1;
  }
  if (IS("defs")) {
    defs_text(out);
    return 1;
  }
  if (IS("mesh_run")) {                                      /* some steps on a mesh that belongs to nobody */
    const J *a = j_get(g, "steps");
    const char *nm;
    PMesh *m = j_get(g, "prim") ? prim_of(j_get(g, "prim"), &nm) : mesh_read(j_get(g, "mesh"));
    if (!m) NO(_("This shape cannot be made"));
    if (a && a->t == J_ARR) FOR(i, a->n) if (!mesh_op(m, j_str(&a->a[i], "op", ""), &a->a[i], err, cap)) {
          pm_free(m);
          return 0;
        }
    mesh_text(out, m, 0, 0, NULL, NULL);
    pm_free(m);
    return 1;
  }
  if (IS("purge")) {
    scene_purge(s);
    return 1;
  }
  if (IS("frame_set")) {
    scene_frame(s, j_num(g, "frame", 1));
    scene_update(s);
    return 1;
  }
  if (IS("import") || IS("export")) return op[0] == 'i' ? scene_import_as(s, j_str(g, "path", ""), g, err, cap) && (scene_update(s), 1) : scene_export(s, j_str(g, "path", ""), (int)j_num(g, "selected", 0), err, cap);
  if (IS("save")) return scene_save(s, j_str(g, "path", s->path), err, cap);
  if (IS("mesh_get")) {                                      /* of data, or with modifiers of an object */
    const Data *d = data_get(s, (int)j_num(g, "data", 0));
    const Obj *o = obj_get(s, (int)j_num(g, "object", 0));
    if (o) {
      scene_update(s);
      if (!o->ev) NO(_("The object has no shape"));
      mesh_text(out, o->ev, 0, 0, NULL, NULL);
      return 1;
    }
    if (!d || d->kind != D_MESH) NO(_("There is no mesh"));
    mesh_text(out, d->m, 0, 0, NULL, NULL);
    return 1;
  }
  if (IS("image_get")) {
    const Img *m = img_get(s, (int)j_num(g, "id", 0));
    if (!m || !m->px) NO(_("There is no image"));
    buf_fmt(out, "{\"w\":%d,\"h\":%d", m->w, m->h);
    if (m->hdr) put_raw(out, "px", m->px, 16 * (size_t)m->w * (size_t)m->h);
    else {
      size_t k = (size_t)m->w * (size_t)m->h * 4;
      unsigned char *q = xalloc(k + 1);
      FOR(i, (int)k) q[i] = (unsigned char)(CLAMP(i % 4 == 3 ? m->px[i] : to_srgb(m->px[i]), 0, 1) * 255 + .5f);
      put_raw(out, "px8", q, k);
      free(q);
    }
    buf_str(out, "}");
    return 1;
  }
  if (IS("ray_cast")) {
    double o[3] = {0}, d[3] = { 0, 0, -1 }, q;
    V3 nn = v3(0, 0, 1), p, dir;
    int f = 0;
    j_vec(g, "origin", o, 3), j_vec(g, "direction", d, 3);
    dir = vnorm(V3A(d));
    scene_update(s);
    id = scene_ray(s, V3A(o), dir, j_num(g, "distance", 1e30), (int)j_num(g, "id", 0), &q, &nn, &f);
    p = id ? vmad(V3A(o), dir, q) : v3(0, 0, 0);
    buf_fmt(out, "{\"id\":%d,\"face\":%d,\"distance\":%.17g,\"location\":[%.17g,%.17g,%.17g],\"normal\":[%.17g,%.17g,%.17g]}", id, id ? f : -1, id ? q : -1, p.x, p.y, p.z, nn.x, nn.y, nn.z);
    return 1;
  }
  if (IS("mesh_op")) {                                       /* of a mesh by its data */
    Data *d = data_get(s, (int)j_num(g, "data", 0));
    if (!d || d->kind != D_MESH) NO(_("There is no mesh"));
    n = mesh_op(data_own(d), j_str(g, "op", ""), g, err, cap);
    d->m->gen = stamp();
    s->gen = stamp();
    return n;
  }
  if (IS("device")) {                                        /* CPU, or GPU: with the card where there is one */
    render_device(j_str(g, "name", ""));
    return 1;
  }
  if (IS("render")) {
    int ok;
    Render *r = render_open(s, g, err, cap);
    if (!r) return 0;
    render_step(r, j_num(g, "seconds", 0));
    ok = render_close(r, g, out, err, cap);
    render_free(r);
    return ok;
  }
  n = targets(s, g, &t);
  if (!n) NO(_("No object is selected"));
  scene_update(s);
  if (IS("delete")) {
    FOR(i, n) obj_del(s, t[i]);
    scene_purge(s);
    DONE(1);
  }
  if (IS("duplicate")) {
    int *nw = xalloc(sizeof(int) * (size_t)n), act = 0;
    FOR(i, s->no) s->o[i].sel = 0;
    FOR(i, n) {
      nw[i] = dup_obj(s, t[i], (int)j_num(g, "linked", 0));
      if (t[i] == s->active) act = nw[i];
    }
    FOR(i, n) {
      Obj *o = obj_get(s, nw[i]);
      o->sel = 1;
      FOR(k, n) {
        if (o->parent == t[k]) o->parent = nw[k];
        FOR(z, o->nmod) if (o->mod[z].obj == t[k]) o->mod[z].obj = nw[k];
        FOR(z, o->ncon) if (o->con[z].obj == t[k]) o->con[z].obj = nw[k];
      }
    }
    s->active = act ? act : nw[0];
    if (out) {
      buf_str(out, "{\"ids\":[");
      FOR(i, n) buf_fmt(out, "%s%d", i ? "," : "", nw[i]);
      buf_str(out, "]}");
    }
    free(nw);
    DONE(1);
  }
  if (IS("join")) {
    int a = obj_get(s, s->active) && obj_get(s, s->active)->ev ? s->active : t[0];
    Mat inv;
    Obj *o = obj_get(s, a);
    Data *d;
    if (!o->ev) {
      free(t);
      NO(_("Select a mesh"));
    }
    own_data(s, o);
    if (data_get(s, o->data)->kind != D_MESH) to_mesh(s, o);
    mat_inv(&o->world, &inv);
    d = data_get(s, o->data);
    data_own(d);
    FOR(i, n) {
      Obj *q = obj_get(s, t[i]);
      const Data *qd = data_get(s, q->data);
      Mat x = mat_mul(&inv, &q->world);
      int sl[256] = {0};
      PMesh *b;
      if (q->id == a || !q->ev) continue;
      b = pm_copy(q->ev);
      FOR(k, MIN(qd->nmat, 256)) sl[k] = slot_of(d, qd->mat[k]);
      FOR(f, b->nf) b->fm[f] = (short)sl[CLAMP(b->fm[f], 0, 255)];
      if (vdot(vcross(v3(x.m[0][0], x.m[1][0], x.m[2][0]), v3(x.m[0][1], x.m[1][1], x.m[2][1])), v3(x.m[0][2], x.m[1][2], x.m[2][2])) < 0) pm_flip(b, NULL);
      pm_append(d->m, b, &x, NULL);
      pm_free(b);
    }
    pm_link(d->m, NULL, NULL);
    d->m->gen = stamp();
    FOR(i, n) if (t[i] != a) obj_del(s, t[i]);
    scene_purge(s);
    s->active = a, obj_get(s, a)->sel = 1;
    DONE(1);
  }
  if (IS("parent_set") || IS("parent_clear")) {
    int p = IS("parent_set") ? (int)j_num(g, "parent", s->active) : 0, bad = 0;
    FOR(i, n) {
      Obj *o = obj_get(s, t[i]);
      const Obj *q = obj_get(s, p);
      Mat w = o->world;
      if (o->id == p) continue;
      for (int k = 0; q && k < 1000; k++, q = obj_get(s, q->parent)) if (q->id == o->id) bad = 1;
      if (bad) break;
      o->parent = p;
      o->pinv = mat_id();
      if (p && !j_num(g, "keep", 1)) continue;
      if (p) mat_inv(&obj_get(s, p)->world, &o->pinv);       /* its own values stay as they were */
      if (!p) obj_set_world(s, o, &w);
      else {
        Mat l = w;
        mat_split(&l, o->loc, o->quat, o->scale);
        if (o->rotmode != 6) quat_euler(o->quat, o->rotmode, o->rot);
      }
    }
    if (bad) {
      free(t);
      NO(_("The parents would form a circle"));
    }
    DONE(1);
  }
  if (IS("transform_apply") || IS("origin_set") || IS("transform_clear")) {
    int l = (int)j_num(g, "location", 1), r = (int)j_num(g, "rotation", 1), c = (int)j_num(g, "scale", 1);
    FOR(i, n) {
      Obj *o = obj_get(s, t[i]);
      Data *d;
      Mat m = mat_id(), x, inv, keep = o->world;
      if (IS("transform_clear")) {
        if (l) FOR(k, 3) o->loc[k] = 0;
        if (r) FOR(k, 3) o->rot[k] = o->quat[k + 1] = 0;
        if (r) o->quat[0] = 1;
        if (c) FOR(k, 3) o->scale[k] = 1;
        continue;
      }
      own_data(s, o);
      d = data_get(s, o->data);
      if (!d || d->kind == D_LIGHT || d->kind == D_CAMERA) {
        if (!d && IS("transform_apply") && c) FOR(k, 3) o->scale[k] = 1;
        continue;
      }
      if (IS("transform_apply")) {
        Obj q = *o;
        mat_local(o, &x);
        if (l) FOR(k, 3) q.loc[k] = 0;
        if (r) FOR(k, 3) q.rot[k] = q.quat[k + 1] = 0;
        if (r) q.quat[0] = 1;
        if (c) FOR(k, 3) q.scale[k] = 1;
        mat_local(&q, &inv);
        mat_inv(&inv, &inv);
        m = mat_mul(&inv, &x);
        memcpy(o->loc, q.loc, sizeof q.loc), memcpy(o->rot, q.rot, sizeof q.rot), memcpy(o->quat, q.quat, sizeof q.quat), memcpy(o->scale, q.scale, sizeof q.scale);
        if (d->kind == D_TEXT) d->size *= cbrt(fabs(m.m[0][0] * m.m[1][1] * m.m[2][2]));
        apply_mat(s, d, &m);
      }
      else {
        const char *w = j_str(g, "type", "ORIGIN_GEOMETRY");
        V3 p = v3(0, 0, 0), lo, hi;
        if (!o->ev || !o->ev->nv) continue;
        if (!strcmp(w, "ORIGIN_CURSOR")) mat_inv(&o->world, &inv), p = mat_pt(&inv, V3A(s->cursor));
        else if (!strcmp(w, "BOTTOM")) pm_bounds(d->kind == D_MESH ? d->m : o->ev, &lo, &hi), p = v3((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z);
        else if (!strcmp(j_str(g, "center", "MEDIAN"), "BOUNDS")) pm_bounds(d->kind == D_MESH ? d->m : o->ev, &lo, &hi), p = vmul(vadd(lo, hi), .5);
        else {
          const PMesh *e = d->kind == D_MESH ? d->m : o->ev;
          FOR(k, e->nv) p = vmad(p, e->v[k], 1. / e->nv);
        }
        FOR(k, 3) m.m[k][3] = -comp(p, k);
        apply_mat(s, d, &m);
        if (strcmp(w, "GEOMETRY_ORIGIN")) {
          x = mat_id();
          FOR(k, 3) x.m[k][3] = comp(p, k);
          keep = mat_mul(&keep, &x);
          FOR(k, s->no) if (s->o[k].parent == o->id) s->o[k].pinv = mat_mul(&m, &s->o[k].pinv);
          obj_set_world(s, o, &keep);
        }
      }
    }
    DONE(1);
  }
  if (IS("convert")) {
    FOR(i, n) to_mesh(s, obj_get(s, t[i]));
    scene_purge(s);
    DONE(1);
  }
  if (IS("modifier_apply")) {                                /* the ones before it too: they are baked together */
    Obj *o = obj_get(s, t[0]);
    const char *nm = j_str(g, "modifier", "");
    int k;
    PMesh *m;
    Data *d;
    for (k = 0; k < o->nmod && strcmp(o->mod[k].name, nm); k++);
    if (k == o->nmod) {
      free(t);
      NO(_("There is no modifier: %s"), nm);
    }
    own_data(s, o);
    d = data_get(s, o->data);
    if (d->kind != D_MESH) {
      free(t);
      NO(_("Convert it to a mesh first"));
    }
    m = pm_copy(d->m);
    mod_run(s, o, m, &o->mod[k], 0, err, cap);
    pm_free(d->m);
    d->m = m;
    memmove(o->mod + k, o->mod + k + 1, sizeof(Mod) * (size_t)(o->nmod - k - 1));
    o->nmod--;
    DONE(1);
  }
  if (IS("separate")) {
    const char *w = j_str(g, "type", "LOOSE");
    int made = 0;
    FOR(i, n) {
      Obj *o = obj_get(s, t[i]);
      Data *d;
      const PMesh *m;
      int *grp, ng = 0, *map;
      if (!data_get(s, o->data) || data_get(s, o->data)->kind != D_MESH) continue;
      own_data(s, o);
      d = data_get(s, o->data);
      m = pm_ref(d->m);
      grp = xalloc(sizeof(int) * (size_t)(m->nf + 1)), map = xalloc(sizeof(int) * (size_t)(MAX(m->nv, 40000) + 1));
      if (!strcmp(w, "SELECTED")) {
        FOR(f, m->nf) grp[f] = m->ff[f] & SEL, ng |= grp[f] ? 2 : 1;
        ng = ng == 3 ? 2 : 1;
      }
      else {
        int *u = uf_new(m->nv);
        FOR(e, m->ne) uf_join(u, m->e[e].a, m->e[e].b);
        FOR(f, m->nf) {
          int k = strcmp(w, "MATERIAL") ? uf_find(u, m->c[m->fo[f]]) : m->fm[f];
          if (!map[k]) map[k] = ++ng;
          grp[f] = map[k] - 1;
        }
        free(u);
      }
      if (ng < 2 || ng > 5000) {
        free(grp), free(map), pm_free((PMesh *)m);
        continue;
      }
      for (int k = ng - 1; k >= 0; k--) {
        PMesh *p = pm_copy(m);
        unsigned char *kf = xalloc((size_t)m->nf + 1);
        int q = k ? dup_obj(s, t[i], 0) : t[i];
        FOR(f, m->nf) kf[f] = grp[f] != k;
        pm_cut(p, NULL, NULL, kf, 0);
        free(kf);
        d = data_get(s, obj_get(s, q)->data);
        pm_free(d->m);
        d->m = p;
        p->gen = stamp();
        obj_get(s, q)->sel = 1;
        made++;
      }
      free(grp), free(map), pm_free((PMesh *)m);
    }
    if (!made) {
      free(t);
      NO(_("There is nothing to separate"));
    }
    DONE(1);
  }
  FOR(i, n) {                                                /* anything else is done to the meshes */
    Obj *o = obj_get(s, t[i]);
    Data *d = data_get(s, o->data);
    if (!d || d->kind != D_MESH) continue;
    id = mesh_op(data_own(d), op, g, err, cap);
    d->m->gen = stamp();
    if (!id) {
      free(t);
      return 0;
    }
  }
  DONE(1);
#undef DONE
}
