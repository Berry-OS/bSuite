/*
 * bSuite
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * deflate.h - the one compressor of all apps: hash chains with one step of lazy matching and Huffman codes
 * made for each block.  Threads may compress pieces of one stream side by side (last = 0 ends a piece at a
 * full byte).  Include it before stb_image_write.h, whose own compressor it replaces.
 * In the suite (BSUITE_SHARED) all apps use the one copy in lib.c.
 */
#ifndef BSUITE_DEFLATE_H
#define BSUITE_DEFLATE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
/* What n bytes can become at most. */
#define DF_BOUND(n) ((size_t)(n) + (size_t)(n) / 4 + 1024)
#ifndef DF_FN
#ifdef BSUITE_SHARED
#define DF_FN extern
#elif defined(__GNUC__)
#define DF_FN __attribute__((unused)) static
#else
#define DF_FN static
#endif
#endif
DF_FN size_t df_raw(uint8_t *o, const uint8_t *s, size_t len, int last);
DF_FN uint32_t df_adler(uint32_t a, const uint8_t *p, size_t n);
DF_FN uint32_t df_crc32(uint32_t c, const void *data, size_t n);
DF_FN uint8_t *df_zlib(const void *data, size_t n, size_t *out);
DF_FN unsigned char *df_stb(unsigned char *data, int n, int *out, int quality);
#ifndef BSUITE_SHARED
#if defined(__GNUC__) && !defined(__clang__)
#define DF_HOT __attribute__((optimize("O2"))) DF_FN         /* also when the suite is built for size */
#else
#define DF_HOT DF_FN
#endif

typedef struct {
  uint8_t *o;
  uint64_t acc;
  int n;
} DfBits;
static inline void df_bits(DfBits *w, uint32_t v, int n) {   /* n <= 32 */
  w->acc |= (uint64_t)v << w->n;
  if ((w->n += n) >= 32) {
    w->o[0] = (uint8_t)w->acc;
    w->o[1] = (uint8_t)(w->acc >> 8);
    w->o[2] = (uint8_t)(w->acc >> 16);
    w->o[3] = (uint8_t)(w->acc >> 24);
    w->o += 4;
    w->acc >>= 32;
    w->n -= 32;
  }
}
/* Lengths of at most lim bits for the n symbols with a frequency, and their codes, bits reversed. */
DF_FN void df_huff(const uint32_t *freq, int n, int lim, uint8_t *len, uint16_t *code) {
  uint32_t f[286], w[572];
  int up[572], live[286], cnt[17], next[17], i, k, m, max;
  memcpy(f, freq, sizeof *f * (size_t)n);
  for (i = m = 0; i < n; i++) m += f[i] > 0;
  for (i = 0; m < 2; i++) if (!f[i]) f[i] = 1, m++;          /* a code needs two symbols */
  for (;;) {
    for (i = m = 0; i < n; i++) if (f[i]) w[i] = f[i], live[m++] = i;
    for (k = n; m > 1; k++) {                                /* join the two rarest, a and b */
      int a = w[live[1]] < w[live[0]], b = !a, t;
      for (i = 2; i < m; i++) if (w[live[i]] < w[live[a]]) b = a, a = i;
        else if (w[live[i]] < w[live[b]]) b = i;
      w[k] = w[live[a]] + w[live[b]];
      up[live[a]] = up[live[b]] = k;
      if (a > b) t = a, a = b, b = t;
      live[a] = k;
      live[b] = live[--m];
    }
    up[k - 1] = -1;
    for (max = i = 0; i < n; i++) {
      int l = 0, q = i;
      if (f[i]) for (; up[q] >= 0; q = up[q]) l++;
      len[i] = (uint8_t)l;
      if (l > max) max = l;
    }
    if (max <= lim) break;
    for (i = 0; i < n; i++) if (f[i]) f[i] = f[i] / 2 + 1;   /* flatter until it fits */
  }
  memset(cnt, 0, sizeof cnt);
  for (i = 0; i < n; i++) cnt[len[i]]++;
  cnt[0] = next[0] = 0;
  for (i = 1; i < 17; i++) next[i] = (next[i - 1] + cnt[i - 1]) << 1;
  for (i = 0; i < n; i++) {
    int c = len[i] ? next[len[i]]++ : 0, r = 0;
    for (k = 0; k < len[i]; k++) r = r << 1 | (c >> k & 1);
    code[i] = (uint16_t)r;
  }
}
static inline int df_dist(int d) {                           /* the symbol of a distance */
  if (d < 5) return d - 1;
  int i = 31 - __builtin_clz((unsigned)(d - 1));
  return i * 2 + ((d - 1) >> (i - 1) & 1);
}
DF_HOT void df_block(DfBits *w, const uint32_t *t, int n, int last) {      /* tokens: a byte, or length << 16 | distance */
  static const uint16_t LB[30] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 999 };
  static const uint8_t od[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
  uint32_t lf[286] = { 0 }, df[30] = { 0 }, cf[19] = { 0 };
  uint8_t ll[286 + 30], dl[30], cl[19], ls[259];
  uint16_t lc[286], dc[30], cc[19], rl[320];
  int i, k, nl = 286, nd = 30, nc = 19, m = 0;
  for (i = 3, k = 0; i < 259; i++) {
    while (LB[k + 1] <= i) k++;
    ls[i] = (uint8_t)k;
  }
  for (i = 0; i < n; i++) if (t[i] >> 16) {
      lf[257 + ls[t[i] >> 16]]++;
      df[df_dist((int)(t[i] & 65535))]++;
    }
    else lf[t[i]]++;
  lf[256] = 1;
  df_huff(lf, 286, 15, ll, lc);
  df_huff(df, 30, 15, dl, dc);
  while (nl > 257 && !ll[nl - 1]) nl--;
  while (nd > 1 && !dl[nd - 1]) nd--;
  uint8_t all[286 + 30];
  memcpy(all, ll, (size_t)nl);
  memcpy(all + nl, dl, (size_t)nd);
  for (i = 0; i < nl + nd; i += k) {                         /* runs of lengths */
    int v = all[i];
    for (k = 1; i + k < nl + nd && all[i + k] == v && k < (v ? 7 : 138); k++) {}
    if (!v && k >= 3) rl[m++] = (uint16_t)(k < 11 ? 17 | (k - 3) << 5 : 18 | (k - 11) << 5);
    else {
      rl[m++] = (uint16_t)v;
      if (v && k >= 4) rl[m++] = (uint16_t)(16 | (k - 4) << 5);
      else k = 1;
    }
  }
  for (i = 0; i < m; i++) cf[rl[i] & 31]++;
  df_huff(cf, 19, 7, cl, cc);
  while (nc > 4 && !cl[od[nc - 1]]) nc--;
  df_bits(w, (uint32_t)last | 2 << 1, 3);
  df_bits(w, (uint32_t)(nl - 257), 5);
  df_bits(w, (uint32_t)(nd - 1), 5);
  df_bits(w, (uint32_t)(nc - 4), 4);
  for (i = 0; i < nc; i++) df_bits(w, cl[od[i]], 3);
  for (i = 0; i < m; i++) {
    int c = rl[i] & 31;
    df_bits(w, cc[c], cl[c]);
    if (c > 15) df_bits(w, rl[i] >> 5, c == 16 ? 2 : c == 17 ? 3 : 7);
  }
  for (i = 0; i < n; i++) if (t[i] >> 16) {
      int l = (int)(t[i] >> 16), d = (int)(t[i] & 65535) - 1, s = ls[l], q = df_dist(d + 1);
      df_bits(w, lc[257 + s] | (s >= 8 && s < 28 ? (uint32_t)(l - LB[s]) << ll[257 + s] : 0), ll[257 + s] + (s >= 8 && s < 28 ? (s - 4) >> 2 : 0));
      k = q < 4 ? 0 : (q >> 1) - 1;
      df_bits(w, dc[q] | ((uint32_t)d & ((1u << k) - 1)) << dl[q], dl[q] + k);
    }
    else df_bits(w, lc[t[i]], ll[t[i]]);
  df_bits(w, lc[256], ll[256]);
}

