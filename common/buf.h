/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * buf.h - memory, growing buffers, UTF-8 and files of the engines.  Included once per app, after the header
 * that declares Buf and these functions.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── memory ────────────────────────────────────────────────────────── */
void *xrealloc(void *p, size_t n) {
  if (!(p = realloc(p, n ? n : 1))) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}
void *xalloc(size_t n) {                                     /* zeroed */
  void *p = calloc(1, n ? n : 1);
  return p ? p : xrealloc(NULL, n);
}

/* ── buffers: always followed by a 0 ───────────────────────────────── */
static void buf_room(Buf *b, size_t n) {                     /* for n more bytes */
  if (b->n + n + 1 > b->cap) {
    b->cap = b->n + n + 1 + (b->n + n) / 2 + 64;
    b->p = xrealloc(b->p, b->cap);
  }
}
void buf_add(Buf *b, const void *p, size_t n) {
  buf_room(b, n);
  if (n) memcpy(b->p + b->n, p, n);
  b->n += n;
  b->p[b->n] = 0;
}
void buf_str(Buf *b, const char *s) {
  buf_add(b, s, strlen(s));
}
static void buf_uint(Buf *b, uint64_t v, int digits) {       /* at least so many digits */
  char t[24];
  int i = 24;
  while (v || digits > 0) {
    t[--i] = (char)('0' + v % 10);
    v /= 10;
    digits--;
  }
  buf_add(b, t + i, (size_t)(24 - i));
}
/* %.Nf as printf writes it; 0: not surely the same, let printf do it */
static int buf_fixed(Buf *b, double v, int dec) {
  static const uint32_t P[] = { 1, 10, 100, 1000, 10000, 100000, 1000000 };
  double x = fabs(v) * P[dec], part;
  if (!(x < 1e11)) return 0;
  uint64_t r = (uint64_t)x;
  part = x - (double)r;
  if (fabs(part - .5) < 1e-4) return 0;                      /* a tie, perhaps */
  r += part > .5;
  if (signbit(v)) buf_add(b, "-", 1);
  buf_uint(b, r / P[dec], 1);
  if (dec) {
    buf_add(b, ".", 1);
    buf_uint(b, r % P[dec], dec);
  }
  return 1;
}
/* The formats that files are full of, without printf; 0 when there is another one. */
static int buf_quick(Buf *b, const char *f, va_list a) {
  for (; *f; f++) {
    size_t n = strcspn(f, "%");
    if (n) {
      buf_add(b, f, n);
      f += n;
      if (!*f) break;
    }
    if (*++f == 'd') {
      int v = va_arg(a, int);
      if (v < 0) buf_add(b, "-", 1);
      buf_uint(b, v < 0 ? 0u - (unsigned)v : (unsigned)v, 1);
    } else if (*f == 'u') buf_uint(b, va_arg(a, unsigned), 1);
    else if (*f == 's') {
      const char *s = va_arg(a, const char *);
      if (!s) return 0;
      buf_str(b, s);
    } else if (*f == 'c') {
      char c = (char)va_arg(a, int);
      buf_add(b, &c, 1);
    } else if (*f == '%') buf_add(b, "%", 1);
    else if (*f == '.' && f[1] >= '0' && f[1] <= '6' && f[2] == 'f') {
      if (!buf_fixed(b, va_arg(a, double), f[1] - '0')) return 0;
      f += 2;
    } else return 0;
  }
  return 1;
}
void buf_fmt(Buf *b, const char *f, ...) {
  va_list a;
  size_t at = b->n;
  int n;
  buf_room(b, 64);
  va_start(a, f);
  n = buf_quick(b, f, a);
  va_end(a);
  if (n) return;
  b->n = at;
  va_start(a, f);
  n = vsnprintf(b->p + at, b->cap - at, f, a);
  va_end(a);
  if (n < 0) n = 0;
  if ((size_t)n >= b->cap - at) {
    buf_room(b, (size_t)n);
    va_start(a, f);
    vsnprintf(b->p + at, b->cap - at, f, a);
    va_end(a);
  }
  b->n += (size_t)n;
  b->p[b->n] = 0;
}
