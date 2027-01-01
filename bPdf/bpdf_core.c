/*
 * bPdf
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bpdf_core.c - the PDF engine: reading (also encrypted files), writing, fonts, drawing on pages,
 * hashes and ciphers, conversions, the tools and their table, the document of the editor.
 *
 * Built on cats_pdf.h (parser, renderer, annotations). A tool opens its sources, changes their objects
 * in memory and calls bp_write(), which copies only what the chosen pages reach into a new, compact file.
 *
 * SPDX-License-Identifier: MPL-2.0
 */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../common/deflate.h"
#include "../common/thread.h"
#include "cats/cats_glib.h"
#define cats_zlib_compress df_zlib                           /* faster, smaller and for much less memory */
#include "cats/cats_pdf.h"
#include "cats/cats_svg.h"
#define STB_NO_TRUETYPE                                      /* cats_font.h has its own */
#include "../common/stb.h"

/* ################################################################## hashes and ciphers */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#if defined(_WIN32)
#ifdef __cplusplus
extern "C"
#endif
__declspec(dllimport) unsigned char __stdcall SystemFunction036(void *buf, unsigned long n); /* RtlGenRandom */
#elif defined(__APPLE__) || defined(__ANDROID__)
#include <stdlib.h>
#else
#include <unistd.h>
#endif

/* 1 = filled with system randomness. There is no weak fallback: the caller has to fail. */
static int bpc_random(uint8_t *p, size_t n)
{
#if defined(_WIN32)
  return SystemFunction036(p, (unsigned long)n) != 0;
#elif defined(__APPLE__) || defined(__ANDROID__)
  arc4random_buf(p, n);
  return 1;
#else
  while (n) {
    size_t k = n > 256 ? 256 : n;
    if (getentropy(p, k) != 0) return 0;
    p += k;
    n -= k;
  }
  return 1;
#endif
}

/* ---- MD5 */
static void bpc_md5(const uint8_t *in, size_t n, uint8_t out[16])
{
  static const uint8_t s[64] = {7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
                                4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
                               };
  static const uint32_t K[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
    0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
    0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
  };
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  size_t total = ((n + 8) / 64 + 1) * 64;
  for (size_t off = 0; off < total; off += 64) {
    uint8_t b[64];
    for (size_t i = 0; i < 64; i++) {
      size_t p = off + i;
      b[i] = p < n ? in[p] : p == n ? 0x80 : 0;
      if (p >= total - 8) b[i] = (uint8_t)(((uint64_t)n * 8) >> (8 * (p - (total - 8))));
    }
    uint32_t w[16], a = h[0], bb = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)b[i * 4] | (uint32_t)b[i * 4 + 1] << 8 | (uint32_t)b[i * 4 + 2] << 16 | (uint32_t)b[i * 4 + 3] << 24;
    for (int i = 0; i < 64; i++) {
      uint32_t f;
      int g;
      if (i < 16) {
        f = (bb & c) | (~bb & d);
        g = i;
      }
      else if (i < 32) {
        f = (d & bb) | (~d & c);
        g = (5 * i + 1) & 15;
      }
      else if (i < 48) {
        f = bb ^ c ^ d;
        g = (3 * i + 5) & 15;
      }
      else {
        f = c ^ (bb | ~d);
        g = (7 * i) & 15;
      }
      f += a + K[i] + w[g];
      a = d;
      d = c;
      c = bb;
      bb += f << s[i] | f >> (32 - s[i]);
    }
    h[0] += a;
    h[1] += bb;
    h[2] += c;
    h[3] += d;
  }
  for (int i = 0; i < 16; i++) out[i] = (uint8_t)(h[i / 4] >> (8 * (i & 3)));
}

/* ---- SHA-2 */
static uint32_t bpc__r32(uint32_t x, int n) {
  return x >> n | x << (32 - n);
}
static uint64_t bpc__r64(uint64_t x, int n) {
  return x >> n | x << (64 - n);
}
static const uint64_t bpc__k512[80] = {
  0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
  0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
  0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
  0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
  0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
  0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
  0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
  0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

static void bpc_sha256(const uint8_t *in, size_t n, uint8_t out[32])
{
  uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  size_t total = ((n + 8) / 64 + 1) * 64;
  for (size_t off = 0; off < total; off += 64) {
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) {
      w[i] = 0;
      for (int j = 0; j < 4; j++) {
        size_t p = off + (size_t)i * 4 + (size_t)j;
        uint8_t b = p < n ? in[p] : p == n ? 0x80 : 0;
        if (p >= total - 8) b = (uint8_t)(((uint64_t)n * 8) >> (8 * (total - 1 - p)));
        w[i] = w[i] << 8 | b;
      }
    }
    for (int i = 16; i < 64; i++)
      w[i] = w[i - 16] + (bpc__r32(w[i - 15], 7) ^ bpc__r32(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (bpc__r32(w[i - 2], 17) ^ bpc__r32(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) { /* the SHA-256 constants are the upper halves of the first 64 of SHA-512 */
      uint32_t t1 = v[7] + (bpc__r32(v[4], 6) ^ bpc__r32(v[4], 11) ^ bpc__r32(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + (uint32_t)(bpc__k512[i] >> 32) + w[i];
      uint32_t t2 = (bpc__r32(v[0], 2) ^ bpc__r32(v[0], 13) ^ bpc__r32(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
      memmove(v + 1, v, 28);
      v[4] += t1;
      v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
  }
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i & 3)));
}

/* bits: 384 or 512 */
static void bpc_sha512(const uint8_t *in, size_t n, int bits, uint8_t *out)
{
  uint64_t h[8] = {0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL};
  static const uint64_t h384[8] = {0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL};
  if (bits == 384) memcpy(h, h384, sizeof h);
  size_t total = ((n + 16) / 128 + 1) * 128;
  for (size_t off = 0; off < total; off += 128) {
    uint64_t w[80], v[8];
    for (int i = 0; i < 16; i++) {
      w[i] = 0;
      for (int j = 0; j < 8; j++) {
        size_t p = off + (size_t)i * 8 + (size_t)j;
        uint8_t b = p < n ? in[p] : p == n ? 0x80 : 0;
        if (p >= total - 8) b = (uint8_t)(((uint64_t)n * 8) >> (8 * (total - 1 - p)));
        w[i] = w[i] << 8 | b;
      }
    }
    for (int i = 16; i < 80; i++)
      w[i] = w[i - 16] + (bpc__r64(w[i - 15], 1) ^ bpc__r64(w[i - 15], 8) ^ w[i - 15] >> 7) + w[i - 7] + (bpc__r64(w[i - 2], 19) ^ bpc__r64(w[i - 2], 61) ^ w[i - 2] >> 6);
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 80; i++) {
      uint64_t t1 = v[7] + (bpc__r64(v[4], 14) ^ bpc__r64(v[4], 18) ^ bpc__r64(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + bpc__k512[i] + w[i];
      uint64_t t2 = (bpc__r64(v[0], 28) ^ bpc__r64(v[0], 34) ^ bpc__r64(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
      memmove(v + 1, v, 56);
      v[4] += t1;
      v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
  }
  for (int i = 0; i < bits / 8; i++) out[i] = (uint8_t)(h[i / 8] >> (56 - 8 * (i & 7)));
}

/* ---- RC4 (reading old files only) */
static void bpc_rc4(const uint8_t *key, size_t kn, const uint8_t *in, uint8_t *out, size_t n)
{
  uint8_t s[256], t;
  for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
  for (int i = 0, j = 0; i < 256; i++) {
    j = (j + s[i] + key[(size_t)i % kn]) & 255;
    t = s[i];
    s[i] = s[j];
    s[j] = t;
  }
  uint8_t a = 0, b = 0;
  for (size_t k = 0; k < n; k++) {
    a++;
    b = (uint8_t)(b + s[a]);
    t = s[a];
    s[a] = s[b];
    s[b] = t;
    out[k] = in[k] ^ s[(uint8_t)(s[a] + s[b])];
  }
}

/* ---- AES */
typedef struct {
  uint8_t rk[240];
  int rounds;
} BpAes;
static uint8_t bpc__sbox[256], bpc__inv[256];
static uint8_t bpc__xt(uint8_t x) {
  return (uint8_t)(x << 1 ^ (x >> 7) * 0x1b);
}
static uint8_t bpc__mul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  while (b) {
    if (b & 1) r ^= a;
    a = bpc__xt(a);
    b >>= 1;
  }
  return r;
}

static void bpc_aes_init(BpAes *c, const uint8_t *key, int klen)
{
  if (!bpc__sbox[0]) {
    uint8_t p = 1, q = 1;
    do {
      p = (uint8_t)(p ^ bpc__xt(p));
      q ^= (uint8_t)(q << 1);
      q ^= (uint8_t)(q << 2);
      q ^= (uint8_t)(q << 4);
      if (q & 0x80) q ^= 0x09;
      uint8_t x = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
      bpc__sbox[p] = x;
      bpc__inv[x] = p;
    } while (p != 1);
    bpc__inv[0x63] = 0;
    bpc__sbox[0] = 0x63;
  }
  int nk = klen / 4;
  c->rounds = nk + 6;
  memcpy(c->rk, key, (size_t)klen);
  uint8_t rc = 1;
  for (int i = nk; i < 4 * (c->rounds + 1); i++) {
    uint8_t t[4];
    memcpy(t, c->rk + (i - 1) * 4, 4);
    if (i % nk == 0) {
      uint8_t f = t[0];
      t[0] = (uint8_t)(bpc__sbox[t[1]] ^ rc);
      t[1] = bpc__sbox[t[2]];
      t[2] = bpc__sbox[t[3]];
      t[3] = bpc__sbox[f];
      rc = bpc__xt(rc);
    } else if (nk > 6 && i % nk == 4) for (int k = 0; k < 4; k++) t[k] = bpc__sbox[t[k]];
    for (int k = 0; k < 4; k++) c->rk[i * 4 + k] = c->rk[(i - nk) * 4 + k] ^ t[k];
  }
}
static void bpc__enc(const BpAes *c, uint8_t s[16])
{
  for (int k = 0; k < 16; k++) s[k] ^= c->rk[k];
  for (int r = 1; r <= c->rounds; r++) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++) t[i] = bpc__sbox[s[(i + (i & 3) * 4) & 15]];
    if (r < c->rounds) for (int i = 0; i < 16; i += 4) {
        uint8_t a = t[i], all = (uint8_t)(t[i] ^ t[i + 1] ^ t[i + 2] ^ t[i + 3]);
        uint8_t t1 = t[i + 1], t2 = t[i + 2], t3 = t[i + 3];
        t[i] = (uint8_t)(a ^ all ^ bpc__xt((uint8_t)(a ^ t1)));
        t[i + 1] = (uint8_t)(t1 ^ all ^ bpc__xt((uint8_t)(t1 ^ t2)));
        t[i + 2] = (uint8_t)(t2 ^ all ^ bpc__xt((uint8_t)(t2 ^ t3)));
        t[i + 3] = (uint8_t)(t3 ^ all ^ bpc__xt((uint8_t)(t3 ^ a)));
      }
    for (int k = 0; k < 16; k++) s[k] = t[k] ^ c->rk[r * 16 + k];
  }
}
static uint8_t bpc__m9[256], bpc__m11[256], bpc__m13[256], bpc__m14[256];
static void bpc__dec(const BpAes *c, uint8_t s[16])
{
  if (!bpc__m9[1]) for (int i = 0; i < 256; i++) {
      bpc__m9[i] = bpc__mul((uint8_t)i, 9);
      bpc__m11[i] = bpc__mul((uint8_t)i, 11);
      bpc__m13[i] = bpc__mul((uint8_t)i, 13);
      bpc__m14[i] = bpc__mul((uint8_t)i, 14);
    }
  for (int k = 0; k < 16; k++) s[k] ^= c->rk[c->rounds * 16 + k];
  for (int r = c->rounds - 1; r >= 0; r--) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++) t[(i + (i & 3) * 4) & 15] = bpc__inv[s[i]];
    for (int k = 0; k < 16; k++) t[k] ^= c->rk[r * 16 + k];
    if (r) for (int i = 0; i < 16; i += 4) {
        uint8_t a = t[i], b = t[i + 1], d = t[i + 2], e = t[i + 3];
        s[i] = (uint8_t)(bpc__m14[a] ^ bpc__m11[b] ^ bpc__m13[d] ^ bpc__m9[e]);
        s[i + 1] = (uint8_t)(bpc__m9[a] ^ bpc__m14[b] ^ bpc__m11[d] ^ bpc__m13[e]);
        s[i + 2] = (uint8_t)(bpc__m13[a] ^ bpc__m9[b] ^ bpc__m14[d] ^ bpc__m11[e]);
        s[i + 3] = (uint8_t)(bpc__m11[a] ^ bpc__m13[b] ^ bpc__m9[d] ^ bpc__m14[e]);
      } else memcpy(s, t, 16);
  }
}
/* whole blocks, no padding; in == out is allowed */
static void bpc_cbc_enc(const uint8_t *key, int klen, const uint8_t *iv, const uint8_t *in, uint8_t *out, size_t n)
{
  BpAes c;
  uint8_t x[16];
  bpc_aes_init(&c, key, klen);
  memcpy(x, iv, 16);
  for (size_t i = 0; i + 16 <= n; i += 16) {
    for (int k = 0; k < 16; k++) x[k] ^= in[i + (size_t)k];
    bpc__enc(&c, x);
    memcpy(out + i, x, 16);
  }
}
static void bpc_cbc_dec(const uint8_t *key, int klen, const uint8_t *iv, const uint8_t *in, uint8_t *out, size_t n)
{
  BpAes c;
  uint8_t prev[16], cur[16], s[16];
  bpc_aes_init(&c, key, klen);
  memcpy(prev, iv, 16);
  for (size_t i = 0; i + 16 <= n; i += 16) {
    memcpy(cur, in + i, 16);
    memcpy(s, cur, 16);
    bpc__dec(&c, s);
    for (int k = 0; k < 16; k++) out[i + (size_t)k] = s[k] ^ prev[k];
    memcpy(prev, cur, 16);
  }
}

/* ISO 32000-2 algorithm 2.B (revision 6); revision 5 is the plain SHA-256 */
static void bpc_pdf_hash(int rev, const uint8_t *pw, size_t pn, const uint8_t *salt, const uint8_t *u, size_t un, uint8_t out[32])
{
  uint8_t k[64], *buf = (uint8_t *)malloc(pn + 8 + 48);
  size_t kn = 32, n = 0;
  if (!buf) abort();
  memcpy(buf, pw, pn);
  n = pn;
  memcpy(buf + n, salt, 8);
  n += 8;
  if (un) {
    memcpy(buf + n, u, un);
    n += un;
  }
  bpc_sha256(buf, n, k);
  free(buf);
  if (rev >= 6) {
    size_t one = pn + 64 + un;
    uint8_t *k1 = (uint8_t *)malloc(one * 64);
    if (!k1) abort();
    for (int i = 0;; i++) {
      size_t len = pn + kn + un;
      memcpy(k1, pw, pn);
      memcpy(k1 + pn, k, kn);
      if (un) memcpy(k1 + pn + kn, u, un);
      for (int j = 1; j < 64; j++) memcpy(k1 + len * (size_t)j, k1, len);
      len *= 64;
      bpc_cbc_enc(k, 16, k + 16, k1, k1, len);
      int mod = 0;
      for (int j = 0; j < 16; j++) mod += k1[j];
      mod %= 3;
      uint8_t last = k1[len - 1];
      if (mod == 0) {
        bpc_sha256(k1, len, k);
        kn = 32;
      }
      else if (mod == 1) {
        bpc_sha512(k1, len, 384, k);
        kn = 48;
      }
      else {
        bpc_sha512(k1, len, 512, k);
        kn = 64;
      }
      if (i >= 63 && last <= i + 1 - 32) break; /* i + 1 rounds are done */
    }
    free(k1);
  }
  memcpy(out, k, 32);
}
#include "bpdf_core.h"

static const char *plain(const char *s) {
  return s;
}
const char *(*bp_tr)(const char *) = plain;
#define TR(s) bp_tr(s)

/* ================================================================== small helpers */

static int bp_fail(BpJob *j, const char *s)
{
  g_strlcpy(j->err, TR(s), sizeof j->err);
  return 0;
}
static int bp_step(BpJob *j, int i, int n) /* 0 = cancelled */
{
  j->progress = n > 0 ? (float)i / (float)n : 0;
  return j->cancel ? bp_fail(j, "Cancelled") : 1;
}
static void bp_note(BpJob *j, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void bp_note(BpJob *j, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  char *s = g_strdup_vprintf(fmt, ap), *old = j->note;
  va_end(ap);
  j->note = old ? g_strdup_printf("%s\n%s", old, s) : g_strdup(s);
  g_free(old);
  g_free(s);
}
static const char *P(const BpJob *j, const char *k) {
  const char *v = bp_job_get(j, k);
  return v ? v : "";
}
static double PN(const BpJob *j, const char *k) {
  return g_ascii_strtod(P(j, k), NULL);
}
static int PI_(const BpJob *j, const char *k) {
  return (int)floor(CLAMP(PN(j, k), -1e9, 1e9) + 0.5);
}
static gboolean PB(const BpJob *j, const char *k) {
  const char *v = P(j, k);
  return *v && strcmp(v, "0") && strcmp(v, "off") && strcmp(v, "false");
}
static gboolean PS(const BpJob *j, const char *k, const char *v) {
  return !strcmp(P(j, k), v);
}
static const BpFile *PF(const BpJob *j, const char *k)
{
  for (int i = 0; i < j->nkv; i++) if (!strcmp(j->keys[i], k) && j->pfile[i].data) return &j->pfile[i];
  return NULL;
}
static void PC(const BpJob *j, const char *k, double *rgb)
{
  const char *s = P(j, k);
  unsigned v = 0;
  if (*s == '#') s++;
  v = (unsigned)strtoul(s, NULL, 16);
  if (strlen(s) == 3) v = ((v >> 8 & 15) * 17) << 16 | ((v >> 4 & 15) * 17) << 8 | (v & 15) * 17;
  rgb[0] = (v >> 16 & 255) / 255.0;
  rgb[1] = (v >> 8 & 255) / 255.0;
  rgb[2] = (v & 255) / 255.0;
}
#define MM (72.0 / 25.4)

static const char *bp_basename(const char *p)
{
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
static char *bp_stem(const char *name)
{
  const char *b = bp_basename(name), *d = strrchr(b, '.');
  return d && d > b ? g_strndup(b, (gsize)(d - b)) : g_strdup(*b ? b : "document");
}
/* takes data (malloc) */
static void bp_out(BpJob *j, const char *name, guint8 *data, gsize size)
{
  j->out = g_realloc(j->out, sizeof(BpFile) * (gsize)(j->nout + 1));
  char *n = g_strdup(name);
  for (int k = 2, again = 1; again; k++) { /* two inputs with the same name must not overwrite each other */
    again = 0;
    for (int i = 0; i < j->nout; i++) if (!strcmp(j->out[i].name, n)) again = 1;
    if (again) {
      const char *d = strrchr(name, '.');
      if (!d) d = name + strlen(name);
      g_free(n);
      n = g_strdup_printf("%.*s (%d)%s", (int)(d - name), name, k, d);
    }
  }
  j->out[j->nout].name = n;
  j->out[j->nout].data = data;
  j->out[j->nout].size = size;
  j->nout++;
  if (j->sink) j->sink(j);
}
static void bp_out_suffix(BpJob *j, const char *suffix, guint8 *data, gsize size)
{
  char *s = bp_stem(j->nin ? j->in[0].name : "document"), *n = g_strdup_printf("%s%s", s, suffix);
  bp_out(j, n, data, size);
  g_free(s);
  g_free(n);
}
static void bp_out_text(BpJob *j, const char *suffix, GString *s)
{
  gsize n = s->len;
  bp_out_suffix(j, suffix, (guint8 *)g_string_free(s, FALSE), n);
}

/* "1-3, 5, 8-, last, odd, even, all": 0-based page numbers in the order given. Returns NULL and sets err on nonsense. */
static int *bp_range(BpJob *j, const char *s, int n, int *count)
{
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  const char *p = s;
  gboolean any = FALSE;
  for (;;) {
    while (*p && (strchr(" ,;\t\n", *p))) p++;
    if (!strncmp(p, "、", 3)) {
      p += 3;
      continue;
    }
    if (!*p) break;
    any = TRUE;
    int step = 1, lo, hi;
    if (!strncmp(p, "all", 3)) {
      p += 3;
      lo = 1;
      hi = n;
    }
    else if (!strncmp(p, "odd", 3)) {
      p += 3;
      lo = 1;
      hi = n;
      step = 2;
    }
    else if (!strncmp(p, "even", 4)) {
      p += 4;
      lo = 2;
      hi = n;
      step = 2;
    }
    else {
      gboolean l1 = !strncmp(p, "last", 4), dash;
      char *e;
      if (l1) {
        lo = n;
        p += 4;
      }
      else if (*p == '-') lo = 1;
      else {
        lo = (int)strtol(p, &e, 10);
        if (e == p) goto bad;
        p = e;
      }
      while (*p == ' ') p++;
      dash = *p == '-' || *p == '~';
      if (dash) {
        p++;
        while (*p == ' ') p++;
        if (!strncmp(p, "last", 4)) {
          hi = n;
          p += 4;
        }
        else if (*p >= '0' && *p <= '9') {
          hi = (int)strtol(p, &e, 10);
          p = e;
        }
        else hi = n;
      } else hi = lo;
      if (lo < 1 || hi < 1) goto bad;
      if (*p && !strchr(" ,;\t\n", *p) && strncmp(p, "、", 3)) goto bad;
      if (lo > n && hi > n) continue;
      lo = MIN(lo, n);
      hi = MIN(hi, n);
    }
    if (lo <= hi) for (int i = lo - 1; i < hi; i += step) g_array_append_val(a, i);
    else if (step == 1) for (int i = lo - 1; i >= hi - 1; i--) g_array_append_val(a, i);
  }
  if (!any) for (int i = 0; i < n; i++) g_array_append_val(a, i);
  *count = (int)a->len;
  if (!a->len) {
    g_array_free(a, TRUE);
    bp_fail(j, "The PDF has none of the pages you gave");
    return NULL;
  }
  return (int *)g_array_free(a, FALSE);
bad:
  g_array_free(a, TRUE);
  bp_fail(j, "Invalid page range (example: 1-3, 5, 8-)");
  return NULL;
}
static guint8 *bp_range_set(BpJob *j, const char *s, int n) /* one flag per page */
{
  int c, *r = bp_range(j, s, n, &c);
  if (!r) return NULL;
  guint8 *f = g_malloc0((gsize)n + 1);
  for (int i = 0; i < c; i++) f[r[i]] = 1;
  g_free(r);
  return f;
}

/* ================================================================== objects */

#define AR(pdf) ((pdf)->arena)
static PObj *bp_dict(CatsPdf *pdf) {
  return pdf__new(AR(pdf), PO_DICT);
}
static PObj *bp_arr(CatsPdf *pdf) {
  return pdf__new(AR(pdf), PO_ARR);
}
static PObj *bp_name(CatsPdf *pdf, const char *n) {
  return pdf__new_name(AR(pdf), n);
}
static PObj *bp_int(CatsPdf *pdf, gint64 v) {
  return pdf__new_int(AR(pdf), v);
}
static PObj *bp_real(CatsPdf *pdf, double v) {
  return pdf__new_real(AR(pdf), v);
}
static PObj *bp_bool(CatsPdf *pdf, gboolean v) {
  PObj *o = pdf__new(AR(pdf), PO_BOOL);
  o->v.b = v;
  return o;
}
static PObj *bp_ref(CatsPdf *pdf, guint num) {
  return pdf__new_ref(AR(pdf), num);
}
static PObj *bp_str(CatsPdf *pdf, const char *utf8) {
  return pdf__text_string(pdf, utf8);
}
static void bp_del(PObj *d, const char *k) {
  if (d && d->type == PO_DICT) g_hash_table_remove(d->v.d, k);
}
static PObj *bp_raw(PObj *d, const char *k) {
  return d && d->type == PO_DICT ? g_hash_table_lookup(d->v.d, k) : NULL;
}
/* the reference to an object, or the object itself when it is direct */
static PObj *bp_link(CatsPdf *pdf, PObj *o) {
  return o && o->num ? bp_ref(pdf, o->num) : o;
}

static PObj *bp_clone(CatsPdf *pdf, PObj *o) /* shallow; NULL gives an empty dictionary */
{
  PObj *c = bp_dict(pdf);
  pdf__unlock(pdf, o);
  if (o && o->type == PO_DICT) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, o->v.d);
    while (g_hash_table_iter_next(&it, &k, &v)) pdf__dset(c, k, v);
    c->has_stream = o->has_stream;
    c->sp = o->sp;
    c->slen = o->slen;
  }
  return c;
}
static void bp_stream_set(PObj *o, guint8 *data, gsize n) /* takes data */
{
  g_free(o->sown);
  o->sown = data;
  o->sp = data;
  o->slen = n;
  o->has_stream = TRUE;
}
static guint bp_stream_new(CatsPdf *pdf, PObj *dict, const char *data, gsize n)
{
  char *z = g_malloc(n + 1); /* the helper copies one byte more than n */
  if (n) memcpy(z, data, n);
  z[n] = 0;
  pdf__new_stream(pdf, dict ? dict : (dict = bp_dict(pdf)), z, n, TRUE);
  g_free(z);
  return pdf__add_obj(pdf, dict);
}

/* ================================================================== encrypted files */

typedef struct {
  guint8 key[32];
  int klen, V, R;
  int stm, str;
  gboolean meta;
} BpKey; /* stm / str: 0 none, 1 RC4, 2 AES-128, 3 AES-256 */
static const guint8 bp_pad[32] = {0x28,0xBF,0x4E,0x5E,0x4E,0x75,0x8A,0x41,0x64,0x00,0x4E,0x56,0xFF,0xFA,0x01,0x08,0x2E,0x2E,0x00,0xB6,0xD0,0x68,0x3E,0x80,0x2F,0x0C,0xA9,0xFE,0x64,0x53,0x69,0x7A};

static gboolean bp_key_user(const guint8 *pw32, const guint8 *O, const guint8 *U, gint32 Pm, const PObj *id, BpKey *k)
{
  guint8 buf[32 + 32 + 4 + 4 + 256], h[16], t[32], x[32];
  gsize n = 0, idn = id ? MIN(id->v.s.n, (gsize)200) : 0;
  memcpy(buf, pw32, 32);
  memcpy(buf + 32, O, 32);
  n = 64;
  for (int i = 0; i < 4; i++) buf[n++] = (guint8)((guint32)Pm >> (8 * i));
  if (idn) {
    memcpy(buf + n, id->v.s.p, idn);
    n += idn;
  }
  if (k->R >= 4 && !k->meta) {
    memset(buf + n, 255, 4);
    n += 4;
  }
  bpc_md5(buf, n, h);
  if (k->R >= 3) for (int i = 0; i < 50; i++) bpc_md5(h, (gsize)k->klen, h);
  memcpy(k->key, h, 16);
  if (k->R == 2) {
    bpc_rc4(k->key, (gsize)k->klen, bp_pad, t, 32);
    return !memcmp(t, U, 32);
  }
  memcpy(buf, bp_pad, 32);
  if (idn) memcpy(buf + 32, id->v.s.p, idn);
  bpc_md5(buf, 32 + idn, t);
  for (int i = 0; i < 20; i++) {
    for (int b = 0; b < k->klen; b++) x[b] = k->key[b] ^ (guint8)i;
    bpc_rc4(x, (gsize)k->klen, t, t, 16);
  }
  return !memcmp(t, U, 16);
}

static int bp_cf_method(CatsPdf *pdf, PObj *enc, const char *which)
{
  const char *n = pdf__dname(pdf, enc, which);
  if (!n || !strcmp(n, "Identity")) return 0;
  const char *m = pdf__dname(pdf, pdf__dget(pdf, pdf__dget(pdf, enc, "CF"), n), "CFM");
  return !m || !strcmp(m, "None") ? 0 : !strcmp(m, "V2") ? 1 : !strcmp(m, "AESV2") ? 2 : 3;
}

/* 1 = key found, 0 = wrong password, -1 = a security handler this program does not know */
static int bp_key_make(CatsPdf *pdf, PObj *enc, const char *password, BpKey *k)
{
  memset(k, 0, sizeof *k);
  const char *flt = pdf__dname(pdf, enc, "Filter");
  PObj *O = pdf__dget(pdf, enc, "O"), *U = pdf__dget(pdf, enc, "U"), *em = pdf__dget(pdf, enc, "EncryptMetadata");
  if ((flt && strcmp(flt, "Standard")) || !O || !U || O->type != PO_STR || U->type != PO_STR) return -1;
  k->V = (int)pdf__dnum(pdf, enc, "V", 0);
  k->R = (int)pdf__dnum(pdf, enc, "R", 0);
  k->meta = !(em && em->type == PO_BOOL && !em->v.b);
  gsize pn = strlen(password);
  if (k->V == 5) {
    PObj *OE = pdf__dget(pdf, enc, "OE"), *UE = pdf__dget(pdf, enc, "UE");
    if (O->v.s.n < 48 || U->v.s.n < 48 || !OE || !UE || OE->type != PO_STR || UE->type != PO_STR || OE->v.s.n < 32 || UE->v.s.n < 32) return -1;
    const guint8 *pw = (const guint8 *)password, *o = O->v.s.p, *u = U->v.s.p;
    guint8 h[32], iv[16] = {0};
    if (pn > 127) pn = 127;
    k->klen = 32;
    k->stm = bp_cf_method(pdf, enc, "StmF");
    k->str = bp_cf_method(pdf, enc, "StrF");
    bpc_pdf_hash(k->R, pw, pn, u + 32, NULL, 0, h);
    if (!memcmp(h, u, 32)) {
      bpc_pdf_hash(k->R, pw, pn, u + 40, NULL, 0, h);
      bpc_cbc_dec(h, 32, iv, UE->v.s.p, k->key, 32);
      return 1;
    }
    bpc_pdf_hash(k->R, pw, pn, o + 32, u, 48, h);
    if (!memcmp(h, o, 32)) {
      bpc_pdf_hash(k->R, pw, pn, o + 40, u, 48, h);
      bpc_cbc_dec(h, 32, iv, OE->v.s.p, k->key, 32);
      return 1;
    }
    return 0;
  }
  if (k->V < 1 || k->V > 4 || O->v.s.n < 32 || U->v.s.n < 32) return -1;
  k->klen = k->V == 1 ? 5 : (int)pdf__dnum(pdf, enc, "Length", 40) / 8;
  if (k->V == 4) {
    k->klen = 16;
    k->stm = bp_cf_method(pdf, enc, "StmF");
    k->str = bp_cf_method(pdf, enc, "StrF");
  }
  else k->stm = k->str = 1;
  k->klen = CLAMP(k->klen, 5, 16);
  gint32 Pm = (gint32)(gint64)pdf__dnum(pdf, enc, "P", 0);
  PObj *id = pdf__aget(pdf, pdf__dget(pdf, pdf->trailer, "ID"), 0);
  if (id && id->type != PO_STR) id = NULL;
  /* these revisions use a single byte encoding for passwords */
  char *l1 = g_convert(password, -1, "ISO-8859-1", "UTF-8", NULL, NULL, NULL);
  guint8 pw[32], h[16], t[32], x[16];
  const char *pp = l1 ? l1 : password;
  pn = MIN(strlen(pp), (gsize)32);
  memcpy(pw, pp, pn);
  memcpy(pw + pn, bp_pad, 32 - pn);
  g_free(l1);
  if (bp_key_user(pw, O->v.s.p, U->v.s.p, Pm, id, k)) return 1;
  bpc_md5(pw, 32, h);
  if (k->R >= 3) for (int i = 0; i < 50; i++) bpc_md5(h, 16, h);
  memcpy(t, O->v.s.p, 32);
  if (k->R == 2) bpc_rc4(h, (gsize)k->klen, t, t, 32);
  else for (int i = 19; i >= 0; i--) {
      for (int b = 0; b < k->klen; b++) x[b] = h[b] ^ (guint8)i;
      bpc_rc4(x, (gsize)k->klen, t, t, 32);
    }
  return bp_key_user(t, O->v.s.p, U->v.s.p, Pm, id, k);
}

static guint8 *bp_decrypt(const BpKey *k, int method, guint num, guint gen, const guint8 *in, gsize n, gsize *outn)
{
  guint8 kb[32 + 9], h[32];
  const guint8 *key = k->key;
  int kl = k->klen;
  guint8 *out = g_malloc(n + 1);
  *outn = n;
  if (method != 3) {
    int m = kl;
    memcpy(kb, k->key, (gsize)kl);
    kb[m++] = (guint8)num;
    kb[m++] = (guint8)(num >> 8);
    kb[m++] = (guint8)(num >> 16);
    kb[m++] = (guint8)gen;
    kb[m++] = (guint8)(gen >> 8);
    if (method == 2) {
      memcpy(kb + m, "sAlT", 4);
      m += 4;
    }
    bpc_md5(kb, (gsize)m, h);
    key = h;
    kl = MIN(kl + 5, 16);
  }
  if (method == 1) {
    bpc_rc4(key, (gsize)kl, in, out, n);
    out[n] = 0;
    return out;
  }
  if (n < 32) {
    *outn = 0;
    out[0] = 0;
    return out;
  }
  gsize c = (n - 16) & ~(gsize)15;
  bpc_cbc_dec(key, method == 3 ? 32 : 16, in, in + 16, out, c);
  int pad = out[c - 1];
  *outn = pad >= 1 && pad <= 16 ? c - (gsize)pad : c;
  out[*outn] = 0;
  return out;
}
static void bp_decrypt_strings(const BpKey *k, PObj *o, guint num, guint gen, int depth)
{
  if (!o || depth > 60) return;
  if (o->type == PO_STR && k->str) {
    gsize n;
    guint8 *d = bp_decrypt(k, k->str, num, gen, o->v.s.p, o->v.s.n, &n);
    g_free(o->v.s.p);
    o->v.s.p = d;
    o->v.s.n = n;
  } else if (o->type == PO_ARR) {
    for (guint i = 0; i < o->v.a->len; i++) bp_decrypt_strings(k, g_ptr_array_index(o->v.a, i), num, gen, depth + 1);
  } else if (o->type == PO_DICT) {
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, o->v.d);
    while (g_hash_table_iter_next(&it, NULL, &v)) bp_decrypt_strings(k, v, num, gen, depth + 1);
  }
}
/* Objects are decrypted when they are used: a large file opens as fast as an unprotected one. */
static void bp_crypt_load(CatsPdf *pdf, PObj *o, guint num)
{
  const BpKey *k = pdf->crypt;
  PObj *ty = bp_raw(o, "Type");
  if (o->has_stream && pdf__is_name(ty, "XRef")) return;
  bp_decrypt_strings(k, o, num, pdf->x[num].b, 0);
  if (!o->has_stream || !k->stm || (!k->meta && pdf__is_name(ty, "Metadata"))) return;
  PObj *f = bp_raw(o, "Filter");
  if (f && f->type == PO_ARR && f->v.a->len) f = g_ptr_array_index(f->v.a, 0);
  if (!pdf__is_name(f, "Crypt")) o->locked = TRUE; /* else: the identity crypt filter */
}
static void bp_crypt_stream(CatsPdf *pdf, PObj *o)
{
  const BpKey *k = pdf->crypt;
  gsize m;
  guint8 *d = bp_decrypt(k, k->stm, o->num, pdf->x[o->num].b, o->sp, o->slen, &m);
  bp_stream_set(o, d, m);
}
static void bp_crypt_start(CatsPdf *pdf, const BpKey *k, PObj *enc)
{
  pdf->crypt = g_memdup2(k, sizeof *k);
  pdf->on_load = bp_crypt_load;
  pdf->on_stream = bp_crypt_stream;
  for (guint n = 1; n < pdf->nx; n++) { /* what was read to get here */
    PObj *o = pdf->x[n].type == 1 ? pdf->cache[n] : NULL;
    if (o && o != enc) bp_crypt_load(pdf, o, n);
  }
}
static void bp_decrypt_all(CatsPdf *pdf) /* the tools look at the bytes of all streams themselves */
{
  for (guint n = 1; pdf->crypt && n < pdf->nx; n++) pdf__unlock(pdf, pdf__get(pdf, n));
}

/* ================================================================== opening */

typedef enum { BP_OK, BP_BAD, BP_NEED_PASSWORD, BP_UNSUPPORTED } BpStatus;

static PObj *bp_inherited(CatsPdf *pdf, PObj *d, const char *key)
{
  for (int i = 0; d && i < 64; i++) {
    PObj *v = bp_raw(d, key);
    if (v && v->type != PO_NULL) return v;
    d = pdf__dget(pdf, d, "Parent");
  }
  return NULL;
}
static void bp_pages_own(CatsPdf *pdf) /* write inherited attributes into the pages */
{
  static const char *const keys[] = {"Resources", "MediaBox", "CropBox", "Rotate"};
  for (guint i = 0; i < pdf->pages->len; i++) {
    PPage *p = &g_array_index(pdf->pages, PPage, i);
    for (int k = 0; k < 4; k++) if (!bp_raw(p->dict, keys[k])) {
        PObj *v = bp_inherited(pdf, p->dict, keys[k]);
        if (v) pdf__dset(p->dict, keys[k], v);
      }
    if (!bp_raw(p->dict, "MediaBox")) pdf__dset(p->dict, "MediaBox", pdf__new_nums(AR(pdf), p->box, 4));
  }
}

/* cats_pdf_open() with a decryption step between the cross references and the page tree.
 * own: data is from malloc, has a 0 behind it and belongs to the result (not when this fails) */
static CatsPdf *bp_open_lazy(const guint8 *data, gsize size, gboolean own, const char *password, BpStatus *st, gboolean *was_encrypted)
{
  *st = BP_BAD;
  if (was_encrypted) *was_encrypted = FALSE;
  if (!cats_pdf_detect(data, size) || size > CATS_PDF__MAX_FILE) return NULL;
  CatsPdf *pdf = g_new0(CatsPdf, 1);
  if (own) pdf->data = (guint8 *)data;
  else {
    pdf->data = g_malloc(size + 1);
    memcpy(pdf->data, data, size);
    pdf->data[size] = 0;
  }
  pdf->size = size;
  for (gsize i = 0; i + 5 <= MIN(size, (gsize)1029); i++) if (!memcmp(data + i, "%PDF-", 5)) {
      pdf->base = i;
      break;
    }
  pdf->arena = pdf__arena_new();
  pdf->pages = g_array_new(FALSE, TRUE, sizeof(PPage));
  pdf->objstms = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pdf__objstm_free);
  pdf->dirty = g_hash_table_new(g_direct_hash, g_direct_equal);
  pdf__grow(pdf, 64);
  gsize sx = (gsize)-1, tail = size > 4096 ? size - 4096 : 0;
  for (gsize p = size; p > tail + 9;) {
    p--;
    if (data[p] == 's' && p + 9 <= size && !memcmp(data + p, "startxref", 9)) {
      PLex L = {data, size, p + 9, pdf->arena, FALSE};
      PObj *o = pdf__lex_obj(&L, 0);
      if (o && o->type == PO_INT && o->v.i >= 0) sx = (gsize)o->v.i;
      break;
    }
  }
  gboolean ok = sx != (gsize)-1 && pdf__read_xrefs(pdf, sx);
  for (int pass = 0; pass < 2; pass++) {
    if (pass || !ok) {
      pdf->on_load = NULL;
      g_free(pdf->crypt);
      pdf->crypt = NULL;
      pdf__rebuild(pdf);
    }
    PObj *enc = pdf->trailer ? pdf__dget(pdf, pdf->trailer, "Encrypt") : NULL;
    if (enc && enc->type == PO_DICT) {
      BpKey k;
      if (was_encrypted) *was_encrypted = TRUE;
      int r = bp_key_make(pdf, enc, password ? password : "", &k);
      if (r <= 0) {
        *st = r ? BP_UNSUPPORTED : BP_NEED_PASSWORD;
        if (own) pdf->data = NULL;
    cats_pdf_free(pdf);
        return NULL;
      }
      bp_crypt_start(pdf, &k, enc);
    }
    pdf->root = pdf->trailer ? pdf__dget(pdf, pdf->trailer, "Root") : NULL;
    if (pdf->root && pdf->root->type == PO_DICT) pdf__load_pages(pdf);
    if (pdf->pages->len || pdf->rebuilt) break;
  }
  if (!pdf->root || pdf->root->type != PO_DICT || !pdf->pages->len) {
    if (own) pdf->data = NULL;
    cats_pdf_free(pdf);
    return NULL;
  }
  for (guint i = pdf->nx; i > 0; i--) if (pdf->x[i - 1].type != 255 && pdf->x[i - 1].type != 0) {
      pdf->nx_orig = i;
      break;
    }
  PObj *sz = pdf__dget(pdf, pdf->trailer, "Size");
  if (sz && sz->type == PO_INT && sz->v.i > (gint64)pdf->nx_orig && sz->v.i < CATS_PDF__MAX_OBJECTS) pdf->nx_orig = (guint)sz->v.i;
  pdf__grow(pdf, pdf->nx_orig + 1);
  pdf->nx_orig = MAX(pdf->nx_orig, 1u);
  pdf->next = pdf->nx_orig;
  pdf->fonts = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pdf__free_font);
  pdf->cspaces = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pdf__free_cs);
  pdf->fns = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pdf__free_fn);
  pdf->pats = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, pdf__free_pat);
  bp_pages_own(pdf);
  *st = BP_OK;
  return pdf;
}
static CatsPdf *bp_open(const guint8 *data, gsize size, const char *password, BpStatus *st, gboolean *was_encrypted)
{
  CatsPdf *pdf = bp_open_lazy(data, size, FALSE, password, st, was_encrypted);
  if (pdf) bp_decrypt_all(pdf);
  return pdf;
}
static const char *bp_status_text(BpStatus st)
{
  switch (st) {
  case BP_NEED_PASSWORD:
    return TR("This PDF needs a password, or the password is wrong");
  case BP_UNSUPPORTED:
    return TR("This kind of encryption is not supported");
  default:
    return TR("This file could not be read as a PDF");
  }
}
static CatsPdf *bp_load(BpJob *j, int i)
{
  BpStatus st;
  if (i >= j->nin) {
    bp_fail(j, "Not enough files");
    return NULL;
  }
  CatsPdf *pdf = bp_open(j->in[i].data, j->in[i].size, P(j, "password"), &st, NULL);
  if (!pdf) {
    j->need_password = st == BP_NEED_PASSWORD;
    snprintf(j->err, sizeof j->err, "%s: %s", bp_basename(j->in[i].name), bp_status_text(st));
  }
  return pdf;
}
static CatsPdf *bp_empty(void)
{
  static const char doc[] = "%PDF-1.7\n1 0 obj\n<</Type/Catalog/Pages 2 0 R>>\nendobj\n2 0 obj\n<</Type/Pages/Kids[3 0 R]/Count 1>>\nendobj\n"
                            "3 0 obj\n<</Type/Page/Parent 2 0 R/MediaBox[0 0 10 10]>>\nendobj\ntrailer\n<</Root 1 0 R/Size 4>>\n";
  BpStatus st;
  CatsPdf *pdf = bp_open((const guint8 *)doc, sizeof doc - 1, NULL, &st, NULL);
  if (!pdf) abort();
  g_array_set_size(pdf->pages, 0);
  return pdf;
}

/* ================================================================== writing */

typedef struct {
  CatsPdf *pdf;
  int page;
} BpRef;
typedef struct {
  int level;
  char *title;
  int page;
  char *uri;
} BpMark;            /* page: 0-based, -1 = none */
typedef struct {
  CatsPdf *pdf;
  guint num;
  int out;
} BpAlias;                       /* a replaced page: links to it go to output page `out` */
typedef struct {
  const char *user, *owner;
  int perms;
} BpEnc;
typedef struct {
  GArray *marks;              /* of BpMark; NULL: the bookmarks of the sources */
  const char **titles;        /* per source document: wrap its bookmarks below this title */
  GArray *alias;
  const BpEnc *enc;
  gboolean strip;             /* no document information and no metadata */
  gboolean no_forms;
} BpWOpt;

typedef struct {
  CatsPdf *pdf;
  GHashTable *map, *pages;
} BpWSrc;
typedef struct {
  int src;
  guint num, out;
} BpWItem;
typedef struct {
  GByteArray *b;
  gboolean stream;
} BpWObj;
typedef struct {
  GArray *objs;                                /* BpWObj, index = number - 1 */
  BpWSrc *src;
  int nsrc;
  GArray *queue;
  GHashTable *same;                            /* contents of streams already written -> number + 1 */
  gboolean enc;
  guint8 key[32], iv[16];
  guint64 ivn;
  guint cur;
} BpW;

static guint w_new(BpW *w) {
  BpWObj o = {NULL, FALSE};
  g_array_append_val(w->objs, o);
  return w->objs->len;
}
static void w_next_iv(BpW *w, guint8 iv[16]) /* a fresh, unpredictable IV per string or stream */
{
  guint8 c[16] = {0};
  static const guint8 zero[16];
  w->ivn++;
  for (int i = 0; i < 8; i++) c[i] = (guint8)(w->ivn >> (8 * i));
  bpc_cbc_enc(w->iv, 16, zero, c, iv, 16);
}
static GByteArray *w_encrypt(BpW *w, const guint8 *p, gsize n)
{
  guint pad = 16 - (guint)(n & 15);
  GByteArray *o = g_byte_array_sized_new((guint)(n + pad + 16));
  g_byte_array_set_size(o, (guint)(n + pad + 16));
  w_next_iv(w, o->data);
  if (n) memcpy(o->data + 16, p, n);
  memset(o->data + 16 + n, (int)pad, pad);
  bpc_cbc_enc(w->key, 32, o->data, o->data + 16, o->data + 16, n + pad);
  return o;
}
static gboolean bp_has_ref(const PObj *o, int depth)
{
  if (o->type == PO_REF) return TRUE;
  if (depth > 20) return TRUE;
  if (o->type == PO_ARR) {
    for (guint i = 0; i < o->v.a->len; i++) if (bp_has_ref(g_ptr_array_index(o->v.a, i), depth + 1)) return TRUE;
  }
  else if (o->type == PO_DICT) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, o->v.d);
    while (g_hash_table_iter_next(&it, &k, &v)) if (strcmp(k, "Length") && bp_has_ref(v, depth + 1)) return TRUE;
  }
  return FALSE;
}
static guint w_page_num(BpW *w, int s, guint num) {
  return GPOINTER_TO_UINT(g_hash_table_lookup(w->src[s].pages, GUINT_TO_POINTER(num)));
}
static guint w_ref(BpW *w, int s, guint num) /* 0 = write null */
{
  CatsPdf *pdf = w->src[s].pdf;
  gpointer hit;
  for (int i = 0; i < 32; i++) { /* a reference to a reference */
    if ((hit = g_hash_table_lookup(w->src[s].map, GUINT_TO_POINTER(num)))) return GPOINTER_TO_UINT(hit);
    PObj *o = pdf__get(pdf, num);
    if (!o) return 0;
    if (o->type == PO_REF) {
      num = o->v.ref.num;
      continue;
    }
    if (o->type == PO_NULL) return 0;
    if (o->type == PO_DICT) {
      guint pg = w_page_num(w, s, num);
      PObj *t = bp_raw(o, "Type");
      if (pg) return pg;
      if (!o->has_stream && (pdf__is_name(t, "Page") || pdf__is_name(t, "Pages") || pdf__is_name(t, "Catalog"))) return 0; /* a page that is left out */
      if (o->has_stream && o->slen > 256 && !bp_has_ref(o, 0)) { /* the same font or image in several files is written once */
        guint8 h[32];
        GByteArray *b = g_byte_array_new();
        gsize len = o->slen;
        bp_del(o, "Length");
        /* the order of keys follows the hash table, so equal dictionaries of different files may differ: that only costs size */
        pdf__wobj(b, o, 0);
        g_byte_array_append(b, o->sp, (guint)len);
        bpc_sha256(b->data, b->len, h);
        g_byte_array_free(b, TRUE);
        char key[65];
        for (int k = 0; k < 32; k++) snprintf(key + k * 2, 3, "%02x", h[k]);
        guint n = GPOINTER_TO_UINT(g_hash_table_lookup(w->same, key));
        if (n) {
          g_hash_table_insert(w->src[s].map, GUINT_TO_POINTER(num), GUINT_TO_POINTER(n));
          return n;
        }
        n = w_new(w);
        g_hash_table_insert(w->same, g_strdup(key), GUINT_TO_POINTER(n));
        g_hash_table_insert(w->src[s].map, GUINT_TO_POINTER(num), GUINT_TO_POINTER(n));
        BpWItem q = {s, num, n};
        g_array_append_val(w->queue, q);
        return n;
      }
    }
    BpWItem q = {s, num, w_new(w)};
    g_hash_table_insert(w->src[s].map, GUINT_TO_POINTER(num), GUINT_TO_POINTER(q.out));
    g_array_append_val(w->queue, q);
    return q.out;
  }
  return 0;
}
static void w_obj(BpW *w, int s, GByteArray *b, PObj *o, int depth)
{
  if (!o || depth > 80) {
    pdf__wf(b, "null");
    return;
  }
  switch (o->type) {
  case PO_REF: {
    guint n = w_ref(w, s, o->v.ref.num);
    if (n) pdf__wf(b, "%u 0 R", n);
    else pdf__wf(b, "null");
    break;
  }
  case PO_STR:
    if (w->enc) {
      GByteArray *e = w_encrypt(w, o->v.s.p, o->v.s.n);
      pdf__wf(b, "<");
      for (guint i = 0; i < e->len; i++) pdf__wf(b, "%02X", e->data[i]);
      pdf__wf(b, ">");
      g_byte_array_free(e, TRUE);
    } else pdf__wobj(b, o, depth);
    break;
  case PO_ARR:
    pdf__wf(b, "[");
    for (guint i = 0; i < o->v.a->len; i++) {
      if (i) pdf__wf(b, " ");
      w_obj(w, s, b, g_ptr_array_index(o->v.a, i), depth + 1);
    }
    pdf__wf(b, "]");
    break;
  case PO_DICT: {
    GHashTableIter it;
    gpointer k, v;
    pdf__wf(b, "<<");
    g_hash_table_iter_init(&it, o->v.d);
    while (g_hash_table_iter_next(&it, &k, &v)) {
      PObj key = {0}, *val = v;
      if (o->has_stream && !strcmp(k, "Length")) continue;
      if (val->type == PO_NULL) continue;
      key.type = PO_NAME;
      key.v.name = k;
      pdf__wobj(b, &key, 0);
      pdf__wf(b, " ");
      w_obj(w, s, b, val, depth + 1);
    }
    pdf__wf(b, ">>");
    break;
  }
  default:
    pdf__wobj(b, o, depth);
  }
}
static void w_put(BpW *w, guint num, GByteArray *b, gboolean stream)
{
  BpWObj *o = &g_array_index(w->objs, BpWObj, num - 1);
  if (o->b) g_byte_array_free(o->b, TRUE);
  o->b = b;
  o->stream = stream;
}
static void w_putf(BpW *w, guint num, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
static void w_putf(BpW *w, guint num, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  char *s = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  GByteArray *b = g_byte_array_new();
  g_byte_array_append(b, (guint8 *)s, (guint)strlen(s));
  g_free(s);
  w_put(w, num, b, FALSE);
}
static void w_source_object(BpW *w, int s, PObj *o, guint num)
{
  GByteArray *b = g_byte_array_new();
  if (o->type == PO_DICT && o->has_stream) {
    const guint8 *p = o->sp;
    gsize n = o->slen;
    guint8 *z = NULL;
    if (!bp_raw(o, "Filter") && !bp_raw(o, "F") && n > 64 && !pdf__is_name(bp_raw(o, "Type"), "Metadata")) {
      gsize zn;
      z = pdf__deflate(p, n, &zn);
      if (zn < n) {
        pdf__dset(o, "Filter", bp_name(w->src[s].pdf, "FlateDecode"));
        bp_del(o, "DecodeParms");
        bp_stream_set(o, z, zn);
        p = z;
        n = zn;
        z = NULL;
      }
      g_free(z);
    }
    w_obj(w, s, b, o, 0);
    GByteArray *e = w->enc ? w_encrypt(w, p, n) : NULL;
    if (e) {
      p = e->data;
      n = e->len;
    }
    b->len -= 2; /* reopen the dictionary */
    pdf__wf(b, "/Length %" G_GSIZE_FORMAT ">>\nstream\n", n);
    if (n) g_byte_array_append(b, p, (guint)n);
    pdf__wf(b, "\nendstream");
    if (e) g_byte_array_free(e, TRUE);
    w_put(w, num, b, TRUE);
  } else {
    w_obj(w, s, b, o, 0);
    w_put(w, num, b, FALSE);
  }
}
static void w_drain(BpW *w)
{
  for (guint i = 0; i < w->queue->len; i++) {
    BpWItem q = g_array_index(w->queue, BpWItem, i);
    PObj *o = pdf__get(w->src[q.src].pdf, q.num);
    if (o) w_source_object(w, q.src, o, q.out);
    else w_putf(w, q.out, "null");
  }
  g_array_set_size(w->queue, 0);
}
static char *bp_pdfstr(const char *utf8) /* "(...)" or "<...>" */
{
  GPtrArray *ar = pdf__arena_new();
  CatsPdf fake;
  memset(&fake, 0, sizeof fake);
  fake.arena = ar;
  GByteArray *b = g_byte_array_new();
  pdf__wobj(b, pdf__text_string(&fake, utf8), 0);
  g_ptr_array_free(ar, TRUE);
  guint8 z = 0;
  g_byte_array_append(b, &z, 1);
  return (char *)g_byte_array_free(b, FALSE);
}

/* ---- bookmarks */
static PObj *bp_nametree(CatsPdf *pdf, PObj *node, const PObj *key, int depth)
{
  if (!node || depth > 30) return NULL;
  PObj *nm = pdf__dget(pdf, node, "Names"), *kids = pdf__dget(pdf, node, "Kids");
  for (guint i = 0; i + 1 < pdf__alen(nm); i += 2) {
    PObj *k = pdf__aget(pdf, nm, i);
    if (k && k->type == PO_STR && k->v.s.n == key->v.s.n && !memcmp(k->v.s.p, key->v.s.p, k->v.s.n)) return pdf__aget(pdf, nm, i + 1);
  }
  for (guint i = 0; i < pdf__alen(kids); i++) {
    PObj *kid = pdf__aget(pdf, kids, i), *lim = pdf__dget(pdf, kid, "Limits"), *lo = pdf__aget(pdf, lim, 0), *hi = pdf__aget(pdf, lim, 1);
    if (lo && hi && lo->type == PO_STR && hi->type == PO_STR) {
      int a = memcmp(key->v.s.p, lo->v.s.p, MIN(key->v.s.n, lo->v.s.n)), b = memcmp(key->v.s.p, hi->v.s.p, MIN(key->v.s.n, hi->v.s.n));
      if (a < 0 || b > 0) continue;
    }
    PObj *r = bp_nametree(pdf, kid, key, depth + 1);
    if (r) return r;
  }
  return NULL;
}
static PObj *bp_dest(CatsPdf *pdf, PObj *d) /* a destination of any kind -> its explicit array, or NULL */
{
  d = pdf__res(pdf, d);
  for (int i = 0; d && i < 4; i++) {
    if (d->type == PO_ARR) return d;
    if (d->type == PO_DICT) d = pdf__dget(pdf, d, "D");
    else if (d->type == PO_NAME) d = pdf__dget(pdf, pdf__dget(pdf, pdf->root, "Dests"), d->v.name);
    else if (d->type == PO_STR) d = bp_nametree(pdf, pdf__dget(pdf, pdf__dget(pdf, pdf->root, "Names"), "Dests"), d, 0);
    else return NULL;
  }
  return NULL;
}
static guint bp_dest_page(CatsPdf *pdf, PObj *d) /* the page's object number, 0 = none */
{
  PObj *a = bp_dest(pdf, d);
  if (!a || !a->v.a->len) return 0;
  PObj *p = g_ptr_array_index(a->v.a, 0);
  if (p->type == PO_REF) return p->v.ref.num;
  if (p->type == PO_INT) {
    PPage *pg = pdf__page(pdf, (int)p->v.i);
    return pg ? pg->num : 0;
  }
  return 0;
}
static void bp_marks_read(CatsPdf *pdf, PObj *it, int level, GArray *out) /* page = object number of the page */
{
  for (int guard = 0; it && it->type == PO_DICT && guard < 20000 && level < 30 && out->len < 50000; guard++) {
    BpMark m = {level, pdf__str_utf8(pdf__dget(pdf, it, "Title")), 0, NULL};
    PObj *a = pdf__dget(pdf, it, "A"), *d = bp_raw(it, "Dest");
    if (!d && a && pdf__is_name(pdf__dget(pdf, a, "S"), "GoTo")) d = bp_raw(a, "D");
    if (d) m.page = (int)bp_dest_page(pdf, d);
    if (a && pdf__is_name(pdf__dget(pdf, a, "S"), "URI")) m.uri = pdf__str_utf8(pdf__dget(pdf, a, "URI"));
    if (!m.title) m.title = g_strdup("");
    g_array_append_val(out, m);
    PObj *f = pdf__dget(pdf, it, "First");
    if (f) bp_marks_read(pdf, f, level + 1, out);
    it = pdf__dget(pdf, it, "Next");
  }
}
static GArray *bp_marks_new(void) {
  return g_array_new(FALSE, FALSE, sizeof(BpMark));
}
static void bp_marks_free(GArray *a)
{
  if (!a) return;
  for (guint i = 0; i < a->len; i++) {
    g_free(g_array_index(a, BpMark, i).title);
    g_free(g_array_index(a, BpMark, i).uri);
  }
  g_array_free(a, TRUE);
}
/* the bookmarks of a document with 0-based page numbers */
static GArray *bp_marks_of(CatsPdf *pdf)
{
  GArray *a = bp_marks_new();
  bp_marks_read(pdf, pdf__dget(pdf, pdf__dget(pdf, pdf->root, "Outlines"), "First"), 0, a);
  for (guint i = 0; i < a->len; i++) {
    BpMark *m = &g_array_index(a, BpMark, i);
    int f = -1;
    for (guint p = 0; m->page && p < pdf->pages->len; p++) if ((int)g_array_index(pdf->pages, PPage, p).num == m->page) {
        f = (int)p;
        break;
      }
    m->page = f;
  }
  return a;
}
static guint w_marks(BpW *w, GArray *a, const guint *pnum, int np)
{
  int n = (int)a->len;
  if (!n) return 0;
  guint root = w_new(w), *num = g_new0(guint, n);
  int *par = g_new0(int, n), *lev = g_new0(int, n);
  for (int i = 0; i < n; i++) { /* a level may only be one deeper than the line before */
    int l = g_array_index(a, BpMark, i).level;
    lev[i] = i ? MIN(l, lev[i - 1] + 1) : 0;
    num[i] = w_new(w);
    par[i] = -1;
    for (int k = i - 1; k >= 0 && lev[i]; k--) if (lev[k] == lev[i] - 1) {
        par[i] = k;
        break;
      }
  }
  for (int i = -1; i < n; i++) {
    int first = -1, last = -1, cnt = 0, next = -1, prev = -1;
    int me = i < 0 ? -1 : lev[i];
    for (int k = i + 1; k < n && (i < 0 || lev[k] > me); k++) if (lev[k] == me + 1) {
        if (first < 0) first = k;
        last = k;
        cnt++;
      }
    if (i >= 0) {
      for (int k = i + 1; k < n && lev[k] >= me; k++) if (lev[k] == me) {
          next = k;
          break;
        }
      for (int k = i - 1; k >= 0 && lev[k] >= me; k--) if (lev[k] == me) {
          prev = k;
          break;
        }
    }
    GString *s = g_string_new("<<");
    if (i < 0) g_string_append(s, "/Type/Outlines");
    else {
      BpMark *m = &g_array_index(a, BpMark, i);
      char *t = bp_pdfstr(m->title);
      g_string_append_printf(s, "/Title %s/Parent %u 0 R", t, par[i] < 0 ? root : num[par[i]]);
      g_free(t);
      if (next >= 0) g_string_append_printf(s, "/Next %u 0 R", num[next]);
      if (prev >= 0) g_string_append_printf(s, "/Prev %u 0 R", num[prev]);
      if (m->page >= 0 && m->page < np) g_string_append_printf(s, "/Dest[%u 0 R/XYZ null null null]", pnum[m->page]);
      else if (m->uri) {
        t = bp_pdfstr(m->uri);
        g_string_append_printf(s, "/A<</S/URI/URI %s>>", t);
        g_free(t);
      }
    }
    if (first >= 0) g_string_append_printf(s, "/First %u 0 R/Last %u 0 R/Count %d", num[first], num[last], i < 0 ? cnt : -cnt);
    g_string_append(s, ">>");
    w_putf(w, i < 0 ? root : num[i], "%s", s->str);
    g_string_free(s, TRUE);
  }
  g_free(num);
  g_free(par);
  g_free(lev);
  return root;
}

/* ---- forms: a field is kept when one of its widgets is on a page that is written */
static gboolean w_field_used(BpW *w, int s, PObj *f, GHashTable *widgets, int depth)
{
  CatsPdf *pdf = w->src[s].pdf;
  if (!f || f->type != PO_DICT || depth > 20) return FALSE;
  if (g_hash_table_contains(widgets, f)) return TRUE;
  PObj *k = pdf__dget(pdf, f, "Kids");
  for (guint i = 0; i < pdf__alen(k); i++) if (w_field_used(w, s, pdf__aget(pdf, k, i), widgets, depth + 1)) return TRUE;
  return FALSE;
}
static guint w_forms(BpW *w, const BpRef *pages, int n)
{
  GByteArray *fields = g_byte_array_new();
  GHashTable *names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  int first = -1, count = 0;
  for (int s = 0; s < w->nsrc; s++) {
    CatsPdf *pdf = w->src[s].pdf;
    PObj *af = pdf__dget(pdf, pdf->root, "AcroForm"), *fs = pdf__dget(pdf, af, "Fields");
    if (!pdf__alen(fs)) continue;
    GHashTable *wid = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (int i = 0; i < n; i++) {
      if (pages[i].pdf != pdf) continue;
      PObj *an = pdf__dget(pdf, pdf__page(pdf, pages[i].page)->dict, "Annots");
      for (guint k = 0; k < pdf__alen(an); k++) {
        PObj *a = pdf__aget(pdf, an, k);
        if (a) g_hash_table_add(wid, a);
      }
    }
    for (guint i = 0; i < pdf__alen(fs); i++) {
      PObj *f = pdf__aget(pdf, fs, i);
      if (!f || !f->num || !w_field_used(w, s, f, wid, 0)) continue;
      char *t = pdf__str_utf8(pdf__dget(pdf, f, "T"));
      if (t && g_hash_table_contains(names, t)) { /* the same field name in two files would tie the fields together */
        char *t2 = g_strdup_printf("%s_%d", t, s + 1);
        pdf__dset(f, "T", bp_str(pdf, t2));
        g_free(t);
        t = t2;
      }
      if (t) g_hash_table_insert(names, t, names);
      if (first < 0) first = s;
      if (count++) pdf__wf(fields, " ");
      w_obj(w, s, fields, bp_ref(pdf, f->num), 0);
    }
    g_hash_table_destroy(wid);
  }
  guint num = 0;
  if (count) {
    CatsPdf *pdf = w->src[first].pdf;
    PObj *af = bp_clone(pdf, pdf__dget(pdf, pdf->root, "AcroForm"));
    bp_del(af, "Fields");
    bp_del(af, "XFA");
    bp_del(af, "CO");
    if (w->nsrc > 1) bp_del(af, "SigFlags");
    GByteArray *b = g_byte_array_new();
    w_obj(w, first, b, af, 0);
    b->len -= 2;
    pdf__wf(b, "/Fields[");
    g_byte_array_append(b, fields->data, fields->len);
    pdf__wf(b, "]>>");
    w_put(w, num = w_new(w), b, FALSE);
  }
  g_byte_array_free(fields, TRUE);
  g_hash_table_destroy(names);
  return num;
}

/* ---- attachments */
typedef struct {
  char *name;
  PObj *spec;
} BpAttach;
static void bp_attach_walk(CatsPdf *pdf, PObj *node, GArray *out, int depth)
{
  if (!node || depth > 30) return;
  PObj *nm = pdf__dget(pdf, node, "Names"), *kids = pdf__dget(pdf, node, "Kids");
  for (guint i = 0; i + 1 < pdf__alen(nm); i += 2) {
    PObj *v = pdf__aget(pdf, nm, i + 1);
    if (!v || v->type != PO_DICT) continue;
    BpAttach a = {pdf__str_utf8(pdf__dget2(pdf, v, "UF", "F")), v};
    if (!a.name) a.name = pdf__str_utf8(pdf__aget(pdf, nm, i));
    if (!a.name) a.name = g_strdup("file");
    g_array_append_val(out, a);
  }
  for (guint i = 0; i < pdf__alen(kids); i++) bp_attach_walk(pdf, pdf__aget(pdf, kids, i), out, depth + 1);
}
static GArray *bp_attachments(CatsPdf *pdf)
{
  GArray *a = g_array_new(FALSE, FALSE, sizeof(BpAttach));
  bp_attach_walk(pdf, pdf__dget(pdf, pdf__dget(pdf, pdf->root, "Names"), "EmbeddedFiles"), a, 0);
  return a;
}
static void bp_attachments_free(GArray *a)
{
  for (guint i = 0; i < a->len; i++) g_free(g_array_index(a, BpAttach, i).name);
  g_array_free(a, TRUE);
}
static guint8 *bp_attach_data(CatsPdf *pdf, PObj *spec, gsize *n)
{
  PObj *ef = pdf__dget(pdf, spec, "EF"), *f = pdf__dget2(pdf, ef, "UF", "F");
  const char *stop;
  return f && f->has_stream ? pdf__stream(pdf, f, n, &stop, NULL) : NULL;
}

/* links by name do not survive merging: point them at the page itself */
static void bp_links_explicit(CatsPdf *pdf)
{
  for (guint p = 0; p < pdf->pages->len; p++) {
    PObj *an = pdf__dget(pdf, g_array_index(pdf->pages, PPage, p).dict, "Annots");
    for (guint i = 0; i < pdf__alen(an); i++) {
      PObj *a = pdf__aget(pdf, an, i);
      if (!a || a->type != PO_DICT) continue;
      PObj *act = pdf__dget(pdf, a, "A"), *d = pdf__dget(pdf, a, "Dest"), *owner = a;
      const char *key = "Dest";
      if (!d && act && pdf__is_name(pdf__dget(pdf, act, "S"), "GoTo")) {
        d = pdf__dget(pdf, act, "D");
        owner = act;
        key = "D";
      }
      if (d && (d->type == PO_NAME || d->type == PO_STR)) {
        PObj *x = bp_dest(pdf, d);
        if (x) pdf__dset(owner, key, x);
      }
    }
  }
}

static char *bp_now_pdf(void)
{
  time_t t = time(NULL);
  struct tm *g = gmtime(&t);
  return g_strdup_printf("D:%04d%02d%02d%02d%02d%02dZ", g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec);
}

/* the pages, in this order, as a new file. The sources may be changed by it. NULL: no randomness for the encryption key */
static guint8 *bp_write(const BpRef *pages, int n, const BpWOpt *opt, gsize *size)
{
  static const BpWOpt none;
  if (!opt) opt = &none;
  BpW W, *w = &W;
  memset(w, 0, sizeof W);
  w->objs = g_array_new(FALSE, FALSE, sizeof(BpWObj));
  w->queue = g_array_new(FALSE, FALSE, sizeof(BpWItem));
  w->same = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GString *encd = NULL;
  if (opt->enc) {
    guint8 rnd[16 + 32 + 16 + 4], U[48], O[48], UE[32], OE[32], h[32], z[16] = {0}, pm[16];
    const char *up = opt->enc->user ? opt->enc->user : "", *op = opt->enc->owner && *opt->enc->owner ? opt->enc->owner : up;
    gsize un = MIN(strlen(up), (gsize)127), on = MIN(strlen(op), (gsize)127);
    if (!bpc_random(rnd, sizeof rnd)) {
      g_array_free(w->objs, TRUE);
      g_array_free(w->queue, TRUE);
      g_hash_table_destroy(w->same);
      return NULL;
    }
    w->enc = TRUE;
    memcpy(w->iv, rnd, 16);
    memcpy(w->key, rnd + 16, 32);
    memcpy(U + 32, rnd + 48, 16);
    if (!bpc_random(O + 32, 16)) {
      g_array_free(w->objs, TRUE);
      g_array_free(w->queue, TRUE);
      g_hash_table_destroy(w->same);
      return NULL;
    }
    bpc_pdf_hash(6, (const guint8 *)up, un, U + 32, NULL, 0, U);
    bpc_pdf_hash(6, (const guint8 *)up, un, U + 40, NULL, 0, h);
    bpc_cbc_enc(h, 32, z, w->key, UE, 32);
    bpc_pdf_hash(6, (const guint8 *)op, on, O + 32, U, 48, O);
    bpc_pdf_hash(6, (const guint8 *)op, on, O + 40, U, 48, h);
    bpc_cbc_enc(h, 32, z, w->key, OE, 32);
    guint32 p = (guint32)opt->enc->perms;
    for (int i = 0; i < 4; i++) {
      pm[i] = (guint8)(p >> (8 * i));
      pm[4 + i] = 255;
      pm[12 + i] = rnd[64 + i];
    }
    pm[8] = 'T';
    pm[9] = 'a';
    pm[10] = 'd';
    pm[11] = 'b';
    bpc_cbc_enc(w->key, 32, z, pm, pm, 16); /* one block with a zero IV = ECB */
    encd = g_string_new("<</Filter/Standard/V 5/R 6/Length 256/CF<</StdCF<</CFM/AESV3/AuthEvent/DocOpen/Length 32>>>>/StmF/StdCF/StrF/StdCF/EncryptMetadata true");
    g_string_append_printf(encd, "/P %d", (int)p);
    struct {
      const char *k;
      const guint8 *d;
      int n;
    } hx[] = {{"U", U, 48}, {"O", O, 48}, {"UE", UE, 32}, {"OE", OE, 32}, {"Perms", pm, 16}};
    for (int i = 0; i < 5; i++) {
      g_string_append_printf(encd, "/%s<", hx[i].k);
      for (int k = 0; k < hx[i].n; k++) g_string_append_printf(encd, "%02X", hx[i].d[k]);
      g_string_append(encd, ">");
    }
    g_string_append(encd, ">>");
  }
  w->src = g_new0(BpWSrc, n + 1);
  guint *pnum = g_new0(guint, n + 1);
  int *psrc = g_new0(int, n + 1);
  guint catalog = w_new(w), tree = w_new(w), info = w_new(w);
  for (int i = 0; i < n; i++) {
    int s = 0;
    while (s < w->nsrc && w->src[s].pdf != pages[i].pdf) s++;
    if (s == w->nsrc) {
      w->src[s].pdf = pages[i].pdf;
      w->src[s].map = g_hash_table_new(g_direct_hash, g_direct_equal);
      w->src[s].pages = g_hash_table_new(g_direct_hash, g_direct_equal);
      w->nsrc++;
    }
    psrc[i] = s;
    pnum[i] = w_new(w);
    guint num = pdf__page(pages[i].pdf, pages[i].page)->num;
    if (!w_page_num(w, s, num)) g_hash_table_insert(w->src[s].pages, GUINT_TO_POINTER(num), GUINT_TO_POINTER(pnum[i]));
  }
  for (guint i = 0; opt->alias && i < opt->alias->len; i++) {
    BpAlias *a = &g_array_index(opt->alias, BpAlias, i);
    for (int s = 0; s < w->nsrc; s++)
      if (w->src[s].pdf == a->pdf && a->out < n && !w_page_num(w, s, a->num)) g_hash_table_insert(w->src[s].pages, GUINT_TO_POINTER(a->num), GUINT_TO_POINTER(pnum[a->out]));
  }
  if (w->nsrc > 1) for (int s = 0; s < w->nsrc; s++) bp_links_explicit(w->src[s].pdf);
  guint forms = opt->no_forms ? 0 : w_forms(w, pages, n);
  /* page tree: groups of 64 so that viewers find a page quickly */
  int ng = (n + 63) / 64;
  GString *kids = g_string_new(NULL);
  for (int g = 0; g < ng; g++) {
    guint node = ng > 1 ? w_new(w) : tree;
    GString *k = g_string_new(NULL);
    for (int i = g * 64; i < MIN(n, g * 64 + 64); i++) {
      CatsPdf *pdf = pages[i].pdf;
      PObj *d = bp_clone(pdf, pdf__page(pdf, pages[i].page)->dict);
      bp_del(d, "Parent");
      bp_del(d, "B");
      bp_del(d, "Thumb");
      GByteArray *b = g_byte_array_new();
      w_obj(w, psrc[i], b, d, 0);
      b->len -= 2;
      pdf__wf(b, "/Parent %u 0 R>>", node);
      w_put(w, pnum[i], b, FALSE);
      g_string_append_printf(k, "%u 0 R ", pnum[i]);
    }
    if (ng > 1) {
      w_putf(w, node, "<</Type/Pages/Parent %u 0 R/Count %d/Kids[%s]>>", tree, MIN(n, g * 64 + 64) - g * 64, k->str);
      g_string_append_printf(kids, "%u 0 R ", node);
    } else g_string_append(kids, k->str);
    g_string_free(k, TRUE);
  }
  w_putf(w, tree, "<</Type/Pages/Count %d/Kids[%s]>>", n, kids->str);
  g_string_free(kids, TRUE);
  /* bookmarks */
  GArray *marks = opt->marks, *own = NULL;
  if (!marks) {
    own = marks = bp_marks_new();
    for (int s = 0; s < w->nsrc; s++) {
      GArray *a = bp_marks_new();
      CatsPdf *pdf = w->src[s].pdf;
      bp_marks_read(pdf, pdf__dget(pdf, pdf__dget(pdf, pdf->root, "Outlines"), "First"), 0, a);
      gboolean wrap = opt->titles && opt->titles[s];
      if (wrap) {
        BpMark m = {0, g_strdup(opt->titles[s]), -1, NULL};
        for (int i = 0; i < n; i++) if (psrc[i] == s) {
            m.page = i;
            break;
          }
        g_array_append_val(marks, m);
      }
      for (guint i = 0; i < a->len; i++) {
        BpMark m = g_array_index(a, BpMark, i);
        guint out = m.page ? w_page_num(w, s, (guint)m.page) : 0;
        gboolean had = m.page != 0;
        m.page = -1;
        for (int k = 0; out && k < n; k++) if (pnum[k] == out) {
            m.page = k;
            break;
          }
        if (had && m.page < 0) {
          g_free(m.title);  /* its page is gone */
          g_free(m.uri);
          continue;
        }
        if (wrap) m.level++;
        g_array_append_val(marks, m);
      }
      g_array_free(a, TRUE);
    }
  }
  guint outl = w_marks(w, marks, pnum, n);
  bp_marks_free(own);
  /* attachments of every source */
  GString *att = g_string_new(NULL);
  for (int s = 0; s < w->nsrc; s++) {
    GArray *a = bp_attachments(w->src[s].pdf);
    for (guint i = 0; i < a->len; i++) {
      BpAttach *t = &g_array_index(a, BpAttach, i);
      char *nm = g_strdup_printf("%05d", (int)att->len), *ps = bp_pdfstr(nm); /* sorted keys; the real name is in the file specification */
      GByteArray *b = g_byte_array_new();
      w_obj(w, s, b, bp_link(w->src[s].pdf, t->spec), 0);
      g_string_append_printf(att, "%s ", ps);
      g_string_append_len(att, (char *)b->data, (gssize)b->len);
      g_string_append(att, " ");
      g_byte_array_free(b, TRUE);
      g_free(nm);
      g_free(ps);
    }
    bp_attachments_free(a);
  }
  /* catalog */
  {
    GByteArray *b = g_byte_array_new();
    CatsPdf *pdf = w->src[0].pdf;
    pdf__wf(b, "<</Type/Catalog/Pages %u 0 R", tree);
    if (outl) pdf__wf(b, "/Outlines %u 0 R", outl);
    if (forms) pdf__wf(b, "/AcroForm %u 0 R", forms);
    static const char *const keep[] = {"Lang", "ViewerPreferences", "PageLayout", "PageMode", "MarkInfo", "StructTreeRoot", "Dests", "OpenAction", "AA", "AF", "OutputIntents", "Extensions", "Metadata"};
    for (guint i = 0; i < G_N_ELEMENTS(keep); i++) {
      PObj *v = bp_raw(pdf->root, keep[i]);
      if (!v || (w->nsrc > 1 && i > 3) || (opt->strip && i == G_N_ELEMENTS(keep) - 1)) continue;
      pdf__wf(b, "/%s ", keep[i]);
      w_obj(w, 0, b, v, 0);
    }
    PObj *names = w->nsrc == 1 ? pdf__dget(pdf, pdf->root, "Names") : NULL;
    if (names || att->len) {
      PObj *c = bp_clone(pdf, names);
      bp_del(c, "EmbeddedFiles");
      pdf__wf(b, "/Names ");
      w_obj(w, 0, b, c, 0);
      if (att->len) {
        b->len -= 2;
        pdf__wf(b, "/EmbeddedFiles<</Names[");
        g_byte_array_append(b, (guint8 *)att->str, (guint)att->len);
        pdf__wf(b, "]>>>>");
      }
    }
    GByteArray *ocgs = g_byte_array_new(), *off = g_byte_array_new(), *ord = g_byte_array_new();
    if (w->nsrc == 1) {
      PObj *oc = bp_raw(pdf->root, "OCProperties");
      if (oc) {
        pdf__wf(b, "/OCProperties ");
        w_obj(w, 0, b, oc, 0);
      }
    }
    else for (int s = 0; s < w->nsrc; s++) { /* layers of all sources in one list */
        CatsPdf *sp = w->src[s].pdf;
        PObj *oc = pdf__dget(sp, sp->root, "OCProperties"), *D = pdf__dget(sp, oc, "D");
        PObj *l[3] = {pdf__dget(sp, oc, "OCGs"), pdf__dget(sp, D, "OFF"), pdf__dget(sp, D, "Order")};
        GByteArray *t[3] = {ocgs, off, ord};
        for (int k = 0; k < 3; k++) for (guint i = 0; i < pdf__alen(l[k]); i++) {
            w_obj(w, s, t[k], g_ptr_array_index(l[k]->v.a, i), 0);
            pdf__wf(t[k], " ");
          }
      }
    if (ocgs->len) {
      pdf__wf(b, "/OCProperties<</OCGs[");
      g_byte_array_append(b, ocgs->data, ocgs->len);
      pdf__wf(b, "]/D<</OFF[");
      g_byte_array_append(b, off->data, off->len);
      pdf__wf(b, "]/Order[");
      g_byte_array_append(b, ord->data, ord->len);
      pdf__wf(b, "]>>>>");
    }
    g_byte_array_free(ocgs, TRUE);
    g_byte_array_free(off, TRUE);
    g_byte_array_free(ord, TRUE);
    pdf__wf(b, ">>");
    w_put(w, catalog, b, FALSE);
  }
  g_string_free(att, TRUE);
  if (!opt->strip) {
    PObj *in = w->nsrc == 1 ? pdf__dget(w->src[0].pdf, w->src[0].pdf->trailer, "Info") : NULL;
    PObj *c = bp_clone(w->src[0].pdf, in);
    char *now = bp_now_pdf();
    pdf__dset(c, "Producer", bp_str(w->src[0].pdf, "bPdf " BPDF_VERSION));
    pdf__dset(c, "ModDate", bp_str(w->src[0].pdf, now));
    if (!in) pdf__dset(c, "CreationDate", bp_str(w->src[0].pdf, now));
    g_free(now);
    GByteArray *b = g_byte_array_new();
    w_obj(w, 0, b, c, 0);
    w_put(w, info, b, FALSE);
  }
  w_drain(w);

  /* the file: streams as they are, everything else packed into object streams, then a cross-reference stream.
   * Encrypted files go without object streams: Apple's reader cannot open one whose catalog is inside one. */
  GByteArray *out = g_byte_array_new();
  guint cnt = w->objs->len;
  guint encn = encd ? cnt + 1 : 0, next = cnt + 1 + (encd ? 1 : 0);
  guint maxobj = next + cnt / 100 + 3;
  guint8 *type = g_malloc0(maxobj);
  guint64 *fa = g_new0(guint64, maxobj);
  guint *fb = g_new0(guint, maxobj);
  pdf__wf(out, "%%PDF-1.7\n%%\xE2\xE3\xCF\xD3\n");
  for (guint i = 1; i <= cnt; i++) {
    BpWObj *o = &g_array_index(w->objs, BpWObj, i - 1);
    if (!o->b || (!o->stream && !w->enc)) continue;
    type[i] = 1;
    fa[i] = out->len;
    pdf__wf(out, "%u 0 obj\n", i);
    g_byte_array_append(out, o->b->data, o->b->len);
    pdf__wf(out, "\nendobj\n");
  }
  if (encd) {
    type[encn] = 1;
    fa[encn] = out->len;
    pdf__wf(out, "%u 0 obj\n%s\nendobj\n", encn, encd->str);
  }
  for (guint i = 1; i <= cnt;) {
    GByteArray *head = g_byte_array_new(), *body = g_byte_array_new();
    guint k = 0, sn = next;
    for (; i <= cnt && k < 100; i++) {
      BpWObj *o = &g_array_index(w->objs, BpWObj, i - 1);
      if (!o->b || o->stream || w->enc) continue;
      pdf__wf(head, "%u %u ", i, body->len);
      g_byte_array_append(body, o->b->data, o->b->len);
      pdf__wf(body, "\n");
      type[i] = 2;
      fa[i] = sn;
      fb[i] = k++;
    }
    if (k) {
      guint first = head->len;
      g_byte_array_append(head, body->data, body->len);
      gsize zn;
      guint8 *z = pdf__deflate(head->data, head->len, &zn);
      GByteArray *e = w->enc ? w_encrypt(w, z, zn) : NULL;
      next++;
      type[sn] = 1;
      fa[sn] = out->len;
      pdf__wf(out, "%u 0 obj\n<</Type/ObjStm/N %u/First %u/Filter/FlateDecode/Length %u>>\nstream\n", sn, k, first, e ? e->len : (guint)zn);
      g_byte_array_append(out, e ? e->data : z, e ? e->len : (guint)zn);
      pdf__wf(out, "\nendstream\nendobj\n");
      if (e) g_byte_array_free(e, TRUE);
      g_free(z);
    }
    g_byte_array_free(head, TRUE);
    g_byte_array_free(body, TRUE);
  }
  guint xn = next++;
  gsize xoff = out->len;
  type[xn] = 1;
  fa[xn] = xoff;
  GByteArray *rows = g_byte_array_new();
  for (guint i = 0; i < next; i++) {
    guint8 r[7] = {type[i], (guint8)(fa[i] >> 24), (guint8)(fa[i] >> 16), (guint8)(fa[i] >> 8), (guint8)fa[i], (guint8)(fb[i] >> 8), (guint8)fb[i]};
    if (!type[i]) r[5] = r[6] = i ? 0 : 255;
    g_byte_array_append(rows, r, 7);
  }
  gsize zn;
  guint8 *z = pdf__deflate(rows->data, rows->len, &zn), id[16];
  if (!opt->enc || !bpc_random(id, 16)) bpc_md5(out->data, out->len, id);
  pdf__wf(out, "%u 0 obj\n<</Type/XRef/Size %u/W[1 4 2]/Root %u 0 R", xn, next, catalog);
  if (!opt->strip) pdf__wf(out, "/Info %u 0 R", info);
  if (encd) pdf__wf(out, "/Encrypt %u 0 R", encn);
  pdf__wf(out, "/ID[");
  for (int k = 0; k < 2; k++) {
    pdf__wf(out, "<");
    for (int i = 0; i < 16; i++) pdf__wf(out, "%02X", id[i]);
    pdf__wf(out, ">");
  }
  pdf__wf(out, "]/Filter/FlateDecode/Length %u>>\nstream\n", (guint)zn);
  g_byte_array_append(out, z, (guint)zn);
  pdf__wf(out, "\nendstream\nendobj\nstartxref\n%" G_GSIZE_FORMAT "\n%%%%EOF\n", xoff);
  g_free(z);
  g_free(type);
  g_free(fa);
  g_free(fb);
  g_byte_array_free(rows, TRUE);
  for (guint i = 0; i < cnt; i++) if (g_array_index(w->objs, BpWObj, i).b) g_byte_array_free(g_array_index(w->objs, BpWObj, i).b, TRUE);
  for (int s = 0; s < w->nsrc; s++) {
    g_hash_table_destroy(w->src[s].map);
    g_hash_table_destroy(w->src[s].pages);
  }
  g_free(w->src);
  g_free(pnum);
  g_free(psrc);
  g_array_free(w->objs, TRUE);
  g_array_free(w->queue, TRUE);
  g_hash_table_destroy(w->same);
  if (encd) g_string_free(encd, TRUE);
  *size = out->len;
  return g_byte_array_free(out, FALSE);
}
/* all pages of one document from page `from` on */
static guint8 *bp_write_all(CatsPdf *pdf, int from, const BpWOpt *opt, gsize *size)
{
  int n = (int)pdf->pages->len - from;
  BpRef *r = g_new0(BpRef, n + 1);
  for (int i = 0; i < n; i++) {
    r[i].pdf = pdf;
    r[i].page = from + i;
  }
  guint8 *d = bp_write(r, n, opt, size);
  g_free(r);
  return d;
}
/* writes, hands the result over and frees the document */
static int bp_finish(BpJob *j, CatsPdf *pdf, int from, const BpWOpt *opt, const char *suffix)
{
  gsize n;
  guint8 *d = bp_write_all(pdf, from, opt, &n);
  cats_pdf_free(pdf);
  if (!d) return bp_fail(j, "No system randomness: cannot encrypt");
  bp_out_suffix(j, suffix, d, n);
  return 1;
}

/* ================================================================== fonts
 * Text is embedded as Type 3 fonts made from the outlines of the installed fonts, with a ToUnicode table:
 * it looks the same everywhere, can be searched and copied, and only the glyphs used are stored. */

typedef struct {
  CatsFont *font;
  guint gid;
  double adv;
  guint32 u;
} BpGlyph;
typedef struct {
  char family[32];
  gboolean bold;
  GHashTable *idx;
  GArray *g;
  guint *sub;
  int nsub;
} BpFont;
typedef struct {
  CatsPdf *pdf;
  PObj *dict;
  BpFont f[6];
  int n;
} BpFonts;

static void bp_font_reg(const char *path, const char *norm)
{
  FILE *f = fopen(path, "rb");
  if (!f) return;
  fclose(f);
  cats_font__files = g_realloc(cats_font__files, sizeof(CatsFontFile) * (gsize)(cats_font__nfiles + 1));
  cats_font__files[cats_font__nfiles].path = g_strdup(path);
  cats_font__files[cats_font__nfiles].norm = g_strdup(norm);
  cats_font__nfiles++;
}
/* cats_font.h tries the usual Linux families, DejaVu first: give the system fonts of the other platforms those names */
static void bp_fonts_init(void)
{
  static gboolean done;
  if (done) return;
  done = TRUE;
  cats_font__scan();
#if defined(__APPLE__)
#define SF "/System/Library/Fonts/"
  static const char *const t[][2] = {
    {SF "Supplemental/Arial.ttf", "dejavusans"}, {SF "Supplemental/Arial Bold.ttf", "dejavusansbold"},
    {SF "Supplemental/Times New Roman.ttf", "dejavuserif"}, {SF "Supplemental/Times New Roman Bold.ttf", "dejavuserifbold"},
    {SF "Supplemental/Courier New.ttf", "dejavusansmono"}, {SF "Supplemental/Courier New Bold.ttf", "dejavusansmonobold"},
    {SF "Helvetica.ttc", "dejavusans"},
    {SF "ヒラギノ角ゴシック W3.ttc", "notosanscjkjp"}, {SF "ヒラギノ角ゴシック W6.ttc", "notosanscjkjpbold"},
    {SF "ヒラギノ明朝 ProN.ttc", "notoserifcjk"}, {SF "Hiragino Sans GB.ttc", "notosanscjksc"}, {SF "AppleSDGothicNeo.ttc", "notosanscjkkr"},
    {SF "Core/HiraginoSans.ttc", "notosanscjkjp"}, {SF "Core/Helvetica.ttc", "dejavusans"},
    {SF "CoreAddition/Arial.ttf", "dejavusans"}, {SF "CoreAddition/ArialBold.ttf", "dejavusansbold"}, {SF "CoreAddition/TimesNewRoman.ttf", "dejavuserif"}, {SF "CoreAddition/CourierNew.ttf", "dejavusansmono"}
  }; /* iOS */
#undef SF
#elif defined(_WIN32)
#define WF "C:/Windows/Fonts/"
  static const char *const t[][2] = {
    {WF "arial.ttf", "dejavusans"}, {WF "arialbd.ttf", "dejavusansbold"}, {WF "times.ttf", "dejavuserif"},
    {WF "timesbd.ttf", "dejavuserifbold"}, {WF "cour.ttf", "dejavusansmono"}, {WF "courbd.ttf", "dejavusansmonobold"},
    {WF "YuGothR.ttc", "notosanscjkjp"}, {WF "YuGothB.ttc", "notosanscjkjpbold"}, {WF "meiryo.ttc", "notosanscjkjp"},
    {WF "meiryob.ttc", "notosanscjkjpbold"}, {WF "msgothic.ttc", "notosanscjkjp"}, {WF "yumin.ttf", "notoserifcjk"},
    {WF "msyh.ttc", "notosanscjksc"}, {WF "malgun.ttf", "notosanscjkkr"}
  };
#undef WF
#elif defined(__ANDROID__)
  static const char *const t[][2] = {{"/system/fonts/Roboto-Regular.ttf", "dejavusans"}, {"/system/fonts/Roboto-Bold.ttf", "dejavusansbold"}, {"/system/fonts/NotoSerif-Regular.ttf", "dejavuserif"}, {"/system/fonts/DroidSansMono.ttf", "dejavusansmono"}};
#else
  static const char *const t[][2] = {{"", ""}};
#endif
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (*t[i][0]) bp_font_reg(t[i][0], t[i][1]);
}
void bp_font_add(const char *role, const char *path)
{
  static const char *const m[][2] = {{"sans", "dejavusans"}, {"sans-bold", "dejavusansbold"}, {"serif", "dejavuserif"},
    {"mono", "dejavusansmono"}, {"cjk", "notosanscjkjpregular"}, {"cjk-bold", "notosanscjkjpbold"}
  };
  bp_fonts_init();
  for (guint i = 0; i < G_N_ELEMENTS(m); i++) if (!strcmp(m[i][0], role)) bp_font_reg(path, m[i][1]);
}

static BpFonts *bp_fonts_new(CatsPdf *pdf)
{
  bp_fonts_init();
  BpFonts *s = g_new0(BpFonts, 1);
  s->pdf = pdf;
  s->dict = bp_dict(pdf);
  pdf__add_obj(pdf, s->dict);
  return s;
}
static BpFont *bp_font(BpFonts *s, const char *family, gboolean bold)
{
  for (int i = 0; i < s->n; i++) if (!strcmp(s->f[i].family, family) && s->f[i].bold == bold) return &s->f[i];
  if (s->n == 6) return &s->f[0];
  BpFont *f = &s->f[s->n++];
  g_strlcpy(f->family, family, sizeof f->family);
  f->bold = bold;
  f->idx = g_hash_table_new(g_direct_hash, g_direct_equal);
  f->g = g_array_new(FALSE, FALSE, sizeof(BpGlyph));
  return f;
}
static int bp_glyph(BpFonts *s, BpFont *f, guint32 u)
{
  gpointer hit = g_hash_table_lookup(f->idx, GUINT_TO_POINTER(u + 1));
  if (hit) return (int)GPOINTER_TO_UINT(hit) - 1;
  BpGlyph g = {NULL, 0, 0.5, u};
  CatsFont *c[4] = {cats_font_system(f->family, f->bold, FALSE), NULL, NULL, NULL};
  if (u >= 0x2E80) {
    gboolean serif = !strcmp(f->family, "serif");
    c[1] = serif ? cats_font_system("Noto Serif CJK", f->bold, FALSE) : cats_font_system("Noto Sans CJK JP", f->bold, FALSE);
  }
  if (!(c[0] && cats_font_gid_unicode(c[0], u)) && !(c[1] && cats_font_gid_unicode(c[1], u))) c[2] = cats_font_fallback(u);
  if (u < 0x2E80) c[3] = cats_font_system("Noto Sans CJK JP", f->bold, FALSE);
  for (int i = 0; i < 4 && !g.font; i++) if (c[i] && (g.gid = cats_font_gid_unicode(c[i], u))) g.font = c[i];
  if (!g.font) g.font = c[0];
  if (g.font) g.adv = cats_font_advance(g.font, g.gid);
  if (u == '\t' || u < 32) {
    g.font = NULL;
    g.adv = u == '\t' ? 1.2 : 0;
  }
  int i = (int)f->g->len;
  g_array_append_val(f->g, g);
  g_hash_table_insert(f->idx, GUINT_TO_POINTER(u + 1), GUINT_TO_POINTER((guint)i + 1));
  if (i / 256 >= f->nsub) {
    f->sub = g_realloc(f->sub, sizeof(guint) * (gsize)(f->nsub + 1));
    PObj *o = bp_dict(s->pdf);
    f->sub[f->nsub] = pdf__add_obj(s->pdf, o);
    char nm[32];
    snprintf(nm, sizeof nm, "BF%d_%d", (int)(f - s->f), f->nsub);
    pdf__dset(s->dict, nm, bp_ref(s->pdf, f->sub[f->nsub]));
    f->nsub++;
  }
  return i;
}
static double bp_adv(BpFonts *s, BpFont *f, guint32 u) {
  int i = bp_glyph(s, f, u);
  return g_array_index(f->g, BpGlyph, i).adv;
}
static double bp_text_width(BpFonts *s, BpFont *f, const char *t, double size)
{
  double w = 0;
  for (; *t; t = g_utf8_next_char(t)) w += bp_adv(s, f, g_utf8_get_char(t));
  return w * size;
}
static void bp_num(GString *o, double v) {
  GByteArray *b = g_byte_array_new();
  pdf__wnum(b, v);
  g_string_append_len(o, (char *)b->data, (gssize)b->len);
  g_string_append_c(o, ' ');
  g_byte_array_free(b, TRUE);
}
static void bp_ops(GString *o, const char *op, int n, ...)
{
  va_list ap;
  va_start(ap, n);
  for (int i = 0; i < n; i++) bp_num(o, va_arg(ap, double));
  va_end(ap);
  g_string_append(o, op);
  g_string_append_c(o, '\n');
}
/* shows text at (x, y), baseline, in the current fill colour */
static void bp_text(BpFonts *s, BpFont *f, GString *o, double x, double y, double size, const char *t)
{
  int cur = -1;
  g_string_append(o, "BT ");
  bp_ops(o, "Td", 2, x, y);
  for (; *t; t = g_utf8_next_char(t)) {
    int i = bp_glyph(s, f, g_utf8_get_char(t));
    if (i / 256 != cur) {
      if (cur >= 0) g_string_append(o, ">Tj ");
      cur = i / 256;
      g_string_append_printf(o, "/BF%d_%d ", (int)(f - s->f), cur);
      bp_ops(o, "Tf", 1, size);
      g_string_append_c(o, '<');
    }
    g_string_append_printf(o, "%02X", i & 255);
  }
  if (cur >= 0) g_string_append(o, ">Tj ");
  g_string_append(o, "ET\n");
}
typedef struct {
  GString *s;
  double b[4];
} BpPathOut;
static void bp_path_cb(void *ud, int op, const double *v)
{
  BpPathOut *p = ud;
  int n = op == 0 || op == 1 ? 1 : op == 2 ? 3 : 0;
  for (int i = 0; i < n; i++) {
    double x = floor(v[i * 2] * 1000 + 0.5), y = floor(v[i * 2 + 1] * 1000 + 0.5);
    g_string_append_printf(p->s, "%d %d ", (int)x, (int)y);
    p->b[0] = MIN(p->b[0], x);
    p->b[1] = MIN(p->b[1], y);
    p->b[2] = MAX(p->b[2], x);
    p->b[3] = MAX(p->b[3], y);
  }
  g_string_append(p->s, op == 0 ? "m " : op == 1 ? "l " : op == 2 ? "c " : "h ");
}
static void bp_fonts_finish(BpFonts *s)
{
  CatsPdf *pdf = s->pdf;
  for (int k = 0; k < s->n; k++) {
    BpFont *f = &s->f[k];
    for (int b = 0; b < f->nsub; b++) {
      PObj *d = pdf__get(pdf, f->sub[b]), *procs = bp_dict(pdf), *diff = bp_arr(pdf), *enc = bp_dict(pdf), *w = bp_arr(pdf);
      int n = MIN((int)f->g->len - b * 256, 256);
      double bb[4] = {0, -200, 1000, 900};
      GString *tu = g_string_new("/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CMapName /BpdfUni def\n/CMapType 2 def\n1 begincodespacerange\n<00> <FF>\nendcodespacerange\n");
      pdf__apush(diff, bp_int(pdf, 0));
      for (int i = 0; i < n; i++) {
        BpGlyph *g = &g_array_index(f->g, BpGlyph, b * 256 + i);
        char nm[16];
        snprintf(nm, sizeof nm, "g%d", i);
        BpPathOut po = {g_string_new(NULL), {0, 0, 0, 0}};
        if (g->font) cats_font_outline(g->font, g->gid, bp_path_cb, &po);
        GString *c = g_string_new(NULL);
        bp_ops(c, "d1", 6, floor(g->adv * 1000 + 0.5), 0.0, po.b[0], po.b[1], po.b[2], po.b[3]);
        if (po.s->len) {
          g_string_append_len(c, po.s->str, (gssize)po.s->len);
          g_string_append(c, "f");
        }
        for (int q = 0; q < 4; q++) bb[q] = q < 2 ? MIN(bb[q], po.b[q]) : MAX(bb[q], po.b[q]);
        pdf__dset(procs, nm, bp_ref(pdf, bp_stream_new(pdf, NULL, c->str, c->len)));
        pdf__apush(diff, bp_name(pdf, nm));
        pdf__apush(w, bp_int(pdf, (gint64)floor(g->adv * 1000 + 0.5)));
        if (i % 100 == 0) g_string_append_printf(tu, "%s%d beginbfchar\n", i ? "endbfchar\n" : "", MIN(n - i, 100));
        if (g->u > 0xFFFF) g_string_append_printf(tu, "<%02X> <%04X%04X>\n", i, 0xD800 + ((g->u - 0x10000) >> 10), 0xDC00 + ((g->u - 0x10000) & 0x3FF));
        else g_string_append_printf(tu, "<%02X> <%04X>\n", i, g->u);
        g_string_free(c, TRUE);
        g_string_free(po.s, TRUE);
      }
      g_string_append(tu, "endbfchar\nendcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n");
      double fm[6] = {0.001, 0, 0, 0.001, 0, 0};
      PObj *m = bp_arr(pdf);
      for (int i = 0; i < 6; i++) pdf__apush(m, bp_real(pdf, fm[i]));
      pdf__dset(enc, "Type", bp_name(pdf, "Encoding"));
      pdf__dset(enc, "Differences", diff);
      pdf__dset(d, "Type", bp_name(pdf, "Font"));
      pdf__dset(d, "Subtype", bp_name(pdf, "Type3"));
      pdf__dset(d, "FontBBox", pdf__new_nums(AR(pdf), bb, 4));
      pdf__dset(d, "FontMatrix", m);
      pdf__dset(d, "CharProcs", procs);
      pdf__dset(d, "Encoding", enc);
      pdf__dset(d, "FirstChar", bp_int(pdf, 0));
      pdf__dset(d, "LastChar", bp_int(pdf, n - 1));
      pdf__dset(d, "Widths", w);
      pdf__dset(d, "Resources", bp_dict(pdf));
      pdf__dset(d, "ToUnicode", bp_ref(pdf, bp_stream_new(pdf, NULL, tu->str, tu->len)));
      g_string_free(tu, TRUE);
    }
    g_hash_table_destroy(f->idx);
    g_array_free(f->g, TRUE);
    g_free(f->sub);
  }
  g_free(s);
}
static PObj *bp_font_res(BpFonts *s) {
  PObj *r = bp_dict(s->pdf);
  pdf__dset(r, "Font", bp_ref(s->pdf, s->dict->num));
  return r;
}

/* ================================================================== pages */

/* user space -> "view": origin at the bottom left of the page as it is displayed, y up, points */
static void bp_view(CatsPdf *pdf, int page, cairo_matrix_t *m, double *W, double *H)
{
  cairo_matrix_t flip;
  cats_pdf_page_size(pdf, page, W, H);
  cats_pdf_page_matrix(pdf, page, *W, *H, m);
  cairo_matrix_init(&flip, 1, 0, 0, -1, 0, *H);
  cairo_matrix_multiply(m, m, &flip);
}
static void bp_cm(GString *o, const cairo_matrix_t *m) {
  bp_ops(o, "cm", 6, m->xx, m->yx, m->xy, m->yy, m->x0, m->y0);
}

/* the page's own copy of its resources with a sub-dictionary that may be extended */
static PObj *bp_res_sub(CatsPdf *pdf, int page, const char *kind)
{
  PPage *pg = pdf__page(pdf, page);
  PObj *r = bp_clone(pdf, pdf__dget(pdf, pg->dict, "Resources"));
  PObj *x = bp_clone(pdf, pdf__dget(pdf, r, kind));
  pdf__dset(r, kind, x);
  pdf__dset(pg->dict, "Resources", r);
  pg->res = r;
  return x;
}
static void bp_contents_wrap(CatsPdf *pdf, int page, const char *pre, const char *post)
{
  PObj *d = pdf__page(pdf, page)->dict, *raw = bp_raw(d, "Contents"), *c = pdf__res(pdf, raw), *a = bp_arr(pdf);
  pdf__apush(a, bp_ref(pdf, bp_stream_new(pdf, NULL, pre, strlen(pre))));
  if (c && c->type == PO_ARR) for (guint i = 0; i < c->v.a->len; i++) pdf__apush(a, g_ptr_array_index(c->v.a, i));
  else if (c && raw) pdf__apush(a, raw);
  pdf__apush(a, bp_ref(pdf, bp_stream_new(pdf, NULL, post, strlen(post))));
  pdf__dset(d, "Contents", a);
}
static guint bp_form_new(CatsPdf *pdf, const double *bbox, const char *content, gsize n, PObj *res)
{
  PObj *f = bp_dict(pdf);
  pdf__dset(f, "Type", bp_name(pdf, "XObject"));
  pdf__dset(f, "Subtype", bp_name(pdf, "Form"));
  pdf__dset(f, "BBox", pdf__new_nums(AR(pdf), bbox, 4));
  pdf__dset(f, "Resources", res ? res : bp_dict(pdf));
  return bp_stream_new(pdf, f, content, n);
}
/* draws content (view coordinates) over or under what the page has */
static void bp_overlay_form(CatsPdf *pdf, int page, guint form, gboolean under)
{
  static unsigned serial;
  double W, H;
  cairo_matrix_t m;
  char nm[32];
  bp_view(pdf, page, &m, &W, &H);
  cairo_matrix_invert(&m);
  snprintf(nm, sizeof nm, "Bp%u", ++serial);
  pdf__dset(bp_res_sub(pdf, page, "XObject"), nm, bp_ref(pdf, form));
  GString *o = g_string_new("q\n");
  bp_cm(o, &m);
  g_string_append_printf(o, "/%s Do Q\n", nm);
  char *s = under ? g_strdup_printf("%sq\n", o->str) : g_strdup_printf("\nQ\n%s", o->str);
  bp_contents_wrap(pdf, page, under ? s : "q\n", under ? "\nQ\n" : s);
  g_free(s);
  g_string_free(o, TRUE);
}
static void bp_overlay(CatsPdf *pdf, int page, const char *content, PObj *res, gboolean under)
{
  double bb[4] = {0, 0, 0, 0};
  cats_pdf_page_size(pdf, page, &bb[2], &bb[3]);
  bp_overlay_form(pdf, page, bp_form_new(pdf, bb, content, strlen(content), res), under);
}

/* paints the appearance of annotations into the page. links stay; which: 0 all, 1 form fields only, 2 all but form fields */
static void bp_flatten(CatsPdf *pdf, int page, int which)
{
  PObj *an = pdf__dget(pdf, pdf__page(pdf, page)->dict, "Annots");
  if (!pdf__alen(an)) return;
  PObj *keep = bp_arr(pdf);
  GString *o = g_string_new("\nQ\n");
  PObj *xo = NULL;
  for (guint i = 0; i < pdf__alen(an); i++) {
    PObj *a = pdf__aget(pdf, an, i);
    if (!a || a->type != PO_DICT) continue;
    const char *sub = pdf__dname(pdf, a, "Subtype");
    gboolean widget = sub && !strcmp(sub, "Widget");
    if ((sub && !strcmp(sub, "Link")) || (which == 1 && !widget) || (which == 2 && widget)) {
      pdf__apush(keep, g_ptr_array_index(an->v.a, i));
      continue;
    }
    if (sub && !strcmp(sub, "Popup")) continue;
    int fl = (int)pdf__dnum(pdf, a, "F", 0);
    if ((fl & 2) || (fl & 32)) continue;
    PObj *n = pdf__dget(pdf, pdf__dget(pdf, a, "AP"), "N");
    if (n && n->type == PO_DICT && !n->has_stream) {
      const char *as = pdf__dname(pdf, a, "AS");
      n = as ? pdf__dget(pdf, n, as) : NULL;
    }
    if (!n || !n->has_stream || !n->num) continue;
    double r[4], bb[4] = {0, 0, 1, 1}, mt[6] = {1, 0, 0, 1, 0, 0}, x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    if (pdf__nums(pdf, pdf__dget(pdf, a, "Rect"), r, 4) < 4) continue;
    pdf__nums(pdf, pdf__dget(pdf, n, "BBox"), bb, 4);
    pdf__nums(pdf, pdf__dget(pdf, n, "Matrix"), mt, 6);
    for (int k = 0; k < 4; k++) {
      double cx = bb[k & 1 ? 2 : 0], cy = bb[k & 2 ? 3 : 1], px = mt[0] * cx + mt[2] * cy + mt[4], py = mt[1] * cx + mt[3] * cy + mt[5];
      x0 = MIN(x0, px);
      x1 = MAX(x1, px);
      y0 = MIN(y0, py);
      y1 = MAX(y1, py);
    }
    if (x1 - x0 < 1e-9 || y1 - y0 < 1e-9) continue;
    double sx = fabs(r[2] - r[0]) / (x1 - x0), sy = fabs(r[3] - r[1]) / (y1 - y0);
    char nm[32];
    snprintf(nm, sizeof nm, "BpA%u", i);
    if (!xo) xo = bp_res_sub(pdf, page, "XObject");
    if (!pdf__is_name(bp_raw(n, "Subtype"), "Form")) pdf__dset(n, "Subtype", bp_name(pdf, "Form"));
    pdf__dset(xo, nm, bp_ref(pdf, n->num));
    g_string_append(o, "q ");
    bp_ops(o, "cm", 6, sx, 0.0, 0.0, sy, MIN(r[0], r[2]) - x0 * sx, MIN(r[1], r[3]) - y0 * sy);
    g_string_append_printf(o, "/%s Do Q\n", nm);
  }
  if (xo) bp_contents_wrap(pdf, page, "q\n", o->str);
  PObj *d = pdf__page(pdf, page)->dict;
  if (keep->v.a->len) pdf__dset(d, "Annots", keep);
  else bp_del(d, "Annots");
  g_string_free(o, TRUE);
}

/* a page as a form XObject in view coordinates (0 0 W H): the building block of every layout tool */
static guint bp_page_form(CatsPdf *pdf, int page)
{
  double W, H;
  cairo_matrix_t m;
  bp_flatten(pdf, page, 0);
  bp_view(pdf, page, &m, &W, &H);
  PPage *pg = pdf__page(pdf, page);
  GByteArray *c = g_byte_array_new();
  pdf__page_contents(pdf, pg, c);
  PObj *res = pdf__dget(pdf, pg->dict, "Resources"), *grp = bp_raw(pg->dict, "Group");
  guint num = bp_form_new(pdf, pg->box, (char *)c->data, c->len, res ? bp_link(pdf, res) : NULL);
  g_byte_array_free(c, TRUE);
  double mt[6] = {m.xx, m.yx, m.xy, m.yy, m.x0, m.y0};
  PObj *f = pdf__get(pdf, num);
  pdf__dset(f, "Matrix", pdf__new_nums(AR(pdf), mt, 6));
  if (grp) pdf__dset(f, "Group", grp);
  return num;
}
/* appends a page; returns its index. content uses names from res */
static int bp_page_new(CatsPdf *pdf, double W, double H, const char *content, gsize n, PObj *res)
{
  PObj *d = bp_dict(pdf);
  double mb[4] = {0, 0, W, H};
  pdf__dset(d, "Type", bp_name(pdf, "Page"));
  pdf__dset(d, "MediaBox", pdf__new_nums(AR(pdf), mb, 4));
  pdf__dset(d, "Resources", res ? res : bp_dict(pdf));
  if (n) pdf__dset(d, "Contents", bp_ref(pdf, bp_stream_new(pdf, NULL, content, n)));
  PPage pg;
  memset(&pg, 0, sizeof pg);
  pg.num = pdf__add_obj(pdf, d);
  pg.dict = d;
  pg.res = pdf__dget(pdf, d, "Resources");
  memcpy(pg.box, mb, sizeof mb);
  g_array_append_val(pdf->pages, pg);
  return (int)pdf->pages->len - 1;
}
/* a sheet that shows source pages; links move along */
typedef struct {
  CatsPdf *pdf;
  GString *c;
  PObj *xo, *annots;
  int n;
  GArray *alias;
  int out;
} BpSheet;
static void bp_sheet_begin(BpSheet *s, CatsPdf *pdf, GArray *alias, int out)
{
  memset(s, 0, sizeof *s);
  s->pdf = pdf;
  s->c = g_string_new(NULL);
  s->xo = bp_dict(pdf);
  s->annots = bp_arr(pdf);
  s->alias = alias;
  s->out = out;
}
static void bp_sheet_put(BpSheet *s, guint form, int page, const cairo_matrix_t *m, const double *clip)
{
  char nm[24];
  CatsPdf *pdf = s->pdf;
  snprintf(nm, sizeof nm, "P%d", s->n++);
  pdf__dset(s->xo, nm, bp_ref(pdf, form));
  g_string_append(s->c, "q 0 g 0 G 1 w ");
  if (clip) bp_ops(s->c, "re W n", 4, clip[0], clip[1], clip[2], clip[3]);
  bp_cm(s->c, m);
  g_string_append_printf(s->c, "/%s Do Q\n", nm);
  PPage *pg = pdf__page(pdf, page);
  PObj *an = pdf__dget(pdf, pg->dict, "Annots");
  double W, H;
  cairo_matrix_t v;
  bp_view(pdf, page, &v, &W, &H);
  cairo_matrix_multiply(&v, &v, m);
  for (guint i = 0; i < pdf__alen(an); i++) {
    PObj *a = pdf__aget(pdf, an, i);
    double r[4];
    if (!a || !pdf__is_name(pdf__dget(pdf, a, "Subtype"), "Link") || pdf__nums(pdf, pdf__dget(pdf, a, "Rect"), r, 4) < 4) continue;
    double x[4] = {r[0], r[2], r[0], r[2]}, y[4] = {r[1], r[1], r[3], r[3]}, b[4] = {1e30, 1e30, -1e30, -1e30};
    for (int k = 0; k < 4; k++) {
      cairo_matrix_transform_point(&v, &x[k], &y[k]);
      b[0] = MIN(b[0], x[k]);
      b[1] = MIN(b[1], y[k]);
      b[2] = MAX(b[2], x[k]);
      b[3] = MAX(b[3], y[k]);
    }
    if (clip && (b[2] < clip[0] || b[0] > clip[0] + clip[2] || b[3] < clip[1] || b[1] > clip[1] + clip[3])) continue;
    PObj *c = bp_clone(pdf, a);
    pdf__dset(c, "Rect", pdf__new_nums(AR(pdf), b, 4));
    bp_del(c, "QuadPoints");
    bp_del(c, "P");
    bp_del(c, "StructParent");
    pdf__apush(s->annots, bp_ref(pdf, pdf__add_obj(pdf, c)));
  }
  BpAlias al = {pdf, pg->num, s->out};
  g_array_append_val(s->alias, al);
}
static int bp_sheet_end(BpSheet *s, double W, double H)
{
  PObj *res = bp_dict(s->pdf);
  pdf__dset(res, "XObject", s->xo);
  int p = bp_page_new(s->pdf, W, H, s->c->str, s->c->len, res);
  if (s->annots->v.a->len) pdf__dset(pdf__page(s->pdf, p)->dict, "Annots", s->annots);
  g_string_free(s->c, TRUE);
  return p;
}

/* ================================================================== images */

typedef struct {
  int w, h;
  guint8 *px;
} BpRaster; /* RGBA, malloc */

static int bp_exif_orientation(const guint8 *d, gsize n)
{
  gsize p = 2;
  while (p + 4 < n && d[p] == 0xFF) {
    gsize l = (gsize)d[p + 2] << 8 | d[p + 3];
    if (d[p + 1] == 0xDA || l < 2) break;
    if (d[p + 1] == 0xE1 && l > 16 && p + 2 + l <= n && !memcmp(d + p + 4, "Exif\0\0", 6)) {
      const guint8 *t = d + p + 10;
      gsize tn = l - 8;
      gboolean be = t[0] == 'M';
#define E16(o) ((o) + 2 <= tn ? (be ? t[o] << 8 | t[(o) + 1] : t[(o) + 1] << 8 | t[o]) : 0)
#define E32(o) ((gsize)(be ? (guint32)E16(o) << 16 | (guint32)E16((o) + 2) : (guint32)E16((o) + 2) << 16 | (guint32)E16(o)))
      gsize ifd = E32(4);
      int cnt = E16(ifd);
      for (int i = 0; i < cnt; i++) {
        gsize e = ifd + 2 + (gsize)i * 12;
        if (e + 12 > tn) break;
        if (E16(e) == 0x112) {
          int v = E16(e + 8);
          return v >= 1 && v <= 8 ? v : 1;
        }
      }
#undef E16
#undef E32
    }
    p += 2 + l;
  }
  return 1;
}
static gboolean bp_is_jpeg(const guint8 *d, gsize n) {
  return n > 4 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF;
}
static gboolean bp_is_svg(const guint8 *d, gsize n)
{
  char h[1025];
  gsize m = MIN(n, (gsize)1024);
  memcpy(h, d, m);
  h[m] = 0;
  return strstr(h, "<svg") != NULL;
}
static void bp_orient(BpRaster *r, int o) /* EXIF 1..8 */
{
  if (o < 2 || o > 8) return;
  int w = r->w, h = r->h, W = o > 4 ? h : w, H = o > 4 ? w : h;
  guint32 *s = (guint32 *)r->px, *d = g_malloc((gsize)W * H * 4);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
      int sx = x, sy = y;
      switch (o) {
      case 2:
        sx = w - 1 - x;
        break;
      case 3:
        sx = w - 1 - x;
        sy = h - 1 - y;
        break;
      case 4:
        sy = h - 1 - y;
        break;
      case 5:
        sx = y;
        sy = x;
        break;
      case 6:
        sx = y;
        sy = h - 1 - x;
        break;
      case 7:
        sx = w - 1 - y;
        sy = h - 1 - x;
        break;
      case 8:
        sx = w - 1 - y;
        sy = x;
        break;
      }
      d[(gsize)y * W + x] = s[(gsize)sy * w + sx];
    }
  g_free(r->px);
  r->px = (guint8 *)d;
  r->w = W;
  r->h = H;
}
static gboolean bp_image_load(const guint8 *d, gsize n, BpRaster *r)
{
  memset(r, 0, sizeof *r);
  if (n > 0x7fffffff) return FALSE;
  if (bp_is_svg(d, n)) {
    CatsSvg *s = cats_svg_open(d, n, NULL);
    if (!s) return FALSE;
    double w, h;
    cats_svg_size(s, &w, &h);
    double k = w > 0 && h > 0 ? 2400 / MAX(w, h) : 0;
    r->w = MAX(1, (int)(w * k));
    r->h = MAX(1, (int)(h * k));
    r->px = k > 0 ? cats_svg_render(s, r->w, r->h, NULL) : NULL;
    cats_svg_free(s);
    return r->px != NULL;
  }
  int c;
  if (!stbi_info_from_memory(d, (int)n, &r->w, &r->h, &c) || (gint64)r->w * r->h > 200000000) return FALSE;
  r->px = stbi_load_from_memory(d, (int)n, &r->w, &r->h, &c, 4);
  if (!r->px) return FALSE;
  if (bp_is_jpeg(d, n)) bp_orient(r, bp_exif_orientation(d, n));
  return TRUE;
}
int bp_image_size(const unsigned char *d, size_t n, int *w, int *h)
{
  BpRaster r;
  int c;
  if (!bp_is_svg(d, n) && !bp_is_jpeg(d, n)) return stbi_info_from_memory(d, (int)n, w, h, &c);
  if (!bp_image_load(d, n, &r)) return 0;
  *w = r.w;
  *h = r.h;
  g_free(r.px);
  return 1;
}
static guint8 *bp_rgb(const BpRaster *r, int ch, const double *back) /* 3 or 1 channels, on a background colour (NULL: ignore alpha) */
{
  gsize n = (gsize)r->w * r->h;
  guint8 *o = g_malloc(n * (gsize)ch + 1);
  if (!back && ch == 3) {                                    /* the usual case: only drop the alpha */
    const guint8 *p = r->px;
    for (gsize i = 0; i < n; i++, p += 4) o[i * 3] = p[0], o[i * 3 + 1] = p[1], o[i * 3 + 2] = p[2];
    return o;
  }
  for (gsize i = 0; i < n; i++) {
    int c[3];
    const guint8 *p = r->px + i * 4;
    for (int k = 0; k < 3; k++) c[k] = back ? (p[k] * p[3] + (int)(back[k] * 255) * (255 - p[3]) + 127) / 255 : p[k];
    if (ch == 1) o[i] = (guint8)((c[0] * 299 + c[1] * 587 + c[2] * 114 + 500) / 1000);
    else {
      o[i * 3] = (guint8)c[0];
      o[i * 3 + 1] = (guint8)c[1];
      o[i * 3 + 2] = (guint8)c[2];
    }
  }
  return o;
}
static gboolean bp_is_gray(const BpRaster *r)
{
  for (gsize i = 0, n = (gsize)r->w * r->h; i < n; i++) {
    const guint8 *p = r->px + i * 4;
    if (abs(p[0] - p[1]) > 6 || abs(p[1] - p[2]) > 6) return FALSE;
  }
  return TRUE;
}
static guint8 *bp_jpeg(const guint8 *px, int w, int h, int ch, int q, gsize *n)
{
  unsigned char *e = NULL;
  size_t en = 0;
  if (cats_jpeg_encode(px, (unsigned)w, (unsigned)h, (unsigned)ch, CLAMP(q, 1, 100), &e, &en) || !e) return NULL;
  *n = en;
  return e;
}
static guint32 bp_crc32(guint32 c, const guint8 *p, gsize n)
{
  static guint32 t[256];
  if (!t[1]) for (guint32 i = 0; i < 256; i++) {
      guint32 v = i;
      for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
      t[i] = v;
    }
  c = ~c;
  while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
static void bp_be32(guint8 *p, guint32 v) {
  p[0] = (guint8)(v >> 24);
  p[1] = (guint8)(v >> 16);
  p[2] = (guint8)(v >> 8);
  p[3] = (guint8)v;
}
static guint8 *bp_png(const guint8 *px, int w, int h, int ch, gsize *n) /* 1, 3 or 4 channels, 8 bit */
{
  gsize row = (gsize)w * ch;
  guint8 *f = g_malloc((row + 1) * h);
  for (int y = 0; y < h; y++) { /* the up filter: cheap and good for documents */
    guint8 *d = f + (row + 1) * y;
    const guint8 *s = px + row * y;
    d[0] = y ? 2 : 0;
    for (gsize i = 0; i < row; i++) d[i + 1] = y ? (guint8)(s[i] - (s - row)[i]) : s[i];
  }
  gsize zn;
  guint8 *z = cats_zlib_compress(f, (row + 1) * h, &zn);
  g_free(f);
  GByteArray *o = g_byte_array_sized_new((guint)zn + 64);
  g_byte_array_append(o, (const guint8 *)"\x89PNG\r\n\x1a\n", 8);
  guint8 ih[13] = {0};
  bp_be32(ih, (guint32)w);
  bp_be32(ih + 4, (guint32)h);
  ih[8] = 8;
  ih[9] = ch == 1 ? 0 : ch == 3 ? 2 : 6;
  struct {
    const char *t;
    const guint8 *d;
    gsize n;
  } c[3] = {{"IHDR", ih, 13}, {"IDAT", z, zn}, {"IEND", ih, 0}};
  for (int i = 0; i < 3; i++) {
    guint8 b[4];
    bp_be32(b, (guint32)c[i].n);
    g_byte_array_append(o, b, 4);
    g_byte_array_append(o, (const guint8 *)c[i].t, 4);
    if (c[i].n) g_byte_array_append(o, c[i].d, (guint)c[i].n);
    bp_be32(b, bp_crc32(0, o->data + o->len - c[i].n - 4, c[i].n + 4));
    g_byte_array_append(o, b, 4);
  }
  g_free(z);
  *n = o->len;
  return g_byte_array_free(o, FALSE);
}
static BpRaster bp_shrink(const BpRaster *s, int maxdim) /* box filter; always a new buffer */
{
  BpRaster d = {s->w, s->h, NULL};
  int m = MAX(s->w, s->h);
  if (maxdim > 0 && m > maxdim) {
    d.w = MAX(1, (int)((gint64)s->w * maxdim / m));
    d.h = MAX(1, (int)((gint64)s->h * maxdim / m));
  }
  d.px = g_malloc((gsize)d.w * d.h * 4);
  if (d.w == s->w && d.h == s->h) {
    memcpy(d.px, s->px, (gsize)d.w * d.h * 4);
    return d;
  }
  for (int y = 0; y < d.h; y++) {
    int y0 = (int)((gint64)y * s->h / d.h), y1 = MAX(y0 + 1, (int)((gint64)(y + 1) * s->h / d.h));
    for (int x = 0; x < d.w; x++) {
      int x0 = (int)((gint64)x * s->w / d.w), x1 = MAX(x0 + 1, (int)((gint64)(x + 1) * s->w / d.w));
      guint64 a[4] = {0};
      for (int yy = y0; yy < y1; yy++) {
        const guint8 *p = s->px + ((gsize)yy * s->w + x0) * 4;
        for (int xx = x0; xx < x1; xx++, p += 4) for (int k = 0; k < 4; k++) a[k] += p[k];
      }
      guint64 n = (guint64)(y1 - y0) * (guint64)(x1 - x0);
      for (int k = 0; k < 4; k++) d.px[((gsize)y * d.w + x) * 4 + (gsize)k] = (guint8)((a[k] + n / 2) / n);
    }
  }
  return d;
}
static PObj *bp_image_dict(CatsPdf *pdf, int w, int h, const char *cs)
{
  PObj *o = bp_dict(pdf);
  pdf__dset(o, "Type", bp_name(pdf, "XObject"));
  pdf__dset(o, "Subtype", bp_name(pdf, "Image"));
  pdf__dset(o, "Width", bp_int(pdf, w));
  pdf__dset(o, "Height", bp_int(pdf, h));
  pdf__dset(o, "BitsPerComponent", bp_int(pdf, 8));
  pdf__dset(o, "ColorSpace", bp_name(pdf, cs));
  return o;
}
static guint bp_image_jpeg(CatsPdf *pdf, guint8 *data, gsize n, int w, int h, int ch) /* takes data */
{
  PObj *o = bp_image_dict(pdf, w, h, ch == 1 ? "DeviceGray" : ch == 4 ? "DeviceCMYK" : "DeviceRGB");
  pdf__dset(o, "Filter", bp_name(pdf, "DCTDecode"));
  gboolean adobe = FALSE;
  for (gsize i = 0; i + 5 < MIN(n, (gsize)8192) && !adobe; i++) adobe = !memcmp(data + i, "Adobe", 5);
  if (ch == 4 && adobe) {
    double d[8] = {1, 0, 1, 0, 1, 0, 1, 0};  /* Adobe writes inverted CMYK */
    pdf__dset(o, "Decode", pdf__new_nums(AR(pdf), d, 8));
  }
  bp_stream_set(o, data, n);
  return pdf__add_obj(pdf, o);
}
/* A picture for the PDF in two steps: bp_pic_make packs the pixels (and needs no document, so that it can run on
 * another thread), bp_pic_add puts the objects into the document. */
typedef struct {
  int w, h, ch;
  gboolean alpha;
  guint8 *px, *jd, *a;       /* the samples, the JPEG (or NULL), the alpha (or NULL) */
  gsize jn;
} BpPic;
static void bp_pic_make(BpPic *p, BpRaster *r, int quality, gboolean take) /* quality 0 = lossless; take: frees r->px early */
{
  gsize n = (gsize)r->w * r->h;
  memset(p, 0, sizeof *p);
  p->w = r->w;
  p->h = r->h;
  for (gsize i = 0; i < n && !p->alpha; i++) p->alpha = r->px[i * 4 + 3] != 255;
  p->ch = bp_is_gray(r) ? 1 : 3;
  p->px = bp_rgb(r, p->ch, NULL);
  if (p->alpha) {
    p->a = g_malloc(n + 1);
    for (gsize i = 0; i < n; i++) p->a[i] = r->px[i * 4 + 3];
  }
  if (take) {
    g_free(r->px);
    r->px = NULL;
  }
  if (quality) p->jd = bp_jpeg(p->px, p->w, p->h, p->ch, quality, &p->jn);
}
static guint bp_pic_add(CatsPdf *pdf, BpPic *p) /* takes the buffers */
{
  gsize n = (gsize)p->w * p->h;
  guint num = 0;
  if (p->jd) num = bp_image_jpeg(pdf, p->jd, p->jn, p->w, p->h, p->ch);
  if (!num) num = bp_stream_new(pdf, bp_image_dict(pdf, p->w, p->h, p->ch == 1 ? "DeviceGray" : "DeviceRGB"), (char *)p->px, n * (gsize)p->ch);
  g_free(p->px);
  if (p->alpha) {
    pdf__dset(pdf__get(pdf, num), "SMask", bp_ref(pdf, bp_stream_new(pdf, bp_image_dict(pdf, p->w, p->h, "DeviceGray"), (char *)p->a, n)));
    g_free(p->a);
  }
  memset(p, 0, sizeof *p);
  return num;
}
static guint bp_image_raster(CatsPdf *pdf, const BpRaster *r, int quality) /* quality 0 = lossless */
{
  BpPic p;
  BpRaster c = *r;
  bp_pic_make(&p, &c, quality, FALSE);
  return bp_pic_add(pdf, &p);
}
/* any image file as an image XObject. A JPEG is embedded as it is, without another loss. 0 = unknown format */
static guint bp_image_embed(CatsPdf *pdf, const guint8 *d, gsize n, int *w, int *h)
{
  int c;
  if (bp_is_jpeg(d, n) && bp_exif_orientation(d, n) == 1 && stbi_info_from_memory(d, (int)n, w, h, &c)) {
    int comp = 3;
    for (gsize p = 2; p + 9 < n && d[p] == 0xFF;) { /* stb reports 3 for CMYK: read the frame header */
      if (d[p + 1] >= 0xC0 && d[p + 1] <= 0xCF && d[p + 1] != 0xC4 && d[p + 1] != 0xC8 && d[p + 1] != 0xCC) {
        comp = d[p + 9];
        break;
      }
      p += 2 + ((gsize)d[p + 2] << 8 | d[p + 3]);
    }
    if (comp == 1 || comp == 3 || comp == 4) return bp_image_jpeg(pdf, g_memdup2(d, n), n, *w, *h, comp);
  }
  BpRaster r;
  if (!bp_image_load(d, n, &r)) return 0;
  *w = r.w;
  *h = r.h;
  guint num = bp_image_raster(pdf, &r, bp_is_jpeg(d, n) ? 92 : 0);
  g_free(r.px);
  return num;
}
/* decodes an image XObject. keep_alpha: with its soft mask; otherwise only the colours */
static gboolean bp_image_decode(CatsPdf *pdf, PObj *img, gboolean keep_alpha, BpRaster *r)
{
  PCtx x;
  PObj *o = img;
  memset(&x, 0, sizeof x);
  x.pdf = pdf;
  if (!keep_alpha) {
    o = bp_clone(pdf, img);
    bp_del(o, "SMask");
    bp_del(o, "Mask");
  }
  PImg i = pdf__image_surface(&x, o, FALSE);
  if (!i.surf) return FALSE;
  r->w = i.w;
  r->h = i.h;
  r->px = g_malloc((gsize)i.w * i.h * 4 + 4);
  const guint8 *s = cairo_image_surface_get_data(i.surf);
  int stride = cairo_image_surface_get_stride(i.surf);
  for (int y = 0; y < i.h; y++) for (int k = 0; k < i.w; k++) {
      guint8 *p = r->px + ((gsize)y * i.w + k) * 4;
      if (i.mask) {
        p[0] = p[1] = p[2] = (guint8)(255 - s[(gsize)y * stride + k]);
        p[3] = 255;
        continue;
      }
      guint32 v = ((const guint32 *)(s + (gsize)y * stride))[k];
      guint a = v >> 24;
      for (int q = 0; q < 3; q++) {
        guint c = v >> (16 - 8 * q) & 255;
        p[q] = a ? (guint8)MIN(255u, c * 255 / a) : 255;
      }
      p[3] = (guint8)a;
    }
  cairo_surface_destroy(i.surf);
  return TRUE;
}
static gboolean bp_render(CatsPdf *pdf, int page, double dpi, BpRaster *r)
{
  double W, H;
  bp_fonts_init();
  if (!cats_pdf_page_size(pdf, page, &W, &H)) return FALSE;
  double k = dpi / 72;
  if (W * k * H * k > 30e6) k = sqrt(30e6 / (W * H)); /* the renderer's limit is 32 million pixels */
  k = MIN(k, 32000 / MAX(W, H));
  r->w = MAX(1, (int)(W * k + 0.5));
  r->h = MAX(1, (int)(H * k + 0.5));
  r->px = cats_pdf_render(pdf, page, r->w, r->h, NULL);
  return r->px != NULL;
}


/* ################################################################## conversion */

/* ================================================================== ZIP */

static void z16(GByteArray *o, guint v) {
  guint8 b[2] = {(guint8)v, (guint8)(v >> 8)};
  g_byte_array_append(o, b, 2);
}
static void z32(GByteArray *o, guint32 v) {
  z16(o, v & 0xFFFF);
  z16(o, v >> 16);
}
int bp_zip(const BpFile *f, int n, BpFile *out)
{
  GByteArray *o = g_byte_array_new(), *cd = g_byte_array_new();
  time_t now = time(NULL);
  struct tm *t = localtime(&now);
  guint dt = (guint)(t->tm_hour << 11 | t->tm_min << 5 | t->tm_sec / 2), dd = (guint)((MAX(t->tm_year - 80, 0)) << 9 | (t->tm_mon + 1) << 5 | t->tm_mday);
  for (int i = 0; i < n; i++) {
    gsize zn, nl = strlen(f[i].name);
    guint8 *z = cats_zlib_compress(f[i].data, f[i].size, &zn);
    gboolean def = zn > 6 && zn - 6 < f[i].size && strcmp(f[i].name, "mimetype"); /* without the zlib header and checksum; an EPUB's mimetype is stored */
    const guint8 *d = def ? z + 2 : f[i].data;
    guint32 dn = (guint32)(def ? zn - 6 : f[i].size), crc = bp_crc32(0, f[i].data, f[i].size), off = o->len;
    for (int c = 0; c < 2; c++) {
      GByteArray *b = c ? cd : o;
      z32(b, c ? 0x02014b50 : 0x04034b50);
      if (c) z16(b, 20);
      z16(b, 20);
      z16(b, 0x800);
      z16(b, def ? 8 : 0);
      z16(b, dt);
      z16(b, dd);
      z32(b, crc);
      z32(b, dn);
      z32(b, (guint32)f[i].size);
      z16(b, (guint)nl);
      z16(b, 0);
      if (c) {
        z16(b, 0);
        z16(b, 0);
        z16(b, 0);
        z32(b, 0);
        z32(b, off);
      }
      g_byte_array_append(b, (const guint8 *)f[i].name, (guint)nl);
      if (!c) g_byte_array_append(b, d, dn);
    }
    g_free(z);
  }
  guint32 co = o->len;
  g_byte_array_append(o, cd->data, cd->len);
  z32(o, 0x06054b50);
  z16(o, 0);
  z16(o, 0);
  z16(o, (guint)n);
  z16(o, (guint)n);
  z32(o, cd->len);
  z32(o, co);
  z16(o, 0);
  g_byte_array_free(cd, TRUE);
  out->name = g_strdup("bpdf.zip");
  out->size = o->len;
  out->data = g_byte_array_free(o, FALSE);
  return 1;
}
typedef struct {
  const guint8 *d;
  gsize n;
  gsize cd;
  int count;
} BpUnzip;
#define U16(p) ((guint)(p)[0] | (guint)(p)[1] << 8)
#define U32(p) ((guint32)(p)[0] | (guint32)(p)[1] << 8 | (guint32)(p)[2] << 16 | (guint32)(p)[3] << 24)
static gboolean bp_unzip_open(BpUnzip *z, const guint8 *d, gsize n)
{
  if (n < 22) return FALSE;
  for (gsize p = n - 22, lim = n > 66000 ? n - 66000 : 0;; p--) {
    if (U32(d + p) == 0x06054b50) {
      z->d = d;
      z->n = n;
      z->count = (int)U16(d + p + 10);
      z->cd = U32(d + p + 16);
      return z->cd < n;
    }
    if (p == lim) return FALSE;
  }
}
/* entry i: its name (g_free) and position; FALSE at the end */
static gboolean bp_unzip_entry(const BpUnzip *z, gsize *pos, char **name, gsize *at)
{
  gsize p = *pos;
  if (p + 46 > z->n || U32(z->d + p) != 0x02014b50) return FALSE;
  guint nl = U16(z->d + p + 28), xl = U16(z->d + p + 30), cl = U16(z->d + p + 32);
  if (p + 46 + nl > z->n) return FALSE;
  *name = g_strndup((const char *)z->d + p + 46, nl);
  *at = p;
  *pos = p + 46 + nl + xl + cl;
  return TRUE;
}
static guint8 *bp_unzip_data(const BpUnzip *z, gsize at, gsize *n)
{
  const guint8 *c = z->d + at;
  guint m = U16(c + 10);
  gsize cs = U32(c + 20), us = U32(c + 24), lo = U32(c + 42);
  if (lo + 30 > z->n) return NULL;
  gsize p = lo + 30 + U16(z->d + lo + 26) + U16(z->d + lo + 28);
  if (p > z->n || cs > z->n - p || us > (gsize)512 << 20) return NULL;
  guint8 *r;
  if (m == 0) {
    r = g_malloc(cs + 1);
    memcpy(r, z->d + p, cs);
    *n = cs;
    r[cs] = 0;
    return r;
  }
  if (m != 8) return NULL;
  GByteArray *b = cats_inflate_raw(z->d + p, cs, us + 16, NULL);
  guint8 e = 0;
  *n = b->len;
  g_byte_array_append(b, &e, 1);
  return g_byte_array_free(b, FALSE);
}
static char *bp_unzip_get(const BpUnzip *z, const char *want, gsize *len)
{
  gsize pos = z->cd, at, n;
  char *nm, *r = NULL;
  while (!r && bp_unzip_entry(z, &pos, &nm, &at)) {
    if (!strcmp(nm, want)) {
      r = (char *)bp_unzip_data(z, at, &n);
      if (len) *len = n;
    }
    g_free(nm);
  }
  return r;
}

/* ================================================================== XML and HTML as a stream of events */

typedef struct {
  const char *p;
  char tag[40];
  const char *attr;
  gsize attrn;
  gboolean close, self;
  GString *text;
} BpXml; /* event: 1 tag, 2 text, 0 end */
static gunichar bp_entity(const char **pp)
{
  static const struct {
    const char *n;
    gunichar u;
  } t[] = {{"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}, {"nbsp;", 0xA0}, {"copy;", 0xA9}, {"reg;", 0xAE},
    {"hellip;", 0x2026}, {"mdash;", 0x2014}, {"ndash;", 0x2013}, {"lsquo;", 0x2018}, {"rsquo;", 0x2019}, {"ldquo;", 0x201C}, {"rdquo;", 0x201D}, {"bull;", 0x2022}, {"times;", 0xD7}, {"yen;", 0xA5}, {"middot;", 0xB7}
  };
  const char *p = *pp + 1;
  if (*p == '#') {
    char *e;
    gunichar u = (gunichar)(p[1] == 'x' || p[1] == 'X' ? strtoul(p + 2, &e, 16) : strtoul(p + 1, &e, 10));
    if (*e == ';' && g_unichar_validate(u) && u) {
      *pp = e + 1;
      return u;
    }
  } else for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (!strncmp(p, t[i].n, strlen(t[i].n))) {
        *pp = p + strlen(t[i].n);
        return t[i].u;
      }
  (*pp)++;
  return '&';
}
static int bp_xml_next(BpXml *x)
{
  if (!x->text) x->text = g_string_new(NULL);
  for (;;) {
    if (!*x->p) return 0;
    if (*x->p == '<') {
      const char *p = x->p + 1;
      if (!strncmp(p, "!--", 3)) {
        const char *e = strstr(p, "-->");
        if (!e) {
          x->p += strlen(x->p);
          return 0;
        }
        x->p = e + 3;
        continue;
      }
      if (!strncmp(p, "![CDATA[", 8)) {
        const char *e = strstr(p, "]]>");
        if (!e) return 0;
        x->text->len = 0;
        x->text->str[0] = 0;
        g_string_append_len(x->text, p + 8, e - p - 8);
        x->p = e + 3;
        return 2;
      }
      if (*p == '!' || *p == '?') {
        const char *e = strchr(p, '>');
        if (!e) return 0;
        x->p = e + 1;
        continue;
      }
      x->close = *p == '/';
      if (x->close) p++;
      int n = 0;
      while (*p && !strchr(" \t\r\n/>", *p)) {
        if (n < 39) x->tag[n++] = *p;
        p++;
      }
      x->tag[n] = 0;
      x->attr = p;
      for (char q = 0; *p && (q || *p != '>'); p++) {
        if (q) {
          if (*p == q) q = 0;
        }
        else if (*p == '"' || *p == '\'') q = *p;
      }
      x->attrn = (gsize)(p - x->attr);
      x->self = x->attrn && p[-1] == '/';
      x->p = *p ? p + 1 : p;
      return 1;
    }
    x->text->len = 0;
    x->text->str[0] = 0;
    while (*x->p && *x->p != '<') {
      if (*x->p == '&') g_string_append_unichar(x->text, bp_entity(&x->p));
      else g_string_append_c(x->text, *x->p++);
    }
    return 2;
  }
}
static char *bp_xml_attr(const BpXml *x, const char *name) /* g_free */
{
  gsize nl = strlen(name);
  const char *e = x->attr + x->attrn;
  for (const char *p = x->attr; p + nl + 2 < e; p++) {
    if (strncmp(p, name, nl) || !strchr(" \t\r\n", p[-1])) continue;
    const char *q = p + nl;
    while (q < e && strchr(" \t\r\n", *q)) q++;
    if (*q != '=') continue;
    q++;
    while (q < e && strchr(" \t\r\n", *q)) q++;
    if (*q != '"' && *q != '\'') continue;
    GString *s = g_string_new(NULL);
    char c = *q++;
    while (q < e && *q != c) {
      if (*q == '&') g_string_append_unichar(s, bp_entity(&q));
      else g_string_append_c(s, *q++);
    }
    return g_string_free(s, FALSE);
  }
  return NULL;
}
static void bp_xml_end(BpXml *x) {
  if (x->text) g_string_free(x->text, TRUE);
  x->text = NULL;
}

/* ================================================================== flowing text */

enum { F_REG, F_BOLD, F_MONO };
typedef struct {
  gunichar u;
  guint8 style;
  gboolean gray;
} BpCh;
typedef struct {
  CatsPdf *pdf;
  BpFonts *fonts;
  BpFont *f[3];
  double W, H, m, y, fs;
  GString *c;
  PObj *xo;
  int nimg;
  GHashTable *anchors;          /* "part#id" -> page + 1, filled when set (EPUB) */
  GPtrArray *pend;              /* anchors waiting for the next thing on a page */
} BpFlow;

static void bp_paper(const char *name, double *w, double *h)
{
  static const struct {
    const char *n;
    double w, h;
  } t[] = {{"a3", 297, 420}, {"a4", 210, 297}, {"a5", 148, 210}, {"b4", 257, 364}, {"b5", 182, 257}, {"letter", 215.9, 279.4}, {"legal", 215.9, 355.6}, {"hagaki", 100, 148}};
  *w = 210 * MM;
  *h = 297 * MM;
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (!g_ascii_strcasecmp(name, t[i].n)) {
      *w = t[i].w * MM;
      *h = t[i].h * MM;
    }
}
static void flow_begin(BpFlow *f, BpJob *j)
{
  memset(f, 0, sizeof *f);
  f->pdf = bp_empty();
  f->fonts = bp_fonts_new(f->pdf);
  const char *fam = PS(j, "font", "serif") ? "serif" : "sans";
  f->f[F_REG] = bp_font(f->fonts, fam, FALSE);
  f->f[F_BOLD] = bp_font(f->fonts, fam, TRUE);
  f->f[F_MONO] = bp_font(f->fonts, "mono", FALSE);
  bp_paper(P(j, "paper"), &f->W, &f->H);
  if (PB(j, "landscape")) {
    double t = f->W;
    f->W = f->H;
    f->H = t;
  }
  f->fs = CLAMP(PN(j, "size"), 4, 72);
  f->m = CLAMP(PN(j, "margin") * MM, 0, f->W / 2 - 36);
  f->c = g_string_new(NULL);
  f->xo = bp_dict(f->pdf);
  f->y = f->H - f->m;
}
static void flow_page(BpFlow *f)
{
  PObj *res = bp_font_res(f->fonts);
  pdf__dset(res, "XObject", f->xo);
  bp_page_new(f->pdf, f->W, f->H, f->c->str, f->c->len, res);
  f->c->len = 0;
  f->c->str[0] = 0;
  f->xo = bp_dict(f->pdf);
  f->y = f->H - f->m;
}
static void flow_mark(BpFlow *f) /* the anchors seen so far are on the page being filled */
{
  if (!f->pend) return;
  for (guint i = 0; i < f->pend->len; i++) {
    char *k = g_ptr_array_index(f->pend, i);
    if (g_hash_table_contains(f->anchors, k)) g_free(k);
    else g_hash_table_insert(f->anchors, k, GINT_TO_POINTER((int)f->pdf->pages->len + 1));
  }
  g_ptr_array_set_size(f->pend, 0);
}
static int flow_end_opt(BpJob *j, BpFlow *f, const BpWOpt *opt)
{
  flow_mark(f);
  if (f->c->len || !f->pdf->pages->len) flow_page(f);
  bp_fonts_finish(f->fonts);
  g_string_free(f->c, TRUE);
  return bp_finish(j, f->pdf, 0, opt, ".pdf");
}
static int flow_end(BpJob *j, BpFlow *f) {
  return flow_end_opt(j, f, NULL);
}
static gboolean bp_no_start(gunichar u) /* characters that may not begin a line in Japanese typesetting */
{
  static const gunichar t[] = {0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x300D, 0x300F, 0xFF09, 0x3011, 0x3015, 0xFF01, 0xFF1F, 0x30FB, 0x30FC, 0x3005, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087,
                               0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0xFF1A, 0xFF1B, 0x2026, 0xFF3D, 0x3009, 0x300B
                              };
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (t[i] == u) return TRUE;
  return u && u < 128 && strchr(",.!?:;)]}%", (int)u) != NULL;
}
/* breaks t[from..n) at width w; returns the end of the line, *next the start of the following one */
static int bp_break(BpFlow *f, const BpCh *t, int from, int n, double size, double w, int *next)
{
  double x = 0;
  int best = -1, bnext = -1;
  for (int i = from; i < n; i++) {
    if (t[i].u == '\n') {
      *next = i + 1;
      return i;
    }
    double a = bp_adv(f->fonts, f->f[t[i].style], t[i].u) * size;
    if (i > from) {
      gboolean cjk = t[i].u >= 0x2E80 || t[i - 1].u >= 0x2E80;
      if (t[i - 1].u == ' ' || (cjk && !bp_no_start(t[i].u) && t[i - 1].u != 0x300C && t[i - 1].u != 0xFF08)) {
        best = i;
        bnext = i;
      }
    }
    if (x + a > w && i > from && t[i].u != ' ') {
      if (best < 0) best = bnext = i;
      *next = bnext;
      while (best > from && t[best - 1].u == ' ') best--;
      return best;
    }
    x += a;
  }
  *next = n;
  return n;
}
static void bp_line(BpFlow *f, const BpCh *t, int a, int b, double x, double y, double size)
{
  while (a < b) {
    int e = a;
    GString *s = g_string_new(NULL);
    double w = 0;
    for (; e < b && t[e].style == t[a].style && t[e].gray == t[a].gray; e++) {
      g_string_append_unichar(s, t[e].u);
      w += bp_adv(f->fonts, f->f[t[a].style], t[e].u) * size;
    }
    if (t[a].gray) g_string_append(f->c, "0.15 0.35 0.75 rg ");
    bp_text(f->fonts, f->f[t[a].style], f->c, x, y, size, s->str);
    if (t[a].gray) g_string_append(f->c, "0 g ");
    x += w;
    a = e;
    g_string_free(s, TRUE);
  }
}
static GArray *bp_chars(const char *s, int style) /* invalid UTF-8 is read as Shift_JIS elsewhere; here it is valid */
{
  GArray *a = g_array_new(FALSE, FALSE, sizeof(BpCh));
  for (; s && *s; s = g_utf8_next_char(s)) {
    BpCh c = {g_utf8_get_char(s), (guint8)style, FALSE};
    if (c.u == '\r') continue;
    g_array_append_val(a, c);
  }
  return a;
}
static void flow_para(BpFlow *f, GArray *t, double size, double indent, const char *bullet, double after)
{
  double lh = size * 1.55;
  int n = (int)t->len, i = 0;
  const BpCh *c = (const BpCh *)(void *)t->data;
  gboolean first = TRUE;
  do {
    int next, e = bp_break(f, c, i, n, size, f->W - 2 * f->m - indent, &next);
    if (f->y - lh < f->m && f->c->len) flow_page(f);
    if (first) flow_mark(f);
    f->y -= lh;
    if (first && bullet) bp_text(f->fonts, f->f[F_REG], f->c, f->m + indent - bp_text_width(f->fonts, f->f[F_REG], bullet, size) - size * 0.4, f->y + lh * 0.28, size, bullet);
    first = FALSE;
    if (e > i) bp_line(f, c, i, e, f->m + indent, f->y + lh * 0.28, size);
    else if (!f->c->len) g_string_append(f->c, " "); /* a leading empty line still belongs to the page */
    i = next;
  } while (i < n);
  f->y -= after;
}
static void flow_str(BpFlow *f, const char *s, int style, double size, double indent, const char *bullet, double after)
{
  GArray *a = bp_chars(s, style);
  flow_para(f, a, size, indent, bullet, after);
  g_array_free(a, TRUE);
}
static void flow_rule(BpFlow *f)
{
  if (f->y - 12 < f->m) flow_page(f);
  flow_mark(f);
  g_string_append(f->c, "0.7 G 0.7 w ");
  bp_ops(f->c, "m", 2, f->m, f->y - 6);
  bp_ops(f->c, "l S 0 G", 2, f->W - f->m, f->y - 6);
  f->y -= 14;
}
static void flow_heading(BpFlow *f, GArray *t, int level)
{
  static const double k[] = {1.9, 1.55, 1.3, 1.15, 1.05, 1};
  double s = f->fs * k[CLAMP(level, 1, 6) - 1];
  for (guint i = 0; i < t->len; i++) g_array_index(t, BpCh, i).style = F_BOLD;
  if (f->c->len) f->y -= s * 0.6;
  if (f->y - s * 3.2 < f->m && f->c->len) flow_page(f); /* not alone at the foot of a page */
  flow_para(f, t, s, 0, NULL, s * 0.3);
}
/* rows of cells (char*** as GPtrArray of GPtrArray) with borders; the first row is the header */
static void flow_table(BpFlow *f, GPtrArray *rows, gboolean header)
{
  guint nc = 0;
  for (guint r = 0; r < rows->len; r++) nc = MAX(nc, ((GPtrArray *)g_ptr_array_index(rows, r))->len);
  if (!nc) return;
  nc = MIN(nc, 60);
  double *w = g_new0(double, nc), sum = 0, avail = f->W - 2 * f->m, size = f->fs, pad = size * 0.4;
  for (guint r = 0; r < MIN(rows->len, 400u); r++) {
    GPtrArray *row = g_ptr_array_index(rows, r);
    for (guint c = 0; c < MIN(row->len, nc); c++) w[c] = MAX(w[c], MIN(bp_text_width(f->fonts, f->f[F_REG], g_ptr_array_index(row, c), size), avail * 0.6) + 2 * pad + 1);
  }
  for (guint c = 0; c < nc; c++) {
    w[c] = MAX(w[c], size * 2);
    sum += w[c];
  }
  if (sum > avail) {
    double k = avail / sum;
    if (k < 0.55) {
      size = MAX(size * k / 0.55, 4);
      pad = size * 0.4;
    }
    for (guint c = 0; c < nc; c++) w[c] *= k;
  }
  double lh = size * 1.4;
  for (guint r = 0; r < rows->len; r++) {
    GPtrArray *row = g_ptr_array_index(rows, r);
    int lines = 1;
    gboolean head = header && r == 0;
    GArray *cells[60] = {0};
    for (guint c = 0; c < MIN(row->len, nc); c++) {
      cells[c] = bp_chars(g_ptr_array_index(row, c), head ? F_BOLD : F_REG);
      int n = (int)cells[c]->len, i = 0, k = 0;
      while (i < n) {
        bp_break(f, (BpCh *)(void *)cells[c]->data, i, n, size, w[c] - 2 * pad, &i);
        k++;
      }
      lines = MAX(lines, k);
    }
    lines = MIN(lines, MAX(1, (int)((f->H - 2 * f->m - 2 * pad) / lh)));
    double h = lines * lh + pad;
    if (f->y - h < f->m && f->c->len) flow_page(f);
    if (!r) flow_mark(f);
    double x = f->m;
    if (head) {
      g_string_append(f->c, "0.92 g ");
      bp_ops(f->c, "re f 0 g", 4, x, f->y - h, MIN(sum, avail), h);
    }
    g_string_append(f->c, "0.65 G 0.5 w ");
    for (guint c = 0; c < nc; c++) {
      bp_ops(f->c, "re S", 4, x, f->y - h, w[c], h);
      if (cells[c]) {
        int n = (int)cells[c]->len, i = 0;
        for (int k = 0; k < lines && i < n; k++) {
          int s = i, e = bp_break(f, (BpCh *)(void *)cells[c]->data, i, n, size, w[c] - 2 * pad, &i);
          bp_line(f, (BpCh *)(void *)cells[c]->data, s, e, x + pad, f->y - (k + 1) * lh + lh * 0.2, size);
        }
        g_array_free(cells[c], TRUE);
      }
      x += w[c];
    }
    f->y -= h;
  }
  f->y -= size * 0.8;
  g_string_append(f->c, "0 G ");
  g_free(w);
}
static void bp_rows_free(GPtrArray *rows)
{
  for (guint r = 0; r < rows->len; r++) {
    GPtrArray *row = g_ptr_array_index(rows, r);
    for (guint c = 0; c < row->len; c++) g_free(g_ptr_array_index(row, c));
    g_ptr_array_free(row, TRUE);
  }
  g_ptr_array_free(rows, TRUE);
}

/* a text file in any usual encoding -> UTF-8 */
static gboolean bp_utf8_ok(const guint8 *p, gsize n)
{
  for (gsize i = 0; i < n;) {
    int l = p[i] < 0x80 ? 1 : p[i] >= 0xC2 && p[i] < 0xE0 ? 2 : (p[i] & 0xF0) == 0xE0 ? 3 : p[i] >= 0xF0 && p[i] < 0xF5 ? 4 : 0;
    if (!l || i + (gsize)l > n) return FALSE;
    for (int k = 1; k < l; k++) if ((p[i + (gsize)k] & 0xC0) != 0x80) return FALSE;
    i += (gsize)l;
  }
  return TRUE;
}
static char *bp_text_utf8(const guint8 *d, gsize n)
{
  char *r = NULL;
  if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) {
    d += 3;
    n -= 3;
  }
  if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) r = g_convert((const char *)d + 2, (gssize)n - 2, "UTF-8", d[0] == 0xFF ? "UTF-16LE" : "UTF-16BE", NULL, NULL, NULL);
  if (!r && !bp_utf8_ok(d, n)) {
    r = g_convert((const char *)d, (gssize)n, "UTF-8", "CP932", NULL, NULL, NULL);
    if (!r) r = g_convert((const char *)d, (gssize)n, "UTF-8", "SHIFT_JIS", NULL, NULL, NULL);
    if (!r) r = g_convert((const char *)d, (gssize)n, "UTF-8", "EUC-JP", NULL, NULL, NULL);
    if (!r) r = g_convert((const char *)d, (gssize)n, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
  }
  if (!r) r = g_strndup((const char *)d, n);
  for (gsize i = 0, l = r ? strlen(r) : 0; i < l; i++) if (r[i] == '\f') r[i] = '\n';
  return r;
}

static int t_txt2pdf(BpJob *j)
{
  BpFlow f;
  char *s = bp_text_utf8(j->in[0].data, j->in[0].size), **l;
  flow_begin(&f, j);
  if (PS(j, "font", "mono")) f.f[F_REG] = f.f[F_MONO];
  l = g_strsplit(s, "\n", -1);
  guint n = g_strv_length(l);
  if (n && !*l[n - 1]) n--;
  int style = PS(j, "font", "mono") ? F_MONO : F_REG, ok = 1;
  for (guint i = 0; i < n && ok; i++) {
    flow_str(&f, l[i], style, f.fs, 0, NULL, 0);
    ok = bp_step(j, (int)i, (int)n);
  }
  g_strfreev(l);
  g_free(s);
  if (!ok) {
    cats_pdf_free(f.pdf);
    return 0;
  }
  return flow_end(j, &f);
}

/* ---- Markdown */
static GArray *md_inline(const char *s)
{
  GArray *a = g_array_new(FALSE, FALSE, sizeof(BpCh));
  int style = F_REG;
  while (*s) {
    if (*s == '\\' && s[1] && strchr("\\`*_{}[]()#+-.!|", s[1])) s++;
    else if (style != F_MONO && (!strncmp(s, "**", 2) || !strncmp(s, "__", 2))) {
      style = style == F_BOLD ? F_REG : F_BOLD;
      s += 2;
      continue;
    }
    else if (*s == '`') {
      style = style == F_MONO ? F_REG : F_MONO;
      s++;
      continue;
    }
    else if (style != F_MONO && *s == '*' && s[1] && s[1] != ' ') {
      s++;
      continue;
    }
    else if (style != F_MONO && *s == '*') {
      s++;
      continue;
    }
    else if (style != F_MONO && (*s == '[' || (*s == '!' && s[1] == '['))) { /* [text](url) */
      const char *b = strchr(s, '['), *e = strstr(b, "]("), *z = e ? strchr(e, ')') : NULL;
      if (z && !memchr(b, '\n', (gsize)(z - b))) {
        for (const char *q = b + 1; q < e; q = g_utf8_next_char(q)) {
          BpCh c = {g_utf8_get_char(q), (guint8)style, *s != '!'};
          g_array_append_val(a, c);
        }
        s = z + 1;
        continue;
      }
    }
    BpCh c = {g_utf8_get_char(s), (guint8)style, FALSE};
    if (c.u != '\r') g_array_append_val(a, c);
    s = g_utf8_next_char(s);
  }
  return a;
}
static void md_flush(BpFlow *f, GString *p, double indent)
{
  if (!p->len) return;
  GArray *a = md_inline(p->str);
  flow_para(f, a, f->fs, indent, NULL, f->fs * 0.7);
  g_array_free(a, TRUE);
  p->len = 0;
  p->str[0] = 0;
}
static int t_md2pdf(BpJob *j)
{
  BpFlow f;
  char *s = bp_text_utf8(j->in[0].data, j->in[0].size), **l = g_strsplit(s, "\n", -1);
  flow_begin(&f, j);
  GString *p = g_string_new(NULL);
  gboolean code = FALSE;
  for (int i = 0; l[i]; i++) {
    char *t = l[i];
    gsize n = strlen(t);
    if (n && t[n - 1] == '\r') t[--n] = 0;
    int ind = 0;
    while (*t == ' ' || *t == '\t') {
      ind += *t == '\t' ? 4 : 1;
      t++;
    }
    if (!strncmp(t, "```", 3) || !strncmp(t, "~~~", 3)) {
      md_flush(&f, p, 0);
      code = !code;
      if (!code) f.y -= f.fs * 0.7;
      continue;
    }
    if (code) {
      flow_str(&f, l[i], F_MONO, f.fs * 0.9, f.fs * 1.2, NULL, -f.fs * 0.15);
      continue;
    }
    if (!*t) {
      md_flush(&f, p, 0);
      continue;
    }
    int h = 0;
    while (t[h] == '#') h++;
    if (h && h < 7 && t[h] == ' ') {
      md_flush(&f, p, 0);
      GArray *a = md_inline(t + h + 1);
      flow_heading(&f, a, h);
      g_array_free(a, TRUE);
      continue;
    }
    if (strlen(t) >= 3 && strspn(t, "-*_ ") == strlen(t)) {
      md_flush(&f, p, 0);
      flow_rule(&f);
      continue;
    }
    char num[16] = "";
    int d = (int)strspn(t, "0123456789");
    if (d && d < 9 && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ') {
      snprintf(num, sizeof num, "%.*s.", d, t);
      d += 2;
    }
    else if ((*t == '-' || *t == '*' || *t == '+') && t[1] == ' ') {
      strcpy(num, "•");
      d = 2;
    }
    else d = 0;
    if (d) {
      md_flush(&f, p, 0);
      const char *x = t + d;
      if (!strncmp(x, "[ ] ", 4)) {
        strcpy(num, "☐");
        x += 4;
      }
      else if (!strncmp(x, "[x] ", 4)) {
        strcpy(num, "☑");
        x += 4;
      }
      GArray *a = md_inline(x);
      flow_para(&f, a, f.fs, f.fs * (1.8 + ind / 2 * 1.2), num, 0);
      g_array_free(a, TRUE);
      if (!l[i + 1] || !*l[i + 1]) f.y -= f.fs * 0.5;
      continue;
    }
    if (*t == '>') {
      md_flush(&f, p, 0);
      GArray *a = md_inline(t + 1 + (t[1] == ' '));
      flow_para(&f, a, f.fs, f.fs * 1.5, "│", 0);
      g_array_free(a, TRUE);
      continue;
    }
    if (*t == '|') {
      GPtrArray *rows = g_ptr_array_new();
      md_flush(&f, p, 0);
      for (; l[i] && l[i][strspn(l[i], " ")] == '|'; i++) {
        if (strspn(l[i], "|-: \r") == strlen(l[i])) continue;
        GPtrArray *row = g_ptr_array_new();
        char **c = g_strsplit(strchr(l[i], '|') + 1, "|", -1);
        for (int k = 0; c[k] && (c[k + 1] || *g_strstrip(c[k])); k++) g_ptr_array_add(row, g_strdup(g_strstrip(c[k])));
        g_strfreev(c);
        g_ptr_array_add(rows, row);
      }
      i--;
      flow_table(&f, rows, TRUE);
      bp_rows_free(rows);
      continue;
    }
    if (p->len) {
      const char *last = p->str + p->len - 1;
      if (!(*last & 0x80)) g_string_append_c(p, ' ');
    }
    g_string_append(p, t);
    if (n >= 2 && l[i][n - 1] == ' ' && l[i][n - 2] == ' ') g_string_append_c(p, '\n');
  }
  md_flush(&f, p, 0);
  g_string_free(p, TRUE);
  g_strfreev(l);
  g_free(s);
  return flow_end(j, &f);
}

/* ---- HTML (text, headings, lists, tables; no style sheets) */
static void flow_image(BpFlow *f, const guint8 *d, gsize n)
{
  int w, h;
  guint num = bp_image_embed(f->pdf, d, n, &w, &h);
  if (!num) return;
  double k = MIN(MIN(0.75, (f->W - 2 * f->m) / w), (f->H - 2 * f->m) / h);
  if (f->y - h * k < f->m && f->c->len) flow_page(f);
  flow_mark(f);
  char nm[16];
  snprintf(nm, sizeof nm, "I%d", f->nimg++);
  pdf__dset(f->xo, nm, bp_ref(f->pdf, num));
  g_string_append(f->c, "q ");
  bp_ops(f->c, "cm", 6, w * k, 0.0, 0.0, h * k, f->m, f->y - h * k);
  g_string_append_printf(f->c, "/%s Do Q\n", nm);
  f->y -= h * k + f->fs * 0.6;
}
static void bp_path_join(char *out, gsize cap, const char *base, const char *rel) /* directory of base + rel, with ".." */
{
  char t[1024];
  const char *s = strrchr(base, '/');
  snprintf(t, sizeof t, "%.*s%s", s ? (int)(s - base + 1) : 0, base, rel);
  char *up;
  while ((up = strstr(t, "../"))) {
    char *q = up - 1;
    if (up == t) {
      memmove(t, up + 3, strlen(up + 3) + 1);
      continue;
    }
    while (q > t && q[-1] != '/') q--;
    memmove(q, up + 3, strlen(up + 3) + 1);
  }
  g_strlcpy(out, t[0] == '.' && t[1] == '/' ? t + 2 : t, cap);
}
/* a link inside an archive: base's directory + href without "?query", percent-decoded. *frag: after '#', or NULL (g_free) */
static void bp_href(char *out, gsize cap, const char *base, const char *href, char **frag)
{
  char t[1024];
  gsize n = 0;
  const char *h = href;
  if (frag) *frag = NULL;
  for (; *h && *h != '#' && *h != '?' && n + 1 < sizeof t; h++) {
    if (*h == '%' && g_ascii_isxdigit(h[1]) && g_ascii_isxdigit(h[2])) {
      t[n++] = (char)(g_ascii_xdigit_value(h[1]) << 4 | g_ascii_xdigit_value(h[2]));
      h += 2;
    }
    else t[n++] = *h;
  }
  t[n] = 0;
  if (frag) {
    const char *x = strchr(href, '#');
    if (x && x[1]) *frag = g_strdup(x + 1);
  }
  if (!n) g_strlcpy(out, base, cap); /* "#id": the same part */
  else bp_path_join(out, cap, base, t);
}
static char *bp_href_key(const char *base, const char *href) /* "part" or "part#id" (g_free) */
{
  char p[1024], *frag;
  bp_href(p, sizeof p, base, href, &frag);
  char *k = frag ? g_strdup_printf("%s#%s", p, frag) : g_strdup(p);
  g_free(frag);
  return k;
}
static void flow_html(BpFlow *f, const char *html, const BpUnzip *zip, const char *base)
{
  BpXml x = {0};
  GArray *t = g_array_new(FALSE, FALSE, sizeof(BpCh));
  int bold = 0, mono = 0, pre = 0, head = 0, skip = 0, depth = 0, link = 0, ruby = 0, ev;
  int cnt[16] = {0};
  gboolean ol[16] = {0}, li = FALSE;
  GPtrArray *rows = NULL;
  GString *cell = NULL;
  x.p = html;
#define FLUSH() do { \
    while (t->len && g_array_index(t, BpCh, t->len - 1).u == ' ') t->len--; \
    if (t->len) { \
      if (head) flow_heading(f, t, head); \
      else if (li) { char b[16]; int q = CLAMP(depth, 1, 15); if (ol[q]) snprintf(b, sizeof b, "%d.", ++cnt[q]); else strcpy(b, "•"); flow_para(f, t, f->fs, f->fs * (0.6 + 1.3 * q), b, f->fs * 0.15); li = FALSE; } \
      else flow_para(f, t, pre ? f->fs * 0.9 : f->fs, depth * f->fs * 1.3, NULL, pre ? 0 : f->fs * 0.6); \
      t->len = 0; } } while (0)
  while ((ev = bp_xml_next(&x))) {
    if (ev == 2) {
      if (skip || ruby) continue;
      if (rows) {
        if (cell) g_string_append(cell, x.text->str);
        continue;
      }
      for (const char *p = x.text->str; *p; p = g_utf8_next_char(p)) {
        BpCh c = {g_utf8_get_char(p), (guint8)(mono || pre ? F_MONO : bold ? F_BOLD : F_REG), link > 0};
        if (!pre && c.u && c.u < 128 && strchr(" \t\r\n", (int)c.u)) {
          c.u = ' ';
          if (!t->len || g_array_index(t, BpCh, t->len - 1).u == ' ' || g_array_index(t, BpCh, t->len - 1).u == '\n') continue;
        }
        if (c.u == '\r') continue;
        g_array_append_val(t, c);
      }
      continue;
    }
    char g[40];
    for (int i = 0; i < 40; i++) g[i] = (char)(x.tag[i] >= 'A' && x.tag[i] <= 'Z' ? x.tag[i] + 32 : x.tag[i]);
    int d = x.close ? -1 : x.self ? 0 : 1;
#define IS(n) (!strcmp(g, n))
    if (f->pend && !x.close && !skip) { /* where links of the table of contents go */
      char *id = bp_xml_attr(&x, "id");
      if (!id && IS("a")) id = bp_xml_attr(&x, "name");
      if (id && *id) g_ptr_array_add(f->pend, g_strdup_printf("%s#%s", base, id));
      g_free(id);
    }
    if (IS("rt") || IS("rp")) ruby = MAX(0, ruby + d); /* the reading of ruby is not printed after the text */
    else if (IS("ruby") && d < 0) ruby = 0;
    else if (IS("script") || IS("style") || IS("title") || IS("noscript") || IS("template")) {
      skip = MAX(0, skip + d);
      if (d > 0 && (IS("script") || IS("style"))) {
        char e[16];
        snprintf(e, sizeof e, "</%s", g);
        const char *q = strstr(x.p, e);
        if (q) x.p = q;
      }
    }
    else if (IS("b") || IS("strong")) bold = MAX(0, bold + d);
    else if (IS("code") || IS("tt") || IS("kbd")) mono = MAX(0, mono + d);
    else if (IS("a")) link = MAX(0, link + d);
    else if (IS("br")) {
      BpCh c = {'\n', F_REG, FALSE};
      if (t->len) g_array_append_val(t, c);
    }
    else if (IS("table")) {
      if (d > 0 && !rows) {
        FLUSH();
        rows = g_ptr_array_new();
      }
      else if (d < 0 && rows) {
        flow_table(f, rows, FALSE);
        bp_rows_free(rows);
        rows = NULL;
        if (cell) {
          g_string_free(cell, TRUE);
          cell = NULL;
        }
      }
    } else if (rows) {
      if (IS("tr") && d > 0) g_ptr_array_add(rows, g_ptr_array_new());
      else if (IS("td") || IS("th")) {
        if (d > 0) {
          if (cell) g_string_free(cell, TRUE);
          cell = g_string_new(NULL);
        }
        else if (cell && rows->len) {
          char *s = g_string_free(cell, FALSE);
          cell = NULL;
          g_ptr_array_add(g_ptr_array_index(rows, rows->len - 1), g_strdup(g_strstrip(s)));
          g_free(s);
        }
      }
    }
    else if (IS("pre")) {
      FLUSH();
      pre = MAX(0, pre + d);
    }
    else if (g[0] == 'h' && g[1] >= '1' && g[1] <= '6' && !g[2]) {
      FLUSH();
      head = d > 0 ? g[1] - '0' : 0;
    }
    else if (IS("ul") || IS("ol")) {
      FLUSH();
      depth = MAX(0, depth + d);
      if (d > 0 && depth < 16) {
        ol[depth] = g[0] == 'o';
        cnt[depth] = 0;
      }
    }
    else if (IS("li")) {
      FLUSH();
      li = d > 0;
    }
    else if (IS("blockquote") || IS("dd")) {
      FLUSH();
      depth = MAX(0, depth + d);
    }
    else if (IS("hr")) {
      FLUSH();
      flow_rule(f);
    }
    else if ((IS("img") || IS("image")) && zip) {
      char *src = bp_xml_attr(&x, "src"), path[1024];
      if (!src) src = bp_xml_attr(&x, "xlink:href");
      if (src) {
        gsize n;
        FLUSH();
        bp_href(path, sizeof path, base, src, NULL);
        char *b = bp_unzip_get(zip, path, &n);
        if (b) flow_image(f, (guint8 *)b, n);
        g_free(b);
      }
      g_free(src);
    }
    else if (IS("p") || IS("div") || IS("section") || IS("article") || IS("header") || IS("footer") || IS("dt") || IS("dl") || IS("body") || IS("main") || IS("figure") || IS("figcaption") || IS("nav") || IS("form")) {
      if (!(li && !t->len)) FLUSH();
    }
#undef IS
  }
  FLUSH();
#undef FLUSH
  if (rows) bp_rows_free(rows);
  if (cell) g_string_free(cell, TRUE);
  g_array_free(t, TRUE);
  bp_xml_end(&x);
}
static int t_html2pdf(BpJob *j)
{
  BpFlow f;
  char *s = bp_text_utf8(j->in[0].data, j->in[0].size);
  flow_begin(&f, j);
  flow_html(&f, s, NULL, "");
  g_free(s);
  return flow_end(j, &f);
}
/* ---- EPUB 2 and 3: the spine in order, the table of contents as bookmarks, title and author */
static gboolean bp_is_epub(const guint8 *d, gsize n)
{
  BpUnzip z;
  gsize len = 0;
  char *m = bp_unzip_open(&z, d, n) ? bp_unzip_get(&z, "mimetype", &len) : NULL;
  gboolean r = m && g_str_has_prefix(g_strstrip(m), "application/epub+zip");
  g_free(m);
  return r;
}
static const char *bp_local(const char *tag) { /* without the namespace prefix */
  const char *c = strchr(tag, ':');
  return c ? c + 1 : tag;
}
static gboolean bp_word_in(const char *list, const char *w) /* "a b c" contains w */
{
  gsize n = strlen(w);
  for (const char *p = list; p && (p = strstr(p, w)); p += n) if ((p == list || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return TRUE;
  return FALSE;
}
/* EPUB 3 nav (<nav epub:type="toc">) or EPUB 2 NCX: entries as BpMark with uri = "part#id" */
static void epub_toc(const char *doc, const char *base, gboolean ncx, GArray *out)
{
  BpXml x = {0};
  GString *t = g_string_new(NULL);
  int ev, depth = 0, in = 0, ign = 0, nav = 0, toc = 0;
  char *href = NULL;
  x.p = doc;
  while ((ev = bp_xml_next(&x)) && out->len < 5000) {
    const char *g = bp_local(x.tag);
    if (ev == 2) {
      if (in && !ign) g_string_append(t, x.text->str);
      continue;
    }
    if (ncx) {
      if (!strcmp(g, "navMap")) toc = !x.close;
      else if (!toc) continue;
      else if (!strcmp(g, "navPoint") && !x.self) depth += x.close ? -1 : 1;
      else if (!strcmp(g, "text")) {
        in = !x.close;
        if (in) {
          t->len = 0;
          t->str[0] = 0;
        }
      }
      else if (!strcmp(g, "content") && !x.close) {
        char *src = bp_xml_attr(&x, "src");
        if (src) {
          BpMark m = {MAX(depth - 1, 0), g_strdup(g_strstrip(t->str)), -1, bp_href_key(base, src)};
          g_array_append_val(out, m);
        }
        g_free(src);
      }
      continue;
    }
    if (!strcmp(g, "nav")) {
      if (x.close) {
        if (nav && !--nav && toc) break;
        continue;
      }
      char *ty = bp_xml_attr(&x, "epub:type");
      if (!ty) ty = bp_xml_attr(&x, "role");
      gboolean is = ty && (bp_word_in(ty, "toc") || bp_word_in(ty, "doc-toc")), plain = !ty || !*g_strstrip(ty);
      g_free(ty);
      if (nav) nav++;
      else if (is || (plain && !out->len)) { /* landmarks and page lists are no contents; a nav without a type may be */
        for (guint i = 0; is && i < out->len; i++) {
          g_free(g_array_index(out, BpMark, i).title);
          g_free(g_array_index(out, BpMark, i).uri);
        }
        if (is) g_array_set_size(out, 0);
        nav = 1;
        toc = is;
      }
      continue;
    }
    if (!nav) continue;
    if (!strcmp(g, "ol") || !strcmp(g, "ul")) depth = MAX(0, depth + (x.close ? -1 : x.self ? 0 : 1));
    else if (!strcmp(g, "a") || !strcmp(g, "span")) { /* in: 1 inside a link, 2 inside the label of a group */
      int kind = g[0] == 'a' ? 1 : 2;
      if (!x.close && !x.self && (!in || (in == 2 && kind == 1))) {
        g_free(href);
        href = kind == 1 ? bp_xml_attr(&x, "href") : NULL;
        if (!in) {
          t->len = 0;
          t->str[0] = 0;
        }
        in = kind;
      }
      else if (x.close && in == kind) {
        char *s = g_strdup(g_strstrip(t->str));
        if (*s) {
          BpMark m = {MAX(depth - 1, 0), s, -1, href ? bp_href_key(base, href) : NULL};
          g_array_append_val(out, m);
        }
        else g_free(s);
        g_free(href);
        href = NULL;
        in = 0;
      }
    }
    else if (in && (!strcmp(g, "rt") || !strcmp(g, "rp"))) ign = MAX(0, ign + (x.close ? -1 : x.self ? 0 : 1));
  }
  g_free(href);
  g_string_free(t, TRUE);
  bp_xml_end(&x);
}
/* an EPUB with DRM cannot be read; the obfuscation of fonts is no obstacle */
static gboolean epub_drm(const BpUnzip *z)
{
  char *e = bp_unzip_get(z, "META-INF/encryption.xml", NULL);
  gboolean r = FALSE;
  BpXml x = {0};
  x.p = e ? e : "";
  while (!r && bp_xml_next(&x)) if (!x.close && !strcmp(bp_local(x.tag), "EncryptionMethod")) {
      char *a = bp_xml_attr(&x, "Algorithm");
      r = a && strcmp(a, "http://www.idpf.org/2008/embedding") && strcmp(a, "http://ns.adobe.com/pdf/enc#RC");
      g_free(a);
    }
  bp_xml_end(&x);
  g_free(e);
  return r;
}
static int t_epub2pdf(BpJob *j)
{
  BpUnzip z;
  char *ct = bp_unzip_open(&z, j->in[0].data, j->in[0].size) ? bp_unzip_get(&z, "META-INF/container.xml", NULL) : NULL, *opf = NULL, *path = NULL;
  BpXml x = {0};
  if (ct) {
    x.p = ct;
    while (bp_xml_next(&x)) if (!x.close && !strcmp(bp_local(x.tag), "rootfile") && !path) path = bp_xml_attr(&x, "full-path");
    bp_xml_end(&x);
  }
  g_free(ct);
  if (path) opf = bp_unzip_get(&z, path, NULL);
  if (!opf) {
    g_free(path);
    return bp_fail(j, "This file could not be read as an EPUB");
  }
  if (epub_drm(&z)) {
    g_free(path);
    g_free(opf);
    return bp_fail(j, "This EPUB is protected by DRM and cannot be converted");
  }
  /* the package: metadata, manifest (id -> href, type) and spine */
  GHashTable *href = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free), *type = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GPtrArray *spine = g_ptr_array_new_with_free_func(g_free);
  char *title = NULL, *author = NULL, *lang = NULL, *nav = NULL, *ncx_id = NULL, *cover = NULL, *cover_id = NULL, **want = NULL;
  int ev;
  x.p = opf;
  while ((ev = bp_xml_next(&x))) {
    const char *g = bp_local(x.tag);
    if (ev == 2) {
      if (want && !*want && *g_strstrip(x.text->str)) *want = g_strdup(x.text->str);
      continue;
    }
    want = NULL;
    if (x.close) continue;
    if (!strcmp(g, "title")) want = &title;
    else if (!strcmp(g, "creator")) want = &author;
    else if (!strcmp(g, "language")) want = &lang;
    else if (!strcmp(g, "meta")) {
      char *n = bp_xml_attr(&x, "name");
      if (n && !strcmp(n, "cover") && !cover_id) cover_id = bp_xml_attr(&x, "content");
      g_free(n);
    }
    else if (!strcmp(g, "item")) {
      char *id = bp_xml_attr(&x, "id"), *h = bp_xml_attr(&x, "href"), *mt = bp_xml_attr(&x, "media-type"), *pr = bp_xml_attr(&x, "properties");
      if (id && h) {
        char full[1024];
        bp_href(full, sizeof full, path, h, NULL);
        if (pr && bp_word_in(pr, "nav") && !nav) nav = g_strdup(full);
        if (pr && bp_word_in(pr, "cover-image") && !cover) cover = g_strdup(full);
        g_hash_table_insert(href, g_strdup(id), g_strdup(full));
        g_hash_table_insert(type, g_strdup(id), g_strdup(mt ? mt : ""));
      }
      g_free(id);
      g_free(h);
      g_free(mt);
      g_free(pr);
    }
    else if (!strcmp(g, "spine")) ncx_id = bp_xml_attr(&x, "toc");
    else if (!strcmp(g, "itemref")) {
      char *id = bp_xml_attr(&x, "idref");
      if (id) g_ptr_array_add(spine, id);
    }
  }
  bp_xml_end(&x);
  g_free(opf);
  if (!cover && cover_id && g_hash_table_lookup(href, cover_id)) cover = g_strdup(g_hash_table_lookup(href, cover_id));
  if (!ncx_id) { /* EPUB 2 without spine toc="": the item of that type */
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, type);
    while (g_hash_table_iter_next(&it, &k, &v)) if (!strcmp(v, "application/x-dtbncx+xml")) ncx_id = g_strdup(k);
  }
  BpFlow f;
  int n = 0, ok = 1;
  flow_begin(&f, j);
  f.anchors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  f.pend = g_ptr_array_new();
  for (guint i = 0; i < spine->len && ok; i++) {
    const char *id = g_ptr_array_index(spine, i), *full = g_hash_table_lookup(href, id), *mt = g_hash_table_lookup(type, id);
    gsize len = 0;
    char *s = full ? bp_unzip_get(&z, full, &len) : NULL;
    if (s) {
      if (!n && cover) { /* the cover picture, unless the first part shows it */
        const char *b = bp_basename(cover);
        if (!strstr(s, b)) {
          gsize cn = 0;
          char *im = bp_unzip_get(&z, cover, &cn);
          if (im) flow_image(&f, (guint8 *)im, cn);
          g_free(im);
          if (f.c->len) flow_page(&f);
        }
      }
      if (n++ && f.c->len) flow_page(&f);
      g_ptr_array_add(f.pend, g_strdup(full));
      if (mt && g_str_has_prefix(mt, "image/")) flow_image(&f, (guint8 *)s, len);
      else {
        char *u = bp_text_utf8((guint8 *)s, len);
        flow_html(&f, u, &z, full);
        g_free(u);
      }
      g_free(s);
    }
    ok = bp_step(j, (int)i + 1, (int)spine->len + 1);
  }
  /* bookmarks from the table of contents */
  BpWOpt o = {0};
  GArray *marks = bp_marks_new();
  const char *tp = nav ? nav : ncx_id ? g_hash_table_lookup(href, ncx_id) : NULL;
  char *tdoc = ok && tp ? bp_unzip_get(&z, tp, NULL) : NULL;
  if (tdoc) epub_toc(tdoc, tp, !nav, marks);
  g_free(tdoc);
  flow_mark(&f);
  int np = (int)f.pdf->pages->len + (f.c->len ? 1 : 0);
  for (guint i = 0; i < marks->len; i++) {
    BpMark *m = &g_array_index(marks, BpMark, i);
    gpointer pg = m->uri ? g_hash_table_lookup(f.anchors, m->uri) : NULL;
    char *h = m->uri ? strchr(m->uri, '#') : NULL;
    if (!pg && h) { /* an anchor that was not found: the start of its part */
      *h = 0;
      pg = g_hash_table_lookup(f.anchors, m->uri);
    }
    g_free(m->uri);
    m->uri = NULL;
    m->page = pg ? MIN(GPOINTER_TO_INT(pg), np) - 1 : -1;
  }
  for (int i = (int)marks->len - 2; i >= 0; i--) { /* a group heading without a link: where its first entry is */
    BpMark *m = &g_array_index(marks, BpMark, i), *nx = m + 1;
    if (m->page < 0 && nx->level > m->level) m->page = nx->page;
  }
  guint kept = 0;
  for (guint i = 0; i < marks->len; i++) {
    BpMark *m = &g_array_index(marks, BpMark, i);
    if (m->page >= 0) g_array_index(marks, BpMark, kept++) = *m;
    else g_free(m->title);
  }
  g_array_set_size(marks, kept);
  if (marks->len) {
    o.marks = marks;
    pdf__dset(f.pdf->root, "PageMode", bp_name(f.pdf, "UseOutlines"));
  }
  /* title, author, language */
  if (title || author) {
    PObj *in = bp_dict(f.pdf);
    if (title) pdf__dset(in, "Title", bp_str(f.pdf, g_strstrip(title)));
    if (author) pdf__dset(in, "Author", bp_str(f.pdf, g_strstrip(author)));
    pdf__dset(f.pdf->trailer, "Info", bp_ref(f.pdf, pdf__add_obj(f.pdf, in)));
  }
  if (lang) pdf__dset(f.pdf->root, "Lang", bp_str(f.pdf, g_strstrip(lang)));
  if (n == 0 && ok) ok = bp_fail(j, "This file could not be read as an EPUB");
  g_hash_table_destroy(f.anchors);
  g_ptr_array_free(f.pend, TRUE);
  f.anchors = NULL;
  f.pend = NULL;
  g_hash_table_destroy(href);
  g_hash_table_destroy(type);
  g_ptr_array_free(spine, TRUE);
  g_free(path);
  g_free(title);
  g_free(author);
  g_free(lang);
  g_free(nav);
  g_free(ncx_id);
  g_free(cover);
  g_free(cover_id);
  if (!ok) {
    bp_marks_free(marks);
    g_string_free(f.c, TRUE);
    cats_pdf_free(f.pdf);
    return 0;
  }
  int r = flow_end_opt(j, &f, &o);
  bp_marks_free(marks);
  return r;
}

/* ---- Word and PowerPoint: the text with headings, lists, tables and pictures; the page layout is not reproduced */
static void flow_office(BpFlow *f, const char *xml, const BpUnzip *zip, const char *part)
{
  BpXml x = {0};
  GArray *t = g_array_new(FALSE, FALSE, sizeof(BpCh));
  GPtrArray *rows = NULL;
  GString *cell = NULL;
  int ev, head = 0, tbl = 0;
  gboolean bold = FALSE, list = FALSE, in_t = FALSE, title = FALSE;
  char rels[600], *rx;
  const char *b = strrchr(part, '/');
  snprintf(rels, sizeof rels, "%.*s/_rels/%s.rels", b ? (int)(b - part) : 0, part, b ? b + 1 : part);
  rx = bp_unzip_get(zip, rels, NULL);
  x.p = xml;
  while ((ev = bp_xml_next(&x))) {
    const char *c = strchr(x.tag, ':'), *g = c ? c + 1 : x.tag;
    if (ev == 2) {
      if (!in_t) continue;
      if (cell) g_string_append(cell, x.text->str);
      else for (const char *p = x.text->str; *p; p = g_utf8_next_char(p)) {
          BpCh ch = {g_utf8_get_char(p), (guint8)(bold ? F_BOLD : F_REG), FALSE};
          g_array_append_val(t, ch);
        }
      continue;
    }
    gboolean open = !x.close;
    if (!strcmp(g, "t")) in_t = open && !x.self;
    else if (!strcmp(g, "p")) {
      if (open) {
        head = 0;
        list = FALSE;
        bold = FALSE;
        if (x.self && !tbl) f->y -= f->fs * 0.8;
      }
      else if (cell) g_string_append_c(cell, '\n');
      else if (!t->len) f->y -= f->fs * 0.8;
      else {
        if (head || title) flow_heading(f, t, head ? head : 1);
        else flow_para(f, t, f->fs, list ? f->fs * 1.8 : 0, list ? "•" : NULL, f->fs * 0.35);
        t->len = 0;
      }
    }
    else if (!strcmp(g, "pStyle") && open) {
      char *v = bp_xml_attr(&x, "w:val");
      if (v) {
        if (!g_ascii_strcasecmp(v, "Title")) head = 1;
        else if (!strncmp(v, "Heading", 7) || !strncmp(v, "heading", 7)) head = CLAMP(atoi(v + 7), 1, 6);
        else if (*v >= '1' && *v <= '6' && !v[1]) head = *v - '0';
      }
      g_free(v);
    }
    else if (!strcmp(g, "ph") && open) {
      char *v = bp_xml_attr(&x, "type");
      if (v && strstr(v, "itle")) title = TRUE;
      g_free(v);
    }
    else if (!strcmp(g, "sp")) title = FALSE;
    else if (!strcmp(g, "numPr") && open) list = TRUE;
    else if (!strcmp(g, "r") && open) bold = FALSE;
    else if (!strcmp(g, "b") && open) {
      char *v = bp_xml_attr(&x, "w:val");
      bold = !(v && (*v == '0' || !strcmp(v, "false")));
      g_free(v);
    }
    else if (!strcmp(g, "rPr") && open) {
      char *v = bp_xml_attr(&x, "b");
      if (v && *v == '1') bold = TRUE;
      g_free(v);
    }
    else if ((!strcmp(g, "tab") || !strcmp(g, "br")) && open) {
      char *v = bp_xml_attr(&x, "w:type");
      if (v && !strcmp(v, "page") && !cell) {
        if (t->len) {
          flow_para(f, t, f->fs, 0, NULL, 0);
          t->len = 0;
        }
        if (f->c->len) flow_page(f);
      }
      else if (!cell) {
        /* a tab before any text is a tab stop definition */ BpCh ch = {g[0] == 't' ? '\t' : '\n', F_REG, FALSE};
        if (t->len || g[0] != 't') g_array_append_val(t, ch);
      }
      g_free(v);
    }
    else if (!strcmp(g, "tbl")) {
      tbl += open ? 1 : -1;
      if (open && tbl == 1) rows = g_ptr_array_new();
      if (!open && tbl == 0 && rows) {
        flow_table(f, rows, FALSE);
        bp_rows_free(rows);
        rows = NULL;
      }
    }
    else if (!strcmp(g, "tr") && rows && open && tbl == 1) g_ptr_array_add(rows, g_ptr_array_new());
    else if (!strcmp(g, "tc") && rows && tbl == 1) {
      if (open) cell = g_string_new(NULL);
      else if (cell && rows->len) {
        char *s = g_string_free(cell, FALSE);
        cell = NULL;
        g_ptr_array_add(g_ptr_array_index(rows, rows->len - 1), g_strdup(g_strstrip(s)));
        g_free(s);
      }
    }
    else if (!strcmp(g, "blip") && open && rx && !cell) {
      char *id = bp_xml_attr(&x, "r:embed");
      BpXml r = {0};
      r.p = rx;
      while (id && bp_xml_next(&r)) {
        char *i = r.close ? NULL : bp_xml_attr(&r, "Id"), *tg = i && !strcmp(i, id) ? bp_xml_attr(&r, "Target") : NULL, path[1024];
        g_free(i);
        if (!tg) continue;
        gsize n;
        bp_path_join(path, sizeof path, part, tg);
        char *d = bp_unzip_get(zip, tg[0] == '/' ? tg + 1 : path, &n);
        if (d) {
          if (t->len) {
            flow_para(f, t, f->fs, 0, NULL, 0);
            t->len = 0;
          }
          flow_image(f, (guint8 *)d, n);
        }
        g_free(d);
        g_free(tg);
        break;
      }
      bp_xml_end(&r);
      g_free(id);
    }
  }
  if (rows) bp_rows_free(rows);
  if (cell) g_string_free(cell, TRUE);
  g_array_free(t, TRUE);
  g_free(rx);
  bp_xml_end(&x);
}
static char *xlsx_text(BpXml *x, const char *end) /* concatenates <t> up to the closing tag */
{
  GString *s = g_string_new(NULL);
  gboolean in = FALSE, ruby = FALSE;
  int ev;
  while ((ev = bp_xml_next(x))) {
    if (ev == 2) {
      if (in && !ruby) g_string_append(s, x->text->str);
      continue;
    }
    if (!strcmp(x->tag, "rPh")) ruby = !x->close; /* furigana */
    if (!strcmp(x->tag, "t") || !strcmp(x->tag, "v")) in = !x->close && !x->self;
    if (x->close && !strcmp(x->tag, end)) break;
  }
  return g_string_free(s, FALSE);
}
static int t_office2pdf(BpJob *j)
{
  BpUnzip z;
  BpFlow f;
  char *s, name[80];
  if (!bp_unzip_open(&z, j->in[0].data, j->in[0].size)) return bp_fail(j, "Not a docx / xlsx / pptx file (the old doc / xls / ppt formats are not supported)");
  flow_begin(&f, j);
  if ((s = bp_unzip_get(&z, "word/document.xml", NULL))) {
    flow_office(&f, s, &z, "word/document.xml");
    g_free(s);
  }
  else if ((s = bp_unzip_get(&z, "ppt/slides/slide1.xml", NULL))) {
    for (int i = 1; s; i++) {
      if (i > 1 && f.c->len) flow_page(&f);
      snprintf(name, sizeof name, "ppt/slides/slide%d.xml", i);
      flow_office(&f, s, &z, name);
      g_free(s);
      snprintf(name, sizeof name, "ppt/slides/slide%d.xml", i + 1);
      s = bp_unzip_get(&z, name, NULL);
    }
  } else if ((s = bp_unzip_get(&z, "xl/worksheets/sheet1.xml", NULL))) {
    GPtrArray *ss = g_ptr_array_new_with_free_func(g_free);
    char *st = bp_unzip_get(&z, "xl/sharedStrings.xml", NULL);
    BpXml x = {0};
    if (st) {
      x.p = st;
      while (bp_xml_next(&x)) if (!strcmp(x.tag, "si") && !x.close && x.attr) {
          g_ptr_array_add(ss, x.self ? g_strdup("") : xlsx_text(&x, "si"));
          x.tag[0] = 0;
        }
      bp_xml_end(&x);
    }
    for (int i = 1; s; i++) {
      GPtrArray *rows = g_ptr_array_new();
      memset(&x, 0, sizeof x);
      x.p = s;
      int ev;
      while ((ev = bp_xml_next(&x))) {
        if (ev != 1 || x.close) continue;
        if (!strcmp(x.tag, "row")) g_ptr_array_add(rows, g_ptr_array_new());
        else if (!strcmp(x.tag, "c") && rows->len) {
          GPtrArray *row = g_ptr_array_index(rows, rows->len - 1);
          char *r = bp_xml_attr(&x, "r"), *t = bp_xml_attr(&x, "t"), *v = x.self ? g_strdup("") : xlsx_text(&x, "c");
          guint col = 0;
          for (char *q = r; q && *q >= 'A' && *q <= 'Z'; q++) col = col * 26 + (guint)(*q - 'A' + 1);
          while (col && row->len + 1 < col && row->len < 60) g_ptr_array_add(row, g_strdup(""));
          if (t && !strcmp(t, "s")) {
            guint k = (guint)atoi(v);
            g_free(v);
            v = g_strdup(k < ss->len ? g_ptr_array_index(ss, k) : "");
          }
          g_ptr_array_add(row, v);
          g_free(r);
          g_free(t);
        }
      }
      bp_xml_end(&x);
      if (i > 1 && f.c->len) flow_page(&f);
      flow_table(&f, rows, FALSE);
      bp_rows_free(rows);
      g_free(s);
      snprintf(name, sizeof name, "xl/worksheets/sheet%d.xml", i + 1);
      s = bp_unzip_get(&z, name, NULL);
    }
    g_ptr_array_free(ss, TRUE);
    g_free(st);
  } else {
    cats_pdf_free(f.pdf);
    return bp_fail(j, "Not a docx, xlsx or pptx file");
  }
  return flow_end(j, &f);
}
static GPtrArray *bp_csv(const char *s, char sep)
{
  GPtrArray *rows = g_ptr_array_new(), *row = g_ptr_array_new();
  GString *c = g_string_new(NULL);
  gboolean q = FALSE;
  for (;; s++) {
    if (q && *s) {
      if (*s == '"') {
        if (s[1] == '"') {
          g_string_append_c(c, '"');
          s++;
        }
        else q = FALSE;
      }
      else g_string_append_c(c, *s);
      continue;
    }
    if (*s == '"' && !c->len) {
      q = TRUE;
      continue;
    }
    if (*s == '\r') continue;
    if (*s == sep || *s == '\n' || !*s) {
      if (!*s && !c->len && !row->len) break;
      g_ptr_array_add(row, g_strdup(c->str));
      c->len = 0;
      c->str[0] = 0;
      if (*s != sep) {
        g_ptr_array_add(rows, row);
        row = g_ptr_array_new();
      }
      if (!*s) break;
      continue;
    }
    g_string_append_c(c, *s);
  }
  g_ptr_array_free(row, TRUE);
  g_string_free(c, TRUE);
  return rows;
}
static int t_csv2pdf(BpJob *j)
{
  BpFlow f;
  char *s = bp_text_utf8(j->in[0].data, j->in[0].size);
  const char *nl = strchr(s, '\n'), *tab = strchr(s, '\t');
  GPtrArray *rows = bp_csv(s, tab && (!nl || tab < nl) ? '\t' : ',');
  flow_begin(&f, j);
  flow_table(&f, rows, PB(j, "header"));
  bp_rows_free(rows);
  g_free(s);
  return flow_end(j, &f);
}
static int t_json2pdf(BpJob *j)
{
  char *s = bp_text_utf8(j->in[0].data, j->in[0].size);
  GString *o = g_string_new(NULL);
  int d = 0;
  gboolean q = FALSE;
#define NLI() do { g_string_append_c(o, '\n'); for (int i = 0; i < d * 2; i++) g_string_append_c(o, ' '); } while (0)
  for (const char *p = s; *p; p++) {
    if (q) {
      g_string_append_c(o, *p);
      if (*p == '\\' && p[1]) g_string_append_c(o, *++p);
      else if (*p == '"') q = FALSE;
      continue;
    }
    if (g_ascii_isspace(*p)) continue;
    if (*p == '"') q = TRUE;
    if (*p == '}' || *p == ']') {
      d = MAX(0, d - 1);
      if (o->len && o->str[o->len - 1] != '{' && o->str[o->len - 1] != '[') NLI();
    }
    g_string_append_c(o, *p);
    if (*p == '{' || *p == '[') {
      const char *n = p + 1;
      while (g_ascii_isspace(*n)) n++;
      if (*n == '}' || *n == ']') {
        g_string_append_c(o, *n);
        p = n;
        continue;
      }
      d++;
      NLI();
    }
    else if (*p == ',') NLI();
    else if (*p == ':') g_string_append_c(o, ' ');
  }
#undef NLI
  BpFile in = {j->in[0].name, (guint8 *)o->str, o->len};
  const BpFile *old = j->in;
  j->in = &in;
  int r = t_txt2pdf(j);
  j->in = old;
  g_string_free(o, TRUE);
  g_free(s);
  return r;
}

/* ================================================================== from PDF */

typedef struct {
  double x0, x1, y0, y1;
  char *s;
} BpWord; /* a run of text without a wide gap */
static GArray *bp_words(CatsPdf *pdf, int page, double gap) /* gap in text heights */
{
  int n;
  CatsPdfChar *c = cats_pdf_page_text(pdf, page, &n);
  GArray *a = g_array_new(FALSE, FALSE, sizeof(BpWord));
  GString *s = g_string_new(NULL);
  BpWord w = {0};
  for (int i = 0; i <= n; i++) {
    gboolean brk = i == n || (s->len && (c[i].line != c[i - 1].line || c[i].x0 - w.x1 > gap * MAX(c[i].y1 - c[i].y0, 1) || c[i].x0 < w.x0 - 1));
    if (brk && s->len) {
      w.s = g_strdup(g_strstrip(s->str));
      if (*w.s) g_array_append_val(a, w);
      else g_free(w.s);
      s->len = 0;
      s->str[0] = 0;
    }
    if (i == n) break;
    if (!c[i].ch || !g_unichar_validate(c[i].ch) || (c[i].ch < 32)) continue;
    if (!s->len) {
      if (g_unichar_isspace(c[i].ch)) continue;
      w.x0 = c[i].x0;
      w.y0 = c[i].y0;
      w.y1 = c[i].y1;
      w.x1 = c[i].x0;
    }
    else if (c[i].x0 - w.x1 > 0.25 * MAX(c[i].y1 - c[i].y0, 1) && s->str[s->len - 1] != ' ' && c[i].ch != ' ') g_string_append_c(s, ' ');
    g_string_append_unichar(s, c[i].ch);
    if (!g_unichar_isspace(c[i].ch)) w.x1 = c[i].x1;
    w.y0 = MIN(w.y0, c[i].y0);
    w.y1 = MAX(w.y1, c[i].y1);
  }
  g_free(c);
  g_string_free(s, TRUE);
  return a;
}
static int bp_word_cmp(const void *a, const void *b)
{
  const BpWord *p = a, *q = b;
  double cp = (p->y0 + p->y1) / 2, cq = (q->y0 + q->y1) / 2;
  if (cp != cq) return cp < cq ? -1 : 1;
  return p->x0 < q->x0 ? -1 : p->x0 > q->x0;
}
/* the text of a page as rows and columns, from the positions alone */
static GPtrArray *bp_page_table(CatsPdf *pdf, int page)
{
  GArray *w = bp_words(pdf, page, 0.5);
  GPtrArray *rows = g_ptr_array_new();
  BpWord *v = (BpWord *)(void *)w->data;
  int n = (int)w->len;
  if (n) {
    g_array_sort(w, bp_word_cmp);
    int *row = g_new0(int, n), nr = 0;
    double yc = 0, yh = 0;
    for (int i = 0; i < n; i++) {
      double c = (v[i].y0 + v[i].y1) / 2;
      if (i && c - yc > MAX(yh, v[i].y1 - v[i].y0) * 0.6) nr++;
      if (!i || row[i - 1] != nr) {
        yc = c;
        yh = v[i].y1 - v[i].y0;
      }
      row[i] = nr;
    }
    /* columns: overlapping horizontal extents belong together, but only rows with several cells define them */
    GArray *col = g_array_new(FALSE, FALSE, sizeof(double[2]));
    for (int i = 0; i < n; i++) {
      gboolean multi = (i && row[i - 1] == row[i]) || (i + 1 < n && row[i + 1] == row[i]);
      if (!multi) continue;
      double e[2] = {v[i].x0, v[i].x1};
      for (guint k = 0; k < col->len;) {
        double *q = (double *)(void *)col->data + 2 * k;
        if (e[0] < q[1] && q[0] < e[1]) {
          e[0] = MIN(e[0], q[0]);
          e[1] = MAX(e[1], q[1]);
          memmove(q, q + 2, (col->len - k - 1) * 2 * sizeof(double));
          col->len--;
          k = 0;
        } else k++;
      }
      g_array_append_vals(col, e, 1);
    }
    double *q = (double *)(void *)col->data;
    int nc = (int)col->len;
    for (int a = 0; a < nc; a++) for (int b = a + 1; b < nc; b++) if (q[2 * b] < q[2 * a]) {
          double t0 = q[2 * a], t1 = q[2 * a + 1];
          q[2 * a] = q[2 * b];
          q[2 * a + 1] = q[2 * b + 1];
          q[2 * b] = t0;
          q[2 * b + 1] = t1;
        }
    for (int r = 0; r <= nr; r++) {
      GPtrArray *out = g_ptr_array_new();
      for (int i = 0; i < n; i++) {
        if (row[i] != r) continue;
        int c = 0;
        for (int k = 0; k < nc; k++) if (v[i].x0 >= q[2 * k] - 1) c = k;
        while ((int)out->len <= c) g_ptr_array_add(out, g_strdup(""));
        char *old = g_ptr_array_index(out, (guint)c);
        out->pdata[c] = *old ? g_strdup_printf("%s %s", old, v[i].s) : g_strdup(v[i].s);
        g_free(old);
      }
      g_ptr_array_add(rows, out);
    }
    g_array_free(col, TRUE);
    g_free(row);
  }
  for (int i = 0; i < n; i++) g_free(v[i].s);
  g_array_free(w, TRUE);
  return rows;
}
static void bp_xml_esc(GString *o, const char *s)
{
  for (; *s; s++) {
    if (*s == '&') g_string_append(o, "&amp;");
    else if (*s == '<') g_string_append(o, "&lt;");
    else if (*s == '>') g_string_append(o, "&gt;");
    else if (*s == '"') g_string_append(o, "&quot;");
    else if ((guchar)*s >= 32 || *s == '\n' || *s == '\t') g_string_append_c(o, *s);
  }
}
static void bp_json_str(GString *o, const char *s)
{
  g_string_append_c(o, '"');
  for (; s && *s; s++) {
    if (*s == '"' || *s == '\\') {
      g_string_append_c(o, '\\');
      g_string_append_c(o, *s);
    }
    else if ((guchar)*s < 32) g_string_append_printf(o, "\\u%04x", *s);
    else g_string_append_c(o, *s);
  }
  g_string_append_c(o, '"');
}
static int bp_out_zip(BpJob *j, BpFile *f, int n, const char *suffix)
{
  BpFile z;
  bp_zip(f, n, &z);
  g_free(z.name);
  bp_out_suffix(j, suffix, z.data, z.size);
  return 1;
}
static int t_pdf2txt(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n, *r = bp_range(j, P(j, "pages"), cats_pdf_page_count(pdf), &n);
  if (!r) {
    cats_pdf_free(pdf);
    return 0;
  }
  GString *o = g_string_new(NULL);
  int ok = 1;
  for (int i = 0; i < n && ok; i++) {
    char *t = cats_pdf_page_text_utf8(pdf, r[i]);
    if (PB(j, "mark")) g_string_append_printf(o, "%s--- %d ---\n", i ? "\n" : "", r[i] + 1);
    else if (i) g_string_append(o, "\n\n");
    g_string_append(o, t);
    g_string_append_c(o, '\n');
    g_free(t);
    ok = bp_step(j, i + 1, n);
  }
  gsize real = 0;
  for (gsize i = 0; i < o->len; i++) if (!g_ascii_isspace(o->str[i])) real++;
  if (!real) bp_note(j, "%s", TR("No text found: this looks like a scan (OCR is not supported)"));
  g_free(r);
  cats_pdf_free(pdf);
  if (!ok) {
    g_string_free(o, TRUE);
    return 0;
  }
  bp_out_text(j, ".txt", o);
  return 1;
}
static int t_pdf2json(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  static const char *const k[] = {"Title", "Author", "Subject", "Keywords", "Creator", "Producer", "CreationDate", "ModDate"};
  GString *o = g_string_new("{\n  \"info\": {");
  int n = cats_pdf_page_count(pdf), c = 0, ok = 1;
  for (guint i = 0; i < G_N_ELEMENTS(k); i++) {
    char *v = cats_pdf_info(pdf, k[i]);
    if (v) {
      g_string_append_printf(o, "%s\"%s\": ", c++ ? ", " : "", k[i]);
      bp_json_str(o, v);
    }
    g_free(v);
  }
  g_string_append(o, "},\n  \"pages\": [\n");
  for (int i = 0; i < n && ok; i++) {
    double w, h;
    cats_pdf_page_size(pdf, i, &w, &h);
    g_string_append_printf(o, "    {\"page\": %d, \"width\": %.2f, \"height\": %.2f, \"lines\": [", i + 1, w, h);
    GArray *a = bp_words(pdf, i, 1e9);
    for (guint q = 0; q < a->len; q++) {
      BpWord *b = &g_array_index(a, BpWord, q);
      g_string_append_printf(o, "%s\n      {\"x\": %.1f, \"y\": %.1f, \"w\": %.1f, \"h\": %.1f, \"text\": ", q ? "," : "", b->x0, b->y0, b->x1 - b->x0, b->y1 - b->y0);
      bp_json_str(o, b->s);
      g_string_append_c(o, '}');
      g_free(b->s);
    }
    g_array_free(a, TRUE);
    g_string_append_printf(o, "]}%s\n", i + 1 < n ? "," : "");
    ok = bp_step(j, i + 1, n);
  }
  g_string_append(o, "  ]\n}\n");
  cats_pdf_free(pdf);
  if (!ok) {
    g_string_free(o, TRUE);
    return 0;
  }
  bp_out_text(j, ".json", o);
  return 1;
}
static void bp_part(BpFile *f, const char *name, GString *s) {
  f->name = (char *)name;
  f->size = s->len;
  f->data = (guint8 *)g_string_free(s, FALSE);
}
static int t_pdf2docx(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>");
  int n = cats_pdf_page_count(pdf), ok = 1;
  for (int i = 0; i < n && ok; i++) {
    GArray *a = bp_words(pdf, i, 1e9);
    BpWord *v = (BpWord *)(void *)a->data;
    double right = 0;
    for (guint k = 0; k < a->len; k++) right = MAX(right, v[k].x1);
    if (i) g_string_append(o, "<w:p><w:r><w:br w:type=\"page\"/></w:r></w:p>");
    for (guint k = 0; k < a->len; k++) {
      double h = v[k].y1 - v[k].y0;
      int half = (int)CLAMP(h * 0.85 * 2 + 0.5, 8, 144);
      g_string_append_printf(o, "<w:p><w:r><w:rPr><w:sz w:val=\"%d\"/></w:rPr><w:t xml:space=\"preserve\">", half);
      for (;;) { /* lines that reach the right edge and are followed closely continue the paragraph */
        bp_xml_esc(o, v[k].s);
        if (k + 1 >= a->len) break;
        double h2 = v[k + 1].y1 - v[k + 1].y0, gap = v[k + 1].y0 - v[k].y1;
        if (v[k].x1 < right - h * 2.5 || fabs(h2 - h) > h * 0.15 || gap > h * 1.0 || gap < -h * 0.6 || v[k + 1].x0 > v[k].x0 + h * 0.8) break;
        gsize sl = strlen(v[k].s);
        if (sl && !(v[k].s[sl - 1] & 0x80)) g_string_append_c(o, ' ');
        k++;
      }
      g_string_append(o, "</w:t></w:r></w:p>");
    }
    for (guint k = 0; k < a->len; k++) g_free(v[k].s);
    g_array_free(a, TRUE);
    ok = bp_step(j, i + 1, n);
  }
  double W = 595, H = 842;
  cats_pdf_page_size(pdf, 0, &W, &H);
  g_string_append_printf(o, "<w:sectPr><w:pgSz w:w=\"%d\" w:h=\"%d\"/><w:pgMar w:top=\"1000\" w:right=\"1000\" w:bottom=\"1000\" w:left=\"1000\"/></w:sectPr></w:body></w:document>", (int)(W * 20), (int)(H * 20));
  cats_pdf_free(pdf);
  if (!ok) {
    g_string_free(o, TRUE);
    return 0;
  }
  BpFile f[3];
  bp_part(&f[0], "[Content_Types].xml", g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/></Types>"));
  bp_part(&f[1], "_rels/.rels", g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"));
  bp_part(&f[2], "word/document.xml", o);
  bp_out_zip(j, f, 3, ".docx");
  for (int i = 0; i < 3; i++) g_free(f[i].data);
  return 1;
}
/* ---- EPUB 3 (with an NCX for older readers): the text as paragraphs and headings, or each page as a picture (fixed layout) */
typedef struct {
  char *s;
  double h;
  int page, level; /* level: 0 paragraph, 1 or 2 heading */
} BpPara;
static void epub_paras(CatsPdf *pdf, int page, GArray *out) /* lines that run on are joined, as in pdf2docx */
{
  GArray *a = bp_words(pdf, page, 1e9);
  BpWord *v = (BpWord *)(void *)a->data;
  double right = 0, left = 1e9, W = 595, H = 842;
  cats_pdf_page_size(pdf, page, &W, &H);
  for (guint k = 0; k < a->len; k++) {
    right = MAX(right, v[k].x1);
    left = MIN(left, v[k].x0);
  }
  gboolean prose = right - left > W * 0.35; /* short lines side by side, as in a list or a text file, stay lines */
  for (guint k = 0; k < a->len; k++) {
    double h = v[k].y1 - v[k].y0;
    GString *s = g_string_new(NULL);
    for (;;) {
      g_string_append(s, v[k].s);
      if (k + 1 >= a->len || !prose) break;
      double h2 = v[k + 1].y1 - v[k + 1].y0, gap = v[k + 1].y0 - v[k].y1;
      if (v[k].x1 < right - h * 2.5 || fabs(h2 - h) > h * 0.15 || gap > h * 1.0 || gap < -h * 0.6 || v[k + 1].x0 > v[k].x0 + h * 0.8) break;
      gsize sl = strlen(v[k].s);
      if (sl && !(v[k].s[sl - 1] & 0x80) && v[k].s[sl - 1] != '-') g_string_append_c(s, ' ');
      else if (sl > 1 && v[k].s[sl - 1] == '-' && g_ascii_isalpha(v[k].s[sl - 2])) { s->len--; s->str[s->len] = 0; }; /* hyphenated at the end of a line */
      k++;
    }
    BpPara p = {g_string_free(s, FALSE), h, page, 0};
    g_array_append_val(out, p);
  }
  for (guint k = 0; k < a->len; k++) g_free(v[k].s);
  g_array_free(a, TRUE);
}
static int bp_dbl_cmp(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}
static void epub_head(GString *o, const char *title, const char *lang, const char *extra)
{
  g_string_append_printf(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\"%s\" lang=\"%s\">\n<head><meta charset=\"UTF-8\"/><title>", lang, lang);
  bp_xml_esc(o, title);
  g_string_append_printf(o, "</title>%s</head>\n", extra);
}
static void epub_add(GArray *files, const char *name, guint8 *data, gsize n) /* takes data */
{
  BpFile f = {g_strdup(name), data, n};
  g_array_append_val(files, f);
}
static void epub_add_s(GArray *files, const char *name, GString *s) {
  gsize n = s->len;
  epub_add(files, name, (guint8 *)g_string_free(s, FALSE), n);
}
static int t_pdf2epub(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1, pics = PS(j, "layout", "image"), q = CLAMP(PI_(j, "quality"), 1, 100);
  double dpi = CLAMP(PN(j, "dpi"), 36, 400);
  char *title = cats_pdf_info(pdf, "Title"), *author = cats_pdf_info(pdf, "Author"), *lang = pdf__str_utf8(pdf__dget(pdf, pdf->root, "Lang"));
  if (!title || !*g_strstrip(title)) {
    g_free(title);
    title = bp_stem(j->in[0].name);
  }
  GArray *paras = g_array_new(FALSE, FALSE, sizeof(BpPara));
  if (!pics) {
    for (int i = 0; i < n && ok; i++) {
      epub_paras(pdf, i, paras);
      ok = bp_step(j, i + 1, 2 * n);
    }
    if (ok && !paras->len) {
      bp_note(j, "%s", TR("No text found: the pages were turned into pictures (OCR is not supported)"));
      pics = 1;
    }
  }
  /* headings: clearly larger than the body text, which is the median height of the lines */
  if (paras->len) {
    double *hs = g_new(double, paras->len), body;
    for (guint i = 0; i < paras->len; i++) hs[i] = g_array_index(paras, BpPara, i).h;
    qsort(hs, paras->len, sizeof *hs, bp_dbl_cmp);
    body = hs[paras->len / 2];
    g_free(hs);
    for (guint i = 0; i < paras->len; i++) {
      BpPara *p = &g_array_index(paras, BpPara, i);
      if (g_utf8_strlen(p->s, -1) <= 80) p->level = p->h >= body * 1.6 ? 1 : p->h >= body * 1.25 ? 2 : 0;
    }
  }
  if (!lang || !*g_strstrip(lang)) { /* from the script of the text */
    int kana = 0, han = 0, hangul = 0;
    for (guint i = 0; i < paras->len && i < 2000; i++) for (const char *c = g_array_index(paras, BpPara, i).s; *c; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        kana += u >= 0x3040 && u <= 0x30FF;
        han += u >= 0x4E00 && u <= 0x9FFF;
        hangul += u >= 0xAC00 && u <= 0xD7A3;
      }
    g_free(lang);
    lang = g_strdup(kana ? "ja" : hangul ? "ko" : han ? "zh" : "en");
  }
  for (char *c = lang; *c; c++) if (!g_ascii_isalnum(*c) && *c != '-') { /* it goes into attributes */
      g_free(lang);
      lang = g_strdup("en");
      break;
    }
  GArray *files = g_array_new(FALSE, FALSE, sizeof(BpFile));
  GString *man = g_string_new(NULL), *spine = g_string_new(NULL), *plist = g_string_new(NULL);
  epub_add(files, "mimetype", (guint8 *)g_strdup("application/epub+zip"), 20); /* first and stored, as the format wants */
  epub_add_s(files, "META-INF/container.xml", g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n"));
  if (!pics) {
    epub_add_s(files, "OEBPS/style.css", g_string_new("body{margin:0 4%;line-height:1.6;}\nh1{font-size:1.6em;margin:1em 0 .6em;}\nh2{font-size:1.25em;margin:1em 0 .5em;}\np{margin:0 0 .7em;text-indent:0;}\n"));
    g_string_append(man, "<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>\n");
  }
  GArray *marks = bp_marks_of(pdf), *auto_marks = NULL;
  guint pi = 0;
  int heads = 0;
  for (int i = 0; i < n && ok; i++) {
    char nm[64], ref[48];
    snprintf(ref, sizeof ref, "text/p%04d.xhtml", i + 1);
    snprintf(nm, sizeof nm, "OEBPS/%s", ref);
    GString *o = g_string_new(NULL);
    char pt[64];
    snprintf(pt, sizeof pt, "%d", i + 1);
    if (pics) {
      BpRaster b;
      if (!bp_render(pdf, i, dpi, &b)) {
        g_string_free(o, TRUE);
        ok = bp_fail(j, "A page could not be rendered");
        break;
      }
      guint8 *px = bp_rgb(&b, 3, NULL);
      gsize dn = 0;
      guint8 *d = bp_jpeg(px, b.w, b.h, 3, q, &dn);
      g_free(px);
      g_free(b.px);
      if (!d) {
        g_string_free(o, TRUE);
        ok = bp_fail(j, "A page could not be rendered");
        break;
      }
      char in[64], vp[160];
      snprintf(in, sizeof in, "OEBPS/images/p%04d.jpg", i + 1);
      epub_add(files, in, d, dn);
      g_string_append_printf(man, "<item id=\"i%d\" href=\"images/p%04d.jpg\" media-type=\"image/jpeg\"%s/>\n", i + 1, i + 1, i ? "" : " properties=\"cover-image\"");
      snprintf(vp, sizeof vp, "<meta name=\"viewport\" content=\"width=%d, height=%d\"/><style>html,body{margin:0;padding:0;}img{display:block;width:%dpx;height:%dpx;}</style>", b.w, b.h, b.w, b.h);
      epub_head(o, title, lang, vp);
      g_string_append_printf(o, "<body><div><img src=\"../images/p%04d.jpg\" alt=\"%d\"/></div></body>\n</html>\n", i + 1, i + 1);
    }
    else {
      epub_head(o, title, lang, "<link rel=\"stylesheet\" type=\"text/css\" href=\"../style.css\"/>");
      g_string_append_printf(o, "<body><section id=\"page%d\" epub:type=\"chapter\">\n", i + 1);
      for (; pi < paras->len && g_array_index(paras, BpPara, pi).page == i; pi++) {
        BpPara *p = &g_array_index(paras, BpPara, pi);
        if (p->level) {
          if (!marks->len) {
            if (!auto_marks) auto_marks = bp_marks_new();
            BpMark m = {p->level - 1, g_strdup(p->s), i, g_strdup_printf("%s#h%d", ref, ++heads)};
            g_array_append_val(auto_marks, m);
          }
          else ++heads;
          g_string_append_printf(o, "<h%d id=\"h%d\">", p->level, heads);
        }
        else g_string_append(o, "<p>");
        bp_xml_esc(o, p->s);
        if (p->level) g_string_append_printf(o, "</h%d>\n", p->level);
        else g_string_append(o, "</p>\n");
      }
      g_string_append(o, "</section></body>\n</html>\n");
    }
    epub_add_s(files, nm, o);
    g_string_append_printf(man, "<item id=\"p%d\" href=\"%s\" media-type=\"application/xhtml+xml\"/>\n", i + 1, ref);
    g_string_append_printf(spine, "<itemref idref=\"p%d\"/>\n", i + 1);
    g_string_append_printf(plist, "<li><a href=\"%s\">%s</a></li>\n", ref, pt);
    ok = bp_step(j, pics ? i + 1 : n + i + 1, pics ? n : 2 * n);
  }
  /* the table of contents: the bookmarks, else the headings, else the first page */
  GArray *toc = marks->len ? marks : auto_marks;
  if (!toc) {
    toc = auto_marks = bp_marks_new();
    BpMark m = {0, g_strdup(title), 0, NULL};
    g_array_append_val(toc, m);
  }
  GString *nav = g_string_new(NULL), *ncx = g_string_new(NULL);
  epub_head(nav, title, lang, "");
  g_string_append(nav, "<body><nav epub:type=\"toc\" id=\"toc\"><h1>");
  bp_xml_esc(nav, title);
  g_string_append(nav, "</h1>\n");
  g_string_append_printf(ncx, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><head><meta name=\"dtb:uid\" content=\"%s\"/></head><docTitle><text>", "@UID@");
  bp_xml_esc(ncx, title);
  g_string_append(ncx, "</text></docTitle><navMap>\n");
  int d = 0, prev = -1, order = 0;
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); /* the NCX gives one target one playOrder */
  for (guint i = 0; i < toc->len; i++) {
    BpMark *m = &g_array_index(toc, BpMark, i);
    if (m->page < 0) continue; /* a bookmark that opens a web page */
    int l = MIN(m->level, prev + 1);
    char hr[64];
    if (toc == auto_marks && m->uri) g_strlcpy(hr, m->uri, sizeof hr);
    else snprintf(hr, sizeof hr, "text/p%04d.xhtml", CLAMP(m->page, 0, n - 1) + 1);
    if (d < l + 1) while (d < l + 1) {
          g_string_append(nav, "<ol>\n");
          d++;
        }
    else {
      g_string_append(nav, "</li>\n");
      while (d > l + 1) {
        g_string_append(nav, "</ol></li>\n");
        d--;
      }
    }
    for (int k = prev; k >= l; k--) g_string_append(ncx, "</navPoint>\n");
    g_string_append_printf(nav, "<li><a href=\"%s\">", hr);
    bp_xml_esc(nav, *m->title ? m->title : "-");
    g_string_append(nav, "</a>");
    int po = GPOINTER_TO_INT(g_hash_table_lookup(seen, hr));
    if (!po) g_hash_table_insert(seen, g_strdup(hr), GINT_TO_POINTER(po = ++order));
    g_string_append_printf(ncx, "<navPoint id=\"n%u\" playOrder=\"%d\"><navLabel><text>", i + 1, po);
    bp_xml_esc(ncx, *m->title ? m->title : "-");
    g_string_append_printf(ncx, "</text></navLabel><content src=\"%s\"/>\n", hr);
    prev = l;
  }
  g_hash_table_destroy(seen);
  if (d) g_string_append(nav, "</li>\n");
  while (d > 1) {
    g_string_append(nav, "</ol></li>\n");
    d--;
  }
  if (d) g_string_append(nav, "</ol>");
  for (int k = prev; k >= 0; k--) g_string_append(ncx, "</navPoint>\n");
  g_string_append_printf(nav, "</nav>\n<nav epub:type=\"page-list\" hidden=\"\"><ol>\n%s</ol></nav>\n</body>\n</html>\n", plist->str);
  g_string_append(ncx, "</navMap></ncx>\n");
  /* the package */
  guint32 c1 = bp_crc32(0, j->in[0].data, j->in[0].size), c2 = bp_crc32(c1 ^ 0x5bd1e995u, j->in[0].data, j->in[0].size);
  char uid[64], now[32];
  snprintf(uid, sizeof uid, "urn:uuid:%08x-%04x-4%03x-a%03x-%08x%04x", c1, c2 >> 16, c2 & 0xfff, (c1 >> 4) & 0xfff, c2, c1 >> 16);
  time_t tt = time(NULL);
  strftime(now, sizeof now, "%Y-%m-%dT%H:%M:%SZ", gmtime(&tt));
  char *at = strstr(ncx->str, "@UID@");
  GString *ncx2 = g_string_new(NULL);
  g_string_append_len(ncx2, ncx->str, at - ncx->str);
  g_string_append(ncx2, uid);
  g_string_append(ncx2, at + 5);
  g_string_free(ncx, TRUE);
  GString *opf = g_string_new(NULL);
  g_string_append_printf(opf, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"uid\" xml:lang=\"%s\">\n<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"uid\">%s</dc:identifier>\n<dc:title>", lang, uid);
  bp_xml_esc(opf, title);
  g_string_append(opf, "</dc:title>\n");
  if (author && *g_strstrip(author)) {
    g_string_append(opf, "<dc:creator>");
    bp_xml_esc(opf, author);
    g_string_append(opf, "</dc:creator>\n");
  }
  g_string_append_printf(opf, "<dc:language>%s</dc:language>\n<meta property=\"dcterms:modified\">%s</meta>\n", lang, now);
  if (pics) g_string_append(opf, "<meta property=\"rendition:layout\">pre-paginated</meta>\n<meta property=\"rendition:spread\">none</meta>\n<meta name=\"cover\" content=\"i1\"/>\n");
  g_string_append_printf(opf, "</metadata>\n<manifest>\n<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n%s</manifest>\n<spine toc=\"ncx\"%s>\n%s</spine>\n</package>\n",
                         man->str, PB(j, "rtl") ? " page-progression-direction=\"rtl\"" : "", spine->str);
  epub_add_s(files, "OEBPS/content.opf", opf);
  epub_add_s(files, "OEBPS/nav.xhtml", nav);
  epub_add_s(files, "OEBPS/toc.ncx", ncx2);
  if (ok) bp_out_zip(j, (BpFile *)(void *)files->data, (int)files->len, ".epub");
  for (guint i = 0; i < files->len; i++) {
    g_free(g_array_index(files, BpFile, i).name);
    g_free(g_array_index(files, BpFile, i).data);
  }
  g_array_free(files, TRUE);
  for (guint i = 0; i < paras->len; i++) g_free(g_array_index(paras, BpPara, i).s);
  g_array_free(paras, TRUE);
  bp_marks_free(marks);
  bp_marks_free(auto_marks);
  g_string_free(man, TRUE);
  g_string_free(spine, TRUE);
  g_string_free(plist, TRUE);
  g_free(title);
  g_free(author);
  g_free(lang);
  cats_pdf_free(pdf);
  return ok;
}
static int t_pdf2table(BpJob *j) /* CSV or XLSX */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  gboolean x = PS(j, "format", "xlsx");
  int n, *r = bp_range(j, P(j, "pages"), cats_pdf_page_count(pdf), &n), ok = 1;
  if (!r) {
    cats_pdf_free(pdf);
    return 0;
  }
  GString *csv = g_string_new("\xEF\xBB\xBF"), *types = g_string_new(NULL), *wb = g_string_new(NULL), *rel = g_string_new(NULL);
  BpFile *f = g_new0(BpFile, n + 4);
  for (int i = 0; i < n && ok; i++) {
    GPtrArray *rows = bp_page_table(pdf, r[i]);
    GString *s = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>");
    for (guint q = 0; q < rows->len; q++) {
      GPtrArray *row = g_ptr_array_index(rows, q);
      g_string_append_printf(s, "<row r=\"%u\">", q + 1);
      for (guint c = 0; c < row->len; c++) {
        const char *t = g_ptr_array_index(row, c);
        char *e, ref[8];
        double num = g_ascii_strtod(t, &e);
        if (c) g_string_append_c(csv, ',');
        if (strpbrk(t, ",\"\n")) {
          g_string_append_c(csv, '"');
          for (const char *p = t; *p; p++) {
            if (*p == '"') g_string_append_c(csv, '"');
            g_string_append_c(csv, *p);
          }
          g_string_append_c(csv, '"');
        }
        else g_string_append(csv, t);
        if (c < 26) snprintf(ref, sizeof ref, "%c", 'A' + c);
        else snprintf(ref, sizeof ref, "%c%c", 'A' + (c / 26 - 1) % 26, 'A' + c % 26);
        if (!*t) continue;
        if (e != t && !*e && !(t[0] == '0' && g_ascii_isdigit(t[1])) && strlen(t) < 15) g_string_append_printf(s, "<c r=\"%s%u\"><v>%.15g</v></c>", ref, q + 1, num);
        else {
          g_string_append_printf(s, "<c r=\"%s%u\" t=\"inlineStr\"><is><t xml:space=\"preserve\">", ref, q + 1);
          bp_xml_esc(s, t);
          g_string_append(s, "</t></is></c>");
        }
      }
      g_string_append(csv, "\r\n");
      g_string_append(s, "</row>");
    }
    bp_rows_free(rows);
    g_string_append(s, "</sheetData></worksheet>");
    char *nm = g_strdup_printf("xl/worksheets/sheet%d.xml", i + 1);
    bp_part(&f[4 + i], nm, s);
    g_string_append_printf(types, "<Override PartName=\"/%s\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>", nm);
    g_string_append_printf(wb, "<sheet name=\"p%d-%d\" sheetId=\"%d\" r:id=\"rId%d\"/>", r[i] + 1, i + 1, i + 1, i + 1);
    g_string_append_printf(rel, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet%d.xml\"/>", i + 1, i + 1);
    ok = bp_step(j, i + 1, n);
  }
  GString *a = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>");
  g_string_append(a, types->str);
  g_string_append(a, "</Types>");
  bp_part(&f[0], "[Content_Types].xml", a);
  bp_part(&f[1], "_rels/.rels", g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"));
  a = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets>");
  g_string_append(a, wb->str);
  g_string_append(a, "</sheets></workbook>");
  bp_part(&f[2], "xl/workbook.xml", a);
  a = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  g_string_append(a, rel->str);
  g_string_append(a, "</Relationships>");
  bp_part(&f[3], "xl/_rels/workbook.xml.rels", a);
  if (ok && x) bp_out_zip(j, f, n + 4, ".xlsx");
  if (ok && !x) bp_out_text(j, ".csv", csv);
  else g_string_free(csv, TRUE);
  for (int i = 0; i < n + 4; i++) {
    if (i > 3) g_free(f[i].name);
    g_free(f[i].data);
  }
  g_free(f);
  g_free(r);
  g_string_free(types, TRUE);
  g_string_free(wb, TRUE);
  g_string_free(rel, TRUE);
  cats_pdf_free(pdf);
  return ok;
}

/* one image per page, or all pages in one TIFF */
/* a page of the TIFF from its packed samples (z: zlib, taken) */
static void bp_tiff_page(GByteArray *o, gsize *prev_link, guint8 *z, gsize zn, int w, int h, int ch, double dpi)
{
  if (!o->len) {
    g_byte_array_append(o, (const guint8 *)"II*\0\0\0\0\0", 8);
    *prev_link = 4;
  }
  if (o->len & 1) g_byte_array_append(o, (const guint8 *)"", 1);
  guint32 data = o->len;
  g_byte_array_append(o, z, (guint)zn);
  g_free(z);
  if (o->len & 1) g_byte_array_append(o, (const guint8 *)"", 1);
  guint32 bits = o->len;
  for (int i = 0; i < 3; i++) z16(o, 8);
  z16(o, 0);
  guint32 res = o->len;
  z32(o, (guint32)(dpi * 100 + 0.5));
  z32(o, 100);
  guint32 ifd = o->len;
  guint8 *l = o->data + *prev_link;
  l[0] = (guint8)ifd;
  l[1] = (guint8)(ifd >> 8);
  l[2] = (guint8)(ifd >> 16);
  l[3] = (guint8)(ifd >> 24);
  struct {
    guint tag, type;
    guint32 n, v;
  } t[] = {{256, 4, 1, (guint32)w}, {257, 4, 1, (guint32)h}, {258, 3, (guint32)ch, ch == 1 ? 8 : bits}, {259, 3, 1, 8}, {262, 3, 1, ch == 1 ? 1 : 2}, {273, 4, 1, data},
    {277, 3, 1, (guint32)ch}, {278, 4, 1, (guint32)h}, {279, 4, 1, (guint32)zn}, {282, 5, 1, res}, {283, 5, 1, res}, {296, 3, 1, 2}
  };
  z16(o, G_N_ELEMENTS(t));
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) {
    z16(o, t[i].tag);
    z16(o, t[i].type);
    z32(o, t[i].n);
    z32(o, t[i].v);
  }
  *prev_link = o->len;
  z32(o, 0);
}
static guint8 *bp_bmp(const guint8 *px, int w, int h, gsize *n) /* RGB in */
{
  GByteArray *o = g_byte_array_new();
  guint row = ((guint)w * 3 + 3) & ~3u;
  g_byte_array_append(o, (const guint8 *)"BM", 2);
  z32(o, 54 + row * (guint)h);
  z32(o, 0);
  z32(o, 54);
  z32(o, 40);
  z32(o, (guint32)w);
  z32(o, (guint32)h);
  z16(o, 1);
  z16(o, 24);
  z32(o, 0);
  z32(o, row * (guint)h);
  z32(o, 3780);
  z32(o, 3780);
  z32(o, 0);
  z32(o, 0);
  guint8 *l = g_malloc0(row);
  for (int y = h - 1; y >= 0; y--) {
    for (int x = 0; x < w; x++) for (int k = 0; k < 3; k++) l[x * 3 + k] = px[((gsize)y * w + x) * 3 + 2 - (gsize)k];
    g_byte_array_append(o, l, row);
  }
  g_free(l);
  *n = o->len;
  return g_byte_array_free(o, FALSE);
}
/* Page pictures encoded on other threads while the next pages are drawn (pages are drawn one at a time:
 * the document is not shared) and written in order. The files are the same as when everything runs on one thread. */
/* how many pages of w x h may wait for their helpers: at most nt, and about 96 MB of pixels */
static int bp_pages_at_once(int nt, int w, int h)
{
  double each = (double)w * h * 4;
  int k = each > 0 ? (int)(96e6 / each) : nt;
  return CLAMP(k, 1, nt);
}
typedef struct {
  guint8 *px, *d;
  int w, h, ch, q, kind;     /* kind: 0 png, 1 jpg, 2 bmp, 3 a page of the TIFF (zlib) */
  gsize dn;
} BpImgJob;
static void bp_img_work(void *p)
{
  BpImgJob *e = p;
  e->d = e->kind == 1 ? bp_jpeg(e->px, e->w, e->h, e->ch, e->q, &e->dn) : e->kind == 2 ? bp_bmp(e->px, e->w, e->h, &e->dn) :
         e->kind == 3 ? cats_zlib_compress(e->px, (gsize)e->w * e->h * e->ch, &e->dn) : bp_png(e->px, e->w, e->h, e->ch, &e->dn);
  g_free(e->px);
  e->px = NULL;
}
static int bp_img_out(BpJob *j, BpImgJob *e, const char *stem, int page, const char *ext, GByteArray *tiff, gsize *link, double dpi)
{
  if (e->kind == 3) {
    bp_tiff_page(tiff, link, e->d, e->dn, e->w, e->h, e->ch, dpi);
    e->d = NULL;
    return 1;
  }
  if (!e->d) return 1;
  char *nm = g_strdup_printf("%s_%03d.%s", stem, page + 1, ext);
  bp_out(j, nm, e->d, e->dn);
  g_free(nm);
  e->d = NULL;
  return 1;
}
static int t_pdf2img(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n, *r = bp_range(j, P(j, "pages"), cats_pdf_page_count(pdf), &n), ok = 1, q = PI_(j, "quality");
  if (!r) {
    cats_pdf_free(pdf);
    return 0;
  }
  double dpi = CLAMP(PN(j, "dpi"), 18, 600);
  const char *id = j->tool->id;
  const char *ext = strstr(id, "jpg") ? "jpg" : strstr(id, "bmp") ? "bmp" : "png";
  int kind = strstr(id, "tiff") ? 3 : *ext == 'j' ? 1 : *ext == 'b' ? 2 : 0;
  char *stem = bp_stem(j->in[0].name);
  GByteArray *tiff = g_byte_array_new();
  gsize link = 0;
  int ch = PB(j, "gray") ? 1 : 3, nt = bs_thread_count(), head = 0, busy = 0, done = 0;
  BpImgJob enc[8];
  BsThread th[8];
  int page[8];
  bp_crc32(0, NULL, 0);                                      /* its table, before a thread uses it */
  for (int i = 0; i < n && ok; i++) {
    BpRaster b;
    if (!bp_render(pdf, r[i], dpi, &b)) {
      ok = bp_fail(j, "A page could not be rendered");
      break;
    }
    guint8 *px = bp_rgb(&b, ch, NULL);
    if (kind == 2 && ch == 1) {
      g_free(px);
      double w1[3] = {1, 1, 1};
      px = bp_rgb(&b, 1, w1);
      guint8 *p3 = g_malloc((gsize)b.w * b.h * 3);
      for (gsize k = 0; k < (gsize)b.w * b.h; k++) p3[k * 3] = p3[k * 3 + 1] = p3[k * 3 + 2] = px[k];
      g_free(px);
      px = p3;
    }
    g_free(b.px);
    int lim = kind == 2 ? 1 : bp_pages_at_once(nt, b.w, b.h);  /* a BMP is quickly written */
    while (ok && busy >= lim) {                              /* the oldest page is ready: its file comes first */
      bs_thread_join(&th[head]);
      ok = bp_img_out(j, &enc[head], stem, page[head], ext, tiff, &link, dpi) && bp_step(j, ++done, n);
      head = (head + 1) % nt;
      busy--;
    }
    if (!ok) { g_free(px); break; }
    int k = (head + busy) % nt;
    enc[k] = (BpImgJob) {px, NULL, b.w, b.h, ch, q, kind, 0};
    page[k] = r[i];
    bs_thread_start(&th[k], bp_img_work, &enc[k]);           /* encoded while the next pages are drawn */
    busy++;
  }
  for (; busy; busy--, head = (head + 1) % nt) {             /* the rest, in order */
    bs_thread_join(&th[head]);
    if (ok) ok = bp_img_out(j, &enc[head], stem, page[head], ext, tiff, &link, dpi) && bp_step(j, ++done, n);
    else g_free(enc[head].d);
  }
  if (ok && tiff->len) {
    gsize tn = tiff->len;
    bp_out_suffix(j, ".tiff", g_byte_array_free(tiff, FALSE), tn);
  }
  else g_byte_array_free(tiff, TRUE);
  g_free(stem);
  g_free(r);
  cats_pdf_free(pdf);
  return ok;
}
static int t_extract_images(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  char *stem = bp_stem(j->in[0].name);
  GHashTable *skip = g_hash_table_new(g_direct_hash, g_direct_equal);
  int min = PI_(j, "min"), c = 0, bad = 0, ok = 1;
  for (guint i = 1; i < pdf->nx; i++) {
    PObj *o = pdf__get(pdf, i), *m = o && o->has_stream ? pdf__dget(pdf, o, "SMask") : NULL;
    if (m) g_hash_table_add(skip, m);
    m = o && o->has_stream ? pdf__dget(pdf, o, "Mask") : NULL;
    if (m) g_hash_table_add(skip, m);
  }
  for (guint i = 1; i < pdf->nx && ok; i++) {
    PObj *o = pdf__get(pdf, i);
    if (!o || !o->has_stream || !pdf__is_name(pdf__dget(pdf, o, "Subtype"), "Image") || g_hash_table_contains(skip, o)) continue;
    if (pdf__dnum(pdf, o, "Width", 0) < min || pdf__dnum(pdf, o, "Height", 0) < min) continue;
    gsize n;
    const char *stop;
    guint8 *d = pdf__stream(pdf, o, &n, &stop, NULL);
    const char *ext = NULL;
    if (d && stop && !strcmp(stop, "DCTDecode") && !pdf__dget(pdf, o, "SMask")) ext = "jpg"; /* the original file, untouched */
    else if (stop && !strcmp(stop, "JPXDecode")) ext = "jp2";
    else {
      BpRaster r;
      g_free(d);
      d = NULL;
      if (bp_image_decode(pdf, o, TRUE, &r)) {
        d = bp_png(r.px, r.w, r.h, 4, &n);
        g_free(r.px);
        ext = "png";
      }
    }
    if (d && ext) {
      char *nm = g_strdup_printf("%s_image%03d.%s", stem, ++c, ext);
      bp_out(j, nm, d, n);
      g_free(nm);
    }
    else {
      bad++;
      g_free(d);
    }
    ok = bp_step(j, (int)i, (int)pdf->nx);
  }
  g_hash_table_destroy(skip);
  g_free(stem);
  cats_pdf_free(pdf);
  if (ok && !c) return bp_fail(j, "There are no images to extract");
  if (bad) bp_note(j, TR("%d images use a compression that is not supported"), bad);
  return ok;
}

/* ################################################################## tools */

/* ================================================================== organize */

static int bp_pick(BpJob *j, CatsPdf *pdf, const int *pg, int n, const char *suffix)
{
  BpRef *r = g_new0(BpRef, n + 1);
  gsize size;
  for (int i = 0; i < n; i++) {
    r[i].pdf = pdf;
    r[i].page = pg[i];
  }
  guint8 *d = bp_write(r, n, NULL, &size);
  bp_out_suffix(j, suffix, d, size);
  g_free(r);
  return 1;
}
static int t_merge(BpJob *j)
{
  gboolean alt = !strcmp(j->tool->id, "alternate"), rev = alt && PB(j, "reverse");
  CatsPdf **d = g_new0(CatsPdf *, j->nin + 1);
  const char **t = g_new0(const char *, j->nin + 1);
  int total = 0, ok = 1, mx = 0, k = 0;
  for (int i = 0; i < j->nin && ok; i++) {
    if (!(d[i] = bp_load(j, i))) {
      ok = 0;
      break;
    }
    total += (int)d[i]->pages->len;
    mx = MAX(mx, (int)d[i]->pages->len);
    t[i] = bp_stem(j->in[i].name);
    ok = bp_step(j, i + 1, j->nin + 1);
  }
  if (ok) {
    BpRef *r = g_new0(BpRef, total + 1);
    BpWOpt o = {0};
    gsize n;
    if (alt) for (int p = 0; p < mx; p++) for (int i = 0; i < j->nin; i++) {
          int c = (int)d[i]->pages->len;
          if (p < c) {
            r[k].pdf = d[i];
            r[k++].page = rev && i == 1 ? c - 1 - p : p;
          }
        }
    else for (int i = 0; i < j->nin; i++) for (int p = 0; p < (int)d[i]->pages->len; p++) {
          r[k].pdf = d[i];
          r[k++].page = p;
        }
    if (!alt && PB(j, "marks") && j->nin > 1) o.titles = t;
    guint8 *b = bp_write(r, k, &o, &n);
    bp_out(j, alt ? "alternate.pdf" : "merged.pdf", b, n);
    g_free(r);
  }
  for (int i = 0; i < j->nin; i++) {
    if (d[i]) cats_pdf_free(d[i]);
    g_free((void *)t[i]);
  }
  g_free(d);
  g_free(t);
  return ok;
}
static int t_split(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1;
  char *stem = bp_stem(j->in[0].name);
  GPtrArray *name = g_ptr_array_new_with_free_func(g_free);
  GArray *cut = g_array_new(FALSE, FALSE, sizeof(int)); /* starts; for ranges: pairs in lists */
  if (PS(j, "mode", "ranges")) {
    char **v = g_strsplit_set(P(j, "ranges"), ";\n", -1);
    int c = 0;
    for (int i = 0; v[i] && ok; i++) {
      if (!*g_strstrip(v[i])) continue;
      int m, *r = bp_range(j, v[i], n, &m);
      if (!r) {
        ok = 0;
        break;
      }
      char *s = g_strdup_printf("_%02d.pdf", ++c);
      bp_pick(j, pdf, r, m, s);
      g_free(s);
      g_free(r);
    }
    g_strfreev(v);
    if (ok && !c) ok = bp_fail(j, "Enter the ranges (example: 1-3; 4-6)");
  } else {
    if (PS(j, "mode", "marks")) {
      GArray *m = bp_marks_of(pdf);
      for (guint i = 0; i < m->len; i++) {
        BpMark *b = &g_array_index(m, BpMark, i);
        if (b->level || b->page < 0) continue;
        if (cut->len && g_array_index(cut, int, cut->len - 1) >= b->page) continue;
        if (!cut->len && b->page > 0) {
          int z = 0;
          g_array_append_val(cut, z);
          g_ptr_array_add(name, g_strdup("0"));
        }
        g_array_append_val(cut, b->page);
        char *t = g_strdup(b->title);
        for (char *q = t; *q; q++) if (strchr("/\\:*?\"<>|\r\n\t", *q)) *q = '_';
        if (strlen(t) > 80) {
          char *q = t + 80;
          while (q > t && (*q & 0xC0) == 0x80) q--;
          *q = 0;
        }
        g_ptr_array_add(name, t);
      }
      bp_marks_free(m);
      if (!cut->len) ok = bp_fail(j, "This PDF has no bookmarks");
    } else {
      int every = MAX(1, PI_(j, "every"));
      for (int i = 0; i < n; i += every) g_array_append_val(cut, i);
    }
    for (guint i = 0; i < cut->len && ok; i++) {
      int a = g_array_index(cut, int, i), b = i + 1 < cut->len ? g_array_index(cut, int, i + 1) : n, *r = g_new0(int, b - a + 1);
      for (int k = a; k < b; k++) r[k - a] = k;
      char *s = i < name->len ? g_strdup_printf("_%02u_%s.pdf", i + 1, (char *)g_ptr_array_index(name, i)) : b - a == 1 ? g_strdup_printf("_p%03d.pdf", a + 1) : g_strdup_printf("_p%03d-%03d.pdf", a + 1, b);
      bp_pick(j, pdf, r, b - a, s);
      g_free(s);
      g_free(r);
      ok = bp_step(j, (int)i + 1, (int)cut->len);
    }
  }
  g_ptr_array_free(name, TRUE);
  g_array_free(cut, TRUE);
  g_free(stem);
  cats_pdf_free(pdf);
  return ok;
}
static int t_extract(BpJob *j) /* extract, organize, delete, reverse */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), m = 0, *r = NULL, ok = 1;
  const char *id = j->tool->id;
  if (!strcmp(id, "delete")) {
    guint8 *f = bp_range_set(j, *P(j, "pages") ? P(j, "pages") : "0", n);
    if (!f) {
      cats_pdf_free(pdf);
      return 0;
    }
    r = g_new0(int, n + 1);
    for (int i = 0; i < n; i++) if (!f[i]) r[m++] = i;
    g_free(f);
    if (!m) ok = bp_fail(j, "You cannot delete every page");
  } else if (!strcmp(id, "reverse")) {
    r = g_new0(int, n + 1);
    for (int i = 0; i < n; i++) r[m++] = n - 1 - i;
  }
  else {
    r = bp_range(j, P(j, "pages"), n, &m);
    if (!r) ok = 0;
  }
  if (ok) {
    char *s = g_strdup_printf("_%s.pdf", id);
    bp_pick(j, pdf, r, m, s);
    g_free(s);
  }
  g_free(r);
  cats_pdf_free(pdf);
  return ok;
}
static int t_rotate(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf);
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  for (int i = 0; i < n; i++) if (f[i]) cats_pdf_page_rotate(pdf, i, cats_pdf_page_rotation(pdf, i) + PI_(j, "angle"));
  g_free(f);
  return bp_finish(j, pdf, 0, NULL, "_rotated.pdf");
}

static GArray *bp_alias_new(void) {
  return g_array_new(FALSE, FALSE, sizeof(BpAlias));
}
/* replaces page i by a new page that shows it through matrix m; the old index stays valid */
static int bp_repage(CatsPdf *pdf, int page, double W, double H, const cairo_matrix_t *m, GArray *alias, int out, const double *back)
{
  BpSheet s;
  guint form = bp_page_form(pdf, page);
  bp_sheet_begin(&s, pdf, alias, out);
  if (back) {
    bp_ops(s.c, "rg", 3, back[0], back[1], back[2]);
    bp_ops(s.c, "re f", 4, 0.0, 0.0, W, H);
  }
  bp_sheet_put(&s, form, page, m, NULL);
  return bp_sheet_end(&s, W, H);
}
static int bp_finish_new(BpJob *j, CatsPdf *pdf, int from, GArray *alias, const char *suffix)
{
  BpWOpt o = {0};
  o.alias = alias;
  o.no_forms = TRUE; /* form fields were painted into the sheets */
  int r = bp_finish(j, pdf, from, &o, suffix);
  g_array_free(alias, TRUE);
  return r;
}
static double bp_skew(CatsPdf *pdf, int page) /* degrees the text lines are tilted, counter-clockwise */
{
  BpRaster r;
  double W, H, best = 0, bs = -1;
  cats_pdf_page_size(pdf, page, &W, &H);
  if (!bp_render(pdf, page, 72 * 900 / MAX(W, H), &r)) return 0;
  GArray *pt = g_array_new(FALSE, FALSE, sizeof(int[2]));
  for (int y = r.h / 40; y < r.h - r.h / 40; y++) for (int x = r.w / 40; x < r.w - r.w / 40; x++) {
      const guint8 *p = r.px + ((gsize)y * r.w + x) * 4;
      if (p[0] + p[1] + p[2] < 380) {
        int q[2] = {x, y};
        g_array_append_vals(pt, q, 1);
      }
    }
  guint step = MAX(1u, pt->len / 60000);
  int nb = r.h * 2 + r.w, *bin = g_new(int, nb);
  for (int pass = 0; pass < 2 && pt->len > 200; pass++) {
    double c0 = best;
    for (double a = pass ? c0 - 0.5 : -10; a <= (pass ? c0 + 0.5 : 10) + 1e-9; a += pass ? 0.05 : 0.5) {
      double t = tan(a * G_PI / 180), s = 0;
      memset(bin, 0, sizeof(int) * (gsize)nb);
      for (guint i = 0; i < pt->len; i += step) {
        int *q = (int *)(void *)pt->data + i * 2, b = (int)(q[1] + q[0] * t) + r.w / 2;
        if (b >= 0 && b < nb) bin[b]++;
      }
      for (int i = 1; i < nb; i++) s += (double)(bin[i] - bin[i - 1]) * (bin[i] - bin[i - 1]);
      if (s > bs * 1.0001) {
        bs = s;
        best = a;
      }
    }
  }
  g_free(bin);
  g_array_free(pt, TRUE);
  g_free(r.px);
  return best;
}
static int t_rotate_free(BpJob *j) /* any angle, and deskew */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  gboolean desk = !strcmp(j->tool->id, "deskew");
  int n = cats_pdf_page_count(pdf), ok = 1, done = 0;
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  GArray *al = bp_alias_new();
  static const double white[3] = {1, 1, 1};
  if (!f) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return 0;
  }
  for (int i = 0; i < n && ok; i++) {
    double W, H, a = 0, s = 1;
    cats_pdf_page_size(pdf, i, &W, &H);
    if (f[i]) a = desk ? -bp_skew(pdf, i) : -PN(j, "angle"); /* the option turns clockwise */
    if (desk && fabs(a) < 0.1) a = 0;
    if (a) done++;
    double rad = a * G_PI / 180, NW = W, NH = H;
    if (!desk && PB(j, "expand")) {
      NW = fabs(W * cos(rad)) + fabs(H * sin(rad));
      NH = fabs(W * sin(rad)) + fabs(H * cos(rad));
    }
    cairo_matrix_t m;
    cairo_matrix_init(&m, cos(rad) * s, sin(rad) * s, -sin(rad) * s, cos(rad) * s, 0, 0);
    double cx = W / 2, cy = H / 2;
    cairo_matrix_transform_point(&m, &cx, &cy);
    m.x0 = NW / 2 - cx;
    m.y0 = NH / 2 - cy;
    bp_repage(pdf, i, NW, NH, &m, al, i, white);
    ok = bp_step(j, i + 1, n);
  }
  g_free(f);
  if (!ok) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return 0;
  }
  if (desk) bp_note(j, TR("Straightened %d pages"), done);
  return bp_finish_new(j, pdf, n, al, desk ? "_deskewed.pdf" : "_rotated.pdf");
}
static int t_blank_add(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), at = CLAMP(PI_(j, "after"), 0, n), c = CLAMP(PI_(j, "count"), 1, 500), k = 0;
  double W = 595, H = 842;
  gsize size;
  if (PS(j, "after", "last")) at = n;
  cats_pdf_page_size(pdf, CLAMP(at - 1, 0, n - 1), &W, &H);
  BpRef *r = g_new0(BpRef, n + c);
  for (int i = 0; i <= n; i++) {
    if (i == at) for (int b = 0; b < c; b++) {
        r[k].pdf = pdf;
        r[k++].page = bp_page_new(pdf, W, H, NULL, 0, NULL);
      }
    if (i < n) {
      r[k].pdf = pdf;
      r[k++].page = i;
    }
  }
  guint8 *d = bp_write(r, k, NULL, &size);
  bp_out_suffix(j, "_blank.pdf", d, size);
  g_free(r);
  cats_pdf_free(pdf);
  return 1;
}
static double bp_ink(CatsPdf *pdf, int page) /* share of pixels that are not paper, in percent */
{
  BpRaster r;
  gsize c = 0, n;
  if (!bp_render(pdf, page, 40, &r)) return 100;
  n = (gsize)r.w * r.h;
  for (gsize i = 0; i < n; i++) {
    const guint8 *p = r.px + i * 4;
    if (p[0] < 235 || p[1] < 235 || p[2] < 235) c++;
  }
  g_free(r.px);
  return 100.0 * (double)c / (double)n;
}
static int t_blank_remove(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), m = 0, *r = g_new0(int, n + 1), ok = 1;
  double lim = PN(j, "ink");
  GString *gone = g_string_new(NULL);
  for (int i = 0; i < n && ok; i++) {
    if (bp_ink(pdf, i) > lim) r[m++] = i;
    else g_string_append_printf(gone, "%s%d", gone->len ? ", " : "", i + 1);
    ok = bp_step(j, i + 1, n);
  }
  if (ok && !m) ok = bp_fail(j, "Every page counts as blank: lower the threshold");
  if (ok) {
    bp_note(j, TR("Removed pages: %s"), gone->len ? gone->str : TR("none"));
    bp_pick(j, pdf, r, m, "_noblank.pdf");
  }
  g_string_free(gone, TRUE);
  g_free(r);
  cats_pdf_free(pdf);
  return ok;
}
/* a part of a page (view coordinates) as a page of its own that shares the contents */
static int bp_page_part(CatsPdf *pdf, int page, double x0, double y0, double x1, double y1)
{
  double W, H, b[4] = {1e30, 1e30, -1e30, -1e30}, x[2] = {x0, x1}, y[2] = {y0, y1};
  cairo_matrix_t m;
  bp_view(pdf, page, &m, &W, &H);
  cairo_matrix_invert(&m);
  for (int k = 0; k < 2; k++) {
    cairo_matrix_transform_point(&m, &x[k], &y[k]);
    b[0] = MIN(b[0], x[k]);
    b[1] = MIN(b[1], y[k]);
    b[2] = MAX(b[2], x[k]);
    b[3] = MAX(b[3], y[k]);
  }
  PPage pg = *pdf__page(pdf, page);
  PObj *d = bp_clone(pdf, pg.dict);
  static const char *const boxes[] = {"CropBox", "TrimBox", "BleedBox", "ArtBox"};
  for (int i = 0; i < 4; i++) bp_del(d, boxes[i]);
  pdf__dset(d, "MediaBox", pdf__new_nums(AR(pdf), b, 4));
  pg.dict = d;
  pg.num = pdf__add_obj(pdf, d);
  memcpy(pg.box, b, sizeof b);
  g_array_append_val(pdf->pages, pg);
  return (int)pdf->pages->len - 1;
}
static int t_divide(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), k = 0;
  gboolean h = PS(j, "dir", "h"), rtl = PB(j, "rtl"), wide = PB(j, "wide");
  GArray *al = bp_alias_new();
  for (int i = 0; i < n; i++) {
    double W, H;
    cats_pdf_page_size(pdf, i, &W, &H);
    BpAlias a = {pdf, pdf__page(pdf, i)->num, k};
    g_array_append_val(al, a);
    if (wide && (h ? H <= W : W <= H)) {
      bp_page_part(pdf, i, 0, 0, W, H);
      k++;
      continue;
    }
    if (h) {
      bp_page_part(pdf, i, 0, H / 2, W, H);
      bp_page_part(pdf, i, 0, 0, W, H / 2);
    }
    else for (int s = 0; s < 2; s++) {
        gboolean right = (s == 1) != rtl;
        bp_page_part(pdf, i, right ? W / 2 : 0, 0, right ? W : W / 2, H);
      }
    k += 2;
  }
  BpWOpt o = {0};
  o.alias = al;
  int r = bp_finish(j, pdf, n, &o, "_divided.pdf");
  g_array_free(al, TRUE);
  return r;
}

typedef struct {
  double W, H;
  int cols, rows;
  double gap, margin;
  gboolean border, vertical, rtl;
} BpGrid;
static void bp_fit(cairo_matrix_t *m, double w, double h, double x, double y, double bw, double bh)
{
  double k = MIN(bw / w, bh / h);
  cairo_matrix_init(m, k, 0, 0, k, x + (bw - w * k) / 2, y + (bh - h * k) / 2);
}
static int bp_grid_run(BpJob *j, CatsPdf *pdf, const int *pg, int n, const BpGrid *g, const char *suffix) /* pg -1 = empty cell */
{
  int per = g->cols * g->rows, first = (int)pdf->pages->len, ok = 1;
  GArray *al = bp_alias_new();
  double cw = (g->W - 2 * g->margin - (g->cols - 1) * g->gap) / g->cols, ch = (g->H - 2 * g->margin - (g->rows - 1) * g->gap) / g->rows;
  if (cw < 10 || ch < 10) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return bp_fail(j, "The margins or the number of cells are too large");
  }
  guint *form = g_new0(guint, first + 1);
  for (int s = 0; s * per < n && ok; s++) {
    BpSheet sh;
    bp_sheet_begin(&sh, pdf, al, s);
    for (int k = 0; k < per && s * per + k < n; k++) {
      int p = pg[s * per + k], c = g->vertical ? k / g->rows : k % g->cols, r = g->vertical ? k % g->rows : k / g->cols;
      double w, h, x, y;
      cairo_matrix_t m;
      if (p < 0) continue;
      if (g->rtl) c = g->cols - 1 - c;
      x = g->margin + c * (cw + g->gap);
      y = g->H - g->margin - (r + 1) * ch - r * g->gap;
      cats_pdf_page_size(pdf, p, &w, &h);
      bp_fit(&m, w, h, x, y, cw, ch);
      if (!form[p]) form[p] = bp_page_form(pdf, p);
      bp_sheet_put(&sh, form[p], p, &m, NULL);
      if (g->border) {
        g_string_append(sh.c, "0.5 w 0.5 G ");
        bp_ops(sh.c, "re S", 4, m.x0, m.y0, w * m.xx, h * m.yy);
      }
    }
    bp_sheet_end(&sh, g->W, g->H);
    ok = bp_step(j, s * per, n);
  }
  g_free(form);
  if (!ok) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return 0;
  }
  return bp_finish_new(j, pdf, first, al, suffix);
}
static int t_nup(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), c = 2, r = 1, *pg = g_new0(int, n + 1);
  BpGrid g = {0};
  double w, h;
  sscanf(P(j, "grid"), "%dx%d", &c, &r);
  g.cols = CLAMP(c, 1, 10);
  g.rows = CLAMP(r, 1, 10);
  for (int i = 0; i < n; i++) pg[i] = i;
  cats_pdf_page_size(pdf, 0, &w, &h);
  bp_paper(P(j, "paper"), &g.W, &g.H);
  if ((w * g.cols > h * g.rows) != (g.W > g.H)) {
    double t = g.W;  /* the orientation that wastes less paper */
    g.W = g.H;
    g.H = t;
  }
  g.margin = PN(j, "margin") * MM;
  g.gap = PN(j, "gap") * MM;
  g.border = PB(j, "border");
  g.vertical = PS(j, "order", "v");
  g.rtl = PB(j, "rtl");
  int ok = bp_grid_run(j, pdf, pg, n, &g, "_nup.pdf");
  g_free(pg);
  return ok;
}
static int t_booklet(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), t = (n + 3) / 4 * 4, *pg = g_new0(int, t + 1), k = 0;
  BpGrid g = {0};
  double w, h;
  cats_pdf_page_size(pdf, 0, &w, &h);
  if (PS(j, "paper", "auto")) {
    g.W = w * 2;
    g.H = h;
  }
  else {
    bp_paper(P(j, "paper"), &g.H, &g.W);
    if (g.H > g.W) {
      double x = g.W;
      g.W = g.H;
      g.H = x;
    }
  }
  g.cols = 2;
  g.rows = 1;
  g.rtl = PB(j, "rtl");
  g.gap = PN(j, "gap") * MM;
  for (int s = 0; s < t / 2; s++) { /* front: last, first; back: second, last but one */
    int a = s & 1 ? s : t - 1 - s, b = s & 1 ? t - 1 - s : s;
    pg[k++] = a < n ? a : -1;
    pg[k++] = b < n ? b : -1;
  }
  int ok = bp_grid_run(j, pdf, pg, k, &g, "_booklet.pdf");
  g_free(pg);
  return ok;
}
static int t_single(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf);
  gboolean hz = PS(j, "dir", "h");
  double W = 0, H = 0, w, h, gap = PN(j, "gap") * MM, at = 0;
  for (int i = 0; i < n; i++) {
    cats_pdf_page_size(pdf, i, &w, &h);
    if (hz) {
      W += w + (i ? gap : 0);
      H = MAX(H, h);
    }
    else {
      H += h + (i ? gap : 0);
      W = MAX(W, w);
    }
  }
  double k = MIN(1, 14400 / MAX(W, H)); /* the largest page PDF viewers accept */
  GArray *al = bp_alias_new();
  BpSheet s;
  bp_sheet_begin(&s, pdf, al, 0);
  for (int i = 0; i < n; i++) {
    cairo_matrix_t m;
    cats_pdf_page_size(pdf, i, &w, &h);
    if (hz) cairo_matrix_init(&m, k, 0, 0, k, at * k, (H - h) * k);
    else cairo_matrix_init(&m, k, 0, 0, k, (W - w) / 2 * k, (H - at - h) * k);
    at += (hz ? w : h) + gap;
    bp_sheet_put(&s, bp_page_form(pdf, i), i, &m, NULL);
    if (!bp_step(j, i + 1, n)) {
      cats_pdf_free(pdf);
      g_array_free(al, TRUE);
      g_string_free(s.c, TRUE);
      return 0;
    }
  }
  bp_sheet_end(&s, W * k, H * k);
  if (k < 1) bp_note(j, "%s", TR("Scaled down to stay within the largest page size of PDF"));
  return bp_finish_new(j, pdf, n, al, "_single.pdf");
}
static int t_poster(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), c = 2, r = 2, k = 0, ok = 1;
  double PW, PH, m = PN(j, "margin") * MM, ov = PN(j, "overlap") * MM;
  sscanf(P(j, "grid"), "%dx%d", &c, &r);
  c = CLAMP(c, 1, 10);
  r = CLAMP(r, 1, 10);
  GArray *al = bp_alias_new();
  for (int i = 0; i < n && ok; i++) {
    double w, h;
    cats_pdf_page_size(pdf, i, &w, &h);
    bp_paper(P(j, "paper"), &PW, &PH);
    if ((w / c > h / r) != (PW > PH)) {
      double t = PW;
      PW = PH;
      PH = t;
    }
    double aw = PW - 2 * m, ah = PH - 2 * m, tw = aw * c - ov * (c - 1), th = ah * r - ov * (r - 1);
    if (aw < 20 || ah < 20 || tw < 20 || th < 20) {
      ok = bp_fail(j, "The margins are too large");
      break;
    }
    double s = MIN(tw / w, th / h), ox = (tw - w * s) / 2, oy = (th - h * s) / 2;
    guint form = bp_page_form(pdf, i);
    for (int y = 0; y < r; y++) for (int x = 0; x < c; x++) {
        BpSheet sh;
        cairo_matrix_t mt;
        double clip[4] = {m, m, aw, ah};
        bp_sheet_begin(&sh, pdf, al, k++);
        cairo_matrix_init(&mt, s, 0, 0, s, m + ox - x * (aw - ov), m + oy - (r - 1 - y) * (ah - ov));
        bp_sheet_put(&sh, form, i, &mt, clip);
        if (PB(j, "marks")) {
          g_string_append(sh.c, "0.3 w 0.6 G [4 3] 0 d ");
          bp_ops(sh.c, "re S", 4, m, m, aw, ah);
        }
        bp_sheet_end(&sh, PW, PH);
      }
    ok = bp_step(j, i + 1, n);
  }
  if (!ok) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return 0;
  }
  return bp_finish_new(j, pdf, n, al, "_poster.pdf");
}
static int t_attach(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  PObj *names = bp_clone(pdf, pdf__dget(pdf, pdf->root, "Names")), *ef = bp_dict(pdf), *arr = bp_arr(pdf);
  GArray *old = bp_attachments(pdf);
  for (guint i = 0; i < old->len; i++) {
    BpAttach *a = &g_array_index(old, BpAttach, i);
    pdf__apush(arr, bp_str(pdf, a->name));
    pdf__apush(arr, bp_link(pdf, a->spec));
  }
  bp_attachments_free(old);
  char *now = bp_now_pdf();
  for (int i = 1; i < j->nin; i++) {
    const char *nm = bp_basename(j->in[i].name);
    PObj *s = bp_dict(pdf), *pr = bp_dict(pdf), *fs = bp_dict(pdf), *e = bp_dict(pdf);
    pdf__dset(s, "Type", bp_name(pdf, "EmbeddedFile"));
    pdf__dset(pr, "Size", bp_int(pdf, (gint64)j->in[i].size));
    pdf__dset(pr, "ModDate", bp_str(pdf, now));
    pdf__dset(s, "Params", pr);
    guint num = bp_stream_new(pdf, s, (const char *)j->in[i].data, j->in[i].size);
    pdf__dset(e, "F", bp_ref(pdf, num));
    pdf__dset(e, "UF", bp_ref(pdf, num));
    pdf__dset(fs, "Type", bp_name(pdf, "Filespec"));
    pdf__dset(fs, "F", bp_str(pdf, nm));
    pdf__dset(fs, "UF", bp_str(pdf, nm));
    pdf__dset(fs, "EF", e);
    pdf__apush(arr, bp_str(pdf, nm));
    pdf__apush(arr, bp_ref(pdf, pdf__add_obj(pdf, fs)));
  }
  g_free(now);
  pdf__dset(ef, "Names", arr);
  pdf__dset(names, "EmbeddedFiles", ef);
  pdf__dset(pdf->root, "Names", names);
  return bp_finish(j, pdf, 0, NULL, "_attached.pdf");
}
static int t_attach_get(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  GArray *a = bp_attachments(pdf);
  int c = 0;
  for (guint i = 0; i < a->len; i++) {
    gsize n;
    guint8 *d = bp_attach_data(pdf, g_array_index(a, BpAttach, i).spec, &n);
    if (d) {
      bp_out(j, bp_basename(g_array_index(a, BpAttach, i).name), d, n);
      c++;
    }
  }
  bp_attachments_free(a);
  cats_pdf_free(pdf);
  return c ? 1 : bp_fail(j, "This PDF has no attachments");
}
static int t_attach_del(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  GArray *a = bp_attachments(pdf);
  bp_note(j, TR("Removed %u attachments"), a->len);
  bp_attachments_free(a);
  PObj *n = bp_clone(pdf, pdf__dget(pdf, pdf->root, "Names"));
  bp_del(n, "EmbeddedFiles");
  pdf__dset(pdf->root, "Names", n);
  bp_del(pdf->root, "AF");
  return bp_finish(j, pdf, 0, NULL, "_noattach.pdf");
}
static const char *const bp_info_keys[] = {"Title", "Author", "Subject", "Keywords", "Creator"};
static int t_meta(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  PObj *in = pdf__dget(pdf, pdf->trailer, "Info");
  if (!in || in->type != PO_DICT) {
    in = bp_dict(pdf);
    pdf__dset(pdf->trailer, "Info", bp_ref(pdf, pdf__add_obj(pdf, in)));
  }
  for (guint i = 0; i < G_N_ELEMENTS(bp_info_keys); i++) {
    const char *v = P(j, bp_info_keys[i]);
    if (*v) pdf__dset(in, bp_info_keys[i], bp_str(pdf, v));
    else bp_del(in, bp_info_keys[i]);
  }
  bp_del(pdf->root, "Metadata"); /* XMP would contradict the new values */
  return bp_finish(j, pdf, 0, NULL, "_meta.pdf");
}
static char *pf_meta(BpJob *j, const char *key)
{
  CatsPdf *pdf = bp_load(j, 0);
  char *r = pdf ? cats_pdf_info(pdf, key) : NULL;
  if (pdf) cats_pdf_free(pdf);
  return r ? r : g_strdup("");
}
static int t_info(BpJob *j)
{
  BpStatus st;
  gboolean enc;
  CatsPdf *pdf = bp_open(j->in[0].data, j->in[0].size, P(j, "password"), &st, &enc);
  if (!pdf) return bp_load(j, 0) != NULL;
  static const char *const k[] = {"Title", "Author", "Subject", "Keywords", "Creator", "Producer", "CreationDate", "ModDate"};
  GString *o = g_string_new(NULL);
  int n = cats_pdf_page_count(pdf), img = 0, fonts = 0, ann = 0;
  g_string_append_printf(o, "%s: %s\n%s: %.1f KB\n%s: %d\nPDF: %.8s\n%s: %s\n", TR("File"), bp_basename(j->in[0].name), TR("Size"), (double)j->in[0].size / 1024, TR("Pages"), n,
                         (const char *)pdf->data + pdf->base, TR("Encrypted"), enc ? TR("yes") : TR("no"));
  for (guint i = 0; i < G_N_ELEMENTS(k); i++) {
    char *v = cats_pdf_info(pdf, k[i]);
    if (v && *v) g_string_append_printf(o, "%s: %s\n", TR(k[i]), v);
    g_free(v);
  }
  for (guint i = 1; i < pdf->nx; i++) {
    PObj *b = pdf__get(pdf, i);
    if (!b || b->type != PO_DICT) continue;
    if (b->has_stream && pdf__is_name(pdf__dget(pdf, b, "Subtype"), "Image")) img++;
    if (pdf__is_name(pdf__dget(pdf, b, "Type"), "Font") && !pdf__is_name(pdf__dget(pdf, b, "Subtype"), "CIDFontType0") && !pdf__is_name(pdf__dget(pdf, b, "Subtype"), "CIDFontType2")) fonts++;
  }
  for (int i = 0; i < n; i++) ann += cats_pdf_annot_count(pdf, i);
  GArray *a = bp_attachments(pdf), *m = bp_marks_of(pdf);
  g_string_append_printf(o, "%s: %d\n%s: %d\n%s: %d\n%s: %u\n%s: %u\n%s: %u\n", TR("Images"), img, TR("Fonts"), fonts, TR("Annotations and links"), ann, TR("Bookmarks"), m->len, TR("Attachments"), a->len,
                         TR("Form fields"), pdf__alen(pdf__dget(pdf, pdf__dget(pdf, pdf->root, "AcroForm"), "Fields")));
  bp_attachments_free(a);
  bp_marks_free(m);
  for (int i = 0; i < n;) { /* page sizes, equal neighbours in one line */
    double w, h, w2, h2;
    int e = i + 1;
    cats_pdf_page_size(pdf, i, &w, &h);
    while (e < n && cats_pdf_page_size(pdf, e, &w2, &h2) && fabs(w - w2) < 0.5 && fabs(h - h2) < 0.5) e++;
    g_string_append_printf(o, e - i > 1 ? "%s %d-%d: " : "%s %d: ", TR("Page"), i + 1, e);
    g_string_append_printf(o, "%.1f x %.1f mm (%.0f x %.0f pt)%s\n", w / MM, h / MM, w, h, w > h ? TR(" landscape") : TR(" portrait"));
    i = e;
  }
  bp_note(j, "%s", g_strstrip(o->str));
  o->len = strlen(o->str);
  cats_pdf_free(pdf);
  bp_out_text(j, "_info.txt", o);
  return 1;
}
static int t_zip(BpJob *j)
{
  BpFile z, *f = g_new0(BpFile, j->nin);
  for (int i = 0; i < j->nin; i++) {
    f[i] = j->in[i];
    f[i].name = (char *)bp_basename(j->in[i].name);
  }
  bp_zip(f, j->nin, &z);
  g_free(f);
  g_free(z.name);
  bp_out(j, "files.zip", z.data, z.size);
  return 1;
}
static int t_compare(BpJob *j)
{
  CatsPdf *a = bp_load(j, 0), *b = a ? bp_load(j, 1) : NULL, *o;
  if (!b) {
    if (a) cats_pdf_free(a);
    return 0;
  }
  int na = cats_pdf_page_count(a), nb = cats_pdf_page_count(b), n = MAX(na, nb), ok = 1;
  double dpi = CLAMP(PN(j, "dpi"), 40, 200), tol = CLAMP(PN(j, "tolerance"), 0, 100) * 2.55;
  GString *diff = g_string_new(NULL);
  o = bp_empty();
  for (int i = 0; i < n && ok; i++) {
    BpRaster r[2] = {{0}};
    if (i < na) bp_render(a, i, dpi, &r[0]);
    if (i < nb) bp_render(b, i, dpi, &r[1]);
    int w = MAX(r[0].w, r[1].w), h = MAX(r[0].h, r[1].h), changed = 0, C = 8;
    guint8 *mark = g_malloc0((gsize)(w / C + 1) * (gsize)(h / C + 1));
    if (r[0].px && r[1].px) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
          const guint8 *p = x < r[0].w && y < r[0].h ? r[0].px + ((gsize)y * r[0].w + x) * 4 : (const guint8 *)"\xff\xff\xff", *q = x < r[1].w && y < r[1].h ? r[1].px + ((gsize)y * r[1].w + x) * 4 : (const guint8 *)"\xff\xff\xff";
          if (abs(p[0] - q[0]) > tol || abs(p[1] - q[1]) > tol || abs(p[2] - q[2]) > tol) {
            mark[(y / C) * (w / C + 1) + x / C] = 1;
            changed = 1;
          }
        } else changed = 1;
    if (changed) g_string_append_printf(diff, "%s%d", diff->len ? ", " : "", i + 1);
    if (changed || !PB(j, "only")) {
      GString *c = g_string_new(NULL);
      PObj *xo = bp_dict(o), *res = bp_dict(o);
      double k = 72 / dpi;
      for (int s = 0; s < 2; s++) {
        if (!r[s].px) continue;
        if (r[1 - s].px) for (int y = 0; y < r[s].h; y++) for (int x = 0; x < r[s].w; x++) if (mark[(y / C) * (w / C + 1) + x / C]) {
                guint8 *p = r[s].px + ((gsize)y * r[s].w + x) * 4;
                p[s ? 0 : 1] = (guint8)(p[s ? 0 : 1] * 0.72);
                p[2] = (guint8)(p[2] * 0.72); /* old: red, new: green */
              }
        char nm[8];
        snprintf(nm, sizeof nm, "I%d", s);
        pdf__dset(xo, nm, bp_ref(o, bp_image_raster(o, &r[s], 80)));
        g_string_append(c, "q ");
        bp_ops(c, "cm", 6, r[s].w * k, 0.0, 0.0, r[s].h * k, s * (w * k + 12), (h - r[s].h) * k);
        g_string_append_printf(c, "/%s Do Q\n", nm);
      }
      g_string_append(c, "0.5 G 0.5 w ");
      bp_ops(c, "m", 2, w * k + 6, 0.0);
      bp_ops(c, "l S", 2, w * k + 6, h * k);
      pdf__dset(res, "XObject", xo);
      bp_page_new(o, 2 * w * k + 12, h * k, c->str, c->len, res);
      g_string_free(c, TRUE);
    }
    g_free(mark);
    g_free(r[0].px);
    g_free(r[1].px);
    ok = bp_step(j, i + 1, n);
  }
  cats_pdf_free(a);
  cats_pdf_free(b);
  if (ok) {
    if (na != nb) bp_note(j, TR("Different number of pages: %d and %d"), na, nb);
    if (diff->len) bp_note(j, TR("Pages with differences: %s"), diff->str);
    else bp_note(j, "%s", TR("No visible differences"));
  }
  g_string_free(diff, TRUE);
  if (!ok || !o->pages->len) {
    cats_pdf_free(o);
    return ok;
  }
  gsize sz;
  guint8 *d = bp_write_all(o, 0, NULL, &sz);
  cats_pdf_free(o);
  bp_out(j, "compare.pdf", d, sz);
  return 1;
}

/* ================================================================== edit */

static void bp_place(const char *pos, double W, double H, double w, double h, double mx, double my, double *x, double *y)
{
  char v = pos[0], c = pos[0] ? pos[1] : 'c';
  *x = c == 'l' ? mx : c == 'r' ? W - mx - w : (W - w) / 2;
  *y = v == 't' ? H - my - h : v == 'b' ? my : (H - h) / 2;
}
static PObj *bp_gs_res(CatsPdf *pdf, PObj *res, double opacity, const char *blend)
{
  PObj *g = bp_dict(pdf), *e = bp_dict(pdf);
  if (!res) res = bp_dict(pdf);
  pdf__dset(g, "Type", bp_name(pdf, "ExtGState"));
  pdf__dset(g, "ca", bp_real(pdf, opacity));
  pdf__dset(g, "CA", bp_real(pdf, opacity));
  if (blend) pdf__dset(g, "BM", bp_name(pdf, blend));
  pdf__dset(e, "G0", g);
  pdf__dset(res, "ExtGState", e);
  return res;
}
static void bp_replace(char **s, const char *key, const char *val)
{
  char **v = g_strsplit(*s, key, -1);
  GString *o = g_string_new(NULL);
  for (int i = 0; v[i]; i++) {
    if (i) g_string_append(o, val);
    g_string_append(o, v[i]);
  }
  g_strfreev(v);
  g_free(*s);
  *s = g_string_free(o, FALSE);
}
static char *bp_fill_in(BpJob *j, const char *fmt, int page, int total, int digits) /* {n} {total} {date} {file} */
{
  char b[64], *s = g_strdup(fmt), *stem;
  time_t t = time(NULL);
  struct tm *l = localtime(&t);
  snprintf(b, sizeof b, "%0*d", CLAMP(digits, 1, 12), page);
  bp_replace(&s, "{n}", b);
  snprintf(b, sizeof b, "%d", total);
  bp_replace(&s, "{total}", b);
  snprintf(b, sizeof b, "%04d-%02d-%02d", l->tm_year + 1900, l->tm_mon + 1, l->tm_mday);
  bp_replace(&s, "{date}", b);
  stem = bp_stem(j->in[0].name);
  bp_replace(&s, "{file}", stem);
  g_free(stem);
  return s;
}
static int t_numbers(BpJob *j) /* page numbers; header and footer */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  gboolean hf = !strcmp(j->tool->id, "header-footer");
  int n = cats_pdf_page_count(pdf), c = 0;
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  double col[3], fs = CLAMP(PN(j, "size"), 3, 200), m = PN(j, "margin") * MM;
  static const char *const slots[6] = {"tl", "tc", "tr", "bl", "bc", "br"};
  BpFonts *fo = bp_fonts_new(pdf);
  BpFont *ft = bp_font(fo, PS(j, "font", "serif") ? "serif" : "sans", FALSE);
  PC(j, "color", col);
  for (int i = 0; i < n; i++) {
    if (!f[i]) continue;
    double W, H, x, y;
    GString *o = g_string_new(NULL);
    int num = hf ? i + 1 : PI_(j, "start") + c;
    c++;
    cats_pdf_page_size(pdf, i, &W, &H);
    bp_ops(o, "rg", 3, col[0], col[1], col[2]);
    for (int s = 0; s < (hf ? 6 : 1); s++) {
      const char *fmt = hf ? P(j, slots[s]) : P(j, "format");
      char pos[3];
      if (!*fmt) continue;
      g_strlcpy(pos, hf ? slots[s] : P(j, "pos"), sizeof pos);
      if (!hf && PB(j, "mirror") && (i & 1)) pos[1] = pos[1] == 'l' ? 'r' : pos[1] == 'r' ? 'l' : pos[1];
      char *t = bp_fill_in(j, fmt, num, hf ? n : n + PI_(j, "start") - 1, hf ? 1 : PI_(j, "digits"));
      bp_place(pos, W, H, bp_text_width(fo, ft, t, fs), fs, m, m, &x, &y);
      bp_text(fo, ft, o, x, y + fs * 0.2, fs, t);
      g_free(t);
    }
    bp_overlay(pdf, i, o->str, bp_font_res(fo), FALSE);
    g_string_free(o, TRUE);
  }
  bp_fonts_finish(fo);
  g_free(f);
  return bp_finish(j, pdf, 0, NULL, hf ? "_header.pdf" : "_numbered.pdf");
}
static int t_watermark(BpJob *j) /* text or picture; also stamps */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  gboolean stamp = !strcmp(j->tool->id, "stamp"), under = PB(j, "under"), tile = PB(j, "tile");
  const BpFile *pic = PF(j, "image");
  int n = cats_pdf_page_count(pdf), iw = 0, ih = 0;
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  guint img = 0;
  if (pic && !(img = bp_image_embed(pdf, pic->data, pic->size, &iw, &ih))) {
    g_free(f);
    cats_pdf_free(pdf);
    return bp_fail(j, "The picture could not be read");
  }
  const char *txt = P(j, "text");
  if (stamp && !*txt) txt = P(j, "preset");
  if (!img && !*txt) {
    g_free(f);
    cats_pdf_free(pdf);
    return bp_fail(j, "Enter a text or choose a picture");
  }
  double col[3], op = CLAMP(PN(j, "opacity") / 100, 0, 1), rad = PN(j, "angle") * G_PI / 180, size = PN(j, "size");
  BpFonts *fo = bp_fonts_new(pdf);
  BpFont *ft = bp_font(fo, "sans", TRUE);
  PC(j, "color", col);
  char *date = stamp && PB(j, "date") ? bp_fill_in(j, "{date}", 0, 0, 1) : NULL;
  for (int i = 0; i < n; i++) {
    if (!f[i]) continue;
    double W, H, w, h, fs = size;
    GString *o = g_string_new("/G0 gs "), *one = g_string_new(NULL);
    PObj *res = bp_gs_res(pdf, bp_font_res(fo), op, NULL);
    cats_pdf_page_size(pdf, i, &W, &H);
    if (img) {
      PObj *xo = bp_dict(pdf);
      double pct = size > 0 ? size / 100 : 0.5;
      w = W * pct;
      h = w * ih / iw;
      if (h > H) {
        w *= H / h;
        h = H;
      }
      pdf__dset(xo, "Im", bp_ref(pdf, img));
      pdf__dset(res, "XObject", xo);
      bp_ops(one, "cm /Im Do", 6, w, 0.0, 0.0, h, -w / 2, -h / 2);
    } else {
      double unit = bp_text_width(fo, ft, txt, 1);
      if (fs <= 0) fs = MIN(0.7 * (fabs(cos(rad)) > 0.9 ? W : fabs(sin(rad)) > 0.9 ? H : sqrt(W * W + H * H)) / MAX(unit, 0.1), H / 4);
      w = unit * fs;
      h = fs * 0.75;
      bp_ops(one, "rg", 3, col[0], col[1], col[2]);
      if (stamp) {
        double dh = date ? fs * 0.55 : 0, bw = w + fs * 0.9, bh = h + fs * 0.7 + dh;
        if (date) bw = MAX(bw, bp_text_width(fo, ft, date, fs * 0.42) + fs * 0.9);
        bp_ops(one, "RG", 3, col[0], col[1], col[2]);
        bp_ops(one, "w 1 j", 1, fs * 0.09);
        bp_ops(one, "re S", 4, -bw / 2, -bh / 2, bw, bh);
        bp_text(fo, ft, one, -w / 2, -h / 2 + dh / 2, fs, txt);
        if (date) bp_text(fo, ft, one, -bp_text_width(fo, ft, date, fs * 0.42) / 2, -bh / 2 + fs * 0.25, fs * 0.42, date);
        w = bw + fs * 0.1;
        h = bh + fs * 0.1;
      } else bp_text(fo, ft, one, -w / 2, -h / 2, fs, txt);
    }
    double rw = fabs(w * cos(rad)) + fabs(h * sin(rad)), rh = fabs(w * sin(rad)) + fabs(h * cos(rad));
    if (tile) {
      double sx = MAX(rw * 1.25, 30), sy = MAX(rh * 1.5, 30);
      int row = 0;
      for (double y = -sy / 2; y < H + sy; y += sy, row++) for (double x = (row & 1 ? -sx / 2 : 0); x < W + sx; x += sx) {
          g_string_append(o, "q ");
          bp_ops(o, "cm", 6, cos(rad), sin(rad), -sin(rad), cos(rad), x, y);
          g_string_append(o, one->str);
          g_string_append(o, " Q\n");
        }
    } else {
      double x, y, m = PN(j, "margin") * MM;
      bp_place(P(j, "pos"), W, H, rw, rh, m, m, &x, &y);
      g_string_append(o, "q ");
      bp_ops(o, "cm", 6, cos(rad), sin(rad), -sin(rad), cos(rad), x + rw / 2, y + rh / 2);
      g_string_append(o, one->str);
      g_string_append(o, " Q\n");
    }
    bp_overlay(pdf, i, o->str, res, under);
    g_string_free(o, TRUE);
    g_string_free(one, TRUE);
  }
  bp_fonts_finish(fo);
  g_free(date);
  g_free(f);
  return bp_finish(j, pdf, 0, NULL, stamp ? "_stamped.pdf" : "_watermark.pdf");
}
static int t_sign(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  const BpFile *pic = PF(j, "image");
  int n = cats_pdf_page_count(pdf), iw, ih;
  if (!pic) {
    cats_pdf_free(pdf);
    return bp_fail(j, "Choose a picture of the signature");
  }
  BpRaster r;
  if (!bp_image_load(pic->data, pic->size, &r)) {
    cats_pdf_free(pdf);
    return bp_fail(j, "The picture could not be read");
  }
  if (PB(j, "clear")) for (gsize i = 0; i < (gsize)r.w * r.h; i++) { /* white paper becomes transparent */
      guint8 *p = r.px + i * 4;
      int l = MIN(MIN(p[0], p[1]), p[2]);
      p[3] = (guint8)(p[3] * CLAMP((225 - l) * 4, 0, 255) / 255);
    }
  iw = r.w;
  ih = r.h;
  guint img = bp_image_raster(pdf, &r, 0);
  g_free(r.px);
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  for (int i = 0; i < n; i++) {
    if (!f[i]) continue;
    double W, H, x, y, w = PN(j, "width") * MM, h = w * ih / iw;
    cats_pdf_page_size(pdf, i, &W, &H);
    bp_place(P(j, "pos"), W, H, w, h, PN(j, "x") * MM, PN(j, "y") * MM, &x, &y);
    GString *o = g_string_new(NULL);
    PObj *res = bp_dict(pdf), *xo = bp_dict(pdf);
    pdf__dset(xo, "Im", bp_ref(pdf, img));
    pdf__dset(res, "XObject", xo);
    bp_ops(o, "cm /Im Do", 6, w, 0.0, 0.0, h, x, y);
    bp_overlay(pdf, i, o->str, res, FALSE);
    g_string_free(o, TRUE);
  }
  g_free(f);
  return bp_finish(j, pdf, 0, NULL, "_signed.pdf");
}
static int t_crop(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1;
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  double e[4] = {PN(j, "left") * MM, PN(j, "bottom") * MM, PN(j, "right") * MM, PN(j, "top") * MM};
  for (int i = 0; i < n && ok; i++) {
    double W, H, b[4];
    if (!f[i]) continue;
    cats_pdf_page_size(pdf, i, &W, &H);
    b[0] = 0;
    b[1] = 0;
    b[2] = W;
    b[3] = H;
    if (PB(j, "auto")) {
      BpRaster r;
      int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
      if (bp_render(pdf, i, 72, &r)) {
        for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) {
            const guint8 *p = r.px + ((gsize)y * r.w + x) * 4;
            if (p[0] < 245 || p[1] < 245 || p[2] < 245) {
              x0 = MIN(x0, x);
              x1 = MAX(x1, x);
              y0 = MIN(y0, y);
              y1 = MAX(y1, y);
            }
          }
        if (x1 >= 0) {
          double sx = W / r.w, sy = H / r.h;
          b[0] = MAX(0, x0 * sx - e[0]);
          b[2] = MIN(W, (x1 + 1) * sx + e[2]);
          b[1] = MAX(0, H - (y1 + 1) * sy - e[1]);
          b[3] = MIN(H, H - y0 * sy + e[3]);
        }
        g_free(r.px);
      }
    } else {
      b[0] += e[0];
      b[1] += e[1];
      b[2] -= e[2];
      b[3] -= e[3];
    }
    if (b[2] - b[0] < 5 || b[3] - b[1] < 5) {
      ok = bp_fail(j, "The margins are larger than the page");
      break;
    }
    cairo_matrix_t m;
    double u[4];
    bp_view(pdf, i, &m, &W, &H);
    cairo_matrix_invert(&m);
    cairo_matrix_transform_point(&m, &b[0], &b[1]);
    cairo_matrix_transform_point(&m, &b[2], &b[3]);
    u[0] = MIN(b[0], b[2]);
    u[1] = MIN(b[1], b[3]);
    u[2] = MAX(b[0], b[2]);
    u[3] = MAX(b[1], b[3]);
    pdf__dset(pdf__page(pdf, i)->dict, "CropBox", pdf__new_nums(AR(pdf), u, 4));
    ok = bp_step(j, i + 1, n);
  }
  g_free(f);
  if (!ok) {
    cats_pdf_free(pdf);
    return 0;
  }
  return bp_finish(j, pdf, 0, NULL, "_cropped.pdf");
}
/* "Title | 3" per line, two spaces or a tab of indentation per level */
static GArray *bp_marks_parse(BpJob *j, const char *s, int npages)
{
  GArray *a = bp_marks_new();
  char **l = g_strsplit(s, "\n", -1);
  for (int i = 0; l[i]; i++) {
    int ind = 0;
    char *p = l[i], *bar;
    while (*p == ' ' || *p == '\t') {
      ind += *p == '\t' ? 2 : 1;
      p++;
    }
    g_strstrip(p);
    if (!*p) continue;
    BpMark m = {ind / 2, NULL, 0, NULL};
    bar = strrchr(p, '|');
    if (bar) {
      m.page = atoi(bar + 1) - 1;
      *bar = 0;
    }
    if (!bar || m.page < 0 || m.page >= npages) {
      snprintf(j->err, sizeof j->err, TR("Line %d: write \"title | page\" (1 to %d)"), i + 1, npages);
      g_strfreev(l);
      bp_marks_free(a);
      return NULL;
    }
    m.title = g_strdup(g_strstrip(p));
    g_array_append_val(a, m);
  }
  g_strfreev(l);
  return a;
}
static char *pf_marks(BpJob *j, const char *key)
{
  if (strcmp(key, "marks")) return NULL;
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return NULL;
  GArray *a = bp_marks_of(pdf);
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < a->len; i++) {
    BpMark *m = &g_array_index(a, BpMark, i);
    g_string_append_printf(o, "%*s%s | %d\n", m->level * 2, "", m->title, MAX(m->page, 0) + 1);
  }
  bp_marks_free(a);
  cats_pdf_free(pdf);
  return g_string_free(o, FALSE);
}
static int t_marks(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  BpWOpt o = {0};
  o.marks = bp_marks_parse(j, P(j, "marks"), cats_pdf_page_count(pdf));
  if (!o.marks) {
    cats_pdf_free(pdf);
    return 0;
  }
  if (o.marks->len) pdf__dset(pdf->root, "PageMode", bp_name(pdf, "UseOutlines"));
  int r = bp_finish(j, pdf, 0, &o, "_bookmarks.pdf");
  bp_marks_free(o.marks);
  return r;
}
static int t_toc(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf);
  GArray *m = *P(j, "marks") ? bp_marks_parse(j, P(j, "marks"), n) : bp_marks_of(pdf);
  if (!m) {
    cats_pdf_free(pdf);
    return 0;
  }
  if (!m->len) {
    bp_marks_free(m);
    cats_pdf_free(pdf);
    return bp_fail(j, "There are no bookmarks: enter the contents");
  }
  double W, H, fs = CLAMP(PN(j, "size"), 5, 40), mg = 20 * MM, lh = fs * 1.9;
  cats_pdf_page_size(pdf, 0, &W, &H);
  mg = MIN(mg, W / 6);
  BpFonts *fo = bp_fonts_new(pdf);
  BpFont *reg = bp_font(fo, "sans", FALSE), *bold = bp_font(fo, "sans", TRUE);
  int first = MAX(1, (int)((H - 2 * mg - fs * 4) / lh)), per = MAX(1, (int)((H - 2 * mg) / lh));
  int tp = (int)m->len <= first ? 1 : 1 + ((int)m->len - first + per - 1) / per, k = 0;
  BpRef *r = g_new0(BpRef, n + tp + 1);
  for (int t = 0; t < tp; t++) {
    GString *o = g_string_new(NULL);
    PObj *an = bp_arr(pdf);
    double y = H - mg;
    if (!t) {
      bp_text(fo, bold, o, mg, y - fs * 2, fs * 1.8, P(j, "title"));
      y -= fs * 4;
    }
    for (int c = 0; c < (t ? per : first) && k < (int)m->len; c++, k++) {
      BpMark *b = &g_array_index(m, BpMark, k);
      char num[16], *s = g_strdup(b->title);
      double x = mg + b->level * fs * 1.4, nw, tw;
      y -= lh;
      snprintf(num, sizeof num, "%d", b->page + 1 + (PB(j, "shift") ? tp : 0));
      nw = bp_text_width(fo, reg, num, fs);
      BpFont *ft = b->level ? reg : bold;
      while (*s && (tw = bp_text_width(fo, ft, s, fs)) > W - mg - x - nw - fs * 2) {
        char *q = s + strlen(s) - 1;
        while (q > s && (*q & 0xC0) == 0x80) q--;
        *q = 0;
      }
      tw = bp_text_width(fo, ft, s, fs);
      bp_text(fo, ft, o, x, y + fs * 0.5, fs, s);
      bp_text(fo, reg, o, W - mg - nw, y + fs * 0.5, fs, num);
      g_string_append(o, "q 0.6 G 0.6 w [0.6 3] 0 d 1 J ");
      bp_ops(o, "m", 2, x + tw + fs * 0.6, y + fs * 0.6);
      bp_ops(o, "l S Q", 2, MAX(W - mg - nw - fs * 0.6, x + tw + fs * 0.6), y + fs * 0.6);
      g_free(s);
      if (b->page < 0) continue;
      PObj *a = bp_dict(pdf), *d = bp_arr(pdf);
      double rc[4] = {x, y, W - mg, y + lh}, z[3] = {0, 0, 0};
      pdf__apush(d, bp_ref(pdf, pdf__page(pdf, b->page)->num));
      pdf__apush(d, bp_name(pdf, "Fit"));
      pdf__dset(a, "Type", bp_name(pdf, "Annot"));
      pdf__dset(a, "Subtype", bp_name(pdf, "Link"));
      pdf__dset(a, "Rect", pdf__new_nums(AR(pdf), rc, 4));
      pdf__dset(a, "Border", pdf__new_nums(AR(pdf), z, 3));
      pdf__dset(a, "Dest", d);
      pdf__apush(an, bp_ref(pdf, pdf__add_obj(pdf, a)));
    }
    r[t].pdf = pdf;
    r[t].page = bp_page_new(pdf, W, H, o->str, o->len, bp_font_res(fo));
    pdf__dset(pdf__page(pdf, r[t].page)->dict, "Annots", an);
    g_string_free(o, TRUE);
  }
  bp_fonts_finish(fo);
  for (int i = 0; i < n; i++) {
    r[tp + i].pdf = pdf;
    r[tp + i].page = i;
  }
  for (guint i = 0; i < m->len; i++) if (g_array_index(m, BpMark, i).page >= 0) g_array_index(m, BpMark, i).page += tp;
  BpWOpt o = {0};
  gsize size;
  o.marks = m;
  guint8 *d = bp_write(r, n + tp, &o, &size);
  bp_out_suffix(j, "_toc.pdf", d, size);
  g_free(r);
  bp_marks_free(m);
  cats_pdf_free(pdf);
  return 1;
}
static int t_blend(BpJob *j) /* invert, greyscale, background colour */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  const char *id = j->tool->id;
  int n = cats_pdf_page_count(pdf);
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  double c[3] = {1, 1, 1};
  if (!strcmp(id, "background")) PC(j, "color", c);
  for (int i = 0; i < n; i++) {
    double W, H;
    if (!f[i]) continue;
    cats_pdf_page_size(pdf, i, &W, &H);
    GString *o = g_string_new(NULL);
    bp_ops(o, "rg", 3, c[0], c[1], c[2]);
    bp_ops(o, "re f", 4, 0.0, 0.0, W, H);
    if (strcmp(id, "background")) { /* paper, then the page, then a rectangle that inverts or removes the colour of what is below */
      bp_flatten(pdf, i, 0);
      bp_overlay(pdf, i, o->str, NULL, TRUE);
      o->len = 0;
      g_string_append(o, "/G0 gs 1 g ");
      bp_ops(o, "re f", 4, 0.0, 0.0, W, H);
      bp_overlay(pdf, i, o->str, bp_gs_res(pdf, NULL, 1, !strcmp(id, "invert") ? "Difference" : "Saturation"), FALSE);
      double w3[3] = {1, 1, 1};
      (void)w3;
      if (!bp_raw(pdf__page(pdf, i)->dict, "Group")) {
        PObj *g = bp_dict(pdf);
        pdf__dset(g, "S", bp_name(pdf, "Transparency"));
        pdf__dset(g, "CS", bp_name(pdf, "DeviceRGB"));
        pdf__dset(pdf__page(pdf, i)->dict, "Group", g);
      }
    } else bp_overlay(pdf, i, o->str, NULL, TRUE);
    g_string_free(o, TRUE);
  }
  g_free(f);
  char *s = g_strdup_printf("_%s.pdf", id);
  int r = bp_finish(j, pdf, 0, NULL, s);
  g_free(s);
  return r;
}
/* rewrites a content stream so that text is filled with rgb; colours set for other things are restored after each text object */
static GString *bp_recolor(const guint8 *d, gsize n, const char *rgb)
{
  GString *o = g_string_new(NULL);
  GPtrArray *ar = pdf__arena_new(), *stack = g_ptr_array_new();
  PLex L = {d, n, 0, ar, FALSE};
  char *cur = g_strdup("0 g"), *cs = g_strdup("");
  gsize from = 0;
  gboolean bt = FALSE;
  for (;;) {
    PObj *t = pdf__lex_obj(&L, 0);
    if (!t) break;
    if (t->type != PO_KW) continue;
    const char *k = t->v.name;
    gsize end = L.pos;
    if (!strcmp(k, "BI")) {
      gsize id = pdf__find(d, n, L.pos, "ID"), e = 0;
      if (id != (gsize)-1) {
        const guint8 *p = pdf__find_ei(d, n, id + 3, &e);
        (void)p;
        if (e > L.pos && e <= n) L.pos = e;
      }
      g_string_append_len(o, (const char *)d + from, (gssize)(L.pos - from));
      from = L.pos;
      continue;
    }
    gboolean fill = !strcmp(k, "g") || !strcmp(k, "rg") || !strcmp(k, "k") || !strcmp(k, "sc") || !strcmp(k, "scn"), space = !strcmp(k, "cs");
    if (fill || space) {
      char *s = g_strndup((const char *)d + from, end - from);
      if (space) {
        g_free(cs);
        cs = s;
        g_free(cur);
        cur = g_strdup(s);
      }
      else {
        g_free(cur);
        cur = (k[0] == 's') ? g_strdup_printf("%s %s", cs, s) : g_strdup(s);
        g_free(s);
      }
      if (!bt) g_string_append_len(o, (const char *)d + from, (gssize)(end - from));
    } else {
      g_string_append_len(o, (const char *)d + from, (gssize)(end - from));
      if (!strcmp(k, "BT")) {
        bt = TRUE;
        g_string_append_printf(o, " %s", rgb);
      }
      else if (!strcmp(k, "ET")) {
        bt = FALSE;
        g_string_append_printf(o, "\n%s", cur);
      }
      else if (!strcmp(k, "q")) {
        g_ptr_array_add(stack, g_strdup(cur));
      }
      else if (!strcmp(k, "Q") && stack->len) {
        g_free(cur);
        cur = g_ptr_array_remove_index(stack, stack->len - 1);
      }
    }
    from = end;
  }
  if (from < n) g_string_append_len(o, (const char *)d + from, (gssize)(n - from));
  g_free(cur);
  g_free(cs);
  for (guint i = 0; i < stack->len; i++) g_free(g_ptr_array_index(stack, i));
  g_ptr_array_free(stack, TRUE);
  g_ptr_array_free(ar, TRUE);
  return o;
}
static int t_textcolor(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1;
  double c[3];
  char rgb[80];
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  PC(j, "color", c);
  snprintf(rgb, sizeof rgb, "%.3f %.3f %.3f rg", c[0], c[1], c[2]);
  for (int i = 0; i < n && ok; i++) {
    if (!f[i]) continue;
    GByteArray *b = g_byte_array_new();
    pdf__page_contents(pdf, pdf__page(pdf, i), b);
    GString *s = bp_recolor(b->data, b->len, rgb);
    pdf__dset(pdf__page(pdf, i)->dict, "Contents", bp_ref(pdf, bp_stream_new(pdf, NULL, s->str, s->len)));
    g_string_free(s, TRUE);
    g_byte_array_free(b, TRUE);
    ok = bp_step(j, i + 1, n);
  }
  for (guint i = 1, m = pdf->nx; i < m && ok; i++) { /* text inside form XObjects */
    PObj *o = pdf__get(pdf, i);
    if (!o || !o->has_stream || !pdf__is_name(pdf__dget(pdf, o, "Subtype"), "Form")) continue;
    gsize l;
    const char *stop;
    guint8 *d = pdf__stream(pdf, o, &l, &stop, NULL);
    if (d && !stop) {
      GString *s = bp_recolor(d, l, rgb);
      bp_del(o, "Filter");
      bp_del(o, "DecodeParms");
      gsize sl = s->len;
      bp_stream_set(o, (guint8 *)g_string_free(s, FALSE), sl);
    }
    g_free(d);
  }
  g_free(f);
  if (!ok) {
    cats_pdf_free(pdf);
    return 0;
  }
  return bp_finish(j, pdf, 0, NULL, "_textcolor.pdf");
}
static int t_annots_del(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), c = 0;
  guint8 *f = bp_range_set(j, P(j, "pages"), n);
  if (!f) {
    cats_pdf_free(pdf);
    return 0;
  }
  for (int i = 0; i < n; i++) {
    PObj *d = pdf__page(pdf, i)->dict, *a = pdf__dget(pdf, d, "Annots"), *k = bp_arr(pdf);
    if (!f[i] || !a) continue;
    for (guint q = 0; q < pdf__alen(a); q++) {
      const char *s = pdf__dname(pdf, pdf__aget(pdf, a, q), "Subtype");
      if (s && ((!strcmp(s, "Link") && !PB(j, "links")) || (!strcmp(s, "Widget") && !PB(j, "forms")))) pdf__apush(k, g_ptr_array_index(a->v.a, q));
      else c++;
    }
    if (k->v.a->len) pdf__dset(d, "Annots", k);
    else bp_del(d, "Annots");
  }
  g_free(f);
  bp_note(j, TR("Removed %d annotations"), c);
  return bp_finish(j, pdf, 0, NULL, "_noannots.pdf");
}

/* ---- forms */
typedef struct {
  PObj *f;
  char *name;
  const char *type;
} BpField;
static void bp_fields_walk(CatsPdf *pdf, PObj *f, const char *prefix, const char *type, GArray *out, int depth)
{
  if (!f || f->type != PO_DICT || depth > 20) return;
  char *t = pdf__str_utf8(pdf__dget(pdf, f, "T"));
  char *name = t ? (*prefix ? g_strdup_printf("%s.%s", prefix, t) : g_strdup(t)) : g_strdup(prefix);
  const char *ft = pdf__dname(pdf, f, "FT");
  PObj *kids = pdf__dget(pdf, f, "Kids");
  if (!ft) ft = type;
  gboolean sub = FALSE;
  for (guint i = 0; i < pdf__alen(kids); i++) if (pdf__dget(pdf, pdf__aget(pdf, kids, i), "T")) sub = TRUE;
  if (sub) for (guint i = 0; i < pdf__alen(kids); i++) bp_fields_walk(pdf, pdf__aget(pdf, kids, i), name, ft, out, depth + 1);
  else if (ft && *name) {
    BpField b = {f, g_strdup(name), ft};
    g_array_append_val(out, b);
  }
  g_free(name);
  g_free(t);
}
static GArray *bp_fields(CatsPdf *pdf)
{
  GArray *a = g_array_new(FALSE, FALSE, sizeof(BpField));
  PObj *fs = pdf__dget(pdf, pdf__dget(pdf, pdf->root, "AcroForm"), "Fields");
  for (guint i = 0; i < pdf__alen(fs); i++) bp_fields_walk(pdf, pdf__aget(pdf, fs, i), "", NULL, a, 0);
  return a;
}
static void bp_fields_free(GArray *a) {
  for (guint i = 0; i < a->len; i++) g_free(g_array_index(a, BpField, i).name);
  g_array_free(a, TRUE);
}
static char *pf_form(BpJob *j, const char *key)
{
  if (strcmp(key, "fields")) return NULL;
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return NULL;
  GArray *a = bp_fields(pdf);
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < a->len; i++) {
    BpField *b = &g_array_index(a, BpField, i);
    if (!strcmp(b->type, "Sig")) continue;
    PObj *v = pdf__dget(pdf, b->f, "V");
    char *s = v && v->type == PO_NAME ? g_strdup(v->v.name) : pdf__str_utf8(v);
    if (!strcmp(b->type, "Btn")) {
      gboolean on = s && strcmp(s, "Off");
      if (!on || pdf__alen(pdf__dget(pdf, b->f, "Kids")) < 2) {
        g_free(s);
        s = g_strdup(on ? "on" : "off");
      }
    }
    for (char *q = s; q && *q; q++) if (*q == '\n' || *q == '\r') *q = ' ';
    g_string_append_printf(o, "%s = %s\n", b->name, s ? s : "");
    g_free(s);
  }
  bp_fields_free(a);
  cats_pdf_free(pdf);
  return g_string_free(o, FALSE);
}
static void bp_widget_text(CatsPdf *pdf, BpFonts *fo, BpFont *ft, PObj *w, const char *v, int flags)
{
  double r[4], fs = 0;
  if (pdf__nums(pdf, pdf__dget(pdf, w, "Rect"), r, 4) < 4) return;
  double W = fabs(r[2] - r[0]), H = fabs(r[3] - r[1]);
  gboolean multi = flags >> 12 & 1;
  char *da = pdf__str_utf8(pdf__dget(pdf, w, "DA"));
  if (da) {
    char *t = strstr(da, " Tf");
    if (t) {
      while (t > da && t[-1] != ' ') t--;
      fs = g_ascii_strtod(t, NULL);
    }
    g_free(da);
  }
  if (fs <= 0) fs = multi ? 11 : CLAMP(H * 0.62, 4, 14);
  double tw = bp_text_width(fo, ft, v, fs);
  if (!multi && tw > W - 4 && tw > 0) fs = MAX(3, fs * (W - 4) / tw);
  GString *o = g_string_new("/Tx BMC q ");
  bp_ops(o, "re W n 0 g", 4, 1.0, 1.0, W - 2, H - 2);
  if (multi) {
    BpFlow fl = {0};
    fl.fonts = fo;
    fl.f[0] = ft;
    GArray *c = bp_chars(v, 0);
    double y = H - 2;
    for (int i = 0; i < (int)c->len && y > 0;) {
      int s = i, e = bp_break(&fl, (BpCh *)(void *)c->data, i, (int)c->len, fs, W - 4, &i);
      GString *l = g_string_new(NULL);
      for (int k = s; k < e; k++) g_string_append_unichar(l, g_array_index(c, BpCh, k).u);
      y -= fs * 1.2;
      bp_text(fo, ft, o, 2, y + fs * 0.2, fs, l->str);
      g_string_free(l, TRUE);
    }
    g_array_free(c, TRUE);
  } else {
    int q = (int)pdf__dnum(pdf, w, "Q", 0);
    tw = bp_text_width(fo, ft, v, fs);
    bp_text(fo, ft, o, q == 1 ? (W - tw) / 2 : q == 2 ? W - 2 - tw : 2, (H - fs * 0.72) / 2, fs, v);
  }
  g_string_append(o, "Q EMC");
  double bb[4] = {0, 0, W, H};
  PObj *ap = bp_dict(pdf);
  pdf__dset(ap, "N", bp_ref(pdf, bp_form_new(pdf, bb, o->str, o->len, bp_font_res(fo))));
  pdf__dset(w, "AP", ap);
  g_string_free(o, TRUE);
}
static const char *bp_on_state(CatsPdf *pdf, PObj *w)
{
  PObj *n = pdf__dget(pdf, pdf__dget(pdf, w, "AP"), "N");
  GHashTableIter it;
  gpointer k;
  if (!n || n->type != PO_DICT || n->has_stream) return "Yes";
  g_hash_table_iter_init(&it, n->v.d);
  while (g_hash_table_iter_next(&it, &k, NULL)) if (strcmp(k, "Off")) return k;
  return "Yes";
}
static void bp_write_field(CatsPdf *pdf, BpField *b, BpFonts *fo, BpFont *ft,
                           const char *v, const char *display, PObj *clicked)
{
  pdf__touch(pdf, b->f);
  PObj *kids = pdf__dget(pdf, b->f, "Kids");
  int flags = (int)pdf__num(pdf__res(pdf, bp_inherited(pdf, b->f, "Ff")), 0);
  gboolean radio = flags & (1 << 15);
  guint nw = MAX(pdf__alen(kids), 1u);
  if (!strcmp(b->type, "Btn")) {
    gboolean off = !*v || !strcmp(v, "off") || !strcmp(v, "Off") || !strcmp(v, "0"), any = !strcmp(v, "on") || !strcmp(v, "1");
    if (clicked) off = !strcmp(v, "Off");
    const char *set = "Off";
    for (guint k = 0; k < nw; k++) {
      PObj *w = kids ? pdf__aget(pdf, kids, k) : b->f;
      if (!w) continue;
      pdf__touch(pdf, w);
      const char *on = bp_on_state(pdf, w);
      gboolean me = clicked ? (!off && (radio && !(flags & (1 << 25)) ? w == clicked : !strcmp(v, on))) :
                         !off && (!strcmp(v, on) || (any && nw == 1));
      if (me) set = on;
      pdf__dset(w, "AS", bp_name(pdf, me ? on : "Off"));
    }
    pdf__dset(b->f, "V", bp_name(pdf, set));
  } else if (strcmp(b->type, "Sig")) {
    pdf__dset(b->f, "V", bp_str(pdf, v));
    bp_del(b->f, "RV");
    bp_del(b->f, "I");
    for (guint k = 0; k < nw; k++) {
      PObj *w = kids ? pdf__aget(pdf, kids, k) : b->f;
      if (w) {
        pdf__touch(pdf, w);
        if (w != b->f && !bp_raw(w, "DA")) {
          PObj *da = bp_raw(b->f, "DA");
          if (da) pdf__dset(w, "DA", da);
        }
        bp_widget_text(pdf, fo, ft, w, display, strcmp(b->type, "Tx") ? 0 : flags);
      }
    }
  }
}

static int t_form(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  GArray *a = bp_fields(pdf);
  if (!a->len) {
    bp_fields_free(a);
    cats_pdf_free(pdf);
    return bp_fail(j, "This PDF has no form fields");
  }
  BpFonts *fo = bp_fonts_new(pdf);
  BpFont *ft = bp_font(fo, "sans", FALSE);
  char **l = g_strsplit(P(j, "fields"), "\n", -1);
  int c = 0;
  GString *unk = g_string_new(NULL);
  for (int i = 0; l[i]; i++) {
    BpField *b = NULL;
    const char *val = NULL;
    for (guint k = 0; k < a->len; k++) { /* names may contain "=": the longest match wins */
      BpField *q = &g_array_index(a, BpField, k);
      gsize n = strlen(q->name);
      if (strncmp(l[i], q->name, n) || (b && strlen(b->name) > n)) continue;
      const char *p = l[i] + n;
      while (*p == ' ') p++;
      if (*p == '=') {
        b = q;
        val = p + 1;
      }
    }
    if (!b) {
      if (*g_strstrip(l[i])) g_string_append_printf(unk, "%s%s", unk->len ? ", " : "", l[i]);
      continue;
    }
    char *v = g_strdup(val);
    g_strstrip(v);
    bp_write_field(pdf, b, fo, ft, v, v, NULL);
    g_free(v);
    c++;
  }
  g_strfreev(l);
  bp_fonts_finish(fo);
  bp_fields_free(a);
  bp_note(j, TR("Filled in %d fields"), c);
  if (unk->len) bp_note(j, TR("Unknown fields: %s"), unk->str);
  g_string_free(unk, TRUE);
  BpWOpt o = {0};
  if (PB(j, "flatten")) {
    for (int i = 0; i < cats_pdf_page_count(pdf); i++) bp_flatten(pdf, i, 1);
    o.no_forms = TRUE;
  }
  return bp_finish(j, pdf, 0, &o, "_filled.pdf");
}
static PObj *bp_ocgs(CatsPdf *pdf, PObj **D)
{
  PObj *oc = pdf__dget(pdf, pdf->root, "OCProperties");
  *D = pdf__dget(pdf, oc, "D");
  return pdf__dget(pdf, oc, "OCGs");
}
static char *pf_layers(BpJob *j, const char *key)
{
  if (strcmp(key, "layers")) return NULL;
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return NULL;
  PObj *D, *g = bp_ocgs(pdf, &D), *off = pdf__dget(pdf, D, "OFF"), *on = pdf__dget(pdf, D, "ON");
  gboolean base = !pdf__is_name(pdf__dget(pdf, D, "BaseState"), "OFF");
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < pdf__alen(g); i++) {
    PObj *x = pdf__aget(pdf, g, i);
    gboolean s = base;
    char *n = pdf__str_utf8(pdf__dget(pdf, x, "Name"));
    for (guint k = 0; k < pdf__alen(off); k++) if (pdf__aget(pdf, off, k) == x) s = FALSE;
    for (guint k = 0; k < pdf__alen(on) && !base; k++) if (pdf__aget(pdf, on, k) == x) s = TRUE;
    g_string_append_printf(o, "%s = %s\n", n ? n : "?", s ? "on" : "off");
    g_free(n);
  }
  cats_pdf_free(pdf);
  return g_string_free(o, FALSE);
}
static int t_layers(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  PObj *D, *g = bp_ocgs(pdf, &D);
  if (!pdf__alen(g)) {
    cats_pdf_free(pdf);
    return bp_fail(j, "This PDF has no layers");
  }
  D = bp_clone(pdf, D);
  PObj *off = bp_arr(pdf), *oc = bp_clone(pdf, pdf__dget(pdf, pdf->root, "OCProperties"));
  char **l = g_strsplit(P(j, "layers"), "\n", -1);
  int row = 0;
  for (int i = 0; l[i] && row < (int)pdf__alen(g); i++) { /* one line per layer, in order: names need not be unique */
    char *e = strrchr(l[i], '=');
    if (!e) continue;
    if (strstr(e, "off")) pdf__apush(off, g_ptr_array_index(g->v.a, row));
    row++;
  }
  g_strfreev(l);
  pdf__dset(D, "OFF", off);
  pdf__dset(D, "BaseState", bp_name(pdf, "ON"));
  bp_del(D, "ON");
  bp_del(D, "AS");
  pdf__dset(oc, "D", D);
  pdf__dset(pdf->root, "OCProperties", oc);
  return bp_finish(j, pdf, 0, NULL, "_layers.pdf");
}

/* ================================================================== images to PDF */

static int t_img2pdf(BpJob *j)
{
  CatsPdf *pdf = bp_empty();
  double PW, PH, m = PN(j, "margin") * MM;
  gboolean fit = PS(j, "paper", "fit");
  int ok = 1;
  for (int i = 0; i < j->nin && ok; i++) {
    int w, h;
    guint img = bp_image_embed(pdf, j->in[i].data, j->in[i].size, &w, &h);
    if (!img) {
      snprintf(j->err, sizeof j->err, "%s: %s", bp_basename(j->in[i].name), TR("Unsupported picture (JPG, PNG, BMP, GIF, PSD, TGA, PNM and SVG work)"));
      ok = 0;
      break;
    }
    if (fit) {
      double k = 72 / CLAMP(PN(j, "dpi"), 36, 1200);
      PW = w * k + 2 * m;
      PH = h * k + 2 * m;
      double mx = MAX(PW, PH);
      if (mx > 14400) {
        PW *= 14400 / mx;
        PH *= 14400 / mx;
      }
    }
    else {
      bp_paper(P(j, "paper"), &PW, &PH);
      if ((w > h) != (PW > PH)) {
        double t = PW;
        PW = PH;
        PH = t;
      }
    }
    cairo_matrix_t mt;
    bp_fit(&mt, w, h, m, m, MAX(PW - 2 * m, 10), MAX(PH - 2 * m, 10));
    GString *o = g_string_new(NULL);
    PObj *res = bp_dict(pdf), *xo = bp_dict(pdf);
    pdf__dset(xo, "Im", bp_ref(pdf, img));
    pdf__dset(res, "XObject", xo);
    bp_ops(o, "cm /Im Do", 6, w * mt.xx, 0.0, 0.0, h * mt.yy, mt.x0, mt.y0);
    bp_page_new(pdf, PW, PH, o->str, o->len, res);
    g_string_free(o, TRUE);
    ok = bp_step(j, i + 1, j->nin);
  }
  if (!ok) {
    cats_pdf_free(pdf);
    return 0;
  }
  return bp_finish(j, pdf, 0, NULL, ".pdf");
}
static int bp_file_cmp(const void *a, const void *b) /* "page2" before "page10" */
{
  const char *p = ((const BpFile *)a)->name, *q = ((const BpFile *)b)->name;
  while (*p && *q) {
    if (g_ascii_isdigit(*p) && g_ascii_isdigit(*q)) {
      char *e, *f;
      unsigned long x = strtoul(p, &e, 10), y = strtoul(q, &f, 10);
      if (x != y) return x < y ? -1 : 1;
      p = e;
      q = f;
      continue;
    }
    if (*p != *q) return (guchar)*p - (guchar)*q;
    p++;
    q++;
  }
  return (guchar)*p - (guchar)*q;
}
static int t_cbz2pdf(BpJob *j)
{
  BpUnzip z;
  if (!bp_unzip_open(&z, j->in[0].data, j->in[0].size)) return bp_fail(j, "This file could not be read as CBZ / ZIP");
  gsize pos = z.cd, at, total = 0;
  char *nm;
  GArray *f = g_array_new(FALSE, FALSE, sizeof(BpFile));
  while (bp_unzip_entry(&z, &pos, &nm, &at) && total < (gsize)1 << 30) {
    char *l = g_ascii_strdown(nm, -1);
    if (!strstr(nm, "__MACOSX") && (g_str_has_suffix(l, ".jpg") || g_str_has_suffix(l, ".jpeg") || g_str_has_suffix(l, ".png") || g_str_has_suffix(l, ".gif") || g_str_has_suffix(l, ".bmp"))) {
      BpFile b = {nm, NULL, 0};
      b.data = bp_unzip_data(&z, at, &b.size);
      total += b.size;
      if (b.data) {
        g_array_append_val(f, b);
        nm = NULL;
      }
    }
    g_free(l);
    g_free(nm);
  }
  if (!f->len) {
    g_array_free(f, TRUE);
    return bp_fail(j, "It contains no pictures");
  }
  g_array_sort(f, bp_file_cmp);
  const BpFile *old = j->in;
  char *first = g_array_index(f, BpFile, 0).name;
  g_array_index(f, BpFile, 0).name = old[0].name; /* the result is named after the archive */
  j->in = (BpFile *)(void *)f->data;
  j->nin = (int)f->len;
  int r = t_img2pdf(j);
  j->in = old;
  j->nin = 1;
  g_array_index(f, BpFile, 0).name = first;
  for (guint i = 0; i < f->len; i++) {
    g_free(g_array_index(f, BpFile, i).name);
    g_free(g_array_index(f, BpFile, i).data);
  }
  g_array_free(f, TRUE);
  return r;
}

/* ================================================================== optimize */

static int t_compress(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int q = 65, dim = 1600, ok = 1, c = 0;
  if (PS(j, "level", "low")) {
    q = 82;
    dim = 2600;
  }
  else if (PS(j, "level", "high")) {
    q = 45;
    dim = 1100;
  }
  else if (PS(j, "level", "none")) dim = 0;
  if (PI_(j, "maxpx") > 0) dim = PI_(j, "maxpx");
  if (PI_(j, "quality") > 0) q = PI_(j, "quality");
  for (guint i = 1, n = pdf->nx; i < n && ok; i++) {
    PObj *o = pdf__get(pdf, i);
    if (!o || o->type != PO_DICT) continue;
    bp_del(o, "PieceInfo");
    if (!o->has_stream) continue;
    ok = bp_step(j, (int)i, (int)n);
    gsize l;
    const char *stop;
    if (pdf__is_name(pdf__dget(pdf, o, "Subtype"), "Image")) {
      int w = (int)pdf__dnum(pdf, o, "Width", 0), h = (int)pdf__dnum(pdf, o, "Height", 0), bpc = (int)pdf__dnum(pdf, o, "BitsPerComponent", 8);
      PObj *mask = pdf__dget(pdf, o, "Mask"), *im = pdf__dget(pdf, o, "ImageMask"), *cs = pdf__dget(pdf, o, "ColorSpace");
      BpRaster r;
      if (!dim || o->slen < 3000 || w * (double)h < 64 * 64 || bpc < 8 || (im && im->type == PO_BOOL && im->v.b) || (mask && mask->type == PO_ARR) || pdf__is_name(cs, "DeviceGray") == 2) goto flate;
      if (!bp_image_decode(pdf, o, FALSE, &r)) goto flate;
      BpRaster s = bp_shrink(&r, dim);
      int ch = bp_is_gray(&s) ? 1 : 3;
      guint8 *px = bp_rgb(&s, ch, NULL), *d = bp_jpeg(px, s.w, s.h, ch, q, &l);
      g_free(px);
      g_free(r.px);
      g_free(s.px);
      if (d && l < o->slen * 0.95) {
        static const char *const gone[] = {"DecodeParms", "Decode", "DL", "Intent", "Alternates"};
        for (guint k = 0; k < G_N_ELEMENTS(gone); k++) bp_del(o, gone[k]);
        pdf__dset(o, "Width", bp_int(pdf, s.w));
        pdf__dset(o, "Height", bp_int(pdf, s.h));
        pdf__dset(o, "BitsPerComponent", bp_int(pdf, 8));
        pdf__dset(o, "ColorSpace", bp_name(pdf, ch == 1 ? "DeviceGray" : "DeviceRGB"));
        pdf__dset(o, "Filter", bp_name(pdf, "DCTDecode"));
        bp_stream_set(o, d, l);
        c++;
      } else g_free(d);
      continue;
    }
flate:
    if (!bp_raw(o, "Filter") || pdf__is_name(pdf__dget(pdf, o, "Type"), "Metadata")) continue;
    guint8 *d = pdf__stream(pdf, o, &l, &stop, NULL); /* LZW, ASCII85 and badly packed streams */
    if (d && !stop && l) {
      gsize zn;
      guint8 *z = pdf__deflate(d, l, &zn);
      if (zn < o->slen * 0.97) {
        pdf__dset(o, "Filter", bp_name(pdf, "FlateDecode"));
        bp_del(o, "DecodeParms");
        bp_stream_set(o, z, zn);
      }
      else g_free(z);
    }
    g_free(d);
  }
  if (!ok) {
    cats_pdf_free(pdf);
    return 0;
  }
  BpWOpt o = {0};
  gsize size;
  o.strip = PB(j, "strip");
  guint8 *d = bp_write_all(pdf, 0, &o, &size);
  cats_pdf_free(pdf);
  if (size >= j->in[0].size) {
    g_free(d);
    size = j->in[0].size;
    d = g_memdup2(j->in[0].data, size);
    bp_note(j, "%s", TR("It cannot be made smaller: this is the original file"));
  } else bp_note(j, "%.1f KB → %.1f KB (-%.0f%%), %s: %d", (double)j->in[0].size / 1024, (double)size / 1024, 100 - 100.0 * (double)size / (double)j->in[0].size, TR("recompressed images"), c);
  bp_out_suffix(j, "_compressed.pdf", d, size);
  return 1;
}
static int t_pagesize(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1;
  GArray *al = bp_alias_new();
  double PW, PH, m = PN(j, "margin") * MM;
  for (int i = 0; i < n && ok; i++) {
    double w, h;
    cairo_matrix_t mt;
    bp_paper(P(j, "paper"), &PW, &PH);
    cats_pdf_page_size(pdf, i, &w, &h);
    if (PS(j, "orient", "landscape") || (PS(j, "orient", "auto") && w > h)) {
      double t = PW;
      PW = PH;
      PH = t;
    }
    if (PB(j, "scale")) bp_fit(&mt, w, h, m, m, MAX(PW - 2 * m, 10), MAX(PH - 2 * m, 10));
    else cairo_matrix_init(&mt, 1, 0, 0, 1, (PW - w) / 2, (PH - h) / 2);
    bp_repage(pdf, i, PW, PH, &mt, al, i, NULL);
    ok = bp_step(j, i + 1, n);
  }
  if (!ok) {
    cats_pdf_free(pdf);
    g_array_free(al, TRUE);
    return 0;
  }
  return bp_finish_new(j, pdf, n, al, "_resized.pdf");
}
static int t_rewrite(BpJob *j) /* repair, unlock / decrypt */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  const char *id = j->tool->id;
  if (!strcmp(id, "repair")) bp_note(j, TR("%s; wrote %d pages anew"), pdf->rebuilt ? TR("Rebuilt the damaged cross references") : TR("The structure was intact"), cats_pdf_page_count(pdf));
  return bp_finish(j, pdf, 0, NULL, !strcmp(id, "repair") ? "_repaired.pdf" : "_unlocked.pdf");
}
/* the pictures of pages packed on other threads while the next pages are drawn */
typedef struct {
  BpRaster r;
  int quality;
  gboolean gray;
  BpPic pic;
} BpRasterJob;
static void bp_raster_work(void *p)
{
  BpRasterJob *e = p;
  BpRaster *r = &e->r;
  if (e->gray) {
    guint8 *g = bp_rgb(r, 1, NULL);
    for (gsize k = 0; k < (gsize)r->w * r->h; k++) r->px[k * 4] = r->px[k * 4 + 1] = r->px[k * 4 + 2] = g[k];
    g_free(g);
  }
  bp_pic_make(&e->pic, r, e->quality, TRUE);
}
/* the page of a packed picture: the objects come in the same order as when everything runs on one thread */
static void bp_raster_page(CatsPdf *o, BpRasterJob *e, double W, double H)
{
  GString *c = g_string_new(NULL);
  PObj *res = bp_dict(o), *xo = bp_dict(o);
  pdf__dset(xo, "Im", bp_ref(o, bp_pic_add(o, &e->pic)));
  pdf__dset(res, "XObject", xo);
  bp_ops(c, "cm /Im Do", 6, W, 0.0, 0.0, H, 0.0, 0.0);
  bp_page_new(o, W, H, c->str, c->len, res);
  g_string_free(c, TRUE);
}
static int t_rasterize(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0), *o;
  if (!pdf) return 0;
  int n = cats_pdf_page_count(pdf), ok = 1, nt = bs_thread_count(), head = 0, busy = 0, done = 0;
  double dpi = CLAMP(PN(j, "dpi"), 36, 600), pw[8], ph[8];
  BpRasterJob e[8];
  BsThread th[8];
  o = bp_empty();
  for (int i = 0; i < n && ok; i++) {
    BpRaster r;
    double W, H;
    if (!bp_render(pdf, i, dpi, &r)) {
      ok = bp_fail(j, "A page could not be rendered");
      break;
    }
    cats_pdf_page_size(pdf, i, &W, &H);
    int lim = bp_pages_at_once(nt, r.w, r.h);
    while (ok && busy >= lim) {                              /* the oldest page is packed: it comes first */
      bs_thread_join(&th[head]);
      bp_raster_page(o, &e[head], pw[head], ph[head]);
      ok = bp_step(j, ++done, n);
      head = (head + 1) % nt;
      busy--;
    }
    if (!ok) { g_free(r.px); break; }
    int k = (head + busy) % nt;
    e[k] = (BpRasterJob) {r, CLAMP(PI_(j, "quality"), 1, 100), PB(j, "gray"), {0}};
    pw[k] = W;
    ph[k] = H;
    bs_thread_start(&th[k], bp_raster_work, &e[k]);
    busy++;
  }
  for (; busy; busy--, head = (head + 1) % nt) {             /* the rest, in order */
    bs_thread_join(&th[head]);
    if (ok) {
      bp_raster_page(o, &e[head], pw[head], ph[head]);
      ok = bp_step(j, ++done, n);
    } else {
      g_free(e[head].pic.px); g_free(e[head].pic.jd); g_free(e[head].pic.a);
    }
  }
  cats_pdf_free(pdf);
  if (!ok) {
    cats_pdf_free(o);
    return 0;
  }
  return bp_finish(j, o, 0, NULL, "_raster.pdf");
}

/* ================================================================== secure */

static int t_encrypt(BpJob *j)
{
  gboolean perm = !strcmp(j->tool->id, "permissions");
  const char *user = perm ? "" : P(j, "user"), *owner = P(j, "owner");
  if (!perm && !*user) return bp_fail(j, "Enter the password that opens the file");
  if (perm && !*owner) return bp_fail(j, "Enter the owner password");
  if (!perm && strcmp(user, P(j, "again"))) return bp_fail(j, "The two passwords are different");
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  char own[33];
  if (!*owner) { /* without one the reader could lift the restrictions with the user password */
    guint8 r[16];
    if (!bpc_random(r, 16)) {
      cats_pdf_free(pdf);
      return bp_fail(j, "No system randomness: cannot encrypt");
    }
    for (int i = 0; i < 16; i++) snprintf(own + i * 2, 3, "%02x", r[i]);
    owner = own;
  }
  guint32 p = 0xFFFFF0C0u | 512; /* reserved bits; reading for accessibility is always allowed */
  if (PB(j, "print")) p |= 4 | 2048;
  if (PB(j, "copy")) p |= 16;
  if (PB(j, "modify")) p |= 8 | 1024;
  if (PB(j, "annotate")) p |= 32 | 256;
  BpEnc e = {user, owner, (int)p};
  BpWOpt o = {0};
  o.enc = &e;
  bp_del(pdf->root, "Extensions");
  return bp_finish(j, pdf, 0, &o, perm ? "_restricted.pdf" : "_encrypted.pdf");
}
static gboolean bp_action_bad(CatsPdf *pdf, PObj *a)
{
  const char *s = pdf__dname(pdf, a, "S");
  return s && (!strcmp(s, "JavaScript") || !strcmp(s, "Launch") || !strcmp(s, "ImportData") || !strcmp(s, "SubmitForm") || !strcmp(s, "Rendition") || !strcmp(s, "GoToE") || !strcmp(s, "RichMediaExecute"));
}
static int t_sanitize(BpJob *j) /* also: remove metadata */
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  BpWOpt o = {0};
  gboolean all = !strcmp(j->tool->id, "sanitize");
  int act = 0, n = cats_pdf_page_count(pdf);
  o.strip = !all || PB(j, "meta");
  for (guint i = 1; i < pdf->nx; i++) {
    PObj *d = pdf__get(pdf, i);
    if (!d || d->type != PO_DICT) continue;
    if (o.strip && bp_raw(d, "Metadata")) bp_del(d, "Metadata");
    if (o.strip) {
      bp_del(d, "PieceInfo");
      bp_del(d, "LastModified");
      bp_del(d, "Thumb");
    }
    if (!all || !PB(j, "scripts")) continue;
    if (bp_raw(d, "AA")) {
      bp_del(d, "AA");
      act++;
    }
    PObj *a = pdf__dget(pdf, d, "A");
    if (a && a->type == PO_DICT && bp_action_bad(pdf, a)) {
      bp_del(d, "A");
      act++;
    }
    a = pdf__dget(pdf, d, "OpenAction");
    if (a && a->type == PO_DICT) {
      bp_del(d, "OpenAction");
      act++;
    }
    if (pdf__dget(pdf, d, "S") && bp_raw(d, "Next")) bp_del(d, "Next");
  }
  if (all) {
    PObj *nm = bp_clone(pdf, pdf__dget(pdf, pdf->root, "Names"));
    if (PB(j, "scripts")) {
      if (bp_raw(nm, "JavaScript")) {
        bp_del(nm, "JavaScript");
        act++;
      }
      for (int i = 0; i < n; i++) { /* annotations written directly into the page */
        PObj *an = pdf__dget(pdf, pdf__page(pdf, i)->dict, "Annots");
        for (guint k = 0; k < pdf__alen(an); k++) {
          PObj *a = pdf__aget(pdf, an, k), *x = pdf__dget(pdf, a, "A");
          if (x && x->type == PO_DICT && bp_action_bad(pdf, x)) {
            bp_del(a, "A");
            act++;
          }
          if (bp_raw(a, "AA")) {
            bp_del(a, "AA");
            act++;
          }
        }
      }
    }
    if (PB(j, "files")) {
      bp_del(nm, "EmbeddedFiles");
      bp_del(pdf->root, "AF");
    }
    pdf__dset(pdf->root, "Names", nm);
    if (PB(j, "files") || PB(j, "annots")) for (int i = 0; i < n; i++) {
        PObj *d = pdf__page(pdf, i)->dict, *a = pdf__dget(pdf, d, "Annots"), *k = bp_arr(pdf);
        for (guint q = 0; q < pdf__alen(a); q++) {
          const char *s = pdf__dname(pdf, pdf__aget(pdf, a, q), "Subtype");
          gboolean keep = s && (!strcmp(s, "Link") || !strcmp(s, "Widget"));
          if (!PB(j, "annots")) keep = !(s && (!strcmp(s, "FileAttachment") || !strcmp(s, "RichMedia") || !strcmp(s, "Movie") || !strcmp(s, "Sound")));
          if (keep) pdf__apush(k, g_ptr_array_index(a->v.a, q));
        }
        if (k->v.a->len) pdf__dset(d, "Annots", k);
        else bp_del(d, "Annots");
      }
    bp_note(j, TR("Scripts and automatic actions removed: %d"), act);
  }
  if (o.strip) bp_note(j, "%s", TR("Removed the document information and metadata"));
  return bp_finish(j, pdf, 0, &o, all ? "_clean.pdf" : "_nometa.pdf");
}
static int t_flatten(BpJob *j)
{
  CatsPdf *pdf = bp_load(j, 0);
  if (!pdf) return 0;
  BpWOpt o = {0};
  int w = PI_(j, "what");
  for (int i = 0; i < cats_pdf_page_count(pdf); i++) bp_flatten(pdf, i, w);
  o.no_forms = w != 2;
  return bp_finish(j, pdf, 0, &o, "_flat.pdf");
}

/* ================================================================== the table */

#define PW_ {"password", BP_PASS, "Password of the PDF (if it has one)", "", NULL}
#define PG_(d) {"pages", BP_TEXT, "Pages", d, "e.g. 1-3, 5, 8-, odd, even, last"}
#define END_ {NULL, BP_TEXT, NULL, NULL, NULL}
#define PAPERS_ "a4=A4;a3=A3;a5=A5;b4=B4 (JIS);b5=B5 (JIS);letter=Letter;legal=Legal"
#define POS_ "tl=Top left;tc=Top;tr=Top right;ml=Left;mc=Centre;mr=Right;bl=Bottom left;bc=Bottom;br=Bottom right"
#define FONT_ {"font", BP_SELECT, "Typeface", "sans", "sans=Sans serif;serif=Serif"}
#define TEXTPAGE_ {"paper", BP_SELECT, "Paper", "a4", PAPERS_ ";hagaki=Postcard"}, {"landscape", BP_CHECK, "Landscape", "0", NULL}, \
  {"size", BP_NUM, "Font size (pt)", "10.5", NULL}, {"margin", BP_NUM, "Margin (mm)", "20", NULL}

static const BpParam p_pw[] = {PW_, END_};
static const BpParam p_merge[] = {{"marks", BP_CHECK, "Bookmark every file by its name", "1", NULL}, PW_, END_};
static const BpParam p_alt[] = {{"reverse", BP_CHECK, "Take the second file from its last page (back sides scanned in reverse)", "0", NULL}, PW_, END_};
static const BpParam p_split[] = {{"mode", BP_SELECT, "Split by", "every", "every=Number of pages;ranges=Page ranges;marks=Top-level bookmarks"},
  {"every", BP_NUM, "Pages per file", "1", NULL}, {"ranges", BP_TEXT, "Ranges (separated by ;)", "", "e.g. 1-3; 4-6; 7-"}, PW_, END_
};
static const BpParam p_pages[] = {PG_(""), PW_, END_};
static const BpParam p_order[] = {{"pages", BP_TEXT, "New order", "", "e.g. 3, 1, 2, 2, 5-"}, PW_, END_};
static const BpParam p_rotate[] = {{"angle", BP_SELECT, "Angle", "90", "90=90° right;180=180°;270=90° left"}, PG_("all"), PW_, END_};
static const BpParam p_rotfree[] = {{"angle", BP_NUM, "Angle (clockwise)", "2", NULL}, {"expand", BP_CHECK, "Enlarge the page so that nothing is cut off", "1", NULL}, PG_("all"), PW_, END_};
static const BpParam p_allpages[] = {PG_("all"), PW_, END_};
static const BpParam p_blank[] = {{"after", BP_TEXT, "After page (0 = start, last = end)", "last", NULL}, {"count", BP_NUM, "How many", "1", NULL}, PW_, END_};
static const BpParam p_noblank[] = {{"ink", BP_NUM, "Counts as blank up to this much ink (%)", "0.1", NULL}, PW_, END_};
static const BpParam p_divide[] = {{"dir", BP_SELECT, "Split", "v", "v=Left and right;h=Top and bottom"}, {"wide", BP_CHECK, "Only split double pages", "1", NULL}, {"rtl", BP_CHECK, "Right half first (right-to-left books)", "0", NULL}, PW_, END_};
#define GRID_ "2x1=2 up;2x2=4 up;3x2=6 up;4x2=8 up;3x3=9 up;4x4=16 up;1x2=2 up, stacked"
static const BpParam p_nup[] = {{"grid", BP_SELECT, "Pages per sheet", "2x1", GRID_}, {"paper", BP_SELECT, "Paper", "a4", PAPERS_}, {"order", BP_SELECT, "Order", "h", "h=Across;v=Down"}, {"rtl", BP_CHECK, "Right to left", "0", NULL},
  {"gap", BP_NUM, "Gap (mm)", "3", NULL}, {"margin", BP_NUM, "Margin (mm)", "5", NULL}, {"border", BP_CHECK, "Draw borders", "0", NULL}, PW_, END_
};
static const BpParam p_booklet[] = {{"paper", BP_SELECT, "Paper (landscape)", "a4", "auto=Two original pages;" PAPERS_}, {"rtl", BP_CHECK, "Bound on the right", "0", NULL}, {"gap", BP_NUM, "Gutter (mm)", "0", NULL}, PW_, END_};
static const BpParam p_single[] = {{"dir", BP_SELECT, "Joining direction", "v", "v=Vertical;h=Horizontal"}, {"gap", BP_NUM, "Gap (mm)", "0", NULL}, PW_, END_};
static const BpParam p_poster[] = {{"grid", BP_SELECT, "Sheets", "2x2", "2x1=2 (2x1);1x2=2 (1x2);2x2=4 (2x2);3x2=6 (3x2);3x3=9 (3x3);4x4=16 (4x4)"}, {"paper", BP_SELECT, "Paper", "a4", PAPERS_},
  {"overlap", BP_NUM, "Overlap (mm)", "10", NULL}, {"margin", BP_NUM, "Margin (mm)", "5", NULL}, {"marks", BP_CHECK, "Cutting lines", "1", NULL}, PW_, END_
};
static const BpParam p_meta[] = {{"Title", BP_TEXT, "Title", "", NULL}, {"Author", BP_TEXT, "Author", "", NULL}, {"Subject", BP_TEXT, "Subject", "", NULL}, {"Keywords", BP_TEXT, "Keywords", "", NULL}, {"Creator", BP_TEXT, "Creator", "", NULL}, PW_, END_};
static const BpParam p_compare[] = {{"dpi", BP_NUM, "Resolution (dpi)", "100", NULL}, {"tolerance", BP_NUM, "Ignore colour differences up to (%)", "12", NULL}, {"only", BP_CHECK, "Only output pages that differ", "0", NULL}, PW_, END_};
static const BpParam p_numbers[] = {{"format", BP_TEXT, "Page number format", "{n}", "e.g. {n} / {total}, - {n} -"}, {"pos", BP_SELECT, "Position", "bc", "bl=Bottom left;bc=Bottom centre;br=Bottom right;tl=Top left;tc=Top centre;tr=Top right"},
  {"mirror", BP_CHECK, "Swap sides on even pages", "0", NULL}, {"start", BP_NUM, "First number", "1", NULL}, {"digits", BP_NUM, "Digits (padded with 0)", "1", NULL}, {"size", BP_NUM, "Font size (pt)", "10", NULL}, FONT_,
  {"color", BP_COLOR, "Colour", "#222222", NULL}, {"margin", BP_NUM, "Distance from the edge (mm)", "10", NULL}, PG_("all"), PW_, END_
};
#define HFH_ "You can use {n} {total} {date} {file}"
static const BpParam p_hf[] = {{"tl", BP_TEXT, "Top left", "", HFH_}, {"tc", BP_TEXT, "Top centre", "{file}", NULL}, {"tr", BP_TEXT, "Top right", "", NULL}, {"bl", BP_TEXT, "Bottom left", "{date}", NULL}, {"bc", BP_TEXT, "Bottom centre", "", NULL}, {"br", BP_TEXT, "Bottom right", "{n} / {total}", NULL},
  {"size", BP_NUM, "Font size (pt)", "9", NULL}, FONT_, {"color", BP_COLOR, "Colour", "#555555", NULL}, {"margin", BP_NUM, "Distance from the edge (mm)", "10", NULL}, PG_("all"), PW_, END_
};
static const BpParam p_wm[] = {{"text", BP_TEXT, "Text", "CONFIDENTIAL", NULL}, {"image", BP_FILE, "or a picture", "", NULL}, {"size", BP_NUM, "Size (text: pt, picture: % of the width, 0 = automatic)", "0", NULL}, {"angle", BP_NUM, "Angle", "45", NULL}, {"opacity", BP_NUM, "Opacity (%)", "18", NULL},
  {"color", BP_COLOR, "Colour", "#d02020", NULL}, {"pos", BP_SELECT, "Position", "mc", POS_}, {"tile", BP_CHECK, "Repeat over the whole page", "0", NULL}, {"under", BP_CHECK, "Behind the contents", "0", NULL}, {"margin", BP_NUM, "Distance from the edge (mm)", "10", NULL}, PG_("all"), PW_, END_
};
static const BpParam p_stamp[] = {{"preset", BP_SELECT, "Stamp", "承認済", "承認済=承認済 (approved);却下=却下 (rejected);社外秘=社外秘 (internal);下書き=下書き (draft);写し=写し (copy);APPROVED=Approved;REJECTED=Rejected;CONFIDENTIAL=Confidential;DRAFT=Draft;PAID=Paid"},
  {"text", BP_TEXT, "Own text (instead)", "", NULL}, {"date", BP_CHECK, "With the date", "1", NULL}, {"pos", BP_SELECT, "Position", "tr", POS_}, {"size", BP_NUM, "Font size (pt)", "24", NULL}, {"angle", BP_NUM, "Angle", "0", NULL}, {"opacity", BP_NUM, "Opacity (%)", "85", NULL},
  {"color", BP_COLOR, "Colour", "#d02020", NULL}, {"margin", BP_NUM, "Distance from the edge (mm)", "12", NULL}, PG_("1"), PW_, END_
};
static const BpParam p_sign[] = {{"image", BP_FILE, "Picture of the signature", "", NULL}, {"clear", BP_CHECK, "Make the white background transparent", "1", NULL}, {"width", BP_NUM, "Width (mm)", "40", NULL}, {"pos", BP_SELECT, "Position", "br", POS_}, {"x", BP_NUM, "Distance from the side (mm)", "20", NULL}, {"y", BP_NUM, "Distance from top or bottom (mm)", "25", NULL}, PG_("last"), PW_, END_};
static const BpParam p_crop[] = {{"auto", BP_CHECK, "Find the margins automatically (the values are what stays)", "0", NULL}, {"left", BP_NUM, "Left (mm)", "10", NULL}, {"top", BP_NUM, "Top (mm)", "10", NULL}, {"right", BP_NUM, "Right (mm)", "10", NULL}, {"bottom", BP_NUM, "Bottom (mm)", "10", NULL}, PG_("all"), PW_, END_};
static const BpParam p_marks[] = {{"marks", BP_AREA, "Bookmarks (indent for levels)", "", "Chapter 1 | 1"}, PW_, END_};
static const BpParam p_toc[] = {{"title", BP_TEXT, "Heading", "目次", NULL}, {"size", BP_NUM, "Font size (pt)", "11", NULL}, {"shift", BP_CHECK, "Count the contents pages", "1", NULL}, {"marks", BP_AREA, "Entries (empty = from the bookmarks)", "", "Chapter 1 | 1"}, PW_, END_};
static const BpParam p_color[] = {{"color", BP_COLOR, "Colour", "#fff8e1", NULL}, PG_("all"), PW_, END_};
static const BpParam p_tcolor[] = {{"color", BP_COLOR, "Text colour", "#1a237e", NULL}, PG_("all"), PW_, END_};
static const BpParam p_noann[] = {{"links", BP_CHECK, "Links too", "0", NULL}, {"forms", BP_CHECK, "Form fields too", "0", NULL}, PG_("all"), PW_, END_};
static const BpParam p_form[] = {{"fields", BP_AREA, "name = value (check boxes: on / off)", "", NULL}, {"flatten", BP_CHECK, "Make it uneditable afterwards", "0", NULL}, PW_, END_};
static const BpParam p_layers[] = {{"layers", BP_AREA, "layer = on / off", "", NULL}, PW_, END_};
static const BpParam p_img[] = {{"paper", BP_SELECT, "Paper", "a4", "fit=Fit the picture;" PAPERS_}, {"margin", BP_NUM, "Margin (mm)", "0", NULL}, {"dpi", BP_NUM, "Resolution (dpi, when fitting the picture)", "150", NULL}, END_};
static const BpParam p_cbz[] = {{"paper", BP_SELECT, "Paper", "fit", "fit=Fit the picture;" PAPERS_}, {"margin", BP_NUM, "Margin (mm)", "0", NULL}, {"dpi", BP_NUM, "Resolution (dpi)", "150", NULL}, END_};
static const BpParam p_text[] = {TEXTPAGE_, {"font", BP_SELECT, "Typeface", "sans", "sans=Sans serif;serif=Serif;mono=Monospace"}, END_};
static const BpParam p_json[] = {TEXTPAGE_, {"font", BP_SELECT, "Typeface", "mono", "mono=Monospace;sans=Sans serif"}, END_};
static const BpParam p_doc[] = {TEXTPAGE_, FONT_, END_};
static const BpParam p_csv[] = {TEXTPAGE_, {"header", BP_CHECK, "The first row is a header", "1", NULL}, FONT_, END_};
#define DPI_ {"dpi", BP_NUM, "Resolution (dpi)", "150", NULL}
#define GRAY_ {"gray", BP_CHECK, "Greyscale", "0", NULL}
static const BpParam p_tojpg[] = {DPI_, {"quality", BP_NUM, "Quality (1-100)", "88", NULL}, GRAY_, PG_("all"), PW_, END_};
static const BpParam p_topng[] = {DPI_, GRAY_, PG_("all"), PW_, END_};
static const BpParam p_totxt[] = {{"mark", BP_CHECK, "Mark the pages", "0", NULL}, PG_("all"), PW_, END_};
static const BpParam p_epub[] = {{"layout", BP_SELECT, "Layout", "text", "text=Reflowable text;image=Each page as a picture (fixed layout)"}, {"dpi", BP_NUM, "Resolution of the pictures (dpi)", "150", NULL},
  {"quality", BP_NUM, "Quality (1-100)", "85", NULL}, {"rtl", BP_CHECK, "Pages turn right to left", "0", NULL}, PW_, END_
};
static const BpParam p_table[] = {{"format", BP_SELECT, "File format", "xlsx", "xlsx=Excel (.xlsx);csv=CSV"}, PG_("all"), PW_, END_};
static const BpParam p_images[] = {{"min", BP_NUM, "Skip pictures smaller than (px)", "16", NULL}, PW_, END_};
static const BpParam p_compress[] = {{"level", BP_SELECT, "Compression", "mid", "low=Light (best quality);mid=Standard;high=Strong (smallest);none=Leave the images alone"}, {"maxpx", BP_NUM, "Longest side of images (px, 0 = automatic)", "0", NULL}, {"quality", BP_NUM, "JPEG quality (0 = automatic)", "0", NULL}, {"strip", BP_CHECK, "Remove the document information", "0", NULL}, PW_, END_};
static const BpParam p_size[] = {{"paper", BP_SELECT, "Paper", "a4", PAPERS_ ";hagaki=Postcard"}, {"orient", BP_SELECT, "Orientation", "auto", "auto=As each page is;portrait=Portrait;landscape=Landscape"}, {"scale", BP_CHECK, "Scale to fit", "1", NULL}, {"margin", BP_NUM, "Margin (mm)", "0", NULL}, PW_, END_};
static const BpParam p_raster[] = {DPI_, {"quality", BP_NUM, "Quality (1-100)", "80", NULL}, GRAY_, PW_, END_};
#define PERMS_ {"print", BP_CHECK, "Allow printing", "1", NULL}, {"copy", BP_CHECK, "Allow copying text", "1", NULL}, {"modify", BP_CHECK, "Allow changes", "0", NULL}, {"annotate", BP_CHECK, "Allow comments and filling in forms", "1", NULL}
static const BpParam p_enc[] = {{"user", BP_PASS, "Password to open", "", NULL}, {"again", BP_PASS, "Repeat it", "", NULL}, {"owner", BP_PASS, "Owner password (optional)", "", NULL}, PERMS_, {"password", BP_PASS, "Current password (if it has one)", "", NULL}, END_};
static const BpParam p_perm[] = {{"owner", BP_PASS, "Owner password", "", NULL}, PERMS_, {"password", BP_PASS, "Current password (if it has one)", "", NULL}, END_};
static const BpParam p_dec[] = {{"password", BP_PASS, "Password", "", NULL}, END_};
static const BpParam p_clean[] = {{"scripts", BP_CHECK, "JavaScript and automatic actions", "1", NULL}, {"files", BP_CHECK, "Attachments", "1", NULL}, {"meta", BP_CHECK, "Document information and metadata", "1", NULL}, {"annots", BP_CHECK, "Comments and other annotations", "0", NULL}, PW_, END_};
static const BpParam p_flat[] = {{"what", BP_SELECT, "What", "0", "0=Everything;1=Form fields only;2=Annotations only"}, PW_, END_};
static const BpParam p_none[] = {END_};

const char *const bp_cat_names[BP_CAT_N] = {"Organize", "Edit", "To PDF", "From PDF", "Optimize", "Secure"};

#define O_ BP_CAT_ORGANIZE
#define E_ BP_CAT_EDIT
#define T_ BP_CAT_TO_PDF
#define F_ BP_CAT_FROM_PDF
#define Z_ BP_CAT_OPTIMIZE
#define S_ BP_CAT_SECURE
#define I(c) c
const BpTool bp_tools[] = {
  {"merge", O_, I("\uf5fd"), "Merge", "Combine several PDFs into one", BP_IN_PDF, 2, p_merge, t_merge, NULL},
  {"split", O_, I("\uf0c4"), "Split", "Split by page count, ranges or bookmarks", BP_IN_PDF, 1, p_split, t_split, NULL},
  {"extract", O_, I("\uf56e"), "Extract pages", "Make a PDF of the pages you need", BP_IN_PDF, 1, p_pages, t_extract, NULL},
  {"delete", O_, I("\uf2ed"), "Delete pages", "Remove pages you do not need", BP_IN_PDF, 1, p_pages, t_extract, NULL},
  {"organize", O_, I("\uf0dc"), "Reorder", "Change the order of pages, repeat pages", BP_IN_PDF, 1, p_order, t_extract, NULL},
  {"rotate", O_, I("\uf2f9"), "Rotate", "Rotate pages in steps of 90°", BP_IN_PDF, 1, p_rotate, t_rotate, NULL},
  {"rotate-free", O_, I("\uf021"), "Rotate freely", "Rotate by any angle", BP_IN_PDF, 1, p_rotfree, t_rotate_free, NULL},
  {"reverse", O_, I("\uf885"), "Reverse", "Put the last page first", BP_IN_PDF, 1, p_pw, t_extract, NULL},
  {"blank-add", O_, I("\uf15b"), "Add blank pages", "Insert blank pages anywhere", BP_IN_PDF, 1, p_blank, t_blank_add, NULL},
  {"blank-remove", O_, I("\uf12d"), "Remove blank pages", "Find and remove empty pages", BP_IN_PDF, 1, p_noblank, t_blank_remove, NULL},
  {"divide", O_, I("\uf0db"), "Divide pages", "Cut each page into two halves", BP_IN_PDF, 1, p_divide, t_divide, NULL},
  {"nup", O_, I("\uf00a"), "N-up", "Several pages on one sheet", BP_IN_PDF, 1, p_nup, t_nup, NULL},
  {"booklet", O_, I("\uf518"), "Booklet", "Impose pages for a folded booklet", BP_IN_PDF, 1, p_booklet, t_booklet, NULL},
  {"single", O_, I("\uf338"), "One long page", "Join all pages into a single one", BP_IN_PDF, 1, p_single, t_single, NULL},
  {"poster", O_, I("\uf5a0"), "Poster", "Enlarge a page over several sheets", BP_IN_PDF, 1, p_poster, t_poster, NULL},
  {"alternate", O_, I("\uf074"), "Alternate merge", "Interleave pages, e.g. scanned fronts and backs", BP_IN_PDF, 2, p_alt, t_merge, NULL},
  {"attach", O_, I("\uf0c6"), "Add attachments", "Attach the other files to the first PDF", BP_IN_PDF | BP_IN_ANY, 2, p_pw, t_attach, NULL},
  {"attach-get", O_, I("\uf019"), "Extract attachments", "Save the files inside a PDF", BP_IN_PDF, 1, p_pw, t_attach_get, NULL},
  {"attach-del", O_, I("\uf127"), "Remove attachments", "Delete all files inside a PDF", BP_IN_PDF, 1, p_pw, t_attach_del, NULL},
  {"info", O_, I("\uf05a"), "PDF information", "Page sizes, properties and contents", BP_IN_PDF, 1, p_pw, t_info, NULL},
  {"metadata", O_, I("\uf02b"), "Edit metadata", "Change title, author and keywords", BP_IN_PDF, 1, p_meta, t_meta, pf_meta},
  {"compare", O_, I("\uf24e"), "Compare", "Show two PDFs side by side with the differences", BP_IN_PDF, 2, p_compare, t_compare, NULL},
  {"zip", O_, I("\uf1c6"), "To ZIP", "Put several files into one ZIP", BP_IN_ANY, 0, p_none, t_zip, NULL},

  {"page-numbers", E_, I("\uf292"), "Page numbers", "Number the pages", BP_IN_PDF, 1, p_numbers, t_numbers, NULL},
  {"header-footer", E_, I("\uf0c9"), "Header and footer", "Date, file name and page numbers", BP_IN_PDF, 1, p_hf, t_numbers, NULL},
  {"watermark", E_, I("\uf043"), "Watermark", "Put a faint text or picture on the pages", BP_IN_PDF, 1, p_wm, t_watermark, NULL},
  {"stamp", E_, I("\uf5bf"), "Stamp", "Approved, draft, confidential ...", BP_IN_PDF, 1, p_stamp, t_watermark, NULL},
  {"sign", E_, I("\uf5b7"), "Sign", "Place a picture of your signature", BP_IN_PDF, 1, p_sign, t_sign, NULL},
  {"crop", E_, I("\uf125"), "Crop", "Trim margins, also automatically", BP_IN_PDF, 1, p_crop, t_crop, NULL},
  {"bookmarks", E_, I("\uf02e"), "Edit bookmarks", "Add, change and delete bookmarks", BP_IN_PDF, 1, p_marks, t_marks, pf_marks},
  {"toc", E_, I("\uf03a"), "Table of contents", "A linked contents page from the bookmarks", BP_IN_PDF, 1, p_toc, t_toc, NULL},
  {"form-fill", E_, I("\uf14a"), "Fill in forms", "Fill in the fields of a form", BP_IN_PDF, 1, p_form, t_form, pf_form},
  {"invert", E_, I("\uf042"), "Invert colours", "A dark version of the document", BP_IN_PDF, 1, p_allpages, t_blend, NULL},
  {"background", E_, I("\uf576"), "Background colour", "Give the pages a colour", BP_IN_PDF, 1, p_color, t_blend, NULL},
  {"text-color", E_, I("\uf031"), "Text colour", "Change the colour of all text", BP_IN_PDF, 1, p_tcolor, t_textcolor, NULL},
  {"deskew", E_, I("\uf0d0"), "Deskew", "Straighten crooked scans", BP_IN_PDF, 1, p_allpages, t_rotate_free, NULL},
  {"annots-remove", E_, I("\uf4b3"), "Remove annotations", "Delete comments and highlights", BP_IN_PDF, 1, p_noann, t_annots_del, NULL},
  {"layers", E_, I("\uf0c5"), "Layers", "Show or hide layers", BP_IN_PDF, 1, p_layers, t_layers, pf_layers},

  {"img2pdf", T_, I("\uf03e"), "Images to PDF", "From JPG, PNG, BMP, GIF, PSD and SVG", BP_IN_IMAGE, 0, p_img, t_img2pdf, NULL},
  {"txt2pdf", T_, I("\uf15c"), "Text to PDF", "From plain text", BP_IN_TEXT, 1, p_text, t_txt2pdf, NULL},
  {"md2pdf", T_, I("\uf1dd"), "Markdown to PDF", "With headings, tables and lists", BP_IN_TEXT, 1, p_doc, t_md2pdf, NULL},
  {"html2pdf", T_, I("\uf121"), "HTML to PDF", "The text of a page (without its CSS)", BP_IN_TEXT, 1, p_doc, t_html2pdf, NULL},
  {"office2pdf", T_, I("\uf1c2"), "Office to PDF", "Text, tables and pictures of docx, xlsx, pptx (simplified)", BP_IN_ANY, 1, p_doc, t_office2pdf, NULL},
  {"epub2pdf", T_, I("\uf02d"), "EPUB to PDF", "Turn an e-book into a PDF", BP_IN_ANY, 1, p_doc, t_epub2pdf, NULL},
  {"cbz2pdf", T_, I("\uf302"), "CBZ / ZIP to PDF", "An archive of pictures as one PDF", BP_IN_ANY, 1, p_cbz, t_cbz2pdf, NULL},
  {"csv2pdf", T_, I("\uf0ce"), "CSV to PDF", "Laid out as a table", BP_IN_TEXT, 1, p_csv, t_csv2pdf, NULL},
  {"json2pdf", T_, I("\uf1c9"), "JSON to PDF", "Indented and readable", BP_IN_TEXT, 1, p_json, t_json2pdf, NULL},

  {"pdf2jpg", F_, I("\uf1c5"), "PDF to JPG", "Every page as a JPEG picture", BP_IN_PDF, 1, p_tojpg, t_pdf2img, NULL},
  {"pdf2png", F_, I("\uf1c5"), "PDF to PNG", "Every page as a PNG picture", BP_IN_PDF, 1, p_topng, t_pdf2img, NULL},
  {"pdf2tiff", F_, I("\uf1c5"), "PDF to TIFF", "All pages in one TIFF file", BP_IN_PDF, 1, p_topng, t_pdf2img, NULL},
  {"pdf2bmp", F_, I("\uf1c5"), "PDF to BMP", "Every page as a BMP picture", BP_IN_PDF, 1, p_topng, t_pdf2img, NULL},
  {"pdf2txt", F_, I("\uf15c"), "PDF to text", "Extract the text", BP_IN_PDF, 1, p_totxt, t_pdf2txt, NULL},
  {"pdf2docx", F_, I("\uf1c2"), "PDF to Word", "The text as an editable docx (simplified)", BP_IN_PDF, 1, p_pw, t_pdf2docx, NULL},
  {"pdf2epub", F_, I("\uf02d"), "PDF to EPUB", "An e-book: the text to reflow, or the pages as pictures", BP_IN_PDF, 1, p_epub, t_pdf2epub, NULL},
  {"pdf2xlsx", F_, I("\uf1c3"), "PDF to Excel / CSV", "Tables as rows and columns", BP_IN_PDF, 1, p_table, t_pdf2table, NULL},
  {"pdf2json", F_, I("\uf1c9"), "PDF to JSON", "Text with positions, and properties", BP_IN_PDF, 1, p_pw, t_pdf2json, NULL},
  {"images", F_, I("\uf302"), "Extract images", "Save the pictures inside a PDF", BP_IN_PDF, 1, p_images, t_extract_images, NULL},
  {"greyscale", F_, I("\uf53f"), "Greyscale", "Turn the pages grey", BP_IN_PDF, 1, p_allpages, t_blend, NULL},

  {"compress", Z_, I("\uf066"), "Compress", "Make the file smaller", BP_IN_PDF, 1, p_compress, t_compress, NULL},
  {"page-size", Z_, I("\uf31e"), "Page size", "Give all pages the same size", BP_IN_PDF, 1, p_size, t_pagesize, NULL},
  {"repair", Z_, I("\uf0ad"), "Repair", "Rebuild a damaged PDF", BP_IN_PDF, 1, p_pw, t_rewrite, NULL},
  {"rasterize", Z_, I("\uf5fc"), "Rasterize", "Turn the pages into pictures", BP_IN_PDF, 1, p_raster, t_rasterize, NULL},

  {"encrypt", S_, I("\uf023"), "Encrypt", "Protect a PDF with AES-256", BP_IN_PDF, 1, p_enc, t_encrypt, NULL},
  {"decrypt", S_, I("\uf13e"), "Decrypt", "Remove a password you know", BP_IN_PDF, 1, p_dec, t_rewrite, NULL},
  {"permissions", S_, I("\uf502"), "Permissions", "Restrict printing, copying and changes", BP_IN_PDF, 1, p_perm, t_encrypt, NULL},
  {"sanitize", S_, I("\uf51a"), "Sanitize", "Remove scripts, attachments and hidden data", BP_IN_PDF, 1, p_clean, t_sanitize, NULL},
  {"metadata-remove", S_, I("\uf070"), "Remove metadata", "Delete author, dates and the like", BP_IN_PDF, 1, p_pw, t_sanitize, NULL},
  {"flatten", S_, I("\uf5ee"), "Flatten", "Make annotations and fields part of the page", BP_IN_PDF, 1, p_flat, t_flatten, NULL},
};
const int bp_tool_count = (int)G_N_ELEMENTS(bp_tools);

/* ================================================================== running */

const BpTool *bp_tool_find(const char *id)
{
  for (int i = 0; i < bp_tool_count; i++) if (!strcmp(bp_tools[i].id, id)) return &bp_tools[i];
  return NULL;
}
void bp_job_init(BpJob *j, const BpTool *t, const BpFile *in, int nin)
{
  memset(j, 0, sizeof *j);
  j->tool = t;
  j->in = in;
  j->nin = nin;
}
static int bp_job_slot(BpJob *j, const char *key)
{
  for (int i = 0; i < j->nkv; i++) if (!strcmp(j->keys[i], key)) return i;
  if (j->nkv == (int)G_N_ELEMENTS(j->keys)) return -1;
  j->keys[j->nkv] = g_strdup(key);
  j->vals[j->nkv] = NULL;
  return j->nkv++;
}
void bp_job_set(BpJob *j, const char *key, const char *v)
{
  int i = bp_job_slot(j, key);
  if (i < 0) return;
  g_free(j->vals[i]);
  j->vals[i] = g_strdup(v);
}
void bp_job_set_file(BpJob *j, const char *key, const char *name, const unsigned char *d, size_t n)
{
  int i = bp_job_slot(j, key);
  if (i < 0) return;
  g_free(j->pfile[i].name);
  g_free(j->pfile[i].data);
  j->pfile[i].name = g_strdup(name);
  j->pfile[i].data = g_memdup2(d, n);
  j->pfile[i].size = n;
}
const char *bp_job_get(const BpJob *j, const char *key)
{
  for (int i = 0; i < j->nkv; i++) if (!strcmp(j->keys[i], key) && j->vals[i]) return j->vals[i];
  for (const BpParam *p = j->tool ? j->tool->params : NULL; p && p->key; p++) if (!strcmp(p->key, key)) return p->def;
  return NULL;
}
static void bp_files_free(BpFile *f, int n) {
  for (int i = 0; i < n; i++) {
    g_free(f[i].name);
    g_free(f[i].data);
  }
  g_free(f);
}
void bp_job_free(BpJob *j)
{
  for (int i = 0; i < j->nkv; i++) {
    g_free(j->keys[i]);
    g_free(j->vals[i]);
    g_free(j->pfile[i].name);
    g_free(j->pfile[i].data);
  }
  bp_files_free(j->out, j->nout);
  g_free(j->note);
  memset(j, 0, sizeof *j);
}
int bp_job_run(BpJob *j)
{
  bp_fonts_init();
  j->err[0] = 0;
  j->need_password = 0;
  j->progress = 0;
  if (!j->tool) return bp_fail(j, "No such tool");
  int need = MAX(j->tool->min_files, 1);
  if (j->nin < need) return need == 2 ? bp_fail(j, "Add at least two files") : bp_fail(j, "Add a file");
  int ok = 1;
  if (j->tool->min_files == 1) {
    const BpFile *in = j->in;
    int n = j->nin;
    for (int i = 0; i < n && ok; i++) {
      j->in = in + i;
      j->nin = 1;
      ok = j->tool->run(j);
      if (!ok && n > 1 && !strstr(j->err, bp_basename(in[i].name))) {
        char e[400];
        g_strlcpy(e, j->err, sizeof e);
        snprintf(j->err, sizeof j->err, "%.120s: %.270s", bp_basename(in[i].name), e);
      }
    }
    j->in = in;
    j->nin = n;
  } else ok = j->tool->run(j);
  if (ok) j->progress = 1;
  else {
    bp_files_free(j->out, j->nout);
    j->out = NULL;
    j->nout = 0;
    if (!j->err[0]) bp_fail(j, "The tool failed");
  }
  return ok;
}
int bp_workflow_run(BpJob *j, const char *spec)
{
  char **l = g_strsplit(spec, "\n", -1);
  BpFile *cur = NULL;
  int n = 0, ok = 1;
  const BpFile *in = j->in;
  int nin = j->nin;
  j->err[0] = 0;
  for (int i = 0; l[i] && ok; i++) {
    char *p = g_strstrip(l[i]), id[64];
    if (!*p || *p == '#') continue;
    int k = 0;
    while (*p && *p != ' ' && k < 63) id[k++] = *p++;
    id[k] = 0;
    BpJob s;
    const BpTool *t = bp_tool_find(id);
    if (!t) {
      snprintf(j->err, sizeof j->err, TR("Unknown tool: %s"), id);
      ok = 0;
      break;
    }
    bp_job_init(&s, t, cur ? cur : in, cur ? n : nin);
    if (t->min_files == 2 && s.nin < 2) continue; /* nothing to merge */
    for (int q = 0; q < j->nkv; q++) if (!strcmp(j->keys[q], "password") && j->vals[q]) bp_job_set(&s, "password", j->vals[q]);
    while (*p) {
      while (*p == ' ') p++;
      char *e = strchr(p, '=');
      if (!e) break;
      *e++ = 0;
      GString *v = g_string_new(NULL);
      if (*e == '"') {
        for (e++; *e && *e != '"'; e++) {
          if (*e == '\\' && e[1]) {
            e++;
            g_string_append_c(v, *e == 'n' ? '\n' : *e);
          }
          else g_string_append_c(v, *e);
        }
        if (*e) e++;
      }
      else while (*e && *e != ' ') g_string_append_c(v, *e++);
      bp_job_set(&s, p, v->str);
      g_string_free(v, TRUE);
      p = e;
    }
    s.cancel = j->cancel;
    ok = bp_job_run(&s);

    if (!ok) {
      snprintf(j->err, sizeof j->err, "%s: %.300s", TR(t->en), s.err);
      j->need_password = s.need_password;
    }
    else {
      if (s.note) bp_note(j, "%s: %s", TR(t->en), s.note);
      bp_files_free(cur, n);
      cur = s.out;
      n = s.nout;
      s.out = NULL;
      s.nout = 0;
    }
    bp_job_free(&s);
    j->progress = MIN(0.95f, j->progress + 0.2f);
  }
  g_strfreev(l);
  if (ok && !cur) ok = bp_fail(j, "There are no steps");
  if (ok) {
    j->out = cur;
    j->nout = n;
    j->progress = 1;
  }
  else bp_files_free(cur, n);
  return ok;
}

/* ################################################################## the open document of the viewer and editor */

struct BpDoc {
  CatsPdf *pdf;
  gboolean encrypted, changed;
};

static BpDoc *bp_doc_from(const unsigned char *data, size_t size, gboolean own, const char *password, char *err, size_t errn, int *need)
{
  BpStatus st;
  gboolean enc;
  bp_fonts_init();
  if (need) *need = 0;
  if (!cats_pdf_detect(data, size) && bp_is_epub(data, size)) { /* an e-book is opened as the PDF that epub2pdf makes of it */
    BpFile in = {(char *)"book.epub", (unsigned char *)data, size};
    BpJob j;
    bp_job_init(&j, bp_tool_find("epub2pdf"), &in, 1);
    BpDoc *d = NULL;
    if (bp_job_run(&j) && j.nout) d = bp_doc_open(j.out[0].data, j.out[0].size, "", err, errn, NULL);
    else if (err && errn) g_strlcpy(err, j.err, errn);
    bp_job_free(&j);
    if (d && own) free((void *)data);
    return d;
  }
  CatsPdf *pdf = bp_open_lazy(data, size, own, password, &st, &enc);
  if (need) *need = !pdf && st == BP_NEED_PASSWORD;
  if (!pdf) {
    if (err && errn) g_strlcpy(err, bp_status_text(st), errn);
    return NULL;
  }
  BpDoc *d = g_new0(BpDoc, 1);
  d->pdf = pdf;
  d->encrypted = enc;
  return d;
}
BpDoc *bp_doc_open(const unsigned char *data, size_t size, const char *password, char *err, size_t errn, int *need)
{
  return bp_doc_from(data, size, FALSE, password, err, errn, need);
}
BpDoc *bp_doc_open_own(unsigned char *data, size_t size, const char *password, char *err, size_t errn, int *need)
{
  return bp_doc_from(data, size, TRUE, password, err, errn, need);
}
void bp_doc_free(BpDoc *d) {
  if (d) {
    cats_pdf_free(d->pdf);
    g_free(d);
  }
}
int bp_doc_pages(const BpDoc *d) {
  return d ? cats_pdf_page_count(d->pdf) : 0;
}
int bp_doc_page_size(BpDoc *d, int p, double *w, double *h) {
  return cats_pdf_page_size(d->pdf, p, w, h);
}
unsigned char *bp_doc_render(BpDoc *d, int p, int w, int h) {
  return cats_pdf_render(d->pdf, p, w, h, NULL);
}
unsigned char *bp_doc_render_rect(BpDoc *d, int p, int w, int h, int x, int y, int rw, int rh) {
  return cats_pdf_render_rect(d->pdf, p, w, h, x, y, rw, rh, NULL);
}
BpChar *bp_doc_text(BpDoc *d, int p, int *n)
{
  CatsPdfChar *c = cats_pdf_page_text(d->pdf, p, n);
  BpChar *o = g_new0(BpChar, *n + 1);
  for (int i = 0; i < *n; i++) {
    o[i].x0 = c[i].x0;
    o[i].y0 = c[i].y0;
    o[i].x1 = c[i].x1;
    o[i].y1 = c[i].y1;
    o[i].ch = c[i].ch;
    o[i].line = c[i].line;
  }
  g_free(c);
  return o;
}
int bp_doc_annot_add(BpDoc *d, int p, const BpAnnot *a)
{
  static const CatsPdfAnnotType t[] = {CATS_PDF_ANNOT_TEXT, CATS_PDF_ANNOT_RECT, CATS_PDF_ANNOT_ELLIPSE, CATS_PDF_ANNOT_LINE, CATS_PDF_ANNOT_INK, CATS_PDF_ANNOT_HIGHLIGHT, CATS_PDF_ANNOT_UNDERLINE, CATS_PDF_ANNOT_STRIKEOUT, CATS_PDF_ANNOT_ARROW};
  CatsPdfAnnot c;
  memset(&c, 0, sizeof c);
  c.type = t[a->type];
  c.x0 = a->x0;
  c.y0 = a->y0;
  c.x1 = a->x1;
  c.y1 = a->y1;
  c.points = a->pts;
  c.npoints = a->npts;
  c.r = a->r;
  c.g = a->g;
  c.b = a->b;
  c.width = a->width;
  c.opacity = a->opacity;
  c.font_size = a->font_size;
  c.text = a->text;
  return cats_pdf_annot_add(d->pdf, p, &c, NULL);
}
/* a picture as a stamp annotation: it can be moved and removed like the others */
int bp_doc_annot_image(BpDoc *d, int p, const unsigned char *data, size_t size, double x0, double y0, double x1, double y1)
{
  CatsPdf *pdf = d->pdf;
  int w, h;
  guint img = bp_image_embed(pdf, data, size, &w, &h);
  cairo_matrix_t v, inv;
  static int serial;
  if (!img || !pdf__view_matrix(pdf, p, &v, &inv)) return 0;
  double r[4], bb[4] = {0, 0, 1, 1};
  pdf__view_bounds_to_user(&inv, x0, y0, x1, y1, r);
  PObj *res = bp_dict(pdf), *xo = bp_dict(pdf), *a = bp_dict(pdf), *ap = bp_dict(pdf);
  pdf__dset(xo, "Im", bp_ref(pdf, img));
  pdf__dset(res, "XObject", xo);
  guint form = bp_form_new(pdf, bb, "/Im Do", 6, res);
  int rot = cats_pdf_page_rotation(pdf, p);
  if (rot) { /* upright on a rotated page */
    double m[4][6] = {{1, 0, 0, 1, 0, 0}, {0, 1, -1, 0, 1, 0}, {-1, 0, 0, -1, 1, 1}, {0, -1, 1, 0, 0, 1}};
    pdf__dset(pdf__get(pdf, form), "Matrix", pdf__new_nums(AR(pdf), m[rot / 90 % 4], 6));
  }
  char nm[64];
  snprintf(nm, sizeof nm, "cats-pdf-img-%ld-%d", (long)time(NULL), ++serial); /* the prefix marks annotations made here */
  pdf__dset(ap, "N", bp_ref(pdf, form));
  pdf__dset(a, "Type", bp_name(pdf, "Annot"));
  pdf__dset(a, "Subtype", bp_name(pdf, "Stamp"));
  pdf__dset(a, "F", bp_int(pdf, 4));
  pdf__dset(a, "Rect", pdf__new_nums(AR(pdf), r, 4));
  pdf__dset(a, "AP", ap);
  pdf__dset(a, "NM", pdf__new_str(AR(pdf), nm, strlen(nm)));
  guint num = pdf__add_obj(pdf, a);
  pdf__apush(pdf__edit_array(pdf, pdf__page(pdf, p)->dict, "Annots", TRUE), bp_ref(pdf, num));
  return 1;
}
int bp_doc_annot_count(BpDoc *d, int p) {
  return cats_pdf_annot_count(d->pdf, p);
}
int bp_doc_annot_rect(BpDoc *d, int p, int i, double r[4], int *ours)
{
  CatsPdfAnnotInfo f;
  if (!cats_pdf_annot_info(d->pdf, p, i, &f)) return 0;
  r[0] = f.x0;
  r[1] = f.y0;
  r[2] = f.x1;
  r[3] = f.y1;
  if (ours) *ours = f.editable;
  g_free(f.contents);
  return 1;
}
static int bp_widget_kind(CatsPdf *pdf, PObj *w)
{
  if (!w || !pdf__is_name(pdf__dget(pdf, w, "Subtype"), "Widget") ||
      ((int)pdf__dnum(pdf, w, "F", 0) & (1 | 2 | 32 | 64))) return 0;
  PObj *oc = pdf__dget(pdf, w, "OC");
  if (oc && !pdf__oc_visible(pdf, oc)) return 0;
  int flags = (int)pdf__num(pdf__res(pdf, bp_inherited(pdf, w, "Ff")), 0);
  if (flags & 1) return 0;
  PObj *type = pdf__res(pdf, bp_inherited(pdf, w, "FT"));
  if (pdf__is_name(type, "Btn") && !(flags & (1 << 16))) return BP_FIELD_BUTTON;
  if (pdf__is_name(type, "Ch") && !(flags & (1 << 21))) return BP_FIELD_CHOICE;
  if (pdf__is_name(type, "Tx") && !(flags & ((1 << 13) | (1 << 20))))
    return flags & (1 << 12) ? BP_FIELD_MULTI : BP_FIELD_TEXT;
  return 0;
}
int bp_doc_widget_rect(BpDoc *d, int p, int i, double r[4])
{
  return bp_widget_kind(d->pdf, pdf__annot_at(d->pdf, p, i, NULL)) &&
         bp_doc_annot_rect(d, p, i, r, NULL) && r[2] > r[0] && r[3] > r[1];
}
static char *bp_option(CatsPdf *pdf, PObj *opt, int i, int label)
{
  PObj *item = pdf__aget(pdf, opt, i);
  return pdf__str_utf8(pdf__alen(item) ? pdf__aget(pdf, item, label) : item);
}
void bp_widget_free(BpWidget *f)
{
  g_free(f->label);
  g_free(f->value);
  for (int k = 0; k < f->count; k++) g_free(f->options[k]);
  g_free(f->options);
  memset(f, 0, sizeof *f);
}
int bp_doc_widget_get(BpDoc *d, int p, int i, BpWidget *out)
{
  CatsPdf *pdf = d->pdf;
  PObj *w = pdf__annot_at(pdf, p, i, NULL);
  memset(out, 0, sizeof *out);
  out->kind = bp_widget_kind(pdf, w);
  if (!out->kind || out->kind == BP_FIELD_BUTTON) return out->kind;
  out->label = pdf__str_utf8(pdf__res(pdf, bp_inherited(pdf, w, "TU")));
  if (!out->label) out->label = pdf__str_utf8(pdf__res(pdf, bp_inherited(pdf, w, "T")));
  out->value = pdf__str_utf8(pdf__res(pdf, bp_inherited(pdf, w, "V")));
  if (!out->value) out->value = g_strdup("");
  out->limit = (int)pdf__num(pdf__res(pdf, bp_inherited(pdf, w, "MaxLen")), 0);
  out->selected = -1;
  if (out->kind == BP_FIELD_CHOICE) {
    PObj *opt = pdf__res(pdf, bp_inherited(pdf, w, "Opt"));
    out->editable = ((int)pdf__num(pdf__res(pdf, bp_inherited(pdf, w, "Ff")), 0) >> 18) & 1;
    out->count = pdf__alen(opt);
    out->options = g_new0(char *, out->count);
    for (int k = 0; k < out->count; k++) {
      char *v = bp_option(pdf, opt, k, 0);
      if (v && !strcmp(v, out->value)) out->selected = k;
      out->options[k] = bp_option(pdf, opt, k, 1);
      if (!out->options[k]) out->options[k] = g_strdup(v ? v : "");
      g_free(v);
    }
  }
  return out->kind;
}
int bp_doc_widget_set(BpDoc *d, int p, int i, const char *text, int option)
{
  CatsPdf *pdf = d->pdf;
  PObj *w = pdf__annot_at(pdf, p, i, NULL);
  int kind = bp_widget_kind(pdf, w);
  if (!kind) return 0;
  PObj *parent = pdf__dget(pdf, w, "Parent");
  PObj *field = parent && !bp_raw(w, "T") ? parent : w;
  int flags = (int)pdf__num(pdf__res(pdf, bp_inherited(pdf, w, "Ff")), 0);
  BpField b = {field, NULL, kind == BP_FIELD_BUTTON ? "Btn" : kind == BP_FIELD_CHOICE ? "Ch" : "Tx"};
  if (kind == BP_FIELD_BUTTON) {
    const char *on = bp_on_state(pdf, w);
    gboolean checked = pdf__is_name(pdf__dget(pdf, w, "AS"), on);
    if (checked && (flags & (1 << 15)) && (flags & (1 << 14))) return 0;
    bp_write_field(pdf, &b, NULL, NULL, checked ? "Off" : on, NULL, w);
    return 1;
  }
  char *value = NULL, *label = NULL;
  if (kind == BP_FIELD_CHOICE && !text) {
    PObj *opt = pdf__res(pdf, bp_inherited(pdf, w, "Opt"));
    if (option < 0 || (guint)option >= pdf__alen(opt)) return 0;
    value = bp_option(pdf, opt, option, 0);
    label = bp_option(pdf, opt, option, 1);
    text = value;
  } else if (kind == BP_FIELD_CHOICE && !(flags & (1 << 18))) return 0;
  int limit = (int)pdf__num(pdf__res(pdf, bp_inherited(pdf, w, "MaxLen")), 0);
  int ok = text && !(limit > 0 && g_utf8_strlen(text, -1) > limit);
  if (ok) {
    BpFonts *fo = bp_fonts_new(pdf);
    bp_write_field(pdf, &b, fo, bp_font(fo, "sans", FALSE), text, label ? label : text, NULL);
    bp_fonts_finish(fo);
  }
  g_free(value);
  g_free(label);
  return ok;
}
int bp_doc_annot_move(BpDoc *d, int p, int i, double x0, double y0, double x1, double y1) {
  return cats_pdf_annot_set_rect(d->pdf, p, i, x0, y0, x1, y1);
}
int bp_doc_annot_delete(BpDoc *d, int p, int i) {
  return cats_pdf_annot_delete(d->pdf, p, i);
}
int bp_doc_rotate(BpDoc *d, int p, int by) {
  return cats_pdf_page_rotate(d->pdf, p, cats_pdf_page_rotation(d->pdf, p) + by);
}
int bp_doc_page_delete(BpDoc *d, int p) {
  return cats_pdf_page_delete(d->pdf, p);
}
int bp_doc_page_move(BpDoc *d, int a, int b) {
  return cats_pdf_page_move(d->pdf, a, b);
}
int bp_doc_page_blank(BpDoc *d, int after)
{
  double w = 595, h = 842;
  cats_pdf_page_size(d->pdf, MAX(after, 0), &w, &h);
  return cats_pdf_page_insert_blank(d->pdf, after, w, h);
}
int bp_doc_page_dup(BpDoc *d, int p)
{
  CatsPdf *pdf = d->pdf;
  if (!bp_doc_page_blank(d, p)) return 0;
  PObj *src = pdf__page(pdf, p)->dict, *dst = pdf__page(pdf, p + 1)->dict, *c = bp_clone(pdf, src);
  bp_del(c, "Parent");
  /* annotations are copied, so that editing one page leaves the other alone */
  PObj *an = pdf__dget(pdf, src, "Annots"), *na = bp_arr(pdf);
  for (guint i = 0; i < pdf__alen(an); i++) {
    PObj *x = pdf__aget(pdf, an, i);
    if (x && !pdf__is_name(pdf__dget(pdf, x, "Subtype"), "Widget")) {
      PObj *y = bp_clone(pdf, x);
      bp_del(y, "P");
      pdf__apush(na, bp_ref(pdf, pdf__add_obj(pdf, y)));
    }
  }
  if (na->v.a->len) pdf__dset(c, "Annots", na);
  else bp_del(c, "Annots");
  bp_del(dst, "MediaBox");
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, c->v.d);
  while (g_hash_table_iter_next(&it, &k, &v)) pdf__dset(dst, k, v);
  pdf__touch(pdf, dst);
  pdf__load_pages(pdf);
  return 1;
}
int bp_doc_modified(const BpDoc *d) {
  return d && cats_pdf_modified(d->pdf);
}
/* Unencrypted files get an incremental update: the original bytes, and with them digital signatures, stay as they are.
 * A file that was opened with a password is written anew, without protection. */
unsigned char *bp_doc_save(BpDoc *d, size_t *size)
{
  if (!d->encrypted) return cats_pdf_save(d->pdf, size, NULL);
  bp_decrypt_all(d->pdf);
  return bp_write_all(d->pdf, 0, NULL, size);
}
