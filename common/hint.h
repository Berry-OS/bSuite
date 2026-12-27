/* hint.h: sharp text at screen sizes. Moves the horizontal strokes of an outline onto whole pixels: the baseline, the
 * height of small letters and of capitals, and every bar in between. Widths and advances stay as they are.
 * Needs stb_truetype.h. */
#ifndef HINT_H
#define HINT_H
#include <math.h>

typedef struct {
  float y, a, b;                       /* height, and the horizontal extent */
  int top, mate;
} HEdge;
typedef struct {
  float y, to;
} HFix;

/* Keeps the list sorted; refuses a fix that would squeeze the space to a neighbour below the given share. */
static int hint_fix(HFix *f, int *n, float y, float to, float least) {
  int i = *n, k;
  while (i > 0 && f[i - 1].y > y) i--;
  if (i > 0 && (y - f[i - 1].y < .001f || to - f[i - 1].to < least * (y - f[i - 1].y))) return 0;
  if (i < *n && f[i].to - to < least * (f[i].y - y)) return 0;
  for (k = (*n)++; k > i; k--) f[k] = f[k - 1];
  f[i].y = y;
  f[i].to = to;
  return 1;
}
static float hint_top(const stbtt_fontinfo *f, int ch, float s) {
  int x0, y0, x1, y1, g = stbtt_FindGlyphIndex(f, ch);
  return g && stbtt_GetGlyphBox(f, g, &x0, &y0, &x1, &y1) ? (float)y1 * s : -1;
}
/* v: the n vertices of a glyph; s: pixels per font unit */
static void hint_outline(const stbtt_fontinfo *f, stbtt_vertex *v, int n, float s) {
  enum { MAX = 96 };
  HEdge e[MAX], t;
  HFix fix[MAX * 2];
  float em = s / stbtt_ScaleForMappingEmToPixels(f, 1), zone[4], px = 0, py = 0, area = 0;
  int i, k, m, ne = 0, nf = 0, pass;
  if (em < 6 || em > 120) return;
  for (pass = 0; pass < 2; pass++) for (i = 0; i < n; i++) {
      float X[3], Y[3];
      m = 0;
      if (v[i].type >= STBTT_vcurve) {
        X[m] = v[i].cx * s;
        Y[m++] = v[i].cy * s;
      }
      if (v[i].type == STBTT_vcubic) {
        X[m] = v[i].cx1 * s;
        Y[m++] = v[i].cy1 * s;
      }
      X[m] = v[i].x * s;
      Y[m++] = v[i].y * s;
      for (k = 0; k < m; k++) {
        float dx = X[k] - px, dy = Y[k] - py;
        if (v[i].type != STBTT_vmove) {
          if (!pass) area += px * Y[k] - X[k] * py;
          else if (fabsf(dx) > .03f * em && fabsf(dy) * 14 < fabsf(dx)) {
            float y = (py + Y[k]) / 2, a = px < X[k] ? px : X[k], b = px < X[k] ? X[k] : px;
            int top = (dx > 0) == (area < 0), q;
            for (q = 0; q < ne; q++) if (e[q].top == top && fabsf(e[q].y - y) < .012f * em) break;
            if (q < ne) {
              if (a < e[q].a) e[q].a = a;
              if (b > e[q].b) e[q].b = b;
            }
            else if (ne < MAX) e[ne++] = (HEdge) {
              y, a, b, top, -1
            };
          }
        }
        px = X[k];
        py = Y[k];
      }
    }
  for (i = 1; i < ne; i++) {
    t = e[i];
    for (k = i; k > 0 && e[k - 1].y > t.y; k--) e[k] = e[k - 1];
    e[k] = t;
  }
  for (i = 0; i < ne; i++) if (!e[i].top) for (k = i + 1; k < ne && e[k].y - e[i].y < .2f * em; k++) {      /* a stroke: the nearest upper side over a lower side */
        if (e[k].a >= e[i].b || e[k].b <= e[i].a) continue;
        if (e[k].top && e[k].mate < 0) {
          e[i].mate = k;
          e[k].mate = i;
        }
        break;
      }
  zone[0] = 0;
  zone[1] = hint_top(f, 'x', s);
  zone[2] = hint_top(f, 'H', s);
  zone[3] = hint_top(f, 'b', s);
  for (pass = 0; pass < 2; pass++) for (i = 0; i < ne; i++) {                        /* first what stands on a common height, then the rest */
      float at = 0, w = 0, r;
      int on = 0, mate = e[i].mate;
      for (k = e[i].top ? 1 : 0; k < (e[i].top ? 4 : 1); k++) if (!on && (k == 0 || zone[k] > 0)) {
          float over = e[i].top ? e[i].y - zone[k] : zone[k] - e[i].y;
          if (over > -.006f * em && over < .025f * em) {
            on = 1;
            at = floorf(zone[k] + .5f);
            if (over > .5f) at += e[i].top ? floorf(over + .5f) : -floorf(over + .5f);
          }
        }
      if (mate >= 0) {
        w = fabsf(e[mate].y - e[i].y);
        r = w < 1 ? 1 : floorf(w + .5f);
      }
      else r = 0;
      if (!pass && on) {
        if (hint_fix(fix, &nf, e[i].y, at, 0) && mate >= 0) hint_fix(fix, &nf, e[mate].y, e[i].top ? at - r : at + r, 0);
      }
      else if (pass && mate > i) {
        int old = nf;
        for (k = 0; k < nf; k++) if (fix[k].y == e[i].y || fix[k].y == e[mate].y) break;
        if (k < nf) continue;
        at = floorf((e[i].y + e[mate].y - r) / 2 + .5f);
        HFix keep[MAX * 2];
        for (k = 0; k < nf; k++) keep[k] = fix[k];
        if (!hint_fix(fix, &nf, e[i].y, at, .6f) || !hint_fix(fix, &nf, e[mate].y, at + r, .6f)) {
          for (k = 0; k < old; k++) fix[k] = keep[k];
          nf = old;
        }
      }
    }
  if (!nf) return;
#define HINT_Y(c) do { \
    float y = (float)(c) * s; \
    for (k = 0; k < nf && fix[k].y < y; k++) {} \
    y = k == 0 ? y + fix[0].to - fix[0].y : k == nf ? y + fix[nf - 1].to - fix[nf - 1].y : \
        fix[k - 1].to + (y - fix[k - 1].y) * (fix[k].to - fix[k - 1].to) / (fix[k].y - fix[k - 1].y); \
    (c) = (stbtt_vertex_type)floorf(y / s + .5f); \
  } while (0)
  for (i = 0; i < n; i++) {
    HINT_Y(v[i].y);
    if (v[i].type >= STBTT_vcurve) HINT_Y(v[i].cy);
    if (v[i].type == STBTT_vcubic) HINT_Y(v[i].cy1);
  }
#undef HINT_Y
}
#endif
