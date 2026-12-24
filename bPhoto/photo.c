/*
 * bPhoto
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * photo.c - everything of bPhoto that is no user interface: pictures, history, compositing, layers and selections;
 * adjustments and filters; painting and geometry; type; files.
 */
#ifdef SMP
/* ═══ compiled for samples of 8 bits and again for 16: blending, adjustments, blurs, filters, resampling, compositing ═══ */
/* The file includes itself with SMP the type, SM the highest value, WIDE a type that holds their products and F() the names. */
#if SMP_PART == 1
#define US(v) ((SMP)CLAMP((v) + .5f, 0, SM))
/* One row of s over b.  cov: coverage or NULL; lock: the alpha of b stays. */
void F(blend_row)(SMP *b, const SMP *s, int n, int mode, const uint8_t *cov, int op, int lock, int x, int y) {
  int i, k;
  const float q = 1.f / SM;
  const uint16_t *lut = SM == 255 && mode > BM_DISSOLVE ? blend_lut(mode) : NULL;
  for (i = 0; i < n; i++, b += 4, s += 4) {
    WIDE a = s[3], ab = b[3];
    if (cov) a = (a * cov[i] + 127) / 255;
    if (op < 255) a = (a * op + 127) / 255;
    if (!a) continue;
    if (mode == BM_DISSOLVE) {
      if ((WIDE)(noise2(x + i, y) % 255) * (SM / 255) >= a) continue;
      a = SM;
    }
    if (lock) {
      if (!ab) continue;
    }
    if (mode <= BM_DISSOLVE) {
      if (a == SM) {
        b[0] = s[0];
        b[1] = s[1];
        b[2] = s[2];
        if (!lock) b[3] = SM;
      }
      else if (ab == SM || lock) for (k = 0; k < 3; k++) b[k] = (SMP)((b[k] * (SM - a) + s[k] * a + SM / 2) / SM);
      else if (!ab) {
        b[0] = s[0];
        b[1] = s[1];
        b[2] = s[2];
        b[3] = (SMP)a;
      }
      else {
        WIDE wb = ab * (SM - a), ws = a * SM, t = wb + ws;
        for (k = 0; k < 3; k++) b[k] = (SMP)((b[k] * wb + s[k] * ws + t / 2) / t);
        b[3] = (SMP)((t + SM / 2) / SM);
      }
    } else if (lut && (ab == SM || lock)) for (k = 0; k < 3; k++) b[k] = (SMP)((b[k] * 257 * (SM - a) + lut[(int)b[k] << 8 | s[k]] * a + 32767) / 65535);
    else {
      float cb[3], cs[3], o[3], fa = (float)a * q, fb = lock ? 1 : (float)ab * q, t;
      for (k = 0; k < 3; k++) {
        cb[k] = b[k] * q;
        cs[k] = s[k] * q;
      }
      blend_rgb(mode, cb, cs, o);
      t = fa + fb * (1 - fa);
      for (k = 0; k < 3; k++) {
        float c = ((1 - fb) * cs[k] + fb * o[k]) * fa + (1 - fa) * fb * cb[k];
        b[k] = (SMP)(CLAMP(c / t, 0, 1) * SM + .5f);
      }
      if (!lock) b[3] = (SMP)(t * SM + .5f);
    }
  }
}
/* n pixels of o take the place of s as far as cov says. */
static void F(put_row)(SMP *s, const SMP *o, int n, const uint8_t *cov, int lock) {
  int x, k;
  for (x = 0; x < n; x++, s += 4, o += 4) {
    WIDE v = cov ? cov[x] : 255, oa = lock ? s[3] : o[3], al, bl, w;
    if (!v) continue;
    if (v == 255) {
      s[0] = o[0];
      s[1] = o[1];
      s[2] = o[2];
      s[3] = (SMP)oa;
      continue;
    }
    al = s[3] * (255 - v);
    bl = oa * v;
    w = al + bl;
    if (w) for (k = 0; k < 3; k++) s[k] = (SMP)((s[k] * al + o[k] * bl + w / 2) / w);
    s[3] = (SMP)((w + 127) / 255);
  }
}
/* mono: the black plate, which only the common curve reaches */
static void F(adj_prepare)(AdjRun *r, const Adj *a, int mono) {
  int i, k, n = SM == 255 ? 255 : 4096;
  double y2[4][16];
  r->a = a;
  r->mono = mono;
  r->lut = a->op == OP_BRIGHT || a->op == OP_LEVELS || a->op == OP_CURVES || a->op == OP_EXPOSURE || a->op == OP_INVERT || a->op == OP_POSTERIZE;
  if (!r->lut) return;
  if (a->op == OP_CURVES) for (k = 0; k < 4; k++) spline(&a->cv[k], y2[k]);
  for (k = 0; k < 3; k++) {
    if (k && (mono || (a->op != OP_LEVELS && a->op != OP_CURVES))) memcpy(r->F(l)[k], r->F(l)[0], sizeof r->F(l)[0]);
    else for (i = 0; i <= n; i++) r->F(l)[k][i] = US(adj_at(a, y2, mono ? 0 : k + 1, (float)i / (float)n) * SM);
  }
}
static void F(adj_run)(const AdjRun *r, SMP *b, size_t n) {
  const Adj *a = r->a;
  const float *p = a->p, q = 1.f / SM;
  size_t j;
  int i;
  if (r->lut && SM == 255) {
    for (j = 0; j < n; j++, b += 4) {
      b[0] = (SMP)r->l[0][b[0] & 255];
      b[1] = (SMP)r->l[1][b[1] & 255];
      b[2] = (SMP)r->l[2][b[2] & 255];
    }
    return;
  }
  if (r->lut) {
    for (j = 0; j < n; j++, b += 4) for (i = 0; i < 3; i++) {
        float f = b[i] * (4096.f / SM);
        int k = MIN((int)f, 4095);
        const uint16_t *t = &r->l_16[i][k];
        f -= (float)k;
        b[i] = a->op == OP_POSTERIZE ? (SMP)t[0] : (SMP)(t[0] * (1 - f) + t[1] * f + .5f);
      }
    return;
  }
  if (r->mono) return;
  if (a->op == OP_THRESHOLD) {
    for (j = 0; j < n; j++, b += 4) b[0] = b[1] = b[2] = (b[0] * 77 + b[1] * 151 + b[2] * 28) >> 8 >= (int)p[0] * (SM / 255) ? SM : 0;
    return;
  }
  if (a->op == OP_GRADMAP) {
    for (j = 0; j < n; j++, b += 4) {
      WIDE v = (b[0] * 77 + b[1] * 151 + b[2] * 28) >> 8;
      if (p[0]) v = SM - v;
      for (i = 0; i < 3; i++) {
        int s = 16 - 8 * i;
        WIDE x = (WIDE)(a->c0 >> s & 255) * (SM / 255), y = (WIDE)(a->c1 >> s & 255) * (SM / 255);
        b[i] = (SMP)((x * (SM - v) + y * v + SM / 2) / SM);
      }
    }
    return;
  }
  for (j = 0; j < n; j++, b += 4) {
    float c[3] = { b[0] * q, b[1] * q, b[2] * q };
    if (!b[3]) continue;
    adj_px(a, c);
    for (i = 0; i < 3; i++) b[i] = US(c[i] * SM);
  }
}

/* ── blurs ─────────────────────────────────────────────────────────── */
typedef struct {
  SMP *px;
  const SMP *t;
  int w, h, ch, r, rx, ry;
  const float *k;
} F(BlurJob);
static void F(box_rows)(void *v, int y0, int y1) {                      /* running sums; the edge pixel repeats */
  F(BlurJob) *j = v;
  int c, i, y, n = j->w, ch = j->ch, r = j->rx, W = 2 * r + 1;
  float inv = 1.f / (float)W;
  SMP *t = xrealloc(NULL, sizeof(SMP) * (size_t)n * (size_t)ch);
  for (y = y0; y < y1; y++) {
    SMP *px = j->px + (size_t)y * (size_t)n * (size_t)ch;
    for (c = 0; c < ch; c++) {
      const SMP *p = px + c;
      int first = p[0], last = p[(size_t)(n - 1) * (size_t)ch], sum = first * r + W / 2;
      for (i = 0; i < r; i++) sum += i < n ? p[(size_t)i * (size_t)ch] : last;
      for (i = 0; i < n; i++) {
        sum += i + r < n ? p[(size_t)(i + r) * (size_t)ch] : last;
        t[i * ch + c] = (SMP)(((float)sum + .5f) * inv);
        sum -= i - r >= 0 ? p[(size_t)(i - r) * (size_t)ch] : first;
      }
    }
    memcpy(px, t, sizeof(SMP) * (size_t)n * (size_t)ch);
  }
  free(t);
}
static void F(box_cols)(void *v, int a, int b) {                        /* a strip of columns; sums of whole rows */
  F(BlurJob) *j = v;
  int ry = j->ry, h = j->h, W = 2 * ry + 1, y, k;
  size_t st = (size_t)j->w * (size_t)j->ch, x0 = (size_t)a * 256, n = MIN((size_t)b * 256, st) - x0, i;
  float inv = 1.f / (float)W;
  int *sum = xalloc(sizeof(int) * n);
  SMP *ring = xrealloc(NULL, sizeof(SMP) * n * (size_t)(ry + 1)), *top = xrealloc(NULL, sizeof(SMP) * n), *bot = xrealloc(NULL, sizeof(SMP) * n), *px = j->px + x0;
  memcpy(top, px, sizeof(SMP) * n);
  memcpy(bot, px + (size_t)(h - 1) * st, sizeof(SMP) * n);
  for (i = 0; i < n; i++) sum[i] = top[i] * ry + W / 2;
  for (k = 0; k < ry; k++) {
    const SMP *p = k < h ? px + (size_t)k * st : bot;
    for (i = 0; i < n; i++) sum[i] += p[i];
  }
  for (y = 0; y < h; y++) {
    const SMP *in = y + ry < h ? px + (size_t)(y + ry) * st : bot;
    SMP *row = px + (size_t)y * st, *old = ring + (size_t)(y % (ry + 1)) * n;
    const SMP *out = y - ry >= 0 ? ring + (size_t)((y - ry) % (ry + 1)) * n : top;
    memcpy(old, row, sizeof(SMP) * n);
    for (i = 0; i < n; i++) {
      int s = sum[i] + in[i];
      row[i] = (SMP)(((float)s + .5f) * inv);
      sum[i] = s - out[i];
    }
  }
  free(sum);
  free(ring);
  free(top);
  free(bot);
}
static void F(box_blur)(SMP *px, int w, int h, int ch, int rx, int ry) {
  F(BlurJob) j = { px, NULL, w, h, ch, 0, rx, ry, NULL };
  if (rx > 0) par(h, 16, F(box_rows), &j);
  if (ry > 0) par((w * ch + 255) / 256, 1, F(box_cols), &j);
}
static void F(gauss_band)(void *v, int y0, int y1) {
  F(BlurJob) *j = v;
  int w = j->w, h = j->h, ch = j->ch, r = j->r, R = 2 * r + 1, y, i;
  size_t st = (size_t)w * (size_t)ch, x;
  float *ring = xrealloc(NULL, sizeof(float) * st * (size_t)R), *pad = xrealloc(NULL, sizeof(float) * (st + (size_t)(2 * r * ch))), *sum = xrealloc(NULL, sizeof(float) * st);
  int next = MAX(y0 - r, 0);
  for (y = y0; y < y1; y++) {
    SMP *o = j->px + (size_t)y * st;
    for (; next <= MIN(y + r, h - 1); next++) {
      const SMP *p = j->t + (size_t)next * st;
      float *q = ring + (size_t)(next % R) * st, *m = pad + r * ch;
      for (x = 0; x < st; x++) m[x] = p[x];
      for (i = 1; i <= r; i++) for (int c = 0; c < ch; c++) {
          m[c - i * ch] = p[c];
          m[st + (size_t)((i - 1) * ch + c)] = p[st - (size_t)(ch - c)];
        }
      for (x = 0; x < st; x++) q[x] = m[x] * j->k[0];
      for (i = 1; i <= r; i++) {
        const float *a = m - i * ch, *b = m + i * ch;
        float k = j->k[i];
        for (x = 0; x < st; x++) q[x] += (a[x] + b[x]) * k;
      }
    }
    {
      const float *c = ring + (size_t)(y % R) * st;
      for (x = 0; x < st; x++) sum[x] = c[x] * j->k[0] + .5f;
    }
    for (i = 1; i <= r; i++) {
      const float *a = ring + (size_t)(MAX(y - i, 0) % R) * st, *b = ring + (size_t)(MIN(y + i, h - 1) % R) * st;
      float k = j->k[i];
      for (x = 0; x < st; x++) sum[x] += (a[x] + b[x]) * k;
    }
    for (x = 0; x < st; x++) o[x] = (SMP)MIN(sum[x], SM);
  }
  free(ring);
  free(pad);
  free(sum);
}
void F(blur_gauss)(SMP *px, int w, int h, int ch, float s) {
  int i, n = 3, lo, m;
  float wi;
  if (s < .15f || w < 1 || h < 1) return;
  if (s < 2.5f) {
    float k[32], sum = 0;
    int r = CLAMP((int)ceilf(s * 3), 1, 15);
    size_t z = sizeof(SMP) * (size_t)w * (size_t)h * (size_t)ch;
    SMP *t = xrealloc(NULL, z);
    F(BlurJob) j = { px, t, w, h, ch, r, 0, 0, k };
    for (i = 0; i <= r; i++) {
      k[i] = expf(-(float)(i * i) / (2 * s * s));
      sum += i ? 2 * k[i] : k[i];
    }
    for (i = 0; i <= r; i++) k[i] /= sum;
    memcpy(t, px, z);
    par(h, MAX(4 * r, 16), F(gauss_band), &j);
    free(t);
    return;
  }
  wi = sqrtf(12 * s * s / (float)n + 1);
  lo = (int)wi;
  if (!(lo & 1)) lo--;
  m = (int)roundf((12 * s * s - (float)(n * lo * lo + 4 * n * lo + 3 * n)) / (float)(-4 * lo - 4));
  for (i = 0; i < n; i++) {
    int r = ((i < m ? lo : lo + 2) - 1) / 2;
    F(box_blur)(px, w, h, ch, r, r);
  }
}
static void F(premul_)(void *v, int a, int b) {
  F(BlurJob) *j = v;
  size_t i, n = (size_t)(b - a) * (size_t)j->w;
  SMP *p = j->px + (size_t)a * (size_t)j->w * 4;
  for (i = 0; i < n; i++, p += 4) if (p[3] < SM) {
      int k;
      for (k = 0; k < 3; k++) p[k] = (SMP)(((WIDE)p[k] * p[3] + SM / 2) / SM);
    }
}
static void F(unpremul_)(void *v, int a, int b) {
  F(BlurJob) *j = v;
  size_t i, n = (size_t)(b - a) * (size_t)j->w;
  SMP *p = j->px + (size_t)a * (size_t)j->w * 4;
  for (i = 0; i < n; i++, p += 4) if (p[3] && p[3] < SM) {
      int k;
      for (k = 0; k < 3; k++) {
        WIDE t = ((WIDE)p[k] * SM + p[3] / 2) / p[3];
        p[k] = (SMP)MIN(t, SM);
      }
    }
}
static void F(premul)(SMP *p, int w, int h) {
  F(BlurJob) j = { p, NULL, w, h, 4, 0, 0, 0, NULL };
  par(h, 32, F(premul_), &j);
}
static void F(unpremul)(SMP *p, int w, int h) {
  F(BlurJob) j = { p, NULL, w, h, 4, 0, 0, 0, NULL };
  par(h, 32, F(unpremul_), &j);
}
typedef struct {
  SMP *m;
  int w, h, ch, step, r, grow, pass;
} F(MorphJob);
static void F(morph_)(void *v, int k0, int k1) {                         /* van Herk: constant time for any radius; lines are gathered in dozens for the sake of the cache */
  F(MorphJob) *j = v;
  enum { G = 12 };
  int r = j->r, W = 2 * r + 1, L = j->pass ? j->h : j->w, N = L + 2 * r, i, k, c, g, m;
  size_t st = (size_t)j->step * (j->pass ? (size_t)j->w : 1), os = (size_t)j->step * (j->pass ? 1 : (size_t)j->w);
  SMP *a = xrealloc(NULL, sizeof(SMP) * (size_t)N * (G + 2)), *f = a + (size_t)N * G, *q = f + N;
  for (k = k0; k < k1; k += g) for (g = MIN(k1 - k, MAX(G / j->ch, 1)), c = 0; c < 1; c++) {
      int lines = g * j->ch;
      for (i = 0; i < L; i++) {
        const SMP *p = j->m + (size_t)k * os + (size_t)i * st;
        for (m = 0; m < lines; m++) {
          SMP u = p[(size_t)(m / j->ch) * os + (size_t)(m % j->ch)];
          a[(size_t)m * (size_t)N + (size_t)(i + r)] = j->grow ? u : (SMP)(SM - u);
        }
      }
      for (m = 0; m < lines; m++) {
        SMP *b = a + (size_t)m * (size_t)N, *p = j->m + (size_t)(k + m / j->ch) * os + m % j->ch;
        for (i = 0; i < r; i++) {
          b[i] = b[r];
          b[N - 1 - i] = b[N - 1 - r];
        }
        for (i = 0; i < N; i++) f[i] = i % W ? MAX(f[i - 1], b[i]) : b[i];
        for (i = N - 1; i >= 0; i--) q[i] = (i + 1) % W && i + 1 < N ? MAX(q[i + 1], b[i]) : b[i];
        for (i = 0; i < L; i++) {
          SMP u = MAX(q[i], f[i + 2 * r]);
          p[(size_t)i * st] = j->grow ? u : (SMP)(SM - u);
        }
      }
    }
  free(a);
}
void F(morph)(SMP *m, int w, int h, int ch, int step, int r, int grow) {
  F(MorphJob) j = { m, w, h, ch, step, r, grow, 0 };
  if (r < 1 || w < 1 || h < 1) return;
  par(h, 16, F(morph_), &j);
  j.pass = 1;
  par(w, 48, F(morph_), &j);
}

/* ── filters ───────────────────────────────────────────────────────── */
static inline V4 F(get4)(const SMP *p) {
  return (V4) {
    p[0], p[1], p[2], p[3]
  };
}
static inline void F(put4)(SMP *d, V4 v) {
  d[0] = US(v[0]);
  d[1] = US(v[1]);
  d[2] = US(v[2]);
  d[3] = US(v[3]);
}
static inline V4 F(bilin)(const SMP *d, int w, int h, float x, float y) {           /* the edge repeats */
  int x0, y0, x1, y1;
  float fx, fy;
  x = CLAMP(x, 0, (float)(w - 1));
  y = CLAMP(y, 0, (float)(h - 1));
  x0 = (int)x;
  y0 = (int)y;
  fx = x - (float)x0;
  fy = y - (float)y0;
  x1 = MIN(x0 + 1, w - 1);
  y1 = MIN(y0 + 1, h - 1);
  {
    const SMP *a = d + (size_t)y0 * (size_t)w * 4, *b = d + (size_t)y1 * (size_t)w * 4;
    V4 p = F(get4)(a + (size_t)x0 * 4), q = F(get4)(a + (size_t)x1 * 4), r = F(get4)(b + (size_t)x0 * 4), s = F(get4)(b + (size_t)x1 * 4);
    p += (q - p) * fx;
    r += (s - r) * fx;
    return p + (r - p) * fy;
  }
}
static float F(grey)(const SMP *p) {
  return .3f * p[0] + .59f * p[1] + .11f * p[2];
}
typedef struct {
  const Adj *a;
  SMP *px;
  const SMP *t;
  const SMP *m;
  int w, h;
} F(OpJob);
static void F(median)(SMP *px, const SMP *s, int w, int h, int r, int ya, int yb) {   /* a histogram slides along every row; 16 bits: found by the high byte, then the middle of that class */
  int x, y, c, i, j;
  for (y = ya; y < yb; y++) for (c = 0; c < 4; c++) {
      int H[256] = { 0 }, n = 0, med = 0, below = 0, half;
      const int y0 = MAX(y - r, 0), y1 = MIN(y + r, h - 1);
      long sum[256] = { 0 };
#define AT(X, Y) s[((size_t)(Y) * (size_t)w + (size_t)(X)) * 4 + (size_t)c]
#define PUT(X, Y, S) do { SMP e_ = AT(X, Y); int q_ = e_ / (SM / 255); H[q_] += S; if (SM > 255) sum[q_] += (S) * (long)e_; n += S; below += q_ < med ? S : 0; } while (0)
      for (j = y0; j <= y1; j++) for (i = 0; i < MIN(r, w); i++) PUT(i, j, 1);
      for (x = 0; x < w; x++) {
        if (x + r < w) for (j = y0; j <= y1; j++) PUT(x + r, j, 1);
        if (x - r - 1 >= 0) for (j = y0; j <= y1; j++) PUT(x - r - 1, j, -1);
        half = n / 2;
        while (below > half) below -= H[--med];
        while (below + H[med] <= half) below += H[med++];
        px[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)c] = SM > 255 ? (SMP)(sum[med] / MAX(H[med], 1)) : (SMP)med;
      }
#undef PUT
#undef AT
    }
}
static void F(surface)(SMP *px, const SMP *s, int w, int h, int r, float th, int ya, int yb) {
  int x, y, i, j, st = r > 8 ? r / 6 : 1;
  const float k1 = 1 / (2.5f * th * (SM / 255));       /* a sparse but even pattern for the large ones */
  for (y = ya; y < yb; y++) for (x = 0; x < w; x++) {
      V4 p = F(get4)(s + ((size_t)y * (size_t)w + (size_t)x) * 4), a = { 0 }, k = { 0 };
      for (j = -r; j <= r; j += st) {
        const SMP *q0 = s + (size_t)CLAMP(y + j, 0, h - 1) * (size_t)w * 4;
        for (i = -r; i <= r; i += st) {
          V4 q = F(get4)(q0 + (size_t)CLAMP(x + i, 0, w - 1) * 4), v = 1 - vabs(q - p) * k1;
          v = vpos(v);
          a += v * q;
          k += v;
        }
      }
      F(put4)(px + ((size_t)y * (size_t)w + (size_t)x) * 4, a / k);
    }
}
static void F(oil)(SMP *px, const SMP *s, int w, int h, int r, int lv, int ya, int yb) {
  int x, y, i, j, c;
  for (y = ya; y < yb; y++) for (x = 0; x < w; x++) {
      int n[41] = { 0 }, best = 0;
      WIDE sum[41][4];
      memset(sum, 0, sizeof sum);
      for (j = MAX(y - r, 0); j <= MIN(y + r, h - 1); j++) for (i = MAX(x - r, 0); i <= MIN(x + r, w - 1); i++) {
          const SMP *q = s + ((size_t)j * (size_t)w + (size_t)i) * 4;
          int b = (int)((WIDE)(q[0] + q[1] + q[2]) * lv / (3 * (SM + 1)));
          if ((i - x) * (i - x) + (j - y) * (j - y) > r * r + r) continue;
          n[b]++;
          for (c = 0; c < 4; c++) sum[b][c] += q[c];
        }
      for (i = 1; i <= lv; i++) if (n[i] > n[best]) best = i;
      for (c = 0; c < 4; c++) px[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)c] = (SMP)(sum[best][c] / MAX(n[best], 1));
    }
}
static void F(op_band)(void *v_, int ya, int yb) {
  F(OpJob) *J = v_;
  const Adj *a = J->a;
  const float *p = a->p;
  int w = J->w, h = J->h, x, y, c, k;
  SMP *px = J->px;
  const SMP *t = J->t;
  float cx = (float)(w - 1) / 2, cy = (float)(h - 1) / 2;
  const float U = SM / 255;
#define EACH for (y = ya; y < yb; y++) for (x = 0; x < w; x++) { SMP *d = px + ((size_t)y * (size_t)w + (size_t)x) * 4; (void)d;
#define T(X, Y) (t + ((size_t)CLAMP(Y, 0, h - 1) * (size_t)w + (size_t)CLAMP(X, 0, w - 1)) * 4)
#define BI(X, Y) F(bilin)(t, w, h, X, Y)
  switch (a->op) {
  case OP_SHADOWS:
    EACH float b = (float)J->m[(size_t)y * (size_t)w + (size_t)x] / SM, u = CLAMP(1 - b * 2, 0, 1) * p[0] / 100, q = CLAMP(b * 2 - 1, 0, 1) * p[1] / 100, g = 1 / (1 + 1.8f * u) * (1 + 1.8f * q);
    if (u > 0 || q > 0) for (c = 0; c < 3; c++) d[c] = US(powf((float)d[c] / SM, g) * SM);
  }
  break;
case OP_MOTION: {
    float dx = cosf(p[1] * PIf / 180), dy = -sinf(p[1] * PIf / 180);
    int m = MAX((int)p[0], 1), st = MIN(m, 64);
    EACH V4 v = { 0 };
    for (k = 0; k <= st; k++) {
      float u = ((float)k / (float)st - .5f) * (float)m;
      v += BI((float)x + dx * u, (float)y + dy * u);
    }
    F(put4)(d, v / (float)(st + 1));
  }
  break;
}
case OP_ZOOMBLUR:
case OP_SPINBLUR: {
  float X = p[1] / 100 * (float)w, Y = p[2] / 100 * (float)h;
  enum { N = 32 };
  float co[N], si[N];
  for (k = 0; k < N; k++) {
    float u = ((float)k / (N - 1) - .5f) * p[0] * PIf / 180;
    co[k] = cosf(u);
    si[k] = sinf(u);
  }
  EACH float dx = (float)x - X, dy = (float)y - Y;
  V4 v = { 0 };
  for (k = 0; k < N; k++) {
    if (a->op == OP_ZOOMBLUR) {
      float u = 1 - (float)k / (N - 1) * p[0] / 100 * .5f;
      v += BI(X + dx * u, Y + dy * u);
    }
    else v += BI(X + dx * co[k] - dy * si[k], Y + dx * si[k] + dy * co[k]);
  }
  F(put4)(d, v / (float)N);
}
break;
}
case OP_SURFACE:
F(surface)(px, t, w, h, (int)p[0], p[1], ya, yb);
break;
case OP_MEDIAN:
F(median)(px, t, w, h, (int)p[0], ya, yb);
break;
case OP_OIL:
F(oil)(px, t, w, h, (int)p[0], CLAMP((int)p[1], 2, 40), ya, yb);
break;
case OP_SHARPEN:
EACH const SMP *l = T(x - 1, y), *r = T(x + 1, y), *u = T(x, y - 1), *b = T(x, y + 1), *m = T(x, y);
for (c = 0; c < 3; c++) d[c] = US((float)m[c] * (1 + 4 * p[0] / 100) - (float)(l[c] + r[c] + u[c] + b[c]) * p[0] / 100);
} break;
case OP_UNSHARP:
EACH const SMP *m = T(x, y);
for (c = 0; c < 3; c++) {
  float u = d[c], e = u - m[c];
  if (fabsf(e) >= p[2] * U) u += e * p[1] / 100;
  d[c] = US(u);
}
} break;
case OP_HIGHPASS:
EACH const SMP *m = T(x, y);
for (c = 0; c < 3; c++) d[c] = US(128 * U + (float)(d[c] - m[c]));
} break;
case OP_CLARITY:
EACH const SMP *q = T(x, y);
for (c = 0; c < 3; c++) {
  float u = d[c], e = u - q[c], m = 1 - fabsf(u - 128 * U) / (128 * U);
  d[c] = US(u + e * p[1] / 100 * m);
}
} break;
case OP_NOISE:
for (y = ya; y < yb; y++) {
  unsigned seed = hash3(y, (int)p[2], 77) | 1;
  for (x = 0; x < w; x++) {
    SMP *d = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
    float g = 0;
    if (!d[3]) continue;
    for (c = 0; c < 3; c++) {
      if (!c || !p[1]) g = (frnd(&seed) + frnd(&seed) + frnd(&seed) - 1.5f) * p[0] * 2.55f * U;
      d[c] = US(d[c] + g);
    }
  }
}
break;
case OP_EMBOSS: {
  float dx = cosf(p[1] * PIf / 180) * p[0] / 2, dy = -sinf(p[1] * PIf / 180) * p[0] / 2;
  EACH V4 o = BI((float)x + dx, (float)y + dy), q = BI((float)x - dx, (float)y - dy);
  for (c = 0; c < 3; c++) d[c] = US(128 * U + (q[c] - o[c]) * p[2] / 100);
}
break;
}
case OP_EDGES:
EACH for (c = 0; c < 3; c++) {
  float gx = (float)(T(x + 1, y - 1)[c] + 2 * T(x + 1, y)[c] + T(x + 1, y + 1)[c] - T(x - 1, y - 1)[c] - 2 * T(x - 1, y)[c] - T(x - 1, y + 1)[c]), gy = (float)(T(x - 1, y + 1)[c] + 2 * T(x, y + 1)[c] + T(x + 1, y + 1)[c] - T(x - 1, y - 1)[c] - 2 * T(x, y - 1)[c] - T(x + 1, y - 1)[c]), g = sqrtf(gx * gx + gy * gy);
  d[c] = US(p[0] ? g : SM - g);
}
} break;
case OP_MOSAIC: {
  int m = MAX((int)p[0], 1), X, Y;
  for (Y = ya * m; Y < MIN(yb * m, h); Y += m) for (X = 0; X < w; X += m) {
      int64_t sum[4] = { 0 };
      int q = 0;
      for (y = Y; y < MIN(Y + m, h); y++) for (x = X; x < MIN(X + m, w); x++, q++) for (c = 0; c < 4; c++) sum[c] += T(x, y)[c];
      for (y = Y; y < MIN(Y + m, h); y++) for (x = X; x < MIN(X + m, w); x++) for (c = 0; c < 4; c++) px[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)c] = (SMP)((sum[c] + q / 2) / q);
    }
  break;
}
case OP_CRYSTAL: {
  float m = p[0];
  EACH int X = (int)((float)x / m), Y = (int)((float)y / m), j, bx = x, by = y;
  float best = 1e9f;
  for (j = -1; j <= 1; j++) for (k = -1; k <= 1; k++) {
      unsigned q = hash3(X + k, Y + j, 5);
      float qx = ((float)(X + k) + (float)(q & 1023) / 1023) * m, qy = ((float)(Y + j) + (float)(q >> 10 & 1023) / 1023) * m, e = (qx - (float)x) * (qx - (float)x) + (qy - (float)y) * (qy - (float)y);
      if (e < best) {
        best = e;
        bx = (int)qx;
        by = (int)qy;
      }
    }
  memcpy(d, T(bx, by), 4 * sizeof(SMP));
}
break;
}
case OP_HALFTONE: {
  static const float ang[4] = { 1.309f, .2618f, 0, .7854f };
  EACH
  if (p[1]) {
    float q = 1 - dot((float)x, (float)y, ang[3], p[0], 1 - F(grey)(T(x, y)) / SM);
    d[0] = d[1] = d[2] = US(q * SM);
  }
  else for (c = 0; c < 3; c++) d[c] = US(SM * (1 - dot((float)x, (float)y, ang[c], p[0], 1 - T(x, y)[c] / (float)SM)));
}
break;
}
case OP_TWIRL:
case OP_PINCH:
EACH float dx = ((float)x - cx) / fmaxf(cx, 1), dy = ((float)y - cy) / fmaxf(cy, 1), r = sqrtf(dx * dx + dy * dy), g = 1, q = 0;
if (r < 1) {
  if (a->op == OP_TWIRL) q = -p[0] * PIf / 180 * (1 - r) * (1 - r);
  else if (r > 0) g = powf(sinf(PIf / 2 * r), -p[0] / 100 * .75f);
}
F(put4)(d, BI(cx + (dx * cosf(q) - dy * sinf(q)) * g * cx, cy + (dx * sinf(q) + dy * cosf(q)) * g * cy));
} break;
case OP_RIPPLE:
EACH float X = (float)x, Y = (float)y;
if (p[2]) {
  float dx = X - cx, dy = Y - cy, r = sqrtf(dx * dx + dy * dy), q = sinf(r / p[1] * 2 * PIf) * p[0] / fmaxf(r, 1);
  X += dx * q;
  Y += dy * q;
}
else {
  X += sinf((float)y / p[1] * 2 * PIf) * p[0];
  Y += sinf((float)x / p[1] * 2 * PIf) * p[0];
}
F(put4)(d, BI(X, Y));
} break;
case OP_POLAR:
EACH float X, Y;
if (p[0]) {
  float q = (float)x / (float)w * 2 * PIf, r = (float)y / (float)h;
  X = cx + sinf(q) * r * cx;
  Y = cy - cosf(q) * r * cy;
}
else {
  float dx = ((float)x - cx) / fmaxf(cx, 1), dy = ((float)y - cy) / fmaxf(cy, 1), q = atan2f(dx, -dy);
  if (q < 0) q += 2 * PIf;
  X = q / (2 * PIf) * (float)(w - 1);
  Y = sqrtf(dx * dx + dy * dy) * (float)(h - 1);
}
F(put4)(d, BI(X, Y));
} break;
case OP_CLOUDS:
EACH float q = 0, am = .5f, f = 1 / p[0];
for (k = 0; k < 7; k++, am /= 2, f *= 2) q += am * vnoise((float)x * f, (float)y * f, (int)p[1] * 31 + k);
q = CLAMP((q - .5f) * 1.8f + .5f, 0, 1);
for (c = 0; c < 3; c++) {
  int sh = 16 - 8 * c;
  d[c] = US(((float)(a->c0 >> sh & 255) * (1 - q) + (float)(a->c1 >> sh & 255) * q) * U);
}
d[3] = SM;
} break;
case OP_VIGNETTE: {
  float q0 = p[1] / 100, q1 = q0 + p[2] / 100 * 1.2f + .01f;
  EACH float dx = ((float)x - cx) / fmaxf(cx, 1), dy = ((float)y - cy) / fmaxf(cy, 1), q = CLAMP((sqrtf(dx * dx + dy * dy) - q0) / (q1 - q0), 0, 1);
  q = q * q * (3 - 2 * q) * p[0] / 100;
  for (c = 0; c < 3; c++) d[c] = US(q < 0 ? d[c] * (1 + q) : d[c] + (SM - d[c]) * q);
}
break;
}
case OP_OFFSET: {
  int dx = (int)(p[0] / 100 * (float)w), dy = (int)(p[1] / 100 * (float)h);
  EACH memcpy(d, T(((x - dx) % w + w) % w, ((y - dy) % h + h) % h), 4 * sizeof(SMP));
}
break;
}
case OP_GREY_:
for (y = ya; y < yb; y++) for (x = 0; x < w; x++) px[(size_t)y * (size_t)w + (size_t)x] = (SMP)F(grey)(T(x, y));
break;
default: {
  AdjRun r;
  F(adj_prepare)(&r, a, 0);
  F(adj_run)(&r, px + (size_t)ya * (size_t)w * 4, (size_t)(yb - ya) * (size_t)w);
}
}
#undef EACH
#undef T
#undef BI
}
void F(op_run)(const Adj *a, SMP *px, int w, int h) {
  static const char pre[OP_COUNT] = { [OP_MOTION] = 1, [OP_ZOOMBLUR] = 1, [OP_SPINBLUR] = 1, [OP_SURFACE] = 1, [OP_MEDIAN] = 1, [OP_OIL] = 1, [OP_MOSAIC] = 1, [OP_TWIRL] = 1, [OP_PINCH] = 1, [OP_RIPPLE] = 1, [OP_POLAR] = 1 };
  const float *p = a->p;
  size_t n = (size_t)w * (size_t)h;
  SMP *t, *m = NULL;
  F(OpJob) j = { a, px, NULL, NULL, w, h };
  if (w < 1 || h < 1) return;
  if (a->op < OP_SHADOWS || a->op == OP_NOISE || a->op == OP_CLOUDS || a->op == OP_VIGNETTE) {
    par(h, 32, F(op_band), &j);
    return;
  }
  if (a->op == OP_GAUSS || a->op == OP_BOX) {
    F(premul)(px, w, h);
    if (a->op == OP_GAUSS) F(blur_gauss)(px, w, h, 4, p[0]);
    else F(box_blur)(px, w, h, 4, (int)p[0], (int)p[0]);
    F(unpremul)(px, w, h);
    return;
  }
  if (a->op == OP_MAXIMUM || a->op == OP_MINIMUM) {
    F(morph)(px, w, h, 3, 4, (int)p[0], a->op == OP_MAXIMUM);
    return;
  }
  if (a->op == OP_SHADOWS) {
    Adj g = *a;
    F(OpJob) k = { &g, NULL, px, NULL, w, h };
    g.op = OP_GREY_;
    m = k.px = xrealloc(NULL, n * sizeof(SMP));
    par(h, 32, F(op_band), &k);
    F(blur_gauss)(m, w, h, 1, p[2]);
    j.m = m;
    par(h, 16, F(op_band), &j);
    free(m);
    return;
  }
  if (pre[a->op]) F(premul)(px, w, h);
  t = xrealloc(NULL, n * 4 * sizeof(SMP));
  memcpy(t, px, n * 4 * sizeof(SMP));
  j.t = t;
  if (a->op == OP_UNSHARP || a->op == OP_HIGHPASS || a->op == OP_CLARITY) {
    F(premul)(t, w, h);
    F(blur_gauss)(t, w, h, 4, p[0]);
    F(unpremul)(t, w, h);
  }
  if (a->op == OP_MOSAIC) {
    int c = MAX((int)p[0], 1);
    par((h + c - 1) / c, 1, F(op_band), &j);
  }
  else par(h, 8, F(op_band), &j);
  free(t);
  if (pre[a->op]) F(unpremul)(px, w, h);
}

/* ── resampling ────────────────────────────────────────────────────── */
typedef struct {
  const SMP *s;
  SMP *o;
  int w, h, ch, W, H;
  Weights x, y;
} F(SizeJob);
static void F(size_band)(void *v, int y0, int y1) {
  F(SizeJob) *J = v;
  int ch = J->ch, W = J->W, R = J->y.m, y, i, k, c;
  size_t rw = (size_t)W * (size_t)ch;
  float *ring = xrealloc(NULL, sizeof(float) * rw * (size_t)R), *in = xrealloc(NULL, sizeof(float) * (size_t)J->w * (size_t)ch), *sum = xrealloc(NULL, sizeof(float) * rw);
  int *has = xrealloc(NULL, sizeof(int) * (size_t)R);
  for (i = 0; i < R; i++) has[i] = -1;
  for (y = y0; y < y1; y++) {
    const float *wy = J->y.w + (size_t)y * (size_t)R;
    int a = J->y.at[y];
    SMP *o = J->o + (size_t)y * rw;
    size_t j;
    memset(sum, 0, sizeof(float) * rw);
    for (k = 0; k < R; k++) {
      int sy = CLAMP(a + k, 0, J->h - 1), slot = sy % R;
      float *q = ring + (size_t)slot * rw;
      if (wy[k] == 0) continue;
      if (has[slot] != sy) {
        const SMP *p = J->s + (size_t)sy * (size_t)J->w * (size_t)ch;
        has[slot] = sy;
        if (ch == 4) {
          for (i = 0; i < J->w; i++, p += 4) {
            float z = p[3] * (1.f / SM);
            in[i * 4] = p[0] * z;
            in[i * 4 + 1] = p[1] * z;
            in[i * 4 + 2] = p[2] * z;
            in[i * 4 + 3] = p[3];
          }
          for (i = 0; i < W; i++) {
            const float *wx = J->x.w + (size_t)i * (size_t)J->x.m;
            int b = J->x.at[i], in_ = b >= 0 && b + J->x.m <= J->w;
            V4 u = { 0 };
            for (c = 0; c < J->x.m; c++) {
              V4 e;
              memcpy(&e, in + (in_ ? b + c : CLAMP(b + c, 0, J->w - 1)) * 4, 16);
              u += e * wx[c];
            }
            memcpy(q + i * 4, &u, 16);
          }
        } else {
          for (i = 0; i < J->w; i++) in[i] = p[i];
          for (i = 0; i < W; i++) {
            const float *wx = J->x.w + (size_t)i * (size_t)J->x.m;
            int b = J->x.at[i];
            float u = 0;
            for (c = 0; c < J->x.m; c++) u += in[CLAMP(b + c, 0, J->w - 1)] * wx[c];
            q[i] = u;
          }
        }
      }
      for (j = 0; j < rw; j++) sum[j] += q[j] * wy[k];
    }
    if (ch == 4) for (i = 0; i < W; i++) {
        float *u = sum + i * 4, a4 = u[3], z = a4 > .4f * (SM / 255) ? SM / a4 : 0;
        for (c = 0; c < 3; c++) o[i * 4 + c] = US(u[c] * z);
        o[i * 4 + 3] = US(a4);
      }
    else for (j = 0; j < rw; j++) o[j] = US(sum[j]);
  }
  free(ring);
  free(in);
  free(sum);
  free(has);
}
SMP *F(resample)(const SMP *s, int w, int h, int ch, int W, int H, int mode) {
  size_t C = (size_t)ch, N = (size_t)W * (size_t)H * C;
  SMP *o = xrealloc(NULL, N * sizeof(SMP));
  int x, y;
  F(SizeJob) j = { s, o, w, h, ch, W, H, { 0 }, { 0 } };
  if (!mode || w < 1 || h < 1) {
    for (y = 0; y < H; y++) for (x = 0; x < W && w && h; x++) memcpy(o + ((size_t)y * (size_t)W + (size_t)x) * C, s + ((size_t)((double)y * h / H) * (size_t)w + (size_t)((double)x * w / W)) * C, C * sizeof(SMP));
    return o;
  }
  j.x = weights(w, W, mode);
  j.y = weights(h, H, mode);
  par(H, MAX(2 * j.y.m * H / MAX(h, 1), 8), F(size_band), &j);
  free(j.x.w);
  free(j.x.at);
  free(j.y.w);
  free(j.y.at);
  return o;
}
typedef struct {
  const SMP *s;
  SMP *o;
  int W, H, ch, def, fine;
  const double *m;
  Rect r;
} F(WarpJob);
static void F(warp_band)(void *v_, int ya, int yb) {
  F(WarpJob) *J = v_;
  const double *m = J->m;
  int W = J->W, H = J->H, ch = J->ch, x, y, i, j;
  Rect r = J->r;
  for (y = ya; y < yb; y++) {
    double Y = r.y + y + .5;
    SMP *p = J->o + (size_t)y * (size_t)r.w * (size_t)ch;
    for (x = 0; x < r.w; x++, p += ch) {
      double X = r.x + x + .5, w = m[6] * X + m[7] * Y + m[8];
      float u, v, fx, fy, a1 = 0;
      V4 a = { 0 };
      int ix, iy, lo;
      if (w <= 1e-9 && w >= -1e-9) continue;
      u = (float)((m[0] * X + m[1] * Y + m[2]) / w * W - .5);
      v = (float)((m[3] * X + m[4] * Y + m[5]) / w * H - .5);
      if (!(u > -1 && v > -1 && u < (float)W && v < (float)H)) continue;
      if (fabsf(u - roundf(u)) < 1e-3f) u = roundf(u);
      if (fabsf(v - roundf(v)) < 1e-3f) v = roundf(v);
      ix = (int)floorf(u);
      iy = (int)floorf(v);
      fx = u - (float)ix;
      fy = v - (float)iy;
      if (ix >= W || iy >= H) continue;
      lo = J->fine && (fx > 0 || fy > 0);
      { int n = lo ? 4 : 2;
        float wx[4], wy[4];
        if (lo) for (i = 0; i < 4; i++) {
            wx[i] = cubic((float)(i - 1) - fx);
            wy[i] = cubic((float)(i - 1) - fy);
          }
        else {
          wx[0] = 1 - fx;
          wx[1] = fx;
          wy[0] = 1 - fy;
          wy[1] = fy;
        }
        for (j = 0; j < n; j++) {
          int sy = iy + j - lo;
          if (wy[j] == 0) continue;
          for (i = 0; i < n; i++) {
            float z = wy[j] * wx[i];
            int sx = ix + i - lo;
            const SMP *g;
            if (z == 0) continue;
            if (sx < 0 || sy < 0 || sx >= W || sy >= H) {
              a1 += z * (float)J->def;
              continue;
            }
            g = J->s + ((size_t)sy * (size_t)W + (size_t)sx) * (size_t)ch;
            if (ch == 1) a1 += z * g[0];
            else {
              V4 e = F(get4)(g);
              float al = e[3] * z;
              e[3] = 1;
              a += e * al;
            }
          }
        }
      }
      if (ch == 1) p[0] = US(a1);
      else if (a[3] > .5f * (SM / 255)) {
        float k = a[3];
        a /= k;
        a[3] = k;
        F(put4)(p, a);
      }
    }
  }
}
#endif
#if SMP_PART == 2
#undef PLATES
/* ── compositing ───────────────────────────────────────────────────── */
/* Row y of a picture from x on, n pixels, as the document counts: 8 or 16 bits, or one of the two plates of a CMYK document. */
static const SMP *F(row)(const Img *s, int x, int y, int n, int plate, SMP *tmp) {
  size_t i0 = ((size_t)(y - s->y) * (size_t)s->w + (size_t)(x - s->x)) * 4;
  if (s->ch == 1) {                                            /* a shadow: coverage and one color */
    const uint8_t *m = s->d + i0 / 4;
    uint8_t c[4] = { 0, 0, 0, 255 }, t[4];
    int i;
    tint(c, (uint32_t)s->deep);
#if SM == 255
    if (g_ink) {
      ink_row(c, NULL, 1, plate, t);
      memcpy(c, t, 4);
    }
#endif
    (void)t;
    for (i = 0; i < n; i++, tmp += 4) {
      tmp[0] = (SMP)(c[0] * (SM / 255));
      tmp[1] = (SMP)(c[1] * (SM / 255));
      tmp[2] = (SMP)(c[2] * (SM / 255));
      tmp[3] = (SMP)(m[i] * (SM / 255));
    }
    return tmp - n * 4;
  }
  const uint8_t *d = s->d + i0, *e = s->ex ? s->ex + i0 : NULL;
#if SM == 255
  if (!g_ink) return d;
  ink_row(d, s->deep == 2 ? e : NULL, n, plate, tmp);
#else
  (void)plate;
  join16(d, s->deep == 1 ? e : NULL, (size_t)n, tmp);
#endif
  return tmp;
}
#define PLATES (SM == 255 && g_ink ? 2 : 1)                               /* of a buffer: C M Y alpha, then K K K alpha, both as light */
static void F(cover)(const Img *mask, int x, int y, int n, uint8_t *cov) {
  int i, a, b;
  if (y < mask->y || y >= mask->y + mask->h) {
    memset(cov, mask->def, (size_t)n);
    return;
  }
  a = CLAMP(mask->x - x, 0, n);
  b = CLAMP(mask->x + mask->w - x, a, n);
  for (i = 0; i < a; i++) cov[i] = mask->def;
  if (b > a) memcpy(cov + a, mask->d + (size_t)(y - mask->y) * (size_t)mask->w + (size_t)(x + a - mask->x), (size_t)(b - a));
  for (i = b; i < n; i++) cov[i] = mask->def;
}
static void F(blend_img)(SMP *buf, Rect r, const Img *s, int ox, int oy, const Img *mask, int mode, float op, int lock) {
  Rect sr = { s->x + ox, s->y + oy, s->w, s->h }, i = rect_and(r, sr);
  int y, p, o = (int)(CLAMP(op, 0, 1) * 255 + .5f);
  uint8_t *cov = NULL;
  SMP *tmp = NULL;
  if (EMPTY(i) || !o) return;
  if (mask) cov = xalloc((size_t)i.w);
  if (SM > 255 || g_ink || s->ch == 1) tmp = xrealloc(NULL, sizeof(SMP) * 4 * (size_t)i.w);
  for (y = i.y; y < i.y + i.h; y++) {
    if (mask) F(cover)(mask, i.x, y, i.w, cov);
    for (p = 0; p < PLATES; p++) F(blend_row)(buf + ((size_t)(y - r.y + p * r.h) * (size_t)r.w + (size_t)(i.x - r.x)) * 4, F(row)(s, i.x - ox, y - oy, i.w, p, tmp), i.w, mode, cov, o, lock, i.x, y);
  }
  free(cov);
  free(tmp);
}
static void F(blend_buf)(SMP *buf, Rect r, const SMP *s, const Img *mask, int mode, float op, int lock) {      /* s covers r as buf does */
  int y, o = (int)(CLAMP(op, 0, 1) * 255 + .5f);
  uint8_t *cov = mask ? xalloc((size_t)r.w) : NULL;
  for (y = 0; y < r.h * PLATES; y++) {
    size_t at = (size_t)y * (size_t)r.w * 4;
    if (mask) F(cover)(mask, r.x, r.y + y % r.h, r.w, cov);
    F(blend_row)(buf + at, s + at, r.w, mode, cov, o, lock, r.x, r.y + y % r.h);
  }
  free(cov);
}
static void F(comp)(Doc *d, int lo, int hi, int depth, Rect r, SMP *buf);
static void F(adjust_buf)(const Layer *l, Rect r, SMP *buf, float op) {
  AdjRun *run = xrealloc(NULL, sizeof *run * 2);
  size_t w = (size_t)r.w;
  SMP *t = xalloc(sizeof(SMP) * w * 12);
  uint8_t *cov = xalloc(w);
  const Img *m = live_mask(l);
  int x, y, p, o = (int)(CLAMP(op, 0, 1) * 255 + .5f), np = PLATES, own = np == 2 && !adj_in_ink(l->adj.op);
  F(adj_prepare)(run, &l->adj, 0);
  if (np == 2 && !own) F(adj_prepare)(run + 1, &l->adj, 1);
  for (y = 0; y < r.h; y++) {
    SMP *b = buf + (size_t)y * w * 4;
    int any = !m;
    if (m) {
      F(cover)(m, r.x, r.y + y, r.w, cov);
      for (x = 0; x < r.w; x++) any |= cov[x];
    }
    if (!any) continue;
    if (np == 1 && !m && o == 255 && l->mode <= BM_NORMAL) {
      F(adj_run)(run, b, w);
      continue;
    }
    for (p = 0; p < np; p++) memcpy(t + (size_t)p * w * 4, b + (size_t)p * (size_t)r.h * w * 4, sizeof(SMP) * w * 4);
#if SM == 255
    if (own) ink_adjust(run, t, t + w * 4, t + w * 8, r.w);            /* counted in RGB */
#endif
    for (p = 0; p < np; p++) {
      SMP *q = t + (size_t)p * w * 4;
      if (!own) F(adj_run)(run + p, q, w);
      for (x = 0; x < r.w; x++) q[x * 4 + 3] = SM;
      F(blend_row)(b + (size_t)p * (size_t)r.h * w * 4, q, r.w, l->mode, m ? cov : NULL, o, 1, r.x, r.y + y);
    }
  }
  free(t);
  free(cov);
  free(run);
}
/* The item at i (a group with its members from lo on) over buf. */
static void F(draw_item)(Doc *d, int lo, int i, Rect r, SMP *buf, int lock) {
  Layer *l = &d->l[i];
  size_t n = (size_t)r.w * (size_t)r.h * 4 * (size_t)PLATES;
  FxCache *c;
  if (!l->vis || l->op <= 0) return;
  if (l->kind == L_ADJ) {
    F(adjust_buf)(l, r, buf, l->op);
    return;
  }
  if (l->kind == L_GROUP) {
    const Img *m = live_mask(l);
    SMP *t;
    if (lo == i) return;
    if (l->mode == BM_PASS && !lock) {
      if (!m && l->op >= 1) {
        F(comp)(d, lo, i, l->depth + 1, r, buf);
        return;
      }
      t = xrealloc(NULL, n * sizeof(SMP));
      memcpy(t, buf, n * sizeof(SMP));
      F(comp)(d, lo, i, l->depth + 1, r, t);
      {
        size_t k;
        for (k = 0; k < n; k += 4) {
          int x = (int)(k / 4 % (size_t)r.w), y = (int)(k / 4 / (size_t)r.w) % r.h, j;
          float v = l->op * (m ? (float)img_at(m, r.x + x, r.y + y) / 255 : 1), a = buf[k + 3], b = t[k + 3], o = a + (b - a) * v;
          if (o > 0) for (j = 0; j < 3; j++) buf[k + (size_t)j] = (SMP)((buf[k + (size_t)j] * a * (1 - v) + t[k + (size_t)j] * b * v) / o + .5f);
          buf[k + 3] = (SMP)(o + .5f);
        }
      }
    } else {
      t = xalloc(n * sizeof(SMP));
      F(comp)(d, lo, i, l->depth + 1, r, t);
      F(blend_buf)(buf, r, t, m, l->mode == BM_PASS ? BM_NORMAL : l->mode, l->op, lock);
    }
    free(t);
    return;
  }
  if (!l->px.w || EMPTY(rect_and(r, layer_rect(l)))) return;
  if (!layer_fx(l)) {
    F(blend_img)(buf, r, &l->px, 0, 0, live_mask(l), l->mode, l->op, lock);
    return;
  }
  c = fx_get(l);
  if (l->fx[FX_SHADOW].on) F(blend_img)(buf, r, &c->im[0], l->px.x - c->x, l->px.y - c->y, NULL, BM_MULTIPLY, l->op * l->fx[FX_SHADOW].op, lock);
  if (l->fx[FX_GLOW].on) F(blend_img)(buf, r, &c->im[1], l->px.x - c->x, l->px.y - c->y, NULL, BM_SCREEN, l->op * l->fx[FX_GLOW].op, lock);
  if (c->plain) F(blend_img)(buf, r, &l->px, 0, 0, live_mask(l), l->mode, l->op, lock);
  else F(blend_img)(buf, r, &c->im[2], l->px.x - c->x, l->px.y - c->y, NULL, l->mode, l->op, lock);
}
static void F(comp)(Doc *d, int lo, int hi, int depth, Rect r, SMP *buf) {
  int i = lo;
  while (i < hi) {
    int s = i, k, any = 0, e, ks;
    while (i < hi - 1 && d->l[i].depth > depth) i++;
    for (k = i + 1; k < hi; k = e + 1) {
      for (e = k; e < hi - 1 && d->l[e].depth > depth; e++) {} if (!d->l[e].clip) break;  /* k: first item that is not clipped to this one */
      any |= d->l[e].vis;
    }
    if (!any || d->l[i].kind == L_ADJ || (d->l[i].kind == L_GROUP && s == i)) {
      F(draw_item)(d, s, i, r, buf, 0);
      if (d->l[i].kind == L_ADJ) {
        i++;
        continue;
      }
    } else if (d->l[i].vis && d->l[i].op > 0) {
      Layer *l = &d->l[i];
      /* A clipped stack cannot contribute outside its base. Only the main
       * thread prepares effect caches for layers intersecting the render. */
      if (l->kind != L_GROUP && (!l->px.w || EMPTY(rect_and(r, layer_rect(l))))) {
        i = k;
        continue;
      }
      size_t n = (size_t)r.w * (size_t)r.h * (size_t)PLATES;
      SMP *t = xalloc(n * 4 * sizeof(SMP));
      FxCache *c;
      if (l->kind == L_GROUP) {
        F(comp)(d, s, i, depth + 1, r, t);
        if (live_mask(l)) {
          size_t j;
          for (j = 0; j < n; j++) t[j * 4 + 3] = (SMP)((t[j * 4 + 3] * img_at(&l->mask, r.x + (int)(j % (size_t)r.w), r.y + (int)(j / (size_t)r.w) % r.h) + 127) / 255);
        }
      }
      else if (!layer_fx(l)) F(blend_img)(t, r, &l->px, 0, 0, live_mask(l), BM_NORMAL, 1, 0);
      else {
        c = fx_get(l);
        if (l->fx[FX_SHADOW].on) F(blend_img)(buf, r, &c->im[0], l->px.x - c->x, l->px.y - c->y, NULL, BM_MULTIPLY, l->op * l->fx[FX_SHADOW].op, 0);
        if (l->fx[FX_GLOW].on) F(blend_img)(buf, r, &c->im[1], l->px.x - c->x, l->px.y - c->y, NULL, BM_SCREEN, l->op * l->fx[FX_GLOW].op, 0);
        if (c->plain) F(blend_img)(t, r, &l->px, 0, 0, live_mask(l), BM_NORMAL, 1, 0);
        else F(blend_img)(t, r, &c->im[2], l->px.x - c->x, l->px.y - c->y, NULL, BM_NORMAL, 1, 0);
      }
      for (ks = i + 1; ks < k; ks = e + 1) {
        for (e = ks; d->l[e].depth > depth; e++) {} F(draw_item)(d, ks, e, r, t, 1);
      }
      F(blend_buf)(buf, r, t, NULL, l->mode == BM_PASS ? BM_NORMAL : l->mode, l->op, 0);
      free(t);
    }
    i = k;
  }
}
#endif
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <pthread.h>
#include <strings.h>
#include <unistd.h>
#endif
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ph.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#ifdef __clang__                          /* stb shifts and multiplies signed numbers when a picture is damaged */
#pragma clang attribute push(__attribute__((no_sanitize("shift", "signed-integer-overflow"))), apply_to = function)
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS PH_MAX
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#ifdef __clang__
#pragma clang attribute pop
#endif
#pragma GCC diagnostic pop
#define PIf 3.14159265f
#define U8(v) ((uint8_t)CLAMP((v) + .5f, 0, 255))

typedef struct {
  const Adj *a;
  int lut, mono;
  uint8_t l[3][256];
  uint16_t l_16[3][4097];
} AdjRun;
static void adj_prepare(AdjRun *r, const Adj *a, int mono);
static void adj_prepare_16(AdjRun *r, const Adj *a, int mono);
static void adj_run(const AdjRun *r, uint8_t *b, size_t n);
static void adj_run_16(const AdjRun *r, uint16_t *b, size_t n);
static int adj_in_ink(int op);
void blend_row_16(uint16_t *b, const uint16_t *s, int n, int mode, const uint8_t *cov, int op, int lock, int x, int y);
static void put_row(uint8_t *s, const uint8_t *o, int n, const uint8_t *cov, int lock);
static void put_row_16(uint16_t *s, const uint16_t *o, int n, const uint8_t *cov, int lock);
static void ink_adjust(const AdjRun *r, uint8_t *cmy, uint8_t *kk, uint8_t *t, int n);
static void img_op(Img *a, const Adj *j);
static Img img_size(const Img *a, int w, int h, int mode);
static const Ink *ink_from(const uint8_t *icc, size_t n);
static void lose(Doc *d, const char *what);
static void doc_orient(Doc *d, int t);
static size_t unpack(const uint8_t *s, size_t n, uint8_t *o, size_t cap);
static void vec_map(Layer *l, const float m[6]);
static void to_pixels(Layer *l);
static void shift(Layer *l, int dx, int dy);
static void cut(Img *a, Rect r);
static Rect range_rect(Doc *d, int lo, int hi);
static void quad_at(const float q[8], double a, double b, float *x, float *y);
static void bph_write(Doc *d, Buf *b, int quick);

/* ═══ pictures, history, compositing, layers, selections ═══ */
/* ── small things ──────────────────────────────────────────────────── */
void *xalloc(size_t n) {
  void *p = calloc(1, n ? n : 1);
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}
void *xrealloc(void *q, size_t n) {
  void *p = realloc(q, n ? n : 1);
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}
void buf_add(Buf *b, const void *p, size_t n) {
  if (b->n + n + 1 > b->cap) {
    b->cap = (b->n + n + 1) + (b->n + n) / 2 + 64;
    b->p = xrealloc(b->p, b->cap);
  }
  if (n) memcpy(b->p + b->n, p, n);
  b->n += n;
  b->p[b->n] = 0;
}
static void buf_room(Buf *b, size_t n) {
  if (b->n + n + 1 > b->cap) {
    b->cap = b->n + n + 1;
    b->p = xrealloc(b->p, b->cap);
  }
}
void buf_str(Buf *b, const char *s) {
  buf_add(b, s, strlen(s));
}
void buf_fmt(Buf *b, const char *f, ...) {
  char t[4096];
  va_list a;
  int n;
  va_start(a, f);
  n = vsnprintf(t, sizeof t, f, a);
  va_end(a);
  if (n > 0) buf_add(b, t, (size_t)MIN(n, (int)sizeof t - 1));
}
int u8_get(const char **s) {
  const unsigned char *p = (const unsigned char *)*s;
  int c = *p, n, i;
  if (!c) return 0;
  if (c < 0x80) {
    (*s)++;
    return c;
  }
  n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  c &= n == 3 ? 7 : n == 2 ? 15 : 31;
  for (i = 1; i <= n; i++) {
    if ((p[i] & 0xC0) != 0x80) {
      *s += i;
      return 0xFFFD;
    }
    c = c << 6 | (p[i] & 63);
  }
  *s += n + 1;
  return n ? c ? c : 0xFFFD : 0xFFFD;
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
Rect rect_and(Rect a, Rect b) {
  int x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
  return x1 > x0 && y1 > y0 ? (Rect) {
    x0, y0, x1 - x0, y1 - y0
} : (Rect) {
    0, 0, 0, 0
  };
}
Rect rect_or(Rect a, Rect b) {
  int x0, y0;
  if (EMPTY(a)) return b;
  if (EMPTY(b)) return a;
  x0 = MIN(a.x, b.x);
  y0 = MIN(a.y, b.y);
  return (Rect) {
    x0, y0, MAX(a.x + a.w, b.x + b.w) - x0, MAX(a.y + a.h, b.y + b.h) - y0
  };
}

/* ── work for all processors ───────────────────────────────────────── */
/* par(n, grain, f, v) calls f(v, a, b) for pieces of 0 .. n - 1 on all processors and returns when everything is done.
 * Calls from inside of f run on the spot.  On the web there is one thread, so it is a plain call. */
typedef void (*ParFn)(void *, int, int);
#ifdef __EMSCRIPTEN__
static void par(int n, int grain, ParFn f, void *v) {
  (void)grain;
  if (n > 0) f(v, 0, n);
}
int par_count(void) {
  return 1;
}
#else
#ifdef _WIN32
static CRITICAL_SECTION g_mx;
static CONDITION_VARIABLE g_go, g_done;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
#define LOCK() EnterCriticalSection(&g_mx)
#define UNLOCK() LeaveCriticalSection(&g_mx)
#define WAIT(c) SleepConditionVariableCS(&(c), &g_mx, INFINITE)
#define WAKE(c) WakeAllConditionVariable(&(c))
#else
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_go = PTHREAD_COND_INITIALIZER, g_done = PTHREAD_COND_INITIALIZER;
#define LOCK() pthread_mutex_lock(&g_mx)
#define UNLOCK() pthread_mutex_unlock(&g_mx)
#define WAIT(c) pthread_cond_wait(&(c), &g_mx)
#define WAKE(c) pthread_cond_broadcast(&(c))
#endif
static struct {
  ParFn f;
  void *v;
  int n, grain, at, busy, hands;
  unsigned turn;
} g_job;
static __thread int g_inside;
static void par_work(ParFn f, void *v, int n, int grain) {
  int a;
  g_inside = 1;
  while ((a = __atomic_fetch_add(&g_job.at, grain, __ATOMIC_RELAXED)) < n) f(v, a, MIN(a + grain, n));
  g_inside = 0;
}
static void par_loop(void) {
  unsigned turn = 0;
  LOCK();
  for (;;) {
    ParFn f;
    void *v;
    int n, g;
    while (g_job.turn == turn || !g_job.f) {
      turn = g_job.turn;
      WAIT(g_go);
    }
    turn = g_job.turn;
    f = g_job.f;
    v = g_job.v;
    n = g_job.n;
    g = g_job.grain;
    g_job.busy++;
    UNLOCK();
    par_work(f, v, n, g);
    LOCK();
    if (!--g_job.busy) WAKE(g_done);
  }
}
#ifdef _WIN32
static DWORD WINAPI par_main(void *u) {
  (void)u;
  par_loop();
  return 0;
}
static BOOL CALLBACK par_init(PINIT_ONCE o, void *p, void **c) {
  (void)o;
  (void)p;
  (void)c;
  InitializeCriticalSection(&g_mx);
  InitializeConditionVariable(&g_go);
  InitializeConditionVariable(&g_done);
  return TRUE;
}
static int cores(void) {
  SYSTEM_INFO s;
  GetSystemInfo(&s);
  return (int)s.dwNumberOfProcessors;
}
static int hand(void) {
  HANDLE h = CreateThread(NULL, 1 << 20, par_main, NULL, 0, NULL);
  if (h) CloseHandle(h);
  return h != NULL;
}
#else
static void *par_main(void *u) {
  (void)u;
  par_loop();
  return NULL;
}
static int cores(void) {
  return (int)sysconf(_SC_NPROCESSORS_ONLN);
}
static int hand(void) {
  pthread_t t;
  pthread_attr_t a;
  int ok;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 1 << 20);
  pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
  ok = !pthread_create(&t, &a, par_main, NULL);
  pthread_attr_destroy(&a);
  return ok;
}
#endif
int par_count(void) {
  static int n;
  if (!n) {
    const char *e = getenv("PH_THREADS");
    n = CLAMP(e ? atoi(e) : cores(), 1, 32);
  }
  return n;
}
static void par(int n, int grain, ParFn f, void *v) {            /* only the main thread starts jobs */
  if (n <= 0) return;
  grain = MAX(grain, 1);
  if (g_inside || n <= grain || par_count() < 2) {
    f(v, 0, n);
    return;
  }
#ifdef _WIN32
  InitOnceExecuteOnce(&g_once, par_init, NULL, NULL);
#endif
  LOCK();
  while (g_job.hands < par_count() - 1 && hand()) g_job.hands++;
  if (!g_job.hands) {
    UNLOCK();
    f(v, 0, n);
    return;
  }
  g_job.f = f;
  g_job.v = v;
  g_job.n = n;
  g_job.grain = grain;
  g_job.at = 0;
  g_job.turn++;
  WAKE(g_go);
  UNLOCK();
  par_work(f, v, n, grain);
  LOCK();
  while (g_job.busy) WAIT(g_done);
  g_job.f = NULL;
  UNLOCK();
}
#endif

/* ── four samples at once ──────────────────────────────────────────── */
typedef float V4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
static inline V4 vabs(V4 v) {
  return (V4)((I4)v & (I4) {
    0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF
  });
}
static inline V4 vpos(V4 v) {
  return (V4)((I4)v & (I4)(v > (V4) {
    0
  }));
}

/* ── pictures ──────────────────────────────────────────────────────── */
#define NO_MASK ((Img){ 0, 0, 0, 0, 1, 1, 255, NULL, NULL, NULL, 0 })
#define BYTES(a) ((size_t)(a)->w * (size_t)(a)->h * (size_t)(a)->ch)
Rect img_rect(const Img *a) {
  return (Rect) {
    a->x, a->y, a->w, a->h
  };
}
Img img_new(int x, int y, int w, int h, int ch, int def) {
  Img a = { x, y, MAX(w, 0), MAX(h, 0), ch, 1, (uint8_t)def, NULL, NULL, NULL, 0 };
  a.d = xalloc(BYTES(&a));
  if (def) memset(a.d, def, BYTES(&a));
  return a;
}
static uint8_t *bytes_dup(const uint8_t *p, size_t n) {
  uint8_t *q;
  if (!p) return NULL;
  q = xrealloc(NULL, n);
  memcpy(q, p, n);
  return q;
}
Img img_dup(const Img *a) {
  Img b = *a;
  b.t = NULL;
  b.mod = 1;
  b.d = a->d ? bytes_dup(a->d, BYTES(a)) : xalloc(BYTES(a));
  b.ex = bytes_dup(a->ex, BYTES(a));
  return b;
}
static void tiles_free(Tiles *t);
static void img_px_free(Img *a) {
  free(a->d);
  free(a->ex);
  a->d = a->ex = NULL;
  a->deep = 0;
}
void img_free(Img *a) {
  img_px_free(a);
  tiles_free(a->t);
  a->t = NULL;
  a->w = a->h = 0;
}
static void img_take(Img *a, Img b) {
  b.t = a->t;  /* new pixels, the same history */
  b.mod = 1;
  img_px_free(a);
  *a = b;
}
static uint8_t *plane_window(const uint8_t *p, Rect o, Rect r, size_t c, int def) {
  Rect i = rect_and(o, r);
  size_t n = (size_t)MAX(r.w, 0) * (size_t)MAX(r.h, 0) * c;
  uint8_t *q = xalloc(n);
  int y;
  if (def) memset(q, def, n);
  for (y = i.y; y < i.y + i.h; y++) memcpy(q + ((size_t)(y - r.y) * (size_t)r.w + (size_t)(i.x - r.x)) * c, p + ((size_t)(y - o.y) * (size_t)o.w + (size_t)(i.x - o.x)) * c, (size_t)i.w * c);
  return q;
}
static void img_window(Img *a, Rect r) {                /* the same picture seen through another rectangle */
  Img b = *a;
  b.x = r.x;
  b.y = r.y;
  b.w = MAX(r.w, 0);
  b.h = MAX(r.h, 0);
  b.d = plane_window(a->d, img_rect(a), r, (size_t)a->ch, a->def);
  b.ex = a->ex ? plane_window(a->ex, img_rect(a), r, 4, 0) : NULL;
  img_take(a, b);
}
void img_cover(Img *a, Rect r) {
  Rect u = a->w && a->h ? rect_or(img_rect(a), r) : r;
  if (a->d && u.x == a->x && u.y == a->y && u.w == a->w && u.h == a->h) return;
  if (!a->ch) a->ch = 4;
  img_window(a, u);
}
void img_trim(Img *a) {
  int x0 = a->w, y0 = a->h, x1 = -1, y1 = -1, x, y, c = a->ch;
  for (y = 0; y < a->h; y++) {
    const uint8_t *p = a->d + (size_t)y * (size_t)a->w * (size_t)c + (c - 1);
    int f = -1, l = -1;
    for (x = 0; x < a->w; x++) if (p[x * c] != a->def) {
        f = x;
        break;
      }
    if (f < 0) continue;
    for (x = a->w - 1; x >= f; x--) if (p[x * c] != a->def) {
        l = x;
        break;
      }
    x0 = MIN(x0, f);
    x1 = MAX(x1, l);
    if (y < y0) y0 = y;
    y1 = y;
  }
  if (x1 < 0) {
    img_window(a, (Rect) {
      a->x, a->y, 0, 0
    });
    return;
  }
  if (x0 || y0 || x1 < a->w - 1 || y1 < a->h - 1) img_window(a, (Rect) {
    a->x + x0, a->y + y0, x1 - x0 + 1, y1 - y0 + 1
  });
}

/* ── history storage: packed squares that are shared while they stay the same ── */
#define TS 256
typedef struct {
  int ref, uni;
  size_t size, n;
  uint8_t d[];
} Tile;      /* uni: one pixel stands for all; n: packed bytes, 0 when stored as they are */
struct Tiles {
  int ref, w, h, ch, deep, nx, ny;
  Tile *t[];
};            /* with a second plane its squares follow those of the first */
static size_t g_bytes;
size_t hist_limit = sizeof(void *) > 4 ? (size_t)1500 << 20 : (size_t)500 << 20;
size_t hist_bytes(void) {
  return g_bytes;
}
static void tile_free(Tile *t) {
  if (t && !--t->ref) {
    g_bytes -= t->size;
    free(t);
  }
}
static void tiles_free(Tiles *t) {
  int i;
  if (!t || --t->ref) return;
  for (i = 0; i < t->nx * t->ny * (t->deep ? 2 : 1); i++) tile_free(t->t[i]);
  free(t);
}
/* Every channel by itself: differences to the row above, 16 at a time with just the bits they need.  Photos shrink to about
 * half, flat parts to almost nothing, and it is quick enough for every step of the history.  A row of bit counts (4 each) comes first. */
#define PACK_MAX (TS * TS * 4 + TS * (TS / 16) * 2 + 64)
static size_t pack_tile(const uint8_t *p, size_t stride, int w, int h, int ch, uint8_t *o) {
  int nb = (w + 15) / 16, c, y, i, b, k;
  uint8_t *hd = o, *q = o + ((size_t)nb * (size_t)h * (size_t)ch + 1) / 2;
  size_t at = 0;
  memset(o, 0, (size_t)(q - o));
  for (c = 0; c < ch; c++) {
    uint8_t up[TS + 16] = { 0 }, z[TS + 16] = { 0 };
    for (y = 0; y < h; y++) {
      const uint8_t *s = p + (size_t)y * stride + c;
      uint8_t left = 0;
      if (y) for (i = 0; i < w; i++) {
          uint8_t v = s[i * ch], e = (uint8_t)(v - up[i]);
          up[i] = v;
          z[i] = (uint8_t)(e << 1 ^ (uint8_t)((int8_t)e >> 7));
        }
      else for (i = 0; i < w; i++) {
          uint8_t v = s[i * ch], e = (uint8_t)(v - left);
          left = up[i] = v;
          z[i] = (uint8_t)(e << 1 ^ (uint8_t)((int8_t)e >> 7));
        }
      for (b = 0; b < nb; b++, at++) {
        const uint8_t *u = z + b * 16;
        uint64_t m[2];
        int bits;
        memcpy(m, u, 16);
        m[0] |= m[1];
        m[0] |= m[0] >> 32;
        m[0] |= m[0] >> 16;
        m[0] |= m[0] >> 8;
        bits = m[0] & 255 ? 32 - __builtin_clz((unsigned)(m[0] & 255)) : 0;
        hd[at >> 1] |= (uint8_t)(bits << (at & 1) * 4);
        if (!bits) continue;
        if (bits == 8) {
          memcpy(q, u, 16);
          q += 16;
          continue;
        }
        for (k = 0; k < 2; k++, u += 8) {
          uint64_t v = 0;
          for (i = 7; i >= 0; i--) v = v << bits | u[i];
          for (i = 0; i < bits; i++) *q++ = (uint8_t)(v >> i * 8);
        }
      }
    }
  }
  return (size_t)(q - o);
}
static int unpack_tile(const uint8_t *s, size_t n, uint8_t *d, size_t stride, int w, int h, int ch) {      /* 0: damaged */
  int nb = (w + 15) / 16, c, y, i, b, k;
  size_t hn = ((size_t)nb * (size_t)h * (size_t)ch + 1) / 2, at = 0;
  const uint8_t *q = s + hn, *end = s + n;
  if (hn > n) return 0;
  for (c = 0; c < ch; c++) {
    uint8_t up[TS + 16] = { 0 }, z[TS + 16];
    for (y = 0; y < h; y++) {
      uint8_t *o = d + (size_t)y * stride + c, left = 0;
      for (b = 0; b < nb; b++, at++) {
        int bits = s[at >> 1] >> (at & 1) * 4 & 15;
        uint8_t *u = z + b * 16;
        if (!bits) {
          memset(u, 0, 16);
          continue;
        }
        if (bits > 8 || (size_t)(end - q) < (size_t)bits * 2) return 0;
        if (bits == 8) {
          memcpy(u, q, 16);
          q += 16;
          continue;
        }
        for (k = 0; k < 2; k++, u += 8) {
          uint64_t v = 0;
          const uint64_t m = (1u << bits) - 1;
          for (i = 0; i < bits; i++) v |= (uint64_t)*q++ << i * 8;
          for (i = 0; i < 8; i++) u[i] = (uint8_t)(v >> i * bits & m);
        }
      }
      for (i = 0; i < w; i++) z[i] = (uint8_t)(z[i] >> 1 ^ (uint8_t)-(z[i] & 1));
      if (y) for (i = 0; i < w; i++) o[i * ch] = up[i] = (uint8_t)(up[i] + z[i]);
      else for (i = 0; i < w; i++) o[i * ch] = up[i] = left = (uint8_t)(left + z[i]);
    }
  }
  return q == end;
}
static int all_same(const uint8_t *p, size_t stride, size_t row, int h, size_t c) {
  size_t x;
  int y;
  for (x = c; x < row; x += c) if (memcmp(p, p + x, c)) return 0;
  for (y = 1; y < h; y++) if (memcmp(p, p + (size_t)y * stride, row)) return 0;
  return 1;
}
static int tile_same(const Tile *t, const uint8_t *p, size_t stride, int w, int h, int ch, uint8_t *tmp) {
  size_t row = (size_t)w * (size_t)ch;
  int y;
  const uint8_t *q = t->d;
  if (t->uni) return !memcmp(p, t->d, (size_t)ch) && all_same(p, stride, row, h, (size_t)ch);
  if (t->n) {
    unpack_tile(t->d, t->n, tmp, row, w, h, ch);
    q = tmp;
  }
  for (y = 0; y < h; y++) if (memcmp(q + (size_t)y * row, p + (size_t)y * stride, row)) return 0;
  return 1;
}
static Tile *tile_new(const uint8_t *p, size_t stride, int w, int h, int ch, uint8_t *tmp) {
  size_t row = (size_t)w * (size_t)ch, raw = row * (size_t)h, n = 0;
  int uni = all_same(p, stride, row, h, (size_t)ch), y;
  Tile *q;
  if (!uni && (n = pack_tile(p, stride, w, h, ch, tmp)) >= raw - raw / 16) n = 0;
  q = xrealloc(NULL, sizeof(Tile) + (uni ? (size_t)ch : n ? n : raw));
  q->ref = 1;
  q->uni = uni;
  q->n = n;
  q->size = sizeof(Tile) + (uni ? (size_t)ch : n ? n : raw);
  if (uni) memcpy(q->d, p, (size_t)ch);
  else if (n) memcpy(q->d, tmp, n);
  else for (y = 0; y < h; y++) memcpy(q->d + (size_t)y * row, p + (size_t)y * stride, row);
  return q;
}
typedef struct {
  Tiles *t, *o;
  uint8_t *d[2];
  const Tiles *known;
  char *diff;
} TileJob;      /* o: the squares before; known: those the pixels are sure to equal */
#define TILE_AT(t, k) int pl_ = (k) / ((t)->nx * (t)->ny), i_ = (k) % (t)->nx, j_ = (k) % ((t)->nx * (t)->ny) / (t)->nx, c = pl_ ? 4 : (t)->ch, tw = MIN(TS, (t)->w - i_ * TS), th = MIN(TS, (t)->h - j_ * TS); size_t stride = (size_t)(t)->w * (size_t)c; uint8_t *p = J->d[pl_] + (size_t)j_ * TS * stride + (size_t)i_ * TS * (size_t)c
static void snap_band(void *v, int a, int b) {
  TileJob *J = v;
  uint8_t *tmp = xrealloc(NULL, PACK_MAX);
  int k;
  for (k = a; k < b; k++) {
    TILE_AT(J->t, k);
    if (J->o && tile_same(J->o->t[k], p, stride, tw, th, c, tmp)) J->t->t[k] = NULL;
    else J->t->t[k] = tile_new(p, stride, tw, th, c, tmp);
  }
  free(tmp);
}
static void img_snap(Img *a) {
  Tiles *o = a->t, *t;
  int k, n;
  TileJob j = { 0 };
  if (!a->d || (o && !a->mod)) return;
  n = ((a->w + TS - 1) / TS) * ((a->h + TS - 1) / TS) * (a->ex ? 2 : 1);
  t = xalloc(sizeof *t + sizeof(Tile *) * (size_t)n);
  t->ref = 1;
  t->w = a->w;
  t->h = a->h;
  t->ch = a->ch;
  t->deep = a->ex ? a->deep : 0;
  t->nx = (a->w + TS - 1) / TS;
  t->ny = (a->h + TS - 1) / TS;
  j.t = t;
  j.o = o && o->w == a->w && o->h == a->h && o->ch == a->ch && o->deep == t->deep ? o : NULL;
  j.d[0] = a->d;
  j.d[1] = a->ex;
  par(n, 1, snap_band, &j);
  for (k = 0; k < n; k++) if (t->t[k]) g_bytes += t->t[k]->size;
    else {
      t->t[k] = o->t[k];
      t->t[k]->ref++;
    }
  tiles_free(o);
  a->t = t;
  a->mod = 0;
}
static void restore_band(void *v, int a, int b) {
  TileJob *J = v;
  uint8_t *tmp = xrealloc(NULL, PACK_MAX);
  const Tiles *t = J->t;
  int k, y;
  size_t x;
  for (k = a; k < b; k++) {
    const Tile *q = t->t[k];
    TILE_AT(t, k);
    size_t row = (size_t)tw * (size_t)c;
    if (J->diff) {
      if (J->known ? J->known->t[k] == q : tile_same(q, p, stride, tw, th, c, tmp)) continue;
      J->diff[k] = 1;
    }
    if (q->n) unpack_tile(q->d, q->n, p, stride, tw, th, c);
    else for (y = 0; y < th; y++, p += stride) if (!q->uni) memcpy(p, q->d + (size_t)y * row, row);
        else if (c == 1) memset(p, q->d[0], row);
        else for (x = 0; x < row; x += (size_t)c) memcpy(p + x, q->d, (size_t)c);
  }
  free(tmp);
}
/* `a` is a state's picture without pixels.  Take over the pixels of `live` where they fit; returns the changed part. */
static Rect img_restore(Img *a, Img *live) {
  Tiles *t = a->t;
  Rect r = { 0, 0, 0, 0 };
  TileJob j = { 0 };
  int k, n;
  if (!t) return r;
  t->ref++;
  a->mod = 0;
  a->deep = t->deep;
  n = t->nx * t->ny * (t->deep ? 2 : 1);
  j.t = t;
  if (live && live->d && live->w == a->w && live->h == a->h && live->ch == a->ch && (live->ex ? live->deep : 0) == t->deep) {
    a->d = live->d;
    a->ex = live->ex;
    live->d = live->ex = NULL;
    if (live->t && !live->mod) j.known = live->t;
    if (j.known == t) return r;
    j.d[0] = a->d;
    j.d[1] = a->ex;
    j.diff = xalloc((size_t)n + 1);
    par(n, 1, restore_band, &j);
    for (k = 0; k < n; k++) if (j.diff[k]) r = rect_or(r, (Rect) {
        a->x + k % t->nx * TS, a->y + k % (t->nx * t->ny) / t->nx * TS, TS, TS
      });
    free(j.diff);
    return r;
  }
  j.d[0] = a->d = xrealloc(NULL, BYTES(a));
  j.d[1] = a->ex = t->deep ? xrealloc(NULL, BYTES(a)) : NULL;
  par(n, 1, restore_band, &j);
  return img_rect(a);
}

/* ── 16 bits and inks: the second plane of a picture ───────────────── */
/* deep 1: `ex` holds the low bytes of 16-bit samples, `d` the high ones.  deep 2: `ex` holds C, M, Y, K as light (255: no ink),
 * and `d` how they look.  Everything that only looks at a picture may go on reading `d`. */
static void join16(const uint8_t *d, const uint8_t *e, size_t n, uint16_t *o) {
  size_t i;
  if (!e) {
    for (i = 0; i < n * 4; i++) o[i] = (uint16_t)(d[i] * 257);
    return;
  }
  for (i = 0; i < n * 4; i++) o[i] = (uint16_t)(d[i] << 8 | e[i]);
}
static void split16(const uint16_t *s, size_t n, uint8_t *d, uint8_t *e) {
  size_t i;
  for (i = 0; i < n * 4; i++) {
    d[i] = (uint8_t)(s[i] >> 8);
    e[i] = (uint8_t)s[i];
  }
}
/* Interpolation between the corners of the simplex a point lies in: 4 reads for RGB, 5 for CMYK. */
struct Ink {
  int ref;
  char name[80];
  uint8_t *icc;
  size_t nicc;
  V4 view[17 * 17 * 17 * 17], conv[33 * 33 * 33];
};
static const Ink *g_ink;                                         /* of the CMYK document being worked on, else NULL */
static inline void simplex(const V4 *t, const int *st, int n, int g, const uint8_t *s, uint8_t *o) {
  float f[4];
  int at = 0, i, j, od[4];
  V4 v;
  for (i = 0; i < n; i++) {
    int p = s[i] * (g - 1), k = p / 255;
    if (k == g - 1) k--;
    f[i] = (float)(p - k * 255) * (1 / 255.f);
    at += k * st[i];
    for (j = i; j && f[od[j - 1]] < f[i]; j--) od[j] = od[j - 1];
    od[j] = i;
  }
  v = t[at] * (1 - f[od[0]]);
  for (i = 0; i < n; i++) {
    at += st[od[i]];
    v += t[at] * (f[od[i]] - (i + 1 < n ? f[od[i + 1]] : 0));
  }
  v += .5f;
  o[0] = (uint8_t)v[0];
  o[1] = (uint8_t)v[1];
  o[2] = (uint8_t)v[2];
  if (n == 3) o[3] = (uint8_t)v[3];
}
static void ink_view(const Ink *k, const uint8_t *s, uint8_t *o, size_t n) {      /* C M Y K as light -> R G B; the alpha of o stays */
  static const int st[4] = { 1, 17, 17 * 17, 17 * 17 * 17 };
  size_t i;
  for (i = 0; i < n; i++, s += 4, o += 4) if (i && !memcmp(s, s - 4, 4)) memcpy(o, o - 4, 3);
    else simplex(k->view, st, 4, 17, s, o);
}
static void ink_conv(const Ink *k, const uint8_t *s, uint8_t *o, size_t n) {      /* R G B x -> C M Y K */
  static const int st[3] = { 1, 33, 33 * 33 };
  size_t i;
  for (i = 0; i < n; i++, s += 4, o += 4) if (i && !memcmp(s, s - 4, 3)) memcpy(o, o - 4, 4);
    else simplex(k->conv, st, 3, 33, s, o);
}
static void ink_plate(const uint8_t *d, const uint8_t *e, int n, int plate, uint8_t *o) {
  int i;
  for (i = 0; i < n * 4; i += 4) {
    if (plate) o[i] = o[i + 1] = o[i + 2] = e[i + 3];
    else {
      o[i] = e[i];
      o[i + 1] = e[i + 1];
      o[i + 2] = e[i + 2];
    }
    o[i + 3] = d[i + 3];
  }
}
static void ink_row(const uint8_t *d, const uint8_t *e, int n, int plate, uint8_t *o) {
  uint8_t t[256 * 4];
  int i, k;
  if (e) {
    ink_plate(d, e, n, plate, o);
    return;
  }
  for (i = 0; i < n; i += k) {
    k = MIN(n - i, 256);
    ink_conv(g_ink, d + i * 4, t, (size_t)k);
    ink_plate(d + i * 4, t, k, plate, o + i * 4);
  }
}
/* Two plates -> the planes of a picture. */
static void ink_join(const uint8_t *cmy, const uint8_t *kk, size_t n, uint8_t *d, uint8_t *e) {
  size_t i;
  for (i = 0; i < n * 4; i += 4) {
    e[i] = cmy[i];
    e[i + 1] = cmy[i + 1];
    e[i + 2] = cmy[i + 2];
    e[i + 3] = kk[i];
    d[i + 3] = cmy[i + 3];
  }
  ink_view(g_ink, e, d, n);
}
typedef struct {
  Img *a;
  int deep;
  uint16_t *p16;
  uint8_t *p[2];
  int put;
} DeepJob;
static void deep_band(void *v, int y0, int y1) {
  DeepJob *J = v;
  Img *a = J->a;
  size_t at = (size_t)y0 * (size_t)a->w * 4, n = (size_t)(y1 - y0) * (size_t)a->w;
  int y;
  if (J->p16) {
    if (J->put) split16(J->p16 + at, n, a->d + at, a->ex + at);
    else join16(a->d + at, a->deep == 1 ? a->ex + at : NULL, n, J->p16 + at);
  }
  else if (J->p[0]) {
    if (J->put) ink_join(J->p[0] + at, J->p[1] + at, n, a->d + at, a->ex + at);
    else for (y = y0; y < y1; y++) {
        size_t q = (size_t)y * (size_t)a->w * 4;
        const uint8_t *e = a->deep == 2 ? a->ex + q : NULL;
        ink_row(a->d + q, e, a->w, 0, J->p[0] + q);
        ink_row(a->d + q, e, a->w, 1, J->p[1] + q);
      }
  }
  else if (J->deep == 1) memcpy(a->ex + at, a->d + at, n * 4);
  else {
    ink_conv(g_ink, a->d + at, a->ex + at, n);
    ink_view(g_ink, a->ex + at, a->d + at, n);
  }
}
/* A picture that already has the depth of its document stays as it is.  From 16 bits to 8 the samples are rounded. */
static void img_deep(Img *a, int deep) {
  size_t i, n = BYTES(a);
  DeepJob j = { a, deep, NULL, { NULL, NULL }, 0 };
  if (a->ch != 4 || a->deep == deep || !a->d) return;
  if (a->deep == 1) for (i = 0; i < n; i++) a->d[i] = (uint8_t)(((a->d[i] << 8 | a->ex[i]) + 128) / 257);
  free(a->ex);
  a->ex = NULL;
  a->deep = deep;
  a->mod = 1;
  if (!deep) return;
  a->ex = xrealloc(NULL, n);
  par(a->h, 32, deep_band, &j);
}
/* The samples of a whole picture as one buffer (16 bits) or two (plates), and back.  The picture gets new buffers when it lost its own. */
static uint16_t *img_join(const Img *a) {
  DeepJob j = { (Img *)a, 1, xrealloc(NULL, BYTES(a) * 2), { NULL, NULL }, 0 };
  par(a->h, 32, deep_band, &j);
  return j.p16;
}
static void img_split(Img *a, uint16_t *p) {
  DeepJob j = { a, 1, p, { NULL, NULL }, 1 };
  if (!a->d) a->d = xrealloc(NULL, BYTES(a));
  if (!a->ex) a->ex = xrealloc(NULL, BYTES(a));
  a->deep = 1;
  par(a->h, 32, deep_band, &j);
  free(p);
}
static void img_plates(const Img *a, uint8_t *p[2]) {
  DeepJob j = { (Img *)a, 2, NULL, { xrealloc(NULL, BYTES(a)), xrealloc(NULL, BYTES(a)) }, 0 };
  par(a->h, 32, deep_band, &j);
  p[0] = j.p[0];
  p[1] = j.p[1];
}
static void img_unplate(Img *a, uint8_t *p[2]) {
  DeepJob j = { a, 2, NULL, { p[0], p[1] }, 1 };
  if (!a->d) a->d = xrealloc(NULL, BYTES(a));
  if (!a->ex) a->ex = xrealloc(NULL, BYTES(a));
  a->deep = 2;
  par(a->h, 32, deep_band, &j);
  free(p[0]);
  free(p[1]);
}
static const Ink *ink_ref(const Ink *k) {
  if (k) ((Ink *)k)->ref++;
  return k;
}
static void ink_drop(const Ink **k) {
  Ink *i = (Ink *)*k;
  if (i && !--i->ref) {
    free(i->icc);
    free(i);
  }
  *k = NULL;
}
static void doc_use(const Doc *d) {
  g_ink = d->deep == 2 ? d->ink : NULL;  /* before anything that mixes colors for d */
}

/* ── blend modes ───────────────────────────────────────────────────── */
const BlendInfo blend_info[BM_COUNT] = { {"通過", "pass"}, {"通常", "norm"}, {"ディザ合成", "diss"}, {"比較 (暗)", "dark"}, {"乗算", "mul "}, {"焼き込みカラー", "idiv"}, {"焼き込み (リニア)", "lbrn"}, {"カラー比較 (暗)", "dkCl"},
  {"比較 (明)", "lite"}, {"スクリーン", "scrn"}, {"覆い焼きカラー", "div "}, {"覆い焼き (リニア) - 加算", "lddg"}, {"カラー比較 (明)", "lgCl"}, {"オーバーレイ", "over"}, {"ソフトライト", "sLit"}, {"ハードライト", "hLit"},
  {"ビビッドライト", "vLit"}, {"リニアライト", "lLit"}, {"ピンライト", "pLit"}, {"ハードミックス", "hMix"}, {"差の絶対値", "diff"}, {"除外", "smud"}, {"減算", "fsub"}, {"除算", "fdiv"}, {"色相", "hue "}, {"彩度", "sat "}, {"カラー", "colr"}, {"輝度", "lum "}
};
static float lum(const float c[3]) {
  return .3f * c[0] + .59f * c[1] + .11f * c[2];
}
static float satu(const float c[3]) {
  return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2]));
}
static void set_lum(float c[3], float l) {
  float d = l - lum(c), n, x;
  int i;
  for (i = 0; i < 3; i++) c[i] += d;
  n = fminf(c[0], fminf(c[1], c[2]));
  x = fmaxf(c[0], fmaxf(c[1], c[2]));
  l = lum(c);
  if (n < 0) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * l / (l - n);
  if (x > 1) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * (1 - l) / (x - l);
}
static void set_sat(float c[3], float s) {
  float n = fminf(c[0], fminf(c[1], c[2])), x = fmaxf(c[0], fmaxf(c[1], c[2]));
  int i;
  for (i = 0; i < 3; i++) c[i] = x > n ? (c[i] - n) * s / (x - n) : 0;
}
static float dodge(float b, float s) {
  return b <= 0 ? 0 : s >= 1 ? 1 : fminf(1, b / (1 - s));
}
static float burn(float b, float s) {
  return b >= 1 ? 1 : s <= 0 ? 0 : 1 - fminf(1, (1 - b) / s);
}
static float blend1(int m, float b, float s) {
  switch (m) {
  case BM_DARKEN:
    return fminf(b, s);
  case BM_MULTIPLY:
    return b * s;
  case BM_COLORBURN:
    return burn(b, s);
  case BM_LINEARBURN:
    return fmaxf(b + s - 1, 0);
  case BM_LIGHTEN:
    return fmaxf(b, s);
  case BM_SCREEN:
    return b + s - b * s;
  case BM_COLORDODGE:
    return dodge(b, s);
  case BM_LINEARDODGE:
    return fminf(b + s, 1);
  case BM_OVERLAY:
    return b <= .5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
  case BM_HARDLIGHT:
    return s <= .5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
  case BM_SOFTLIGHT:
    return s <= .5f ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * ((b <= .25f ? ((16 * b - 12) * b + 4) * b : sqrtf(b)) - b);
  case BM_VIVIDLIGHT:
    return s <= .5f ? burn(b, 2 * s) : dodge(b, 2 * s - 1);
  case BM_LINEARLIGHT:
    return CLAMP(b + 2 * s - 1, 0, 1);
  case BM_PINLIGHT:
    return s <= .5f ? fminf(b, 2 * s) : fmaxf(b, 2 * s - 1);
  case BM_HARDMIX:
    return b + s >= .9999f ? 1 : 0;       /* 8-bit sums of exactly 255 count */
  case BM_DIFFERENCE:
    return fabsf(b - s);
  case BM_EXCLUSION:
    return b + s - 2 * b * s;
  case BM_SUBTRACT:
    return fmaxf(b - s, 0);
  case BM_DIVIDE:
    return s <= 0 ? 1 : fminf(b / s, 1);
  }
  return s;
}
void blend_rgb(int m, const float b[3], const float s[3], float o[3]) {
  int i;
  float t;
  switch (m) {
  case BM_DARKERCOLOR:
    memcpy(o, lum(s) < lum(b) ? s : b, sizeof(float) * 3);
    return;
  case BM_LIGHTERCOLOR:
    memcpy(o, lum(s) > lum(b) ? s : b, sizeof(float) * 3);
    return;
  case BM_HUE:
    t = satu(b);
    memcpy(o, s, sizeof(float) * 3);
    set_sat(o, t);
    set_lum(o, lum(b));
    return;
  case BM_SATURATION:
    t = satu(s);
    memcpy(o, b, sizeof(float) * 3);
    set_sat(o, t);
    set_lum(o, lum(b));
    return;
  case BM_COLOR:
    memcpy(o, s, sizeof(float) * 3);
    set_lum(o, lum(b));
    return;
  case BM_LUMINOSITY:
    memcpy(o, b, sizeof(float) * 3);
    set_lum(o, lum(s));
    return;
  }
  for (i = 0; i < 3; i++) o[i] = blend1(m, b[i], s[i]);
}
static unsigned noise2(int x, int y) {
  unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u;
  h = (h ^ h >> 13) * 1274126177u;
  return h ^ h >> 16;
}
/* One table for every mode that treats the channels apart: 8-bit backdrop << 8 | source -> 16 bits. */
static const uint16_t *blend_lut(int mode) {
  static uint16_t *g[BM_COUNT];
  uint16_t *t = __atomic_load_n(&g[mode], __ATOMIC_ACQUIRE), *none = NULL;
  int b, s;
  if (t) return t;
  if (mode == BM_DARKERCOLOR || mode == BM_LIGHTERCOLOR || mode >= BM_HUE || mode <= BM_DISSOLVE) return NULL;
  t = xrealloc(NULL, sizeof *t * 65536);
  for (b = 0; b < 256; b++) for (s = 0; s < 256; s++) t[b << 8 | s] = (uint16_t)(CLAMP(blend1(mode, (float)b / 255, (float)s / 255), 0, 1) * 65535 + .5f);
  if (!__atomic_compare_exchange_n(&g[mode], &none, t, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    free(t);
    t = none;
  }
  return t;
}

/* ── layer effects ─────────────────────────────────────────────────── */
/* Euclidean distance transform: how far every cell is from the shape m > 0, partial pixels counted. */
static void dist1(const float *f, float *d, int *v, float *z, int n) {
  int q, k = 0;
  v[0] = 0;
  z[0] = -1e20f;
  z[1] = 1e20f;
  for (q = 1; q < n; q++) {
    float s;
    for (;;) {
      s = ((f[q] + (float)q * (float)q) - (f[v[k]] + (float)v[k] * (float)v[k])) / (float)(2 * (q - v[k]));
      if (s > z[k] || !k) break;
      k--;
    }
    if (s <= z[k]) {
      v[k] = q;
      z[k] = -1e20f;
      z[k + 1] = 1e20f;
      continue;
    }
    k++;
    v[k] = q;
    z[k] = s;
    z[k + 1] = 1e20f;
  }
  for (q = k = 0; q < n; q++) {
    while (z[k + 1] < (float)q) k++;
    d[q] = (float)(q - v[k]) * (float)(q - v[k]) + f[v[k]];
  }
}
typedef struct {
  uint8_t *m;
  float *f, r;
  int st, w, h, inv;
} GrowJob;
static void grow_cols(void *v, int a, int b) {                   /* sixteen columns at a time */
  GrowJob *J = v;
  int w = J->w, h = J->h, x, y, k, n;
  float *t = xalloc(sizeof(float) * (size_t)h * 18 + 64), *o = t + (size_t)h * 16, *z = o + h;
  int *p = xalloc(sizeof(int) * (size_t)h);
  for (x = a * 16; x < MIN(b * 16, w); x += 16) {
    n = MIN(16, w - x);
    for (y = 0; y < h; y++) {
      const uint8_t *q = J->m + (size_t)y * (size_t)J->st + x;
      for (k = 0; k < n; k++) {
        float u = (float)(J->inv ? 255 - q[k] : q[k]) / 255;
        t[k * h + y] = u > 0 ? (1 - u) * (1 - u) : 1e12f;
      }
    }
    for (k = 0; k < n; k++) {
      dist1(t + k * h, o, p, z, h);
      for (y = 0; y < h; y++) J->f[(size_t)y * (size_t)w + (size_t)(x + k)] = o[y];
    }
  }
  free(t);
  free(p);
}
static void grow_rows(void *v, int a, int b) {
  GrowJob *J = v;
  int w = J->w, x, y;
  float *o = xalloc(sizeof(float) * (size_t)(2 * w + 1)), *z = o + w;
  int *p = xalloc(sizeof(int) * (size_t)w);
  for (y = a; y < b; y++) {
    uint8_t *q = J->m + (size_t)y * (size_t)J->st;
    dist1(J->f + (size_t)y * (size_t)w, o, p, z, w);
    for (x = 0; x < w; x++) {
      float t = CLAMP(J->r + 1 - sqrtf(o[x]), 0, 1);
      q[x] = (uint8_t)((J->inv ? 1 - t : t) * 255 + .5f);
    }
  }
  free(o);
  free(p);
}
void grow_mask(uint8_t *m, int w, int h, float r, int inv) {    /* inv: grow the outside, that is, shrink */
  int x, y, p = inv ? 1 : (int)r + 2, x0 = w, y0 = h, x1 = -1, y1 = -1;
  GrowJob j;
  if (w < 1 || h < 1) return;
  for (y = 0; y < h; y++) {
    const uint8_t *q = m + (size_t)y * (size_t)w;
    for (x = 0; x < w && !q[x]; x++) {} if (x == w) continue;
    x0 = MIN(x0, x);
    for (x = w - 1; !q[x]; x--) {} x1 = MAX(x1, x);
    y0 = MIN(y0, y);
    y1 = y;
  }
  if (x1 < 0) return;
  x0 = MAX(x0 - p, 0);
  y0 = MAX(y0 - p, 0);
  x1 = MIN(x1 + p, w - 1);
  y1 = MIN(y1 + p, h - 1);
  j = (GrowJob) {
    m + (size_t)y0 * (size_t)w + x0, NULL, r, w, x1 - x0 + 1, y1 - y0 + 1, inv
  };
  j.f = xrealloc(NULL, sizeof(float) * (size_t)j.w * (size_t)j.h);
  par((j.w + 15) / 16, 4, grow_cols, &j);
  par(j.h, 16, grow_rows, &j);
  free(j.f);
}
static void cache_free(Layer *l) {
  int i;
  if (l->cache) for (i = 0; i < 3; i++) img_free(&l->cache->im[i]);
  free(l->cache);
  l->cache = NULL;
}
int layer_fx(const Layer *l) {
  int i;
  if (HAS_PX(l)) for (i = 0; i < FX_COUNT; i++) if (l->fx[i].on) return 1;
  return 0;
}
static int fx_pad(const Layer *l) {
  float p = 0;
  int i;
  if (!layer_fx(l)) return 0;
  for (i = 0; i < FX_COUNT; i++) if (l->fx[i].on && i != FX_INNER && i != FX_OVERLAY) p = fmaxf(p, l->fx[i].size * 1.6f + (i == FX_SHADOW ? l->fx[i].dist : 0));
  return (int)p + 3;
}
Rect layer_rect(const Layer *l) {
  int p = fx_pad(l);
  Rect r = img_rect(&l->px);
  if (EMPTY(r)) return r;
  return (Rect) {
    r.x - p, r.y - p, r.w + 2 * p, r.h + 2 * p
  };
}
static void tint(uint8_t *p, uint32_t c) {
  p[0] = (uint8_t)(c >> 16);
  p[1] = (uint8_t)(c >> 8);
  p[2] = (uint8_t)c;
}
static FxCache *fx_get(Layer *l) {
  FxCache *c = l->cache;
  Rect r = layer_rect(l);
  Img a;
  int i, x, y;
  size_t k, n = (size_t)r.w * (size_t)r.h;
  if (c && c->rev == l->rev) return c;
  cache_free(l);
  c = l->cache = xalloc(sizeof *c);
  c->rev = l->rev;
  c->x = l->px.x;
  c->y = l->px.y;
  a = img_new(r.x, r.y, r.w, r.h, 1, 0);
  for (y = 0; y < l->px.h; y++) for (x = 0; x < l->px.w; x++) {
      int v = l->px.d[((size_t)y * (size_t)l->px.w + (size_t)x) * 4 + 3];
      if (v && l->has_mask && l->mask_on) v = (v * img_at(&l->mask, l->px.x + x, l->px.y + y) + 127) / 255;
      a.d[(size_t)(y + l->px.y - r.y) * (size_t)r.w + (size_t)(x + l->px.x - r.x)] = (uint8_t)v;
    }
  for (i = 0; i < 2; i++) if (l->fx[i].on) {                             /* shadow and glow lie behind */
      const Fx *f = &l->fx[i];
      Img m = img_dup(&a);
      float grow = f->size * CLAMP(f->spread, 0, 100) / 100;
      if (grow > .2f) grow_mask(m.d, m.w, m.h, grow, 0);
      blur_gauss(m.d, m.w, m.h, 1, (f->size - grow) / 2.2f);
      c->im[i] = m;
      c->im[i].deep = (int)f->color;             /* one channel; its color takes the place of the depth */
      if (i == FX_SHADOW) {
        c->im[i].x -= (int)lroundf(cosf(f->angle * (float)M_PI / 180) * f->dist);
        c->im[i].y += (int)lroundf(sinf(f->angle * (float)M_PI / 180) * f->dist);
      }
    }
  c->plain = !l->fx[FX_STROKE].on && !l->fx[FX_INNER].on && !l->fx[FX_OVERLAY].on;
  if (c->plain) {
    img_free(&a);
    return c;
  }
  c->im[2] = img_new(r.x, r.y, r.w, r.h, 4, 0);
  if (l->fx[FX_STROKE].on) {
    const Fx *f = &l->fx[FX_STROKE];
    Img m = img_dup(&a);
    grow_mask(m.d, m.w, m.h, f->size, 0);
    for (k = 0; k < n; k++) if (m.d[k]) {
        tint(c->im[2].d + k * 4, f->color);
        c->im[2].d[k * 4 + 3] = (uint8_t)((float)m.d[k] * CLAMP(f->op, 0, 1) + .5f);
      }
    img_free(&m);
  }
  { Img t = img_new(r.x, r.y, r.w, r.h, 4, 0);
    const Fx *o = &l->fx[FX_OVERLAY], *f = &l->fx[FX_INNER];
    for (y = 0; y < l->px.h; y++) memcpy(t.d + ((size_t)(y + l->px.y - r.y) * (size_t)r.w + (size_t)(l->px.x - r.x)) * 4, l->px.d + (size_t)y * (size_t)l->px.w * 4, (size_t)l->px.w * 4);
    for (k = 0; k < n; k++) t.d[k * 4 + 3] = a.d[k];
    if (o->on) for (k = 0; k < n; k++) for (i = 0; i < 3; i++) t.d[k * 4 + (size_t)i] = (uint8_t)((float)t.d[k * 4 + (size_t)i] * (1 - o->op) + (float)(o->color >> (16 - 8 * i) & 255) * o->op + .5f);
    if (f->on) {
      int dx = -(int)lroundf(cosf(f->angle * (float)M_PI / 180) * f->dist), dy = (int)lroundf(sinf(f->angle * (float)M_PI / 180) * f->dist);
      Img m = img_new(r.x, r.y, r.w, r.h, 1, 0);
      for (y = 0; y < r.h; y++) for (x = 0; x < r.w; x++) m.d[(size_t)y * (size_t)r.w + (size_t)x] = (uint8_t)(255 - img_at(&a, r.x + x - dx, r.y + y - dy));
      blur_gauss(m.d, m.w, m.h, 1, f->size / 2.2f);
      for (k = 0; k < n; k++) if (a.d[k]) {
          float v = (float)m.d[k] / 255 * f->op;
          for (i = 0; i < 3; i++) {
            uint8_t *q = &t.d[k * 4 + (size_t)i];
            *q = (uint8_t)((float)*q * (1 - v + v * (float)(f->color >> (16 - 8 * i) & 255) / 255) + .5f);
          }
        }
      img_free(&m);
    }
    for (y = 0; y < r.h; y++) blend_row(c->im[2].d + (size_t)y * (size_t)r.w * 4, t.d + (size_t)y * (size_t)r.w * 4, r.w, BM_NORMAL, NULL, 255, 0, 0, 0);
    img_free(&t);
  }
  img_free(&a);
  return c;
}

/* ── compositing ───────────────────────────────────────────────────── */
static const Img *live_mask(const Layer *l) {
  return l->has_mask && l->mask_on ? &l->mask : NULL;
}
#define SMP uint8_t
#define SM 255
#define WIDE uint32_t
#define F(n) n
#define SMP_PART 2
#include "photo.c"
#undef SMP
#undef SM
#undef WIDE
#undef F
#define SMP uint16_t
#define SM 65535
#define WIDE uint64_t
#define F(n) n##_16
#include "photo.c"
#undef SMP
#undef SM
#undef WIDE
#undef F
#undef SMP_PART
#undef PLATES
typedef struct {
  Doc *d;
  int lo, hi, depth, step;
  Rect r;
  uint8_t *out, *ex;
  size_t stride;
} Render;      /* ex: also the second plane, at the depth of the document */
static void render_band(void *v, int a, int b) {
  Render *R = v;
  Doc *d = R->d;
  size_t n = (size_t)R->r.w * 4, i;
  int k, y;
  for (k = a; k < b; k++) {
    Rect q = { R->r.x, R->r.y + k * R->step, R->r.w, MIN(R->step, R->r.h - k * R->step) };
    uint8_t *o = R->out + (size_t)(k * R->step) * R->stride, *e = R->ex ? R->ex + (size_t)(k * R->step) * R->stride : NULL;
    if (d->deep == 1) {
      uint16_t *t = xalloc(n * (size_t)q.h * 2);
      comp_16(d, R->lo, R->hi, R->depth, q, t);
      for (y = 0; y < q.h; y++, o += R->stride) {
        const uint16_t *s = t + (size_t)y * n;
        if (e) {
          split16(s, n / 4, o, e);
          e += R->stride;
        }
        else for (i = 0; i < n; i++) o[i] = (uint8_t)((s[i] * 255u + 32895) >> 16);
      }
      free(t);
    }
    else if (d->deep == 2) {
      uint8_t *t = xalloc(n * (size_t)q.h * 2), *x = xrealloc(NULL, n);
      comp(d, R->lo, R->hi, R->depth, q, t);
      for (y = 0; y < q.h; y++, o += R->stride) {
        ink_join(t + (size_t)y * n, t + (size_t)(y + q.h) * n, n / 4, o, e ? e : x);
        if (e) e += R->stride;
      }
      free(t);
      free(x);
    }
    else {
      uint8_t *t = xalloc(n * (size_t)q.h);
      comp(d, R->lo, R->hi, R->depth, q, t);
      for (y = 0; y < q.h; y++, o += R->stride) memcpy(o, t + (size_t)y * n, n);
      free(t);
    }
  }
}
static void paint_range(Doc *d, int lo, int hi, int depth, Rect r, uint8_t *out, uint8_t *ex, size_t stride) {      /* in bands, which stay in the processor's cache */
  Render j = { d, lo, hi, depth, MAX(32, 16384 / MAX(r.w, 1)), r, out, ex, stride };
  int i;
  if (EMPTY(r)) return;
  for (i = lo; i < hi; i++) {
    Layer *l = &d->l[i];  /* only one thread may fill the caches */
    if (l->vis && l->op > 0 && layer_fx(l) && l->px.w && !EMPTY(rect_and(r, layer_rect(l)))) fx_get(l);
  }
  if (g_ink != (d->deep == 2 ? d->ink : NULL)) doc_use(d);
  par((r.h + j.step - 1) / j.step, 1, render_band, &j);
}
static Img render_img(Doc *d, int lo, int hi, int depth, Rect r) {
  Img m = img_new(r.x, r.y, r.w, r.h, 4, 0);
  if (d->deep) {
    m.ex = xalloc(BYTES(&m));
    m.deep = d->deep;
  }
  paint_range(d, lo, hi, depth, r, m.d, m.ex, (size_t)r.w * 4);
  return m;
}
void doc_render(Doc *d, Rect r, uint8_t *out) {
  paint_range(d, 0, d->n, 0, r, out, NULL, (size_t)r.w * 4);
}
Rect doc_update(Doc *d) {
  Rect r = rect_and(d->dirty, (Rect) {
    0, 0, d->w, d->h
  });
  d->dirty = (Rect) {
    0, 0, 0, 0
  };
  if (EMPTY(r)) return d->dirty;
  paint_range(d, 0, d->n, 0, r, d->comp + ((size_t)r.y * (size_t)d->w + (size_t)r.x) * 4, NULL, (size_t)d->w * 4);
  return r;
}
void doc_dirty(Doc *d, Rect r) {
  d->dirty = rect_or(d->dirty, rect_and(r, (Rect) {
    0, 0, d->w, d->h
  }));
}
void doc_dirty_all(Doc *d) {
  d->dirty = (Rect) {
    0, 0, d->w, d->h
  };
}

/* ── documents and history ─────────────────────────────────────────── */
static void layer_clear(Layer *l) {
  cache_free(l);
  img_free(&l->px);
  img_free(&l->mask);
  path_drop(&l->path);
  smart_drop(&l->smart);
}
static void state_free(State *s) {
  int i;
  for (i = 0; i < s->n; i++) {
    tiles_free(s->l[i].px.t);
    tiles_free(s->l[i].mask.t);
    path_drop(&s->l[i].path);
    smart_drop(&s->l[i].smart);
  }
  path_drop(&s->work);
  tiles_free(s->sel.t);
  ink_drop(&s->ink);
  free(s->l);
}
Doc *doc_blank(int w, int h) {
  Doc *d = xalloc(sizeof *d);
  d->w = w;
  d->h = h;
  d->res = 72;
  d->zoom = 1;
  d->fit = 1;
  d->cur = -1;
  d->comp = xalloc((size_t)w * (size_t)h * 4);
  doc_dirty_all(d);
  return d;
}
Doc *doc_new(int w, int h, uint32_t bg, int transparent) {
  Doc *d = doc_blank(w, h);
  Layer *l = layer_add(d, L_PIXEL, transparent ? "レイヤー 1" : "背景");
  size_t i, n = (size_t)w * (size_t)h;
  l->px = img_new(0, 0, w, h, 4, 0);
  if (!transparent) for (i = 0; i < n; i++) {
      tint(l->px.d + i * 4, bg);
      l->px.d[i * 4 + 3] = 255;
    }
  doc_commit(d, "新規");
  doc_saved(d);
  return d;
}
void doc_free(Doc *d) {
  int i;
  if (!d) return;
  for (i = 0; i < d->n; i++) layer_clear(&d->l[i]);
  for (i = 0; i < d->nh; i++) state_free(&d->hist[i]);
  img_free(&d->sel);
  path_drop(&d->work);
  free(d->l);
  free(d->hist);
  free(d->comp);
  ink_drop(&d->ink);
  g_ink = NULL;
  free(d);
}
static void hold(Layer *l) {
  if (l->path) l->path->ref++;
  if (l->smart) l->smart->ref++;
}
void doc_commit(Doc *d, const char *name) {
  State s;
  int i;
  memset(&s, 0, sizeof s);
  doc_use(d);
  while (d->nh > d->ih + 1) state_free(&d->hist[--d->nh]);
  s.deep = d->deep;
  s.ink = ink_ref(d->ink);
  s.l = xalloc(sizeof(Layer) * (size_t)MAX(d->n, 1));
  s.n = d->n;
  s.cur = d->cur;
  s.w = d->w;
  s.h = d->h;
  s.res = d->res;
  s.has_sel = d->has_sel;
  s.serial = ++d->serial;
  snprintf(s.name, sizeof s.name, "%s", name);
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    if (l->kind == L_PIXEL) img_deep(&l->px, d->deep);
    img_snap(&l->px);
    if (l->has_mask) img_snap(&l->mask);
    s.l[i] = *l;
    hold(&s.l[i]);
    s.l[i].px.d = s.l[i].px.ex = s.l[i].mask.d = NULL;
    s.l[i].cache = NULL;
    if (l->px.t) l->px.t->ref++;
    if (l->has_mask && l->mask.t) l->mask.t->ref++;
    else s.l[i].mask.t = NULL;
  }
  if ((s.work = d->work)) s.work->ref++;
  if (d->has_sel) {
    img_snap(&d->sel);
    s.sel = d->sel;
    s.sel.d = NULL;
    s.sel.t->ref++;
  }
  d->hist = xrealloc(d->hist, sizeof *d->hist * (size_t)(d->nh + 1));
  d->hist[d->nh++] = s;
  d->ih = d->nh - 1;
  while (d->nh > 2 && (d->nh > 200 || g_bytes > hist_limit)) {
    state_free(&d->hist[0]);
    memmove(d->hist, d->hist + 1, sizeof *d->hist * (size_t)--d->nh);
    d->ih--;
  }
}
int doc_go(Doc *d, int at) {
  State *s;
  Layer *l;
  int i, k;
  Rect r;
  Img os;
  if (at < 0 || at >= d->nh) return 0;
  s = &d->hist[at];
  l = xalloc(sizeof(Layer) * (size_t)MAX(s->n, 1));
  if (s->w != d->w || s->h != d->h) {
    d->w = s->w;
    d->h = s->h;
    free(d->comp);
    d->comp = xalloc((size_t)d->w * (size_t)d->h * 4);
    doc_dirty_all(d);
  }
  if (s->n != d->n || s->deep != d->deep || s->ink != d->ink) doc_dirty_all(d);
  if (s->ink != d->ink) {
    ink_drop(&d->ink);
    d->ink = ink_ref(s->ink);
  }
  d->deep = s->deep;
  for (i = 0; i < s->n; i++) {
    Layer *o = NULL, a, b;
    l[i] = s->l[i];
    hold(&l[i]);
    for (k = 0; k < d->n; k++) if (d->l[k].id == l[i].id) {
        o = &d->l[k];
        break;
      }
    if (!o || k != i) doc_dirty_all(d);
    else {
      a = *o;
      b = l[i];
      a.rev = b.rev = 0;
      a.cache = b.cache = NULL;
      memset(&a.px, 0, sizeof(Img));
      memset(&b.px, 0, sizeof(Img));
      memset(&a.mask, 0, sizeof(Img));
      memset(&b.mask, 0, sizeof(Img));
      if (memcmp(&a, &b, sizeof a) || o->px.x != l[i].px.x || o->px.y != l[i].px.y || o->px.w != l[i].px.w || o->px.h != l[i].px.h || o->mask.x != l[i].mask.x || o->mask.y != l[i].mask.y || o->mask.w != l[i].mask.w || o->mask.h != l[i].mask.h) doc_dirty_all(d);
    }
    if (o && o->rev == l[i].rev) {
      l[i].cache = o->cache;
      o->cache = NULL;
    }
    r = img_restore(&l[i].px, o ? &o->px : NULL);
    if (l[i].has_mask) r = rect_or(r, img_restore(&l[i].mask, o && o->has_mask ? &o->mask : NULL));
    if (!EMPTY(r)) {
      if (l[i].depth || layer_fx(&l[i]) || i + 1 < s->n) k = fx_pad(&l[i]);
      else k = 0;
      doc_dirty(d, (Rect) {
        r.x - k, r.y - k, r.w + 2 * k, r.h + 2 * k
      });
    }
  }
  for (i = 0; i < d->n; i++) layer_clear(&d->l[i]);
  free(d->l);
  d->l = l;
  d->n = s->n;
  d->cur = s->cur;
  d->res = s->res;
  d->ih = at;
  path_drop(&d->work);
  if ((d->work = s->work)) d->work->ref++;
  os = d->sel;
  d->sel = s->sel;
  if (s->has_sel) img_restore(&d->sel, d->has_sel ? &os : NULL);
  else memset(&d->sel, 0, sizeof d->sel);
  img_free(&os);
  d->has_sel = s->has_sel;
  sel_changed(d);
  if (d->cur < 0 || !d->l[d->cur].has_mask) d->on_mask = 0;
  return 1;
}
void doc_revert(Doc *d) {
  int c = d->cur;
  doc_go(d, d->ih);
  if (c >= 0 && c < d->n) d->cur = c;
  if (d->cur < 0 || !d->l[d->cur].has_mask) d->on_mask = 0;
}
int doc_undo(Doc *d) {
  return doc_go(d, d->ih - 1);
}
int doc_redo(Doc *d) {
  return doc_go(d, d->ih + 1);
}
int doc_changed(const Doc *d) {
  return !d->nh || d->hist[d->ih].serial != d->saved;
}
void doc_saved(Doc *d) {
  d->saved = d->nh ? d->hist[d->ih].serial : 0;
}

/* ── layers ────────────────────────────────────────────────────────── */
Layer *doc_cur(Doc *d) {
  return d->cur >= 0 && d->cur < d->n ? &d->l[d->cur] : NULL;
}
void layer_damage(Doc *d, const Layer *l) {
  if (HAS_PX(l)) doc_dirty(d, layer_rect(l));
  else doc_dirty_all(d);
}
void layer_touch(Doc *d, Layer *l) {
  l->rev = ++d->ids;
  l->px.mod = l->mask.mod = 1;
  layer_damage(d, l);
}
int layer_first(const Doc *d, int i) {
  int k = i;
  if (d->l[i].kind == L_GROUP) while (k > 0 && d->l[k - 1].depth > d->l[i].depth) k--;
  return k;
}
static int parent(const Doc *d, int i) {
  int k;
  for (k = i + 1; k < d->n; k++) if (d->l[k].depth < d->l[i].depth) return k;
  return -1;
}
int layer_shown(const Doc *d, int i) {
  for (; i >= 0; i = parent(d, i)) if (!d->l[i].vis) return 0;
  return 1;
}
static Layer *insert(Doc *d, int at) {
  d->l = xrealloc(d->l, sizeof(Layer) * (size_t)(d->n + 1));
  memmove(d->l + at + 1, d->l + at, sizeof(Layer) * (size_t)(d->n - at));
  d->n++;
  memset(&d->l[at], 0, sizeof(Layer));
  return &d->l[at];
}
Layer *layer_add(Doc *d, int kind, const char *name) {
  static const Fx def[FX_COUNT] = { {0, 0x000000, .6f, 12, 10, 120, 0}, {0, 0xFFF2B0, .8f, 20, 0, 0, 10}, {0, 0x000000, .6f, 10, 6, 120, 0}, {0, 0xE0407A, 1, 0, 0, 0, 0}, {0, 0xFFFFFF, 1, 4, 0, 0, 0} };
  int depth = 0, at = d->n;
  Layer *l, *c = doc_cur(d);
  if (c) {
    at = d->cur + 1;
    depth = c->depth;
    if (c->kind == L_GROUP && c->open) {
      at = d->cur;
      depth++;
    }
  }
  l = insert(d, at);
  d->cur = at;
  l->id = ++d->ids;
  l->rev = ++d->ids;
  l->kind = kind;
  l->depth = depth;
  l->mode = kind == L_GROUP ? BM_PASS : BM_NORMAL;
  l->vis = l->open = l->mask_on = 1;
  l->op = 1;
  l->px.ch = 4;
  l->mask.ch = 1;
  l->mask.def = 255;
  memcpy(l->fx, def, sizeof def);
  snprintf(l->name, sizeof l->name, "%s", name);
  if (kind == L_TEXT) text_init(&l->text);
  if (at + 1 < d->n && d->l[at + 1].depth == depth && d->l[at + 1].clip) l->clip = 1;   /* do not tear a clipped stack apart */
  d->on_mask = 0;
  doc_dirty_all(d);
  return l;
}
void layer_del(Doc *d, int i) {
  int f = layer_first(d, i), k, n = i - f + 1;
  for (k = f; k <= i; k++) layer_clear(&d->l[k]);
  memmove(d->l + f, d->l + i + 1, sizeof(Layer) * (size_t)(d->n - i - 1));
  d->n -= n;
  d->cur = d->n ? CLAMP(f - 1, 0, d->n - 1) : -1;
  d->on_mask = 0;
  doc_dirty_all(d);
}
static Layer layer_copy(Doc *d, const Layer *s) {
  Layer l = *s;
  hold(&l);
  l.px = img_dup(&s->px);
  if (s->has_mask) l.mask = img_dup(&s->mask);
  else {
    memset(&l.mask, 0, sizeof l.mask);
    l.mask.ch = 1;
    l.mask.def = 255;
  }
  l.cache = NULL;
  l.id = ++d->ids;
  l.rev = ++d->ids;
  return l;
}
void layer_dup(Doc *d, int i) {
  int f = layer_first(d, i), n = i - f + 1, k;
  Layer *t = xalloc(sizeof(Layer) * (size_t)n);
  for (k = 0; k < n; k++) t[k] = layer_copy(d, &d->l[f + k]);
  {
    char s[96];
    snprintf(s, sizeof s, "%.70s のコピー", t[n - 1].name);
    snprintf(t[n - 1].name, sizeof t[0].name, "%s", s);
  }
  for (k = 0; k < n; k++) *insert(d, i + 1 + k) = t[k];
  free(t);
  d->cur = i + n;
  doc_dirty_all(d);
}
void layer_drop(Doc *d, int from, int to, int depth) {
  int f = layer_first(d, from), n = from - f + 1, k, dep = d->l[from].depth, nd, at;
  Layer *t;
  if (to >= f && to <= from) return;
  nd = to < 0 ? 0 : d->l[to].depth;
  at = to + 1;
  if (depth >= 0) nd = depth;
  t = xalloc(sizeof(Layer) * (size_t)n);
  memcpy(t, d->l + f, sizeof(Layer) * (size_t)n);
  memmove(d->l + f, d->l + from + 1, sizeof(Layer) * (size_t)(d->n - from - 1));
  if (at > from) at -= n;
  memmove(d->l + at + n, d->l + at, sizeof(Layer) * (size_t)(d->n - n - at));
  for (k = 0; k < n; k++) {
    t[k].depth += nd - dep;
    d->l[at + k] = t[k];
  }
  free(t);
  d->cur = at + n - 1;
  doc_dirty_all(d);
}
int layer_shift(Doc *d, int i, int dir) {                       /* one step up or down; steps into open groups and out of them */
  int f = layer_first(d, i), dep = d->l[i].depth, k;
  if (dir > 0) {
    if (i + 1 >= d->n) return 0;
    if (d->l[i + 1].depth < dep) {
      int g = i + 1;  /* out of the group, above it */
      layer_drop(d, i, g, -1);
      return 1;
    }
    for (k = i + 1; d->l[k].depth > dep; k++) {}
    if (d->l[k].kind == L_GROUP && d->l[k].open) {                                          /* to the bottom inside of the next group */
      int e;
      for (e = f; e <= i; e++) d->l[e].depth++;
      doc_dirty_all(d);
      return 1;
    }
    layer_drop(d, i, k, -1);
    return 1;
  }
  if (!f) {
    if (dep) {
      for (k = f; k <= i; k++) d->l[k].depth--;
      doc_dirty_all(d);
      return 1;
    }
    return 0;
  }
  if (d->l[f - 1].depth < dep) {
    for (k = f; k <= i; k++) d->l[k].depth--;  /* the lowest member leaves downwards */
    doc_dirty_all(d);
    return 1;
  }
  if (d->l[f - 1].kind == L_GROUP && d->l[f - 1].open) {                                      /* to the top inside of the group below */
    Layer g = d->l[f - 1];
    memmove(d->l + f - 1, d->l + f, sizeof(Layer) * (size_t)(i - f + 1));
    d->l[i] = g;
    for (k = f - 1; k < i; k++) d->l[k].depth++;
    d->cur = i - 1;
    doc_dirty_all(d);
    return 1;
  }
  k = layer_first(d, f - 1);
  if (k == 0) {                                                                               /* to the very bottom */
    int n = i - f + 1;
    Layer *t = xalloc(sizeof(Layer) * (size_t)n);
    memcpy(t, d->l + f, sizeof(Layer) * (size_t)n);
    memmove(d->l + n, d->l, sizeof(Layer) * (size_t)f);
    memcpy(d->l, t, sizeof(Layer) * (size_t)n);
    free(t);
    d->cur = n - 1;
    doc_dirty_all(d);
    return 1;
  }
  {
    int n = i - f + 1;
    Layer *t = xalloc(sizeof(Layer) * (size_t)n);
    memcpy(t, d->l + f, sizeof(Layer) * (size_t)n);
    memmove(d->l + k + n, d->l + k, sizeof(Layer) * (size_t)(f - k));
    memcpy(d->l + k, t, sizeof(Layer) * (size_t)n);
    free(t);
    d->cur = k + n - 1;
    doc_dirty_all(d);
  }
  return 1;
}
void layer_group(Doc *d) {
  int i = d->cur, f, k, dep;
  Layer *g;
  if (i < 0) return;
  f = layer_first(d, i);
  dep = d->l[i].depth;
  for (k = f; k <= i; k++) d->l[k].depth++;
  d->cur = -1;
  g = layer_add(d, L_GROUP, "グループ");
  {
    Layer t = *g;
    memmove(d->l + i + 2, d->l + i + 1, sizeof(Layer) * (size_t)(d->n - i - 2));
    d->l[i + 1] = t;
  }
  d->l[i + 1].depth = dep;
  d->l[i + 1].clip = 0;
  d->cur = i + 1;
  doc_dirty_all(d);
}
void layer_ungroup(Doc *d) {
  int i = d->cur, f, k;
  if (i < 0 || d->l[i].kind != L_GROUP) return;
  d->on_mask = 0;
  f = layer_first(d, i);
  for (k = f; k < i; k++) d->l[k].depth--;
  layer_clear(&d->l[i]);
  memmove(d->l + i, d->l + i + 1, sizeof(Layer) * (size_t)(d->n - i - 1));
  d->n--;
  d->cur = d->n ? CLAMP(i - 1, 0, d->n - 1) : -1;
  doc_dirty_all(d);
}
static Rect range_rect(Doc *d, int lo, int hi) {
  Rect r = { 0, 0, 0, 0 };
  int i;
  for (i = lo; i < hi; i++) if (HAS_PX(&d->l[i])) r = rect_or(r, layer_rect(&d->l[i]));
  return r;
}
static void bake(Doc *d, int lo, int hi, int keep) {            /* items lo..hi-1 become the one pixel layer `keep` */
  Rect r = range_rect(d, lo, hi);
  Img m;
  Layer l = d->l[keep];
  int i, mode = l.mode, clip = l.clip, dep = d->l[hi - 1].depth;
  for (i = lo; i < hi; i++) dep = MIN(dep, d->l[i].depth);
  d->l[keep].mode = d->l[keep].kind == L_GROUP ? BM_PASS : BM_NORMAL;
  d->l[keep].clip = 0;
  m = render_img(d, lo, hi, dep, r);
  img_trim(&m);
  for (i = lo; i < hi; i++) layer_clear(&d->l[i]);
  memmove(d->l + lo + 1, d->l + hi, sizeof(Layer) * (size_t)(d->n - hi));
  d->n -= hi - lo - 1;
  l.px = m;
  l.path = NULL;
  l.smart = NULL;
  l.mask = NO_MASK;
  l.has_mask = 0;
  l.cache = NULL;
  l.kind = L_PIXEL;
  l.op = 1;
  l.mode = mode == BM_PASS ? BM_NORMAL : mode;
  l.clip = clip;
  l.depth = dep;
  l.vis = 1;
  l.lock = 0;
  l.rev = ++d->ids;
  for (i = 0; i < FX_COUNT; i++) l.fx[i].on = 0;
  d->l[lo] = l;
  d->cur = lo;
  d->on_mask = 0;
  doc_dirty_all(d);
}
int layer_merge(Doc *d) {
  int i = d->cur, f;
  if (i < 0) return 0;
  if (d->l[i].kind == L_GROUP) {
    f = layer_first(d, i);
    d->l[i].vis = 1;
    bake(d, f, i + 1, i);
    return 1;
  }
  if (!i || d->l[i - 1].depth != d->l[i].depth || !HAS_PX(&d->l[i - 1]) || !d->l[i - 1].vis || !d->l[i].vis) return 0;
  if (d->l[i].clip && d->l[i - 1].clip) d->l[i].clip = 0;
  bake(d, i - 1, i + 1, i - 1);
  return 1;
}
void doc_flatten(Doc *d) {
  Img m = render_img(d, 0, d->n, 0, (Rect) {
    0, 0, d->w, d->h
  });
  int i;
  Layer *l;
  for (i = 0; i < d->n; i++) layer_clear(&d->l[i]);
  d->n = 0;
  d->cur = -1;
  l = layer_add(d, L_PIXEL, "背景");
  l->px = m;
}
void doc_stamp(Doc *d) {
  Img m = render_img(d, 0, d->n, 0, (Rect) {
    0, 0, d->w, d->h
  });
  Layer *l;
  d->cur = d->n - 1;
  if (d->cur >= 0 && d->l[d->cur].kind == L_GROUP) d->l[d->cur].open = 0;
  l = layer_add(d, L_PIXEL, "表示レイヤーの結合");
  l->px = m;
  img_trim(&l->px);
}
void layer_raster(Doc *d, Layer *l) {
  g_ink = NULL;
  if (l->has_mask && l->mask_on && layer_fx(l)) d->on_mask = 0;
  if (HAS_PX(l) && l->kind != L_PIXEL) {
    to_pixels(l);
    l->rev = ++d->ids;
  }
  if (l->kind == L_PIXEL && layer_fx(l)) {
    int i;
    FxCache *c = fx_get(l);
    Img b = img_new(l->px.x, l->px.y, 0, 0, 4, 0);
    Rect r = layer_rect(l);
    (void)c;
    r = rect_or(r, range_rect(d, (int)(l - d->l), (int)(l - d->l) + 1));
    img_cover(&b, r);
    if (l->fx[FX_SHADOW].on) blend_img(b.d, r, &l->cache->im[0], l->px.x - l->cache->x, l->px.y - l->cache->y, NULL, BM_NORMAL, l->fx[FX_SHADOW].op, 0);
    if (l->fx[FX_GLOW].on) blend_img(b.d, r, &l->cache->im[1], l->px.x - l->cache->x, l->px.y - l->cache->y, NULL, BM_NORMAL, l->fx[FX_GLOW].op, 0);
    if (c->plain) {
      if (l->px.deep) img_deep(&l->px, 0);
      blend_img(b.d, r, &l->px, 0, 0, live_mask(l), BM_NORMAL, 1, 0);
    }
    else blend_img(b.d, r, &l->cache->im[2], l->px.x - l->cache->x, l->px.y - l->cache->y, NULL, BM_NORMAL, 1, 0);
    for (i = 0; i < FX_COUNT; i++) l->fx[i].on = 0;
    img_free(&l->px);
    l->px = b;
    img_trim(&l->px);
    if (l->mask_on) {
      img_free(&l->mask);
      l->has_mask = 0;
      l->mask = NO_MASK;
    }
  }
  layer_touch(d, l);
}
static void set_alpha(const Img *a, uint8_t *p, int v) {
  if (a->deep == 1 && p[3] != v) a->ex[p - a->d + 3] = (uint8_t)v;
  p[3] = (uint8_t)v;
}
/* One pixel as numbers from 0 to 255, with a fraction in 16 bits; and back. */
static inline void px_get(const Img *a, const uint8_t *p, float o[4]) {
  int c;
  const uint8_t *e = a->deep == 1 ? a->ex + (p - a->d) : NULL;
  for (c = 0; c < a->ch; c++) o[c] = e ? (float)(p[c] << 8 | e[c]) / 257 : p[c];
}
static inline void px_put(const Img *a, uint8_t *p, const float v[4]) {
  int c;
  if (a->deep == 1) {
    uint8_t *e = a->ex + (p - a->d);
    for (c = 0; c < 4; c++) {
      int t = (int)(CLAMP(v[c], 0, 255) * 257 + .5f);
      p[c] = (uint8_t)(t >> 8);
      e[c] = (uint8_t)t;
    }
    return;
  }
  if (a->deep == 2) {
    uint8_t t[4], *e = a->ex + (p - a->d);
    for (c = 0; c < 4; c++) t[c] = U8(v[c]);
    p[3] = t[3];
    if (memcmp(p, t, 3)) {
      ink_conv(g_ink, t, e, 1);
      ink_view(g_ink, e, p, 1);
    }
    return;
  }
  for (c = 0; c < a->ch; c++) p[c] = U8(v[c]);
}
/* n pixels of s (its low bytes in sx, or NULL) over those of m at x, y; reckoned at the depth of m. */
static void mix_row(Img *m, int x, int y, int n, const uint8_t *s, const uint8_t *sx, int mode, const uint8_t *cov, int op, int lock) {
  size_t at = ((size_t)(y - m->y) * (size_t)m->w + (size_t)(x - m->x)) * 4, N = (size_t)n * 4;
  uint8_t *p = m->d + at, *e = m->ex + (m->ex ? at : 0);
  if (!m->deep) {
    blend_row(p, s, n, mode, cov, op, lock, x, y);
    return;
  }
  if (cov) {
    int i, k;
    for (i = 0; i < n && !cov[i]; i++) {} for (k = n; k > i && !cov[k - 1]; k--) {} if (i == k) return;
    if (i || k < n) {
      mix_row(m, x + i, y, k - i, s + i * 4, sx ? sx + i * 4 : NULL, mode, cov + i, op, lock);
      return;
    }
  }
  if (m->deep == 1) {
    uint16_t *t = xrealloc(NULL, N * 4);
    join16(p, e, (size_t)n, t);
    join16(s, sx, (size_t)n, t + N);
    blend_row_16(t, t + N, n, mode, cov, op, lock, x, y);
    split16(t, (size_t)n, p, e);
    free(t);
  }
  else {
    uint8_t *t = xrealloc(NULL, N * 5), *o = t + N * 4;
    int k;
    memcpy(o, e, N);
    for (k = 0; k < 2; k++) {
      ink_plate(p, e, n, k, t + N * (size_t)k);
      ink_row(s, NULL, n, k, t + N * (size_t)(k + 2));
      blend_row(t + N * (size_t)k, t + N * (size_t)(k + 2), n, mode, cov, op, lock, x, y);
    }
    for (k = 0; k < n * 4; k += 4) {
      e[k] = t[k];
      e[k + 1] = t[k + 1];
      e[k + 2] = t[k + 2];
      e[k + 3] = t[N + (size_t)k];
      p[k + 3] = t[k + 3];
      if (memcmp(e + k, o + k, 4)) ink_view(g_ink, e + k, p + k, 1);
    }
    free(t);
  }
}
static void shift(Layer *l, int dx, int dy) {
  l->px.x += dx;
  l->px.y += dy;
  l->mask.x += dx;
  l->mask.y += dy;
  l->text.x += (float)dx;
  l->text.y += (float)dy;
  vec_map(l, (float[]) {
    1, 0, (float)dx, 0, 1, (float)dy
  });
}
void layer_move(Doc *d, int i, int dx, int dy) {
  int k;
  for (k = layer_first(d, i); k <= i; k++) {
    Layer *l = &d->l[k];
    layer_damage(d, l);
    shift(l, dx, dy);
    layer_damage(d, l);
  }
}
void layer_mask_add(Doc *d, Layer *l, int hide) {
  int x, y;
  img_free(&l->mask);
  l->mask = img_new(0, 0, d->w, d->h, 1, d->has_sel || hide ? 0 : 255);
  l->has_mask = l->mask_on = 1;
  if (d->has_sel) for (y = 0; y < d->h; y++) for (x = 0; x < d->w; x++) l->mask.d[(size_t)y * (size_t)d->w + (size_t)x] = (uint8_t)(hide ? 255 - sel_at(d, x, y) : sel_at(d, x, y));
  if (d->has_sel && hide) l->mask.def = 255;
  d->on_mask = 1;
  layer_touch(d, l);
  doc_dirty_all(d);
}
void layer_mask_drop(Doc *d, Layer *l, int apply) {
  int x, y;
  if (!l->has_mask) return;
  if (apply && HAS_PX(l)) {
    to_pixels(l);
    for (y = 0; y < l->px.h; y++) for (x = 0; x < l->px.w; x++) {
        uint8_t *p = &l->px.d[((size_t)y * (size_t)l->px.w + (size_t)x) * 4 + 3];
        set_alpha(&l->px, p - 3, (*p * img_at(&l->mask, l->px.x + x, l->px.y + y) + 127) / 255);
      }
  }
  img_free(&l->mask);
  l->mask = NO_MASK;
  l->has_mask = 0;
  d->on_mask = 0;
  layer_touch(d, l);
  doc_dirty_all(d);
}
Img *paint_target(Doc *d, int *mask) {
  Layer *l = doc_cur(d);
  *mask = 0;
  if (!l || !layer_shown(d, d->cur) || l->lock == 2) return NULL;
  if (d->on_mask && l->has_mask) {
    *mask = 1;
    img_cover(&l->mask, (Rect) {
      0, 0, d->w, d->h
    });
    return &l->mask;
  }
  if (l->kind != L_PIXEL) return NULL;
  doc_use(d);
  img_deep(&l->px, d->deep);
  { Rect r = img_rect(&l->px);
    if (layer_fx(l)) layer_damage(d, l);
    img_cover(&l->px, (Rect) {
      0, 0, d->w, d->h
    });
    if (r.x != l->px.x || r.y != l->px.y || r.w != l->px.w || r.h != l->px.h) l->rev = ++d->ids;
  }   /* the cached effects count from the old corner */
  return &l->px;
}
void layer_op(Doc *d, Layer *l, const Adj *a) {
  Img *m = d->on_mask && l->has_mask ? &l->mask : &l->px;
  Rect r, full = { 0, 0, d->w, d->h };
  int g = op_info[a->op].group, x, y, c = m->ch;
  uint8_t *cov, *b16;
  Img t;
  layer_damage(d, l);
  if (g != 'a') img_cover(m, full);
  r = img_rect(m);
  if (d->has_sel) {
    int p = g == 'a' || strchr("dxr", g) ? 0 : (int)(a->p[0] * 3) + 16;
    r = rect_and(r, (Rect) {
      d->selb.x - p, d->selb.y - p, d->selb.w + 2 * p, d->selb.h + 2 * p
    });
  }
  if (EMPTY(r)) return;
  doc_use(d);
  if (c == 4) img_deep(m, d->deep);
  if (c == 4 && !d->has_sel && !l->lock && r.w == m->w && r.h == m->h) {
    img_op(m, a);  /* in place */
    img_trim(m);
    layer_touch(d, l);
    return;
  }
  t = img_new(r.x, r.y, r.w, r.h, 4, 0);
  if (c == 4 && m->deep) {
    t.deep = m->deep;
    t.ex = xrealloc(NULL, BYTES(&t));
  }
#define SRC(X_, Y_) (((size_t)((Y_) + r.y - m->y) * (size_t)m->w + (size_t)((X_) + r.x - m->x)) * (size_t)c)
  for (y = 0; y < r.h; y++) {
    uint8_t *o = t.d + (size_t)y * (size_t)r.w * 4, *s = m->d + SRC(0, y);
    if (t.ex) memcpy(t.ex + (o - t.d), m->ex + SRC(0, y), (size_t)r.w * 4);
    if (c == 4) memcpy(o, s, (size_t)r.w * 4);
    else for (x = 0; x < r.w; x++) {
        o[x * 4] = o[x * 4 + 1] = o[x * 4 + 2] = s[x];
        o[x * 4 + 3] = 255;
      }
  }
  img_op(&t, a);
  cov = xalloc((size_t)r.w);
  b16 = xrealloc(NULL, (size_t)r.w * 16);
  for (y = 0; y < r.h; y++) {
    size_t at = (size_t)y * (size_t)r.w * 4, to = SRC(0, y);
    uint8_t *o = t.d + at, *s = m->d + to;
    for (x = 0; x < r.w; x++) cov[x] = (uint8_t)sel_at(d, x + r.x, y + r.y);
    if (c == 1) {
      for (x = 0; x < r.w; x++) s[x] = (uint8_t)((s[x] * (255 - cov[x]) + o[x * 4] * cov[x] + 127) / 255);
      continue;
    }
    if (!m->deep) {
      put_row(s, o, r.w, cov, l->lock);
      continue;
    }
    if (m->deep == 1) {
      uint16_t *u = (uint16_t *)(void *)b16;
      join16(s, m->ex + to, (size_t)r.w, u);
      join16(o, t.ex + at, (size_t)r.w, u + r.w * 4);
      put_row_16(u, u + r.w * 4, r.w, cov, l->lock);
      split16(u, (size_t)r.w, s, m->ex + to);
      continue;
    }
    ink_plate(s, m->ex + to, r.w, 0, b16);
    ink_plate(s, m->ex + to, r.w, 1, b16 + r.w * 4);
    ink_plate(o, t.ex + at, r.w, 0, b16 + r.w * 8);
    ink_plate(o, t.ex + at, r.w, 1, b16 + r.w * 12);
    put_row(b16, b16 + r.w * 8, r.w, cov, l->lock);
    put_row(b16 + r.w * 4, b16 + r.w * 12, r.w, cov, l->lock);
    ink_join(b16, b16 + r.w * 4, (size_t)r.w, s, m->ex + to);
  }
#undef SRC
  free(cov);
  free(b16);
  img_free(&t);
  if (c == 4) img_trim(m);
  layer_touch(d, l);
}

/* ── selections ────────────────────────────────────────────────────── */
void sel_changed(Doc *d) {
  int x, y, x0 = d->w, y0 = d->h, x1 = -1, y1 = -1;
  d->selrev++;
  d->selb = (Rect) {
    0, 0, d->w, d->h
  };
  if (!d->has_sel) return;
  for (y = 0; y < d->h; y++) {
    const uint8_t *p = d->sel.d + (size_t)y * (size_t)d->w;
    for (x = 0; x < d->w && !p[x]; x++) {} if (x == d->w) continue;
    x0 = MIN(x0, x);
    for (x = d->w - 1; !p[x]; x--) {} x1 = MAX(x1, x);
    if (y < y0) y0 = y;
    y1 = y;
  }
  if (x1 < 0) {
    img_free(&d->sel);
    d->has_sel = 0;
    return;
  }
  d->selb = (Rect) {
    x0, y0, x1 - x0 + 1, y1 - y0 + 1
  };
}
void sel_none(Doc *d) {
  img_free(&d->sel);
  d->has_sel = 0;
  sel_changed(d);
}
void sel_all(Doc *d) {
  sel_none(d);
  d->sel = img_new(0, 0, d->w, d->h, 1, 0);
  memset(d->sel.d, 255, (size_t)d->w * (size_t)d->h);
  d->has_sel = 1;
  sel_changed(d);
}
void sel_invert(Doc *d) {
  size_t i, n = (size_t)d->w * (size_t)d->h;
  if (!d->has_sel) {
    sel_all(d);
    return;
  }
  for (i = 0; i < n; i++) d->sel.d[i] ^= 255;
  d->sel.mod = 1;
  sel_changed(d);
}
void sel_combine(Doc *d, Img *m, int how) {
  int x, y;
  if (!d->has_sel && how == SEL_AND) how = SEL_NEW;
  if (!d->has_sel && how == SEL_SUB) {
    sel_all(d);
  }
  if (!d->has_sel) d->sel = img_new(0, 0, d->w, d->h, 1, 0);
  for (y = 0; y < d->h; y++) {
    uint8_t *p = d->sel.d + (size_t)y * (size_t)d->w;
    for (x = 0; x < d->w; x++) {
      int v = img_at(m, x, y);
      p[x] = (uint8_t)(how == SEL_NEW ? v : how == SEL_ADD ? MAX(p[x], v) : how == SEL_SUB ? MIN(p[x], 255 - v) : MIN(p[x], v));
    }
  }
  img_free(m);
  d->has_sel = 1;
  d->sel.mod = 1;
  sel_changed(d);
}
typedef struct {
  const float *a, *b;
  float top, end;
} Edge;
static int edge_cmp(const void *a, const void *b) {
  float x = ((const Edge *)a)->top, y = ((const Edge *)b)->top;
  return x < y ? -1 : x > y;
}
/* Closed parts of lines, part k ending before point end[k].  8 lines per pixel, exact across. */
static Img fill_lines(const float *xy, const int *end, int parts, Rect clip, int aa, int evenodd) {
  enum { SUB = 8 };
  Img m;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, *acc;
  int i, y, s, k, n = parts ? end[parts - 1] : 0, ne = 0, at = 0, na = 0, from = 0;
  struct {
    float x;
    int w;
  } *c;
  Edge *e, *act;
  for (i = 0; i < n; i++) {
    x0 = fminf(x0, xy[i * 2]);
    x1 = fmaxf(x1, xy[i * 2]);
    y0 = fminf(y0, xy[i * 2 + 1]);
    y1 = fmaxf(y1, xy[i * 2 + 1]);
  }
  {
    Rect r = { 0, 0, 0, 0 };
    if (n > 2) r = rect_and((Rect) {
      (int)floorf(CLAMP(x0, -1e6f, 1e6f)), (int)floorf(CLAMP(y0, -1e6f, 1e6f)), (int)ceilf(CLAMP(x1 - floorf(x0), 0, 2e6f)) + 1, (int)ceilf(CLAMP(y1 - floorf(y0), 0, 2e6f)) + 1
    }, clip);
    m = img_new(r.x, r.y, r.w, r.h, 1, 0);
  }
  if (!m.w || !m.h) return m;
  c = xalloc(sizeof *c * (size_t)n);
  e = xalloc(sizeof *e * (size_t)n);
  act = xalloc(sizeof *act * (size_t)n);
  acc = xalloc(sizeof(float) * (size_t)(m.w + 2));
  for (k = 0; k < parts; from = end[k++]) for (i = from; i < end[k]; i++) {
      const float *p = xy + i * 2, *q = i + 1 < end[k] ? p + 2 : xy + from * 2;
      if (p[1] != q[1]) {
        e[ne].a = p;
        e[ne].b = q;
        e[ne].top = fminf(p[1], q[1]);
        e[ne++].end = fmaxf(p[1], q[1]);
      }
    }
  qsort(e, (size_t)ne, sizeof *e, edge_cmp);
  for (y = 0; y < m.h; y++) {
    memset(acc, 0, sizeof(float) * (size_t)(m.w + 2));
    for (s = 0; s < SUB; s++) {
      float sy = (float)(m.y + y) + ((float)s + .5f) / SUB;
      int nc = 0, wn = 0, j = 0;
      while (at < ne && e[at].top <= sy) act[na++] = e[at++];
      for (i = 0; i < na; i++) if (act[i].end > sy) {
          const float *p = act[i].a, *q = act[i].b;
          float x = p[0] + (sy - p[1]) * (q[0] - p[0]) / (q[1] - p[1]) - (float)m.x;
          act[j++] = act[i];
          for (k = nc++; k && c[k - 1].x > x; k--) c[k] = c[k - 1];
          c[k].x = x;
          c[k].w = p[1] < q[1] ? 1 : -1;
        }
      na = j;
      for (i = 0; i + 1 < nc; i++) if ((wn += c[i].w), evenodd ? !(i & 1) : wn != 0) {     /* add the span as a difference of ramps */
          float a = CLAMP(c[i].x, 0, (float)m.w), b = CLAMP(c[i + 1].x, 0, (float)m.w);
          int ia = (int)a, ib = (int)b;
          if (b <= a) continue;
          acc[ia] += 1 - (a - (float)ia);
          acc[ia + 1] += a - (float)ia;
          acc[ib] -= 1 - (b - (float)ib);
          acc[ib + 1] -= b - (float)ib;
        }
    }
    {
      float v = 0;
      uint8_t *p = m.d + (size_t)y * (size_t)m.w;
      for (i = 0; i < m.w; i++) {
        v += acc[i];
        p[i] = (uint8_t)(aa ? CLAMP(v / SUB, 0, 1) * 255 + .5f : v / SUB >= .5f ? 255 : 0);
      }
    }
  }
  free(c);
  free(e);
  free(act);
  free(acc);
  return m;
}
Img poly_mask(const float *xy, int n, int w, int h, int aa) {
  return fill_lines(xy, &n, n ? 1 : 0, (Rect) {
    0, 0, w, h
  }, aa, 0);
}
Img ellipse_mask(float x0, float y0, float x1, float y1, int w, int h) {
  float p[256 * 2];
  int i;
  for (i = 0; i < 256; i++) {
    float a = (float)i / 256 * 2 * (float)M_PI;
    p[i * 2] = (x0 + x1) / 2 + cosf(a) * (x1 - x0) / 2;
    p[i * 2 + 1] = (y0 + y1) / 2 + sinf(a) * (y1 - y0) / 2;
  }
  return poly_mask(p, 256, w, h, 1);
}
static void feathered(Doc *d, Img *m, int how, float f) {
  if (f > .2f) {
    img_cover(m, (Rect) {
      0, 0, d->w, d->h
    });
    blur_gauss(m->d, m->w, m->h, 1, f);
  }
  sel_combine(d, m, how);
}
void sel_rect(Doc *d, float x0, float y0, float x1, float y1, int ell, int how, float f) {
  Img m;
  if (x0 > x1) {
    float t = x0;
    x0 = x1;
    x1 = t;
  }
  if (y0 > y1) {
    float t = y0;
    y0 = y1;
    y1 = t;
  }
  if (ell) m = ellipse_mask(x0, y0, x1, y1, d->w, d->h);
  else {
    float p[8] = { roundf(x0), roundf(y0), roundf(x1), roundf(y0), roundf(x1), roundf(y1), roundf(x0), roundf(y1) };
    m = poly_mask(p, 4, d->w, d->h, 1);
  }
  feathered(d, &m, how, f);
}
void sel_poly(Doc *d, const float *xy, int n, int how, float f) {
  Img m = poly_mask(xy, n, d->w, d->h, 1);
  feathered(d, &m, how, f);
}
static int alike(const uint8_t *a, const uint8_t *b, int tol) {
  int k;
  if (!a[3] && !b[3]) return 1;
  for (k = 0; k < 4; k++) if (abs(a[k] - b[k]) > tol) return 0;
  return 1;
}
Img flood(const uint8_t *px, int w, int h, int x, int y, int tol, int contig) {
  Img m = img_new(0, 0, w, h, 1, 0);
  uint8_t c[4];
  int *st, n = 0, cap = 4096;
  size_t i, W = (size_t)w;
  if (x < 0 || y < 0 || x >= w || y >= h) return m;
  memcpy(c, px + ((size_t)y * W + (size_t)x) * 4, 4);
  if (!contig) {
    for (i = 0; i < W * (size_t)h; i++) if (alike(px + i * 4, c, tol)) m.d[i] = 255;
    return m;
  }
  st = xalloc(sizeof(int) * 2 * (size_t)cap);
  st[0] = x;
  st[1] = y;
  n = 1;
  while (n) {
    int a, b, k, X = st[--n * 2], Y = st[n * 2 + 1];
    uint8_t *q = m.d + (size_t)Y * W;
    const uint8_t *p = px + (size_t)Y * W * 4;
    if (q[X]) continue;
    for (a = X; a > 0 && !q[a - 1] && alike(p + (a - 1) * 4, c, tol); a--) {}
    for (b = X; b < w - 1 && !q[b + 1] && alike(p + (b + 1) * 4, c, tol); b++) {}
    memset(q + a, 255, (size_t)(b - a + 1));
    for (k = -1; k <= 1; k += 2) if (Y + k >= 0 && Y + k < h) {
        const uint8_t *u = px + (size_t)(Y + k) * W * 4;
        const uint8_t *v = m.d + (size_t)(Y + k) * W;
        int in = 0, t;
        for (t = a; t <= b; t++) {
          int ok = !v[t] && alike(u + t * 4, c, tol);
          if (ok && !in) {
            if (n == cap) {
              cap *= 2;
              st = xrealloc(st, sizeof(int) * 2 * (size_t)cap);
            }
            st[n * 2] = t;
            st[n * 2 + 1] = Y + k;
            n++;
          }
          in = ok;
        }
      }
  }
  free(st);
  return m;
}
static Img look(Doc *d, int merged) {                            /* what tools that read colors see, canvas sized */
  Layer *l = doc_cur(d);
  Img m;
  if (merged || !l || l->kind == L_GROUP || l->kind == L_ADJ) {
    doc_update(d);
    m = img_new(0, 0, d->w, d->h, 4, 0);
    memcpy(m.d, d->comp, (size_t)d->w * (size_t)d->h * 4);
    return m;
  }
  m = img_dup(&l->px);
  img_window(&m, (Rect) {
    0, 0, d->w, d->h
  });
  return m;
}
void sel_wand(Doc *d, int x, int y, int tol, int contig, int merged, int how) {
  Img s = look(d, merged), m = flood(s.d, d->w, d->h, x, y, tol, contig);
  size_t i, W = (size_t)d->w;
  int X, Y;
  uint8_t *t = xrealloc(NULL, W * (size_t)d->h);
  memcpy(t, m.d, W * (size_t)d->h);                            /* soften the steps of the edge a little */
  for (Y = 1; Y < d->h - 1; Y++) for (X = 1; X < d->w - 1; X++) {
      i = (size_t)Y * W + (size_t)X;
      if (!t[i]) {
        int n = !!t[i - 1] + !!t[i + 1] + !!t[i - W] + !!t[i + W];
        if (n >= 2) m.d[i] = 128;
      }
    }
  free(t);
  img_free(&s);
  sel_combine(d, &m, how);
}
void sel_color(Doc *d, uint32_t c, int tol, int how) {
  Img s = look(d, 1), m = img_new(0, 0, d->w, d->h, 1, 0);
  size_t i, n = (size_t)d->w * (size_t)d->h;
  float t = (float)MAX(tol, 1);
  for (i = 0; i < n; i++) {
    const uint8_t *p = s.d + i * 4;
    float a = (float)(p[0] - (int)(c >> 16 & 255)), b = (float)(p[1] - (int)(c >> 8 & 255)), e = (float)(p[2] - (int)(c & 255));
    m.d[i] = (uint8_t)(CLAMP(1.5f - sqrtf((a * a + b * b + e * e) / 3) / t, 0, 1) * (float)p[3]);
  }
  img_free(&s);
  sel_combine(d, &m, how);
}
void sel_alpha(Doc *d, const Layer *l, int mask, int how) {
  Img m;
  int x, y;
  if (mask && !l->has_mask) return;
  if (mask) m = img_dup(&l->mask);
  else {
    m = img_new(l->px.x, l->px.y, l->px.w, l->px.h, 1, 0);
    for (y = 0; y < m.h; y++) for (x = 0; x < m.w; x++) m.d[(size_t)y * (size_t)m.w + (size_t)x] = l->px.d[((size_t)y * (size_t)m.w + (size_t)x) * 4 + 3];
  }
  sel_combine(d, &m, how);
}
void sel_modify(Doc *d, int what, float r) {
  size_t i, n = (size_t)d->w * (size_t)d->h;
  uint8_t *p = d->sel.d;
  if (!d->has_sel || r <= 0) return;
  if (what == SM_FEATHER) blur_gauss(p, d->w, d->h, 1, r);
  else if (what == SM_GROW) grow_mask(p, d->w, d->h, r, 0);
  else if (what == SM_SHRINK) grow_mask(p, d->w, d->h, r, 1);
  else if (what == SM_SMOOTH) {
    blur_gauss(p, d->w, d->h, 1, r);
    for (i = 0; i < n; i++) p[i] = (uint8_t)CLAMP((p[i] - 128) * 6 + 128, 0, 255);
  }
  else {
    Img a = img_dup(&d->sel);
    grow_mask(a.d, d->w, d->h, r / 2, 0);
    grow_mask(p, d->w, d->h, r / 2, 1);
    for (i = 0; i < n; i++) p[i] = (uint8_t)MAX(a.d[i] - p[i], 0);
    img_free(&a);
  }
  d->sel.mod = 1;
  sel_changed(d);
}
void doc_histogram(Doc *d, int h[4][256]) {
  size_t i, n = (size_t)d->w * (size_t)d->h, st = n > 2000000 ? n / 1000000 : 1;
  memset(h, 0, sizeof(int) * 4 * 256);
  doc_update(d);
  for (i = 0; i < n; i += st) {
    const uint8_t *p = d->comp + i * 4;
    if (!p[3] || (d->has_sel && d->sel.d[i] < 128)) continue;
    h[1][p[0]]++;
    h[2][p[1]]++;
    h[3][p[2]]++;
    h[0][(p[0] * 77 + p[1] * 151 + p[2] * 28) >> 8]++;
  }
}

/* ═══ color adjustments, filters, resampling ═══ */

/* label, group, then label / low / high / default / step for every setting */
const OpInfo op_info[OP_COUNT] = {
  [OP_BRIGHT] = {"明るさ・コントラスト", 'a', 2, {{"明るさ", -150, 150, 0, 1}, {"コントラスト", -100, 100, 0, 1}}},
  [OP_LEVELS] = {"レベル補正", 'a', 5, {{"入力 シャドウ", 0, 253, 0, 1}, {"入力 中間調", .1f, 9.99f, 1, .01f}, {"入力 ハイライト", 2, 255, 255, 1}, {"出力 シャドウ", 0, 255, 0, 1}, {"出力 ハイライト", 0, 255, 255, 1}}},
  [OP_CURVES] = {"トーンカーブ", 'a', 0, {{0}}},
  [OP_EXPOSURE] = {"露光量", 'a', 3, {{"露光量", -5, 5, 0, .01f}, {"オフセット", -.5f, .5f, 0, .001f}, {"ガンマ", .1f, 5, 1, .01f}}},
  [OP_VIBRANCE] = {"自然な彩度", 'a', 2, {{"自然な彩度", -100, 100, 0, 1}, {"彩度", -100, 100, 0, 1}}},
  [OP_HUESAT] = {"色相・彩度", 'a', 4, {{"色相", -180, 180, 0, 1}, {"彩度", -100, 100, 0, 1}, {"明度", -100, 100, 0, 1}, {"色彩の統一", 0, 1, 0, 0}}},
  [OP_BALANCE] = {"カラーバランス", 'a', 10, {{"シャドウ C-R", -100, 100, 0, 1}, {"シャドウ M-G", -100, 100, 0, 1}, {"シャドウ Y-B", -100, 100, 0, 1}, {"中間調 C-R", -100, 100, 0, 1}, {"中間調 M-G", -100, 100, 0, 1}, {"中間調 Y-B", -100, 100, 0, 1}, {"ハイライト C-R", -100, 100, 0, 1}, {"ハイライト M-G", -100, 100, 0, 1}, {"ハイライト Y-B", -100, 100, 0, 1}, {"輝度を保持", 0, 1, 1, 0}}},
  [OP_BW] = {"白黒", 'a', 6, {{"レッド系", -200, 300, 40, 1}, {"イエロー系", -200, 300, 60, 1}, {"グリーン系", -200, 300, 40, 1}, {"シアン系", -200, 300, 60, 1}, {"ブルー系", -200, 300, 20, 1}, {"マゼンタ系", -200, 300, 80, 1}}},
  [OP_PHOTO] = {"レンズフィルター", 'a', 2, {{"適用量", 1, 100, 25, 1}, {"輝度を保持", 0, 1, 1, 0}}},
  [OP_MIXER] = {"チャンネルミキサー", 'a', 12, {{"赤 ← 赤", -200, 200, 100, 1}, {"赤 ← 緑", -200, 200, 0, 1}, {"赤 ← 青", -200, 200, 0, 1}, {"赤 平行調整", -200, 200, 0, 1}, {"緑 ← 赤", -200, 200, 0, 1}, {"緑 ← 緑", -200, 200, 100, 1}, {"緑 ← 青", -200, 200, 0, 1}, {"緑 平行調整", -200, 200, 0, 1}, {"青 ← 赤", -200, 200, 0, 1}, {"青 ← 緑", -200, 200, 0, 1}, {"青 ← 青", -200, 200, 100, 1}, {"青 平行調整", -200, 200, 0, 1}}},
  [OP_TEMP] = {"色温度・色かぶり", 'a', 2, {{"色温度", -100, 100, 0, 1}, {"色かぶり", -100, 100, 0, 1}}},
  [OP_INVERT] = {"階調の反転", 'a', 0, {{0}}},
  [OP_POSTERIZE] = {"ポスタリゼーション", 'a', 1, {{"階調数", 2, 64, 4, 1}}},
  [OP_THRESHOLD] = {"2 階調化", 'a', 1, {{"しきい値", 1, 255, 128, 1}}},
  [OP_GRADMAP] = {"グラデーションマップ", 'a', 1, {{"逆方向", 0, 1, 0, 0}}},
  [OP_SHADOWS] = {"シャドウ・ハイライト", 'a', 3, {{"シャドウを明るく", 0, 100, 35, 1}, {"ハイライトを暗く", 0, 100, 0, 1}, {"半径", 1, 200, 30, 1}}},
  [OP_GAUSS] = {"ぼかし (ガウス)", 'b', 1, {{"半径", .1f, 250, 4, .1f}}},
  [OP_BOX] = {"ぼかし (ボックス)", 'b', 1, {{"半径", 1, 250, 6, 1}}},
  [OP_MOTION] = {"ぼかし (移動)", 'b', 2, {{"距離", 1, 400, 30, 1}, {"角度", -180, 180, 0, 1}}},
  [OP_ZOOMBLUR] = {"ぼかし (ズーム)", 'b', 3, {{"量", 1, 100, 20, 1}, {"中心 X %", 0, 100, 50, 1}, {"中心 Y %", 0, 100, 50, 1}}},
  [OP_SPINBLUR] = {"ぼかし (回転)", 'b', 3, {{"角度", 1, 90, 10, 1}, {"中心 X %", 0, 100, 50, 1}, {"中心 Y %", 0, 100, 50, 1}}},
  [OP_SURFACE] = {"ぼかし (表面)", 'b', 2, {{"半径", 1, 40, 6, 1}, {"しきい値", 2, 255, 30, 1}}},
  [OP_MEDIAN] = {"中間値 (ノイズ除去)", 'n', 1, {{"半径", 1, 30, 2, 1}}},
  [OP_SHARPEN] = {"シャープ", 's', 1, {{"量", 1, 200, 50, 1}}},
  [OP_UNSHARP] = {"アンシャープマスク", 's', 3, {{"半径", .1f, 100, 2, .1f}, {"量 %", 1, 500, 100, 1}, {"しきい値", 0, 100, 0, 1}}},
  [OP_HIGHPASS] = {"ハイパス", 's', 1, {{"半径", .1f, 250, 10, .1f}}},
  [OP_NOISE] = {"ノイズを加える", 'n', 3, {{"量 %", .1f, 200, 12, .1f}, {"グレースケールノイズ", 0, 1, 0, 0}, {"パターン", 1, 99, 1, 1}}},
  [OP_CLARITY] = {"明瞭度", 's', 2, {{"半径", 5, 150, 40, 1}, {"量", -100, 100, 40, 1}}},
  [OP_EMBOSS] = {"エンボス", 'y', 3, {{"高さ", 1, 30, 3, 1}, {"角度", -180, 180, 135, 1}, {"量 %", 1, 500, 100, 1}}},
  [OP_EDGES] = {"輪郭検出", 'y', 1, {{"反転", 0, 1, 0, 0}}},
  [OP_OIL] = {"油彩", 'y', 2, {{"筆の大きさ", 1, 12, 4, 1}, {"細かさ", 4, 40, 16, 1}}},
  [OP_MOSAIC] = {"モザイク", 'x', 1, {{"セルの大きさ", 2, 200, 12, 1}}},
  [OP_CRYSTAL] = {"水晶", 'x', 1, {{"セルの大きさ", 3, 200, 16, 1}}},
  [OP_HALFTONE] = {"カラーハーフトーン", 'x', 2, {{"網点の大きさ", 3, 60, 8, 1}, {"白黒", 0, 1, 0, 0}}},
  [OP_TWIRL] = {"渦巻き", 'd', 1, {{"角度", -999, 999, 120, 1}}},
  [OP_PINCH] = {"つまむ・膨張", 'd', 1, {{"量", -100, 100, 50, 1}}},
  [OP_RIPPLE] = {"波紋", 'd', 3, {{"振幅", 1, 100, 8, 1}, {"波長", 4, 400, 60, 1}, {"同心円", 0, 1, 0, 0}}},
  [OP_POLAR] = {"極座標", 'd', 1, {{"極座標を直交座標に", 0, 1, 0, 0}}},
  [OP_MAXIMUM] = {"明るさの最大値", 'o', 1, {{"半径", 1, 100, 2, 1}}},
  [OP_MINIMUM] = {"明るさの最小値", 'o', 1, {{"半径", 1, 100, 2, 1}}},
  [OP_CLOUDS] = {"雲模様", 'r', 2, {{"大きさ", 8, 1000, 200, 1}, {"パターン", 1, 99, 1, 1}}},
  [OP_VIGNETTE] = {"周辺光量", 'r', 3, {{"量", -100, 100, -50, 1}, {"中心点", 0, 100, 50, 1}, {"ぼかし", 1, 100, 60, 1}}},
  [OP_OFFSET] = {"スクロール", 'o', 2, {{"水平 %", -100, 100, 50, 1}, {"垂直 %", -100, 100, 50, 1}}},
};
void adj_init(Adj *a, int op) {
  int i, k;
  memset(a, 0, sizeof *a);
  a->op = op;
  for (i = 0; i < op_info[op].n; i++) a->p[i] = op_info[op].p[i].def;
  if (op == OP_LEVELS) for (k = 1; k < 4; k++) memcpy(a->p + k * 5, a->p, sizeof(float) * 5);
  for (k = 0; k < 4; k++) {
    a->cv[k].n = 2;
    a->cv[k].x[1] = a->cv[k].y[1] = 255;
  }
  a->c0 = op == OP_PHOTO ? 0xEC8A00 : 0x000000;
  a->c1 = 0xFFFFFF;
}
int adj_can_layer(int op) {
  return op < OP_ADJ_COUNT && op != OP_SHADOWS;
}

/* ── color spaces, everything 0..1 ─────────────────────────────────── */
static float hue_of(const float c[3], float x, float d) {
  float h;
  if (d <= 0) return 0;
  h = x == c[0] ? (c[1] - c[2]) / d : x == c[1] ? 2 + (c[2] - c[0]) / d : 4 + (c[0] - c[1]) / d;
  h /= 6;
  return h < 0 ? h + 1 : h;
}
void rgb_hsl(const float c[3], float o[3]) {
  float x = fmaxf(c[0], fmaxf(c[1], c[2])), n = fminf(c[0], fminf(c[1], c[2])), d = x - n, l = (x + n) / 2, h = hue_of(c, x, d);
  o[0] = h;
  o[1] = d <= 0 ? 0 : d / (1 - fabsf(2 * l - 1));
  o[2] = l;
}
static float hue1(float h) {
  h -= floorf(h);
  return h < 1 / 6.f ? h * 6 : h < .5f ? 1 : h < 2 / 3.f ? (2 / 3.f - h) * 6 : 0;
}
void hsl_rgb(const float c[3], float o[3]) {
  float h = c[0], s = c[1], l = c[2], q = s * (1 - fabsf(2 * l - 1)), m = l - q / 2;
  o[0] = m + q * hue1(h + 1 / 3.f);
  o[1] = m + q * hue1(h);
  o[2] = m + q * hue1(h - 1 / 3.f);
}
void rgb_hsv(const float c[3], float o[3]) {
  float x = fmaxf(c[0], fmaxf(c[1], c[2])), n = fminf(c[0], fminf(c[1], c[2])), d = x - n, h = hue_of(c, x, d);
  o[0] = h;
  o[1] = x > 0 ? d / x : 0;
  o[2] = x;
}
void hsv_rgb(const float c[3], float o[3]) {
  float h = c[0], q = c[1] * c[2], m = c[2] - q;
  o[0] = m + q * hue1(h + 1 / 3.f);
  o[1] = m + q * hue1(h);
  o[2] = m + q * hue1(h - 1 / 3.f);
}
static float lum8(const float c[3]) {
  return .3f * c[0] + .59f * c[1] + .11f * c[2];
}
static void keep_lum(float c[3], float l) {
  float d = l - lum8(c), n, x;
  int i;
  for (i = 0; i < 3; i++) c[i] += d;
  n = fminf(c[0], fminf(c[1], c[2]));
  x = fmaxf(c[0], fmaxf(c[1], c[2]));
  if (n < 0) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * l / fmaxf(l - n, 1e-6f);
  if (x > 1) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * (1 - l) / fmaxf(x - l, 1e-6f);
}

/* ── adjustments ───────────────────────────────────────────────────── */
static void spline(const Curve *c, double y2[16]) {              /* natural cubic spline through the points */
  double u[16] = { 0 };
  int i, n = c->n;
  memset(y2, 0, sizeof(double) * 16);
  for (i = 1; i < n - 1; i++) {
    double a = c->x[i] - c->x[i - 1], b = c->x[i + 1] - c->x[i], s = a / (a + b), p = s * y2[i - 1] + 2;
    y2[i] = (s - 1) / p;
    u[i] = (c->y[i + 1] - c->y[i]) / b - (c->y[i] - c->y[i - 1]) / a;
    u[i] = (6 * u[i] / (a + b) - s * u[i - 1]) / p;
  }
  if (n > 0) y2[n - 1] = 0;
  for (i = n - 2; i >= 0; i--) y2[i] = y2[i] * y2[i + 1] + u[i];
}
static double spline_at(const Curve *c, const double y2[16], double x) {       /* x and the result 0 .. 255 */
  int n = c->n, k;
  double h, a, b, v;
  if (n < 1) return x;
  if (x <= c->x[0]) return c->y[0];
  if (x >= c->x[n - 1]) return c->y[n - 1];
  for (k = 0; k < n - 2 && x > c->x[k + 1]; k++) {}
  h = c->x[k + 1] - c->x[k];
  a = (c->x[k + 1] - x) / h;
  b = 1 - a;
  v = a * c->y[k] + b * c->y[k + 1] + ((a * a * a - a) * y2[k] + (b * b * b - b) * y2[k + 1]) * h * h / 6;
  return CLAMP(v, 0, 255);
}
void curve_eval(const Curve *c, uint8_t o[256]) {
  double y2[16];
  int i;
  spline(c, y2);
  for (i = 0; i < 256; i++) o[i] = U8((float)spline_at(c, y2, i));
}
static float level(const float *p, float v) {
  v = CLAMP((v * 255 - p[0]) / fmaxf(p[2] - p[0], 1), 0, 1);
  v = powf(v, 1 / fmaxf(p[1], .01f));
  return CLAMP((p[3] + v * (p[4] - p[3])) / 255, 0, 1);
}
static float adj_at(const Adj *a, double y2[4][16], int ch, float v) {         /* what becomes of v in channel 1 .. 3 (0: only what all share) */
  const float *p = a->p;
  switch (a->op) {
  case OP_BRIGHT:
    return (powf(v, powf(2, -p[0] / 100)) - .5f) * (p[1] >= 0 ? 1 + p[1] / 100 * 2 : 1 + p[1] / 100) + .5f;
  case OP_LEVELS:
    if (ch) v = level(p + ch * 5, v);
    return level(p, v);
  case OP_CURVES:
    if (ch) v = (float)spline_at(&a->cv[ch], y2[ch], v * 255) / 255;
    return (float)spline_at(&a->cv[0], y2[0], v * 255) / 255;
  case OP_EXPOSURE:
    v = powf(v, 2.2f) * powf(2, p[0]) + p[1];
    return powf(powf(fmaxf(v, 0), 1 / fmaxf(p[2], .01f)), 1 / 2.2f);
  case OP_INVERT:
    return 1 - v;
  case OP_POSTERIZE: {
    int n = CLAMP((int)p[0], 2, 255);
    return (float)((int)(MIN((int)(v * 255 * (float)n / 256 + 1e-4f), n - 1) * 255 / (n - 1))) / 255;
  }
  }
  return v;
}
static void adj_px(const Adj *a, float c[3]) {
  const float *p = a->p;
  float h[3], l;
  int i;
  switch (a->op) {
  case OP_VIBRANCE: {
    float x = fmaxf(c[0], fmaxf(c[1], c[2])), m = fminf(c[0], fminf(c[1], c[2])), s = x - m, k = (1 + p[1] / 100) * (1 + p[0] / 100 * (p[0] > 0 ? 1 - s : 1) * (c[0] >= c[1] && c[1] >= c[2] && p[0] > 0 ? .6f : 1));
    l = lum8(c);
    for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * k;
    break;
  }
  case OP_HUESAT:
    rgb_hsl(c, h);
    if (p[3]) {
      h[0] = p[0] / 360;
      h[1] = CLAMP(.25f + p[1] / 100 * .75f, 0, 1);
    }
    else {
      h[0] += p[0] / 360;
      h[1] = CLAMP(p[1] > 0 ? h[1] * (1 + p[1] / 100 * 2) : h[1] * (1 + p[1] / 100), 0, 1);
    }
    hsl_rgb(h, c);
    l = p[2] / 100;
    for (i = 0; i < 3; i++) c[i] = l > 0 ? c[i] + (1 - c[i]) * l : c[i] * (1 + l);
    break;
  case OP_BALANCE: {
    float s, m, g;
    l = lum8(c);
    s = CLAMP((l - .333f) / -.25f + .5f, 0, 1) * .7f;
    g = CLAMP((l + .333f - 1) / .25f + .5f, 0, 1) * .7f;
    m = CLAMP((l - .333f) / .25f + .5f, 0, 1) * CLAMP((l + .333f - 1) / -.25f + .5f, 0, 1) * .7f;
    for (i = 0; i < 3; i++) c[i] = CLAMP(c[i] + (p[i] * s + p[3 + i] * m + p[6 + i] * g) / 100, 0, 1);
    if (p[9]) keep_lum(c, l);
    break;
  }
  case OP_BW: {
    float x = fmaxf(c[0], fmaxf(c[1], c[2])), m = fminf(c[0], fminf(c[1], c[2])), y = c[0] + c[1] + c[2] - x - m;
    int hi = x == c[0] ? 0 : x == c[1] ? 2 : 4, lo = m == c[0] ? 0 : m == c[1] ? 2 : 4, se = lo == 0 ? 3 : lo == 2 ? 5 : 1;
    if (x == m) hi = 0;
    c[0] = c[1] = c[2] = m + (y - m) * p[se] / 100 + (x - y) * p[hi] / 100;
    break;
  }
  case OP_PHOTO:
    l = lum8(c);
    for (i = 0; i < 3; i++) c[i] *= 1 - p[0] / 100 * (1 - (float)(a->c0 >> (16 - 8 * i) & 255) / 255);
    if (p[1]) keep_lum(c, l);
    break;
  case OP_MIXER:
    for (i = 0; i < 3; i++) h[i] = (c[0] * p[i * 4] + c[1] * p[i * 4 + 1] + c[2] * p[i * 4 + 2] + p[i * 4 + 3]) / 100;
    memcpy(c, h, sizeof h);
    break;
  case OP_TEMP:
    l = lum8(c);
    c[0] *= 1 + p[0] / 100 * .35f + p[1] / 100 * .12f;
    c[1] *= 1 - p[1] / 100 * .25f;
    c[2] *= 1 - p[0] / 100 * .35f + p[1] / 100 * .12f;
    keep_lum(c, l);
    break;
  }
}
static int adj_in_ink(int op) {
  return op == OP_BRIGHT || op == OP_LEVELS || op == OP_CURVES;  /* the others are counted in RGB */
}

/* ── what blurs, filters and resampling share ──────────────────────── */
static unsigned rnd(unsigned *s) {
  *s ^= *s << 13;
  *s ^= *s >> 17;
  *s ^= *s << 5;
  return *s;
}
static float frnd(unsigned *s) {
  return (float)(rnd(s) >> 8) / 16777216.f;
}
static unsigned hash3(int x, int y, int z) {
  unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)z * 2246822519u;
  h = (h ^ h >> 13) * 1274126177u;
  return h ^ h >> 16;
}
static float vnoise(float x, float y, int seed) {
  int X = (int)floorf(x), Y = (int)floorf(y);
  float fx = x - (float)X, fy = y - (float)Y;
  fx = fx * fx * (3 - 2 * fx);
  fy = fy * fy * (3 - 2 * fy);
#define V(i, j) ((float)(hash3(X + (i), Y + (j), seed) & 0xFFFF) / 65535)
  return (V(0, 0) * (1 - fx) + V(1, 0) * fx) * (1 - fy) + (V(0, 1) * (1 - fx) + V(1, 1) * fx) * fy;
#undef V
}
static float dot(float x, float y, float ang, float sz, float v) {         /* coverage of a halftone dot for ink v */
  float c = cosf(ang), s = sinf(ang), u = (x * c + y * s) / sz, w = (-x * s + y * c) / sz, d, r = sqrtf(v / PIf) * 1.12f;
  u -= floorf(u) + .5f;
  w -= floorf(w) + .5f;
  d = sqrtf(u * u + w * w);
  return CLAMP((r - d) * sz + .5f, 0, 1);
}
static float cubic(float x) {
  x = fabsf(x);
  return x < 1 ? (1.5f * x - 2.5f) * x * x + 1 : x < 2 ? ((-.5f * x + 2.5f) * x - 4) * x + 2 : 0;
}
typedef struct {
  int m;
  float *w;
  int *at;
} Weights;            /* m weights for every new sample, the first one for sample `at` */
static Weights weights(int n, int N, int mode) {
  float r = (float)n / (float)N, f = fmaxf(r, 1), sup = (mode == 2 ? 2 : 1) * f;
  int i, k;
  Weights o;
  o.m = (int)ceilf(sup * 2) + 1;
  o.w = xalloc(sizeof(float) * (size_t)N * (size_t)o.m);
  o.at = xalloc(sizeof(int) * (size_t)N);
  for (i = 0; i < N; i++) {
    float x = ((float)i + .5f) * r - .5f, t = 0, *w = o.w + (size_t)i * (size_t)o.m;
    int a = o.at[i] = (int)floorf(x - sup) + 1;
    for (k = 0; k < o.m; k++) {
      float u = ((float)(a + k) - x) / f;
      t += w[k] = mode == 2 ? cubic(u) : fmaxf(1 - fabsf(u), 0);
    }
    for (k = 0; k < o.m; k++) w[k] /= t;
  }
  return o;
}
#define OP_GREY_ OP_COUNT                                         /* inside of op_run: brightness into one channel */

/* The parts above that depend on the size of a sample stand at the end of this file, which includes itself for them. */
#define SMP uint8_t
#define SM 255
#define WIDE uint32_t
#define F(n) n
#define SMP_PART 1
#include "photo.c"
#undef SMP
#undef SM
#undef WIDE
#undef F
#define SMP uint16_t
#define SM 65535
#define WIDE uint64_t
#define F(n) n##_16
#include "photo.c"
#undef SMP
#undef SM
#undef WIDE
#undef F
#undef SMP_PART
void img_blur(Img *m, float s) {
  blur_gauss(m->d, m->w, m->h, m->ch, s);
}
static void ink_adjust(const AdjRun *r, uint8_t *cmy, uint8_t *kk, uint8_t *t, int n) {      /* an adjustment that is counted in RGB, on a row of plates */
  uint8_t e[128 * 4], o[128 * 4], v[128 * 4];
  int i, k, m;
  (void)t;
  for (i = 0; i < n; i += m, cmy += m * 4, kk += m * 4) {
    m = MIN(n - i, 128);
    for (k = 0; k < m * 4; k += 4) {
      e[k] = cmy[k];
      e[k + 1] = cmy[k + 1];
      e[k + 2] = cmy[k + 2];
      e[k + 3] = kk[k];
      o[k + 3] = 255;
    }
    ink_view(g_ink, e, o, (size_t)m);
    memcpy(v, o, sizeof v);
    adj_run(r, v, (size_t)m);
    ink_conv(g_ink, v, e, (size_t)m);
    for (k = 0; k < m * 4; k += 4) if (memcmp(v + k, o + k, 3)) {
        cmy[k] = e[k];
        cmy[k + 1] = e[k + 1];
        cmy[k + 2] = e[k + 2];
        kk[k] = kk[k + 1] = kk[k + 2] = e[k + 3];
      }
  }
}
/* An operation on a whole picture of any depth. */
static void img_op(Img *a, const Adj *j) {
  if (a->deep == 1) {
    uint16_t *p = img_join(a);
    op_run_16(j, p, a->w, a->h);
    img_split(a, p);
  }
  else if (a->deep == 2 && (op_info[j->op].group != 'a' || adj_in_ink(j->op))) {
    uint8_t *p[2];
    Adj k = *j;
    if (j->op == OP_CLOUDS) {
      op_run(j, a->d, a->w, a->h);
      a->deep = 0;
      free(a->ex);
      a->ex = NULL;
      img_deep(a, 2);
      return;
    }
    if (j->op == OP_LEVELS) memcpy(k.p + 5, (float[15]) {
      0, 1, 255, 0, 255, 0, 1, 255, 0, 255, 0, 1, 255, 0, 255
    }, sizeof(float) * 15);
    if (j->op == OP_CURVES) for (int i = 1; i < 4; i++) {
        k.cv[i].n = 2;
        k.cv[i].x[0] = k.cv[i].y[0] = 0;
        k.cv[i].x[1] = k.cv[i].y[1] = 255;
      }
    img_plates(a, p);
    op_run(j, p[0], a->w, a->h);
    op_run(&k, p[1], a->w, a->h);
    img_unplate(a, p);
  } else if (a->deep == 2) {                                   /* only what changed gets new inks */
    uint8_t *o = bytes_dup(a->d, BYTES(a));
    size_t i, n = (size_t)a->w * (size_t)a->h;
    op_run(j, a->d, a->w, a->h);
    for (i = 0; i < n; i++) if (memcmp(o + i * 4, a->d + i * 4, 3)) {
        ink_conv(g_ink, a->d + i * 4, a->ex + i * 4, 1);
        ink_view(g_ink, a->ex + i * 4, a->d + i * 4, 1);
      }
    free(o);
  } else op_run(j, a->d, a->w, a->h);
}
static Img img_size(const Img *a, int w, int h, int mode) {      /* resampled, any depth */
  Img b = *a;
  b.t = NULL;
  b.mod = 1;
  b.w = w;
  b.h = h;
  b.d = b.ex = NULL;
  if (a->deep == 1) {
    uint16_t *p = img_join(a), *o = resample_16(p, a->w, a->h, 4, w, h, mode);
    free(p);
    img_split(&b, o);
  }
  else if (a->deep == 2) {
    uint8_t *p[2], *o[2];
    int i;
    img_plates(a, p);
    for (i = 0; i < 2; i++) {
      o[i] = resample(p[i], a->w, a->h, 4, w, h, mode);
      free(p[i]);
    }
    img_unplate(&b, o);
  }
  else b.d = resample(a->d, a->w, a->h, a->ch, w, h, mode);
  return b;
}

/* ═══ strokes, repairs, fills, shapes, free transform, whole-document geometry ═══ */
#define PX(m, X, Y) ((m)->d + ((size_t)((Y) - (m)->y) * (size_t)(m)->w + (size_t)((X) - (m)->x)) * (size_t)(m)->ch)
static Rect canvas(const Doc *d) {
  return (Rect) {
    0, 0, d->w, d->h
  };
}
static float rf(unsigned *s) {
  *s ^= *s << 13;
  *s ^= *s >> 17;
  *s ^= *s << 5;
  return (float)(*s >> 8) / 16777216.f;
}
static void col(uint8_t *p, uint32_t c) {
  p[0] = (uint8_t)(c >> 16);
  p[1] = (uint8_t)(c >> 8);
  p[2] = (uint8_t)c;
  p[3] = 255;
}
static int grey_of(uint32_t c) {
  return (int)((c >> 16 & 255) * 77 + (c >> 8 & 255) * 151 + (c & 255) * 28) >> 8;
}
static void changed(Doc *d, Rect r) {                            /* the painted part of the current layer */
  Layer *l = doc_cur(d);
  int mod = d->on_mask && l->has_mask;
  l->rev = ++d->ids;
  if (mod) l->mask.mod = 1;
  else l->px.mod = 1;
  if (layer_fx(l) || l->kind == L_GROUP || l->kind == L_ADJ) {
    if (HAS_PX(l)) layer_damage(d, l);
    else doc_dirty(d, r);
  }
  else doc_dirty(d, r);
}

/* ── strokes ───────────────────────────────────────────────────────── */
static Rect dab(Doc *d, Stroke *s, float x, float y, float p) {         /* one print of the brush into s->cov */
  const Brush *b = &s->b;
  float r = b->size / 2 * (b->pressure ? CLAMP(p, .02f, 1) : 1), h = CLAMP(b->hard / 100, 0, 1), rd = CLAMP(b->round / 100, .05f, 1), c = cosf(b->angle * PIf / 180), e = -sinf(b->angle * PIf / 180), wd, flow = CLAMP(b->flow / 100, .01f, 1);
  Rect q;
  int i, j;
  if (b->jitter > 0) r *= 1 - b->jitter / 100 * rf(&s->seed);
  if (b->scatter > 0) {
    float a = rf(&s->seed) * 2 * PIf, k = rf(&s->seed) * b->scatter / 100 * b->size;
    x += cosf(a) * k;
    y += sinf(a) * k;
  }
  if (s->tool == PT_PENCIL) {
    if (r < 1) {
      x = floorf(x) + .5f;
      y = floorf(y) + .5f;
      r = .5f;
    }
  }
  r = fmaxf(r, .5f);
  wd = fmaxf(r * (1 - h), 1);
  q = rect_and((Rect) {
    (int)floorf(x - r - 1), (int)floorf(y - r - 1), (int)ceilf(2 * r) + 3, (int)ceilf(2 * r) + 3
  }, canvas(d));
  if (b->mode == BM_DISSOLVE && s->tool == PT_BRUSH) wd = fmaxf(wd, 1);
  for (j = q.y; j < q.y + q.h; j++) {
    uint8_t *m = PX(&s->cov, q.x, j);
    for (i = 0; i < q.w; i++) {
      float dx = (float)(q.x + i) + .5f - x, dy = (float)j + .5f - y, u = dx * c + dy * e, v = (-dx * e + dy * c) / rd, t = sqrtf(u * u + v * v), a;
      if (s->tool == PT_PENCIL) a = t <= r ? 1 : 0;
      else if (wd <= 1) a = CLAMP(r + .5f - t, 0, 1);
      else {
        a = CLAMP((r - t) / wd, 0, 1);
        a = a * a * (3 - 2 * a);
      }
      if (a > 0) {
        float k = (float)m[i] + (255 - (float)m[i]) * a * flow;
        m[i] = (uint8_t)MIN((int)ceilf(k - .01f), 255);
      }
    }
  }
  s->box = rect_or(s->box, q);
  return q;
}
static void rub(Doc *d, Stroke *s, Rect q) {                    /* blur, sharpen, smudge: the pixels themselves, one print at a time */
  Img *m;
  int mask, x, y, c, ch, i;
  float op = s->b.op / 100, *t;
  Layer *l = doc_cur(d);
  if (!(m = paint_target(d, &mask)) || EMPTY(q)) return;
  ch = m->ch;
  if (s->tool == PT_SMUDGE) {                                  /* carry colors along: s->carry holds the last print */
    int n = (int)ceilf(s->b.size) + 4, first = !s->carry, ox = (int)floorf(s->x) - n / 2, oy = (int)floorf(s->y) - n / 2;
    float k = CLAMP(op, 0, .98f);
    if (first) {
      s->carry = xalloc(sizeof(float) * (size_t)n * (size_t)n * 4);
      s->np = n;
    }
    for (y = 0; y < q.h; y++) for (x = 0; x < q.w; x++) {
        int X = q.x + x, Y = q.y + y, a = X - ox, b = Y - oy;
        uint8_t *at = PX(m, X, Y);
        float p[4], *o, v;
        if (a < 0 || b < 0 || a >= s->np || b >= s->np) continue;
        o = s->carry + ((size_t)b * (size_t)s->np + (size_t)a) * 4;
        v = (float)img_at(&s->cov, X, Y) / 255 * k * (float)sel_at(d, X, Y) / 255;
        px_get(m, at, p);
        if (first) {
          memcpy(o, p, sizeof(float) * (size_t)ch);
          continue;
        }
        if (ch == 4) {
          float al = p[3] * (1 - v), be = o[3] * v, w2 = al + be;
          if (w2 > 0) for (c = 0; c < 3; c++) p[c] = (p[c] * al + o[c] * be) / w2;
          if (!l->lock) p[3] = w2;
        }
        else p[0] = p[0] * (1 - v) + o[0] * v;
        if (v > 0) px_put(m, at, p);
        for (c = 0; c < ch; c++) o[c] = o[c] * k + p[c] * (1 - k);
      }
  } else {
    t = xrealloc(NULL, sizeof(float) * (size_t)(q.w + 2) * (size_t)(q.h + 2) * (size_t)ch);
#define T(X, Y) (t + ((size_t)((Y) + 1) * (size_t)(q.w + 2) + (size_t)((X) + 1)) * (size_t)ch)
    for (y = -1; y <= q.h; y++) for (x = -1; x <= q.w; x++) px_get(m, PX(m, CLAMP(q.x + x, 0, d->w - 1), CLAMP(q.y + y, 0, d->h - 1)), T(x, y));
    for (y = 0; y < q.h; y++) for (x = 0; x < q.w; x++) {
        float v = (float)img_at(&s->cov, q.x + x, q.y + y) / 255 * op * (float)sel_at(d, q.x + x, q.y + y) / 255, a[4] = { 0 }, w = 0, p[4];
        int dx, dy;
        if (v <= 0) continue;
        memcpy(p, T(x, y), sizeof(float) * (size_t)ch);
        for (dy = -1; dy <= 1; dy++) for (dx = -1; dx <= 1; dx++) {
            const float *o = T(x + dx, y + dy);
            float g = (float)((2 - abs(dx)) * (2 - abs(dy))) * (ch == 4 ? o[3] / 255 : 1);
            w += g;
            for (c = 0; c < ch; c++) a[c] += o[c] * g;
          }
        if (w <= 0) continue;
        for (c = 0; c < MIN(ch, 3); c++) {
          float b = a[c] / w;
          p[c] = s->tool == PT_BLUR ? p[c] + (b - p[c]) * v : p[c] + (p[c] - b) * v;
        }
        if (ch == 4 && s->tool == PT_BLUR && !l->lock) {
          float sa = 0;
          for (dy = -1; dy <= 1; dy++) for (dx = -1; dx <= 1; dx++) sa += T(x + dx, y + dy)[3] * (float)((2 - abs(dx)) * (2 - abs(dy))) / 16;
          p[3] += (sa - p[3]) * v;
        }
        px_put(m, PX(m, q.x + x, q.y + y), p);
      }
#undef T
    free(t);
  }
  for (i = q.y; i < q.y + q.h; i++) memset(PX(&s->cov, q.x, i), 0, (size_t)q.w);
  changed(d, q);
}
/* s->orig gets a square of the picture just before something is painted there; the rest of it takes no memory. */
static void keep_orig(Stroke *s, const Img *m, Rect r) {         /* orig is as large as the canvas, the picture at least so */
  Img *o = &s->orig;
  int i, j, y, nx = (o->w + TS - 1) / TS;
  size_t c = (size_t)m->ch;
  r = rect_and(r, img_rect(o));
  if (EMPTY(r)) return;
  for (j = r.y / TS; j <= (r.y + r.h - 1) / TS; j++) for (i = r.x / TS; i <= (r.x + r.w - 1) / TS; i++) if (!s->kept[j * nx + i]) {
        s->kept[j * nx + i] = 1;
        for (y = j * TS; y < MIN((j + 1) * TS, o->h); y++) {
          uint8_t *a = PX(o, i * TS, y);
          const uint8_t *b = PX(m, i * TS, y);
          size_t n = (size_t)MIN(TS, o->w - i * TS) * c;
          memcpy(a, b, n);
          if (m->ex) memcpy(o->ex + (a - o->d), m->ex + (b - m->d), n);
        }
      }
}
static void lay(Doc *d, Stroke *s, Rect q) {                    /* original + coverage -> the pixels of q */
  int mask, x, y, c, op = (int)(CLAMP(s->b.op / 100, 0, 1) * 255 + .5f), tool = s->tool;
  Img *m = paint_target(d, &mask);
  Layer *l = doc_cur(d);
  uint8_t *src, *low, *cov;
  if (!m || EMPTY(q)) return;
  src = xalloc((size_t)q.w * 8);
  low = NULL;
  cov = xalloc((size_t)q.w);
  keep_orig(s, m, q);
  if ((tool == PT_CLONE || tool == PT_HEAL) && !s->pick) keep_orig(s, m, (Rect) {
    q.x + s->dx, q.y + s->dy, q.w, q.h
  });
  if (m->deep == 1 && ((tool == PT_CLONE && !s->pick) || tool >= PT_DODGE)) low = src + q.w * 4;
  if (tool == PT_BRUSH || tool == PT_PENCIL) for (x = 0; x < q.w; x++) col(src + x * 4, s->color);
  if (tool == PT_SPOT) for (x = 0; x < q.w; x++) col(src + x * 4, 0x303030);
  for (y = q.y; y < q.y + q.h; y++) {
    uint8_t *p = PX(m, q.x, y);
    const uint8_t *o = PX(&s->orig, q.x, y), *k = PX(&s->cov, q.x, y);
    memcpy(p, o, (size_t)q.w * (size_t)m->ch);
    if (m->ex) memcpy(m->ex + (p - m->d), s->orig.ex + (o - s->orig.d), (size_t)q.w * 4);
    for (x = 0; x < q.w; x++) {
      int v = k[x];
      if (v && d->has_sel) v = (v * sel_at(d, q.x + x, y) + 127) / 255;
      cov[x] = (uint8_t)(tool == PT_SPOT ? v / 2 : v);
    }
    if (m->ch == 1) {
      int g = tool == PT_ERASER ? 0 : grey_of(s->color);
      for (x = 0; x < q.w; x++) {
        int v = cov[x] * op;
        if (tool == PT_CLONE) g = img_at(&s->orig, q.x + x + s->dx, y + s->dy);
        p[x] = (uint8_t)((p[x] * (65025 - v) + g * v + 32512) / 65025);
      }
      continue;
    }
    if (tool == PT_ERASER) {
      if (l->lock) continue;
      for (x = 0; x < q.w; x++) if (cov[x]) set_alpha(m, p + x * 4, (p[x * 4 + 3] * (65025 - cov[x] * op) + 32512) / 65025);
      continue;
    }
    if (tool == PT_CLONE || tool == PT_HEAL) {
      const Img *f = s->pick ? NULL : &s->orig;
      for (x = 0; x < q.w; x++) {
        int X = q.x + x + s->dx, Y = y + s->dy;
        const uint8_t *g;
        if (X < 0 || Y < 0 || X >= d->w || Y >= d->h) {
          cov[x] = 0;
          continue;
        }
        g = f ? PX(f, X, Y) : s->pick + ((size_t)Y * (size_t)d->w + (size_t)X) * 4;
        memcpy(src + x * 4, g, 4);
        if (low) memcpy(low + x * 4, f->ex + (g - f->d), 4);
      }
    }
    if (tool >= PT_DODGE) {
      for (x = 0; x < q.w; x++) {
        uint8_t *r = src + x * 4;
        float i[4], w[4];
        const float a = .5f;
        if (!cov[x]) continue;
        px_get(&s->orig, o + x * 4, i);
        if (tool == PT_SPONGE) {
          float g = .3f * i[0] + .59f * i[1] + .11f * i[2];
          for (c = 0; c < 3; c++) w[c] = g + (i[c] - g) * (s->b.mode ? 1.9f : .1f);
        }
        else for (c = 0; c < 3; c++) w[c] = 255 * powf(i[c] / 255, tool == PT_DODGE ? 1 - a : 1 / (1 - a));
        if (low) for (c = 0; c < 3; c++) {
            int t = (int)(CLAMP(w[c], 0, 255) * 257 + .5f);
            r[c] = (uint8_t)(t >> 8);
            low[x * 4 + c] = (uint8_t)t;
          }
        else for (c = 0; c < 3; c++) r[c] = U8(w[c]);
        r[3] = 255;
        if (low) low[x * 4 + 3] = 255;
      }
      mix_row(m, q.x, y, q.w, src, low, BM_NORMAL, cov, op, 1);
    } else mix_row(m, q.x, y, q.w, src, low, tool == PT_SPOT || !s->b.mode ? BM_NORMAL : s->b.mode, cov, op, l->lock);
  }
  free(src);
  free(cov);
  changed(d, q);
}
#define RUBS(t) ((t) >= PT_BLUR && (t) <= PT_SMUDGE)
int stroke_begin(Doc *d, Stroke *s, int tool, const Brush *b, uint32_t color, float x, float y, float p) {
  int mask, dx = s->dx, dy = s->dy, merged = s->merged;
  Img *m = paint_target(d, &mask);
  memset(s, 0, sizeof *s);
  if (!m) return 0;
  if (mask && tool >= PT_DODGE) return 0;
  if (mask && (tool == PT_HEAL || tool == PT_SPOT)) tool = PT_CLONE;
  s->tool = tool;
  s->on = 1;
  s->mask = mask;
  s->b = *b;
  s->color = color;
  s->dx = dx;
  s->dy = dy;
  s->merged = merged;
  s->seed = 2463534242u ^ (unsigned)(int)(x * 791) ^ (unsigned)(int)(y * 1047) ^ d->serial;
  if (!s->seed) s->seed = 1;
  s->cov = img_new(0, 0, d->w, d->h, 1, 0);
  if (!RUBS(tool)) {
    s->orig = img_new(0, 0, d->w, d->h, m->ch, 0);
    if (m->ex) {
      s->orig.ex = xalloc(BYTES(&s->orig));
      s->orig.deep = m->deep;
    }
    s->kept = xalloc((size_t)((d->w + TS - 1) / TS) * (size_t)((d->h + TS - 1) / TS));
  }
  if ((tool == PT_CLONE || tool == PT_HEAL) && merged && !mask) {
    doc_update(d);
    s->pick = xrealloc(NULL, (size_t)d->w * (size_t)d->h * 4);
    memcpy(s->pick, d->comp, (size_t)d->w * (size_t)d->h * 4);
  }
  s->x = x;
  s->y = y;
  s->p = p;
  s->sx = x;
  s->sy = y;
  {
    Rect q = dab(d, s, x, y, p);
    if (RUBS(tool)) rub(d, s, q);
    else lay(d, s, q);
  }
  s->left = fmaxf(b->size * b->space / 100, .5f);
  return 1;
}
void stroke_to(Doc *d, Stroke *s, float x, float y, float p) {
  float k = CLAMP(s->b.smooth / 100, 0, .95f), dx, dy, len, at, step = fmaxf(s->b.size * s->b.space / 100, .5f), x0, y0, p0;
  Rect u = { 0, 0, 0, 0 };
  if (!s->on) return;
  s->sx = x = s->sx * k + x * (1 - k);
  s->sy = y = s->sy * k + y * (1 - k);
  x0 = s->x;
  y0 = s->y;
  p0 = s->p;
  dx = x - x0;
  dy = y - y0;
  len = sqrtf(dx * dx + dy * dy);
  for (at = s->left; at <= len; at += step) {
    float t = at / len;
    Rect q;
    s->x = x0 + dx * t;
    s->y = y0 + dy * t;
    q = dab(d, s, s->x, s->y, p0 + (p - p0) * t);
    if (RUBS(s->tool)) rub(d, s, q);
    else u = rect_or(u, q);
  }
  s->left = at - len;
  s->x = x;
  s->y = y;
  s->p = p;
  if (!EMPTY(u)) lay(d, s, u);
}
/* Fill the cells of weight < 1 smoothly from the known ones: average down, interpolate up. */
static void pull_push(float *b, int w, int h) {
  int W = (w + 1) / 2, H = (h + 1) / 2, x, y, c;
  float *q;
  if (w <= 1 && h <= 1) return;
  q = xalloc(sizeof(float) * 4 * (size_t)W * (size_t)H);
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
      const float *p = b + ((size_t)y * (size_t)w + (size_t)x) * 4;
      float *o = q + ((size_t)(y / 2) * (size_t)W + (size_t)(x / 2)) * 4;
      for (c = 0; c < 3; c++) o[c] += p[c] * p[3];
      o[3] += p[3];
    }
  for (x = 0; x < W * H; x++) {
    float *o = q + (size_t)x * 4;
    if (o[3] > 0) {
      for (c = 0; c < 3; c++) o[c] /= o[3];
      o[3] = fminf(o[3], 1);
    }
  }
  pull_push(q, W, H);
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
      float *p = b + ((size_t)y * (size_t)w + (size_t)x) * 4, fx, fy;
      int x0, y0, x1, y1;
      if (p[3] >= 1) continue;
      fx = CLAMP(((float)x + .5f) / 2 - .5f, 0, (float)(W - 1));
      fy = CLAMP(((float)y + .5f) / 2 - .5f, 0, (float)(H - 1));
      x0 = (int)fx;
      y0 = (int)fy;
      fx -= (float)x0;
      fy -= (float)y0;
      x1 = MIN(x0 + 1, W - 1);
      y1 = MIN(y0 + 1, H - 1);
      for (c = 0; c < 3; c++) {
        float v = (q[((size_t)y0 * (size_t)W + (size_t)x0) * 4 + (size_t)c] * (1 - fx) + q[((size_t)y0 * (size_t)W + (size_t)x1) * 4 + (size_t)c] * fx) * (1 - fy) + (q[((size_t)y1 * (size_t)W + (size_t)x0) * 4 + (size_t)c] * (1 - fx) + q[((size_t)y1 * (size_t)W + (size_t)x1) * 4 + (size_t)c] * fx) * fy;
        p[c] = p[c] * p[3] + v * (1 - p[3]);
      }
      p[3] = 1;
    }
  free(q);
}
static void find_source(const Img *o, const Img *cov, Rect b, int *dx, int *dy) {      /* the offset whose surroundings fit best */
  float best = 1e30f;
  int k, r, i, W = o->w, H = o->h, m = MAX(b.w, b.h), band = CLAMP(m / 6, 3, 24), st = MAX(1, (b.w + b.h) / 160);
  *dx = b.w + 4;
  *dy = 0;
  for (r = 0; r < 8; r++) for (k = 0; k < 24; k++) {
      float a = (float)k / 24 * 2 * PIf + (float)r * .13f, q = (float)(m + 2 * band) * (1 + (float)r * .4f);
      int X = (int)(cosf(a) * q), Y = (int)(sinf(a) * q), x, y, n = 0;
      float e = 0;
      if (b.x + X < 0 || b.y + Y < 0 || b.x + b.w + X > W || b.y + b.h + Y > H) continue;
      for (y = b.y - band; y < b.y + b.h + band; y += st) for (x = b.x - band; x < b.x + b.w + band; x += st) {
          const uint8_t *u, *v;
          if (x < 0 || y < 0 || x >= W || y >= H || x + X < 0 || y + Y < 0 || x + X >= W || y + Y >= H || img_at(cov, x, y)) continue;
          u = PX(o, x, y);
          v = PX(o, x + X, y + Y);
          if (!v[3] || !u[3]) {
            if (u[3] != v[3]) e += 40000;
            n++;
            continue;
          }
          for (i = 0; i < 3; i++) e += (float)((u[i] - v[i]) * (u[i] - v[i]));
          n++;
        }
      if (!n) continue;
      e = e / (float)n + (float)r * 6;
      if (e < best) {
        best = e;
        *dx = X;
        *dy = Y;
      }
    }
}
static void heal(Doc *d, Img *m, const Img *orig, const Img *cov, const Img *from, Rect b, int dx, int dy, float op) {
  int pad = 6, x, y, c;
  Rect q = rect_and((Rect) {
    b.x - pad, b.y - pad, b.w + 2 * pad, b.h + 2 * pad
  }, canvas(d));
  float *f = xalloc(sizeof(float) * 4 * (size_t)q.w * (size_t)q.h);
#define SRC(X, Y) PX(from, CLAMP((X) + dx, 0, d->w - 1), CLAMP((Y) + dy, 0, d->h - 1))
  for (y = 0; y < q.h; y++) for (x = 0; x < q.w; x++) {
      const uint8_t *o = PX(orig, q.x + x, q.y + y), *s = SRC(q.x + x, q.y + y);
      float *p = f + ((size_t)y * (size_t)q.w + (size_t)x) * 4, u[4], w[4];
      if (img_at(cov, q.x + x, q.y + y) || !o[3] || !s[3]) continue;
      px_get(orig, o, u);
      px_get(from, s, w);
      for (c = 0; c < 3; c++) p[c] = u[c] - w[c];
      p[3] = 1;
    }
  pull_push(f, q.w, q.h);
  for (y = 0; y < q.h; y++) for (x = 0; x < q.w; x++) {
      int X = q.x + x, Y = q.y + y, v = img_at(cov, X, Y) * sel_at(d, X, Y) / 255;
      const uint8_t *o = PX(orig, X, Y), *s = SRC(X, Y);
      uint8_t *p = PX(m, X, Y);
      float *g = f + ((size_t)y * (size_t)q.w + (size_t)x) * 4, a = (float)v / 255 * op, u[4], w[4];
      memcpy(p, o, 4);
      if (m->ex) memcpy(m->ex + (p - m->d), orig->ex + (o - orig->d), 4);
      if (!v || !s[3]) continue;
      px_get(orig, o, u);
      px_get(from, s, w);
      if (!o[3]) {
        memcpy(u, w, sizeof(float) * 3);
        u[3] = w[3] * a;
      }
      else {
        for (c = 0; c < 3; c++) u[c] = u[c] * (1 - a) + CLAMP(w[c] + g[c], 0, 255) * a;
        u[3] = u[3] * (1 - a) + w[3] * a;
      }
      px_put(m, p, u);
    }
#undef SRC
  free(f);
  changed(d, q);
}
int stroke_end(Doc *d, Stroke *s) {
  int mask, r = s->on && !EMPTY(s->box);
  Img *m;
  if (!s->on) return 0;
  m = paint_target(d, &mask);
  if (m && r && !mask && (s->tool == PT_HEAL || s->tool == PT_SPOT)) {
    Img k = img_new(0, 0, 0, 0, 4, 0);
    free(k.d);
    k.w = d->w;
    k.h = d->h;
    k.d = s->pick;
    keep_orig(s, m, canvas(d));
    if (s->tool == PT_SPOT) find_source(&s->orig, &s->cov, s->box, &s->dx, &s->dy);
    heal(d, m, &s->orig, &s->cov, s->pick ? &k : &s->orig, s->box, s->dx, s->dy, s->b.op / 100);
  }
  img_free(&s->cov);
  img_free(&s->orig);
  free(s->pick);
  free(s->kept);
  free(s->carry);
  s->pick = NULL;
  s->kept = NULL;
  s->carry = NULL;
  s->on = 0;
  if (m && r && !mask) {
    Layer *l = doc_cur(d);
    img_trim(&l->px);
    l->rev = ++d->ids;
  }
  return r;
}
int heal_fill(Doc *d) {
  int mask, dx, dy;
  Img *m = paint_target(d, &mask), o, c;
  if (!m || mask || !d->has_sel) return 0;
  img_cover(m, canvas(d));
  o = img_dup(m);
  img_window(&o, canvas(d));
  c = img_dup(&d->sel);
  grow_mask(c.d, d->w, d->h, 2, 0);
  find_source(&o, &c, d->selb, &dx, &dy);
  heal(d, m, &o, &c, &o, d->selb, dx, dy, 1);
  img_free(&o);
  img_free(&c);
  return 1;
}

/* ── fills ─────────────────────────────────────────────────────────── */
void fill_mask(Doc *d, const Img *k, uint32_t c, float op, int mode) {
  int mask, x, y;
  Img *m = paint_target(d, &mask);
  Rect r = d->has_sel ? d->selb : canvas(d);
  uint8_t *s, *cov;
  Layer *l = doc_cur(d);
  if (!m) return;
  if (k) r = rect_and(r, img_rect(k));
  if (EMPTY(r)) return;
  s = xalloc((size_t)r.w * 4);
  cov = xalloc((size_t)r.w);
  for (x = 0; x < r.w; x++) col(s + x * 4, c);
  for (y = r.y; y < r.y + r.h; y++) {
    uint8_t *p = PX(m, r.x, y);
    for (x = 0; x < r.w; x++) {
      int v = sel_at(d, r.x + x, y);
      if (k) v = (v * img_at(k, r.x + x, y) + 127) / 255;
      cov[x] = (uint8_t)v;
    }
    if (mask) for (x = 0; x < r.w; x++) p[x] = U8(p[x] + (float)(grey_of(c) - p[x]) * cov[x] / 255 * op);
    else mix_row(m, r.x, y, r.w, s, NULL, mode ? mode : BM_NORMAL, cov, (int)(op * 255 + .5f), l->lock);
  }
  free(s);
  free(cov);
  changed(d, r);
}
void clear_sel(Doc *d) {
  int mask, x, y;
  Img *m = paint_target(d, &mask);
  Rect r = d->has_sel ? d->selb : canvas(d);
  if (!m || (!mask && doc_cur(d)->lock)) return;
  for (y = r.y; y < r.y + r.h; y++) {
    uint8_t *p = PX(m, r.x, y);
    for (x = 0; x < r.w; x++) {
      int v = 255 - sel_at(d, r.x + x, y);
      if (mask) p[x] = (uint8_t)((p[x] * v + 127) / 255);
      else set_alpha(m, p + x * 4, (p[x * 4 + 3] * v + 127) / 255);
    }
  }
  if (!mask) img_trim(m);
  changed(d, r);
}
void bucket(Doc *d, int x, int y, uint32_t c, int tol, int contig, int merged, float op) {
  int mask, i;
  Img *m = paint_target(d, &mask), f;
  uint8_t *t;
  if (!m) return;
  if (merged) {
    doc_update(d);
    f = flood(d->comp, d->w, d->h, x, y, tol, contig);
  }
  else {
    t = xalloc((size_t)d->w * (size_t)d->h * 4);
    for (i = 0; i < d->h; i++) {
      if (!mask) memcpy(t + (size_t)i * (size_t)d->w * 4, PX(m, 0, i), (size_t)d->w * 4);
      else for (int j = 0; j < d->w; j++) {
          uint8_t *q = t + ((size_t)i * (size_t)d->w + (size_t)j) * 4;
          q[0] = q[1] = q[2] = *PX(m, j, i);
          q[3] = 255;
        }
    }
    f = flood(t, d->w, d->h, x, y, tol, contig);
    free(t);
  }
  fill_mask(d, &f, c, op, BM_NORMAL);
  img_free(&f);
}
void gradient(Doc *d, int kind, float x0, float y0, float x1, float y1, uint32_t a, uint32_t b, int clear, float op, int rev) {
  int mask, x, y, c;
  Img *m = paint_target(d, &mask);
  Rect r = d->has_sel ? d->selb : canvas(d);
  uint8_t *s, *cov, *low;
  float dx = x1 - x0, dy = y1 - y0, L = dx * dx + dy * dy;
  Layer *l = doc_cur(d);
  unsigned seed = 99;
  if (!m || L < .25f) return;
  low = !mask && m->deep == 1 ? xalloc((size_t)r.w * 4) : NULL;
  s = xalloc((size_t)r.w * 4);
  cov = xalloc((size_t)r.w);
  for (y = r.y; y < r.y + r.h; y++) {
    uint8_t *p = PX(m, r.x, y);
    for (x = 0; x < r.w; x++) {
      float X = (float)(r.x + x) + .5f - x0, Y = (float)y + .5f - y0, u = (X * dx + Y * dy) / L, v = (-X * dy + Y * dx) / L, t, j = rf(&seed) - .5f;
      uint8_t *q = s + x * 4;
      t = kind == GR_LINEAR ? u : kind == GR_RADIAL ? sqrtf(u * u + v * v) : kind == GR_ANGLE ? atan2f(v, u) / (2 * PIf) : kind == GR_REFLECT ? fabsf(u) : fabsf(u) + fabsf(v);
      if (kind == GR_ANGLE && t < 0) t += 1;
      t = CLAMP(t, 0, 1);
      if (rev) t = 1 - t;
      for (c = 0; c < 3; c++) {
        float A = (float)(a >> (16 - 8 * c) & 255), B = (float)((clear ? a : b) >> (16 - 8 * c) & 255);
        if (low) {
          int e = (int)((A + (B - A) * t) * 257 + .5f);
          q[c] = (uint8_t)(e >> 8);
          low[x * 4 + c] = (uint8_t)e;
        }
        else q[c] = U8(A + (B - A) * t + (A == B || t <= 0 || t >= 1 ? 0 : j));
      }
      if (low) {
        int e = clear ? (int)((1 - t) * 65535 + .5f) : 65535;
        q[3] = (uint8_t)(e >> 8);
        low[x * 4 + 3] = (uint8_t)e;
      }
      else q[3] = clear ? U8((1 - t) * 255 + (t <= 0 || t >= 1 ? 0 : j)) : 255;
      cov[x] = (uint8_t)sel_at(d, r.x + x, y);
    }
    if (mask) for (x = 0; x < r.w; x++) p[x] = U8(p[x] + ((float)(s[x * 4] * 77 + s[x * 4 + 1] * 151 + s[x * 4 + 2] * 28) / 256 - p[x]) * cov[x] / 255 * s[x * 4 + 3] / 255 * op);
    else mix_row(m, r.x, y, r.w, s, low, BM_NORMAL, cov, (int)(op * 255 + .5f), l->lock);
  }
  free(s);
  free(low);
  free(cov);
  changed(d, r);
}
void stroke_sel(Doc *d, uint32_t c, float w, int where) {
  Img a, b, s;
  size_t i, n = (size_t)d->w * (size_t)d->h;
  int has = d->has_sel;
  if (!has) sel_all(d);
  a = img_dup(&d->sel);
  b = img_dup(&d->sel);
  if (where) grow_mask(a.d, d->w, d->h, where == 2 ? w : w / 2, 0);
  if (where < 2) grow_mask(b.d, d->w, d->h, where ? w / 2 : w, 1);
  for (i = 0; i < n; i++) a.d[i] = (uint8_t)MAX(a.d[i] - b.d[i], 0);
  s = d->sel;
  d->has_sel = 0;
  fill_mask(d, &a, c, 1, BM_NORMAL);
  d->has_sel = has;
  d->sel = s;
  if (!has) sel_none(d);
  img_free(&a);
  img_free(&b);
}

/* ── paths, shape layers, smart objects ────────────────────────────── */
void path_drop(Path **p) {
  if (*p && !--(*p)->ref) free(*p);
  *p = NULL;
}
Path *path_own(Path **p, int n) {                                /* the history may hold the old one, so changes go to a copy */
  Path *o = *p, *q;
  if (o && o->ref == 1 && o->n == n) return o;
  q = xalloc(sizeof *q + sizeof(Node) * (size_t)n);
  q->ref = 1;
  q->n = n;
  if (o) memcpy(q->v, o->v, sizeof(Node) * (size_t)MIN(n, o->n));
  path_drop(p);
  return *p = q;
}
void path_range(const Path *p, int i, int *s, int *e) {
  int a = i, b = i + 1;
  while (a > 0 && !p->v[a].start) a--;
  while (b < p->n && !p->v[b].start) b++;
  *s = a;
  *e = b;
}
int path_next(const Path *p, int i) {
  int s, e;
  path_range(p, i, &s, &e);
  return i + 1 < e ? i + 1 : p->v[s].closed ? s : -1;
}
Node *path_add(Path **p, float x, float y, int start, int closed) {
  int n = *p ? (*p)->n : 0;
  Node *v = &path_own(p, n + 1)->v[n];
  memset(v, 0, sizeof *v);
  v->x = v->ix = v->ox = x;
  v->y = v->iy = v->oy = y;
  v->start = start || !n;
  v->closed = closed;
  return v;
}
void path_map(Path **p, const float m[6]) {
  int i, k;
  Path *q;
  if (!*p) return;
  q = path_own(p, (*p)->n);
  for (i = 0; i < q->n; i++) {
    float *f[3] = { &q->v[i].x, &q->v[i].ix, &q->v[i].ox };
    for (k = 0; k < 3; k++) {
      float x = f[k][0], y = f[k][1];
      f[k][0] = m[0] * x + m[1] * y + m[2];
      f[k][1] = m[3] * x + m[4] * y + m[5];
    }
  }
}
void path_del(Path **p, int i, int whole) {
  int s, e, n, cl;
  Path *q;
  if (!*p || i < 0 || i >= (*p)->n) return;
  path_range(*p, i, &s, &e);
  n = (*p)->n;
  cl = (*p)->v[s].closed;
  if (!whole && e - s > 1) {
    s = i;
    e = i + 1;
  }
  if (e - s == n) {
    path_drop(p);
    return;
  }
  q = path_own(p, n);
  {
    int st = q->v[s].start && e < n && !q->v[e].start;
    memmove(q->v + s, q->v + e, sizeof(Node) * (size_t)(n - e));
    if (st) {
      q->v[s].start = 1;
      q->v[s].closed = cl;
    }
  }
  path_own(p, n - (e - s));
}
static void bez(const Node *a, const Node *b, float t, float *x, float *y) {
  float s = 1 - t, c0 = s * s * s, c1 = 3 * s * s * t, c2 = 3 * s * t * t, c3 = t * t * t;
  *x = c0 * a->x + c1 * a->ox + c2 * b->ix + c3 * b->x;
  *y = c0 * a->y + c1 * a->oy + c2 * b->iy + c3 * b->y;
}
int path_split(Path **p, int i, float t) {                       /* a node on the piece that begins at i; the curve stays as it is */
  Path *q;
  Node a, b, m;
  int j = path_next(*p, i), n = (*p)->n;
  float x, y;
  if (j < 0) return -1;
  a = (*p)->v[i];
  b = (*p)->v[j];
  memset(&m, 0, sizeof m);
#define LP(u, v) ((u) + ((v) - (u)) * t)
  x = LP(a.ox, b.ix);
  y = LP(a.oy, b.iy);
  a.ox = LP(a.x, a.ox);
  a.oy = LP(a.y, a.oy);
  b.ix = LP(b.ix, b.x);
  b.iy = LP(b.iy, b.y);
  m.ix = LP(a.ox, x);
  m.iy = LP(a.oy, y);
  m.ox = LP(x, b.ix);
  m.oy = LP(y, b.iy);
  m.x = LP(m.ix, m.ox);
  m.y = LP(m.iy, m.oy);
#undef LP
  q = path_own(p, n + 1);
  if (i == j) {
    q->v[i].ox = a.ox;
    q->v[i].oy = a.oy;
    q->v[i].ix = b.ix;
    q->v[i].iy = b.iy;
  }
  else {
    q->v[i] = a;
    q->v[j] = b;
  }
  memmove(q->v + i + 2, q->v + i + 1, sizeof(Node) * (size_t)(n - i - 1));
  q->v[i + 1] = m;
  return i + 1;
}
int path_hit(const Path *p, float x, float y, float tol, int sel, int *part) {   /* part: 0 the node, 1 its handle in, 2 out.  Only the handles beside sel show */
  int i, k, best = -1, s = 0, e = 0;
  float d = tol;
  if (!p) return -1;
  if (sel >= 0 && sel < p->n) path_range(p, sel, &s, &e);
  for (i = 0; i < p->n; i++) {
    const Node *v = &p->v[i];
    float q = hypotf(v->x - x, v->y - y);
    if (q < d) {
      d = q;
      best = i;
      *part = 0;
    }
  }
  if (best < 0) for (i = s; i < e; i++) {
      const Node *v = &p->v[i];
      if (abs(i - sel) > 1 && !(abs(i - sel) == e - s - 1 && p->v[s].closed)) continue;
      for (k = 1; k < 3; k++) {
        float hx = k == 1 ? v->ix : v->ox, hy = k == 1 ? v->iy : v->oy, q = hypotf(hx - x, hy - y);
        if ((hx != v->x || hy != v->y) && q < d) {
          d = q;
          best = i;
          *part = k;
        }
      }
    }
  return best;
}
int path_near(const Path *p, float x, float y, float tol, float *t) {            /* the piece under a point */
  int i, j, k, best = -1;
  float d = tol;
  if (!p) return -1;
  for (i = 0; i < p->n; i++) if ((j = path_next(p, i)) >= 0) {
      float ax, ay, bx, by;
      bez(&p->v[i], &p->v[j], 0, &ax, &ay);
      for (k = 1; k <= 32; k++) {
        float dx, dy, l, u, q;
        bez(&p->v[i], &p->v[j], (float)k / 32, &bx, &by);
        dx = bx - ax;
        dy = by - ay;
        l = dx * dx + dy * dy;
        u = l > 0 ? CLAMP(((x - ax) * dx + (y - ay) * dy) / l, 0, 1) : 0;
        q = hypotf(ax + dx * u - x, ay + dy * u - y);
        if (q < d) {
          d = q;
          best = i;
          *t = ((float)(k - 1) + u) / 32;
        }
        ax = bx;
        ay = by;
      }
    }
  return best;
}
typedef struct {
  float *xy;
  int *end, *cl, n, nc, cap;
} Flat;   /* the curves as lines; end: where every part stops */
static void flat_add(Flat *f, float x, float y) {
  if (f->n == f->cap) {
    f->cap = f->cap * 2 + 256;
    f->xy = xrealloc(f->xy, sizeof(float) * 2 * (size_t)f->cap);
  }
  f->xy[f->n * 2] = CLAMP(x, -1e6f, 1e6f);
  f->xy[f->n * 2 + 1] = CLAMP(y, -1e6f, 1e6f);
  f->n++;
}
static Flat flatten(const Path *p) {
  Flat f = { 0 };
  int s, e, i, k;
  f.end = xalloc(sizeof(int) * (size_t)((p ? p->n : 0) + 1));
  f.cl = xalloc(sizeof(int) * (size_t)((p ? p->n : 0) + 1));
  for (s = 0; p && s < p->n; s = e) {
    int c = p->v[s].closed, m;
    for (e = s + 1; e < p->n && !p->v[e].start; e++) {}
    m = e - s - !c;
    flat_add(&f, p->v[s].x, p->v[s].y);
    for (i = 0; i < m; i++) {
      const Node *a = &p->v[s + i], *b = &p->v[s + (i + 1) % (e - s)];
      int line = a->ox == a->x && a->oy == a->y && b->ix == b->x && b->iy == b->y, z = line ? 1 : (int)CLAMP(sqrtf(hypotf(a->ox - a->x, a->oy - a->y) + hypotf(b->ix - a->ox, b->iy - a->oy) + hypotf(b->x - b->ix, b->y - b->iy)) * 3 + 3, 4, 400);
      for (k = 1; k <= z; k++) {
        float x, y;
        if (c && i == m - 1 && k == z) break;
        bez(a, b, (float)k / (float)z, &x, &y);
        flat_add(&f, x, y);
      }
    }
    f.cl[f.nc] = c;
    f.end[f.nc++] = f.n;
  }
  return f;
}
static void flat_free(Flat *f) {
  free(f->xy);
  free(f->end);
  free(f->cl);
}
int path_lines(const Path *p, float **xy, int **end) {
  Flat f = flatten(p);
  free(f.cl);
  *xy = f.xy;
  *end = f.end;
  return f.nc;
}
Img path_mask(const Path *p, Rect clip, float width, int nonzero) {              /* width 0: filled; else a line with round corners and ends */
  Flat f = flatten(p), o = { 0 };
  Img m;
  int c, i, k, a = 0, cap = 0, turn = CLAMP((int)(sqrtf(fmaxf(width, 0)) * 6) + 6, 8, 96);
  float h = width / 2;
  if (width <= 0) {
    m = fill_lines(f.xy, f.end, f.nc, clip, 1, !nonzero);
    flat_free(&f);
    return m;
  }
#define PART() do { if (o.nc == cap) { cap = cap * 2 + 64; o.end = xrealloc(o.end, sizeof(int) * (size_t)cap); } o.end[o.nc++] = o.n; } while (0)
  for (c = 0; c < f.nc; a = f.end[c++]) for (i = a; i < f.end[c]; i++) {
      const float *q = f.xy + i * 2, *r = i + 1 < f.end[c] ? q + 2 : f.cl[c] ? f.xy + a * 2 : NULL;
      float dx, dy, l;
      if (width > 1.2f || f.end[c] - a == 1) {
        for (k = 0; k < turn; k++) {
          float t = (float)k / (float)turn * 2 * PIf;
          flat_add(&o, q[0] + cosf(t) * h, q[1] + sinf(t) * h);
        }
        PART();
      }
      if (!r) continue;
      dx = r[0] - q[0];
      dy = r[1] - q[1];
      l = hypotf(dx, dy);
      if (l < 1e-5f) continue;
      dx *= h / l;
      dy *= h / l;
      flat_add(&o, q[0] + dy, q[1] - dx);
      flat_add(&o, r[0] + dy, r[1] - dx);
      flat_add(&o, r[0] - dy, r[1] + dx);
      flat_add(&o, q[0] - dy, q[1] + dx);
      PART();
    }
#undef PART
  m = fill_lines(o.xy, o.end, o.nc, clip, 1, 0);
  flat_free(&f);
  flat_free(&o);
  return m;
}
Path *path_shape(int kind, float x0, float y0, float x1, float y1, float w, float r, int sides) {
  Path *p = NULL;
  float X0 = fminf(x0, x1), X1 = fmaxf(x0, x1), Y0 = fminf(y0, y1), Y1 = fmaxf(y0, y1), cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
  int i, k;
  const float K = .5522848f;
#define PT(X, Y) path_add(&p, X, Y, 0, 1)
  if (kind == SH_ELLIPSE || kind == SH_ROUND) {
    float rx = (X1 - X0) / 2, ry = (Y1 - Y0) / 2;
    if (kind == SH_ROUND) rx = ry = fminf(fmaxf(r, 0), fminf(rx, ry));
    for (k = 0; k < 4; k++) {                                /* two nodes for every corner; those of an ellipse fall together */
      float c = (float[]) {
        1, 0, -1, 0
      }[k], s = (float[]) {
        0, 1, 0, -1
      }[k], c2 = -s, s2 = c, ox = k == 0 || k == 3 ? X1 - rx : X0 + rx, oy = k < 2 ? Y1 - ry : Y0 + ry;
      Node *n;
      if (kind == SH_ROUND || !k) {
        n = PT(ox + c * rx, oy + s * ry);
        n->ox = n->x + c2 * rx * K;
        n->oy = n->y + s2 * ry * K;
      }
      else {
        n = &p->v[p->n - 1];
        n->ox = n->x + c2 * rx * K;
        n->oy = n->y + s2 * ry * K;
      }
      if (kind == SH_ELLIPSE && k == 3) n = &p->v[0];
      else n = PT(ox + c2 * rx, oy + s2 * ry);
      n->ix = n->x + c * rx * K;
      n->iy = n->y + s * ry * K;
    }
  } else if (kind == SH_RECT) {
    PT(X0, Y0);
    PT(X1, Y0);
    PT(X1, Y1);
    PT(X0, Y1);
  }
  else if (kind == SH_POLYGON || kind == SH_STAR) {
    int m = CLAMP(sides, 3, 50) * (kind == SH_STAR ? 2 : 1);
    for (i = 0; i < m; i++) {
      float a = -PIf / 2 + (float)i / (float)m * 2 * PIf, q = kind == SH_STAR && i & 1 ? .45f : 1;
      PT(cx + cosf(a) * q * (X1 - X0) / 2, cy + sinf(a) * q * (Y1 - Y0) / 2);
    }
  }
  else {
    float dx = x1 - x0, dy = y1 - y0, L = fmaxf(hypotf(dx, dy), .01f), ux = dx / L, uy = dy / L, h = fmaxf(w, 1) / 2;
    if (kind == SH_LINE) {
      PT(x0 - uy * h, y0 + ux * h);
      PT(x1 - uy * h, y1 + ux * h);
      PT(x1 + uy * h, y1 - ux * h);
      PT(x0 + uy * h, y0 - ux * h);
    }
    else {
      float b = fminf(h * 5, L), bx = x1 - ux * b, by = y1 - uy * b, q = h * 3;
      PT(x0 - uy * h, y0 + ux * h);
      PT(bx - uy * h, by + ux * h);
      PT(bx - uy * q, by + ux * q);
      PT(x1, y1);
      PT(bx + uy * q, by - ux * q);
      PT(bx + uy * h, by - ux * h);
      PT(x0 + uy * h, y0 - ux * h);
    }
  }
#undef PT
  return p;
}
void path_brush(Doc *d, const Path *p, int tool, const Brush *b, uint32_t c) {   /* the brush follows the path */
  Flat f = flatten(p);
  int k, i, a = 0;
  Stroke s;
  for (k = 0; k < f.nc; a = f.end[k++]) {
    const float *q = f.xy + a * 2;
    memset(&s, 0, sizeof s);
    if (!stroke_begin(d, &s, tool, b, c, q[0], q[1], 1)) break;
    for (i = a + 1; i < f.end[k]; i++) stroke_to(d, &s, f.xy[i * 2], f.xy[i * 2 + 1], 1);
    if (f.cl[k]) stroke_to(d, &s, q[0], q[1], 1);
    stroke_end(d, &s);
  }
  flat_free(&f);
}
/* Around the selected pixels with the inside to the right; soft edges place the points between the pixels. */
static void simplify(const float *q, int n, int a, int b, float tol, char *keep) {   /* keeps what lies far from the straight line a - b (indices may pass n) */
  int st[128], k = 0;
  st[k++] = a;
  st[k++] = b;
  while (k) {
    int B = st[--k], A = st[--k], i, w = -1;
    float dx = q[B % n * 2] - q[A % n * 2], dy = q[B % n * 2 + 1] - q[A % n * 2 + 1], l = hypotf(dx, dy), m = tol;
    for (i = A + 1; i < B; i++) {
      float ex = q[i % n * 2] - q[A % n * 2], ey = q[i % n * 2 + 1] - q[A % n * 2 + 1], e = l > 1e-4f ? fabsf(ex * dy - ey * dx) / l : hypotf(ex, ey);
      if (e > m) {
        m = e;
        w = i;
      }
    }
    if (w < 0) continue;
    keep[w % n] = 1;
    if (k + 4 > 128) continue;
    if (w - A < B - w) {
      st[k++] = w;
      st[k++] = B;
      st[k++] = A;
      st[k++] = w;
    }
    else {
      st[k++] = A;
      st[k++] = w;
      st[k++] = w;
      st[k++] = B;
    }
  }
}
Path *path_trace(const Doc *d) {
  static const int fx[4] = { 1, 0, -1, 0 }, fy[4] = { 0, 1, 0, -1 };
  Path *p = NULL;
  Rect r = d->selb;
  char *seen;
  int x, y;
  if (!d->has_sel) return NULL;
  seen = xalloc((size_t)r.w * (size_t)r.h);
#undef IN                                 /* windows.h has one */
#define IN(X, Y) (sel_at(d, X, Y) > 127)
  for (y = r.y; y < r.y + r.h; y++) for (x = r.x; x < r.x + r.w; x++) {
      Flat f = { 0 };
      int px = x, py = y, k = 0, i, n, far_ = 0;
      char *keep;
      float best = 0;
      if (seen[(size_t)(y - r.y) * (size_t)r.w + (size_t)(x - r.x)] || !IN(x, y) || IN(x, y - 1)) continue;
      do {
        int l = (k + 3) & 3, a = sel_at(d, px, py), b = px + fx[l] < 0 || py + fy[l] < 0 || px + fx[l] >= d->w || py + fy[l] >= d->h ? 0 : sel_at(d, px + fx[l], py + fy[l]);
        float t = ((float)a - 127.5f) / (float)(a - b);
        int hard = a == 255 && b == 0;
        if (k == 0) {
          char *q = &seen[(size_t)(py - r.y) * (size_t)r.w + (size_t)(px - r.x)];
          if (*q) break;
          *q = 1;
        }
        flat_add(&f, (float)px + .5f + (float)fx[l] * t, (float)py + .5f + (float)fy[l] * t);
        if (!IN(px + fx[k], py + fy[k])) {
          int c = sel_at(d, px + fx[k], py + fy[k]) == 0;
          if (hard && c) flat_add(&f, (float)px + .5f + (float)(fx[l] + fx[k]) * .5f, (float)py + .5f + (float)(fy[l] + fy[k]) * .5f);
          k = (k + 1) & 3;
        }
        else {
          px += fx[k];
          py += fy[k];
          if (IN(px + fx[l], py + fy[l])) {
            px += fx[l];
            py += fy[l];
            k = l;
          }
        }
      } while (px != x || py != y || k);
      n = f.n;
      if (n < 6) {
        free(f.xy);
        continue;
      }
      keep = xalloc((size_t)n);
      for (i = 1; i < n; i++) {
        float e = hypotf(f.xy[i * 2] - f.xy[0], f.xy[i * 2 + 1] - f.xy[1]);
        if (e > best) {
          best = e;
          far_ = i;
        }
      }
      keep[0] = keep[far_] = 1;
      simplify(f.xy, n, 0, far_, .72f, keep);
      simplify(f.xy, n, far_, n, .72f, keep);
      { int at = p ? p->n : 0, m = 0, j;
        Node *v;
        for (i = 0; i < n; i++) m += keep[i];
        if (m > 2 && at + m < 200000) {
          v = path_own(&p, at + m)->v + at;
          for (i = j = 0; i < n; i++) if (keep[i]) {
              memset(&v[j], 0, sizeof *v);
              v[j].x = v[j].ix = v[j].ox = f.xy[i * 2];
              v[j].y = v[j].iy = v[j].oy = f.xy[i * 2 + 1];
              j++;
            }
          v[0].start = v[0].closed = 1;
          for (i = 0; i < m; i++) {                            /* gentle bends become curves */
            const Node *a = &v[(i + m - 1) % m], *b = &v[(i + 1) % m];
            float ax = v[i].x - a->x, ay = v[i].y - a->y, bx = b->x - v[i].x, by = b->y - v[i].y, la = hypotf(ax, ay), lb = hypotf(bx, by), tx, ty, l;
            if (la < .01f || lb < .01f || (ax * bx + ay * by) / (la * lb) < .72f || fmaxf(la, lb) > 8 * fminf(la, lb)) continue;
            tx = ax / la * lb + bx / lb * la;
            ty = ay / la * lb + by / lb * la;
            l = hypotf(tx, ty);
            if (l < 1e-4f) continue;
            tx /= l;
            ty /= l;
            v[i].ix = v[i].x - tx * la * .345f;
            v[i].iy = v[i].y - ty * la * .345f;
            v[i].ox = v[i].x + tx * lb * .345f;
            v[i].oy = v[i].y + ty * lb * .345f;
          }
        }
      }
      free(keep);
      free(f.xy);
    }
#undef IN
  free(seen);
  return p;
}
static Rect wide(const Doc *d) {
  return (Rect) {
    -d->w, -d->h, 3 * d->w, 3 * d->h
  };
}
void shape_draw(Doc *d, Layer *l) {
  Img a = { 0 }, b = { 0 }, o;
  Rect r;
  int x, y;
  const Shape *s = &l->sh;
  a.ch = b.ch = 1;
  if (s->on) a = path_mask(l->path, wide(d), 0, s->nonzero);
  if (s->width > 0) b = path_mask(l->path, wide(d), s->width, 1);
  r = rect_or(img_rect(&a), img_rect(&b));
  o = img_new(r.x, r.y, r.w, r.h, 4, 0);
  for (y = 0; y < r.h; y++) for (x = 0; x < r.w; x++) {
      uint8_t *p = o.d + ((size_t)y * (size_t)r.w + (size_t)x) * 4;
      int f = img_at(&a, r.x + x, r.y + y), g = img_at(&b, r.x + x, r.y + y), w = f * (255 - g) / 255, t = g + w, k;
      if (!t) continue;
      for (k = 0; k < 3; k++) p[k] = (uint8_t)(((int)(s->line >> (16 - 8 * k) & 255) * g + (int)(s->fill >> (16 - 8 * k) & 255) * w + t / 2) / t);
      p[3] = (uint8_t)t;
    }
  img_free(&a);
  img_free(&b);
  img_trim(&o);
  img_take(&l->px, o);
}
Layer *shape_add(Doc *d, Path *p, uint32_t fill, const char *name) {
  Layer *l = layer_add(d, L_SHAPE, name);
  l->path = p;
  l->sh.on = 1;
  l->sh.fill = fill;
  shape_draw(d, l);
  layer_touch(d, l);
  return l;
}
Path **path_target(Doc *d) {
  Layer *l = doc_cur(d);
  return l && l->kind == L_SHAPE ? &l->path : &d->work;
}

void smart_drop(Smart **s) {
  if (*s && !--(*s)->ref) {
    img_free(&(*s)->im);
    free((*s)->b);
    free(*s);
  }
  *s = NULL;
}
static void to_pixels(Layer *l) {
  l->kind = L_PIXEL;
  path_drop(&l->path);
  smart_drop(&l->smart);
}
void smart_draw(Doc *d, Layer *l, int fine) {
  Img m = img_warp(&l->smart->im, l->sq, wide(d), fine);
  if (fine) img_trim(&m);
  img_take(&l->px, m);
}
static void vec_map(Layer *l, const float m[6]) {                /* what is drawn anew follows the canvas */
  int i;
  if (l->kind == L_SHAPE) path_map(&l->path, m);
  if (l->kind == L_SMART) for (i = 0; i < 4; i++) {
      float x = l->sq[i * 2], y = l->sq[i * 2 + 1];
      l->sq[i * 2] = m[0] * x + m[1] * y + m[2];
      l->sq[i * 2 + 1] = m[3] * x + m[4] * y + m[5];
    }
}
static void vec_all(Doc *d, const float m[6]) {
  int i;
  for (i = 0; i < d->n; i++) vec_map(&d->l[i], m);
  path_map(&d->work, m);
}
static void vec_draw(Doc *d, Layer *l) {
  if (l->kind == L_SHAPE) shape_draw(d, l);
  else if (l->kind == L_SMART) smart_draw(d, l, 1);
  else return;
  l->px.mod = 1;
  l->rev = ++d->ids;
}
static Smart *smart_from(Doc *t) {                               /* the picture, and the layers behind it if there is more to them */
  Smart *s = xalloc(sizeof *s);
  const Layer *l = &t->l[0];
  s->ref = 1;
  if (t->n == 1 && l->kind == L_PIXEL && l->vis && l->op >= 1 && l->mode == BM_NORMAL && !l->has_mask && !layer_fx(l)) {
    Rect r = { 0, 0, t->w, t->h };
    s->im = img_dup(&l->px);
    img_cover(&s->im, r);
    cut(&s->im, r);
    s->im.t = NULL;
  }
  else {
    Buf b = { 0 };
    s->im = img_new(0, 0, t->w, t->h, 4, 0);
    doc_render(t, (Rect) {
      0, 0, t->w, t->h
    }, s->im.d);
    bph_write(t, &b, 0);
    s->b = (uint8_t *)b.p;
    s->n = b.n;
  }
  return s;
}
static void rect_quad(Rect r, float q[8]) {
  q[0] = q[6] = (float)r.x;
  q[1] = q[3] = (float)r.y;
  q[2] = q[4] = (float)(r.x + r.w);
  q[5] = q[7] = (float)(r.y + r.h);
}
int smart_make(Doc *d) {                                         /* the current layer or group */
  Layer *l = doc_cur(d);
  int i = d->cur, f, k;
  Rect r;
  Doc *t;
  Smart *s;
  if (!l || l->kind == L_ADJ || l->kind == L_SMART) return 0;
  f = layer_first(d, i);
  r = l->kind == L_GROUP ? range_rect(d, f, i) : img_rect(&l->px);
  if (EMPTY(r) || r.w > PH_MAX || r.h > PH_MAX || (double)r.w * r.h > PH_MAXPIX) return 0;
  t = doc_blank(r.w, r.h);
  t->res = d->res;
  t->n = l->kind == L_GROUP ? i - f : 1;
  t->l = xalloc(sizeof(Layer) * (size_t)t->n);
  t->cur = t->n - 1;
  t->ids = d->ids;
  for (k = 0; k < t->n; k++) {
    Layer *q = &t->l[k];
    *q = layer_copy(t, &d->l[l->kind == L_GROUP ? f + k : i]);
    shift(q, -r.x, -r.y);
    if (l->kind == L_GROUP) q->depth -= l->depth + 1;
    else {
      q->depth = q->clip = q->lock = 0;
      q->vis = 1;
      q->op = 1;
      q->mode = BM_NORMAL;
      img_free(&q->mask);
      q->has_mask = 0;
      q->mask = NO_MASK;
      for (int j = 0; j < FX_COUNT; j++) q->fx[j].on = 0;
    }
  }
  s = smart_from(t);
  d->ids = MAX(d->ids, t->ids);
  doc_free(t);
  if (l->kind == L_GROUP) {
    if (l->mode == BM_PASS) l->mode = BM_NORMAL;
    for (k = f; k < i; k++) layer_clear(&d->l[k]);
    memmove(d->l + f, d->l + i, sizeof(Layer) * (size_t)(d->n - i));
    d->n -= i - f;
    d->cur = f;
    l = &d->l[f];
  }
  to_pixels(l);
  l->kind = L_SMART;
  l->smart = s;
  rect_quad(r, l->sq);
  smart_draw(d, l, 1);
  layer_touch(d, l);
  doc_dirty_all(d);
  return 1;
}
Layer *smart_add(Doc *d, Doc *src, const char *name) {           /* in the middle, made smaller if it does not fit */
  Smart *s = smart_from(src);
  Layer *l = layer_add(d, L_SMART, name);
  double k = fmin(1, fmin((double)d->w / src->w, (double)d->h / src->h));
  int w = MAX((int)(src->w * k + .5), 1), h = MAX((int)(src->h * k + .5), 1);
  l->smart = s;
  rect_quad((Rect) {
    (d->w - w) / 2, (d->h - h) / 2, w, h
  }, l->sq);
  smart_draw(d, l, 1);
  layer_touch(d, l);
  return l;
}
Doc *smart_open(const Layer *l, char *err, size_t cap) {
  const Smart *s = l->smart;
  Doc *d;
  Layer *q;
  if (s->b) return doc_load(s->b, s->n, err, cap);
  if (s->im.w > PH_MAX || s->im.h > PH_MAX || s->im.w < 1 || s->im.h < 1) {
    snprintf(err, cap, "中身が大きすぎます。");
    return NULL;
  }
  d = doc_blank(s->im.w, s->im.h);
  q = layer_add(d, L_PIXEL, "中身");
  q->px = img_dup(&s->im);
  q->px.x = q->px.y = 0;
  doc_commit(d, "開く");
  doc_saved(d);
  return d;
}
void smart_set(Doc *d, Layer *l, Doc *src) {                     /* new contents; the size of a pixel stays */
  Smart *s = smart_from(src), *o = l->smart;
  float q[8];
  int i;
  double a = o->im.w ? (double)s->im.w / o->im.w / 2 : .5, b = o->im.h ? (double)s->im.h / o->im.h / 2 : .5;
  layer_damage(d, l);
  for (i = 0; i < 4; i++) quad_at(l->sq, .5 + (i == 1 || i == 2 ? a : -a), .5 + (i > 1 ? b : -b), &q[i * 2], &q[i * 2 + 1]);
  memcpy(l->sq, q, sizeof q);
  smart_drop(&l->smart);
  l->smart = s;
  smart_draw(d, l, 1);
  layer_touch(d, l);
}

/* ── free transform ────────────────────────────────────────────────── */
static int solve(const float q[8], double m[9]) {               /* unit square -> quad, then inverted: quad -> unit square */
  double x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7], sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3, dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2, den = dx1 * dy2 - dx2 * dy1, g, h, a[9], det;
  int i;
  if (fabs(den) < 1e-9) return 0;
  g = (sx * dy2 - dx2 * sy) / den;
  h = (dx1 * sy - sx * dy1) / den;
  a[0] = x1 - x0 + g * x1;
  a[1] = x3 - x0 + h * x3;
  a[2] = x0;
  a[3] = y1 - y0 + g * y1;
  a[4] = y3 - y0 + h * y3;
  a[5] = y0;
  a[6] = g;
  a[7] = h;
  a[8] = 1;
  det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
  if (fabs(det) < 1e-9) return 0;
  m[0] = a[4] * a[8] - a[5] * a[7];
  m[1] = a[2] * a[7] - a[1] * a[8];
  m[2] = a[1] * a[5] - a[2] * a[4];
  m[3] = a[5] * a[6] - a[3] * a[8];
  m[4] = a[0] * a[8] - a[2] * a[6];
  m[5] = a[2] * a[3] - a[0] * a[5];
  m[6] = a[3] * a[7] - a[4] * a[6];
  m[7] = a[1] * a[6] - a[0] * a[7];
  m[8] = a[0] * a[4] - a[1] * a[3];
  for (i = 0; i < 9; i++) m[i] /= det;
  return 1;
}
Img img_warp(const Img *s0, const float q[8], Rect clip, int fine) {
  double m[9];
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, ew, eh;
  int i, W, H;
  Img o, t = *s0;
  Rect r;
  for (i = 0; i < 4; i++) {
    x0 = fminf(x0, q[i * 2]);
    x1 = fmaxf(x1, q[i * 2]);
    y0 = fminf(y0, q[i * 2 + 1]);
    y1 = fmaxf(y1, q[i * 2 + 1]);
  }
  r = rect_and((Rect) {
    (int)floorf(CLAMP(x0, -1e5f, 1e5f)) - 1, (int)floorf(CLAMP(y0, -1e5f, 1e5f)) - 1, (int)(CLAMP(x1, -1e5f, 1e5f) - CLAMP(x0, -1e5f, 1e5f)) + 4, (int)(CLAMP(y1, -1e5f, 1e5f) - CLAMP(y0, -1e5f, 1e5f)) + 4
  }, clip);
  if (!s0->w || !s0->h || !solve(q, m)) r.w = r.h = 0;
  o = img_new(r.x, r.y, r.w, r.h, s0->ch, s0->def);
  if (EMPTY(r)) return o;
  ew = fmaxf(hypotf(q[2] - q[0], q[3] - q[1]), hypotf(q[4] - q[6], q[5] - q[7]));
  eh = fmaxf(hypotf(q[6] - q[0], q[7] - q[1]), hypotf(q[4] - q[2], q[5] - q[3]));
  W = s0->w;
  H = s0->h;
  if (fine) {
    if (ew < (float)W * .75f) W = MAX((int)roundf(ew), 1);
    if (eh < (float)H * .75f) H = MAX((int)roundf(eh), 1);
  }
  if (W != s0->w || H != s0->h) t = img_size(s0, W, H, 1);
  if (t.deep == 1 && fine) {
    uint16_t *a = img_join(&t), *b = xalloc(BYTES(&o) * 2);
    WarpJob_16 j = { a, b, W, H, 4, s0->def, 1, m, r };
    par(r.h, 16, warp_band_16, &j);
    free(a);
    img_split(&o, b);
  }
  else if (t.deep == 2 && fine) {
    uint8_t *a[2], *b[2];
    img_plates(&t, a);
    for (i = 0; i < 2; i++) {
      WarpJob j = { a[i], b[i] = xalloc(BYTES(&o)), W, H, 4, s0->def, 1, m, r };
      par(r.h, 16, warp_band, &j);
      free(a[i]);
    }
    img_unplate(&o, b);
  }
  else {
    WarpJob j = { t.d, o.d, W, H, s0->ch, s0->def, fine, m, r };
    par(r.h, 16, warp_band, &j);
  }
  if (t.d != s0->d) img_px_free(&t);
  return o;
}
static void quad_at(const float q[8], double a, double b, float *x, float *y) {    /* a point of the unit square in the quad */
  double x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7], sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3, dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2, den = dx1 * dy2 - dx2 * dy1, g = 0, h = 0, w;
  if (fabs(den) > 1e-9) {
    g = (sx * dy2 - dx2 * sy) / den;
    h = (dx1 * sy - sx * dy1) / den;
  }
  w = g * a + h * b + 1;
  if (fabs(w) < 1e-6) w = 1e-6;
  x0 = ((x1 - x0 + g * x1) * a + (x3 - x0 + h * x3) * b + x0) / w;
  y0 = ((y1 - y0 + g * y1) * a + (y3 - y0 + h * y3) * b + y0) / w;
  *x = (float)CLAMP(x0, -1e6, 1e6);
  *y = (float)CLAMP(y0, -1e6, 1e6);
}
int xform_begin(Doc *d, Xform *f) {
  Layer *l = doc_cur(d);
  int x, y;
  memset(f, 0, sizeof *f);
  doc_use(d);
  if (l && l->kind == L_PIXEL) img_deep(&l->px, d->deep);
  if (!l || l->lock == 2 || !HAS_PX(l) || (!l->px.w && l->kind != L_SMART) || !layer_shown(d, d->cur)) return 0;
  f->id = l->id;
  f->part = d->has_sel && (l->kind == L_PIXEL || l->kind == L_TEXT);
  f->src = img_dup(l->kind == L_SMART ? &l->smart->im : &l->px);
  if (f->part) {
    f->rest = img_dup(&l->px);
    f->msk = img_dup(&d->sel);
    for (y = 0; y < l->px.h; y++) for (x = 0; x < l->px.w; x++) {
        size_t i = ((size_t)y * (size_t)l->px.w + (size_t)x) * 4 + 3;
        int v = sel_at(d, l->px.x + x, l->px.y + y), a = l->px.d[i];
        v = (a * v + 127) / 255;
        set_alpha(&f->src, f->src.d + i - 3, v);
        set_alpha(&f->rest, f->rest.d + i - 3, a - v);
      }
    img_trim(&f->src);
    img_trim(&f->msk);
  } else if (l->has_mask) f->msk = img_dup(&l->mask);
  if (!f->part && l->kind != L_SMART) img_trim(&f->src);
  if (!f->src.w) {
    xform_end(d, f);
    return 0;
  }
  if (l->kind == L_SMART) memcpy(f->q, l->sq, sizeof f->q);
  else rect_quad(img_rect(&f->src), f->q);
  if (l->kind == L_SHAPE && (f->path = l->path)) f->path->ref++;
  memcpy(f->q0, f->q, sizeof f->q);
  f->on = 1;
  return 1;
}
static void xform_at(const Xform *f, double x, double y, float *ox, float *oy) {      /* where a point of the canvas goes */
  const float *q = f->q0;
  double m[9], w, a = 0, b = 0;
  if (q[0] == q[6] && q[2] == q[4] && q[1] == q[3] && q[5] == q[7] && q[2] != q[0] && q[5] != q[1]) {
    a = (x - q[0]) / (q[2] - q[0]);
    b = (y - q[1]) / (q[5] - q[1]);
  }
  else if (solve(q, m)) {
    w = m[6] * x + m[7] * y + m[8];
    if (fabs(w) < 1e-9) w = 1e-9;
    a = (m[0] * x + m[1] * y + m[2]) / w;
    b = (m[3] * x + m[4] * y + m[5]) / w;
  }
  quad_at(f->q, a, b, ox, oy);
}
static void quad_of(const Xform *f, const Img *m, float o[8]) {
  int i;
  for (i = 0; i < 4; i++) xform_at(f, m->x + (i == 1 || i == 2 ? m->w : 0), m->y + (i > 1 ? m->h : 0), &o[i * 2], &o[i * 2 + 1]);
}
static void over(Img *t, const Img *m) {                         /* m over t, which reaches at least as far and has the same depth */
  int y;
  for (y = 0; y < m->h; y++) {
    size_t at = (size_t)y * (size_t)m->w * 4;
    if (t->deep == 2) {
      uint8_t *k = xrealloc(NULL, (size_t)m->w * 16), *p = PX(t, m->x, m->y + y), *e = t->ex + (p - t->d);
      int i, n = m->w;
      for (i = 0; i < 2; i++) {
        ink_plate(p, e, n, i, k + i * n * 4);
        ink_plate(m->d + at, m->ex + at, n, i, k + (i + 2) * n * 4);
        blend_row(k + i * n * 4, k + (i + 2) * n * 4, n, BM_NORMAL, NULL, 255, 0, 0, 0);
      }
      ink_join(k, k + n * 4, (size_t)n, p, e);
      free(k);
    }
    else mix_row(t, m->x, m->y + y, m->w, m->d + at, m->ex ? m->ex + at : NULL, BM_NORMAL, NULL, 255, 0);
  }
}
void xform_apply(Doc *d, Xform *f, int fine) {
  Layer *l = NULL;
  int i;
  Img m;
  Rect all = fine ? wide(d) : canvas(d);
  for (i = 0; i < d->n; i++) if (d->l[i].id == f->id) l = &d->l[i];
  if (!l || !f->on) return;
  doc_use(d);
  layer_damage(d, l);
  if (l->kind == L_SHAPE) {
    if (f->path) {
      Path *p;
      path_drop(&l->path);
      l->path = f->path;
      f->path->ref++;
      p = path_own(&l->path, f->path->n);
      for (i = 0; i < p->n; i++) {
        Node *v = &p->v[i];
        const Node *s = &f->path->v[i];
        xform_at(f, s->x, s->y, &v->x, &v->y);
        xform_at(f, s->ix, s->iy, &v->ix, &v->iy);
        xform_at(f, s->ox, s->oy, &v->ox, &v->oy);
      }
    }
    shape_draw(d, l);
  }
  else if (l->kind == L_SMART && fine) {
    memcpy(l->sq, f->q, sizeof l->sq);
    smart_draw(d, l, 1);
  }
  else {
    m = img_warp(&f->src, f->q, all, fine);
    if (f->rest.d && f->rest.w) {
      Rect r = rect_or(img_rect(&m), img_rect(&f->rest));
      Img t = img_dup(&f->rest);
      img_cover(&t, r);
      if (fine || !t.deep) img_deep(&m, t.deep);
      else img_deep(&t, 0);
      over(&t, &m);
      img_free(&m);
      m = t;
    }
    img_take(&l->px, m);
  }
  if (!f->part && f->msk.d) {
    float q[8];
    Img k;
    quad_of(f, &f->msk, q);
    k = img_warp(&f->msk, q, all, fine);
    img_take(&l->mask, k);
  }
  if (fine) {
    if (l->kind == L_TEXT) l->kind = L_PIXEL;
    img_trim(&l->px);
    if (f->part && f->msk.d) {
      float q[8];
      Img k;
      quad_of(f, &f->msk, q);
      k = img_warp(&f->msk, q, canvas(d), 1);
      sel_combine(d, &k, SEL_NEW);
    }
  }
  layer_touch(d, l);
}
void xform_end(Doc *d, Xform *f) {
  (void)d;
  img_free(&f->src);
  img_free(&f->rest);
  img_free(&f->msk);
  path_drop(&f->path);
  f->on = 0;
}

/* ── clipboard ─────────────────────────────────────────────────────── */
Img copy_pixels(Doc *d, int merged) {
  Layer *l = doc_cur(d);
  Img m = img_new(0, 0, 0, 0, 4, 0);
  int x, y;
  if (merged) {
    img_free(&m);
    m = render_img(d, 0, d->n, 0, (Rect) {
      0, 0, d->w, d->h
    });
  }
  else if (l && l->px.w) {
    img_free(&m);
    m = img_dup(&l->px);
  }
  if (d->has_sel) for (y = 0; y < m.h; y++) for (x = 0; x < m.w; x++) {
        uint8_t *p = m.d + ((size_t)y * (size_t)m.w + (size_t)x) * 4 + 3;
        set_alpha(&m, p - 3, (*p * sel_at(d, m.x + x, m.y + y) + 127) / 255);
      }
  if (m.w) img_trim(&m);
  return m;
}
Layer *paste_pixels(Doc *d, const Img *m, const char *name) {
  Layer *l = layer_add(d, L_PIXEL, name);
  img_free(&l->px);
  l->px = img_dup(m);
  doc_use(d);
  img_deep(&l->px, d->deep);
  layer_touch(d, l);
  return l;
}

/* ── the whole document ────────────────────────────────────────────── */
static void resized(Doc *d, int w, int h) {
  d->w = w;
  d->h = h;
  free(d->comp);
  d->comp = xalloc((size_t)w * (size_t)h * 4);
  doc_dirty_all(d);
}
static void swap_px(Img *a, Img b) {
  b.def = a->def;
  img_take(a, b);
}
static void cut(Img *a, Rect r) {
  Rect q = rect_and(img_rect(a), r);
  if (a->d && (q.w != a->w || q.h != a->h)) img_window(a, q);
}
void doc_crop(Doc *d, Rect r) {
  int i;
  sel_none(d);
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    if (l->kind == L_PIXEL) cut(&l->px, r);
    if (l->has_mask) cut(&l->mask, r);
    shift(l, -r.x, -r.y);
    l->rev = ++d->ids;
  }
  path_map(&d->work, (float[]) {
    1, 0, (float)-r.x, 0, 1, (float)-r.y
  });
  resized(d, r.w, r.h);
}
int doc_trim(Doc *d) {
  Img m = img_new(0, 0, d->w, d->h, 4, 0);
  Rect r;
  int x, y, x0 = d->w, y0 = d->h, x1 = -1, y1 = -1, full;
  uint8_t c[4];
  doc_update(d);
  memcpy(m.d, d->comp, (size_t)d->w * (size_t)d->h * 4);
  memcpy(c, m.d, 4);
  for (y = 0; y < d->h; y++) for (x = 0; x < d->w; x++) {
      const uint8_t *p = PX(&m, x, y);
      if ((c[3] || p[3]) && memcmp(p, c, 4)) {
        x0 = MIN(x0, x);
        x1 = MAX(x1, x);
        y0 = MIN(y0, y);
        y1 = y;
      }
    }
  img_free(&m);
  if (x1 < 0) return 0;
  r = (Rect) {
    x0, y0, x1 - x0 + 1, y1 - y0 + 1
  };
  full = r.w == d->w && r.h == d->h;
  if (!full) doc_crop(d, r);
  return !full;
}
static void scale(Img *a, double sx, double sy, int mode) {
  int x0 = (int)floor(a->x * sx + .5), y0 = (int)floor(a->y * sy + .5), x1 = (int)floor((a->x + a->w) * sx + .5), y1 = (int)floor((a->y + a->h) * sy + .5);
  Img b;
  if (!a->d || !a->w || !a->h) return;
  b = img_size(a, MAX(x1 - x0, 1), MAX(y1 - y0, 1), mode);
  b.x = x0;
  b.y = y0;
  swap_px(a, b);
}
void doc_resize(Doc *d, int w, int h, int mode) {
  double sx = (double)w / d->w, sy = (double)h / d->h;
  int i, k;
  sel_none(d);
  doc_use(d);
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    if (l->has_mask) scale(&l->mask, sx, sy, mode);
    for (k = 0; k < FX_COUNT; k++) {
      l->fx[k].size *= (float)sqrt(sx * sy);
      l->fx[k].dist *= (float)sqrt(sx * sy);
    }
    l->text.x *= (float)sx;
    l->text.y *= (float)sy;
    l->text.size *= (float)sqrt(sx * sy);
    if (l->kind == L_TEXT && fabs(sx / sy - 1) < .02) text_draw(l);
    else if (l->kind == L_PIXEL || l->kind == L_TEXT) {
      scale(&l->px, sx, sy, mode);
      l->kind = L_PIXEL;
    }
    l->sh.width *= (float)sqrt(sx * sy);
    l->rev = ++d->ids;
    l->px.mod = 1;
  }
  vec_all(d, (float[]) {
    (float)sx, 0, 0, 0, (float)sy, 0
  });
  resized(d, w, h);
  for (i = 0; i < d->n; i++) vec_draw(d, &d->l[i]);
}
typedef struct {
  const uint8_t *s;
  uint8_t *d;
  int w, h, W, H, c, q, flip;
} TurnJob;
static void turn_band(void *v, int a, int b) {                    /* rows of 32 x 32 squares */
  TurnJob *J = v;
  int w = J->w, h = J->h, W = J->W, c = J->c, x, y, X, Y;
  long sx = 1, sy = 0, o = 0;      /* from pixel to pixel along a new row, and from row to row */
  if (J->q == 1) {
    sx = -w;
    sy = 1;
    o = (long)(h - 1) * w;
  }
  else if (J->q == 3) {
    sx = w;
    sy = -1;
    o = w - 1;
  }
  else if (J->q == 2) {
    sx = -1;
    sy = -w;
    o = (long)w * h - 1;
  }
  else {
    sy = w;
    if (J->flip == 1) {
      sx = -1;
      o = w - 1;
    }
    if (J->flip == 2) {
      sy = -w;
      o = (long)(h - 1) * w;
    }
  }
  for (Y = a * 32; Y < MIN(b * 32, J->H); Y += 32) for (X = 0; X < W; X += 32) for (y = Y; y < MIN(Y + 32, J->H); y++) {
        const uint8_t *s = J->s + (o + (long)y * sy + (long)X * sx) * c;
        uint8_t *d = J->d + ((size_t)y * (size_t)W + (size_t)X) * (size_t)c;
        int n = MIN(32, W - X);
        if (c == 4) for (x = 0; x < n; x++, s += sx * 4, d += 4) memcpy(d, s, 4);
        else for (x = 0; x < n; x++, s += sx) *d++ = *s;
      }
}
static void turn(Img *a, int q, int flip, int cw, int ch) {        /* q quarter turns to the right, or flip 1 left-right, 2 top-bottom, on a cw x ch canvas */
  int W = q & 1 ? a->h : a->w, H = q & 1 ? a->w : a->h;
  Img b;
  if (!a->d) return;
  b = *a;
  b.w = W;
  b.h = H;
  b.d = xrealloc(NULL, BYTES(a));
  b.ex = a->ex ? xrealloc(NULL, BYTES(a)) : NULL;
  {
    TurnJob j = { a->d, b.d, a->w, a->h, W, H, a->ch, q, flip };
    if (a->w && a->h) {
      par((H + 31) / 32, 1, turn_band, &j);
      if (a->ex) {
        j.s = a->ex;
        j.d = b.ex;
        par((H + 31) / 32, 1, turn_band, &j);
      }
    }
  }
  b.x = q == 1 ? ch - a->y - a->h : q == 2 || flip == 1 ? cw - a->x - a->w : q == 3 ? a->y : a->x;
  b.y = q == 1 ? a->x : q == 2 || flip == 2 ? ch - a->y - a->h : q == 3 ? cw - a->x - a->w : a->y;
  swap_px(a, b);
}
static void turn_all(Doc *d, int q, int flip) {
  int i;
  float W = (float)d->w, H = (float)d->h, m[6] = { 1, 0, 0, 0, 1, 0 };
  if (q == 1) {
    m[0] = 0;
    m[1] = -1;
    m[2] = H;
    m[3] = 1;
    m[4] = 0;
  }
  else if (q == 3) {
    m[0] = 0;
    m[1] = 1;
    m[3] = -1;
    m[4] = 0;
    m[5] = W;
  }
  if (q == 2 || flip == 1) {
    m[0] = -1;
    m[2] = W;
  }
  if (q == 2 || flip == 2) {
    m[4] = -1;
    m[5] = H;
  }
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    if (l->kind == L_TEXT) l->kind = L_PIXEL;
    turn(&l->px, q, flip, d->w, d->h);
    if (l->has_mask) turn(&l->mask, q, flip, d->w, d->h);
    l->rev = ++d->ids;
  }
  if (d->has_sel) turn(&d->sel, q, flip, d->w, d->h);
  vec_all(d, m);
  if (q & 1) resized(d, d->h, d->w);
  else doc_dirty_all(d);
  for (i = 0; i < d->n; i++) vec_draw(d, &d->l[i]);
  sel_changed(d);
}
void doc_rotate(Doc *d, int q) {
  turn_all(d, q & 3, 0);
}
void doc_flip(Doc *d, int v) {
  turn_all(d, 0, v ? 2 : 1);
}
void layer_flip(Doc *d, Layer *l, int v) {
  Rect r = img_rect(&l->px);
  int cw = 2 * r.x + r.w, ch = 2 * r.y + r.h;
  if (l->kind == L_TEXT) l->kind = L_PIXEL;
  layer_damage(d, l);
  vec_map(l, v ? (float[]) {
    1, 0, 0, 0, -1, (float)ch
  } : (float[]) {
    -1, 0, (float)cw, 0, 1, 0
  });
  turn(&l->px, 0, v ? 2 : 1, cw, ch);
  vec_draw(d, l);
  if (l->has_mask) turn(&l->mask, 0, v ? 2 : 1, cw, ch);
  layer_touch(d, l);
}
void doc_straighten(Doc *d, float deg) {
  float a = deg * PIf / 180, c = cosf(a), s = sinf(a);
  int W = MAX(MIN((int)ceilf(fabsf((float)d->w * c) + fabsf((float)d->h * s) - .01f), PH_MAX), 1), H = MAX(MIN((int)ceilf(fabsf((float)d->w * s) + fabsf((float)d->h * c) - .01f), PH_MAX), 1), i, k, z;
  sel_none(d);
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    doc_use(d);
    for (z = 0; z < 2; z++) {
      Img *m = z ? &l->mask : &l->px;
      float q[8];
      if (!m->d || !m->w || (z && !l->has_mask) || (!z && (l->kind == L_SMART || l->kind == L_SHAPE))) continue;
      for (k = 0; k < 4; k++) {
        float x = (float)(m->x + (k == 1 || k == 2 ? m->w : 0)) - (float)d->w / 2, y = (float)(m->y + (k > 1 ? m->h : 0)) - (float)d->h / 2;
        q[k * 2] = x * c - y * s + (float)W / 2;
        q[k * 2 + 1] = x * s + y * c + (float)H / 2;
      }
      swap_px(m, img_warp(m, q, (Rect) {
        -W, -H, 3 * W, 3 * H
      }, 1));
    }
    if (l->kind == L_TEXT) l->kind = L_PIXEL;
    l->rev = ++d->ids;
  }
  {
    float X = (float)d->w / 2, Y = (float)d->h / 2;
    vec_all(d, (float[]) {
      c, -s, (float)W / 2 - X * c + Y * s, s, c, (float)H / 2 - X * s - Y * c
    });
  }
  resized(d, W, H);
  for (i = 0; i < d->n; i++) vec_draw(d, &d->l[i]);
}
void doc_auto(Doc *d, Layer *l, int kind) {
  int h[4][256] = { { 0 } }, k, i, x, y;
  Img *m = &l->px;
  Adj a;
  long n = 0, s;
  if (l->kind != L_PIXEL) return;
  d->on_mask = 0;
  doc_use(d);
  img_deep(m, d->deep);
  for (y = 0; y < m->h; y++) for (x = 0; x < m->w; x++) {
      const uint8_t *p = m->d + ((size_t)y * (size_t)m->w + (size_t)x) * 4;
      if (p[3] < 8 || sel_at(d, m->x + x, m->y + y) < 128) continue;
      h[1][p[0]]++;
      h[2][p[1]]++;
      h[3][p[2]]++;
      h[0][(p[0] * 77 + p[1] * 151 + p[2] * 28) >> 8]++;
      n++;
    }
  if (!n) return;
  if (kind == 2) {
    uint8_t t[256];
    long c = 0;
    for (i = 0; i < 256; i++) {
      c += h[0][i];
      t[i] = (uint8_t)(c * 255 / n);
    }
    for (y = 0; y < m->h; y++) for (x = 0; x < m->w; x++) {
        uint8_t *p = m->d + ((size_t)y * (size_t)m->w + (size_t)x) * 4;
        int v = sel_at(d, m->x + x, m->y + y);
        {
          float f[4];
          if (!v || !p[3]) continue;
          px_get(m, p, f);
          for (k = 0; k < 3; k++) {
            int b = MIN((int)f[k], 254);
            float g = f[k] - (float)b, w = (float)t[b] * (1 - g) + (float)t[b + 1] * g;
            f[k] += (w - f[k]) * (float)v / 255;
          }
          px_put(m, p, f);
        }
      }
    layer_touch(d, l);
    return;
  }
  adj_init(&a, OP_LEVELS);
  for (k = kind ? 0 : 1; k < (kind ? 1 : 4); k++) {
    int lo = 0, hi = 255;
    for (s = 0; lo < 254 && (s += h[k][lo]) <= n / 1000; lo++) {} for (s = 0; hi > lo + 1 && (s += h[k][hi]) <= n / 1000; hi--) {} a.p[k * 5] = (float)lo;
    a.p[k * 5 + 2] = (float)hi;
  }
  layer_op(d, l, &a);
}

/* ═══ fonts of the system or of the application, and type layers ═══ */
unsigned char *(*font_resource)(const char *, size_t *);
unsigned char *(*font_role)(int, size_t *);
/* Every family: regular and bold files, best first; "name#n" picks a face of a collection. */
static const char *const fam[][3] = {
  {"ゴシック", "ヒラギノ角ゴシック W3.ttc|YuGothM.ttc|YuGothR.ttc|meiryo.ttc|msgothic.ttc|NotoSansCJK-Regular.ttc|NotoSansCJKjp-Regular.otf|NotoSansJP-Regular.ttf|NotoSansJP-Regular.otf|ipaexg.ttf|ipagp.ttf|TakaoPGothic.ttf|VL-PGothic-Regular.ttf|DroidSansFallbackFull.ttf|DroidSansFallback.ttf|CJK-Regular.ttf", "ヒラギノ角ゴシック W7.ttc|YuGothB.ttc|meiryob.ttc|NotoSansCJK-Bold.ttc|NotoSansCJKjp-Bold.otf|NotoSansJP-Bold.ttf"},
  {"極太ゴシック", "ヒラギノ角ゴシック W9.ttc|YuGothB.ttc|meiryob.ttc|NotoSansCJK-Black.ttc|NotoSansCJK-Bold.ttc|NotoSansJP-Bold.ttf", ""},
  {"丸ゴシック", "ヒラギノ丸ゴ ProN W4.ttc|HGRSMP.TTF|MPLUSRounded1c-Regular.ttf|rounded-mplus-1p-regular.ttf", ""},
  {"明朝", "ヒラギノ明朝 ProN.ttc|yumin.ttf|msmincho.ttc|NotoSerifCJK-Regular.ttc|NotoSerifCJKjp-Regular.otf|NotoSerifJP-Regular.ttf|NotoSerifJP-Regular.otf|ipaexm.ttf|ipamp.ttf|TakaoPMincho.ttf|BIZUDPMincho-Regular.ttf", "ヒラギノ明朝 ProN.ttc#2|yumindb.ttf|NotoSerifCJK-Bold.ttc|NotoSerifCJKjp-Bold.otf|NotoSerifJP-Bold.ttf"},
  {"Arial", "Arial.ttf|LiberationSans-Regular.ttf|Arimo-Regular.ttf|DejaVuSans.ttf|NotoSans-Regular.ttf|Roboto-Regular.ttf|Inter-Regular.ttf", "Arial Bold.ttf|arialbd.ttf|LiberationSans-Bold.ttf|Arimo-Bold.ttf|DejaVuSans-Bold.ttf|NotoSans-Bold.ttf|Roboto-Bold.ttf"},
  {"Arial Black", "Arial Black.ttf|ariblk.ttf|Roboto-Black.ttf", ""}, {"Impact", "Impact.ttf", ""},
  {"Verdana", "Verdana.ttf|DejaVuSans.ttf", "Verdana Bold.ttf|verdanab.ttf|DejaVuSans-Bold.ttf"},
  {"Times New Roman", "Times New Roman.ttf|times.ttf|LiberationSerif-Regular.ttf|Tinos-Regular.ttf|DejaVuSerif.ttf|NotoSerif-Regular.ttf|BIZUDPMincho-Regular.ttf", "Times New Roman Bold.ttf|timesbd.ttf|LiberationSerif-Bold.ttf|DejaVuSerif-Bold.ttf|NotoSerif-Bold.ttf"},
  {"Georgia", "Georgia.ttf|DejaVuSerif.ttf", "Georgia Bold.ttf|georgiab.ttf|DejaVuSerif-Bold.ttf"},
  {"Courier New", "Courier New.ttf|cour.ttf|LiberationMono-Regular.ttf|DejaVuSansMono.ttf|DroidSansMono.ttf|FiraCode-Regular.ttf", "Courier New Bold.ttf|courbd.ttf|LiberationMono-Bold.ttf|DejaVuSansMono-Bold.ttf"},
  {"Comic Sans MS", "Comic Sans MS.ttf|comic.ttf", "Comic Sans MS Bold.ttf|comicbd.ttf"}, {"Trebuchet MS", "Trebuchet MS.ttf|trebuc.ttf", "Trebuchet MS Bold.ttf|trebucbd.ttf"},
};
const char *const font_list[] = { "ゴシック", "極太ゴシック", "丸ゴシック", "明朝", "Arial", "Arial Black", "Impact", "Verdana", "Times New Roman", "Georgia", "Courier New", "Comic Sans MS", "Trebuchet MS", NULL };

static char **g_ff;
static int g_nff = -1;
#ifndef _WIN32
static void scan(const char *dir, int depth) {
  DIR *h = opendir(dir);
  struct dirent *e;
  char p[1024];
  if (!h) return;
  while ((e = readdir(h)) && g_nff < 20000) {
    const char *x = strrchr(e->d_name, '.');
    if (e->d_name[0] == '.' || snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
    if (x && (!strcasecmp(x, ".ttf") || !strcasecmp(x, ".ttc") || !strcasecmp(x, ".otf"))) {
      if (g_nff % 256 == 0) g_ff = xrealloc(g_ff, sizeof *g_ff * (size_t)(g_nff + 256));
      g_ff[g_nff] = xalloc(strlen(p) + 1);
      strcpy(g_ff[g_nff++], p);
    }
    else if (depth > 0) scan(p, depth - 1);
  }
  closedir(h);
}
#endif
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
    const char *h = getenv("HOME");
    g_nff = 0;
    scan("/usr/share/fonts", 6);
    scan("/usr/local/share/fonts", 6);
    if (h) {
      snprintf(p, sizeof p, "%s/.local/share/fonts", h);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/.fonts", h);
      scan(p, 4);
      snprintf(p, sizeof p, "%s/Library/Fonts", h);
      scan(p, 2);
    }
  }
  for (i = 0; i < g_nff; i++) if (!strcasecmp(strrchr(g_ff[i], '/') + 1, name) && (d = file_read(g_ff[i], n))) return d;
#endif
  if (font_resource) {
    snprintf(p, sizeof p, "fonts/%s", name);
    if ((d = font_resource(p, n))) return d;
  }
  return NULL;
}
typedef struct {
  stbtt_fontinfo f;
  int ok;
  float em, asc, desc;
  char key[200];
} Face;
static Face *g_face[128];
static int g_nface;
static Face *face_add(const char *key, unsigned char *d, int idx) {
  Face *f;
  int a, e, g, off;
  if (g_nface == COUNT(g_face)) {
    free(d);
    return NULL;
  }
  f = g_face[g_nface++] = xalloc(sizeof *f);
  snprintf(f->key, sizeof f->key, "%s", key);
  if (!d) return f;
  off = stbtt_GetFontOffsetForIndex(d, idx);
  if (off < 0) off = stbtt_GetFontOffsetForIndex(d, 0);
  if (off >= 0 && stbtt_InitFont(&f->f, d, off)) {
    f->ok = 1;
    f->em = stbtt_ScaleForMappingEmToPixels(&f->f, 1);
    stbtt_GetFontVMetrics(&f->f, &a, &e, &g);
    f->asc = (float)a * f->em;
    f->desc = (float)-e * f->em;
  }
  else free(d);
  return f;
}
static Face *first(const char *list) {
  char k[200], *h;
  const char *e;
  int i, idx;
  for (; *list; list = *e ? e + 1 : e) {
    size_t n;
    Face *f = NULL;
    e = list + strcspn(list, "|");
    n = (size_t)(e - list);
    if (n >= sizeof k) continue;
    memcpy(k, list, n);
    k[n] = 0;
    for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, k)) f = g_face[i];
    if (!f) {
      char q[200];
      size_t len;
      strcpy(q, k);
      idx = 0;
      if ((h = strrchr(q, '#'))) {
        idx = atoi(h + 1);
        *h = 0;
      }
      f = face_add(k, load_named(q, &len), idx);
    }
    if (f && f->ok) return f;
  }
  return NULL;
}
static Face *role(int r) {
  char k[16];
  int i;
  size_t n;
  Face *f;
  snprintf(k, sizeof k, "role:%d", r);
  for (i = 0; i < g_nface; i++) if (!strcmp(g_face[i]->key, k)) return g_face[i]->ok ? g_face[i] : NULL;
  if (!font_role) return NULL;
  f = face_add(k, font_role(r, &n), 0);
  return f && f->ok ? f : NULL;
}
typedef struct {
  Face *f[7];
  int n, fake;
} Set;                 /* fallbacks in order; fake: thicken the outlines */
static void add(Set *s, Face *f) {
  int i;
  if (!f) return;
  for (i = 0; i < s->n; i++) if (s->f[i] == f) return;
  if (s->n < 7) s->f[s->n++] = f;
}
static Set set_for(const Text *t) {
  static struct {
    char name[64];
    int bold;
    Set s;
  } cache[32];
  static int nc;
  int i, k = -1;
  Set s;
  Face *b = NULL;
  memset(&s, 0, sizeof s);
  for (i = 0; i < nc; i++) if (cache[i].bold == t->bold && !strcmp(cache[i].name, t->font)) return cache[i].s;
  for (i = 0; i < COUNT(fam); i++) if (!strcmp(fam[i][0], t->font)) k = i;
  if (k >= 0) {
    if (t->bold && (b = first(fam[k][2]))) add(&s, b);
    if (!b) {
      add(&s, first(fam[k][1]));
      s.fake = t->bold;
    }
  }
  else {
    char q[300];
    if (*t->font && !strpbrk(t->font, "/\\|#")) {
      snprintf(q, sizeof q, "%.60s.ttf|%.60s.otf|%.60s.ttc", t->font, t->font, t->font);
      add(&s, first(q));
    }
    s.fake = t->bold;
  }
  if (t->bold) add(&s, first(fam[0][2]));
  add(&s, first(fam[0][1]));
  add(&s, role(2));
  add(&s, first(fam[4][1]));
  if (!s.n) add(&s, role(0));
  if (!s.n) add(&s, first("Inter-Regular.ttf|FiraCode-Regular.ttf"));
  if (nc < 32) {
    snprintf(cache[nc].name, 64, "%s", t->font);
    cache[nc].bold = t->bold;
    cache[nc++].s = s;
  }
  return s;
}
static float glyph(const Set *s, int cp, Face **f, int *g) {       /* advance in ems */
  int i, a, l;
  *g = 0;
  *f = NULL;
  if (!s->n) return .5f;
  for (i = 0; i < s->n; i++) if ((*g = stbtt_FindGlyphIndex(&s->f[i]->f, cp))) break;
  *f = s->f[i == s->n ? 0 : i];
  stbtt_GetGlyphHMetrics(&(*f)->f, *g, &a, &l);
  return (float)a * (*f)->em;
}
void text_init(Text *t) {
  memset(t, 0, sizeof *t);
  strcpy(t->font, "ゴシック");
  t->size = 72;
  t->lead = 125;
  t->color = 0;
}

typedef void (*Visit)(void *u, const Text *t, Face *f, int g, float x, float y, int byte, int cp, float adv);
static void walk(const Text *t, Visit v, void *u) {              /* also calls for the end of every line, with cp 0 */
  Set s = set_for(t);
  const char *p = t->s, *e, *q;
  float y = t->y;
  for (;; p = e + 1, y += t->size * t->lead / 100) {
    float w = 0, x;
    Face *f;
    int g, c;
    e = p + strcspn(p, "\n");
    for (q = p; q < e;) {
      c = u8_get(&q);
      w += glyph(&s, c, &f, &g) * t->size + t->track * t->size / 1000;
    }
    x = t->x - (t->align == 1 ? w / 2 : t->align == 2 ? w : 0);
    for (q = p; q < e;) {
      int at = (int)(q - t->s);
      float a;
      c = u8_get(&q);
      a = glyph(&s, c, &f, &g) * t->size + t->track * t->size / 1000;
      v(u, t, f, g, x, y, at, c, a);
      x += a;
    }
    v(u, t, NULL, 0, x, y, (int)(e - t->s), 0, 0);
    if (!*e) break;
  }
}
typedef struct {
  float x0, y0, x1, y1;
  Img *m;
  int fake;
} Draw;
static void measure(void *u, const Text *t, Face *f, int g, float x, float y, int b, int c, float a) {
  Draw *d = u;
  float k = t->size;
  (void)g;
  (void)b;
  (void)c;
  d->x0 = fminf(d->x0, x - k * .35f);
  d->x1 = fmaxf(d->x1, x + a + k * .45f);
  d->y0 = fminf(d->y0, y - k * (f ? fmaxf(f->asc, 1) : 1) - 2);
  d->y1 = fmaxf(d->y1, y + k * (f ? fmaxf(f->desc, .4f) : .4f) + 2);
}
static void render(void *u, const Text *t, Face *f, int g, float x, float y, int b, int cp, float a) {
  Draw *d = u;
  stbtt_vertex *v = NULL;
  int n, i, x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), X, Y;
  float s;
  stbtt__bitmap bm;
  Img *m = d->m;
  (void)a;
  (void)b;
  if (!f || cp <= 32 || (n = stbtt_GetGlyphShape(&f->f, g, &v)) <= 0) return;
  s = f->em * t->size;
  for (i = 0; i < n; i++) {
    short *q[3][2] = { {&v[i].x, &v[i].y}, {&v[i].cx, &v[i].cy}, {&v[i].cx1, &v[i].cy1} };
    int k, kn = v[i].type == STBTT_vcurve ? 2 : v[i].type == STBTT_vcubic ? 3 : 1;
    for (k = 0; k < kn; k++) {
      if (t->italic) *q[k][0] = (short)CLAMP(*q[k][0] + *q[k][1] * .21f, -32000, 32000);
      x0 = MIN(x0, *q[k][0]);
      x1 = MAX(x1, *q[k][0]);
      y0 = MIN(y0, *q[k][1]);
      y1 = MAX(y1, *q[k][1]);
    }
  }
  { float ox = x - (float)m->x, oy = y - (float)m->y, fx = ox - floorf(ox), fy = oy - floorf(oy);
    int px = (int)floorf(ox), py = (int)floorf(oy), l = (int)floorf((float)x0 * s) - 1, r = (int)ceilf((float)x1 * s) + 2, tp = (int)floorf(-(float)y1 * s) - 1, bt = (int)ceilf(-(float)y0 * s) + 2;
    bm.w = r - l;
    bm.h = bt - tp;
    bm.stride = bm.w;
    if (bm.w > 0 && bm.h > 0 && (double)bm.w * bm.h < 1e8) {
      bm.pixels = xalloc((size_t)bm.w * (size_t)bm.h);
      stbtt_Rasterize(&bm, .3f, v, n, s, s, fx, fy, l, tp, 1, NULL);
      for (Y = 0; Y < bm.h; Y++) for (X = 0; X < bm.w; X++) {
          int c = bm.pixels[Y * bm.stride + X], U = X + l + px, V = Y + tp + py;
          uint8_t *o;
          if (!c || U < 0 || V < 0 || U >= m->w || V >= m->h) continue;
          o = m->d + (size_t)V * (size_t)m->w + (size_t)U;
          *o = (uint8_t)MIN(*o + c, 255);
        }
      free(bm.pixels);
    }
  }
  stbtt_FreeShape(&f->f, v);
}
void text_draw(Layer *l) {
  const Text *t = &l->text;
  Draw d = { 1e9f, 1e9f, -1e9f, -1e9f, NULL, 0 };
  Img m, o;
  size_t i, n;
  walk(t, measure, &d);
  d.x0 = CLAMP(d.x0, -20000, 20000);
  d.y0 = CLAMP(d.y0, -20000, 20000);
  d.x1 = CLAMP(d.x1, d.x0, d.x0 + 20000);
  d.y1 = CLAMP(d.y1, d.y0, d.y0 + 20000);
  if ((double)(d.x1 - d.x0) * (d.y1 - d.y0) > PH_MAXPIX) d.y1 = d.y0 + (float)(PH_MAXPIX / (d.x1 - d.x0));
  m = img_new((int)floorf(d.x0), (int)floorf(d.y0), (int)(d.x1 - d.x0) + 2, (int)(d.y1 - d.y0) + 2, 1, 0);
  d.m = &m;
  walk(t, render, &d);
  if (set_for(t).fake) grow_mask(m.d, m.w, m.h, fmaxf(t->size * .018f, .3f), 0);
  img_trim(&m);
  o = img_new(m.x, m.y, m.w, m.h, 4, 0);
  n = (size_t)m.w * (size_t)m.h;
  for (i = 0; i < n; i++) {
    uint8_t *p = o.d + i * 4;
    p[0] = (uint8_t)(t->color >> 16);
    p[1] = (uint8_t)(t->color >> 8);
    p[2] = (uint8_t)t->color;
    p[3] = m.d[i];
  }
  img_take(&l->px, o);
  img_free(&m);
}
static void outline(void *u, const Text *t, Face *f, int g, float x, float y, int b, int cp, float a) {
  Path **p = u;
  stbtt_vertex *v = NULL;
  int n, i;
  float s, X, Y;
  Node *k;
  (void)a;
  (void)b;
  if (!f || cp <= 32 || (n = stbtt_GetGlyphShape(&f->f, g, &v)) <= 0 || (*p && (*p)->n > 100000)) return;
  s = f->em * t->size;
#define GX(q, r) (x + ((float)(q) + (t->italic ? (float)(r) * .21f : 0)) * s)
#define GY(r) (y - (float)(r) * s)
  for (i = 0; i < n; i++) {
    X = GX(v[i].x, v[i].y);
    Y = GY(v[i].y);
    if (v[i].type == STBTT_vmove) {
      path_add(p, X, Y, 1, 1);
      continue;
    }
    k = &(*p)->v[(*p)->n - 1];
    if (v[i].type == STBTT_vcurve) {
      float qx = GX(v[i].cx, v[i].cy), qy = GY(v[i].cy);
      k->ox = k->x + (qx - k->x) * 2 / 3;
      k->oy = k->y + (qy - k->y) * 2 / 3;
      k = path_add(p, X, Y, 0, 0);
      k->ix = X + (qx - X) * 2 / 3;
      k->iy = Y + (qy - Y) * 2 / 3;
    }
    else if (v[i].type == STBTT_vcubic) {
      k->ox = GX(v[i].cx, v[i].cy);
      k->oy = GY(v[i].cy);
      k = path_add(p, X, Y, 0, 0);
      k->ix = GX(v[i].cx1, v[i].cy1);
      k->iy = GY(v[i].cy1);
    }
    else path_add(p, X, Y, 0, 0);
    if (i + 1 == n || v[i + 1].type == STBTT_vmove) {            /* the last point lies on the first */
      Path *q = *p;
      int e = q->n - 1, c, z;
      path_range(q, e, &c, &z);
      if (e > c && fabsf(q->v[e].x - q->v[c].x) < .01f && fabsf(q->v[e].y - q->v[c].y) < .01f) {
        q->v[c].ix = q->v[e].ix;
        q->v[c].iy = q->v[e].iy;
        path_own(p, e);
      }
    }
  }
#undef GX
#undef GY
  stbtt_FreeShape(&f->f, v);
}
Path *path_text(const Text *t) {
  Path *p = NULL;
  walk(t, outline, &p);
  return p;
}
typedef struct {
  int byte;
  float x, y, hx, hy, best;
  int hit;
} Car;
static void car(void *u, const Text *t, Face *f, int g, float x, float y, int b, int c, float a) {
  Car *k = u;
  (void)t;
  (void)f;
  (void)g;
  (void)c;
  (void)a;
  if (b <= k->byte) {
    k->x = x;
    k->y = y;
  }
}
static void hit(void *u, const Text *t, Face *f, int g, float x, float y, int b, int c, float a) {
  Car *k = u;
  float dy = fabsf(y - t->size * .35f - k->hy), e;
  (void)f;
  (void)g;
  (void)c;
  (void)a;
  e = floorf(dy / fmaxf(t->size * t->lead / 200, 1)) * 1e6f + fabsf(x - k->hx);
  if (e < k->best) {
    k->best = e;
    k->hit = b;
  }
}
void text_caret(const Text *t, int byte, float *x, float *y0, float *y1) {
  Car k = { byte, t->x, t->y, 0, 0, 0, 0 };
  walk(t, car, &k);
  *x = k.x;
  *y0 = k.y - t->size * .9f;
  *y1 = k.y + t->size * .2f;
}
int text_hit(const Text *t, float x, float y) {
  Car k = { 0, 0, 0, x, y, 1e30f, 0 };
  walk(t, hit, &k);
  return k.hit;
}

/* ═══ reading and writing: .bph (everything), .psd / .psb, and the flat picture formats ═══ */
static FILE *open8(const char *path, const char *mode) {
#ifdef _WIN32
  wchar_t w[1024], m[8];
  int i;
  for (i = 0; mode[i] && i < 7; i++) m[i] = (wchar_t)mode[i];
  m[i] = 0;
  return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024) ? _wfopen(w, m) : NULL;
#else
  return fopen(path, mode);
#endif
}
unsigned char *file_read(const char *path, size_t *n) {
  FILE *f = open8(path, "rb");
  long len;
  unsigned char *p = NULL;
  *n = 0;
  if (!f) return NULL;
  if (!fseek(f, 0, SEEK_END) && (len = ftell(f)) >= 0 && len < 0x7FFFFFF0 && !fseek(f, 0, SEEK_SET) && (p = malloc((size_t)len + 1))) {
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
int file_write(const char *path, const void *p, size_t n) {       /* beside the old file first: a full disk must not cost the picture */
  char t[1100];
  FILE *f;
  int ok;
  if (snprintf(t, sizeof t, "%s.part", path) >= (int)sizeof t || !(f = open8(t, "wb"))) return 0;
  ok = fwrite(p, 1, n, f) == n;
  ok = !fclose(f) && ok;
#ifdef _WIN32
  {
    wchar_t a[1100], b[1100];
    MultiByteToWideChar(CP_UTF8, 0, t, -1, a, 1100);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, b, 1100);
    if (ok) ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(a);
  }
#else
  if (ok) ok = !rename(t, path);
  if (!ok) remove(t);
#endif
  return ok;
}
void file_remove(const char *path) {
#ifdef _WIN32
  wchar_t w[1100];
  if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100)) DeleteFileW(w);
#else
  remove(path);
#endif
}
const char *path_ext(const char *p) {
  const char *e = NULL;
  for (; *p; p++) if (*p == '.') e = p + 1;
    else if (*p == '/' || *p == '\\') e = NULL;
  return e ? e : p;
}
static int ext_is(const char *a, const char *b) {
  for (; *a && *b; a++, b++) if ((*a | 32) != *b) return 0;
  return *a == *b;
}
static void lose(Doc *d, const char *what) {
  size_t n = strlen(d->lost);
  if (!strstr(d->lost, what) && n + strlen(what) + 8 < sizeof d->lost) {
    if (n) strcat(d->lost, "、");
    strcat(d->lost, what);
  }
}

/* ── reader and writer, big-endian ─────────────────────────────────── */
typedef struct {
  const uint8_t *p;
  size_t n, i;
  int bad;
} Rd;
static const uint8_t *take(Rd *r, size_t n) {
  const uint8_t *p = r->p + r->i;
  if (n > r->n - r->i) {
    r->bad = 1;
    r->i = r->n;
    return NULL;
  }
  r->i += n;
  return p;
}
static uint32_t r1(Rd *r) {
  const uint8_t *p = take(r, 1);
  return p ? p[0] : 0;
}
static uint32_t r2(Rd *r) {
  const uint8_t *p = take(r, 2);
  return p ? (uint32_t)p[0] << 8 | p[1] : 0;
}
static uint32_t r4(Rd *r) {
  const uint8_t *p = take(r, 4);
  return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}
static int rs2(Rd *r) {
  return (int16_t)r2(r);
}
static float rf4(Rd *r) {
  union {
    uint32_t u;
    float f;
  } v;
  v.u = r4(r);
  return isfinite(v.f) ? v.f : 0;
}
static float rfc(Rd *r, float lo, float hi) {
  float v = rf4(r);
  return CLAMP(v, lo, hi);
}
static size_t rlen(Rd *r, int big) {
  if (big) {
    uint32_t h = r4(r);
    size_t l = r4(r);
    if (h) {
      r->bad = 1;
      return 0;
    }
    return l;
  }
  return r4(r);
}
static Rd sub(Rd *r, size_t n) {
  Rd s = { NULL, 0, 0, 0 };
  const uint8_t *p = take(r, n);
  if (p) {
    s.p = p;
    s.n = n;
  }
  else {
    s.p = r->p;
    s.bad = 1;
  }
  return s;
}
static void w1(Buf *b, int v) {
  char c = (char)v;
  buf_add(b, &c, 1);
}
static void w2(Buf *b, int v) {
  w1(b, v >> 8);
  w1(b, v);
}
static void w4(Buf *b, uint32_t v) {
  w2(b, (int)(v >> 16));
  w2(b, (int)(v & 0xFFFF));
}
static void wf(Buf *b, float f) {
  union {
    uint32_t u;
    float f;
  } v;
  v.f = f;
  w4(b, v.u);
}
static void wput4(Buf *b, size_t at, uint32_t v) {
  b->p[at] = (char)(v >> 24);
  b->p[at + 1] = (char)(v >> 16);
  b->p[at + 2] = (char)(v >> 8);
  b->p[at + 3] = (char)v;
}

/* ── .bph: our own format ──────────────────────────────────────────── */
static int unwords(const uint8_t *s, size_t n, uint8_t *o, size_t want) {
  size_t i = 0, k = 0, end = want & ~(size_t)3;
  while (k < end) {
    size_t c, j;
    if (i + 6 > n) return 0;
    c = (size_t)(s[i] << 8 | s[i + 1]);
    i += 2;
    if (!(c & 32767) || (c & 32767) * 4 > end - k) return 0;
    if (c & 32768) {
      for (j = c & 32767; j--; k += 4) memcpy(o + k, s + i, 4);
      i += 4;
    }
    else {
      if (c * 4 > n - i) return 0;
      memcpy(o + k, s + i, c * 4);
      i += c * 4;
      k += c * 4;
    }
  }
  if (n - i != want - k) return 0;
  memcpy(o + k, s + i, want - k);
  return 1;
}
/* The squares of the history serve for files as well: small enough, and very quick. */
typedef struct {
  const Img *a;
  Tile **t;
  int nx, ny;
} SaveJob;
static void save_band(void *v, int k, int b) {
  SaveJob *J = v;
  const Img *a = J->a;
  uint8_t *tmp = xrealloc(NULL, PACK_MAX);
  for (; k < b; k++) {
    int n = J->nx * J->ny, p = k / n, i = k % n % J->nx, j = k % n / J->nx, c = p ? 4 : a->ch;
    J->t[k] = tile_new((p ? a->ex : a->d) + ((size_t)(j * TS) * (size_t)a->w + (size_t)(i * TS)) * (size_t)c, (size_t)a->w * (size_t)c, MIN(TS, a->w - i * TS), MIN(TS, a->h - j * TS), c, tmp);
  }
  free(tmp);
}
static void wimg(Buf *b, const Img *a, int quick) {
  SaveJob j = { a, NULL, (a->w + TS - 1) / TS, (a->h + TS - 1) / TS };
  int k, n = j.nx * j.ny * (a->ex ? 2 : 1), pre;
  size_t tot = 0;
  const Tiles *h = a->t;
  (void)quick;
  w4(b, (uint32_t)a->x);
  w4(b, (uint32_t)a->y);
  w4(b, (uint32_t)a->w);
  w4(b, (uint32_t)a->h);
  w1(b, a->ch | 64);
  w1(b, a->def);
  w1(b, a->ex ? a->deep : 0);
  if (!n || !a->d) return;
  pre = h && !a->mod && h->w == a->w && h->h == a->h && h->ch == a->ch && h->deep == (a->ex ? a->deep : 0);      /* the last step already has them */
  if (!pre) {
    j.t = xalloc(sizeof *j.t * (size_t)n);
    par(n, 1, save_band, &j);
  }
  for (k = 0; k < n; k++) {
    const Tile *t = pre ? h->t[k] : j.t[k];
    tot += t->size;
  }
  buf_room(b, tot);
  for (k = 0; k < n; k++) {
    const Tile *t = pre ? h->t[k] : j.t[k];
    size_t z = t->size - sizeof(Tile);
    w4(b, (uint32_t)(t->uni ? 1 : t->n ? 2 : 0) << 30 | (uint32_t)z);
    buf_add(b, t->d, z);
    if (!pre) free(j.t[k]);
  }
  free(j.t);
}
typedef struct {
  Img *a;
  const uint8_t **p;
  uint32_t *n;
  int nx, ny, bad;
} LoadJob;
static void load_band(void *v, int k, int b) {
  LoadJob *J = v;
  Img *a = J->a;
  for (; k < b; k++) {
    int n = J->nx * J->ny, p = k / n, i = k % n % J->nx, j = k % n / J->nx, c = p ? 4 : a->ch, w = MIN(TS, a->w - i * TS), h = MIN(TS, a->h - j * TS), y;
    size_t st = (size_t)a->w * (size_t)c, row = (size_t)w * (size_t)c, z = J->n[k] & 0x3FFFFFFF, x;
    uint8_t *d = (p ? a->ex : a->d) + (size_t)j * TS * st + (size_t)(i * TS * c);
    int kind = (int)(J->n[k] >> 30);
    if (kind == 2 ? !unpack_tile(J->p[k], z, d, st, w, h, c) : z != (kind ? (size_t)c : row * (size_t)h)) {
      J->bad = 1;
      continue;
    }
    if (kind != 2) for (y = 0; y < h; y++, d += st) {
        if (!kind) memcpy(d, J->p[k] + (size_t)y * row, row);
        else for (x = 0; x < row; x += (size_t)c) memcpy(d + x, J->p[k], (size_t)c);
      }
  }
}
static int rimg_tiles(Rd *r, Img *a) {                           /* a: everything but the pixels */
  LoadJob j = { a, NULL, NULL, (a->w + TS - 1) / TS, (a->h + TS - 1) / TS, 0 };
  int k, n, deep = (int)r1(r);
  n = j.nx * j.ny * (deep ? 2 : 1);
  if (r->bad || deep > 2 || (deep && a->ch != 4) || (size_t)n * 5 > r->n - r->i) return 0;
  j.p = xalloc(sizeof *j.p * (size_t)n);
  j.n = xalloc(sizeof *j.n * (size_t)n);
  for (k = 0; k < n; k++) {
    j.n[k] = r4(r);
    j.p[k] = take(r, j.n[k] & 0x3FFFFFFF);
    if (r->bad) {
      free(j.p);
      free(j.n);
      return 0;
    }
  }
  *a = img_new(a->x, a->y, a->w, a->h, a->ch, a->def);
  if (deep) {
    a->ex = xalloc(BYTES(a));
    a->deep = deep;
  }
  par(n, 1, load_band, &j);
  free(j.p);
  free(j.n);
  if (j.bad) {
    img_free(a);
    return 0;
  }
  return 1;
}
static int rimg(Rd *r, Img *a, int want) {
  int x = (int)r4(r), y = (int)r4(r), w = (int)r4(r), h = (int)r4(r), ch = (int)r1(r), def = (int)r1(r), got, tiles = ch >> 6 & 1;
  size_t n = tiles ? 0 : r4(r), i, px, c;
  const uint8_t *z = take(r, n);
  uint8_t *t;
  int quick = ch >> 7;
  ch &= 63;
  if (r->bad || ch != want || w < 0 || h < 0 || w > 3 * PH_MAX || h > 3 * PH_MAX || (double)w * h > 4 * PH_MAXPIX || abs(x) > 1 << 24 || abs(y) > 1 << 24) return 0;
  if (!w || !h) {
    if (tiles) r1(r);
    *a = img_new(x, y, w, h, ch, def);
    return 1;
  }
  if (tiles) {
    Img m = { x, y, w, h, ch, 1, (uint8_t)def, NULL, NULL, NULL, 0 };
    *a = m;
    return rimg_tiles(r, a);
  }
  px = (size_t)w * (size_t)h;
  c = (size_t)ch;
  if (quick) {
    if (px * c / 22000 > n + 64) return 0;
    *a = img_new(x, y, w, h, ch, def);
    if (unwords(z, n, a->d, px * c)) return 1;
    img_free(a);
    return 0;
  }
  if (px * c / 1100 > n + 64) return 0;             /* deflate cannot shrink further */
  *a = img_new(x, y, w, h, ch, def);
  t = xrealloc(NULL, px * c);
  got = stbi_zlib_decode_buffer((char *)t, (int)(px * c), (const char *)z, (int)n);
  if (got != (int)(px * c)) {
    free(t);
    img_free(a);
    return 0;
  }
  for (size_t k = 0; k < c; k++) {
    uint8_t v = 0;
    const uint8_t *o = t + k * px;
    for (i = 0; i < px; i++) a->d[i * c + k] = v = (uint8_t)(v + o[i]);
  }
  free(t);
  return 1;
}
static void wstr(Buf *b, const char *s) {
  int n = (int)strlen(s);
  w2(b, n);
  buf_add(b, s, (size_t)n);
}
static void rstr(Rd *r, char *o, size_t cap) {
  size_t n = r2(r);
  const uint8_t *p = take(r, n);
  if (p) {
    if (n >= cap) {
      n = cap - 1;
      while (n && (p[n] & 0xC0) == 0x80) n--;
    }
    memcpy(o, p, n);
    o[n] = 0;
  }
}
static void wpath(Buf *b, const Path *p) {
  int i;
  w4(b, p ? (uint32_t)p->n : 0);
  for (i = 0; p && i < p->n; i++) {
    const Node *v = &p->v[i];
    w1(b, v->start | v->closed << 1);
    wf(b, v->x);
    wf(b, v->y);
    wf(b, v->ix);
    wf(b, v->iy);
    wf(b, v->ox);
    wf(b, v->oy);
  }
}
static Path *rpath(Rd *r) {
  size_t n = r4(r), i;
  Path *p = NULL;
  if (n > (r->n - r->i) / 25) {
    r->bad = 1;
    return NULL;
  }
  if (!n) return NULL;
  path_own(&p, (int)n);
  for (i = 0; i < n; i++) {
    Node *v = &p->v[i];
    int f = (int)r1(r);
    v->start = !i || (f & 1);
    v->closed = f >> 1 & 1;
    v->x = rfc(r, -1e6f, 1e6f);
    v->y = rfc(r, -1e6f, 1e6f);
    v->ix = rfc(r, -1e6f, 1e6f);
    v->iy = rfc(r, -1e6f, 1e6f);
    v->ox = rfc(r, -1e6f, 1e6f);
    v->oy = rfc(r, -1e6f, 1e6f);
  }
  return p;
}
void doc_pack(Doc *d, Buf *b) {
  bph_write(d, b, 1);
}
static void bph_write(Doc *d, Buf *b, int quick) {
  int i, k, j;
  buf_str(b, "BPH2");
  w1(b, d->deep);
  w4(b, d->deep == 2 ? (uint32_t)d->ink->nicc : 0);
  if (d->deep == 2) buf_add(b, d->ink->icc, d->ink->nicc);
  w4(b, (uint32_t)d->w);
  w4(b, (uint32_t)d->h);
  wf(b, (float)d->res);
  w4(b, (uint32_t)d->n);
  w4(b, (uint32_t)d->cur);
  for (i = 0; i < d->n; i++) {
    Layer *l = &d->l[i];
    size_t at = b->n;
    w4(b, 0);          /* the length lets old versions skip what new ones add */
    w1(b, l->kind);
    w1(b, l->depth);
    w1(b, l->mode);
    w1(b, l->vis | l->clip << 1 | l->open << 2 | l->lock << 3 | l->has_mask << 5 | l->mask_on << 6);
    wf(b, l->op);
    wstr(b, l->name);
    for (k = 0; k < FX_COUNT; k++) {
      const Fx *f = &l->fx[k];
      w1(b, f->on);
      w4(b, f->color);
      wf(b, f->op);
      wf(b, f->size);
      wf(b, f->dist);
      wf(b, f->angle);
      wf(b, f->spread);
    }
    if (l->kind == L_ADJ) {
      const Adj *a = &l->adj;
      w1(b, a->op);
      for (k = 0; k < 24; k++) wf(b, a->p[k]);
      w4(b, a->c0);
      w4(b, a->c1);
      for (k = 0; k < 4; k++) {
        w1(b, a->cv[k].n);
        for (j = 0; j < a->cv[k].n; j++) {
          w1(b, a->cv[k].x[j]);
          w1(b, a->cv[k].y[j]);
        }
      }
    }
    if (l->kind == L_TEXT) {
      const Text *t = &l->text;
      wstr(b, t->s);
      wstr(b, t->font);
      wf(b, t->size);
      wf(b, t->lead);
      wf(b, t->track);
      wf(b, t->x);
      wf(b, t->y);
      w4(b, t->color);
      w1(b, t->align);
      w1(b, t->bold);
      w1(b, t->italic);
    }
    if (HAS_PX(l)) wimg(b, &l->px, quick);
    if (l->has_mask) wimg(b, &l->mask, quick);
    if (l->kind == L_SHAPE) {
      const Shape *s = &l->sh;
      w1(b, s->on | s->nonzero << 1);
      w4(b, s->fill);
      w4(b, s->line);
      wf(b, s->width);
      wpath(b, l->path);
    }
    if (l->kind == L_SMART) {
      for (k = 0; k < 8; k++) wf(b, l->sq[k]);
      wimg(b, &l->smart->im, quick);
      w4(b, (uint32_t)l->smart->n);
      if (l->smart->n) buf_add(b, l->smart->b, l->smart->n);
    }
    wput4(b, at, (uint32_t)(b->n - at - 4));
  }
  if (d->work) {
    buf_str(b, "PATH");
    wpath(b, d->work);
  }
}
static Doc *bph_read(Rd *r) {
  int w, h, n, cur, i, k, j;
  Doc *d;
  float res;
  const uint8_t *mk = take(r, 4), *icc = NULL;
  int deep = 0;
  size_t ni = 0;
  if (mk && mk[3] == '2') {
    deep = (int)r1(r);
    ni = r4(r);
    icc = take(r, ni);
    if (deep > 2 || !icc) return NULL;
  }
  w = (int)r4(r);
  h = (int)r4(r);
  res = rf4(r);
  n = (int)r4(r);
  cur = (int)r4(r);
  if (r->bad || w < 1 || h < 1 || w > PH_MAX || h > PH_MAX || (double)w * h > PH_MAXPIX || n < 1 || n > 10000) return NULL;
  d = doc_blank(w, h);
  d->res = res > 0 ? res : 72;
  d->deep = deep;
  if (deep == 2) d->ink = ink_from(icc, ni);
  for (i = 0; i < n; i++) {
    Rd q = sub(r, r4(r));
    int kind = (int)r1(&q), depth = (int)r1(&q), mode = (int)r1(&q), fl = (int)r1(&q);
    Layer *l;
    if (q.bad || r->bad || kind > L_SHAPE || mode >= BM_COUNT) goto bad;
    d->cur = -1;
    l = layer_add(d, kind == L_SMART ? L_PIXEL : kind, "");
    l->depth = depth;
    l->mode = mode;
    l->vis = fl & 1;
    l->clip = fl >> 1 & 1;
    l->open = fl >> 2 & 1;
    l->lock = fl >> 3 & 3;
    l->has_mask = fl >> 5 & 1;
    l->mask_on = fl >> 6 & 1;
    l->op = rfc(&q, 0, 1);
    rstr(&q, l->name, sizeof l->name);
    for (k = 0; k < FX_COUNT; k++) {
      Fx *f = &l->fx[k];
      f->on = (int)r1(&q) & 1;
      f->color = r4(&q) & 0xFFFFFF;
      f->op = rfc(&q, 0, 1);
      f->size = rfc(&q, 0, 500);
      f->dist = rfc(&q, 0, 2000);
      f->angle = rfc(&q, -360, 360);
      f->spread = rfc(&q, 0, 100);
    }
    if (kind == L_ADJ) {
      int op = (int)r1(&q);
      Adj *a = &l->adj;
      if (!adj_can_layer(op)) goto bad;
      adj_init(a, op);
      for (k = 0; k < 24; k++) {
        float v = rf4(&q);
        int pi = op == OP_LEVELS ? k % 5 : k;
        if (op == OP_LEVELS ? k < 20 : k < op_info[op].n) a->p[k] = CLAMP(v, op_info[op].p[pi].lo, op_info[op].p[pi].hi);
      }
      a->c0 = r4(&q) & 0xFFFFFF;
      a->c1 = r4(&q) & 0xFFFFFF;
      for (k = 0; k < 4; k++) {
        Curve *c = &a->cv[k];
        c->n = (int)r1(&q);
        if (c->n < 2 || c->n > 16) goto bad;
        for (j = 0; j < c->n; j++) {
          c->x[j] = (uint8_t)r1(&q);
          c->y[j] = (uint8_t)r1(&q);
          if (j && c->x[j] <= c->x[j - 1]) goto bad;
        }
      }
    }
    if (kind == L_TEXT) {
      Text *t = &l->text;
      rstr(&q, t->s, sizeof t->s);
      rstr(&q, t->font, sizeof t->font);
      t->size = rfc(&q, 1, 4000);
      t->lead = rfc(&q, 10, 1000);
      t->track = rfc(&q, -1000, 5000);
      t->x = rfc(&q, -1e6f, 1e6f);
      t->y = rfc(&q, -1e6f, 1e6f);
      t->color = r4(&q) & 0xFFFFFF;
      t->align = (int)r1(&q) % 3;
      t->bold = (int)r1(&q) & 1;
      t->italic = (int)r1(&q) & 1;
    }
    if (HAS_PX(l)) {
      Img m;
      if (!rimg(&q, &m, 4)) goto bad;
      l->px = m;
    }
    if (l->has_mask) {
      Img m;
      if (!rimg(&q, &m, 1)) {
        l->has_mask = 0;
        goto bad;
      }
      l->mask = m;
    }
    if (kind == L_SHAPE) {
      int f = (int)r1(&q);
      l->sh.on = f & 1;
      l->sh.nonzero = f >> 1 & 1;
      l->sh.fill = r4(&q) & 0xFFFFFF;
      l->sh.line = r4(&q) & 0xFFFFFF;
      l->sh.width = rfc(&q, 0, 2000);
      l->path = rpath(&q);
    }
    if (kind == L_SMART) {
      Smart *s = l->smart = xalloc(sizeof *s);
      size_t m;
      const uint8_t *z;
      s->ref = 1;
      s->im.ch = 4;
      for (k = 0; k < 8; k++) l->sq[k] = rfc(&q, -1e6f, 1e6f);
      if (!rimg(&q, &s->im, 4)) {
        memset(&s->im, 0, sizeof s->im);
        goto bad;
      }
      if (!s->im.w || !s->im.h) goto bad;
      s->im.x = s->im.y = 0;
      m = r4(&q);
      if (m && (z = take(&q, m))) {
        s->b = xrealloc(NULL, m);
        memcpy(s->b, z, s->n = m);
      }
      l->kind = L_SMART;
    }
    if (q.bad) goto bad;
  }
  for (i = d->n - 1, k = 0; i >= 0; i--) {
    Layer *l = &d->l[i];  /* members need their group */
    if (l->depth > k) goto bad;
    k = l->depth + (l->kind == L_GROUP);
  }
  {
    const uint8_t *t = r->n - r->i >= 8 ? take(r, 4) : NULL;
    if (t && !memcmp(t, "PATH", 4)) d->work = rpath(r);
  }
  d->cur = CLAMP(cur, 0, d->n - 1);
  return d;
bad: doc_free(d);
  return NULL;
}

/* ── PSD ───────────────────────────────────────────────────────────── */
static size_t unpack(const uint8_t *s, size_t n, uint8_t *o, size_t cap) {      /* PackBits */
  size_t i = 0, k = 0;
  while (i < n && k < cap) {
    int c = (int8_t)s[i++];
    if (c >= 0) {
      size_t m = MIN((size_t)c + 1, MIN(n - i, cap - k));
      memcpy(o + k, s + i, m);
      i += (size_t)c + 1;
      k += m;
    }
    else if (c != -128 && i < n) {
      size_t m = MIN((size_t)(1 - c), cap - k);
      memset(o + k, s[i++], m);
      k += m;
    }
  }
  return k;
}
static void to8(const uint8_t *s, uint8_t *o, size_t n, int depth) {
  size_t i;
  if (depth == 8) memcpy(o, s, n);
  else if (depth == 16) for (i = 0; i < n; i++) o[i] = (uint8_t)(((s[i * 2] << 8 | s[i * 2 + 1]) * 255 + 32767) / 65535);
  else for (i = 0; i < n; i++) {
      union {
        uint32_t u;
        float f;
      } v;
      v.u = (uint32_t)s[i * 4] << 24 | (uint32_t)s[i * 4 + 1] << 16 | (uint32_t)s[i * 4 + 2] << 8 | s[i * 4 + 3];
      o[i] = v.f > 0 ? v.f >= 1 ? 255 : (uint8_t)(powf(v.f, 1 / 2.2f) * 255 + .5f) : 0;
    }
}
/* `planes` planes of w x h stored together; out is 8 bits a sample */
static void to16(const uint8_t *s, uint8_t *o, uint8_t *x, size_t n, int depth) {
  size_t i;
  if (depth == 16) for (i = 0; i < n; i++) {
      o[i] = s[i * 2];
      x[i] = s[i * 2 + 1];
    }
  else for (i = 0; i < n; i++) {
      union {
        uint32_t u;
        float f;
      } v;
      int k;
      v.u = (uint32_t)s[i * 4] << 24 | (uint32_t)s[i * 4 + 1] << 16 | (uint32_t)s[i * 4 + 2] << 8 | s[i * 4 + 3];
      k = v.f > 0 ? v.f >= 1 ? 65535 : (int)(powf(v.f, 1 / 2.2f) * 65535 + .5f) : 0;
      o[i] = (uint8_t)(k >> 8);
      x[i] = (uint8_t)k;
    }
}
static int planes(Rd *r, int comp, int w, int h, int n, int depth, int big, uint8_t *out, uint8_t *low) {      /* low: NULL, or for the low bytes of deeper samples */
  size_t bpl = depth == 1 ? (size_t)(w + 7) / 8 : (size_t)w * (size_t)(depth / 8), tot = bpl * (size_t)h * (size_t)n, i;
  uint8_t *raw = NULL;
  const uint8_t *s;
  int ok = 1, y, x, p;
  if (!tot) return 1;
  if (comp == 0) {
    if (!(s = take(r, tot))) return 0;
    raw = xrealloc(NULL, tot);
    memcpy(raw, s, tot);
  }
  else if (comp == 1) {
    size_t rows = (size_t)h * (size_t)n;
    Rd t = sub(r, rows * (big ? 4 : 2));
    if (t.bad) return 0;
    raw = xalloc(tot);
    for (i = 0; i < rows; i++) {
      size_t len = big ? r4(&t) : r2(&t);
      const uint8_t *q = take(r, len);
      if (!q) {
        ok = 0;
        break;
      }
      unpack(q, len, raw + i * bpl, bpl);
    }
  }
  else if (comp < 4) {
    int got;
    if (tot > 0x7FFFFFF0 || tot / 1100 > r->n - r->i + 64) return 0;
    raw = xalloc(tot);
    got = stbi_zlib_decode_buffer((char *)raw, (int)tot, (const char *)r->p + r->i, (int)MIN(r->n - r->i, (size_t)0x7FFFFFF0));
    ok = got > 0;
    if (ok && comp == 3) for (y = 0; y < h * n; y++) {
        uint8_t *q = raw + (size_t)y * bpl;
        if (depth == 8) for (x = 1; x < w; x++) q[x] = (uint8_t)(q[x] + q[x - 1]);
        else if (depth == 16) for (x = 1; x < w; x++) {
            int v = (q[x * 2] << 8 | q[x * 2 + 1]) + (q[x * 2 - 2] << 8 | q[x * 2 - 1]);
            q[x * 2] = (uint8_t)(v >> 8);
            q[x * 2 + 1] = (uint8_t)v;
          }
        else if (depth == 32) {
          uint8_t *t = xrealloc(NULL, bpl);
          for (i = 1; i < bpl; i++) q[i] = (uint8_t)(q[i] + q[i - 1]);
          for (x = 0; x < w; x++) for (p = 0; p < 4; p++) t[x * 4 + p] = q[(size_t)p * (size_t)w + (size_t)x];
          memcpy(q, t, bpl);
          free(t);
        }
      }
  } else return 0;
  if (ok) for (p = 0; p < n; p++) for (y = 0; y < h; y++) {
        const uint8_t *q = raw + ((size_t)p * (size_t)h + (size_t)y) * bpl;
        uint8_t *o = out + ((size_t)p * (size_t)h + (size_t)y) * (size_t)w;
        if (depth == 1) for (x = 0; x < w; x++) o[x] = q[x / 8] >> (7 - x % 8) & 1 ? 0 : 255;
        else if (low && depth > 8) to16(q, o, low + (o - out), (size_t)w, depth);
        else to8(q, o, (size_t)w, depth);
      }
  free(raw);
  return ok;
}
/* ── color profiles: into sRGB when a file is opened ───────────────── */
static const float WHITE[3] = { .9642f, 1, .8249f };
typedef struct {
  int n, lut, g[4], pcs, mat;
  float in[4][256], mid[3][1025], out[3][1025], mm[12];
  float *clut;
  char name[80];
} Icc;   /* pcs: 0 XYZ, 1 Lab, 2 Lab in the 16-bit coding of version 2 */
static uint32_t g4(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int g2(const uint8_t *p) {
  return p[0] << 8 | p[1];
}
static double s15(const uint8_t *p) {
  return (int32_t)g4(p) / 65536.;
}
static size_t curve_size(const uint8_t *t, size_t n) {
  static const int c[5] = { 1, 3, 4, 5, 7 };
  size_t s = 0;
  if (n < 12) return 0;
  if (!memcmp(t, "curv", 4)) s = 12 + (size_t)g4(t + 8) * 2;
  else if (!memcmp(t, "para", 4) && g2(t + 8) < 5) s = 12 + 4 * (size_t)c[g2(t + 8)];
  return s <= n ? s : 0;
}
static float curve_at(const uint8_t *t, float x) {                /* checked by curve_size */
  if (t[0] == 'c') {
    size_t n = g4(t + 8), i;
    float f;
    if (!n) return x;
    if (n == 1) return powf(x, (float)g2(t + 12) / 256);
    f = x * (float)(n - 1);
    i = MIN((size_t)f, n - 2);
    f -= (float)i;
    return ((float)g2(t + 12 + i * 2) * (1 - f) + (float)g2(t + 14 + i * 2) * f) / 65535;
  }
  { int k = g2(t + 8), i;
    static const int c[5] = { 1, 3, 4, 5, 7 };
    double p[7] = { 1, 1, 0, 0, 0, 0, 0 }, v;
    for (i = 0; i < c[k]; i++) p[i] = s15(t + 12 + i * 4);
    if (k == 0) v = pow(x, p[0]);
    else {
      double lim = k < 3 ? p[1] ? -p[2] / p[1] : 0 : p[4], e = k == 4 ? p[5] : k == 2 ? p[3] : 0, lo = k < 3 ? e : p[3] * x + (k == 4 ? p[6] : 0);
      v = x >= lim ? pow(fmax(p[1] * x + p[2], 0), p[0]) + e : lo;
    }
    return isfinite(v) ? (float)CLAMP(v, 0, 1) : 0;
  }
}
static int curves(const uint8_t *t, size_t n, int cnt, float *o, int step, int steps) {
  int i, k;
  for (i = 0; i < cnt; i++) {
    size_t s = curve_size(t, n);
    if (!s) return 0;
    for (k = 0; k < steps; k++) o[i * step + k] = curve_at(t, (float)k / (float)(steps - 1));
    s = (s + 3) & ~(size_t)3;
    if (s > n) s = n;
    t += s;
    n -= s;
  }
  return 1;
}
static const uint8_t *icc_tag(const uint8_t *b, size_t n, const char *key, size_t *len) {
  uint32_t i, c = g4(b + 128);
  for (i = 0; i < c && 132 + (size_t)(i + 1) * 12 <= n; i++) {
    const uint8_t *e = b + 132 + (size_t)i * 12;
    size_t o = g4(e + 4), l = g4(e + 8);
    if (!memcmp(e, key, 4)) {
      if (o > n || l > n - o || l < 12) return NULL;
      *len = l;
      return b + o;
    }
  }
  return NULL;
}
static int clut_read(Icc *c, const uint8_t *p, size_t n, int wide_) {
  size_t k = 3, i;
  int j;
  for (j = 0; j < c->n; j++) {
    if (c->g[j] < 2) return 0;
    k *= (size_t)c->g[j];
    if (k > 20000000) return 0;
  }
  if (k * (size_t)(wide_ ? 2 : 1) > n) return 0;
  c->clut = xalloc(sizeof(float) * k);
  for (i = 0; i < k; i++) c->clut[i] = wide_ ? (float)g2(p + i * 2) / 65535 : (float)p[i] / 255;
  return 1;
}
static int icc_lut(Icc *c, const uint8_t *t, size_t n, int lab) {
  int i, k;
  if (n < 52 || t[8] != c->n || t[9] != 3) return 0;
  for (i = 0; i < 3; i++) for (k = 0; k < 1025; k++) c->mid[i][k] = c->out[i][k] = (float)k / 1024;
  c->lut = 1;
  c->pcs = lab;
  if (!memcmp(t, "mft1", 4) || !memcmp(t, "mft2", 4)) {
    int w = t[3] == '2', ni = w ? g2(t + 48) : 256, no = w ? g2(t + 50) : 256, z = w ? 2 : 1;
    size_t at = w ? 52 : 48, k3 = 3;
    const uint8_t *q;
    if (ni < 2 || no < 2 || at + (size_t)(ni * c->n * z) > n) return 0;
#define V(p, i) (w ? (float)g2((p) + (i) * 2) / 65535 : (float)(p)[i] / 255)
    for (i = 0; i < c->n; i++) for (k = 0; k < 256; k++) {
        float f = (float)k / 255 * (float)(ni - 1);
        int j = MIN((int)f, ni - 2);
        q = t + at + (size_t)(i * ni * z);
        f -= (float)j;
        c->in[i][k] = V(q, j) * (1 - f) + V(q, j + 1) * f;
      }
    at += (size_t)(ni * c->n * z);
    for (i = 0; i < c->n; i++) {
      c->g[i] = t[10];
      k3 *= t[10];
    }
    if (!clut_read(c, t + at, n - at, w)) return 0;
    at += k3 * (size_t)z;
    if (at + (size_t)(no * 3 * z) > n) return 0;
    for (i = 0; i < 3; i++) for (k = 0; k < 1025; k++) {
        float f = (float)k / 1024 * (float)(no - 1);
        int j = MIN((int)f, no - 2);
        q = t + at + (size_t)(i * no * z);
        f -= (float)j;
        c->out[i][k] = V(q, j) * (1 - f) + V(q, j + 1) * f;
      }
#undef V
    if (lab && w) c->pcs = 2;
    return 1;
  }
  if (!memcmp(t, "mAB ", 4)) {
    size_t o[5];
    for (i = 0; i < 5; i++) {
      o[i] = g4(t + 12 + i * 4);
      if (o[i] >= n) return 0;
    }
    if (!o[0] || !o[3] || !o[4] || o[3] + 20 > n) return 0;
    for (i = 0; i < c->n; i++) c->g[i] = t[o[3] + (size_t)i];
    if (!curves(t + o[4], n - o[4], c->n, c->in[0], 256, 256) || !clut_read(c, t + o[3] + 20, n - o[3] - 20, t[o[3] + 16] == 2) || !curves(t + o[0], n - o[0], 3, c->out[0], 1025, 1025)) return 0;
    if (o[2] && !curves(t + o[2], n - o[2], 3, c->mid[0], 1025, 1025)) return 0;
    if (o[1]) {
      if (o[1] + 48 > n) return 0;
      c->mat = 1;
      for (i = 0; i < 12; i++) c->mm[i] = (float)s15(t + o[1] + i * 4);
    }
    return 1;
  }
  return 0;
}
static Icc *icc_read(const uint8_t *b, size_t n);
static void icc_free(Icc *c) {
  if (c) free(c->clut);
  free(c);
}
static float in_at(const float t[256], float x) {
  int i;
  x = CLAMP(x, 0, 1) * 255;
  i = MIN((int)x, 254);
  x -= (float)i;
  return t[i] * (1 - x) + t[i + 1] * x;
}
static void icc_xyz(const Icc *c, const float *s, float x[3]) {          /* s: 0 .. 1 as the profile counts, for CMYK 1 is full ink; x: under D50, white is 1 */
  float v[3];
  int i, k;
  if (!c->lut) {
    if (c->n == 1) {
      v[0] = in_at(c->in[0], s[0]);
      for (i = 0; i < 3; i++) x[i] = v[0] * WHITE[i];
      return;
    }
    for (i = 0; i < 3; i++) v[i] = in_at(c->in[i], s[i]);
    for (i = 0; i < 3; i++) x[i] = c->mm[i * 3] * v[0] + c->mm[i * 3 + 1] * v[1] + c->mm[i * 3 + 2] * v[2];
    return;
  }
  {
    size_t st[4], base = 0;
    float f[4];
    v[0] = v[1] = v[2] = 0;
    for (i = c->n - 1, k = 3; i >= 0; i--) {
      float p = CLAMP(in_at(c->in[i], s[i]), 0, 1) * (float)(c->g[i] - 1);
      int j = MIN((int)p, c->g[i] - 2);
      f[i] = p - (float)j;
      st[i] = (size_t)k;
      base += (size_t)j * (size_t)k;
      k *= c->g[i];
    }
    for (k = 0; k < 1 << c->n; k++) {
      float w = 1;
      size_t at = base;
      const float *q;
      for (i = 0; i < c->n; i++) if (k >> i & 1) {
          w *= f[i];
          at += st[i];
        }
        else w *= 1 - f[i];
      if (w <= 0) continue;
      q = c->clut + at;
      v[0] += w * q[0];
      v[1] += w * q[1];
      v[2] += w * q[2];
    }
    for (i = 0; i < 3; i++) {
      float p = CLAMP(v[i], 0, 1) * 1024;
      int j = MIN((int)p, 1023);
      p -= (float)j;
      v[i] = c->mid[i][j] * (1 - p) + c->mid[i][j + 1] * p;
    }
    if (c->mat) {
      for (i = 0; i < 3; i++) x[i] = c->mm[i * 3] * v[0] + c->mm[i * 3 + 1] * v[1] + c->mm[i * 3 + 2] * v[2] + c->mm[9 + i];
      memcpy(v, x, sizeof v);
    }
    for (i = 0; i < 3; i++) {
      float p = CLAMP(v[i], 0, 1) * 1024;
      int j = MIN((int)p, 1023);
      p -= (float)j;
      v[i] = c->out[i][j] * (1 - p) + c->out[i][j + 1] * p;
    }
    if (!c->pcs) for (i = 0; i < 3; i++) x[i] = v[i] * 65535 / 32768;
    else {
      float k2 = c->pcs == 2 ? 65535 / 65280.f : 1, fy = (v[0] * k2 * 100 + 16) / 116, a = (v[1] * k2 * 255 - 128) / 500, b = (v[2] * k2 * 255 - 128) / 200, q[3] = { fy + a, fy, fy - b };
      for (i = 0; i < 3; i++) x[i] = WHITE[i] * (q[i] > .2068966f ? q[i] * q[i] * q[i] : (q[i] - 16 / 116.f) / 7.787f);
    }
  }
}
static void icc_eval(const Icc *c, const uint16_t *s, uint16_t *o) {     /* 16-bit samples into those of sRGB */
  static const float M[9] = { 3.1338561f, -1.6168667f, -.4906146f, -.9787684f, 1.9161415f, .0334540f, .0719453f, -.2289914f, 1.4052427f };
  float f[4], x[3];
  int i;
  for (i = 0; i < c->n; i++) f[i] = (float)s[i] / 65535;
  icc_xyz(c, f, x);
  for (i = 0; i < 3; i++) {
    float r = CLAMP(M[i * 3] * x[0] + M[i * 3 + 1] * x[1] + M[i * 3 + 2] * x[2], 0, 1);
    o[i] = (uint16_t)((r <= .0031308f ? 12.92f * r : 1.055f * powf(r, 1 / 2.4f) - .055f) * 65535 + .5f);
  }
}
static Icc *icc_read(const uint8_t *b, size_t n) {                /* NULL also when the colors already are those of sRGB */
  Icc *c;
  size_t l = 0;
  const uint8_t *t;
  int i, k, far_ = 0;
  if (n < 132 || memcmp(b + 36, "acsp", 4)) return NULL;
  c = xalloc(sizeof *c);
  c->n = !memcmp(b + 16, "RGB ", 4) ? 3 : !memcmp(b + 16, "GRAY", 4) ? 1 : !memcmp(b + 16, "CMYK", 4) ? 4 : 0;
  if (!c->n) goto bad;
  if (c->n == 1) {
    if (!(t = icc_tag(b, n, "kTRC", &l)) || !curves(t, l, 1, c->in[0], 256, 256)) goto bad;
  }
  else if (c->n == 3 && icc_tag(b, n, "rXYZ", &l)) {
    static const char *const x[3] = { "rXYZ", "gXYZ", "bXYZ" }, *const r[3] = { "rTRC", "gTRC", "bTRC" };
    for (i = 0; i < 3; i++) {
      if (!(t = icc_tag(b, n, x[i], &l)) || l < 20) goto bad;
      for (k = 0; k < 3; k++) c->mm[k * 3 + i] = (float)s15(t + 8 + k * 4);
      if (!(t = icc_tag(b, n, r[i], &l)) || !curves(t, l, 1, c->in[i], 256, 256)) goto bad;
    }
  }
  else if ((!(t = icc_tag(b, n, "A2B0", &l)) && !(t = icc_tag(b, n, "A2B1", &l))) || !icc_lut(c, t, l, !memcmp(b + 20, "Lab ", 4))) goto bad;
  if ((t = icc_tag(b, n, "desc", &l))) {
    if (!memcmp(t, "desc", 4)) for (i = 0; i < 70 && 12 + (size_t)i < l && t[12 + i]; i++) c->name[i] = t[12 + i] >= 32 && t[12 + i] < 127 ? (char)t[12 + i] : ' ';
    else if (!memcmp(t, "mluc", 4) && l >= 28) {
      size_t len = g4(t + 20), o = g4(t + 24), z = 0;
      if (o < l && len <= l - o) for (; len >= 2 && z < 70; len -= 2, o += 2) {
          int u = g2(t + o);
          if (u >= 32 && (u < 0xD800 || u > 0xDFFF)) z += (size_t)u8_put(c->name + z, (uint32_t)u);
        }
    }
  }
  if (c->n < 4) {
    uint16_t s[3], o[3];
    for (i = 0; i < 343 && !far_; i++) {
      s[0] = (uint16_t)(i % 7 * 10794);
      s[1] = (uint16_t)(i / 7 % 7 * 10794);
      s[2] = (uint16_t)(i / 49 * 10794);
      if (c->n == 1) s[1] = s[2] = s[0];
      icc_eval(c, s, o);
      for (k = 0; k < 3; k++) far_ |= abs(o[k] - s[k]) > 300;
    }
    if (!far_) goto bad;
  }
  return c;
bad: icc_free(c);
  return NULL;
}
typedef struct {
  const Icc *c;
  Img *m;
} IccJob;
static void icc_band(void *v, int a, int b) {
  IccJob *J = v;
  Img *m = J->m;
  size_t i = (size_t)a * (size_t)m->w, e = (size_t)b * (size_t)m->w;
  uint16_t s[4] = { 0 }, o[3], t[4];
  int k;
  icc_eval(J->c, s, o);
  for (; i < e; i++) {
    uint8_t *p = m->d + i * 4;
    join16(p, m->deep == 1 ? m->ex + i * 4 : NULL, 1, t);
    if (memcmp(t, s, 6)) {
      memcpy(s, t, 6);
      icc_eval(J->c, s, o);
    }
    if (m->deep == 1) {
      uint8_t *x = m->ex + i * 4;
      for (k = 0; k < 3; k++) {
        p[k] = (uint8_t)(o[k] >> 8);
        x[k] = (uint8_t)o[k];
      }
    }
    else for (k = 0; k < 3; k++) p[k] = (uint8_t)((o[k] * 255u + 32895) >> 16);
  }
}
static void icc_img(const Icc *c, Img *m) {
  IccJob j = { c, m };
  par(m->h, 8, icc_band, &j);
}
static void icc_px(const Icc *c, uint8_t *p, size_t n) {
  Img m = { 0 };
  m.w = (int)n;
  m.h = 1;
  m.ch = 4;
  m.d = p;
  icc_img(c, &m);
}
static void icc_note(Doc *d, const Icc *c) {
  snprintf(d->note, sizeof d->note, "カラープロファイル「%s」から sRGB に変換しました", *c->name ? c->name : "名前なし");
}
static Icc *icc_find(const uint8_t *b, size_t n) {               /* the profile inside of a PNG or JPEG file */
  Icc *c = NULL;
  size_t i;
  if (n > 40 && !memcmp(b, "\x89PNG", 4)) for (i = 8; i + 12 <= n;) {
      size_t l = g4(b + i);
      const uint8_t *q = b + i + 8;
      if (l > n - i - 12 || !memcmp(b + i + 4, "IDAT", 4)) break;
      if (!memcmp(b + i + 4, "iCCP", 4)) {
        size_t k = 0;
        int z;
        char *t;
        while (k < l && q[k]) k++;
        if (k + 2 < l && (t = stbi_zlib_decode_malloc((const char *)q + k + 2, (int)(l - k - 2), &z))) {
          c = icc_read((uint8_t *)t, (size_t)z);
          free(t);
        }
        break;
      }
      i += l + 12;
    }
  else if (n > 4 && b[0] == 0xFF && b[1] == 0xD8) {
    Buf t = { 0 };
    int want = 1;
    for (i = 2; i + 4 < n && b[i] == 0xFF && b[i + 1] != 0xDA;) {
      size_t l = (size_t)g2(b + i + 2);
      if (l < 2 || i + 2 + l > n) break;
      if (b[i + 1] == 0xE2 && l > 16 && !memcmp(b + i + 4, "ICC_PROFILE", 12) && b[i + 16] == want) {
        buf_add(&t, b + i + 18, l - 16);
        want++;
      }
      i += 2 + l;
    }
    if (t.n) c = icc_read((uint8_t *)t.p, t.n);
    free(t.p);
  }
  return c;
}

/* ── deflate: with codes made for each block, and in pieces that threads can share ── */
typedef struct {
  Buf *b;
  uint64_t acc;
  int n;
} Bits;
static void bits(Bits *w, uint32_t v, int n) {
  w->acc |= (uint64_t)v << w->n;
  w->n += n;
  if (w->n >= 32) {
    uint8_t t[4] = { (uint8_t)w->acc, (uint8_t)(w->acc >> 8), (uint8_t)(w->acc >> 16), (uint8_t)(w->acc >> 24) };
    buf_add(w->b, t, 4);
    w->acc >>= 32;
    w->n -= 32;
  }
}
static void bits_end(Bits *w) {
  while (w->n > 0) {
    w1(w->b, (int)(w->acc & 255));
    w->acc >>= 8;
    w->n -= 8;
  }
  w->n = 0;
  w->acc = 0;
}
static void huff(const uint32_t *freq, int n, int lim, uint8_t *len, uint16_t *code) {      /* lengths of at most lim bits; codes with their bits reversed */
  uint32_t f[286], w[572];
  int up[572], live[286], i, k, m, max, cnt[17], next[17];
  memcpy(f, freq, sizeof(uint32_t) * (size_t)n);
  for (;;) {
    for (i = m = 0; i < n; i++) {
      len[i] = 0;
      if (f[i]) {
        w[i] = f[i];
        live[m++] = i;
      }
    }
    if (m < 2) {
      for (i = 0; m < 2 && i < n; i++) if (!f[i]) {
          f[i] = 1;
          m++;
        }
      continue;
    }
    for (k = n; m > 1; k++) {
      int a = 0, b = 1, t;
      if (w[live[b]] < w[live[a]]) {
        a = 1;
        b = 0;
      }
      for (i = 2; i < m; i++) if (w[live[i]] < w[live[a]]) {
          b = a;
          a = i;
        }
        else if (w[live[i]] < w[live[b]]) b = i;
      w[k] = w[live[a]] + w[live[b]];
      up[live[a]] = up[live[b]] = k;
      if (a > b) {
        t = a;
        a = b;
        b = t;
      }
      live[a] = k;
      live[b] = live[--m];
    }
    up[k - 1] = -1;
    for (max = i = 0; i < n; i++) if (f[i]) {
        int l = 0, q = i;
        while (up[q] >= 0) {
          q = up[q];
          l++;
        }
        len[i] = (uint8_t)l;
        max = MAX(max, l);
      }
    if (max <= lim) break;
    for (i = 0; i < n; i++) if (f[i]) f[i] = f[i] / 2 + 1;
  }
  memset(cnt, 0, sizeof cnt);
  for (i = 0; i < n; i++) cnt[len[i]]++;
  cnt[0] = 0;
  for (next[0] = 0, i = 1; i < 17; i++) next[i] = (next[i - 1] + cnt[i - 1]) << 1;
  for (i = 0; i < n; i++) if (len[i]) {
      int c = next[len[i]]++, r = 0;
      for (k = 0; k < len[i]; k++) r |= (c >> k & 1) << (len[i] - 1 - k);
      code[i] = (uint16_t)r;
    }
}
static const uint16_t LB[30] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 999 }, DB[31] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 65535 };
static int len_sym(int l) {
  int i = 0;
  while (LB[i + 1] <= l) i++;
  return i;
}
static int dist_sym(int d) {
  int i;
  if (d < 5) return d - 1;
  i = 31 - __builtin_clz((unsigned)(d - 1));
  return i * 2 + ((d - 1) >> (i - 1) & 1);
}
static void block_out(Bits *w, const uint32_t *t, int n, int last) {           /* tokens: a byte, or length << 16 | distance */
  static const uint8_t od[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
  uint32_t lf[286] = { 0 }, df[30] = { 0 }, cf[19] = { 0 };
  uint8_t ll[286 + 30], dl[30], cl[19], ls[259];
  uint16_t lc[286], dc[30], cc[19];
  int i, k, nl = 286, nd = 30, nc = 19, m = 0;
  uint16_t rl[320];
  for (i = 3; i < 259; i++) ls[i] = (uint8_t)len_sym(i);
  for (i = 0; i < n; i++) if (t[i] >> 16) {
      lf[257 + ls[t[i] >> 16]]++;
      df[dist_sym((int)(t[i] & 65535))]++;
    }
    else lf[t[i]]++;
  lf[256] = 1;
  huff(lf, 286, 15, ll, lc);
  huff(df, 30, 15, dl, dc);
  while (nl > 257 && !ll[nl - 1]) nl--;
  while (nd > 1 && !dl[nd - 1]) nd--;
  memmove(ll + nl, dl, (size_t)nd);
  for (i = 0; i < nl + nd; i += k) {
    for (k = 1; i + k < nl + nd && ll[i + k] == ll[i] && k < (ll[i] ? 7 : 138); k++) {} if (!ll[i] && k >= 3) rl[m++] = (uint16_t)(k < 11 ? 17 | (k - 3) << 5 : 18 | (k - 11) << 5);
    else if (ll[i] && k >= 4) {
      rl[m++] = ll[i];
      rl[m++] = (uint16_t)(16 | (k - 4) << 5);
    }
    else {
      k = 1;
      rl[m++] = ll[i];
    }
  }
  for (i = 0; i < m; i++) cf[rl[i] & 31]++;
  huff(cf, 19, 7, cl, cc);
  while (nc > 4 && !cl[od[nc - 1]]) nc--;
  bits(w, (uint32_t)last | 2 << 1, 3);
  bits(w, (uint32_t)(nl - 257), 5);
  bits(w, (uint32_t)(nd - 1), 5);
  bits(w, (uint32_t)(nc - 4), 4);
  for (i = 0; i < nc; i++) bits(w, cl[od[i]], 3);
  for (i = 0; i < m; i++) {
    int c = rl[i] & 31;
    bits(w, cc[c], cl[c]);
    if (c > 15) bits(w, rl[i] >> 5, c == 16 ? 2 : c == 17 ? 3 : 7);
  }
  for (i = 0; i < n; i++) if (t[i] >> 16) {
      int l = (int)(t[i] >> 16), d = (int)(t[i] & 65535), s = ls[l], q = dist_sym(d);
      bits(w, lc[257 + s], ll[257 + s]);
      if (s >= 8 && s < 28) bits(w, (uint32_t)(l - LB[s]), (s - 4) >> 2);
      bits(w, dc[q], dl[q]);
      if (q >= 4) bits(w, (uint32_t)(d - DB[q]), (q >> 1) - 1);
    }
    else bits(w, lc[t[i]], ll[t[i]]);
  bits(w, lc[256], ll[256]);
}
static void deflate_piece(Buf *o, const uint8_t *s, size_t n, int last) {
  enum { HB = 15, TOK = 1 << 15 };
  int *head = xrealloc(NULL, sizeof(int) << HB), *prev = xrealloc(NULL, sizeof(int) << 15), i = 0, N = (int)n, k = 0;
  uint32_t *t = xrealloc(NULL, sizeof *t * (TOK + 2));
  Bits w = { o, 0, 0 };
  memset(head, 255, sizeof(int) << HB);
#define H(p) ((((uint32_t)s[p] | (uint32_t)s[(p) + 1] << 8 | (uint32_t)s[(p) + 2] << 16) * 2654435761u) >> (32 - HB))
#define PUT(p) do { if ((p) + 3 <= N) { uint32_t h_ = H(p); prev[(p) & 32767] = head[h_]; head[h_] = p; } } while (0)
  while (i < N) {
    int best = 2, at = 0, c, tries = 12, lim = MIN(N - i, 258);
    if (lim >= 3) for (c = head[H(i)]; c >= 0 && i - c <= 32768 && tries--; c = prev[c & 32767]) {
        int l;
        if (s[c + best] != s[i + best] && best < lim) continue;
        for (l = 0; l < lim && s[c + l] == s[i + l]; l++) {} if (l > best) {
          best = l;
          at = i - c;
          if (l >= lim || l > 64) break;
        }
      }
    if (best > 2 && !(best == 3 && at > 4096)) {
      t[k++] = (uint32_t)best << 16 | (uint32_t)(at & 65535);
      if (at == 32768) t[k - 1] = (uint32_t)best << 16 | 32768;
      if (best < 64) for (c = 0; c < best; c++) PUT(i + c);
      else {
        for (c = 0; c < best; c += 4) PUT(i + c);
      }
      i += best;
    }
    else {
      t[k++] = s[i];
      PUT(i);
      i++;
    }
    if (k >= TOK) {
      block_out(&w, t, k, last && i >= N);
      if (last && i >= N) k = -1;
      else k = 0;
      if (k < 0) break;
    }
  }
  if (k > 0 || (last && k == 0)) block_out(&w, t, k, last);
  if (!last) {
    bits(&w, 0, 3);  /* an empty stored block: the next piece begins at a full byte */
    while (w.n & 7) bits(&w, 0, 1);
    bits(&w, 0, 16);
    bits(&w, 0xFFFF, 16);
  }
  bits_end(&w);
  free(head);
  free(prev);
  free(t);
#undef H
#undef PUT
}
static uint32_t adler(uint32_t a, const uint8_t *p, size_t n) {
  uint32_t s = a & 65535, t = a >> 16;
  while (n) {
    size_t k = MIN(n, (size_t)5552);
    n -= k;
    while (k--) {
      s += *p++;
      t += s;
    }
    s %= 65521;
    t %= 65521;
  }
  return t << 16 | s;
}
static uint32_t adler_join(uint32_t a, uint32_t b, size_t nb) {
  uint32_t M = 65521, r = (uint32_t)(nb % M), s1 = a & 65535, s2 = (uint32_t)((uint64_t)r * s1 % M);
  s1 += (b & 65535) + M - 1;
  s2 += (a >> 16) + (b >> 16) + M - r;
  return s2 % M << 16 | s1 % M;
}
static uint32_t crc32_(uint32_t c, const uint8_t *p, size_t n) {
  static uint32_t t[256];
  uint32_t i, k, v;
  if (!t[255]) {
    for (i = 0; i < 256; i++) {
      for (v = i, k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ v >> 1 : v >> 1;
      __atomic_store_n(&t[i], v, __ATOMIC_RELAXED);
    }
  }
  c = ~c;
  while (n--) c = t[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}
static void deflate_all(Buf *o, const uint8_t *s, size_t n) {
  w1(o, 0x78);
  w1(o, 0x9C);
  deflate_piece(o, s, n, 1);
  w4(o, adler(1, s, n));
}

/* ── profiles we write: RGB from primaries, CMYK from printed solids ── */
enum { ENC = 4096 };
static float srgb_lin(float v) {
  return v <= .04045f ? v / 12.92f : powf((v + .055f) / 1.055f, 2.4f);
}
static float srgb_enc(float v) {
  return v <= .0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - .055f;
}
static const float D50[3] = { .9642f, 1, .8249f }, XYZ_SRGB[9] = { 3.1338561f, -1.6168667f, -.4906146f, -.9787684f, 1.9161415f, .0334540f, .0719453f, -.2289914f, 1.4052427f }, SRGB_XYZ[9] = { .4360747f, .3850649f, .1430804f, .2225045f, .7168786f, .0606169f, .0139322f, .0971045f, .7141733f };
static void mat3(const float *m, const float v[3], float o[3]) {
  int i;
  float t[3];
  for (i = 0; i < 3; i++) t[i] = m[i * 3] * v[0] + m[i * 3 + 1] * v[1] + m[i * 3 + 2] * v[2];
  memcpy(o, t, sizeof t);
}
static int inv3(const double *m, double *o) {
  double d = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
  int i;
  if (fabs(d) < 1e-12) return 0;
  o[0] = m[4] * m[8] - m[5] * m[7];
  o[1] = m[2] * m[7] - m[1] * m[8];
  o[2] = m[1] * m[5] - m[2] * m[4];
  o[3] = m[5] * m[6] - m[3] * m[8];
  o[4] = m[0] * m[8] - m[2] * m[6];
  o[5] = m[2] * m[3] - m[0] * m[5];
  o[6] = m[3] * m[7] - m[4] * m[6];
  o[7] = m[1] * m[6] - m[0] * m[7];
  o[8] = m[0] * m[4] - m[1] * m[3];
  for (i = 0; i < 9; i++) o[i] /= d;
  return 1;
}
/* Columns: the XYZ of red, green and blue under D50, from the published primaries. */
static const struct {
  const char *name;
  float m[9], gamma;
} g_rgb[PF_COUNT] = {
  { "sRGB", { .4360747f, .3850649f, .1430804f, .2225045f, .7168786f, .0606169f, .0139322f, .0971045f, .7141733f }, 0 }, { "Display P3", { .5151f, .2920f, .1571f, .2412f, .6922f, .0666f, -.0011f, .0419f, .7841f }, 0 },
  { "Adobe RGB (1998)", { .6097559f, .2052401f, .1492240f, .3111242f, .6256560f, .0632197f, .0194811f, .0608902f, .7448387f }, 2.19921875f }, { "ProPhoto RGB", { .7976749f, .1351917f, .0313534f, .2880402f, .7118741f, .0000857f, 0, 0, .8252100f }, 1.8f }
};
const char *profile_name(int p) {
  return p == PF_ADOBE ? "Adobe RGB" : g_rgb[p].name;
}
static void icc_put(Buf *b, const char *cls, const char *space, const char *pcs) {
  int i;
  w4(b, 0);
  w4(b, 0);
  w4(b, 0x02100000);
  buf_str(b, cls);
  buf_str(b, space);
  buf_str(b, pcs);
  for (i = 0; i < 6; i++) w2(b, i == 0 ? 2026 : i < 3 ? 1 : 0);
  buf_str(b, "acsp");
  for (i = 0; i < 6; i++) w4(b, 0);
  w4(b, 1);
  w4(b, 0xF6D6);
  w4(b, 0x10000);
  w4(b, 0xD32D);
  while (b->n < 128) w1(b, 0);
}
typedef struct {
  const char *key;
  size_t at, n;
} IccTag;
static void icc_done(Buf *b, IccTag *t, int n, Buf *data) {
  int i;
  w4(b, (uint32_t)n);
  for (i = 0; i < n; i++) {
    buf_add(b, t[i].key, 4);
    w4(b, (uint32_t)(132 + 12 * n + (int)t[i].at));
    w4(b, (uint32_t)t[i].n);
  }
  buf_add(b, data->p, data->n);
  free(data->p);
  wput4(b, 0, (uint32_t)b->n);
}
#define TAG(k) do { while (q.n & 3) w1(&q, 0); if (nt) t[nt - 1].n = q.n - t[nt - 1].at; t[nt].key = k; t[nt++].at = q.n; } while (0)
static void icc_text(Buf *q, const char *name) {
  size_t n = strlen(name) + 1;
  int i;
  buf_str(q, "desc");
  w4(q, 0);
  w4(q, (uint32_t)n);
  buf_add(q, name, n);
  w4(q, 0);
  w4(q, 0);
  w2(q, 0);
  w1(q, 0);
  for (i = 0; i < 67; i++) w1(q, 0);
}
static void icc_copy(Buf *q) {
  buf_str(q, "text");
  w4(q, 0);
  buf_add(q, "No copyright, use freely", 25);
}
static void icc_xyz3(Buf *q, float x, float y, float z) {
  float v[3] = { x, y, z };
  int i;
  buf_str(q, "XYZ ");
  w4(q, 0);
  for (i = 0; i < 3; i++) w4(q, (uint32_t)(int32_t)lroundf(v[i] * 65536));
}
static void icc_rgb(Buf *b, int p) {
  static const char *const k[3] = { "rXYZ", "gXYZ", "bXYZ" };
  IccTag t[9];
  int nt = 0, i, at;
  Buf q = { 0 };
  const float *m = g_rgb[p].m;
  icc_put(b, "mntr", "RGB ", "XYZ ");
  TAG("desc");
  icc_text(&q, g_rgb[p].name);
  TAG("cprt");
  icc_copy(&q);
  TAG("wtpt");
  icc_xyz3(&q, D50[0], D50[1], D50[2]);
  for (i = 0; i < 3; i++) {
    TAG(k[i]);
    icc_xyz3(&q, m[i], m[i + 3], m[i + 6]);
  }
  TAG("rTRC");
  at = nt - 1;
  buf_str(&q, "curv");
  w4(&q, 0);
  if (p == PF_ADOBE) {
    w4(&q, 1);
    w2(&q, 563);
  }
  else {
    w4(&q, 1024);
    for (i = 0; i < 1024; i++) {
      float v = (float)i / 1023;
      v = p == PF_PROPHOTO ? v < 16 / 512.f ? v / 16 : powf(v, 1.8f) : srgb_lin(v);
      w2(&q, (int)(v * 65535 + .5f));
    }
  }
  while (q.n & 3) w1(&q, 0);
  t[at].n = q.n - t[at].at;
  t[nt] = t[at];
  t[nt++].key = "gTRC";
  t[nt] = t[at];
  t[nt++].key = "bTRC";
  icc_done(b, t, nt, &q);
}
/* 16-bit sRGB samples (R G B x) into those of another profile. */
static void to_profile(uint16_t *px, size_t n, int p) {
  static float in[65536], enc[PF_COUNT][ENC + 2];
  static int have[PF_COUNT + 1];
  double a[9], v[9];
  float m[9];
  size_t i;
  int k, j;
  if (p == PF_SRGB) return;
  if (!px) {                                                   /* the tables; asked for before the threads start */
    if (!have[PF_COUNT]) for (i = 0; i < 65536; i++) in[i] = srgb_lin((float)i / 65535);
    if (!have[p]) for (i = 0; i <= ENC; i++) {
        float u = (float)i / ENC;
        u *= u;
        enc[p][i] = 65535 * (p == PF_ADOBE ? powf(u, 1 / g_rgb[p].gamma) : p == PF_PROPHOTO ? u < 1 / 512.f ? u * 16 : powf(u, 1 / 1.8f) : srgb_enc(u));
      }
    enc[p][ENC + 1] = enc[p][ENC];
    have[PF_COUNT] = have[p] = 1;
    return;
  }
  for (k = 0; k < 9; k++) v[k] = g_rgb[p].m[k];
  inv3(v, a);
  for (k = 0; k < 3; k++) for (j = 0; j < 3; j++) m[k * 3 + j] = (float)(a[k * 3] * SRGB_XYZ[j] + a[k * 3 + 1] * SRGB_XYZ[3 + j] + a[k * 3 + 2] * SRGB_XYZ[6 + j]);
  for (i = 0; i < n; i++, px += 4) {
    float c[3] = { in[px[0]], in[px[1]], in[px[2]] };
    mat3(m, c, c);
    for (k = 0; k < 3; k++) {
      float u = sqrtf(CLAMP(c[k], 0, 1)) * ENC;
      j = (int)u;
      u -= (float)j;
      px[k] = (uint16_t)(enc[p][j] * (1 - u) + enc[p][j + 1] * u + .5f);
    }
  }
}
static void xyz_lab(const float x[3], float o[3]) {
  float f[3];
  int i;
  for (i = 0; i < 3; i++) {
    float t = x[i] / D50[i];
    f[i] = t > .008856f ? cbrtf(t) : 7.787f * t + 16 / 116.f;
  }
  o[0] = 116 * f[1] - 16;
  o[1] = 500 * (f[0] - f[1]);
  o[2] = 200 * (f[1] - f[2]);
}
static void lab_xyz(const float l[3], float o[3]) {
  float fy = (l[0] + 16) / 116, f[3] = { fy + l[1] / 500, fy, fy - l[2] / 200 };
  int i;
  for (i = 0; i < 3; i++) o[i] = D50[i] * (f[i] > .2068966f ? f[i] * f[i] * f[i] : (f[i] - 16 / 116.f) / 7.787f);
}
/* The tables of a CMYK profile.  The way back from colors to inks is found by solving the way there: black takes over the
 * dark part of a color (more the darker it is), then cyan, magenta and yellow are fitted by Gauss-Newton steps. */
typedef struct {
  const Icc *c;
  Ink *k;
  V4 *lab;
  float black[3];
} InkJob;
static void lab_at(const V4 *t, const float s[4], float o[3]) {   /* s: amounts of ink 0 .. 1 */
  static const int st[4] = { 1, 17, 17 * 17, 17 * 17 * 17 };
  float f[4];
  int at = 0, i, j, od[4];
  V4 v;
  for (i = 0; i < 4; i++) {
    float p = CLAMP(s[i], 0, 1) * 16;
    int k = MIN((int)p, 15);
    f[i] = p - (float)k;
    at += k * st[i];
    for (j = i; j && f[od[j - 1]] < f[i]; j--) od[j] = od[j - 1];
    od[j] = i;
  }
  v = t[at] * (1 - f[od[0]]);
  for (i = 0; i < 4; i++) {
    at += st[od[i]];
    v += t[at] * (f[od[i]] - (i < 3 ? f[od[i + 1]] : 0));
  }
  o[0] = v[0];
  o[1] = v[1];
  o[2] = v[2];
}
static void ink_there(void *v, int a, int b) {
  InkJob *J = v;
  int i, k;
  for (i = a; i < b; i++) {
    float s[4], x[3], l[3];
    int q = i;
    V4 o = { 0 };
    for (k = 0; k < 4; k++, q /= 17) s[k] = (float)(q % 17) / 16;
    icc_xyz(J->c, s, x);
    xyz_lab(x, l);
    J->lab[i] = (V4) {
      l[0], l[1], l[2], 0
    };
    mat3(XYZ_SRGB, x, l);
    for (k = 0; k < 3; k++) o[k] = CLAMP(srgb_enc(CLAMP(l[k], 0, 1)), 0, 1) * 255;
    k = 83520 - i;
    J->k->view[k] = o;
  }      /* the table of the view counts light, not ink */
}
static void ink_solve(const V4 *lab, const float want[3], float dark, float s[4]) {
  int it, i, j, tries;
  float l[3], e[3], g = CLAMP((dark - .2f) / .8f, 0, 1);
  s[3] = .95f * g * sqrtf(g);
  for (tries = 0; tries < 6; tries++) {
    for (it = 0; it < 14; it++) {
      double J[9], A[9], B[9], r[3], move = 0;
      lab_at(lab, s, l);
      for (i = 0; i < 3; i++) e[i] = want[i] - l[i];
      for (j = 0; j < 3; j++) {
        float t[4], q[3], h = s[j] > .5f ? -.04f : .04f;
        memcpy(t, s, sizeof t);
        t[j] += h;
        lab_at(lab, t, q);
        for (i = 0; i < 3; i++) J[i * 3 + j] = (q[i] - l[i]) / h;
      }
      for (i = 0; i < 3; i++) {
        r[i] = J[i] * e[0] + J[3 + i] * e[1] + J[6 + i] * e[2];
        for (j = 0; j < 3; j++) A[i * 3 + j] = J[i] * J[j] + J[3 + i] * J[3 + j] + J[6 + i] * J[6 + j] + (i == j ? 4 : 0);
      }
      if (!inv3(A, B)) break;
      for (i = 0; i < 3; i++) {
        double m = CLAMP(B[i * 3] * r[0] + B[i * 3 + 1] * r[1] + B[i * 3 + 2] * r[2], -.4, .4);
        float o = s[i];
        s[i] = (float)CLAMP(s[i] + m, 0, 1);
        move += fabs(s[i] - o);
      }
      if (move < .0008) break;
    }
    lab_at(lab, s, l);
    if (l[0] > want[0] - 1.5f || s[3] < .02f) break;
    s[3] *= .7f;                                             /* too dark for a color this strong */
  }
  {
    float t = s[0] + s[1] + s[2], lim = 3.2f - s[3];
    if (t > lim) for (i = 0; i < 3; i++) s[i] *= lim / t;
  }
}
static void ink_target(const InkJob *J, const float lin[3], float lab[3]) {
  float x[3];
  int i;
  mat3(SRGB_XYZ, lin, x);
  for (i = 0; i < 3; i++) x[i] = J->black[i] + x[i] * (1 - J->black[i] / D50[i]);
  xyz_lab(x, lab);
}
static void ink_back(void *v, int a, int b) {
  InkJob *J = v;
  int i, j, k;
  float s[4];
  for (; a < b; a++) for (j = 0; j < 33; j++) for (memset(s, 0, sizeof s), i = 32; i >= 0; i--) {
        float g[3] = { (float)i / 32, (float)j / 32, (float)a / 32 }, lin[3], w[3];
        V4 o;
        for (k = 0; k < 3; k++) lin[k] = srgb_lin(g[k]);
        ink_target(J, lin, w);
        if (i == 32 && j == 32 && a == 32) memset(s, 0, sizeof s);
        else ink_solve(J->lab, w, 1 - fmaxf(g[0], fmaxf(g[1], g[2])), s);
        for (k = 0; k < 4; k++) o[k] = (1 - CLAMP(s[k], 0, 1)) * 255;
        J->k->conv[(a * 33 + j) * 33 + i] = o;
      }
}
static Ink *ink_make(const Icc *c, const uint8_t *icc, size_t n, V4 **lab) {
  void *raw;
  Ink *k;
  InkJob j;
  (void)raw;
  k = xalloc(sizeof *k);
  k->ref = 1;
  snprintf(k->name, sizeof k->name, "%s", c->name);
  k->icc = xrealloc(NULL, n);
  memcpy(k->icc, icc, k->nicc = n);
  j.c = c;
  j.k = k;
  j.lab = xalloc(sizeof(V4) * 17 * 17 * 17 * 17);
  par(17 * 17 * 17 * 17, 2048, ink_there, &j);
  icc_xyz(c, (float[]) {
    .75f, .68f, .67f, .9f
  }, j.black);
  par(33, 1, ink_back, &j);
  if (lab) *lab = j.lab;
  else free(j.lab);
  return k;
}
/* The built-in CMYK: solid inks and their overprints on coated paper as the offset standard gives them (rounded), mixed as
 * Neugebauer and Yule-Nielsen describe it, with a dot gain of 14 % in the middle.  No foreign profile is copied. */
static void ink_lab_put(Buf *q, const float l[3]) {
  w2(q, (int)CLAMP(l[0] * 652.8f + .5f, 0, 65280));
  w2(q, (int)CLAMP((l[1] + 128) * 256 + .5f, 0, 65535));
  w2(q, (int)CLAMP((l[2] + 128) * 256 + .5f, 0, 65535));
}
static void mft2(Buf *q, int in, int out, int g, int ni) {
  int i;
  buf_str(q, "mft2");
  w4(q, 0);
  w1(q, in);
  w1(q, out);
  w1(q, g);
  w1(q, 0);
  for (i = 0; i < 9; i++) w4(q, i % 4 ? 0 : 0x10000);
  w2(q, ni);
  w2(q, 2);
}
static const Ink *ink_default(void) {
  static const Ink *keep;
  static const float solid[8][3] = { { 95, 0, -2 }, { 55, -37, -50 }, { 48, 74, -3 }, { 24, 22, -46 }, { 89, -5, 93 }, { 50, -65, 27 }, { 47, 68, 48 }, { 23, 0, 0 } }, kl[3] = { 16, 0, 0 };
  float p[16][3], paper[3], x[3];
  int i, j, k, nt, pass;
  Buf a2b = { 0 }, b2a = { 0 };
  if (keep) return keep;
  lab_xyz(solid[0], paper);
  lab_xyz(kl, x);
  for (i = 0; i < 16; i++) {
    float t[3];
    lab_xyz(solid[i & 7], t);
    for (j = 0; j < 3; j++) p[i][j] = sqrtf(D50[j] * t[j] / paper[j] * (i & 8 ? x[j] / paper[j] : 1));
  }
  mft2(&a2b, 4, 3, 9, 256);
  for (k = 0; k < 4; k++) for (i = 0; i < 256; i++) {
      float a = (float)i / 255;
      w2(&a2b, (int)((a + 4 * .14f * a * (1 - a)) * 65535 + .5f));
    }
  for (i = 0; i < 6561; i++) {
    float s[4] = { (float)(i / 729) / 8, (float)(i / 81 % 9) / 8, (float)(i / 9 % 9) / 8, (float)(i % 9) / 8 }, l[3];
    x[0] = x[1] = x[2] = 0;
    for (k = 0; k < 16; k++) {
      float w = 1;
      for (j = 0; j < 4; j++) w *= k >> j & 1 ? s[j] : 1 - s[j];
      for (j = 0; j < 3; j++) x[j] += w * p[k][j];
    }
    for (j = 0; j < 3; j++) x[j] *= x[j];
    xyz_lab(x, l);
    ink_lab_put(&a2b, l);
  }
  for (i = 0; i < 3; i++) {
    w2(&a2b, 0);
    w2(&a2b, 65535);
  }
  for (pass = 0; pass < 2; pass++) {                           /* first with the way there alone, which is all we read ourselves */
    static const char *const back[4] = { "B2A0", "B2A1", "B2A2", "gamt" };
    IccTag t[12];
    Buf b = { 0 }, q = { 0 };
    Icc *c;
    V4 *lab;
    Ink *o;
    nt = 0;
    icc_put(&b, "prtr", "CMYK", "Lab ");
    TAG("desc");
    icc_text(&q, "bPhoto coated CMYK");
    TAG("cprt");
    icc_copy(&q);
    TAG("wtpt");
    icc_xyz3(&q, D50[0] * .86f, .86f, D50[2] * .88f);
    TAG("A2B0");
    k = nt - 1;
    buf_add(&q, a2b.p, a2b.n);
    while (q.n & 3) w1(&q, 0);
    t[k].n = q.n - t[k].at;
    t[nt] = t[k];
    t[nt++].key = "A2B1";
    t[nt] = t[k];
    t[nt++].key = "A2B2";
    if (pass) {
      size_t at = q.n, n;
      buf_add(&q, b2a.p, b2a.n);
      while (q.n & 3) w1(&q, 0);
      n = q.n - at;
      for (i = 0; i < 3; i++) {
        t[nt].key = back[i];
        t[nt].at = at;
        t[nt++].n = n;
      }
      t[nt].key = back[3];
      t[nt].at = q.n;
      mft2(&q, 3, 1, 2, 2);
      for (i = 0; i < 3; i++) {
        w2(&q, 0);
        w2(&q, 65535);
      }
      for (i = 0; i < 8; i++) w2(&q, 0);
      w2(&q, 0);
      w2(&q, 65535);
      t[nt].n = q.n - t[nt].at;
      nt++;
    }
    icc_done(&b, t, nt, &q);
    c = icc_read((uint8_t *)b.p, b.n);
    if (!c) {
      fputs("CMYK\n", stderr);
      exit(1);
    }
    if (!pass) {
      o = ink_make(c, (uint8_t *)b.p, b.n, &lab);
      mft2(&b2a, 3, 4, 17, 2);
      for (i = 0; i < 3; i++) {
        w2(&b2a, 0);
        w2(&b2a, 65535);
      }
      for (i = 0; i < 4913; i++) {
        float l[3] = { (float)(i / 289) / 16 * 100.390625f, (float)(i / 17 % 17) / 16 * 255.99609f - 128, (float)(i % 17) / 16 * 255.99609f - 128 }, s[4] = { 0 };
        l[0] = fminf(l[0], 100);
        if (l[0] < 100 || fabsf(l[1]) + fabsf(l[2]) > 16) ink_solve(lab, l, 1 - l[0] / 100 - .3f * fminf(hypotf(l[1], l[2]) / 60, 1), s);
        for (k = 0; k < 4; k++) w2(&b2a, (int)(CLAMP(s[k], 0, 1) * 65535 + .5f));
      }
      for (i = 0; i < 4; i++) {
        w2(&b2a, 0);
        w2(&b2a, 65535);
      }
      free(lab);
      keep = o;
    } else {
      Ink *m = (Ink *)keep;
      free(m->icc);
      m->icc = (uint8_t *)b.p;
      m->nicc = b.n;
      b.p = NULL;
    }
    icc_free(c);
    free(b.p);
  }
  free(a2b.p);
  free(b2a.p);
  return keep;
}
#undef TAG
static const Ink *ink_from(const uint8_t *icc, size_t n) {
  Icc *c = icc && n ? icc_read(icc, n) : NULL;
  const Ink *k;
  const Ink *def;
  if (!c || c->n != 4) {
    icc_free(c);
    return ink_ref(ink_default());
  }
  def = ink_default();
  if (def->nicc == n && !memcmp(def->icc, icc, n)) {
    icc_free(c);
    return ink_ref(def);
  }
  k = ink_make(c, icc, n, NULL);
  icc_free(c);
  return k;
}
const char *doc_profile(const Doc *d) {
  return d->deep == 2 && d->ink ? d->ink->name : "sRGB";
}
void doc_mode(Doc *d, int deep) {                                /* 0: RGB with 8 bits, 1: with 16, 2: CMYK */
  int i;
  if (deep == d->deep) return;
  if (deep == 2) {
    ink_drop(&d->ink);
    d->ink = ink_ref(ink_default());
  }
  doc_use(d);
  d->deep = deep;
  doc_use(d);
  for (i = 0; i < d->n; i++) if (d->l[i].kind == L_PIXEL) {
      img_deep(&d->l[i].px, deep);
      d->l[i].rev = ++d->ids;
    }
  if (deep != 2) ink_drop(&d->ink);
  doc_use(d);
  doc_dirty_all(d);
}

/* ── flat pictures: rendered, converted, packed and forgotten a strip at a time ── */
typedef struct {
  Doc *d;
  int bits, profile, ch, ink, tiff, step, le;
  Buf *z;
  uint32_t *ad;
} Exp;      /* ch: 3 RGB on white, 4 RGBA or CMYK (ink) */
static void exp_rows(const Exp *e, int y, int h, uint8_t *out) {                 /* samples side by side, the high byte first (le: last) */
  Doc *d = e->d;
  Rect r = { 0, y, d->w, h };
  size_t n = (size_t)d->w * (size_t)h, i;
  int k, deep = d->deep == 1 && e->bits == 16;
  uint8_t *p = xrealloc(NULL, n * 4), *x = deep || e->ink ? xrealloc(NULL, n * 4) : NULL;
  paint_range(d, 0, d->n, 0, r, p, x, (size_t)d->w * 4);
  if (e->ink) {
    for (i = 0; i < n; i++) {
      int a = p[i * 4 + 3];
      for (k = 0; k < 4; k++) {
        int v = (x[i * 4 + (size_t)k] * a + 255 * (255 - a) + 127) / 255;
        out[i * 4 + (size_t)k] = (uint8_t)(255 - v);
      }
    }
  }
  else if (e->bits == 8 && !e->profile) {
    if (e->ch == 4) memcpy(out, p, n * 4);
    else for (i = 0; i < n; i++) {
        int a = p[i * 4 + 3];
        for (k = 0; k < 3; k++) out[i * 3 + (size_t)k] = a == 255 ? p[i * 4 + (size_t)k] : (uint8_t)((p[i * 4 + (size_t)k] * a + 255 * (255 - a) + 127) / 255);
      }
  }
  else {
    uint16_t *t = xrealloc(NULL, n * 8), *q = t;
    join16(p, x, n, t);
    if (e->ch == 3) for (i = 0; i < n; i++, q += 4) if (q[3] < 65535) for (k = 0; k < 3; k++) q[k] = (uint16_t)(((uint64_t)q[k] * q[3] + 65535ull * (65535 - q[3]) + 32767) / 65535);
    to_profile(t, n, e->profile);
    for (i = 0, q = t; i < n; i++, q += 4) for (k = 0; k < e->ch; k++) if (e->bits == 8) *out++ = (uint8_t)((q[k] * 255u + 32895) >> 16);
        else {
          *out++ = (uint8_t)(e->le ? q[k] : q[k] >> 8);
          *out++ = (uint8_t)(e->le ? q[k] >> 8 : q[k]);
        }
    free(t);
  }
  free(p);
  free(x);
}
static void png_band(void *v, int a, int b) {
  Exp *e = v;
  size_t bp = (size_t)(e->ch * e->bits / 8), row = (size_t)e->d->w * bp, i;
  int k, y, f;
  for (k = a; k < b; k++) {
    int y0 = k * e->step, h = MIN(e->step, e->d->h - y0), up = y0 > 0;
    uint8_t *s = xrealloc(NULL, row * (size_t)(h + 1)), *o = xrealloc(NULL, (row + 1) * (size_t)h), *q = o, *t = xrealloc(NULL, row);
    Buf *z = &e->z[k];
    if (up) exp_rows(e, y0 - 1, h + 1, s);
    else {
      memset(s, 0, row);
      exp_rows(e, 0, h, s + row);
    }
    for (y = 0; y < h; y++, q += row + 1) {                  /* the filter that leaves the smallest numbers */
      const uint8_t *c = s + (size_t)(y + 1) * row, *u = c - row;
      uint64_t best = ~0ull;
      for (f = 0; f < 5; f++) {
        uint8_t *w = t;
        uint64_t sum = 0;
        for (i = 0; i < bp; i++) w[i] = (uint8_t)(c[i] - (f == 2 || f == 4 ? u[i] : f == 3 ? u[i] / 2 : 0));
        if (f == 0) memcpy(w, c, row);
        else if (f == 1) for (i = bp; i < row; i++) w[i] = (uint8_t)(c[i] - c[i - bp]);
        else if (f == 2) for (i = bp; i < row; i++) w[i] = (uint8_t)(c[i] - u[i]);
        else if (f == 3) for (i = bp; i < row; i++) w[i] = (uint8_t)(c[i] - (c[i - bp] + u[i]) / 2);
        else for (i = bp; i < row; i++) {
            int A = c[i - bp], B = u[i], C = u[i - bp], pa = abs(B - C), pb = abs(A - C), pc = abs(A + B - 2 * C);
            w[i] = (uint8_t)(c[i] - (pa <= pb && pa <= pc ? A : pb <= pc ? B : C));
          }
        for (i = 0; i < row; i++) sum += (uint64_t)abs((int8_t)w[i]);
        if (sum < best) {
          best = sum;
          q[0] = (uint8_t)f;
          memcpy(q + 1, w, row);
        }
      }
    }
    w4(z, 0);
    buf_str(z, "IDAT");
    if (!k) {
      w1(z, 0x78);
      w1(z, 0x9C);
    }
    deflate_piece(z, o, (row + 1) * (size_t)h, y0 + h == e->d->h);
    e->ad[k] = adler(1, o, (row + 1) * (size_t)h);
    free(s);
    free(o);
    free(t);
  }
}
static void png_chunk(Buf *b, const char *key, const void *p, size_t n) {
  size_t at = b->n;
  w4(b, (uint32_t)n);
  buf_str(b, key);
  if (n) buf_add(b, p, n);
  w4(b, crc32_(0, (uint8_t *)b->p + at + 4, n + 4));
}
static void png_write(Exp *e, Buf *b) {
  Buf q = { 0 }, c = { 0 };
  int n, i;
  size_t tot = 0;
  uint32_t a = 1, m = (uint32_t)(e->d->res / .0254 + .5);
  e->step = 64;
  n = (e->d->h + 63) / 64;
  e->z = xalloc(sizeof(Buf) * (size_t)n);
  e->ad = xalloc(sizeof(uint32_t) * (size_t)n);
  buf_add(b, "\x89PNG\r\n\x1a\n", 8);
  w4(&q, (uint32_t)e->d->w);
  w4(&q, (uint32_t)e->d->h);
  w1(&q, e->bits);
  w1(&q, e->ch == 4 ? 6 : 2);
  w1(&q, 0);
  w1(&q, 0);
  w1(&q, 0);
  png_chunk(b, "IHDR", q.p, q.n);
  q.n = 0;
  if (e->profile) {
    icc_rgb(&c, e->profile);
    buf_add(&q, g_rgb[e->profile].name, strlen(g_rgb[e->profile].name) + 1);
    w1(&q, 0);
    deflate_all(&q, (uint8_t *)c.p, c.n);
    png_chunk(b, "iCCP", q.p, q.n);
    free(c.p);
    q.n = 0;
  }
  else png_chunk(b, "sRGB", "", 1);
  w4(&q, m);
  w4(&q, m);
  w1(&q, 1);
  png_chunk(b, "pHYs", q.p, q.n);
  free(q.p);
  par(n, 1, png_band, e);
  for (i = 0; i < n; i++) {
    tot += e->z[i].n + 16;
  }
  buf_room(b, tot + 32);
  for (i = 0; i < n; i++) {
    Buf *z = &e->z[i];
    a = adler_join(a, e->ad[i], ((size_t)(e->d->w * e->ch * (e->bits / 8)) + 1) * (size_t)MIN(64, e->d->h - i * 64));
    if (i == n - 1) w4(z, a);
    wput4(z, 0, (uint32_t)(z->n - 8));
    buf_add(b, z->p, z->n);
    w4(b, crc32_(0, (uint8_t *)z->p + 4, z->n - 4));
    free(z->p);
  }
  png_chunk(b, "IEND", NULL, 0);
  free(e->z);
  free(e->ad);
}
static void tiff_band(void *v, int a, int b) {
  Exp *e = v;
  int bp = e->ch * e->bits / 8, k, y, x;
  size_t row = (size_t)(e->d->w * bp);
  for (k = a; k < b; k++) {
    int y0 = k * e->step, h = MIN(e->step, e->d->h - y0);
    uint8_t *s = xrealloc(NULL, row * (size_t)h);
    exp_rows(e, y0, h, s);
    for (y = 0; y < h; y++) {
      uint8_t *p = s + (size_t)y * row;
      if (e->bits == 8) for (x = (int)row - 1; x >= bp; x--) p[x] = (uint8_t)(p[x] - p[x - bp]);
      else for (x = (int)row - 2; x >= bp; x -= 2) {
          int u = (p[x] | p[x + 1] << 8) - (p[x - bp] | p[x - bp + 1] << 8);
          p[x] = (uint8_t)u;
          p[x + 1] = (uint8_t)(u >> 8);
        }
    }
    deflate_all(&e->z[k], s, row * (size_t)h);
    free(s);
  }
}
static void l2(Buf *b, int v) {
  w1(b, v);
  w1(b, v >> 8);
}
static void l4(Buf *b, uint32_t v) {
  l2(b, (int)(v & 65535));
  l2(b, (int)(v >> 16));
}
static void tiff_write(Exp *e, Buf *b) {
  Buf c = { 0 }, t = { 0 };
  int n, i, k = 0, alpha = e->ch == 4 && !e->ink;
  size_t tot = 0, at[8], ifd;
  Doc *d = e->d;
  uint32_t res = (uint32_t)(d->res * 1000 + .5);
  e->step = 64;
  e->le = 1;
  n = (d->h + 63) / 64;
  e->z = xalloc(sizeof(Buf) * (size_t)n);
  par(n, 1, tiff_band, e);
  if (e->ink) buf_add(&c, d->ink->icc, d->ink->nicc);
  else icc_rgb(&c, e->profile);
  for (i = 0; i < n; i++) tot += e->z[i].n + 9;
  buf_room(b, tot + c.n + 400);
  buf_add(b, "II*", 4);
  l4(b, 0);
#define EVEN() do { if (b->n & 1) w1(b, 0); } while (0)
#define E(tag, type, count, v) do { l2(&t, tag); l2(&t, type); l4(&t, (uint32_t)(count)); l4(&t, (uint32_t)(v)); k++; } while (0)
  {
    uint32_t *o = xalloc(sizeof *o * (size_t)n);
    for (i = 0; i < n; i++) {
      EVEN();
      o[i] = (uint32_t)b->n;
      buf_add(b, e->z[i].p, e->z[i].n);
      free(e->z[i].p);
    }
    EVEN();
    at[0] = b->n;
    for (i = 0; i < n; i++) l4(b, o[i]);
    at[1] = b->n;
    for (i = 0; i < n; i++) l4(b, (uint32_t)e->z[i].n);
    at[6] = o[0];
    free(o);
  }
  at[2] = b->n;
  for (i = 0; i < 4; i++) l2(b, e->bits);
  at[3] = b->n;
  l4(b, res);
  l4(b, 1000);
  at[4] = b->n;
  buf_add(b, c.p, c.n);
  EVEN();
  ifd = b->n;
  E(256, 4, 1, d->w);
  E(257, 4, 1, d->h);
  E(258, 3, e->ch, at[2]);
  E(259, 3, 1, 8);
  E(262, 3, 1, e->ink ? 5 : 2);
  E(273, 4, n, n > 1 ? at[0] : at[6]);
  E(277, 3, 1, e->ch);
  E(278, 4, 1, 64);
  E(279, 4, n, n > 1 ? at[1] : e->z[0].n);
  E(282, 5, 1, at[3]);
  E(283, 5, 1, at[3]);
  E(284, 3, 1, 1);
  E(296, 3, 1, 2);
  E(317, 3, 1, 2);
  if (alpha) E(338, 3, 1, 2);
  E(34675, 7, c.n, at[4]);
#undef E
#undef EVEN
  l2(b, k);
  buf_add(b, t.p, t.n);
  l4(b, 0);
  for (i = 0; i < 4; i++) b->p[4 + i] = (char)(ifd >> i * 8);
  free(t.p);
  free(c.p);
  free(e->z);
}
/* ── TIFF, which cameras build their raw files on as well ──────────── */
typedef struct {
  const uint8_t *b;
  size_t n;
  int le;
} Tif;
static uint32_t t2(const Tif *t, size_t o) {
  return o + 2 > t->n || o + 2 < o ? 0 : t->le ? (uint32_t)t->b[o + 1] << 8 | t->b[o] : (uint32_t)t->b[o] << 8 | t->b[o + 1];
}
static uint32_t t4(const Tif *t, size_t o) {
  return t->le ? t2(t, o + 2) << 16 | t2(t, o) : t2(t, o) << 16 | t2(t, o + 2);
}
static int tif_open(Tif *t, const uint8_t *b, size_t n) {
  uint32_t m;
  t->b = b;
  t->n = n;
  if (n < 16 || (memcmp(b, "II", 2) && memcmp(b, "MM", 2))) return 0;
  t->le = b[0] == 'I';
  m = t2(t, 2);
  return m == 42;
}
/* The place of a tag's values, their number and type. */
static size_t tif_tag(const Tif *t, size_t ifd, int tag, uint32_t *count, int *type) {
  static const uint8_t sz[14] = { 1, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4 };
  uint32_t i, c = t2(t, ifd);
  if (ifd < 8 || ifd + 2 > t->n) return 0;
  for (i = 0; i < c; i++) {
    size_t e = ifd + 2 + (size_t)i * 12, at, len;
    if (e + 12 > t->n) return 0;
    if ((int)t2(t, e) != tag) continue;
    *type = (int)t2(t, e + 2);
    *count = t4(t, e + 4);
    if (*type > 13 || !*type) return 0;
    len = (size_t)*count * sz[*type];
    at = len > 4 ? t4(t, e + 8) : e + 8;
    return at <= t->n && len <= t->n - at ? at : 0;
  }
  return 0;
}
static double tif_at(const Tif *t, size_t at, int type, uint32_t i) {
  union {
    uint32_t u;
    float f;
  } v;
  switch (type) {
  case 1:
  case 2:
  case 7:
    return t->b[at + i];
  case 6:
    return (int8_t)t->b[at + i];
  case 3:
    return t2(t, at + (size_t)i * 2);
  case 8:
    return (int16_t)t2(t, at + (size_t)i * 2);
  case 4:
  case 13:
    return t4(t, at + (size_t)i * 4);
  case 9:
    return (int32_t)t4(t, at + (size_t)i * 4);
  case 11:
    v.u = t4(t, at + (size_t)i * 4);
    return isfinite(v.f) ? v.f : 0;
  case 5: {
    double d = t4(t, at + (size_t)i * 8 + 4);
    return d ? t4(t, at + (size_t)i * 8) / d : 0;
  }
  case 10: {
    double d = (int32_t)t4(t, at + (size_t)i * 8 + 4);
    return d ? (int32_t)t4(t, at + (size_t)i * 8) / d : 0;
  }
  }
  return 0;
}
static double tif_num(const Tif *t, size_t ifd, int tag, uint32_t i, double def) {
  uint32_t c;
  int ty;
  size_t at = tif_tag(t, ifd, tag, &c, &ty);
  return at && i < c ? tif_at(t, at, ty, i) : def;
}
static size_t unlzw(const uint8_t *s, size_t n, uint8_t *o, size_t cap) {
  uint16_t *pre = xalloc(sizeof *pre * 4097);
  uint8_t *ch = xalloc(4097), *st = xalloc(4097);
  int bitsn = 9, next = 258, old = -1, i, first = 0;
  size_t bit = 0, k = 0;
  while (k < cap && (bit + (size_t)bitsn + 7) / 8 <= n) {
    size_t a = bit >> 3;
    uint32_t v = (uint32_t)s[a] << 16 | (a + 1 < n ? (uint32_t)s[a + 1] << 8 : 0) | (a + 2 < n ? s[a + 2] : 0);
    int c = (int)(v >> (24 - (int)(bit & 7) - bitsn)) & ((1 << bitsn) - 1), code = c, m = 0;
    bit += (size_t)bitsn;
    if (c == 257) break;
    if (c == 256) {
      bitsn = 9;
      next = 258;
      old = -1;
      continue;
    }
    if (old < 0) {
      if (c > 255) break;
      o[k++] = (uint8_t)c;
      old = first = c;
      continue;
    }
    if (c > next || next > 4096) break;
    if (c == next) {
      st[m++] = (uint8_t)first;
      code = old;
    }
    while (code > 257 && m < 4096) {
      st[m++] = ch[code];
      code = pre[code];
    }
    first = code & 255;
    st[m++] = (uint8_t)first;
    if (next < 4096) {
      pre[next] = (uint16_t)old;
      ch[next] = (uint8_t)first;
    }
    next++;
    old = c;
    for (i = m; i-- && k < cap;) o[k++] = st[i];
    if (next + 1 >= 1 << bitsn && bitsn < 12) bitsn++;
  }
  free(pre);
  free(ch);
  free(st);
  return k;
}
typedef struct {
  const Tif *t;
  size_t ifd, at, cnt;
  int ty, cty, tile, w, h, bw, bh, nb, comp, bps, spp, bspp, planar, pred, bad, fl;
  uint8_t *out;
} TifJob;       /* out: spp samples of 8, or 16 (native), a pixel */
static void tif_blocks(void *v, int a, int b) {
  TifJob *J = v;
  const Tif *t = J->t;
  int k;
  size_t bpl = ((size_t)J->bw * (size_t)J->bspp * (size_t)J->bps + 7) / 8, tot = bpl * (size_t)J->bh;
  uint8_t *raw = xrealloc(NULL, tot + 8);
  for (k = a; k < b; k++) {
    int pl = J->planar ? k / J->nb : 0, q = J->planar ? k % J->nb : k, nx = J->tile ? (J->w + J->bw - 1) / J->bw : 1, X = q % nx * J->bw, Y = q / nx * J->bh, x, y, c, B = J->bps / 8;
    size_t off = (size_t)tif_at(t, J->at, J->ty, (uint32_t)k), len = (size_t)tif_at(t, J->cnt, J->cty, (uint32_t)k), got = 0;
    const uint8_t *s;
    if (off >= t->n) {
      J->bad = 1;
      continue;
    }
    len = MIN(len, t->n - off);
    s = t->b + off;
    memset(raw, 0, tot);
    if (J->comp == 1) {
      got = MIN(len, tot);
      memcpy(raw, s, got);
    }
    else if (J->comp == 5) got = unlzw(s, len, raw, tot);
    else if (J->comp == 32773) got = unpack(s, len, raw, tot);
    else {
      int g = tot < 0x7FFFFFF0 ? stbi_zlib_decode_buffer((char *)raw, (int)tot, (const char *)s, (int)MIN(len, (size_t)0x7FFFFFF0)) : -1;
      got = g > 0 ? (size_t)g : 0;
    }
    if (!got) J->bad = 1;
    for (y = 0; y < J->bh && Y + y < J->h; y++) {
      uint8_t *r = raw + (size_t)y * bpl;
      int n = J->bw * J->bspp, st = J->bspp;
      if (J->pred == 2 && B == 1) for (x = st; x < n; x++) r[x] = (uint8_t)(r[x] + r[x - st]);
      else if (J->pred == 2 && B == 2) for (x = st; x < n; x++) {
          uint32_t u = (t->le ? (uint32_t)(r[x * 2] | r[x * 2 + 1] << 8) + (uint32_t)(r[(x - st) * 2] | r[(x - st) * 2 + 1] << 8) : (uint32_t)(r[x * 2] << 8 | r[x * 2 + 1]) + (uint32_t)(r[(x - st) * 2] << 8 | r[(x - st) * 2 + 1]));
          r[x * 2 + !t->le] = (uint8_t)u;
          r[x * 2 + t->le] = (uint8_t)(u >> 8);
        }
      else if (J->pred == 3) {
        uint8_t *w = xrealloc(NULL, bpl);
        int m = n * B;
        for (x = st; x < m; x++) r[x] = (uint8_t)(r[x] + r[x - st]);
        for (x = 0; x < n; x++) for (c = 0; c < B; c++) w[x * B + (t->le ? B - 1 - c : c)] = r[c * n + x];
        memcpy(r, w, (size_t)m);
        free(w);
      }
      for (x = 0; x < J->bw && X + x < J->w; x++) for (c = 0; c < J->bspp; c++) {
          size_t i = ((size_t)(Y + y) * (size_t)J->w + (size_t)(X + x)) * (size_t)J->spp + (size_t)(J->planar ? pl : c);
          int e = x * J->bspp + c;
          const uint8_t *p = r + e * B;
          if (J->bps == 8) J->out[i] = *p;
          else if (J->bps == 16 && !J->fl) ((uint16_t *)(void *)J->out)[i] = (uint16_t)(t->le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]);
          else if (J->bps == 32) {
            union {
              uint32_t u;
              float f;
            } f;
            f.u = t->le ? (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0] : g4(p);
            ((uint16_t *)(void *)J->out)[i] = J->fl ? (uint16_t)(f.f > 0 ? f.f >= 1 ? 65535 : srgb_enc(f.f) * 65535 + .5f : 0) : (uint16_t)(f.u >> 16);
          }
          else {
            int bit = e * J->bps;
            J->out[i] = (uint8_t)((r[bit >> 3] >> (8 - J->bps - (bit & 7)) & ((1 << J->bps) - 1)) * (J->spp == 1 && J->pred == -1 ? 1 : 255 / ((1 << J->bps) - 1)));
          }
        }
    }
  }
  free(raw);
}
/* The samples of one picture of the file: nothing unusual about the way they are stored, or NULL. */
static uint8_t *tif_pixels(const Tif *t, size_t ifd, TifJob *j, int whole) {
  uint32_t c, cc;
  double nbd;
  int ph = (int)tif_num(t, ifd, 262, 0, 1);
  memset(j, 0, sizeof *j);
  j->t = t;
  j->ifd = ifd;
  j->w = (int)tif_num(t, ifd, 256, 0, 0);
  j->h = (int)tif_num(t, ifd, 257, 0, 0);
  j->comp = (int)tif_num(t, ifd, 259, 0, 1);
  j->bps = (int)tif_num(t, ifd, 258, 0, 1);
  j->spp = (int)tif_num(t, ifd, 277, 0, 1);
  j->planar = tif_num(t, ifd, 284, 0, 1) == 2;
  j->pred = (int)tif_num(t, ifd, 317, 0, 1);
  j->fl = tif_num(t, ifd, 339, 0, 1) == 3;
  if (j->w < 1 || j->h < 1 || j->w > PH_MAX || j->h > PH_MAX || (double)j->w * j->h > PH_MAXPIX || j->spp < 1 || j->spp > 8 || (j->bps != 1 && j->bps != 2 && j->bps != 4 && j->bps != 8 && j->bps != 16 && j->bps != 32) || (j->fl && j->bps != 32) || (j->comp != 1 && j->comp != 5 && j->comp != 8 && j->comp != 32946 && j->comp != 32773)) return NULL;
  if (ph == 3 && j->bps < 8) j->pred = -1;
  (void)whole;
  j->tile = tif_tag(t, ifd, 322, &c, &j->ty) != 0;
  j->bw = j->tile ? (int)tif_num(t, ifd, 322, 0, 0) : j->w;
  j->bh = (int)(j->tile ? tif_num(t, ifd, 323, 0, 0) : MIN(tif_num(t, ifd, 278, 0, j->h), j->h));
  if (j->bw < 1 || j->bh < 1 || j->bw > 2 * PH_MAX || j->bh > 2 * PH_MAX) return NULL;
  j->bspp = j->planar ? 1 : j->spp;
  nbd = ceil((double)j->w / j->bw) * ceil((double)j->h / j->bh);
  j->nb = (int)nbd;
  j->at = tif_tag(t, ifd, j->tile ? 324 : 273, &c, &j->ty);
  j->cnt = tif_tag(t, ifd, j->tile ? 325 : 279, &cc, &j->cty);
  if (nbd * (j->planar ? j->spp : 1) > c || !j->at) return NULL;
  if (!j->cnt || cc < c) return NULL;
  if ((double)j->w * j->h * j->spp / 8 * j->bps / 1100 > (double)t->n + 64) return NULL;      /* no packing is that good */
  j->out = xalloc((size_t)j->w * (size_t)j->h * (size_t)j->spp * (j->bps > 8 ? 2 : 1));
  par(j->nb * (j->planar ? j->spp : 1), 1, tif_blocks, j);
  return j->out;
}
static Doc *tiff_read(const uint8_t *b, size_t n, char *err, size_t cap) {
  Tif t;
  TifJob j;
  size_t ifd, px, i, at;
  uint8_t *s;
  int ph, ex, k, wide_, deep, ty, base;
  uint32_t c;
  Doc *d;
  Layer *l;
  Img *m;
  Icc *icc = NULL;
  double res;
  if (!tif_open(&t, b, n) || !(ifd = t4(&t, 4))) return NULL;
  if (!(s = tif_pixels(&t, ifd, &j, 1))) {
    snprintf(err, cap, "この TIFF の形式 (圧縮 %d、%d ビット) には対応していません。", (int)tif_num(&t, ifd, 259, 0, 1), (int)tif_num(&t, ifd, 258, 0, 1));
    return NULL;
  }
  ph = (int)tif_num(&t, ifd, 262, 0, 1);
  wide_ = j.bps > 8;
  px = (size_t)j.w * (size_t)j.h;
  base = ph == 5 ? 4 : ph == 2 || ph == 6 ? 3 : 1;
  ex = j.spp > base ? (int)tif_num(&t, ifd, 338, 0, 0) : 0;
  if (j.spp < base || ph > 6 || ph == 4 || ph == 6) {
    free(s);
    snprintf(err, cap, "この TIFF の色の形式には対応していません。");
    return NULL;
  }
  deep = ph == 5 ? 2 : wide_ ? 1 : 0;
  d = doc_blank(j.w, j.h);
  d->deep = deep;
  res = tif_num(&t, ifd, 282, 0, 0) * (tif_num(&t, ifd, 296, 0, 2) == 3 ? 2.54 : 1);
  if (res >= 1 && res < 10000) d->res = res;
  l = layer_add(d, L_PIXEL, "背景");
  m = &l->px;
  *m = img_new(0, 0, j.w, j.h, 4, 0);
  if (deep) {
    m->ex = xalloc(px * 4);
    m->deep = deep;
  }
  at = tif_tag(&t, ifd, 34675, &c, &ty);
  if (deep == 2) {
    d->ink = ink_from(at ? b + at : NULL, c);
    if (wide_) lose(d, "CMYK の 16 ビットの階調 (8 ビットに変換しました)");
  }
  else if (at) icc = icc_read(b + at, c);
  at = tif_tag(&t, ifd, 320, &c, &ty);
  for (i = 0; i < px; i++) {
    uint16_t v[8];
    uint8_t *o = m->d + i * 4, *x = m->ex + (m->ex ? i * 4 : 0);
    int a;
    for (k = 0; k < j.spp; k++) v[k] = wide_ ? ((uint16_t *)(void *)s)[i * (size_t)j.spp + (size_t)k] : (uint16_t)(s[i * (size_t)j.spp + (size_t)k] * 257);
    a = ex == 1 || ex == 2 ? v[base] : 65535;
    if (ph == 0) v[0] = (uint16_t)(65535 - v[0]);
    if (ph == 3 && at) {
      uint32_t q = wide_ ? v[0] : v[0] / 257, N = c / 3;
      v[0] = v[1] = v[2] = 0;
      if (q < N) for (k = 0; k < 3; k++) v[k] = (uint16_t)tif_at(&t, at, ty, q + N * (uint32_t)k);
      base = 3;
    }
    else if (base == 1) v[1] = v[2] = v[0];
    if (ex == 1 && a && a < 65535 && deep != 2) for (k = 0; k < 3; k++) v[k] = (uint16_t)MIN((uint32_t)v[k] * 65535u / (uint32_t)a, 65535u);
    if (deep == 2) {
      for (k = 0; k < 4; k++) x[k] = (uint8_t)(255 - ((v[k] * 255u + 32895) >> 16));
      o[3] = 255;
    }
    else {
      v[3] = (uint16_t)a;
      for (k = 0; k < 4; k++) if (deep) {
          o[k] = (uint8_t)(v[k] >> 8);
          x[k] = (uint8_t)v[k];
        }
        else o[k] = (uint8_t)((v[k] * 255u + 32895) >> 16);
    }
    if (ph == 3) base = 1;
  }
  free(s);
  if (deep == 2) {
    doc_use(d);
    ink_view(d->ink, m->ex, m->d, px);
    snprintf(d->note, sizeof d->note, "CMYK として開きました (%s)", d->ink->name);
  }
  if (icc) {
    if (icc->n < 4) {
      icc_img(icc, m);
      icc_note(d, icc);
    }
    icc_free(icc);
  }
  if (j.bad) lose(d, "壊れた部分の画素");
  k = (int)tif_num(&t, ifd, 274, 0, 1);
  if (k > 1 && k < 9) doc_orient(d, k);
  if (tif_num(&t, ifd, 254, 0, 0) == 0 && t4(&t, ifd + 2 + (size_t)t2(&t, ifd) * 12)) lose(d, "2 ページ目から");
  return d;
}

static void lab_rgb(int L, int A, int B, uint8_t *o) {
  float l = (float)L / 2.55f, fy = (l + 16) / 116, f[3] = { fy + (float)(A - 128) / 500, fy, fy - (float)(B - 128) / 200 }, c[3], r[3];
  int i;
  static const float wh[3] = { .9642f, 1, .8249f };
  for (i = 0; i < 3; i++) c[i] = wh[i] * (f[i] > .2069f ? f[i] * f[i] * f[i] : (f[i] - 16 / 116.f) / 7.787f);
  r[0] = 3.1339f * c[0] - 1.6169f * c[1] - .4906f * c[2];
  r[1] = -.9788f * c[0] + 1.9161f * c[1] + .0335f * c[2];
  r[2] = .0719f * c[0] - .2290f * c[1] + 1.4052f * c[2];
  for (i = 0; i < 3; i++) {
    float v = r[i] <= .0031308f ? 12.92f * r[i] : 1.055f * powf(r[i], 1 / 2.4f) - .055f;
    o[i] = (uint8_t)(CLAMP(v, 0, 1) * 255 + .5f);
  }
}
/* c: up to four color planes */
static void join(Img *m, size_t n, int mode, uint8_t *const c[4], uint8_t *const x[4], const uint8_t *pal) {      /* x: their low bytes */
  size_t i;
  int k;
  for (i = 0; i < n; i++) {
    uint8_t *o = m->d + i * 4, *e = m->ex + (m->ex ? i * 4 : 0);
#define C(k) (c[k] ? c[k][i] : mode == 4 ? 255 : 0)
    if (m->deep == 2) {
      for (k = 0; k < 4; k++) e[k] = (uint8_t)C(k);
      continue;
    }
    if (m->deep == 1) {
      for (k = 0; k < 3; k++) {
        int q = mode == 1 ? 0 : k;
        o[k] = (uint8_t)C(q);
        e[k] = x[q] ? x[q][i] : o[k];
      }
      continue;
    }
    if (mode == 3) {
      o[0] = C(0);
      o[1] = C(1);
      o[2] = C(2);
    }
    else if (mode == 9) lab_rgb(C(0), C(1), C(2), o);
    else if (mode == 2 && pal) {
      int v = C(0);
      o[0] = pal[v];
      o[1] = pal[v + 256];
      o[2] = pal[v + 512];
    }
    else o[0] = o[1] = o[2] = C(0);
#undef C
  }
  if (m->deep == 2) ink_view(g_ink, m->ex, m->d, n);
}
static int key_is(const uint8_t *k, const char *s) {
  return !memcmp(k, s, 4);
}
static void adj_read(Doc *d, Layer *l, const uint8_t *key, Rd q) {
  static const struct {
    const char *k;
    int op;
  } m[] = { {"levl", OP_LEVELS}, {"curv", OP_CURVES}, {"hue2", OP_HUESAT}, {"blnc", OP_BALANCE}, {"brit", OP_BRIGHT}, {"nvrt", OP_INVERT}, {"post", OP_POSTERIZE}, {"thrs", OP_THRESHOLD}, {"expA", OP_EXPOSURE} };
  int i, k, j, op = -1;
  Adj a;
  for (i = 0; i < COUNT(m); i++) if (key_is(key, m[i].k)) op = m[i].op;
  if (op < 0) return;
  adj_init(&a, op);
  if (op == OP_LEVELS) {
    r2(&q);
    for (k = 0; k < 4; k++) {
      float *p = a.p + k * 5;
      p[0] = (float)r2(&q);
      p[2] = (float)r2(&q);
      p[3] = (float)r2(&q);
      p[4] = (float)r2(&q);
      p[1] = (float)r2(&q) / 100;
    }
  }
  else if (op == OP_CURVES) {
    int map = (int)r1(&q), ver = (int)r2(&q);
    uint32_t bits = r4(&q);
    if (map || (ver != 1 && ver != 4)) return;
    for (k = 0; k < 4 && !q.bad; k++) {
      int n;
      Curve *c = &a.cv[k];
      if (ver == 1 ? !(bits >> k & 1) : k >= (int)bits) continue;
      n = (int)r2(&q);
      if (n < 2 || n > 19) return;
      c->n = 0;
      for (j = 0; j < n; j++) {
        int y = (int)r2(&q), x = (int)r2(&q);
        if (c->n < 16 && (!c->n || x > c->x[c->n - 1])) {
          c->x[c->n] = (uint8_t)MIN(x, 255);
          c->y[c->n++] = (uint8_t)MIN(y, 255);
        }
      }
      if (c->n < 2) return;
    }
  }
  else if (op == OP_HUESAT) {
    int ch, cs, cl, col;
    r2(&q);
    col = (int)r1(&q);
    r1(&q);
    ch = rs2(&q);
    cs = rs2(&q);
    cl = rs2(&q);
    a.p[0] = (float)rs2(&q);
    a.p[1] = (float)rs2(&q);
    a.p[2] = (float)rs2(&q);
    if (col) {
      a.p[3] = 1;
      a.p[0] = (float)(ch > 180 ? ch - 360 : ch);
      a.p[1] = ((float)cs / 100 - .25f) / .75f * 100;
      a.p[2] = (float)cl;
    }
  }
  else if (op == OP_BALANCE) {
    for (k = 0; k < 9; k++) a.p[k] = (float)rs2(&q);
    a.p[9] = r1(&q) != 0;
  }
  else if (op == OP_BRIGHT) {
    a.p[0] = (float)rs2(&q);
    a.p[1] = (float)rs2(&q);
  }
  else if (op == OP_POSTERIZE || op == OP_THRESHOLD) a.p[0] = (float)r2(&q);
  else if (op == OP_EXPOSURE) {
    r2(&q);
    a.p[0] = rf4(&q);
    a.p[1] = rf4(&q);
    a.p[2] = rf4(&q);
  }
  if (q.bad) {
    lose(d, "一部の調整レイヤー");
    return;
  }
  for (k = 0; k < (op == OP_LEVELS ? 20 : op_info[op].n); k++) {
    const Param *p = &op_info[op].p[op == OP_LEVELS ? k % 5 : k];
    a.p[k] = CLAMP(a.p[k], p->lo, p->hi);
  }
  l->kind = L_ADJ;
  l->adj = a;
}
/* paths: records of 26 bytes, coordinates as parts of the picture's height and width */
static Path *psd_path(Rd q, int w, int h, int *nonzero) {
  Path *p = NULL;
  int start = 0, closed = 1, k;
  while (q.n - q.i >= 26) {
    Rd r = sub(&q, 26);
    int t = (int)r2(&r);
    float c[6];
    if (t == 0 || t == 3) {
      start = 1;
      closed = !t;
      r2(&r);
      if (r2(&r) == 1 && nonzero) *nonzero = 1;
    }
    if (t != 1 && t != 2 && t != 4 && t != 5) continue;
    if (p && p->n >= 100000) break;
    for (k = 0; k < 6; k++) c[k] = (float)((double)(int32_t)r4(&r) / 16777216 * (k & 1 ? w : h));
    {
      Node *v = path_add(&p, c[3], c[2], start, closed);
      v->iy = c[0];
      v->ix = c[1];
      v->oy = c[4];
      v->ox = c[5];
      start = 0;
    }
  }
  return p;
}
static void psd_path_put(Buf *b, const Path *p, int w, int h) {
  int s, e, i, k;
  for (i = 6; i < 9; i += 2) {
    w2(b, i);
    for (k = 0; k < 6; k++) w4(b, 0);
  }
  for (s = 0; s < p->n; s = e) {
    int cl = p->v[s].closed;
    for (e = s + 1; e < p->n && !p->v[e].start; e++) {} w2(b, cl ? 0 : 3);
    w2(b, e - s);
    w2(b, 0);
    w2(b, 1);
    for (k = 0; k < 9; k++) w2(b, 0);
    for (i = s; i < e; i++) {
      const Node *v = &p->v[i];
      float c[6] = { v->iy, v->ix, v->y, v->x, v->oy, v->ox }, ax = v->x - v->ix, ay = v->y - v->iy, bx = v->ox - v->x, by = v->oy - v->y;
      int smooth = fabsf(ax * by - ay * bx) <= .001f * hypotf(ax, ay) * hypotf(bx, by) && ax * bx + ay * by > 0;
      w2(b, (cl ? 1 : 4) + !smooth);
      for (k = 0; k < 6; k++) w4(b, (uint32_t)(int32_t)lround(CLAMP((double)c[k] / (k & 1 ? w : h), -127, 127) * 16777216));
    }
  }
}
static const uint8_t *seek(Rd q, const char *key, size_t more) {
  size_t n = strlen(key), i;
  if (!q.bad) for (i = 0; i + n + more <= q.n; i++) if (q.p[i] == (uint8_t)*key && !memcmp(q.p + i, key, n)) return q.p + i + n;
  return NULL;
}
static double f64(const uint8_t *p) {
  union {
    uint64_t u;
    double d;
  } v;
  v.u = (uint64_t)g4(p) << 32 | g4(p + 4);
  return isfinite(v.d) ? v.d : 0;
}
static int psd_color(Rd q, uint32_t *c) {
  static const char *const k[3] = { "Rd  doub", "Grn doub", "Bl  doub" };
  int i;
  *c = 0;
  for (i = 0; i < 3; i++) {
    const uint8_t *p = seek(q, k[i], 8);
    if (!p) return 0;
    *c = *c << 8 | (uint32_t)(CLAMP(f64(p), 0, 255) + .5);
  }
  return 1;
}
static int same_fill(const Doc *d, const Layer *l) {
  Img a = path_mask(l->path, wide(d), 0, 0), b = path_mask(l->path, wide(d), 0, 1);
  size_t i, n = (size_t)a.w * (size_t)a.h;
  int r = a.w == b.w && a.h == b.h;
  for (i = 0; r && i < n; i++) r = abs(a.d[i] - b.d[i]) < 9;
  img_free(&a);
  img_free(&b);
  return r;
}
static int psd_vector(const Doc *d, const Layer *l) {
  return l->kind == L_SHAPE && l->path && l->sh.on && l->sh.width <= 0 && (!l->sh.nonzero || same_fill(d, l));  /* can be written as a shape of the PSD format */
}
typedef struct {
  int id;
  size_t len;
} Chan;
static void psd_layers(Doc *d, Rd *r, int mode, int depth, int big, const uint8_t *pal) {
  int n = rs2(r), i, k, dep = 0;
  Layer *ls;
  struct {
    int nc, skip, sect, mx, my, mw, mh, mdef, fill, nz;
    uint32_t color;
    Path *path;
    Rd stroke;
    Chan c[60];
  } *in;
  n = abs(n);
  if (!n || r->bad || n > 8000) return;
  ls = xalloc(sizeof *ls * (size_t)n);
  in = xalloc(sizeof *in * (size_t)n);
  for (i = 0; i < n; i++) {
    Layer *l = &ls[i];
    int t = (int)r4(r), lf = (int)r4(r), b = (int)r4(r), rt = (int)r4(r), fl, clip;
    const uint8_t *key;
    Rd x;
    size_t ml;
    in[i].nc = (int)r2(r);
    if (r->bad || in[i].nc > 60 || abs(t) > 1 << 20 || abs(lf) > 1 << 20 || abs(b) > 1 << 20 || abs(rt) > 1 << 20) {
      n = i;
      r->bad = 1;
      break;
    }
    for (k = 0; k < in[i].nc; k++) {
      in[i].c[k].id = rs2(r);
      in[i].c[k].len = rlen(r, big);
    }
    take(r, 4);
    key = take(r, 4);
    l->op = (float)r1(r) / 255;
    clip = (int)r1(r);
    fl = (int)r1(r);
    r1(r);
    x = sub(r, r4(r));
    if (!key || x.bad) {
      n = i;
      r->bad = 1;
      break;
    }
    d->cur = -1;
    {
      Layer *tmp = layer_add(d, L_PIXEL, "");
      Layer keep = *tmp;
      keep.op = l->op;
      *l = keep;
      d->n = 0;
    }
    l->clip = clip != 0;
    l->vis = !(fl & 2);
    l->lock = fl & 1;
    l->mode = BM_NORMAL;
    for (k = 0; k < BM_COUNT; k++) if (key_is(key, blend_info[k].key)) l->mode = k;
    l->px.x = lf;
    l->px.y = t;
    l->px.w = MAX(rt - lf, 0);
    l->px.h = MAX(b - t, 0);
    if ((double)l->px.w * l->px.h > 4 * PH_MAXPIX) {
      n = i;
      r->bad = 1;
      break;
    }
    ml = r4(&x);
    {
      Rd m = sub(&x, ml);
      if (ml >= 18 && !m.bad) {
        int mt = (int)r4(&m), mlf = (int)r4(&m), mb = (int)r4(&m), mr = (int)r4(&m);
        in[i].mdef = (int)r1(&m);
        k = (int)r1(&m);
        l->mask_on = !(k & 2);
        if (mb >= mt && mr >= mlf && mb - mt <= 3 * PH_MAX && mr - mlf <= 3 * PH_MAX && abs(mt) < 1 << 20 && abs(mlf) < 1 << 20) {
          l->has_mask = 1;
          in[i].mx = mlf;
          in[i].my = mt;
          in[i].mw = mr - mlf;
          in[i].mh = mb - mt;
        }
      }
    }
    take(&x, r4(&x));
    {
      int pn = (int)r1(&x);
      const uint8_t *s = take(&x, (size_t)pn);
      if (s) {
        int j;
        for (j = 0; j < pn && j < 90; j++) l->name[j] = s[j] < 0x80 ? (char)s[j] : '?';
        l->name[j] = 0;
      }
      take(&x, (size_t)((4 - (pn + 1) % 4) % 4));
    }
    while (!x.bad && x.n - x.i >= 12) {
      const uint8_t *sg = take(&x, 4), *kk = take(&x, 4);
      size_t len;
      Rd q;
      if (!key_is(sg, "8BIM") && !key_is(sg, "8B64")) break;
      len = big && strstr("LMsk Lr16 Lr32 Layr Mt16 Mt32 Mtrn Alph FMsk lnk2 FEid FXid PxSD", ((char[5]) {
        (char)kk[0], (char)kk[1], (char)kk[2], (char)kk[3], 0
      })) ? rlen(&x, 1) : r4(&x);
      q = sub(&x, len);
      if (q.bad) break;
      if ((len & 1) && x.i < x.n) take(&x, 1);
      if (key_is(kk, "luni")) {
        size_t c = r4(&q), o = 0;
        char s[96];
        while (c-- && !q.bad && o < sizeof s - 5) {
          uint32_t u = r2(&q);
          if (u >= 0xD800 && u < 0xDC00 && c) {
            u = 0x10000 + ((u - 0xD800) << 10) + ((r2(&q) - 0xDC00) & 0x3FF);
            c--;
          }
          if (u) o += (size_t)u8_put(s + o, u);
        }
        s[o] = 0;
        memcpy(l->name, s, o + 1);
      }
      else if (key_is(kk, "lsct") || key_is(kk, "lsdk")) {
        in[i].sect = (int)r4(&q);
        if (len >= 12) {
          const uint8_t *bk;
          take(&q, 4);
          bk = take(&q, 4);
          if (bk) for (k = 0; k < BM_COUNT; k++) if (key_is(bk, blend_info[k].key)) l->mode = k;
        }
      }
      else if (key_is(kk, "TySh")) lose(d, "文字レイヤーの編集情報 (画像として読み込みました)");
      else if (key_is(kk, "lfx2") || key_is(kk, "lrFX") || key_is(kk, "lmfx")) {
        if (len > 100 || key_is(kk, "lmfx")) lose(d, "レイヤー効果");
      }
      else if (key_is(kk, "SoLd") || key_is(kk, "PlLd") || key_is(kk, "SoLE")) lose(d, "スマートオブジェクト (画像として読み込みました)");
      else if (key_is(kk, "vmsk") || key_is(kk, "vsms")) {
        int off;
        r4(&q);
        off = (int)r4(&q);
        path_drop(&in[i].path);
        in[i].path = psd_path(q, d->w, d->h, &in[i].nz);
        if (off & 4) path_drop(&in[i].path);
        if (off & 1) lose(d, "ベクトルマスクの反転");
      }
      else if (key_is(kk, "SoCo") && psd_color(q, &in[i].color)) in[i].fill = 1;
      else if (key_is(kk, "vstk")) in[i].stroke = q;
      else if (strstr("GdFl PtFl vibA blwh phfl mixr grdm selc clrL", ((char[5]) {
      (char)kk[0], (char)kk[1], (char)kk[2], (char)kk[3], 0
      }))) {
        if (!l->px.w) in[i].skip = 1;
        lose(d, kk[2] == 'F' ? "塗りつぶしレイヤー" : "一部の調整レイヤー");
      }
      else adj_read(d, l, kk, q);
    }
  }
  for (i = 0; i < n; i++) {
    Layer *l = &ls[i];
    uint8_t *pl[4] = { 0 }, *al = NULL, *xl[4] = { 0 }, *ax = NULL;
    size_t px = (size_t)l->px.w * (size_t)l->px.h, j;
    int two = d->deep == 1;
    for (k = 0; k < in[i].nc; k++) {
      Chan *c = &in[i].c[k];
      Rd q = sub(r, c->len);
      int cm;
      uint8_t *o;
      if (q.bad) {
        r->bad = 1;
        break;
      }
      if (c->len < 2) continue;
      cm = (int)r2(&q);
      if (c->id == -2) {
        if (!l->has_mask) continue;
        img_free(&l->mask);
        l->mask = img_new(in[i].mx, in[i].my, in[i].mw, in[i].mh, 1, in[i].mdef);
        if (!planes(&q, cm, in[i].mw, in[i].mh, 1, depth, big, l->mask.d, NULL)) lose(d, "壊れたマスク");
        continue;
      }
      if (!px || c->id > 3 || c->id < -1 || (c->id >= 0 && pl[c->id]) || (c->id == -1 && al)) continue;
      o = xalloc(px * (two ? 2 : 1));
      if (!planes(&q, cm, l->px.w, l->px.h, 1, depth, big, o, two ? o + px : NULL)) lose(d, "壊れたレイヤーの画素");
      if (c->id < 0) {
        al = o;
        ax = two ? o + px : NULL;
      }
      else {
        pl[c->id] = o;
        xl[c->id] = two ? o + px : NULL;
      }
    }
    if (l->has_mask && !l->mask.d) l->mask = img_new(0, 0, 0, 0, 1, in[i].mdef);
    l->px.d = xalloc(px * 4);
    if (l->kind == L_PIXEL && px) {
      if (d->deep) {
        l->px.deep = d->deep;
        l->px.ex = xalloc(px * 4);
      }
      join(&l->px, px, mode, pl, xl, pal);
      for (j = 0; j < px; j++) {
        l->px.d[j * 4 + 3] = al ? al[j] : 255;
        if (two) l->px.ex[j * 4 + 3] = ax ? ax[j] : 255;
      }
    }
    for (k = 0; k < 4; k++) free(pl[k]);
    free(al);
    if (l->kind == L_PIXEL && in[i].fill) {                  /* a filled shape, or a color all over */
      const uint8_t *q;
      l->kind = L_SHAPE;
      l->sh.on = 1;
      l->sh.fill = in[i].color;
      l->sh.nonzero = in[i].nz;
      l->path = in[i].path ? in[i].path : path_shape(SH_RECT, 0, 0, (float)d->w, (float)d->h, 0, 0, 0);
      in[i].path = NULL;
      if (in[i].stroke.n && (q = seek(in[i].stroke, "fillEnabledbool", 1)) && !*q) l->sh.on = 0;
      if (in[i].stroke.n && (q = seek(in[i].stroke, "strokeEnabledbool", 1)) && *q && (q = seek(in[i].stroke, "strokeStyleLineWidthUntF#Pxl", 8))) {
        l->sh.width = (float)CLAMP(f64(q), 0, 2000);
        if (!psd_color(in[i].stroke, &l->sh.line)) l->sh.line = 0;
      }
      img_free(&l->px);
      l->px.ch = 4;
      shape_draw(d, l);
      if (l->px.w && !l->px.d) l->px.w = l->px.h = 0;
    } else if (in[i].path && !in[i].sect) {
      Img m = path_mask(in[i].path, (Rect) {
        0, 0, d->w, d->h
      }, 0, in[i].nz);
      if (l->has_mask && l->mask_on) {
        int x, y;
        for (y = 0; y < m.h; y++) for (x = 0; x < m.w; x++) {
            uint8_t *o = PX(&m, m.x + x, m.y + y);
            *o = (uint8_t)((*o * img_at(&l->mask, m.x + x, m.y + y) + 127) / 255);
          }
      }
      img_free(&l->mask);
      l->mask = m;
      l->has_mask = l->mask_on = 1;
      snprintf(d->note, sizeof d->note, "ベクトルマスクをレイヤーマスクに変えました");
    }
    path_drop(&in[i].path);
    if (in[i].sect == 3) dep++;
    else if (in[i].sect && dep) {
      dep--;
      l->kind = L_GROUP;
      l->open = in[i].sect == 1;
    }
    if (l->kind != L_PIXEL && l->kind != L_SHAPE) {
      img_px_free(&l->px);
      l->px = img_new(0, 0, 0, 0, 4, 0);
    }
    if (in[i].sect == 3 || in[i].skip || (in[i].sect && l->kind != L_GROUP)) {
      layer_clear(l);
      continue;
    }
    l->depth = dep;
    if (l->mode == BM_PASS && l->kind != L_GROUP) l->mode = BM_NORMAL;
    d->l = xrealloc(d->l, sizeof(Layer) * (size_t)(d->n + 1));
    d->l[d->n++] = *l;
  }
  for (i = d->n - 1, k = 0; i >= 0; i--) {
    d->l[i].depth = MIN(d->l[i].depth, k);
    k = d->l[i].depth + (d->l[i].kind == L_GROUP);
  }
  free(ls);
  free(in);
}
static Doc *psd_read(Rd *r, char *err, size_t cap) {
  int ver, nc, h, w, depth, mode, big, cm, i;
  Icc *icc = NULL;
  Rd prof = { NULL, 0, 0, 0 };
  Rd pal, rs, lm;
  Doc *d;
  size_t len;
  const uint8_t *lut = NULL;
  take(r, 4);
  ver = (int)r2(r);
  take(r, 6);
  nc = (int)r2(r);
  h = (int)r4(r);
  w = (int)r4(r);
  depth = (int)r2(r);
  mode = (int)r2(r);
  big = ver == 2;
  if (r->bad || w < 1 || h < 1 || w > PH_MAX || h > PH_MAX || (double)w * h > PH_MAXPIX || nc < 1 || nc > 56 || (depth != 1 && depth != 8 && depth != 16 && depth != 32)) {
    snprintf(err, cap, "この PSD の大きさ・形式には対応していません。");
    return NULL;
  }
  d = doc_blank(w, h);
  pal = sub(r, r4(r));
  if (mode == 2 && pal.n >= 768) lut = pal.p;
  rs = sub(r, r4(r));
  while (!rs.bad && rs.n - rs.i >= 12) {
    int id, n;
    const uint8_t *s = take(&rs, 4);
    Rd q;
    if (!key_is(s, "8BIM")) break;
    id = (int)r2(&rs);
    n = (int)r1(&rs);
    take(&rs, (size_t)(n + !(n & 1)));
    len = r4(&rs);
    q = sub(&rs, len);
    if ((len & 1) && rs.i < rs.n) take(&rs, 1);
    if (id == 1025 && !q.bad) {
      path_drop(&d->work);
      d->work = psd_path(q, w, h, NULL);
    }
    else if (id >= 2000 && id < 2998 && !q.bad) {
      if (!d->work) d->work = psd_path(q, w, h, NULL);
      else lose(d, "2 つ目からの保存済みパス");
    }
    else if (id == 1039 && !q.bad) prof = q;
    if (id == 1005 && !q.bad) {
      double v = r4(&q) / 65536.;
      if (v >= 1 && v < 10000) d->res = v;
    }
  }
  d->deep = mode == 4 ? 2 : depth > 8 && (mode == 3 || mode == 1) ? 1 : 0;
  if (mode == 4) {
    d->ink = ink_from(prof.p, prof.n);
    snprintf(d->note, sizeof d->note, "CMYK として開きました (%s)", d->ink->name);
  }
  else if (prof.p) icc = icc_read(prof.p, prof.n);
  doc_use(d);
  lm = sub(r, rlen(r, big));
  if (!lm.bad && lm.n) {
    Rd li;
    len = rlen(&lm, big);
    li = sub(&lm, len);
    if (!li.bad && li.n > 2) psd_layers(d, &li, mode, depth, big, lut);
    if (!d->n && !lm.bad) {
      take(&lm, r4(&lm));
      while (!lm.bad && lm.n - lm.i >= 12) {
        const uint8_t *s = take(&lm, 4), *k = take(&lm, 4);
        Rd q;
        int l16;
        if (!key_is(s, "8BIM") && !key_is(s, "8B64")) break;
        l16 = key_is(k, "Lr16") || key_is(k, "Lr32");
        len = big && (l16 || key_is(k, "LMsk") || key_is(k, "Mt16") || key_is(k, "Mtrn") || key_is(k, "Mt32") || key_is(k, "Alph") || key_is(k, "FMsk") || key_is(k, "lnk2") || key_is(k, "FEid") || key_is(k, "FXid") || key_is(k, "PxSD") || key_is(k, "Layr")) ? rlen(&lm, 1) : r4(&lm);
        q = sub(&lm, len);
        take(&lm, MIN((4 - len % 4) % 4, lm.n - lm.i));
        if (l16 && !q.bad) psd_layers(d, &q, mode, depth, big, lut);
      }
    }
  }
  for (i = d->n - 1; i >= 0; i--) if (d->l[i].vis || d->l[i].kind == L_PIXEL) break;
  if (!d->n || (i < 0 && d->n)) {                                /* no layers: the merged picture */
    size_t px = (size_t)w * (size_t)h, j;
    int n = MIN(nc, mode == 4 ? 4 : mode == 3 || mode == 9 ? 3 : 1);
    int two = d->deep == 1;
    uint8_t *t = xalloc(px * (size_t)n * (two ? 2 : 1)), *lo = two ? t + px * (size_t)n : NULL, *pl[4] = { 0 }, *xl[4] = { 0 };
    Layer *l;
    cm = (int)r2(r);
    if ((cm != 1 && !planes(r, cm, w, h, n, depth, big, t, lo)) || cm > 1) {
      free(t);
      doc_free(d);
      icc_free(icc);
      snprintf(err, cap, "PSD の画像データを読めません。");
      return NULL;
    }
    if (cm == 1) {
      size_t rows = (size_t)h * (size_t)nc, bpl = depth == 1 ? (size_t)(w + 7) / 8 : (size_t)w * (size_t)(depth / 8);
      Rd tb = sub(r, rows * (big ? 4 : 2));
      uint8_t *row = xalloc(bpl);
      int x;
      for (j = 0; j < (size_t)h * (size_t)n && !tb.bad; j++) {
        size_t ln = big ? r4(&tb) : r2(&tb);
        const uint8_t *q = take(r, ln);
        if (!q) break;
        unpack(q, ln, row, bpl);
        if (depth == 1) for (x = 0; x < w; x++) t[j * (size_t)w + (size_t)x] = row[x / 8] >> (7 - x % 8) & 1 ? 0 : 255;
        else if (two) to16(row, t + j * (size_t)w, lo + j * (size_t)w, (size_t)w, depth);
        else to8(row, t + j * (size_t)w, (size_t)w, depth);
      }
      free(row);
    }
    for (i = 0; i < n; i++) {
      pl[i] = t + (size_t)i * px;
      if (two) xl[i] = lo + (size_t)i * px;
    }
    d->cur = d->n - 1;
    l = layer_add(d, L_PIXEL, "背景");
    l->px = img_new(0, 0, w, h, 4, 0);
    if (d->deep) {
      l->px.deep = d->deep;
      l->px.ex = xalloc(px * 4);
    }
    join(&l->px, px, mode, pl, xl, lut);
    for (j = 0; j < px; j++) {
      l->px.d[j * 4 + 3] = 255;
      if (two) l->px.ex[j * 4 + 3] = 255;
    }
    free(t);
  }
  if (icc && icc->n == (mode == 3 || mode == 2 ? 3 : mode == 1 ? 1 : 9)) {
    for (i = 0; i < d->n; i++) {
      Layer *l = &d->l[i];
      if (l->kind == L_PIXEL) icc_img(icc, &l->px);
      else if (l->kind == L_SHAPE) {
        uint32_t *c[2] = { &l->sh.fill, &l->sh.line };
        int k;
        for (k = 0; k < 2; k++) {
          uint8_t t[4];
          tint(t, *c[k]);
          icc_px(icc, t, 1);
          *c[k] = (uint32_t)t[0] << 16 | (uint32_t)t[1] << 8 | t[2];
        }
        shape_draw(d, l);
      }
    }
    icc_note(d, icc);
  }
  icc_free(icc);
  d->cur = d->n - 1;
  if (depth > 8 && d->deep != 1) lose(d, "16 / 32 ビットの階調 (8 ビットに変換しました)");
  else if (depth == 32) lose(d, "32 ビットの階調 (16 ビットに変換しました)");
  if (mode == 9) lose(d, "Lab カラー (RGB に変換しました)");
  return d;
}
static size_t pack(const uint8_t *s, size_t n, uint8_t *o) {       /* o holds n + n / 128 + 1 */
  size_t i = 0, k = 0;
  while (i < n) {
    size_t r = 1;
    while (i + r < n && r < 128 && s[i + r] == s[i]) r++;
    if (r > 2) {
      o[k++] = (uint8_t)(257 - r);
      o[k++] = s[i];
      i += r;
    }
    else {
      size_t a = i;
      while (i < n && i - a < 128 && !(i + 2 < n && s[i] == s[i + 1] && s[i] == s[i + 2])) i++;
      o[k++] = (uint8_t)(i - a - 1);
      memcpy(o + k, s + a, i - a);
      k += i - a;
    }
  }
  return k;
}
/* The channels of a PSD are packed side by side by all threads: rows of runs, or with 16 bits differences and deflate. */
typedef struct {
  const uint8_t *hi, *lo;
  int w, h, step, wide, flat;
  size_t at;
  Buf z;
} ChanJob;
static void chan_band(void *v, int a, int b) {
  for (; a < b; a++) {
    ChanJob *c = (ChanJob *)v + a;
    int x, y, w = c->w;
    if (!c->hi) {
      w2(&c->z, 0);
      continue;
    }
    if (c->wide && !c->flat) {
      size_t row = (size_t)w * 2, n = row * (size_t)c->h;
      uint8_t *t = xrealloc(NULL, n);
      for (y = 0; y < c->h; y++) {
        uint8_t *o = t + (size_t)y * row;
        int was = 0;
        for (x = 0; x < w; x++) {
          size_t i = ((size_t)y * (size_t)w + (size_t)x) * (size_t)c->step;
          int k = c->hi[i] << 8 | (c->lo ? c->lo[i] : c->hi[i]), e = k - was;
          was = k;
          o[x * 2] = (uint8_t)(e >> 8);
          o[x * 2 + 1] = (uint8_t)e;
        }
      }
      w2(&c->z, 3);
      deflate_all(&c->z, t, n);
      free(t);
      continue;
    }
    { int k, bw = w * (c->wide ? 2 : 1);
      uint8_t *row = xalloc((size_t)bw + 1), *o = xalloc((size_t)bw * 2 + 8);
      size_t at;
      if (!c->flat) w2(&c->z, 1);
      at = c->z.n;
      for (y = 0; y < c->h; y++) w2(&c->z, 0);
      for (y = 0; y < c->h; y++) {
        for (x = 0; x < w; x++) {
          size_t i = ((size_t)y * (size_t)w + (size_t)x) * (size_t)c->step;
          if (c->wide) {
            row[x * 2] = c->hi[i];
            row[x * 2 + 1] = c->lo ? c->lo[i] : c->hi[i];
          }
          else row[x] = c->hi[i];
        }
        k = (int)pack(row, (size_t)bw, o);
        c->z.p[at + (size_t)y * 2] = (char)(k >> 8);
        c->z.p[at + (size_t)y * 2 + 1] = (char)k;
        buf_add(&c->z, o, (size_t)k);
      }
      free(row);
      free(o);
    }
  }
}
static void block(Buf *b, const char *key, Buf *q) {
  while (q->n & 3) w1(q, 0);
  buf_add(b, "8BIM", 4);
  buf_add(b, key, 4);
  w4(b, (uint32_t)q->n);
  if (q->n) buf_add(b, q->p, q->n);
  free(q->p);
  memset(q, 0, sizeof *q);
}
static int psd_adj(Buf *b, const Adj *a) {
  Buf q = { 0 };
  int k, j;
  const float *p = a->p;
  const char *key;
#define I(v) ((int)lroundf(v))
  switch (a->op) {
  case OP_LEVELS:
    key = "levl";
    w2(&q, 2);
    for (k = 0; k < 29; k++) {
      static const float def[5] = { 0, 1, 255, 0, 255 };
      const float *s = k < 4 ? p + k * 5 : def;
      w2(&q, I(s[0]));
      w2(&q, I(s[2]));
      w2(&q, I(s[3]));
      w2(&q, I(s[4]));
      w2(&q, I(s[1] * 100));
    }
    break;
  case OP_CURVES:
    key = "curv";
    w1(&q, 0);
    w2(&q, 1);
    w4(&q, 15);
    for (k = 0; k < 4; k++) {
      w2(&q, a->cv[k].n);
      for (j = 0; j < a->cv[k].n; j++) {
        w2(&q, a->cv[k].y[j]);
        w2(&q, a->cv[k].x[j]);
      }
    }
    buf_add(&q, "Crv ", 4);
    w2(&q, 4);
    w4(&q, 4);
    for (k = 0; k < 4; k++) {
      w2(&q, k);
      w2(&q, a->cv[k].n);
      for (j = 0; j < a->cv[k].n; j++) {
        w2(&q, a->cv[k].y[j]);
        w2(&q, a->cv[k].x[j]);
      }
    }
    break;
  case OP_HUESAT:
    key = "hue2";
    {
      static const int rg[6][4] = { {315, 345, 15, 45}, {15, 45, 75, 105}, {75, 105, 135, 165}, {135, 165, 195, 225}, {195, 225, 255, 285}, {255, 285, 315, 345} };
      int c = p[3] != 0;
      w2(&q, 2);
      w1(&q, c);
      w1(&q, 0);
      w2(&q, c ? I(p[0]) : 0);
      w2(&q, c ? CLAMP(I(25 + p[1] * .75f), 0, 100) : 25);
      w2(&q, c ? I(p[2]) : 0);
      for (k = 0; k < 3; k++) w2(&q, c ? 0 : I(p[k]));
      for (k = 0; k < 6; k++) {
        for (j = 0; j < 4; j++) w2(&q, rg[k][j]);
        w2(&q, 0);
        w2(&q, 0);
        w2(&q, 0);
      }
    }
    break;
  case OP_BALANCE:
    key = "blnc";
    for (k = 0; k < 9; k++) w2(&q, I(p[k]));
    w1(&q, p[9] != 0);
    w1(&q, 0);
    break;
  case OP_BRIGHT:
    key = "brit";
    w2(&q, I(p[0]));
    w2(&q, I(p[1]));
    w2(&q, 127);
    w1(&q, 0);
    w1(&q, 0);
    break;
  case OP_INVERT:
    key = "nvrt";
    break;
  case OP_POSTERIZE:
    key = "post";
    w2(&q, I(p[0]));
    w2(&q, 0);
    break;
  case OP_THRESHOLD:
    key = "thrs";
    w2(&q, I(p[0]));
    w2(&q, 0);
    break;
  case OP_EXPOSURE:
    key = "expA";
    w2(&q, 1);
    wf(&q, p[0]);
    wf(&q, p[1]);
    wf(&q, p[2]);
    break;
  default:
    return 0;
  }
#undef I
  if (b) block(b, key, &q);
  else free(q.p);
  return 1;
}
const char *save_loses(const Doc *d, const char *ext) {
  static char t[600];
  int i, f = 0, x = 0, a = 0;
  if (!ext_is(ext, "psd")) return "";
  for (i = 0; i < d->n; i++) {
    x |= d->l[i].kind == L_TEXT;
    f |= layer_fx(&d->l[i]);
    a |= d->l[i].kind == L_ADJ && !psd_adj(NULL, &d->l[i].adj);
  }
  snprintf(t, sizeof t, "%s%s%s%s%s", x ? "文字の編集情報 (画像になります)" : "", x && f ? "、" : "", f ? "レイヤー効果の編集情報 (画像になります)" : "", (x || f) && a ? "、" : "", a ? "PSD にない調整レイヤー (外れます)" : "");
  for (i = f = x = 0; i < d->n; i++) {
    x |= d->l[i].kind == L_SMART;
    f |= d->l[i].kind == L_SHAPE && !layer_fx(&d->l[i]) && !psd_vector(d, &d->l[i]);
  }
  if (x) snprintf(t + strlen(t), sizeof t - strlen(t), "%s%s", *t ? "、" : "", "スマートオブジェクトの中身 (画像になります)");
  if (f) snprintf(t + strlen(t), sizeof t - strlen(t), "%s%s", *t ? "、" : "", "シェイプの線 (画像になります)");
  return t;
}
typedef struct {
  const Layer *l;
  Layer tmp;
  Img px;
  int kind, own;
} Out;                /* kind: 0 layer, 1 group, 2 the mark below its members */
static void psd_write(Doc *d, Buf *b) {
  Buf rec = { 0 }, q = { 0 };
  int n = 0, i, k, nj = 0, two = d->deep == 1, ink = d->deep == 2, nc = ink ? 4 : 3, prof;
  size_t total = 0;
  ChanJob *jobs;
  size_t at;
  Out *o = xalloc(sizeof *o * (size_t)(d->n * 2 + 1));
  uint8_t *m, *mx = NULL;
  size_t px = (size_t)d->w * (size_t)d->h, j;
  for (i = 0; i < d->n; i++) {
    for (k = i; k < d->n; k++) if (d->l[k].kind == L_GROUP && layer_first(d, k) == i) o[n++].kind = 2;    /* groups that begin here */
    if (d->l[i].kind == L_ADJ && !psd_adj(NULL, &d->l[i].adj)) continue;
    o[n].kind = d->l[i].kind == L_GROUP;
    o[n].l = &d->l[i];
    if (layer_fx(&d->l[i]) && d->l[i].px.w) {
      Doc s;
      Layer *c = &o[n].tmp;
      memset(&s, 0, sizeof s);
      *c = d->l[i];
      hold(c);
      c->px = img_dup(&d->l[i].px);
      if (c->has_mask) c->mask = img_dup(&d->l[i].mask);
      c->cache = NULL;
      s.w = d->w;
      s.h = d->h;
      s.n = 1;
      s.l = c;
      s.ids = d->ids + 1;
      layer_raster(&s, c);
      o[n].l = c;
      o[n].own = 1;
    }
    n++;
  }
  jobs = xalloc(sizeof *jobs * (size_t)(n + 1) * 6);
  doc_use(d);
  for (i = 0; i < n; i++) {
    const Layer *l = o[i].l;
    Img t;
    if (!o[i].kind && HAS_PX(l) && l->px.w && ink && l->px.deep != 2) {
      t = img_dup(&l->px);
      img_deep(&t, 2);
      o[i].px = t;
    }
    else if (l) o[i].px = l->px;
  }
  for (i = 0; i < n; i++) {
    const Layer *l = o[i].l;
    const Img *P = &o[i].px;
    int p = o[i].kind == 0 && l->kind != L_ADJ && l->px.w, x = p ? l->px.x : 0, y = p ? l->px.y : 0, w = p ? l->px.w : 0, h = p ? l->px.h : 0, mk = o[i].kind != 2 && l->has_mask;
    char nm[96];
    const char *name = o[i].kind == 2 ? "</Layer group>" : l->name;
    w4(&rec, (uint32_t)y);
    w4(&rec, (uint32_t)x);
    w4(&rec, (uint32_t)(y + h));
    w4(&rec, (uint32_t)(x + w));
    w2(&rec, nc + 1 + mk);
    for (k = -1; k < nc + mk; k++) {
      ChanJob *c = &jobs[nj++];
      memset(c, 0, sizeof *c);
      w2(&rec, k == nc ? -2 : k);
      c->at = rec.n;
      w4(&rec, 2);
      if (k < nc && !p) continue;
      c->wide = two;
      if (k == nc) {
        c->hi = l->mask.d;
        c->w = l->mask.w;
        c->h = l->mask.h;
        c->step = 1;
      }
      else {
        c->w = w;
        c->h = h;
        c->step = 4;
        if (ink && k >= 0) c->hi = P->ex + k;
        else {
          c->hi = P->d + (k < 0 ? 3 : k);
          if (two && P->deep == 1) c->lo = P->ex + (k < 0 ? 3 : k);
        }
      }
    }
    buf_add(&rec, "8BIM", 4);
    buf_add(&rec, o[i].kind == 2 ? "norm" : blend_info[l->mode].key, 4);
    w1(&rec, o[i].kind == 2 ? 255 : (int)(l->op * 255 + .5f));
    w1(&rec, o[i].kind == 2 ? 0 : l->clip);
    w1(&rec, o[i].kind == 2 ? 8 : (l->lock ? 1 : 0) | (l->vis ? 0 : 2) | 8 | (p || o[i].kind ? 0 : 16));
    w1(&rec, 0);
    at = rec.n;
    w4(&rec, 0);
    if (mk) {
      w4(&rec, 20);
      w4(&rec, (uint32_t)l->mask.y);
      w4(&rec, (uint32_t)l->mask.x);
      w4(&rec, (uint32_t)(l->mask.y + l->mask.h));
      w4(&rec, (uint32_t)(l->mask.x + l->mask.w));
      w1(&rec, l->mask.def);
      w1(&rec, l->mask_on ? 0 : 2);
      w2(&rec, 0);
    }
    else w4(&rec, 0);
    w4(&rec, 0);
    {
      const char *s = name;
      int c, z = 0;
      while ((c = u8_get(&s)) && z < 60) nm[z++] = c < 128 ? (char)c : '_';
      w1(&rec, z);
      buf_add(&rec, nm, (size_t)z);
      while ((z + 1) % 4) {
        w1(&rec, 0);
        z++;
      }
    }
    {
      const char *s = name;
      int c;
      uint32_t cnt = 0;
      w4(&q, 0);
      while ((c = u8_get(&s))) {
        if (c > 0xFFFF) {
          c -= 0x10000;
          w2(&q, 0xD800 + (c >> 10));
          w2(&q, 0xDC00 + (c & 0x3FF));
          cnt += 2;
        }
        else {
          w2(&q, c);
          cnt++;
        }
      }
      wput4(&q, 0, cnt);
      block(&rec, "luni", &q);
    }
    if (o[i].kind) {
      w4(&q, o[i].kind == 2 ? 3 : l->open ? 1 : 2);
      if (o[i].kind == 1) {
        buf_add(&q, "8BIM", 4);
        buf_add(&q, blend_info[l->mode].key, 4);
      }
      block(&rec, "lsct", &q);
    }
    else if (l->kind == L_ADJ) psd_adj(&rec, &l->adj);
    else if (psd_vector(d, l)) {
      static const char *const ck[3] = { "Rd  ", "Grn ", "Bl  " };
      w4(&q, 16);
      w4(&q, 1);
      w2(&q, 0);
      w4(&q, 0);
      buf_str(&q, "null");
      w4(&q, 1);
      w4(&q, 0);
      buf_str(&q, "Clr Objc");
      w4(&q, 1);
      w2(&q, 0);
      w4(&q, 0);
      buf_str(&q, "RGBC");
      w4(&q, 3);
      for (k = 0; k < 3; k++) {
        union {
          double d;
          uint64_t u;
        } v;
        v.d = l->sh.fill >> (16 - 8 * k) & 255;
        w4(&q, 0);
        buf_str(&q, ck[k]);
        buf_str(&q, "doub");
        w4(&q, (uint32_t)(v.u >> 32));
        w4(&q, (uint32_t)v.u);
      }
      block(&rec, "SoCo", &q);
      w4(&q, 3);
      w4(&q, 0);
      psd_path_put(&q, l->path, d->w, d->h);
      block(&rec, "vmsk", &q);
    }
    wput4(&rec, at, (uint32_t)(rec.n - at - 4));
  }
  par(nj, 1, chan_band, jobs);
  for (i = 0; i < nj; i++) {
    wput4(&rec, jobs[i].at, (uint32_t)jobs[i].z.n);
    total += jobs[i].z.n;
  }
  for (i = 0; i < n; i++) {
    if (o[i].l && o[i].px.d && o[i].px.d != o[i].l->px.d) img_px_free(&o[i].px);
    if (o[i].own) layer_clear(&o[i].tmp);
  }
  buf_add(b, "8BPS", 4);
  w2(b, 1);
  w4(b, 0);
  w2(b, 0);
  w2(b, nc + 1);
  w4(b, (uint32_t)d->h);
  w4(b, (uint32_t)d->w);
  w2(b, two ? 16 : 8);
  w2(b, ink ? 4 : 3);
  w4(b, 0);
  prof = (int)b->n;
  { uint32_t rs = (uint32_t)(d->res * 65536 + .5);
    if (d->work) psd_path_put(&q, d->work, d->w, d->h);
    w4(b, 0);
    buf_add(b, "8BIM", 4);
    w2(b, 1005);
    w2(b, 0);
    w4(b, 16);
    w4(b, rs);
    w2(b, 1);
    w2(b, 1);
    w4(b, rs);
    w2(b, 1);
    w2(b, 1);
    if (q.n) {
      buf_add(b, "8BIM", 4);
      w2(b, 1025);
      w2(b, 0);
      w4(b, (uint32_t)q.n);
      buf_add(b, q.p, q.n);
      free(q.p);
      q.p = NULL;
      q.n = q.cap = 0;
    }
    if (ink) buf_add(&q, d->ink->icc, d->ink->nicc);
    else icc_rgb(&q, PF_SRGB);
    buf_str(b, "8BIM");
    w2(b, 1039);
    w2(b, 0);
    w4(b, (uint32_t)q.n);
    buf_add(b, q.p, q.n);
    if (q.n & 1) w1(b, 0);
    free(q.p);
    wput4(b, (size_t)prof, (uint32_t)(b->n - (size_t)prof - 4));
  }
  { size_t li = 2 + rec.n + total, pad = (4 - li % 4) % 4;
    buf_room(b, li + 64);
    if (two) {
      w4(b, (uint32_t)(4 + 4 + 12 + li + pad));
      w4(b, 0);
      w4(b, 0);
      buf_str(b, "8BIMLr16");
    }
    else w4(b, (uint32_t)(4 + li + pad + 4));
    w4(b, (uint32_t)(li + (two ? 0 : pad)));
    w2(b, -n);
    buf_add(b, rec.p, rec.n);
    free(rec.p);
    for (i = 0; i < nj; i++) {
      buf_add(b, jobs[i].z.p, jobs[i].z.n);
      free(jobs[i].z.p);
    }
    while (pad--) w1(b, 0);
    if (!two) w4(b, 0);
  }
  m = xrealloc(NULL, px * 4);
  if (d->deep) mx = xrealloc(NULL, px * 4);
  paint_range(d, 0, d->n, 0, (Rect) {
    0, 0, d->w, d->h
  }, m, mx, (size_t)d->w * 4);
  for (j = 0; j < px; j++) {
    uint8_t *p = m + j * 4, *e = mx + (mx ? j * 4 : 0);
    int a = p[3];
    if (a == 255) continue;
    if (ink) for (k = 0; k < 4; k++) e[k] = (uint8_t)((e[k] * a + 255 * (255 - a) + 127) / 255);
    else if (two) {
      uint32_t A = (uint32_t)(a << 8 | e[3]);
      for (k = 0; k < 3; k++) {
        uint32_t v = (uint32_t)(p[k] << 8 | e[k]);
        v = (uint32_t)(((uint64_t)v * A + 65535ull * (65535 - A) + 32767) / 65535);
        p[k] = (uint8_t)(v >> 8);
        e[k] = (uint8_t)v;
      }
    }
    else for (k = 0; k < 3; k++) p[k] = (uint8_t)((p[k] * a + 255 * (255 - a) + 127) / 255);
  }
  memset(jobs, 0, sizeof *jobs * 6);
  for (k = 0; k <= nc; k++) {
    ChanJob *c = &jobs[k];
    c->w = d->w;
    c->h = d->h;
    c->step = 4;
    c->flat = 1;
    c->wide = two;
    c->hi = k == nc ? m + 3 : ink ? mx + k : m + k;
    c->lo = two ? mx + (k == nc ? 3 : k) : NULL;
  }
  par(nc + 1, 1, chan_band, jobs);
  free(m);
  free(mx);
  for (total = 0, k = 0; k <= nc; k++) total += jobs[k].z.n;
  buf_room(b, total + 8);
  w2(b, 1);
  for (k = 0; k <= nc; k++) buf_add(b, jobs[k].z.p, (size_t)d->h * 2);
  for (k = 0; k <= nc; k++) {
    buf_add(b, jobs[k].z.p + (size_t)d->h * 2, jobs[k].z.n - (size_t)d->h * 2);
    free(jobs[k].z.p);
  }
  free(jobs);
  free(o);
}

/* ── opening and saving ────────────────────────────────────────────── */
static int exif_turn(const uint8_t *b, size_t n) {                /* the orientation tag, 1..8 */
  size_t i = 2;
  while (i + 4 < n && b[i] == 0xFF && b[i + 1] != 0xDA) {
    size_t len = (size_t)b[i + 2] << 8 | b[i + 3];
    const uint8_t *t = b + i + 10;
    if (i + 2 + len > n) break;
    if (b[i + 1] == 0xE1 && len > 22 && !memcmp(b + i + 4, "Exif\0", 6)) {
      int le = t[0] == 'I';
      size_t lim = len - 8, o, k, c;
#define G2(a) (le ? (size_t)t[(a) + 1] << 8 | t[a] : (size_t)t[a] << 8 | t[(a) + 1])
      o = le ? G2(4) | G2(6) << 16 : G2(4) << 16 | G2(6);
      if (o + 2 > lim) return 1;
      c = G2(o);
      for (k = 0; k < c && o + 14 + k * 12 <= lim; k++) if (G2(o + 2 + k * 12) == 0x112) {
          size_t v = G2(o + 10 + k * 12);
          return v >= 1 && v <= 8 ? (int)v : 1;
        }
      return 1;
#undef G2
    }
    i += 2 + len;
  }
  return 1;
}
/* ── raw files of cameras: DNG, CR2, NEF, ARW, PEF ─────────────────── */
typedef struct {
  const uint8_t *p, *end;
  uint64_t acc;
  int n, jpg;
} Br;       /* the highest bit first; jpg: a zero follows every 0xFF */
static inline uint32_t br_peek(Br *b, int n) {
  while (b->n < n) {
    int c = 0;
    if (b->p < b->end) {
      c = *b->p++;
      if (b->jpg && c == 255) {
        if (b->p < b->end && *b->p == 0) b->p++;
        else {
          b->p = b->end;
          c = 0;
        }
      }
    }
    b->acc = b->acc << 8 | (uint64_t)c;
    b->n += 8;
  }
  return (uint32_t)(b->acc >> (b->n - n)) & (uint32_t)((1ull << n) - 1);
}
static inline uint32_t br_get(Br *b, int n) {
  uint32_t v;
  if (!n) return 0;
  v = br_peek(b, n);
  b->n -= n;
  return v;
}
typedef struct {
  uint16_t t[65536];
} Huf;                       /* the next 16 bits -> length << 8 | value */
static void huf_make(Huf *h, const uint8_t *cnt, const uint8_t *val) {
  int l, i, k = 0;
  size_t at = 0;
  memset(h, 0, sizeof *h);
  for (l = 1; l <= 16; l++) for (i = 0; i < cnt[l - 1]; i++, k++) {
      size_t n = (size_t)1 << (16 - l), j;
      for (j = 0; j < n && at < 65536; j++) h->t[at++] = (uint16_t)(l << 8 | val[k]);
    }
}
static inline int huf_get(Br *b, const Huf *h) {
  int e = h->t[br_peek(b, 16)];
  b->n -= e >> 8 ? e >> 8 : 16;
  return e & 255;
}
static inline int br_diff(Br *b, int len) {
  int v;
  if (!len) return 0;
  if (len >= 16) return -32768;
  v = (int)br_get(b, len);
  return v >> (len - 1) ? v : v - (1 << len) + 1;
}
/* Lossless JPEG (process 14).  All samples in the order they come; dims: samples in a row, rows. */
static uint16_t *ljpeg(const uint8_t *p, size_t n, int *wide_, int *high) {
  Huf *h[4] = { 0 };
  size_t i = 2;
  int bitsn = 0, w = 0, hh = 0, nc = 0, tab[4] = { 0 }, id[4] = { 0 }, psv = 1, pt = 0, x, y, c, rst = 0;
  uint16_t *o = NULL;
  if (n < 8 || p[0] != 255 || p[1] != 0xD8) return NULL;
  while (i + 4 <= n) {
    int m = p[i + 1];
    size_t len = (size_t)g2(p + i + 2);
    const uint8_t *q = p + i + 4, *e = p + i + 2 + len;
    if (p[i] != 255 || len < 2 || e > p + n) break;
    if (m == 0xC4) while (q + 17 <= e) {
        int t = q[0] & 3, k, s = 0;
        for (k = 0; k < 16; k++) s += q[1 + k];
        if (q + 17 + s > e || s > 256) break;
        if (!h[t]) h[t] = xalloc(sizeof(Huf));
        huf_make(h[t], q + 1, q + 17);
        q += 17 + s;
      }
    else if (m == 0xC3 && len >= 8) {
      bitsn = q[0];  /* thinned out colors: the small raws of Canon */
      hh = g2(q + 1);
      w = g2(q + 3);
      nc = q[5];
      if (nc < 1 || nc > 4 || len < 8 + (size_t)nc * 3 || bitsn < 2 || bitsn > 16) goto out;
      for (c = 0; c < nc; c++) {
        id[c] = q[6 + c * 3];
        if (q[7 + c * 3] != 0x11) goto out;
      }
    }
    else if (m == 0xDD && len >= 4) rst = g2(q);
    else if (m == 0xC0 || m == 0xC1 || m == 0xC2) goto out;
    else if (m == 0xDA) {
      int ns = q[0];
      if (len < 6 + (size_t)ns * 2 || !nc) goto out;
      for (c = 0; c < ns; c++) for (x = 0; x < nc; x++) if (id[x] == q[1 + c * 2]) tab[x] = q[2 + c * 2] >> 4 & 3;
      psv = q[1 + ns * 2];
      pt = q[3 + ns * 2] & 15;
      i += 2 + len;
      goto scan;
    }
    i += 2 + len;
  }
  goto out;
scan:
  for (c = 0; c < nc; c++) if (!h[tab[c]]) goto out;
  if (w < 1 || hh < 1 || (double)w * nc * hh > 2 * PH_MAXPIX || (double)w * nc * hh / 16 > (double)n * 8 + 64 || pt >= bitsn) goto out;
  {
    Br b = { p + i, p + n, 0, 0, 1 };
    size_t row = (size_t)w * (size_t)nc;
    int left = rst, fresh = 1;
    o = xalloc(row * (size_t)hh * 2);
    for (y = 0; y < hh; y++) for (x = 0; x < w; x++) {
        uint16_t *d = o + (size_t)y * row + (size_t)(x * nc);
        if (rst && !left) {
          while (b.p + 1 < p + n && !(b.p[0] == 255 && b.p[1] >= 0xD0 && b.p[1] < 0xD8)) b.p++;
          b.p += 2;
          if (b.p > p + n) b.p = p + n;
          b.n = 0;
          b.acc = 0;
          left = rst;
          fresh = 1;
        }
        left--;
        for (c = 0; c < nc; c++) {
          int A = x ? d[c - nc] : 0, B = y ? d[c - (ptrdiff_t)row] : 0, C = x && y ? d[c - (ptrdiff_t)row - nc] : 0, pr = fresh ? 1 << (bitsn - pt - 1) : !y ? A : !x ? B : psv == 1 ? A : psv == 2 ? B : psv == 3 ? C : psv == 4 ? A + B - C : psv == 5 ? A + ((B - C) >> 1) : psv == 6 ? B + ((A - C) >> 1) : (A + B) >> 1;
          d[c] = (uint16_t)(pr + br_diff(&b, huf_get(&b, h[tab[c]])));
        }
        fresh = 0;
      }
    if (pt) for (i = 0; i < row * (size_t)hh; i++) o[i] = (uint16_t)(o[i] << pt);
    *wide_ = w * nc;
    *high = hh;
  }
out: for (c = 0; c < 4; c++) free(h[c]);
  return o;
}
typedef struct {
  Tif t;
  size_t ifd;
  int w, h, spp, comp, bps, make, cfa[4];
  uint16_t *px;
  Rect crop;
  float black[4], white;
} Raw;       /* make: 0 DNG, 1 Canon, 2 Nikon, 3 Sony, 4 Pentax */
typedef struct {
  Raw *r;
  size_t at, cnt;
  int ty, cty, tw, th, nx, bad;
} RawJob;
static void raw_tile(void *v, int a, int b) {
  RawJob *J = v;
  Raw *r = J->r;
  const Tif *t = &r->t;
  for (; a < b; a++) {
    size_t off = (size_t)tif_at(t, J->at, J->ty, (uint32_t)a), len = (size_t)tif_at(t, J->cnt, J->cty, (uint32_t)a);
    int X = a % J->nx * J->tw, Y = a / J->nx * J->th, x, y, S = r->spp, W = J->tw * S, H = MIN(J->th, r->h - Y);
    if (off >= t->n) {
      J->bad = 1;
      continue;
    }
    len = MIN(len, t->n - off);
    if (r->comp == 7) {
      int w, h, i;
      uint16_t *s = ljpeg(t->b + off, len, &w, &h);
      size_t n;
      if (!s) {
        J->bad = 1;
        continue;
      }
      n = (size_t)w * (size_t)h;
      for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
          size_t k = (size_t)y * (size_t)W + (size_t)x;
          i = X * S + x;
          if (k < n && i < r->w * S) r->px[(size_t)(Y + y) * (size_t)(r->w * S) + (size_t)i] = s[k];
        }
      free(s);
    } else {
      size_t row = ((size_t)W * (size_t)r->bps + 7) / 8, real = J->th ? len / (size_t)MAX(H, 1) : 0;
      const uint8_t *s = t->b + off;
      if (real > row && r->make) row = real;       /* padded rows */
      if (row * (size_t)H > len) J->bad = 1;
      for (y = 0; y < H; y++) {
        Br q = { s + (size_t)y * row, s + MIN((size_t)(y + 1) * row, len), 0, 0, 0 };
        uint16_t *o = r->px + (size_t)(Y + y) * (size_t)(r->w * S) + (size_t)(X * S);
        if (q.p > q.end) break;
        if (r->bps == 16) {
          for (x = 0; x < W && X * S + x < r->w * S && q.p + 1 < q.end; x++, q.p += 2) o[x] = (uint16_t)(t->le ? q.p[0] | q.p[1] << 8 : q.p[0] << 8 | q.p[1]);
        }
        else for (x = 0; x < W && X * S + x < r->w * S; x++) {
            o[x] = (uint16_t)br_get(&q, r->bps);  /* some Nikons leave a byte after ten pixels */
            if (r->make == 2 && row * 8 / (size_t)W > (size_t)r->bps && x % 10 == 9 && row == (size_t)W / 10 * 16) br_get(&q, 8);
          }
      }
    }
  }
}
/* Differences to the pixel two to the left, the first two of a row to those two rows above: Nikon and Pentax. */
static void raw_pairs(Raw *r, Br b, const Huf *h, const Huf *h2, int split, const uint16_t *curve, int top, uint16_t vp[2][2]) {
  int x, y, hp[2] = { 0, 0 };
  for (y = 0; y < r->h; y++) {
    uint16_t *o = r->px + (size_t)y * (size_t)r->w;
    if (h2 && y == split) h = h2;
    for (x = 0; x < r->w; x++) {
      int e = huf_get(&b, h), len = e & 15, sh = e >> 4, d = 0, k = x & 1;
      if (len == 0 && sh == 1) len = 16;
      if (len) {
        if (sh && len > sh) {
          d = (int)(((br_get(&b, len - sh) << 1) + 1) << sh >> 1);
          if (!(d >> (len - 1) & 1)) d -= 1 << len;
        }
        else d = br_diff(&b, len);
      }
      if (x < 2) hp[k] = vp[y & 1][k] = (uint16_t)(vp[y & 1][k] + d);
      else hp[k] += d;
      o[x] = curve ? curve[CLAMP(hp[k], 0, top - 1)] : (uint16_t)CLAMP(hp[k], 0, 65535);
    }
  }
}
static size_t maker_tag(const Tif *t, int tag, uint32_t *c, int *ty, Tif *m) {     /* inside of the maker's notes; m: the file as they count it */
  size_t ex = (size_t)tif_num(t, t4(t, 4), 34665, 0, 0), at = ex ? tif_tag(t, ex, 37500, c, ty) : 0;
  const uint8_t *p = t->b + at;
  *m = *t;
  if (!at || at + 32 > t->n) return 0;
  if (!memcmp(p, "Nikon\0", 6) && p[6] == 2) {
    m->b = p + 10;
    m->n = t->n - at - 10;
    m->le = p[10] == 'I';
    return tif_tag(m, t4(m, 4), tag, c, ty);
  }
  if (!memcmp(p, "AOC\0", 4)) {
    if (p[4] == 'M' || p[4] == 'I') m->le = p[4] == 'I';
    return tif_tag(m, at + 6, tag, c, ty);
  }
  return tif_tag(m, at, tag, c, ty);
}
/* How a camera codes the lengths of its differences is part of its format: counts for 1 .. 16 bits, then the values. */
static const uint8_t g_nikon[6][32] = {
  { 0, 1, 5, 1, 1, 1, 1, 1, 1, 2, 0, 0, 0, 0, 0, 0, 5, 4, 3, 6, 2, 7, 1, 0, 8, 9, 11, 10, 12 }, { 0, 1, 5, 1, 1, 1, 1, 1, 1, 2, 0, 0, 0, 0, 0, 0, 0x39, 0x5A, 0x38, 0x27, 0x16, 5, 4, 3, 2, 1, 0, 11, 12, 12 }, { 0, 1, 4, 2, 3, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 4, 6, 3, 7, 2, 8, 1, 9, 0, 10, 11, 12 },
  { 0, 1, 4, 3, 1, 1, 1, 1, 1, 2, 0, 0, 0, 0, 0, 0, 5, 6, 4, 7, 8, 3, 9, 2, 1, 0, 10, 11, 12, 13, 14 }, { 0, 1, 5, 1, 1, 1, 1, 1, 1, 1, 2, 0, 0, 0, 0, 0, 8, 0x5C, 0x4B, 0x3A, 0x29, 7, 6, 5, 4, 3, 2, 1, 0, 13, 14 }, { 0, 1, 4, 2, 2, 3, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 7, 6, 8, 5, 9, 4, 10, 3, 11, 12, 2, 0, 1, 13, 14 }
};
static int raw_nikon(Raw *r, size_t off, size_t len) {
  Tif m;
  uint32_t c, i, n;
  int ty, tree, split = 0, top, step;
  size_t at = maker_tag(&r->t, 0x96, &c, &ty, &m), p;
  uint16_t *cv, vp[2][2];
  int v0, v1;
  Huf *h;
  Br b = { r->t.b + off, r->t.b + off + len, 0, 0, 0 };
  if (!at) at = maker_tag(&r->t, 0x8C, &c, &ty, &m);
  if (!at || at + 14 > m.n || (r->bps != 12 && r->bps != 14)) return 0;
  v0 = m.b[at];
  v1 = m.b[at + 1];
  p = at + 2;
  if (v0 == 0x49 || v1 == 0x58) p += 2110;
  tree = (v0 == 0x46 ? 2 : 0) + (r->bps == 14 ? 3 : 0);
  for (i = 0; i < 4; i++) vp[i >> 1][i & 1] = (uint16_t)t2(&m, p + i * 2);
  n = t2(&m, p + 8);
  p += 10;
  top = 1 << r->bps;
  step = n > 1 ? top / (int)(n - 1) : 0;
  cv = xalloc(sizeof *cv * 65536);
  for (i = 0; i < 65536; i++) cv[i] = (uint16_t)i;
  if (v0 == 0x44 && (v1 == 0x20 || v1 == 0x40) && step > 0) {
    for (i = 0; i < n && (int)i * step < 65536; i++) cv[i * (uint32_t)step] = (uint16_t)t2(&m, p + i * 2);
    for (i = 0; (int)i < top; i++) {
      uint32_t k = i % (uint32_t)step, a = i - k;
      cv[i] = (uint16_t)((cv[a] * ((uint32_t)step - k) + cv[MIN(a + (uint32_t)step, 65535u)] * k) / (uint32_t)step);
    }
    split = (int)t2(&m, at + 562);
  }
  else if (v0 != 0x46 && n > 1 && n <= 0x4001) {
    for (i = 0; i < n; i++) cv[i] = (uint16_t)t2(&m, p + i * 2);
    top = (int)n;
  }
  h = xalloc(sizeof *h * 2);
  huf_make(h, g_nikon[tree], g_nikon[tree] + 16);
  if (split) huf_make(h + 1, g_nikon[tree + 1], g_nikon[tree + 1] + 16);
  while (top > 2 && cv[top - 2] == cv[top - 1]) top--;
  raw_pairs(r, b, h, split ? h + 1 : NULL, split, cv, top, vp);
  r->white = cv[top - 1];
  free(h);
  free(cv);
  return 1;
}
static int raw_pentax(Raw *r, size_t off, size_t len) {
  Tif m;
  uint32_t c;
  int ty, i, n;
  size_t at = maker_tag(&r->t, 0x220, &c, &ty, &m), j;
  uint16_t vp[2][2] = { { 0 } };
  Huf *h;
  Br b = { r->t.b + off, r->t.b + off + len, 0, 0, 0 };
  if (!at) return 0;
  n = (int)(t2(&m, at) + 12) & 15;
  if (at + 14 + (size_t)n * 3 > m.n) return 0;
  h = xalloc(sizeof *h);
  for (i = 0; i < n; i++) {
    size_t code = t2(&m, at + 14 + (size_t)i * 2), l = m.b[at + 14 + (size_t)n * 2 + (size_t)i];
    if (l < 1 || l > 12) continue;
    code = (code & 4095) << 4;
    for (j = 0; j < (size_t)1 << (16 - l) && code + j < 65536; j++) h->t[code + j] = (uint16_t)(l << 8 | (size_t)i);
  }
  raw_pairs(r, b, h, NULL, 0, NULL, 0, vp);
  free(h);
  return 1;
}
typedef struct {
  Raw *r;
  const uint8_t *s;
  size_t len;
  const uint16_t *curve;
} SonyJob;
static void sony_rows(void *v, int a, int b) {                   /* 16 pixels of one color in 16 bytes: highest, lowest, their places, and 14 steps of 7 bits */
  SonyJob *J = v;
  Raw *r = J->r;
  for (; a < b; a++) {
    int x, i, k;
    for (x = 0; x + 32 <= r->w; x += 32) for (k = 0; k < 2; k++) {
        size_t at = (size_t)a * (size_t)r->w + (size_t)(x + k * 16);
        const uint8_t *s = J->s + at;
        uint32_t head;
        int hi, lo, ih, il, sh, bit = 30;
        if (at + 16 > J->len) return;
        head = (uint32_t)s[3] << 24 | (uint32_t)s[2] << 16 | (uint32_t)s[1] << 8 | s[0];
        hi = head & 2047;
        lo = head >> 11 & 2047;
        ih = head >> 22 & 15;
        il = head >> 26 & 15;
        for (sh = 0; sh < 4 && 0x80 << sh <= hi - lo; sh++) {}
        for (i = 0; i < 16; i++) {
          int p;
          if (i == ih) p = hi;
          else if (i == il) p = lo;
          else {
            p = (((s[bit >> 3] | (bit >> 3 < 15 ? s[(bit >> 3) + 1] << 8 : 0)) >> (bit & 7) & 127) << sh) + lo;
            bit += 7;
            p = MIN(p, 2047);
          }
          r->px[(size_t)a * (size_t)r->w + (size_t)(x + k + i * 2)] = J->curve[p << 1];
        }
      }
  }
}
static int raw_canon(Raw *r, size_t off, size_t len) {           /* one lossless JPEG, cut into upright slices */
  int w, h, x, y, k;
  uint16_t *s = ljpeg(r->t.b + off, len, &w, &h);
  uint32_t c = 0;
  int ty, n = (int)tif_num(&r->t, r->ifd, 50752, 0, 0), sw = (int)tif_num(&r->t, r->ifd, 50752, 1, 0), last = (int)tif_num(&r->t, r->ifd, 50752, 2, 0), X = 0;
  size_t i = 0, all;
  (void)c;
  (void)ty;
  if (!s) return 0;
  r->w = w;
  r->h = h;
  if (w > PH_MAX || h > PH_MAX || (double)w * h > PH_MAXPIX) {
    free(s);
    return 0;
  }
  if (!sw || n * sw + last != w) {
    r->px = s;
    return 1;
  }
  r->px = xalloc(all = (size_t)w * (size_t)h * 2);
  all /= 2;
  for (k = 0; k <= n; k++) {
    int m = k < n ? sw : last;
    for (y = 0; y < h; y++) for (x = 0; x < m && i < all; x++) r->px[(size_t)y * (size_t)w + (size_t)(X + x)] = s[i++];
    X += m;
  }
  free(s);
  return 1;
}
static size_t tif_walk(const Tif *t, size_t *o, int cap) {      /* every directory of the file */
  size_t todo[64], ifd = t4(t, 4);
  int n = 0, k = 0, i;
  while (ifd && n < 16) {
    for (i = 0; i < n; i++) if (todo[i] == ifd) break;
    if (i < n || ifd + 2 > t->n) break;
    todo[n++] = ifd;
    ifd = t4(t, ifd + 2 + (size_t)t2(t, ifd) * 12);
  }
  for (i = 0; i < n && k < cap; i++) {
    uint32_t c, j;
    int ty;
    size_t at = tif_tag(t, todo[i], 330, &c, &ty);
    o[k++] = todo[i];
    if (at) for (j = 0; j < c && j < 12 && k < cap; j++) {
        size_t s = (size_t)tif_at(t, at, ty, j);
        if (s && s + 2 <= t->n) o[k++] = s;
      }
  }
  return (size_t)k;
}
static int raw_find(const uint8_t *b, size_t n, Raw *r) {        /* 1: there is a raw picture in it */
  size_t o[48], k, m;
  uint32_t c;
  int ty;
  size_t at;
  double best = 0;
  memset(r, 0, sizeof *r);
  if (!tif_open(&r->t, b, n)) return 0;
  if (!memcmp(b + 8, "CR\2", 3)) r->make = 1;
  m = tif_walk(&r->t, o, 48);
  for (k = 0; k < m; k++) {
    int ph = (int)tif_num(&r->t, o[k], 262, 0, -1), cp = (int)tif_num(&r->t, o[k], 259, 0, 1);
    double a = tif_num(&r->t, o[k], 256, 0, 0) * tif_num(&r->t, o[k], 257, 0, 0);
    if (r->make == 1 ? tif_tag(&r->t, o[k], 50752, &c, &ty) == 0 && !(k == 3 && cp == 6) : ph != 32803 && ph != 34892) continue;
    if (r->make != 1 && a <= best) continue;
    best = a;
    r->ifd = o[k];
  }
  if (!r->ifd) return 0;
  if (r->make != 1 && !tif_tag(&r->t, o[0], 50706, &c, &ty)) {
    at = tif_tag(&r->t, o[0], 271, &c, &ty);
    r->make = !at ? 0 : c >= 5 && !memcmp(b + at, "NIKON", 5) ? 2 : c >= 4 && !memcmp(b + at, "SONY", 4) ? 3 : c >= 6 && (!memcmp(b + at, "PENTAX", 6) || !memcmp(b + at, "Pentax", 6)) ? 4 : 5;
  }
  return 1;
}
static int raw_decode(Raw *r) {                                  /* the numbers of the sensor */
  const Tif *t = &r->t;
  uint32_t c, cc, i;
  int ty, j;
  size_t at, off, len;
  RawJob J = { 0 };
  r->w = (int)tif_num(t, r->ifd, 256, 0, 0);
  r->h = (int)tif_num(t, r->ifd, 257, 0, 0);
  r->spp = (int)tif_num(t, r->ifd, 277, 0, 1);
  r->comp = (int)tif_num(t, r->ifd, 259, 0, 1);
  r->bps = (int)tif_num(t, r->ifd, 258, 0, 16);
  J.r = r;
  J.at = tif_tag(t, r->ifd, 324, &c, &J.ty);
  J.cnt = tif_tag(t, r->ifd, 325, &cc, &J.cty);
  J.tw = (int)tif_num(t, r->ifd, 322, 0, 0);
  J.th = (int)tif_num(t, r->ifd, 323, 0, 0);
  if (!J.at) {
    J.at = tif_tag(t, r->ifd, 273, &c, &J.ty);
    J.cnt = tif_tag(t, r->ifd, 279, &cc, &J.cty);
    J.tw = r->w;
    J.th = (int)MIN(tif_num(t, r->ifd, 278, 0, r->h), r->h);
  }
  if (!J.at || !J.cnt || cc < c) return 0;
  off = (size_t)tif_at(t, J.at, J.ty, 0);
  len = (size_t)tif_at(t, J.cnt, J.cty, 0);
  if (off >= t->n) return 0;
  len = MIN(len, t->n - off);
  if (r->make == 1) {
    r->spp = 1;
    return raw_canon(r, off, len);
  }
  if (r->w < 16 || r->h < 16 || r->w > PH_MAX || r->h > PH_MAX || (double)r->w * r->h > PH_MAXPIX || (r->spp != 1 && r->spp != 3) || J.tw < 1 || J.th < 1 || J.tw > 2 * PH_MAX || J.th > 2 * PH_MAX || r->bps < 8 || r->bps > 16) return 0;
  if ((double)r->w * r->h * r->spp / 16 > (double)t->n * 8) return 0;
  r->px = xalloc((size_t)r->w * (size_t)r->h * (size_t)r->spp * 2);
  if (r->comp == 34713 && r->make == 2) return raw_nikon(r, off, len);
  if (r->comp == 65535 && r->make == 4) return raw_pentax(r, off, len);
  if (r->comp == 32767 && r->make == 3) {
    uint16_t *cv;
    int pt[6] = { 0, 0, 0, 0, 0, 4095 };
    SonyJob s = { r, t->b + off, len, NULL };
    if (r->bps != 8 && len != (size_t)r->w * (size_t)r->h) return 0;
    for (j = 0; j < 4; j++) pt[j + 1] = (int)tif_num(t, r->ifd, 0x7010, (uint32_t)j, 0) >> 2 & 4095;
    cv = xalloc(sizeof *cv * 8192);
    for (i = 0; i < 5; i++) for (j = pt[i] + 1; j <= pt[i + 1]; j++) cv[j] = (uint16_t)(cv[j - 1] + (1 << i));
    s.curve = cv;
    par(r->h, 32, sony_rows, &s);
    free(cv);
    return 1;
  }
  if (r->make == 3 && r->comp == 1 && r->bps < 16 && len >= (size_t)r->w * (size_t)r->h * 2) r->bps = 16;
  if (r->comp != 1 && !(r->comp == 7 && !r->make)) return 0;
  J.nx = (r->w + J.tw - 1) / J.tw;
  j = J.nx * ((r->h + J.th - 1) / J.th);
  if ((uint32_t)j > c) return 0;
  par(j, 1, raw_tile, &J);
  if (J.bad && j == 1) return 0;
  if ((at = tif_tag(t, r->ifd, 50712, &c, &ty)) && c) {
    size_t n = (size_t)r->w * (size_t)r->h * (size_t)r->spp, k;
    for (k = 0; k < n; k++) r->px[k] = (uint16_t)tif_at(t, at, ty, MIN((uint32_t)r->px[k], c - 1));
    r->bps = 16;
  }
  return 1;
}
/* What part of the sensor is the picture, which color lies where, and what is black and white. */
static void raw_frame(Raw *r) {
  const Tif *t = &r->t;
  uint32_t c, i;
  int ty, k, x, y;
  size_t at;
  Tif m;
  Rect all = { 0, 0, r->w, r->h }, a = all;
  static const uint8_t canon[5][4] = { { 0, 1, 1, 2 }, { 0, 1, 1, 2 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 }, { 1, 0, 2, 1 } };
  const double full = (1 << MIN(r->bps, 16)) - 1;
  int fx = 0, fy = 0;
  for (k = 0; k < 4; k++) {
    r->cfa[k] = canon[0][k];
    r->black[k] = 0;
  }
  if ((at = tif_tag(t, r->ifd, 33422, &c, &ty)) && c == 4) for (k = 0; k < 4; k++) r->cfa[k] = CLAMP((int)tif_at(t, at, ty, (uint32_t)k), 0, 2);
  if (r->white <= 0) r->white = (float)full;
  if (!r->make) {
    double v[4];
    int rw = (int)tif_num(t, r->ifd, 50713, 1, 1), rh = (int)tif_num(t, r->ifd, 50713, 0, 1);
    for (i = 0; i < 4; i++) v[i] = tif_num(t, r->ifd, 50829, i, i < 2 ? 0 : i == 2 ? r->h : r->w);
    a = rect_and((Rect) {
      (int)v[1], (int)v[0], (int)(v[3] - v[1]), (int)(v[2] - v[0])
    }, all);
    if (EMPTY(a)) a = all;
    fx = a.x;
    fy = a.y;
    for (k = 0; k < 4; k++) {
      int q = r->spp == 3 ? MIN(k, 2) : (k >> 1) % MAX(rh, 1) * rw + (k & 1) % MAX(rw, 1);
      r->black[r->spp == 3 ? k : ((k >> 1) + a.y) % 2 * 2 + ((k & 1) + a.x) % 2] = (float)tif_num(t, r->ifd, 50714, (uint32_t)q, tif_num(t, r->ifd, 50714, 0, 0));
    }
    r->white = (float)tif_num(t, r->ifd, 50717, 0, full);
    for (i = 0; i < 4; i++) v[i] = tif_num(t, r->ifd, i < 2 ? 50719 : 50720, i & 1, i < 2 ? 0 : i == 2 ? a.w : a.h);
    {
      Rect q = rect_and((Rect) {
        a.x + (int)v[0], a.y + (int)v[1], (int)v[2], (int)v[3]
      }, a);
      if (!EMPTY(q)) a = q;
    }
  } else if (r->make == 1) {
    k = (int)tif_num(t, r->ifd, 0xC5E0, 0, 0);
    if (k > 0 && k < 5) for (i = 0; i < 4; i++) r->cfa[i] = canon[k][i];
    if ((at = maker_tag(t, 0xE0, &c, &ty, &m)) && c >= 9) {
      int l = (int)tif_at(&m, at, ty, 5), tp = (int)tif_at(&m, at, ty, 6), rt = (int)tif_at(&m, at, ty, 7), bt = (int)tif_at(&m, at, ty, 8);
      a = rect_and((Rect) {
        l, tp, rt - l + 1, bt - tp + 1
      }, all);
      if (EMPTY(a)) a = all;
    }
    if (a.x > 24) {
      double s[4] = { 0 };  /* columns behind a cover */
      long n[4] = { 0 };
      for (y = a.y + 8; y < a.y + a.h - 8; y++) for (x = 8; x < a.x - 8; x++) {
          k = (y & 1) * 2 + (x & 1);
          s[k] += r->px[(size_t)y * (size_t)r->w + (size_t)x];
          n[k]++;
        }
      for (k = 0; k < 4; k++) if (n[k]) r->black[k] = (float)(s[k] / (double)n[k]);
    }
    {
      int top = 0;
      for (y = 0; y < r->h; y += 3) for (x = 0; x < r->w; x++) top = MAX(top, r->px[(size_t)y * (size_t)r->w + (size_t)x]);
      r->white = top > 4095 ? 15000 : top > 3000 ? (float)MIN(top, 4095) * .985f : 3900;
    }
  } else if (r->make == 2) {
    if ((at = maker_tag(t, 0x3D, &c, &ty, &m)) && c >= 4) for (k = 0; k < 4; k++) r->black[k] = (float)tif_at(&m, at, ty, (uint32_t)k);
    {
      float mx = 0;
      for (k = 0; k < 4; k++) mx = fmaxf(mx, r->black[k]);
      if (mx > full / 8) for (k = 0; k < 4; k++) r->black[k] = 0;
      if (r->bps == 12) for (k = 0; k < 4; k++) r->black[k] /= 4;
    }
    r->white *= .97f;
  }
  else if (r->make == 3) {
    for (k = 0; k < 4; k++) r->black[k] = (float)tif_num(t, r->ifd, 0x7310, (uint32_t)k, 512);
    r->white = (float)tif_num(t, r->ifd, 0x787F, 0, 16300);
    if (tif_num(t, r->ifd, 0x74C8, 0, 0) > 0) {
      Rect q = rect_and((Rect) {
        (int)tif_num(t, r->ifd, 0x74C7, 0, 0), (int)tif_num(t, r->ifd, 0x74C7, 1, 0), (int)tif_num(t, r->ifd, 0x74C8, 0, 0), (int)tif_num(t, r->ifd, 0x74C8, 1, 0)
      }, all);
      if (!EMPTY(q)) a = q;
    }
  }
  else if (r->make == 4 && (at = maker_tag(t, 0x200, &c, &ty, &m)) && c >= 4) for (k = 0; k < 4; k++) r->black[k] = (float)tif_at(&m, at, ty, (uint32_t)k);
  if ((fx | fy) & 1) {
    int q[4];
    for (k = 0; k < 4; k++) q[k] = r->cfa[((k >> 1) + fy) % 2 * 2 + ((k & 1) + fx) % 2];
    memcpy(r->cfa, q, sizeof q);
  }
  if (r->make > 1 && a.x + a.w == r->w && a.w > 256) {       /* unlit columns at the right edge are no picture */
    double in = 0, v;
    int cut = 0;
    for (x = r->w - 128; x < r->w - 64; x++) for (y = 0; y < r->h; y += 4) in += r->px[(size_t)y * (size_t)r->w + (size_t)x] - r->black[(y & 1) * 2 + (x & 1)];
    in /= 32;
    for (x = r->w - 2; x >= r->w - 64; x -= 2) {
      for (v = 0, y = 0; y < r->h; y += 4) for (k = 0; k < 2; k++) v += r->px[(size_t)y * (size_t)r->w + (size_t)(x + k)] - r->black[(y & 1) * 2 + ((x + k) & 1)];
      if (v < in * .3) cut = r->w - x;
    }
    a.w -= cut;
  }
  r->crop = a;
  for (k = 0; k < 4; k++) if (r->black[k] >= r->white) r->black[k] = 0;
}
#define CFA(r, x, y) ((r)->cfa[((y) & 1) * 2 + ((x) & 1)])
/* The picture the camera made itself lies in the file as well: the largest JPEG that can be read. */
static uint8_t *raw_preview(const Raw *r, int *w, int *h) {
  size_t o[48], n = tif_walk(&r->t, o, 48), k, off = 0, len = 0;
  double best = 0;
  int c;
  uint8_t *p;
  Tif m;
  uint32_t cc;
  int ty;
  size_t at, q;
  for (k = 0; k < n + 1; k++) {
    size_t ifd = 0, a, l;
    int i;
    const Tif *t = &r->t;
    size_t base = 0;
    if (k < n) ifd = o[k];
    else {
      if (r->make != 2 || !(at = maker_tag(&r->t, 0x11, &cc, &ty, &m))) break;
      ifd = (size_t)tif_at(&m, at, ty, 0);
      t = &m;
      base = (size_t)(m.b - r->t.b);
    }
    for (i = 0; i < 2; i++) {
      int x, y, z;
      if (i) {
        a = (size_t)tif_num(t, ifd, 513, 0, 0);
        l = (size_t)tif_num(t, ifd, 514, 0, 0);
      }
      else {
        q = (size_t)tif_num(t, ifd, 259, 0, 1);
        if (q != 6 && q != 7) continue;
        a = (size_t)tif_num(t, ifd, 273, 0, 0);
        l = (size_t)tif_num(t, ifd, 279, 0, 0);
      }
      if (!a || !l || a >= t->n || l > t->n - a || l > 0x7FFFFFF0 || t->b[a] != 255) continue;
      if (!stbi_info_from_memory(t->b + a, (int)l, &x, &y, &z) || x > PH_MAX || y > PH_MAX || (double)x * y <= best) continue;
      best = (double)x * y;
      off = a + base;
      len = l;
    }
  }
  if (best < 10000 || !(p = stbi_load_from_memory(r->t.b + off, (int)len, w, h, &c, 3))) return NULL;
  return p;
}
enum { CX = 96, CY = 64, TN = 32 };
typedef struct {
  float gain[4], m[9], tone[TN + 1];
} Look;      /* white balance, the way to linear sRGB, and brightness: nodes over the square root */
static float tone_at(const float *t, float x) {
  float p = sqrtf(CLAMP(x, 0, 1)) * TN;
  int i = MIN((int)p, TN - 1);
  p -= (float)i;
  return t[i] * (1 - p) + t[i + 1] * p;
}
static int solve3(double a[3][4]) {
  int i, j, k;
  for (i = 0; i < 3; i++) {
    int p = i;
    for (j = i + 1; j < 3; j++) if (fabs(a[j][i]) > fabs(a[p][i])) p = j;
    if (fabs(a[p][i]) < 1e-12) return 0;
    for (k = 0; k < 4; k++) {
      double t = a[i][k];
      a[i][k] = a[p][k];
      a[p][k] = t;
    }
    for (j = 0; j < 3; j++) if (j != i) {
        double f = a[j][i] / a[i][i];
        for (k = i; k < 4; k++) a[j][k] -= f * a[i][k];
      }
  }
  for (i = 0; i < 3; i++) a[i][3] /= a[i][i];
  return 1;
}
static void raw_cells(const Raw *r, float (*s)[4]) {             /* the crop in 96 x 64 cells: means of the three colors, and whether anything is burnt out */
  Rect c = r->crop;
  int i, j, x, y;
  for (j = 0; j < CY; j++) for (i = 0; i < CX; i++) {
      double v[3] = { 0 };
      int n[3] = { 0 }, burnt = 0, x0 = c.x + c.w * i / CX, x1 = c.x + c.w * (i + 1) / CX, y0 = c.y + c.h * j / CY, y1 = c.y + c.h * (j + 1) / CY;
      float *o = s[j * CX + i];
      for (y = y0; y < y1; y++) for (x = x0; x < x1; x++) for (int q = 0; q < r->spp; q++) {
            int k = r->spp == 3 ? q : CFA(r, x, y);
            float bl = r->black[r->spp == 3 ? q : (y & 1) * 2 + (x & 1)], p = ((float)r->px[((size_t)y * (size_t)r->w + (size_t)x) * (size_t)r->spp + (size_t)q] - bl) / (r->white - bl);
            burnt += p > .97f;
            v[k] += p;
            n[k]++;
          }
      for (x = 0; x < 3; x++) o[x] = n[x] ? fmaxf((float)(v[x] / n[x]), 0) : 0;
      o[3] = (float)burnt;
    }
}
/* Without a color matrix in the file: find the one that turns the sensor's colors into those of the camera's own picture,
 * together with its brightness curve, by turns.  A usual matrix pulls gently where the picture has few colors. */
static float raw_fit(const Raw *r, const uint8_t *jpg, int jw, int jh, Look *k, int know) {
  static const float usual[9] = { 1.7f, -.6f, -.1f, -.25f, 1.6f, -.35f, 0, -.55f, 1.55f };
  float (*s)[4] = xalloc(sizeof *s * CX * CY), (*p)[3] = xalloc(sizeof *p * CX * CY), err = 0;
  double ms[3] = { 0 }, mp[3] = { 0 };
  int i, j, x, y, c, it, n = CX * CY, used = 0;
  float lin[256];
  for (i = 0; i < 256; i++) lin[i] = srgb_lin((float)i / 255);
  raw_cells(r, s);
  for (j = 0; j < CY; j++) for (i = 0; i < CX; i++) {
      double v[3] = { 0 };
      int q = 0;
      for (y = jh * j / CY; y < jh * (j + 1) / CY; y++) for (x = jw * i / CX; x < jw * (i + 1) / CX; x++, q++) for (c = 0; c < 3; c++) v[c] += lin[jpg[((size_t)y * (size_t)jw + (size_t)x) * 3 + (size_t)c]];
      for (c = 0; c < 3; c++) p[j * CX + i][c] = q ? (float)(v[c] / q) : 0;
    }
  if (!know) {
    for (i = 0; i < n; i++) if (!s[i][3]) for (c = 0; c < 3; c++) {
          ms[c] += s[i][c];
          mp[c] += p[i][c];
        }
    for (c = 0; c < 3; c++) k->gain[c] = ms[c] > 0 ? (float)(mp[c] / ms[c]) : 1;
    {
      float g = k->gain[1] > 0 ? k->gain[1] : 1;
      for (c = 0; c < 3; c++) k->gain[c] /= g;
    }
    memcpy(k->m, usual, sizeof usual);
  }
  for (it = 0; it < 12; it++) {
    double sum[TN + 1] = { 0 }, wt[TN + 1] = { 0 };
    float inv[1025];
    for (i = 0; i < n; i++) if (!s[i][3]) {
        float v[3], o[3];
        for (c = 0; c < 3; c++) v[c] = s[i][c] * k->gain[c];
        mat3(k->m, v, o);
        for (c = 0; c < 3; c++) {
          float q = sqrtf(CLAMP(o[c], 0, 1)) * TN;
          int a = MIN((int)q, TN - 1);
          q -= (float)a;
          sum[a] += p[i][c] * (1 - q);
          wt[a] += 1 - q;
          sum[a + 1] += p[i][c] * q;
          wt[a + 1] += q;
        }
      }
    { float g = 0;
      double a = 0, b = 0;
      for (i = 1; i <= TN; i++) if (wt[i] > 8) {
          double q = (double)i / TN;
          a += sum[i];
          b += wt[i] * q * q;
        }
      g = b > 0 ? (float)(a / b) : 1;       /* nodes nobody visited follow their neighbors */
      k->tone[0] = 0;
      for (i = 1; i <= TN; i++) {
        float q = (float)i / TN, prior = i > 1 ? k->tone[i - 1] + (k->tone[i - 1] - k->tone[MAX(i - 2, 0)]) * .8f : q * q * g;
        k->tone[i] = (float)((sum[i] + prior * 4) / (wt[i] + 4));
      }
      for (c = 0; c < 2; c++) for (i = 1; i < TN; i++) k->tone[i] = (k->tone[i - 1] + 2 * k->tone[i] + k->tone[i + 1]) / 4;
      for (i = 1; i <= TN; i++) k->tone[i] = CLAMP(k->tone[i], k->tone[i - 1] + 1e-5f, 1);
    }
    if (know) break;
    for (i = j = 0; i <= 1024; i++) {
      float v = (float)i / 1024 * k->tone[TN];
      while (j < TN - 1 && k->tone[j + 1] < v) j++;
      {
        float q = ((float)j + CLAMP((v - k->tone[j]) / fmaxf(k->tone[j + 1] - k->tone[j], 1e-6f), 0, 1)) / TN;
        inv[i] = q * q;
      }
    }
    for (c = 0; c < 3; c++) {
      double a[3][4] = { { 0 } };
      int u, w;
      for (i = 0; i < n; i++) {
        float v[3], z, want = p[i][c] / k->tone[TN];
        if (s[i][3] || want > .9f) continue;
        for (u = 0; u < 3; u++) v[u] = s[i][u] * k->gain[u];
        want = inv[(int)(CLAMP(want, 0, 1) * 1024 + .5f)];
        z = 1 / (.02f + v[0] + v[1] + v[2]);
        z *= z;
        for (u = 0; u < 3; u++) {
          for (w = 0; w < 3; w++) a[u][w] += v[u] * v[w] * z;
          a[u][3] += v[u] * want * z;
        }
      }
      {
        double q = (a[0][0] + a[1][1] + a[2][2]) * .004 + 1e-6;
        for (u = 0; u < 3; u++) {
          a[u][u] += q;
          a[u][3] += q * usual[c * 3 + u];
        }
      }
      if (solve3(a)) for (u = 0; u < 3; u++) k->m[c * 3 + u] = (float)a[u][3];
    }
    {
      float q = 0;
      for (i = 0; i < 9; i++) q += k->m[i];
      q /= 3;
      if (q > .2f && q < 5) for (i = 0; i < 9; i++) k->m[i] /= q;
      else memcpy(k->m, usual, sizeof usual);
    }
    if (it < 6) for (c = 0; c < 3; c++) {
        float q = k->m[c * 3] + k->m[c * 3 + 1] + k->m[c * 3 + 2];  /* gray stays gray: that part belongs to the white balance */
        q = CLAMP(q, .5f, 2);
        k->gain[c] *= q;
        for (j = 0; j < 3; j++) k->m[j * 3 + c] /= q;
      }
  }
  for (i = 0; i < n; i++) if (!s[i][3]) {
      float v[3], o[3];
      for (c = 0; c < 3; c++) v[c] = s[i][c] * k->gain[c];
      mat3(k->m, v, o);
      for (c = 0; c < 3; c++) err += fabsf(srgb_enc(tone_at(k->tone, o[c])) - srgb_enc(p[i][c]));
      used++;
    }
  free(s);
  free(p);
  return used ? err / (float)(used * 3) : 1;
}
typedef struct {
  const Raw *r;
  const Look *k;
  Img *m;
  const uint16_t *enc;
} DevJob;
static void raw_develop(void *v, int a, int b) {
  DevJob *J = v;
  const Raw *r = J->r;
  Rect c = J->r->crop;
  const int P = 4, W = c.w + 2 * P;
  int y0 = a - P, H = b - a + 2 * P, x, y, k;
  float *s = xrealloc(NULL, sizeof(float) * (size_t)W * (size_t)H * 4), top = 1e9f;
  V4 mc[3];      /* s: the three colors of every pixel, green first found */
#define S(X, Y) (s + ((size_t)(Y) * (size_t)W + (size_t)(X)) * 4)
#define KIND(X, Y) CFA(r, c.x - P + (X) + 2 * P, c.y + y0 + (Y) + 2 * P)
  for (k = 0; k < 3; k++) {
    top = fminf(top, J->k->gain[k]);
    mc[k] = (V4) {
      J->k->m[k], J->k->m[3 + k], J->k->m[6 + k], 0
    };
  }
  for (y = 0; y < H; y++) for (x = 0; x < W; x++) {              /* balanced, cut where the first color burns out; the edge is mirrored so that colors stay in step */
      int X = c.x - P + x, Y = c.y + y0 + y, q;
      if (X < 0) X = -X;
      if (Y < 0) Y = -Y;
      if (X >= r->w) X = 2 * (r->w - 1) - X;
      if (Y >= r->h) Y = 2 * (r->h - 1) - Y;
      for (q = 0; q < r->spp; q++) {
        int i = r->spp == 3 ? q : (Y & 1) * 2 + (X & 1), ck = r->spp == 3 ? q : r->cfa[i];
        float bl = r->black[i], f = ((float)r->px[((size_t)Y * (size_t)r->w + (size_t)X) * (size_t)r->spp + (size_t)q] - bl) / (r->white - bl) * J->k->gain[ck];
        S(x, y)[ck] = MIN(f, top);
      }
    }
  if (r->spp == 1) {
    for (y = 2; y < H - 2; y++) for (x = 2; x < W - 2; x++) {
        float *p = S(x, y);
        int q = KIND(x, y);
        const ptrdiff_t R = (ptrdiff_t)W * 4;
        float h, u, gh, gu;
        if (q == 1) continue;      /* green along the direction that changes less */
        h = 2 * p[q] - p[q - 8] - p[q + 8];
        u = 2 * p[q] - p[q - 2 * R] - p[q + 2 * R];
        gh = fabsf(p[1 - 4] - p[1 + 4]) + fabsf(h);
        gu = fabsf(p[1 - R] - p[1 + R]) + fabsf(u);
        h = (p[1 - 4] + p[1 + 4]) / 2 + h / 4;
        u = (p[1 - R] + p[1 + R]) / 2 + u / 4;
        {
          float t = gh + gu > 1e-9f ? CLAMP((gu - gh) / (gh + gu) * 2 + .5f, 0, 1) : .5f, g = h * t + u * (1 - t), lo = fminf(fminf(p[1 - 4], p[1 + 4]), fminf(p[1 - R], p[1 + R])), hi = fmaxf(fmaxf(p[1 - 4], p[1 + 4]), fmaxf(p[1 - R], p[1 + R]));
          p[1] = CLAMP(g, lo * .5f, hi * 1.5f);
        }
      }
    for (y = 3; y < H - 3; y++) for (x = 3; x < W - 3; x++) {
        float *p = S(x, y);
        int q = KIND(x, y);
        const ptrdiff_t R = (ptrdiff_t)W * 4;       /* red and blue: their distance to green, interpolated */
#define DD(o, k) (p[(o) + (k)] - p[(o) + 1])
        if (q == 1) {
          int e = KIND(x + 1, y), f = 2 - e;
          p[e] = p[1] + (DD(-4, e) + DD(4, e)) / 2;
          p[f] = p[1] + (DD(-R, f) + DD(R, f)) / 2;
        }
        else {
          int f = 2 - q;
          float d1 = fabsf(DD(-R - 4, f) - DD(R + 4, f)), d2 = fabsf(DD(-R + 4, f) - DD(R - 4, f)), t = d1 + d2 > 1e-9f ? d2 / (d1 + d2) : .5f;
          p[f] = p[1] + (DD(-R - 4, f) + DD(R + 4, f)) / 2 * t + (DD(-R + 4, f) + DD(R - 4, f)) / 2 * (1 - t);
        }
#undef DD
      }
  }
  for (y = a; y < b; y++) {
    uint8_t *d = J->m->d + (size_t)y * (size_t)c.w * 4, *e = J->m->ex + (size_t)y * (size_t)c.w * 4;
    for (x = 0; x < c.w; x++, d += 4, e += 4) {
      const float *p = S(x + P, y - y0);
      V4 o = mc[0] * p[0] + mc[1] * p[1] + mc[2] * p[2];
      for (k = 0; k < 3; k++) {
        uint16_t q = J->enc[(int)(sqrtf(CLAMP(o[k] / top, 0, 1)) * 8191 + .5f)];
        d[k] = (uint8_t)(q >> 8);
        e[k] = (uint8_t)q;
      }
      d[3] = e[3] = 255;
    }
  }
#undef S
#undef KIND
  free(s);
}
static Doc *raw_read(const uint8_t *b, size_t n, int *is, char *err, size_t cap) {
  Raw r;
  Look k;
  Doc *d;
  Layer *l;
  DevJob J;
  uint16_t *enc;
  int i, j, jw, jh, t, matrix = 0;
  uint8_t *jpg;
  float top, fit = 1;
  *is = raw_find(b, n, &r);
  if (!*is) return NULL;
  if (!raw_decode(&r)) {
    free(r.px);
    snprintf(err, cap, "この RAW の記録方式 (圧縮 %d) には対応していません。DNG に変換すると開けることがあります。", (int)tif_num(&r.t, r.ifd, 259, 0, 1));
    return NULL;
  }
  raw_frame(&r);
  if (r.crop.w < 16 || r.crop.h < 16) {
    free(r.px);
    snprintf(err, cap, "ファイルが壊れています。");
    return NULL;
  }
  for (i = 0; i < 4; i++) k.gain[i] = 1;
  for (i = 0; i <= TN; i++) {
    float x = (float)i / TN;  /* a mild curve for files without a picture of the camera */
    x *= x;
    x *= 1.6f;
    k.tone[i] = CLAMP(x < .5f ? x * (1.06f - .12f * x) : 1 - .5f * expf(-(x - .5f) * 1.9f), 0, 1);
  }
  if (!r.make) {
    size_t o = t4(&r.t, 4), m = 50722;
    uint32_t c;
    int ty;
    double cm[9], x2[9] = { .4124564, .3575761, .1804375, .2126729, .7151522, .0721750, .0193339, .1191920, .9503041 }, a[9], v[9];
    if (!tif_tag(&r.t, o, 50722, &c, &ty) || tif_num(&r.t, o, 50779, 0, 0) != 21) if (tif_num(&r.t, o, 50778, 0, 0) == 21 || !tif_tag(&r.t, o, 50722, &c, &ty)) m = 50721;
    if (tif_tag(&r.t, o, (int)m, &c, &ty) && c == 9) {
      for (i = 0; i < 9; i++) cm[i] = tif_num(&r.t, o, (int)m, (uint32_t)i, 0);
      for (i = 0; i < 3; i++) {
        double s = 0;
        for (j = 0; j < 3; j++) {
          a[i * 3 + j] = cm[i * 3] * x2[j] + cm[i * 3 + 1] * x2[3 + j] + cm[i * 3 + 2] * x2[6 + j];
          s += a[i * 3 + j];
        }
        if (fabs(s) > 1e-6) for (j = 0; j < 3; j++) a[i * 3 + j] /= s;
      }
      if (inv3(a, v)) {
        for (i = 0; i < 9; i++) k.m[i] = (float)v[i];
        matrix = 1;
      }
    }
    for (i = 0; i < 3; i++) {
      double q = tif_num(&r.t, o, 50728, (uint32_t)i, 0);
      if (q > .01 && q < 100) k.gain[i] = (float)(1 / q);
    }
    {
      float g = k.gain[1];
      for (i = 0; i < 3; i++) k.gain[i] /= g;
    }
  }
  jpg = raw_preview(&r, &jw, &jh);
  if (jpg) {
    double as = (double)jw / jh / ((double)r.crop.w / r.crop.h);
    if (as > .94 && as < 1.06) fit = raw_fit(&r, jpg, jw, jh, &k, matrix);
    stbi_image_free(jpg);
  }
  if (fit > .12f && !matrix) {                                 /* nothing to go by: gray on the average */
    static const float usual[9] = { 1.7f, -.6f, -.1f, -.25f, 1.6f, -.35f, 0, -.55f, 1.55f };
    float (*s)[4] = xalloc(sizeof *s * CX * CY);
    double m[3] = { 0 };
    raw_cells(&r, s);
    for (i = 0; i < CX * CY; i++) if (!s[i][3]) for (j = 0; j < 3; j++) m[j] += s[i][j];
    for (j = 0; j < 3; j++) k.gain[j] = m[j] > 0 ? (float)(m[1] / m[j]) : 1;
    memcpy(k.m, usual, sizeof usual);
    free(s);
  }
  top = fminf(k.gain[0], fminf(k.gain[1], k.gain[2]));
  enc = xalloc(sizeof *enc * 8192);
  for (i = 0; i < 8192; i++) {
    float x = (float)i / 8191, y = tone_at(k.tone, x * x * top), e = tone_at(k.tone, top);  /* what is burnt out becomes white */
    if (e < 1 && e > .3f && x > .8f) {
      float q = (x - .8f) / .2f;
      y *= 1 + (1 / e - 1) * q * q;
    }
    enc[i] = (uint16_t)(CLAMP(srgb_enc(y), 0, 1) * 65535 + .5f);
  }
  d = doc_blank(r.crop.w, r.crop.h);
  d->deep = 1;
  l = layer_add(d, L_PIXEL, "背景");
  l->px = img_new(0, 0, d->w, d->h, 4, 0);
  l->px.ex = xalloc(BYTES(&l->px));
  l->px.deep = 1;
  J = (DevJob) {
    &r, &k, &l->px, enc
  };
  par(d->h, 64, raw_develop, &J);
  free(enc);
  t = (int)tif_num(&r.t, t4(&r.t, 4), 274, 0, 1);
  if (t > 1 && t < 9) doc_orient(d, t);
  snprintf(d->note, sizeof d->note, "RAW を 16 bit で現像しました (%s)", matrix ? "ファイルの色行列を使用" : fit <= .12f ? "色はカメラの内蔵プレビューに合わせました" : "色は推定です");
  free(r.px);
  return d;
}
/* The names of raw formats we can tell but not read. */
static const char *raw_other(const uint8_t *b, size_t n) {
  if (n < 24) return NULL;
  return !memcmp(b, "FUJIFILMCCD-RAW", 15) ? "RAF" : !memcmp(b + 4, "ftypcrx", 7) ? "CR3" : !memcmp(b, "IIRO", 4) || !memcmp(b, "IIRS", 4) || !memcmp(b, "MMOR", 4) ? "ORF" : !memcmp(b, "IIU\0", 4) ? "RW2" : !memcmp(b, "FOVb", 4) ? "X3F" : NULL;
}
static void doc_orient(Doc *d, int t) {
  static const int q[9] = { 0, 0, 0, 2, 0, 3, 1, 1, 3 };
  doc_use(d);
  if (t == 5 || t == 7) {
    doc_rotate(d, t == 5 ? 1 : 3);
    doc_flip(d, 0);
  }
  else if (t == 2 || t == 4) doc_flip(d, t == 4);
  else doc_rotate(d, t == 6 ? 1 : t == 8 ? 3 : q[t]);
}
Doc *doc_load(const uint8_t *b, size_t n, char *err, size_t cap) {
  Doc *d = NULL;
  Tif tf;
  const char *oth;
  int is = 0;
  Icc *icc = NULL;
  Rd r = { b, n, 0, 0 };
  snprintf(err, cap, "この形式の画像は読めません。");
  if (n < 8) return NULL;
  if (!memcmp(b, "BPH1", 4) || !memcmp(b, "BPH2", 4)) {
    d = bph_read(&r);
    if (!d) {
      snprintf(err, cap, "ファイルが壊れています。");
      return NULL;
    }
  }
  else if (!memcmp(b, "8BPS", 4)) {
    if (!(d = psd_read(&r, err, cap))) return NULL;
  }
  else if ((oth = raw_other(b, n))) {
    snprintf(err, cap, "RAW の %s には対応していません。DNG に変換すると開けます。", oth);
    return NULL;
  }
  else if (tif_open(&tf, b, n)) {
    if (!(d = raw_read(b, n, &is, err, cap)) && (is || !(d = tiff_read(b, n, err, cap)))) return NULL;
  }
  else {
    int w, h, c, t, two;
    uint8_t *p;
    Layer *l;
    if (n > 0x7FFFFFF0 || !stbi_info_from_memory(b, (int)n, &w, &h, &c)) return NULL;
    if (w > PH_MAX || h > PH_MAX || (double)w * h > PH_MAXPIX) {
      snprintf(err, cap, "画像が大きすぎます (%d × %d)。", w, h);
      return NULL;
    }
    two = b[0] == 0x89 && stbi_is_16_bit_from_memory(b, (int)n);
    if (!(p = two ? (uint8_t *)stbi_load_16_from_memory(b, (int)n, &w, &h, &c, 4) : stbi_load_from_memory(b, (int)n, &w, &h, &c, 4))) {
      snprintf(err, cap, "画像が壊れています。");
      return NULL;
    }
    d = doc_blank(w, h);
    l = layer_add(d, L_PIXEL, "背景");
    l->px = img_new(0, 0, 0, 0, 4, 0);
    free(l->px.d);
    l->px.w = w;
    l->px.h = h;
    l->px.d = NULL;
    if (two) {
      d->deep = 1;
      img_split(&l->px, (uint16_t *)(void *)p);
    }
    else l->px.d = p;
    if ((icc = icc_find(b, n))) {
      if (icc->n < 4) {
        icc_img(icc, &l->px);
        icc_note(d, icc);
      }
      icc_free(icc);
    }
    if (b[0] == 0xFF && b[1] == 0xD8 && (t = exif_turn(b, n)) > 1) doc_orient(d, t);
  }
  doc_commit(d, "開く");
  doc_saved(d);
  return d;
}
Doc *doc_open(const char *path, char *err, size_t cap) {
  size_t n;
  unsigned char *b = file_read(path, &n);
  Doc *d;
  if (!b) {
    snprintf(err, cap, "ファイルを読めません。");
    return NULL;
  }
  if ((d = doc_load(b, n, err, cap))) snprintf(d->path, sizeof d->path, "%s", path);
  free(b);
  return d;
}
typedef struct {
  Exp *x;
  uint8_t *m;
} FlatJob;
static void flat_band(void *v, int a, int b) {
  FlatJob *J = v;
  Doc *d = J->x->d;
  for (; a < b; a++) exp_rows(J->x, a * 32, MIN(32, d->h - a * 32), J->m + (size_t)a * 32 * (size_t)d->w * (size_t)J->x->ch);
}
static void sink(void *u, void *p, int n) {
  buf_add(u, p, (size_t)n);
}
static void jpg_icc(Buf *b, const Buf *c) {
  Buf o = { 0 };  /* behind the JFIF part */
  if (b->n < 20) return;
  buf_room(&o, b->n + c->n + 20);
  buf_add(&o, b->p, 20);
  w2(&o, 0xFFE2);
  w2(&o, (int)(16 + c->n));
  buf_add(&o, "ICC_PROFILE", 12);
  w1(&o, 1);
  w1(&o, 1);
  buf_add(&o, c->p, c->n);
  buf_add(&o, b->p + 20, b->n - 20);
  free(b->p);
  *b = o;
}
int doc_export(Doc *d, const char *path, int quality, int bits_, int profile, char *err, size_t cap) {
  Buf b = { 0 };
  const char *e = path_ext(path);
  int ok = 1, jpg = ext_is(e, "jpg") || ext_is(e, "jpeg"), png = ext_is(e, "png"), tif = ext_is(e, "tif") || ext_is(e, "tiff"), y;
  size_t i, n = (size_t)d->w * (size_t)d->h;
  Exp x = { 0 };
  if (ext_is(e, "bph")) bph_write(d, &b, 0);
  else if (ext_is(e, "psd")) psd_write(d, &b);
  else if (jpg || png || tif || ext_is(e, "bmp") || ext_is(e, "tga")) {
    int solid = 1;
    doc_update(d);
    for (i = 0; i < n && solid; i++) solid = d->comp[i * 4 + 3] == 255;
    x.d = d;
    x.bits = (png || tif) && (bits_ ? bits_ == 16 : d->deep == 1) ? 16 : 8;
    x.profile = png || jpg || tif ? CLAMP(profile, 0, PF_COUNT - 1) : PF_SRGB;
    x.ink = tif && d->deep == 2;
    x.ch = x.ink ? 4 : solid || jpg || ext_is(e, "bmp") ? 3 : 4;
    if (x.ink) {
      x.bits = 8;
      x.profile = 0;
    }
    doc_use(d);
    to_profile(NULL, 0, x.profile);
    for (y = 0; y < d->n; y++) if (d->l[y].vis && d->l[y].px.w && layer_fx(&d->l[y])) fx_get(&d->l[y]);      /* before the threads need them */
    if (png) png_write(&x, &b);
    else if (tif) tiff_write(&x, &b);
    else {
      uint8_t *m = xrealloc(NULL, n * (size_t)x.ch);
      FlatJob f = { &x, m };
      par((d->h + 31) / 32, 1, flat_band, &f);
      ok = jpg ? stbi_write_jpg_to_func(sink, &b, d->w, d->h, x.ch, m, CLAMP(quality, 1, 100)) : ext_is(e, "bmp") ? stbi_write_bmp_to_func(sink, &b, d->w, d->h, x.ch, m) : stbi_write_tga_to_func(sink, &b, d->w, d->h, x.ch, m);
      free(m);
      if (jpg && x.profile) {
        Buf c = { 0 };
        icc_rgb(&c, x.profile);
        jpg_icc(&b, &c);
        free(c.p);
      }
    }
  } else {
    snprintf(err, cap, "保存できる形式は bph、psd、png、jpg、tif、bmp、tga です。");
    return 0;
  }
  if (!ok || !b.n) snprintf(err, cap, "画像を作れませんでした。");
  else if (!(ok = file_write(path, b.p, b.n))) snprintf(err, cap, "ファイルに書き込めません。");
  free(b.p);
  return ok;
}
int doc_save(Doc *d, const char *path, int quality, char *err, size_t cap) {
  return doc_export(d, path, quality, 0, PF_SRGB, err, cap);
}
#endif