enum { DF_WIN = 1 << 15, DF_HB = 15, DF_TOK = 1 << 15 };
typedef struct {
  int hs;                    /* shift of the hash: short data takes a small table, which is faster to clear */
  int head[1 << DF_HB], prev[DF_WIN];
  uint32_t tok[DF_TOK + 2];
} DfState;
static inline uint32_t df_hash(const DfState *z, const uint8_t *s) {
  return (((uint32_t)s[0] | (uint32_t)s[1] << 8 | (uint32_t)s[2] << 16) * 2654435761u) >> z->hs;
}
static inline int df_same(const uint8_t *a, const uint8_t *b, int max) {   /* how many bytes agree */
  int l = 0;
  uint64_t x, y;
  for (; l + 8 <= max; l += 8) {
    memcpy(&x, a + l, 8);
    memcpy(&y, b + l, 8);
    if (x != y) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
      return l + (__builtin_clzll(x ^ y) >> 3);
#else
      return l + (__builtin_ctzll(x ^ y) >> 3);
#endif
    }
  }
  while (l < max && a[l] == b[l]) l++;
  return l;
}
/* Enters i into the chains; the length of the best match longer than best, or 0. */
static inline int df_find(DfState *z, const uint8_t *s, int i, int n, int best, int tries, int *dist) {
  int lim = n - i < 258 ? n - i : 258, got = 0, c;
  if (lim < 3) return 0;
  uint32_t h = df_hash(z, s + i);
  c = z->head[h];
  z->prev[i & (DF_WIN - 1)] = c;
  z->head[h] = i;
  if (best >= lim) return 0;
  for (; c >= 0 && i - c <= DF_WIN && tries--; c = z->prev[c & (DF_WIN - 1)]) {
    if (s[c + best] != s[i + best]) continue;
    int l = df_same(s + c, s + i, lim);
    if (l > best && !(l == 3 && i - c > 4096)) {
      best = got = l;
      *dist = i - c;
      if (l == lim || l > 64) break;
    }
  }
  return got;
}
/* Writes to o, which has room for DF_BOUND(n) bytes (n < 2 GB), and returns the length. */
DF_HOT size_t df_raw(uint8_t *o, const uint8_t *s, size_t len, int last) {
  DfState *z = malloc(sizeof *z);
  DfBits w = { o, 0, 0 };
  int n = (int)len, i = 0, k = 0, l, d = 0, l2, d2 = 0;
  if (!z) abort();
  for (z->hs = 32 - 8; z->hs > 32 - DF_HB && len >> (32 - z->hs); z->hs--) {}
  memset(z->head, 255, sizeof *z->head << (32 - z->hs));
  l = df_find(z, s, 0, n, 2, 12, &d);
  while (i < n) {
    l2 = l < 32 && i + 1 < n ? df_find(z, s, i + 1, n, l ? l : 2, l ? 6 : 12, &d2) : 0;
    if (!l || l2) {                                          /* a literal; the next byte begins a better match */
      z->tok[k++] = s[i++];
      l = l2;
      d = d2;
    } else {
      z->tok[k++] = (uint32_t)l << 16 | (uint32_t)d;
      int e = i + l, step = l < 64 ? 1 : 4;
      for (i += l < 32 && i + 1 < n ? 2 : 1; i < e; i += step) if (i + 3 <= n) {
          uint32_t h = df_hash(z, s + i);
          z->prev[i & (DF_WIN - 1)] = z->head[h];
          z->head[h] = i;
        }
      i = e;
      l = i < n ? df_find(z, s, i, n, 2, 12, &d) : 0;
    }
    if (k >= DF_TOK && i < n) {
      df_block(&w, z->tok, k, 0);
      k = 0;
    }
  }
  if (k || last) df_block(&w, z->tok, k, last);
  if (!last) {                                               /* an empty stored block: the next piece begins at a full byte */
    df_bits(&w, 0, 3);
    df_bits(&w, 0, -w.n & 7);
    df_bits(&w, 0xFFFF0000u, 32);
  }
  for (; w.n > 0; w.n -= 8, w.acc >>= 8) *w.o++ = (uint8_t)w.acc;
  free(z);
  return (size_t)(w.o - o);
}

