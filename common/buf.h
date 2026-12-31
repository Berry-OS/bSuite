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
/* the writers of buf_fmt: they leave out the 0 at the end, which buf_fmt writes once */
static inline void bq_add(Buf *b, const char *p, size_t n) {
  if (b->n + n + 1 > b->cap) buf_room(b, n);
  memcpy(b->p + b->n, p, n);
  b->n += n;
}
static inline void bq_char(Buf *b, char c) {
  if (b->n + 2 > b->cap) buf_room(b, 1);
  b->p[b->n++] = c;
}
static void bq_uint(Buf *b, uint64_t v, int digits) {        /* at least so many digits */
  char t[24];
  int i = 24;
  while (v || digits > 0) {
    t[--i] = (char)('0' + v % 10);
    v /= 10;
    digits--;
  }
  bq_add(b, t + i, (size_t)(24 - i));
}
static const uint32_t BUF_POW10[] = { 1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000 };
/* |v| * 10^dec rounded as printf rounds it; 0 when that is not sure (a tie, perhaps, or too large) */
static int buf_round(double v, int dec, uint64_t *r) {
  double x = fabs(v) * BUF_POW10[dec], part;
  if (!(x < 1e11)) return 0;
  *r = (uint64_t)x;
  part = x - (double)*r;
  if (fabs(part - .5) < 1e-4) return 0;                      /* a tie, perhaps */
  *r += part > .5;
  return 1;
}
/* %.Nf as printf writes it; 0: not surely the same, let printf do it */
static int bq_fixed(Buf *b, double v, int dec) {
  uint64_t r;
  if (dec < 0 || dec > 6 || !buf_round(v, dec, &r)) return 0;
  if (signbit(v)) bq_char(b, '-');
  bq_uint(b, r / BUF_POW10[dec], 1);
  if (dec) {
    bq_char(b, '.');
    bq_uint(b, r % BUF_POW10[dec], dec);
  }
  return 1;
}
static int buf_fixed(Buf *b, double v, int dec) {
  int ok = bq_fixed(b, v, dec);
  if (ok) b->p[b->n] = 0;
  return ok;
}
/* %.Pg as printf writes it, for the numbers that need no exponent; 0: let printf do it */
static int bq_general(Buf *b, double v, int prec) {
  double a = fabs(v);
  uint64_t r;
  int e, dec;
  if (prec == 0) prec = 1;
  if (prec > 6 || !isfinite(v)) return 0;
  if (v == 0) {
    if (signbit(v)) bq_add(b, "-0", 2);
    else bq_char(b, '0');
    return 1;
  }
  if (a < 1e-4 || a >= 1e6) return 0;
  e = (int)floor(log10(a));
  dec = prec - 1 - e;
  if (dec < 0 || dec > 9 || !buf_round(v, dec, &r)) return 0;
  if (r < BUF_POW10[prec - 1] || r >= BUF_POW10[prec]) return 0;   /* the exponent was not the one guessed */
  if (signbit(v)) bq_char(b, '-');
  bq_uint(b, r / BUF_POW10[dec], 1);
  if (dec) {
    uint64_t f = r % BUF_POW10[dec];
    int k = dec;
    while (k && f % 10 == 0) {                               /* no zeros at the end */
      f /= 10;
      k--;
    }
    if (k) {
      bq_char(b, '.');
      bq_uint(b, f, k);
    }
  }
  return 1;
}
static void bq_hex(Buf *b, uint64_t v, int digits, int upper) {
  const char *x = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  char t[24];
  int i = 24;
  while (v || digits > 0) {
    t[--i] = x[v & 15];
    v >>= 4;
    digits--;
  }
  bq_add(b, t + i, (size_t)(24 - i));
}
/* The formats that files are full of, without printf; 0 when there is another one. */
static int buf_quick(Buf *b, const char *f, va_list a) {
  for (; *f; f++) {
    const char *e = f;
    int zero = 0, width = 0, prec = -1, len = 0;              /* len: 1 long, 2 size_t */
    while (*e && *e != '%') e++;
    if (e != f) {
      bq_add(b, f, (size_t)(e - f));
      f = e;
      if (!*f) break;
    }
    f++;
    if (*f == '%') {
      bq_char(b, '%');
      continue;
    }
    if (*f == '0') zero = *f++;
    while (*f >= '0' && *f <= '9' && width < 100) width = width * 10 + *f++ - '0';
    if (*f == '.') {
      prec = 0;
      for (f++; *f >= '0' && *f <= '9' && prec < 100; f++) prec = prec * 10 + *f - '0';
    }
    if (*f == 'l') len = 1, f++;
    else if (*f == 'z') len = 2, f++;
    if (width && !zero) return 0;                            /* padded with spaces: printf */
    if (*f == 'd' || *f == 'i') {
      long long v = len == 1 ? va_arg(a, long) : len == 2 ? (long long)va_arg(a, ptrdiff_t) : va_arg(a, int);
      if (prec >= 0) return 0;
      if (v < 0) bq_char(b, '-');
      bq_uint(b, v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v, width ? width - (v < 0) : 1);
    } else if (*f == 'u' || *f == 'x' || *f == 'X') {
      unsigned long long v = len == 1 ? va_arg(a, unsigned long) : len == 2 ? va_arg(a, size_t) : va_arg(a, unsigned);
      if (prec >= 0) return 0;
      if (*f == 'u') bq_uint(b, v, width ? width : 1);
      else bq_hex(b, v, width ? width : 1, *f == 'X');
    } else if (len || width) return 0;
    else if (*f == 's') {
      const char *s = va_arg(a, const char *);
      if (!s || prec >= 0) return 0;
      bq_add(b, s, strlen(s));
    } else if (*f == 'c') {
      char c = (char)va_arg(a, int);
      if (prec >= 0) return 0;
      bq_char(b, c);
    } else if (*f == 'f') {
      if (!bq_fixed(b, va_arg(a, double), prec < 0 ? 6 : prec)) return 0;
    } else if (*f == 'g') {
      if (!bq_general(b, va_arg(a, double), prec < 0 ? 6 : prec)) return 0;
    } else return 0;
  }
  b->p[b->n] = 0;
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
