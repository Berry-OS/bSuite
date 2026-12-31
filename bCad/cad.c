/*
 * bCad
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * cad.c - solids (closed triangle meshes that keep track of the surfaces they came from), sketches
 * with a constraint solver, the feature list, and files.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cad.h"
#include "../common/tr.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "../common/image.h"
#include "../common/stb.h"
#define qsort(p, n, size, cmp) do { if ((n) > 1) qsort(p, n, size, cmp); } while (0)      /* an empty list may be NULL */

/* the same as in the library, but without a call: they are asked millions of times */
static inline double max_(double a, double b) { return a > b || b != b ? a : b; }
static inline double min_(double a, double b) { return a < b || b != b ? a : b; }
#define fmax(a, b) max_(a, b)
#define fmin(a, b) min_(a, b)

/* the 3D formats of other programs; each header stands on its own */
#include "../common/cats_stl.h"
#include "../common/cats_obj.h"
#include "../common/cats_ply.h"
#include "../common/cats_off.h"
#include "../common/cats_3mf.h"
#include "../common/cats_gltf.h"
#include "../common/cats_fbx.h"
#include "../common/cats_dae.h"
#include "../common/cats_3ds.h"
#include "../common/cats_blend.h"

/* ── basics ────────────────────────────────────────────────────────── */
#include "../common/buf.h"
#include "../common/text.h"
static void *xdup(const void *p, size_t n) {
  void *q = xalloc(n);
  if (n) memcpy(q, p, n);
  return q;
}
static char *sdup(const char *s) {
  return xdup(s, strlen(s) + 1);
}
/* room for one more element of an array whose length n is kept outside: grows at powers of two */
#define GROW(p, n) do { if (!((n) & ((n) - 1))) (p) = xrealloc((p), sizeof *(p) * (size_t)((n) ? (n) * 2 : 1)); } while (0)
#define PUSH(p, n, ...) do { GROW(p, n); (p)[(n)++] = (__VA_ARGS__); } while (0)
static int ext_is(const char *p, const char *x) {
  const char *e = path_ext(p);
  for (; *e && *x; e++, x++) if (tolower((unsigned char)*e) != *x) return 0;
  return !*e && !*x;
}
/* Meshes of other programs, by the end of the file name.  b3D reads and writes them with this as well. */
static const struct {
  const char *ext;
  int (*read)(const uint8_t *, size_t, const cats_scene_io *, cats_scene *), (*write)(const cats_scene *, const cats_scene_io *, uint8_t **, size_t *);
} mesh_fmt[] = {
  { "stl", cats_stl_decode, cats_stl_encode }, { "obj", cats_obj_decode, cats_obj_encode }, { "ply", cats_ply_decode, cats_ply_encode }, { "off", cats_off_decode, cats_off_encode }, { "3mf", cats_3mf_decode, cats_3mf_encode },
  { "glb", cats_gltf_decode, cats_glb_encode }, { "gltf", cats_gltf_decode, cats_gltf_encode }, { "fbx", cats_fbx_decode, cats_fbx_encode }, { "dae", cats_dae_decode, cats_dae_encode }, { "3ds", cats_3ds_decode, NULL }, { "blend", cats_blend_decode, cats_blend_encode }
};
static int mesh_format(const char *path, int write) {        /* its place in the list, or -1 */
  int i;
  for (i = 0; i < COUNT(mesh_fmt); i++) if (ext_is(path, mesh_fmt[i].ext) && (!write || mesh_fmt[i].write)) return i;
  return -1;
}
static char *mesh_beside(const char *model, const char *name) {          /* the path of a file that a model names */
  const char *a = strrchr(model, '/'), *b = strrchr(model, '\\');
  size_t n = (a = MAX(a, b)) ? (size_t)(a - model) + 1 : 0;
  char *o;
  if (*name == '/' || (*name && name[1] == ':')) n = 0;
  o = xalloc(n + strlen(name) + 1);
  memcpy(o, model, n), strcpy(o + n, name);
  return o;
}
static uint8_t *mesh_io_read(void *u, const char *name, size_t *n) {
  char *p = mesh_beside(u, name);
  uint8_t *b = file_read(p, n);
  free(p);
  return b;
}
static int mesh_io_write(void *u, const char *name, const void *b, size_t n) {
  char *p = mesh_beside(u, name);
  int ok = file_write(p, b, n);
  free(p);
  return ok;
}
static cats_scene_io mesh_io(const char *path, char stem[256]) {
  const char *a = strrchr(path, '/'), *b = strrchr(path, '\\'), *e;
  cats_scene_io io = { (void *)path, stem, mesh_io_read, mesh_io_write };
  a = (a = MAX(a, b)) ? a + 1 : path, e = strrchr(a, '.');
  cats__name(stem, 256, a, e && e > a ? (size_t)(e - a) : strlen(a));
  return io;
}
static int mesh_load(const char *path, const unsigned char *b, size_t n, cats_scene *s, char *err, size_t cap_) {
  char stem[256];
  cats_scene_io io = mesh_io(path, stem);
  int k = mesh_format(path, 0), rc = k < 0 ? CATS_ERR_ARG : mesh_fmt[k].read(b, n, &io, s);
  if (rc) snprintf(err, cap_, rc == CATS_ERR_NOMEM ? _("Out of memory") : rc == CATS_ERR_FORMAT ? _("This does not seem to be a %s file") : rc == CATS_ERR_UNSUPPORTED ? _("This %s file uses a compression or feature that is not supported") : _("The %s file seems to be damaged"), k < 0 ? "" : mesh_fmt[k].ext);
  return !rc;
}
static int mesh_save(const char *path, const cats_scene *s, char *err, size_t cap_) {
  char stem[256];
  cats_scene_io io = mesh_io(path, stem);
  int k = mesh_format(path, 1), ok;
  uint8_t *o = NULL;
  size_t n = 0;
  if (k < 0 || mesh_fmt[k].write(s, &io, &o, &n)) {
    snprintf(err, cap_, _("Could not export"));
    return 0;
  }
  if (!(ok = file_write(path, o, n))) snprintf(err, cap_, _("Cannot write %s"), path);
  free(o);
  return ok;
}

Frame frame_of(V3 o, V3 n) {
  Frame f;
  f.o = o;
  f.z = vnorm(n);
  if (fabs(f.z.z) > .9999) {
    f.x = v3(1, 0, 0);
    f.y = vcross(f.z, f.x);
  }
  else {                                                     /* x stays level, so sketches on walls stand upright */
    f.x = vnorm(vcross(v3(0, 0, 1), f.z));
    f.y = vcross(f.z, f.x);
  }
  f.x = vnorm(vcross(f.y, f.z));
  return f;
}
Mat mat_id(void) {
  Mat m = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } };
  return m;
}
Mat mat_mul(const Mat *a, const Mat *b) {
  Mat r;
  int i, j;
  for (i = 0; i < 3; i++) for (j = 0; j < 4; j++) r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j] + (j == 3 ? a->m[i][3] : 0);
  return r;
}
V3 mat_dir(const Mat *m, V3 p) {
  return v3(m->m[0][0] * p.x + m->m[0][1] * p.y + m->m[0][2] * p.z, m->m[1][0] * p.x + m->m[1][1] * p.y + m->m[1][2] * p.z, m->m[2][0] * p.x + m->m[2][1] * p.y + m->m[2][2] * p.z);
}
V3 mat_pt(const Mat *m, V3 p) {
  return vadd(mat_dir(m, p), v3(m->m[0][3], m->m[1][3], m->m[2][3]));
}
static double sin_deg(double a) {                            /* exact at the quarter turns */
  a = fmod(a, 360);
  return a == 0 || fabs(a) == 180 ? 0 : a == 90 || a == -270 ? 1 : a == 270 || a == -90 ? -1 : sin(a * DEG);
}
Mat mat_rot(V3 o, V3 ax, double deg) {
  double c = sin_deg(deg + 90), s = sin_deg(deg), k = 1 - c;
  Mat m = mat_id();
  V3 t;
  ax = vnorm(ax);
  m.m[0][0] = c + ax.x * ax.x * k, m.m[0][1] = ax.x * ax.y * k - ax.z * s, m.m[0][2] = ax.x * ax.z * k + ax.y * s;
  m.m[1][0] = ax.y * ax.x * k + ax.z * s, m.m[1][1] = c + ax.y * ax.y * k, m.m[1][2] = ax.y * ax.z * k - ax.x * s;
  m.m[2][0] = ax.z * ax.x * k - ax.y * s, m.m[2][1] = ax.z * ax.y * k + ax.x * s, m.m[2][2] = c + ax.z * ax.z * k;
  t = vsub(o, mat_dir(&m, o));
  m.m[0][3] = t.x, m.m[1][3] = t.y, m.m[2][3] = t.z;
  return m;
}
static double mat_det(const Mat *m) {
  return vdot(v3(m->m[0][0], m->m[0][1], m->m[0][2]), vcross(v3(m->m[1][0], m->m[1][1], m->m[1][2]), v3(m->m[2][0], m->m[2][1], m->m[2][2])));
}

/* ── boxes, bounding volume tree, rays ─────────────────────────────── */
#define EPS  1e-6                                            /* on a plane */
#define WELD 3e-6                                            /* the same point */
typedef struct Bvh {
  struct Node { V3 lo, hi; int a, n; } *nd;                  /* n: triangles from a in idx; 0: children a, a + 1 */
  int *idx, cnt;
} Bvh;
static V3 vmin(V3 a, V3 b) {
  return v3(fmin(a.x, b.x), fmin(a.y, b.y), fmin(a.z, b.z));
}
static V3 vmax(V3 a, V3 b) {
  return v3(fmax(a.x, b.x), fmax(a.y, b.y), fmax(a.z, b.z));
}
static double vget(V3 a, int k) {
  return k == 0 ? a.x : k == 1 ? a.y : a.z;
}
static int box_hit(V3 al, V3 ah, V3 bl, V3 bh, double e) {
  return al.x <= bh.x + e && bl.x <= ah.x + e && al.y <= bh.y + e && bl.y <= ah.y + e && al.z <= bh.z + e && bl.z <= ah.z + e;
}
static const V3 *g_sortc;
static int g_sortk;
static int cmp_axis(const void *a, const void *b) {
  double x = vget(g_sortc[*(const int *)a], g_sortk), y = vget(g_sortc[*(const int *)b], g_sortk);
  return x < y ? -1 : x > y;
}
static Bvh *bvh_of(Mesh *m) {
  Bvh *b = m->bvh;
  V3 *c;
  int i, k, st[64], sp = 0;
  if (b) return b;
  b = m->bvh = xalloc(sizeof *b);
  b->nd = xalloc(sizeof *b->nd * (size_t)(m->nt * 2 + 2));
  b->idx = xalloc(sizeof(int) * (size_t)(m->nt + 1));
  c = xalloc(sizeof *c * (size_t)(m->nt + 1));
  for (i = 0; i < m->nt; i++) {
    b->idx[i] = i;
    c[i] = vadd(vadd(m->v[m->t[i].v[0]], m->v[m->t[i].v[1]]), m->v[m->t[i].v[2]]);
  }
  b->nd[0].a = 0;
  b->nd[0].n = m->nt;
  b->cnt = 1;
  st[sp++] = 0;
  while (sp) {
    struct Node *n = &b->nd[st[--sp]];
    int a = n->a, cnt = n->n, half = cnt / 2;
    V3 cl = v3(1e300, 1e300, 1e300), ch = vmul(cl, -1), d;
    n->lo = cl;
    n->hi = ch;
    for (i = a; i < a + cnt; i++) {
      for (k = 0; k < 3; k++) {
        n->lo = vmin(n->lo, m->v[m->t[b->idx[i]].v[k]]);
        n->hi = vmax(n->hi, m->v[m->t[b->idx[i]].v[k]]);
      }
      cl = vmin(cl, c[b->idx[i]]);
      ch = vmax(ch, c[b->idx[i]]);
    }
    if (cnt <= 4) continue;
    d = vsub(ch, cl);
    g_sortk = d.x >= d.y && d.x >= d.z ? 0 : d.y >= d.z ? 1 : 2;
    g_sortc = c;
    qsort(b->idx + a, (size_t)cnt, sizeof(int), cmp_axis);
    n->a = b->cnt;
    n->n = 0;
    b->nd[b->cnt].a = a;
    b->nd[b->cnt].n = half;
    b->nd[b->cnt + 1].a = a + half;
    b->nd[b->cnt + 1].n = cnt - half;
    st[sp++] = b->cnt;
    st[sp++] = b->cnt + 1;
    b->cnt += 2;
  }
  free(c);
  return b;
}
static int bvh_box(Mesh *m, V3 lo, V3 hi, int **out, int *cap) {
  Bvh *b = bvh_of(m);
  int st[128], sp = 0, n = 0, i;
  if (!m->nt) return 0;
  st[sp++] = 0;
  while (sp) {
    const struct Node *d = &b->nd[st[--sp]];
    if (!box_hit(lo, hi, d->lo, d->hi, EPS)) continue;
    if (!d->n) {
      st[sp++] = d->a;
      st[sp++] = d->a + 1;
      continue;
    }
    for (i = d->a; i < d->a + d->n; i++) {
      const int *v = m->t[b->idx[i]].v;
      V3 l = vmin(vmin(m->v[v[0]], m->v[v[1]]), m->v[v[2]]), h = vmax(vmax(m->v[v[0]], m->v[v[1]]), m->v[v[2]]);
      if (!box_hit(lo, hi, l, h, EPS)) continue;
      if (n == *cap) *out = xrealloc(*out, sizeof(int) * (size_t)(*cap = *cap * 2 + 32));
      (*out)[n++] = b->idx[i];
    }
  }
  return n;
}
/* every: count the crossings (sign by direction) instead of finding the first; -1000 when a hit is too close to an edge to tell */
static double ray(Mesh *m, V3 o, V3 d, double tmin, int *tri, int *every) {
  Bvh *b = bvh_of(m);
  int st[128], sp = 0, i;
  double best = 1e300;
  if (tri) *tri = -1;
  if (every) *every = 0;
  if (!m->nt) return -1;
  st[sp++] = 0;
  while (sp) {
    const struct Node *n = &b->nd[st[--sp]];
    double t0 = tmin, t1 = best;
    int k;
    for (k = 0; k < 3; k++) {
      double p = vget(o, k), q = vget(d, k), l = vget(n->lo, k) - EPS, h = vget(n->hi, k) + EPS, a, c;
      if (fabs(q) < 1e-14) {
        if (p < l || p > h) t0 = 1e301;
        continue;
      }
      a = (l - p) / q;
      c = (h - p) / q;
      t0 = fmax(t0, fmin(a, c));
      t1 = fmin(t1, fmax(a, c));
    }
    if (t0 > t1) continue;
    if (!n->n) {
      st[sp++] = n->a;
      st[sp++] = n->a + 1;
      continue;
    }
    for (i = n->a; i < n->a + n->n; i++) {
      const int *v = m->t[b->idx[i]].v;
      V3 e1 = vsub(m->v[v[1]], m->v[v[0]]), e2 = vsub(m->v[v[2]], m->v[v[0]]), p = vcross(d, e2), s = vsub(o, m->v[v[0]]), q;
      double det = vdot(e1, p), u, w, t, big = vlen(e1) * vlen(e2);
      if (fabs(det) < 1e-9 * big) {
        if (every && big > 0) {                              /* edge-on: harmless unless the ray runs through it */
          V3 nn = vnorm(vcross(e1, e2));
          if (fabs(vdot(nn, s)) < 1e-5) {
            *every = -1000;
            return -1;
          }
        }
        continue;
      }
      u = vdot(s, p) / det;
      q = vcross(s, e1);
      w = vdot(d, q) / det;
      t = vdot(e2, q) / det;
      if (every) {
        if (t < tmin) continue;
        if (u < -1e-7 || w < -1e-7 || u + w > 1 + 1e-7) continue;
        if (u < 1e-7 || w < 1e-7 || u + w > 1 - 1e-7) {
          *every = -1000;
          return -1;
        }
        *every += det > 0 ? -1 : 1;
        continue;
      }
      if (u < -1e-9 || w < -1e-9 || u + w > 1 + 1e-9 || t < tmin || t >= best) continue;
      best = t;
      if (tri) *tri = b->idx[i];
    }
  }
  return best < 1e300 ? best : -1;
}
double mesh_ray(Mesh *m, V3 o, V3 d, double tmin, int *tri) {
  return ray(m, o, d, tmin, tri, NULL);
}
int mesh_inside(Mesh *m, V3 p) {
  static const V3 dir[] = { { .5377, .2731, .7977 }, { -.3319, .8127, .4789 }, { .7741, -.6013, .1987 }, { -.1931, -.4457, -.8741 }, { .1259, .9137, -.3863 }, { -.8803, .1213, -.4587 } };
  double w = 0;
  int i, n;
  if (!box_hit(p, p, m->lo, m->hi, 0)) return 0;
  for (i = 0; i < COUNT(dir); i++) {
    ray(m, p, dir[i], 0, NULL, &n);
    if (n != -1000) return n > 0;
  }
  for (i = 0; i < m->nt; i++) {                              /* the solid angle has no special cases */
    V3 a = vsub(m->v[m->t[i].v[0]], p), b = vsub(m->v[m->t[i].v[1]], p), c = vsub(m->v[m->t[i].v[2]], p);
    double x = vlen(a), y = vlen(b), z = vlen(c);
    w += atan2(vdot(a, vcross(b, c)), x * y * z + vdot(a, b) * z + vdot(b, c) * x + vdot(c, a) * y);
  }
  return w > M_PI;                                           /* 2 pi inside, 0 outside */
}

/* ── polygons to triangles ─────────────────────────────────────────── */
static double orient(V2 a, V2 b, V2 c) {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
static int same2(V2 a, V2 b) {
  return a.x == b.x && a.y == b.y;
}
typedef struct { int i, prev, next, ear; double q; } EN;
static double tri_q(V2 a, V2 b, V2 c) {                      /* shape: 0 flat, 1 equilateral */
  double l = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (c.x - b.x) * (c.x - b.x) + (c.y - b.y) * (c.y - b.y) + (a.x - c.x) * (a.x - c.x) + (a.y - c.y) * (a.y - c.y);
  return l > 0 ? orient(a, b, c) * 3.4641016 / l : 0;
}
static void ear_test(const V2 *p, EN *n, int k) {
  V2 a = p[n[n[k].prev].i], b = p[n[k].i], c = p[n[n[k].next].i];
  int j;
  n[k].q = tri_q(a, b, c);
  n[k].ear = n[k].q > 1e-7;
  if (!n[k].ear) return;
  for (j = n[n[k].next].next; j != n[k].prev; j = n[j].next) {
    V2 q = p[n[j].i];
    if (same2(q, a) || same2(q, b) || same2(q, c)) continue;
    if (orient(a, b, q) >= 0 && orient(b, c, q) >= 0 && orient(c, a, q) >= -1e-12 * fabs(orient(a, b, c)) && orient(p[n[n[j].prev].i], q, p[n[n[j].next].i]) <= 1e-12) {
      n[k].ear = 0;
      return;
    }
  }
}
static int locally_inside(const V2 *p, const EN *n, int a, V2 b) {
  V2 A = p[n[a].i], P = p[n[n[a].prev].i], N = p[n[n[a].next].i];
  return orient(P, A, N) > 0 ? orient(A, b, N) <= 0 && orient(A, P, b) <= 0 : orient(A, b, P) > 0 || orient(A, N, b) > 0;
}
typedef struct { uint64_t k; int v; } HE;                    /* directed edge -> triangle corner */
typedef struct { HE *h; size_t cap; } HMap;
static uint64_t ekey(int a, int b) {
  return (uint64_t)(uint32_t)a << 32 | (uint32_t)b;
}
static HMap hm_new(int n) {
  HMap m;
  m.cap = 16;
  while (m.cap < (size_t)n * 2) m.cap *= 2;
  m.h = xalloc(sizeof *m.h * m.cap);
  return m;
}
static size_t hm_slot(const HMap *m, uint64_t k) {
  uint64_t x = (k + 1) * 0x9E3779B97F4A7C15ull;
  size_t i = (size_t)(x ^ x >> 29) & (m->cap - 1);
  while (m->h[i].k && m->h[i].k != k + 1) i = (i + 1) & (m->cap - 1);
  return i;
}
static void hm_put(HMap *m, uint64_t k, int v) {
  size_t i = hm_slot(m, k);
  m->h[i].k = k + 1;
  m->h[i].v = v;
}
static int hm_get(const HMap *m, uint64_t k) {
  size_t i = hm_slot(m, k);
  return m->h[i].k ? m->h[i].v : -1;
}
static void flips(const V2 *p, int (*t)[3], int nt) {        /* better shapes, and no flat ones where that is possible */
  HMap m = hm_new(nt * 16);
  int pass, i, k, any = 1, dup = 0;
  for (i = 0; i < nt; i++) for (k = 0; k < 3; k++) {
      if (hm_get(&m, ekey(t[i][k], t[i][(k + 1) % 3])) >= 0) dup = 1;
      hm_put(&m, ekey(t[i][k], t[i][(k + 1) % 3]), i * 3 + k);
    }
  for (pass = 0; pass < 30 && any && !dup; pass++) {
    int left = nt * 6;
    any = 0;
    for (i = 0; i < nt; i++) for (k = 0; k < 3; k++) {
        int a = t[i][k], b = t[i][(k + 1) % 3], c = t[i][(k + 2) % 3], o = hm_get(&m, ekey(b, a)), j, d;
        double was, now;
        if (o < 0) continue;
        j = o / 3;
        d = t[j][(o % 3 + 2) % 3];
        if (j == i || c == d || t[j][o % 3] != b || t[j][(o % 3 + 1) % 3] != a || left-- < 0) continue;
        was = fmin(tri_q(p[a], p[b], p[c]), tri_q(p[b], p[a], p[d]));
        now = fmin(tri_q(p[a], p[d], p[c]), tri_q(p[d], p[b], p[c]));
        if (now <= was + 1e-9 || now <= 1e-9) continue;
        if ((o = hm_get(&m, ekey(c, d))) >= 0 && t[o / 3][o % 3] == c && t[o / 3][(o % 3 + 1) % 3] == d) continue;
        if ((o = hm_get(&m, ekey(d, c))) >= 0 && t[o / 3][o % 3] == d && t[o / 3][(o % 3 + 1) % 3] == c) continue;
        t[i][0] = a, t[i][1] = d, t[i][2] = c;
        t[j][0] = d, t[j][1] = b, t[j][2] = c;
        hm_put(&m, ekey(a, d), i * 3), hm_put(&m, ekey(d, c), i * 3 + 1), hm_put(&m, ekey(c, a), i * 3 + 2);
        hm_put(&m, ekey(d, b), j * 3), hm_put(&m, ekey(b, c), j * 3 + 1), hm_put(&m, ekey(c, d), j * 3 + 2);
        any = 1;
        k = -1;
      }
    {                                                        /* the table only grows: start over with the live edges */
      memset(m.h, 0, sizeof *m.h * m.cap);
      for (i = 0; i < nt; i++) for (k = 0; k < 3; k++) hm_put(&m, ekey(t[i][k], t[i][(k + 1) % 3]), i * 3 + k);
    }
  }
  free(m.h);
}
typedef struct { double x, y; int k; } HQ;
static int cmp_hq(const void *a, const void *b) {
  const HQ *x = a, *y = b;
  return x->x < y->x ? -1 : x->x > y->x ? 1 : x->y < y->y ? -1 : x->y > y->y;
}
/* Loop 0 is the outline, the others are holes; any direction.  Every point is used, also those on a straight line. */
int triangulate(const V2 *p, const int *ln, int loops, int (**out)[3]) {
  int total = 0, i, j, k, l, nn = 0, start = 0, left, nt = 0;
  EN *n;
  HQ *hq;
  int (*t)[3];
  for (l = 0; l < loops; l++) total += ln[l];
  *out = NULL;
  if (loops < 1 || ln[0] < 3) return 0;
  n = xalloc(sizeof *n * (size_t)(total + loops * 2 + 4));
  hq = xalloc(sizeof *hq * (size_t)(loops + 1));
  t = xalloc(sizeof *t * (size_t)(total + loops * 2 + 4));
  for (l = 0, k = 0; l < loops; l++) {
    double a = 0;
    int low = nn;
    for (i = 0; i < ln[l]; i++) {
      V2 u = p[k + i], w = p[k + (i + 1) % ln[l]];
      a += u.x * w.y - u.y * w.x;
    }
    for (i = 0; i < ln[l]; i++) {
      j = (a > 0) == (l == 0) ? i : ln[l] - 1 - i;
      n[nn + i].i = k + j;
      n[nn + i].prev = nn + (i + ln[l] - 1) % ln[l];
      n[nn + i].next = nn + (i + 1) % ln[l];
      if (p[k + j].x < p[n[low].i].x || (p[k + j].x == p[n[low].i].x && p[k + j].y < p[n[low].i].y)) low = nn + i;
    }
    if (l) hq[l - 1] = (HQ) { p[n[low].i].x, p[n[low].i].y, low };
    nn += ln[l];
    k += ln[l];
  }
  qsort(hq, (size_t)(loops - 1), sizeof *hq, cmp_hq);
  for (l = 0; l < loops - 1; l++) {                          /* join each hole to the outline on its left */
    int h = hq[l].k, m = -1, q = start;
    double hx = hq[l].x, hy = hq[l].y, qx = -1e300;
    do {
      V2 a = p[n[q].i], b = p[n[n[q].next].i];
      if (hy <= a.y && hy >= b.y && a.y != b.y) {
        double x = a.x + (hy - a.y) * (b.x - a.x) / (b.y - a.y);
        if (x <= hx && x > qx) {
          qx = x;
          m = a.x < b.x ? q : n[q].next;
          if (x == hx) break;
        }
      }
      q = n[q].next;
    } while (q != start);
    if (m < 0) continue;
    if (qx != hx) {
      int stop = m;
      V2 M = p[n[m].i], A = v2(hy < M.y ? hx : qx, hy), C = v2(hy < M.y ? qx : hx, hy);
      double tmin = 1e300;
      q = m;
      do {
        V2 P = p[n[q].i];
        if (hx >= P.x && P.x >= M.x && hx != P.x) {
          double o1 = orient(A, M, P), o2 = orient(M, C, P), o3 = orient(C, A, P);
          if ((o1 >= 0 && o2 >= 0 && o3 >= 0) || (o1 <= 0 && o2 <= 0 && o3 <= 0)) {
            double tn = fabs(hy - P.y) / (hx - P.x);
            if (locally_inside(p, n, q, v2(hx, hy)) && (tn < tmin || (tn == tmin && P.x > p[n[m].i].x))) {
              m = q;
              tmin = tn;
            }
          }
        }
        q = n[q].next;
      } while (q != stop);
    }
    {
      int a2 = nn++, b2 = nn++, an = n[m].next, bp = n[h].prev;
      n[a2].i = n[m].i;
      n[b2].i = n[h].i;
      n[m].next = h, n[h].prev = m;
      n[a2].next = an, n[an].prev = a2;
      n[b2].next = a2, n[a2].prev = b2;
      n[bp].next = b2, n[b2].prev = bp;
    }
  }
  left = 0;
  i = start;
  do {
    ear_test(p, n, i);
    left++;
    i = n[i].next;
  } while (i != start);
  while (left > 2) {
    int best = -1, flat = -1, any = start;
    double bq = 0, fq = 1e300;
    i = start;
    do {
      if (n[i].ear && n[i].q > bq) {
        bq = n[i].q;
        best = i;
      }
      if (fabs(n[i].q) < fq) {
        fq = fabs(n[i].q);
        flat = i;
      }
      i = n[i].next;
    } while (i != start);
    if (best < 0) best = flat >= 0 ? flat : any;
    t[nt][0] = n[n[best].prev].i;
    t[nt][1] = n[best].i;
    t[nt][2] = n[n[best].next].i;
    if (t[nt][0] != t[nt][1] && t[nt][1] != t[nt][2] && t[nt][0] != t[nt][2]) nt++;
    i = n[best].prev;
    j = n[best].next;
    n[i].next = j;
    n[j].prev = i;
    start = i;
    left--;
    if (left > 2) {
      ear_test(p, n, i);
      ear_test(p, n, j);
    }
  }
  if (nt > 1) flips(p, t, nt);
  free(n);
  free(hq);
  *out = t;
  return nt;
}

/* ── meshes ────────────────────────────────────────────────────────── */
Mesh *mesh_ref(Mesh *m) {
  if (m) m->ref++;
  return m;
}
static void topo_free(Topo *t) {
  int i;
  if (!t) return;
  for (i = 0; i < t->ne; i++) free(t->e[i].v);
  free(t->e);
  free(t->f);
  free(t->face);
  free(t->nrm);
  free(t);
}
void mesh_free(Mesh *m) {
  if (!m || --m->ref > 0) return;
  topo_free(m->topo);
  if (m->bvh) {
    free(m->bvh->nd);
    free(m->bvh->idx);
    free(m->bvh);
  }
  free(m->v);
  free(m->t);
  free(m->s);
  free(m);
}
static V3 tri_cross(const Mesh *m, int i) {
  const int *v = m->t[i].v;
  return vcross(vsub(m->v[v[1]], m->v[v[0]]), vsub(m->v[v[2]], m->v[v[0]]));
}
static HMap edge_map(const Mesh *m) {
  HMap h = hm_new(m->nt * 3 + 1);
  int i, k;
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) hm_put(&h, ekey(m->t[i].v[k], m->t[i].v[(k + 1) % 3]), i * 3 + k);
  return h;
}
typedef struct { int a, b, g; } DE;                          /* a directed edge of a piece */
static int cmp_de(const void *x, const void *y) {
  const DE *p = x, *q = y;
  int a = MIN(p->a, p->b), b = MIN(q->a, q->b);
  if (a != b) return a < b ? -1 : 1;
  a = MAX(p->a, p->b), b = MAX(q->a, q->b);
  if (a != b) return a < b ? -1 : 1;
  return p->g < q->g ? -1 : p->g > q->g ? 1 : (p->a > p->b) - (q->a > q->b);
}
static void mesh_close(Mesh *m) {                            /* bounds and the number of unmatched edges */
  DE *e = xalloc(sizeof *e * (size_t)(m->nt * 3 + 1));
  int i, k, n = 0;
  m->lo = v3(1e300, 1e300, 1e300);
  m->hi = vmul(m->lo, -1);
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      e[n++] = (DE) { m->t[i].v[k], m->t[i].v[(k + 1) % 3], 0 };
      m->lo = vmin(m->lo, m->v[m->t[i].v[k]]);
      m->hi = vmax(m->hi, m->v[m->t[i].v[k]]);
    }
  if (!m->nt) m->lo = m->hi = v3(0, 0, 0);
  qsort(e, (size_t)n, sizeof *e, cmp_de);
  m->open = 0;
  for (i = 0; i < n; i = k) {
    int net = 0;
    for (k = i; k < n && MIN(e[k].a, e[k].b) == MIN(e[i].a, e[i].b) && MAX(e[k].a, e[k].b) == MAX(e[i].a, e[i].b); k++) net += e[k].a < e[k].b ? 1 : -1;
    m->open += abs(net);
  }
  free(e);
}
static int uf_find(int *u, int i) {
  while (u[i] != i) i = u[i] = u[u[i]];
  return i;
}
/* Points closer than WELD become one. */
static int *weld(const V3 *v, int n, V3 **out, int *nout) {
  int *map = xalloc(sizeof(int) * (size_t)(n + 1)), *head, *link, i, cnt = 0;
  size_t cap = 64;
  V3 *o = xalloc(sizeof *o * (size_t)(n + 1));
  double cell = WELD * 8;
  while (cap < (size_t)n * 2) cap *= 2;
  head = xalloc(sizeof(int) * cap);
  link = xalloc(sizeof(int) * (size_t)(n + 1));
  for (i = 0; i < n; i++) {
    int64_t c[3], lo[3], hi[3], x, y, z;
    int k, hit = -1;
    double p[3];
    p[0] = v[i].x, p[1] = v[i].y, p[2] = v[i].z;
    for (k = 0; k < 3; k++) {
      c[k] = (int64_t)floor(p[k] / cell);
      lo[k] = (int64_t)floor((p[k] - WELD) / cell);
      hi[k] = (int64_t)floor((p[k] + WELD) / cell);
    }
#define CELL(x, y, z) ((size_t)(((uint64_t)(x) * 73856093u ^ (uint64_t)(y) * 19349663u ^ (uint64_t)(z) * 83492791u) * 0x9E3779B97F4A7C15ull >> 20) & (cap - 1))
    for (x = lo[0]; x <= hi[0] && hit < 0; x++) for (y = lo[1]; y <= hi[1] && hit < 0; y++) for (z = lo[2]; z <= hi[2] && hit < 0; z++) {
          int q;
          for (q = head[CELL(x, y, z)]; q; q = link[q - 1]) if (vdist(o[q - 1], v[i]) < WELD) {
              hit = q - 1;
              break;
            }
        }
    if (hit < 0) {
      size_t h = CELL(c[0], c[1], c[2]);
      o[cnt] = v[i];
      link[cnt] = head[h];
      head[h] = ++cnt;
      hit = cnt - 1;
    }
    map[i] = hit;
  }
  free(head);
  free(link);
  *out = o;
  *nout = cnt;
  return map;
}
static void mesh_groups(Mesh *m) {                           /* flat connected pieces of one surface */
  HMap h = edge_map(m);
  int *u = xalloc(sizeof(int) * (size_t)(m->nt + 1)), i, k, n = 0;
  V3 *nn = xalloc(sizeof *nn * (size_t)(m->nt + 1));
  for (i = 0; i < m->nt; i++) {
    u[i] = i;
    nn[i] = vnorm(tri_cross(m, i));
  }
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      int o = hm_get(&h, ekey(m->t[i].v[(k + 1) % 3], m->t[i].v[k]));
      if (o < 0) continue;
      o /= 3;
      if (m->t[o].s == m->t[i].s && vdot(nn[o], nn[i]) > 1 - 1e-11) {
        V3 c = m->v[m->t[i].v[0]];
        int q, flat = 1;
        for (q = 0; q < 3; q++) if (fabs(vdot(nn[i], vsub(m->v[m->t[o].v[q]], c))) > EPS * .2) flat = 0;
        if (flat) u[uf_find(u, o)] = uf_find(u, i);
      }
    }
  for (i = 0; i < m->nt; i++) if (uf_find(u, i) == i) m->t[i].g = n++;
  for (i = 0; i < m->nt; i++) m->t[i].g = m->t[uf_find(u, i)].g;
  free(h.h);
  free(u);
  free(nn);
}
static double mesh_vol(const Mesh *m) {
  double v = 0;
  int i;
  for (i = 0; i < m->nt; i++) v += vdot(vsub(m->v[m->t[i].v[0]], m->lo), vcross(vsub(m->v[m->t[i].v[1]], m->lo), vsub(m->v[m->t[i].v[2]], m->lo)));
  return v / 6;
}
/* the triangles a feature is made of; corners need not be shared */
typedef struct {
  V3 *v;
  Tri *t;
  Surf *s;
  int nv, nt, ns;
} TB;
static int tb_v(TB *b, V3 p) {
  PUSH(b->v, b->nv, p);
  return b->nv - 1;
}
static void tb_t(TB *b, int x, int y, int z, int s) {
  PUSH(b->t, b->nt, (Tri) { { x, y, z }, s, 0 });
}
static void tb_quad(TB *b, int w, int x, int y, int z, int s) {
  tb_t(b, w, x, y, s);
  tb_t(b, w, y, z, s);
}
static int tb_s(TB *b, Surf s) {
  int i;
  for (i = 0; i < b->ns; i++) if (b->s[i].feat == s.feat && b->s[i].sub == s.sub) return i;
  PUSH(b->s, b->ns, s);
  return b->ns - 1;
}
static Surf surf(int kind, uint32_t feat, int sub, V3 o, V3 ax, double r) {
  Surf s = { kind, feat, sub, o, ax, r, 0 };
  return s;
}
static Mesh *tb_mesh(TB *b, int turn) {                      /* turn: make the volume positive */
  Mesh *m = xalloc(sizeof *m);
  int *map, i, n = 0;
  m->ref = 1;
  map = weld(b->v, b->nv, &m->v, &m->nv);
  m->t = xalloc(sizeof *m->t * (size_t)(b->nt + 1));
  for (i = 0; i < b->nt; i++) {
    Tri t = b->t[i];
    t.v[0] = map[t.v[0]], t.v[1] = map[t.v[1]], t.v[2] = map[t.v[2]];
    if (t.v[0] != t.v[1] && t.v[1] != t.v[2] && t.v[0] != t.v[2]) m->t[n++] = t;
  }
  m->nt = n;
  m->s = b->s;
  m->ns = b->ns;
  free(b->v);
  free(b->t);
  free(map);
  memset(b, 0, sizeof *b);
  mesh_close(m);
  if (turn && mesh_vol(m) < 0) for (i = 0; i < m->nt; i++) {
      int k = m->t[i].v[1];
      m->t[i].v[1] = m->t[i].v[2];
      m->t[i].v[2] = k;
    }
  mesh_groups(m);
  return m;
}
Mesh *mesh_xform(const Mesh *a, const Mat *x, int copy) {
  Mesh *m = xalloc(sizeof *m);
  int i, flip = mat_det(x) < 0;
  double k = cbrt(fabs(mat_det(x)));
  *m = *a;
  m->ref = 1;
  m->topo = NULL;
  m->bvh = NULL;
  m->v = xdup(a->v, sizeof *a->v * (size_t)a->nv);
  m->t = xdup(a->t, sizeof *a->t * (size_t)a->nt);
  m->s = xdup(a->s, sizeof *a->s * (size_t)a->ns);
  for (i = 0; i < m->nv; i++) m->v[i] = mat_pt(x, a->v[i]);
  if (flip) for (i = 0; i < m->nt; i++) {
      int q = m->t[i].v[1];
      m->t[i].v[1] = m->t[i].v[2];
      m->t[i].v[2] = q;
    }
  for (i = 0; i < m->ns; i++) {
    Surf *s = &m->s[i];
    s->o = mat_pt(x, s->o);
    s->ax = vnorm(mat_dir(x, s->ax));
    s->r *= k;
    s->r2 *= k;
    if (copy) s->sub += copy * SUB_COPY;
  }
  mesh_close(m);
  return m;
}

/* A k-d tree of points, to find those that lie on an edge. */
typedef struct {
  const V3 *v;
  int *i, n;
} Kd;
static void kd_build(Kd *k, int a, int b, int ax) {
  while (b - a > 1) {
    int m = (a + b) / 2;
    g_sortc = k->v;
    g_sortk = ax;
    qsort(k->i + a, (size_t)(b - a), sizeof(int), cmp_axis);
    kd_build(k, a, m, (ax + 1) % 3);
    a = m + 1;
    ax = (ax + 1) % 3;
  }
}
typedef struct { double t; int v; } OnE;
static int cmp_one(const void *a, const void *b) {
  double x = ((const OnE *)a)->t, y = ((const OnE *)b)->t;
  return x < y ? -1 : x > y;
}
static void kd_on(const Kd *k, int a, int b, int ax, int va, int vb, V3 lo, V3 hi, OnE **out, int *n) {
  while (b > a) {
    int m = (a + b) / 2, v = k->i[m];
    double c = vget(k->v[v], ax);
    if (v != va && v != vb && box_hit(k->v[v], k->v[v], lo, hi, WELD)) {
      V3 d = vsub(k->v[vb], k->v[va]);
      double t = vdot(vsub(k->v[v], k->v[va]), d) / vdot(d, d);
      if (t > 0 && t < 1 && vdist(k->v[v], vmad(k->v[va], d, t)) < WELD) PUSH(*out, *n, (OnE) { t, v });
    }
    if (c >= vget(lo, ax) - WELD) kd_on(k, a, m, (ax + 1) % 3, va, vb, lo, hi, out, n);
    if (c > vget(hi, ax) + WELD) return;
    a = m + 1;
    ax = (ax + 1) % 3;
  }
}
/* the pieces a boolean leaves: convex polygons, each from a flat group of a known surface */
typedef struct {
  V3 *p;
  int *off, *grp, np, n;                                     /* polygon i: points off[i] .. off[i + 1] */
} Frags;
typedef struct { int s; V3 n, o; } Grp;
static void frag_add(Frags *f, const V3 *p, int n, int g, int flip) {
  int i;
  GROW(f->off, f->n);
  GROW(f->grp, f->n);
  f->off[f->n] = f->np;
  f->grp[f->n++] = g;
  for (i = 0; i < n; i++) PUSH(f->p, f->np, p[flip ? n - 1 - i : i]);
}
static int surf_same(const Surf *a, const Surf *b) {         /* the same surface under two names */
  if (a->kind != b->kind) return 0;
  if (a->kind == SF_PLANE) return vdot(a->ax, b->ax) > 1 - 1e-10 && fabs(vdot(a->ax, vsub(a->o, b->o))) < EPS;
  if (a->kind == SF_CYL) return fabs(vdot(a->ax, b->ax)) > 1 - 1e-10 && fabs(a->r - b->r) < EPS && vlen(vcross(a->ax, vsub(a->o, b->o))) < EPS;
  return 0;
}
static int cmp_dg(const void *x, const void *y) {
  const DE *p = x, *q = y;
  return p->g != q->g ? (p->g < q->g ? -1 : 1) : p->a != q->a ? (p->a < q->a ? -1 : 1) : (p->b > q->b) - (p->b < q->b);
}
static double turn(V2 d, V2 e) {                             /* 0 .. 2 pi, from straight back, clockwise */
  double a = atan2(d.y, d.x) + M_PI - atan2(e.y, e.x);
  while (a <= 1e-12) a += 2 * M_PI;
  while (a > 2 * M_PI + 1e-12) a -= 2 * M_PI;
  return a;
}
/* Join the pieces of each group again, so that a face keeps no trace of the cuts that went by. */
static Mesh *frags_mesh(Frags *f, Grp *g, int ng, Surf *s, int ns) {
  Mesh *m = xalloc(sizeof *m);
  int *map, *u = xalloc(sizeof(int) * (size_t)(ng + 1)), *su = xalloc(sizeof(int) * (size_t)(ns + 1)), i, j, k, ne = 0, non = 0, (*nb)[3];
  DE *e = NULL;
  OnE *on = NULL;
  Kd kd;
  char *gone;
  m->ref = 1;
  PUSH(f->off, f->n, f->np);
  f->n--;
  map = weld(f->p, f->np, &m->v, &m->nv);
  kd.v = m->v;
  kd.n = m->nv;
  kd.i = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  for (i = 0; i < m->nv; i++) kd.i[i] = i;
  kd_build(&kd, 0, m->nv, 0);
  for (i = 0; i < f->n; i++) {
    int a = f->off[i], n = f->off[i + 1] - a;
    for (k = 0; k < n; k++) {
      int x = map[a + k], y = map[a + (k + 1) % n];
      if (x == y) continue;
      non = 0;
      kd_on(&kd, 0, kd.n, 0, x, y, vmin(m->v[x], m->v[y]), vmax(m->v[x], m->v[y]), &on, &non);
      if (non) qsort(on, (size_t)non, sizeof *on, cmp_one);
      for (j = 0; j < non; j++) {
        if (on[j].v != x) PUSH(e, ne, (DE) { x, on[j].v, f->grp[i] });
        x = on[j].v;
      }
      PUSH(e, ne, (DE) { x, y, f->grp[i] });
    }
  }
  free(on);
  free(kd.i);
  free(map);
  for (i = 0; i < ng; i++) u[i] = i;
  for (i = 0; i < ns; i++) su[i] = i;
  qsort(e, (size_t)ne, sizeof *e, cmp_de);
  for (i = 0; i < ne; i = k) for (k = i; k < ne && MIN(e[k].a, e[k].b) == MIN(e[i].a, e[i].b) && MAX(e[k].a, e[k].b) == MAX(e[i].a, e[i].b); k++) for (j = i; j < k; j++) {
        int a = e[j].g, b = e[k].g;
        if (e[j].a != e[k].b || a == b) continue;
        if (g[a].s != g[b].s && !surf_same(&s[g[a].s], &s[g[b].s])) continue;
        if (su[g[a].s] != su[g[b].s]) {
          int x = uf_find(su, g[a].s), y = uf_find(su, g[b].s);
          if (x != y) su[MAX(x, y)] = MIN(x, y);
        }
        if (vdot(g[a].n, g[b].n) > 1 - 1e-11 && fabs(vdot(g[a].n, vsub(g[a].o, g[b].o))) < EPS * .5) u[uf_find(u, a)] = uf_find(u, b);
      }
  for (i = 0; i < ne; i++) e[i].g = uf_find(u, e[i].g);
  qsort(e, (size_t)ne, sizeof *e, cmp_de);
  for (i = 0, j = 0; i < ne; i = k) {                        /* inner edges cancel */
    int net = 0;
    for (k = i; k < ne && e[k].g == e[i].g && MIN(e[k].a, e[k].b) == MIN(e[i].a, e[i].b) && MAX(e[k].a, e[k].b) == MAX(e[i].a, e[i].b); k++) net += e[k].a < e[k].b ? 1 : -1;
    if (net) {
      DE d = { MIN(e[i].a, e[i].b), MAX(e[i].a, e[i].b), e[i].g };
      if (net < 0) d = (DE) { d.b, d.a, d.g };
      e[j++] = d;
    }
  }
  ne = j;
  nb = xalloc(sizeof *nb * (size_t)(m->nv + 1));             /* neighbours + 1; the third says there are more than two */
  gone = xalloc((size_t)m->nv + 1);
  for (i = 0; i < ne; i++) for (k = 0; k < 2; k++) {
      int v = k ? e[i].b : e[i].a, o = (k ? e[i].a : e[i].b) + 1;
      if (nb[v][0] == o || nb[v][1] == o) continue;
      if (!nb[v][0]) nb[v][0] = o;
      else if (!nb[v][1]) nb[v][1] = o;
      else nb[v][2] = 1;
    }
  for (i = 0; i < m->nv; i++) {
    int p = nb[i][0] - 1, q = nb[i][1] - 1;
    V3 d;
    double t;
    if (p < 0 || q < 0 || nb[i][2] || nb[p][0] - 1 == q || nb[p][1] - 1 == q) continue;
    d = vsub(m->v[q], m->v[p]);
    t = vdot(vsub(m->v[i], m->v[p]), d) / vdot(d, d);
    if (t <= 0 || t >= 1 || vdist(m->v[i], vmad(m->v[p], d, t)) > EPS * .5) continue;
    gone[i] = 1;
    if (nb[p][0] == i + 1) nb[p][0] = q + 1;
    else if (nb[p][1] == i + 1) nb[p][1] = q + 1;
    if (nb[q][0] == i + 1) nb[q][0] = p + 1;
    else if (nb[q][1] == i + 1) nb[q][1] = p + 1;
  }
  qsort(e, (size_t)ne, sizeof *e, cmp_dg);
  for (i = 0; i < ne; i = k) {                               /* outlines of one group, then triangles */
    int gi = e[i].g, *lv = NULL, nl = 0, *ln = NULL, *lo = NULL, loops = 0, a, b;
    char *used;
    V2 *p2;
    double *area;
    Frame fr = frame_of(g[gi].o, g[gi].n);
    for (k = i; k < ne && e[k].g == gi; k++);
    used = xalloc((size_t)(k - i));
    for (a = i; a < k; a++) {
      int c = a, first = nl, st = e[a].a;
      if (used[a - i]) continue;
      for (;;) {
        int at = e[c].b, l = i, h = k, best = -1;
        double bt = 1e300;
        V2 p0 = fr_uv(&fr, m->v[e[c].a]), p1 = fr_uv(&fr, m->v[at]);
        used[c - i] = 1;
        if (!gone[e[c].a]) PUSH(lv, nl, e[c].a);
        if (at == st) break;
        while (l < h) {
          int md = (l + h) / 2;
          if (e[md].a < at) l = md + 1;
          else h = md;
        }
        for (; l < k && e[l].a == at; l++) if (!used[l - i]) {
            V2 q = fr_uv(&fr, m->v[e[l].b]);
            double w = turn(v2(p1.x - p0.x, p1.y - p0.y), v2(q.x - p1.x, q.y - p1.y));
            if (w < bt) {
              bt = w;
              best = l;
            }
          }
        if (best < 0) break;
        c = best;
      }
      if (nl - first < 3) {
        nl = first;
        continue;
      }
      GROW(ln, loops);
      GROW(lo, loops);
      lo[loops] = first;
      ln[loops++] = nl - first;
    }
    p2 = xalloc(sizeof *p2 * (size_t)(nl + 1));
    area = xalloc(sizeof *area * (size_t)(loops + 1));
    for (a = 0; a < nl; a++) p2[a] = fr_uv(&fr, m->v[lv[a]]);
    for (a = 0; a < loops; a++) for (b = 0; b < ln[a]; b++) {
        V2 x = p2[lo[a] + b], y = p2[lo[a] + (b + 1) % ln[a]], z = p2[lo[a]];
        area[a] += orient(z, x, y) / 2;
      }
    for (a = 0; a < loops; a++) {
      int nh = 1, cnt = ln[a], tot = 0, *hn, *id, (*t)[3], nt;
      V2 *q;
      if (area[a] <= 0) continue;
      hn = xalloc(sizeof(int) * (size_t)(loops + 1));
      id = xalloc(sizeof(int) * (size_t)(nl + 1));
      q = xalloc(sizeof *q * (size_t)(nl + 1));
      hn[0] = ln[a];
      memcpy(id, lv + lo[a], sizeof(int) * (size_t)cnt);
      memcpy(q, p2 + lo[a], sizeof *q * (size_t)cnt);
      tot = cnt;
      for (b = 0; b < loops; b++) if (area[b] < 0) {         /* a hole belongs to the smallest outline around it */
          int c, own = -1, y;
          for (c = 0; c < loops; c++) if (area[c] > -area[b] && (own < 0 || area[c] < area[own])) {
              int vote = 0;
              for (y = 0; y < ln[b] && !vote; y++) {
                V2 h = p2[lo[b] + y], h2 = p2[lo[b] + (y + 1) % ln[b]];
                int w, in = 0;
                h = v2((h.x + h2.x) / 2, (h.y + h2.y) / 2);
                for (w = 0; w < ln[c]; w++) {
                  V2 p = p2[lo[c] + w], r = p2[lo[c] + (w + 1) % ln[c]];
                  if ((p.y > h.y) != (r.y > h.y) && h.x < p.x + (h.y - p.y) * (r.x - p.x) / (r.y - p.y)) in = !in;
                }
                vote = in ? 1 : -1;
              }
              if (vote > 0) own = c;
            }
          if (own != a) continue;
          memcpy(id + tot, lv + lo[b], sizeof(int) * (size_t)ln[b]);
          memcpy(q + tot, p2 + lo[b], sizeof *q * (size_t)ln[b]);
          tot += ln[b];
          hn[nh++] = ln[b];
        }
      nt = triangulate(q, hn, nh, &t);
      for (b = 0; b < nt; b++) if (id[t[b][0]] != id[t[b][1]] && id[t[b][1]] != id[t[b][2]] && id[t[b][0]] != id[t[b][2]])
          PUSH(m->t, m->nt, (Tri) { { id[t[b][0]], id[t[b][1]], id[t[b][2]] }, uf_find(su, g[gi].s), gi });
      free(t);
      free(hn);
      free(id);
      free(q);
    }
    free(p2);
    free(area);
    free(lv);
    free(ln);
    free(lo);
    free(used);
  }
  free(e);
  free(nb);
  free(gone);
  free(u);
  {                                                          /* keep what is in use */
    int *vm = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *sm = xalloc(sizeof(int) * (size_t)(ns + 1)), nv = 0;
    for (i = 0; i < m->nt; i++) {
      for (k = 0; k < 3; k++) {
        int *v = &m->t[i].v[k];
        if (!vm[*v]) vm[*v] = ++nv;
      }
      if (!sm[m->t[i].s]) {
        PUSH(m->s, m->ns, s[m->t[i].s]);
        sm[m->t[i].s] = m->ns;
      }
    }
    {
      V3 *v = xalloc(sizeof *v * (size_t)(nv + 1));
      for (i = 0; i < m->nv; i++) if (vm[i]) v[vm[i] - 1] = m->v[i];
      free(m->v);
      m->v = v;
      m->nv = nv;
    }
    for (i = 0; i < m->nt; i++) {
      for (k = 0; k < 3; k++) m->t[i].v[k] = vm[m->t[i].v[k]] - 1;
      m->t[i].s = sm[m->t[i].s] - 1;
    }
    free(vm);
    free(sm);
  }
  free(su);
  free(f->p);
  free(f->off);
  free(f->grp);
  mesh_close(m);
  mesh_groups(m);
  return m;
}

/* ── booleans ──────────────────────────────────────────────────────── */
#define PMAX 32
typedef struct { int n; V3 p[PMAX]; } Poly;
static void poly_cut(const Poly *a, V3 n, double d, Poly *neg, Poly *pos) {
  double s[PMAX];
  int i, np = 0, nn = 0;
  neg->n = pos->n = 0;
  for (i = 0; i < a->n; i++) {
    s[i] = vdot(n, a->p[i]) - d;
    if (s[i] > EPS) np++;
    else if (s[i] < -EPS) nn++;
  }
  if (!np || !nn) return;                                    /* nothing to cut: both stay empty */
  for (i = 0; i < a->n; i++) {
    int j = (i + 1) % a->n;
    if (s[i] <= EPS) neg->p[neg->n++] = a->p[i];
    if (s[i] >= -EPS) pos->p[pos->n++] = a->p[i];
    if ((s[i] > EPS && s[j] < -EPS) || (s[i] < -EPS && s[j] > EPS)) {
      V3 q = s[i] < s[j] ? vmix(a->p[i], a->p[j], s[i] / (s[i] - s[j])) : vmix(a->p[j], a->p[i], s[j] / (s[j] - s[i]));
      neg->p[neg->n++] = q;
      pos->p[pos->n++] = q;
    }
  }
}
static int seg_in_poly(const Poly *f, V3 n, V3 a, V3 b) {    /* does the segment run through the inside? */
  double t0 = 0, t1 = 1, len = vdist(a, b);
  int i;
  for (i = 0; i < f->n; i++) {
    V3 e = vsub(f->p[(i + 1) % f->n], f->p[i]), m;
    double l = vlen(e), da, db;
    if (l < WELD) continue;
    m = vmul(vcross(n, e), 1 / l);                           /* inwards */
    da = vdot(m, vsub(a, f->p[i])) - EPS;
    db = vdot(m, vsub(b, f->p[i])) - EPS;
    if (da <= 0 && db <= 0) return 0;
    if (da < 0) t0 = fmax(t0, da / (da - db));
    else if (db < 0) t1 = fmin(t1, da / (da - db));
  }
  return (t1 - t0) * len > EPS;
}
static void poly_put(Poly *to, const Poly *p) {
  to->n = p->n;
  memcpy(to->p, p->p, sizeof *p->p * (size_t)p->n);
}
static void split_by(Poly **f, int *n, int *cap, V3 pn, V3 a, V3 b, V3 m) {
  double d = vdot(m, a);
  int i, k = *n, e;
  for (i = 0; i < k; i++) {
    Poly p, q;
    if (!seg_in_poly(&(*f)[i], pn, a, b)) continue;
    poly_cut(&(*f)[i], m, d, &p, &q);
    if (p.n < 3 || q.n < 3) continue;
    if (*n + 3 > *cap) *f = xrealloc(*f, sizeof **f * (size_t)(*cap = *cap * 2 + 8));
    poly_put(&(*f)[i], &p);
    poly_put(&(*f)[(*n)++], &q);
    for (e = 0; e < 2; e++) {                                /* one with many corners becomes two, so that there is always room */
      Poly *w = &(*f)[e ? *n - 1 : i], *h = &(*f)[*n];
      int c = w->n / 2;
      if (w->n < PMAX - 6) continue;
      h->n = w->n - c + 1;
      memcpy(h->p, w->p + c, sizeof *w->p * (size_t)(w->n - c));
      h->p[h->n - 1] = w->p[0];
      w->n = c + 1;
      ++*n;
      if (!e) {                                              /* keep the other one last */
        Poly x;
        poly_put(&x, h), poly_put(h, &(*f)[*n - 2]), poly_put(&(*f)[*n - 2], &x);
      }
    }
  }
}
/* cut the triangles of a where b meets them and keep the parts wanted: 1 outside, 2 inside, 4 on b facing the same way, 8 the other */
static void clip_against(const Mesh *a, Mesh *b, int keep, int flip, int gbase, Frags *out) {
  int *cand = NULL, ccap = 0, i, j, k, fcap = 16, n;
  Poly *f = xalloc(sizeof *f * (size_t)fcap);
  for (i = 0; i < a->nt; i++) {
    const Tri *t = &a->t[i];
    V3 p[3], pn, lo, hi;
    double pd;
    int nc, nco = 0;
    for (k = 0; k < 3; k++) p[k] = a->v[t->v[k]];
    lo = vmin(vmin(p[0], p[1]), p[2]);
    hi = vmax(vmax(p[0], p[1]), p[2]);
    if (!box_hit(lo, hi, b->lo, b->hi, EPS)) {
      if (keep & 1) frag_add(out, p, 3, gbase + t->g, flip);
      continue;
    }
    pn = vcross(vsub(p[1], p[0]), vsub(p[2], p[0]));
    if (vlen(pn) < 1e-12) continue;
    pn = vnorm(pn);
    pd = vdot(pn, p[0]);
    f[0].n = 3;
    memcpy(f[0].p, p, sizeof p);
    n = 1;
    nc = bvh_box(b, lo, hi, &cand, &ccap);
    for (j = 0; j < nc; j++) {
      const int *v = b->t[cand[j]].v;
      V3 q[3], qn, s[6];
      double d[3];
      int ns = 0, on = 0, up = 0, dn = 0;
      for (k = 0; k < 3; k++) {
        q[k] = b->v[v[k]];
        d[k] = vdot(pn, q[k]) - pd;
        if (d[k] > EPS) up++;
        else if (d[k] < -EPS) dn++;
        else on++;
      }
      if (up == 3 || dn == 3 || (on == 1 && (up == 2 || dn == 2))) continue;
      qn = vnorm(vcross(vsub(q[1], q[0]), vsub(q[2], q[0])));
      if (on == 3) {
        for (k = 0; k < 3; k++) {
          V3 e = vsub(q[(k + 1) % 3], q[k]);
          if (vlen(e) > WELD) split_by(&f, &n, &fcap, pn, q[k], q[(k + 1) % 3], vnorm(vcross(pn, e)));
        }
        cand[nco++] = cand[j];                               /* the front of the list collects the coplanar ones */
        continue;
      }
      for (k = 0; k < 3; k++) {
        int o = (k + 1) % 3;
        if (fabs(d[k]) <= EPS) s[ns++] = q[k];
        if ((d[k] > EPS && d[o] < -EPS) || (d[k] < -EPS && d[o] > EPS)) s[ns++] = d[k] < d[o] ? vmix(q[k], q[o], d[k] / (d[k] - d[o])) : vmix(q[o], q[k], d[o] / (d[o] - d[k]));
      }
      if (ns >= 2 && vdist(s[0], s[1]) > EPS) {
        V3 m = vmad(qn, pn, -vdot(qn, pn));
        if (on == 2 || vlen(m) < 1e-3) m = vcross(pn, vsub(s[1], s[0]));
        split_by(&f, &n, &fcap, pn, s[0], s[1], vnorm(m));
      }
    }
    for (j = 0; j < n; j++) {
      V3 c = v3(0, 0, 0);
      int cls = 0;
      double w = 0;
      for (k = 1; k + 1 < f[j].n; k++) {                     /* the centroid by area: well inside thin pieces, too */
        double ar = vlen(vcross(vsub(f[j].p[k], f[j].p[0]), vsub(f[j].p[k + 1], f[j].p[0])));
        c = vmad(c, vadd(vadd(f[j].p[0], f[j].p[k]), f[j].p[k + 1]), ar / 3);
        w += ar;
      }
      if (w < 1e-11) continue;
      c = vmul(c, 1 / w);
      for (k = 0; k < nco && !cls; k++) {
        const int *v = b->t[cand[k]].v;
        V3 qn = vnorm(vcross(vsub(b->v[v[1]], b->v[v[0]]), vsub(b->v[v[2]], b->v[v[0]])));
        int e, in = 1;
        if (fabs(vdot(qn, vsub(c, b->v[v[0]]))) > EPS * 2) continue;
        for (e = 0; e < 3 && in; e++) {
          V3 x = b->v[v[e]], y = vsub(b->v[v[(e + 1) % 3]], x);
          if (vdot(vcross(qn, vnorm(y)), vsub(c, x)) < -1e-9) in = 0;
        }
        if (in) cls = vdot(qn, pn) > 0 ? 4 : 8;
      }
      if (!cls) cls = mesh_inside(b, c) ? 2 : 1;
      if (keep & cls) frag_add(out, f[j].p, f[j].n, gbase + t->g, flip);
    }
  }
  free(f);
  free(cand);
}
static Mesh *mesh_empty(void) {
  Mesh *m = xalloc(sizeof *m);
  m->ref = 1;
  return m;
}
static Mesh *bool_once(const Mesh *a, const Mesh *b, int op) {
  Frags f = {0};
  Grp *g;
  Surf *s;
  Mesh *m, *A = (Mesh *)a, *B = (Mesh *)b;                   /* only their search trees are filled in */
  int i, ga = 0, gb = 0;
  for (i = 0; i < a->nt; i++) ga = MAX(ga, a->t[i].g + 1);
  for (i = 0; i < b->nt; i++) gb = MAX(gb, b->t[i].g + 1);
  g = xalloc(sizeof *g * (size_t)(ga + gb + 1));
  for (i = 0; i < a->nt; i++) if (vlen(tri_cross(a, i)) > vlen(g[a->t[i].g].n)) g[a->t[i].g] = (Grp) { a->t[i].s, tri_cross(a, i), a->v[a->t[i].v[0]] };
  for (i = 0; i < b->nt; i++) if (vlen(tri_cross(b, i)) > vlen(g[ga + b->t[i].g].n)) g[ga + b->t[i].g] = (Grp) { a->ns + b->t[i].s, tri_cross(b, i), b->v[b->t[i].v[0]] };
  for (i = 0; i < ga + gb; i++) g[i].n = vmul(vnorm(g[i].n), i >= ga && op == OP_CUT ? -1 : 1);
  s = xalloc(sizeof *s * (size_t)(a->ns + b->ns + 1));
  memcpy(s, a->s, sizeof *s * (size_t)a->ns);
  memcpy(s + a->ns, b->s, sizeof *s * (size_t)b->ns);
  if (op == OP_CUT) for (i = a->ns; i < a->ns + b->ns; i++) if (s[i].kind == SF_PLANE) s[i].ax = vmul(s[i].ax, -1);
  clip_against(a, B, op == OP_JOIN ? 1 | 4 : op == OP_CUT ? 1 | 8 : 2 | 4, 0, 0, &f);
  clip_against(b, A, op == OP_JOIN ? 1 : 2, op == OP_CUT, ga, &f);
  m = f.n ? frags_mesh(&f, g, ga + gb, s, a->ns + b->ns) : mesh_empty();
  free(g);
  free(s);
  return m;
}
Mesh *mesh_bool(const Mesh *a, const Mesh *b, int op) {
  Mesh *best = NULL;
  int k;
  if (!b->nt || !a->nt) {
    const Mesh *r = op == OP_JOIN && !a->nt ? b : a;
    return op == OP_AND ? mesh_empty() : mesh_ref((Mesh *)r);
  }
  if (!box_hit(a->lo, a->hi, b->lo, b->hi, EPS)) {
    if (op == OP_CUT) return mesh_ref((Mesh *)a);
    if (op == OP_AND) return mesh_empty();
  }
  for (k = 0; k < 4; k++) {                                  /* surfaces that nearly touch can fail: a nudge below any tolerance that matters helps */
    static const double nudge[4][3] = { { 0, 0, 0 }, { 1.31e-5, 1.73e-5, 1.13e-5 }, { -2.3e-5, 1.9e-5, 2.9e-5 }, { 4.1e-5, -5.3e-5, -3.7e-5 } };
    Mat x = mat_id();
    Mesh *c = NULL, *m;
    if (k) {
      x.m[0][3] = nudge[k][0], x.m[1][3] = nudge[k][1], x.m[2][3] = nudge[k][2];
      c = mesh_xform(b, &x, 0);
    }
    m = bool_once(a, c ? c : b, op);
    mesh_free(c);
    if (!best || m->open < best->open) {
      mesh_free(best);
      best = m;
    }
    else mesh_free(m);
    if (!best->open || a->open || b->open) break;
  }
  return best;
}

/* ── faces and edges ───────────────────────────────────────────────── */
static int cmp_topo_e(const void *x, const void *y) {
  const int *p = x, *q = y;
  int i;
  for (i = 0; i < 3; i++) if (p[i] != q[i]) return p[i] < q[i] ? -1 : 1;
  return 0;
}
typedef struct { int v, f, t, k; } Cor;
static int cmp_cor(const void *x, const void *y) {
  const Cor *p = x, *q = y;
  return p->v != q->v ? (p->v < q->v ? -1 : 1) : (p->f > q->f) - (p->f < q->f);
}
static int circle3(V3 a, V3 b, V3 c, V3 *o, V3 *ax, double *r) {
  V3 u = vsub(b, a), w = vsub(c, a), n = vcross(u, w);
  double d = 2 * vdot(n, n);
  if (d < 1e-16) return 0;
  *o = vadd(a, vmul(vadd(vmul(vcross(n, u), vdot(w, w)), vmul(vcross(w, n), vdot(u, u))), 1 / d));
  *ax = vnorm(n);
  *r = vdist(*o, a);
  return *r < 1e5;
}
static void edge_measure(const Mesh *m, Edge *e) {
  int i;
  double half = 0;
  V3 c, ax;
  double r;
  for (i = 0; i + 1 < e->n; i++) e->len += vdist(m->v[e->v[i]], m->v[e->v[i + 1]]);
  for (i = 0; i + 1 < e->n; i++) {
    double l = vdist(m->v[e->v[i]], m->v[e->v[i + 1]]);
    if (half + l >= e->len / 2) {
      e->mid = vmix(m->v[e->v[i]], m->v[e->v[i + 1]], l > 0 ? (e->len / 2 - half) / l : 0);
      break;
    }
    half += l;
  }
  if (e->n < 4 || !circle3(m->v[e->v[0]], m->v[e->v[e->n / 3]], m->v[e->v[e->n * 2 / 3]], &c, &ax, &r)) return;
  for (i = 0; i < e->n; i++) {
    V3 d = vsub(m->v[e->v[i]], c);
    if (fabs(vlen(d) - r) > 1e-5 + r * 1e-6 || fabs(vdot(d, ax)) > 1e-5 + r * 1e-6) return;
  }
  e->circle = 1;
  e->c = c;
  e->ax = ax;
  e->r = r;
  e->sweep = 0;
  for (i = 0; i + 1 < e->n; i++) e->sweep += 2 * asin(fmin(1, vdist(m->v[e->v[i]], m->v[e->v[i + 1]]) / 2 / r));
  e->len = r * e->sweep;
  if (!e->closed) {
    Mat q = mat_rot(c, ax, e->sweep / 2 / DEG);
    e->mid = mat_pt(&q, m->v[e->v[0]]);
  }
}
const Topo *mesh_topo(Mesh *m) {
  Topo *t = m->topo;
  HMap h;
  int *u, i, k, ne = 0, (*el)[4] = NULL;
  V3 *nn;
  Cor *co;
  if (t) return t;
  t = m->topo = xalloc(sizeof *t);
  t->face = xalloc(sizeof(int) * (size_t)(m->nt + 1));
  t->nrm = xalloc(sizeof(float) * (size_t)(m->nt * 9 + 1));
  u = xalloc(sizeof(int) * (size_t)(m->nt + 1));
  nn = xalloc(sizeof *nn * (size_t)(m->nt + 1));
  h = edge_map(m);
  for (i = 0; i < m->nt; i++) {
    u[i] = i;
    nn[i] = vnorm(tri_cross(m, i));
  }
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      int o = hm_get(&h, ekey(m->t[i].v[(k + 1) % 3], m->t[i].v[k]));
      if (o >= 0 && m->t[o / 3].s == m->t[i].s) u[uf_find(u, o / 3)] = uf_find(u, i);
    }
  for (i = 0; i < m->nt; i++) if (uf_find(u, i) == i) {
      t->face[i] = t->nf;
      PUSH(t->f, t->nf, (Face) { m->t[i].s, 0, { 0, 0, 0 }, { 0, 0, 0 } });
    }
  for (i = 0; i < m->nt; i++) {
    Face *f = &t->f[t->face[i] = t->face[uf_find(u, i)]];
    V3 x = tri_cross(m, i);
    double a = vlen(x) / 2;
    f->area += a;
    f->n = vadd(f->n, x);
    f->c = vmad(f->c, vadd(vadd(m->v[m->t[i].v[0]], m->v[m->t[i].v[1]]), m->v[m->t[i].v[2]]), a / 3);
  }
  for (i = 0; i < t->nf; i++) {
    t->f[i].c = vmul(t->f[i].c, t->f[i].area > 0 ? 1 / t->f[i].area : 0);
    t->f[i].n = vnorm(t->f[i].n);
  }
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      int a = m->t[i].v[k], b = m->t[i].v[(k + 1) % 3], o = hm_get(&h, ekey(b, a));
      if (o < 0 || t->face[i] >= t->face[o / 3]) continue;
      GROW(el, ne);
      el[ne][0] = t->face[i], el[ne][1] = t->face[o / 3], el[ne][2] = a, el[ne][3] = b;
      ne++;
    }
  qsort(el, (size_t)ne, sizeof *el, cmp_topo_e);
  for (i = 0; i < ne; i = k) {                               /* chains of edges between the same two faces */
    char *used, *into;
    int a, pass;
    for (k = i; k < ne && el[k][0] == el[i][0] && el[k][1] == el[i][1]; k++);
    used = xalloc((size_t)(k - i));
    into = xalloc((size_t)(k - i));                          /* begins where another one ends smoothly */
    for (a = i; a < k; a++) {
      int b, cnt = 0, w = -1;
      for (b = i; b < k; b++) if (el[b][3] == el[a][2]) {
          cnt++;
          w = b;
        }
      if (cnt == 1) {
        V3 x = vnorm(vsub(m->v[el[a][3]], m->v[el[a][2]])), y = vnorm(vsub(m->v[el[w][3]], m->v[el[w][2]]));
        if (vdot(x, y) > .75) into[a - i] = 1;
      }
    }
    for (pass = 0; pass < 2; pass++) for (a = i; a < k; a++) {
        Edge e = {0};
        int c = a;
        double flat = 0;
        if (used[a - i] || (!pass && into[a - i])) continue;
        PUSH(e.v, e.n, el[a][2]);
        while (c >= 0) {
          int b, nx = -1;
          int o1 = hm_get(&h, ekey(el[c][2], el[c][3])) / 3, o2 = hm_get(&h, ekey(el[c][3], el[c][2])) / 3;
          flat += vdot(nn[o1], nn[o2]);
          used[c - i] = 1;
          PUSH(e.v, e.n, el[c][3]);
          for (b = i; b < k; b++) if (!used[b - i] && into[b - i] && el[b][2] == el[c][3]) {
              nx = b;
              break;
            }
          c = nx;
        }
        e.closed = e.v[0] == e.v[e.n - 1];
        e.smooth = flat / (e.n - 1) > .985;
        e.f1 = el[a][0], e.f2 = el[a][1];
        e.s1 = t->f[e.f1].s, e.s2 = t->f[e.f2].s;
        edge_measure(m, &e);
        PUSH(t->e, t->ne, e);
      }
    free(used);
    free(into);
  }
  free(el);
  co = xalloc(sizeof *co * (size_t)(m->nt * 3 + 1));         /* normals: averaged inside a face, exact on cylinders */
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) co[i * 3 + k] = (Cor) { m->t[i].v[k], t->face[i], i, k };
  qsort(co, (size_t)m->nt * 3, sizeof *co, cmp_cor);
  for (i = 0; i < m->nt * 3; i = k) {
    int a, b;
    for (k = i; k < m->nt * 3 && co[k].v == co[i].v && co[k].f == co[i].f; k++);
    for (a = i; a < k; a++) {
      const Surf *s = &m->s[m->t[co[a].t].s];
      V3 n = nn[co[a].t], p = m->v[co[a].v];
      float *o = t->nrm + co[a].t * 9 + co[a].k * 3;
      if (s->kind == SF_CYL || s->kind == SF_SPHERE) {
        V3 d = vsub(p, s->o);
        if (s->kind == SF_CYL) d = vmad(d, s->ax, -vdot(d, s->ax));
        d = vnorm(d);
        if (vdot(d, n) < 0) d = vmul(d, -1);
        if (vdot(d, n) > .7) n = d;
      }
      else if (s->kind != SF_PLANE) {
        V3 sum = v3(0, 0, 0);
        for (b = i; b < k; b++) {
          const int *v = m->t[co[b].t].v;
          V3 q = nn[co[b].t], x = vnorm(vsub(m->v[v[(co[b].k + 1) % 3]], p)), y = vnorm(vsub(m->v[v[(co[b].k + 2) % 3]], p));
          if (vdot(q, n) > .7) sum = vmad(sum, q, acos(CLAMP(vdot(x, y), -1, 1)));
        }
        if (vlen(sum) > 0) n = vnorm(sum);
      }
      o[0] = (float)n.x, o[1] = (float)n.y, o[2] = (float)n.z;
    }
  }
  free(co);
  free(h.h);
  free(u);
  free(nn);
  return t;
}
/* A facet of a cylinder leaves out the sliver up to the true surface; add it back, and the same at the round ends. */
Mass mesh_mass(Mesh *m) {
  Mass r = {0};
  HMap h = edge_map(m);
  int i, k;
  V3 c = v3(0, 0, 0);
  r.exact = 1;
  r.lo = m->lo;
  r.hi = m->hi;
  r.solid = !m->open && m->nt;
  for (i = 0; i < m->nt; i++) {
    const Surf *s = &m->s[m->t[i].s];
    V3 a = vsub(m->v[m->t[i].v[0]], m->lo), b = vsub(m->v[m->t[i].v[1]], m->lo), d = vsub(m->v[m->t[i].v[2]], m->lo), x = tri_cross(m, i), n = vnorm(x);
    double v = vdot(a, vcross(b, d)) / 6, ar = vlen(x) / 2, k1 = 1;
    c = vmad(c, vadd(vadd(a, b), d), v / 4);
    r.vol += v;
    if (s->kind == SF_CYL) {
      V3 q = vsub(m->v[m->t[i].v[0]], s->o);
      double ho = vdot(vmad(q, s->ax, -vdot(q, s->ax)), n), co = fabs(ho) / s->r;
      if (co < 1 && co > .9) {
        double ph = 2 * acos(co), w = 2 * s->r * sin(ph / 2);
        double dv = (ho > 0 ? 1 : -1) * ar * s->r * s->r / 2 * (ph - sin(ph)) / w;
        r.vol += dv;
        c = vmad(c, vadd(vadd(a, b), d), dv / 3);
        k1 = ph * s->r / w;
      }
    }
    else if (s->kind != SF_PLANE) r.exact = 0;
    r.area += ar * k1;
    if (s->kind == SF_PLANE) for (k = 0; k < 3; k++) {
        int o = hm_get(&h, ekey(m->t[i].v[(k + 1) % 3], m->t[i].v[k]));
        const Surf *q;
        V3 p0 = m->v[m->t[i].v[k]], p1 = m->v[m->t[i].v[(k + 1) % 3]], mid = vmix(p0, p1, .5), e, w;
        double l, ph;
        if (o < 0 || (q = &m->s[m->t[o / 3].s])->kind != SF_CYL || fabs(vdot(q->ax, n)) < 1 - 1e-9) continue;
        l = vdist(p0, p1) / 2 / q->r;
        if (l >= .5) continue;
        ph = 2 * asin(l);
        e = vcross(vsub(p1, p0), n);                         /* out of the face */
        w = vsub(mid, q->o);
        r.area += (vdot(e, w) > 0 ? 1 : -1) * q->r * q->r / 2 * (ph - sin(ph));
      }
  }
  if (fabs(r.vol) > 1e-12) r.c = vadd(m->lo, vmul(c, 1 / r.vol));
  free(h.h);
  return r;
}

/* ── sketches ──────────────────────────────────────────────────────── */
Sketch *sk_new(void) {
  return xalloc(sizeof(Sketch));
}
static size_t room(int n) {                                  /* what PUSH expects an array of n to hold */
  size_t c = 1;
  while (c < (size_t)n) c *= 2;
  return c;
}
static void *adup(const void *p, int n, size_t sz) {
  void *q = xalloc(sz * room(n));
  if (n) memcpy(q, p, sz * (size_t)n);
  return q;
}
Sketch *sk_copy(const Sketch *s) {
  Sketch *r = xdup(s, sizeof *s);
  int i;
  r->p = adup(s->p, s->np, sizeof *s->p);
  r->e = adup(s->e, s->ne, sizeof *s->e);
  r->c = adup(s->c, s->nc, sizeof *s->c);
  r->free_p = r->free_e = NULL;
  for (i = 0; i < r->ne; i++) if (r->e[i].text) r->e[i].text = sdup(r->e[i].text);
  return r;
}
void sk_free(Sketch *s) {
  int i;
  if (!s) return;
  for (i = 0; i < s->ne; i++) free(s->e[i].text);
  free(s->p);
  free(s->e);
  free(s->c);
  free(s->free_p);
  free(s->free_e);
  free(s);
}
int sk_pt(Sketch *s, double x, double y) {
  PUSH(s->p, s->np, (SPt) { x, y, 0, 0 });
  return s->np - 1;
}
int sk_ent(Sketch *s, int kind, int n, const int *p, double r) {
  SEnt e = {0};
  int i;
  e.kind = kind;
  e.n = MIN(n, SPL_MAX);
  for (i = 0; i < e.n; i++) e.p[i] = p[i];
  e.r = r;
  PUSH(s->e, s->ne, e);
  return s->ne - 1;
}
int sk_con(Sketch *s, int kind, int a, int b, int c, const char *ex) {
  SCon q = {0};
  q.kind = kind;
  q.a = a, q.b = b, q.c = c;
  if (ex) snprintf(q.ex, sizeof q.ex, "%s", ex);
  PUSH(s->c, s->nc, q);
  return s->nc - 1;
}
static void sk_sweep(Sketch *s) {                            /* drop what refers to something deleted */
  int i, k;
  for (i = 0; i < s->nc; i++) {
    int r[3];
    r[0] = s->c[i].a, r[1] = s->c[i].b, r[2] = s->c[i].c;
    for (k = 0; k < 3; k++) if (r[k] != NONE && (r[k] >= 0 ? s->p[r[k]].dead : s->e[~r[k]].dead)) s->c[i].dead = 1;
  }
}
void sk_del_ent(Sketch *s, int e) {
  int i, j, k;
  s->e[e].dead = 1;
  for (i = 0; i < s->e[e].n; i++) {
    int p = s->e[e].p[i], used = 0;
    for (j = 0; j < s->ne; j++) if (!s->e[j].dead) for (k = 0; k < s->e[j].n; k++) if (s->e[j].p[k] == p) used = 1;
    if (!used) s->p[p].dead = 1;
  }
  sk_sweep(s);
}
void sk_del_pt(Sketch *s, int p) {
  int i, k;
  for (i = 0; i < s->ne; i++) if (!s->e[i].dead) for (k = 0; k < s->e[i].n; k++) if (s->e[i].p[k] == p) {
          sk_del_ent(s, i);
          break;
        }
  s->p[p].dead = 1;
  sk_sweep(s);
}
static V2 spt(const Sketch *s, int i) {
  return v2(s->p[i].x, s->p[i].y);
}
static double arc_r(const Sketch *s, const SEnt *e) {
  V2 c = spt(s, e->p[0]), a;
  if (e->kind == E_CIRCLE) return e->r;
  a = spt(s, e->p[1]);
  return hypot(a.x - c.x, a.y - c.y);
}
static double ldist(V2 p, V2 a, V2 b) {                      /* signed distance from the line a b */
  double l = hypot(b.x - a.x, b.y - a.y);
  return l > 1e-12 ? orient(a, b, p) / l : hypot(p.x - a.x, p.y - a.y);
}
static double ang(double a) {
  while (a > M_PI) a -= 2 * M_PI;
  while (a <= -M_PI) a += 2 * M_PI;
  return a;
}
static int round_ent(const Sketch *s, int r) {
  return ISE(r) && (s->e[~r].kind == E_CIRCLE || s->e[~r].kind == E_ARC);
}
static int line_ent(const Sketch *s, int r) {
  return ISE(r) && s->e[~r].kind == E_LINE;
}
double sk_measure(const Sketch *s, int kind, int a, int b) {
  V2 p, q, u, w;
  if (kind == C_RADIUS || kind == C_DIAM) return arc_r(s, &s->e[~a]) * (kind == C_DIAM ? 2 : 1);
  if (kind == C_ANGLE) {
    const SEnt *x = &s->e[~a], *y = &s->e[~b];
    p = spt(s, x->p[0]), q = spt(s, x->p[1]), u = spt(s, y->p[0]), w = spt(s, y->p[1]);
    return fabs(ang(atan2(w.y - u.y, w.x - u.x) - atan2(q.y - p.y, q.x - p.x))) / DEG;
  }
  if (kind == C_LDIST) {
    p = ISE(a) ? spt(s, s->e[~a].p[0]) : spt(s, a);
    u = spt(s, s->e[~b].p[0]), w = spt(s, s->e[~b].p[1]);
    return fabs(ldist(p, u, w));
  }
  if (line_ent(s, a)) b = s->e[~a].p[1], a = s->e[~a].p[0];
  p = spt(s, a), q = spt(s, b);
  return kind == C_HDIST ? fabs(q.x - p.x) : kind == C_VDIST ? fabs(q.y - p.y) : hypot(q.x - p.x, q.y - p.y);
}
/* What a constraint is short of; every value is about a length, so that all of them weigh the same. */
static int con_res(const Sketch *s, const SCon *c, double *r) {
  int a = c->a, b = c->b;
  V2 p, q, u, w;
#define L0(i) spt(s, s->e[~(i)].p[0])
#define L1(i) spt(s, s->e[~(i)].p[1])
#define PT(i) (ISE(i) ? spt(s, s->e[~(i)].p[0]) : spt(s, (i)))
  switch (c->kind) {
  case C_COINC:
  case C_CONC:
    p = PT(a), q = PT(b);
    r[0] = p.x - q.x, r[1] = p.y - q.y;
    return 2;
  case C_HORIZ:
  case C_VERT:
    p = ISE(a) ? L0(a) : spt(s, a), q = ISE(a) ? L1(a) : spt(s, b);
    r[0] = c->kind == C_HORIZ ? q.y - p.y : q.x - p.x;
    return 1;
  case C_PARA:
  case C_PERP:
  case C_ANGLE: {
    double la, lb, k;
    p = L0(a), q = L1(a), u = L0(b), w = L1(b);
    q = v2(q.x - p.x, q.y - p.y), w = v2(w.x - u.x, w.y - u.y);
    la = hypot(q.x, q.y) + 1e-9, lb = hypot(w.x, w.y) + 1e-9;
    k = fmin(la, lb);
    if (c->kind == C_ANGLE) {
      double t = atan2(q.x * w.y - q.y * w.x, q.x * w.x + q.y * w.y);
      r[0] = ang(t - (t < 0 ? -1 : 1) * c->v * DEG) * k;
    }
    else r[0] = (c->kind == C_PARA ? q.x * w.y - q.y * w.x : q.x * w.x + q.y * w.y) / la / lb * k;
    return 1;
  }
  case C_TANG:
    if (line_ent(s, b)) a = c->b, b = c->a;
    if (line_ent(s, a)) {
      r[0] = fabs(ldist(PT(b), L0(a), L1(a))) - arc_r(s, &s->e[~b]);
      return 1;
    }
    else {
      double ra = arc_r(s, &s->e[~a]), rb = arc_r(s, &s->e[~b]), d;
      p = PT(a), q = PT(b);
      d = hypot(p.x - q.x, p.y - q.y);
      r[0] = fabs(d - ra - rb) < fabs(d - fabs(ra - rb)) ? d - ra - rb : d - fabs(ra - rb);
      return 1;
    }
  case C_EQUAL:
    if (line_ent(s, a)) {
      p = L0(a), q = L1(a), u = L0(b), w = L1(b);
      r[0] = hypot(q.x - p.x, q.y - p.y) - hypot(w.x - u.x, w.y - u.y);
    }
    else r[0] = arc_r(s, &s->e[~a]) - arc_r(s, &s->e[~b]);
    return 1;
  case C_COLL:
    u = L0(a), w = L1(a);
    r[0] = ldist(L0(b), u, w), r[1] = ldist(L1(b), u, w);
    return 2;
  case C_MID:
    p = spt(s, a), u = L0(b), w = L1(b);
    r[0] = p.x - (u.x + w.x) / 2, r[1] = p.y - (u.y + w.y) / 2;
    return 2;
  case C_SYM: {
    double l;
    p = PT(a), q = PT(b), u = L0(c->c), w = L1(c->c);
    l = hypot(w.x - u.x, w.y - u.y) + 1e-9;
    r[0] = ldist(v2((p.x + q.x) / 2, (p.y + q.y) / 2), u, w);
    r[1] = ((q.x - p.x) * (w.x - u.x) + (q.y - p.y) * (w.y - u.y)) / l;
    return 2;
  }
  case C_ON:
    p = spt(s, a);
    if (line_ent(s, b)) r[0] = ldist(p, L0(b), L1(b));
    else {
      q = PT(b);
      r[0] = hypot(p.x - q.x, p.y - q.y) - arc_r(s, &s->e[~b]);
    }
    return 1;
  case C_DIST:
  case C_HDIST:
  case C_VDIST:
    p = ISE(a) ? L0(a) : spt(s, a), q = ISE(a) ? L1(a) : spt(s, b);
    r[0] = (c->kind == C_DIST ? hypot(q.x - p.x, q.y - p.y) : fabs(c->kind == C_HDIST ? q.x - p.x : q.y - p.y)) - c->v;
    return 1;
  case C_LDIST:
    r[0] = fabs(ldist(PT(a), L0(b), L1(b))) - c->v;
    if (ISE(a)) {
      r[1] = fabs(ldist(L1(a), L0(b), L1(b))) - c->v;
      return 2;
    }
    return 1;
  case C_RADIUS:
  case C_DIAM:
    r[0] = arc_r(s, &s->e[~a]) - c->v / (c->kind == C_DIAM ? 2 : 1);
    return 1;
  }
  return 0;
}
static int con_vars(const Sketch *s, const SCon *c, int *v) { /* point i: 2i, 2i + 1; radius of curve e: 2np + e */
  int r[3], i, k, j, n = 0;
  r[0] = c->a, r[1] = c->b, r[2] = c->c;
  for (i = 0; i < 3; i++) {
    int l[SPL_MAX + 1], m = 0;
    if (r[i] == NONE) continue;
    if (r[i] >= 0) l[m++] = r[i];
    else {
      const SEnt *e = &s->e[~r[i]];
      for (k = 0; k < e->n && k < 3; k++) l[m++] = e->p[k];
      if (e->kind == E_CIRCLE) v[n++] = 2 * s->np + ~r[i];
    }
    for (k = 0; k < m; k++) {
      for (j = 0; j < n; j++) if (v[j] == 2 * l[k]) break;
      if (j == n) {
        v[n++] = 2 * l[k];
        v[n++] = 2 * l[k] + 1;
      }
    }
  }
  return n;
}
static double *var_at(Sketch *s, int v) {
  return v >= 2 * s->np ? &s->e[v - 2 * s->np].r : v & 1 ? &s->p[v / 2].y : &s->p[v / 2].x;
}
typedef struct { int col; double d; } JE;
typedef struct { int con, n; JE e[24]; double r; } JR;        /* one row of the Jacobian */
static int jacobian(Sketch *s, const int *act, JR **out) {
  int i, j, k, n = 0;
  JR *R = NULL;
  for (i = 0; i < s->nc + s->ne; i++) {
    SCon arc = {0};
    const SCon *c = &s->c[i];
    int v[32], nv, m;
    double r[3], a[3], b[3];
    if (i < s->nc) {
      if (c->dead || c->kind == C_FIX) continue;
      m = con_res(s, c, r);
      nv = con_vars(s, c, v);
    }
    else {                                                   /* both ends of an arc are equally far from its centre */
      const SEnt *e = &s->e[i - s->nc];
      if (e->dead || e->kind != E_ARC) continue;
      arc.kind = C_ON;
      arc.a = e->p[2];
      arc.b = ~(i - s->nc);
      arc.c = NONE;
      c = &arc;
      m = con_res(s, c, r);
      nv = con_vars(s, c, v);
    }
    for (k = 0; k < m; k++) {
      PUSH(R, n, (JR) {0});
      R[n - 1].con = i < s->nc ? i : -1;
      R[n - 1].r = r[k];
    }
    for (j = 0; j < nv; j++) if (act[v[j]] >= 0) {
        double *x = var_at(s, v[j]), was = *x, h = 1e-5;
        *x = was + h;
        con_res(s, c, a);
        *x = was - h;
        con_res(s, c, b);
        *x = was;
        for (k = 0; k < m; k++) {
          JR *q = &R[n - m + k];
          double d = (a[k] - b[k]) / (2 * h);
          if (fabs(d) > 1e-9 && q->n < COUNT(q->e)) q->e[q->n++] = (JE) { act[v[j]], d };
        }
      }
  }
  *out = R;
  return n;
}
static int chol_solve(double *A, double *b, int n) {
  int i, j, k;
  for (i = 0; i < n; i++) for (j = 0; j <= i; j++) {
      double t = A[i * n + j];
      for (k = 0; k < j; k++) t -= A[i * n + k] * A[j * n + k];
      if (i == j) {
        if (t <= 0) return 0;
        A[i * n + i] = sqrt(t);
      }
      else A[i * n + j] = t / A[j * n + j];
    }
  for (i = 0; i < n; i++) {
    for (k = 0; k < i; k++) b[i] -= A[i * n + k] * b[k];
    b[i] /= A[i * n + i];
  }
  for (i = n - 1; i >= 0; i--) {
    for (k = i + 1; k < n; k++) b[i] -= A[k * n + i] * b[k];
    b[i] /= A[i * n + i];
  }
  return 1;
}
static double lm(Sketch *s, const int *act, const int *var, int n, int drag, double x, double y, int iters) {
  double lam = 1e-4, err = 1e300, *A = xalloc(sizeof(double) * (size_t)(n * n + 1)), *g = xalloc(sizeof(double) * (size_t)(n + 1)), *old = xalloc(sizeof(double) * (size_t)(n + 1));
  int it, i, j, k, m;
  JR *R;
  const double wd = 1e-2;
  for (it = 0; it < iters; it++) {
    double e = 0;
    m = jacobian(s, act, &R);
    for (i = 0; i < m; i++) e += R[i].r * R[i].r;
    if (drag >= 0) e += wd * ((s->p[drag].x - x) * (s->p[drag].x - x) + (s->p[drag].y - y) * (s->p[drag].y - y));
    err = e;
    if (e < 1e-22 || !n) {
      free(R);
      break;
    }
    memset(A, 0, sizeof(double) * (size_t)(n * n));
    memset(g, 0, sizeof(double) * (size_t)n);
    for (i = 0; i < m; i++) for (j = 0; j < R[i].n; j++) {
        g[R[i].e[j].col] -= R[i].e[j].d * R[i].r;
        for (k = 0; k < R[i].n; k++) A[R[i].e[j].col * n + R[i].e[k].col] += R[i].e[j].d * R[i].e[k].d;
      }
    free(R);
    if (drag >= 0) for (k = 0; k < 2; k++) {
        int c = act[drag * 2 + k];
        if (c < 0) continue;
        A[c * n + c] += wd;
        g[c] += wd * (k ? y - s->p[drag].y : x - s->p[drag].x);
      }
    for (i = 0; i < n; i++) old[i] = *var_at(s, var[i]);
    for (k = 0; k < 8; k++) {
      double *B = xdup(A, sizeof(double) * (size_t)(n * n)), *d = xdup(g, sizeof(double) * (size_t)n), ne = 0;
      int ok;
      for (i = 0; i < n; i++) B[i * n + i] += lam;
      ok = chol_solve(B, d, n);
      if (ok) {
        for (i = 0; i < n; i++) *var_at(s, var[i]) = old[i] + d[i];
        m = 0;
        for (i = 0; i < s->ne; i++) if (!s->e[i].dead && s->e[i].kind == E_CIRCLE && s->e[i].r <= 1e-6) ok = 0;
        for (i = 0; i < s->nc; i++) if (!s->c[i].dead) {
            double r[3];
            int q = con_res(s, &s->c[i], r);
            while (q--) ne += r[q] * r[q];
          }
        for (i = 0; i < s->ne; i++) if (!s->e[i].dead && s->e[i].kind == E_ARC) {
            V2 c = spt(s, s->e[i].p[0]), p = spt(s, s->e[i].p[2]);
            double q = hypot(p.x - c.x, p.y - c.y) - arc_r(s, &s->e[i]);
            ne += q * q;
          }
        if (drag >= 0) ne += wd * ((s->p[drag].x - x) * (s->p[drag].x - x) + (s->p[drag].y - y) * (s->p[drag].y - y));
      }
      free(B);
      free(d);
      if (ok && ne <= e) {
        lam = fmax(lam * .1, 1e-12);
        break;
      }
      for (i = 0; i < n; i++) *var_at(s, var[i]) = old[i];
      lam *= 10;
    }
    if (k == 8) break;
  }
  free(A);
  free(g);
  free(old);
  return err;
}
int sk_solve(Sketch *s, int drag, double x, double y) {
  int nv = 2 * s->np + s->ne, *act = xalloc(sizeof(int) * (size_t)(nv + 1)), *var = xalloc(sizeof(int) * (size_t)(nv + 1)), i, j, k, n = 0, m, rank = 0, ok;
  JR *R;
  double *M;
  int *piv;
  for (i = 0; i < nv; i++) act[i] = -1;
  for (i = 0; i < s->nc; i++) if (!s->c[i].dead && s->c[i].kind == C_FIX && s->c[i].a >= 0) act[s->c[i].a * 2] = -2;
  for (i = 0; i < s->np; i++) if (!s->p[i].dead && !s->p[i].fix && act[2 * i] != -2) for (k = 0; k < 2; k++) {
        act[2 * i + k] = n;
        var[n++] = 2 * i + k;
      }
  for (i = 0; i < s->ne; i++) if (!s->e[i].dead && s->e[i].kind == E_CIRCLE) {
      act[2 * s->np + i] = n;
      var[n++] = 2 * s->np + i;
    }
  for (i = 0; i < s->np; i++) if (act[2 * i] == -2) act[2 * i] = -1;
  if (drag >= 0) lm(s, act, var, n, drag, x, y, 12);
  lm(s, act, var, n, -1, 0, 0, 60);
  m = jacobian(s, act, &R);
  M = xalloc(sizeof(double) * (size_t)(m * n + 1));
  piv = xalloc(sizeof(int) * (size_t)(m + n + 1));
  ok = 1;
  s->bad = 0;
  for (i = 0; i < s->nc; i++) s->c[i].bad = 0;
  for (i = 0; i < m; i++) {
    for (j = 0; j < R[i].n; j++) M[i * n + R[i].e[j].col] += R[i].e[j].d;
    if (fabs(R[i].r) > 1e-6) {
      ok = 0;
      if (R[i].con >= 0 && !s->c[R[i].con].bad) {
        s->c[R[i].con].bad = 1;
        s->bad++;
      }
    }
  }
  for (rank = 0; rank < m && rank < n; rank++) {             /* reduced rows: the rank and the columns left free */
    double best = 1e-6;
    int br = -1, bc = 0;
    for (i = rank; i < m; i++) for (j = 0; j < n; j++) if (fabs(M[i * n + j]) > best) {
          best = fabs(M[i * n + j]);
          br = i;
          bc = j;
        }
    if (br < 0) break;
    for (j = 0; j < n; j++) {
      double t = M[br * n + j];
      M[br * n + j] = M[rank * n + j];
      M[rank * n + j] = t;
    }
    for (j = 0; j < n; j++) if (j != bc) M[rank * n + j] /= M[rank * n + bc];
    M[rank * n + bc] = 1;
    for (i = 0; i < m; i++) if (i != rank && M[i * n + bc] != 0) {
        double f = M[i * n + bc];
        for (j = 0; j < n; j++) M[i * n + j] -= f * M[rank * n + j];
        M[i * n + bc] = 0;
      }
    piv[rank] = bc;
  }
  s->dof = n - rank;
  free(s->free_p);
  free(s->free_e);
  s->free_p = xalloc((size_t)s->np + 1);
  s->free_e = xalloc((size_t)s->ne + 1);
  {
    char *is = xalloc((size_t)n + 1), *fr = xalloc((size_t)n + 1);
    for (i = 0; i < rank; i++) is[piv[i]] = 1;
    for (j = 0; j < n; j++) fr[j] = !is[j];
    for (i = 0; i < rank; i++) for (j = 0; j < n; j++) if (!is[j] && fabs(M[i * n + j]) > 1e-6) fr[piv[i]] = 1;
    for (j = 0; j < n; j++) if (fr[j]) {
        if (var[j] < 2 * s->np) s->free_p[var[j] / 2] = 1;
        else s->free_e[var[j] - 2 * s->np] = 1;
      }
    free(is);
    free(fr);
  }
  for (i = 0; i < s->ne; i++) for (k = 0; k < s->e[i].n; k++) if (s->free_p[s->e[i].p[k]]) s->free_e[i] = 1;
  free(R);
  free(M);
  free(piv);
  free(act);
  free(var);
  return ok;
}

/* fonts for text in sketches */
unsigned char *(*font_loader)(int k, size_t *n);
void (*font_unloader)(unsigned char *d, size_t n);
static struct { stbtt_fontinfo f; int ok; } g_font[8];
static int g_nfont = -1;
static void fonts_load(void) {
  int i;
  if (g_nfont >= 0) return;
  g_nfont = 0;
  for (i = 0; font_loader && i < COUNT(g_font); i++) {
    size_t n = 0;
    unsigned char *d = font_loader(i, &n);
    int o;
    if (!d) break;
    o = stbtt_GetFontOffsetForIndex(d, 0);
    if (o < 0 || !stbtt_InitFont(&g_font[g_nfont].f, d, o)) {
      if (font_unloader) font_unloader(d, n);
      else free(d);
    }
    else g_nfont++;
  }
}
typedef struct { V2 *p; int n; } Pts;
static void pts_add(Pts *o, V2 p) {
  if (o->n && hypot(o->p[o->n - 1].x - p.x, o->p[o->n - 1].y - p.y) < 1e-7) return;
  PUSH(o->p, o->n, p);
}
/* outlines of a text as closed polylines */
static int text_loops(const char *s, V2 at, double size, Pts **out) {
  int cp, n = 0, i, k;
  double x = at.x;
  Pts *l = NULL;
  fonts_load();
  while ((cp = u8_get(&s))) {
    int f, g = 0, adv = 0, lsb, nv;
    stbtt_vertex *v;
    double sc;
    V2 p = at;
    for (f = 0; f < g_nfont && !(g = stbtt_FindGlyphIndex(&g_font[f].f, cp)); f++);
    if (f == g_nfont) {
      x += size * .5;
      continue;
    }
    sc = stbtt_ScaleForMappingEmToPixels(&g_font[f].f, 1) * size;
    stbtt_GetGlyphHMetrics(&g_font[f].f, g, &adv, &lsb);
    nv = stbtt_GetGlyphShape(&g_font[f].f, g, &v);
    for (i = 0; i < nv; i++) {
      V2 q = v2(x + v[i].x * sc, at.y + v[i].y * sc), a = v2(x + v[i].cx * sc, at.y + v[i].cy * sc), b = v2(x + v[i].cx1 * sc, at.y + v[i].cy1 * sc);
      if (v[i].type == STBTT_vmove) {
        PUSH(l, n, (Pts) {0});
        pts_add(&l[n - 1], q);
      }
      else if (n) for (k = 1; k <= (v[i].type == STBTT_vline ? 1 : 6); k++) {
          double t = k / 6., o = 1 - t;
          if (v[i].type == STBTT_vline) pts_add(&l[n - 1], q);
          else if (v[i].type == STBTT_vcurve) pts_add(&l[n - 1], v2(o * o * p.x + 2 * o * t * a.x + t * t * q.x, o * o * p.y + 2 * o * t * a.y + t * t * q.y));
          else pts_add(&l[n - 1], v2(o * o * o * p.x + 3 * o * o * t * a.x + 3 * o * t * t * b.x + t * t * t * q.x, o * o * o * p.y + 3 * o * o * t * a.y + 3 * o * t * t * b.y + t * t * t * q.y));
        }
      p = q;
    }
    stbtt_FreeShape(&g_font[f].f, v);
    x += adv * sc;
  }
  for (i = k = 0; i < n; i++) {
    Pts *q = &l[i];
    if (q->n > 1 && hypot(q->p[0].x - q->p[q->n - 1].x, q->p[0].y - q->p[q->n - 1].y) < 1e-6) q->n--;
    if (q->n < 3) {
      free(q->p);
      continue;
    }
    l[k++] = *q;
  }
  *out = l;
  return k;
}
unsigned char *glyph(int cp, float px, int *w, int *h, int *x, int *y, float *adv) {
  int f, g = 0, a, l;
  float sc;
  unsigned char *b, *o;
  *w = *h = *x = *y = 0;
  *adv = px / 2;
  fonts_load();
  for (f = 0; f < g_nfont && !(g = stbtt_FindGlyphIndex(&g_font[f].f, cp)); f++);
  if (f == g_nfont) return NULL;
  sc = stbtt_ScaleForMappingEmToPixels(&g_font[f].f, px);
  stbtt_GetGlyphHMetrics(&g_font[f].f, g, &a, &l);
  *adv = (float)a * sc;
  b = stbtt_GetGlyphBitmap(&g_font[f].f, sc, sc, g, w, h, x, y);
  if (!b) return NULL;
  o = xalloc((size_t)(*w * *h));
  memcpy(o, b, (size_t)(*w * *h));
  stbtt_FreeBitmap(b, NULL);
  return o;
}
static int arc_steps(double r) {                             /* for a full turn: 5 um off at most, a multiple of 8 */
  double a = r > .02 ? 2 * acos(1 - .005 / r) : 1;
  int n = (int)ceil(2 * M_PI / a);
  return CLAMP((n + 7) / 8 * 8, 32, 160);
}
static int cmp_d(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}
int sk_curve(const Sketch *s, int ei, V2 **out, int fine) {
  const SEnt *e = &s->e[ei];
  Pts o = {0};
  int i, k;
  *out = NULL;
  if (e->dead) return 0;
  if (e->kind == E_LINE) {
    PUSH(o.p, o.n, spt(s, e->p[0]));
    PUSH(o.p, o.n, spt(s, e->p[1]));
  }
  else if (e->kind == E_CIRCLE || e->kind == E_ARC) {
    V2 c = spt(s, e->p[0]), a, b;
    double r = arc_r(s, e), a0 = 0, sw = 2 * M_PI, *t;
    int n, nt = 0;
    if (e->kind == E_ARC) {
      a = spt(s, e->p[1]), b = spt(s, e->p[2]);
      a0 = atan2(a.y - c.y, a.x - c.x);
      sw = atan2(b.y - c.y, b.x - c.x) - a0;
      while (sw <= 1e-9) sw += 2 * M_PI;
    }
    n = MAX((int)ceil(arc_steps(r) * sw / (2 * M_PI) - 1e-6), 2);
    t = xalloc(sizeof(double) * (size_t)(n + 1 + s->np));
    for (i = 0; i <= n; i++) t[nt++] = sw * i / n;
    if (fine) for (i = 0; i < s->np; i++) if (!s->p[i].dead) {     /* corners of other curves that lie on this one */
          double w = atan2(s->p[i].y - c.y, s->p[i].x - c.x) - a0;
          if (fabs(hypot(s->p[i].x - c.x, s->p[i].y - c.y) - r) > 2e-6) continue;
          while (w < 0) w += 2 * M_PI;
          while (w >= 2 * M_PI) w -= 2 * M_PI;
          if (w > 1e-7 && w < sw - 1e-7) t[nt++] = w;
        }
    qsort(t, (size_t)nt, sizeof *t, cmp_d);
    for (i = 0; i < nt; i++) {
      double w = (a0 + t[i]) / DEG;
      if (e->kind == E_ARC && (i == 0 || i == nt - 1)) PUSH(o.p, o.n, i ? b : a);
      else if (!i || (t[i] - t[i - 1]) * r > 1e-5) PUSH(o.p, o.n, v2(c.x + r * sin_deg(w + 90), c.y + r * sin_deg(w)));
    }
    if (e->kind == E_CIRCLE) o.p[o.n - 1] = o.p[0];
    free(t);
  }
  else if (e->kind == E_SPLINE && e->n >= 2) {               /* centripetal Catmull-Rom through the points */
    int cl = e->n > 3 && e->p[0] == e->p[e->n - 1], n = e->n;
    for (i = 0; i + 1 < n; i++) {
      V2 p1 = spt(s, e->p[i]), p2 = spt(s, e->p[i + 1]);
      V2 p0 = i ? spt(s, e->p[i - 1]) : cl ? spt(s, e->p[n - 2]) : v2(2 * p1.x - p2.x, 2 * p1.y - p2.y);
      V2 p3 = i + 2 < n ? spt(s, e->p[i + 2]) : cl ? spt(s, e->p[1]) : v2(2 * p2.x - p1.x, 2 * p2.y - p1.y);
      double d1 = sqrt(hypot(p1.x - p0.x, p1.y - p0.y)) + 1e-9, d2 = sqrt(hypot(p2.x - p1.x, p2.y - p1.y)) + 1e-9, d3 = sqrt(hypot(p3.x - p2.x, p3.y - p2.y)) + 1e-9;
      V2 m1, m2;
      m1.x = (p1.x - p0.x) / d1 - (p2.x - p0.x) / (d1 + d2) + (p2.x - p1.x) / d2, m1.y = (p1.y - p0.y) / d1 - (p2.y - p0.y) / (d1 + d2) + (p2.y - p1.y) / d2;
      m2.x = (p2.x - p1.x) / d2 - (p3.x - p1.x) / (d2 + d3) + (p3.x - p2.x) / d3, m2.y = (p2.y - p1.y) / d2 - (p3.y - p1.y) / (d2 + d3) + (p3.y - p2.y) / d3;
      for (k = i ? 1 : 0; k <= 12; k++) {
        double t = k / 12., t2 = t * t, t3 = t2 * t, h1 = 2 * t3 - 3 * t2 + 1, h2 = t3 - 2 * t2 + t, h3 = -2 * t3 + 3 * t2, h4 = t3 - t2;
        PUSH(o.p, o.n, k == 12 ? p2 : !k ? p1 : v2(h1 * p1.x + h2 * d2 * m1.x + h3 * p2.x + h4 * d2 * m2.x, h1 * p1.y + h2 * d2 * m1.y + h3 * p2.y + h4 * d2 * m2.y));
      }
    }
  }
  *out = o.p;
  return o.n;
}

/* ── closed regions of a sketch ────────────────────────────────────── */
void regions_free(Region *r, int n) {
  int i, k;
  for (i = 0; i < n; i++) {
    for (k = 0; k < r[i].n; k++) {
      free(r[i].l[k].p);
      free(r[i].l[k].e);
    }
    free(r[i].l);
  }
  free(r);
}
static int loop_in(const Loop *l, V2 p) {
  int i, in = 0;
  for (i = 0; i < l->n; i++) {
    V2 a = l->p[i], b = l->p[(i + 1) % l->n];
    if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y)) in = !in;
  }
  return in;
}
int region_hit(const Region *r, V2 p) {
  int i;
  if (!r->n || !loop_in(&r->l[0], p)) return 0;
  for (i = 1; i < r->n; i++) if (loop_in(&r->l[i], p)) return 0;
  return 1;
}
static double loop_area(const Loop *l) {
  double a = 0;
  int i;
  for (i = 0; i < l->n; i++) a += orient(l->p[0], l->p[i], l->p[(i + 1) % l->n]) / 2;
  return a;
}
typedef struct { int a, b, e; double ang; } Half;
static int cmp_half(const void *x, const void *y) {
  const Half *p = x, *q = y;
  return p->a != q->a ? (p->a < q->a ? -1 : 1) : p->ang < q->ang ? -1 : p->ang > q->ang;
}
static int cmp_hab(const void *x, const void *y) {
  const Half *p = x, *q = y;
  return p->a != q->a ? (p->a < q->a ? -1 : 1) : p->b != q->b ? (p->b < q->b ? -1 : 1) : p->e - q->e;
}
/* Outlines and holes from loops: positive ones are outlines. */
static int nest(Loop *l, int n, Region **out) {
  int i, k, nr = 0;
  Region *r = NULL;
  double *a = xalloc(sizeof(double) * (size_t)(n + 1));
  int *own = xalloc(sizeof(int) * (size_t)(n + 1));
  for (i = 0; i < n; i++) if ((a[i] = loop_area(&l[i])) > 1e-9) {
      Region q = {0};
      own[i] = nr;
      q.area = a[i];
      PUSH(q.l, q.n, l[i]);
      PUSH(r, nr, q);
    }
  for (i = 0; i < n; i++) if (a[i] < 0) {
      int best = -1;
      l[i].hole = 1;
      if (a[i] < -1e-9) for (k = 0; k < n; k++) if (a[k] > -a[i] + 1e-9 && (best < 0 || a[k] < a[best])) {
            V2 p = v2((l[i].p[0].x + l[i].p[1].x) / 2, (l[i].p[0].y + l[i].p[1].y) / 2);
            if (loop_in(&l[k], p)) best = k;
          }
      if (best < 0) {
        free(l[i].p);
        free(l[i].e);
        continue;
      }
      PUSH(r[own[best]].l, r[own[best]].n, l[i]);
      r[own[best]].area += a[i];
    }
    else if (a[i] <= 1e-9) {
      free(l[i].p);
      free(l[i].e);
    }
  for (i = 0; i < nr; i++) {                                 /* the middle of the largest triangle */
    int ln[1024], tot = 0, (*t)[3], nt, m = MIN(r[i].n, 1024);
    V2 *p;
    double best = 0;
    for (k = 0; k < m; k++) tot += ln[k] = r[i].l[k].n;
    p = xalloc(sizeof *p * (size_t)(tot + 1));
    for (k = tot = 0; k < m; tot += ln[k++]) memcpy(p + tot, r[i].l[k].p, sizeof *p * (size_t)ln[k]);
    nt = triangulate(p, ln, m, &t);
    for (k = 0; k < nt; k++) {
      double ar = orient(p[t[k][0]], p[t[k][1]], p[t[k][2]]) * (.01 + tri_q(p[t[k][0]], p[t[k][1]], p[t[k][2]]));
      if (ar <= best) continue;
      best = ar;
      r[i].in = v2((p[t[k][0]].x + p[t[k][1]].x + p[t[k][2]].x) / 3, (p[t[k][0]].y + p[t[k][1]].y + p[t[k][2]].y) / 3);
    }
    free(t);
    free(p);
  }
  free(a);
  free(own);
  *out = r;
  return nr;
}
typedef struct { double t; V2 p; } Cut;
static int cmp_cut(const void *a, const void *b) {
  double x = ((const Cut *)a)->t, y = ((const Cut *)b)->t;
  return x < y ? -1 : x > y;
}
/* The faces of the drawing that the curves make together. */
static int segs_regions(const Seg *s, int n, Region **out) {
  V3 *pt = NULL, *wp;
  Half *h = NULL;
  int np = 0, nh = 0, i, j, k, *map, nw, any, nl = 0, *deg, *first;
  Loop *l = NULL;
  char *used;
  for (i = 0; i < n; i++) {
    Cut *c = NULL;
    int nc = 0;
    V2 a = s[i].a, b = s[i].b, d = v2(b.x - a.x, b.y - a.y);
    double len = hypot(d.x, d.y);
    if (len < WELD) continue;
    PUSH(c, nc, (Cut) { 0, a });
    PUSH(c, nc, (Cut) { 1, b });
    for (j = 0; j < n; j++) if (j != i) {
        V2 p = s[j].a, q = s[j].b, f = v2(q.x - p.x, q.y - p.y);
        double x, t, u, fl = hypot(f.x, f.y);
        if (fmax(p.x, q.x) < fmin(a.x, b.x) - WELD || fmin(p.x, q.x) > fmax(a.x, b.x) + WELD || fmax(p.y, q.y) < fmin(a.y, b.y) - WELD || fmin(p.y, q.y) > fmax(a.y, b.y) + WELD || fl < WELD) continue;
        for (k = 0; k < 2; k++) {                            /* an end of the other one on this one */
          V2 e = k ? q : p;
          t = ((e.x - a.x) * d.x + (e.y - a.y) * d.y) / len / len;
          if (t * len > WELD && (1 - t) * len > WELD && fabs(orient(a, b, e)) / len < WELD) PUSH(c, nc, (Cut) { t, e });
        }
        x = d.x * f.y - d.y * f.x;
        if (fabs(x) < 1e-12 * len * fl) continue;
        t = ((p.x - a.x) * f.y - (p.y - a.y) * f.x) / x;
        u = ((p.x - a.x) * d.y - (p.y - a.y) * d.x) / x;
        if (t * len > WELD && (1 - t) * len > WELD && u * fl > WELD && (1 - u) * fl > WELD) PUSH(c, nc, (Cut) { t, i < j ? v2(a.x + d.x * t, a.y + d.y * t) : v2(p.x + f.x * u, p.y + f.y * u) });
      }
    qsort(c, (size_t)nc, sizeof *c, cmp_cut);
    for (k = 0; k + 1 < nc; k++) {
      PUSH(pt, np, v3(c[k].p.x, c[k].p.y, 0));
      PUSH(pt, np, v3(c[k + 1].p.x, c[k + 1].p.y, 0));
      PUSH(h, nh, (Half) { np - 2, np - 1, s[i].e, 0 });
    }
    free(c);
  }
  map = weld(pt, np, &wp, &nw);
  for (i = j = 0; i < nh; i++) {
    Half q = h[i];
    q.a = map[q.a], q.b = map[q.b];
    if (q.a == q.b) continue;
    if (q.a > q.b) k = q.a, q.a = q.b, q.b = k;
    h[j++] = q;
  }
  nh = j;
  qsort(h, (size_t)nh, sizeof *h, cmp_hab);
  for (i = j = 0; i < nh; i++) if (!j || h[i].a != h[j - 1].a || h[i].b != h[j - 1].b) h[j++] = h[i];
  nh = j;
  deg = xalloc(sizeof(int) * (size_t)(nw + 2));
  for (i = 0; i < nh; i++) deg[h[i].a]++, deg[h[i].b]++;
  do {                                                       /* loose ends enclose nothing */
    any = 0;
    for (i = j = 0; i < nh; i++) if (deg[h[i].a] < 2 || deg[h[i].b] < 2) {
        deg[h[i].a]--, deg[h[i].b]--;
        any = 1;
      }
      else h[j++] = h[i];
    nh = j;
  } while (any);
  for (i = 0, k = nh; i < k; i++) {
    Half q = h[i];
    j = q.a, q.a = q.b, q.b = j;
    PUSH(h, nh, q);
  }
  for (i = 0; i < nh; i++) h[i].ang = atan2(wp[h[i].b].y - wp[h[i].a].y, wp[h[i].b].x - wp[h[i].a].x);
  qsort(h, (size_t)nh, sizeof *h, cmp_half);
  first = xalloc(sizeof(int) * (size_t)(nw + 2));
  for (i = nh - 1; i >= 0; i--) first[h[i].a] = i;
  used = xalloc((size_t)nh + 1);
  for (i = 0; i < nh; i++) if (!used[i]) {
      Loop q = {0};
      int c = i, ne = 0;
      while (!used[c]) {
        int v = h[c].b, f = first[v], o;
        used[c] = 1;
        PUSH(q.p, q.n, v2(wp[h[c].a].x, wp[h[c].a].y));
        PUSH(q.e, ne, h[c].e);
        for (o = f; o < nh && h[o].a == v && h[o].b != h[c].a; o++);
        if (o == f) for (; o + 1 < nh && h[o + 1].a == v; o++);
        else o--;
        c = o;                                               /* the next one clockwise keeps the face on the left */
      }
      PUSH(l, nl, q);
    }
  free(h);
  free(deg);
  free(first);
  free(used);
  free(map);
  free(wp);
  free(pt);
  i = nest(l, nl, out);
  free(l);
  return i;
}
static Seg *sk_segs(const Sketch *s, int *n) {
  Seg *g = NULL;
  int i, k, m;
  *n = 0;
  for (i = 0; i < s->ne; i++) if (!s->e[i].dead && !s->e[i].cons) {
      V2 *p;
      if (s->e[i].kind == E_TEXT) {
        Pts *l;
        int nl = text_loops(s->e[i].text ? s->e[i].text : "", spt(s, s->e[i].p[0]), s->e[i].r, &l), j;
        for (j = 0; j < nl; j++) {
          for (k = 0; k < l[j].n; k++) PUSH(g, *n, (Seg) { l[j].p[k], l[j].p[(k + 1) % l[j].n], i });
          free(l[j].p);
        }
        free(l);
        continue;
      }
      m = sk_curve(s, i, &p, 1);
      for (k = 0; k + 1 < m; k++) PUSH(g, *n, (Seg) { p[k], p[k + 1], i });
      free(p);
    }
  return g;
}
int sk_regions(const Sketch *s, Region **out) {
  int n, r;
  Seg *g = sk_segs(s, &n);
  r = segs_regions(g, n, out);
  free(g);
  return r;
}
/* Several regions as one shape: the lines between neighbours go away. */
static int regions_merge(const Region *r, const char *take, int n, Region **out) {
  V3 *p = NULL, *w;
  Half *h = NULL;
  Loop *l = NULL;
  int np = 0, nh = 0, i, j, k, *map, nw, nl = 0;
  char *used;
  for (i = 0; i < n; i++) if (take[i]) for (j = 0; j < r[i].n; j++) for (k = 0; k < r[i].l[j].n; k++) {
          const Loop *q = &r[i].l[j];
          PUSH(p, np, v3(q->p[k].x, q->p[k].y, 0));
          PUSH(p, np, v3(q->p[(k + 1) % q->n].x, q->p[(k + 1) % q->n].y, 0));
          PUSH(h, nh, (Half) { np - 2, np - 1, q->e[k], 0 });
        }
  map = weld(p, np, &w, &nw);
  for (i = 0; i < nh; i++) {
    h[i].a = map[h[i].a], h[i].b = map[h[i].b];
    h[i].ang = atan2(w[h[i].b].y - w[h[i].a].y, w[h[i].b].x - w[h[i].a].x);
  }
  used = xalloc((size_t)nh + 1);
  qsort(h, (size_t)nh, sizeof *h, cmp_hab);
  {
    HMap m = hm_new(nh + 1);
    for (i = 0; i < nh; i++) hm_put(&m, ekey(h[i].a, h[i].b), i);
    for (i = 0; i < nh; i++) if ((k = hm_get(&m, ekey(h[i].b, h[i].a))) >= 0) used[i] = used[k] = 1;
    free(m.h);
  }
  for (i = 0; i < nh; i++) if (!used[i]) {
      Loop q = {0};
      int c = i, ne = 0;
      while (c >= 0) {
        int lo = 0, hi = nh, best = -1;
        double bt = 1e300;
        used[c] = 1;
        PUSH(q.p, q.n, v2(w[h[c].a].x, w[h[c].a].y));
        PUSH(q.e, ne, h[c].e);
        while (lo < hi) {
          k = (lo + hi) / 2;
          if (h[k].a < h[c].b) lo = k + 1;
          else hi = k;
        }
        for (; lo < nh && h[lo].a == h[c].b; lo++) if (!used[lo]) {
            double t = turn(v2(w[h[c].b].x - w[h[c].a].x, w[h[c].b].y - w[h[c].a].y), v2(w[h[lo].b].x - w[h[lo].a].x, w[h[lo].b].y - w[h[lo].a].y));
            if (t < bt) bt = t, best = lo;
          }
        c = best;
      }
      PUSH(l, nl, q);
    }
  free(used);
  free(h);
  free(map);
  free(w);
  free(p);
  i = nest(l, nl, out);
  free(l);
  return i;
}

/* ── editing curves ────────────────────────────────────────────────── */
static int in_arc(const Sketch *s, const SEnt *e, V2 p, double tol) {
  V2 c = spt(s, e->p[0]), a, b;
  double t, w;
  if (e->kind == E_CIRCLE) return 1;
  a = spt(s, e->p[1]), b = spt(s, e->p[2]);
  t = atan2(p.y - c.y, p.x - c.x) - atan2(a.y - c.y, a.x - c.x);
  w = atan2(b.y - c.y, b.x - c.x) - atan2(a.y - c.y, a.x - c.x);
  while (w <= 1e-9) w += 2 * M_PI;
  while (t < -tol) t += 2 * M_PI;
  while (t >= 2 * M_PI - tol) t -= 2 * M_PI;
  return t <= w + tol;
}
static int cross_ents(const Sketch *s, int i, int j, V2 *o) { /* where curve j crosses curve i, taken as unlimited */
  const SEnt *a = &s->e[i], *b = &s->e[j];
  int n = 0, k, m = 0;
  V2 q[2];
  if (a->kind == E_LINE && b->kind == E_LINE) {
    V2 p = spt(s, a->p[0]), r = spt(s, a->p[1]), u = spt(s, b->p[0]), w = spt(s, b->p[1]);
    double d = (r.x - p.x) * (w.y - u.y) - (r.y - p.y) * (w.x - u.x), t, v;
    if (fabs(d) < 1e-12) return 0;
    t = ((u.x - p.x) * (w.y - u.y) - (u.y - p.y) * (w.x - u.x)) / d;
    v = ((u.x - p.x) * (r.y - p.y) - (u.y - p.y) * (r.x - p.x)) / d;
    if (v < -1e-7 || v > 1 + 1e-7) return 0;
    o[0] = v2(p.x + (r.x - p.x) * t, p.y + (r.y - p.y) * t);
    return 1;
  }
  if (a->kind > E_ARC || b->kind > E_ARC) return 0;
  if (a->kind == E_LINE || b->kind == E_LINE) {
    const SEnt *l = a->kind == E_LINE ? a : b, *c = a->kind == E_LINE ? b : a;
    V2 p = spt(s, l->p[0]), r = spt(s, l->p[1]), z = spt(s, c->p[0]);
    double R = arc_r(s, c), L = hypot(r.x - p.x, r.y - p.y), t = ((z.x - p.x) * (r.x - p.x) + (z.y - p.y) * (r.y - p.y)) / L, d = ldist(z, p, r), h;
    if (fabs(d) > R) return 0;
    h = sqrt(R * R - d * d);
    for (k = -1; k <= 1; k += 2) {
      double v = (t + k * h) / L;
      if (l == b && (v < -1e-7 || v > 1 + 1e-7)) continue;
      q[m++] = v2(p.x + (r.x - p.x) * v, p.y + (r.y - p.y) * v);
    }
  }
  else {
    V2 p = spt(s, a->p[0]), r = spt(s, b->p[0]);
    double R = arc_r(s, a), Q = arc_r(s, b), d = hypot(r.x - p.x, r.y - p.y), x, h;
    if (d < 1e-9 || d > R + Q || d < fabs(R - Q)) return 0;
    x = (d * d + R * R - Q * Q) / (2 * d);
    h = sqrt(fmax(0, R * R - x * x));
    for (k = -1; k <= 1; k += 2) q[m++] = v2(p.x + (x * (r.x - p.x) - k * h * (r.y - p.y)) / d, p.y + (x * (r.y - p.y) + k * h * (r.x - p.x)) / d);
  }
  for (k = 0; k < m; k++) if (b->kind == E_LINE || in_arc(s, b, q[k], 1e-6)) o[n++] = q[k];
  return n;
}
int sk_trim(Sketch *s, int ei, V2 at) {                      /* take away the piece under the pointer, up to the next crossings */
  SEnt e = s->e[ei];
  double t = 0, lo = -1e300, hi = 1e300, a0 = 0, sw = 0, r = 0;
  V2 a, b, c;
  int j, k, n, lj = -1, hj = -1;
  if (e.kind > E_ARC) return 0;
  c = a = spt(s, e.p[0]);
  b = e.kind == E_CIRCLE ? a : spt(s, e.p[1]);
  if (e.kind == E_LINE) sw = 1;
  else {
    r = arc_r(s, &e);
    sw = 2 * M_PI;
    if (e.kind == E_ARC) {
      V2 z = spt(s, e.p[2]);
      a0 = atan2(b.y - a.y, b.x - a.x);
      sw = atan2(z.y - a.y, z.x - a.x) - a0;
      while (sw <= 1e-9) sw += 2 * M_PI;
    }
    else a0 = atan2(at.y - a.y, at.x - a.x) + M_PI;          /* the seam opposite the pointer */
  }
#define PARAM(q) (e.kind == E_LINE ? (((q).x - a.x) * (b.x - a.x) + ((q).y - a.y) * (b.y - a.y)) / ((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)) : fmod(atan2((q).y - c.y, (q).x - c.x) - a0 + 6 * M_PI, 2 * M_PI))
#define AT(t) (e.kind == E_LINE ? v2(a.x + (b.x - a.x) * (t), a.y + (b.y - a.y) * (t)) : v2(c.x + r * cos(a0 + (t)), c.y + r * sin(a0 + (t))))
  t = PARAM(at);
  for (j = 0; j < s->ne; j++) if (j != ei && !s->e[j].dead) {
      V2 q[2];
      n = cross_ents(s, ei, j, q);
      for (k = 0; k < n; k++) {
        double u = PARAM(q[k]);
        if (u < 1e-6 || u > sw - 1e-6) continue;
        if (u < t && u > lo) lo = u, lj = j;
        if (u > t && u < hi) hi = u, hj = j;
      }
    }
  if (lj < 0 && hj < 0) {
    sk_del_ent(s, ei);
    return 1;
  }
  if (e.kind == E_CIRCLE) {
    int p[3];
    V2 q;
    if (lj < 0 || hj < 0 || hi - lo < 1e-6) return 0;
    q = AT(hi), p[1] = sk_pt(s, q.x, q.y);
    q = AT(lo), p[2] = sk_pt(s, q.x, q.y);
    p[0] = sk_pt(s, c.x, c.y);
    j = sk_ent(s, E_ARC, 3, p, 0);
    s->e[j].cons = e.cons;
    sk_con(s, C_ON, p[1], ~hj, NONE, NULL);
    sk_con(s, C_ON, p[2], ~lj, NONE, NULL);
  }
  else for (k = 0; k < 2; k++) {
      int p[3], q = k ? hj : lj, i0 = e.kind == E_LINE ? 0 : 1;
      double u = k ? hi : lo;
      V2 z;
      if (q < 0) continue;
      z = AT(u);
      if (i0) p[0] = k && lj >= 0 ? sk_pt(s, c.x, c.y) : e.p[0];
      p[i0] = k ? sk_pt(s, z.x, z.y) : e.p[i0];
      p[i0 + 1] = k ? e.p[i0 + 1] : sk_pt(s, z.x, z.y);
      j = sk_ent(s, e.kind, i0 + 2, p, 0);
      s->e[j].cons = e.cons;
      sk_con(s, C_ON, k ? p[i0] : p[i0 + 1], ~q, NONE, NULL);
      if (e.kind == E_LINE) for (n = 0; n < s->nc; n++) if (!s->c[n].dead && s->c[n].a == ~ei && s->c[n].b == NONE && (s->c[n].kind == C_HORIZ || s->c[n].kind == C_VERT)) {
            sk_con(s, s->c[n].kind, ~j, NONE, NONE, NULL);
            break;
          }
    }
  sk_del_ent(s, ei);
  return 1;
}
int sk_fillet(Sketch *s, int p, double r) {                  /* round the corner of two lines */
  int l[2], n = 0, i, k, at[2], q[3], a;
  V2 P = spt(s, p), d[2];
  double th, x, L;
  for (i = 0; i < s->ne && n < 3; i++) if (!s->e[i].dead) for (k = 0; k < s->e[i].n; k++) if (s->e[i].p[k] == p) {
          if (s->e[i].kind != E_LINE || n == 2) return 0;
          l[n] = i;
          at[n++] = k;
        }
  if (n != 2) return 0;
  for (i = 0; i < 2; i++) {
    V2 o = spt(s, s->e[l[i]].p[!at[i]]);
    double len = hypot(o.x - P.x, o.y - P.y);
    d[i] = v2((o.x - P.x) / len, (o.y - P.y) / len);
  }
  th = acos(CLAMP(d[0].x * d[1].x + d[0].y * d[1].y, -1, 1));
  if (th < 1e-3 || th > M_PI - 1e-3) return 0;
  x = r / tan(th / 2);
  for (i = 0; i < 2; i++) {
    V2 o = spt(s, s->e[l[i]].p[!at[i]]);
    if (hypot(o.x - P.x, o.y - P.y) <= x) return 0;
  }
  L = r / sin(th / 2) / hypot(d[0].x + d[1].x, d[0].y + d[1].y);
  k = orient(P, v2(P.x + d[0].x, P.y + d[0].y), v2(P.x + d[1].x, P.y + d[1].y)) > 0;
  q[0] = sk_pt(s, P.x + (d[0].x + d[1].x) * L, P.y + (d[0].y + d[1].y) * L);
  q[k ? 2 : 1] = sk_pt(s, P.x + d[0].x * x, P.y + d[0].y * x);
  q[k ? 1 : 2] = sk_pt(s, P.x + d[1].x * x, P.y + d[1].y * x);
  a = sk_ent(s, E_ARC, 3, q, 0);
  for (i = 0; i < 2; i++) s->e[l[i]].p[at[i]] = q[(i == 0) == k ? 2 : 1];
  s->p[p].dead = 1;
  sk_sweep(s);
  for (i = 0; i < s->nc; i++) if (!s->c[i].dead && s->c[i].kind == C_DIST && ISE(s->c[i].a) && (~s->c[i].a == l[0] || ~s->c[i].a == l[1])) s->c[i].dead = 1;
  sk_con(s, C_TANG, ~l[0], ~a, NONE, NULL);
  sk_con(s, C_TANG, ~l[1], ~a, NONE, NULL);
  return 1;
}
int sk_offset(Sketch *s, int ei, double d) {                 /* the curve and all that continue it; d > 0: to the left or outwards */
  int *ch = NULL, *rev = NULL, n = 0, i, k, end, closed = 0, *np;
  V2 *P;
  if (s->e[ei].kind == E_CIRCLE) {
    int p = s->e[ei].p[0];
    double r = s->e[ei].r + d;
    if (r <= 0) return 0;
    i = sk_ent(s, E_CIRCLE, 1, &p, r);
    s->e[i].cons = s->e[ei].cons;
    return 1;
  }
  if (s->e[ei].kind != E_LINE && s->e[ei].kind != E_ARC) return 0;
#define EP(i, r, k) (s->e[i].p[(s->e[i].kind == E_ARC) + ((k) ^ (r))])
  PUSH(ch, n, ei);
  n = 0;
  PUSH(rev, n, 0);
  for (end = 0; end < 2 && !closed; end++) for (;;) {        /* first forwards, then backwards */
      int c = end ? 0 : n - 1, tip = EP(ch[c], rev[c], !end), nx = -1, nr = 0, cnt = 0;
      for (i = 0; i < s->ne; i++) if (!s->e[i].dead && (s->e[i].kind == E_LINE || s->e[i].kind == E_ARC) && i != ch[c]) for (k = 0; k < 2; k++) if (hypot(spt(s, EP(i, 0, k)).x - spt(s, tip).x, spt(s, EP(i, 0, k)).y - spt(s, tip).y) < 1e-6) {
              cnt++;
              nx = i;
              nr = end ? !k : k;
            }
      if (cnt != 1) break;
      if (nx == ch[end ? n - 1 : 0]) {
        closed = 1;
        break;
      }
      k = n;
      PUSH(ch, n, nx);
      PUSH(rev, k, nr);
      if (end) {
        memmove(ch + 1, ch, sizeof(int) * (size_t)(n - 1));
        memmove(rev + 1, rev, sizeof(int) * (size_t)(n - 1));
        ch[0] = nx;
        rev[0] = nr;
      }
    }
  P = xalloc(sizeof *P * (size_t)(n + 2));
  np = xalloc(sizeof(int) * (size_t)(n + 2));
  for (i = 0; i <= n; i++) {                                 /* the corner before curve i */
    int a = i ? i - 1 : closed ? n - 1 : -1, b = i < n ? i : closed ? 0 : -1, q;
    V2 nn[2], p = spt(s, b >= 0 ? EP(ch[b], rev[b], 0) : EP(ch[a], rev[a], 1));
    double m;
    for (q = 0; q < 2; q++) {                                /* normals of both curves there */
      int c = q ? b : a;
      nn[q] = v2(0, 0);
      if (c < 0) continue;
      if (s->e[ch[c]].kind == E_LINE) {
        V2 u = spt(s, EP(ch[c], rev[c], 0)), w = spt(s, EP(ch[c], rev[c], 1));
        double l = hypot(w.x - u.x, w.y - u.y);
        nn[q] = v2(-(w.y - u.y) / l, (w.x - u.x) / l);
      }
      else {
        V2 o = spt(s, s->e[ch[c]].p[0]);
        double l = hypot(p.x - o.x, p.y - o.y) * (rev[c] ? 1 : -1);
        nn[q] = v2((p.x - o.x) / l, (p.y - o.y) / l);
      }
    }
    if (a < 0) nn[0] = nn[1];
    if (b < 0) nn[1] = nn[0];
    m = 1 + nn[0].x * nn[1].x + nn[0].y * nn[1].y;
    if (m < .05) m = .05;
    P[i] = v2(p.x + (nn[0].x + nn[1].x) * d / m, p.y + (nn[0].y + nn[1].y) * d / m);
  }
  for (i = 0; i <= n; i++) np[i] = closed && i == n ? np[0] : sk_pt(s, P[i].x, P[i].y);
  for (i = 0; i < n; i++) {
    SEnt e = s->e[ch[i]];
    int p[3];
    if (e.kind == E_LINE) {
      p[0] = np[i], p[1] = np[i + 1];
      k = sk_ent(s, E_LINE, 2, p, 0);
      sk_con(s, C_PARA, ~ch[i], ~k, NONE, NULL);
    }
    else {
      p[0] = e.p[0], p[1] = np[rev[i] ? i + 1 : i], p[2] = np[rev[i] ? i : i + 1];
      k = sk_ent(s, E_ARC, 3, p, 0);
    }
    s->e[k].cons = e.cons;
  }
  free(ch);
  free(rev);
  free(P);
  free(np);
  return n;
}

/* ── shapes from profiles ──────────────────────────────────────────── */
typedef struct {                                             /* regions of one sketch or one face, in their plane */
  Frame fr;
  Region *r;
  int n;
  const Sketch *sk;
} Shape;
static Surf side_surf(const Shape *s, int e, uint32_t id, V2 a, V2 b, V3 dir) {
  const SEnt *q = s->sk && e >= 0 && e < s->sk->ne ? &s->sk->e[e] : NULL;
  V3 p = fr_pt(&s->fr, a.x, a.y);
  if (q && (q->kind == E_CIRCLE || q->kind == E_ARC)) {
    V2 c = spt(s->sk, q->p[0]);
    return surf(SF_CYL, id, e, fr_pt(&s->fr, c.x, c.y), dir, arc_r(s->sk, q));
  }
  if (q && q->kind != E_LINE) return surf(SF_FREE, id, e, p, dir, 0);
  return surf(SF_PLANE, id, e, p, vnorm(vcross(vsub(fr_pt(&s->fr, b.x, b.y), p), dir)), 0);
}
static int sharp(V2 a, V2 b, V2 c) {
  double x = (b.x - a.x) * (c.x - b.x) + (b.y - a.y) * (c.y - b.y);
  return x < .85 * hypot(b.x - a.x, b.y - a.y) * hypot(c.x - b.x, c.y - b.y);
}
static void cap(TB *b, const Region *r, const int *base, int s, int flip) {        /* base: first vertex of each loop */
  int k, i, tot = 0, *ln = xalloc(sizeof(int) * (size_t)r->n), *id, (*t)[3], nt;
  V2 *p;
  for (k = 0; k < r->n; k++) tot += ln[k] = r->l[k].n;
  p = xalloc(sizeof *p * (size_t)tot);
  id = xalloc(sizeof(int) * (size_t)tot);
  for (k = tot = 0; k < r->n; k++) for (i = 0; i < ln[k]; i++) {
      p[tot] = r->l[k].p[i];
      id[tot++] = base[k] + i;
    }
  nt = triangulate(p, ln, r->n, &t);
  for (i = 0; i < nt; i++) tb_t(b, id[t[i][0]], id[t[i][flip ? 2 : 1]], id[t[i][flip ? 1 : 2]], s);
  free(t);
  free(ln);
  free(p);
  free(id);
}
static Mesh *extrude(const Shape *s, double z0, double z1, double taper, uint32_t id) {
  TB b = {0};
  int i, k, j, bot, top, piece = 0;
  double h = z1 - z0, in = fabs(h) * tan(taper * DEG);
  bot = tb_s(&b, surf(SF_PLANE, id, SUB_BOTTOM, vmad(s->fr.o, s->fr.z, z0), vmul(s->fr.z, h > 0 ? -1 : 1), 0));
  top = tb_s(&b, surf(SF_PLANE, id, SUB_TOP, vmad(s->fr.o, s->fr.z, z1), vmul(s->fr.z, h > 0 ? 1 : -1), 0));
  for (i = 0; i < s->n; i++) {
    const Region *r = &s->r[i];
    int *b0 = xalloc(sizeof(int) * (size_t)r->n), *b1 = xalloc(sizeof(int) * (size_t)r->n);
    for (k = 0; k < r->n; k++) {
      const Loop *l = &r->l[k];
      int n = l->n;
      b0[k] = b.nv;
      for (j = 0; j < n; j++) tb_v(&b, vmad(fr_pt(&s->fr, l->p[j].x, l->p[j].y), s->fr.z, z0));
      b1[k] = b.nv;
      for (j = 0; j < n; j++) {
        V2 p = l->p[j], q = l->p[(j + n - 1) % n], w = l->p[(j + 1) % n], u, v;
        double a = hypot(p.x - q.x, p.y - q.y), c = hypot(w.x - p.x, w.y - p.y), m;
        u = v2(-(p.y - q.y) / a, (p.x - q.x) / a), v = v2(-(w.y - p.y) / c, (w.x - p.x) / c);
        m = fmax(1 + u.x * v.x + u.y * v.y, .1);
        tb_v(&b, vmad(fr_pt(&s->fr, p.x + (u.x + v.x) * in / m, p.y + (u.y + v.y) * in / m), s->fr.z, z1));
      }
      for (j = 0; j < n; j++) {
        int o = (j + 1) % n;
        Surf f = side_surf(s, l->e[j], id, l->p[j], l->p[o], vmul(s->fr.z, h > 0 ? 1 : -1));
        if (f.kind == SF_FREE && sharp(l->p[(j + n - 1) % n], l->p[j], l->p[o])) piece = (piece + 1) & 511;
        if (f.kind == SF_FREE) f.sub += piece * SUB_PIECE;
        if (in != 0 && f.kind == SF_CYL) f.kind = SF_CONE;
        if (in != 0 && f.kind == SF_PLANE) f.ax = vnorm(vcross(vsub(b.v[b0[k] + o], b.v[b0[k] + j]), vsub(b.v[b1[k] + j], b.v[b0[k] + j])));
        if (in != 0 && f.kind == SF_PLANE && h < 0) f.ax = vmul(f.ax, 1);
        tb_quad(&b, b0[k] + j, b0[k] + o, b1[k] + o, b1[k] + j, tb_s(&b, f));
      }
    }
    cap(&b, r, b0, bot, 1);
    cap(&b, r, b1, top, 0);
    free(b0);
    free(b1);
  }
  return tb_mesh(&b, 1);
}
static Mesh *revolve(const Shape *s, V3 o, V3 ax, double a0, double a1, uint32_t id, const char **err) {
  TB b = {0};
  int i, k, j, q, n, full = fabs(a1 - a0) > 360 - 1e-9, bot, top, side = 0, piece = 0;
  double rmax = 0;
  V3 out = vnorm(vcross(ax, s->fr.z));
  ax = vnorm(ax);
  if (fabs(vdot(ax, s->fr.z)) > 1e-6 || fabs(vdot(vsub(o, s->fr.o), s->fr.z)) > 1e-5) {
    *err = _("Put the axis on the plane of the profile");
    return NULL;
  }
  for (i = 0; i < s->n; i++) for (j = 0; j < s->r[i].l[0].n; j++) {
      double r = vdot(vsub(fr_pt(&s->fr, s->r[i].l[0].p[j].x, s->r[i].l[0].p[j].y), o), out);
      if (fabs(r) > 1e-6) {
        if (side && side != (r > 0 ? 1 : -1)) {
          *err = _("The profile crosses the axis");
          return NULL;
        }
        side = r > 0 ? 1 : -1;
      }
      rmax = fmax(rmax, fabs(r));
    }
  if (!side) return NULL;
  n = MAX((int)ceil(arc_steps(rmax) * fabs(a1 - a0) / 360 - 1e-9), 2);
  bot = tb_s(&b, surf(SF_PLANE, id, SUB_BOTTOM, o, v3(0, 0, 0), 0));
  top = tb_s(&b, surf(SF_PLANE, id, SUB_TOP, o, v3(0, 0, 0), 0));
  for (i = 0; i < s->n; i++) {
    const Region *r = &s->r[i];
    int *base = xalloc(sizeof(int) * (size_t)r->n), *last = xalloc(sizeof(int) * (size_t)r->n);
    for (k = 0; k < r->n; k++) {
      const Loop *l = &r->l[k];
      base[k] = b.nv;
      for (q = 0; q <= n; q++) {
        Mat m = mat_rot(o, ax, full && q == n ? a0 : a0 + (a1 - a0) * q / n);
        if (q == n) last[k] = b.nv;
        for (j = 0; j < l->n; j++) {
          V3 p = fr_pt(&s->fr, l->p[j].x, l->p[j].y), d = vsub(p, o);
          if (fabs(vdot(d, out)) < 1e-6) p = vmad(o, ax, vdot(d, ax));
          tb_v(&b, mat_pt(&m, p));
        }
      }
      for (j = 0; j < l->n; j++) {
        int w = (j + 1) % l->n, sf;
        V3 p = fr_pt(&s->fr, l->p[j].x, l->p[j].y), e = vsub(fr_pt(&s->fr, l->p[w].x, l->p[w].y), p);
        double r0 = fabs(vdot(vsub(p, o), out)), c = fabs(vdot(vnorm(e), ax));
        Surf f = side_surf(s, l->e[j], id, l->p[j], l->p[w], s->fr.z);
        if (f.kind == SF_PLANE) {
          if (c > 1 - 1e-9) f = surf(SF_CYL, id, l->e[j], o, ax, r0);
          else if (c < 1e-6) f = surf(SF_PLANE, id, l->e[j], p, vmul(ax, vdot(vcross(e, s->fr.z), ax) > 0 ? 1 : -1), 0);
          else f = surf(SF_CONE, id, l->e[j], o, ax, r0);
        }
        else if (f.kind == SF_CYL) {
          double t = vdot(vsub(f.o, o), out);
          f.kind = fabs(t) < 1e-6 ? SF_SPHERE : SF_TORUS;
          f.ax = ax;
          f.r2 = f.r;
          if (f.kind == SF_TORUS) f.r = fabs(t);
        }
        else if (sharp(l->p[(j + l->n - 1) % l->n], l->p[j], l->p[w])) piece = (piece + 1) & 511;
        if (f.kind == SF_FREE) f.sub += piece * SUB_PIECE;
        if (r0 < 1e-6 && c > 1 - 1e-9) continue;             /* on the axis */
        sf = tb_s(&b, f);
        for (q = 0; q < n; q++) {
          int x = base[k] + q * l->n;
          tb_quad(&b, x + j, x + w, x + l->n + w, x + l->n + j, sf);
        }
      }
    }
    if (!full) {
      cap(&b, r, base, bot, 1);
      cap(&b, r, last, top, 0);
    }
    free(base);
    free(last);
  }
  if (!full) for (q = 0; q < 2; q++) {                       /* which way do the ends face? */
      Mat m = mat_rot(o, ax, q ? a1 : a0);
      V3 z = mat_dir(&m, s->fr.z);
      double turn_ = vdot(vcross(ax, vmul(out, side)), s->fr.z) * (a1 > a0 ? 1 : -1);
      b.s[q ? top : bot].o = mat_pt(&m, s->fr.o);
      b.s[q ? top : bot].ax = vmul(z, (turn_ > 0) == q ? 1 : -1);
    }
  return tb_mesh(&b, 1);
}
static Mesh *rings_mesh(const Shape *s, V3 **ring, int nr, int closed, uint32_t id) {  /* the same loops at several places */
  TB b = {0};
  int i, k, j, q, at = 0, piece = 0, nv = 0, bot, top;
  const Region *r;
  for (i = 0; i < s->n; i++) for (k = 0; k < s->r[i].n; k++) nv += s->r[i].l[k].n;
  for (q = 0; q < nr; q++) for (j = 0; j < nv; j++) tb_v(&b, ring[q][j]);
  bot = tb_s(&b, surf(SF_PLANE, id, SUB_BOTTOM, ring[0][0], v3(0, 0, 0), 0));
  top = tb_s(&b, surf(SF_PLANE, id, SUB_TOP, ring[nr - 1][0], v3(0, 0, 0), 0));
  for (i = 0; i < s->n; i++) {
    int *b0 = xalloc(sizeof(int) * (size_t)s->r[i].n), *b1 = xalloc(sizeof(int) * (size_t)s->r[i].n);
    r = &s->r[i];
    for (k = 0; k < r->n; k++) {
      const Loop *l = &r->l[k];
      b0[k] = at;
      b1[k] = at + (nr - 1) * nv;
      for (j = 0; j < l->n; j++) {
        int w = (j + 1) % l->n, sf;
        Surf f = side_surf(s, l->e[j], id, l->p[j], l->p[w], s->fr.z);
        if (f.kind != SF_PLANE && sharp(l->p[(j + l->n - 1) % l->n], l->p[j], l->p[w])) piece = (piece + 1) & 511;
        if (f.kind != SF_PLANE) f.sub += piece * SUB_PIECE;
        f.kind = SF_FREE;
        sf = tb_s(&b, f);
        for (q = 0; q + 1 < nr; q++) tb_quad(&b, at + q * nv + j, at + q * nv + w, at + (q + 1) * nv + w, at + (q + 1) * nv + j, sf);
      }
      at += l->n;
    }
    if (!closed) {
      cap(&b, r, b0, bot, 1);
      cap(&b, r, b1, top, 0);
    }
    free(b0);
    free(b1);
  }
  {
    Mesh *m = tb_mesh(&b, 1);
    if (!closed) for (i = 0; i < m->nt; i++) if (m->t[i].s == bot || m->t[i].s == top) m->s[m->t[i].s].ax = vnorm(tri_cross(m, i));
    return m;
  }
}
static Mesh *sweep(const Shape *s, const V3 *p, int n, uint32_t id, const char **err) {
  int nv = 0, i, k, j, q, closed = vdist(p[0], p[n - 1]) < 1e-5;
  V3 **ring = xalloc(sizeof *ring * (size_t)n);
  Mesh *m = NULL;
  for (i = 0; i < s->n; i++) for (k = 0; k < s->r[i].n; k++) nv += s->r[i].l[k].n;
  ring[0] = xalloc(sizeof(V3) * (size_t)nv);
  for (i = q = 0; i < s->n; i++) for (k = 0; k < s->r[i].n; k++) for (j = 0; j < s->r[i].l[k].n; j++) ring[0][q++] = fr_pt(&s->fr, s->r[i].l[k].p[j].x, s->r[i].l[k].p[j].y);
  for (i = closed ? 0 : 1; i < n; i++) {                     /* slide each point along the path to the plane of the next corner */
    V3 t0 = i ? vnorm(vsub(p[i], p[i - 1])) : vnorm(vsub(p[1], p[0])), t1 = i + 1 < n ? vnorm(vsub(p[i + 1], p[i])) : closed ? vnorm(vsub(p[1], p[0])) : t0, mm;
    if (!i) t1 = vnorm(vsub(p[n - 1], p[n - 2]));
    mm = vnorm(vadd(t0, t1));
    if (vdot(t0, mm) < .1) {
      *err = _("The path has a corner that is too sharp");
      goto done;
    }
    if (i) ring[i] = xalloc(sizeof(V3) * (size_t)nv);
    for (j = 0; j < nv; j++) {
      V3 x = ring[MAX(i - 1, 0)][j];
      double d = vdot(vsub(p[i], x), mm) / vdot(t0, mm);
      if (i && d <= 0 && (i > 1 || closed)) {
        *err = _("The path bends too tightly for the profile");
        goto done;
      }
      ring[i][j] = vmad(x, t0, d);
    }
  }
  if (closed) for (j = 0; j < nv; j++) {
      if (vdist(ring[0][j], ring[n - 1][j]) > 1e-3) *err = _("The sections at the start and end do not match on this path");
      ring[n - 1][j] = ring[0][j];
    }
  if (!*err) m = rings_mesh(s, ring, n, closed, id);
done:
  for (i = 0; i < n; i++) free(ring[i]);
  free(ring);
  return m;
}
static V2 loop_at(const Loop *l, const double *len, double t) {
  int i;
  double k;
  V2 a, b;
  t *= len[l->n];
  for (i = 0; i + 1 < l->n && len[i + 1] < t - 1e-12; i++) continue;
  k = len[i + 1] - len[i] > 0 ? CLAMP((t - len[i]) / (len[i + 1] - len[i]), 0, 1) : 0;
  a = l->p[i], b = l->p[(i + 1) % l->n];
  return v2(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k);
}
static Mesh *loft(Shape *s, int n, uint32_t id) {            /* straight between the outlines, corner to corner */
  double *t = NULL, **len = xalloc(sizeof *len * (size_t)n);
  int i, j, k, nt = 0;
  V3 **ring = xalloc(sizeof *ring * (size_t)n), *c = xalloc(sizeof *c * (size_t)n);
  Loop *L = xalloc(sizeof *L * (size_t)n), one;
  Mesh *m;
  for (i = 0; i < n; i++) {
    const Loop *l = &s[i].r[0].l[0];
    int st = 0;
    V3 dir = vnorm(vsub(fr_pt(&s[MIN(i + 1, n - 1)].fr, s[MIN(i + 1, n - 1)].r[0].in.x, s[MIN(i + 1, n - 1)].r[0].in.y), fr_pt(&s[MAX(i - 1, 0)].fr, s[MAX(i - 1, 0)].r[0].in.x, s[MAX(i - 1, 0)].r[0].in.y)));
    int rev = vdot(dir, s[i].fr.z) < 0;
    double best = -1e300;
    for (j = 0; j < l->n; j++) c[i] = vadd(c[i], vmul(fr_pt(&s[i].fr, l->p[j].x, l->p[j].y), 1. / l->n));
    if (i) {                                                 /* start where the first one does, seen from the middle */
      V3 want = vnorm(vsub(ring[0][0], c[0]));
      for (j = 0; j < l->n; j++) {
        double d = vdot(vnorm(vsub(fr_pt(&s[i].fr, l->p[j].x, l->p[j].y), c[i])), want);
        if (d > best + 1e-9) {
          best = d;
          st = j;
        }
      }
    }
    else {
      ring[0] = xalloc(sizeof(V3));
      ring[0][0] = fr_pt(&s[0].fr, l->p[0].x, l->p[0].y);
    }
    L[i].n = l->n;
    L[i].p = xalloc(sizeof(V2) * (size_t)l->n);
    len[i] = xalloc(sizeof(double) * (size_t)(l->n + 1));
    for (j = 0; j < l->n; j++) L[i].p[j] = l->p[(st + (rev ? l->n - j : j)) % l->n];
    for (j = 0; j < l->n; j++) len[i][j + 1] = len[i][j] + hypot(L[i].p[(j + 1) % l->n].x - L[i].p[j].x, L[i].p[(j + 1) % l->n].y - L[i].p[j].y);
    for (j = 0; j < l->n; j++) PUSH(t, nt, len[i][j] / len[i][l->n]);
  }
  free(ring[0]);
  qsort(t, (size_t)nt, sizeof *t, cmp_d);
  for (i = j = 0; i < nt; i++) if (!j || t[i] - t[j - 1] > 1e-6) t[j++] = t[i];
  nt = j;
  for (i = 0; i < n; i++) {
    ring[i] = xalloc(sizeof(V3) * (size_t)nt);
    for (j = 0; j < nt; j++) {
      V2 p = loop_at(&L[i], len[i], t[j]);
      ring[i][j] = fr_pt(&s[i].fr, p.x, p.y);
    }
  }
  memset(&one, 0, sizeof one);                               /* the first outline with all the points */
  one.n = nt;
  one.p = xalloc(sizeof(V2) * (size_t)nt);
  one.e = xalloc(sizeof(int) * (size_t)nt);
  for (j = k = 0; j < nt; j++) {
    one.p[j] = loop_at(&L[0], len[0], t[j]);
    for (i = 0; i < n && j; i++) {                           /* a new side at each corner of any outline */
      V2 a = loop_at(&L[i], len[i], t[j - 1]), b = loop_at(&L[i], len[i], t[j]), d = loop_at(&L[i], len[i], j + 1 < nt ? t[j + 1] : 1);
      if (sharp(a, b, d)) {
        k++;
        break;
      }
    }
    one.e[j] = k;
  }
  {                                                          /* the caps are flat in their own planes */
    TB b = {0};
    int q, bot, top;
    for (q = 0; q < n; q++) for (j = 0; j < nt; j++) tb_v(&b, ring[q][j]);
    bot = tb_s(&b, surf(SF_PLANE, id, SUB_BOTTOM, ring[0][0], v3(0, 0, 0), 0));
    top = tb_s(&b, surf(SF_PLANE, id, SUB_TOP, ring[n - 1][0], v3(0, 0, 0), 0));
    for (j = 0; j < nt; j++) {
      int sf = tb_s(&b, surf(SF_FREE, id, one.e[j], ring[0][j], v3(0, 0, 1), 0)), w = (j + 1) % nt;
      for (q = 0; q + 1 < n; q++) tb_quad(&b, q * nt + j, q * nt + w, (q + 1) * nt + w, (q + 1) * nt + j, sf);
    }
    for (q = 0; q < 2; q++) {
      Loop e = one;
      Region g = {0};
      int base = q ? (n - 1) * nt : 0;
      e.p = xalloc(sizeof(V2) * (size_t)nt);
      for (j = 0; j < nt; j++) e.p[j] = loop_at(&L[q ? n - 1 : 0], len[q ? n - 1 : 0], t[j]);
      g.l = &e;
      g.n = 1;
      cap(&b, &g, &base, q ? top : bot, (loop_area(&e) > 0) != q);
      free(e.p);
    }
    m = tb_mesh(&b, 1);
    for (i = 0; i < m->nt; i++) if (m->t[i].s == bot || m->t[i].s == top) m->s[m->t[i].s].ax = vnorm(tri_cross(m, i));
  }
  for (i = 0; i < n; i++) {
    free(ring[i]);
    free(len[i]);
    free(L[i].p);
  }
  free(one.p);
  free(one.e);
  free(ring);
  free(len);
  free(L);
  free(c);
  free(t);
  return m;
}
/* a turned part: r, z from the bottom of the axis to its top, one surface number per line */
static Mesh *lathe(const V2 *p, const int *sub, int n, const Frame *f, int steps, uint32_t id, int kind) {
  TB b = {0};
  int i, j;
  for (j = 0; j < steps; j++) for (i = 0; i < n; i++) {
      double a = 360. * j / steps;
      tb_v(&b, vmad(fr_pt(f, p[i].x * sin_deg(a + 90), p[i].x * sin_deg(a)), f->z, p[i].y));
    }
  for (i = 0; i + 1 < n; i++) {
    V2 a = p[i], c = p[i + 1];
    Surf s;
    int k;
    if (a.x == 0 && c.x == 0) continue;
    if (kind == SF_SPHERE || kind == SF_TORUS) s = surf(kind, id, sub[i], f->o, f->z, 0);
    else if (a.y == c.y) s = surf(SF_PLANE, id, sub[i], vmad(f->o, f->z, a.y), vmul(f->z, c.x > a.x ? -1 : 1), 0);
    else s = surf(a.x == c.x ? SF_CYL : SF_CONE, id, sub[i], f->o, f->z, a.x);
    if (kind == SF_SPHERE) for (k = 0; k < n; k++) s.r = fmax(s.r, hypot(p[k].x, p[k].y));
    k = tb_s(&b, s);
    for (j = 0; j < steps; j++) {
      int x = j * n, y = (j + 1) % steps * n;
      tb_quad(&b, x + i, y + i, y + i + 1, x + i + 1, k);
    }
  }
  return tb_mesh(&b, 1);
}

/* ── fillets and chamfers ──────────────────────────────────────────── */
typedef struct {
  int *v, n, closed, vex;                                    /* corners along the run; convex */
  V3 *n1, *n2, cut0, cut1;                                   /* normals on both sides of each segment; trimmed ends */
  int t0, t1;                                                /* trimmed at a round corner */
} Run;
static int run_piece(const Mesh *m, const Run *u, int j, Surf *f) {  /* the end of the arc or straight line that starts at segment j */
  V3 p = m->v[u->v[j]], c, ax;
  double r;
  int k;
  if (j + 3 < u->n && circle3(p, m->v[u->v[j + 1]], m->v[u->v[j + 3]], &c, &ax, &r)) {
    for (k = j; k < u->n && fabs(vdist(m->v[u->v[k]], c) - r) < 2e-5 && fabs(vdot(vsub(m->v[u->v[k]], c), ax)) < 2e-5; k++) continue;
    if (k > j + 3) {
      if (f) circle3(p, m->v[u->v[j + (k - 1 - j) / 3]], m->v[u->v[j + (k - 1 - j) * 2 / 3]], &c, &ax, &r), f->kind = SF_TORUS, f->o = c, f->ax = ax, f->r = r;
      return k - 1;
    }
  }
  ax = vnorm(vsub(m->v[u->v[j + 1]], p));
  for (k = j + 2; k < u->n && vlen(vcross(vsub(m->v[u->v[k]], p), ax)) < 1e-6; k++) continue;
  if (f) f->kind = SF_CYL, f->ax = ax;
  return k - 1;
}
static V3 slerp(V3 a, V3 b, double t) {
  double w = acos(CLAMP(vdot(a, b), -1, 1)), s = sin(w);
  return w < 1e-9 ? a : vadd(vmul(a, sin((1 - t) * w) / s), vmul(b, sin(t * w) / s));
}
static double wedge(V3 n1, V3 n2, V3 t, V3 *d1, V3 *d2) {    /* the angle between the faces; > 0 convex, < 0 concave */
  double a;
  *d1 = vnorm(vcross(n1, t));
  *d2 = vnorm(vcross(t, n2));
  a = acos(CLAMP(vdot(*d1, *d2), -1, 1));
  return vdot(*d1, n2) < 0 ? a : -a;
}
static void section(V3 n1, V3 n2, V3 t, double r, double r2, int N, int chamfer, double push, V3 *o) {      /* offsets from the edge: the edge, then the curve */
  V3 d1, d2, c, bis;
  double a = fabs(wedge(n1, n2, t, &d1, &d2));
  int i;
  bis = vnorm(vadd(d1, d2));
  o[0] = vmul(bis, -push);
  if (chamfer) {
    o[1] = vmul(d1, r);
    o[2] = vmul(d2, r2);
    return;
  }
  c = vmul(bis, r / sin(a / 2));
  {
    V3 p = vnorm(vsub(vmul(d1, r / tan(a / 2)), c)), q = vnorm(vsub(vmul(d2, r / tan(a / 2)), c));
    for (i = 0; i <= N; i++) o[i + 1] = vmad(c, slerp(p, q, (double)i / N), r);
  }
}
static int run_dir(const Mesh *m, const Edge *e, int end, V3 *d) {      /* the corner at an end and the direction away from the edge */
  int a = end ? e->n - 1 : 0, b = end ? e->n - 2 : 1;
  *d = vnorm(vsub(m->v[e->v[a]], m->v[e->v[b]]));
  return e->v[a];
}
static Mesh *round_edges(Mesh *m, const int *ed, int ned, double r, double r2, int chamfer, int chain, uint32_t id, char *err, size_t cap_) {
  const Topo *tp = mesh_topo(m);
  char *sel = xalloc((size_t)tp->ne + 1);
  Run *R = NULL;
  Mesh *res = mesh_ref(m), *tool, *x;
  HMap h = edge_map(m);
  int nr = 0, i, j, k, q, any, N = 1, K, pass;
  *err = 0;
  for (i = 0; i < ned; i++) if (!tp->e[ed[i]].smooth) sel[ed[i]] = 1;
  if (chain) do {                                            /* tangent neighbours come along */
      any = 0;
      for (i = 0; i < tp->ne; i++) if (sel[i] && !tp->e[i].closed) for (k = 0; k < 2; k++) {
            V3 d, w;
            int v = run_dir(m, &tp->e[i], k, &d);
            for (j = 0; j < tp->ne; j++) if (!sel[j] && !tp->e[j].smooth && !tp->e[j].closed) for (q = 0; q < 2; q++) if (run_dir(m, &tp->e[j], q, &w) == v && vdot(d, w) < -.985) sel[j] = 1, any = 1;
          }
    } while (any);
  for (i = 0; i < tp->ne; i++) if (sel[i]) {
      Run u = {0};
      int ends;
      for (j = 0; j < tp->e[i].n; j++) PUSH(u.v, u.n, tp->e[i].v[j]);
      sel[i] = 0;
      if (!tp->e[i].closed) for (ends = 0; ends < 2; ends++) for (any = 1; any;) {
            V3 d = vnorm(ends ? vsub(m->v[u.v[0]], m->v[u.v[1]]) : vsub(m->v[u.v[u.n - 1]], m->v[u.v[u.n - 2]])), w;
            int v = ends ? u.v[0] : u.v[u.n - 1];
            any = 0;
            if (u.v[0] == u.v[u.n - 1]) break;
            for (j = 0; j < tp->ne && !any; j++) if (sel[j] && !tp->e[j].closed) for (q = 0; q < 2 && !any; q++) if (run_dir(m, &tp->e[j], q, &w) == v && vdot(d, w) < -.9) {
                    const Edge *e = &tp->e[j];
                    sel[j] = 0;
                    any = 1;
                    for (k = 1; k < e->n; k++) {
                      int c = e->v[q ? e->n - 1 - k : k];
                      PUSH(u.v, u.n, c);
                      if (ends) {
                        memmove(u.v + 1, u.v, sizeof(int) * (size_t)(u.n - 1));
                        u.v[0] = c;
                      }
                    }
                  }
          }
      if (u.v[0] == u.v[u.n - 1]) u.closed = vdot(vnorm(vsub(m->v[u.v[1]], m->v[u.v[0]])), vnorm(vsub(m->v[u.v[0]], m->v[u.v[u.n - 2]]))) > .8;
      u.n1 = xalloc(sizeof(V3) * (size_t)u.n);
      u.n2 = xalloc(sizeof(V3) * (size_t)u.n);
      for (j = 0; j + 1 < u.n; j++) {
        int a = hm_get(&h, ekey(u.v[j], u.v[j + 1])), b = hm_get(&h, ekey(u.v[j + 1], u.v[j])), vex;
        V3 t = vnorm(vsub(m->v[u.v[j + 1]], m->v[u.v[j]])), d1, d2;
        double w;
        if (a < 0 || b < 0) {
          snprintf(err, cap_, _("This edge belongs to a shape that is not closed"));
          a = b = MAX(a, b);
        }
        u.n1[j] = vnorm(tri_cross(m, a / 3));
        u.n2[j] = vnorm(tri_cross(m, b / 3));
        w = wedge(u.n1[j], u.n2[j], t, &d1, &d2);
        vex = w > 0 ? 1 : -1;
        if (u.vex && vex != u.vex) snprintf(err, cap_, _("Edges that are partly convex and partly concave cannot be rounded"));
        u.vex = vex;
        if (!chamfer) N = MAX(N, (int)ceil(arc_steps(r) * (M_PI - fabs(w)) / (2 * M_PI) - 1e-6));
      }
      PUSH(R, nr, u);
    }
  if (!nr && !*err) snprintf(err, cap_, _("Choose edges"));
  N = chamfer ? 1 : MAX(N, 2);
  K = N + 2;
  if (!chamfer) for (i = 0; i < nr && !*err; i++) for (k = 0; k < 2; k++) {      /* where three rounded edges meet, a piece of a sphere */
        int v = k ? R[i].v[R[i].n - 1] : R[i].v[0], who[3], end[3], n = 0, all = 0;
        V3 nn[3], c, ct[3], ft[3], P = m->v[v];
        double det;
        if (R[i].closed || (k ? R[i].t1 : R[i].t0)) continue;
        for (j = 0; j < nr; j++) for (q = 0; q < 2; q++) if (!R[j].closed && (q ? R[j].v[R[j].n - 1] : R[j].v[0]) == v) {
              if (n < 3) who[n] = j, end[n] = q;
              n++;
            }
        for (j = 0; j < tp->ne; j++) if (!tp->e[j].smooth && !tp->e[j].closed) all += (tp->e[j].v[0] == v) + (tp->e[j].v[tp->e[j].n - 1] == v);
        if (n != 3 || all != 3 || R[who[0]].vex != R[who[1]].vex || R[who[1]].vex != R[who[2]].vex) continue;
        for (j = 0, n = 0; j < 3; j++) for (q = 0; q < 2; q++) {     /* the three planes */
            const Run *u = &R[who[j]];
            V3 w = (q ? u->n2 : u->n1)[end[j] ? u->n - 2 : 0];
            for (any = 0; any < n && vdot(nn[any], w) < 1 - 1e-9; any++);
            if (any == n && n < 4) {
              if (n < 3) nn[n] = w;
              n++;
            }
          }
        if (n != 3) continue;
        det = vdot(nn[0], vcross(nn[1], nn[2]));
        if (fabs(det) < 1e-3) continue;
        c = vadd(P, vmul(vadd(vadd(vcross(nn[1], nn[2]), vcross(nn[2], nn[0])), vcross(nn[0], nn[1])), -r * R[i].vex / det));
        for (j = 0; j < 3; j++) ct[j] = vmad(c, nn[j], r * R[i].vex);
        any = 1;
        for (j = 0; j < 3; j++) {                            /* ft[j]: on the edge between planes j and j + 1 */
          V3 d = vnorm(vcross(nn[j], nn[(j + 1) % 3]));
          double t = vdot(vsub(c, P), d);
          ft[j] = vmad(P, d, t);
          for (n = 0; n < 3; n++) {
            Run *u = &R[who[n]];
            V3 w = vsub(m->v[u->v[end[n] ? u->n - 2 : 1]], P);
            if (fabs(fabs(vdot(vnorm(w), d)) - 1) < 1e-9) {
              if (vlen(w) < fabs(t) || vdot(w, d) * t < 0) any = 0;
              else if (end[n]) u->t1 = 1, u->cut1 = ft[j];
              else u->t0 = 1, u->cut0 = ft[j];
            }
          }
        }
        if (!any) {
          snprintf(err, cap_, _("The radius is too large"));
          break;
        }
        {
          TB b = {0};
          int p0 = tb_v(&b, P), ci[3], fi[3], sp = tb_s(&b, surf(SF_SPHERE, id, 1000 + v % 2000, c, v3(0, 0, 1), r)), *grid = xalloc(sizeof(int) * (size_t)((N + 1) * (N + 1))), a, e;
          V3 u[3];
          for (j = 0; j < 3; j++) {
            ci[j] = tb_v(&b, ct[j]);
            fi[j] = tb_v(&b, ft[j]);
            u[j] = vnorm(vsub(ct[j], c));
          }
          for (j = 0; j < 3; j++) tb_quad(&b, p0, fi[(j + 2) % 3], ci[j], fi[j], tb_s(&b, surf(SF_PLANE, id, 3100 + j, P, nn[j], 0)));
#define GR(a, e) grid[(a) * (N + 1) + (e)]
          for (a = 0; a <= N; a++) for (e = 0; e <= a; e++) GR(a, e) = tb_v(&b, vmad(c, a ? slerp(slerp(u[0], u[1], (double)a / N), slerp(u[0], u[2], (double)a / N), (double)e / a) : u[0], r));
          for (a = 0; a < N; a++) for (e = 0; e <= a; e++) {
              tb_t(&b, GR(a, e), GR(a + 1, e + 1), GR(a + 1, e), sp);
              if (e < a) tb_t(&b, GR(a, e), GR(a, e + 1), GR(a + 1, e + 1), sp);
            }
          for (a = 0; a < N; a++) {
            int s0 = tb_s(&b, surf(SF_PLANE, id, 3200, P, v3(0, 0, 0), 0)), s1 = tb_s(&b, surf(SF_PLANE, id, 3201, P, v3(0, 0, 0), 0)), s2 = tb_s(&b, surf(SF_PLANE, id, 3202, P, v3(0, 0, 0), 0));
            tb_t(&b, fi[0], GR(a, 0), GR(a + 1, 0), s0);
            tb_t(&b, fi[1], GR(N, a), GR(N, a + 1), s1);
            tb_t(&b, fi[2], GR(a + 1, a + 1), GR(a, a), s2);
          }
          free(grid);
          tool = tb_mesh(&b, 1);
          x = mesh_bool(res, tool, R[i].vex > 0 ? OP_CUT : OP_JOIN);
          mesh_free(res);
          mesh_free(tool);
          res = x;
        }
      }
  for (i = 0; i < nr && !*err; i++) {
    Run *u = &R[i];
    int n = u->closed ? u->n - 1 : u->n, segs = u->n - 1;
    V3 *ring = xalloc(sizeof(V3) * (size_t)(n * K)), *s0 = xalloc(sizeof(V3) * (size_t)K), *s1 = xalloc(sizeof(V3) * (size_t)K);
    int *face = xalloc(sizeof(int) * (size_t)(segs + 1)), *part = xalloc(sizeof(int) * (size_t)(segs + 1));   /* the surface of each segment, the ends of the pieces */
    x = NULL;
    for (pass = 0; pass < 2 && !*err; pass++) {
      TB b = {0};
      int sf[5], bad = 0;
      double push = pass ? r * .37 : 0;
      for (j = 0; j < n; j++) {
        int a = j - 1, c = j;                                /* segments before and after this corner */
        V3 P = m->v[u->v[j]], ta, tc, mm;
        if (a < 0) a = u->closed ? segs - 1 : 0;
        if (c >= segs) c = u->closed ? 0 : segs - 1;
        ta = vnorm(vsub(m->v[u->v[a + 1]], m->v[u->v[a]]));
        tc = vnorm(vsub(m->v[u->v[c + 1]], m->v[u->v[c]]));
        mm = vnorm(vadd(ta, tc));
        section(u->n1[a], u->n2[a], ta, r, r2, N, chamfer, push, s0);
        section(u->n1[c], u->n2[c], tc, r, r2, N, chamfer, push, s1);
        if (!u->closed && (j == 0 || j == n - 1)) {
          if (j == 0 && u->t0) P = u->cut0;
          else if (j && u->t1) P = u->cut1;
          else {                                             /* go on past the end where that is free (or hidden) */
            V3 out = vmul(ta, j ? 1 : -1), mid = vmad(vadd(P, vmul(vadd(vmad(s0[0], s0[0], 0), vadd(s0[1], s0[K - 1])), .3)), out, 1e-3);
            double go = fmax(r, r2);
            if (mesh_inside(m, mid) == (u->vex < 0) && mesh_inside(m, vmad(mid, out, go * .5)) == (u->vex < 0)) {
              double hit = mesh_ray(m, mid, out, 0, NULL);
              if (hit < 0 || hit > go * 1.01) P = vmad(P, out, go);
            }
          }
        }
        for (k = 0; k < K; k++) {
          V3 p = vmad(s0[k], ta, -vdot(s0[k], mm) / vdot(ta, mm)), w = vmad(s1[k], tc, -vdot(s1[k], mm) / vdot(tc, mm));
          ring[j * K + k] = vadd(P, vmix(p, w, .5));
        }
      }
      for (j = 0; j < (u->closed ? n : n - 1); j++) {
        V3 t = vsub(m->v[u->v[(j + 1) % n]], m->v[u->v[j]]);
        for (k = 1; k < K; k++) if (vdot(vsub(ring[(j + 1) % n * K + k], ring[j * K + k]), t) <= 0) bad = 1;
      }
      for (j = 0; j < segs && !bad; j += MAX(segs / 3, 1)) for (k = 1; k < K; k += K - 2) {      /* both contact lines must lie on the solid */
          V3 p = vmix(ring[j * K + k], ring[(j + 1) % n * K + k], .5), nn = k == 1 ? u->n1[j] : u->n2[j];
          if (!mesh_inside(m, vmad(p, nn, -1e-3)) || mesh_inside(m, vmad(p, nn, 1e-3))) bad = 1;
        }
      if (bad) {
        snprintf(err, cap_, chamfer ? _("The chamfer is too large") : _("The radius is too large"));
        break;
      }
      for (j = 0; j < n * K; j++) tb_v(&b, ring[j]);
      {
        V3 t = vnorm(vsub(m->v[u->v[1]], m->v[u->v[0]]));
        int w = 0;
        for (j = 0; j < segs; j = part[w++]) part[w] = run_piece(m, u, j, NULL);
        for (k = 1; k < w; k++) if (part[k] - part[k - 1] == 1 && part[k - 1] - (k > 1 ? part[k - 2] : 0) == 1) w = 0;     /* a free curve: one face */
        if (!w) part[w++] = -segs;
        for (j = k = 0; k < w; j = part[k++]) {
          Surf f = surf(SF_FREE, id, i + (k & 511) * SUB_PIECE, ring[1], t, r);
          int to = abs(part[k]), q;
          if (part[k] > 0) {
            V3 c = v3(0, 0, 0);
            run_piece(m, u, j, &f);
            if (f.kind == SF_TORUS) f.kind = chamfer ? SF_CONE : SF_TORUS;
            else {
              V3 d1, d2;
              double an = fabs(wedge(u->n1[j], u->n2[j], f.ax, &d1, &d2));
              c = vmad(m->v[u->v[j]], vnorm(vadd(d1, d2)), r / sin(an / 2));
              if (chamfer) {
                f.o = ring[j * K + 1];
                f.ax = vnorm(vcross(vsub(ring[j * K + 2], f.o), f.ax));
                if (vdot(f.ax, vadd(u->n1[j], u->n2[j])) < 0) f.ax = vmul(f.ax, -1);
                f.kind = SF_PLANE;
              }
              else f.o = c;
            }
          }
          part[k] = to;
          sf[0] = tb_s(&b, f);
          for (q = j; q < to; q++) face[q] = sf[0];
        }
        sf[1] = tb_s(&b, surf(SF_FREE, id, 3000, ring[0], t, 0));
        sf[2] = tb_s(&b, surf(SF_FREE, id, 3001, ring[0], t, 0));
        for (j = 0; j < 2; j++) {                            /* the ends are flat */
          const V3 *e = ring + j * (n - 1) * K;
          V3 nn = vnorm(vcross(vsub(e[1], e[0]), vsub(e[K - 1], e[0])));
          int flat = 1;
          if (vdot(nn, vsub(m->v[u->v[j ? segs : 0]], m->v[u->v[j ? segs - 1 : 1]])) < 0) nn = vmul(nn, -1);
          for (k = 2; k < K - 1; k++) if (fabs(vdot(nn, vsub(e[k], e[0]))) > 1e-7) flat = 0;
          sf[3 + j] = tb_s(&b, surf(flat ? SF_PLANE : SF_FREE, id, 3002 + j, e[0], nn, 0));
        }
      }
      for (j = 0; j < (u->closed ? n : n - 1); j++) for (k = 0; k < K; k++) {
          int a = j * K, c = (j + 1) % n * K, w = (k + 1) % K;
          tb_quad(&b, a + k, a + w, c + w, c + k, k == 0 ? sf[1] : k == K - 1 ? sf[2] : face[j]);
        }
      if (!u->closed) for (k = 1; k + 1 < K; k++) {
          tb_t(&b, 0, k + 1, k, sf[3]);
          tb_t(&b, (n - 1) * K, (n - 1) * K + k, (n - 1) * K + k + 1, sf[4]);
        }
      tool = tb_mesh(&b, 1);
      mesh_free(x);
      x = mesh_bool(res, tool, u->vex > 0 ? OP_CUT : OP_JOIN);
      mesh_free(tool);
      if (!x->open) break;
    }
    free(ring);
    free(s0);
    free(s1);
    free(face);
    free(part);
    if (x) {
      if (!x->nt || (mesh_vol(x) - mesh_vol(res)) * u->vex > 1e-9) snprintf(err, cap_, _("No shape is possible with this radius"));
      mesh_free(res);
      res = x;
    }
  }
  for (i = 0; i < nr; i++) {
    free(R[i].v);
    free(R[i].n1);
    free(R[i].n2);
  }
  free(R);
  free(sel);
  free(h.h);
  if (*err) {
    mesh_free(res);
    return NULL;
  }
  return res;
}
static Mesh *shell(Mesh *m, const char *open, double t, uint32_t id, char *err, size_t cap_) {      /* open: faces to leave out */
  const Topo *tp = mesh_topo(m);
  Mesh *in = xalloc(sizeof *in), *r;
  double (*A)[9] = xalloc(sizeof *A * (size_t)(m->nv + 1));
  Cor *c = xalloc(sizeof *c * (size_t)(m->nt * 3 + 1));
  int i, k;
  *in = *m;
  in->ref = 1;
  in->topo = NULL;
  in->bvh = NULL;
  in->v = xdup(m->v, sizeof *m->v * (size_t)m->nv);
  in->t = xdup(m->t, sizeof *m->t * (size_t)m->nt);
  in->s = xdup(m->s, sizeof *m->s * (size_t)m->ns);
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) c[i * 3 + k] = (Cor) { m->t[i].v[k], m->t[i].g, i, 0 };
  qsort(c, (size_t)m->nt * 3, sizeof *c, cmp_cor);
  for (i = 0; i < m->nt * 3; i++) if (!i || c[i].v != c[i - 1].v || c[i].f != c[i - 1].f) {      /* every flat piece once */
      V3 n = vnorm(tri_cross(m, c[i].t));
      double o = open[tp->face[c[i].t]] ? 0 : -t, *a = A[c[i].v];
      a[0] += n.x * n.x, a[1] += n.x * n.y, a[2] += n.x * n.z, a[3] += n.y * n.y, a[4] += n.y * n.z, a[5] += n.z * n.z;
      a[6] += n.x * o, a[7] += n.y * o, a[8] += n.z * o;
    }
  for (i = 0; i < m->nv; i++) {
    double *a = A[i], l = 1e-10;
    V3 x = v3(a[0] + l, a[1], a[2]), y = v3(a[1], a[3] + l, a[4]), z = v3(a[2], a[4], a[5] + l), b = v3(a[6], a[7], a[8]);
    double d = vdot(x, vcross(y, z));
    in->v[i] = vadd(m->v[i], vmul(v3(vdot(b, vcross(y, z)), vdot(x, vcross(b, z)), vdot(x, vcross(y, b))), 1 / d));
  }
  for (i = 0; i < in->nt; i++) if (vdot(tri_cross(m, i), tri_cross(in, i)) <= 0) snprintf(err, cap_, _("The thickness is too large"));
  for (i = 0; i < in->nt; i++) {
    Surf *s = &in->s[in->t[i].s];
    V3 p = in->v[in->t[i].v[0]];
    if (s->kind == SF_PLANE) s->o = p;
    else if (s->kind == SF_CYL) s->r = vlen(vcross(vnorm(s->ax), vsub(p, s->o)));
    else if (s->kind == SF_SPHERE) s->r = vdist(p, s->o);
  }
  for (i = 0; i < in->ns; i++) in->s[i].feat = id, in->s[i].sub = i;
  free(A);
  free(c);
  mesh_close(in);
  mesh_groups(in);
  if (*err) {
    mesh_free(in);
    return NULL;
  }
  r = mesh_bool(m, in, OP_CUT);
  mesh_free(in);
  return r;
}

/* ── expressions ───────────────────────────────────────────────────── */
typedef struct {
  const Doc *d;
  const char *s;
  char *err;
  size_t cap;
  int depth, fail;
} Ex;
typedef struct { double v; int d; } Val;                     /* d: power of a length */
static Val ex_sum(Ex *e);
static void ex_err(Ex *e, const char *f, const char *a) {
  if (!e->fail && e->err) snprintf(e->err, e->cap, f, a);
  e->fail = 1;
}
static void ex_ws(Ex *e) {
  while (*e->s == ' ' || *e->s == '\t') e->s++;
}
static int ident(const char *s, char *o, int cap) {
  int n = 0;
  while (isalpha((unsigned char)*s) || *s == '_' || (unsigned char)*s >= 0x80 || (n && isdigit((unsigned char)*s))) {
    if (n + 1 < cap) o[n] = *s;
    n++;
    s++;
  }
  o[MIN(n, cap - 1)] = 0;
  return n;
}
static double unit_len(const char *s) {
  static const struct { const char *n; double v; } u[] = { { "mm", 1 }, { "cm", 10 }, { "m", 1000 }, { "in", 25.4 }, { "ft", 304.8 }, { "um", .001 } };
  int i;
  for (i = 0; i < COUNT(u); i++) if (!strcmp(s, u[i].n)) return u[i].v;
  return 0;
}
static Val ex_name(const Doc *d, const char *n, Ex *e) {
  int i;
  Val r = { 0, 0 };
  for (i = 0; i < d->npar; i++) if (!strcmp(d->par[i].name, n)) {
      Ex q = *e;
      if (e->depth > 24) {
        ex_err(e, _("%s refers to itself"), n);
        return r;
      }
      q.s = d->par[i].ex;
      q.depth++;
      r = ex_sum(&q);
      ex_ws(&q);
      if (*q.s && !q.fail) ex_err(&q, _("Cannot read the expression: %s"), q.s);
      e->fail |= q.fail;
      return r;
    }
  ex_err(e, _("There is no name %s"), n);
  return r;
}
static double ex_len(const Ex *e, Val v) {                   /* a bare number next to a length is in the unit of the document */
  return v.d ? v.v : v.v * (e->d->unit ? 25.4 : 1);
}
static Val ex_atom(Ex *e) {
  Val r = { 0, 0 };
  char t[64];
  int n;
  ex_ws(e);
  if (*e->s == '(') {
    e->s++;
    r = ex_sum(e);
    ex_ws(e);
    if (*e->s == ')') e->s++;
    else ex_err(e, "%s", _("A bracket is not closed"));
  }
  else if (isdigit((unsigned char)*e->s) || *e->s == '.') {
    char *q;
    r.v = strtod(e->s, &q);
    e->s = q;
  }
  else if ((n = ident(e->s, t, sizeof t))) {
    static const char *const fn[] = { "sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "abs", "round", "floor", "ceil", "min", "max" };
    int i;
    e->s += n;
    ex_ws(e);
    if (*e->s == '(') for (i = 0; i < COUNT(fn); i++) if (!strcmp(t, fn[i])) {
          Val b;
          e->s++;
          r = ex_sum(e);
          b = r;
          ex_ws(e);
          while (*e->s == ',') {
            e->s++;
            b = ex_sum(e);
            if (b.d != r.d) b.v = ex_len(e, b), r.v = ex_len(e, r), r.d = b.d = 1;
            if (i == 11) r.v = fmin(r.v, b.v);
            if (i == 12) r.v = fmax(r.v, b.v);
            ex_ws(e);
          }
          if (*e->s == ')') e->s++;
          else ex_err(e, "%s", _("A bracket is not closed"));
          if (i < 3) r.v = i == 0 ? sin_deg(r.v) : i == 1 ? sin_deg(r.v + 90) : tan(r.v * DEG);
          else if (i < 6) r.v = (i == 3 ? asin(r.v) : i == 4 ? acos(r.v) : atan(r.v)) / DEG;
          else if (i == 6) r.v = sqrt(r.v), r.d /= 2;
          else if (i == 7) r.v = fabs(r.v);
          else if (i < 11) r.v = i == 8 ? round(r.v) : i == 9 ? floor(r.v) : ceil(r.v);
          return r;
        }
    if (!strcmp(t, "pi")) r.v = M_PI;
    else r = ex_name(e->d, t, e);
    return r;
  }
  else ex_err(e, *e->s ? _("Cannot read the expression: %s") : _("%sThe expression ends too early"), e->s);
  ex_ws(e);
  if ((n = ident(e->s, t, sizeof t)) && !r.d) {              /* 5 mm, 30 deg */
    double u = unit_len(t);
    if (u) r.v *= u, r.d = 1, e->s += n;
    else if (!strcmp(t, "deg")) e->s += n;
    else if (!strcmp(t, "rad")) r.v /= DEG, e->s += n;
  }
  else if (!strncmp(e->s, "\xC2\xB0", 2)) e->s += 2;
  else if (*e->s == '"' && !r.d) r.v *= 25.4, r.d = 1, e->s++;
  return r;
}
static Val ex_neg(Ex *e) {
  Val r, b;
  ex_ws(e);
  if (*e->s == '-') {
    e->s++;
    r = ex_neg(e);
    r.v = -r.v;
    return r;
  }
  if (*e->s == '+') e->s++;
  r = ex_atom(e);
  ex_ws(e);
  if (*e->s == '^') {
    e->s++;
    b = ex_neg(e);
    r.v = pow(r.v, b.v);
    r.d *= (int)b.v;
  }
  return r;
}
static Val ex_mul(Ex *e) {
  Val r = ex_neg(e), b;
  for (;;) {
    ex_ws(e);
    if ((*e->s != '*' && *e->s != '/') || e->fail) return r;
    if (*e->s++ == '*') b = ex_neg(e), r.v *= b.v, r.d += b.d;
    else {
      b = ex_neg(e);
      if (b.v == 0) ex_err(e, "%s", _("Division by 0"));
      r.v /= b.v == 0 ? 1 : b.v;
      r.d -= b.d;
    }
  }
}
static Val ex_sum(Ex *e) {
  Val r, b;
  if (++e->depth > 60) {
    ex_err(e, "%s", _("The expression is nested too deeply"));
    return (Val) { 0, 0 };
  }
  r = ex_mul(e);
  for (;;) {
    int op;
    ex_ws(e);
    if ((*e->s != '+' && *e->s != '-') || e->fail) break;
    op = *e->s++;
    b = ex_mul(e);
    if (b.d != r.d) {
      r.v = ex_len(e, r);
      b.v = ex_len(e, b);
      r.d = 1;
    }
    r.v += op == '+' ? b.v : -b.v;
  }
  e->depth--;
  return r;
}
int doc_eval(const Doc *d, const char *ex, int dim, double *v, char *err, size_t cap) {
  Ex e = { d, ex, err, cap, 0, 0 };
  Val r;
  if (err && cap) *err = 0;
  ex_ws(&e);
  if (!*e.s) ex_err(&e, "%s", _("There is no value"));
  r = e.fail ? (Val) { 0, 0 } : ex_sum(&e);
  ex_ws(&e);
  if (*e.s && !e.fail) ex_err(&e, _("Cannot read the expression: %s"), e.s);
  if (!isfinite(r.v)) ex_err(&e, "%s", _("This value cannot be calculated"));
  if (dim == 1 && r.d > 1) ex_err(&e, "%s", _("This is not a length"));
  if (e.fail) return 0;
  *v = dim == 1 ? ex_len(&e, r) : r.v;
  return 1;
}
int doc_set_param(Doc *d, const char *name, const char *ex) {
  int i;
  char t[64];
  if (!*name || ident(name, t, sizeof t) != (int)strlen(name) || strlen(name) >= sizeof d->par[0].name || unit_len(name) || !strcmp(name, "pi") || !strcmp(name, "deg") || !strcmp(name, "rad")) return 0;
  for (i = 0; i < d->npar; i++) if (!strcmp(d->par[i].name, name)) break;
  if (i == d->npar) {
    PUSH(d->par, d->npar, (Param) {0});
    snprintf(d->par[i].name, sizeof d->par[i].name, "%s", name);
  }
  if (!ex) {
    memmove(d->par + i, d->par + i + 1, sizeof *d->par * (size_t)(d->npar - i - 1));
    d->npar--;
  }
  else snprintf(d->par[i].ex, sizeof d->par[i].ex, "%s", ex);
  d->dirty = 0;
  return 1;
}

/* ── features ──────────────────────────────────────────────────────── */
#define B(k) (1 << R_##k)
#define FLATS (B(XY) | B(XZ) | B(YZ) | B(FACE) | B(FEAT))
#define AXES (B(X) | B(Y) | B(Z) | B(LINE) | B(EDGE) | B(FACE))
#define OPS { "op", "Operation", "New body|Join|Cut|Intersect", "new|join|cut|intersect" }
#define TARGET { "target", "Target bodies (empty = all)", B(BODY), 1 }
#define PROFILE { "profile", "Profile", B(REGION) | B(FEAT) | B(FACE), 1 }
#define XYZ { "x", "X", "0", 1 }, { "y", "Y", "0", 1 }, { "z", "Z", "0", 1 }
const char *const op_name[4] = { "New body", "Join", "Cut", "Intersect" };
const char *const con_word[C_KINDS] = { "coincident", "horizontal", "vertical", "parallel", "perpendicular", "tangent", "equal", "concentric", "collinear", "midpoint", "symmetric", "fix", "on", "distance", "hdistance", "vdistance", "linedistance", "radius", "diameter", "angle" };
const FeatInfo feat_info[F_KINDS] = {
  [F_SKETCH] = { "sketch", "Sketch", 0xf5ad, {{0}}, {{0}}, { { "plane", "Plane", FLATS, 0 } } },
  [F_EXTRUDE] = { "extrude", "Extrude", 0xf062, { { "distance", "Distance", "10", 1 }, { "distance2", "Distance on the other side", "10", 1 }, { "taper", "Draft angle", "0", 2 } }, { OPS, { "side", "Direction", "One side|Symmetric|Two sides|Through all", "one|symmetric|two|through" }, { "flip", "Flip", "No|Yes", "no|yes" } }, { PROFILE, TARGET } },
  [F_REVOLVE] = { "revolve", "Revolve", 0xf2f1, { { "angle", "Angle", "360", 2 } }, { OPS, { "side", "Direction", "One side|Symmetric", "one|symmetric" }, { "flip", "Flip", "No|Yes", "no|yes" } }, { PROFILE, { "axis", "Axis", AXES, 0 }, TARGET } },
  [F_SWEEP] = { "sweep", "Sweep", 0xf55b, {{0}}, { OPS }, { PROFILE, { "path", "Sketch or edges of the path", B(FEAT) | B(EDGE), 1 }, TARGET } },
  [F_LOFT] = { "loft", "Loft", 0xf0b0, {{0}}, { OPS }, { { "profile", "Profiles (2 or more, in order)", B(REGION) | B(FEAT) | B(FACE), 1 }, TARGET } },
  [F_BOX] = { "box", "Box", 0xf1b2, { { "width", "Width X", "40", 1 }, { "depth", "Depth Y", "30", 1 }, { "height", "Height Z", "20", 1 }, XYZ }, { OPS, { "anchor", "Origin at", "Middle point|Corner point", "center|corner" } }, { { "plane", "Plane", FLATS, 0 }, TARGET } },
  [F_CYL] = { "cylinder", "Cylinder", 0xf1c0, { { "diameter", "Diameter", "20", 1 }, { "height", "Height", "30", 1 }, XYZ }, { OPS }, { { "plane", "Plane", FLATS, 0 }, TARGET } },
  [F_SPHERE] = { "sphere", "Sphere", 0xf111, { { "diameter", "Diameter", "30", 1 }, XYZ }, { OPS }, { { "plane", "Plane", FLATS, 0 }, TARGET } },
  [F_CONE] = { "cone", "Cone", 0xf0d8, { { "diameter", "Lower diameter", "30", 1 }, { "diameter2", "Upper diameter", "0", 1 }, { "height", "Height", "30", 1 }, XYZ }, { OPS }, { { "plane", "Plane", FLATS, 0 }, TARGET } },
  [F_TORUS] = { "torus", "Torus", 0xf1ce, { { "diameter", "Diameter of the centre", "40", 1 }, { "tube", "Diameter of the section", "10", 1 }, XYZ }, { OPS }, { { "plane", "Plane", FLATS, 0 }, TARGET } },
  [F_HOLE] = { "hole", "Hole", 0xf192, { { "diameter", "Diameter", "6", 1 }, { "depth", "Depth", "15", 1 }, { "cdiameter", "Diameter of the counterbore/countersink", "11", 1 }, { "cdepth", "Depth of the counterbore", "6", 1 }, { "cangle", "Angle of the countersink", "90", 2 } }, { { "type", "Kind", "Simple|Counterbore|Countersink", "simple|counterbore|countersink" }, { "through", "Depth", "Through all|Given", "yes|no" }, { "tip", "Tip", "118°|Flat tip", "drill|flat" } }, { { "at", "Positions (points on a face, round edges, sketches with points)", B(FACE) | B(EDGE) | B(FEAT), 1 }, TARGET } },
  [F_FILLET] = { "fillet", "Fillet", 0xf0c8, { { "radius", "Radius", "3", 1 } }, { { "chain", "Tangent edges", "Follow|Do not follow", "yes|no" } }, { { "edges", "Edges or faces", B(EDGE) | B(FACE), 1 } } },
  [F_CHAMFER] = { "chamfer", "Chamfer", 0xf5ee, { { "distance", "Distance", "2", 1 }, { "angle", "Angle", "45", 2 } }, { { "chain", "Tangent edges", "Follow|Do not follow", "yes|no" } }, { { "edges", "Edges or faces", B(EDGE) | B(FACE), 1 } } },
  [F_SHELL] = { "shell", "Shell", 0xf49e, { { "thickness", "Wall thickness", "2", 1 } }, {{0}}, { { "open", "Faces to open", B(FACE), 1 }, { "body", "Body (when no face is opened)", B(BODY), 0 } } },
  [F_COMBINE] = { "combine", "Combine", 0xf5fd, {{0}}, { { "op", "Operation", "Join|Cut|Intersect", "join|cut|intersect" }, { "keep", "Tool bodies", "Use up|Keep", "no|yes" } }, { { "body", "Targets", B(BODY), 0 }, { "tools", "Tool shapes", B(BODY), 1 } } },
  [F_MIRROR] = { "mirror", "Mirror", 0xf07e, {{0}}, { { "op", "Resulting body", "Join|New body", "join|new" } }, { { "source", "Bodies or features", B(BODY) | B(FEAT), 1 }, { "plane", "Mirror plane", FLATS, 0 } } },
  [F_LPAT] = { "pattern", "Linear pattern", 0xf00a, { { "count", "Quantity", "3", 0 }, { "spacing", "Item spacing", "20", 1 }, { "count2", "Number 2", "1", 0 }, { "spacing2", "Spacing 2", "20", 1 } }, { { "op", "Resulting body", "Join|New body", "join|new" } }, { { "source", "Bodies or features", B(BODY) | B(FEAT), 1 }, { "axis", "Direction", AXES, 0 }, { "axis2", "Direction 2", AXES, 0 } } },
  [F_CPAT] = { "circular", "Circular pattern", 0xf110, { { "count", "Quantity", "6", 0 }, { "angle", "Total angle", "360", 2 } }, { { "op", "Resulting body", "Join|New body", "join|new" } }, { { "source", "Bodies or features", B(BODY) | B(FEAT), 1 }, { "axis", "Axis", AXES, 0 } } },
  [F_MOVE] = { "move", "Move, rotate, scale", 0xf0b2, { XYZ, { "angle", "Rotation", "0", 2 }, { "scale", "Scale factor", "1", 0 } }, { { "copy", "Original body", "Move it|Make a copy", "no|yes" } }, { { "bodies", "Body", B(BODY), 1 }, { "axis", "Rotation axis", AXES, 0 } } },
  [F_SPLIT] = { "split", "Split body", 0xf0c4, {{0}}, { { "keep", "Side to keep", "Both|Front|Back", "both|front|back" } }, { { "bodies", "Body", B(BODY), 1 }, { "plane", "Plane", FLATS, 0 } } },
  [F_PLANE] = { "plane", "Work plane", 0xf279, { { "offset", "Offset", "10", 1 }, { "angle", "Slope", "0", 2 } }, {{0}}, { { "plane", "Reference plane", FLATS, 0 }, { "axis", "Axis to tilt about", AXES, 0 } } },
  [F_THREAD] = { "thread", "Thread", 0xf0ad, { { "pitch", "Pitch", "1", 1 }, { "length", "Length", "10", 1 } }, { { "size", "How the pitch is set", "Coarse (automatic)|Given", "auto|custom" }, { "extent", "Range", "Whole face|Given length", "full|length" }, { "hand", "Orientation", "Right-hand|Left-hand", "right|left" }, { "style", "Shown as", "Real shape|Name only", "model|cosmetic" } }, { { "face", "Cylindrical face", B(FACE), 1 } } },
  [F_SHEET] = { "sheet", "Sheet metal plate", 0xf24d, { { "thickness", "Sheet thickness", "1.5", 1 }, { "radius", "Inner radius", "1.5", 1 }, { "width", "Width (to bend a line into a sheet)", "40", 1 } }, { { "op", "Operation", "New body|Join", "new|join" }, { "side", "Side of the thickness", "Front|Back", "front|back" } }, { { "profile", "Closed profile or sketch with a chain of lines", B(REGION) | B(FEAT), 1 }, TARGET } },
  [F_FLANGE] = { "flange", "Flange (bend)", 0xf3be, { { "length", "Length", "20", 1 }, { "angle", "Bend angle", "90", 2 }, { "radius", "Inner radius", "1.5", 1 }, { "gap", "Gap at the start", "0", 1 }, { "gap2", "Gap at the end", "0", 1 } }, { { "measure", "How the length is measured", "Outer size|From the bend", "outside|straight" } }, { { "edges", "Edges at the rim of the sheet (to bend)", B(EDGE), 1 } } },
  [F_UNFOLD] = { "unfold", "Flat pattern of sheet metal", 0xf5a0, { { "kfactor", "K factor", "0.44", 0 } }, { { "op", "Result", "Replace by the flat shape|New body", "replace|new" } }, { { "face", "Flat face that stays", B(FACE), 0 } } },
  [F_PART] = { "part", "Part", 0xf12e, { { "params", "Parameters (e.g. Width=100; Height=20)", "", 3 }, XYZ, { "rx", "Rotation X", "0", 2 }, { "ry", "Rotation Y", "0", 2 }, { "rz", "Rotation Z", "0", 2 } }, {{0}}, {{0}} },
  [F_JOINT] = { "joint", "Mate", 0xf0c1, { { "offset", "Clearance", "0", 1 }, { "x", "Shift X", "0", 1 }, { "y", "Shift Y", "0", 1 }, { "angle", "Angle", "0", 2 }, { "from", "Start of the motion", "0", 2 }, { "to", "End of the motion", "360", 2 } }, { { "facing", "Orientation", "Face to face|Same direction", "face|same" }, { "motion", "Motion", "Fixed|Turn|Slide along", "fixed|turn|slide" } }, { { "moving", "Face or edge that moves", B(FACE) | B(EDGE), 0 }, { "fixed", "Face, edge, plane or axis to meet", FLATS | AXES, 0 } } },
  [F_MESH] = { "mesh", "Imported shape", 0xf56f, { { "scale", "Scale factor", "1", 0 } }, {{0}}, {{0}} },
};
static void st_free(State *s) {
  int i;
  for (i = 0; i < s->n; i++) mesh_free(s->b[i].m);
  free(s->b);
  memset(s, 0, sizeof *s);
}
static State st_copy(const State *s) {
  State r = {0};
  int i;
  for (i = 0; i < s->n; i++) PUSH(r.b, r.n, (Body) { s->b[i].id, mesh_ref(s->b[i].m), s->b[i].at });
  return r;
}
static void st_del(State *s, int i) {
  mesh_free(s->b[i].m);
  memmove(s->b + i, s->b + i + 1, sizeof *s->b * (size_t)(s->n - i - 1));
  s->n--;
}
static int st_find(const State *s, uint32_t id) {
  int i;
  for (i = 0; i < s->n; i++) if (s->b[i].id == id) return i;
  return -1;
}
static uint32_t st_id(const State *s, uint32_t feat) {       /* a new body of this feature */
  uint32_t k = feat;
  while (st_find(s, k) >= 0) k += 1 << 20;
  return k;
}
static void feat_clear(Feat *f) {
  sk_free(f->sk);
  mesh_free(f->mesh);
  mesh_free(f->tool);
  st_free(&f->st);
  free(f->ref);
  free(f->slot);
}
Doc *doc_new(void) {
  Doc *d = xalloc(sizeof *d);
  d->next = 1;
  d->density = 7.85;
  d->iundo = -1;
  return d;
}
static void doc_clear(Doc *d) {
  int i;
  for (i = 0; i < d->nf; i++) feat_clear(&d->f[i]);
  free(d->f);
  free(d->par);
  free(d->look);
  free(d->draw.dim);
}
void doc_free(Doc *d) {
  int i;
  if (!d) return;
  doc_clear(d);
  for (i = 0; i < d->nundo; i++) free(d->undo[i]);
  for (i = 0; i < d->npool; i++) mesh_free(d->pool[i]);
  for (i = 0; i < d->ndata; i++) free(d->data[i]);
  free(d->data);
  free(d->undo);
  free(d->pool);
  free(d);
}
int doc_find(const Doc *d, uint32_t id) {
  int i;
  for (i = 0; i < d->nf; i++) if (d->f[i].id == id) return i;
  return -1;
}
void doc_touch(Doc *d, int i) {
  d->dirty = MIN(d->dirty, MAX(i, 0));
}
Feat *doc_add(Doc *d, int kind) {
  Feat f = {0};
  int i, n = 1;
  f.kind = kind;
  f.id = d->next++;
  for (i = 0; i < d->nf; i++) if (d->f[i].kind == kind) n++;
  snprintf(f.name, sizeof f.name, "%s%d", _(feat_info[kind].name), n);
  for (i = 0; i < NEX; i++) if (feat_info[kind].ex[i].key) snprintf(f.ex[i], sizeof f.ex[i], "%s", feat_info[kind].ex[i].def);
  if (kind == F_SKETCH) f.sk = sk_new();
  PUSH(d->f, d->nf, f);
  i = MIN(d->marker, d->nf - 1);
  memmove(d->f + i + 1, d->f + i, sizeof *d->f * (size_t)(d->nf - 1 - i));
  d->f[i] = f;
  d->marker = i + 1;
  doc_touch(d, i);
  return &d->f[i];
}
void doc_del(Doc *d, int i) {
  feat_clear(&d->f[i]);
  memmove(d->f + i, d->f + i + 1, sizeof *d->f * (size_t)(d->nf - i - 1));
  d->nf--;
  if (d->marker > i) d->marker--;
  doc_touch(d, i);
}
static int feat_uses(const Feat *f, uint32_t id) {
  int i;
  for (i = 0; i < f->nref; i++) {
    const Ref *r = &f->ref[i];
    if (r->kind < R_XY || r->kind == R_LINE) if ((r->body & 0xFFFFF) == id || r->f1 == id || r->f2 == id) return 1;
  }
  return 0;
}
int doc_move(Doc *d, int from, int to) {                     /* 0 when it would leave something it needs */
  Feat t = d->f[from];
  int i;
  if (to == from || to < 0 || to >= d->nf) return 0;
  for (i = MIN(from, to); i <= MAX(from, to); i++) if (i != from && (to < from ? feat_uses(&t, d->f[i].id) : feat_uses(&d->f[i], t.id))) return 0;
  if (to > from) memmove(d->f + from, d->f + from + 1, sizeof t * (size_t)(to - from));
  else memmove(d->f + to + 1, d->f + to, sizeof t * (size_t)(from - to));
  d->f[to] = t;
  doc_touch(d, MIN(from, to));
  return 1;
}
static const uint32_t body_col[] = { 0x8FA8C4, 0xC9A77C, 0x86B39B, 0xB79AC0, 0xC48A86, 0x8DB4BE, 0xB5B27F };
Look *doc_look(Doc *d, uint32_t body) {
  int i;
  for (i = 0; i < d->nlook; i++) if (d->look[i].body == body) return &d->look[i];
  PUSH(d->look, d->nlook, (Look) { body, "", body_col[d->nlook % COUNT(body_col)], 0 });
  snprintf(d->look[i].name, sizeof d->look[i].name, _("Body%d"), i + 1);
  return &d->look[i];
}
const State *doc_state(const Doc *d) {
  static const State none;
  return d->marker ? &d->f[d->marker - 1].st : &none;
}

/* ── references ────────────────────────────────────────────────────── */
int ref_same(const Ref *a, const Ref *b) {
  if (a->kind != b->kind) return 0;
  if (a->kind >= R_XY && a->kind != R_LINE) return 1;
  if (a->kind == R_BODY) return a->body == b->body;
  if (a->kind == R_FEAT) return a->f1 == b->f1;
  if (a->kind == R_LINE) return a->f1 == b->f1 && a->s1 == b->s1;
  if (a->f1 != b->f1 || a->s1 != b->s1 || a->f2 != b->f2 || a->s2 != b->s2 || a->body != b->body) return 0;
  return vdist(a->p, b->p) < 1e-4 || (a->kind == R_REGION && a->s1);
}
void feat_ref(Feat *f, int slot, Ref r) {
  int i, n;
  for (i = 0; i < f->nref; i++) if (f->slot[i] == slot && ref_same(&f->ref[i], &r)) {
      memmove(f->ref + i, f->ref + i + 1, sizeof *f->ref * (size_t)(f->nref - i - 1));
      memmove(f->slot + i, f->slot + i + 1, sizeof *f->slot * (size_t)(f->nref - i - 1));
      f->nref--;
      return;
    }
  if (!feat_info[f->kind].slot[slot].many) feat_ref_clear(f, slot);
  n = f->nref;
  PUSH(f->ref, n, r);
  PUSH(f->slot, f->nref, slot);
}
void feat_ref_clear(Feat *f, int slot) {
  int i, k;
  for (i = k = 0; i < f->nref; i++) if (f->slot[i] != slot) {
      f->ref[k] = f->ref[i];
      f->slot[k++] = f->slot[i];
    }
  f->nref = k;
}
static double tri_dist(V3 p, V3 a, V3 b, V3 c) {
  V3 n = vnorm(vcross(vsub(b, a), vsub(c, a))), v[3];
  double d = fabs(vdot(vsub(p, a), n)), best = 1e300;
  int i, in = 1;
  v[0] = a, v[1] = b, v[2] = c;
  for (i = 0; i < 3; i++) {
    V3 e = vsub(v[(i + 1) % 3], v[i]);
    double t = CLAMP(vdot(vsub(p, v[i]), e) / fmax(vdot(e, e), 1e-300), 0, 1);
    if (vdot(vcross(n, e), vsub(p, v[i])) < 0) in = 0;
    best = fmin(best, vdist(p, vmad(v[i], e, t)));
  }
  return in ? d : best;
}
int ref_face(const Mesh *cm, const Ref *r) {
  Mesh *m = (Mesh *)cm;
  const Topo *t = mesh_topo(m);
  double *d = xalloc(sizeof(double) * (size_t)(t->nf + 1));
  int i, pass, best = -1;
  for (i = 0; i < t->nf; i++) d[i] = 1e300;
  for (i = 0; i < m->nt; i++) d[t->face[i]] = fmin(d[t->face[i]], tri_dist(r->p, m->v[m->t[i].v[0]], m->v[m->t[i].v[1]], m->v[m->t[i].v[2]]));
  for (pass = 0; pass < 2 && best < 0; pass++) for (i = 0; i < t->nf; i++) {
      const Surf *s = &m->s[t->f[i].s];
      if (!pass && (s->feat != r->f1 || s->sub != r->s1)) continue;
      if (pass && r->f1 && (d[i] > 1e-3 || vdot(t->f[i].n, r->n) < .999)) continue;      /* renamed, but still in its place */
      if (best < 0 || d[i] < d[best]) best = i;
    }
  free(d);
  return best;
}
static int is_name(const Surf *s, uint32_t f, int sub) {
  return s->feat == f && s->sub == sub;
}
int ref_edge(Mesh *m, const Ref *r) {
  const Topo *t = mesh_topo(m);
  int i, pass, best = -1;
  double bd = 1e300;
  for (pass = 0; pass < 2 && best < 0; pass++) for (i = 0; i < t->ne; i++) {
      const Surf *a = &m->s[t->e[i].s1], *b = &m->s[t->e[i].s2];
      double d = vdist(t->e[i].mid, r->p);
      if (t->e[i].closed && t->e[i].circle) d = fabs(vdist(t->e[i].c, r->p) - t->e[i].r) + fabs(vdot(vsub(r->p, t->e[i].c), t->e[i].ax));
      if (!pass && !((is_name(a, r->f1, r->s1) && is_name(b, r->f2, r->s2)) || (is_name(b, r->f1, r->s1) && is_name(a, r->f2, r->s2)))) continue;
      if (pass && r->f1 && d > 1e-2) continue;
      if (pass && t->e[i].circle) d = fmin(d, vdist(t->e[i].c, r->p));         /* by its centre, for people who write */
      if (d < bd) {
        bd = d;
        best = i;
      }
    }
  return best;
}
static int ref_body(const State *s, const Ref *r) {          /* the body a face or an edge is on now; it may have been joined to another */
  int i = st_find(s, r->body), k, q;
  if (r->kind == R_BODY) return i;
  if (i >= 0) return i;
  for (i = 0; i < s->n; i++) for (k = 0; k < s->b[i].m->ns; k++) if (is_name(&s->b[i].m->s[k], r->f1, r->s1)) {
        if (r->kind == R_FACE) return i;
        for (q = 0; q < s->b[i].m->ns; q++) if (is_name(&s->b[i].m->s[q], r->f2, r->s2)) return i;
      }
  return s->n && !r->f1 ? 0 : -1;
}
Ref ref_of_face(const Body *b, int face) {
  const Topo *t = mesh_topo(b->m);
  Ref r = {0};
  const Surf *s = &b->m->s[t->f[face].s];
  r.kind = R_FACE;
  r.body = b->id;
  r.f1 = s->feat, r.s1 = s->sub;
  r.p = t->f[face].c;
  r.n = t->f[face].n;
  return r;
}
Ref ref_of_edge(const Body *b, int edge) {
  const Topo *t = mesh_topo(b->m);
  const Edge *e = &t->e[edge];
  Ref r = {0};
  r.kind = R_EDGE;
  r.body = b->id;
  r.f1 = b->m->s[e->s1].feat, r.s1 = b->m->s[e->s1].sub;
  r.f2 = b->m->s[e->s2].feat, r.s2 = b->m->s[e->s2].sub;
  r.p = e->mid;
  r.n = e->circle ? e->ax : v3(0, 0, 0);
  return r;
}
static const State *before(const Doc *d, int i) {
  static const State none;
  return i > 0 ? &d->f[i - 1].st : &none;
}
int ref_plane(Doc *d, int upto, const Ref *r, Frame *f) {
  int i, k;
  f->o = v3(0, 0, 0);
  if (r->kind == R_XY) f->x = v3(1, 0, 0), f->y = v3(0, 1, 0), f->z = v3(0, 0, 1);
  else if (r->kind == R_XZ) f->x = v3(1, 0, 0), f->y = v3(0, 0, 1), f->z = v3(0, -1, 0);
  else if (r->kind == R_YZ) f->x = v3(0, 1, 0), f->y = v3(0, 0, 1), f->z = v3(1, 0, 0);
  else if (r->kind == R_FEAT) {
    i = doc_find(d, r->f1);
    if (i < 0 || i >= upto || (d->f[i].kind != F_PLANE && d->f[i].kind != F_SKETCH)) return 0;
    *f = d->f[i].fr;
  }
  else if (r->kind == R_FACE) {
    const State *s = before(d, upto);
    const Mesh *m;
    V3 n;
    if ((i = ref_body(s, r)) < 0 || (k = ref_face(m = s->b[i].m, r)) < 0) return 0;
    if (m->s[m->topo->f[k].s].kind != SF_PLANE) return 0;
    n = m->topo->f[k].n;
    *f = frame_of(vmul(n, vdot(n, m->topo->f[k].c)), n);     /* the origin stays below the world's, whatever the outline does */
  }
  else return 0;
  return 1;
}
int ref_axis(Doc *d, int upto, const Ref *r, V3 *o, V3 *dir) {
  int i, k;
  *o = v3(0, 0, 0);
  if (r->kind == R_X) *dir = v3(1, 0, 0);
  else if (r->kind == R_Y) *dir = v3(0, 1, 0);
  else if (r->kind == R_Z) *dir = v3(0, 0, 1);
  else if (r->kind == R_LINE) {
    const Sketch *s;
    V2 a, b;
    i = doc_find(d, r->f1);
    if (i < 0 || i >= upto || !(s = d->f[i].sk) || r->s1 >= s->ne || r->s1 < 0 || s->e[r->s1].dead || s->e[r->s1].kind != E_LINE) return 0;
    a = spt(s, s->e[r->s1].p[0]), b = spt(s, s->e[r->s1].p[1]);
    *o = fr_pt(&d->f[i].fr, a.x, a.y);
    *dir = vnorm(vsub(fr_pt(&d->f[i].fr, b.x, b.y), *o));
  }
  else if (r->kind == R_EDGE || r->kind == R_FACE) {
    const State *s = before(d, upto);
    Mesh *m;
    if ((i = ref_body(s, r)) < 0) return 0;
    m = s->b[i].m;
    if (r->kind == R_EDGE) {
      const Edge *e;
      if ((k = ref_edge(m, r)) < 0) return 0;
      e = &m->topo->e[k];
      if (e->circle) *o = e->c, *dir = e->ax;
      else if (e->n == 2) *o = m->v[e->v[0]], *dir = vnorm(vsub(m->v[e->v[1]], *o));
      else return 0;
      k = fabs(dir->x) > fabs(dir->y) ? (fabs(dir->x) > fabs(dir->z) ? 0 : 2) : fabs(dir->y) > fabs(dir->z) ? 1 : 2;
      if (vget(*dir, k) < 0) *dir = vmul(*dir, -1);          /* edges have no direction of their own */
    }
    else {
      const Surf *f;
      if ((k = ref_face(m, r)) < 0) return 0;
      f = &m->s[m->topo->f[k].s];
      if (f->kind == SF_FREE || f->kind == SF_SPHERE) return 0;
      *o = f->kind == SF_PLANE ? m->topo->f[k].c : f->o;
      *dir = f->kind == SF_PLANE ? m->topo->f[k].n : f->ax;
    }
  }
  else return 0;
  return 1;
}
static int region_sig(const Region *r) {                     /* a number for the set of curves around it */
  unsigned h = 0;
  int i, k;
  for (i = 0; i < r->n; i++) for (k = 0; k < r->l[i].n; k++) {
      int e = r->l[i].e[k];
      unsigned x;
      if (k && r->l[i].e[k - 1] == e) continue;
      x = (unsigned)(e + 1) * 2654435761u;
      h += x ^ x >> 13;
    }
  return (int)(h & 0x3FFFFFFF) | 1;
}
Ref ref_of_region(uint32_t sketch, const Region *r) {
  Ref q = {0};
  q.kind = R_REGION;
  q.f1 = sketch;
  q.s1 = region_sig(r);
  q.p = v3(r->in.x, r->in.y, 0);
  return q;
}
static void shapes_free(Shape *s, int n) {
  int i;
  for (i = 0; i < n; i++) regions_free(s[i].r, s[i].n);
  free(s);
}
/* The profiles in a slot, one shape for each sketch or face. */
static int shapes_of(Doc *d, int fi, int slot, int merge, Shape **out, char *err, size_t cap_) {
  Feat *f = &d->f[fi];
  Shape *s = NULL;
  int n = 0, i, k, j;
  *out = NULL;
  for (i = 0; i < f->nref; i++) if (f->slot[i] == slot) {
      const Ref *r = &f->ref[i];
      Shape a = {0};
      Region *g = NULL;
      char *take;
      int ng = 0, si;
      if (r->kind == R_FACE) {
        const State *st = before(d, fi);
        const Mesh *m;
        int b = ref_body(st, r), fc = b < 0 ? -1 : ref_face(m = st->b[b].m, r);
        HMap h;
        if (fc < 0 || !ref_plane(d, fi, r, &a.fr)) {
          snprintf(err, cap_, _("The flat face of the profile was not found"));
          break;
        }
        h = hm_new(m->nt * 3 + 1);
        for (k = 0; k < m->topo->ne; k++) for (j = 0; j + 1 < m->topo->e[k].n; j++) {
            hm_put(&h, ekey(m->topo->e[k].v[j], m->topo->e[k].v[j + 1]), k);
            hm_put(&h, ekey(m->topo->e[k].v[j + 1], m->topo->e[k].v[j]), k);
          }
        for (k = 0; k < m->nt; k++) if (m->topo->face[k] == fc) {
            Region t = {0};
            Loop l = {0};
            l.n = 3;
            l.p = xalloc(sizeof(V2) * 3);
            l.e = xalloc(sizeof(int) * 3);
            for (j = 0; j < 3; j++) {
              l.p[j] = fr_uv(&a.fr, m->v[m->t[k].v[j]]);
              l.e[j] = hm_get(&h, ekey(m->t[k].v[j], m->t[k].v[(j + 1) % 3]));
            }
            PUSH(t.l, t.n, l);
            PUSH(g, ng, t);
          }
        free(h.h);
        take = xalloc((size_t)ng + 1);
        memset(take, 1, (size_t)ng);
      }
      else {
        const Sketch *sk;
        si = doc_find(d, r->f1);
        if (si < 0 || si >= fi || !(sk = d->f[si].sk)) {
          snprintf(err, cap_, _("The sketch of the profile was not found"));
          break;
        }
        for (k = 0; k < i; k++) if (merge && f->slot[k] == slot && f->ref[k].f1 == r->f1 && f->ref[k].kind != R_FACE) break;
        if (k < i) continue;                                 /* taken care of with the first one */
        a.sk = sk;
        a.fr = d->f[si].fr;
        ng = sk_regions(sk, &g);
        take = xalloc((size_t)ng + 1);
        for (j = i; j < (merge ? f->nref : i + 1); j++) if (f->slot[j] == slot && f->ref[j].f1 == r->f1 && f->ref[j].kind != R_FACE) {
            const Ref *q = &f->ref[j];
            int hit = -1;
            if (q->kind == R_FEAT) {                         /* all of it: islands in holes included, holes left out */
              for (k = 0; k < ng; k++) {
                int dep = 0, w;
                for (w = 0; w < ng; w++) if (w != k && loop_in(&g[w].l[0], g[k].in)) dep++;
                if (dep % 2 == 0) take[k] = 1;
              }
              continue;
            }
            for (k = 0; k < ng; k++) if (region_sig(&g[k]) == q->s1 && (hit < 0 || hypot(g[k].in.x - q->p.x, g[k].in.y - q->p.y) < hypot(g[hit].in.x - q->p.x, g[hit].in.y - q->p.y))) hit = k;
            for (k = 0; k < ng && hit < 0; k++) if (region_hit(&g[k], v2(q->p.x, q->p.y))) hit = k;
            if (hit >= 0) take[hit] = 1;
            else snprintf(err, cap_, _("The selected profile no longer exists"));
          }
      }
      a.n = regions_merge(g, take, ng, &a.r);
      regions_free(g, ng);
      free(take);
      if (!a.n) {
        if (!*err) snprintf(err, cap_, _("There is no closed profile"));
        free(a.r);
        continue;
      }
      PUSH(s, n, a);
    }
  if (!n && !*err) snprintf(err, cap_, _("Choose a profile"));
  *out = s;
  return n;
}
/* the curves of a sketch or edges as one polyline */
static V3 *path_of(Doc *d, int fi, int slot, int *n, char *err, size_t cap_) {
  Feat *f = &d->f[fi];
  struct Pc { V3 *p; int n, used; } *c = NULL;
  int nc = 0, i, k, m, any;
  V3 *o = NULL;
  *n = 0;
  for (i = 0; i < f->nref; i++) if (f->slot[i] == slot) {
      const Ref *r = &f->ref[i];
      if (r->kind == R_FEAT) {
        int si = doc_find(d, r->f1);
        if (si < 0 || si >= fi || !d->f[si].sk) continue;
        for (k = 0; k < d->f[si].sk->ne; k++) if (!d->f[si].sk->e[k].cons) {
            V2 *p;
            struct Pc q = {0};
            m = sk_curve(d->f[si].sk, k, &p, 0);
            if (m > 1) {
              q.p = xalloc(sizeof(V3) * (size_t)m);
              q.n = m;
              while (m--) q.p[m] = fr_pt(&d->f[si].fr, p[m].x, p[m].y);
              PUSH(c, nc, q);
            }
            free(p);
          }
      }
      else if (r->kind == R_EDGE) {
        const State *st = before(d, fi);
        int b = ref_body(st, r), e = b < 0 ? -1 : ref_edge(st->b[b].m, r);
        if (e >= 0) {
          const Edge *q = &st->b[b].m->topo->e[e];
          struct Pc x = {0};
          x.p = xalloc(sizeof(V3) * (size_t)q->n);
          x.n = q->n;
          for (k = 0; k < q->n; k++) x.p[k] = st->b[b].m->v[q->v[k]];
          PUSH(c, nc, x);
        }
      }
    }
  if (nc) {
    c[0].used = 1;
    for (k = 0; k < c[0].n; k++) PUSH(o, *n, c[0].p[k]);
    do {
      any = 0;
      for (i = 0; i < nc; i++) if (!c[i].used) {
          int w = -1, z = c[i].n;
          if (vdist(o[*n - 1], c[i].p[0]) < 1e-4) w = 0;
          else if (vdist(o[*n - 1], c[i].p[z - 1]) < 1e-4) w = 1;
          else if (vdist(o[0], c[i].p[z - 1]) < 1e-4) w = 2;
          else if (vdist(o[0], c[i].p[0]) < 1e-4) w = 3;
          if (w < 0) continue;
          for (k = 1; k < z; k++) {
            V3 p = c[i].p[w == 0 || w == 3 ? k : z - 1 - k];
            PUSH(o, *n, p);
            if (w >= 2) {
              memmove(o + 1, o, sizeof *o * (size_t)(*n - 1));
              o[0] = p;
            }
          }
          c[i].used = 1;
          any = 1;
        }
    } while (any);
    for (i = 0; i < nc; i++) if (!c[i].used) snprintf(err, cap_, _("The path is not connected"));
  }
  else snprintf(err, cap_, _("Choose a path"));
  for (i = 0; i < nc; i++) free(c[i].p);
  free(c);
  return o;
}

/* ── the rebuild ───────────────────────────────────────────────────── */
static double mesh_area(const Mesh *m) {
  double a = 0;
  int i;
  for (i = 0; i < m->nt; i++) a += vlen(tri_cross(m, i)) / 2;
  return a;
}
static const Ref *slot_ref(const Feat *f, int slot) {
  int i;
  for (i = 0; i < f->nref; i++) if (f->slot[i] == slot) return &f->ref[i];
  return NULL;
}
static int is_target(const State *s, int b, const Feat *f, int slot) {     /* an empty slot means all */
  int i, any = 0;
  if (slot >= 0) for (i = 0; i < f->nref; i++) if (f->slot[i] == slot) {
        any = 1;
        if (f->ref[i].body == s->b[b].id) return 1;
      }
  return !any;
}
static void check(Feat *f, const Mesh *m) {
  if (m->open && !*f->err) snprintf(f->err, sizeof f->err, _("The shape could not be closed. Change the dimensions slightly"));
}
Mesh *mesh_section(Mesh *m, const Frame *f) {
  Shape s = {0};
  Region g = {0};
  Loop l = {0};
  V2 c[4], mid = fr_uv(f, vmix(m->lo, m->hi, .5));
  int e[4] = { 0, 1, 2, 3 };
  double R = vdist(m->lo, m->hi) * 1.1 + 1;
  Mesh *half, *r;
  c[0] = v2(mid.x - R, mid.y - R), c[1] = v2(mid.x + R, mid.y - R), c[2] = v2(mid.x + R, mid.y + R), c[3] = v2(mid.x - R, mid.y + R);
  l.p = c, l.e = e, l.n = 4;
  g.l = &l, g.n = 1;
  s.r = &g, s.n = 1, s.fr = *f;
  half = extrude(&s, 0, fabs(vdot(vsub(vmix(m->lo, m->hi, .5), f->o), f->z)) + R, 0, 0xFFFFF);
  r = mesh_bool(m, half, OP_CUT);
  mesh_free(half);
  return r;
}
/* the connected piece each triangle belongs to; a cavity stays with the piece around it */
static int *lumps(const Mesh *m, int *n) {
  int *u = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *p = xalloc(sizeof(int) * (size_t)(m->nt + 1)), *id = xalloc(sizeof(int) * (size_t)(m->nv + 1)), i;
  double *v;
  for (i = 0; i < m->nv; i++) u[i] = i, id[i] = -1;
  for (i = 0; i < m->nt; i++) u[uf_find(u, m->t[i].v[0])] = uf_find(u, m->t[i].v[1]), u[uf_find(u, m->t[i].v[1])] = uf_find(u, m->t[i].v[2]);
  *n = 0;
  for (i = 0; i < m->nt; i++) {
    int r = uf_find(u, m->t[i].v[0]);
    if (id[r] < 0) id[r] = (*n)++;
    p[i] = id[r];
  }
  v = xalloc(sizeof *v * (size_t)(*n + 1));
  for (i = 0; i < m->nt; i++) v[p[i]] += vdot(vsub(m->v[m->t[i].v[0]], m->lo), vcross(vsub(m->v[m->t[i].v[1]], m->lo), vsub(m->v[m->t[i].v[2]], m->lo)));
  for (i = 0; i < *n; i++) if (v[i] < 0) {                    /* not worth telling apart */
      memset(p, 0, sizeof(int) * (size_t)m->nt);
      *n = 1;
    }
  free(u);
  free(id);
  free(v);
  return p;
}
static Mesh *lump(const Mesh *m, const int *part, int k) {
  TB b = {0};
  int i, j;
  b.s = xdup(m->s, sizeof *m->s * (size_t)m->ns);
  b.ns = m->ns;
  for (i = 0; i < m->nt; i++) if (part[i] == k) {
      for (j = 0; j < 3; j++) tb_v(&b, m->v[m->t[i].v[j]]);
      tb_t(&b, b.nv - 3, b.nv - 2, b.nv - 1, m->t[i].s);
    }
  return tb_mesh(&b, 0);
}
/* use the tool on the bodies; it is not freed */
static void apply(Feat *f, Mesh *tool, int op, int slot) {
  State *s = &f->st;
  int i, first = -1, hits = 0;
  if (!tool || !tool->nt) return;
  if (op == OP_JOIN) {
    Mesh *acc = mesh_ref(tool);
    for (i = 0; i < s->n; i++) {
      Mesh *a = s->b[i].m, *u;
      if (!is_target(s, i, f, slot) || !box_hit(a->lo, a->hi, acc->lo, acc->hi, EPS)) continue;
      u = mesh_bool(a, acc, OP_JOIN);
      if (mesh_area(u) > mesh_area(a) + mesh_area(acc) - 1e-7 && mesh_vol(u) > mesh_vol(a) + mesh_vol(acc) - 1e-7) {
        mesh_free(u);                                        /* side by side */
        continue;
      }
      check(f, u);
      mesh_free(acc);
      acc = u;
      if (first < 0) first = i;
      else st_del(s, i--);
    }
    if (first >= 0) {
      mesh_free(s->b[first].m);
      s->b[first].m = acc;
      return;
    }
    mesh_free(acc);
    op = OP_NEW;
  }
  if (op == OP_NEW) {                                        /* one body for each connected piece */
    int n, k, *part = lumps(tool, &n);
    for (k = 0; k < n; k++) {
      Mesh *m = n == 1 ? mesh_ref(tool) : lump(tool, part, k);
      PUSH(s->b, s->n, (Body) { st_id(s, f->id), m });
    }
    free(part);
    return;
  }
  for (i = 0; i < s->n; i++) {
    Mesh *a = s->b[i].m, *u;
    if (!is_target(s, i, f, slot)) continue;
    u = mesh_bool(a, tool, op);
    if (u != a) hits += op == OP_AND || fabs(mesh_vol(u) - mesh_vol(a)) > 1e-9;
    check(f, u);
    mesh_free(a);
    s->b[i].m = u;
    if (!u->nt) st_del(s, i--);
  }
  if (!hits && !*f->err) snprintf(f->err, sizeof f->err, _("It touches no body"));
}
static void add_tool(Feat *f, Mesh *m) {                     /* everything this feature adds, for patterns */
  if (!f->tool) f->tool = mesh_ref(m);
  else {
    Mesh *u = mesh_bool(f->tool, m, OP_JOIN);
    mesh_free(f->tool);
    f->tool = u;
  }
}
static double through(const State *s, const Frame *f) {      /* far enough to pass every body */
  double r = 1;
  int i, k;
  for (i = 0; i < s->n; i++) for (k = 0; k < 8; k++) {
      V3 p = v3(k & 1 ? s->b[i].m->hi.x : s->b[i].m->lo.x, k & 2 ? s->b[i].m->hi.y : s->b[i].m->lo.y, k & 4 ? s->b[i].m->hi.z : s->b[i].m->lo.z);
      r = fmax(r, fabs(vdot(vsub(p, f->o), f->z)));
    }
  return r * 1.05 + 1;
}
static Mesh *hole_tool(const Feat *f, V3 at, V3 n, double deep, double up) {
  Frame fr = frame_of(at, n);
  V2 p[10];
  int sub[10], k = 0, i, type = f->opt[0];
  double r = f->v[0] / 2, R = f->v[2] / 2, tip = f->opt[1] && !f->opt[2] ? r / tan(59 * DEG) : 0;
  if (tip > 0) sub[k] = 0, p[k++] = v2(0, -deep - tip);
  else sub[k] = 0, p[k++] = v2(0, -deep);
  sub[k] = 1, p[k++] = v2(r, -deep);
  if (type == 1 && R > r) {
    sub[k] = 2, p[k++] = v2(r, -f->v[3]);
    sub[k] = 3, p[k++] = v2(R, -f->v[3]);
    sub[k] = 4, p[k++] = v2(R, up);
  }
  else if (type == 2 && R > r) {
    double h = (R - r) / tan(f->v[4] / 2 * DEG);
    sub[k] = 2, p[k++] = v2(r, -h);
    if (up > 0) sub[k] = 3, p[k++] = v2(R, 0);
    sub[k] = 4, p[k++] = v2(R, up);
  }
  else sub[k] = 4, p[k++] = v2(r, up);
  sub[k] = 0, p[k++] = v2(0, up);
  for (i = 0; i < k; i++) p[i].x = fmax(p[i].x, 0);
  return lathe(p, sub, k, &fr, arc_steps(fmax(r, type ? R : r)), f->id, 0);
}
/* ── threads: the basic profile of ISO 68-1, coarse pitches of ISO 261 ── */
static const double iso_m[][2] = { { 1, .25 }, { 1.2, .25 }, { 1.6, .35 }, { 2, .4 }, { 2.5, .45 }, { 3, .5 }, { 4, .7 }, { 5, .8 }, { 6, 1 }, { 8, 1.25 }, { 10, 1.5 }, { 12, 1.75 }, { 14, 2 }, { 16, 2 }, { 18, 2.5 }, { 20, 2.5 }, { 22, 2.5 }, { 24, 3 }, { 27, 3 }, { 30, 3.5 }, { 33, 3.5 }, { 36, 4 }, { 39, 4 }, { 42, 4.5 }, { 45, 4.5 }, { 48, 5 }, { 52, 5 }, { 56, 5.5 }, { 60, 5.5 }, { 64, 6 } };
#define THREAD_H .541265877                                  /* depth for a pitch of 1 */
static double free_end(Mesh *m, V3 o, V3 out, V3 side, double p) {     /* how far a groove may run on past an end; 0: there is material */
  int i;
  for (i = 0; i <= 10; i++) if (!mesh_inside(m, vadd(vmad(o, out, (i * .25 + .02) * p), side))) return (i * .25 + .6) * p;
  return 0;
}
static int plain_threads;                                    /* while a drawing is made */
static double thr[3];                                        /* the last thread: other radius, from, to */
static Mesh *thread_tool(Mesh *m, int fc, const Feat *f, V3 near_, char *note, size_t ncap, char *err, size_t cap_) {
  const Topo *t = mesh_topo(m);
  Surf s = m->s[t->f[fc].s];
  Frame fr = frame_of(s.o, s.ax);
  TB b = {0};
  double z0 = 1e300, z1 = -1e300, side = 0, r = s.r, p = f->v[0], h, e, lo, hi, a, nom, best = 1e300;
  int i, j, n, inner, st = arc_steps(r), sf[4], left = f->opt[2], cut0, cut1;
  if (s.kind != SF_CYL) {
    snprintf(err, cap_, _("Threads can be made on cylindrical faces"));
    return NULL;
  }
  for (i = 0; i < m->nt; i++) if (t->face[i] == fc) for (j = 0; j < 3; j++) {
        V3 q = vsub(m->v[m->t[i].v[j]], s.o);
        a = vdot(q, fr.z);
        z0 = fmin(z0, a), z1 = fmax(z1, a);
        side += vdot(vmad(q, fr.z, -a), tri_cross(m, i));
      }
  inner = side < 0;
  for (nom = 2 * r, i = j = 0; i < COUNT(iso_m); i++) {      /* a hole has the inner diameter, or that of the drill */
    a = inner ? fmin(fabs(iso_m[i][0] - 2 * THREAD_H * iso_m[i][1] - 2 * r), fabs(iso_m[i][0] - iso_m[i][1] - 2 * r)) : fabs(iso_m[i][0] - 2 * r);
    if (a < best) best = a, j = i;
  }
  if (!f->opt[0]) p = iso_m[j][1];
  if (p <= 0 || THREAD_H * p > r * .6) {
    snprintf(err, cap_, _("A pitch of %g is too large for this diameter"), p);
    return NULL;
  }
  if (!f->opt[0] && best < .15 * iso_m[j][1] + .05) snprintf(note, ncap, "M%g", iso_m[j][0]);
  else snprintf(note, ncap, "M%.4g×%.4g", inner ? round((2 * r + 2 * THREAD_H * p) * 100) / 100 : nom, p);
  if (left) snprintf(note + strlen(note), ncap - strlen(note), " LH");
  h = THREAD_H * p, e = .05 * p;
  {
    V3 off = vmul(fr.x, inner ? r + h / 2 : r - h / 2), bot = vmad(s.o, fr.z, z0), top = vmad(s.o, fr.z, z1);
    double f0 = free_end(m, bot, vmul(fr.z, -1), off, p), f1 = free_end(m, top, fr.z, off, p), l = f->v[1];
    lo = z0 - f0, hi = z1 + f1, cut0 = !f0, cut1 = !f1;
    if (f->opt[1]) {                                         /* from the open end, or from the one next to the click */
      int from1 = f1 > 0 && (f0 <= 0 || vdist(near_, top) < vdist(near_, bot));
      if (l <= 0) {
        snprintf(err, cap_, _("The length must be greater than 0"));
        return NULL;
      }
      if (l < z1 - z0) {
        if (from1) lo = z1 - l, cut0 = 1;
        else hi = z0 + l, cut1 = 1;
      }
    }
  }
  if (cut0) lo += p / 2;
  if (cut1) hi -= p / 2;
  thr[0] = inner ? r + h : r - h, thr[1] = fmax(lo, z0), thr[2] = fmin(hi, z1);
  if (cut0) thr[1] = fmax(lo - p / 2, z0);
  if (cut1) thr[2] = fmin(hi + p / 2, z1);
  if (f->opt[3] || plain_threads) return NULL;                                /* the name is all */
  n = (int)ceil((hi - lo) / p * st);
  if (n < st / 4) {
    snprintf(err, cap_, _("Too short for a thread"));
    return NULL;
  }
  if (n > 60000) {
    snprintf(err, cap_, _("Too many turns"));
    return NULL;
  }
  for (i = 0; i < 4; i++) sf[i] = tb_s(&b, surf(SF_FREE, f->id, i, s.o, fr.z, 0));
  for (i = 0; i <= n; i++) {
    double z = lo + (hi - lo) * i / n, w = 0, run = .7 * st;
    double an = 360. * (left ? -1 : 1) * (z - lo) / p, c = sin_deg(an + 90), q = sin_deg(an);
    V3 d = vadd(vmul(fr.x, c), vmul(fr.y, q));
    if (cut0 && i < run) w = fmax(w, 1 - i / run);           /* the groove fades out inside the material */
    if (cut1 && n - i < run) w = fmax(w, 1 - (n - i) / run);
    w *= h + e * .5;
    for (j = 0; j < 4; j++) {
      double dep = j == 1 || j == 2 ? h : -e, wd = j == 1 || j == 2 ? p / 8 : p * 7 / 16 + e * tan(30 * DEG), R = inner ? r + dep - w : r - dep + w;
      tb_v(&b, vadd(vmad(s.o, fr.z, z + (j < 2 ? -wd : wd)), vmul(d, R)));
    }
  }
  for (i = 0; i < n; i++) for (j = 0; j < 4; j++) {
      int k = (j + 1) % 4;
      tb_quad(&b, i * 4 + j, i * 4 + k, i * 4 + 4 + k, i * 4 + 4 + j, sf[j]);
    }
  i = tb_s(&b, surf(SF_FREE, f->id, 4, s.o, fr.z, 0));
  tb_quad(&b, 0, 3, 2, 1, i);
  i = tb_s(&b, surf(SF_FREE, f->id, 5, s.o, fr.z, 0));
  tb_quad(&b, n * 4, n * 4 + 1, n * 4 + 2, n * 4 + 3, i);
  return tb_mesh(&b, 1);
}

/* ── sheet metal ───────────────────────────────────────────────────── */
static Mesh *prism(Sketch *sk, const Frame *fr, double z0, double z1, uint32_t id) {      /* all areas of a small sketch */
  Shape s = {0};
  Mesh *m;
  s.fr = *fr;
  s.sk = sk;
  {                                                          /* without the holes */
    Region *g;
    int n = sk_regions(sk, &g), i, w;
    char *take = xalloc((size_t)n + 1);
    for (i = 0; i < n; i++) for (take[i] = 1, w = 0; w < n; w++) if (w != i && loop_in(&g[w].l[0], g[i].in)) take[i] ^= 1;
    s.n = regions_merge(g, take, n, &s.r);
    regions_free(g, n);
    free(take);
  }
  m = s.n ? extrude(&s, z0, z1, 0, id) : NULL;
  regions_free(s.r, s.n);
  return m;
}
static void add_arc(Sketch *k, V2 c, int a, int b, int ccw) {
  int p[3];
  p[0] = sk_pt(k, c.x, c.y), p[1] = ccw ? a : b, p[2] = ccw ? b : a;
  sk_ent(k, E_ARC, 3, p, 0);
}
static void add_line(Sketch *k, int a, int b) {
  int p[2] = { a, b };
  sk_ent(k, E_LINE, 2, p, 0);
}
static Sketch *bent_strip(const V2 *p, int n, double t, double r) {     /* a plate along a polyline, on its left, with rounded bends */
  Sketch *k = sk_new();
  int i, q, last[2] = { -1, -1 }, first[2] = { -1, -1 };
  for (i = 0; i < n; i++) {
    V2 u = i ? p[i - 1] : p[0], w = i < n - 1 ? p[i + 1] : p[n - 1];
    double a0 = i ? atan2(p[i].y - u.y, p[i].x - u.x) : 0, a1 = i < n - 1 ? atan2(w.y - p[i].y, w.x - p[i].x) : 0, th;
    if (!i) a0 = a1;
    if (i == n - 1) a1 = a0;
    th = remainder(a1 - a0, 2 * M_PI);
    if (fabs(th) < 1e-6) {
      for (q = 0; q < 2; q++) {
        int x = sk_pt(k, p[i].x - (q ? t * sin(a0) : 0), p[i].y + (q ? t * cos(a0) : 0));
        if (last[q] >= 0) add_line(k, last[q], x);
        else first[q] = x;
        last[q] = x;
      }
      continue;
    }
    {
      double s = th > 0 ? 1 : -1, ra = th > 0 ? r + t : r, l = ra * tan(fabs(th) / 2);       /* the drawn side lies outside when it turns left */
      V2 in = v2(p[i].x - l * cos(a0), p[i].y - l * sin(a0)), c = v2(in.x - s * ra * sin(a0), in.y + s * ra * cos(a0));
      for (q = 0; q < 2; q++) {
        double R = q ? (th > 0 ? r : r + t) : ra;
        int x = sk_pt(k, c.x + s * R * sin(a0), c.y - s * R * cos(a0)), y = sk_pt(k, c.x + s * R * sin(a1), c.y - s * R * cos(a1));
        if (last[q] >= 0) add_line(k, last[q], x);
        else first[q] = x;
        add_arc(k, c, x, y, th > 0);
        last[q] = y;
      }
    }
  }
  add_line(k, first[0], first[1]);
  add_line(k, last[0], last[1]);
  return k;
}
static double depth_at(Mesh *m, V3 p, V3 dir) {              /* material from a point on the surface inwards */
  double t = mesh_ray(m, vmad(p, dir, 1e-4), dir, 0, NULL);
  return t < 0 ? -1 : t + 1e-4;
}
static Mesh *flange(Mesh *m, int e, const Feat *f, int copy, char *err, size_t cap_) {
  const Topo *t = mesh_topo(m);
  const Edge *q = &t->e[e];
  V3 a = m->v[q->v[0]], b = m->v[q->v[q->n - 1]], n1 = t->f[q->f1].n, n2 = t->f[q->f2].n, mid = vmix(a, b, .5), c;
  double len = vdist(a, b), d1, d2, th, ang = f->v[1] * DEG, r = f->v[2], l = f->v[0];
  Frame fr;
  Sketch *k;
  Mesh *o, *w;
  Mat id = mat_id();
  int p[4];
  if (q->circle || q->closed || fabs(q->len - len) > 1e-6 || m->s[q->s1].kind != SF_PLANE || m->s[q->s2].kind != SF_PLANE || fabs(vdot(n1, n2)) > 1e-3) {
    snprintf(err, cap_, _("Choose a straight edge at the rim of the sheet"));
    return NULL;
  }
  mid = vmad(vmad(mid, n1, -1e-3), n2, -1e-3);
  d1 = depth_at(m, mid, vmul(n1, -1)) + 1e-3, d2 = depth_at(m, mid, vmul(n2, -1)) + 1e-3;
  if (d1 > d2) c = n1, n1 = n2, n2 = c, th = d2;             /* n1: the skin on the side of the bend, n2: out of the edge */
  else th = d1;
  if (th <= 1e-3 || ang <= 0 || f->v[1] > 180 || r <= 0) {
    snprintf(err, cap_, _("The angle can be up to 180 and the bend radius must be greater than 0"));
    return NULL;
  }
  if (!f->opt[0]) l -= (r + th) * tan(fmin(ang, M_PI / 2) / 2);
  if (l < 1e-3 || f->v[3] < 0 || f->v[4] < 0 || f->v[3] + f->v[4] > len - 1e-3) {
    snprintf(err, cap_, l < 1e-3 ? _("The length is shorter than the bend") : _("The gaps are longer than the edge"));
    return NULL;
  }
  fr.x = n2, fr.y = n1, fr.z = vcross(n2, n1);
  fr.o = vdot(vsub(b, a), fr.z) > 0 ? a : b;
  k = sk_new();
  p[0] = sk_pt(k, 0, 0), p[1] = sk_pt(k, 0, -th);
  p[2] = sk_pt(k, r * sin(ang), r - r * cos(ang)), p[3] = sk_pt(k, (r + th) * sin(ang), r - (r + th) * cos(ang));
  add_line(k, p[0], p[1]);
  add_arc(k, v2(0, r), p[0], p[2], 1);
  add_arc(k, v2(0, r), p[1], p[3], 1);
  {
    int x = sk_pt(k, k->p[p[2]].x + l * cos(ang), k->p[p[2]].y + l * sin(ang)), y = sk_pt(k, k->p[p[3]].x + l * cos(ang), k->p[p[3]].y + l * sin(ang));
    add_line(k, p[2], x), add_line(k, p[3], y), add_line(k, x, y);
  }
  o = prism(k, &fr, f->v[3], len - f->v[4], f->id);
  sk_free(k);
  if (!o || !copy) return o;
  w = mesh_xform(o, &id, copy);
  mesh_free(o);
  return w;
}
/* The flat pattern: one skin of the plate is rolled out from a face, across every bend it runs smoothly into. */
typedef struct { int on; Frame fr; double c, s, tx, ty, R, mid, sg; } Roll;     /* place in the pattern; a bend: radius, middle angle, side */
static V2 roll_uv(const Roll *r, V3 p) {
  V2 u = fr_uv(&r->fr, p);
  if (r->R > 0) {
    double a = remainder(atan2(u.y, u.x) - r->mid, 2 * M_PI);
    u = v2(a * r->R * r->sg, vdot(vsub(p, r->fr.o), r->fr.z));
  }
  return v2(r->c * u.x - r->s * u.y + r->tx, r->s * u.x + r->c * u.y + r->ty);
}
static int bent_from(const Mesh *m, const V2 *p, int n, V2 *c, double *r) {     /* do these points lie on a circle? */
  V3 o, ax;
  int i;
  (void)m;
  if (n < 5 || !circle3(v3(p[0].x, p[0].y, 0), v3(p[n / 3].x, p[n / 3].y, 0), v3(p[n * 2 / 3].x, p[n * 2 / 3].y, 0), &o, &ax, r)) return 0;
  for (i = 0; i < n; i++) if (fabs(hypot(p[i].x - o.x, p[i].y - o.y) - *r) > 2e-4 + *r * 1e-5) return 0;
  *c = v2(o.x, o.y);
  return ax.z > 0 ? 1 : -1;
}
static Mesh *unfold(Mesh *m, int fc, double kf, Feat *f, char *err, size_t cap_) {
  const Topo *t = mesh_topo(m);
  Roll *R = xalloc(sizeof *R * (size_t)t->nf);
  Region *g = NULL, *u = NULL;
  Sketch *sk;
  Mesh *o = NULL;
  HMap h;
  char *take;
  int *Q = NULL, nq = 0, at, i, j, k, ng = 0, nu, bends = 0;
  double th;
  V2 (*bl)[2] = NULL;
  if (m->s[t->f[fc].s].kind != SF_PLANE) {
    snprintf(err, cap_, _("Choose a flat face"));
    free(R);
    return NULL;
  }
  {
    V3 p = v3(0, 0, 0);
    double big = 0;
    for (i = 0; i < m->nt; i++) if (t->face[i] == fc && vlen(tri_cross(m, i)) > big) {
        big = vlen(tri_cross(m, i));
        p = vmul(vadd(vadd(m->v[m->t[i].v[0]], m->v[m->t[i].v[1]]), m->v[m->t[i].v[2]]), 1 / 3.);
      }
    th = depth_at(m, p, vmul(t->f[fc].n, -1));
  }
  R[fc].on = 1, R[fc].c = 1;
  R[fc].fr = frame_of(vmul(t->f[fc].n, vdot(t->f[fc].n, t->f[fc].c)), t->f[fc].n);
  PUSH(Q, nq, fc);
  for (at = 0; at < nq; at++) for (i = 0; i < t->ne; i++) {
      const Edge *e = &t->e[i];
      int a = Q[at], b = e->f1 == a ? e->f2 : e->f2 == a ? e->f1 : -1;
      const Surf *s;
      Roll *q;
      V3 pa = m->v[e->v[0]], pb = m->v[e->v[e->n - 1]];
      V2 x, y, X, Y;
      double l;
      if (b < 0 || R[b].on || !e->smooth || e->closed || fabs(vdist(pa, pb) - e->len) > 1e-6) continue;
      s = &m->s[t->f[b].s];
      if (s->kind != SF_PLANE && (s->kind != SF_CYL || fabs(vdot(s->ax, vnorm(vsub(pb, pa)))) < 1 - 1e-6)) continue;
      q = &R[b];
      q->c = 1;
      if (s->kind == SF_PLANE) q->fr = frame_of(vmul(t->f[b].n, vdot(t->f[b].n, t->f[b].c)), t->f[b].n);
      else {
        double in = 0, sx = 0, sy = 0;
        q->fr = frame_of(s->o, s->ax);
        for (j = 0; j < m->nt; j++) if (t->face[j] == b) {
            V3 p = vmul(vadd(vadd(m->v[m->t[j].v[0]], m->v[m->t[j].v[1]]), m->v[m->t[j].v[2]]), 1 / 3.), n = tri_cross(m, j);
            V2 w = fr_uv(&q->fr, p);
            in += vdot(vsub(p, vmad(s->o, q->fr.z, vdot(vsub(p, s->o), q->fr.z))), n);
            sx += w.x * vlen(n), sy += w.y * vlen(n);
          }
        q->mid = atan2(sy, sx);
        q->sg = in > 0 ? 1 : -1;
        q->R = in > 0 ? s->r - th + kf * th : s->r + kf * th;          /* the length of a bend is that of its neutral fibre */
        if (q->R <= 0 || (in > 0 && s->r < th - 1e-6)) continue;
      }
      x = roll_uv(q, pa), y = roll_uv(q, pb);
      X = roll_uv(&R[a], pa), Y = roll_uv(&R[a], pb);
      l = hypot(y.x - x.x, y.y - x.y);
      l *= l;
      q->c = ((y.x - x.x) * (Y.x - X.x) + (y.y - x.y) * (Y.y - X.y)) / l;
      q->s = ((y.x - x.x) * (Y.y - X.y) - (y.y - x.y) * (Y.x - X.x)) / l;
      q->tx = X.x - (q->c * x.x - q->s * x.y), q->ty = X.y - (q->s * x.x + q->c * x.y);
      q->on = 1;
      PUSH(Q, nq, b);
    }
  h = hm_new(m->nt * 3 + 1);
  for (k = 0; k < t->ne; k++) for (j = 0; j + 1 < t->e[k].n; j++) {
      hm_put(&h, ekey(t->e[k].v[j], t->e[k].v[j + 1]), k);
      hm_put(&h, ekey(t->e[k].v[j + 1], t->e[k].v[j]), k);
    }
  for (k = 0; k < m->nt; k++) if (R[t->face[k]].on) {
      Region x = {0};
      Loop l = {0};
      l.n = 3;
      l.p = xalloc(sizeof(V2) * 3);
      l.e = xalloc(sizeof(int) * 3);
      for (j = 0; j < 3; j++) {
        l.p[j] = roll_uv(&R[t->face[k]], m->v[m->t[k].v[j]]);
        l.p[j] = v2(round(l.p[j].x * 1e7) / 1e7, round(l.p[j].y * 1e7) / 1e7);
        l.e[j] = hm_get(&h, ekey(m->t[k].v[j], m->t[k].v[(j + 1) % 3]));
      }
      PUSH(x.l, x.n, l);
      PUSH(g, ng, x);
    }
  free(h.h);
  take = xalloc((size_t)ng + 1);
  memset(take, 1, (size_t)ng);
  nu = regions_merge(g, take, ng, &u);
  regions_free(g, ng);
  free(take);
  sk = sk_new();
  for (i = 0; i < nu; i++) for (j = 0; j < u[i].n; j++) {    /* outlines as lines, arcs and circles */
      const Loop *l = &u[i].l[j];
      V2 *p = xalloc(sizeof *p * (size_t)(l->n * 2 + 1)), c;
      int *id = xalloc(sizeof(int) * (size_t)(l->n * 2 + 1)), n = l->n, s = 0, from = -1, start = -1, run;
      double r;
      for (k = 0; k < n; k++) if (l->e[k] != l->e[(k + n - 1) % n]) s = k;
      for (k = 0; k <= n; k++) p[k] = l->p[(s + k) % n], id[k] = l->e[(s + k) % n];
      if (bent_from(m, p, n, &c, &r) && fabs(fabs(loop_area(l)) - M_PI * r * r) < .02 * r * r) {
        k = sk_pt(sk, c.x, c.y);
        sk_ent(sk, E_CIRCLE, 1, &k, r);
      }
      else for (k = 0; k < n; k += run) {
          int to, dir = 0;
          for (run = 1; k + run < n && id[k + run] == id[k]; run++) continue;
          if (run >= 4) dir = bent_from(m, p + k, run + 1, &c, &r);
          if (!dir) {                                        /* straight on as far as it goes */
            V2 a = p[k], d = v2(p[k + 1].x - a.x, p[k + 1].y - a.y);
            for (run = 1; k + run < n && fabs(d.x * (p[k + run + 1].y - a.y) - d.y * (p[k + run + 1].x - a.x)) < 1e-6 * hypot(d.x, d.y) && d.x * (p[k + run + 1].x - p[k + run].x) + d.y * (p[k + run + 1].y - p[k + run].y) > 0; run++) continue;
          }
          if (from < 0) start = from = sk_pt(sk, p[k].x, p[k].y);
          to = k + run >= n ? start : sk_pt(sk, p[k + run].x, p[k + run].y);
          if (dir) add_arc(sk, c, from, to, dir > 0);
          else add_line(sk, from, to);
          from = to;
        }
      free(p);
      free(id);
    }
  regions_free(u, nu);
  f->fr = R[fc].fr;
  o = prism(sk, &f->fr, 0, -th, f->id);
  for (i = 0; i < t->nf; i++) if (R[i].on && R[i].R > 0) {   /* the middle of each bend */
      double lo = 1e300, hi = -1e300;
      V2 a, b;
      for (j = 0; j < m->nt; j++) if (t->face[j] == i) for (k = 0; k < 3; k++) {
            double z = vdot(vsub(m->v[m->t[j].v[k]], R[i].fr.o), R[i].fr.z);
            lo = fmin(lo, z), hi = fmax(hi, z);
          }
      {
        V3 rr = vadd(vmul(R[i].fr.x, cos(R[i].mid)), vmul(R[i].fr.y, sin(R[i].mid))), x = vmad(vadd(R[i].fr.o, rr), R[i].fr.z, lo), y = vmad(vadd(R[i].fr.o, rr), R[i].fr.z, hi);
        a = roll_uv(&R[i], x), b = roll_uv(&R[i], y);
      }
      k = sk_pt(sk, a.x, a.y);
      add_line(sk, k, sk_pt(sk, b.x, b.y));
      sk->e[sk->ne - 1].cons = 1;
      bends++;
    }
  sk_free(f->sk);
  f->sk = sk;
  if (!bends) snprintf(err, cap_, _("No bend is connected to this face"));
  else if (!o || o->open) snprintf(err, cap_, _("The flat shape could not be closed"));
  snprintf(f->note, sizeof f->note, _("t%.4g  bends: %d"), th, bends);
  free(bl);
  free(Q);
  free(R);
  if (*err) {
    mesh_free(o);
    return NULL;
  }
  return o;
}
/* ── assemblies: models as parts, and joints that put them in their places ── */
static Mat frame_mat(const Frame *f);
static Mat frame_inv(const Frame *f);
static const char *data_keep(Doc *d, char *s) {              /* the document owns the text; equal ones are kept once */
  int i;
  for (i = 0; i < d->ndata; i++) if (!strcmp(d->data[i], s)) {
      free(s);
      return d->data[i];
    }
  PUSH(d->data, d->ndata, s);
  return s;
}
static uint64_t hash_s(const char *s, uint64_t h) {
  while (*s) h = (h ^ (unsigned char)*s++) * 1099511628211ull;
  return h;
}
typedef struct { uint64_t key; State st; Look *look; int nlook, used; char err[160]; } PartC;
static const PartC *part_state(const char *data, const char *set) {    /* the solids of a model; the last ones are kept */
  static PartC c[48];
  static int tick;
  uint64_t key = hash_s(set, hash_s(data, 1469598103934665603ull) * 31 + 7) + (uint64_t)plain_threads;
  int i, k = 0;
  Doc *t;
  char err[160] = "", *q, *e, *w, *sv;
  PartC n = { key, {0}, NULL, 0, 0, "" };
  for (i = 0; i < COUNT(c); i++) if (c[i].used && c[i].key == key) {
      c[i].used = ++tick;
      return &c[i];
    }
  t = doc_new();
  if (!doc_parse(t, data, err, sizeof err)) t->marker = 0;
  sv = sdup(set);
  for (q = sv; !*err && *q; q = e) {                         /* name=value; ... */
    e = q + strcspn(q, ";");
    if (*e) *e++ = 0;
    if (!(w = strchr(q, '='))) continue;
    *w++ = 0;
    for (i = 0; i < t->npar && strcmp(t->par[i].name, q); i++) continue;
    if (i == t->npar) snprintf(err, sizeof err, _("The part has no parameter %.40s"), q);
    else doc_set_param(t, q, w);
  }
  free(sv);
  if (!*err && doc_rebuild(t)) for (i = 0; i < t->marker; i++) if (*t->f[i].err && !*err) snprintf(err, sizeof err, _("%.40s in the part: %.90s"), t->f[i].name, t->f[i].err);
  for (i = 0; i < doc_state(t)->n; i++) {
    const Body *b = &doc_state(t)->b[i];
    Look *l = doc_look(t, b->id);
    if (l->hide) continue;
    PUSH(n.st.b, n.st.n, (Body) { b->id, mesh_ref(b->m), b->at });
    PUSH(n.look, n.nlook, *l);
  }
  doc_free(t);
  if (!*err && !n.st.n) snprintf(err, sizeof err, _("The part has no solid"));
  memcpy(n.err, err, sizeof err);
  for (i = 0; i < COUNT(c); i++) if (c[i].used < c[k].used) k = i;
  st_free(&c[k].st);
  free(c[k].look);
  c[k] = n;
  c[k].used = ++tick;
  return &c[k];
}
static int part_params(const Doc *d, const char *l, char *o, size_t cap_, char *err, size_t ec) {      /* values of this document for the part */
  size_t n = 0;
  *o = 0;
  while (*l) {
    char name[64], ex[96];
    size_t k = strcspn(l, ";"), q = strcspn(l, "=");
    double v;
    int i, dim = 0;
    if (q < k) {
      while (*l == ' ') l++, k--, q--;
      snprintf(name, sizeof name, "%.*s", (int)MIN(q, 60), l);
      for (i = (int)strlen(name); i && name[i - 1] == ' '; ) name[--i] = 0;
      snprintf(ex, sizeof ex, "%.*s", (int)MIN(k - q - 1, 90), l + q + 1);
      {
        Ex e = { d, ex, err, ec, 0, 0 };
        Val r;
        ex_ws(&e);
        r = ex_sum(&e);
        dim = r.d;
      }
      if (!doc_eval(d, ex, dim == 1, &v, err, ec)) return 0;
      n += (size_t)snprintf(o + n, cap_ - n, "%s=%.15g%s;", name, v, dim == 1 ? "mm" : "");
      if (n >= cap_) return 0;
    }
    else if (strspn(l, " ") < k) {
      snprintf(err, ec, _("Write parameters as NAME=VALUE;"));
      return 0;
    }
    l += k;
    if (*l) l++;
  }
  return 1;
}
static Mat at_of(const Body *b) {
  int i, k;
  for (i = 0; i < 3; i++) for (k = 0; k < 4; k++) if (b->at.m[i][k] != 0) return b->at;
  return mat_id();
}
static uint32_t comp_of(const Doc *d, uint32_t body) {       /* what moves as one: all bodies of a part, or a body */
  int i = doc_find(d, body & 0xFFFFF);
  return i >= 0 && d->f[i].kind == F_PART ? body & 0xFFFFF : body;
}
#define GROUND 0xFFFFFFFFu
static int round_loop(const Mesh *m, int e, V3 *o, V3 *z) {   /* an edge of a hole or a bolt with a thread: what it winds around */
  const Topo *t = m->topo;
  int k, i, p, q, grown = 1, *in;
  for (k = 0; k < 2; k++) {
    int found = 0;
    p = k ? t->e[e].f2 : t->e[e].f1;
    if (p < 0 || m->s[t->f[p].s].kind != SF_PLANE) continue;
    in = xalloc(sizeof *in * (size_t)t->ne);
    in[e] = 1;
    for (grown = 1; grown && !found; ) for (grown = i = 0; i < t->ne && !found; i++) if (in[i] == 1) {
          const Edge *a = &t->e[i];
          const Surf *f = &m->s[t->f[a->f1 == p ? a->f2 : a->f1].s];
          in[i] = 2, grown = 1;
          if ((f->kind == SF_CYL || f->kind == SF_CONE) && fabs(vdot(f->ax, t->f[p].n)) > .9999) {
            *z = t->f[p].n;
            *o = vmad(f->o, *z, vdot(vsub(t->f[p].c, f->o), *z));
            found = 1;
          }
          for (q = 0; q < t->ne; q++) if (!in[q] && (t->e[q].f1 == p || t->e[q].f2 == p)) {
              const Edge *b = &t->e[q];
              int a0 = a->v[0], a1 = a->v[a->n - 1], b0 = b->v[0], b1 = b->v[b->n - 1];
              if (a0 == b0 || a0 == b1 || a1 == b0 || a1 == b1) in[q] = 1;
            }
        }
    free(in);
    if (found) return 1;
  }
  return 0;
}
static int joint_frame(Doc *d, int fi, const Ref *r, Frame *f, uint32_t *comp) {
  *comp = GROUND;
  if (r->kind == R_FACE || r->kind == R_EDGE) {
    const State *s = before(d, fi);
    int i = ref_body(s, r), k;
    Mesh *m;
    Mat at;
    V3 z, l, x;
    if (i < 0) return 0;
    m = s->b[i].m;
    *comp = comp_of(d, s->b[i].id);
    if (r->kind == R_FACE) {
      const Face *c;
      const Surf *q;
      if ((k = ref_face(m, r)) < 0) return 0;
      c = &m->topo->f[k];
      q = &m->s[c->s];
      if (q->kind == SF_FREE) return 0;
      z = q->kind == SF_PLANE ? c->n : vnorm(q->ax);
      f->o = q->kind == SF_PLANE ? c->c : q->kind == SF_SPHERE ? q->o : vmad(q->o, z, vdot(vsub(c->c, q->o), z));
      if (vlen(z) < .5) z = v3(0, 0, 1);
    }
    else {
      const Edge *e;
      if ((k = ref_edge(m, r)) < 0) return 0;
      e = &m->topo->e[k];
      if (e->circle) {
        f->o = e->c, z = e->ax;
        for (k = 0; k < 2; k++) {                            /* away from the flat face it bounds */
          int q = k ? e->f2 : e->f1;
          if (q >= 0 && m->s[m->topo->f[q].s].kind == SF_PLANE && fabs(vdot(m->topo->f[q].n, e->ax)) > .999) {
            z = m->topo->f[q].n;
            break;
          }
        }
      }
      else if (e->n == 2) f->o = e->mid, z = vnorm(vsub(m->v[e->v[1]], m->v[e->v[0]]));
      else if (!round_loop(m, k, &f->o, &z)) return 0;
    }
    at = at_of(&s->b[i]);
    for (l = v3(0, 0, 0), k = 0; k < 3; k++) l = vadd(l, vmul(v3(at.m[k][0], at.m[k][1], at.m[k][2]), vget(z, k)));      /* as the part itself sees it */
    x = mat_dir(&at, frame_of(v3(0, 0, 0), vnorm(l)).x);
    f->z = z;
    f->x = vnorm(vmad(x, z, -vdot(x, z)));
    f->y = vcross(f->z, f->x);
    return 1;
  }
  if (r->kind == R_XY || r->kind == R_XZ || r->kind == R_YZ || r->kind == R_FEAT) return ref_plane(d, fi, r, f);
  {
    V3 o, a;
    if (!ref_axis(d, fi, r, &o, &a)) return 0;
    *f = frame_of(o, a);
    return 1;
  }
}
static void run_joint(Doc *d, int fi, char *err, size_t cap_) {
  Feat *f = &d->f[fi];
  const Ref *a = slot_ref(f, 0), *b = slot_ref(f, 1);
  Frame A, F, T;
  uint32_t *g = NULL, ca, cb;
  int n = 0, i, k, any = 1;
  double v[4], c, s;
  Mat to, from, x;
  if (!a || !b) {
    snprintf(err, cap_, a ? _("Choose what it is to meet") : _("Choose the face or edge that moves"));
    return;
  }
  if (!joint_frame(d, fi, a, &A, &ca) || !joint_frame(d, fi, b, &F, &cb)) {
    snprintf(err, cap_, _("The faces or edges to mate were not found (planes, cylinders, circles and lines can be used)"));
    return;
  }
  PUSH(g, n, ca);
  while (any) for (any = 0, i = 0; i < fi; i++) {            /* what is already joined to it comes along */
      const Feat *q = &d->f[i];
      uint32_t w[2];
      if (q->kind != F_JOINT || q->off || *q->err) continue;
      for (k = 0; k < 2; k++) {
        const Ref *r = slot_ref(q, k);
        int bi = r && (r->kind == R_FACE || r->kind == R_EDGE) ? ref_body(before(d, i), r) : -1;
        w[k] = bi < 0 ? GROUND : comp_of(d, before(d, i)->b[bi].id);
      }
      for (k = 0; k < 2; k++) {
        int p, in = 0, out = 0;
        for (p = 0; p < n; p++) in |= g[p] == w[k], out |= g[p] == w[!k];
        if (in && !out) {
          PUSH(g, n, w[!k]);
          any = 1;
        }
      }
    }
  for (i = 0; i < n; i++) if (g[i] == cb || g[i] == GROUND) {
      snprintf(err, cap_, g[i] == cb ? _("These 2 are already connected") : _("The moving side is already fixed to the origin. Swap the two"));
      free(g);
      return;
    }
  for (i = 0; i < 4; i++) v[i] = f->v[i];
  if (d->playing && f->opt[1]) v[f->opt[1] == 1 ? 3 : 0] = f->v[4] + (f->v[5] - f->v[4]) * d->play;
  c = cos(v[3] * DEG), s = sin_deg(v[3]);
  T.o = vmad(vmad(vmad(F.o, F.z, v[0]), F.x, v[1]), F.y, v[2]);
  T.x = vadd(vmul(F.x, c), vmul(F.y, s));
  T.z = f->opt[0] ? F.z : vmul(F.z, -1);
  T.y = vcross(T.z, T.x);
  to = frame_mat(&T), from = frame_inv(&A);
  x = mat_mul(&to, &from);
  for (i = 0; i < f->st.n; i++) for (k = 0; k < n; k++) if (comp_of(d, f->st.b[i].id) == g[k]) {
        Mesh *m = mesh_xform(f->st.b[i].m, &x, 0);
        Mat was = at_of(&f->st.b[i]);
        mesh_free(f->st.b[i].m);
        f->st.b[i].m = m;
        f->st.b[i].at = mat_mul(&x, &was);
        break;
      }
  free(g);
}
static void run_part(Doc *d, int fi, char *err, size_t cap_) {
  Feat *f = &d->f[fi];
  char set[1024];
  const PartC *c;
  Mat x, q;
  int i, k;
  *f->note = 0;
  if (!f->data) {
    snprintf(err, cap_, *f->file ? _("Cannot read the part file %.100s") : _("The model of the part is missing%.0s"), f->file);
    return;
  }
  if (!part_params(d, f->ex[0], set, sizeof set, err, cap_)) return;
  c = part_state(f->data, set);
  snprintf(err, cap_, "%s", c->err);
  x = mat_rot(v3(0, 0, 0), v3(1, 0, 0), f->v[4]);
  q = mat_rot(v3(0, 0, 0), v3(0, 1, 0), f->v[5]), x = mat_mul(&q, &x);
  q = mat_rot(v3(0, 0, 0), v3(0, 0, 1), f->v[6]), x = mat_mul(&q, &x);
  for (i = 0; i < 3; i++) x.m[i][3] = f->v[1 + i];
  for (i = 0; i < c->st.n; i++) {
    Mesh *m = mesh_xform(c->st.b[i].m, &x, 0);
    uint32_t id = st_id(&f->st, f->id);
    int fresh = 1;
    for (k = 0; k < m->ns; k++) {                            /* its faces belong to this feature now */
      m->s[k].sub = (int)(((m->s[k].feat * 2654435761u) ^ (m->s[k].feat >> 3) ^ ((uint32_t)m->s[k].sub * 1640531527u)) & 0x3FFFFFFF);
      m->s[k].feat = f->id;
    }
    PUSH(f->st.b, f->st.n, (Body) { id, m, x });
    for (k = 0; k < d->nlook; k++) if (d->look[k].body == id) fresh = 0;
    if (fresh) {
      Look *l = doc_look(d, id);
      const char *nm = c->look[i].name;
      for (k = 0; k < COUNT(body_col) && c->look[i].color != body_col[k]; k++) continue;
      if (k == COUNT(body_col)) l->color = c->look[i].color;          /* one that was chosen; the usual ones differ from part to part */
      if (c->st.n == 1 || !strncmp(nm, "Body", 4) || !strncmp(nm, "ボディ", strlen("ボディ"))) snprintf(l->name, sizeof l->name, c->st.n > 1 ? "%.50s-%d" : "%.50s", f->name, i + 1);
      else snprintf(l->name, sizeof l->name, "%s", nm);
    }
  }
}
static void run_feat(Doc *d, int fi) {
  Feat *f = &d->f[fi];
  const FeatInfo *I = &feat_info[f->kind];
  const State *bf = before(d, fi);
  const double *v = f->v;
  char *err = f->err;
  size_t cap_ = sizeof f->err;
  Shape *sh = NULL;
  int n = 0, i, k;
  Mesh *m;
  Frame fr;
  V3 o, ax;
  *err = 0;
  st_free(&f->st);
  mesh_free(f->tool);
  f->tool = NULL;
  f->st = st_copy(bf);
  if (f->off) return;
  for (i = 0; i < NEX; i++) if (I->ex[i].key && I->ex[i].dim != 3) {
      char t[120];
      if (!doc_eval(d, f->ex[i], f->kind == F_JOINT && i >= 4 ? f->opt[1] == 2 : I->ex[i].dim == 1, &f->v[i], t, sizeof t)) {
        snprintf(err, cap_, "%s: %s", I->ex[i].label, t);
        return;
      }
    }
  switch (f->kind) {
  case F_SKETCH: {
    const Ref *r = slot_ref(f, 0);
    if (!r || !ref_plane(d, fi, r, &f->fr)) {
      snprintf(err, cap_, _("The plane of the sketch was not found"));
      return;
    }
    for (i = 0; i < f->sk->nc; i++) if (!f->sk->c[i].dead && IS_DIM(f->sk->c[i].kind)) {
        char t[120];
        if (!doc_eval(d, f->sk->c[i].ex, f->sk->c[i].kind != C_ANGLE, &f->sk->c[i].v, t, sizeof t)) snprintf(err, cap_, _("Dimension: %s"), t);
      }
    if (!sk_solve(f->sk, -1, 0, 0) && !*err) snprintf(err, cap_, _("Constraints contradict each other (%d)"), f->sk->bad);
    return;
  }
  case F_EXTRUDE: {
    double a = 0, b = v[0], far_;
    n = shapes_of(d, fi, 0, 1, &sh, err, cap_);
    for (i = 0; i < n && !*err; i++) {
      far_ = through(bf, &sh[i].fr);
      a = 0, b = v[0];
      if (f->opt[1] == 1) a = -v[0] / 2, b = v[0] / 2;
      else if (f->opt[1] == 2) a = -v[1];
      else if (f->opt[1] == 3) b = f->opt[0] == OP_CUT ? -far_ : far_;
      if (f->opt[2]) a = -a, b = -b;
      if (fabs(b - a) < 1e-6) {
        snprintf(err, cap_, _("The distance is 0"));
        break;
      }
      m = extrude(&sh[i], a, b, v[2], f->id);
      if (m->open || !m->nt) snprintf(err, cap_, _("The draft angle is too large"));
      else add_tool(f, m);
      mesh_free(m);
    }
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 1);
    break;
  }
  case F_REVOLVE: {
    const Ref *r = slot_ref(f, 1);
    const char *e = NULL;
    double a = v[0];
    n = shapes_of(d, fi, 0, 1, &sh, err, cap_);
    if (*err) break;
    if (!r || !ref_axis(d, fi, r, &o, &ax)) {
      snprintf(err, cap_, _("Choose the axis"));
      break;
    }
    if (fabs(a) < 1e-6 || fabs(a) > 360 + 1e-9) {
      snprintf(err, cap_, _("The angle can be up to 360"));
      break;
    }
    for (i = 0; i < n && !*err; i++) {
      double a0 = f->opt[1] ? -a / 2 : 0, a1 = f->opt[1] ? a / 2 : a;
      if (f->opt[2]) a0 = -a0, a1 = -a1;
      m = revolve(&sh[i], o, ax, a0, a1, f->id, &e);
      if (!m) snprintf(err, cap_, "%s", e ? e : _("This profile cannot be revolved"));
      else add_tool(f, m);
      mesh_free(m);
    }
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 2);
    break;
  }
  case F_SWEEP: {
    const char *e = NULL;
    V3 *p;
    int np;
    n = shapes_of(d, fi, 0, 1, &sh, err, cap_);
    if (*err) break;
    p = path_of(d, fi, 1, &np, err, cap_);
    if (!*err) {
      V3 c = fr_pt(&sh[0].fr, sh[0].r[0].in.x, sh[0].r[0].in.y);
      if (vdist(p[np - 1], c) < vdist(p[0], c)) for (i = 0; i < np / 2; i++) {
          V3 t = p[i];
          p[i] = p[np - 1 - i];
          p[np - 1 - i] = t;
        }
      if (fabs(vdot(vnorm(vsub(p[1], p[0])), sh[0].fr.z)) < .05) snprintf(err, cap_, _("The plane of the profile is parallel to the start of the path"));
    }
    for (i = 0; i < n && !*err; i++) {
      m = sweep(&sh[i], p, np, f->id, &e);
      if (!m) snprintf(err, cap_, "%s", e ? e : _("Cannot sweep"));
      else add_tool(f, m);
      mesh_free(m);
    }
    free(p);
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 2);
    break;
  }
  case F_LOFT:
    n = shapes_of(d, fi, 0, 0, &sh, err, cap_);
    if (*err) break;
    if (n < 2) {
      snprintf(err, cap_, _("Choose 2 or more profiles"));
      break;
    }
    f->tool = loft(sh, n, f->id);
    if (f->tool->open) snprintf(err, cap_, _("These profiles cannot be lofted"));
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 1);
    break;
  case F_BOX:
  case F_CYL:
  case F_SPHERE:
  case F_CONE:
  case F_TORUS: {
    const Ref *r = slot_ref(f, 0);
    static const Ref xy = { R_XY, 0, 0, 0, 0, 0, { 0, 0, 0 }, { 0, 0, 0 } };
    static const int at[] = { 3, 2, 1, 3, 2 };
    const double *p = v + at[f->kind - F_BOX];
    V2 q[200];
    int sub[200];
    if (!ref_plane(d, fi, r ? r : &xy, &fr)) {
      snprintf(err, cap_, _("The plane was not found"));
      return;
    }
    fr.o = vmad(fr_pt(&fr, p[0], p[1]), fr.z, p[2]);
    if (f->kind == F_BOX) {
      Shape s = {0};
      Region g = {0};
      Loop l = {0};
      V2 c[4];
      int e[4] = { 0, 1, 2, 3 };
      double x = f->opt[1] ? 0 : -v[0] / 2, y = f->opt[1] ? 0 : -v[1] / 2;
      if (v[0] <= 0 || v[1] <= 0 || v[2] == 0) snprintf(err, cap_, _("Sizes must be greater than 0"));
      c[0] = v2(x, y), c[1] = v2(x + v[0], y), c[2] = v2(x + v[0], y + v[1]), c[3] = v2(x, y + v[1]);
      l.p = c, l.e = e, l.n = 4;
      g.l = &l, g.n = 1;
      s.r = &g, s.n = 1, s.fr = fr;
      if (!*err) f->tool = extrude(&s, 0, v[2], 0, f->id);
    }
    else if (f->kind == F_CYL || f->kind == F_CONE) {
      double r0 = v[0] / 2, r1 = f->kind == F_CYL ? r0 : v[1] / 2, h = f->kind == F_CYL ? v[1] : v[2];
      if (r0 < 0 || r1 < 0 || r0 + r1 <= 0 || h == 0) snprintf(err, cap_, _("Sizes must be greater than 0"));
      if (h < 0) fr.o = vmad(fr.o, fr.z, h), h = -h;
      q[0] = v2(0, 0), q[1] = v2(r0, 0), q[2] = v2(r1, h), q[3] = v2(0, h);
      sub[0] = SUB_BOTTOM, sub[1] = 0, sub[2] = SUB_TOP;
      if (!*err) f->tool = lathe(q, sub, 4, &fr, arc_steps(fmax(r0, r1)), f->id, 0);
    }
    else {
      double r0 = f->kind == F_TORUS ? v[0] / 2 : 0, r1 = f->kind == F_TORUS ? v[1] / 2 : v[0] / 2;
      int st = MIN(arc_steps(r1), 96) / (f->kind == F_TORUS ? 1 : 2);
      if (r1 <= 0 || (f->kind == F_TORUS && r1 >= r0)) snprintf(err, cap_, r1 <= 0 ? _("Sizes must be greater than 0") : _("The section is larger than the centre"));
      if (f->kind == F_TORUS) st = MIN(st, 64);
      for (i = 0; i <= st; i++) {
        double a = f->kind == F_TORUS ? 360. * i / st : 180. * i / st - 90;
        q[i] = v2(r0 + r1 * sin_deg(a + 90), r1 * sin_deg(a));
        if (f->kind == F_SPHERE && (i == 0 || i == st)) q[i].x = 0;
        sub[i] = 0;
      }
      if (!*err) f->tool = lathe(q, sub, st + 1, &fr, MIN(arc_steps(r0 + r1), 96), f->id, f->kind == F_TORUS ? SF_TORUS : SF_SPHERE);
    }
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 1);
    break;
  }
  case F_HOLE:
    if (v[0] <= 0 || (f->opt[1] && v[1] <= 0)) snprintf(err, cap_, _("Sizes must be greater than 0"));
    for (i = k = 0; i < f->nref && !*err; i++) if (f->slot[i] == 0) {
        const Ref *r = &f->ref[i];
        V3 *p = NULL, nn = v3(0, 0, 1);
        int np = 0, j, flat = 1;
        if (r->kind == R_FEAT) {
          int si = doc_find(d, r->f1);
          const Sketch *s;
          if (si < 0 || si >= fi || !(s = d->f[si].sk)) {
            snprintf(err, cap_, _("The sketch of the positions was not found"));
            break;
          }
          nn = d->f[si].fr.z;
          for (j = 0; j < s->ne; j++) if (!s->e[j].dead && (s->e[j].kind == E_POINT || (s->e[j].kind == E_CIRCLE && !s->e[j].cons))) PUSH(p, np, fr_pt(&d->f[si].fr, spt(s, s->e[j].p[0]).x, spt(s, s->e[j].p[0]).y));
        }
        else {
          int b = ref_body(bf, r), q = b < 0 ? -1 : r->kind == R_FACE ? ref_face(bf->b[b].m, r) : ref_edge(bf->b[b].m, r);
          if (q < 0) {
            snprintf(err, cap_, _("The positions of the holes were not found"));
            break;
          }
          m = bf->b[b].m;
          if (r->kind == R_FACE) {
            nn = m->topo->f[q].n;
            if (m->s[m->topo->f[q].s].kind == SF_PLANE) PUSH(p, np, vmad(r->p, nn, vdot(vsub(m->topo->f[q].c, r->p), nn)));
            else {
              double t;
              int tri;
              nn = vlen(r->n) > 0 ? r->n : nn;
              t = mesh_ray(m, vmad(r->p, nn, 1), vmul(nn, -1), 0, &tri);
              PUSH(p, np, t >= 0 ? vmad(r->p, nn, 1 - t) : r->p);
              flat = 0;
            }
          }
          else if (m->topo->e[q].circle) {
            const Edge *e = &m->topo->e[q];
            const Surf *a = &m->s[e->s1], *c = &m->s[e->s2];
            nn = a->kind == SF_PLANE ? m->topo->f[e->f1].n : c->kind == SF_PLANE ? m->topo->f[e->f2].n : e->ax;
            PUSH(p, np, e->c);
          }
        }
        for (j = 0; j < np; j++) {
          Frame x = frame_of(p[j], nn);
          m = hole_tool(f, p[j], nn, f->opt[1] ? v[1] : through(bf, &x), flat ? 0 : fmax(v[0], v[2]));
          add_tool(f, m);
          mesh_free(m);
          k++;
        }
        free(p);
      }
    if (!k && !*err) snprintf(err, cap_, _("Choose the positions of the holes"));
    f->toolop = OP_CUT;
    if (!*err) apply(f, f->tool, OP_CUT, 1);
    break;
  case F_FILLET:
  case F_CHAMFER: {
    int any = 0, b;
    if (v[0] <= 0 || (f->kind == F_CHAMFER && (v[1] <= 0 || v[1] >= 90))) snprintf(err, cap_, _("Sizes must be greater than 0"));
    for (b = 0; b < f->st.n && !*err; b++) {
      int *e = NULL, ne = 0;
      m = f->st.b[b].m;
      for (i = 0; i < f->nref; i++) if (ref_body(&f->st, &f->ref[i]) == b) {
          int q = f->ref[i].kind == R_FACE ? ref_face(m, &f->ref[i]) : ref_edge(m, &f->ref[i]);
          any = 1;
          if (q < 0) snprintf(err, cap_, _("The selected edges no longer exist"));
          else if (f->ref[i].kind == R_EDGE) PUSH(e, ne, q);
          else for (k = 0; k < m->topo->ne; k++) if (m->topo->e[k].f1 == q || m->topo->e[k].f2 == q) PUSH(e, ne, k);
        }
      if (ne && !*err) {
        Mesh *r = round_edges(m, e, ne, v[0], f->kind == F_CHAMFER ? v[0] * tan(v[1] * DEG) : v[0], f->kind == F_CHAMFER, !f->opt[0], f->id, err, cap_);
        if (r) {
          if (r->open) snprintf(err, cap_, _("This shape gives no closed result. Change the radius"));
          mesh_free(m);
          f->st.b[b].m = r;
        }
      }
      free(e);
    }
    if (!any && !*err) snprintf(err, cap_, _("Choose edges"));
    break;
  }
  case F_SHELL: {
    int b, any = 0;
    if (v[0] <= 0) snprintf(err, cap_, _("The thickness must be greater than 0"));
    for (b = 0; b < f->st.n && !*err; b++) {
      char *open;
      int use = 0;
      m = f->st.b[b].m;
      open = xalloc((size_t)mesh_topo(m)->nf + 1);
      for (i = 0; i < f->nref; i++) if (ref_body(&f->st, &f->ref[i]) == b) {
          use = 1;
          if (f->ref[i].kind == R_FACE) {
            if ((k = ref_face(m, &f->ref[i])) < 0) snprintf(err, cap_, _("The selected faces no longer exist"));
            else open[k] = 1;
          }
        }
      if (use && !*err) {
        Mesh *r = shell(m, open, v[0], f->id, err, cap_);
        any = 1;
        if (r) {
          check(f, r);
          mesh_free(m);
          f->st.b[b].m = r;
        }
      }
      free(open);
    }
    if (!any && !*err) snprintf(err, cap_, _("Choose faces to open, or a body"));
    break;
  }
  case F_COMBINE: {
    const Ref *r = slot_ref(f, 0);
    int b = r ? ref_body(&f->st, r) : -1, any = 0;
    uint32_t id;
    if (b < 0) {
      snprintf(err, cap_, _("Choose the target body"));
      break;
    }
    id = f->st.b[b].id;
    for (i = 0; i < f->nref && !*err; i++) if (f->slot[i] == 1) {
        int t = ref_body(&f->st, &f->ref[i]);
        Mesh *u;
        if (t < 0 || t == st_find(&f->st, id)) continue;
        b = st_find(&f->st, id);
        u = mesh_bool(f->st.b[b].m, f->st.b[t].m, f->opt[0] + OP_JOIN);
        any = 1;
        check(f, u);
        mesh_free(f->st.b[b].m);
        f->st.b[b].m = u;
        if (!f->opt[1]) st_del(&f->st, t);
        if (!u->nt) {
          snprintf(err, cap_, _("Nothing would be left"));
          break;
        }
      }
    if (!any && !*err) snprintf(err, cap_, _("Choose the tool bodies"));
    break;
  }
  case F_MIRROR:
  case F_LPAT:
  case F_CPAT: {
    Mat *x = NULL;
    int nx = 0, a, b, any = 0;
    const Ref *r = slot_ref(f, 1), *r2 = slot_ref(f, 2);
    if (f->kind == F_MIRROR) {
      Mat q = mat_id();
      double t;
      if (!r || !ref_plane(d, fi, r, &fr)) {
        snprintf(err, cap_, _("Choose the mirror plane"));
        break;
      }
      t = vdot(fr.o, fr.z);
      for (a = 0; a < 3; a++) {
        for (b = 0; b < 3; b++) q.m[a][b] -= 2 * vget(fr.z, a) * vget(fr.z, b);
        q.m[a][3] = 2 * t * vget(fr.z, a);
      }
      PUSH(x, nx, q);
    }
    else {
      V3 o2, ax2 = v3(0, 0, 0);
      int c1 = (int)round(v[0]), c2 = f->kind == F_LPAT ? (int)round(v[2]) : 1;
      if (!r || !ref_axis(d, fi, r, &o, &ax)) {
        snprintf(err, cap_, f->kind == F_LPAT ? _("Choose the direction") : _("Choose an axis"));
        break;
      }
      if (c2 > 1 && (!r2 || !ref_axis(d, fi, r2, &o2, &ax2))) snprintf(err, cap_, _("Choose direction 2"));
      if (c1 < 1 || c2 < 1 || (double)c1 * c2 > 1000) snprintf(err, cap_, _("The number can be from 1 to 1000"));
      for (a = 0; a < c1 && !*err; a++) for (b = 0; b < c2; b++) if (a || b) {
            Mat q = mat_id();
            if (f->kind == F_CPAT) q = mat_rot(o, ax, fabs(v[1]) >= 360 - 1e-9 ? v[1] * a / c1 : v[1] * a / MAX(c1 - 1, 1));
            else {
              V3 s = vadd(vmul(ax, v[1] * a), vmul(ax2, v[3] * b));
              q.m[0][3] = s.x, q.m[1][3] = s.y, q.m[2][3] = s.z;
            }
            PUSH(x, nx, q);
          }
    }
    for (i = 0; i < f->nref && !*err; i++) if (f->slot[i] == 0) {
        const Ref *q = &f->ref[i];
        any = 1;
        if (q->kind == R_FEAT) {                             /* the same operation again, elsewhere */
          int si = doc_find(d, q->f1);
          Mesh *all = NULL;
          if (si < 0 || si >= fi || !d->f[si].tool) {
            snprintf(err, cap_, _("%s cannot be repeated"), si >= 0 && si < fi ? d->f[si].name : _("This feature"));
            break;
          }
          for (a = 0; a < nx; a++) {
            Mesh *c = mesh_xform(d->f[si].tool, &x[a], a + 1), *u;
            if (!all) all = c;
            else {
              u = mesh_bool(all, c, OP_JOIN);
              mesh_free(all);
              mesh_free(c);
              all = u;
            }
          }
          if (all) {
            apply(f, all, d->f[si].toolop, -1);
            add_tool(f, all);
            f->toolop = d->f[si].toolop;
          }
          mesh_free(all);
        }
        else {
          b = ref_body(&f->st, q);
          if (b < 0) {
            snprintf(err, cap_, _("The original body was not found"));
            break;
          }
          for (a = 0; a < nx; a++) {
            Mesh *src = bf->b[ref_body(bf, q)].m, *c = mesh_xform(src, &x[a], a + 1);
            if (f->opt[0]) PUSH(f->st.b, f->st.n, (Body) { st_id(&f->st, f->id), c, {{{0}}} });
            else {
              Mesh *u = mesh_bool(f->st.b[b].m, c, OP_JOIN);
              check(f, u);
              mesh_free(f->st.b[b].m);
              mesh_free(c);
              f->st.b[b].m = u;
            }
          }
        }
      }
    if (!any && !*err) snprintf(err, cap_, _("Choose the original body or feature"));
    free(x);
    break;
  }
  case F_MOVE: {
    const Ref *r = slot_ref(f, 1);
    Mat x = mat_id(), q;
    int any = 0;
    if (v[4] <= 0) {
      snprintf(err, cap_, _("The scale must be greater than 0"));
      break;
    }
    if (r && !ref_axis(d, fi, r, &o, &ax)) {
      snprintf(err, cap_, _("The rotation axis was not found"));
      break;
    }
    if (!r) o = v3(0, 0, 0), ax = v3(0, 0, 1);
    q = mat_rot(o, ax, v[3]);
    for (i = 0; i < 3; i++) for (k = 0; k < 4; k++) q.m[i][k] *= v[4];
    for (i = 0; i < 3; i++) q.m[i][3] = vget(o, i) - (q.m[i][0] * o.x + q.m[i][1] * o.y + q.m[i][2] * o.z);
    x.m[0][3] = v[0], x.m[1][3] = v[1], x.m[2][3] = v[2];
    x = mat_mul(&x, &q);
    for (i = 0; i < f->nref; i++) if (f->slot[i] == 0) {
        int b = ref_body(&f->st, &f->ref[i]);
        if (b < 0) continue;
        any = 1;
        m = mesh_xform(f->st.b[b].m, &x, f->opt[0]);
        if (f->opt[0]) PUSH(f->st.b, f->st.n, (Body) { st_id(&f->st, f->id), m, {{{0}}} });
        else {
          Mat was = at_of(&f->st.b[b]);
          mesh_free(f->st.b[b].m);
          f->st.b[b].m = m;
          f->st.b[b].at = mat_mul(&x, &was);
        }
      }
    if (!any) snprintf(err, cap_, _("Choose a body"));
    break;
  }
  case F_SPLIT: {
    const Ref *r = slot_ref(f, 1);
    int any = 0;
    if (!r || !ref_plane(d, fi, r, &fr)) {
      snprintf(err, cap_, _("Choose the plane to split with"));
      break;
    }
    for (i = 0; i < f->nref; i++) if (f->slot[i] == 0) {
        int b = ref_body(&f->st, &f->ref[i]);
        Mesh *half, *p[2];
        Shape s = {0};
        Region g = {0};
        Loop l = {0};
        V2 c[4], mid;
        int e[4] = { 0, 1, 2, 3 };
        double R;
        if (b < 0) continue;
        any = 1;
        m = f->st.b[b].m;
        R = vdist(m->lo, m->hi) * 1.1 + 1;
        mid = fr_uv(&fr, vmix(m->lo, m->hi, .5));
        c[0] = v2(mid.x - R, mid.y - R), c[1] = v2(mid.x + R, mid.y - R), c[2] = v2(mid.x + R, mid.y + R), c[3] = v2(mid.x - R, mid.y + R);
        l.p = c, l.e = e, l.n = 4;
        g.l = &l, g.n = 1;
        s.r = &g, s.n = 1, s.fr = fr;
        half = extrude(&s, 0, fabs(vdot(vsub(vmix(m->lo, m->hi, .5), fr.o), fr.z)) + R, 0, f->id);
        p[0] = f->opt[0] != 2 ? mesh_bool(m, half, OP_AND) : NULL;
        p[1] = f->opt[0] != 1 ? mesh_bool(m, half, OP_CUT) : NULL;
        mesh_free(half);
        for (k = 0; k < 2; k++) if (p[k]) check(f, p[k]);
        if ((p[0] && !p[0]->nt) || (p[1] && !p[1]->nt)) {
          snprintf(err, cap_, _("The plane does not cross the body"));
          mesh_free(p[0]);
          mesh_free(p[1]);
          continue;
        }
        mesh_free(m);
        f->st.b[b].m = p[0] ? p[0] : p[1];
        if (p[0] && p[1]) PUSH(f->st.b, f->st.n, (Body) { st_id(&f->st, f->id), p[1] });
      }
    if (!any && !*err) snprintf(err, cap_, _("Choose a body"));
    break;
  }
  case F_PLANE: {
    const Ref *r = slot_ref(f, 0), *a = slot_ref(f, 1);
    if (!r || !ref_plane(d, fi, r, &fr)) {
      snprintf(err, cap_, _("Choose the reference plane"));
      break;
    }
    fr.o = vmad(fr.o, fr.z, v[0]);
    if (v[1] != 0) {
      Mat x;
      if (a) {
        if (!ref_axis(d, fi, a, &o, &ax)) {
          snprintf(err, cap_, _("The axis to tilt about was not found"));
          break;
        }
      }
      else o = fr.o, ax = fr.x;
      x = mat_rot(o, ax, v[1]);
      fr.o = mat_pt(&x, fr.o);
      fr.x = mat_dir(&x, fr.x), fr.y = mat_dir(&x, fr.y), fr.z = mat_dir(&x, fr.z);
    }
    f->fr = fr;
    break;
  }
  case F_THREAD:
    *f->note = 0;
    for (i = k = 0; i < f->nref && !*err; i++) {
      int b = ref_body(&f->st, &f->ref[i]), q;
      if (b < 0 || (q = ref_face(f->st.b[b].m, &f->ref[i])) < 0) {
        snprintf(err, cap_, _("The cylindrical face was not found"));
        break;
      }
      k++;
      m = thread_tool(f->st.b[b].m, q, f, f->ref[i].p, f->note, sizeof f->note, err, cap_);
      if (!m && !*err) {                                     /* only marked */
        Mat id = mat_id();
        Mesh *u = mesh_xform(f->st.b[b].m, &id, 0);
        Surf *x = &u->s[f->st.b[b].m->topo->f[q].s];
        x->r2 = thr[0], x->t0 = thr[1], x->t1 = thr[2];
        mesh_free(f->st.b[b].m);
        f->st.b[b].m = u;
      }
      if (m) {
        Mesh *u = mesh_bool(f->st.b[b].m, m, OP_CUT);
        check(f, u);
        add_tool(f, m);
        mesh_free(m);
        mesh_free(f->st.b[b].m);
        f->st.b[b].m = u;
      }
    }
    f->toolop = OP_CUT;
    if (!k && !*err) snprintf(err, cap_, _("Choose a cylindrical face"));
    break;
  case F_SHEET: {
    const Ref *r = slot_ref(f, 0);
    int si = r && r->kind == R_FEAT ? doc_find(d, r->f1) : -1, open = 0;
    if (v[0] <= 0 || v[1] <= 0) {
      snprintf(err, cap_, _("Sheet thickness and bend radius must be greater than 0"));
      break;
    }
    if (si >= 0 && si < fi && d->f[si].sk) {
      Region *g;
      k = sk_regions(d->f[si].sk, &g);
      regions_free(g, k);
      open = !k;
    }
    if (open) {                                              /* lines: a strip bent along them */
      int np;
      V3 *p = path_of(d, fi, 0, &np, err, cap_);
      if (!*err && v[2] <= 0) snprintf(err, cap_, _("The width must be greater than 0"));
      if (!*err) {
        V2 *q = xalloc(sizeof *q * (size_t)np);
        Sketch *sk;
        for (i = 0; i < np; i++) q[i] = fr_uv(&d->f[si].fr, p[f->opt[1] ? np - 1 - i : i]);
        sk = bent_strip(q, np, v[0], v[1]);
        f->tool = prism(sk, &d->f[si].fr, -v[2] / 2, v[2] / 2, f->id);
        if (!f->tool || f->tool->open) snprintf(err, cap_, _("The bends do not fit into the lines"));
        sk_free(sk);
        free(q);
      }
      free(p);
    }
    else {
      n = shapes_of(d, fi, 0, 1, &sh, err, cap_);
      for (i = 0; i < n && !*err; i++) {
        m = extrude(&sh[i], 0, f->opt[1] ? -v[0] : v[0], 0, f->id);
        add_tool(f, m);
        mesh_free(m);
      }
    }
    f->toolop = f->opt[0];
    if (!*err) apply(f, f->tool, f->opt[0], 1);
    break;
  }
  case F_FLANGE:
    for (i = k = 0; i < f->nref && !*err; i++) {
      int b = ref_body(bf, &f->ref[i]), e = b < 0 ? -1 : ref_edge(bf->b[b].m, &f->ref[i]);
      if (e < 0) {
        snprintf(err, cap_, _("The selected edges no longer exist"));
        break;
      }
      m = flange(bf->b[b].m, e, f, k++, err, cap_);
      if (m) {
        int w = st_find(&f->st, bf->b[b].id);
        Mesh *u = mesh_bool(f->st.b[w].m, m, OP_JOIN);
        check(f, u);
        mesh_free(f->st.b[w].m);
        f->st.b[w].m = u;
        add_tool(f, m);
        mesh_free(m);
      }
    }
    f->toolop = OP_JOIN;
    if (!k && !*err) snprintf(err, cap_, _("Choose the edges at the rim of the sheet"));
    break;
  case F_UNFOLD: {
    const Ref *r = slot_ref(f, 0);
    int b = r ? ref_body(&f->st, r) : -1, q = b < 0 ? -1 : ref_face(f->st.b[b].m, r);
    if (q < 0) {
      snprintf(err, cap_, _("Choose the flat face that stays"));
      break;
    }
    if (v[0] < 0 || v[0] > 1) {
      snprintf(err, cap_, _("The K factor can be from 0 to 1"));
      break;
    }
    m = unfold(f->st.b[b].m, q, v[0], f, err, cap_);
    if (!m) break;
    if (f->opt[0]) PUSH(f->st.b, f->st.n, (Body) { st_id(&f->st, f->id), m, {{{0}}} });
    else {
      mesh_free(f->st.b[b].m);
      f->st.b[b].m = m;
    }
    break;
  }
  case F_PART:
    run_part(d, fi, err, cap_);
    break;
  case F_JOINT:
    run_joint(d, fi, err, cap_);
    break;
  case F_MESH:
    if (f->mesh && v[0] > 0) {
      Mat x = mat_id();
      x.m[0][0] = x.m[1][1] = x.m[2][2] = v[0];
      m = v[0] == 1 ? mesh_ref(f->mesh) : mesh_xform(f->mesh, &x, 0);
      for (i = 0; i < m->ns; i++) m->s[i].feat = f->id;
      PUSH(f->st.b, f->st.n, (Body) { st_id(&f->st, f->id), m, {{{0}}} });
      if (m->open) snprintf(err, cap_, _("The shape is not closed (open edges: %d). It can only be shown and exported"), m->open);
    }
    break;
  }
  shapes_free(sh, n);
  if (*err && f->kind != F_MESH && f->kind != F_PART) {                           /* a failed step changes nothing */
    st_free(&f->st);
    f->st = st_copy(bf);
  }
}
static void name_refs(Doc *d, int fi) {                      /* a file may just say where: from now on the names count, so that sizes can change */
  Feat *f = &d->f[fi];
  const State *s = before(d, fi);
  int i, j, k;
  for (i = 0; i < f->nref; i++) {
    Ref *r = &f->ref[i];
    if ((r->kind == R_FACE || r->kind == R_EDGE) && !r->f1) {
      for (j = 0; j < s->n && s->b[j].id != r->body; j++) continue;
      if (j < s->n && f->kind == F_JOINT) {                  /* as the part itself has it, wherever it is now */
        Mat at = at_of(&s->b[j]);
        r->p = mat_pt(&at, r->p);
      }
      if (j == s->n || (k = r->kind == R_FACE ? ref_face(s->b[j].m, r) : ref_edge(s->b[j].m, r)) < 0) continue;
      if (r->kind == R_FACE) {
        V3 p = r->p;
        *r = ref_of_face(&s->b[j], k);
        if (f->kind == F_HOLE) r->p = p;
      }
      else *r = ref_of_edge(&s->b[j], k);
    }
    else if (r->kind == R_REGION && !r->s1 && (j = doc_find(d, r->f1)) >= 0 && j < fi && d->f[j].sk) {
      Region *q;
      int n = sk_regions(d->f[j].sk, &q);
      for (k = 0; k < n; k++) if (region_hit(&q[k], v2(r->p.x, r->p.y))) {
          *r = ref_of_region(r->f1, &q[k]);
          break;
        }
      regions_free(q, n);
    }
  }
}
int doc_rebuild(Doc *d) {
  int i, n = 0;
  for (i = 0; i < d->npar; i++) {
    Param *p = &d->par[i];
    if (!doc_eval(d, p->ex, 0, &p->v, p->err, sizeof p->err)) p->v = 0;
  }
  d->marker = CLAMP(d->marker, 0, d->nf);
  for (i = d->dirty; i < d->marker; i++) {
    name_refs(d, i);
    run_feat(d, i);
  }
  d->dirty = MAX(d->marker, MIN(d->dirty, d->nf));
  for (i = 0; i < d->marker; i++) n += *d->f[i].err != 0;
  return n;
}

/* ── the document as text ──────────────────────────────────────────── */
static const char *const ref_word[] = { "none", "face", "edge", "body", "region", "feature", "xy", "xz", "yz", "x", "y", "z", "line" };
static const char *const ent_word[] = { "line", "circle", "arc", "spline", "point", "text" };
static void word_at(const char *l, int i, char *o, size_t cap) {
  size_t n;
  while (i-- && l) if ((l = strchr(l, '|'))) l++;
  n = l ? strcspn(l, "|") : 0;
  snprintf(o, cap, "%.*s", (int)n, l ? l : "");
}
static int word_of(const char *l, const char *w) {
  int i;
  char t[60];
  for (i = 0; l && *l && i < 12; i++) {
    word_at(l, i, t, sizeof t);
    if (!*t) break;
    if (!strcmp(t, w)) return i;
  }
  return isdigit((unsigned char)*w) ? atoi(w) : -1;
}
static void quote(Buf *o, const char *s) {
  buf_str(o, "\"");
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') buf_str(o, "\\");
    if (*s == '\n') buf_str(o, "\\n");
    else buf_add(o, s, 1);
  }
  buf_str(o, "\"");
}
static void con_ref(Buf *o, int r) {
  if (r == NONE) buf_str(o, " -");
  else buf_fmt(o, r < 0 ? " e%d" : " p%d", r < 0 ? ~r : r);
}
void ref_text(Buf *o, const Ref *r) {                        /* as in a file */
  buf_str(o, ref_word[r->kind]);
  if (r->kind == R_FEAT) buf_fmt(o, " %u", r->f1);
  else if (r->kind == R_BODY) buf_fmt(o, " %u", r->body);
  else if (r->kind == R_LINE) buf_fmt(o, " %u %d", r->f1, r->s1);
  else if (r->kind == R_REGION) buf_fmt(o, " %u %.9g %.9g %d", r->f1, r->p.x, r->p.y, r->s1);
  else if (r->kind == R_FACE) buf_fmt(o, " %u %.9g %.9g %.9g %u %d %.6g %.6g %.6g", r->body, r->p.x, r->p.y, r->p.z, r->f1, r->s1, r->n.x, r->n.y, r->n.z);
  else if (r->kind == R_EDGE) buf_fmt(o, " %u %.9g %.9g %.9g %u %d %u %d", r->body, r->p.x, r->p.y, r->p.z, r->f1, r->s1, r->f2, r->s2);
}
static void feat_text(const Doc *d, const Feat *f, Buf *o, int pool) {
  const FeatInfo *I = &feat_info[f->kind];
  int i, k;
  char w[60];
  buf_fmt(o, "%s %u ", I->id, f->id);
  quote(o, f->name);
  buf_str(o, "\n");
  if (f->off) buf_str(o, "  suppressed\n");
  if (f->hide) buf_str(o, "  hidden\n");
  for (i = 0; i < NEX; i++) if (I->ex[i].key) buf_fmt(o, "  %s %s\n", I->ex[i].key, f->ex[i]);
  for (i = 0; i < NOPT; i++) if (I->opt[i].key) {
      word_at(I->opt[i].words, f->opt[i], w, sizeof w);
      buf_fmt(o, "  %s %s\n", I->opt[i].key, w);
    }
  for (i = 0; i < f->nref; i++) {
    buf_fmt(o, "  %s ", I->slot[f->slot[i]].key);
    ref_text(o, &f->ref[i]);
    buf_str(o, "\n");
  }
  if (f->kind == F_SKETCH) {
    const Sketch *s = f->sk;
    for (i = 0; i < s->np; i++) if (s->p[i].dead) buf_str(o, "  p -\n");
      else buf_fmt(o, "  p %.10g %.10g%s\n", s->p[i].x, s->p[i].y, s->p[i].fix ? " fix" : "");
    for (i = 0; i < s->ne; i++) {
      const SEnt *e = &s->e[i];
      if (e->dead) {
        buf_str(o, "  gone\n");
        continue;
      }
      buf_fmt(o, "  %s%s", e->cons ? "construction " : "", ent_word[e->kind]);
      for (k = 0; k < e->n; k++) buf_fmt(o, " %d", e->p[k]);
      if (e->kind == E_CIRCLE || e->kind == E_TEXT) buf_fmt(o, " %.10g", e->r);
      if (e->kind == E_TEXT) {
        buf_str(o, " ");
        quote(o, e->text ? e->text : "");
      }
      buf_str(o, "\n");
    }
    for (i = 0; i < s->nc; i++) if (!s->c[i].dead) {
        const SCon *c = &s->c[i];
        buf_fmt(o, "  constrain %s", con_word[c->kind]);
        con_ref(o, c->a);
        con_ref(o, c->b);
        con_ref(o, c->c);
        if (IS_DIM(c->kind)) {
          buf_str(o, " ");
          quote(o, c->ex);
          buf_fmt(o, " %.6g %.6g", c->tx, c->ty);
        }
        buf_str(o, "\n");
      }
  }
  if (f->kind == F_PART) {
    if (*f->file) {
      buf_str(o, "  file ");
      quote(o, f->file);
      buf_str(o, "\n");
    }
    for (i = 0; i < d->ndata && d->data[i] != f->data; i++) continue;
    if (pool && f->data) buf_fmt(o, "  data %d\n", i);
    else if (f->data) {
      const char *q = f->data;
      while (*q) {
        size_t n = strcspn(q, "\n");
        buf_str(o, "  | ");
        buf_add(o, q, n);
        buf_str(o, "\n");
        q += n + (q[n] == '\n');
      }
    }
  }
  if (f->mesh) {
    const Mesh *m = f->mesh;
    if (pool) {
      for (i = 0; i < d->npool && d->pool[i] != m; i++) continue;
      buf_fmt(o, "  pool %d\n", i);
    }
    else {
      for (i = 0; i < m->ns; i++) buf_fmt(o, "  s %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", m->s[i].kind, m->s[i].o.x, m->s[i].o.y, m->s[i].o.z, m->s[i].ax.x, m->s[i].ax.y, m->s[i].ax.z, m->s[i].r);
      for (i = 0; i < m->nv; i++) buf_fmt(o, "  v %.10g %.10g %.10g\n", m->v[i].x, m->v[i].y, m->v[i].z);
      for (i = 0; i < m->nt; i++) buf_fmt(o, "  t %d %d %d %d\n", m->t[i].v[0], m->t[i].v[1], m->t[i].v[2], m->t[i].s);
    }
  }
  buf_str(o, "end\n");
}
static const char *const dim_word[] = { "horizontal", "vertical", "aligned", "diameter", "radius", "angle", "note" }, *const view_word[] = { "front", "top", "right", "section", "picture" }, *const at_word[] = { "low", "high", "middle", "left", "right", "foot" };
static void draw_text(const Draw *g, Buf *o) {
  static const char *const pw[] = { "auto", "a4", "a3", "a2", "a1" }, *const sw[] = { "none", "front", "right", "top" };
  const struct { const char *w, *v; } t[] = { { "title", g->title }, { "number", g->number }, { "by", g->by }, { "note", g->note } };
  int i, k;
  buf_fmt(o, "drawing\n  paper %s\n", pw[g->paper]);
  if (g->scale > 0) buf_fmt(o, "  scale %.6g\n", g->scale);
  buf_fmt(o, "  section %s %s\n", sw[g->section], g->at);
  buf_fmt(o, "  hidden %s\n  picture %s\n  centre %s\n  parts %s\n", g->no_hidden ? "no" : "yes", g->no_iso ? "no" : "yes", g->no_centre ? "no" : "yes", g->no_parts ? "no" : "yes");
  for (i = 0; i < COUNT(t); i++) if (*t[i].v) {
      buf_fmt(o, "  %s ", t[i].w);
      quote(o, t[i].v);
      buf_str(o, "\n");
    }
  for (i = 0; i < VIEWS; i++) if (g->off[i].x != 0 || g->off[i].y != 0) buf_fmt(o, "  move %s %.6g %.6g\n", view_word[i], g->off[i].x, g->off[i].y);
  buf_fmt(o, "  dimensions %s\n", g->manual ? "own" : "auto");
  for (i = 0; i < g->ndim; i++) {
    const Dim *q = &g->dim[i];
    buf_fmt(o, "  dim %s %s %.6g %.6g ", dim_word[q->kind], view_word[q->view], q->x, q->y);
    quote(o, q->text);
    for (k = 0; k < 2; k++) {
      const Ref *r = k ? &q->b : &q->a;
      if (k && r->kind != R_EDGE && (q->kind == DM_NOTE || q->kind == DM_DIA || q->kind == DM_RAD)) continue;
      buf_str(o, k ? "\n    to " : "\n    from ");
      if (r->kind == R_EDGE) {
        buf_fmt(o, "%s ", at_word[CLAMP(k ? q->cb : q->ca, 0, 5)]);
        ref_text(o, r);
      }
      else buf_fmt(o, "point %.9g %.9g %.9g", r->p.x, r->p.y, r->p.z);
    }
    buf_str(o, "\n");
  }
  buf_str(o, "end\n");
}
void draw_keep(Doc *d, const Sheet *s) {
  int i;
  free(d->draw.dim);
  d->draw.dim = NULL, d->draw.ndim = 0;
  for (i = 0; i < s->ndim; i++) PUSH(d->draw.dim, d->draw.ndim, s->dim[i]);
  d->draw.manual = d->draw.used = 1;
}
static void draw_names(Doc *d) {                             /* edges that a file only gives by their place */
  int i, k, b, e;
  const State *s = doc_state(d);
  for (i = 0; i < d->draw.ndim; i++) for (k = 0; k < 2; k++) {
      Ref *r = k ? &d->draw.dim[i].b : &d->draw.dim[i].a;
      if (r->kind == R_EDGE && !r->f1 && (b = ref_body(s, r)) >= 0 && (e = ref_edge(s->b[b].m, r)) >= 0) *r = ref_of_edge(&s->b[b], e);
    }
}
static char *doc_text_(const Doc *d, int pool) {
  Buf o = {0};
  int i;
  buf_fmt(&o, "bcad 1\nunit %s\ndensity %g\n", d->unit ? "in" : "mm", d->density);
  for (i = 0; i < d->npar; i++) buf_fmt(&o, "param %s %s\n", d->par[i].name, d->par[i].ex);
  for (i = 0; i < d->nlook; i++) {
    buf_fmt(&o, "body %u ", d->look[i].body);
    quote(&o, d->look[i].name);
    buf_fmt(&o, " %06X%s\n", d->look[i].color, d->look[i].hide ? " hidden" : "");
  }
  for (i = 0; i < d->nf; i++) feat_text(d, &d->f[i], &o, pool);
  if (d->marker < d->nf) buf_fmt(&o, "marker %d\n", d->marker);
  if (d->draw.used) draw_text(&d->draw, &o);
  return o.p;
}
char *doc_text(const Doc *d) {
  return doc_text_(d, 0);
}
typedef struct { char w[24][256]; int n; const char *rest[3]; } Words;      /* rest[i]: the line from word i on */
static void split_words(const char *l, Words *w) {
  w->n = 0;
  while (w->n < 24) {
    char *o = w->w[w->n], *e = o + sizeof w->w[0] - 1;
    while (*l == ' ' || *l == '\t') l++;
    if (!*l || (*l == '#' && (!w->n || l[-1] == ' '))) break;
    if (w->n < 3) w->rest[w->n] = l;
    if (*l == '"') {
      for (l++; *l && *l != '"'; l++) {
        char c = *l;
        if (c == '\\' && l[1]) c = *++l == 'n' ? '\n' : *l;
        if (o < e) *o++ = c;
      }
      if (*l) l++;
    }
    else while (*l && *l != ' ' && *l != '\t') {
        if (o < e) *o++ = *l;
        l++;
      }
    *o = 0;
    w->n++;
  }
  {
    int i;
    for (i = w->n; i < 24; i++) w->w[i][0] = 0;
    for (i = w->n; i < 3; i++) w->rest[i] = "";
  }
}
static int con_num(const char *s, const Sketch *k) {
  int i = atoi(s + 1);
  if (*s == 'p' && i >= 0 && i < k->np) return i;
  if (*s == 'e' && i >= 0 && i < k->ne) return ~i;
  return *s == '-' ? NONE : NONE - 1;
}
int sk_con_ok(const Sketch *s, const SCon *c) {          /* do the operands suit the constraint? */
#define P_(x) ((x) >= 0)
#define L_(x) line_ent(s, x)
#define R_(x) round_ent(s, x)
#define PC_(x) (P_(x) || R_(x) || (ISE(x) && s->e[~(x)].kind == E_POINT))
  int a = c->a, b = c->b;
  switch (c->kind) {
  case C_COINC: return P_(a) && P_(b);
  case C_CONC: return PC_(a) && PC_(b);
  case C_HORIZ:
  case C_VERT: return L_(a) || (P_(a) && P_(b));
  case C_PARA:
  case C_PERP:
  case C_COLL:
  case C_ANGLE: return L_(a) && L_(b);
  case C_TANG: return (L_(a) && R_(b)) || (R_(a) && (L_(b) || R_(b)));
  case C_EQUAL: return (L_(a) && L_(b)) || (R_(a) && R_(b));
  case C_MID: return P_(a) && L_(b);
  case C_SYM: return PC_(a) && PC_(b) && L_(c->c);
  case C_FIX: return P_(a);
  case C_ON: return P_(a) && (L_(b) || R_(b));
  case C_DIST:
  case C_HDIST:
  case C_VDIST: return L_(a) || (P_(a) && P_(b));
  case C_LDIST: return (P_(a) || L_(a)) && L_(b);
  case C_RADIUS:
  case C_DIAM: return R_(a);
  }
  return 0;
}
int doc_parse(Doc *d, const char *s, char *err, size_t cap_) {
  Feat *f = NULL;
  TB tb = {0};
  Buf data = {0};
  Words *w = xalloc(sizeof *w);
  int line = 0, i, k, ok = 0, head = 0, marker = -1, sheet = 0;
  char *l = NULL;
  size_t lc = 0;
#define FAIL(...) do { char m_[600]; snprintf(m_, sizeof m_, __VA_ARGS__); snprintf(err, cap_, _("Line %d: %s"), line, m_); goto done; } while (0)
  *err = 0;
  while (*s) {
    size_t n = strcspn(s, "\n");
    if (n + 1 > lc) l = xrealloc(l, lc = n * 2 + 64);
    memcpy(l, s, n);
    while (n && (l[n - 1] == '\r' || l[n - 1] == ' ')) n--;
    l[n] = 0;
    s += strcspn(s, "\n");
    if (*s) s++;
    line++;
    if (f && f->kind == F_PART && l[strspn(l, " \t")] == '|') {         /* the model of a part, line by line */
      const char *q = l + strspn(l, " \t") + 1;
      buf_str(&data, *q == ' ' ? q + 1 : q);
      buf_str(&data, "\n");
      continue;
    }
    split_words(l, w);
    if (!w->n) continue;
    if (!head) {
      if (strcmp(w->w[0], "bcad") || atoi(w->w[1]) < 1) FAIL(_("Not a bCad file"));
      if (atoi(w->w[1]) > 1) FAIL(_("This file was made by a newer bCad"));
      head = 1;
      continue;
    }
    if (sheet) {
      Draw *g = &d->draw;
      const char *c = w->w[0], *v = w->w[1];
      Dim *q = g->ndim ? &g->dim[g->ndim - 1] : NULL;
#define PICK(list, word) for (k = 0; k < COUNT(list) && strcmp(list[k], word); k++) continue; if (k == COUNT(list)) FAIL(_("This word cannot be used in a drawing: %.40s"), word)
      if (!strcmp(c, "end")) sheet = 0;
      else if (!strcmp(c, "paper")) {
        static const char *const l[] = { "auto", "a4", "a3", "a2", "a1" };
        PICK(l, v);
        g->paper = k;
      }
      else if (!strcmp(c, "scale")) g->scale = strcmp(v, "auto") ? fmax(atof(v), 0) : 0;
      else if (!strcmp(c, "section")) {
        static const char *const l[] = { "none", "front", "right", "top" };
        PICK(l, v);
        g->section = k;
        snprintf(g->at, sizeof g->at, "%.60s", w->rest[2]);
      }
      else if (!strcmp(c, "hidden")) g->no_hidden = !strcmp(v, "no");
      else if (!strcmp(c, "picture")) g->no_iso = !strcmp(v, "no");
      else if (!strcmp(c, "centre")) g->no_centre = !strcmp(v, "no");
      else if (!strcmp(c, "parts")) g->no_parts = !strcmp(v, "no");
      else if (!strcmp(c, "title")) snprintf(g->title, sizeof g->title, "%.63s", v);
      else if (!strcmp(c, "number")) snprintf(g->number, sizeof g->number, "%.39s", v);
      else if (!strcmp(c, "by")) snprintf(g->by, sizeof g->by, "%.39s", v);
      else if (!strcmp(c, "note")) snprintf(g->note, sizeof g->note, "%.95s", v);
      else if (!strcmp(c, "dimensions")) g->manual = !strcmp(v, "own");
      else if (!strcmp(c, "move")) {
        PICK(view_word, v);
        g->off[k] = v2(atof(w->w[2]), atof(w->w[3]));
      }
      else if (!strcmp(c, "dim")) {
        Dim n = {0};
        PICK(dim_word, v);
        n.kind = k;
        PICK(view_word, w->w[2]);
        n.view = k, n.x = atof(w->w[3]), n.y = atof(w->w[4]);
        snprintf(n.text, sizeof n.text, "%.95s", w->w[5]);
        PUSH(g->dim, g->ndim, n);
        g->manual = 1;
      }
      else if ((!strcmp(c, "from") || !strcmp(c, "to")) && q) {
        Ref *a = *c == 't' ? &q->b : &q->a, z = {0};
        if (!strcmp(v, "point")) z.p = v3(atof(w->w[2]), atof(w->w[3]), atof(w->w[4]));
        else {
          PICK(at_word, v);
          *(*c == 't' ? &q->cb : &q->ca) = k;
          if (strcmp(w->w[2], "edge")) FAIL(_("A dimension refers to an edge or a point"));
          z.kind = R_EDGE, z.body = (uint32_t)strtoul(w->w[3], NULL, 10), z.p = v3(atof(w->w[4]), atof(w->w[5]), atof(w->w[6]));
          z.f1 = (uint32_t)strtoul(w->w[7], NULL, 10), z.s1 = atoi(w->w[8]), z.f2 = (uint32_t)strtoul(w->w[9], NULL, 10), z.s2 = atoi(w->w[10]);
        }
        *a = z;
      }
      else FAIL(_("drawing has no %.40s"), c);
      continue;
    }
    if (!f) {
      if (!strcmp(w->w[0], "drawing")) sheet = d->draw.used = 1;
      else if (!strcmp(w->w[0], "unit")) d->unit = !strcmp(w->w[1], "in");
      else if (!strcmp(w->w[0], "density")) d->density = atof(w->w[1]);
      else if (!strcmp(w->w[0], "marker")) marker = atoi(w->w[1]);
      else if (!strcmp(w->w[0], "param")) {
        const char *ex = w->rest[2];
        if (*ex == '=') for (ex++; *ex == ' '; ex++) continue;
        if (!doc_set_param(d, w->w[1], ex)) FAIL(_("This parameter name cannot be used: %.40s"), w->w[1]);
      }
      else if (!strcmp(w->w[0], "body")) {
        Look *q = doc_look(d, (uint32_t)strtoul(w->w[1], NULL, 10));
        snprintf(q->name, sizeof q->name, "%.63s", w->w[2]);
        if (*w->w[3]) q->color = (uint32_t)strtoul(w->w[3], NULL, 16);
        q->hide = !strcmp(w->w[4], "hidden");
      }
      else {
        for (k = 0; k < F_KINDS && strcmp(feat_info[k].id, w->w[0]); k++) continue;
        if (k == F_KINDS) FAIL(_("Unknown word: %.40s"), w->w[0]);
        d->marker = d->nf;
        f = doc_add(d, k);
        if (w->n > 1) {
          uint32_t id = (uint32_t)strtoul(w->w[1], NULL, 10);
          if (!id || id >= 1 << 20) FAIL(_("Numbers go from 1 to 1048575"));
          for (i = 0; i < d->nf - 1; i++) if (d->f[i].id == id) FAIL(_("The number %u is used twice"), id);
          f->id = id;
          d->next = MAX(d->next == f->id + 1 ? d->next : d->next - 1, id + 1);
        }
        if (w->n > 2) snprintf(f->name, sizeof f->name, "%.63s", w->w[2]);
      }
      continue;
    }
    {
      const FeatInfo *I = &feat_info[f->kind];
      const char *c = w->w[0];
      Sketch *q = f->sk;
      int hit = 0;
      if (!strcmp(c, "end")) {
        if (data.n) f->data = data_keep(d, data.p);
        memset(&data, 0, sizeof data);
        if (tb.nv || tb.nt) {
          for (i = 0; i < tb.nt; i++) for (k = 0; k < 3; k++) if (tb.t[i].v[k] < 0 || tb.t[i].v[k] >= tb.nv) FAIL(_("The number of a vertex is out of range"));
          if (!tb.ns) tb_s(&tb, surf(SF_FREE, f->id, 0, v3(0, 0, 0), v3(0, 0, 1), 0));
          for (i = 0; i < tb.nt; i++) if (tb.t[i].s < 0 || tb.t[i].s >= tb.ns) FAIL(_("The number of a face is out of range"));
          mesh_free(f->mesh);
          f->mesh = tb_mesh(&tb, 0);
        }
        if (q) for (i = 0; i < q->nc; i++) if (!sk_con_ok(q, &q->c[i])) FAIL(_("The items of constraint %s do not match"), con_word[q->c[i].kind]);
        f = NULL;
        continue;
      }
      if (!strcmp(c, "suppressed")) f->off = hit = 1;
      if (!strcmp(c, "hidden")) f->hide = hit = 1;
      for (i = 0; i < NEX && !hit; i++) if (I->ex[i].key && !strcmp(c, I->ex[i].key)) {
          const char *ex = w->rest[1];
          if (*ex == '=') for (ex++; *ex == ' '; ex++) continue;
          snprintf(f->ex[i], sizeof f->ex[i], "%.63s", ex);
          hit = 1;
        }
      for (i = 0; i < NOPT && !hit; i++) if (I->opt[i].key && !strcmp(c, I->opt[i].key)) {
          char t[60];
          k = word_of(I->opt[i].words, w->w[1]);
          word_at(I->opt[i].words, k, t, sizeof t);
          if (k < 0 || !*t) FAIL(_("%s must be one of %s"), c, I->opt[i].words);
          f->opt[i] = k;
          hit = 1;
        }
      for (i = 0; i < 3 && !hit; i++) if (I->slot[i].key && !strcmp(c, I->slot[i].key)) {
          Ref r = {0};
          for (k = 1; k < COUNT(ref_word) && strcmp(ref_word[k], w->w[1]); k++) continue;
          if (k == COUNT(ref_word) || !(I->slot[i].kinds & 1 << k)) FAIL(_("%s cannot use this reference: %.40s"), c, w->w[1]);
          r.kind = k;
#define NUM(j) atof(w->w[j])
#define ID(j) ((uint32_t)strtoul(w->w[j], NULL, 10))
          if (k == R_BODY) r.body = ID(2);
          else if (k == R_FEAT) r.f1 = ID(2);
          else if (k == R_LINE) r.f1 = ID(2), r.s1 = atoi(w->w[3]);
          else if (k == R_REGION) r.f1 = ID(2), r.p = v3(NUM(3), NUM(4), 0), r.s1 = atoi(w->w[5]);
          else if (k == R_FACE || k == R_EDGE) {
            r.body = ID(2), r.p = v3(NUM(3), NUM(4), NUM(5)), r.f1 = ID(6), r.s1 = atoi(w->w[7]);
            if (k == R_FACE) r.n = v3(NUM(8), NUM(9), NUM(10));
            else r.f2 = ID(8), r.s2 = atoi(w->w[9]);
          }
          feat_ref(f, i, r);
          hit = 1;
        }
      if (!hit && q) {
        int j = 0, cons = 0;
        hit = 1;
        if (!strcmp(c, "p")) {
          k = sk_pt(q, NUM(1), NUM(2));
          q->p[k].dead = w->w[1][0] == '-' && !w->w[1][1];
          q->p[k].fix = !strcmp(w->w[3], "fix");
        }
        else if (!strcmp(c, "gone")) {
          sk_ent(q, E_POINT, 0, NULL, 0);
          q->e[q->ne - 1].dead = 1;
        }
        else if (!strcmp(c, "constrain")) {
          for (k = 0; k < C_KINDS && strcmp(con_word[k], w->w[1]); k++) continue;
          if (k == C_KINDS) FAIL(_("Unknown constraint: %.40s"), w->w[1]);
          i = w->n;
          {
            int r[3] = { NONE, NONE, NONE }, a;
            for (a = 0, j = 2; a < 3 && j < w->n && (w->w[j][0] == '-' || ((w->w[j][0] == 'p' || w->w[j][0] == 'e') && isdigit((unsigned char)w->w[j][1]))) && w->rest[0]; a++, j++) if ((r[a] = con_num(w->w[j], q)) == NONE - 1) FAIL(_("%s does not exist yet"), w->w[j]);
            sk_con(q, k, r[0], r[1], r[2], j < w->n ? w->w[j] : NULL);
            if (IS_DIM(k) && j >= w->n) FAIL(_("The dimension has no value"));
            q->c[q->nc - 1].tx = NUM(MIN(j + 1, 23));
            q->c[q->nc - 1].ty = NUM(MIN(j + 2, 23));
          }
        }
        else {
          int pt[SPL_MAX], n2 = 0, need;
          static const int want[] = { 2, 1, 3, 0, 1, 1 };
          if (!strcmp(c, "construction")) cons = 1, c = w->w[1];
          for (k = 0; k < COUNT(ent_word) && strcmp(ent_word[k], c); k++) continue;
          if (k == COUNT(ent_word)) FAIL(_("Unknown word in a sketch: %.40s"), c);
          need = want[k] ? want[k] : MIN(w->n - 1 - cons, SPL_MAX);
          for (j = 1 + cons; n2 < need && j < w->n; j++) {
            pt[n2] = atoi(w->w[j]);
            if (pt[n2] < 0 || pt[n2] >= q->np) FAIL(_("Point %d does not exist yet"), pt[n2]);
            n2++;
          }
          if (n2 < need || need < 1) FAIL(_("%s has too few points"), c);
          i = sk_ent(q, k, n2, pt, k == E_CIRCLE || k == E_TEXT ? NUM(j) : 0);
          q->e[i].cons = cons;
          if ((k == E_CIRCLE || k == E_TEXT) && q->e[i].r <= 0) FAIL(_("%s has no size"), c);
          if (k == E_TEXT) q->e[i].text = sdup(w->w[j + 1]);
        }
      }
      if (!hit && f->kind == F_PART && !strcmp(c, "file")) snprintf(f->file, sizeof f->file, "%.250s", w->w[1]), hit = 1;
      if (!hit && f->kind == F_PART && !strcmp(c, "data")) {
        k = atoi(w->w[1]);
        if (k >= 0 && k < d->ndata) f->data = d->data[k];
        hit = 1;
      }
      if (!hit && f->kind == F_MESH) {
        hit = 1;
        if (!strcmp(c, "pool")) {
          k = atoi(w->w[1]);
          if (k >= 0 && k < d->npool) f->mesh = mesh_ref(d->pool[k]);
        }
        else if (!strcmp(c, "s")) {
          Surf x = surf(CLAMP(atoi(w->w[1]), 0, SF_FREE), f->id, tb.ns, v3(NUM(2), NUM(3), NUM(4)), v3(NUM(5), NUM(6), NUM(7)), NUM(8));
          tb_s(&tb, x);
        }
        else if (!strcmp(c, "v")) tb_v(&tb, v3(NUM(1), NUM(2), NUM(3)));
        else if (!strcmp(c, "t")) tb_t(&tb, atoi(w->w[1]), atoi(w->w[2]), atoi(w->w[3]), atoi(w->w[4]));
        else hit = 0;
      }
      if (!hit) FAIL(_("%s has no %.40s"), I->id, c);
    }
  }
  if (!head) FAIL(_("The file is empty"));
  if (f || sheet) FAIL(_("end is missing"));
  ok = 1;
done:
  free(data.p);
  free(tb.v);
  free(tb.t);
  free(tb.s);
  free(l);
  free(w);
  d->marker = marker >= 0 && marker <= d->nf ? marker : d->nf;
  d->dirty = 0;
  return ok;
}
int export_drawing;
static Doc *doc_load(const char *path, char *err, size_t cap_) {       /* read, not built yet; parts named by a file are taken in */
  static int deep;
  size_t n;
  char *s = (char *)file_read(path, &n);
  Doc *d;
  int i;
  if (!s) {
    snprintf(err, cap_, _("Cannot open %s"), path);
    return NULL;
  }
  d = doc_new();
  if (ext_is(path, "bcad") || !strncmp(s, "bcad ", 5)) {
    if (!doc_parse(d, s, err, cap_)) {
      doc_free(d);
      d = NULL;
    }
    for (i = 0; d && i < d->nf; i++) if (d->f[i].kind == F_PART && !d->f[i].data && *d->f[i].file && deep < 8) {
        char p[1400], e[200];
        const char *f = d->f[i].file;
        size_t k = strlen(path);
        Doc *t;
        while (k && path[k - 1] != '/' && path[k - 1] != '\\') k--;
        snprintf(p, sizeof p, "%.*s%s", *f == '/' || *f == '\\' || (*f && f[1] == ':') ? 0 : (int)k, path, f);
        deep++;
        if ((t = doc_load(p, e, sizeof e))) d->f[i].data = data_keep(d, doc_text(t));
        deep--;
        doc_free(t);
      }
  }
  else if (!doc_import(d, path, -1, err, cap_)) {
    doc_free(d);
    d = NULL;
  }
  free(s);
  return d;
}
Doc *doc_open(const char *path, char *err, size_t cap_) {
  Doc *d = doc_load(path, err, cap_);
  if (d) {
    size_t n;
    char *s = (char *)file_read(path, &n);
    if (ext_is(path, "bcad") || (s && !strncmp(s, "bcad ", 5))) snprintf(d->path, sizeof d->path, "%s", path);
    free(s);
    doc_rebuild(d);
    draw_names(d);
    doc_commit(d);
    if (*d->path) d->saved = d->iundo;
  }
  return d;
}
static int look_hidden(const Doc *d, uint32_t body) {
  int i;
  for (i = 0; i < d->nlook; i++) if (d->look[i].body == body) return d->look[i].hide;
  return 0;
}
int doc_part(Doc *d, int fi, const char *path, char *err, size_t cap_) {
  Doc *t = doc_load(path, err, cap_);
  const char *data, *b = path, *q;
  Feat *f;
  int i, k, fresh = fi < 0;
  if (!t) return -1;
  data = data_keep(d, doc_text(t));
  doc_free(t);
  for (q = path; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
  if (fresh) {
    f = doc_add(d, F_PART);
    fi = (int)(f - d->f);
    snprintf(f->name, sizeof f->name, "%.*s", (int)MIN(strcspn(b, "."), 50), b);
  }
  f = &d->f[fi];
  f->data = data;
  snprintf(f->file, sizeof f->file, "%.250s", path);
  doc_touch(d, fi);
  doc_rebuild(d);
  if (fresh && fi) {                                         /* beside what is there */
    double hi = -1e300, lo = 1e300;
    const State *a = &d->f[fi - 1].st, *z = &d->f[fi].st;
    for (i = 0; i < z->n; i++) {
      for (k = 0; k < a->n && a->b[k].id != z->b[i].id; k++) continue;
      if (k < a->n && !look_hidden(d, z->b[i].id)) hi = fmax(hi, z->b[i].m->hi.x);
      else if (k == a->n) lo = fmin(lo, z->b[i].m->lo.x);
    }
    if (hi > -1e299 && lo < 1e299) {
      snprintf(d->f[fi].ex[1], sizeof d->f[fi].ex[1], "%.6g", d->unit ? ceil((hi - lo) / 25.4 * 4 + 1) / 4 : ceil(hi - lo + 5));
      doc_touch(d, fi);
      doc_rebuild(d);
    }
  }
  return fi;
}
int doc_clash(Doc *d, Clash **out) {
  const State *s = doc_state(d);
  int i, j, n = 0;
  *out = NULL;
  for (i = 0; i < s->n; i++) for (j = i + 1; j < s->n; j++) {
      Mesh *a = s->b[i].m, *b = s->b[j].m, *m;
      Mass q;
      if (look_hidden(d, s->b[i].id) || look_hidden(d, s->b[j].id) || a->open || b->open) continue;
      if (a->hi.x < b->lo.x + 1e-4 || b->hi.x < a->lo.x + 1e-4 || a->hi.y < b->lo.y + 1e-4 || b->hi.y < a->lo.y + 1e-4 || a->hi.z < b->lo.z + 1e-4 || b->hi.z < a->lo.z + 1e-4) continue;
      m = mesh_bool(a, b, OP_AND);
      q = mesh_mass(m);
      if (m->nt && q.vol > .01 && q.vol > q.area * .003) PUSH(*out, n, (Clash) { s->b[i].id, s->b[j].id, q.vol, q.c });     /* touching is no clash */
      mesh_free(m);
    }
  return n;
}
int doc_parts(Doc *d, PartRow **out) {
  const State *s = doc_state(d);
  int i, k, n = 0;
  *out = NULL;
  for (i = 0; i < s->n; i++) if (!look_hidden(d, s->b[i].id)) {
      Mass m = mesh_mass(s->b[i].m);
      PartRow r = { "", 1, s->b[i].id, m };
      for (k = 0; k < n; k++) if (fabs((*out)[k].m.vol - m.vol) <= 1e-6 * fabs(m.vol) && fabs((*out)[k].m.area - m.area) <= 1e-6 * m.area) break;
      if (k < n) (*out)[k].n++;
      else {
        snprintf(r.name, sizeof r.name, "%s", doc_look(d, r.body)->name);
        PUSH(*out, n, r);
      }
    }
  return n;
}
int doc_save(Doc *d, const char *path, char *err, size_t cap_) {
  char *s = doc_text(d);
  int ok = file_write(path, s, strlen(s));
  free(s);
  if (!ok) snprintf(err, cap_, _("Cannot write %s"), path);
  else {
    snprintf(d->path, sizeof d->path, "%s", path);
    d->saved = d->iundo;
  }
  return ok;
}

/* undo: the text of every step; the solids of the features that stay the same are kept */
void doc_commit(Doc *d) {
  char *s;
  int i, k;
  for (i = 0; i < d->nf; i++) if (d->f[i].mesh) {
      for (k = 0; k < d->npool && d->pool[k] != d->f[i].mesh; k++) continue;
      if (k == d->npool) PUSH(d->pool, d->npool, mesh_ref(d->f[i].mesh));
    }
  s = doc_text_(d, 1);
  if (d->iundo >= 0 && !strcmp(d->undo[d->iundo], s)) {
    free(s);
    return;
  }
  for (i = d->iundo + 1; i < d->nundo; i++) free(d->undo[i]);
  d->nundo = d->iundo + 1;
  if (d->saved > d->iundo) d->saved = -1;
  if (d->nundo == 300) {
    free(d->undo[0]);
    memmove(d->undo, d->undo + 1, sizeof *d->undo * 299);
    d->nundo--;
    d->saved--;
  }
  d->undo = xrealloc(d->undo, sizeof *d->undo * (size_t)(d->nundo + 1));
  d->undo[d->nundo++] = s;
  d->iundo = d->nundo - 1;
}
int doc_undo(Doc *d, int dir) {                              /* -1 back, 1 forward, 0 to the last step as it was */
  Doc t = {0}, was;
  char err[200];
  int i;
  char *pa, *pb;
  if (d->iundo + dir < 0 || d->iundo + dir >= d->nundo) return 0;
  d->iundo += dir;
  t.pool = d->pool;
  t.npool = d->npool;
  t.data = d->data;
  t.ndata = d->ndata;
  t.next = 1;
  t.density = 7.85;
  if (!doc_parse(&t, d->undo[d->iundo], err, sizeof err)) return 0;
  was = *d;
  t.undo = d->undo, t.nundo = d->nundo, t.iundo = d->iundo, t.saved = d->saved;
  memcpy(t.path, d->path, sizeof t.path);
  t.next = MAX(t.next, was.next);
  pa = NULL;
  {
    Buf a = {0}, b = {0};
    buf_fmt(&a, "%d", was.unit), buf_fmt(&b, "%d", t.unit);
    for (i = 0; i < was.npar; i++) buf_fmt(&a, "%s=%s\n", was.par[i].name, was.par[i].ex);
    for (i = 0; i < t.npar; i++) buf_fmt(&b, "%s=%s\n", t.par[i].name, t.par[i].ex);
    pa = a.p, pb = b.p;
  }
  for (i = 0; !strcmp(pa, pb) && i < MIN(was.nf, t.nf) && i < was.dirty; i++) {
    Buf a = {0}, b = {0};
    int same;
    feat_text(&was, &was.f[i], &a, 1);
    feat_text(&t, &t.f[i], &b, 1);
    same = !strcmp(a.p, b.p);
    free(a.p);
    free(b.p);
    if (!same) break;
    t.f[i].st = was.f[i].st, t.f[i].tool = was.f[i].tool, t.f[i].toolop = was.f[i].toolop, t.f[i].fr = was.f[i].fr;
    memcpy(t.f[i].v, was.f[i].v, sizeof t.f[i].v);
    memcpy(t.f[i].err, was.f[i].err, sizeof t.f[i].err);
    memcpy(t.f[i].note, was.f[i].note, sizeof t.f[i].note);
    if (t.f[i].sk || was.f[i].sk) {                          /* with the result of the solver */
      Sketch *q = t.f[i].sk;
      t.f[i].sk = was.f[i].sk;
      was.f[i].sk = q;
    }
    memset(&was.f[i].st, 0, sizeof was.f[i].st);
    was.f[i].tool = NULL;
  }
  t.dirty = i;
  free(pa);
  free(pb);
  doc_clear(&was);
  *d = t;
  return 1;
}
int doc_changed(const Doc *d) {
  return d->saved != d->iundo;
}

/* ── export ────────────────────────────────────────────────────────── */
static int wanted(const Doc *d, const Body *b, uint32_t body) {
  int i;
  if (body) return b->id == body;
  for (i = 0; i < d->nlook; i++) if (d->look[i].body == b->id) return !d->look[i].hide;
  return 1;
}
static void xml_esc(Buf *o, const char *s) {
  for (; *s; s++) if (*s == '<') buf_str(o, "&lt;");
    else if (*s == '&') buf_str(o, "&amp;");
    else if (*s == '"') buf_str(o, "&quot;");
    else if ((unsigned char)*s >= 32) buf_add(o, s, 1);
}
static const char *look_name(Doc *d, uint32_t id) {
  return doc_look(d, id)->name;
}
static void doc_scene(Doc *d, uint32_t body, cats_scene *o) {              /* what is shown, as triangles: a mesh and a material for each body */
  const State *s = doc_state(d);
  int i, j, k;
  cats_scene_init(o);
  o->up = CATS_UP_Z, o->unit = .001;
  for (i = 0; i < s->n; i++) if (wanted(d, &s->b[i], body) && s->b[i].m->nt) {
      Mesh *m = s->b[i].m;
      const char *name = look_name(d, s->b[i].id);
      uint32_t c = doc_look(d, s->b[i].id)->color;
      int32_t q = cats_scene_mesh(o, name), t = cats_scene_material(o, name);
      if (q < 0 || t < 0) return;
      mesh_topo(m);
      for (k = 0; k < 3; k++) o->material[t].color[k] = cats_to_linear((c >> (16 - 8 * k) & 255) / 255.f);
      o->material[t].metallic = .1f, o->material[t].roughness = .6f;
      cats_scene_node(o, name, -1, q);
      for (j = 0; j < m->nv; j++) cats_mesh_vertex(o, q, m->v[j].x, m->v[j].y, m->v[j].z);
      cats_mesh_attr(o, q, CATS_NORMAL);
      for (j = 0; j < m->nt; j++) {
        uint32_t v[3] = { (uint32_t)m->t[j].v[0], (uint32_t)m->t[j].v[1], (uint32_t)m->t[j].v[2] };
        const float *n = m->topo->nrm + j * 9;
        V3 z = vnorm(tri_cross(m, j));
        int round = 0;
        int64_t at;
        for (k = 0; k < 3; k++) round |= z.x * n[k * 3] + z.y * n[k * 3 + 1] + z.z * n[k * 3 + 2] < .99999;
        if ((at = cats_mesh_face(o, q, 3, v, t, round)) >= 0) memcpy(o->mesh[q].normal + at * 3, n, 9 * sizeof *n);
      }
    }
}

/* STEP: true surfaces wherever a face and all its edges allow it, flat facets for the rest */
#define STEP_TOL .012                                        /* mm; arcs are drawn with 5 um */
enum { SE_LINE, SE_CIRCLE, SE_SPLINE, SE_NONE };
typedef struct { int a, b, kind; const Edge *t; } SEdge;
typedef struct { int *e, n, kind, flip, tip; V3 o, ax; double r, r2; } SFace;  /* e: edge + 1, negative when run backwards; tip: vertex + 1 of a cone */
static V3 round_dir(const SFace *f, V3 p, double *off) {     /* outward direction at p, distance from the surface */
  V3 q = vsub(p, f->o), w = vmad(q, f->ax, -vdot(q, f->ax));
  double h = vdot(q, f->ax), rho = vlen(w), c, l;
  switch (f->kind) {
  case SF_PLANE: *off = h; return f->ax;
  case SF_CYL: *off = rho - f->r; return vnorm(w);
  case SF_CONE: c = cos(f->r2); *off = (rho - f->r - h * tan(f->r2)) * c; return vmad(vmul(vnorm(w), c), f->ax, -sin(f->r2));
  case SF_SPHERE: *off = vlen(q) - f->r; return vnorm(q);
  }
  w = vsub(q, vmul(vnorm(w), f->r));
  l = vlen(w);
  *off = l - f->r2;
  return vnorm(w);
}
static int step_fit(const Mesh *m, SFace *f, const int *tri, int nt) {  /* the measures of a round face from its corners */
  double M[3][4] = {{0}}, hmin = 1e30, off, side = 0;
  int i, j, k, q;
  f->ax = f->kind == SF_SPHERE ? v3(0, 0, 1) : vnorm(f->ax);
  f->r = f->r2 = 0;
  for (i = 0; i < nt * 3; i++) {
    V3 p = m->v[m->t[tri[i / 3]].v[i % 3]], d = vsub(p, f->o);
    double h = vdot(d, f->ax), rho = vlen(vmad(d, f->ax, -h)), row[4];
    hmin = fmin(hmin, h);
    if (f->kind == SF_CYL) f->r = fmax(f->r, rho);
    if (f->kind == SF_SPHERE) f->r = fmax(f->r, vlen(d));
    row[0] = 1, row[1] = h, row[2] = f->kind == SF_TORUS ? rho : 0, row[3] = f->kind == SF_TORUS ? h * h + rho * rho : rho;
    for (j = 0; j < 3; j++) for (k = 0; k < 4; k++) M[j][k] += row[j] * row[k];
  }
  if (f->kind == SF_CONE || f->kind == SF_TORUS) {           /* a straight or a round profile through all corners */
    int n = f->kind == SF_CONE ? 2 : 3;
    double x[3];
    for (i = 0; i < n; i++) {
      for (j = q = i; j < n; j++) if (fabs(M[j][i]) > fabs(M[q][i])) q = j;
      if (fabs(M[q][i]) < 1e-9) return 0;
      for (k = 0; k < 4; k++) off = M[i][k], M[i][k] = M[q][k], M[q][k] = off;
      for (j = 0; j < n; j++) if (j != i) for (off = M[j][i] / M[i][i], k = i; k < 4; k++) M[j][k] -= off * M[i][k];
    }
    for (i = 0; i < n; i++) x[i] = M[i][3] / M[i][i];
    if (n == 2) {
      if (fabs(x[1]) < 1e-6) return 0;
      if (x[1] < 0) {                                        /* it widens along its axis */
        for (hmin = 1e30, i = 0; i < nt * 3; i++) hmin = fmin(hmin, -vdot(vsub(m->v[m->t[tri[i / 3]].v[i % 3]], f->o), f->ax));
        f->ax = vmul(f->ax, -1), x[1] = -x[1];
      }
      f->r = fmax(0, x[0] + x[1] * hmin);
      f->r2 = atan(x[1]);
      f->o = vmad(f->o, f->ax, hmin);
    }
    else {
      f->o = vmad(f->o, f->ax, x[1] / 2);
      f->r = x[2] / 2;
      f->r2 = sqrt(fmax(0, x[0] + f->r * f->r + x[1] * x[1] / 4));
      if (f->r <= f->r2 * 1.0001) return 0;
    }
  }
  if (f->r + f->r2 < 1e-6) return 0;
  for (i = 0; i < nt; i++) {
    const int *v = m->t[tri[i]].v;
    for (k = 0; k < 3; k++) {
      round_dir(f, m->v[v[k]], &off);
      if (fabs(off) > STEP_TOL / 2) return 0;
      if (f->kind == SF_CONE && f->r < 1e-4 && vdist(m->v[v[k]], f->o) < 1e-3) f->tip = v[k] + 1;
    }
    side += vdot(round_dir(f, vmul(vadd(vadd(m->v[v[0]], m->v[v[1]]), m->v[v[2]]), 1 / 3.), &off), tri_cross(m, tri[i]));
  }
  f->flip = side < 0;                                        /* which side is the metal on? */
  return 1;
}
static V3 step_tan(const Mesh *m, const Edge *e, int i) {    /* direction of the curve through the corners of an edge */
  int n = e->n, l = i ? i - 1 : e->closed ? n - 2 : -1, r = i < n - 1 ? i + 1 : e->closed ? 1 : -1;
  V3 p = m->v[e->v[i]], a, b;
  double u, w;
  if (l < 0) return vsub(vmul(vsub(m->v[e->v[1]], p), 2 / vdist(m->v[e->v[1]], p)), step_tan(m, e, 1));
  if (r < 0) return vsub(vmul(vsub(p, m->v[e->v[l]]), 2 / vdist(m->v[e->v[l]], p)), step_tan(m, e, l));
  a = vsub(p, m->v[e->v[l]]), b = vsub(m->v[e->v[r]], p);
  u = vlen(a), w = vlen(b);
  return vmul(vadd(vmul(a, w / u), vmul(b, u / w)), 1 / (u + w));
}
static double step_off(const Mesh *m, const SEdge *e, const SFace *f) {  /* how far an edge leaves a surface */
  double worst = 0, off;
  int i, k;
  for (i = 0; i + 1 < e->t->n; i++) for (k = 0; k < 2; k++) {
      V3 a = m->v[e->t->v[i]], b = m->v[e->t->v[i + 1]], p = k ? vmix(a, b, .5) : a;
      if (k && e->kind == SE_CIRCLE) p = vmad(e->t->c, vnorm(vsub(p, e->t->c)), e->t->r);
      if (k && e->kind == SE_SPLINE) p = vmad(p, vsub(step_tan(m, e->t, i), step_tan(m, e->t, i + 1)), vdist(a, b) / 8);
      round_dir(f, p, &off);
      worst = fmax(worst, fabs(off));
    }
  return worst;
}
static void step_faces(Mesh *m, SEdge **E, int *ne, SFace **F, int *nf, double *tol) {
  const Topo *t = mesh_topo(m);
  HMap h = edge_map(m), id = hm_new(m->nt * 3 + 1);
  int i, j, k, ng = 0, again = 1, *ord, *at, *place;
  SFace *q = xalloc(sizeof *q * (size_t)(t->nf + 1));
  SEdge *c = xalloc(sizeof *c * (size_t)(t->ne + 1));
  char *ok = xalloc((size_t)t->nf + 1);
  ord = xalloc(sizeof(int) * (size_t)(m->nt + 1));
  at = xalloc(sizeof(int) * (size_t)(t->nf + 2));
  for (i = 0; i < m->nt; i++) at[t->face[i] + 1]++, ng = MAX(ng, m->t[i].g + 1);
  for (i = 0; i < t->nf; i++) at[i + 1] += at[i];
  for (i = m->nt; i--;) ord[--at[t->face[i] + 1]] = i;       /* now at[f + 1] is where face f starts */
  for (i = 0; i < t->nf; i++) {
    const Surf *s = &m->s[t->f[i].s];
    int a = at[i + 1], b = i + 2 <= t->nf ? at[i + 2] : m->nt;
    q[i].kind = s->kind;
    q[i].o = s->kind == SF_PLANE ? t->f[i].c : s->o;
    q[i].ax = s->kind == SF_PLANE ? t->f[i].n : s->ax;
    ok[i] = !m->open && (s->kind == SF_PLANE || (s->kind != SF_FREE && step_fit(m, &q[i], ord + a, b - a)));
  }
  for (i = 0; i < t->ne; i++) {
    const Edge *e = &t->e[i];
    V3 a = m->v[e->v[0]], d = vnorm(vsub(m->v[e->v[e->n - 1]], a));
    c[i] = (SEdge) { e->v[0], e->v[e->n - 1], e->circle ? SE_CIRCLE : e->closed ? SE_SPLINE : SE_LINE, e };
    if (m->open || e->f1 < 0 || e->f2 < 0) {
      c[i].kind = SE_NONE;
      continue;
    }
    if (c[i].kind == SE_LINE) for (k = 1; k < e->n - 1; k++) if (vlen(vcross(vsub(m->v[e->v[k]], a), d)) > 1e-6) c[i].kind = SE_SPLINE;
    for (k = 0; k < 2; k++) if (ok[j = k ? e->f2 : e->f1] && c[i].kind != SE_NONE && step_off(m, &c[i], &q[j]) > STEP_TOL) c[i].kind = SE_NONE;
  }
  while (again) for (again = i = 0; i < t->ne; i++) {        /* a round face needs every edge, and an edge both its faces */
      int f[2] = { t->e[i].f1, t->e[i].f2 };
      if (f[0] < 0 || f[1] < 0) continue;
      if (!ok[f[0]] || !ok[f[1]]) c[i].kind = SE_NONE;
      if (c[i].kind == SE_NONE) for (k = 0; k < 2; k++) if (ok[f[k]] && q[f[k]].kind != SF_PLANE) ok[f[k]] = 0, again = 1;
    }
  place = xalloc(sizeof(int) * (size_t)(t->nf + ng + 1));
  for (i = 0; i < t->ne; i++) if (c[i].kind != SE_NONE) {
      PUSH(*E, *ne, c[i]);
      for (k = 0; k < 2; k++) {
        SFace *f = &q[k ? t->e[i].f2 : t->e[i].f1];
        PUSH(f->e, f->n, k ? -*ne : *ne);
        if (f->kind != SF_PLANE || c[i].kind != SE_LINE) *tol = fmax(*tol, step_off(m, &c[i], f));
      }
    }
  for (i = 0; i < t->nf; i++) if (ok[i] && !q[i].n && q[i].kind != SF_SPHERE && q[i].kind != SF_TORUS) ok[i] = 0;
  for (i = 0; i < t->nf; i++) if (ok[i]) {
      for (k = 0; k < q[i].n && q[i].tip; k++) if ((*E)[abs(q[i].e[k]) - 1].a == q[i].tip - 1 || (*E)[abs(q[i].e[k]) - 1].b == q[i].tip - 1) q[i].tip = 0;
      PUSH(*F, *nf, q[i]);
      place[i] = *nf;
    }
  for (i = 0; i < m->nt; i++) {
    int fc = t->face[i], *pl = ok[fc] ? &place[fc] : &place[t->nf + m->t[i].g];
    if (ok[fc] && q[fc].kind != SF_PLANE) continue;
    if (!*pl) {
      PUSH(*F, *nf, (SFace) {0});
      *pl = *nf;
      (*F)[*nf - 1].o = m->v[m->t[i].v[0]];
    }
    if (!ok[fc]) (*F)[*pl - 1].ax = vadd((*F)[*pl - 1].ax, tri_cross(m, i));
    for (k = 0; k < 3; k++) {
      int a = m->t[i].v[k], b = m->t[i].v[(k + 1) % 3], o = hm_get(&h, ekey(b, a)), e;
      SFace *f = &(*F)[*pl - 1];
      if (o >= 0 && (ok[fc] ? t->face[o / 3] == fc : m->t[o / 3].g == m->t[i].g)) continue;
      if (ok[fc] && o >= 0 && ok[t->face[o / 3]]) continue;  /* written as a whole edge */
      e = hm_get(&id, ekey(MIN(a, b), MAX(a, b)));
      if (e < 0) {
        PUSH(*E, *ne, (SEdge) { MIN(a, b), MAX(a, b), SE_LINE, NULL });
        hm_put(&id, ekey(MIN(a, b), MAX(a, b)), e = *ne - 1);
      }
      PUSH(f->e, f->n, a < b ? e + 1 : -e - 1);
    }
  }
  for (i = 0; i < t->nf; i++) if (!ok[i]) free(q[i].e);
  free(h.h), free(id.h), free(q), free(c), free(ok), free(ord), free(at), free(place);
}
static const char *st_num(double v) {                        /* a real number always has its point */
  static char ring[8][40];
  static int at;
  char t[32], *o = ring[at = (at + 1) % 8];
  int k;
  snprintf(t, sizeof t, "%.12G", fabs(v) < 1e-14 ? 0 : v);
  k = (int)strcspn(t, "E");
  if (strchr(t, '.')) strcpy(o, t);
  else sprintf(o, "%.*s.%s", k, t, t + k);
  return o;
}
static const char *st_dec(double v, int d) {                 /* the same with so many places at most, and no zeros at the end */
  static char ring[8][48];
  static int at;
  char *o = ring[at = (at + 1) % 8];
  int l;
  if (d > 12 || !(fabs(v) < 1e9)) return st_num(v);
  l = snprintf(o, sizeof ring[0], "%.*f", MAX(d, 1), v);
  while (o[l - 1] == '0') o[--l] = 0;
  return strcmp(o, "-0.") ? o : "0.";
}
static int st_places(double size, double part) {             /* how many places keep errors below that part of the size */
  return size > 0 ? CLAMP((int)ceil(-log10(size * part)), 1, 13) : 13;
}
static int st_dir(Buf *o, int *n, V3 p, double len) {        /* a direction that is good for so long a way: 1e-8 mm off at its end */
  int d = MAX(st_places(1 / fmax(len, 1e-9), 1e-8), 6);
  buf_fmt(o, "#%d=DIRECTION('',(%s,%s,%s));\n", ++*n, st_dec(p.x, d), st_dec(p.y, d), st_dec(p.z, d));
  return *n;
}
static int st_pt(Buf *o, int *n, const char *w, V3 p) {
  buf_fmt(o, "#%d=%s('',(%s,%s,%s));\n", ++*n, w, st_num(p.x), st_num(p.y), st_num(p.z));
  return *n;
}
static int st_axis(Buf *o, int *n, V3 p, V3 z, V3 x) {
  int a = st_pt(o, n, "CARTESIAN_POINT", p), b = st_pt(o, n, "DIRECTION", z), c = st_pt(o, n, "DIRECTION", x);
  buf_fmt(o, "#%d=AXIS2_PLACEMENT_3D('',#%d,#%d,#%d);\n", ++*n, a, b, c);
  return *n;
}
static void st_str(Buf *o, const char *s) {                  /* letters beyond ASCII as \X2\ */
  int c, in = 0;
  while (*s) {
    c = u8_get(&s);
    if (c > 126 || c < 32) {
      if (!in) buf_str(o, "\\X2\\");
      buf_fmt(o, "%04X", c > 0xFFFF ? 0xFFFD : c);
      in = 1;
      continue;
    }
    if (in) buf_str(o, "\\X0\\");
    in = 0;
    buf_fmt(o, c == '\'' || c == '\\' ? "%c%c" : "%c", c, c);
  }
  if (in) buf_str(o, "\\X0\\");
}
int step_fine = 50000;                                       /* a mesh of more flat pieces than this goes into STEP as triangles, not as faces with edges */
static int step_facets(const Mesh *m) {                      /* the pieces of a mesh, if that is all it is: round faces are worth keeping */
  int i, n = 0;
  for (i = 0; i < m->nt; i++) {
    int k = m->s[m->t[i].s].kind;
    if (k != SF_PLANE && k != SF_FREE) return 0;
    n = MAX(n, m->t[i].g + 1);
  }
  return n;
}
static int step_tris(const Mesh *m, Buf *o, int *n) {        /* AP242: a table of points and the numbers of the corners */
  V3 e = vsub(m->hi, m->lo);
  int i, k, d = st_places(fmax(e.x, fmax(e.y, e.z)), 1e-7);
  buf_fmt(o, "#%d=COORDINATES_LIST('',%d,(", ++*n, m->nv);
  for (i = 0; i < m->nv; i++) buf_fmt(o, "%s(%s,%s,%s)", !i ? "" : i % 8 ? "," : ",\n", st_dec(m->v[i].x, d), st_dec(m->v[i].y, d), st_dec(m->v[i].z, d));
  buf_fmt(o, "));\n#%d=TRIANGULATED_FACE('',#%d,%d,(),$,(),(", *n + 1, *n, m->nv);
  ++*n;
  for (i = 0; i < m->nt; i++) {
    buf_str(o, !i ? "(" : i % 8 ? ",(" : ",\n(");
    for (k = 0; k < 3; k++) buf_fmt(o, k ? ",%d" : "%d", m->t[i].v[k] + 1);
    buf_str(o, ")");
  }
  buf_str(o, "));\n");
  return *n;
}
static int out_step(Doc *d, uint32_t body, Buf *o) {         /* how many bodies went as triangles */
  const State *s = doc_state(d);
  int n = 20, i, j, k, *solids = NULL, ns = 0, *sty = NULL, nst = 0, *tess = NULL, nt = 0, fine = 0;
  double tol = 1e-5;
  char date[32];
  time_t now = time(NULL);
  strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", gmtime(&now));
  for (i = 0; i < s->n; i++) fine |= wanted(d, &s->b[i], body) && step_facets(s->b[i].m) > step_fine;
  buf_fmt(o, "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('bCad model'),'2;1');\nFILE_NAME('model.step','%s',(''),(''),'bCad','bCad','');\nFILE_SCHEMA(('%s'));\nENDSEC;\nDATA;\n", date, fine ? "AP242_MANAGED_MODEL_BASED_3D_ENGINEERING_MIM_LF { 1 0 10303 442 1 1 4 }" : "AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }");
  buf_str(o, fine ? "#1=APPLICATION_CONTEXT('managed model based 3d engineering');\n#2=APPLICATION_PROTOCOL_DEFINITION('international standard','ap242_managed_model_based_3d_engineering',2014,#1);\n" : "#1=APPLICATION_CONTEXT('automotive design');\n#2=APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#1);\n");
  buf_str(o, "#3=PRODUCT_CONTEXT('',#1,'mechanical');\n#4=PRODUCT('part','part','',(#3));\n#5=PRODUCT_DEFINITION_FORMATION('','',#4);\n#6=PRODUCT_DEFINITION_CONTEXT('part definition',#1,'design');\n#7=PRODUCT_DEFINITION('design','',#5,#6);\n#8=PRODUCT_DEFINITION_SHAPE('','',#7);\n#9=PRODUCT_RELATED_PRODUCT_CATEGORY('part',$,(#4));\n"
          "#10=(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.));\n#11=(NAMED_UNIT(*) PLANE_ANGLE_UNIT() SI_UNIT($,.RADIAN.));\n#12=(NAMED_UNIT(*) SI_UNIT($,.STERADIAN.) SOLID_ANGLE_UNIT());\n#14=(GEOMETRIC_REPRESENTATION_CONTEXT(3) GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#13)) GLOBAL_UNIT_ASSIGNED_CONTEXT((#10,#11,#12)) REPRESENTATION_CONTEXT('',''));\n");
  k = st_axis(o, &n, v3(0, 0, 0), v3(0, 0, 1), v3(1, 0, 0));
  PUSH(solids, ns, k);
  for (i = 0; i < s->n; i++) if (wanted(d, &s->b[i], body) && s->b[i].m->nt) {
      Mesh *m = s->b[i].m;
      SEdge *E = NULL;
      SFace *F = NULL;
      int ne = 0, nf = 0, *vp, *ep, *fp;
      double size = vlen(vsub(m->hi, m->lo));
      if (step_facets(m) > step_fine) {
        k = step_tris(m, o, &n);
        buf_fmt(o, "#%d=%s('", ++n, m->open ? "TESSELLATED_SHELL" : "TESSELLATED_SOLID");
        st_str(o, doc_look(d, s->b[i].id)->name);
        buf_fmt(o, "',(#%d),$);\n", k);
        PUSH(tess, nt, n);
        goto style;
      }
      vp = xalloc(sizeof(int) * (size_t)(m->nv + 1));
      step_faces(m, &E, &ne, &F, &nf, &tol);
      ep = xalloc(sizeof(int) * (size_t)(ne + 1));
      fp = xalloc(sizeof(int) * (size_t)(nf + 1));
      for (j = 0; j < ne; j++) {
        int v[2], c;
        v[0] = E[j].a, v[1] = E[j].b;
        for (k = 0; k < 2; k++) if (!vp[v[k]]) {
            c = st_pt(o, &n, "CARTESIAN_POINT", m->v[v[k]]);
            buf_fmt(o, "#%d=VERTEX_POINT('',#%d);\n", ++n, c);
            vp[v[k]] = n;
          }
        if (E[j].kind == SE_CIRCLE) {
          c = st_axis(o, &n, E[j].t->c, E[j].t->ax, vnorm(vsub(m->v[v[0]], E[j].t->c)));
          buf_fmt(o, "#%d=CIRCLE('',#%d,%s);\n", ++n, c, st_num(E[j].t->r));
        }
        else if (E[j].kind == SE_SPLINE) {                   /* cubic pieces that share their directions */
          const Edge *e = E[j].t;
          int first = n + 1, l = 2 * e->n;
          double u = 0;
          for (k = 0; k < e->n; k++) {
            V3 p = m->v[e->v[k]], g = step_tan(m, e, k);
            st_pt(o, &n, "CARTESIAN_POINT", k ? vmad(p, g, -vdist(p, m->v[e->v[k - 1]]) / 3) : p);
            st_pt(o, &n, "CARTESIAN_POINT", k < e->n - 1 ? vmad(p, g, vdist(p, m->v[e->v[k + 1]]) / 3) : p);
          }
          buf_fmt(o, "#%d=B_SPLINE_CURVE_WITH_KNOTS('',3,(", ++n);
          for (k = 0; k < l; k++) buf_fmt(o, "%s#%d", k ? "," : "", first + k);
          buf_fmt(o, "),.UNSPECIFIED.,%s,.F.,(", e->closed ? ".T." : ".F.");
          for (k = 0; k < e->n; k++) buf_str(o, !k ? "4" : k < e->n - 1 ? ",2" : ",4");
          buf_str(o, "),(");
          for (k = 0; k < e->n; k++) buf_fmt(o, "%s%s", k ? "," : "", st_num(k ? u += vdist(m->v[e->v[k]], m->v[e->v[k - 1]]) : 0));
          buf_str(o, "),.UNSPECIFIED.);\n");
        }
        else {
          V3 e = vsub(m->v[v[1]], m->v[v[0]]);
          int a = vp[v[0]] - 1, b = st_dir(o, &n, vnorm(e), vlen(e));
          buf_fmt(o, "#%d=VECTOR('',#%d,1.);\n", ++n, b);
          buf_fmt(o, "#%d=LINE('',#%d,#%d);\n", n + 1, a, n);
          n++;
        }
        c = n;
        buf_fmt(o, "#%d=EDGE_CURVE('',#%d,#%d,#%d,.T.);\n", ++n, vp[v[0]], vp[v[1]], c);
        ep[j] = n;
      }
      for (j = 0; j < nf; j++) {
        SFace *f = &F[j];
        char *used = xalloc((size_t)f->n + 1);
        int bounds[1024], nb = 0, big = 0, q;
        double bigw = -1;
        for (k = 0; k < f->n && nb < COUNT(bounds); k++) if (!used[k]) {
            int c = k, *or_ = NULL, no = 0, at, st;
            V3 w = v3(0, 0, 0), p0;
            st = f->e[k] > 0 ? E[f->e[k] - 1].a : E[-f->e[k] - 1].b;
            p0 = m->v[st];
            for (;;) {
              const SEdge *e = &E[abs(f->e[c]) - 1];
              int fw = f->e[c] > 0;
              used[c] = 1;
              buf_fmt(o, "#%d=ORIENTED_EDGE('',*,*,#%d,%s);\n", ++n, ep[abs(f->e[c]) - 1], fw ? ".T." : ".F.");
              PUSH(or_, no, n);
              if (!e->t) w = vadd(w, vcross(vsub(m->v[e->a], p0), vsub(m->v[e->b], p0)));
              else for (q = 0; q + 1 < e->t->n; q++) w = vmad(w, vcross(vsub(m->v[e->t->v[q]], p0), vsub(m->v[e->t->v[q + 1]], p0)), fw ? 1 : -1);
              at = fw ? e->b : e->a;
              if (at == st) break;
              for (q = 0; q < f->n; q++) if (!used[q] && (f->e[q] > 0 ? E[f->e[q] - 1].a : E[-f->e[q] - 1].b) == at) break;
              if (q == f->n) break;
              c = q;
            }
            buf_fmt(o, "#%d=EDGE_LOOP('',(", ++n);
            for (q = 0; q < no; q++) buf_fmt(o, "%s#%d", q ? "," : "", or_[q]);
            buf_str(o, "));\n");
            free(or_);
            if (vlen(w) > bigw) bigw = vlen(w), big = nb;
            bounds[nb++] = n;
          }
        if (nb < COUNT(bounds) && (f->tip || (f->kind >= SF_SPHERE && !f->n))) {  /* the tip of a cone, a whole ball */
          k = st_pt(o, &n, "CARTESIAN_POINT", f->tip ? m->v[f->tip - 1] : f->kind == SF_SPHERE ? vmad(f->o, f->ax, f->r) : vmad(f->o, frame_of(f->o, f->ax).x, f->r + f->r2));
          buf_fmt(o, "#%d=VERTEX_POINT('',#%d);\n", ++n, k);
          buf_fmt(o, "#%d=VERTEX_LOOP('',#%d);\n", n + 1, n);
          bounds[nb++] = ++n;
        }
        for (k = 0; k < nb; k++) {
          buf_fmt(o, "#%d=%s('',#%d,.T.);\n", ++n, k == big ? "FACE_OUTER_BOUND" : "FACE_BOUND", bounds[k]);
          bounds[k] = n;
        }
        {
          Frame fr = frame_of(f->o, f->ax);
          int a, at = !f->n ? -1 : f->e[0] > 0 ? E[f->e[0] - 1].a : E[-f->e[0] - 1].b;
          if (f->kind == SF_PLANE && at >= 0 && fabs(vdot(fr.z, vsub(m->v[at], fr.o))) < 1e-9 * size) {      /* a corner is place enough */
            int z = st_dir(o, &n, fr.z, size);
            buf_fmt(o, "#%d=AXIS2_PLACEMENT_3D('',#%d,#%d,$);\n", ++n, vp[at] - 1, z);
            a = n;
          }
          else a = st_axis(o, &n, fr.o, fr.z, fr.x);
          if (f->kind == SF_CYL) buf_fmt(o, "#%d=CYLINDRICAL_SURFACE('',#%d,%s);\n", ++n, a, st_num(f->r));
          else if (f->kind == SF_CONE) buf_fmt(o, "#%d=CONICAL_SURFACE('',#%d,%s,%s);\n", ++n, a, st_num(f->r), st_num(f->r2));
          else if (f->kind == SF_SPHERE) buf_fmt(o, "#%d=SPHERICAL_SURFACE('',#%d,%s);\n", ++n, a, st_num(f->r));
          else if (f->kind == SF_TORUS) buf_fmt(o, "#%d=TOROIDAL_SURFACE('',#%d,%s,%s);\n", ++n, a, st_num(f->r), st_num(f->r2));
          else buf_fmt(o, "#%d=PLANE('',#%d);\n", ++n, a);
        }
        q = n;
        buf_fmt(o, "#%d=ADVANCED_FACE('',(", ++n);
        for (k = 0; k < nb; k++) buf_fmt(o, "%s#%d", k ? "," : "", bounds[k]);
        buf_fmt(o, "),#%d,%s);\n", q, f->flip ? ".F." : ".T.");
        fp[j] = nb ? n : 0;
        free(used);
        free(f->e);
      }
      buf_fmt(o, "#%d=%s('',(", ++n, m->open ? "OPEN_SHELL" : "CLOSED_SHELL");
      for (j = k = 0; j < nf; j++) if (fp[j]) buf_fmt(o, "%s#%d", k++ ? "," : "", fp[j]);
      buf_str(o, "));\n");
      if (m->open) buf_fmt(o, "#%d=SHELL_BASED_SURFACE_MODEL('',(#%d));\n", n + 1, n);
      else {
        buf_fmt(o, "#%d=MANIFOLD_SOLID_BREP('", n + 1);
        st_str(o, doc_look(d, s->b[i].id)->name);
        buf_fmt(o, "',#%d);\n", n);
      }
      ++n;
      PUSH(solids, ns, n);
      free(vp), free(ep), free(fp);
style:
      {
        uint32_t c = doc_look(d, s->b[i].id)->color;
        buf_fmt(o, "#%d=COLOUR_RGB('',%s,%s,%s);\n", n + 1, st_num((c >> 16 & 255) / 255.), st_num((c >> 8 & 255) / 255.), st_num((c & 255) / 255.));
        buf_fmt(o, "#%d=FILL_AREA_STYLE_COLOUR('',#%d);\n#%d=FILL_AREA_STYLE('',(#%d));\n#%d=SURFACE_STYLE_FILL_AREA(#%d);\n#%d=SURFACE_SIDE_STYLE('',(#%d));\n#%d=SURFACE_STYLE_USAGE(.BOTH.,#%d);\n#%d=PRESENTATION_STYLE_ASSIGNMENT((#%d));\n#%d=STYLED_ITEM('',(#%d),#%d);\n", n + 2, n + 1, n + 3, n + 2, n + 4, n + 3, n + 5, n + 4, n + 6, n + 5, n + 7, n + 6, n + 8, n + 7, n);
        n += 8;
        PUSH(sty, nst, n);
      }
      free(E);
      free(F);
    }
  buf_fmt(o, "#13=UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(%s),#10,'distance_accuracy_value','');\n", st_num(tol * 1.05));
  for (k = 0; k < 2; k++) if (k ? nt : ns > 1 || !nt) {
      buf_fmt(o, "#%d=%s('',(", ++n, k ? "TESSELLATED_SHAPE_REPRESENTATION" : "ADVANCED_BREP_SHAPE_REPRESENTATION");
      for (i = 0; i < (k ? nt : ns); i++) buf_fmt(o, "%s#%d", i ? "," : "", k ? tess[i] : solids[i]);
      buf_fmt(o, "),#14);\n#%d=SHAPE_DEFINITION_REPRESENTATION(#8,#%d);\n", n + 1, n);
      n++;
    }
  buf_fmt(o, "#%d=MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION('',(", n + 1);
  for (i = 0; i < nst; i++) buf_fmt(o, "%s#%d", i ? "," : "", sty[i]);
  buf_str(o, "),#14);\nENDSEC;\nEND-ISO-10303-21;\n");
  free(solids), free(sty), free(tess);
  return nt;
}

static int out_dxf(Doc *d, uint32_t id, Buf *o) {            /* the curves of a sketch */
  const Sketch *s = NULL;
  int i, k;
  for (i = d->marker - 1; i >= 0 && !s; i--) if (d->f[i].sk && (!id || d->f[i].id == id)) s = d->f[i].sk;
  if (!s) return 0;
  buf_str(o, "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1009\n9\n$INSUNITS\n70\n4\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n");
  for (i = 0; i < s->ne; i++) {
    const SEnt *e = &s->e[i];
    const char *lay = e->cons ? "CONSTRUCTION" : "0";
    V2 a, b, c, *p;
    int n;
    if (e->dead) continue;
    a = spt(s, e->p[0]);
    if (e->kind == E_LINE) b = spt(s, e->p[1]), buf_fmt(o, "0\nLINE\n8\n%s\n10\n%.9g\n20\n%.9g\n11\n%.9g\n21\n%.9g\n", lay, a.x, a.y, b.x, b.y);
    else if (e->kind == E_CIRCLE) buf_fmt(o, "0\nCIRCLE\n8\n%s\n10\n%.9g\n20\n%.9g\n40\n%.9g\n", lay, a.x, a.y, e->r);
    else if (e->kind == E_ARC) b = spt(s, e->p[1]), c = spt(s, e->p[2]), buf_fmt(o, "0\nARC\n8\n%s\n10\n%.9g\n20\n%.9g\n40\n%.9g\n50\n%.9g\n51\n%.9g\n", lay, a.x, a.y, arc_r(s, e), atan2(b.y - a.y, b.x - a.x) / DEG, atan2(c.y - a.y, c.x - a.x) / DEG);
    else if (e->kind == E_POINT) buf_fmt(o, "0\nPOINT\n8\n%s\n10\n%.9g\n20\n%.9g\n", lay, a.x, a.y);
    else if (e->kind == E_SPLINE) {
      n = sk_curve(s, i, &p, 0);
      buf_fmt(o, "0\nPOLYLINE\n8\n%s\n66\n1\n70\n0\n", lay);
      for (k = 0; k < n; k++) buf_fmt(o, "0\nVERTEX\n8\n%s\n10\n%.9g\n20\n%.9g\n", lay, p[k].x, p[k].y);
      buf_str(o, "0\nSEQEND\n");
      free(p);
    }
    else {
      Pts *l;
      n = text_loops(e->text ? e->text : "", a, e->r, &l);
      while (n--) {
        buf_fmt(o, "0\nPOLYLINE\n8\n%s\n66\n1\n70\n1\n", lay);
        for (k = 0; k < l[n].n; k++) buf_fmt(o, "0\nVERTEX\n8\n%s\n10\n%.9g\n20\n%.9g\n", lay, l[n].p[k].x, l[n].p[k].y);
        buf_str(o, "0\nSEQEND\n");
        free(l[n].p);
      }
      free(l);
    }
  }
  buf_str(o, "0\nENDSEC\n0\nEOF\n");
  return 1;
}

/* ── drawings: views, sections, dimensions that follow the model ───── */
static double tx_w(const char *s, double size) {             /* Helvetica; Japanese letters are square */
  static const short w[] = { 278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584 };
  double x = 0;
  int c;
  while ((c = u8_get(&s))) x += c < 32 ? 0 : c < 127 ? w[c - 32] : c == 0xB0 ? 400 : c == 0xD7 ? 584 : c == 0xD8 ? 778 : c < 256 ? 556 : 1000;
  return x * size / 1000;
}
static void sl(Sheet *s, double x0, double y0, double x1, double y1, double w, int dash) {
  PUSH(s->l, s->nl, (DLine) { x0, y0, x1, y1, w, dash, s->cur });
}
static void st(Sheet *s, double x, double y, double size, int mid, double turn_, const char *f, ...) {
  DText t = { x, y, size, turn_, mid, s->cur, "" };
  va_list a;
  va_start(a, f);
  vsnprintf(t.s, sizeof t.s, f, a);
  va_end(a);
  PUSH(s->t, s->nt, t);
}
static void view_line(Sheet *s, Mesh **ms, int nm, V3 a, V3 b, V3 push, const Frame *f, double cx, double cy, double k, int hid, double sz) {
  int n = MAX((int)ceil(vdist(a, b) * k / .6), 1), i, from = 0, was = -1, j;
  if (n > 400) n = 400;
  for (i = 0; i <= n; i++) {
    int see = -1;
    if (i < n) {
      V3 p = vadd(vmix(a, b, (i + .5) / n), vmul(push, sz * 2e-4));
      for (see = 1, j = 0; j < nm && see; j++) if (mesh_ray(ms[j], p, f->z, sz * 1e-4, NULL) >= 0) see = 0;
    }
    if (see != was) {
      if (was == 1 || (was == 0 && hid)) {
        V2 p = fr_uv(f, vmix(a, b, (double)from / n)), q = fr_uv(f, vmix(a, b, (double)i / n));
        if (hypot(q.x - p.x, q.y - p.y) * k > .02) sl(s, cx + p.x * k, cy + p.y * k, cx + q.x * k, cy + q.y * k, was ? .35 : .18, !was);
      }
      was = see;
      from = i;
    }
  }
}
static void view(Sheet *s, Mesh **ms, int nm, const DView *w, int hid, double sz) {
  int i, j, q;
  const Frame *f = &w->f;
  for (i = 0; i < nm; i++) {
    Mesh *m = ms[i];
    const Topo *t = mesh_topo(m);
    HMap h = edge_map(m);
    for (j = 0; j < t->ne; j++) if (!t->e[j].smooth) {
        for (q = 0; q + 1 < t->e[j].n; q++) {
          int a = t->e[j].v[q], b = t->e[j].v[q + 1], x = hm_get(&h, ekey(a, b)) / 3, y = hm_get(&h, ekey(b, a)) / 3;
          view_line(s, ms, nm, m->v[a], m->v[b], vadd(vnorm(tri_cross(m, x)), vnorm(tri_cross(m, y))), f, w->cx, w->cy, w->k, hid, sz);
        }
      }
    for (j = 0; j < m->nt; j++) for (q = 0; q < 3; q++) {    /* outlines of round faces */
        int a = m->t[j].v[q], b = m->t[j].v[(q + 1) % 3], o = hm_get(&h, ekey(b, a));
        V3 n0, n1;
        if (o < 0 || m->t[o / 3].g == m->t[j].g) continue;
        n0 = tri_cross(m, j), n1 = tri_cross(m, o / 3);
        if (t->face[o / 3] != t->face[j] && vdot(vnorm(n0), vnorm(n1)) < .9) continue;
        if (vdot(n0, f->z) > 1e-9 && vdot(n1, f->z) <= 1e-9) view_line(s, ms, nm, m->v[a], m->v[b], vadd(vnorm(vadd(vnorm(n0), vnorm(n1))), f->z), f, w->cx, w->cy, w->k, hid, sz);
      }
    free(h.h);
  }
}
static void hatch(Sheet *s, const Mesh *m, const Frame *cut, const DView *w, int turn_) {     /* the faces that the cut has made */
  V2 (*t)[3] = NULL, d = v2(M_SQRT1_2, turn_ ? -M_SQRT1_2 : M_SQRT1_2), nn = v2(-d.y, d.x);
  int n = 0, i, k;
  double lo = 1e300, hi = -1e300, y;
  for (i = 0; i < m->nt; i++) {
    V2 p[3];
    if (fabs(vdot(vsub(m->v[m->t[i].v[0]], cut->o), cut->z)) + fabs(vdot(vsub(m->v[m->t[i].v[1]], cut->o), cut->z)) + fabs(vdot(vsub(m->v[m->t[i].v[2]], cut->o), cut->z)) > 1e-5) continue;
    t = xrealloc(t, sizeof *t * (size_t)(n + 1));
    for (k = 0; k < 3; k++) {
      p[k] = fr_uv(&w->f, m->v[m->t[i].v[k]]);
      t[n][k] = v2(w->cx + p[k].x * w->k, w->cy + p[k].y * w->k);
      y = t[n][k].x * nn.x + t[n][k].y * nn.y;
      lo = fmin(lo, y), hi = fmax(hi, y);
    }
    n++;
  }
  for (y = ceil(lo / 2.2) * 2.2; y < hi; y += 2.2) {
    double *q = NULL, from = 0, to = -1e300;
    int nq = 0, j;
    for (i = 0; i < n; i++) {
      double a = 1e300, b = -1e300;
      for (k = 0; k < 3; k++) {
        V2 p = t[i][k], r = t[i][(k + 1) % 3];
        double u = p.x * nn.x + p.y * nn.y - y, v = r.x * nn.x + r.y * nn.y - y, x;
        if ((u > 0) == (v > 0)) continue;
        x = (p.x * d.x + p.y * d.y) + ((r.x - p.x) * d.x + (r.y - p.y) * d.y) * u / (u - v);
        a = fmin(a, x), b = fmax(b, x);
      }
      if (b > a) {
        PUSH(q, nq, a);
        PUSH(q, nq, b);
      }
    }
    for (i = 2; i < nq; i += 2) for (j = i; j && q[j] < q[j - 2]; j -= 2) {
        double x = q[j], z = q[j + 1];
        q[j] = q[j - 2], q[j + 1] = q[j - 1], q[j - 2] = x, q[j - 1] = z;
      }
    for (i = 0; i <= nq; i += 2) {
      if (i < nq && q[i] <= to + 1e-3) {
        to = fmax(to, q[i + 1]);
        continue;
      }
      if (to > from + .05) sl(s, d.x * from + nn.x * y, d.y * from + nn.y * y, d.x * to + nn.x * y, d.y * to + nn.y * y, .13, 0);
      if (i < nq) from = q[i], to = q[i + 1];
    }
    free(q);
  }
  free(t);
}
static void num_text(char *t, size_t cap_, double val, int unit) {
  snprintf(t, cap_, "%.*f", unit ? 3 : 2, unit ? val / 25.4 : val);
  while (strchr(t, '.') && (t[strlen(t) - 1] == '0' || t[strlen(t) - 1] == '.')) {
    int dot = t[strlen(t) - 1] == '.';
    t[strlen(t) - 1] = 0;
    if (dot) break;
  }
  if (!strcmp(t, "-0")) strcpy(t, "0");
}
/* places on an edge */
static int flat_on(const Edge *e, const Frame *f) {          /* a circle seen from its side */
  return e->circle && fabs(vdot(e->ax, f->z)) < 1e-6;
}
static int lower(V3 a, V3 b) {
  return fabs(a.x - b.x) > 1e-6 ? a.x < b.x : fabs(a.y - b.y) > 1e-6 ? a.y < b.y : a.z < b.z;
}
static int edge_at(const Mesh *m, const Edge *e, int code, const Frame *f, V3 other, V3 *p) {
  V3 a = m->v[e->v[0]], b = m->v[e->v[e->n - 1]];
  int up = lower(a, b);
  *p = e->circle ? e->c : e->mid;
  if (e->circle && e->closed && code != AT_MID && code != AT_FOOT && fabs(vdot(e->ax, f->z)) > 1 - 1e-9) {       /* seen as a circle: its four sides */
    *p = vmad(e->c, code < AT_MID ? f->y : f->x, code == AT_LOW || code == AT_LEFT ? -e->r : e->r);
    return 1;
  }
  switch (code) {
  case AT_LOW:
  case AT_HIGH:
    if (e->closed) return e->circle;
    *p = (code == AT_LOW) == up ? a : b;
    return 1;
  case AT_MID: return !e->closed || e->circle;
  case AT_LEFT:
  case AT_RIGHT: {
    V3 d = vcross(e->ax, f->z);
    if (!e->circle && !e->closed) {                          /* of a line: the end on that side */
      *p = (vdot(vsub(a, b), f->x) < 0) == (code == AT_LEFT) ? a : b;
      return 1;
    }
    if (!flat_on(e, f)) return 0;
    d = vnorm(d);
    if (vdot(d, f->x) < -1e-9 || (fabs(vdot(d, f->x)) <= 1e-9 && vdot(d, f->y) < 0)) d = vmul(d, -1);
    *p = vmad(e->c, d, code == AT_LEFT ? -e->r : e->r);
    return 1;
  }
  case AT_FOOT: {
    V3 d = vnorm(vsub(b, a));
    if (e->closed || e->circle) return 0;
    *p = vmad(a, d, vdot(vsub(other, a), d));
    return 1;
  }
  }
  return 0;
}
static int dim_edge(Doc *d, const Ref *r, Mesh **m, const Edge **e) {
  const State *s = doc_state(d);
  int b, k;
  if (r->kind != R_EDGE || (b = ref_body(s, r)) < 0 || (k = ref_edge(s->b[b].m, r)) < 0) return 0;
  *m = s->b[b].m;
  *e = &(*m)->topo->e[k];
  return 1;
}
static void arrow(Sheet *s, V2 p, V2 dir) {                  /* the tip at p, pointing along dir */
  double l = hypot(dir.x, dir.y), a = 2.4, b = .42;
  if (l < 1e-9) return;
  dir.x /= l, dir.y /= l;
  sl(s, p.x, p.y, p.x - dir.x * a - dir.y * b, p.y - dir.y * a + dir.x * b, .13, 0);
  sl(s, p.x, p.y, p.x - dir.x * a + dir.y * b, p.y - dir.y * a - dir.x * b, .13, 0);
  sl(s, p.x - dir.x * a - dir.y * b, p.y - dir.y * a + dir.x * b, p.x - dir.x * a + dir.y * b, p.y - dir.y * a - dir.x * b, .13, 0);
}
#define TS 3.2
#define PAPER(p) v2(w->cx + fr_uv(&w->f, p).x * w->k, w->cy + fr_uv(&w->f, p).y * w->k)
static void dim_text(const Dim *q, const char *pre, const char *val, char *o, size_t cap_) {
  const char *at = strstr(q->text, "<>");
  if (!*q->text) snprintf(o, cap_, "%s%s", pre, val);
  else if (at) snprintf(o, cap_, "%.*s%s%s%s", (int)(at - q->text), q->text, pre, val, at + 2);
  else snprintf(o, cap_, "%s", q->text);
}
static void leader(Sheet *s, V2 tip, V2 lab, const char *t) {     /* text on a shelf, with a line to its tip */
  double w = tx_w(t, TS), side = lab.x >= tip.x ? 1 : -1, x = lab.x;
  sl(s, tip.x, tip.y, lab.x, lab.y, .13, 0);
  sl(s, lab.x, lab.y, lab.x + side * (w + 1.5), lab.y, .13, 0);
  arrow(s, tip, v2(tip.x - lab.x, tip.y - lab.y));
  st(s, side > 0 ? x + .8 : x - w - .8, lab.y + .9, TS, 0, 0, "%s", t);
}
static int dim_draw(Doc *d, Sheet *s, Dim *q) {              /* 0: its edges are gone */
  const DView *w = &s->v[CLAMP(q->view, 0, VIEWS - 1)];
  Mesh *ma, *mb;
  const Edge *a = NULL, *b = NULL;
  V3 pa = q->a.p, pb = q->b.p;
  V2 A, B_, L = v2(w->cx + q->x, w->cy + q->y), n, u;
  char val[40], t[200];
  double len, l, tw, y;
  if (!w->on) return 0;
  if (q->a.kind == R_EDGE && !dim_edge(d, &q->a, &ma, &a)) return 0;
  if (q->b.kind == R_EDGE && !dim_edge(d, &q->b, &mb, &b)) return 0;
  if (b && q->cb != AT_FOOT && !edge_at(mb, b, q->cb, &w->f, pb, &pb)) return 0;
  if (a && !edge_at(ma, a, q->ca, &w->f, pb, &pa)) return 0;
  if (b && q->cb == AT_FOOT && !edge_at(mb, b, q->cb, &w->f, pa, &pb)) return 0;
  A = PAPER(pa), B_ = PAPER(pb);
  if (q->kind == DM_NOTE) {
    leader(s, A, L, *q->text ? q->text : "?");
    return 1;
  }
  if (q->kind == DM_DIA || q->kind == DM_RAD) {
    if (!a || !a->circle) return 0;
    if (!flat_on(a, &w->f)) {
      double r = a->r * w->k, x;
      V2 c = PAPER(a->c), g = v2(L.x - c.x, L.y - c.y);
      x = hypot(g.x, g.y);
      if (x < 1e-6) g = v2(1, 1), x = M_SQRT2;
      g.x /= x, g.y /= x;
      num_text(val, sizeof val, q->kind == DM_DIA ? 2 * a->r : a->r, d->unit);
      dim_text(q, q->kind == DM_DIA ? "Ø" : "R", val, t, sizeof t);
      if (!a->closed) {                                      /* onto the arc that is there */
        V2 m = PAPER(a->mid);
        double dx = (m.x - c.x) / r, dy = (m.y - c.y) / r, an = fabs(remainder(atan2(g.y, g.x) - atan2(dy, dx), 2 * M_PI));
        if (an > a->sweep / 2) g = v2(dx, dy);
      }
      leader(s, v2(c.x + g.x * r, c.y + g.y * r), L, t);
      return 1;
    }
    if (q->kind == DM_RAD || !edge_at(ma, a, AT_LEFT, &w->f, pa, &pa) || !edge_at(ma, a, AT_RIGHT, &w->f, pb, &pb)) return 0;
    A = PAPER(pa), B_ = PAPER(pb);
  }
  if (q->kind == DM_ANGLE) {
    V2 c, p[4], x, z;
    double de, a0, a1, r, sw, k;
    int i;
    if (!a || !b || a->circle || b->circle) return 0;
    p[0] = PAPER(ma->v[a->v[0]]), p[1] = PAPER(ma->v[a->v[a->n - 1]]), p[2] = PAPER(mb->v[b->v[0]]), p[3] = PAPER(mb->v[b->v[b->n - 1]]);
    x = v2(p[1].x - p[0].x, p[1].y - p[0].y), z = v2(p[3].x - p[2].x, p[3].y - p[2].y);
    de = x.x * z.y - x.y * z.x;
    if (fabs(de) < 1e-9 * hypot(x.x, x.y) * hypot(z.x, z.y) || fabs(de) < 1e-12) return 0;
    k = ((p[2].x - p[0].x) * z.y - (p[2].y - p[0].y) * z.x) / de;
    c = v2(p[0].x + x.x * k, p[0].y + x.y * k);
    r = fmax(hypot(L.x - c.x, L.y - c.y), 3);
    a0 = atan2(x.y, x.x), a1 = atan2(z.y, z.x), sw = atan2(L.y - c.y, L.x - c.x);
    for (i = 0; i < 4; i++) {                                /* the sector that holds the number */
      double u0 = a0 + (i & 1) * M_PI, u1 = a1 + (i >> 1) * M_PI, g = remainder(u1 - u0, 2 * M_PI), h = remainder(sw - u0, 2 * M_PI);
      if ((g > 0 && h >= 0 && h <= g) || (g < 0 && h <= 0 && h >= g)) {
        int j, m = MAX((int)(fabs(g) * r / 1.5), 6);
        V2 e0 = v2(c.x + r * cos(u0), c.y + r * sin(u0)), e1 = v2(c.x + r * cos(u1), c.y + r * sin(u1));
        for (j = 0; j < m; j++) sl(s, c.x + r * cos(u0 + g * j / m), c.y + r * sin(u0 + g * j / m), c.x + r * cos(u0 + g * (j + 1) / m), c.y + r * sin(u0 + g * (j + 1) / m), .13, 0);
        for (j = 0; j < 2; j++) {                            /* from the corner of the edge out to the arc */
          V2 *v = p + j * 2, e = j ? e1 : e0;
          double d0 = hypot(v[0].x - e.x, v[0].y - e.y), d1 = hypot(v[1].x - e.x, v[1].y - e.y), ll = hypot(v[1].x - v[0].x, v[1].y - v[0].y);
          V2 f = d0 < d1 ? v[0] : v[1];
          if (d0 + d1 > ll + .01) sl(s, f.x, f.y, e.x, e.y, .13, 0);
        }
        arrow(s, e0, v2(g > 0 ? sin(u0) : -sin(u0), g > 0 ? -cos(u0) : cos(u0)));
        arrow(s, e1, v2(g > 0 ? -sin(u1) : sin(u1), g > 0 ? cos(u1) : -cos(u1)));
        num_text(val, sizeof val, fabs(g) / DEG, 0);
        strcat(val, "°");
        dim_text(q, "", val, t, sizeof t);
        st(s, L.x, L.y + 1, TS, 1, 0, "%s", t);
        return 1;
      }
    }
    return 0;
  }
  if (q->kind == DM_H) u = v2(1, 0);
  else if (q->kind == DM_V) u = v2(0, 1);
  else {
    u = v2(B_.x - A.x, B_.y - A.y);
    l = hypot(u.x, u.y);
    if (l < 1e-6) return 0;
    u.x /= l, u.y /= l;
  }
  if (u.x < -1e-9 || (fabs(u.x) <= 1e-9 && u.y < 0)) u.x = -u.x, u.y = -u.y;
  n = v2(-u.y, u.x);
  if ((B_.x - A.x) * u.x + (B_.y - A.y) * u.y < 0) {
    V2 x = A;
    A = B_, B_ = x;
  }
  len = (B_.x - A.x) * u.x + (B_.y - A.y) * u.y;
  if (len < 1e-6) return 0;
  num_text(val, sizeof val, len / w->k, d->unit);
  dim_text(q, q->kind == DM_DIA ? "Ø" : "", val, t, sizeof t);
  tw = tx_w(t, TS);
  y = L.x * n.x + L.y * n.y;
  {
    double ya = A.x * n.x + A.y * n.y, yb = B_.x * n.x + B_.y * n.y, xa = A.x * u.x + A.y * u.y, xb = xa + len, lx = L.x * u.x + L.y * u.y, sa = y >= ya ? 1 : -1, sb = y >= yb ? 1 : -1;
    int tight = len < 7, out;
    if (fabs(lx - (xa + xb) / 2) < 1) lx = (xa + xb) / 2;
    if (lx > xa && lx < xb && tw > len - (tight ? 0 : 5.5)) lx = xb + tw / 2 + 3.5;   /* it does not fit between the arrows */
    out = lx < xa || lx > xb;
#define P2(s_, t_) (s_) * u.x + (t_) * n.x, (s_) * u.y + (t_) * n.y
    if (fabs(y - ya) > 1) sl(s, P2(xa, ya + sa * .8), P2(xa, y + sa * 1.2), .13, 0);
    if (fabs(y - yb) > 1) sl(s, P2(xb, yb + sb * .8), P2(xb, y + sb * 1.2), .13, 0);
    sl(s, P2(tight ? xa - 5 : xa, y), P2(tight ? xb + 5 : xb, y), .13, 0);
    if (out && lx > xb) sl(s, P2(xb, y), P2(lx + tw / 2, y), .13, 0);
    if (out && lx < xa) sl(s, P2(xa, y), P2(lx - tw / 2, y), .13, 0);
    arrow(s, v2(xa * u.x + y * n.x, xa * u.y + y * n.y), v2(tight ? u.x : -u.x, tight ? u.y : -u.y));
    arrow(s, v2(xb * u.x + y * n.x, xb * u.y + y * n.y), v2(tight ? -u.x : u.x, tight ? -u.y : u.y));
    st(s, lx * u.x + (y + .9) * n.x, lx * u.y + (y + .9) * n.y, TS, 1, atan2(u.y, u.x) / DEG, "%s", t);
  }
  return 1;
}
/* dimensions the model asks for by itself */
typedef struct { double v, area; Ref r; int code; } Lev;
static void lev_add(Lev *l, int *n, double v, double area, Ref r, int code) {
  int i;
  for (i = 0; i < *n; i++) if (fabs(l[i].v - v) < 1e-4) {
      l[i].area = fmax(l[i].area, area);
      return;
    }
  if (*n < 64) l[(*n)++] = (Lev) { v, area, r, code };
}
typedef struct { V2 c; double r; int hole, n, view; Ref ref; char t[64]; } Circ;
static void dim_add_(Sheet *s, int kind, int view, Ref a, int ca, Ref b, int cb, double x, double y, const char *t) {
  Dim q = {0};
  q.kind = kind, q.view = view, q.a = a, q.ca = ca, q.b = b, q.cb = cb, q.x = x, q.y = y;
  snprintf(q.text, sizeof q.text, "%s", t);
  PUSH(s->dim, s->ndim, q);
}
static void auto_dims(Doc *d, uint32_t body, Sheet *s, int rows[6]) {  /* rows: how many lie below, left of and above ... the views; [5]: notes above */
  const State *q = doc_state(d);
  int i, j, k, v, c, nb = 0, only = 0;
  static const int ax[3][2] = { { 0, 2 }, { 0, 1 }, { 1, 2 } };        /* what goes right and up in the front, top and right view */
  Lev lo[3][2] = {{{0}}}, hi[3][2] = {{{0}}}, (*lev)[2][64] = xalloc(sizeof *lev * 3);
  int nl[3][2] = {{0}};
  Circ *ci = NULL;
  int nc = 0;
  for (v = 0; v < 3; v++) for (k = 0; k < 2; k++) lo[v][k].v = 1e300, hi[v][k].v = -1e300;
  memset(rows, 0, sizeof(int) * 6);
  for (i = 0; i < q->n; i++) if (wanted(d, &q->b[i], body) && q->b[i].m->nt) nb++, only = i;
  for (i = 0; i < q->n; i++) if (wanted(d, &q->b[i], body) && q->b[i].m->nt) {       /* the outside */
      Mesh *m = q->b[i].m;
      const Topo *t = mesh_topo(m);
      for (j = 0; j < t->ne; j++) for (v = 0; v < 3; v++) for (c = AT_LOW; c <= AT_RIGHT; c++) {
            V3 p;
            double far_[2];
            if (c == AT_MID || t->e[j].smooth || (t->e[j].closed && c < AT_MID && (!t->e[j].circle || flat_on(&t->e[j], &s->v[v].f))) || !edge_at(m, &t->e[j], c, &s->v[v].f, v3(0, 0, 0), &p)) continue;
            for (k = 0; k < 2; k++) {
              double x = vget(p, ax[v][k]);
              far_[k] = vget(p, ax[v][!k]);
              if (x < lo[v][k].v - 1e-6 || (x < lo[v][k].v + 1e-6 && far_[k] < lo[v][k].area - 1e-6)) lo[v][k] = (Lev) { x, far_[k], ref_of_edge(&q->b[i], j), c };
              if (x > hi[v][k].v + 1e-6 || (x > hi[v][k].v - 1e-6 && far_[k] < hi[v][k].area - 1e-6)) hi[v][k] = (Lev) { x, far_[k], ref_of_edge(&q->b[i], j), c };
            }
          }
    }
  if (nb == 1) {
    Mesh *m = q->b[only].m;
    const Topo *t = m->topo;
    int *tri = xalloc(sizeof(int) * (size_t)(t->nf + 1));
    for (i = m->nt; i--; ) tri[t->face[i]] = i;
    for (j = 0; j < t->ne; j++) {
      const Edge *e = &t->e[j];
      Ref r = ref_of_edge(&q->b[only], j);
      if (e->smooth && !e->circle) continue;
      for (k = 0; k < 2; k++) {                              /* flat faces that stand across an axis */
        int f = k ? e->f2 : e->f1, a;
        if (f < 0 || m->s[t->f[f].s].kind != SF_PLANE) continue;
        for (a = 0; a < 3; a++) if (fabs(vget(t->f[f].n, a)) > 1 - 1e-9 && t->f[f].area > .5) {
            V3 p;
            int code = e->closed ? AT_MID : AT_LOW;
            v = a == 1 ? 1 : 0;
            c = a == 0 ? 0 : 1;
            if (e->circle && flat_on(e, &s->v[v].f)) code = AT_LEFT;
            if (edge_at(m, e, code, &s->v[v].f, v3(0, 0, 0), &p)) lev_add(lev[v][c], &nl[v][c], vget(p, a), t->f[f].area, r, code);
          }
      }
      if (e->circle && (e->closed || e->sweep > .2)) {
        int cyl = -1, hole = 0;
        Circ z = {0};
        for (k = 0; k < 2; k++) {
          int f = k ? e->f2 : e->f1;
          if (f >= 0 && m->s[t->f[f].s].kind == SF_CYL && fabs(vdot(vnorm(m->s[t->f[f].s].ax), e->ax)) > .9999) cyl = f;
        }
        if (cyl < 0) continue;
        {
          V3 p = m->v[m->t[tri[cyl]].v[0]], g = vsub(p, e->c);
          g = vmad(g, e->ax, -vdot(g, e->ax));
          hole = vdot(tri_cross(m, tri[cyl]), g) < 0;
        }
        for (v = 0; v < 3 && fabs(vdot(e->ax, s->v[v].f.z)) < .9999; v++) continue;
        if (v == 3) continue;
        z.c = v2(vget(e->c, ax[v][0]), vget(e->c, ax[v][1])), z.r = e->closed ? e->r : -e->r, z.hole = hole, z.n = 1, z.view = v, z.ref = r;
        k = doc_find(d, m->s[t->f[cyl].s].feat);
        if (hole && k >= 0 && d->f[k].kind == F_HOLE && e->closed) {     /* the whole recipe of the hole in one line */
          const Feat *h = &d->f[k];
          char x[40];
          if (fabs(2 * e->r - h->v[0]) > 1e-4) continue;
          if (h->opt[1]) num_text(x, sizeof x, h->v[1], d->unit), snprintf(z.t, sizeof z.t, _(" depth %s"), x);
          if (h->opt[0] == 1) {
            num_text(x, sizeof x, h->v[2], d->unit), snprintf(z.t + strlen(z.t), sizeof z.t - strlen(z.t), _(" counterbore Ø%s"), x);
            num_text(x, sizeof x, h->v[3], d->unit), snprintf(z.t + strlen(z.t), sizeof z.t - strlen(z.t), _(" depth %s"), x);
          }
          if (h->opt[0] == 2) num_text(x, sizeof x, h->v[2], d->unit), snprintf(z.t + strlen(z.t), sizeof z.t - strlen(z.t), _(" countersink Ø%s"), x);
        }
        for (k = 0; k < nc; k++) if (ci[k].view == v && fabs(ci[k].r - z.r) < 1e-4 && hypot(ci[k].c.x - z.c.x, ci[k].c.y - z.c.y) < 1e-4) break;
        if (k == nc) PUSH(ci, nc, z);
      }
    }
    free(tri);
    for (i = 0; i < nc; i++) if (ci[i].r < 0) for (k = 0; k < nc; k++) if (fabs(ci[k].r + ci[i].r) < 1e-4 && ci[k].view == ci[i].view && hypot(ci[k].c.x - ci[i].c.x, ci[k].c.y - ci[i].c.y) < 1e-4) ci[i].n = 0;      /* a part of a circle that is there */
    for (i = 0; i < nc; i++) if (ci[i].hole && ci[i].r > 0) {/* where the holes are */
        int on = 0;
        for (k = 0; k < nc; k++) if (!ci[k].hole && ci[k].r > 0 && ci[k].view == ci[i].view && hypot(ci[k].c.x - ci[i].c.x, ci[k].c.y - ci[i].c.y) < 1e-4) on = 1;
        if (on) continue;
        v = ci[i].view;
        for (k = 0; k < 2; k++) lev_add(lev[v][k], &nl[v][k], k ? ci[i].c.y : ci[i].c.x, 1e6, ci[i].ref, AT_MID);
      }
  }
  for (v = 0; v < 3; v++) for (k = 0; k < 2; k++) {
      const DView *w = &s->v[v];
      int n = 0, side = v == 0 ? k : v == 1 ? (k ? 1 : 2) : (k ? 4 : 3), whole = v == 0 || (v == 1 && k), max = 5;
      double c0 = vget(w->f.o, ax[v][0]), c1 = vget(w->f.o, ax[v][1]), ex[2][2], at;
      Lev *l = lev[v][k], x;
      if (hi[v][k].v <= lo[v][k].v) continue;
      if (lo[v][k].code != hi[v][k].code && nb == 1) {       /* a round part: the note with its diameter says it */
        Mesh *m;
        const Edge *a, *b;
        if (dim_edge(d, &lo[v][k].r, &m, &a) && a->circle && a->closed && dim_edge(d, &hi[v][k].r, &m, &b) && b->circle && b->closed && fabs(a->r + b->r - (hi[v][k].v - lo[v][k].v)) < 1e-4 && vlen(vcross(vsub(a->c, b->c), a->ax)) < 1e-4) whole = 0;
      }
      ex[0][0] = (lo[v][0].v - c0) * w->k, ex[0][1] = (hi[v][0].v - c0) * w->k, ex[1][0] = (lo[v][1].v - c1) * w->k, ex[1][1] = (hi[v][1].v - c1) * w->k;
      j = nl[v][k];
      for (i = 0; i < j; i++) for (c = i; c && l[c].area > l[c - 1].area; c--) x = l[c], l[c] = l[c - 1], l[c - 1] = x;
      for (i = j = 0; i < nl[v][k]; i++) {                   /* the large ones, and none that nearly touch */
        double near_ = fmin(l[i].v - lo[v][k].v, hi[v][k].v - l[i].v);
        for (c = 0; c < j; c++) near_ = fmin(near_, fabs(l[c].v - l[i].v));
        if (near_ * w->k > 3.2) l[j++] = l[i];
      }
      nl[v][k] = j = MIN(j, max);
      for (i = 0; i < j; i++) for (c = i; c && l[c].v < l[c - 1].v; c--) x = l[c], l[c] = l[c - 1], l[c - 1] = x;
      for (i = 0; i < j + whole; i++) {
        const Lev *h = i < j ? &l[i] : &hi[v][k];
        double mid = ((lo[v][k].v + h->v) / 2 - (k ? c1 : c0)) * w->k;
        at = 9 + 6.5 * n++;
        if (k) dim_add_(s, DM_V, v, lo[v][k].r, lo[v][k].code, h->r, h->code, v == 2 ? ex[0][1] + at + 3 : ex[0][0] - at, mid, "");
        else dim_add_(s, DM_H, v, lo[v][k].r, lo[v][k].code, h->r, h->code, mid, v == 1 ? ex[1][1] + at : ex[1][0] - at, "");
      }
      rows[side] = MAX(rows[side], n);
    }
  {
    int used[3][2] = {{0}};
    if (nb == 1) for (i = 0; i < d->marker; i++) if (d->f[i].kind == F_THREAD && !d->f[i].off && *d->f[i].note) {      /* threads by their name */
          const Feat *f = &d->f[i];
          int put = 0, all = 0;
          for (j = 0; j < f->nref; j++) all++;
          for (j = 0; j < f->nref; j++) {
            const Mesh *m;
            V3 o, a;
            Ref z = {0};
            char x[40], t[96];
            int b = ref_body(before(d, i), &f->ref[j]), fc;
            if (b < 0 || !ref_axis(d, i, &f->ref[j], &o, &a) || (fc = ref_face(m = before(d, i)->b[b].m, &f->ref[j])) < 0) continue;
            for (v = 0; v < 3 && fabs(vdot(vnorm(a), s->v[v].f.z)) < .9999; v++) continue;
            if (v == 3) continue;
            {
              const DView *w = &s->v[v];
              double rr = m->s[m->topo->f[fc].s].r, cu = vget(w->f.o, ax[v][0]), cv = vget(w->f.o, ax[v][1]);
              V2 c2 = v2(vget(o, ax[v][0]), vget(o, ax[v][1]));
              int right = c2.x - cu >= -1e-6, row;
              z = f->ref[j];
              snprintf(t, sizeof t, "%s", f->note);
              if (f->opt[1]) num_text(x, sizeof x, f->v[1], d->unit), snprintf(t + strlen(t), sizeof t - strlen(t), _(" length %s"), x);
              for (k = 0; k < nc; k++) if (ci[k].view == v && fabs(fabs(ci[k].r) - rr) < 1e-3 && hypot(ci[k].c.x - c2.x, ci[k].c.y - c2.y) < 1e-3) {
                  if (ci[k].n && ci[k].hole) num_text(x, sizeof x, 2 * rr, d->unit), snprintf(t + strlen(t), sizeof t - strlen(t), _(" (tap drill Ø%s%.40s)"), x, ci[k].t);
                  ci[k].n = 0;
                }
              if (put++) continue;
              if (all > 1) memmove(t + snprintf(x, sizeof x, "%d×", all), t, sizeof t - 8), memcpy(t, x, strlen(x)), t[sizeof t - 1] = 0;
              row = used[v][right]++;
              if (v == 1) rows[5] = 1;
              z.kind = R_NONE, z.p = vmad(vmad(o, w->f.x, (right ? 1 : -1) * rr * M_SQRT1_2), w->f.y, rr * M_SQRT1_2);
              dim_add_(s, DM_NOTE, v, z, 0, (Ref) {0}, 0, right ? (hi[v][0].v - cu) * w->k + 4 : (lo[v][0].v - cu) * w->k - 4, (hi[v][1].v - cv) * w->k + 5 - row * 5.5 + (v == 1 ? 6.5 * rows[2] + (rows[2] ? 6 : 0) : 0), t);
            }
          }
        }
    for (i = 0; i < nc; i++) if (ci[i].n) {                  /* one note for equal ones */
      for (k = i + 1; k < nc; k++) if (ci[k].view == ci[i].view && ci[k].hole == ci[i].hole && ci[k].n && fabs(ci[k].r - ci[i].r) < 1e-4 && !strcmp(ci[k].t, ci[i].t)) ci[i].n++, ci[k].n = 0;
    }
    for (i = 0; i < nc; i++) if (ci[i].n) {
        const DView *w = &s->v[v = ci[i].view];
        double cu = vget(w->f.o, ax[v][0]), cv = vget(w->f.o, ax[v][1]), x = (ci[i].c.x - cu) * w->k;
        double top = (hi[v][1].v - cv) * w->k, lf = (lo[v][0].v - cu) * w->k, rt = (hi[v][0].v - cu) * w->k;
        int right = x >= -1e-6, row;
        char t[100];
        if (used[v][0] + used[v][1] >= 7) continue;
        if (used[v][right] > used[v][!right] + 1) right = !right;
        row = used[v][right]++;
        if (v == 1) rows[5] = 1;
        if (ci[i].n > 1) snprintf(t, sizeof t, "%d×<>%s", ci[i].n, ci[i].t);
        else snprintf(t, sizeof t, *ci[i].t ? "<>%s" : "%s", ci[i].t);
        dim_add_(s, ci[i].r > 0 ? DM_DIA : DM_RAD, v, ci[i].ref, AT_MID, (Ref) {0}, 0, right ? rt + 4 : lf - 4, top + (v == 1 ? 6.5 * rows[2] + (rows[2] ? 6 : 0) : 0) + 5 - row * 5.5, t);
      }
  }
  free(ci);
  free(lev);
}
static void centre_lines(Sheet *s, Mesh **ms, int nm, const Frame *cut) {
  struct { int v; double x, y, r; } *q = NULL, z;
  int nq = 0, i, j, k, v;
  for (i = 0; i < nm; i++) {
    Mesh *m = ms[i];
    const Topo *t = mesh_topo(m);
    double *lo = xalloc(sizeof *lo * (size_t)(t->nf + 1)), *hi = xalloc(sizeof *hi * (size_t)(t->nf + 1));
    char *full = xalloc((size_t)t->nf + 1);
    for (j = 0; j < t->nf; j++) lo[j] = 1e300, hi[j] = -1e300;
    for (j = 0; j < t->ne; j++) if (t->e[j].closed && t->e[j].circle) for (k = 0; k < 2; k++) if ((v = k ? t->e[j].f2 : t->e[j].f1) >= 0) full[v] = 1;
    for (j = 0; j < m->nt; j++) for (k = 0; k < 3; k++) {
        const Surf *a = &m->s[m->t[j].s];
        double h = vdot(vsub(m->v[m->t[j].v[k]], a->o), vnorm(a->ax));
        lo[t->face[j]] = fmin(lo[t->face[j]], h), hi[t->face[j]] = fmax(hi[t->face[j]], h);
      }
    for (j = 0; j < t->nf; j++) {
      const Surf *a = &m->s[t->f[j].s];
      V3 ax = vnorm(a->ax);
      if (a->kind == SF_CYL && a->r2 > 0) for (v = 0; v < 4; v++) if (s->v[v].on) {       /* a thread: thin lines at its other diameter */
            const DView *w = &s->v[v];
            V3 g = vcross(ax, w->f.z), e0 = vmad(a->o, ax, a->t0), e1 = vmad(a->o, ax, a->t1);
            V2 p = PAPER(a->o);
            if (vlen(g) < 1e-6) {
              double q0;
              for (q0 = 95; q0 < 355; q0 += 5) sl(s, p.x + a->r2 * w->k * cos(q0 * DEG), p.y + a->r2 * w->k * sin(q0 * DEG), p.x + a->r2 * w->k * cos((q0 + 5) * DEG), p.y + a->r2 * w->k * sin((q0 + 5) * DEG), .18, 0);
            }
            else if (vlen(g) > 1 - 1e-9 && (v != 3 || fabs(vdot(vsub(a->o, cut->o), cut->z)) < a->r2)) {
              int dash = a->r2 > a->r && v != 3;
              V2 q[4];
              for (k = 0; k < 4; k++) {
                V3 z3 = vmad(k & 1 ? e1 : e0, g, k & 2 ? -a->r2 : a->r2);
                q[k] = PAPER(z3);
              }
              sl(s, q[0].x, q[0].y, q[1].x, q[1].y, .18, dash), sl(s, q[2].x, q[2].y, q[3].x, q[3].y, .18, dash);
              if (a->t0 > lo[j] + 1e-3) sl(s, q[0].x, q[0].y, q[2].x, q[2].y, .3, dash);
              if (a->t1 < hi[j] - 1e-3) sl(s, q[1].x, q[1].y, q[3].x, q[3].y, .3, dash);
            }
          }
      if ((a->kind != SF_CYL && a->kind != SF_CONE) || !full[j]) continue;
      for (v = 0; v < 4; v++) if (s->v[v].on) {
          const DView *w = &s->v[v];
          V2 p = fr_uv(&w->f, a->o);
          double x = w->cx + p.x * w->k, y = w->cy + p.y * w->k, r = a->r * w->k + 2;
          if (fabs(vdot(ax, w->f.z)) > .9999) {
            z.v = v, z.x = x, z.y = y, z.r = r;
            if (a->kind != SF_CYL) continue;
            for (k = 0; k < nq; k++) if (q[k].v == v && hypot(q[k].x - x, q[k].y - y) < .01) break;
            if (k < nq) q[k].r = fmax(q[k].r, r);
            else PUSH(q, nq, z);
          }
          else if (fabs(vdot(ax, w->f.z)) < 1e-6 && (v != 3 || fabs(vdot(vsub(a->o, cut->o), cut->z)) < 1e-6)) {
            V2 e = v2(vdot(ax, w->f.x), vdot(ax, w->f.y));
            double b0 = lo[j] * w->k - 2, b1 = hi[j] * w->k + 2;
            sl(s, x + e.x * b0, y + e.y * b0, x + e.x * b1, y + e.y * b1, .13, 2);
          }
        }
    }
    free(lo), free(hi), free(full);
  }
  for (i = 0; i < nq; i++) sl(s, q[i].x - q[i].r, q[i].y, q[i].x + q[i].r, q[i].y, .13, 2), sl(s, q[i].x, q[i].y - q[i].r, q[i].x, q[i].y + q[i].r, .13, 2);
  free(q);
}
void sheet_free(Sheet *s) {
  free(s->l);
  free(s->t);
  free(s->dim);
  doc_free(s->own);
  memset(s, 0, sizeof *s);
}
void sheet_dims(Doc *d, Sheet *s) {                          /* draws them again; the views stay */
  int i;
  if (s->own) d = s->own;
  s->nl = s->bl, s->nt = s->bt;
  for (i = 0; i < s->ndim; i++) {
    s->cur = i + 1;
    s->dim[i].bad = !dim_draw(d, s, &s->dim[i]);
  }
  s->cur = 0;
}
static void circle2(Sheet *s, double x, double y, double r, double w) {
  int i;
  for (i = 0; i < 48; i++) sl(s, x + r * cos(i * M_PI / 24), y + r * sin(i * M_PI / 24), x + r * cos((i + 1) * M_PI / 24), y + r * sin((i + 1) * M_PI / 24), w, 0);
}
static Doc *plain_doc(const Doc *d) {                        /* threads are drawn as thin lines, not as they are */
  int i, any = 0;
  char *t, err[200];
  Doc *n;
  for (i = 0; i < d->marker; i++) any |= (d->f[i].kind == F_THREAD && !d->f[i].opt[3] && !d->f[i].off) || (d->f[i].kind == F_PART && d->f[i].data && strstr(d->f[i].data, "thread "));
  if (!any) return NULL;
  n = doc_new();
  t = doc_text(d);
  if (doc_parse(n, t, err, sizeof err)) {
    snprintf(n->path, sizeof n->path, "%s", d->path);
    n->playing = d->playing, n->play = d->play;
    plain_threads = 1;
    doc_rebuild(n);
    plain_threads = 0;
  }
  free(t);
  return n;
}
static int sheet_make_(Doc *d, uint32_t body, Sheet *s, Doc *real, double vol);
int sheet_make(Doc *d, uint32_t body, Sheet *s) {
  const State *q = doc_state(d);
  double vol = 0;
  int i;
  for (i = 0; i < q->n; i++) if (wanted(d, &q->b[i], body)) vol += mesh_mass(q->b[i].m).vol;
  s->own = plain_doc(d);
  return sheet_make_(s->own ? s->own : d, body, s, d, vol);
}
static int sheet_make_(Doc *d, uint32_t body, Sheet *s, Doc *real, double vol) {      /* real: what is weighed */
  const State *q;
  static const double scales[] = { 50, 20, 10, 5, 2, 1, .5, .2, .1, .05, .02, .01, .005, .002, .001 }, size[][2] = { { 297, 210 }, { 420, 297 }, { 594, 420 }, { 841, 594 } };
  const Draw *g = &d->draw;
  Mesh **ms = xalloc(sizeof *ms * (size_t)(doc_state(d)->n + 1)), **cut = NULL;
  uint32_t *id = xalloc(sizeof *id * (size_t)(doc_state(d)->n + 1));
  int nm = 0, i, j, v, np = 0, rows[6], paper = g->paper - 1;
  V3 lo = v3(1e300, 1e300, 1e300), hi = vmul(lo, -1), c;
  double k = 0, W, D, H, sz, fx, fy, PW, PH, x0, x1, y0, y1, gap = 24, sw = 0, sh = 0, sec = 0, right = 0;
  const char *nm_ = d->path, *p;
  char name[80], date[20], e[100];
  time_t now = time(NULL);
  PartRow *pr = NULL;
  Frame sf = {0};
  s->cur = 0;
  q = doc_state(d);
  for (i = 0; i < q->n; i++) if (wanted(d, &q->b[i], body) && q->b[i].m->nt) {
      id[nm] = q->b[i].id;
      ms[nm++] = q->b[i].m;
      lo = vmin(lo, q->b[i].m->lo), hi = vmax(hi, q->b[i].m->hi);
    }
  if (!nm) {
    free(ms), free(id);
    return 0;
  }
  if (nm > 1 && !g->no_parts && !body) np = MIN(doc_parts(real, &pr), 40);
  if (paper < 0) paper = np || g->section ? 1 : 0;
  s->w = PW = size[paper][0], s->h = PH = size[paper][1];
  W = hi.x - lo.x, D = hi.y - lo.y, H = hi.z - lo.z;
  c = vmix(lo, hi, .5);
  sz = vdist(lo, hi);
  s->v[0].f = (Frame) { c, { 1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } };
  s->v[1].f = (Frame) { c, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
  s->v[2].f = (Frame) { c, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 0, 0 } };
  if (g->section) {
    v = g->section == 1 ? 0 : g->section == 2 ? 2 : 1;
    s->v[3].f = s->v[v].f;
    sw = v == 2 ? D : W, sh = v == 1 ? D : H;
    sec = v == 0 ? c.y : v == 2 ? c.x : c.z;
    if (*g->at && !doc_eval(d, g->at, 1, &sec, e, sizeof e)) sec = v == 0 ? c.y : v == 2 ? c.x : c.z;
    sf = s->v[v].f;
    if (v == 0) sf.o.y = sec;
    if (v == 1) sf.o.z = sec;
    if (v == 2) sf.o.x = sec;
  }
  for (v = 0; v < VIEWS; v++) s->v[v].on = v == 3 ? g->section != 0 : v == 4 ? !g->no_iso : 1, s->v[v].k = 1;
  k = g->scale;
  for (i = 0; ; i++) {                                       /* the largest scale that leaves room for what is written */
    double q2 = k > 0 ? k : i < COUNT(scales) ? scales[i] : 0;
    for (v = 0; v < 4; v++) s->v[v].k = q2 > 0 ? q2 : 1;
    for (v = 0; v < 6; v++) rows[v] = 3;
    rows[4] = 1;
    auto_dims(d, body, s, rows), free(s->dim), s->dim = NULL, s->ndim = 0;          /* also for dimensions of one's own: nothing moves when they become that */
    x0 = 22 + 6.5 * rows[1], x1 = PW - 18 - (np ? 98 : 0) - 6.5 * rows[4] * (g->section == 0);
    y0 = 44 + 6.5 * MAX(rows[0], rows[3]), y1 = PH - 18 - 6.5 * rows[2] - (rows[5] ? rows[2] ? 11 : 5 : 0);
    if (k > 0) break;
    if (!(q2 > 0)) {
      k = fmax(fmin((x1 - x0 - gap * 2) / (W + D + sw), (y1 - y0 - gap) / (H + D)), 1e-4);
      break;
    }
    if ((W + D + sw) * q2 + gap * (g->section ? 2 : 1) + (g->section ? 6.5 * rows[4] : 0) <= x1 - x0 && fmax(H + D, sh) * q2 + gap <= y1 - y0) {
      k = q2;
      break;
    }
  }
  fx = x0 + fmax(0, (x1 - x0 - (W + D + sw) * k - gap * (g->section ? 2 : 1)) / (np ? 6 : 3)), fy = y0 + fmax(0, (y1 - y0 - (H + D) * k - gap) / 2);
  s->v[0].cx = fx + W * k / 2, s->v[0].cy = fy + H * k / 2;
  s->v[1].cx = s->v[0].cx, s->v[1].cy = fy + H * k + gap + D * k / 2;
  s->v[2].cx = fx + W * k + gap + D * k / 2, s->v[2].cy = s->v[0].cy;
  s->v[3].cx = fx + (W + D) * k + gap * 2 + 6.5 * rows[4] + sw * k / 2, s->v[3].cy = fy + sh * k / 2;
  right = PW - 16;
  {
    V3 z = vnorm(v3(1, -1, .82));
    Frame *f = &s->v[4].f;
    double ex = 0, ey = 0, bx = fx + W * k + gap, by = fy + fmax(H, g->section ? sh : 0) * k + gap - 6, ik;
    f->o = c, f->z = z, f->x = vnorm(vcross(v3(0, 0, 1), z)), f->y = vcross(z, f->x);
    for (i = 0; i < 8; i++) {
      V2 u = fr_uv(f, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
      ex = fmax(ex, fabs(u.x)), ey = fmax(ey, fabs(u.y));
    }
    ik = fmin((right - bx) / 2 / fmax(ex, 1e-9), (PH - 14 - by) / 2 / fmax(ey, 1e-9)) * (np ? .72 : .92);
    s->v[4].k = fmax(fmin(ik, k), 1e-4);
    s->v[4].cx = fmin((bx + right) / 2, right - ex * s->v[4].k - (np ? 14 : 0)), s->v[4].cy = PH - 14 - ey * s->v[4].k - (np ? 12 : 0);
    if (s->v[4].cy - ey * s->v[4].k < by) s->v[4].cy = (by + PH - 14) / 2;
  }
  for (v = 0; v < VIEWS; v++) {
    if (v < 4) s->v[v].k = k;
    s->v[v].cx += g->off[v].x, s->v[v].cy += g->off[v].y;
  }
  for (v = 0; v < VIEWS; v++) {                              /* how much paper each takes */
    DView *w = &s->v[v];
    w->hw = w->hh = 0;
    for (i = 0; i < 8; i++) {
      V2 u = fr_uv(&w->f, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
      w->hw = fmax(w->hw, fabs(u.x) * w->k), w->hh = fmax(w->hh, fabs(u.y) * w->k);
    }
  }
  for (v = 0; v < 3; v++) view(s, ms, nm, &s->v[v], !g->no_hidden, sz);
  if (s->v[4].on) view(s, ms, nm, &s->v[4], 0, sz);
  if (g->section) {
    const DView *w = &s->v[3], *o = &s->v[g->section == 1 ? 1 : 0];
    V2 a, b, ar;
    double t = 5;
    cut = xalloc(sizeof *cut * (size_t)nm);
    for (i = j = 0; i < nm; i++) {
      Mesh *m = mesh_section(ms[i], &sf);
      if (m && m->nt) cut[j++] = m;
      else mesh_free(m);
    }
    view(s, cut, j, w, 0, sz);
    for (i = 0; i < j; i++) hatch(s, cut[i], &sf, w, i & 1), mesh_free(cut[i]);
    free(cut);
    st(s, w->cx, w->cy + sh * k / 2 + 5, 4.5, 1, 0, "A-A");
    if (g->section == 2) a = v2(o->cx + (sec - c.x) * k, o->cy - H * k / 2 - t), b = v2(a.x, o->cy + H * k / 2 + t), ar = v2(-1, 0);      /* seen from the right */
    else if (g->section == 1) a = v2(o->cx - W * k / 2 - t, o->cy + (sec - c.y) * k), b = v2(o->cx + W * k / 2 + t, a.y), ar = v2(0, 1);
    else a = v2(o->cx - W * k / 2 - t, o->cy + (sec - c.z) * k), b = v2(o->cx + W * k / 2 + t, a.y), ar = v2(0, -1);
    sl(s, a.x, a.y, b.x, b.y, .18, 2);
    for (i = 0; i < 2; i++) {
      V2 e2 = i ? b : a, in = i ? a : b;
      double l = hypot(in.x - e2.x, in.y - e2.y);
      sl(s, e2.x, e2.y, e2.x + (in.x - e2.x) / l * 4, e2.y + (in.y - e2.y) / l * 4, .6, 0);
      sl(s, e2.x - ar.x * 7, e2.y - ar.y * 7, e2.x, e2.y, .25, 0);
      arrow(s, e2, ar);
      st(s, e2.x - ar.x * 9 + (g->section == 2 ? 0 : i ? 3 : -3), e2.y - ar.y * 9 - 1.5, 4, 1, 0, "A");
    }
  }
  if (!g->no_centre) centre_lines(s, ms, nm, &sf);
  /* frame, title block, parts */
  x0 = PW - 120, x1 = PW - 10;
  sl(s, 10, 10, x1, 10, .5, 0), sl(s, x1, 10, x1, PH - 10, .5, 0), sl(s, x1, PH - 10, 10, PH - 10, .5, 0), sl(s, 10, PH - 10, 10, 10, .5, 0);
  sl(s, x0, 10, x0, 34, .35, 0), sl(s, x0, 34, x1, 34, .35, 0), sl(s, x0, 22, x1, 22, .18, 0);
  sl(s, x0 + 30, 10, x0 + 30, 22, .18, 0), sl(s, x0 + 63, 10, x0 + 63, 22, .18, 0), sl(s, x0 + 85, 10, x0 + 85, 22, .18, 0), sl(s, x0 + 72, 22, x0 + 72, 34, .18, 0);
  for (p = d->path; *p; p++) if (*p == '/' || *p == '\\') nm_ = p + 1;
  snprintf(name, sizeof name, "%.70s", *g->title ? g->title : *nm_ ? nm_ : _("Untitled drawing"));
  if (!*g->title && strrchr(name, '.')) *strrchr(name, '.') = 0;
  strftime(date, sizeof date, "%Y-%m-%d", localtime(&now));
  st(s, x0 + 3, 30.6, 2, 0, 0, _("Drawing title")), st(s, x0 + 3, 24.6, fmin(5, 66 / fmax(tx_w(name, 1), 1)), 0, 0, "%s", name);
  st(s, x0 + 75, 30.6, 2, 0, 0, *g->number ? _("Drawing number") : _("Date")), st(s, x0 + 75, 24.6, fmin(4, 34 / fmax(tx_w(*g->number ? g->number : date, 1), 1)), 0, 0, "%s", *g->number ? g->number : date);
  st(s, x0 + 3, 18.8, 2, 0, 0, _("Drawing scale"));
  if (k >= 1) st(s, x0 + 3, 13, 4, 0, 0, "%g : 1", round(k * 100) / 100);
  else st(s, x0 + 3, 13, 4, 0, 0, "1 : %g", round(100 / k) / 100);
  st(s, x0 + 33, 18.8, 2, 0, 0, _("Mass (%g g/cm³)"), d->density), st(s, x0 + 33, 13, 4, 0, 0, vol * d->density < 1e6 ? "%.1f g" : "%.2f kg", vol * d->density / (vol * d->density < 1e6 ? 1e3 : 1e6));
  st(s, x0 + 66, 18.8, 2, 0, 0, _("Unit")), st(s, x0 + 66, 13, 4, 0, 0, d->unit ? "inch" : "mm");
  if (*g->by || *g->number) st(s, x0, np ? 36 + 6 * (np + 1) : 36, 2.6, 0, 0, "%s%s%s", g->by, *g->by && *g->number ? "  " : "", *g->number ? date : "");
  if (*g->note) st(s, 14, 14, 3.2, 0, 0, "%s", g->note);
  for (i = d->marker - 1, j = 0; i >= 0; i--) if (d->f[i].kind == F_UNFOLD && !d->f[i].off && !*d->f[i].err && d->f[i].sk) {       /* where a flat pattern is bent */
      const Feat *f = &d->f[i];
      int u;
      if (!j++) st(s, 14, 19, 3.2, 0, 0, "%s", f->note);
      for (v = 0; v < 3; v++) if (fabs(vdot(f->fr.z, s->v[v].f.z)) > .9999) for (u = 0; u < f->sk->ne; u++) if (f->sk->e[u].cons && f->sk->e[u].kind == E_LINE && !f->sk->e[u].dead) {
              const DView *w = &s->v[v];
              V2 a = spt(f->sk, f->sk->e[u].p[0]), b = spt(f->sk, f->sk->e[u].p[1]);
              V3 p3 = fr_pt(&f->fr, a.x, a.y), q3 = fr_pt(&f->fr, b.x, b.y);
              a = PAPER(p3), b = PAPER(q3);
              sl(s, a.x, a.y, b.x, b.y, .18, 2);
            }
      break;
    }
    else if (d->f[i].kind == F_SHEET && !d->f[i].off && !j++) num_text(e, sizeof e, d->f[i].v[0], d->unit), st(s, 14, 19, 3.2, 0, 0, _("sheet t%s"), e);
  circle2(s, x0 + 91, 16, 3, .18), circle2(s, x0 + 91, 16, 1.6, .18);
  sl(s, x0 + 97, 14.4, x0 + 97, 17.6, .18, 0), sl(s, x0 + 104, 13, x0 + 104, 19, .18, 0), sl(s, x0 + 97, 14.4, x0 + 104, 13, .18, 0), sl(s, x0 + 97, 17.6, x0 + 104, 19, .18, 0);
  if (np) {
    static const double col[] = { 0, 10, 68, 82, 110 };
    static const char *const head[] = { "No.", "Part name", "Quantity", "Mass g" };
    const DView *w = &s->v[4];
    for (i = 0; i <= np + 1; i++) sl(s, x0, 34 + 6 * i, x1, 34 + 6 * i, i ? .18 : .35, 0);
    for (i = 0; i < 5; i++) sl(s, x0 + col[i], 34, x0 + col[i], 34 + 6 * (np + 1), .18, 0);
    for (i = 0; i < 4; i++) st(s, x0 + col[i] + 1.5, 34 + 6 * np + 1.8, 2.6, 0, 0, "%s", _(head[i]));
    for (i = 0; i < np; i++) {
      double y = 34 + 6 * (np - 1 - i) + 1.6, m = pr[i].m.vol / 1000 * d->density;
      st(s, x0 + 5, y, 3.2, 1, 0, "%d", i + 1);
      st(s, x0 + 11.5, y, fmin(3.2, 55 / fmax(tx_w(pr[i].name, 1), 1)), 0, 0, "%s", pr[i].name);
      st(s, x0 + 75, y, 3.2, 1, 0, "%d", pr[i].n);
      st(s, x0 + 83.5, y, 3.2, 0, 0, m < 10 ? "%.2f" : "%.1f", m);
    }
    if (w->on) {                                             /* numbers around the picture */
      double ex = 0, ey = 0, *an = xalloc(sizeof *an * (size_t)np);
      int *ord = xalloc(sizeof *ord * (size_t)np);
      for (i = 0; i < 8; i++) {
        V2 u = fr_uv(&w->f, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
        ex = fmax(ex, fabs(u.x) * w->k), ey = fmax(ey, fabs(u.y) * w->k);
      }
      for (i = 0; i < np; i++) {
        V2 u = fr_uv(&w->f, pr[i].m.c);
        an[i] = atan2(u.y, u.x), ord[i] = i;
        for (j = i; j && an[ord[j]] < an[ord[j - 1]]; j--) v = ord[j], ord[j] = ord[j - 1], ord[j - 1] = v;
      }
      for (i = 0; i < np; i++) {
        double a = an[ord[0]] + 2 * M_PI * i / np, bx, by, l;
        const PartRow *r = &pr[ord[i]];
        V3 at = r->m.c;
        V2 u;
        Mesh *m = NULL;
        int t;
        for (j = 0; j < nm; j++) if (id[j] == r->body) m = ms[j];
        for (t = 0, l = -1e300; m && t < m->nt; t++) {       /* a face of it that is seen */
          V3 g3 = vmul(vadd(vadd(m->v[m->t[t].v[0]], m->v[m->t[t].v[1]]), m->v[m->t[t].v[2]]), 1 / 3.), nn = tri_cross(m, t);
          double h = vdot(nn, w->f.z);
          if (h <= l || h <= 0) continue;
          for (j = 0; j < nm && mesh_ray(ms[j], vmad(g3, w->f.z, sz * 1e-4), w->f.z, sz * 1e-5, NULL) < 0; j++) continue;
          if (j == nm) l = h, at = g3;
          if (t > 4000) t += m->nt / 500;
        }
        u = fr_uv(&w->f, at);
        u = v2(w->cx + u.x * w->k, w->cy + u.y * w->k);
        bx = w->cx + (ex + 9) * cos(a), by = w->cy + (ey + 8) * sin(a);
        by = fmin(by, PH - 15), bx = fmin(bx, PW - 16);
        l = fmax(hypot(u.x - bx, u.y - by), 1e-6);
        circle2(s, bx, by, 3.2, .18);
        if (l > 3.2) sl(s, bx + (u.x - bx) / l * 3.2, by + (u.y - by) / l * 3.2, u.x, u.y, .13, 0);
        circle2(s, u.x, u.y, .4, .3);
        st(s, bx, by - 1.2, 3.2, 1, 0, "%d", ord[i] + 1);
      }
      free(an), free(ord);
    }
  }
  free(pr);
  s->bl = s->nl, s->bt = s->nt;
  if (g->manual) for (i = 0; i < g->ndim; i++) PUSH(s->dim, s->ndim, g->dim[i]);
  else auto_dims(d, body, s, rows);
  sheet_dims(d, s);
  free(ms), free(id);
  return 1;
}
int sheet_pick(Doc *d, const Sheet *s, double x, double y, double tol, int *view_, Ref *r, int *code) {        /* the edge or the point of an edge there; code AT_LINE: the edge itself */
  const State *q = doc_state(s->own ? s->own : d);
  double best = tol, bp = tol;
  int v, i, j, k, c, any = 0, pt = 0;
  for (v = 0; v < 4; v++) if (s->v[v].on) {
      const DView *w = &s->v[v];
      for (i = 0; i < q->n; i++) if (wanted(d, &q->b[i], 0)) {
          Mesh *m = q->b[i].m;
          const Topo *t = mesh_topo(m);
          for (j = 0; j < t->ne; j++) if (!t->e[j].smooth || t->e[j].circle) {
              const Edge *e = &t->e[j];
              for (c = AT_LOW; c <= AT_RIGHT; c++) {
                V3 p;
                V2 u;
                double l;
                if ((e->closed && c < AT_MID && (!e->circle || flat_on(e, &w->f))) || (c == AT_MID && !e->circle) || !edge_at(m, e, c, &w->f, v3(0, 0, 0), &p)) continue;
                u = PAPER(p);
                l = hypot(u.x - x, u.y - y);
                if (l < bp) bp = l, pt = any = 1, *view_ = v, *r = ref_of_edge(&q->b[i], j), *code = c;
              }
              for (k = 0; !pt && k + 1 < e->n; k++) {
                V2 a = PAPER(m->v[e->v[k]]), b = PAPER(m->v[e->v[k + 1]]);
                double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy, h = l > 0 ? CLAMP(((x - a.x) * dx + (y - a.y) * dy) / l, 0, 1) : 0;
                h = hypot(a.x + dx * h - x, a.y + dy * h - y);
                if (h < best - 1e-6) best = h, any = 1, *view_ = v, *r = ref_of_edge(&q->b[i], j), *code = AT_LINE;
              }
            }
        }
    }
  return any;
}
int sheet_at(Doc *d, const Sheet *s, int view_, const Ref *r, int code, V2 *o) {      /* where a picked place is on the paper */
  const DView *w = &s->v[view_];
  Mesh *m;
  const Edge *e;
  V3 p;
  if (!dim_edge(s->own ? s->own : d, r, &m, &e)) return 0;
  if (code == AT_LINE) p = e->mid;
  else if (!edge_at(m, e, code, &w->f, v3(0, 0, 0), &p)) return 0;
  *o = PAPER(p);
  return 1;
}
/* the dimension that two picks and the place of the number ask for; b may be NULL */
int sheet_dim(Doc *d, const Sheet *s, int view_, const Ref *a, int ca, const Ref *b, int cb, double x, double y, Dim *o) {
  const DView *w = &s->v[view_];
  Mesh *m, *n;
  const Edge *e, *f = NULL;
  memset(o, 0, sizeof *o);
  if (s->own) d = s->own;
  o->view = view_, o->x = x - w->cx, o->y = y - w->cy, o->a = *a, o->ca = ca;
  if (!dim_edge(d, a, &m, &e)) return 0;
  if (b) {
    o->b = *b, o->cb = cb;
    if (!dim_edge(d, b, &n, &f)) return 0;
    if (ca == AT_LINE && e->circle) ca = o->ca = AT_MID;
    if (cb == AT_LINE && f->circle) cb = o->cb = AT_MID;
    if (ca == AT_LINE && cb == AT_LINE) {
      V3 p = vnorm(vsub(m->v[e->v[e->n - 1]], m->v[e->v[0]])), q = vnorm(vsub(n->v[f->v[f->n - 1]], n->v[f->v[0]]));
      o->ca = AT_LOW;
      if (vlen(vcross(p, q)) > 1e-6) {
        o->kind = DM_ANGLE;
        return 1;
      }
      o->cb = AT_FOOT;
    }
    else if (ca == AT_LINE) o->a = *b, o->ca = cb, o->b = *a, o->cb = AT_FOOT;
    else if (cb == AT_LINE) o->cb = AT_FOOT;
  }
  else if (e->circle && (ca == AT_LINE || ca == AT_MID)) {
    o->ca = AT_MID;
    o->kind = e->closed || flat_on(e, &w->f) ? DM_DIA : DM_RAD;
    return 1;
  }
  else if (e->circle && (e->closed || ca >= AT_LEFT)) {
    o->ca = AT_MID, o->kind = DM_DIA;
    return 1;
  }
  else if (ca == AT_LINE) o->ca = AT_LOW, o->b = *a, o->cb = AT_HIGH;
  else return 0;
  {
    V3 p, q;
    V2 A, B_, lo, hi;
    if (!dim_edge(d, &o->a, &m, &e) || !dim_edge(d, &o->b, &n, &f) || !edge_at(m, e, o->ca, &w->f, v3(0, 0, 0), &p) || !edge_at(n, f, o->cb, &w->f, p, &q)) return 0;
    A = PAPER(p), B_ = PAPER(q);
    lo = v2(fmin(A.x, B_.x), fmin(A.y, B_.y)), hi = v2(fmax(A.x, B_.x), fmax(A.y, B_.y));
    if (hi.y - lo.y < .01) o->kind = DM_H;
    else if (hi.x - lo.x < .01) o->kind = DM_V;
    else if (x >= lo.x && x <= hi.x && (y < lo.y || y > hi.y)) o->kind = DM_H;
    else if (y >= lo.y && y <= hi.y && (x < lo.x || x > hi.x)) o->kind = DM_V;
    else o->kind = DM_LINE;
    return hypot(A.x - B_.x, A.y - B_.y) > .01;
  }
}
static void out_svg(const Sheet *s, Buf *o) {
  int i;
  buf_fmt(o, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%gmm\" height=\"%gmm\" viewBox=\"0 0 %g %g\">\n<rect width=\"%g\" height=\"%g\" fill=\"#ffffff\"/>\n<g fill=\"none\" stroke=\"#000000\" stroke-linecap=\"round\">\n", s->w, s->h, s->w, s->h, s->w, s->h);
  for (i = 0; i < s->nl; i++) {
    const DLine *l = &s->l[i];
    buf_fmt(o, "<path d=\"M%.3f %.3fL%.3f %.3f", l->x0, s->h - l->y0, l->x1, s->h - l->y1);
    while (i + 1 < s->nl && s->l[i + 1].w == l->w && s->l[i + 1].dash == l->dash && fabs(s->l[i + 1].x0 - s->l[i].x1) < 1e-6 && fabs(s->l[i + 1].y0 - s->l[i].y1) < 1e-6) i++, buf_fmt(o, "L%.3f %.3f", s->l[i].x1, s->h - s->l[i].y1);
    buf_fmt(o, "\" stroke-width=\"%g\"%s/>\n", l->w, l->dash == 2 ? " stroke-dasharray=\"6 1 1 1\"" : l->dash ? " stroke-dasharray=\"1.6 0.9\"" : "");
  }
  buf_str(o, "</g>\n<g font-family=\"Helvetica,Arial,'Noto Sans CJK JP','Yu Gothic',sans-serif\" fill=\"#000000\">\n");
  for (i = 0; i < s->nt; i++) {
    const DText *t = &s->t[i];
    buf_fmt(o, "<text x=\"%.3f\" y=\"%.3f\" font-size=\"%g\"%s", t->x, s->h - t->y, t->size, t->mid ? " text-anchor=\"middle\"" : "");
    if (t->turn) buf_fmt(o, " transform=\"rotate(%.4g %.3f %.3f)\"", -t->turn, t->x, s->h - t->y);
    buf_str(o, ">");
    xml_esc(o, t->s);
    buf_str(o, "</text>\n");
  }
  buf_str(o, "</g>\n</svg>\n");
}
static void out_pdf(const Sheet *s, Buf *o) {
  Buf c = {0};
  size_t at[9];
  int i, dash = -1;
  double w = -1, k = 72 / 25.4;
  buf_fmt(&c, "%.6f 0 0 %.6f 0 0 cm 1 J 1 j\n", k, k);
  for (i = 0; i < s->nl; i++) {
    const DLine *l = &s->l[i];
    if (l->w != w) buf_fmt(&c, "%g w\n", w = l->w);
    if (l->dash != dash) buf_str(&c, (dash = l->dash) == 2 ? "[6 1 1 1] 0 d\n" : dash ? "[1.6 0.9] 0 d\n" : "[] 0 d\n");
    buf_fmt(&c, "%.3f %.3f m %.3f %.3f l", l->x0, l->y0, l->x1, l->y1);
    while (i + 1 < s->nl && s->l[i + 1].w == w && s->l[i + 1].dash == dash && fabs(s->l[i + 1].x0 - s->l[i].x1) < 1e-6 && fabs(s->l[i + 1].y0 - s->l[i].y1) < 1e-6) i++, buf_fmt(&c, " %.3f %.3f l", s->l[i].x1, s->l[i].y1);
    buf_str(&c, " S\n");
  }
  for (i = 0; i < s->nt; i++) {
    const DText *t = &s->t[i];
    const char *p = t->s;
    double cs = cos(t->turn * DEG), sn = sin_deg(t->turn), x = t->x, y = t->y, tw = tx_w(t->s, t->size);
    if (t->mid) x -= cs * tw / 2, y -= sn * tw / 2;
    while (*p) {                                             /* runs of Latin and of Japanese letters */
      const char *q = p, *r;
      int wide = 0, cp, first = 1;
      char run[200];
      while (*(r = q)) {
        cp = u8_get(&q);
        if (first) wide = cp > 255, first = 0;
        else if ((cp > 255) != wide) break;
        r = q;
      }
      snprintf(run, sizeof run, "%.*s", (int)(r - p), p);
      buf_fmt(&c, "BT /F%d %g Tf %.5f %.5f %.5f %.5f %.3f %.3f Tm ", wide + 1, t->size, cs, sn, -sn, cs, x, y);
      if (wide) {
        q = run;
        buf_str(&c, "<");
        while ((cp = u8_get(&q))) if (cp < 0x10000) buf_fmt(&c, "%04X", cp);
          else buf_fmt(&c, "%04X%04X", 0xD800 + ((cp - 0x10000) >> 10), 0xDC00 + ((cp - 0x10000) & 1023));
        buf_str(&c, "> Tj ET\n");
      }
      else {
        q = run;
        buf_str(&c, "(");
        while ((cp = u8_get(&q))) if (strchr("()\\", cp)) buf_fmt(&c, "\\%c", cp);
          else buf_fmt(&c, cp < 32 ? " " : cp < 127 ? "%c" : "\\%03o", cp);
        buf_str(&c, ") Tj ET\n");
      }
      tw = tx_w(run, t->size);
      x += cs * tw, y += sn * tw;
      p = r;
    }
  }
  buf_str(o, "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n");
#define OBJ(i, ...) do { at[i] = o->n; buf_fmt(o, "%d 0 obj\n", i); buf_fmt(o, __VA_ARGS__); buf_str(o, "\nendobj\n"); } while (0)
  OBJ(1, "<</Type/Catalog/Pages 2 0 R>>");
  OBJ(2, "<</Type/Pages/Kids[3 0 R]/Count 1>>");
  OBJ(3, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %.3f %.3f]/Contents 4 0 R/Resources<</Font<</F1 5 0 R/F2 6 0 R>>>>>>", s->w * k, s->h * k);
  at[4] = o->n;
  buf_fmt(o, "4 0 obj\n<</Length %zu>>\nstream\n", c.n);
  buf_add(o, c.p, c.n);
  buf_str(o, "\nendstream\nendobj\n");
  OBJ(5, "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>");
  OBJ(6, "<</Type/Font/Subtype/Type0/BaseFont/HeiseiKakuGo-W5/Encoding/UniJIS-UTF16-H/DescendantFonts[7 0 R]>>");
  OBJ(7, "<</Type/Font/Subtype/CIDFontType0/BaseFont/HeiseiKakuGo-W5/CIDSystemInfo<</Registry(Adobe)/Ordering(Japan1)/Supplement 5>>/FontDescriptor 8 0 R/DW 1000>>");
  OBJ(8, "<</Type/FontDescriptor/FontName/HeiseiKakuGo-W5/Flags 4/FontBBox[-92 -250 1010 922]/ItalicAngle 0/Ascent 752/Descent -221/CapHeight 737/StemV 114>>");
  w = (double)o->n;
  buf_str(o, "xref\n0 9\n0000000000 65535 f \n");
  for (i = 1; i < 9; i++) buf_fmt(o, "%010zu 00000 n \n", at[i]);
  buf_fmt(o, "trailer\n<</Size 9/Root 1 0 R>>\nstartxref\n%.0f\n%%%%EOF\n", w);
  free(c.p);
}
static void out_sheet_dxf(const Sheet *s, Buf *o) {
  static const char *const lay[] = { "OUTLINE", "HIDDEN", "CENTER", "DIMENSION" }, *const lt[] = { "CONTINUOUS", "HIDDEN", "CENTER", "CONTINUOUS" };
  static const int col[] = { 7, 8, 1, 3 };
  int i;
  buf_fmt(o, "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1009\n9\n$EXTMIN\n10\n0.0\n20\n0.0\n9\n$EXTMAX\n10\n%g\n20\n%g\n0\nENDSEC\n0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nLTYPE\n70\n3\n", s->w, s->h);
  buf_str(o, "0\nLTYPE\n2\nCONTINUOUS\n70\n0\n3\nSolid\n72\n65\n73\n0\n40\n0.0\n0\nLTYPE\n2\nHIDDEN\n70\n0\n3\n- - -\n72\n65\n73\n2\n40\n2.5\n49\n1.6\n49\n-0.9\n0\nLTYPE\n2\nCENTER\n70\n0\n3\n-- - --\n72\n65\n73\n4\n40\n9.0\n49\n6.0\n49\n-1.0\n49\n1.0\n49\n-1.0\n0\nENDTAB\n0\nTABLE\n2\nLAYER\n70\n4\n");
  for (i = 0; i < 4; i++) buf_fmt(o, "0\nLAYER\n2\n%s\n70\n0\n62\n%d\n6\n%s\n", lay[i], col[i], lt[i]);
  buf_str(o, "0\nENDTAB\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n");
  for (i = 0; i < s->nl; i++) buf_fmt(o, "0\nLINE\n8\n%s\n10\n%.4f\n20\n%.4f\n11\n%.4f\n21\n%.4f\n", lay[s->l[i].dim ? 3 : s->l[i].dash], s->l[i].x0, s->l[i].y0, s->l[i].x1, s->l[i].y1);
  for (i = 0; i < s->nt; i++) {
    const DText *t = &s->t[i];
    const char *p = t->s;
    int c;
    double w = t->mid ? tx_w(t->s, t->size) / 2 : 0;
    buf_fmt(o, "0\nTEXT\n8\nDIMENSION\n10\n%.4f\n20\n%.4f\n40\n%g\n50\n%.4g\n1\n", t->x - w * cos(t->turn * DEG), t->y - w * sin(t->turn * DEG), t->size * .8, t->turn);
    while ((c = u8_get(&p))) if (c == 0xD8) buf_str(o, "%%c");
      else if (c == 0xB0) buf_str(o, "%%d");
      else buf_fmt(o, c < 32 ? " " : c < 127 ? "%c" : "\\U+%04X", c);
    buf_str(o, "\n");
  }
  buf_str(o, "0\nENDSEC\n0\nEOF\n");
}
unsigned char *sheet_ink(const Sheet *s, double k, double ox, double oy, int w, int H) {        /* how black each point is: k to a mm, ox, oy: where the paper begins */
  int i, x, y;
  double P = oy + s->h * k;
  unsigned char *o = xalloc((size_t)w * (size_t)H + 1);
#define INK(x, y, a) do { int X_ = (x), Y_ = (y); double a_ = (a); if (X_ >= 0 && Y_ >= 0 && X_ < w && Y_ < H) o[Y_ * w + X_] = (unsigned char)(255 - (255 - o[Y_ * w + X_]) * (1 - a_)); } while (0)
  for (i = 0; i < s->nl; i++) {
    const DLine *l = &s->l[i];
    double ax = ox + l->x0 * k, ay = P - l->y0 * k, dx = ox + l->x1 * k - ax, dy = P - l->y1 * k - ay, len = hypot(dx, dy), r = fmax(l->w * k, .9) / 2;
    int xa = (int)floor(fmin(ax, ax + dx) - r - 1), xb = (int)ceil(fmax(ax, ax + dx) + r + 1), ya = (int)floor(fmin(ay, ay + dy) - r - 1), yb = (int)ceil(fmax(ay, ay + dy) + r + 1);
    for (y = MAX(ya, 0); y <= MIN(yb, H - 1); y++) {
      int xs = xa, xe = xb;
      if (fabs(dy) > 1e-9 && len > 12) {                     /* only near the line */
        double t0 = (y + .5 - ay - r - 2) / dy, t1 = (y + .5 - ay + r + 2) / dy, u = CLAMP(fmin(t0, t1), 0, 1), v = CLAMP(fmax(t0, t1), 0, 1);
        xs = MAX(xs, (int)floor(ax + fmin(u * dx, v * dx) - r - 2)), xe = MIN(xe, (int)ceil(ax + fmax(u * dx, v * dx) + r + 2));
      }
      for (x = MAX(xs, 0); x <= MIN(xe, w - 1); x++) {
        double t = len > 0 ? CLAMP(((x + .5 - ax) * dx + (y + .5 - ay) * dy) / (len * len), 0, 1) : 0, e = hypot(ax + dx * t - x - .5, ay + dy * t - y - .5), a = CLAMP(r + .5 - e, 0, 1), m = t * len / k;
        if (l->dash == 1 && fmod(m, 2.5) > 1.6) continue;
        if (l->dash == 2 && (m = fmod(m, 9)) > 6 && !(m > 7 && m < 8)) continue;
        if (a > 0) INK(x, y, a);
      }
    }
  }
  for (i = 0; i < s->nt; i++) {
    const DText *t = &s->t[i];
    const char *p = t->s;
    double c = cos(t->turn * DEG), n = sin(t->turn * DEG), pen = 0, tw = 0;
    float px = (float)(t->size * k), adv;
    int cp, gw, gh, gx, gy, pass;
    if (px < 1.5f || ox + t->x * k < -3000 || ox + t->x * k > w + 3000 || P - t->y * k < -3000 || P - t->y * k > H + 3000) continue;
    for (pass = 0; pass < 2; pass++) {
      p = t->s;
      if (pass && t->mid) pen = -tw / 2;
      while ((cp = u8_get(&p))) {
        unsigned char *g = glyph(cp, px, &gw, &gh, &gx, &gy, &adv);
        if (!pass) tw += adv;
        else {
          double X = ox + t->x * k + pen * c, Y = P - t->y * k - pen * n;
          for (y = 0; g && y < gh; y++) for (x = 0; x < gw; x++) if (g[y * gw + x]) {
                double u = gx + x, v = gy + y;
                INK((int)round(X + u * c + v * n), (int)round(Y - u * n + v * c), g[y * gw + x] / 255.);
              }
          pen += adv;
        }
        free(g);
      }
    }
  }
  return o;
}
unsigned char *sheet_picture(const Sheet *s, int w, int *h) {/* rgb */
  int i, H = *h = (int)round(s->h * w / s->w);
  unsigned char *a = sheet_ink(s, w / s->w, 0, 0, w, H), *o = xalloc((size_t)(w * H) * 3);
  for (i = 0; i < w * H; i++) o[i * 3] = o[i * 3 + 1] = o[i * 3 + 2] = (unsigned char)(255 - a[i]);
  free(a);
  return o;
}
/* ── pictures ──────────────────────────────────────────────────────── */
V3 picture_from = { 1, -1.35, .95 };
static void png_put(Buf *o, const unsigned char *rgb, int w, int h) {
  size_t n;
  uint8_t *p = png_pack(rgb, w, h, 3, &n);
  if (p) buf_add(o, p, n);
  free(p);
}
unsigned char *doc_picture(Doc *d, int w, int h, V3 from, uint32_t body) {
  enum { SS = 2 };
  const State *s = doc_state(d);
  int W = w * SS, H = h * SS, i, j, k, x, y;
  float *z = xalloc(sizeof *z * (size_t)(W * H));
  unsigned char *c = xalloc((size_t)(W * H) * 3), *o = xalloc((size_t)(w * h) * 3);
  double lx = 1e300, hx = -1e300, ly = 1e300, hy = -1e300, sc = 1;
  Frame f = {0};
  f.z = vnorm(from);
  f.x = fabs(f.z.z) > .999 ? v3(1, 0, 0) : vnorm(vcross(v3(0, 0, 1), f.z));
  f.y = vcross(f.z, f.x);
  const V3 light = vnorm(vadd(vadd(f.z, vmul(f.y, .7)), vmul(f.x, -.35)));
  for (i = 0; i < W * H; i++) z[i] = -1e30f;
  for (y = 0; y < H; y++) for (x = 0; x < W; x++) for (k = 0; k < 3; k++) c[(y * W + x) * 3 + k] = (unsigned char)(250 - 22 * y / H + (k == 2) * 3);
  for (i = 0; i < s->n; i++) if (wanted(d, &s->b[i], body)) for (j = 0; j < s->b[i].m->nv; j++) {
        V2 p = fr_uv(&f, s->b[i].m->v[j]);
        lx = fmin(lx, p.x), hx = fmax(hx, p.x), ly = fmin(ly, p.y), hy = fmax(hy, p.y);
      }
  if (hx > lx) {
    sc = fmin(W * .86 / fmax(hx - lx, 1e-9), H * .86 / fmax(hy - ly, 1e-9));
    f.o = vadd(vmul(f.x, (lx + hx) / 2), vmul(f.y, (ly + hy) / 2));
  }
#define TO(p) v3(W / 2. + vdot(vsub(p, f.o), f.x) * sc, H / 2. - vdot(vsub(p, f.o), f.y) * sc, vdot(vsub(p, f.o), f.z) * sc)
  for (i = 0; i < s->n; i++) if (wanted(d, &s->b[i], body)) {
      Mesh *m = s->b[i].m;
      const Topo *t = mesh_topo(m);
      uint32_t col = doc_look(d, s->b[i].id)->color;
      for (j = 0; j < m->nt; j++) {
        V3 a = TO(m->v[m->t[j].v[0]]), b = TO(m->v[m->t[j].v[1]]), e = TO(m->v[m->t[j].v[2]]);
        double ar = (b.x - a.x) * (e.y - a.y) - (e.x - a.x) * (b.y - a.y);
        const float *nn = t->nrm + j * 9;
        int x0 = (int)fmax(floor(fmin(a.x, fmin(b.x, e.x))), 0), x1 = (int)fmin(ceil(fmax(a.x, fmax(b.x, e.x))), W - 1), y0 = (int)fmax(floor(fmin(a.y, fmin(b.y, e.y))), 0), y1 = (int)fmin(ceil(fmax(a.y, fmax(b.y, e.y))), H - 1);
        if (fabs(ar) < 1e-12) continue;
        for (y = y0; y <= y1; y++) {
          double py = y + .5, lo = x0, hi = x1, g[3][2];
          for (k = 0; k < 2; k++) {                          /* the part of the row that is inside, and a little more */
            double px = (k ? x1 : x0) + .5;
            g[0][k] = ((b.x - px) * (e.y - py) - (e.x - px) * (b.y - py)) / ar, g[1][k] = ((e.x - px) * (a.y - py) - (a.x - px) * (e.y - py)) / ar, g[2][k] = 1 - g[0][k] - g[1][k];
          }
          for (k = 0; k < 3; k++) {
            double at = x0 + (x1 - x0) * (g[k][0] / (g[k][0] - g[k][1]));
            if (g[k][0] < -1e-9 && g[k][1] < -1e-9) hi = -1;
            else if (g[k][0] < 0 && g[k][1] > 0) lo = fmax(lo, floor(at) - 1);
            else if (g[k][0] > 0 && g[k][1] < 0) hi = fmin(hi, ceil(at) + 1);
          }
          for (x = (int)lo; x <= (int)hi; x++) {
            double px = x + .5, u = ((b.x - px) * (e.y - py) - (e.x - px) * (b.y - py)) / ar, v = ((e.x - px) * (a.y - py) - (a.x - px) * (e.y - py)) / ar, q = 1 - u - v, dep, li;
            V3 n;
            if (u < 0 || v < 0 || q < 0) continue;
            dep = u * a.z + v * b.z + q * e.z;
            if (dep <= z[y * W + x]) continue;
            z[y * W + x] = (float)dep;
            n = vnorm(v3(u * nn[0] + v * nn[3] + q * nn[6], u * nn[1] + v * nn[4] + q * nn[7], u * nn[2] + v * nn[5] + q * nn[8]));
            li = .42 + .4 * fmax(vdot(n, light), 0) + .24 * fabs(vdot(n, f.z));
            for (k = 0; k < 3; k++) c[(y * W + x) * 3 + k] = (unsigned char)fmin((col >> (16 - 8 * k) & 255) * li, 255);
          }
        }
      }
    }
  for (i = 0; i < s->n; i++) if (wanted(d, &s->b[i], body)) {
      Mesh *m = s->b[i].m;
      const Topo *t = m->topo;
      for (j = 0; j < t->ne; j++) if (!t->e[j].smooth) for (k = 0; k + 1 < t->e[j].n; k++) {
            V3 a = TO(m->v[t->e[j].v[k]]), b = TO(m->v[t->e[j].v[k + 1]]);
            int n = (int)ceil(hypot(b.x - a.x, b.y - a.y)) + 1, q;
            for (q = 0; q <= n; q++) {
              V3 p = vmix(a, b, (double)q / n);
              for (y = -1; y <= 1; y++) for (x = -1; x <= 1; x++) {
                  int X = (int)floor(p.x) + x, Y = (int)floor(p.y) + y;
                  if (X < 0 || Y < 0 || X >= W || Y >= H || p.z + 3 < z[Y * W + X]) continue;
                  c[(Y * W + X) * 3] = 34, c[(Y * W + X) * 3 + 1] = 40, c[(Y * W + X) * 3 + 2] = 50;
                }
            }
          }
    }
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (k = 0; k < 3; k++) {
        int a = 0;
        for (i = 0; i < SS; i++) for (j = 0; j < SS; j++) a += c[((y * SS + i) * W + x * SS + j) * 3 + k];
        o[(y * w + x) * 3 + k] = (unsigned char)(a / (SS * SS));
      }
  free(z);
  free(c);
  return o;
}
int doc_export(Doc *d, const char *path, uint32_t body, char *err, size_t cap_) {
  Buf o = {0};
  const State *s = doc_state(d);
  int i, any = 0, ok = 1, fine = 0;
  *err = 0;
  for (i = 0; i < s->n; i++) any |= wanted(d, &s->b[i], body) && s->b[i].m->nt;
  if (ext_is(path, "bcad")) return doc_save(d, path, err, cap_);
  if (ext_is(path, "dxf") && !(export_drawing && any)) {
    if (!out_dxf(d, body, &o)) snprintf(err, cap_, _("There is no sketch to export"));
  }
  else if (!any) snprintf(err, cap_, _("There is no body to export"));
  else if (mesh_format(path, 1) >= 0) {
    cats_scene q;
    doc_scene(d, body, &q);
    if (q.err) snprintf(err, cap_, _("Out of memory"));
    else mesh_save(path, &q, err, cap_);
    cats_scene_free(&q);
    return !*err;
  }
  else if (ext_is(path, "step") || ext_is(path, "stp")) fine = out_step(d, body, &o);
  else if (ext_is(path, "png") && !export_drawing) {
    unsigned char *p = doc_picture(d, 1000, 750, picture_from, body);
    png_put(&o, p, 1000, 750);
    free(p);
  }
  else if (ext_is(path, "svg") || ext_is(path, "pdf") || ext_is(path, "dxf") || ext_is(path, "png")) {
    Sheet h = {0};
    sheet_make(d, body, &h);
    if (ext_is(path, "svg")) out_svg(&h, &o);
    else if (ext_is(path, "pdf")) out_pdf(&h, &o);
    else if (ext_is(path, "dxf")) out_sheet_dxf(&h, &o);
    else {
      int ph, pw = MIN((int)(h.w * 6), 3600);
      unsigned char *p = sheet_picture(&h, pw, &ph);
      png_put(&o, p, pw, ph);
      free(p);
    }
    sheet_free(&h);
  }
  else snprintf(err, cap_, _("These can be written: step stl 3mf obj glb gltf fbx dae blend ply off svg pdf png dxf bcad"));
  if (!*err && !(ok = file_write(path, o.p, o.n))) snprintf(err, cap_, _("Cannot write %s"), path);
  free(o.p);
  if (!*err && fine) return snprintf(err, cap_, _("Finely divided bodies written as triangles (STEP AP242) instead of faces: %d"), fine), 1;
  return !*err;
}

/* ── import ────────────────────────────────────────────────────────── */
static Mesh *mesh_faces(TB *b) {                             /* find the faces: flat pieces, and round ones split where the angle is sharp */
  Mesh *m;
  HMap h;
  int i, k, *u, ng = 0;
  V3 *nn, *gn;
  char *flat;
  tb_s(b, surf(SF_FREE, 0, 0, v3(0, 0, 0), v3(0, 0, 1), 0));
  m = tb_mesh(b, 0);
  if (!m->open && mesh_vol(m) < 0) for (i = 0; i < m->nt; i++) k = m->t[i].v[1], m->t[i].v[1] = m->t[i].v[2], m->t[i].v[2] = k;
  h = edge_map(m);
  for (i = 0; i < m->nt; i++) ng = MAX(ng, m->t[i].g + 1);
  u = xalloc(sizeof(int) * (size_t)(ng + 1));
  nn = xalloc(sizeof *nn * (size_t)(ng + 1));
  gn = xalloc(sizeof *gn * (size_t)(ng + 1));
  flat = xalloc((size_t)ng + 1);
  for (i = 0; i < ng; i++) u[i] = i, flat[i] = 1;
  for (i = 0; i < m->nt; i++) nn[m->t[i].g] = vadd(nn[m->t[i].g], tri_cross(m, i)), gn[m->t[i].g] = m->v[m->t[i].v[0]];
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      int o = hm_get(&h, ekey(m->t[i].v[(k + 1) % 3], m->t[i].v[k])), a = m->t[i].g, g;
      if (o < 0 || (g = m->t[o / 3].g) == a) continue;
      if (vdot(vnorm(nn[a]), vnorm(nn[g])) > .92 && uf_find(u, a) != uf_find(u, g)) {
        double A = vlen(nn[a]), G = vlen(nn[g]);
        if (vdot(vnorm(nn[a]), vnorm(nn[g])) < .9999 && (A > 40 * G || G > 40 * A)) continue;      /* a large flat next to a round one */
        flat[uf_find(u, g)] = 0;
        flat[uf_find(u, a)] = 0;
        u[uf_find(u, g)] = uf_find(u, a);
        flat[uf_find(u, a)] = 0;
      }
    }
  free(m->s);
  m->s = NULL;
  m->ns = 0;
  {
    int *id = xalloc(sizeof(int) * (size_t)(ng + 1));
    for (i = 0; i < m->nt; i++) {
      int g = uf_find(u, m->t[i].g);
      if (!id[g]) {
        Surf x = surf(flat[g] ? SF_PLANE : SF_FREE, 0, m->ns, gn[g], vnorm(nn[g]), 0);
        PUSH(m->s, m->ns, x);
        id[g] = m->ns;
      }
      m->t[i].s = id[g] - 1;
    }
    free(id);
  }
  free(h.h);
  free(u);
  free(nn);
  free(gn);
  free(flat);
  mesh_close(m);
  mesh_groups(m);
  return m;
}
static void dxf_seg(Sketch *s, const int *q, double bulge) {
  V2 a = spt(s, q[0]), b = spt(s, q[1]), c;
  int p[3];
  double l = hypot(b.x - a.x, b.y - a.y), h;
  if (l < 1e-9) return;
  if (fabs(bulge) < 1e-9) {
    sk_ent(s, E_LINE, 2, q, 0);
    return;
  }
  h = (1 - bulge * bulge) / (4 * bulge);                     /* centre: to the left of the chord */
  c = v2((a.x + b.x) / 2 - (b.y - a.y) * h, (a.y + b.y) / 2 + (b.x - a.x) * h);
  p[0] = sk_pt(s, c.x, c.y), p[1] = q[bulge < 0], p[2] = q[bulge > 0];
  sk_ent(s, E_ARC, 3, p, 0);
}
static int import_dxf(Sketch *s, const char *t) {
  int code, n = 0, k, first = -1, last = -1, closed = 0, vert = 0;
  double v[80] = {0}, px = 0, py = 0, bulge = 0;
  char kind[32] = "", line[256];
  int inent = 0, was = 0;
#define NEXT() (t = *(t + strcspn(t, "\n")) ? t + strcspn(t, "\n") + 1 : t + strlen(t))
#define DSEG(x, y) do { int p_ = sk_pt(s, x, y); if (last >= 0) { int q_[2]; q_[0] = last, q_[1] = p_; dxf_seg(s, q_, bulge); n++; } else first = p_; last = p_; } while (0)
  while (*t) {
    code = atoi(t);
    NEXT();
    snprintf(line, sizeof line, "%.*s", (int)MIN(strcspn(t, "\r\n"), sizeof line - 1), t);
    NEXT();
    if (code == 0) {
      if (inent) {
        int p[3];
        double a, b;
        if (!strcmp(kind, "LINE") && hypot(v[11] - v[10], v[21] - v[20]) > 1e-9) p[0] = sk_pt(s, v[10], v[20]), p[1] = sk_pt(s, v[11], v[21]), sk_ent(s, E_LINE, 2, p, 0), n++;
        if (!strcmp(kind, "CIRCLE") && v[40] > 0) p[0] = sk_pt(s, v[10], v[20]), sk_ent(s, E_CIRCLE, 1, p, v[40]), n++;
        if (!strcmp(kind, "POINT")) p[0] = sk_pt(s, v[10], v[20]), sk_ent(s, E_POINT, 1, p, 0), n++;
        if (!strcmp(kind, "ARC") && v[40] > 0) {
          a = v[50] * DEG, b = v[51] * DEG;
          p[0] = sk_pt(s, v[10], v[20]), p[1] = sk_pt(s, v[10] + v[40] * cos(a), v[20] + v[40] * sin(a)), p[2] = sk_pt(s, v[10] + v[40] * cos(b), v[20] + v[40] * sin(b));
          sk_ent(s, E_ARC, 3, p, 0), n++;
        }
        if (!strcmp(kind, "VERTEX")) {
          DSEG(v[10], v[20]);
          bulge = v[42];
        }
        if (!strcmp(kind, "LWPOLYLINE") && vert) {
          DSEG(px, py);
          bulge = v[42];
        }
        if ((!strcmp(kind, "LWPOLYLINE") || !strcmp(kind, "SEQEND") || !strcmp(line, "SEQEND")) && strcmp(kind, "POLYLINE")) {
          if (closed && first >= 0 && last != first) {
            int q[2];
            q[0] = last, q[1] = first;
            dxf_seg(s, q, bulge);
            n++;
          }
          first = last = -1, closed = 0, bulge = 0;
        }
      }
      snprintf(kind, sizeof kind, "%.31s", line);
      memset(v, 0, sizeof v);
      vert = 0;
      if (!strcmp(kind, "ENDSEC")) inent = 0;
      if (!strcmp(kind, "POLYLINE") || !strcmp(kind, "LWPOLYLINE")) first = last = -1, closed = 0, bulge = 0;
      was = 1;
      continue;
    }
    if (code == 2 && was && !strcmp(kind, "SECTION")) inent = !strcmp(line, "ENTITIES");
    was = 0;
    if (code < 0 || code >= 80) continue;
    if (!strcmp(kind, "LWPOLYLINE") && code == 10) {
      if (vert) {
        DSEG(px, py);
        bulge = v[42];
        v[42] = 0;
      }
      vert = 1;
      px = atof(line);
    }
    if (!strcmp(kind, "LWPOLYLINE") && code == 20) py = atof(line);
    if ((!strcmp(kind, "LWPOLYLINE") || !strcmp(kind, "POLYLINE")) && code == 70) closed = atoi(line) & 1;
    v[code] = atof(line);
  }
  for (k = 0; k < s->np; k++) {                              /* ends that meet become one point */
    int j, e, q;
    if (s->p[k].dead) continue;
    for (j = k + 1; j < s->np; j++) if (!s->p[j].dead && hypot(s->p[j].x - s->p[k].x, s->p[j].y - s->p[k].y) < 1e-5) {
        for (e = 0; e < s->ne; e++) for (q = 0; q < s->e[e].n; q++) if (s->e[e].p[q] == j) s->e[e].p[q] = k;
        s->p[j].dead = 1;
      }
  }
  return n;
}
/* sketch: the feature a dxf goes into, or -1 for a new one */
/* ── STEP (ISO 10303-21): solids with their faces, and where an assembly puts them ── */
typedef struct { char t; double n; const char *s; int len, kid, next; } SN;     /* # reference, n number, ' string, . word, ( list, N record NAME(...), $ nothing */
typedef struct {
  SN *n;
  int nn, maxid, *at;                                        /* at[id]: the record */
  const char *p;
  double unit, angle;                                        /* millimetres and radians */
} Step;
static int sn_new(Step *S, char t) {
  SN x = { t, 0, NULL, 0, -1, -1 };
  PUSH(S->n, S->nn, x);
  return S->nn - 1;
}
static void sn_ws(Step *S) {
  for (;;) {
    while (isspace((unsigned char)*S->p)) S->p++;
    if (S->p[0] != '/' || S->p[1] != '*') return;
    S->p = strstr(S->p, "*/");
    S->p = S->p ? S->p + 2 : "";
  }
}
static int sn_val(Step *S, int deep) {
  int k, last = -1, c;
  sn_ws(S);
  if (deep > 60) return -1;
  c = *S->p;
  if (c == '#') {
    k = sn_new(S, '#');
    S->n[k].n = strtol(S->p + 1, (char **)&S->p, 10);
    return k;
  }
  if (c == '\'') {
    k = sn_new(S, '\'');
    S->n[k].s = ++S->p;
    while (*S->p && (*S->p != '\'' || S->p[1] == '\'')) S->p += *S->p == '\'' ? 2 : 1;
    S->n[k].len = (int)(S->p - S->n[k].s);
    if (*S->p) S->p++;
    return k;
  }
  if (c == '.' && isalpha((unsigned char)S->p[1])) {
    k = sn_new(S, '.');
    S->n[k].s = ++S->p;
    while (*S->p && *S->p != '.') S->p++;
    S->n[k].len = (int)(S->p - S->n[k].s);
    if (*S->p) S->p++;
    return k;
  }
  if (c == '-' || c == '+' || c == '.' || isdigit(c)) {
    k = sn_new(S, 'n');
    {
      char *e;
      S->n[k].n = strtod(S->p, &e);
      S->p = e > S->p ? e : S->p + 1;
    }
    return k;
  }
  if (c == '"') {
    k = sn_new(S, '$');
    for (S->p++; *S->p && *S->p != '"'; S->p++) continue;
    if (*S->p) S->p++;
    return k;
  }
  if (c == '(' || isalpha(c) || c == '_') {
    k = sn_new(S, c == '(' ? '(' : 'N');
    if (c != '(') {
      S->n[k].s = S->p;
      while (isalnum((unsigned char)*S->p) || *S->p == '_') S->p++;
      S->n[k].len = (int)(S->p - S->n[k].s);
      sn_ws(S);
      if (*S->p != '(') return k;
    }
    S->p++;
    for (;;) {
      int v;
      sn_ws(S);
      if (*S->p == ',') {
        S->p++;
        continue;
      }
      if (!*S->p || *S->p == ')' || *S->p == ';') break;
      if ((v = sn_val(S, deep + 1)) < 0) return -1;
      if (last < 0) S->n[k].kid = v;
      else S->n[last].next = v;
      last = v;
    }
    if (*S->p == ')') S->p++;
    return k;
  }
  if (!c) return -1;
  S->p++;                                                    /* $ and * */
  return sn_new(S, '$');
}
static int sn_is(const Step *S, int k, const char *w) {
  return k >= 0 && (int)strlen(w) == S->n[k].len && !strncmp(S->n[k].s, w, (size_t)S->n[k].len);
}
static int sn_arg(const Step *S, int k, int i) {
  if (k < 0) return -1;
  for (k = S->n[k].kid; k >= 0 && i--; k = S->n[k].next) continue;
  return k;
}
static int sn_len(const Step *S, int k) {
  int n = 0;
  if (k >= 0) for (k = S->n[k].kid; k >= 0; k = S->n[k].next) n++;
  return n;
}
static int sn_id(const Step *S, int k) {
  return k >= 0 && S->n[k].t == '#' && S->n[k].n > 0 && S->n[k].n <= S->maxid ? (int)S->n[k].n : 0;
}
static double sn_num(const Step *S, int k) {
  if (k >= 0 && S->n[k].t == 'N') k = S->n[k].kid;           /* LENGTH_MEASURE(1.) */
  return k >= 0 && S->n[k].t == 'n' && isfinite(S->n[k].n) ? S->n[k].n : 0;
}
static int sn_rec(const Step *S, int id, const char *w) {    /* the record of that name; also inside a complex one */
  int k = id > 0 && id <= S->maxid ? S->at[id] : -1;
  if (k < 0) return -1;
  if (S->n[k].t == 'N') return !w || sn_is(S, k, w) ? k : -1;
  for (k = S->n[k].kid; k >= 0; k = S->n[k].next) if (S->n[k].t == 'N' && (!w || sn_is(S, k, w))) return k;
  return -1;
}
static int sn_ref(const Step *S, int k, int i) {
  return sn_id(S, sn_arg(S, k, i));
}
static int sn_yes(const Step *S, int k) {
  return k >= 0 && S->n[k].t == '.' && *S->n[k].s == 'T';
}
static void sn_text(const Step *S, int k, char *o, size_t cap_) {      /* with \X2\ sequences */
  const char *p, *e;
  size_t n = 0;
  if (cap_) *o = 0;
  if (k < 0 || S->n[k].t != '\'') return;
  for (p = S->n[k].s, e = p + S->n[k].len; p < e && n + 5 < cap_; ) {
    if (!strncmp(p, "\\X2\\", 4)) {
      for (p += 4; p + 4 <= e && *p != '\\'; p += 4) {
        char h[5] = { p[0], p[1], p[2], p[3], 0 };
        if (n + 5 < cap_) n += (size_t)u8_put(o + n, (uint32_t)strtoul(h, NULL, 16));
      }
      if (!strncmp(p, "\\X0\\", 4)) p += 4;
      else break;
    }
    else {
      if (*p == '\'' && p + 1 < e && p[1] == '\'') p++;
      o[n++] = *p++;
    }
  }
  o[n] = 0;
}
static V3 st_vec(const Step *S, int id, int len) {           /* a point (scaled) or a direction */
  int k = sn_rec(S, id, NULL), l = sn_arg(S, k, 1);
  V3 p = v3(sn_num(S, sn_arg(S, l, 0)), sn_num(S, sn_arg(S, l, 1)), sn_num(S, sn_arg(S, l, 2)));
  return len ? vmul(p, S->unit) : p;
}
static Frame st_frame(const Step *S, int id) {
  int k = sn_rec(S, id, NULL), z = sn_ref(S, k, 2), x = sn_ref(S, k, 3);
  Frame f;
  V3 q;
  f.o = st_vec(S, sn_ref(S, k, 1), 1);
  f.z = z ? vnorm(st_vec(S, z, 0)) : v3(0, 0, 1);
  if (vlen(f.z) < .5) f.z = v3(0, 0, 1);
  q = x ? st_vec(S, x, 0) : fabs(f.z.x) < .9 ? v3(1, 0, 0) : v3(0, 1, 0);
  q = vmad(q, f.z, -vdot(q, f.z));
  if (vlen(q) < 1e-9) q = frame_of(f.o, f.z).x;
  f.x = vnorm(q);
  f.y = vcross(f.z, f.x);
  return f;
}
enum { CV_LINE, CV_CIRCLE, CV_ELLIPSE, CV_HYPER, CV_PARAB, CV_NURBS, CV_POLY };
typedef struct {
  int kind, deg, n;                                          /* n: control points */
  Frame f;
  double a, b, *kn, *w, t0, t1, per;                         /* per: an edge may run on past the seam */
  V3 *p;
} Curve;
typedef struct {
  int kind, du, dv, nu, nv, tip, swap;                       /* tip: sides that are one point (1 2 at the ends of v, 4 8 of u). SF_...; SF_FREE: spline, or swept from a curve (kind 6, 7) */
  Frame f;
  double r, r2, off, *ku, *kv, *w, u0, u1, v0, v1, pu, pv;        /* pu, pv: periods, 0 when open */
  V3 *p, *grid;
  Curve c;
} Srf;
enum { SW_LINE = 6, SW_TURN };
static int span_of(const double *k, int n, int d, double t) {
  int lo = d, hi = n;
  if (t >= k[n]) {
    for (lo = n - 1; lo > d && k[lo] >= k[lo + 1]; lo--) continue;
    return lo;
  }
  if (t <= k[d]) {
    for (; lo < n - 1 && k[lo + 1] <= k[lo]; lo++) continue;
    return lo;
  }
  while (hi - lo > 1) {
    int m = (lo + hi) / 2;
    if (t < k[m]) hi = m;
    else lo = m;
  }
  return lo;
}
#define DEG_MAX 24
static void basis(const double *k, int s, int d, double t, double *N) {
  double l[DEG_MAX + 1], r[DEG_MAX + 1];
  int i, j;
  N[0] = 1;
  for (j = 1; j <= d; j++) {
    double q = 0;
    l[j] = t - k[s + 1 - j], r[j] = k[s + j] - t;
    for (i = 0; i < j; i++) {
      double x = r[i + 1] + l[j - i], y = x != 0 ? N[i] / x : 0;
      N[i] = q + r[i + 1] * y;
      q = l[j - i] * y;
    }
    N[j] = q;
  }
}
static V3 cv_at(const Curve *c, double t) {
  double N[DEG_MAX + 1], w = 0;
  V3 p = v3(0, 0, 0);
  int i, s;
  if (c->per > 0) while (t > c->t1) t -= c->per;
  switch (c->kind) {
  case CV_LINE: return vmad(c->f.o, c->f.z, t);
  case CV_CIRCLE:
  case CV_ELLIPSE: return vadd(vmad(c->f.o, c->f.x, c->a * cos(t)), vmul(c->f.y, c->b * sin(t)));
  case CV_HYPER: return vadd(vmad(c->f.o, c->f.x, c->a * cosh(t)), vmul(c->f.y, c->b * sinh(t)));
  case CV_PARAB: return vadd(vmad(c->f.o, c->f.x, c->a * t * t), vmul(c->f.y, 2 * c->a * t));
  case CV_POLY:
    i = CLAMP((int)floor(t), 0, c->n - 2);
    return vmix(c->p[i], c->p[i + 1], t - i);
  }
  s = span_of(c->kn, c->n, c->deg, t);
  basis(c->kn, s, c->deg, CLAMP(t, c->t0, c->t1), N);
  for (i = 0; i <= c->deg; i++) {
    double q = N[i] * (c->w ? c->w[s - c->deg + i] : 1);
    p = vmad(p, c->p[s - c->deg + i], q);
    w += q;
  }
  return vmul(p, 1 / w);
}
static double round_the(const Curve *c, double t, int shut) { /* into the range; a closed curve goes on at its other end */
  if (shut && t < c->t0) t += c->t1 - c->t0;
  if (shut && t > c->t1) t -= c->t1 - c->t0;
  return CLAMP(t, c->t0, c->t1);
}
static double cv_near(const Curve *c, V3 p) {                /* the parameter of the closest point */
  V3 d = vsub(p, c->f.o);
  double best = 1e300, t = c->t0, h, x;
  int i, n, shut;
  switch (c->kind) {
  case CV_LINE: return vdot(d, c->f.z);
  case CV_CIRCLE:
  case CV_ELLIPSE: return atan2(vdot(d, c->f.y) / c->b, vdot(d, c->f.x) / c->a);
  case CV_HYPER: return asinh(vdot(d, c->f.y) / c->b);
  case CV_PARAB: return vdot(d, c->f.y) / (2 * c->a);
  }
  n = MIN(MAX(c->n * 4, 32), 2000);
  shut = vdist(cv_at(c, c->t0), cv_at(c, c->t1)) < 1e-5;
  h = (c->t1 - c->t0) / n;
  for (i = 0; i <= n; i++) if ((x = vdist(cv_at(c, c->t0 + h * i), p)) < best) best = x, t = c->t0 + h * i;
  for (h /= 2; h > (c->t1 - c->t0) * 1e-13; h /= 2) for (i = -1; i <= 1; i += 2) {
      double q = round_the(c, t + i * h, shut);
      if ((x = vdist(cv_at(c, q), p)) < best) best = x, t = q, h *= 1.5;
    }
  return t;
}
static double *st_knots(const Step *S, int mult, int kn, int n, int d) {       /* n: control points; NULL when it does not add up */
  double *k = xalloc(sizeof *k * (size_t)(n + d + 2));
  int a = S->n[mult].kid, b = S->n[kn].kid, i = 0, m;
  for (; a >= 0 && b >= 0; a = S->n[a].next, b = S->n[b].next) for (m = (int)S->n[a].n; m-- > 0 && i < n + d + 1; ) k[i++] = S->n[b].n;
  for (m = 1; m < i; m++) if (k[m] < k[m - 1]) i = 0;
  if (i != n + d + 1 || !(k[n] > k[d])) {
    free(k);
    return NULL;
  }
  return k;
}
static double *plain_knots(int n, int d, int form) {         /* 0 bezier or quasi uniform, 1 uniform */
  double *k = xalloc(sizeof *k * (size_t)(n + d + 2));
  int i;
  for (i = 0; i < n + d + 1; i++) k[i] = form ? i - d : CLAMP(i - d, 0, n - d);
  return k;
}
static int st_curve(const Step *S, int id, Curve *c, int deep) {
  static const struct { const char *w; int kind; } q[] = { { "LINE", CV_LINE }, { "CIRCLE", CV_CIRCLE }, { "ELLIPSE", CV_ELLIPSE }, { "HYPERBOLA", CV_HYPER }, { "PARABOLA", CV_PARAB } };
  static const char *const wrap[] = { "SURFACE_CURVE", "SEAM_CURVE", "INTERSECTION_CURVE", "TRIMMED_CURVE" };
  int i, k, l, w;
  memset(c, 0, sizeof *c);
  if (deep > 5) return 0;
  for (i = 0; i < COUNT(wrap); i++) if ((k = sn_rec(S, id, wrap[i])) >= 0) return st_curve(S, sn_ref(S, k, 1), c, deep + 1);
  for (i = 0; i < COUNT(q); i++) if ((k = sn_rec(S, id, q[i].w)) >= 0) {
      c->kind = q[i].kind;
      if (c->kind == CV_LINE) {
        int v = sn_rec(S, sn_ref(S, k, 2), "VECTOR");
        c->f.o = st_vec(S, sn_ref(S, k, 1), 1);
        c->f.z = vnorm(st_vec(S, sn_ref(S, v, 1), 0));
        c->t1 = 1;
        return vlen(c->f.z) > .5;
      }
      c->f = st_frame(S, sn_ref(S, k, 1));
      c->a = c->b = sn_num(S, sn_arg(S, k, 2)) * S->unit;
      if (c->kind == CV_ELLIPSE || c->kind == CV_HYPER) c->b = sn_num(S, sn_arg(S, k, 3)) * S->unit;
      c->t1 = 2 * M_PI;
      return c->a > 0 && c->b > 0;
    }
  if ((k = sn_rec(S, id, "POLYLINE")) >= 0) {
    l = sn_arg(S, k, 1);
    c->kind = CV_POLY;
    for (l = l < 0 ? -1 : S->n[l].kid; l >= 0; l = S->n[l].next) PUSH(c->p, c->n, st_vec(S, sn_id(S, l), 1));
    c->t1 = c->n - 1;
    return c->n > 1;
  }
  c->kind = CV_NURBS;
  if ((k = sn_rec(S, id, "B_SPLINE_CURVE")) >= 0) i = 0;
  else if ((k = sn_rec(S, id, "B_SPLINE_CURVE_WITH_KNOTS")) >= 0 || (k = sn_rec(S, id, "BEZIER_CURVE")) >= 0 || (k = sn_rec(S, id, "QUASI_UNIFORM_CURVE")) >= 0 || (k = sn_rec(S, id, "UNIFORM_CURVE")) >= 0) i = 1;
  else return 0;
  c->deg = (int)sn_num(S, sn_arg(S, k, i));
  l = sn_arg(S, k, i + 1);
  for (w = l < 0 ? -1 : S->n[l].kid; w >= 0; w = S->n[w].next) PUSH(c->p, c->n, st_vec(S, sn_id(S, w), 1));
  if (c->deg < 1 || c->deg > DEG_MAX || c->n <= c->deg) return 0;
  if ((w = sn_rec(S, id, "B_SPLINE_CURVE_WITH_KNOTS")) >= 0) {
    int at = i ? 6 : 0;
    if (sn_arg(S, w, at + 1) >= 0) c->kn = st_knots(S, sn_arg(S, w, at), sn_arg(S, w, at + 1), c->n, c->deg);
  }
  else c->kn = plain_knots(c->n, c->deg, sn_rec(S, id, "UNIFORM_CURVE") >= 0);
  if ((w = sn_rec(S, id, "RATIONAL_B_SPLINE_CURVE")) >= 0) {
    int x = sn_arg(S, w, 0), j;
    c->w = xalloc(sizeof *c->w * (size_t)c->n);
    for (j = 0; j < c->n; j++) if ((c->w[j] = sn_num(S, sn_arg(S, x, j))) <= 0) c->w[j] = 1;
  }
  if (!c->kn) return 0;
  c->t0 = c->kn[c->deg], c->t1 = c->kn[c->n];
  return 1;
}
static void cv_free(Curve *c) {
  free(c->p);
  free(c->kn);
  free(c->w);
}
static void cv_fine(const Curve *c, double a, double b, V3 pa, V3 pb, int deep, V3 **o, int *n) {
  double m = (a + b) / 2;
  V3 p = cv_at(c, m), q = cv_at(c, a + (b - a) * .23);
  V3 d = vsub(pb, pa);
  double l = vdot(d, d), h = l > 0 ? vlen(vcross(vsub(p, pa), d)) / sqrt(l) : vdist(p, pa), h2 = l > 0 ? vlen(vcross(vsub(q, pa), d)) / sqrt(l) : 0;
  if (deep < 14 && fmax(h, h2) > .006) {
    cv_fine(c, a, m, pa, p, deep + 1, o, n);
    PUSH(*o, *n, p);
    cv_fine(c, m, b, p, pb, deep + 1, o, n);
  }
}
/* the points of an edge from its first to its last corner */
static int st_edge(const Step *S, int k, V3 a, V3 b, int closed, V3 **out) {
  Curve c;
  V3 *o = NULL;
  int n = 0, i, m, same = sn_yes(S, sn_arg(S, k, 4));
  PUSH(o, n, a);
  if (st_curve(S, sn_ref(S, k, 3), &c, 0) && c.kind != CV_LINE) {
    double t = cv_near(&c, a), u = cv_near(&c, b);
    if (c.kind == CV_CIRCLE || c.kind == CV_ELLIPSE) {
      double sw = closed ? 2 * M_PI : same ? u - t : t - u;
      while (sw <= 1e-9) sw += 2 * M_PI;
      while (sw > 2 * M_PI + 1e-9) sw -= 2 * M_PI;
      m = MAX((int)ceil(arc_steps(fmax(c.a, c.b)) * sw / (2 * M_PI) - 1e-6), 1);
      for (i = 1; i < m; i++) PUSH(o, n, cv_at(&c, t + (same ? 1 : -1) * sw * i / m));
    }
    else {
      int loop = vdist(cv_at(&c, c.t0), cv_at(&c, c.t1)) < 1e-4 * S->unit + 1e-5;
      double e = (c.t1 - c.t0) * 1e-6, x[2], *k2 = NULL;
      int nk = 0;
      if (c.kind == CV_NURBS || c.kind == CV_POLY) {
        if (closed) t = same ? c.t0 : c.t1, u = same ? c.t1 : c.t0;
        else if (loop && (same ? u <= t : u >= t)) {         /* over the seam */
          double *lo = same ? &u : &t, *hi = same ? &t : &u;
          if (fabs(*lo - c.t0) < e) *lo = c.t1;
          else if (fabs(*hi - c.t1) < e) *hi = c.t0;
          else c.per = c.t1 - c.t0, *lo += c.per;
        }
      }
      x[0] = fmin(t, u), x[1] = fmax(t, u);
      PUSH(k2, nk, x[0]);
      if (c.kind == CV_POLY) for (i = (int)floor(x[0]) + 1; i < x[1]; i++) PUSH(k2, nk, i);
      else if (c.kind == CV_NURBS) {
        for (m = 0; m < (c.per > 0 ? 2 : 1); m++) for (i = c.deg; i <= c.n; i++) if (c.kn[i] + m * c.per > k2[nk - 1] + e && c.kn[i] + m * c.per < x[1] - e) PUSH(k2, nk, c.kn[i] + m * c.per);
      }
      else for (i = 1; i < 8; i++) PUSH(k2, nk, x[0] + (x[1] - x[0]) * i / 8);
      PUSH(k2, nk, x[1]);
      if (t > u) for (i = 0; i < nk / 2; i++) e = k2[i], k2[i] = k2[nk - 1 - i], k2[nk - 1 - i] = e;
      for (i = 0; i + 1 < nk; i++) {
        V3 p = i ? cv_at(&c, k2[i]) : a, q = i + 2 < nk ? cv_at(&c, k2[i + 1]) : b;
        if (i) PUSH(o, n, p);
        if (c.kind != CV_POLY && c.deg != 1) cv_fine(&c, k2[i], k2[i + 1], p, q, 0, &o, &n);
      }
      free(k2);
    }
  }
  cv_free(&c);
  PUSH(o, n, b);
  *out = o;
  return n;
}
static double cv_wrap(const Curve *c, double t, double per) {  /* a closed curve goes on past its seam */
  if (per > 0 && c->kind > CV_ELLIPSE && (t < c->t0 || t > c->t1)) t -= per * floor((t - c->t0) / per);
  return t;
}
static V3 sf_at(const Srf *s, double u, double v) {
  double c, q;
  V3 d;
  if (s->swap) c = u, u = -v, v = c;
  c = cos(u), q = sin(u);
  d = vadd(vmul(s->f.x, c), vmul(s->f.y, q));
  switch (s->kind) {
  case SF_PLANE: return fr_pt(&s->f, u, v);
  case SF_CYL: return vmad(vmad(s->f.o, d, s->r), s->f.z, v);
  case SF_CONE: return vmad(vmad(s->f.o, d, s->r + v * tan(s->r2)), s->f.z, v);
  case SF_SPHERE: return vmad(vmad(s->f.o, d, s->r * cos(v)), s->f.z, s->r * sin(v));
  case SF_TORUS: return vmad(vmad(s->f.o, d, s->r + s->r2 * cos(v)), s->f.z, s->r2 * sin(v));
  case SW_LINE: return vmad(cv_at(&s->c, cv_wrap(&s->c, u, s->pu)), s->f.z, v);
  case SW_TURN: {
    V3 p = cv_at(&s->c, cv_wrap(&s->c, v, s->pv)), w = vsub(p, s->f.o), z = vmul(s->f.z, vdot(w, s->f.z)), x = vsub(w, z);
    return vadd(vadd(s->f.o, z), vadd(vmul(x, c), vmul(vcross(s->f.z, x), q)));
  }
  }
  {
    double M[DEG_MAX + 1], N[DEG_MAX + 1], w = 0;
    int a, b, i, j;
    V3 p = v3(0, 0, 0);
    if (s->pu > 0) while (u < s->u0 - 1e-12) u += s->pu;
    if (s->pu > 0) while (u > s->u1 + 1e-12) u -= s->pu;
    if (s->pv > 0) while (v < s->v0 - 1e-12) v += s->pv;
    if (s->pv > 0) while (v > s->v1 + 1e-12) v -= s->pv;
    u = CLAMP(u, s->u0, s->u1), v = CLAMP(v, s->v0, s->v1);
    a = span_of(s->ku, s->nu, s->du, u), b = span_of(s->kv, s->nv, s->dv, v);
    basis(s->ku, a, s->du, u, M), basis(s->kv, b, s->dv, v, N);
    for (i = 0; i <= s->du; i++) for (j = 0; j <= s->dv; j++) {
        int k = (a - s->du + i) * s->nv + b - s->dv + j;
        double x = M[i] * N[j] * (s->w ? s->w[k] : 1);
        p = vmad(p, s->p[k], x);
        w += x;
      }
    p = vmul(p, 1 / w);
    if (s->off != 0) {                                       /* out along the normal */
      Srf q = *s;
      double hu = (s->u1 - s->u0) * 1e-5, hv = (s->v1 - s->v0) * 1e-5;
      V3 z;
      q.off = 0, q.swap = 0;
      for (i = 0; i < 2; i++) {                              /* at a tip: a little inside */
        double a0 = CLAMP(u, s->u0 + hu * (1 + i * 9), s->u1 - hu * (1 + i * 9)), b0 = CLAMP(v, s->v0 + hv * (1 + i * 9), s->v1 - hv * (1 + i * 9));
        z = vcross(vsub(sf_at(&q, a0 + hu, b0), sf_at(&q, a0 - hu, b0)), vsub(sf_at(&q, a0, b0 + hv), sf_at(&q, a0, b0 - hv)));
        if (vlen(z) > 1e-18) break;
      }
      p = vmad(p, vnorm(z), s->off);
    }
    return p;
  }
}
#define GRID 24
static V2 sf_near(Srf *s, V3 p, const V2 *guess) {           /* without swap */
  V3 d = vsub(p, s->f.o);
  double x = vdot(d, s->f.x), y = vdot(d, s->f.y), z = vdot(d, s->f.z), rho = hypot(x, y);
  switch (s->kind) {
  case SF_PLANE: return v2(x, y);
  case SF_CYL:
  case SF_CONE: return v2(atan2(y, x), z);
  case SF_SPHERE: return v2(atan2(y, x), atan2(z, rho));
  case SF_TORUS: return v2(atan2(y, x), atan2(z, rho - s->r));
  case SW_LINE: {
    double best = 1e300, t = s->c.t0, h = (s->c.t1 - s->c.t0) / 200;     /* seen along the direction */
    int i;
#define OFF(t) vlen(vcross(vsub(p, cv_at(&s->c, t)), s->f.z))
    if (s->c.kind == CV_LINE) {
      V3 a = vcross(s->c.f.z, s->f.z);
      t = vdot(vcross(vsub(p, s->c.f.o), s->f.z), a) / fmax(vdot(a, a), 1e-30);
    }
    else {
      for (i = 0; i <= 200; i++) if (OFF(s->c.t0 + h * i) < best) best = OFF(t = s->c.t0 + h * i);
      for (h /= 2; h > (s->c.t1 - s->c.t0) * 1e-12; h /= 2) for (i = -1; i <= 1; i += 2) {
          double q = round_the(&s->c, t + i * h, s->pu > 0);
          if (OFF(q) < best) best = OFF(q), t = q, h *= 1.5;
        }
    }
    return v2(t, vdot(vsub(p, cv_at(&s->c, t)), s->f.z));
  }
  case SW_TURN: {
    double best = 1e300, t = s->c.t0, e, h, lo = s->c.t0, hi = s->c.t1, a;
    int i;
    V3 q, w;
#define RZ(t) (w = vsub(cv_at(&s->c, t), s->f.o), hypot(vlen(vmad(w, s->f.z, -vdot(w, s->f.z))) - rho, vdot(w, s->f.z) - z))
    if (s->c.kind == CV_LINE) t = vdot(s->c.f.z, s->f.z), t = fabs(t) > 1e-6 ? (z - vdot(vsub(s->c.f.o, s->f.o), s->f.z)) / t : 0, lo = t - 1e3, hi = t + 1e3;
    else if (s->c.kind == CV_CIRCLE || s->c.kind == CV_ELLIPSE) lo = 0, hi = 2 * M_PI;
    if (s->c.kind != CV_LINE || fabs(vdot(s->c.f.z, s->f.z)) <= 1e-6) {
      for (h = (hi - lo) / 200, i = 0; i <= 200; i++) if ((e = RZ(lo + h * i)) < best) best = e, t = lo + h * i;
      for (h /= 2; h > (hi - lo) * 1e-12; h /= 2) for (i = -1; i <= 1; i += 2) {
          double k = t + i * h;
          if (s->c.kind > CV_ELLIPSE) k = round_the(&s->c, k, s->pv > 0);
          if ((e = RZ(k)) < best) best = e, t = k, h *= 1.5;
        }
    }
    q = vsub(cv_at(&s->c, t), s->f.o);
    a = atan2(y, x) - atan2(vdot(q, s->f.y), vdot(q, s->f.x));
    return v2(remainder(a, 2 * M_PI), t);
  }
  }
  {
    double U = s->u1 - s->u0, V = s->v1 - s->v0, best = 1e300, h, e, u = s->u0, v = s->v0;
    int i, j, pass;
    for (pass = guess ? 0 : 1; pass < 2; pass++) {
      if (!pass) u = guess->x, v = guess->y;
      else {
        int gu = MAX(GRID, s->nu * 2), gv = MAX(GRID, s->nv * 2);
        gu = MIN(gu, 160), gv = MIN(gv, 160);
        if (!s->grid) {
          s->grid = xalloc(sizeof(V3) * (size_t)((gu + 1) * (gv + 1)));
          for (i = 0; i <= gu; i++) for (j = 0; j <= gv; j++) s->grid[i * (gv + 1) + j] = sf_at(s, s->u0 + U * i / gu, s->v0 + V * j / gv);
        }
        for (best = 1e300, i = 0; i <= gu; i++) for (j = 0; j <= gv; j++) if ((e = vdist(s->grid[i * (gv + 1) + j], p)) < best) best = e, u = s->u0 + U * i / gu, v = s->v0 + V * j / gv;
      }
      for (i = 0; i < 40; i++) {                             /* Gauss-Newton */
        double du = U * 1e-6, dv = V * 1e-6, su = u + du > s->u1 && !s->pu ? -1 : 1, sv = v + dv > s->v1 && !s->pv ? -1 : 1, A, B, C, X, Y, D, a, b;
        V3 q = sf_at(s, u, v), Su = vmul(vsub(sf_at(s, u + su * du, v), q), su / du), Sv = vmul(vsub(sf_at(s, u, v + sv * dv), q), sv / dv), r = vsub(p, q);
        A = vdot(Su, Su), B = vdot(Su, Sv), C = vdot(Sv, Sv), X = vdot(Su, r), Y = vdot(Sv, r);
        D = A * C - B * B;
        if (D < 1e-14 * A * C || A * C == 0) a = A > 0 ? X / A : 0, b = C > 0 ? Y / C : 0;
        else a = (X * C - Y * B) / D, b = (Y * A - X * B) / D;
        for (h = 1; h > 1e-4; h /= 2) {
          double nu = u + a * h, nv = v + b * h;
          if (!s->pu) nu = CLAMP(nu, s->u0, s->u1);
          if (!s->pv) nv = CLAMP(nv, s->v0, s->v1);
          if (vdist(sf_at(s, nu, nv), p) <= vlen(r)) {
            a = nu - u, b = nv - v, u = nu, v = nv;
            break;
          }
        }
        if (h <= 1e-4 || fabs(a) + fabs(b) < 1e-11 * (U + V)) break;
      }
      best = vdist(sf_at(s, u, v), p);
      if (best < 2e-3) break;
    }
    return v2(u, v);
  }
}
static int st_surface(const Step *S, int id, Srf *s) {
  static const struct { const char *w; int kind; } q[] = { { "PLANE", SF_PLANE }, { "CYLINDRICAL_SURFACE", SF_CYL }, { "CONICAL_SURFACE", SF_CONE }, { "SPHERICAL_SURFACE", SF_SPHERE }, { "TOROIDAL_SURFACE", SF_TORUS }, { "DEGENERATE_TOROIDAL_SURFACE", SF_TORUS } };
  int i, k, l, a, w;
  memset(s, 0, sizeof *s);
  if ((k = sn_rec(S, id, "RECTANGULAR_TRIMMED_SURFACE")) >= 0 || (k = sn_rec(S, id, "CURVE_BOUNDED_SURFACE")) >= 0) return st_surface(S, sn_ref(S, k, 1), s);
  for (i = 0; i < COUNT(q); i++) if ((k = sn_rec(S, id, q[i].w)) >= 0) {
      s->kind = q[i].kind;
      s->f = st_frame(S, sn_ref(S, k, 1));
      s->r = sn_num(S, sn_arg(S, k, 2)) * S->unit;
      s->r2 = s->kind == SF_CONE ? sn_num(S, sn_arg(S, k, 3)) * S->angle : sn_num(S, sn_arg(S, k, 3)) * S->unit;
      if (s->kind != SF_PLANE) s->pu = 2 * M_PI;
      if (s->kind == SF_TORUS) s->pv = 2 * M_PI;
      return s->kind == SF_PLANE || s->r > 0 || (s->kind == SF_CONE && s->r2 != 0);
    }
  if ((k = sn_rec(S, id, "SURFACE_OF_LINEAR_EXTRUSION")) >= 0) {
    int v = sn_rec(S, sn_ref(S, k, 2), "VECTOR");
    s->kind = SW_LINE;
    if (!st_curve(S, sn_ref(S, k, 1), &s->c, 0)) return 0;
    s->f = frame_of(v3(0, 0, 0), vnorm(st_vec(S, sn_ref(S, v, 1), 0)));
    if (s->c.kind == CV_CIRCLE || s->c.kind == CV_ELLIPSE) s->pu = 2 * M_PI;
    else if (s->c.kind != CV_LINE && vdist(cv_at(&s->c, s->c.t0), cv_at(&s->c, s->c.t1)) < 1e-5) s->pu = s->c.t1 - s->c.t0;
    return vlen(s->f.z) > .5;
  }
  if ((k = sn_rec(S, id, "SURFACE_OF_REVOLUTION")) >= 0) {
    int x = sn_rec(S, sn_ref(S, k, 2), NULL);
    s->kind = SW_TURN;
    if (!st_curve(S, sn_ref(S, k, 1), &s->c, 0)) return 0;
    s->f = frame_of(st_vec(S, sn_ref(S, x, 1), 1), sn_ref(S, x, 2) ? vnorm(st_vec(S, sn_ref(S, x, 2), 0)) : v3(0, 0, 1));
    s->pu = 2 * M_PI;
    if (s->c.kind == CV_CIRCLE || s->c.kind == CV_ELLIPSE) s->pv = 2 * M_PI;
    else if (s->c.kind != CV_LINE && vdist(cv_at(&s->c, s->c.t0), cv_at(&s->c, s->c.t1)) < 1e-5) s->pv = s->c.t1 - s->c.t0;
    return vlen(s->f.z) > .5;
  }
  if ((k = sn_rec(S, id, "OFFSET_SURFACE")) >= 0) {
    double d = sn_num(S, sn_arg(S, k, 2)) * S->unit;
    static int deep;
    if (deep > 4) return 0;
    deep++;
    i = st_surface(S, sn_ref(S, k, 1), s);
    deep--;
    if (!i) return 0;
    if (s->kind == SF_PLANE) s->f.o = vmad(s->f.o, s->f.z, d);
    else if (s->kind == SF_CYL || s->kind == SF_SPHERE) s->r += d;
    else if (s->kind == SF_TORUS) s->r2 += d;
    else if (s->kind == SF_CONE) s->f.o = vmad(s->f.o, s->f.z, -d * sin(s->r2)), s->r += d * cos(s->r2);
    else if (s->kind == SF_FREE) s->off += d;
    else return 0;
    return s->kind == SF_PLANE || s->kind == SF_FREE || s->r > 0;
  }
  s->kind = SF_FREE;
  if ((k = sn_rec(S, id, "B_SPLINE_SURFACE")) >= 0) a = 0;
  else if ((k = sn_rec(S, id, "B_SPLINE_SURFACE_WITH_KNOTS")) >= 0 || (k = sn_rec(S, id, "BEZIER_SURFACE")) >= 0 || (k = sn_rec(S, id, "QUASI_UNIFORM_SURFACE")) >= 0 || (k = sn_rec(S, id, "UNIFORM_SURFACE")) >= 0) a = 1;
  else return 0;
  s->du = (int)sn_num(S, sn_arg(S, k, a)), s->dv = (int)sn_num(S, sn_arg(S, k, a + 1));
  l = sn_arg(S, k, a + 2);
  s->nu = sn_len(S, l);
  {
    int n = 0;
    for (l = l < 0 ? -1 : S->n[l].kid; l >= 0; l = S->n[l].next) {
      if (s->nv && sn_len(S, l) != s->nv) return 0;
      s->nv = sn_len(S, l);
      for (w = S->n[l].kid; w >= 0; w = S->n[w].next) PUSH(s->p, n, st_vec(S, sn_id(S, w), 1));
    }
  }
  if (s->du < 1 || s->dv < 1 || s->du > DEG_MAX || s->dv > DEG_MAX || s->nu <= s->du || s->nv <= s->dv) return 0;
  if ((w = sn_rec(S, id, "B_SPLINE_SURFACE_WITH_KNOTS")) >= 0) {
    int at = a ? 8 : 0;
    if (sn_arg(S, w, at + 3) < 0) return 0;
    s->ku = st_knots(S, sn_arg(S, w, at), sn_arg(S, w, at + 2), s->nu, s->du);
    s->kv = st_knots(S, sn_arg(S, w, at + 1), sn_arg(S, w, at + 3), s->nv, s->dv);
  }
  else s->ku = plain_knots(s->nu, s->du, sn_rec(S, id, "UNIFORM_SURFACE") >= 0), s->kv = plain_knots(s->nv, s->dv, sn_rec(S, id, "UNIFORM_SURFACE") >= 0);
  if (!s->ku || !s->kv) return 0;
  if ((w = sn_rec(S, id, "RATIONAL_B_SPLINE_SURFACE")) >= 0) {
    int x = sn_arg(S, w, 0), n = 0, y;
    for (x = x < 0 ? -1 : S->n[x].kid; x >= 0; x = S->n[x].next) for (y = S->n[x].kid; y >= 0; y = S->n[y].next) PUSH(s->w, n, sn_num(S, y) > 0 ? sn_num(S, y) : 1);
    if (n != s->nu * s->nv) return 0;
  }
  s->u0 = s->ku[s->du], s->u1 = s->ku[s->nu], s->v0 = s->kv[s->dv], s->v1 = s->kv[s->nv];
  {
    int same = 1, side = 1;
    double span = 0;
    for (i = 0; i <= 8; i++) {
      double u = s->u0 + (s->u1 - s->u0) * i / 8, v = s->v0 + (s->v1 - s->v0) * i / 8;
      if (vdist(sf_at(s, s->u0, v), sf_at(s, s->u1, v)) > 1e-5) same = 0;
      if (vdist(sf_at(s, u, s->v0), sf_at(s, u, s->v1)) > 1e-5) side = 0;
      span = fmax(span, vdist(sf_at(s, u, v), sf_at(s, s->u0, s->v0)));
    }
    if (same) s->pu = s->u1 - s->u0;
    if (side) s->pv = s->v1 - s->v0;
    for (s->tip = 15, i = 0; i <= 8; i++) {
      double u = s->u0 + (s->u1 - s->u0) * i / 8, v = s->v0 + (s->v1 - s->v0) * i / 8;
      if (vdist(sf_at(s, u, s->v0), sf_at(s, s->u0, s->v0)) > 1e-6) s->tip &= ~1;
      if (vdist(sf_at(s, u, s->v1), sf_at(s, s->u0, s->v1)) > 1e-6) s->tip &= ~2;
      if (vdist(sf_at(s, s->u0, v), sf_at(s, s->u0, s->v0)) > 1e-6) s->tip &= ~4;
      if (vdist(sf_at(s, s->u1, v), sf_at(s, s->u1, s->v0)) > 1e-6) s->tip &= ~8;
    }
    return span > 0;
  }
}
static void sf_free(Srf *s) {
  cv_free(&s->c);
  free(s->p), free(s->ku), free(s->kv), free(s->w), free(s->grid);
}

/* triangles over a trimmed surface: the outline cut into ears, then points added until the surface is met */
typedef struct { int v[3], n[3]; } CT;                       /* n[i]: across the side from corner i to the next, -1 at the outline */
typedef struct { V2 *p; int *id, np; CT *t; int nt; double su, sv; } Net;
static double turn3(const Net *N, int a, int b, int c) {
  const V2 *p = N->p;
  return ((p[b].x - p[a].x) * (p[c].y - p[a].y) - (p[c].x - p[a].x) * (p[b].y - p[a].y)) * N->su * N->sv;
}
static int side_to(const CT *t, int o) {
  return t->n[0] == o ? 0 : t->n[1] == o ? 1 : t->n[2] == o ? 2 : -1;
}
static void net_legal(Net *N, int *q, int nq) {              /* q: triangle * 3 + side; Delaunay by flipping */
  int guard = 0, lim = N->nt * 20 + 1000;
  while (nq && guard++ < lim) {
    int e = q[--nq], t = e / 3, i = e % 3, o = N->t[t].n[i], j, a, b, c, d;
    double ax, ay, bx, by, cx, cy, det;
    if (o < 0 || (j = side_to(&N->t[o], t)) < 0) continue;
    a = N->t[t].v[i], b = N->t[t].v[(i + 1) % 3], c = N->t[t].v[(i + 2) % 3], d = N->t[o].v[(j + 2) % 3];
    if (c == d) continue;
    ax = (N->p[a].x - N->p[d].x) * N->su, ay = (N->p[a].y - N->p[d].y) * N->sv;
    bx = (N->p[b].x - N->p[d].x) * N->su, by = (N->p[b].y - N->p[d].y) * N->sv;
    cx = (N->p[c].x - N->p[d].x) * N->su, cy = (N->p[c].y - N->p[d].y) * N->sv;
    det = (ax * ax + ay * ay) * (bx * cy - cx * by) - (bx * bx + by * by) * (ax * cy - cx * ay) + (cx * cx + cy * cy) * (ax * by - bx * ay);
    if (det <= 1e-9 * (ax * ax + ay * ay + bx * bx + by * by) * (cx * cx + cy * cy)) continue;
    if (turn3(N, a, d, c) <= 1e-12 || turn3(N, d, b, c) <= 1e-12) continue;
    {
      int n1 = N->t[t].n[(i + 1) % 3], n2 = N->t[t].n[(i + 2) % 3], m1 = N->t[o].n[(j + 1) % 3], m2 = N->t[o].n[(j + 2) % 3], k;     /* bc, ca, ad, db */
      N->t[t] = (CT) { { a, d, c }, { m1, o, n2 } };
      N->t[o] = (CT) { { d, b, c }, { m2, n1, t } };
      if (m1 >= 0 && (k = side_to(&N->t[m1], o)) >= 0) N->t[m1].n[k] = t;
      if (n1 >= 0 && (k = side_to(&N->t[n1], t)) >= 0) N->t[n1].n[k] = o;
      if (nq + 4 < 60000) q[nq++] = t * 3, q[nq++] = t * 3 + 2, q[nq++] = o * 3, q[nq++] = o * 3 + 1;
    }
  }
}
static int net_pt(Net *N, V2 p, int id) {
  int n = N->np;
  PUSH(N->p, n, p);
  PUSH(N->id, N->np, id);
  return N->np - 1;
}
static void net_split(Net *N, int t, int i, int m, int *q) { /* corner m in the middle of side i */
  int o = N->t[t].n[i], j = side_to(&N->t[o], t), a = N->t[t].v[i], b = N->t[t].v[(i + 1) % 3], c = N->t[t].v[(i + 2) % 3], d = N->t[o].v[(j + 2) % 3];
  int bc = N->t[t].n[(i + 1) % 3], ca = N->t[t].n[(i + 2) % 3], ad = N->t[o].n[(j + 1) % 3], db = N->t[o].n[(j + 2) % 3], x = N->nt, y = N->nt + 1, k;
  CT z = { { 0, 0, 0 }, { -1, -1, -1 } };
  PUSH(N->t, N->nt, z);
  PUSH(N->t, N->nt, z);
  N->t[t] = (CT) { { a, m, c }, { o, x, ca } };
  N->t[x] = (CT) { { m, b, c }, { y, bc, t } };
  N->t[o] = (CT) { { m, a, d }, { t, ad, y } };
  N->t[y] = (CT) { { b, m, d }, { x, o, db } };
  if (bc >= 0 && (k = side_to(&N->t[bc], t)) >= 0) N->t[bc].n[k] = x;
  if (db >= 0 && (k = side_to(&N->t[db], o)) >= 0) N->t[db].n[k] = y;
  k = 0;
  q[k++] = t * 3 + 2, q[k++] = x * 3 + 1, q[k++] = o * 3 + 1, q[k++] = y * 3 + 2;
  net_legal(N, q, k);
}
static int seg_cross(V2 a, V2 b, V2 c, V2 d) {
#define SIDE(a, b, c) (((b).x - (a).x) * ((c).y - (a).y) - ((b).y - (a).y) * ((c).x - (a).x))
  double s = SIDE(a, b, c), t = SIDE(a, b, d), u = SIDE(c, d, a), v = SIDE(c, d, b);
  return ((s > 0) != (t > 0)) && ((u > 0) != (v > 0));
}
typedef struct { V2 *p; int *id, n, wind, seam; } ULoop;      /* wind: runs once around; seam: there and back along a cut */
static void ul_add(ULoop *l, V2 p, int id) {
  int n = l->n;
  PUSH(l->p, n, p);
  PUSH(l->id, l->n, id);
}
static double ul_area(const ULoop *l) {
  double a = 0;
  int i;
  for (i = 0; i < l->n; i++) {
    V2 p = l->p[i], q = l->p[(i + 1) % l->n];
    a += p.x * q.y - q.x * p.y;
  }
  return a / 2;
}
static int ul_in(const ULoop *l, V2 p) {
  int i, in = 0;
  for (i = 0; i < l->n; i++) {
    V2 a = l->p[i], b = l->p[(i + 1) % l->n];
    if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x)) in = !in;
  }
  return in;
}
static int ul_hits(const ULoop *h, int n, V2 a, V2 b, double per) {    /* does a cut run through a hole? */
  int i, j, k;
  for (i = 0; i < n; i++) for (k = -2; k <= 2; k++) for (j = 0; j < h[i].n; j++) {
        V2 c = h[i].p[j], d = h[i].p[(j + 1) % h[i].n];
        c.x += k * per, d.x += k * per;
        if (seg_cross(a, b, c, d)) return 1;
      }
  return 0;
}
/* points on the surface between two corners, for both banks of a cut */
static void seam(const Srf *s, TB *b, V2 p, V2 q, V2 **o, int **id, int *n) {
  int i, k, m = 1;
  *o = NULL, *id = NULL, *n = 0;
  if (s->kind != SF_CYL && s->kind != SF_CONE && s->kind != SW_LINE) m = 24;
  else if (fabs(p.x - q.x) > 1e-9) m = MAX((int)(fabs(p.x - q.x) * 24 / 3), 2);
  for (i = 1; i < m; i++) {
    V2 u = v2(p.x + (q.x - p.x) * i / m, p.y + (q.y - p.y) * i / m);
    k = *n;
    PUSH(*o, k, u);
    PUSH(*id, *n, tb_v(b, sf_at(s, u.x, u.y)));
  }
}
static double tip_at(const Srf *s, double dir, int *has) {   /* where the parallels shrink to a point, going that way */
  *has = 1;
  if (s->swap && s->tip & (dir > 0 ? 4 : 8)) return dir > 0 ? -s->u0 : -s->u1;
  if (!s->swap) {
    if (s->kind == SF_SPHERE) return dir > 0 ? M_PI / 2 : -M_PI / 2;
    if (s->kind == SF_CONE) return -s->r / tan(s->r2);
    if (s->kind == SF_FREE && s->tip & (dir > 0 ? 2 : 1)) return dir > 0 ? s->v1 : s->v0;
    if (s->kind == SW_TURN && s->c.kind != CV_LINE) return dir > 0 ? s->c.t1 : s->c.t0;
    if (s->kind == SW_TURN) {                                /* a line that meets the axis */
      V3 a = vsub(s->c.f.o, s->f.o), w = vmad(a, s->f.z, -vdot(a, s->f.z)), v = vmad(s->c.f.z, s->f.z, -vdot(s->c.f.z, s->f.z));
      if (vdot(v, v) > 1e-20) return -vdot(w, v) / vdot(v, v);
    }
  }
  *has = 0;
  return 0;
}
static int st_face(const Step *S, int id, TB *b, int *const *ev, const int *en, const HMap *eh, int sub, uint32_t feat) {
  int k = sn_rec(S, id, "ADVANCED_FACE"), sense, l, nl = 0, i, j, nw = 0, no = 0, sf, ok = 0, *ln = NULL, first, big;
  Srf s;
  ULoop *L = NULL, out = {0}, *H = NULL;
  Net N = {0};
  double tol = .008, per;
  int (*tri)[3] = NULL, *Q = NULL, pass;
  if (k < 0) k = sn_rec(S, id, "FACE_SURFACE");
  if (k < 0) return 0;
  sense = sn_yes(S, sn_arg(S, k, 3));
  if (!st_surface(S, sn_ref(S, k, 2), &s)) goto done;
  l = sn_arg(S, k, 1);
  for (l = l < 0 ? -1 : S->n[l].kid; l >= 0; l = S->n[l].next) {       /* the loops in the plane of the parameters */
    int bd = sn_rec(S, sn_id(S, l), NULL), el = sn_ref(S, bd, 1), fw = sn_yes(S, sn_arg(S, bd, 2)) == sense, r = sn_rec(S, el, "EDGE_LOOP"), e, *v = NULL, n = 0, was = 0, ec0 = 0, tip = -1;
    ULoop u = {0};
    if (r >= 0) {
      e = sn_arg(S, r, 1);
      for (e = e < 0 ? -1 : S->n[e].kid; e >= 0; e = S->n[e].next) {
        int oe = sn_rec(S, sn_id(S, e), "ORIENTED_EDGE"), ec = oe >= 0 ? sn_ref(S, oe, 3) : sn_id(S, e), f = oe < 0 || sn_yes(S, sn_arg(S, oe, 4)), x = hm_get(eh, (uint64_t)ec);
        if (x < 0) {
          free(v);
          goto done;
        }
        if (ec == was) tip = ev[x][f ? 0 : en[x] - 1];
        if (!n) ec0 = ec;
        was = ec;
        for (i = 0; i + 1 < en[x]; i++) PUSH(v, n, ev[x][f ? i : en[x] - 1 - i]);
      }
      if (was == ec0) tip = -1;
    }
    else if ((r = sn_rec(S, el, "POLY_LOOP")) >= 0) {
      e = sn_arg(S, r, 1);
      for (e = e < 0 ? -1 : S->n[e].kid; e >= 0; e = S->n[e].next) PUSH(v, n, tb_v(b, st_vec(S, sn_id(S, e), 1)));
    }
    if (n < 2) {                                             /* a vertex loop: the tip of a cone, or a whole ball */
      free(v);
      continue;
    }
    if (!fw) for (i = 0; i < n / 2; i++) j = v[i], v[i] = v[n - 1 - i], v[n - 1 - i] = j;
    for (i = 1; tip >= 0 && i < n; i++) if (v[i] == tip) {   /* there and back along one edge: begin at its end, or the turn around the tip gets lost */
        int *q = xalloc(sizeof(int) * (size_t)n);
        for (j = 0; j < n; j++) q[j] = v[(i + j) % n];
        free(v);
        v = q;
        break;
      }
    {
      V2 prev = { 0, 0 }, at = { 0, 0 };
      int started = 0, hole = -1, way = 0;                   /* way 1: any u will do there, 2: any v */
      for (i = 0; i < n; i++) {
        V3 p = b->v[v[i]];
        V2 q = sf_near(&s, p, started ? &prev : NULL);
        int pole = (s.kind == SF_SPHERE && fabs(fabs(q.y) - M_PI / 2) < 1e-5) || (s.kind == SF_CONE && fabs(s.r + q.y * tan(s.r2)) < 1e-6) || (s.kind == SW_TURN && vlen(vcross(vsub(p, s.f.o), s.f.z)) < 1e-6);
        if (s.tip & 3) for (j = 0; j < 2; j++) if (s.tip >> j & 1 && vdist(p, sf_at(&s, s.u0, j ? s.v1 : s.v0)) < 1e-5) pole = 1, q.y = j ? s.v1 : s.v0;
        if (s.tip & 12) for (j = 0; j < 2; j++) if (s.tip >> (j + 2) & 1 && vdist(p, sf_at(&s, j ? s.u1 : s.u0, s.v0)) < 1e-5) pole = 2, q.x = j ? s.u1 : s.u0;
        if (started) {
          if (s.pu > 0 && pole != 2) q.x += s.pu * round((prev.x - q.x) / s.pu);
          if (s.pv > 0 && pole != 1) q.y += s.pv * round((prev.y - q.y) / s.pv);
        }
        if (pole) {                                          /* no angle there: that of its neighbours */
          hole = i, way = pole, at = q;
          if (started) ul_add(&u, pole == 1 ? v2(prev.x, q.y) : v2(q.x, prev.y), v[i]);
        }
        else {
          if (hole >= 0) ul_add(&u, way == 1 ? v2(q.x, at.y) : v2(at.x, q.y), v[hole]);
          hole = -1;
          ul_add(&u, q, v[i]);
          prev = q;
          started = 1;
        }
      }
      if (u.n > 1 && hole >= 0) {                            /* it ended at the tip */
        V2 q = u.p[0];
        if (way == 1) ul_add(&u, v2(q.x + (s.pu > 0 ? s.pu * round((prev.x - q.x) / s.pu) : 0), at.y), v[hole]);
        else ul_add(&u, v2(at.x, q.y + (s.pv > 0 ? s.pv * round((prev.y - q.y) / s.pv) : 0)), v[hole]);
      }
      for (i = 0; u.n > 2 && i < u.n; ) {                    /* there and back on the same way */
        int a = (i + u.n - 1) % u.n, c = (i + 1) % u.n, w;
        if (u.id[a] != u.id[c] || hypot(u.p[a].x - u.p[c].x, u.p[a].y - u.p[c].y) > 1e-7 * (1 + fabs(u.p[a].x) + fabs(u.p[a].y))) {
          i++;
          continue;
        }
        for (w = MAX(i, c); w < u.n - 1; w++) u.p[w] = u.p[w + 1], u.id[w] = u.id[w + 1];
        for (w = MIN(i, c); w < u.n - 2; w++) u.p[w] = u.p[w + 1], u.id[w] = u.id[w + 1];
        u.n -= 2;
        i = MAX(i - 2, 0);
      }
      if (u.n < 3) u.n = 0;
      if (u.n) {
        V2 q = u.p[0], e2 = u.p[u.n - 1];
        double x = s.pu > 0 ? round((e2.x - q.x) / s.pu) : 0, y = s.pv > 0 ? round((e2.y - q.y) / s.pv) : 0;
        u.wind = x ? (x > 0 ? 1 : -1) : y ? (y > 0 ? 2 : -2) : 0;
        if (s.pu > 0 || s.pv > 0) {
          HMap h = hm_new(u.n);
          for (i = 0; i < u.n && !u.seam; i++) {
            if ((j = hm_get(&h, (uint64_t)u.id[i])) >= 0 && hypot(u.p[i].x - u.p[j].x, u.p[i].y - u.p[j].y) > .9 * fmin(s.pu > 0 ? s.pu : 1e300, s.pv > 0 ? s.pv : 1e300)) u.seam = 1;
            hm_put(&h, (uint64_t)u.id[i], i);
          }
          free(h.h);
        }
      }
    }
    free(v);
    if (u.n) PUSH(L, nl, u);
    else free(u.p), free(u.id);
  }
  for (i = 0; i < nl; i++) if (abs(L[i].wind) == 2) break;
  if (i < nl) {                                              /* around the other way: turn the parameters by a right angle */
    s.swap = 1;
    for (i = 0; i < nl; i++) {
      for (j = 0; j < L[i].n; j++) L[i].p[j] = v2(L[i].p[j].y, -L[i].p[j].x);
      L[i].wind = abs(L[i].wind) == 2 ? L[i].wind / 2 : 0;
    }
  }
  per = s.swap ? s.pv : s.pu;
  {
    double hv = s.swap ? s.pu : s.pv;
    int w[2] = { -1, -1 }, dummy;
    for (i = 0; i < nl; i++) if (L[i].wind) {
        nw++;
        w[L[i].wind > 0 ? 0 : 1] = i;                        /* 0: the face lies above it, 1: below */
      }
      else {
        PUSH(H, no, L[i]);
        L[i].p = NULL, L[i].id = NULL;
      }
    big = -1;
    for (i = 0; i < no; i++) if (big < 0 || fabs(ul_area(&H[i])) > fabs(ul_area(&H[big]))) big = i;
    if (nw > 2 || (nw == 2 && (w[0] < 0 || w[1] < 0))) goto done;
    for (i = 0; i < no; i++) if (H[i].seam && !nw) {
        big = i;
        break;
      }
    if (!nw && big >= 0 && (!per || H[big].seam || ul_area(&H[big]) > 0 || !(s.kind == SF_SPHERE || (per > 0 && hv > 0) || (s.tip & (s.swap ? 12 : 3)) == (s.swap ? 12 : 3)))) {
      out = H[big];
      H[big] = H[--no];
    }
    else if (nw) {
      ULoop *A = &L[w[0] >= 0 ? w[0] : w[1]], *B = nw == 2 ? &L[w[1]] : NULL;
      int bi = -1, bj = -1, has = 1, dir = A->wind, m, *sid;
      double best = 1e300, tip = 0, shift = 0;
      V2 *sp, z;
      if (!B) tip = tip_at(&s, dir, &has);
      if (!has) goto done;
      for (pass = 0; pass < 2 && bi < 0; pass++) for (i = 0; i < A->n; i++) {
          if (!B) {
            z = v2(A->p[i].x, tip);
            if (!pass && ul_hits(H, no, A->p[i], z, per)) continue;
            bi = i;
            break;
          }
          for (j = 0; j < B->n; j++) {
            double kx = round((A->p[i].x - B->p[j].x) / per) * per, dx, dy = 0;
            z = v2(B->p[j].x + kx, B->p[j].y);
            if (hv > 0) z.y += ceil((A->p[i].y - z.y) / hv + 1e-9) * hv;
            dx = fabs(z.x - A->p[i].x), dy = z.y - A->p[i].y;
            if (dx + fabs(dy) * 1e-6 / (1 + fabs(dy)) >= best) continue;
            if (!pass && (ul_hits(H, no, A->p[i], z, per) || (dx > 1e-9 && (ul_hits(A, 1, v2(A->p[i].x + (z.x - A->p[i].x) * 1e-6, A->p[i].y + (z.y - A->p[i].y) * 1e-6), v2(z.x - (z.x - A->p[i].x) * 1e-6, z.y - (z.y - A->p[i].y) * 1e-6), per))))) continue;
            best = dx + fabs(dy) * 1e-6 / (1 + fabs(dy)), bi = i, bj = j, shift = kx;
          }
        }
      if (bi < 0) goto done;
      z = B ? v2(B->p[bj].x + shift, B->p[bj].y) : v2(A->p[bi].x, tip);
      if (B && hv > 0) z.y += ceil((A->p[bi].y - z.y) / hv + 1e-9) * hv;
      seam(&s, b, A->p[bi], z, &sp, &sid, &m);
      for (i = 0; i <= A->n; i++) {
        j = (bi + i) % A->n;
        ul_add(&out, v2(A->p[j].x + dir * per * ((bi + i) / A->n), A->p[j].y), A->id[j]);
      }
      for (i = 0; i < m; i++) ul_add(&out, v2(sp[i].x + dir * per, sp[i].y), sid[i]);
      if (B) for (i = 0; i <= B->n; i++) {
          j = (bj + i) % B->n;
          ul_add(&out, v2(B->p[j].x + shift + dir * per - dir * per * ((bj + i) / B->n), B->p[j].y + z.y - B->p[bj].y), B->id[j]);
        }
      else {
        int t = tb_v(b, sf_at(&s, z.x, z.y)), q = CLAMP(A->n, 8, 96);
        for (i = 0; i <= q; i++) ul_add(&out, v2(z.x + dir * per * (1 - (double)i / q), tip), t);
      }
      for (i = m; i--; ) ul_add(&out, sp[i], sid[i]);
      free(sp);
      free(sid);
    }
    else {                                                   /* the whole of a closed surface, perhaps with holes */
      int nu = 48, nv = 24, *bot = NULL, *side = NULL, n = 0, q = 0;
      double u0 = 0, vb = -M_PI / 2, vt = M_PI / 2;
      if (s.tip) {
        if (s.pv > 0) {
          double x = s.pv;
          s.swap = 1, per = x, hv = 0;
          for (i = 0; i < no; i++) for (j = 0; j < H[i].n; j++) H[i].p[j] = v2(H[i].p[j].y, -H[i].p[j].x);
          vb = -s.u1, vt = -s.u0;
        }
        else vb = s.v0, vt = s.v1;
        if (!(per > 0) || (s.tip != 3 && s.tip != 12)) goto done;
      }
      else if (s.kind != SF_SPHERE && !(per > 0 && hv > 0)) goto done;
      if (hv > 0) nv = 48, vb = 0, vt = hv;
      for (j = 0; j < 48; j++) {
        u0 = per * j / 48 + .0123 * per;
        if (!ul_hits(H, no, v2(u0, vb - hv), v2(u0, vt + hv), per)) break;
      }
      if (hv > 0) for (j = 0; j < 48; j++) {
          int bad = 0;
          vb = hv * j / 48 + .0123 * hv;
          for (i = 0; i < no && !bad; i++) for (k = 0; k < H[i].n && !bad; k++) for (first = -2; first <= 2; first++) if ((H[i].p[k].y + first * hv > vb) != (H[i].p[(k + 1) % H[i].n].y + first * hv > vb)) bad = 1;
          vt = vb + hv;
          if (!bad) break;
        }
      for (i = 0; i <= nv; i++) PUSH(side, n, i == nv && hv > 0 ? side[0] : tb_v(b, sf_at(&s, u0, vb + (vt - vb) * i / nv)));
      for (i = 0; i <= nu; i++) PUSH(bot, q, i % nu == 0 || !(hv > 0) ? side[0] : tb_v(b, sf_at(&s, u0 + per * i / nu, vb)));
      for (i = 0; i < nu; i++) ul_add(&out, v2(u0 + per * i / nu, vb), bot[i]);
      for (i = 0; i < nv; i++) ul_add(&out, v2(u0 + per, vb + (vt - vb) * i / nv), side[i]);
      for (i = nu; i > 0; i--) ul_add(&out, v2(u0 + per * i / nu, vt), hv > 0 ? bot[i] : side[nv]);
      for (i = nv; i > 0; i--) ul_add(&out, v2(u0, vb + (vt - vb) * i / nv), side[i]);
      free(bot);
      free(side);
    }
    if (ul_area(&out) < 0) for (i = 0; i < out.n / 2; i++) {
        V2 t = out.p[i];
        out.p[i] = out.p[out.n - 1 - i], out.p[out.n - 1 - i] = t;
        j = out.id[i], out.id[i] = out.id[out.n - 1 - i], out.id[out.n - 1 - i] = j;
      }
    for (i = 0; i < no; i++) {                               /* holes to where the outline is */
      int a, c, hit = 0;
      for (a = -2; a <= 2 && !hit; a++) for (c = -2; c <= 2 && !hit; c++) {
          V2 q = v2(H[i].p[0].x + a * per, H[i].p[0].y + c * hv);
          if ((a && !(per > 0)) || (c && !(hv > 0)) || !ul_in(&out, q)) continue;
          for (j = 0; j < H[i].n; j++) H[i].p[j].x += a * per, H[i].p[j].y += c * hv;
          hit = 1;
        }
    }
    (void)dummy;
  }
  first = 0;
  PUSH(ln, first, out.n);
  for (i = 0; i < out.n; i++) net_pt(&N, out.p[i], out.id[i]);
  for (i = 0; i < no; i++) {
    int rev = ul_area(&H[i]) > 0;
    PUSH(ln, first, H[i].n);
    for (j = 0; j < H[i].n; j++) net_pt(&N, H[i].p[rev ? H[i].n - 1 - j : j], H[i].id[rev ? H[i].n - 1 - j : j]);
  }
  {                                                          /* how long a step of each parameter is */
    double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300, a = 0, c = 0;
    for (i = 0; i < N.np; i++) x0 = fmin(x0, N.p[i].x), x1 = fmax(x1, N.p[i].x), y0 = fmin(y0, N.p[i].y), y1 = fmax(y1, N.p[i].y);
    for (i = 1; i < 4; i++) for (j = 1; j < 4; j++) {
        double u = x0 + (x1 - x0) * i / 4, v = y0 + (y1 - y0) * j / 4, hu = (x1 - x0) * 1e-4, hw = (y1 - y0) * 1e-4;
        if (hu > 0) a += vdist(sf_at(&s, u + hu, v), sf_at(&s, u, v)) / hu;
        if (hw > 0) c += vdist(sf_at(&s, u, v + hw), sf_at(&s, u, v)) / hw;
      }
    N.su = a > 0 ? a / 9 : 1, N.sv = c > 0 ? c / 9 : 1;
    for (i = 0; i < N.np; i++) N.p[i].x *= N.su, N.p[i].y *= N.sv;
    a = N.su, c = N.sv;
    N.su = N.sv = 1;
    N.nt = triangulate(N.p, ln, no + 1, &tri);
    for (i = 0; i < N.np; i++) N.p[i].x /= a, N.p[i].y /= c;
    N.su = a, N.sv = c;
  }
  if (!N.nt) goto done;
  {
    HMap h = hm_new(N.nt * 3 + 1);
    int nt = 0, m = N.nt;
    CT z = { { 0, 0, 0 }, { -1, -1, -1 } };
    N.t = NULL;
    for (i = 0; i < m; i++) {
      memcpy(z.v, tri[i], sizeof z.v);
      PUSH(N.t, nt, z);
      for (j = 0; j < 3; j++) hm_put(&h, ekey(z.v[j], z.v[(j + 1) % 3]), i);
    }
    N.nt = nt;
    for (i = 0; i < nt; i++) for (j = 0; j < 3; j++) N.t[i].n[j] = hm_get(&h, ekey(N.t[i].v[(j + 1) % 3], N.t[i].v[j]));
    free(h.h);
  }
  if (s.kind != SF_PLANE) {
    Q = xalloc(sizeof(int) * 60010);
    for (i = 0; i < N.nt; i++) {
      Q[0] = i * 3, Q[1] = i * 3 + 1, Q[2] = i * 3 + 2;
      net_legal(&N, Q, 3);
    }
    for (pass = 0; pass < 16 && N.nt < 200000; pass++) {
      int any = 0, m = N.nt;
      for (i = 0; i < m; i++) for (j = 0; j < 3; j++) {
          int a = N.t[i].v[j], c = N.t[i].v[(j + 1) % 3], o = N.t[i].n[j];
          V2 u = N.p[a], v = N.p[c], q = v2((u.x + v.x) / 2, (u.y + v.y) / 2), w = N.p[N.t[i].v[(j + 2) % 3]];
          V3 p, x, y;
          double d, e, h;
          int g;
          if (o < 0 || (o < i && pass)) continue;
          if (hypot((u.x - v.x) * N.su, (u.y - v.y) * N.sv) < tol) continue;
          p = sf_at(&s, q.x, q.y), x = b->v[N.id[a]], y = b->v[N.id[c]];
          d = vdist(p, vmix(x, y, .5));
          if (d > tol && vdist(x, y) > 1e-9) d = vlen(vcross(vsub(p, x), vnorm(vsub(y, x))));      /* off the chord, not along it */
          if (d <= tol && s.kind >= SF_FREE) {               /* splines need not bulge in the middle */
            for (g = 1; g < 4 && d <= tol; g += 2) if ((e = vlen(vcross(vsub(sf_at(&s, u.x + (v.x - u.x) * g / 4, u.y + (v.y - u.y) * g / 4), x), vnorm(vsub(y, x))))) > tol) d = e;
          }
          if (d <= tol) {                                    /* flat along the side, but not across? Cut the longest one */
            V3 m = v3(0, 0, 0), z = b->v[N.id[N.t[i].v[(j + 2) % 3]]];
            h = vdist(x, y);
            if (h < vdist(y, z) || h < vdist(z, x)) continue;
            m = sf_at(&s, (u.x + v.x + w.x) / 3, (u.y + v.y + w.y) / 3);
            if (fabs(vdot(vsub(m, x), vnorm(vcross(vsub(y, x), vsub(z, x))))) <= tol * 1.5) continue;
          }
          net_split(&N, i, j, net_pt(&N, q, tb_v(b, p)), Q);
          any = 1;
        }
      if (!any) break;
    }
  }
  {
    Surf f = surf(s.kind < SF_FREE ? s.kind : SF_FREE, feat, sub, s.f.o, s.f.z, s.kind == SF_PLANE ? 0 : s.r);
    if (s.kind == SF_PLANE && !sense) f.ax = vmul(f.ax, -1);
    if (s.kind >= SF_FREE) f.o = b->v[N.id[0]], f.ax = v3(0, 0, 1);
    sf = b->ns;
    PUSH(b->s, b->ns, f);
  }
  for (i = 0; i < N.nt; i++) {
    int a = N.id[N.t[i].v[0]], c = N.id[N.t[i].v[1]], d = N.id[N.t[i].v[2]];
    if (a != c && c != d && a != d) tb_t(b, a, sense ? c : d, sense ? d : c, sf);
  }
  ok = 1;
done:
  for (i = 0; i < nl; i++) free(L[i].p), free(L[i].id);
  for (i = 0; i < no; i++) free(H[i].p), free(H[i].id);
  free(L), free(H), free(out.p), free(out.id), free(ln), free(tri), free(Q), free(N.p), free(N.id), free(N.t);
  sf_free(&s);
  return ok;
}
static int round_same(const Surf *a, const Surf *b) {        /* halves of one round face */
  if (surf_same(a, b)) return 1;
  if (a->kind != b->kind || a->kind == SF_FREE || a->kind == SF_PLANE || a->kind == SF_CYL || a->kind == SF_CONE) return 0;
  return vdist(a->o, b->o) < 1e-5 && fabs(a->r - b->r) < 1e-5 && (a->kind == SF_SPHERE || fabs(vdot(a->ax, b->ax)) > 1 - 1e-9);
}
static Mesh *st_solid(const Step *S, const int *shell, int ns, int *bad) {     /* closed shells, the first one outside */
  TB b = {0};
  HMap eh, vh;
  int **ev = NULL, *en = NULL, ne = 0, i, j, k, l, sub = 0, nen = 0, most = 0, t0;
  Mesh *m;
  for (i = 0; i < ns; i++) {                                 /* how many edges at most */
    int r = sn_rec(S, shell[i], "ORIENTED_CLOSED_SHELL");
    r = sn_arg(S, sn_rec(S, r >= 0 ? sn_ref(S, r, 2) : shell[i], NULL), 1);
    for (l = r < 0 ? -1 : S->n[r].kid; l >= 0; l = S->n[l].next) {
      int o = sn_rec(S, sn_id(S, l), "ORIENTED_FACE"), q = sn_arg(S, sn_rec(S, o >= 0 ? sn_ref(S, o, 2) : sn_id(S, l), NULL), 1);
      for (q = q < 0 || S->n[q].t != '(' ? -1 : S->n[q].kid; q >= 0; q = S->n[q].next) most += sn_len(S, sn_arg(S, sn_rec(S, sn_ref(S, sn_rec(S, sn_id(S, q), NULL), 1), "EDGE_LOOP"), 1));
    }
  }
  eh = hm_new(most + 8), vh = hm_new(most * 2 + 8);
  for (i = 0; i < ns; i++) {
    int sh = shell[i], r = sn_rec(S, sh, "ORIENTED_CLOSED_SHELL"), back = r >= 0 && !sn_yes(S, sn_arg(S, r, 3));
    t0 = b.nt;
    if (r >= 0) sh = sn_ref(S, r, 2);
    r = sn_arg(S, sn_rec(S, sh, NULL), 1);
    for (l = r < 0 ? -1 : S->n[r].kid; l >= 0; l = S->n[l].next) {
      int f = sn_rec(S, sn_id(S, l), "ORIENTED_FACE") >= 0 ? sn_ref(S, sn_rec(S, sn_id(S, l), "ORIENTED_FACE"), 2) : sn_id(S, l), q = sn_arg(S, sn_rec(S, f, NULL), 1);
      for (q = q < 0 || S->n[q].t != '(' ? -1 : S->n[q].kid; q >= 0; q = S->n[q].next) {       /* its edges first: neighbours share the points */
        int el = sn_rec(S, sn_ref(S, sn_rec(S, sn_id(S, q), NULL), 1), "EDGE_LOOP"), e = sn_arg(S, el, 1);
        for (e = e < 0 ? -1 : S->n[e].kid; e >= 0; e = S->n[e].next) {
          int oe = sn_rec(S, sn_id(S, e), "ORIENTED_EDGE"), ec = oe >= 0 ? sn_ref(S, oe, 3) : sn_id(S, e), r2 = sn_rec(S, ec, "EDGE_CURVE"), v[2], n, *id;
          V3 *p;
          if (r2 < 0 || hm_get(&eh, (uint64_t)ec) >= 0) continue;
          for (j = 0; j < 2; j++) {
            int vp = sn_ref(S, r2, 1 + j);
            if ((v[j] = hm_get(&vh, (uint64_t)vp)) < 0) {
              v[j] = tb_v(&b, st_vec(S, sn_ref(S, sn_rec(S, vp, "VERTEX_POINT"), 1), 1));
              hm_put(&vh, (uint64_t)vp, v[j]);
            }
          }
          n = st_edge(S, r2, b.v[v[0]], b.v[v[1]], v[0] == v[1], &p);
          id = xalloc(sizeof(int) * (size_t)n);
          id[0] = v[0], id[n - 1] = v[1];
          for (k = 1; k < n - 1; k++) id[k] = tb_v(&b, p[k]);
          free(p);
          hm_put(&eh, (uint64_t)ec, ne);
          PUSH(ev, ne, id);
          PUSH(en, nen, n);
        }
      }
      if (!st_face(S, f, &b, ev, en, &eh, sub++, 0)) ++*bad;
    }
    if (back) for (; t0 < b.nt; t0++) k = b.t[t0].v[0], b.t[t0].v[0] = b.t[t0].v[1], b.t[t0].v[1] = k;
  }
  for (i = 0; i < ne; i++) free(ev[i]);
  free(ev), free(en), free(eh.h), free(vh.h);
  if (!b.nt) {
    free(b.v), free(b.t), free(b.s);
    return NULL;
  }
  m = tb_mesh(&b, 1);
  {                                                          /* faces that go on in the next one become one */
    HMap h = edge_map(m);
    int *u = xalloc(sizeof(int) * (size_t)(m->ns + 1));
    for (i = 0; i < m->ns; i++) u[i] = i;
    for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
        int o = hm_get(&h, ekey(m->t[i].v[(k + 1) % 3], m->t[i].v[k])), a, c;
        if (o < 0 || (a = uf_find(u, m->t[i].s)) == (c = uf_find(u, m->t[o / 3].s)) || !round_same(&m->s[a], &m->s[c])) continue;
        if (vdot(vnorm(tri_cross(m, i)), vnorm(tri_cross(m, o / 3))) > .8) u[MAX(a, c)] = MIN(a, c);
      }
    for (i = 0; i < m->nt; i++) m->t[i].s = uf_find(u, m->t[i].s);
    free(u);
    free(h.h);
    mesh_groups(m);
  }
  return m;
}
static Mat frame_mat(const Frame *f) {
  Mat m;
  int i;
  for (i = 0; i < 3; i++) m.m[i][0] = vget(f->x, i), m.m[i][1] = vget(f->y, i), m.m[i][2] = vget(f->z, i), m.m[i][3] = vget(f->o, i);
  return m;
}
static Mat frame_inv(const Frame *f) {
  Mat m;
  int i;
  const V3 *a[3];
  a[0] = &f->x, a[1] = &f->y, a[2] = &f->z;
  for (i = 0; i < 3; i++) m.m[i][0] = a[i]->x, m.m[i][1] = a[i]->y, m.m[i][2] = a[i]->z, m.m[i][3] = -vdot(*a[i], f->o);
  return m;
}
typedef struct { int kid, dad; Mat x; } SLink;                /* a representation inside another one */
typedef struct {
  Step *S;
  Doc *d;
  SLink *l;
  int nl, nb, bad, open;
  int *pr, *col, *sol;                                       /* by number: product name, colour + 1, solid done as */
  Mesh **ms;
  int nms;
} SRead;
static int st_colour(const Step *S, int id, int deep) {      /* the first colour below a style */
  int k, l, c;
  if (deep > 9 || !id) return -1;
  if ((k = sn_rec(S, id, "COLOUR_RGB")) >= 0) {
    for (c = 0, l = 1; l < 4; l++) c = c << 8 | (int)round(CLAMP(sn_num(S, sn_arg(S, k, l)), 0, 1) * 255);
    return c;
  }
  if ((k = sn_rec(S, id, NULL)) < 0) return -1;
  for (l = S->n[k].kid; l >= 0; l = S->n[l].next) {
    if (sn_id(S, l) && (c = st_colour(S, sn_id(S, l), deep + 1)) >= 0) return c;
    if (S->n[l].t == '(') {
      int q;
      for (q = S->n[l].kid; q >= 0; q = S->n[q].next) if (sn_id(S, q) && (c = st_colour(S, sn_id(S, q), deep + 1)) >= 0) return c;
    }
  }
  return -1;
}
static Mesh *st_tess(const Step *S, int l) {                  /* the faces of AP242 that are only triangles */
  TB b = {0};
  for (; l >= 0; l = S->n[l].next) {
    int id = sn_id(S, l), k = sn_rec(S, id, "TRIANGULATED_FACE"), many = 0, set = 0, cl, p, q, t, at = b.nv, nv, np = 0, *pn = NULL, way;
    if (k < 0) k = sn_rec(S, id, "TRIANGULATED_SURFACE_SET"), set = k >= 0;
    if (k < 0) k = sn_rec(S, id, "COMPLEX_TRIANGULATED_FACE"), many = k >= 0;
    if (k < 0) k = sn_rec(S, id, "COMPLEX_TRIANGULATED_SURFACE_SET"), many = set = k >= 0;
    cl = sn_rec(S, sn_ref(S, k, 1), "COORDINATES_LIST");
    if (k < 0 || cl < 0 || (p = sn_arg(S, cl, 2)) < 0) continue;
    for (p = S->n[p].kid; p >= 0; p = S->n[p].next) tb_v(&b, vmul(v3(sn_num(S, sn_arg(S, p, 0)), sn_num(S, sn_arg(S, p, 1)), sn_num(S, sn_arg(S, p, 2))), S->unit));
    nv = b.nv - at;
    if ((p = sn_arg(S, k, set ? 4 : 5)) >= 0) for (p = S->n[p].kid; p >= 0; p = S->n[p].next) PUSH(pn, np, (int)CLAMP(sn_num(S, p), 0, 2e9));
    for (way = 0; way <= many; way++) if ((t = sn_arg(S, k, (set ? 5 : 6) + way)) >= 0) for (t = S->n[t].kid; t >= 0; t = S->n[t].next) {      /* triangles; or strips, then fans */
        int v[3] = {0}, i = 0;
        for (q = S->n[t].kid; q >= 0; q = S->n[q].next, i++) {
          int w = (int)CLAMP(sn_num(S, q), 0, 2e9) - 1;
          w = np ? w >= 0 && w < np ? pn[w] - 1 : -1 : w;
          if (w < 0 || w >= nv) break;
          if (i > 2) v[way || !(i & 1) ? 1 : 0] = v[2];     /* every other one of a strip is turned */
          v[MIN(i, 2)] = w;
          if (i >= 2) tb_t(&b, at + v[0], at + v[1], at + v[2], 0);
        }
      }
    free(pn);
  }
  if (b.nt) return mesh_faces(&b);
  free(b.v), free(b.t);
  return NULL;
}
static void st_item(SRead *R, int id, const Mat *x, int name) {
  Step *S = R->S;
  static const char *const solid[] = { "MANIFOLD_SOLID_BREP", "BREP_WITH_VOIDS", "FACETED_BREP", "SHELL_BASED_SURFACE_MODEL", "FACE_BASED_SURFACE_MODEL", "TESSELLATED_SOLID", "TESSELLATED_SHELL" };
  int k = -1, i, *sh = NULL, n = 0;
  Mesh *m;
  Feat *f;
  char t[64] = "";
  for (i = 0; i < COUNT(solid) && k < 0; i++) k = sn_rec(S, id, solid[i]);
  if (k < 0 || R->nb >= 2000) return;
  if (!R->sol[id]) {
    int l = sn_arg(S, k, 1), bad = 0;
    if (sn_id(S, l)) PUSH(sh, n, sn_id(S, l));
    if (i == 2 && sn_arg(S, k, 2) >= 0) for (l = S->n[sn_arg(S, k, 2)].kid; l >= 0; l = S->n[l].next) PUSH(sh, n, sn_id(S, l));
    if ((i == 4 || i == 5) && l >= 0) for (l = S->n[l].kid; l >= 0; l = S->n[l].next) PUSH(sh, n, sn_id(S, l));
    m = i > 5 ? st_tess(S, l >= 0 ? S->n[l].kid : -1) : st_solid(S, sh, n, &bad);
    free(sh);
    R->bad += bad;
    PUSH(R->ms, R->nms, m);
    R->sol[id] = R->nms;
  }
  if (!(m = R->ms[R->sol[id] - 1])) return;
  f = doc_add(R->d, F_MESH);
  f->mesh = mesh_xform(m, x, 0);
  mesh_groups(f->mesh);
  R->open += f->mesh->open;
  R->nb++;
  if (name) sn_text(S, sn_arg(S, name, 1), t, sizeof t);
  if (!*t && name) sn_text(S, sn_arg(S, name, 0), t, sizeof t);
  if (!strcmp(t, "part")) *t = 0;                            /* our own files name the solids */
  if (!*t) sn_text(S, sn_arg(S, k, 0), t, sizeof t);
  if (*t && strcmp(t, "NONE")) snprintf(f->name, sizeof f->name, "%.60s", t);
  {
    Look *q = doc_look(R->d, f->id);
    int c = R->col[id], l = sn_arg(S, k, 1), r;
    if (!c && (r = sn_arg(S, sn_rec(S, sn_id(S, l), NULL), 1)) >= 0) c = R->col[sn_id(S, S->n[r].kid)];
    if (c) q->color = (uint32_t)(c - 1);
    if (*t && strcmp(t, "NONE")) snprintf(q->name, sizeof q->name, "%.60s", t);
  }
}
static void st_rep(SRead *R, int id, Mat x, int name, int deep) {      /* all that a representation holds, and what sits in it */
  Step *S = R->S;
  int k = sn_rec(S, id, NULL), l = sn_arg(S, k, 1), i;
  if (deep > 24 || k < 0) return;
  if (R->pr[id]) name = R->pr[id];
  if (l >= 0 && S->n[l].t == '(') for (l = S->n[l].kid; l >= 0; l = S->n[l].next) {
      int q = sn_id(S, l), mi = sn_rec(S, q, "MAPPED_ITEM");
      if (mi >= 0) {
        int mp = sn_rec(S, sn_ref(S, mi, 1), "REPRESENTATION_MAP");
        Frame a = st_frame(S, sn_ref(S, mp, 0)), b = st_frame(S, sn_ref(S, mi, 2));
        Mat to = frame_mat(&b), from = frame_inv(&a), y = mat_mul(&to, &from);
        st_rep(R, sn_ref(S, mp, 1), mat_mul(&x, &y), name, deep + 1);
      }
      else st_item(R, q, &x, name);
    }
  for (i = 0; i < R->nl; i++) if (R->l[i].dad == id) st_rep(R, R->l[i].kid, mat_mul(&x, &R->l[i].x), name, deep + 1);
}
static int import_step(Doc *d, char *text, char *err, size_t cap_) {
  Step S = {0};
  SRead R = {0};
  int id, i, k, cap2 = 0, nd = d->nf, *use;
  char *kid;
  S.p = strstr(text, "DATA;");
  S.unit = 1, S.angle = 1;
  if (!S.p) {
    snprintf(err, cap_, _("Not a STEP file"));
    return 0;
  }
  for (S.p += 5; ; ) {                                       /* every record */
    long n;
    sn_ws(&S);
    if (*S.p != '#') {
      if (!strncmp(S.p, "ENDSEC", 6)) {
        S.p = strstr(S.p, "DATA;");
        if (!S.p) break;
        S.p += 5;
        continue;
      }
      if (!*S.p) break;
      S.p++;
      continue;
    }
    n = strtol(S.p + 1, (char **)&S.p, 10);
    sn_ws(&S);
    if (*S.p != '=' || n < 1 || n > 50000000) continue;
    S.p++;
    if (n >= cap2) {
      int was = cap2;
      cap2 = (int)n * 2 + 1024;
      S.at = xrealloc(S.at, sizeof(int) * (size_t)cap2);
      for (; was < cap2; was++) S.at[was] = -1;
    }
    S.maxid = MAX(S.maxid, (int)n);
    k = sn_val(&S, 0);
    S.at[n] = k;
    while (*S.p && *S.p != ';') S.p++;
  }
  R.S = &S;
  R.d = d;
  R.pr = xalloc(sizeof(int) * (size_t)(S.maxid + 1));
  R.col = xalloc(sizeof(int) * (size_t)(S.maxid + 1));
  R.sol = xalloc(sizeof(int) * (size_t)(S.maxid + 1));
  kid = xalloc((size_t)S.maxid + 1);
  for (id = 1; id <= S.maxid; id++) {                        /* units */
    int g = sn_rec(&S, id, "GLOBAL_UNIT_ASSIGNED_CONTEXT"), l = sn_arg(&S, g, 0), any = 0;
    for (l = l < 0 ? -1 : S.n[l].kid; l >= 0; l = S.n[l].next) {
      int u = sn_id(&S, l), si = sn_rec(&S, u, "SI_UNIT"), cv = sn_rec(&S, u, "CONVERSION_BASED_UNIT");
      double f = 1;
      if (cv >= 0) {
        int mu = sn_rec(&S, sn_ref(&S, cv, 1), NULL);
        f = sn_num(&S, sn_arg(&S, mu, 0));
        si = sn_rec(&S, sn_ref(&S, mu, 1), "SI_UNIT");
      }
      if (si >= 0) {
        static const struct { const char *w; double f; } pre[] = { { "MILLI", 1e-3 }, { "CENTI", 1e-2 }, { "DECI", .1 }, { "KILO", 1e3 }, { "MICRO", 1e-6 } };
        int a = sn_arg(&S, si, 0), q;
        for (q = 0; q < COUNT(pre); q++) if (a >= 0 && S.n[a].t == '.' && sn_is(&S, a, pre[q].w)) f *= pre[q].f;
      }
      if (sn_rec(&S, u, "LENGTH_UNIT") >= 0 && f > 0) S.unit = f * 1e3, any = 1;
      if (sn_rec(&S, u, "PLANE_ANGLE_UNIT") >= 0 && f > 0) S.angle = f;
    }
    if (any) break;
  }
  use = xalloc(sizeof(int) * (size_t)(S.maxid + 1));
  for (id = 1; id <= S.maxid; id++) if ((k = sn_rec(&S, id, "CONTEXT_DEPENDENT_SHAPE_REPRESENTATION")) >= 0) use[sn_ref(&S, k, 0)] = k;
  for (id = 1; id <= S.maxid; id++) {
    if ((k = sn_rec(&S, id, "SHAPE_DEFINITION_REPRESENTATION")) >= 0) {       /* whose shape is it? */
      int ds = sn_rec(&S, sn_ref(&S, k, 0), "PRODUCT_DEFINITION_SHAPE"), pd = sn_rec(&S, sn_ref(&S, ds, 2), NULL), pf = sn_rec(&S, sn_ref(&S, pd, 2), NULL), p = sn_rec(&S, sn_ref(&S, pf, 2), "PRODUCT");
      if (p >= 0 && sn_ref(&S, k, 1)) R.pr[sn_ref(&S, k, 1)] = p;
    }
    if (((k = sn_rec(&S, id, "STYLED_ITEM")) >= 0 || (k = sn_rec(&S, id, "OVER_RIDING_STYLED_ITEM")) >= 0) && sn_ref(&S, k, 2)) {
      int l = sn_arg(&S, k, 1), c = -1;
      for (l = l < 0 ? -1 : S.n[l].kid; l >= 0 && c < 0; l = S.n[l].next) c = st_colour(&S, sn_id(&S, l), 0);
      if (c >= 0) R.col[sn_ref(&S, k, 2)] = c + 1;
    }
    if ((k = sn_rec(&S, id, "REPRESENTATION_RELATIONSHIP")) >= 0 || (k = sn_rec(&S, id, "SHAPE_REPRESENTATION_RELATIONSHIP")) >= 0) {
      int a = sn_ref(&S, k, 2), b = sn_ref(&S, k, 3), t = sn_rec(&S, id, "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION");
      SLink l = { a, b, mat_id() };
      if (!a || !b) continue;
      if (t >= 0) {
        int it = sn_rec(&S, sn_ref(&S, t, 0), "ITEM_DEFINED_TRANSFORMATION"), back = 0, cd = use[id];
        Frame f = st_frame(&S, sn_ref(&S, it, 2)), g = st_frame(&S, sn_ref(&S, it, 3));
        Mat to, from;
        if (cd) {                                            /* which of the two is the assembly? */
          int na, dad;
          na = sn_rec(&S, sn_ref(&S, sn_rec(&S, sn_ref(&S, cd, 1), NULL), 2), "NEXT_ASSEMBLY_USAGE_OCCURRENCE");
          dad = sn_rec(&S, sn_ref(&S, sn_rec(&S, sn_ref(&S, na, 3), NULL), 2), NULL);
          if (na >= 0 && R.pr[a] && sn_rec(&S, sn_ref(&S, dad, 2), "PRODUCT") == R.pr[a] && R.pr[b] != R.pr[a]) back = 1;
        }
        if (back) l.kid = b, l.dad = a;
        to = frame_mat(back ? &f : &g), from = frame_inv(back ? &g : &f);
        l.x = mat_mul(&to, &from);
      }
      else {                                                 /* two names for one shape: the solids belong to the one with a product */
        if (R.pr[a] && !R.pr[b]) l.kid = b, l.dad = a;
      }
      kid[l.kid] = 1;
      PUSH(R.l, R.nl, l);
    }
    if ((k = sn_rec(&S, id, "REPRESENTATION_MAP")) >= 0) kid[sn_ref(&S, k, 1)] = 1;
  }
  for (id = 1; id <= S.maxid; id++) {
    k = sn_rec(&S, id, NULL);
    if (k < 0 || kid[id] || S.n[k].len < 14 || strncmp(S.n[k].s + S.n[k].len - 14, "REPRESENTATION", 14) || sn_arg(&S, k, 1) < 0 || S.n[sn_arg(&S, k, 1)].t != '(') continue;
    if (strstr(sn_is(&S, k, "MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION") ? "x" : "", "x")) continue;
    st_rep(&R, id, mat_id(), 0, 0);
  }
  if (!R.nb) for (id = 1; id <= S.maxid; id++) {             /* loose solids */
      Mat x = mat_id();
      st_item(&R, id, &x, 0);
    }
  if (!R.nb) snprintf(err, cap_, _("No solid was found"));
  else if (R.bad) snprintf(err, cap_, _("Faces that could not be read: %d"), R.bad);
  for (i = 0; i < R.nms; i++) mesh_free(R.ms[i]);
  free(R.ms), free(R.pr), free(R.col), free(R.sol), free(R.l), free(kid), free(use), free(S.n), free(S.at);
  if (d->nf > nd) doc_touch(d, nd);
  return R.nb > 0;
}
/* ── FreeCAD (FCStd: a zip of XML and OpenCASCADE BRep text): the shapes become STEP records, read as above ── */
static int inflate_(const unsigned char *p, size_t n, size_t most, Buf *o) {
  size_t k;
  uint8_t *d = o->n < most ? cats_inflate(p, n, 0, 0, most - o->n, &k) : NULL;
  if (!d) return 0;
  buf_add(o, d, k);
  free(d);
  return 1;
}
static uint32_t le(const unsigned char *p, int n) {
  uint32_t v = 0;
  while (n--) v = v << 8 | p[n];
  return v;
}
static char *zip_get(const unsigned char *z, size_t n, const char *name, size_t *on) {       /* a file of the archive, or NULL */
  size_t e = n, at, k;
  int left;
  if (n < 22) return NULL;
  for (e -= 22; le(z + e, 4) != 0x06054b50; e--) if (!e || n - e > 66000) return NULL;
  for (at = le(z + e + 16, 4), left = (int)le(z + e + 10, 2); left-- && at + 46 <= n && le(z + at, 4) == 0x02014b50; at += k) {
    size_t nl = le(z + at + 28, 2), cs = le(z + at + 20, 4), q = le(z + at + 42, 4);
    int how = (int)le(z + at + 10, 2);
    k = 46 + nl + le(z + at + 30, 2) + le(z + at + 32, 2);
    if (at + 46 + nl > n || nl != strlen(name) || memcmp(z + at + 46, name, nl)) continue;
    if (q + 30 > n) return NULL;
    q += 30 + le(z + q + 26, 2) + le(z + q + 28, 2);
    if (q > n || cs > n - q) return NULL;
    {
      Buf o = {0};
      buf_add(&o, "", 0);
      if (!how) buf_add(&o, z + q, cs);
      else if (how != 8 || !inflate_(z + q, cs, 400u << 20, &o)) {
        free(o.p);
        return NULL;
      }
      if (on) *on = o.n;
      return o.p;
    }
  }
  return NULL;
}
typedef struct { int i, loc; char o; } BSub;                  /* which shape, moved how, + - i e */
typedef struct { char k[3]; int n, geom, loc; BSub *s; V3 p; double t; } BShape;
typedef struct {
  const char *p, *end;
  Buf *o;                                                    /* the STEP records */
  int *id, ver, bad;
  const char **cv, **sf;
  int ncv, nsf, nloc, ns, nm, left;
  Mat *loc, *m;                                              /* m: every position met, once each */
  BShape *s;
  HMap done, move;
  int nmove;
  int sheets;                                                /* also take shells that are not closed into a solid */
} BRep;
static void br_word(BRep *b, char *w, int cap_) {
  int n = 0;
  while (b->p < b->end && isspace((unsigned char)*b->p)) b->p++;
  while (b->p < b->end && !isspace((unsigned char)*b->p)) {
    if (n + 1 < cap_) w[n++] = *b->p;
    b->p++;
  }
  w[n] = 0;
  if (!n) b->bad = 1;
}
static double br_num(BRep *b) {
  char w[64], *e;
  double v;
  br_word(b, w, sizeof w);
  v = strtod(w, &e);
  if (e == w || !isfinite(v)) b->bad = 1, v = 0;
  return v;
}
static int br_int(BRep *b) {
  double v = br_num(b);
  return fabs(v) < 1e9 ? (int)v : 0;
}
static int br_count(BRep *b) {                               /* no more than the file has room for */
  int n = br_int(b);
  if (n < 0 || n > (b->end - b->p) / 2) b->bad = 1, n = 0;
  return n;
}
static V3 br_v(BRep *b) {
  double x = br_num(b), y = br_num(b);
  return v3(x, y, br_num(b));
}
static int br_new(BRep *b) {
  buf_fmt(b->o, "#%d=", ++*b->id);
  return *b->id;
}
static int br_pt(BRep *b, const char *w, V3 p) {
  int i = br_new(b);
  buf_fmt(b->o, "%s('',(%.17g,%.17g,%.17g));\n", w, p.x, p.y, p.z);
  return i;
}
#define BR_PT(p) br_pt(b, "CARTESIAN_POINT", p)
#define BR_DIR(p) br_pt(b, "DIRECTION", p)
static int br_axis(BRep *b, V3 o, V3 z, V3 x) {
  int p = BR_PT(o), q = BR_DIR(vnorm(z)), r = BR_DIR(vnorm(x)), i = br_new(b);
  buf_fmt(b->o, "AXIS2_PLACEMENT_3D('',#%d,#%d,#%d);\n", p, q, r);
  return i;
}
static void br_vector(BRep *b, int *id, V3 d) {
  int q = BR_DIR(vnorm(d));
  *id = br_new(b);
  buf_fmt(b->o, "VECTOR('',#%d,1.);\n", q);
}
/* one direction of a spline: knots with their counts; a periodic one opens at the knot at or before t. from[i]: the pole that point i is */
static double *br_knots(BRep *b, int nk, int deg, int per, int np, double t, int *n, int **from) {
  double *f = NULL, *k, P;
  int nf = 0, i, j, m, last = 0, e, s, N;
  for (i = 0; i < nk && !b->bad; i++) {
    double v = br_num(b);
    m = br_int(b);
    if (m < 1 || m > DEG_MAX + 1 || (i && v <= f[nf - 1])) b->bad = 1;
    for (last = m; m-- > 0 && !b->bad; ) PUSH(f, nf, v);
  }
  if (b->bad || (per ? nf - last != np : nf != np + deg + 1) || nk < 2) {
    b->bad = 1;
    free(f);
    return NULL;
  }
  if (!per) {
    *n = np;
    *from = xalloc(sizeof(int) * (size_t)np);
    for (i = 0; i < np; i++) (*from)[i] = i;
    return f;
  }
  P = f[nf - 1] - f[0];
#define KN(j) (f[((j) % np + np) % np] + P * floor((double)(j) / np))
  for (m = -1; m + 1 < np && f[m + 1] <= f[0]; m++) continue;
  t -= P * floor((t - f[0]) / P + 1e-9);
  for (e = m; e + 1 < np && f[e + 1] <= t + P * 1e-9; e++) continue;
  for (s = e; s > 0 && f[s - 1] == f[e]; s--) continue;
  N = s + np - e + deg;
  *n = N;
  k = xalloc(sizeof *k * (size_t)(N + deg + 1));
  *from = xalloc(sizeof(int) * (size_t)N);
  for (i = 0; i < N + deg + 1; i++) k[i] = KN(e - deg + i);
  for (i = 0; i < N; i++) j = e - m + i, (*from)[i] = j % np;
#undef KN
  free(f);
  return k;
}
static void br_list(Buf *o, const double *k, int n) {        /* knots as counts and values */
  int i;
  for (i = 0; i < n; i++) buf_str(o, i ? ",1" : "(1");
  for (i = 0; i < n; i++) buf_fmt(o, i ? ",%.17g" : "),(%.17g", k[i]);
  buf_str(o, ")");
}
static double *bez_knots(int n) {
  double *k = xalloc(sizeof *k * (size_t)n * 2);
  int i;
  for (i = 0; i < n; i++) k[n + i] = 1;
  return k;
}
/* reads the curve at b->p; m NULL: only passes over it. t: where the edge starts */
static int br_curve(BRep *b, const Mat *m, double t, int deep) {
  int kind = br_int(b), i, j, id = 0;
  V3 p, z, x, y;
  static const char *const w[] = { "", "", "CIRCLE", "ELLIPSE", "PARABOLA", "HYPERBOLA" };
  if (deep > 8 || kind < 1 || kind > 9) return b->bad = 1, 0;
  if (kind == 1) {
    p = br_v(b), x = br_v(b);
    if (!m) return 0;
    i = BR_PT(mat_pt(m, p));
    br_vector(b, &j, mat_dir(m, x));
    id = br_new(b);
    buf_fmt(b->o, "LINE('',#%d,#%d);\n", i, j);
    return id;
  }
  if (kind <= 5) {
    double r, r2 = 0, s;
    p = br_v(b), br_v(b), x = br_v(b), y = br_v(b), r = br_num(b);
    if (kind == 3 || kind == 5) r2 = br_num(b);
    if (!m) return 0;
    x = mat_dir(m, x), y = mat_dir(m, y), s = vlen(x);
    z = vcross(x, y);
    i = br_axis(b, mat_pt(m, p), z, x);
    id = br_new(b);
    buf_fmt(b->o, "%s('',#%d,%.17g", w[kind], i, r * s);
    if (kind == 3 || kind == 5) buf_fmt(b->o, ",%.17g", r2 * s);
    buf_str(b->o, ");\n");
    return id;
  }
  if (kind == 8) {
    br_num(b), br_num(b);
    return br_curve(b, m, t, deep + 1);
  }
  if (kind == 9) {                                           /* offset curves: not read */
    br_num(b), br_v(b);
    br_curve(b, NULL, t, deep + 1);
    return 0;
  }
  {
    int rat = br_int(b), per = kind == 7 ? br_int(b) : 0, deg = br_int(b), np = kind == 7 ? br_count(b) : deg + 1, nk = kind == 7 ? br_count(b) : 0, n = 0, *from = NULL, a;
    V3 *q;
    double *wt, *k;
    if (deg < 1 || deg > DEG_MAX || np < 2) return b->bad = 1, 0;
    q = xalloc(sizeof *q * (size_t)np), wt = xalloc(sizeof *wt * (size_t)np);
    for (i = 0; i < np; i++) q[i] = br_v(b), wt[i] = rat ? br_num(b) : 1;
    if (kind == 7) k = br_knots(b, nk, deg, per, np, t, &n, &from);
    else {
      k = bez_knots(n = np);
      from = xalloc(sizeof(int) * (size_t)np);
      for (i = 0; i < np; i++) from[i] = i;
    }
    if (m && k && !b->bad) {
      a = *b->id + 1;
      for (i = 0; i < n; i++) BR_PT(mat_pt(m, q[from[i]]));
      id = br_new(b);
      buf_fmt(b->o, "(BOUNDED_CURVE()B_SPLINE_CURVE(%d", deg);
      for (i = 0; i < n; i++) buf_fmt(b->o, i ? ",#%d" : ",(#%d", a + i);
      buf_str(b->o, "),.U.,.F.,.F.)B_SPLINE_CURVE_WITH_KNOTS(");
      br_list(b->o, k, n + deg + 1);
      buf_str(b->o, ",.U.)");
      if (rat) {
        buf_str(b->o, "RATIONAL_B_SPLINE_CURVE(");
        for (i = 0; i < n; i++) buf_fmt(b->o, i ? ",%.17g" : "(%.17g", wt[from[i]]);
        buf_str(b->o, "))");
      }
      buf_str(b->o, ");\n");
    }
    free(q), free(wt), free(k), free(from);
    return id;
  }
}
/* likewise a surface; flip: its normal in STEP points the other way. off: moved out by this much */
static int br_surface(BRep *b, const Mat *m, double off, int *flip, int deep) {
  int kind = br_int(b), i, j, id = 0;
  V3 p, z, x, y;
  static const char *const w[] = { "", "PLANE", "CYLINDRICAL_SURFACE", "CONICAL_SURFACE", "SPHERICAL_SURFACE", "TOROIDAL_SURFACE" };
  if (deep > 8 || kind < 1 || kind > 11) return b->bad = 1, 0;
  if (kind <= 5) {
    double r = 0, r2 = 0, s;
    int left;
    p = br_v(b), z = br_v(b), x = br_v(b), y = br_v(b);
    if (kind > 1) r = br_num(b);
    if (kind == 3 || kind == 5) r2 = br_num(b);
    if (!m) return 0;
    left = vdot(vcross(x, y), z) < 0;                        /* OpenCASCADE lets y point either way */
    if (left) off = -off;
    if (kind == 1) p = vmad(p, z, off);
    else if (kind == 3) p = vmad(p, z, -off * sin(r2)), r += off * cos(r2);
    else *(kind == 5 ? &r2 : &r) += off;
    *flip = left;
    s = vlen(mat_dir(m, x));
    i = br_axis(b, mat_pt(m, p), mat_dir(m, z), mat_dir(m, x));
    id = br_new(b);
    buf_fmt(b->o, "%s('',#%d", w[kind], i);
    if (kind > 1) buf_fmt(b->o, ",%.17g", r * s);
    if (kind == 3) buf_fmt(b->o, ",%.17g", r2);
    if (kind == 5) buf_fmt(b->o, ",%.17g", r2 * s);
    buf_str(b->o, ");\n");
    return id;
  }
  if (kind == 10) {
    for (i = 0; i < 4; i++) br_num(b);
    return br_surface(b, m, off, flip, deep + 1);
  }
  if (kind == 11) {
    off += br_num(b);
    return br_surface(b, m, off, flip, deep + 1);
  }
  if (m) *flip = mat_det(m) < 0;
  if (kind <= 7) {
    p = kind == 7 ? br_v(b) : v3(0, 0, 0), z = br_v(b);
    if (!(i = br_curve(b, m, 0, deep + 1)) || !m) return 0;
    z = mat_dir(m, z);
    if (kind == 6) br_vector(b, &j, z);
    else {
      int q = BR_PT(mat_pt(m, p)), r = BR_DIR(vnorm(*flip ? vmul(z, -1) : z));
      j = br_new(b);
      buf_fmt(b->o, "AXIS1_PLACEMENT('',#%d,#%d);\n", q, r);
    }
    id = br_new(b);
    buf_fmt(b->o, "%s('',#%d,#%d);\n", kind == 6 ? "SURFACE_OF_LINEAR_EXTRUSION" : "SURFACE_OF_REVOLUTION", i, j);
  }
  else {
    int ru = br_int(b), rv = br_int(b), pu = kind == 9 ? br_int(b) : 0, pv = kind == 9 ? br_int(b) : 0, du = br_int(b), dv = br_int(b), nu, nv, ku = 0, kv = 0, n[2] = { 0, 0 }, *fr[2] = { NULL, NULL }, a;
    V3 *q;
    double *wt, *k[2] = { NULL, NULL };
    if (kind == 9) nu = br_count(b), nv = br_count(b), ku = br_count(b), kv = br_count(b);
    else nu = du + 1, nv = dv + 1;
    if (b->bad || du < 1 || dv < 1 || du > DEG_MAX || dv > DEG_MAX || nu < 2 || nv < 2 || (double)nu * nv > (double)(b->end - b->p)) return b->bad = 1, 0;
    q = xalloc(sizeof *q * (size_t)nu * (size_t)nv), wt = xalloc(sizeof *wt * (size_t)nu * (size_t)nv);
    for (i = 0; i < nu * nv; i++) q[i] = br_v(b), wt[i] = ru || rv ? br_num(b) : 1;
    if (kind == 9) {
      k[0] = br_knots(b, ku, du, pu, nu, -1e300, &n[0], &fr[0]);
      if (k[0]) k[1] = br_knots(b, kv, dv, pv, nv, -1e300, &n[1], &fr[1]);
    }
    else for (j = 0; j < 2; j++) {
        k[j] = bez_knots(n[j] = j ? nv : nu);
        fr[j] = xalloc(sizeof(int) * (size_t)n[j]);
        for (i = 0; i < n[j]; i++) fr[j][i] = i;
      }
    if (m && k[0] && k[1] && !b->bad) {
      a = *b->id + 1;
      for (i = 0; i < n[0]; i++) for (j = 0; j < n[1]; j++) BR_PT(mat_pt(m, q[fr[0][i] * nv + fr[1][j]]));
      id = br_new(b);
      buf_fmt(b->o, "(BOUNDED_SURFACE()B_SPLINE_SURFACE(%d,%d,(", du, dv);
      for (i = 0; i < n[0]; i++) for (j = 0; j < n[1]; j++) buf_fmt(b->o, "%s#%d%s", j ? "," : i ? ",(" : "(", a + i * n[1] + j, j + 1 == n[1] ? ")" : "");
      buf_str(b->o, "),.U.,.F.,.F.,.F.)B_SPLINE_SURFACE_WITH_KNOTS(");
      for (i = 0; i < n[0] + du + 1; i++) buf_str(b->o, i ? ",1" : "(1");
      for (i = 0; i < n[1] + dv + 1; i++) buf_str(b->o, i ? ",1" : "),(1");
      for (i = 0; i < n[0] + du + 1; i++) buf_fmt(b->o, i ? ",%.17g" : "),(%.17g", k[0][i]);
      for (i = 0; i < n[1] + dv + 1; i++) buf_fmt(b->o, i ? ",%.17g" : "),(%.17g", k[1][i]);
      buf_str(b->o, "),.U.)");
      if (ru || rv) {
        buf_str(b->o, "RATIONAL_B_SPLINE_SURFACE((");
        for (i = 0; i < n[0]; i++) for (j = 0; j < n[1]; j++) buf_fmt(b->o, "%s%.17g%s", j ? "," : i ? ",(" : "(", wt[fr[0][i] * nv + fr[1][j]], j + 1 == n[1] ? ")" : "");
        buf_str(b->o, "))");
      }
      buf_str(b->o, ");\n");
    }
    free(q), free(wt), free(k[0]), free(k[1]), free(fr[0]), free(fr[1]);
  }
  if (id && off != 0) {
    i = id;
    id = br_new(b);
    buf_fmt(b->o, "OFFSET_SURFACE('',#%d,%.17g,.F.);\n", i, off * vlen(mat_dir(m, v3(1, 0, 0))) * (*flip ? -1 : 1));
  }
  return id;
}
static int br_section(BRep *b, const char *w) {              /* goes to "name count" at the start of a line */
  const char *q = b->p;
  size_t l = strlen(w);
  for (; (q = strstr(q, w)); q += l) if (q[-1] == '\n' && isspace((unsigned char)q[l])) {
      b->p = q + l;
      return br_count(b);
    }
  b->bad = 1;
  return 0;
}
static BSub br_sub(BRep *b, int before) {                    /* shapes are counted from the end of the list */
  char w[32];
  BSub s = { -1, 0, 0 };
  br_word(b, w, sizeof w);
  if (*w == '*' || !*w) return s;
  s.o = *w;
  s.i = b->ns - atoi(w + 1);
  s.loc = br_int(b);
  if (s.i < 0 || s.i >= before || s.loc < 0 || s.loc > b->nloc) b->bad = 1, s.i = -1;
  return s;
}
static BSub br_parse(BRep *b, const char *t, size_t n) {
  int i, k;
  char w[40];
  BSub root = { -1, 0, 0 };
  const char *v = strstr(t, "CASCADE Topology V");
  b->p = t, b->end = t + n;
  if (!v) return b->bad = 1, root;
  b->ver = atoi(v + 18);
  k = br_section(b, "Locations");
  b->loc = xalloc(sizeof(Mat) * (size_t)(k + 1));
  b->loc[0] = mat_id();
  for (i = 1; i <= k && !b->bad; i++) {
    Mat m = mat_id();
    if (br_int(b) == 1) {
      int r, c;
      for (r = 0; r < 3; r++) for (c = 0; c < 4; c++) m.m[r][c] = br_num(b);
    }
    else for (;;) {
        int l = br_int(b), e;
        Mat q;
        if (!l || b->bad) break;
        e = br_int(b);
        if (l < 1 || l >= i || abs(e) > 1000) {
          b->bad = 1;
          break;
        }
        q = b->loc[l];
        if (e < 0) {
          double d = mat_det(&q);
          Mat x = mat_id();
          int r, c;
          if (fabs(d) < 1e-12) {
            b->bad = 1;
            break;
          }
          for (r = 0; r < 3; r++) for (c = 0; c < 3; c++) x.m[c][r] = (q.m[(r + 1) % 3][(c + 1) % 3] * q.m[(r + 2) % 3][(c + 2) % 3] - q.m[(r + 1) % 3][(c + 2) % 3] * q.m[(r + 2) % 3][(c + 1) % 3]) / d;
          {
            V3 o = mat_dir(&x, v3(q.m[0][3], q.m[1][3], q.m[2][3]));
            x.m[0][3] = -o.x, x.m[1][3] = -o.y, x.m[2][3] = -o.z;
          }
          q = x, e = -e;
        }
        while (e-- > 0) m = mat_mul(&q, &m);
      }
    b->loc[i] = m;
    b->nloc = i;
  }
  k = br_section(b, "Curves");
  b->cv = xalloc(sizeof *b->cv * (size_t)(k + 1));
  for (; b->ncv < k && !b->bad; b->ncv++) b->cv[b->ncv] = b->p, br_curve(b, NULL, 0, 0);
  k = br_section(b, "Surfaces");
  b->sf = xalloc(sizeof *b->sf * (size_t)(k + 1));
  for (; b->nsf < k && !b->bad; b->nsf++) b->sf[b->nsf] = b->p, br_surface(b, NULL, 0, NULL, 0);
  b->ns = br_section(b, "TShapes");
  b->s = xalloc(sizeof *b->s * (size_t)(b->ns + 1));
  for (i = 0; i < b->ns && !b->bad; i++) {
    BShape *s = &b->s[i];
    br_word(b, s->k, sizeof s->k);
    s->geom = -1;
    if (!strcmp(s->k, "Ve")) br_num(b), s->p = br_v(b);
    else if (!strcmp(s->k, "Fa")) br_int(b), br_num(b), s->geom = br_int(b) - 1, s->loc = br_int(b);
    else if (!strcmp(s->k, "Ed")) {
      for (k = 0; k < 4; k++) br_num(b);
      while (!b->bad && (k = br_int(b))) {                   /* the curve in space; those on the faces are not needed */
        static const signed char skip[] = { 0, 0, 5, 6, 5, 2, 3, 4 };
        if (k == 1) s->geom = br_int(b) - 1, s->loc = br_int(b), s->t = br_num(b), br_num(b);
        else if (k < 1 || k > 7) b->bad = 1;
        else for (k = skip[k] + (b->ver == 2 && (k == 2 || k == 3) ? 4 : 0); k-- > 0; ) br_word(b, w, sizeof w);
      }
    }
    if (s->geom >= (*s->k == 'F' ? b->nsf : b->ncv) || s->loc < 0 || s->loc > b->nloc) b->bad = 1;
    do br_word(b, w, sizeof w); while (!b->bad && (strlen(w) != 7 || strspn(w, "01") != 7));
    while (!b->bad) {
      BSub q = br_sub(b, i);
      if (q.i < 0) break;
      PUSH(s->s, s->n, q);
    }
  }
  if (!b->bad) root = br_sub(b, b->ns);
  return root;
}
static int br_move(BRep *b, int at, int loc) {               /* the position loc inside the position at */
  uint64_t k = (uint64_t)at << 32 | (uint32_t)loc;
  int i, r, c, x;
  Mat m;
  if (!loc) return at;
  if ((x = hm_get(&b->move, k)) >= 0 && x) return x;
  m = mat_mul(&b->m[at], &b->loc[loc]);
  for (i = 0; i < b->nm; i++) {
    double d = 0;
    for (r = 0; r < 3; r++) for (c = 0; c < 4; c++) d = fmax(d, fabs(m.m[r][c] - b->m[i].m[r][c]));
    if (d < 1e-9) break;
  }
  if (i == b->nm) PUSH(b->m, b->nm, m);
  if ((size_t)(++b->nmove * 2) < b->move.cap) hm_put(&b->move, k, i);
  return i;
}
static int br_vertex(BRep *b, BSub v, int at) {
  uint64_t k;
  int id, p;
  at = br_move(b, at, v.loc);
  k = (uint64_t)v.i << 32 | (uint32_t)at;
  if ((id = hm_get(&b->done, k)) > 0) return id;
  p = BR_PT(mat_pt(&b->m[at], b->s[v.i].p));
  id = br_new(b);
  buf_fmt(b->o, "VERTEX_POINT('',#%d);\n", p);
  hm_put(&b->done, k, id);
  return id;
}
typedef struct { int id, a, b, fw; } BEdge;
static int br_edge(BRep *b, BSub e, int at, BEdge *o) {      /* 0: a point, or without a curve */
  const BShape *s = &b->s[e.i];
  uint64_t k;
  int i, v[2] = { 0, 0 }, c;
  at = br_move(b, at, e.loc);
  if (s->geom < 0) return 0;
  for (i = 0; i < s->n; i++) if (!strcmp(b->s[s->s[i].i].k, "Ve") && (s->s[i].o == '+' || s->s[i].o == '-')) v[s->s[i].o == '-'] = br_vertex(b, s->s[i], at);
  if (!v[0] || !v[1]) return 0;
  k = (uint64_t)e.i << 32 | (uint32_t)at;
  if ((o->id = hm_get(&b->done, k)) <= 0) {
    Mat m;
    i = br_move(b, at, s->loc);                              /* may move the list */
    m = b->m[i];
    b->p = b->cv[s->geom];
    c = br_curve(b, &m, s->t, 0);
    o->id = br_new(b);
    buf_fmt(b->o, "EDGE_CURVE('',#%d,#%d,#%d,.T.);\n", v[0], v[1], c);
    hm_put(&b->done, k, o->id);
  }
  o->fw = e.o == '+';
  o->a = v[!o->fw], o->b = v[o->fw];
  return 1;
}
/* puts the edges of a loop in order: they need not come so. A ring that hangs on a corner (at a seam) goes in there; straight back along
   the same edge only when nothing else goes on */
static void br_chain(BEdge *e, int n) {
  int i, k, at, end = 0;                                     /* e[0 .. end): in order */
  while (end < n) {
    BEdge x;
    int from = end;
    if (end) {                                               /* a closed ring with edges left over: where do they hang on? */
      for (at = 0, k = n; at < end && k == n; at++) for (k = end; k < n && e[k].a != e[at].b; k++) continue;
      if (k == n) at = end, k = end;
    }
    else at = 0, k = 0;
    x = e[k], e[k] = e[end], e[end++] = x;
    for (;;) {
      for (i = -1, k = end; k < n; k++) if (e[k].a == e[end - 1].b && (i < 0 || e[i].id == e[end - 1].id)) i = k;
      if (i < 0) break;
      x = e[i], e[i] = e[end], e[end++] = x;
    }
    if (at < from) {                                         /* turn: the new ones to their place */
      BEdge *t = xdup(e + at, sizeof *e * (size_t)(from - at));
      memmove(e + at, e + from, sizeof *e * (size_t)(end - from));
      memcpy(e + at + (end - from), t, sizeof *e * (size_t)(from - at));
      free(t);
    }
  }
}
static int br_face(BRep *b, BSub f, int at, int back) {
  const BShape *s = &b->s[f.i];
  int i, j, k, sf, flip = 0, *l = NULL, nl = 0, id;
  Mat m;
  at = br_move(b, at, f.loc);
  back ^= f.o == '-';
  if (s->geom < 0 || b->left-- <= 0) return 0;
  b->p = b->sf[s->geom];
  i = br_move(b, at, s->loc);
  m = b->m[i];
  sf = br_surface(b, &m, 0, &flip, 0);
  for (i = 0; i < s->n; i++) {
    const BShape *w = &b->s[s->s[i].i];
    BEdge *e = NULL, x;
    int n = 0, wa = br_move(b, at, s->s[i].loc);
    if (strcmp(w->k, "Wi")) continue;
    for (j = 0; j < w->n; j++) {
      BSub q = w->s[s->s[i].o == '-' ? w->n - 1 - j : j];
      if (strcmp(b->s[q.i].k, "Ed") || (q.o != '+' && q.o != '-')) continue;
      if (s->s[i].o == '-') q.o = q.o == '+' ? '-' : '+';
      if (br_edge(b, q, wa, &x)) PUSH(e, n, x);
    }
    br_chain(e, n);
    if (!n) continue;
    for (j = 0; j < n; j++) {
      k = br_new(b);
      buf_fmt(b->o, "ORIENTED_EDGE('',*,*,#%d,%s);\n", e[j].id, e[j].fw ? ".T." : ".F.");
      e[j].id = k;
    }
    k = br_new(b);
    buf_str(b->o, "EDGE_LOOP('',");
    for (j = 0; j < n; j++) buf_fmt(b->o, j ? ",#%d" : "(#%d", e[j].id);
    buf_str(b->o, "));\n");
    free(e);
    j = br_new(b);
    buf_fmt(b->o, "FACE_BOUND('',#%d,%s);\n", k, back ? ".F." : ".T.");
    PUSH(l, nl, j);
  }
  id = br_new(b);
  buf_str(b->o, "ADVANCED_FACE('',(");
  for (j = 0; j < nl; j++) buf_fmt(b->o, j ? ",#%d" : "#%d", l[j]);
  buf_fmt(b->o, "),#%d,%s);\n", sf, back ^ flip ? ".F." : ".T.");
  free(l);
  return id;
}
static int br_shell(BRep *b, BSub h, int at, int back) {     /* or a single face */
  const BShape *s = &b->s[h.i];
  int i, f, *l = NULL, n = 0;
  if (!strcmp(s->k, "Fa")) {
    if ((f = br_face(b, h, at, back))) PUSH(l, n, f);
  }
  else for (at = br_move(b, at, h.loc), back ^= h.o == '-', i = 0; i < s->n; i++) if (!strcmp(b->s[s->s[i].i].k, "Fa") && (f = br_face(b, s->s[i], at, back))) PUSH(l, n, f);
  if (!n) return 0;
  f = br_new(b);
  buf_str(b->o, "CLOSED_SHELL('',");
  for (i = 0; i < n; i++) buf_fmt(b->o, i ? ",#%d" : "(#%d", l[i]);
  buf_str(b->o, "));\n");
  free(l);
  return f;
}
static double br_size(const BRep *b, const BShape *s) {      /* something that is larger for the shell outside: the spread of its corners */
  V3 lo = v3(1e300, 1e300, 1e300), hi = v3(-1e300, -1e300, -1e300);
  int i, j, k, l;
  for (i = 0; i < s->n; i++) {
    const BShape *f = &b->s[s->s[i].i];
    for (j = 0; j < f->n; j++) {
      const BShape *w = &b->s[f->s[j].i];
      for (k = 0; k < w->n; k++) {
        const BShape *e = &b->s[w->s[k].i];
        for (l = 0; l < e->n; l++) {
          V3 p = mat_pt(&b->loc[e->s[l].loc], b->s[e->s[l].i].p);
          p = mat_pt(&b->loc[s->s[i].loc], mat_pt(&b->loc[f->s[j].loc], mat_pt(&b->loc[w->s[k].loc], p)));
          lo = v3(fmin(lo.x, p.x), fmin(lo.y, p.y), fmin(lo.z, p.z)), hi = v3(fmax(hi.x, p.x), fmax(hi.y, p.y), fmax(hi.z, p.z));
        }
      }
    }
  }
  return hi.x < lo.x ? 0 : vdist(lo, hi);
}
static int br_walk(BRep *b, BSub q, int at, int back, const char *name, int color, int deep) {       /* how many bodies */
  const BShape *s;
  int i, n = 0, *l = NULL, nl = 0, h, id;
  if (q.i < 0 || deep > 60 || b->left <= 0) return 0;
  s = &b->s[q.i];
  b->left--;
  if (*s->k == 'C') {
    for (at = br_move(b, at, q.loc), back ^= q.o == '-', i = 0; i < s->n; i++) n += br_walk(b, s->s[i], at, back, name, color, deep + 1);
    return n;
  }
  if (!strcmp(s->k, "So")) {
    double big = -1, d;
    for (at = br_move(b, at, q.loc), back ^= q.o == '-', i = 0; i < s->n; i++) if (!strcmp(b->s[s->s[i].i].k, "Sh") && (h = br_shell(b, s->s[i], at, back))) {
        PUSH(l, nl, h);
        if ((d = br_size(b, &b->s[s->s[i].i])) > big) big = d, h = l[0], l[0] = l[nl - 1], l[nl - 1] = h;
      }
  }
  else if (b->sheets && (!strcmp(s->k, "Sh") || !strcmp(s->k, "Fa")) && (h = br_shell(b, q, at, back))) PUSH(l, nl, h);
  if (!nl) return 0;
  id = br_new(b);
  buf_str(b->o, *s->k == 'S' && s->k[1] == 'o' ? nl > 1 ? "BREP_WITH_VOIDS('" : "MANIFOLD_SOLID_BREP('" : "SHELL_BASED_SURFACE_MODEL('");
  for (; *name; name++) buf_add(b->o, *name == '\'' ? "''" : name, *name == '\'' ? 2 : 1);
  buf_fmt(b->o, s->k[1] == 'o' ? "',#%d" : "',(#%d)", l[0]);
  for (i = 1; i < nl; i++) buf_fmt(b->o, i > 1 ? ",#%d" : ",(#%d", l[i]);
  buf_str(b->o, nl > 1 ? "));\n" : ");\n");
  free(l);
  if (color >= 0) {
    i = br_new(b);
    buf_fmt(b->o, "COLOUR_RGB('',%.6f,%.6f,%.6f);\n", (color >> 16 & 255) / 255., (color >> 8 & 255) / 255., (color & 255) / 255.);
    br_new(b);
    buf_fmt(b->o, "STYLED_ITEM('',(#%d),#%d);\n", i, id);
  }
  return 1;
}
/* the solids of one BRep text as STEP records; -1 when it cannot be read */
static int brep_step(const char *t, size_t n, const Mat *m, const char *name, int color, int sheets, Buf *o, int *id) {
  BRep b = {0};
  BSub root;
  int i, r = -1;
  size_t was = o->n;
  b.o = o, b.id = id, b.sheets = sheets;
  b.left = 400000;
  root = br_parse(&b, t, n);
  if (!b.bad && root.i >= 0) {
    int refs = 16;
    for (i = 0; i < b.ns; i++) refs += b.s[i].n;
    b.done = hm_new(refs * 8), b.move = hm_new(refs * 4);
    PUSH(b.m, b.nm, *m);
    r = br_walk(&b, root, 0, 0, name, color, 0);
    if (b.bad) r = -1;
  }
  if (r < 0) o->n = was;
  for (i = 0; i < b.ns; i++) free(b.s[i].s);
  free(b.s), free(b.cv), free(b.sf), free(b.loc), free(b.m), free(b.done.h), free(b.move.h);
  return r;
}
/* the XML: just what a document needs */
static const char *xm_find(const char *p, const char *e, const char *w) {
  size_t l = strlen(w);
  for (; p && p + l <= e; p++) {
    if (!(p = memchr(p, *w, (size_t)(e - p))) || p + l > e) return NULL;
    if (!memcmp(p, w, l)) return p;
  }
  return NULL;
}
static int xm_attr(const char *p, const char *e, const char *a, char *o, size_t cap_) {      /* of the first tag at or after p that has it */
  char w[40];
  size_t n = 0;
  *o = 0;
  snprintf(w, sizeof w, " %s=\"", a);
  if (!(p = xm_find(p, e, w))) return 0;
  for (p += strlen(w); p < e && *p != '"' && n + 5 < cap_; ) {
    static const struct { const char *w; char c; } en[] = { { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&quot;", '"' }, { "&apos;", '\'' } };
    int i;
    if (*p == '&') {
      for (i = 0; i < COUNT(en); i++) if (!strncmp(p, en[i].w, strlen(en[i].w))) break;
      if (i < COUNT(en)) {
        o[n++] = en[i].c, p += strlen(en[i].w);
        continue;
      }
      if (p[1] == '#') {
        char *q;
        unsigned long c = p[2] == 'x' ? strtoul(p + 3, &q, 16) : strtoul(p + 2, &q, 10);
        if (c >= 32 && c < 0x110000) n += (size_t)u8_put(o + n, (uint32_t)c);
        p = *q == ';' ? q + 1 : q;
        continue;
      }
    }
    o[n++] = *p++;
  }
  o[n] = 0;
  return 1;
}
typedef struct { const char *p, *e; } Span;
static Span xm_prop(Span x, const char *name) {
  char w[80];
  Span r = { NULL, NULL };
  snprintf(w, sizeof w, "<Property name=\"%s\"", name);
  if ((r.p = xm_find(x.p, x.e, w)) && !(r.e = xm_find(r.p, x.e, "</Property>"))) r.p = NULL;
  if (r.p) r.p += strlen(w);
  return r;
}
typedef struct {
  char name[96], label[96], type[64];
  Span x;
  int seen, held, used;                                      /* visible; inside a part or a body; taken in by another shape */
  int *kid, nk;
  Mat at;
  int color;
} FObj;
typedef struct {
  const unsigned char *z;
  size_t n;
  FObj *f;
  int nf, all, id, bad, hidden, left;
  Buf o;
} FDoc;
static int fc_find(const FDoc *d, const char *name) {
  int i;
  for (i = 0; i < d->nf; i++) if (!strcmp(d->f[i].name, name)) return i;
  return -1;
}
static int fc_is(const FObj *f, const char *w) {
  return !strncmp(f->type, w, strlen(w));
}
static int fc_group(const FObj *f) {
  return fc_is(f, "App::Part") || fc_is(f, "App::LinkGroup") || fc_is(f, "Assembly::AssemblyObject") || fc_is(f, "App::DocumentObjectGroup");
}
static Mat fc_place(Span x) {
  char t[40];
  static const char *const a[] = { "Px", "Py", "Pz", "Q0", "Q1", "Q2", "Q3" };
  double v[7], l;
  Mat m = mat_id();
  int i;
  if (!x.p) return m;
  for (i = 0; i < 7; i++) v[i] = xm_attr(x.p, x.e, a[i], t, sizeof t) ? atof(t) : 0;
  l = sqrt(v[3] * v[3] + v[4] * v[4] + v[5] * v[5] + v[6] * v[6]);
  if (l > 1e-9 && isfinite(l)) {
    double q0 = v[3] / l, q1 = v[4] / l, q2 = v[5] / l, w = v[6] / l;
    m.m[0][0] = 1 - 2 * (q1 * q1 + q2 * q2), m.m[0][1] = 2 * (q0 * q1 - q2 * w), m.m[0][2] = 2 * (q0 * q2 + q1 * w);
    m.m[1][0] = 2 * (q0 * q1 + q2 * w), m.m[1][1] = 1 - 2 * (q0 * q0 + q2 * q2), m.m[1][2] = 2 * (q1 * q2 - q0 * w);
    m.m[2][0] = 2 * (q0 * q2 - q1 * w), m.m[2][1] = 2 * (q1 * q2 + q0 * w), m.m[2][2] = 1 - 2 * (q0 * q0 + q1 * q1);
  }
  for (i = 0; i < 3; i++) m.m[i][3] = isfinite(v[i]) ? v[i] : 0;
  return m;
}
static void fc_put(FDoc *d, int i, Mat m, int show, const char *label, int deep) {      /* m: where its container is */
  FObj *f = &d->f[i];
  Span x;
  char t[160];
  int k;
  if (deep > 20 || d->left-- <= 0) return;
  if (fc_is(f, "App::Link") && !fc_is(f, "App::LinkGroup")) {
    if (!show && !f->seen && !d->all) {
      d->hidden++;
      return;
    }
    x = xm_prop(f->x, "LinkedObject");
    if (!x.p || !xm_attr(x.p, x.e, "name", t, sizeof t) || (k = fc_find(d, t)) < 0) {
      d->bad++;
      return;
    }
    m = mat_mul(&m, &f->at);
    x = xm_prop(f->x, "LinkTransform");
    if (!(x.p && xm_find(x.p, x.e, "\"true\""))) {           /* in place of the original's own position */
      Frame g;
      Mat inv, *a = &d->f[k].at;
      g.o = v3(a->m[0][3], a->m[1][3], a->m[2][3]), g.x = v3(a->m[0][0], a->m[1][0], a->m[2][0]), g.y = v3(a->m[0][1], a->m[1][1], a->m[2][1]), g.z = v3(a->m[0][2], a->m[1][2], a->m[2][2]);
      inv = frame_inv(&g);
      m = mat_mul(&m, &inv);
    }
    fc_put(d, k, m, 1, f->label, deep + 1);
    return;
  }
  if (fc_group(f)) {
    int plain = fc_is(f, "App::DocumentObjectGroup");
    if (!plain && !show && !f->seen && !d->all) {
      d->hidden++;
      return;
    }
    if (!plain) m = mat_mul(&m, &f->at);
    for (k = 0; k < f->nk; k++) fc_put(d, f->kid[k], m, 0, NULL, deep + 1);
    return;
  }
  if (fc_is(f, "Sketcher::") || fc_is(f, "Part::Part2D") || fc_is(f, "App::") || (fc_is(f, "PartDesign::") && f->held && !fc_is(f, "PartDesign::Body")) || fc_is(f, "PartDesign::Plane") || fc_is(f, "PartDesign::Line") || fc_is(f, "PartDesign::Point") || fc_is(f, "PartDesign::Coord")) return;
  x = xm_prop(f->x, "Shape");
  if (!x.p || !xm_attr(x.p, x.e, "file", t, sizeof t) || !*t) return;
  if (!show && !f->seen && (!d->all || f->used)) {
    d->hidden += !f->used;
    return;
  }
  {
    size_t n = 0;
    char *s = zip_get(d->z, d->n, t, &n);
    if (!s || (n && brep_step(s, n, &m, label ? label : f->label, f->color, 1, &d->o, &d->id) < 0)) d->bad++;
    free(s);
  }
}
static int import_freecad(Doc *doc, const unsigned char *z, size_t zn, char *err, size_t cap_) {
  FDoc d = {0};
  size_t n = 0, gn = 0;
  char *s = zip_get(z, zn, "Document.xml", &n), *g = s ? zip_get(z, zn, "GuiDocument.xml", &gn) : NULL, t[160], *q;
  const char *p, *e;
  int i, k, ok = 0, pass;
  if (!s) {
    snprintf(err, cap_, _("Not a FreeCAD file"));
    return 0;
  }
  d.z = z, d.n = zn;
  e = s + n;
  p = xm_find(s, e, "<Objects");
  while (p && (p = xm_find(p, e, "<Object ")) && d.nf < 20000) {      /* first the list with the types, then the data */
    FObj o = {0};
    const char *end = memchr(p, '>', (size_t)(e - p));
    if (!end || !xm_attr(p, end, "type", o.type, sizeof o.type)) break;
    xm_attr(p, end, "name", o.name, sizeof o.name);
    o.at = mat_id();
    o.color = -1;
    PUSH(d.f, d.nf, o);
    p = end;
  }
  p = xm_find(s, e, "<ObjectData");
  for (i = 0; p && (p = xm_find(p, e, "<Object ")); ) {
    const char *end = xm_find(p, e, "</Object>");
    FObj *f;
    if (!end) break;
    xm_attr(p, end, "name", t, sizeof t);
    if (i < d.nf && strcmp(d.f[i].name, t)) i = fc_find(&d, t);
    if (i >= 0 && i < d.nf) {
      Span x;
      f = &d.f[i];
      f->x.p = p, f->x.e = end;
      x = xm_prop(f->x, "Label");
      if (!x.p || !xm_attr(x.p, x.e, "value", f->label, 60) || !*f->label) snprintf(f->label, 60, "%s", f->name);
      x = xm_prop(f->x, "Placement");
      if (!x.p) x = xm_prop(f->x, "LinkPlacement");
      f->at = fc_place(x);
      x = xm_prop(f->x, "Visibility");
      f->seen = !x.p || xm_find(x.p, x.e, "\"true\"") != NULL;
    }
    i = i < 0 ? 0 : i + 1;
    p = end;
  }
  for (p = g; g && (p = xm_find(p, g + gn, "<ViewProvider ")); ) {     /* the eye and the colour */
    const char *end = xm_find(p, g + gn, "</ViewProvider>");
    Span x = { p, end }, v;
    uint32_t c = 0xCCCCCC;
    if (!end) break;
    xm_attr(p, end, "name", t, sizeof t);
    if ((i = fc_find(&d, t)) >= 0) {
      v = xm_prop(x, "Visibility");
      if (v.p) d.f[i].seen = xm_find(v.p, v.e, "\"true\"") != NULL;
      v = xm_prop(x, "ShapeColor");
      if (v.p && xm_attr(v.p, v.e, "value", t, sizeof t)) c = (uint32_t)strtoul(t, NULL, 10) >> 8;
      v = xm_prop(x, "ShapeAppearance");
      if (v.p && xm_attr(v.p, v.e, "file", t, sizeof t)) {
        size_t an = 0;
        unsigned char *a = (unsigned char *)zip_get(z, zn, t, &an);
        if (a && an >= 12 && le(a, 4) >= 1) c = le(a + 8, 4) >> 8;
        free(a);
      }
      if (c != 0xCCCCCC && c != 0xCBCBCB) d.f[i].color = (int)c;               /* the grey nobody chose stays ours */
    }
    p = end;
  }
  for (i = 0; i < d.nf; i++) {                               /* who holds whom */
    FObj *f = &d.f[i];
    static const char *const list[] = { "Group", "ElementList" };
    int body = fc_is(f, "PartDesign::Body"), grp = body || fc_group(f);
    if (!f->x.p) continue;
    if (grp) for (k = 0; k < 2; k++) {
        Span x = xm_prop(f->x, list[k]);
        for (p = x.p; p && (p = xm_find(p, x.e, "<Link ")); p++) {
          int j = xm_attr(p, x.e, "value", t, sizeof t) ? fc_find(&d, t) : -1;
          if (j < 0 || j == i || d.f[j].held) continue;
          d.f[j].held = 1;
          PUSH(f->kid, f->nk, j);
        }
      }
    else if (!fc_is(f, "App::") && !fc_is(f, "Sketcher::") && !fc_is(f, "PartDesign::")) {
      for (p = f->x.p; (p = xm_find(p, f->x.e, "<Link ")); p++) {
        int j = xm_attr(p, f->x.e, "value", t, sizeof t) ? fc_find(&d, t) : -1;
        if (j >= 0 && j != i) d.f[j].used = 1;
      }
    }
  }
  buf_str(&d.o, "DATA;\n");
  for (pass = 0; pass < 2 && !d.id; pass++) {                /* what is shown; when that is nothing, everything */
    d.all = pass, d.hidden = 0, d.left = 100000;
    for (i = 0; i < d.nf; i++) if (!d.f[i].held) fc_put(&d, i, mat_id(), 0, NULL, 0);
  }
  buf_str(&d.o, "ENDSEC;\n");
  if (d.id) ok = import_step(doc, d.o.p, err, cap_);
  q = err + strlen(err);
  if (!ok) snprintf(err, cap_, d.bad ? _("The shape data could not be read") : _("No solid was found"));
  else if (d.bad) snprintf(q, cap_ - (size_t)(q - err), _("%sParts that could not be read: %d"), *err ? _(". ") : "", d.bad);
  else if (d.hidden) snprintf(q, cap_ - (size_t)(q - err), _("%sObjects hidden in FreeCAD, not read: %d"), *err ? _(". ") : "", d.hidden);
  for (i = 0; i < d.nf; i++) free(d.f[i].kid);
  free(d.f), free(d.o.p), free(s), free(g);
  return ok;
}
static int import_mesh(Doc *d, const char *path, const unsigned char *b, size_t n, char *err, size_t cap_) {      /* one step for each object that has a shape */
  cats_scene s;
  uint32_t i, j, k, hidden = 0, smooth = 0, *t, *use, shown = 0;
  int made = 0, more = 0;
  size_t l;
  if (!mesh_load(path, b, n, &s, err, cap_)) return 0;
  for (i = 0; i < s.nnode; i++) shown += cats__shown(&s, i);
  for (i = 0; i < s.nnode; i++) if (s.node[i].mirror && (cats__shown(&s, i) || !shown)) cats_scene_mirror(&s, i);
  cats_scene_convert(&s, CATS_UP_Z, .001);                   /* what has no unit is taken as millimetres */
  use = xalloc(sizeof *use * ((size_t)s.nmaterial + 1));
  for (i = 0; i < s.nnode && !s.err; i++) {
    const cats_node *q = &s.node[i];
    const cats_mesh *m = q->mesh < 0 ? NULL : &s.mesh[q->mesh];
    double w[12], p[3];
    TB o = {0};
    Feat *f;
    if (!m || !m->nf) continue;
    if (shown && !cats__shown(&s, i)) {
      hidden++;
      continue;
    }
    if (made >= 2000) {
      more++;
      continue;
    }
    smooth += q->subdiv > 0;
    cats_scene_world(&s, i, w);
    memset(use, 0, sizeof *use * ((size_t)s.nmaterial + 1));
    for (j = 0; j < m->nv; j++) {
      cats_mat_pt(w, m->pos + (size_t)j * 3, p);
      tb_v(&o, isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]) ? v3(p[0], p[1], p[2]) : v3(0, 0, 0));
    }
    t = xalloc(sizeof *t * 3 * cats_mesh_most(m));
    for (j = 0; j < m->nf; j++) {
      uint32_t c = cats_mesh_tris(m, j, t);
      int turn = cats_mat_det(w) < 0;
      for (k = 0; k < c; k++) tb_t(&o, (int)m->corner[t[k * 3]], (int)m->corner[t[k * 3 + (turn ? 2 : 1)]], (int)m->corner[t[k * 3 + (turn ? 1 : 2)]], 0);
      if (m->mat[j] >= 0) use[m->mat[j]] += c;
    }
    free(t);
    if (!o.nt) {
      free(o.v), free(o.t);
      continue;
    }
    f = doc_add(d, F_MESH);
    f->mesh = mesh_faces(&o);
    if (f->mesh->nt) made++;
    if (!ext_is(path, "stl") && !ext_is(path, "ply") && !ext_is(path, "off")) {         /* these have no names */
      Look *k_ = doc_look(d, f->id);
      const char *name = *q->name ? q->name : m->name;
      if (*name) cats__name(f->name, sizeof f->name, name, strlen(name)), cats__name(k_->name, sizeof k_->name, name, strlen(name));
      for (j = k = 0; j < s.nmaterial; j++) if (use[j] > use[k]) k = j;
      if (s.nmaterial && use[k] && s.material[k].picture < 0) k_->color = cats__byte(cats_to_srgb(s.material[k].color[0])) << 16 | cats__byte(cats_to_srgb(s.material[k].color[1])) << 8 | cats__byte(cats_to_srgb(s.material[k].color[2]));
    }
  }
#define NOTE(...) l = strlen(err), snprintf(err + l, cap_ - l, "%s", l ? _(". ") : ""), l = strlen(err), snprintf(err + l, cap_ - l, __VA_ARGS__)
  if (s.err) snprintf(err, cap_, _("Out of memory"));
  else if (made) {
    if (hidden) { NOTE(_("Hidden objects, not read: %u"), (unsigned)hidden); }
    if (s.skipped) { NOTE(_("Objects that are not faces, such as curves and text, not read: %u"), (unsigned)s.skipped); }
    if (smooth) { NOTE(_("Subdivisions not applied: %u"), (unsigned)smooth); }
    if (more) { NOTE(_("Left out because there are too many: %d"), more); }
  }
#undef NOTE
  free(use), cats_scene_free(&s);
  return made > 0;
}
int doc_import(Doc *d, const char *path, int sketch, char *err, size_t cap_) {
  size_t n = 0;
  unsigned char *b = file_read(path, &n);
  char *s = (char *)b;
  int ok = 0, k0 = 0;
  if (cap_) *err = 0;
  if (!b) {
    snprintf(err, cap_, _("Cannot open %s"), path);
    return 0;
  }
  if (ext_is(path, "dxf")) {
    Feat *f;
    if (sketch < 0) {
      Ref r = {0};
      f = doc_add(d, F_SKETCH);
      r.kind = R_XY;
      feat_ref(f, 0, r);
      sketch = (int)(f - d->f);
    }
    ok = import_dxf(d->f[sketch].sk, s) > 0;
    doc_touch(d, sketch);
    if (!ok) snprintf(err, cap_, _("No lines, circles, arcs or polylines were found"));
    free(b);
    return ok;
  }
  if (ext_is(path, "step") || ext_is(path, "stp")) {
    ok = import_step(d, s, err, cap_);
    free(b);
    return ok;
  }
  if (ext_is(path, "fcstd")) {
    ok = import_freecad(d, b, n, err, cap_);
    free(b);
    return ok;
  }
  if (ext_is(path, "brep") || ext_is(path, "brp")) {
    Buf o = {0};
    Mat m = mat_id();
    buf_str(&o, "DATA;\n");
    ok = brep_step(s, n, &m, "", -1, 1, &o, &k0) > 0;
    buf_str(&o, "ENDSEC;\n");
    ok = ok && import_step(d, o.p, err, cap_);
    if (!ok && !*err) snprintf(err, cap_, _("No BRep solid was found"));
    free(o.p);
    free(b);
    return ok;
  }
  if (mesh_format(path, 0) >= 0) ok = import_mesh(d, path, b, n, err, cap_);
  else snprintf(err, cap_, _("These can be read: bcad step fcstd brep stl 3mf obj glb gltf fbx dae 3ds blend ply off dxf"));
  if (!ok && !*err) snprintf(err, cap_, _("No shape was found"));
  free(b);
  return ok;
}