DF_HOT uint32_t df_adler(uint32_t a, const uint8_t *p, size_t n) {         /* begins with 1 */
  uint32_t s = a & 65535, t = a >> 16;
  while (n) {
    size_t k = n < 5552 ? n : 5552;
    n -= k;
    for (; k >= 8; k -= 8, p += 8) {                          /* the same sums, eight bytes a step */
      t += 8 * s + 8u * p[0] + 7u * p[1] + 6u * p[2] + 5u * p[3] + 4u * p[4] + 3u * p[5] + 2u * p[6] + p[7];
      s += (uint32_t)p[0] + p[1] + p[2] + p[3] + p[4] + p[5] + p[6] + p[7];
    }
    while (k--) t += s += *p++;
    s %= 65521;
    t %= 65521;
  }
  return t << 16 | s;
}
DF_HOT uint32_t df_crc32(uint32_t c, const void *data, size_t n) {         /* begins with 0; eight bytes a step */
  static uint32_t t[8][256];
  const uint8_t *p = data;
  if (!__atomic_load_n(&t[7][255], __ATOMIC_ACQUIRE)) for (int k = 0; k < 8; k++) for (uint32_t i = 0; i < 256; i++) {
        uint32_t v = k ? t[k - 1][i] : i;
        if (k) v = t[0][v & 255] ^ v >> 8;
        else for (int b = 0; b < 8; b++) v = v & 1 ? 0xEDB88320u ^ v >> 1 : v >> 1;
        __atomic_store_n(&t[k][i], v, __ATOMIC_RELEASE);
      }
  for (c = ~c; n >= 8; n -= 8, p += 8) {
    c ^= (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    c = t[7][c & 255] ^ t[6][c >> 8 & 255] ^ t[5][c >> 16 & 255] ^ t[4][c >> 24] ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
  }
  while (n--) c = t[0][(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
/* A zlib stream to free(), or NULL. */
DF_FN uint8_t *df_zlib(const void *data, size_t n, size_t *out) {
  uint8_t *o = n < 0x60000000 ? malloc(DF_BOUND(n) + 6) : NULL, *q;
  if (!o) return NULL;
  o[0] = 0x78;
  o[1] = 0x9C;
  size_t k = 2 + df_raw(o + 2, data, n, 1);
  uint32_t a = df_adler(1, data, n);
  for (int i = 24; i >= 0; i -= 8) o[k++] = (uint8_t)(a >> i);
  *out = k;
  return (q = realloc(o, k)) ? q : o;
}
DF_FN unsigned char *df_stb(unsigned char *data, int n, int *out, int quality) {
  size_t k = 0;
  uint8_t *z = df_zlib(data, (size_t)n, &k);
  (void)quality;
  *out = (int)k;
  return z;
}
#endif /* BSUITE_SHARED */
#define STBIW_ZLIB_COMPRESS df_stb
#define STBIW_CRC32(p, n) df_crc32(0, p, (size_t)(n))
#endif
