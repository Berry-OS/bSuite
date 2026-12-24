/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * doc.c - geometry (matrices, Bezier paths, strokes, curve fitting, booleans) and the document (objects,
 * selection, history, commands).
 */
#include "il.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── points and matrices ───────────────────────────────────────────── */
double dist(Pt a, Pt b) {
  return hypot(a.x - b.x, a.y - b.y);
}
Pt unit(Pt a) {
  double l = hypot(a.x, a.y);
  return l > 1e-12 ? mul(a, 1 / l) : pt(0, 0);
}
Mat mat_mul(Mat a, Mat b) {
  return (Mat) {
    a.a * b.a + a.c * b.b, a.b * b.a + a.d * b.b, a.a * b.c + a.c * b.d, a.b * b.c + a.d * b.d, a.a * b.e + a.c * b.f + a.e, a.b * b.e + a.d * b.f + a.f
  };
}
Mat mat_inv(Mat m) {
  double k = m.a * m.d - m.b * m.c;
  if (fabs(k) < 1e-18) return MAT_ID;
  k = 1 / k;
  return (Mat) {
    m.d * k, -m.b * k, -m.c * k, m.a * k, (m.c * m.f - m.d * m.e) * k, (m.b * m.e - m.a * m.f) * k
  };
}
Pt mat_pt(Mat m, Pt p) {
  return pt(m.a * p.x + m.c * p.y + m.e, m.b * p.x + m.d * p.y + m.f);
}
Mat mat_move(double x, double y) {
  return (Mat) {
    1, 0, 0, 1, x, y
  };
}
Mat mat_scale(double sx, double sy, Pt c) {
  return (Mat) {
    sx, 0, 0, sy, c.x - sx * c.x, c.y - sy * c.y
  };
}
Mat mat_rot(double deg, Pt c) {
  double s = sin(deg * PI / 180), k = cos(deg * PI / 180);
  if (fmod(deg, 90) == 0) {
    s = round(s);
    k = round(k);
  }
  return (Mat) {
    k, s, -s, k, c.x - k * c.x + s * c.y, c.y - s * c.x - k * c.y
  };
}
Mat mat_shear(double kx, double ky, Pt c) {
  return (Mat) {
    1, ky, kx, 1, -kx * c.y, -ky * c.x
  };
}
double mat_size(Mat m) {
  return sqrt(fabs(m.a * m.d - m.b * m.c));
}
void rc_pt(Rc *r, Pt p) {
  if (p.x < r->x0) r->x0 = p.x;
  if (p.x > r->x1) r->x1 = p.x;
  if (p.y < r->y0) r->y0 = p.y;
  if (p.y > r->y1) r->y1 = p.y;
}
void rc_add(Rc *r, Rc a) {
  if (rc_ok(a)) {
    rc_pt(r, pt(a.x0, a.y0));
    rc_pt(r, pt(a.x1, a.y1));
  }
}
Rc rc_grow(Rc r, double d) {
  return rc_ok(r) ? (Rc) {
    r.x0 - d, r.y0 - d, r.x1 + d, r.y1 + d
} :
  r;
}
Rc rc_xform(Mat m, Rc r) {
  Rc o = RC_NONE;
  if (!rc_ok(r)) return o;
  rc_pt(&o, mat_pt(m, pt(r.x0, r.y0)));
  rc_pt(&o, mat_pt(m, pt(r.x1, r.y0)));
  rc_pt(&o, mat_pt(m, pt(r.x1, r.y1)));
  rc_pt(&o, mat_pt(m, pt(r.x0, r.y1)));
  return o;
}

/* ── paths ─────────────────────────────────────────────────────────── */
Sub *path_sub(Path *p, int closed) {
  p->s = xrealloc(p->s, sizeof(Sub) * (size_t)(p->n + 1));
  memset(&p->s[p->n], 0, sizeof(Sub));
  p->s[p->n].closed = closed;
  return &p->s[p->n++];
}
Anchor *sub_add(Sub *s, Pt p, Pt i, Pt o, int smooth) {
  if (s->n == s->cap) {
    s->cap = s->cap ? s->cap * 2 : 8;
    s->a = xrealloc(s->a, sizeof(Anchor) * (size_t)s->cap);
  }
  s->a[s->n] = (Anchor) {
    p, i, o, (uint8_t)smooth, 0
  };
  return &s->a[s->n++];
}
void path_free(Path *p) {
  int i;
  for (i = 0; i < p->n; i++) free(p->s[i].a);
  free(p->s);
  p->s = NULL;
  p->n = 0;
}
void path_join(Path *a, const Path *b) {
  int i;
  for (i = 0; i < b->n; i++) {
    Sub *s = path_sub(a, b->s[i].closed);
    s->n = s->cap = b->s[i].n;
    s->a = xrealloc(NULL, sizeof(Anchor) * (size_t)(s->n + 1));
    if (s->n) memcpy(s->a, b->s[i].a, sizeof(Anchor) * (size_t)s->n);
  }
}
Path path_dup(const Path *p) {
  Path o = {0};
  path_join(&o, p);
  return o;
}
void path_del_sub(Path *p, int s) {
  free(p->s[s].a);
  memmove(p->s + s, p->s + s + 1, sizeof(Sub) * (size_t)(p->n - s - 1));
  p->n--;
}
void sub_del(Sub *s, int i) {
  memmove(s->a + i, s->a + i + 1, sizeof(Anchor) * (size_t)(s->n - i - 1));
  s->n--;
}
void sub_reverse(Sub *s) {
  int i, j;
  for (i = 0, j = s->n - 1; i < j; i++, j--) {
    Anchor t = s->a[i];
    s->a[i] = s->a[j];
    s->a[j] = t;
  }
  for (i = 0; i < s->n; i++) {
    Pt t = s->a[i].i;
    s->a[i].i = s->a[i].o;
    s->a[i].o = t;
  }
}
void path_xform(Path *p, Mat m) {
  int i, j;
  for (i = 0; i < p->n; i++) for (j = 0; j < p->s[i].n; j++) {
      Anchor *a = &p->s[i].a[j];
      a->p = mat_pt(m, a->p);
      a->i = mat_pt(m, a->i);
      a->o = mat_pt(m, a->o);
    }
}
int sub_segs(const Sub *s) {
  return s->n < 2 ? 0 : s->closed ? s->n : s->n - 1;
}
void sub_seg(const Sub *s, int k, Pt q[4]) {
  const Anchor *a = &s->a[k], *b = &s->a[(k + 1) % s->n];
  q[0] = a->p;
  q[1] = a->o;
  q[2] = b->i;
  q[3] = b->p;
}
Pt bez_at(const Pt q[4], double t) {
  double u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
  return pt(a * q[0].x + b * q[1].x + c * q[2].x + d * q[3].x, a * q[0].y + b * q[1].y + c * q[2].y + d * q[3].y);
}
static Pt bez_d(const Pt q[4], double t) {
  double u = 1 - t, a = 3 * u * u, b = 6 * u * t, c = 3 * t * t;
  return add(add(mul(sub(q[1], q[0]), a), mul(sub(q[2], q[1]), b)), mul(sub(q[3], q[2]), c));
}
Pt bez_tan(const Pt q[4], double t) {
  Pt d = bez_d(q, t);
  if (hypot(d.x, d.y) < 1e-9) d = t < .5 ? sub(bez_at(q, t + 1e-3), bez_at(q, t)) : sub(bez_at(q, t), bez_at(q, t - 1e-3));
  return unit(d);
}
void bez_split(const Pt q[4], double t, Pt a[4], Pt b[4]) {
  Pt p01 = lerp(q[0], q[1], t), p12 = lerp(q[1], q[2], t), p23 = lerp(q[2], q[3], t), l = lerp(p01, p12, t), r = lerp(p12, p23, t), m = lerp(l, r, t), e = q[3];
  a[0] = q[0];
  a[1] = p01;
  a[2] = l;
  a[3] = m;
  b[0] = m;
  b[1] = r;
  b[2] = p23;
  b[3] = e;
}
static int is_line(const Pt q[4]) {
  double l = dist(q[0], q[3]), e = 1e-9 + l * 1e-9;
  Pt d = unit(sub(q[3], q[0]));
  double a, b;
  if (dist(q[0], q[1]) <= e && dist(q[2], q[3]) <= e) return 1;
  if (l < 1e-9) return 0;                                 /* a loop back to its start */
  a = dot(sub(q[1], q[0]), d);
  b = dot(sub(q[2], q[0]), d);
  return fabs(cross(sub(q[1], q[0]), d)) <= e && fabs(cross(sub(q[2], q[0]), d)) <= e && a >= -e && b >= -e && a <= l + e && b <= l + e;
}
int sub_insert(Sub *s, int k, double t) {
  Pt q[4], a[4], b[4];
  int j = (k + 1) % s->n, line;
  Anchor n;
  sub_seg(s, k, q);
  line = is_line(q);
  bez_split(q, t, a, b);
  if (line) n = (Anchor) {
    lerp(q[0], q[3], t), lerp(q[0], q[3], t), lerp(q[0], q[3], t), 0, 0
  };
  else {
    s->a[k].o = a[1];
    s->a[j].i = b[2];
    n = (Anchor) {
      a[3], a[2], b[1], 1, 0
    };
  }
  sub_add(s, n.p, n.i, n.o, n.smooth);
  memmove(s->a + k + 2, s->a + k + 1, sizeof(Anchor) * (size_t)(s->n - k - 2));
  s->a[k + 1] = n;
  return k + 1;
}
static void quad_roots(double a, double b, double c, double *t, int *n) {
  double d;
  if (fabs(a) < 1e-12 * (fabs(b) + fabs(c)) + 1e-300) {
    if (fabs(b) > 1e-300) t[(*n)++] = -c / b;
    return;
  }
  d = b * b - 4 * a * c;
  if (d < 0) return;
  d = sqrt(d);
  t[(*n)++] = (-b + d) / (2 * a);
  t[(*n)++] = (-b - d) / (2 * a);
}
static int extrema(const Pt q[4], double *t) {             /* parameters inside (0, 1) where x or y turns, sorted */
  double r[4];
  int n = 0, m = 0, i, j;
#define AX(F) quad_roots(-q[0].F + 3 * q[1].F - 3 * q[2].F + q[3].F, 2 * (q[0].F - 2 * q[1].F + q[2].F), q[1].F - q[0].F, r, &n)
  AX(x);
  AX(y);
#undef AX
  for (i = 0; i < n; i++) if (r[i] > 1e-6 && r[i] < 1 - 1e-6) {
      for (j = m; j > 0 && t[j - 1] > r[i]; j--) t[j] = t[j - 1];
      t[j] = r[i];
      m++;
    }
  return m;
}
Rc path_bounds(const Path *p) {
  Rc r = RC_NONE;
  int i, k, j, n;
  Pt q[4];
  double t[4];
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    for (k = 0; k < s->n; k++) rc_pt(&r, s->a[k].p);
    for (k = 0; k < sub_segs(s); k++) {
      sub_seg(s, k, q);
      n = extrema(q, t);
      for (j = 0; j < n; j++) rc_pt(&r, bez_at(q, t[j]));
    }
  }
  return r;
}
static double bez_near(const Pt q[4], Pt p, double *bt) {
  double best = 1e300, t = 0, d;
  int i, n = is_line(q) ? 0 : 24;
  if (!n && dist(q[0], q[1]) <= 1e-9 + 1e-9 * dist(q[0], q[3]) && dist(q[2], q[3]) <= 1e-9 + 1e-9 * dist(q[0], q[3])) {     /* retracted handles: solve on the chord, then map to t */
    Pt e = sub(q[3], q[0]);
    double l = dot(e, e), u = l > 0 ? CLAMP(dot(sub(p, q[0]), e) / l, 0, 1) : 0, a = 0, b = 1;
    for (i = 0; i < 40; i++) {
      double m = (a + b) / 2;
      if (3 * m * m - 2 * m * m * m < u) a = m;
      else b = m;
    }
    *bt = (a + b) / 2;
    return dist(p, lerp(q[0], q[3], u));
  }
  if (!n) n = 24;
  { double e[25];
    for (i = 0; i <= n; i++) {
      e[i] = dist(p, bez_at(q, (double)i / n));
      if (e[i] < best) {
        best = e[i];
        t = (double)i / n;
      }
    }
    { double step = 0, top = best;
      int j;
      for (i = 0; i < 3; i++) step = MAX(step, dist(q[i], q[i + 1]));
      step *= 3. / n;      /* every dip that could still be the lowest */
      for (i = 0; i <= n; i++) if ((!i || e[i] <= e[i - 1]) && (i == n || e[i] <= e[i + 1]) && e[i] - step <= top) {
          double lo = MAX(i - 1., 0) / n, hi = MIN(i + 1., n) / n;
          for (j = 0; j < 50; j++) {
            double a = lo + (hi - lo) * .382, b = lo + (hi - lo) * .618;
            if (dist(p, bez_at(q, a)) < dist(p, bez_at(q, b))) hi = b;
            else lo = a;
          }
          d = dist(p, bez_at(q, (lo + hi) / 2));
          if (d < best) {
            best = d;
            t = (lo + hi) / 2;
          }
        }
    }
  }
  if (dist(p, q[0]) <= best) {
    best = dist(p, q[0]);
    t = 0;
  }
  if (dist(p, q[3]) <= best) {
    best = dist(p, q[3]);
    t = 1;
  }
  *bt = t;
  return best;
}
double path_near(const Path *p, Pt q, int *s, int *k, double *t) {
  double best = 1e300, d, u;
  int i, j;
  Pt b[4];
  for (i = 0; i < p->n; i++) for (j = 0; j < sub_segs(&p->s[i]); j++) {
      sub_seg(&p->s[i], j, b);
      if ((d = bez_near(b, q, &u)) < best) {
        best = d;
        *s = i;
        *k = j;
        *t = u;
      }
    }
  return best;
}
double path_length(const Path *p) {
  Poly o = {0};
  double l = 0;
  int i, j = 0, k;
  path_flatten(p, MAT_ID, .05, &o);
  for (i = 0; i < o.ns; i++) {
    for (k = j + 1; k < o.end[i]; k++) l += dist(o.p[k - 1], o.p[k]);
    if (o.closed[i] && o.end[i] > j) l += dist(o.p[o.end[i] - 1], o.p[j]);
    j = o.end[i];
  }
  poly_free(&o);
  return l;
}
int path_point(const Path *p, double len, Pt *at, Pt *dir) {
  Poly o = {0};
  int i, j = 0, k, ok = 0;
  path_flatten(p, MAT_ID, .02, &o);
  for (i = 0; i < o.ns && !ok; i++) {
    int n = o.end[i] - j;
    for (k = 0; k < (o.closed[i] ? n : n - 1); k++) {
      Pt a = o.p[j + k], b = o.p[j + (k + 1) % n];
      double l = dist(a, b);
      if (len <= l && l > 0) {
        *at = lerp(a, b, MAX(len, 0) / l);
        *dir = unit(sub(b, a));
        ok = 1;
        break;
      }
      len -= l;
    }
    j = o.end[i];
  }
  poly_free(&o);
  return ok;
}
int path_inside(const Path *p, Pt q, int evenodd) {
  Poly o = {0};
  int i, j = 0, k, w = 0;
  path_flatten(p, MAT_ID, .05, &o);
  for (i = 0; i < o.ns; i++) {
    int n = o.end[i] - j;
    for (k = 0; k < n; k++) {
      Pt a = o.p[j + k], b = o.p[j + (k + 1) % n];
      if ((a.y <= q.y) != (b.y <= q.y) && a.x + (q.y - a.y) / (b.y - a.y) * (b.x - a.x) > q.x) w += a.y < b.y ? 1 : -1;
    }
    j = o.end[i];
  }
  poly_free(&o);
  return evenodd ? w & 1 : w != 0;
}
double path_area(const Path *p) {
  Poly o = {0};
  double a = 0;
  int i, j = 0, k;
  path_flatten(p, MAT_ID, .05, &o);
  for (i = 0; i < o.ns; i++) {
    int n = o.end[i] - j;
    for (k = 0; k < n; k++) a += cross(o.p[j + k], o.p[j + (k + 1) % n]);
    j = o.end[i];
  }
  poly_free(&o);
  return a / 2;
}

/* ── ready-made shapes ─────────────────────────────────────────────── */
#define KAPPA .5522847498
static void corner(Sub *s, Pt a, Pt c, Pt b, double r) {    /* round the corner c between a and b */
  double la = dist(a, c), lb = dist(b, c), ang, t, h;
  Pt u, v, p, q;
  if (r <= 1e-9 || la < 1e-9 || lb < 1e-9) {
    sub_add(s, c, c, c, 0);
    return;
  }
  u = unit(sub(a, c));
  v = unit(sub(b, c));
  ang = acos(CLAMP(dot(u, v), -1, 1));
  if (ang > PI - 1e-4 || ang < 1e-4) {
    sub_add(s, c, c, c, 0);
    return;
  }
  t = MIN(r / tan(ang / 2), MIN(la, lb) / 2);
  r = t * tan(ang / 2);
  p = add(c, mul(u, t));
  q = add(c, mul(v, t));
  h = 4. / 3 * tan((PI - ang) / 4) * r;
  sub_add(s, p, p, sub(p, mul(u, h)), 1);
  sub_add(s, q, sub(q, mul(v, h)), q, 1);
}
static void rounded(Path *p, const Pt *v, int n, double r) {
  Sub *s = path_sub(p, 1);
  int i;
  for (i = 0; i < n; i++) corner(s, v[(i + n - 1) % n], v[i], v[(i + 1) % n], r);
}
void path_rect(Path *p, double x, double y, double w, double h, double r) {
  Pt v[4] = { {x, y}, {x + w, y}, {x + w, y + h}, {x, y + h} };
  rounded(p, v, 4, r);
}
void path_ellipse(Path *p, double cx, double cy, double rx, double ry) {
  Sub *s = path_sub(p, 1);
  int i;
  static const int q[4][2] = { {0, -1}, {1, 0}, {0, 1}, {-1, 0} };
  for (i = 0; i < 4; i++) {
    Pt c = pt(cx + q[i][0] * rx, cy + q[i][1] * ry), t = pt(-q[i][1] * rx * KAPPA, q[i][0] * ry * KAPPA);
    sub_add(s, c, sub(c, t), add(c, t), 1);
  }
}
void path_star(Path *p, double cx, double cy, double r, double r2, int n, double round) {
  Pt v[256];
  int i, m;
  n = CLAMP(n, 3, 128);
  m = r2 > 0 ? n * 2 : n;
  for (i = 0; i < m; i++) {
    double a = 2 * PI * i / m - PI / 2, k = r2 > 0 && (i & 1) ? r2 : r;
    v[i] = pt(cx + cos(a) * k, cy + sin(a) * k);
  }
  rounded(p, v, m, round);
}

/* ── flattening ────────────────────────────────────────────────────── */
void poly_pt(Poly *o, Pt p) {
  if (o->n == o->cap) {
    o->cap = o->cap ? o->cap * 2 : 64;
    o->p = xrealloc(o->p, sizeof(Pt) * (size_t)o->cap);
  }
  o->p[o->n++] = p;
}
void poly_end(Poly *o, int closed) {
  if (o->n == (o->ns ? o->end[o->ns - 1] : 0)) return;
  if (o->ns == o->cs) {
    o->cs = o->cs ? o->cs * 2 : 16;
    o->end = xrealloc(o->end, sizeof(int) * (size_t)o->cs);
    o->closed = xrealloc(o->closed, (size_t)o->cs);
  }
  o->end[o->ns] = o->n;
  o->closed[o->ns++] = (uint8_t)closed;
}
void poly_free(Poly *o) {
  free(o->p);
  free(o->end);
  free(o->closed);
  memset(o, 0, sizeof *o);
}
void path_flatten(const Path *p, Mat m, double tol, Poly *o) {
  int i, j, k, n, c;
  Pt q[4];
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    if (!s->n) continue;
    poly_pt(o, mat_pt(m, s->a[0].p));
    for (j = 0; j < sub_segs(s); j++) {
      sub_seg(s, j, q);
      for (k = 0; k < 4; k++) q[k] = mat_pt(m, q[k]);
      c = s->closed && j == s->n - 1;                 /* the last point is the first one again */
      if (is_line(q)) {
        if (!c) poly_pt(o, q[3]);
        continue;
      }
      {
        Pt a = add(sub(q[0], mul(q[1], 2)), q[2]), b = add(sub(q[1], mul(q[2], 2)), q[3]);
        double d = MAX(hypot(a.x, a.y), hypot(b.x, b.y));
        n = (int)ceil(sqrt(d * .75 / tol));
        n = CLAMP(n, 2, 400);
      }
      for (k = 1; k <= n - c; k++) poly_pt(o, k == n ? q[3] : bez_at(q, (double)k / n));
    }
    poly_end(o, s->closed);
  }
}
Path poly_path(const Poly *o) {
  Path p = {0};
  int i, j = 0;
  for (i = 0; i < o->ns; i++) {
    Sub *s = path_sub(&p, o->closed[i]);
    for (; j < o->end[i]; j++) sub_add(s, o->p[j], o->p[j], o->p[j], 0);
  }
  return p;
}

/* ── strokes: a heap of like-oriented polygons, to be filled non-zero ─ */
static void emit(Poly *o, const Pt *v, int n) {
  double a = 0;
  int i;
  for (i = 0; i < n; i++) a += cross(v[i], v[(i + 1) % n]);
  if (fabs(a) < 1e-14) return;
  for (i = 0; i < n; i++) poly_pt(o, a > 0 ? v[i] : v[n - 1 - i]);
  poly_end(o, 1);
}
static void wedge(Poly *o, Pt c, double r, double a0, double sweep, double tol) {
  Pt v[130];
  int n = (int)ceil(fabs(sweep) / (2 * acos(CLAMP(1 - tol / MAX(r, tol), 0, .9995)))), i;
  n = CLAMP(n, 2, 128);
  v[0] = c;
  for (i = 0; i <= n; i++) v[i + 1] = pt(c.x + r * cos(a0 + sweep * i / n), c.y + r * sin(a0 + sweep * i / n));
  emit(o, v, n + 2);
}
static void joint(Poly *o, Pt a, Pt p, Pt b, const Pen *s, double tol) {
  Pt u = unit(sub(p, a)), v = unit(sub(b, p)), n, m;
  double r = s->w / 2, x = cross(u, v), c = dot(u, v), k = x > 0 ? -1 : 1;
  if (fabs(x) < 1e-9 && c > 0) return;
  n = mul(pt(-u.y, u.x), r * k);
  m = mul(pt(-v.y, v.x), r * k);
  if (s->join == JOIN_ROUND) {
    double a0 = atan2(n.y, n.x), a1 = atan2(m.y, m.x) - a0;
    if (x > 0) {
      while (a1 < 0) a1 += 2 * PI;
      while (a1 > 2 * PI) a1 -= 2 * PI;
    }
    else {
      while (a1 > 0) a1 -= 2 * PI;
      while (a1 < -2 * PI) a1 += 2 * PI;
    }
    if (fabs(a1) > PI + 1e-6) a1 = 0;
    wedge(o, p, r, a0, a1, tol);
    return;
  }
  { Pt q[4] = { p, add(p, n), add(p, m) };
    double h = sqrt(MAX((1 + c) / 2, 0));    /* half the turn: 1 / h is the miter ratio */
    if (s->join == JOIN_MITER && h > 1e-6 && 1 / h <= s->miter) {
      Pt d = unit(add(n, m));
      q[2] = add(p, mul(d, r / h));
      q[3] = add(p, m);
      emit(o, q, 4);
    }
    else emit(o, q, 3);
  }
}
static void cap(Poly *o, Pt p, Pt d, const Pen *s, double tol) {             /* d points outward */
  double r = s->w / 2;
  Pt n = pt(-d.y * r, d.x * r), e = mul(d, r);
  if (s->cap == CAP_ROUND) wedge(o, p, r, atan2(-n.y, -n.x), PI, tol);
  else if (s->cap == CAP_SQUARE) {
    Pt q[4] = { add(p, n), add(add(p, n), e), add(sub(p, n), e), sub(p, n) };
    emit(o, q, 4);
  }
}
static void run_out(const Pt *v, int n, int closed, const Pen *s, double tol, Poly *o) {
  int i, m = closed ? n : n - 1;
  double r = s->w / 2;
  if (n == 1) {
    if (s->cap == CAP_ROUND) wedge(o, v[0], r, 0, 2 * PI, tol);
    else if (s->cap == CAP_SQUARE) {
      Pt q[4] = { {v[0].x - r, v[0].y - r}, {v[0].x + r, v[0].y - r}, {v[0].x + r, v[0].y + r}, {v[0].x - r, v[0].y + r} };
      emit(o, q, 4);
    }
    return;
  }
  for (i = 0; i < m; ) {                                    /* a gentle bend becomes one band instead of a heap of boxes */
    enum { BAND = 24 };
    Pt q[BAND * 2 + 2], L[BAND + 1], R[BAND + 1], d = unit(sub(v[(i + 1) % n], v[i])), e, k = pt(-d.y * r, d.x * r);
    int c = 0, j;
    double turned = 0;
    L[0] = add(v[i], k);
    R[0] = sub(v[i], k);
    for (;;) {
      Pt p = v[(i + c + 1) % n], h;
      double t, g;
      c++;
      L[c] = add(p, k = pt(-d.y * r, d.x * r));
      R[c] = sub(p, k);
      if (c == BAND || i + c >= m) break;
      e = unit(sub(v[(i + c + 1) % n], p));
      t = atan2(cross(d, e), dot(d, e));
      if (fabs(t) > .15 || fabs(turned + t) > 1) break;
      h = unit(add(d, e));
      g = r / cos(t / 2);
      h = pt(-h.y * g, h.x * g);
      { Pt l2 = add(p, h), r2 = sub(p, h), z = v[(i + c + 1) % n], w = pt(-e.y * r, e.x * r);
        double lim = 1e-3 * dist(p, z);
        if (dot(sub(l2, L[c - 1]), d) <= lim || dot(sub(r2, R[c - 1]), d) <= lim || dot(sub(add(z, w), l2), e) <= lim || dot(sub(sub(z, w), r2), e) <= lim) break;
        L[c] = l2;
        R[c] = r2;
      }
      turned += t;
      d = e;
    }
    for (j = 0; j <= c; j++) {
      q[j] = L[j];
      q[2 * c + 1 - j] = R[j];
    }
    emit(o, q, 2 * c + 2);
    i += c;
    if (closed || i < m) joint(o, v[(i - 1) % n], v[i % n], v[(i + 1) % n], s, tol);
  }
  if (!closed) {
    cap(o, v[0], unit(sub(v[0], v[1])), s, tol);
    cap(o, v[n - 1], unit(sub(v[n - 1], v[n - 2])), s, tol);
  }
}
static void arrow(Poly *o, int kind, Pt tip, Pt d, double w, double tol) {
  Pt n = pt(-d.y, d.x);
  double L = w * 4, H = w * 2;
#define AT(a, b) add(add(tip, mul(d, a)), mul(n, b))
  if (kind == ARR_TRIANGLE) {
    Pt q[3] = { tip, AT(-L, H), AT(-L, -H) };
    emit(o, q, 3);
  }
  else if (kind == ARR_OPEN) {
    Pt a[3] = { AT(-L, H), AT(-w * .6, 0), AT(-L, -H) };
    Pen p = { w, 10, {0}, 0, CAP_ROUND, JOIN_ROUND, 0, 0 };
    run_out(a, 3, 0, &p, tol, o);
  }
  else if (kind == ARR_CIRCLE) wedge(o, AT(-H, 0), H, 0, 2 * PI, tol);
  else if (kind == ARR_BAR) {
    Pt q[4] = { AT(0, H), AT(0, -H), AT(-w, -H), AT(-w, H) };
    emit(o, q, 4);
  }
#undef AT
}
static int trim(Pt *v, int n, double by) {                   /* shorten at the end */
  while (n > 1 && by > 0) {
    double l = dist(v[n - 1], v[n - 2]);
    if (l > by) {
      v[n - 1] = lerp(v[n - 1], v[n - 2], by / l);
      return n;
    }
    by -= l;
    n--;
  }
  return n;
}
static void flip(Pt *v, int n) {
  int i;
  for (i = 0; i < n / 2; i++) {
    Pt t = v[i];
    v[i] = v[n - 1 - i];
    v[n - 1 - i] = t;
  }
}
static Pt tip_dir(const Pt *v, int n, double w) {
  int i;
  for (i = n - 2; i > 0 && dist(v[i], v[n - 1]) < w * 2; i--) {} return unit(sub(v[n - 1], v[i]));
}
void stroke_poly(const Poly *in, const Pen *s, double tol, Poly *out) {
  static const double cut[ARR_COUNT] = { 0, 3.5, 1, 2, .5 };
  int i, j, k, a = 0, n, cl, many;
  Pt *v;
  double sum = 0;
  if (s->w <= 0) return;
  for (i = 0; i < s->ndash; i++) sum += s->dash[i];
  for (i = 0; i < in->ns; a = in->end[i++]) {
    v = xalloc(sizeof(Pt) * (size_t)(in->end[i] - a + 1));
    cl = in->closed[i];
    for (n = 0, j = a; j < in->end[i]; j++) if (!n || dist(v[n - 1], in->p[j]) > 1e-9) v[n++] = in->p[j];
    while (cl && n > 1 && dist(v[0], v[n - 1]) <= 1e-9) n--;
    if (n < 2) cl = 0;
    if (!cl && n > 1 && s->a1) {
      arrow(out, s->a1, v[n - 1], tip_dir(v, n, s->w), s->w, tol);
      n = trim(v, n, cut[s->a1] * s->w);
    }
    if (!cl && n > 1 && s->a0) {
      flip(v, n);
      arrow(out, s->a0, v[n - 1], tip_dir(v, n, s->w), s->w, tol);
      n = trim(v, n, cut[s->a0] * s->w);
      flip(v, n);
    }
    if (n == 1 && in->end[i] - a > 1 && (s->a0 || s->a1)) {
      free(v);
      continue;
    }
    {
      double len = 0;  /* more dashes than anybody can see: solid */
      for (j = 0; j < (cl ? n : n - 1); j++) len += dist(v[j], v[(j + 1) % n]);
      many = len > sum * 20000;
    }
    if (sum > s->w * .01 && sum > tol * 2 && n > 1 && !many) {
      Pt *q = xalloc(sizeof(Pt) * (size_t)(n + 3));
      int m = 0;
      double left = s->dash[0];
      int on = 1;
      k = 0;
      q[m++] = v[0];
      for (j = 0; j < (cl ? n : n - 1); j++) {
        Pt p = v[j], e = v[(j + 1) % n];
        double l;
        while ((l = dist(p, e)) > left) {
          p = lerp(p, e, left / l);
          if (on) {
            q[m++] = p;
            if (m > 1 && dist(q[0], q[m - 1]) < 1e-9 && m == 2) m = 1;
            run_out(q, m, 0, s, tol, out);
          }
          on = !on;
          k = (k + 1) % s->ndash;
          left = MAX(s->dash[k], s->w * 1e-4);
          m = 0;
          if (on) q[m++] = p;
        }
        left -= l;
        if (on && l > 1e-9) q[m++] = e;
      }
      if (on && m > 1) run_out(q, m, 0, s, tol, out);
      free(q);
    } else run_out(v, n, cl, s, tol, out);
    free(v);
  }
}

/* ── fitting curves to points (after P. J. Schneider, Graphics Gems) ── */
static void fit_gen(const Pt *p, const double *u, int n, Pt t1, Pt t2, Pt q[4]) {
  double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0, det, a, b, l = dist(p[0], p[n - 1]);
  int i;
  for (i = 0; i < n; i++) {
    double t = u[i], v = 1 - t, b0 = v * v * v, b1 = 3 * t * v * v, b2 = 3 * t * t * v, b3 = t * t * t;
    Pt a1 = mul(t1, b1), a2 = mul(t2, b2), d = sub(p[i], add(mul(p[0], b0 + b1), mul(p[n - 1], b2 + b3)));
    c00 += dot(a1, a1);
    c01 += dot(a1, a2);
    c11 += dot(a2, a2);
    x0 += dot(a1, d);
    x1 += dot(a2, d);
  }
  det = c00 * c11 - c01 * c01;
  if (fabs(det) > 1e-12 * (c00 * c11 + 1e-30)) {
    a = (x0 * c11 - x1 * c01) / det;
    b = (c00 * x1 - c01 * x0) / det;
  }
  else a = b = 0;
  if (a < 1e-6 * l || b < 1e-6 * l || a > l * 4 || b > l * 4) a = b = l / 3;
  q[0] = p[0];
  q[3] = p[n - 1];
  q[1] = add(q[0], mul(t1, a));
  q[2] = add(q[3], mul(t2, b));
}
static void fit_rec(const Pt *p, int n, Pt t1, Pt t2, double tol, Sub *s, int depth) {    /* the first anchor exists already */
  double *u, e = 0, d;
  int i, k, sp = n / 2;
  Pt q[4];
  if (n == 2) {
    double l = dist(p[0], p[1]) / 3;
    s->a[s->n - 1].o = add(p[0], mul(t1, l));
    sub_add(s, p[1], add(p[1], mul(t2, l)), p[1], 1);
    return;
  }
  u = xalloc(sizeof(double) * (size_t)n);
  for (i = 1; i < n; i++) u[i] = u[i - 1] + dist(p[i], p[i - 1]);
  for (i = 1; i < n; i++) u[i] /= u[n - 1] > 0 ? u[n - 1] : 1;
  for (k = 0; k < 8; k++) {
    fit_gen(p, u, n, t1, t2, q);
    for (e = 0, i = 1; i < n - 1; i++) if ((d = dist(p[i], bez_at(q, u[i]))) > e) {
        e = d;
        sp = i;
      }
    if (e < tol || e > tol * 12) break;
    for (i = 1; i < n - 1; i++) {                       /* Newton: move every parameter to the nearest point */
      Pt c = sub(bez_at(q, u[i]), p[i]), d1 = bez_d(q, u[i]);
      double t = u[i];
      Pt d2 = add(mul(add(sub(q[2], mul(q[1], 2)), q[0]), 6 * (1 - t)), mul(add(sub(q[3], mul(q[2], 2)), q[1]), 6 * t));
      double den = dot(d1, d1) + dot(c, d2);
      if (fabs(den) > 1e-12) u[i] = CLAMP(t - dot(c, d1) / den, 0, 1);
    }
  }
  free(u);
  if (e < tol || depth > 40) {
    s->a[s->n - 1].o = q[1];
    sub_add(s, q[3], q[2], q[3], 1);
    return;
  }
  { int a = MAX(sp - 1, 0), b = MIN(sp + 1, n - 1);
    Pt t = unit(sub(p[a], p[b]));
    if (t.x == 0 && t.y == 0) t = unit(sub(p[a], p[sp]));
    fit_rec(p, sp + 1, t1, t, tol, s, depth + 1);
    fit_rec(p + sp, n - sp, mul(t, -1), t2, tol, s, depth + 1);
  }
}
void fit_curve(const Pt *p0, int n0, int closed, double tol, Sub *o) {
  Pt *p = xalloc(sizeof(Pt) * (size_t)(n0 * 2 + 4)), *t;
  uint8_t *br;
  int n = 0, i, j, m, first = -1, start;
  for (i = 0; i < n0; i++) if (!n || dist(p[n - 1], p0[i]) > 1e-6) p[n++] = p0[i];
  while (closed && n > 1 && dist(p[0], p[n - 1]) < 1e-6) n--;
  o->closed = closed;
  if (n < 3) {
    for (i = 0; i < n; i++) sub_add(o, p[i], p[i], p[i], 0);
    free(p);
    return;
  }
  br = xalloc((size_t)n + 1);                             /* 1 a corner, 2 a straight piece meets a curve */
  for (i = 0; i < n; i++) {
    Pt a, b;
    double la, lb;
    if (!closed && (i == 0 || i == n - 1)) {
      br[i] = 1;
      continue;
    }
    a = sub(p[i], p[(i + n - 1) % n]);
    b = sub(p[(i + 1) % n], p[i]);
    la = hypot(a.x, a.y);
    lb = hypot(b.x, b.y);
    if (dot(a, b) < cos(32 * PI / 180) * la * lb) br[i] = 1;
    else {                                              /* long next to short is straight only if a curve would have to leave it */
      double t = fabs(atan2(cross(a, b), dot(a, b)));
      if (MAX(la, lb) > MIN(la, lb) * 4 && MAX(la, lb) * t > tol * 8) br[i] = 2;
    }
    if (br[i] == 1 && first < 0) first = i;
  }
  for (i = 0; first < 0 && i < n; i++) if (br[i]) first = i;
  start = closed ? (first < 0 ? 0 : first) : 0;
  if (closed) {                                           /* start at a break, and go around once */
    Pt *r = xalloc(sizeof(Pt) * (size_t)(n + 1));
    uint8_t *c = xalloc((size_t)n + 1);
    for (i = 0; i <= n; i++) {
      r[i] = p[(start + i) % n];
      c[i] = br[(start + i) % n];
    }
    free(p);
    free(br);
    p = r;
    br = c;
    n++;
    if (!br[0]) br[0] = br[n - 1] = 3;
  }
  t = p;
  sub_add(o, p[0], p[0], p[0], br[0] != 1);
  for (i = 0; i < n - 1; i = j) {
    Pt t1, t2;
    for (j = i + 1; j < n - 1 && !br[j]; j++) {}
    m = j - i + 1;
    if (m == 2) {
      sub_add(o, t[j], t[j], t[j], br[j] != 1);
      continue;
    }
    t1 = unit(sub(t[i + 1], t[i]));
    t2 = unit(sub(t[j - 1], t[j]));
    if (br[i] == 2) t1 = unit(sub(t[i], t[i ? i - 1 : n - 2]));
    else if (br[i] == 3) t1 = unit(sub(t[1], t[n - 2]));
    else t1 = unit(add(t1, mul(unit(sub(t[i + 1], t[MIN(i + 2, j)])), -.0)));
    if (br[j] == 2) {
      t2 = unit(sub(t[j], t[j < n - 1 ? j + 1 : 1]));
    }
    else if (br[j] == 3) t2 = unit(sub(t[n - 2], t[1]));
    fit_rec(t + i, m, t1, t2, tol, o, 0);
    o->a[o->n - 1].smooth = br[j] != 1;
  }
  if (closed && o->n > 1) {
    o->a[0].i = o->a[o->n - 1].i;
    o->n--;
  }
  free(p);
  free(br);
}
Path path_refit(const Path *p, double tol) {
  Path o = {0};
  int i, j;
  for (i = 0; i < p->n; i++) {
    Poly q = {0};
    Path one = { &p->s[i], 1 };
    Sub *s;
    path_flatten(&one, MAT_ID, tol / 4, &q);
    if (q.n < 2) {
      poly_free(&q);
      continue;
    }
    {
      Poly d = {0};  /* the fit looks at the points only: none may be missing on a long line */
      double gap = tol * 24;
      int k, m;
      for (j = 0; j < q.n; j++) {
        Pt a = q.p[j], b = q.p[(j + 1) % q.n];
        poly_pt(&d, a);
        if (j == q.n - 1 && !p->s[i].closed) break;
        m = MIN((int)(dist(a, b) / gap), 200);
        for (k = 1; k <= m; k++) poly_pt(&d, lerp(a, b, (double)k / (m + 1)));
      }
      poly_free(&q);
      q = d;
    }
    s = path_sub(&o, p->s[i].closed);
    fit_curve(q.p, q.n, p->s[i].closed, tol, s);
    for (j = 0; j < s->n; j++) s->a[j].sel = 0;
    poly_free(&q);
  }
  return o;
}

/* ── boolean operations ────────────────────────────────────────────────
 * Every curve is cut where x or y turns and where it meets another one.  A piece belongs to the
 * result when the area on one side of it does and the area on the other side does not; what is
 * left is chained into outlines.  Pieces that lie on each other are the same piece, so shared
 * edges need no special care. */
typedef struct {
  Pt q[4];
  int line;
} Src;
typedef struct {
  int src;
  double t0, t1;
  Pt q[4];
  Rc r;
  int who, v0, v1, dead;
  double lo, hi;
} Piece;      /* lo, hi: how far the pieces taken for this one lie beside it */
typedef struct {
  double t;
  int k;
} Cut;
typedef struct {
  Src *s;
  int ns;
  Piece *p;
  int np, cp;
  Cut *c;
  int nc, cc;
  Pt *v;
  int nv, cv, *hash, nh;
  double eps, *t;
} Bo;

static void sub_curve(const Pt q[4], double a, double b, Pt o[4]) {
  Pt x[4], y[4], z[4];
  if (a <= 0 && b >= 1) {
    memcpy(o, q, sizeof(Pt) * 4);
    return;
  }
  bez_split(q, b, x, y);
  if (b <= 0) {
    o[0] = o[1] = o[2] = o[3] = q[0];
    return;
  }
  bez_split(x, a / b, z, o);
}
static Rc hull(const Pt q[4]) {
  Rc r = RC_NONE;
  int i;
  for (i = 0; i < 4; i++) rc_pt(&r, q[i]);
  return r;
}
static void piece(Bo *b, int src, double t0, double t1, int who) {
  Piece *p;
  if (b->np == b->cp) {
    b->cp = b->cp * 2 + 64;
    b->p = xrealloc(b->p, sizeof(Piece) * (size_t)b->cp);
  }
  p = &b->p[b->np++];
  memset(p, 0, sizeof *p);
  p->src = src;
  p->t0 = t0;
  p->t1 = t1;
  p->who = who;
  sub_curve(b->s[src].q, t0, t1, p->q);
  p->r = hull(p->q);
}
static void bo_add(Bo *b, const Path *p, int who) {
  int i, k, n, j;
  Pt q[4];
  double t[6];
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    Sub c = *s;
    if (s->n < 2) continue;
    c.closed = 1;
    for (k = 0; k < sub_segs(&c); k++) {
      Src *z;
      sub_seg(&c, k, q);
      if (!s->closed && k == s->n - 1) {
        q[1] = q[0];
        q[2] = q[3];
      }
      if (dist(q[0], q[3]) < b->eps && dist(q[0], q[1]) < b->eps && dist(q[2], q[3]) < b->eps) continue;
      b->s = xrealloc(b->s, sizeof(Src) * (size_t)(b->ns + 1));
      z = &b->s[b->ns++];
      if ((z->line = is_line(q))) {
        q[1] = lerp(q[0], q[3], 1. / 3);
        q[2] = lerp(q[0], q[3], 2. / 3);
      }
      memcpy(z->q, q, sizeof q);
      n = z->line ? 0 : extrema(q, t + 1);
      t[0] = 0;
      t[n + 1] = 1;
      for (j = 0; j <= n; j++) piece(b, b->ns - 1, t[j], t[j + 1], who);
    }
  }
}
static void cut_at(Bo *b, int k, double t) {
  if (b->nc == b->cc) {
    b->cc = b->cc * 2 + 64;
    b->c = xrealloc(b->c, sizeof(Cut) * (size_t)b->cc);
  }
  b->c[b->nc++] = (Cut) {
    t, k
  };
}
typedef struct {
  double h[12][2];
  int n, work;
  double eps;
  const Pt *a, *b;
} Meet;
static int apart(const Pt a[4], const Pt b[4], double eps) {  /* b lies beside the band around a's chord */
  Pt d = unit(sub(a[3], a[0]));
  double lo = 0, hi = 0, l2 = 1e300, h2 = -1e300, v;
  int i;
  if (d.x == 0 && d.y == 0) return 0;
  for (i = 1; i < 3; i++) {
    v = cross(d, sub(a[i], a[0]));
    lo = MIN(lo, v);
    hi = MAX(hi, v);
  }
  for (i = 0; i < 4; i++) {
    v = cross(d, sub(b[i], a[0]));
    l2 = MIN(l2, v);
    h2 = MAX(h2, v);
  }
  return l2 > hi + eps || h2 < lo - eps;
}
static void meet_rec(Meet *m, const Pt a[4], double a0, double a1, const Pt b[4], double b0, double b1, int depth) {
  Rc x, y;
  double sx, sy;
  Pt l[4], r[4];
  if (m->n >= 11 || --m->work < 0) return;
  x = hull(a);
  y = hull(b);
  if (!rc_hit(rc_grow(x, m->eps), y) || apart(a, b, m->eps) || apart(b, a, m->eps)) return;
  sx = MAX(x.x1 - x.x0, x.y1 - x.y0);
  sy = MAX(y.x1 - y.x0, y.y1 - y.y0);
  if (depth > 7 && (depth > 44 || MAX(sx, sy) < 1e-3)) {
    double t = (a0 + a1) / 2, u = (b0 + b1) / 2;
    int i;
    for (i = 0; i < 12; i++) {
      Pt f = sub(bez_at(m->a, t), bez_at(m->b, u)), p = bez_d(m->a, t), q = bez_d(m->b, u);
      double det = -p.x * q.y + p.y * q.x;
      if (fabs(det) < 1e-14 * (1 + dot(p, p) + dot(q, q))) break;
      t -= (-f.x * q.y + f.y * q.x) / det;
      u -= (p.x * f.y - p.y * f.x) / det;
      t = CLAMP(t, 0, 1);
      u = CLAMP(u, 0, 1);
    }
    if (dist(bez_at(m->a, t), bez_at(m->b, u)) > m->eps) return;
    for (i = 0; i < m->n; i++) if (dist(bez_at(m->a, m->h[i][0]), bez_at(m->a, t)) < m->eps * 4) return;
    m->h[m->n][0] = t;
    m->h[m->n++][1] = u;
    return;
  }
  if (sx > sy) {
    bez_split(a, .5, l, r);
    meet_rec(m, l, a0, (a0 + a1) / 2, b, b0, b1, depth + 1);
    meet_rec(m, r, (a0 + a1) / 2, a1, b, b0, b1, depth + 1);
  }
  else {
    bez_split(b, .5, l, r);
    meet_rec(m, a, a0, a1, l, b0, (b0 + b1) / 2, depth + 1);
    meet_rec(m, a, a0, a1, r, (b0 + b1) / 2, b1, depth + 1);
  }
}
static void touch_end(Bo *b, int k, Pt p) {                  /* does the end point p lie on piece k? */
  const Piece *c = &b->p[k];
  double t, d;
  if (p.x < c->r.x0 - b->eps || p.x > c->r.x1 + b->eps || p.y < c->r.y0 - b->eps || p.y > c->r.y1 + b->eps) return;
  if (dist(p, c->q[0]) < b->eps || dist(p, c->q[3]) < b->eps) return;
  if (b->s[c->src].line) {
    Pt e = sub(c->q[3], c->q[0]);
    double l = dot(e, e);
    t = CLAMP(dot(sub(p, c->q[0]), e) / l, 0, 1);
    d = dist(p, lerp(c->q[0], c->q[3], t));
  }
  else d = bez_near(c->q, p, &t);
  if (d < b->eps * 2 && t > 0 && t < 1) cut_at(b, k, t);
}
static void meet(Bo *b, int i, int j) {
  const Piece *p = &b->p[i], *q = &b->p[j];
  int k;
  if (b->s[p->src].line && b->s[q->src].line) {
    Pt d = sub(p->q[3], p->q[0]), e = sub(q->q[3], q->q[0]), f = sub(q->q[0], p->q[0]);
    double x = cross(d, e), t, u;
    if (fabs(x) > 1e-12 * hypot(d.x, d.y) * hypot(e.x, e.y)) {
      t = cross(f, e) / x;
      u = cross(f, d) / x;
      if (t >= 0 && t <= 1 && u >= 0 && u <= 1) {
        cut_at(b, i, t);
        cut_at(b, j, u);
      }
    }
  } else {
    Meet m;
    m.n = 0;
    m.work = 20000;
    m.eps = b->eps;
    m.a = p->q;
    m.b = q->q;
    meet_rec(&m, p->q, 0, 1, q->q, 0, 1, 0);
    if (m.n < 6) for (k = 0; k < m.n; k++) {
        cut_at(b, i, m.h[k][0]);  /* more: the curves run on each other */
        cut_at(b, j, m.h[k][1]);
      }
  }
  touch_end(b, i, q->q[0]);
  touch_end(b, i, q->q[3]);
  touch_end(b, j, p->q[0]);
  touch_end(b, j, p->q[3]);
}
static int cut_cmp(const void *a, const void *b) {
  const Cut *x = a, *y = b;
  return x->k != y->k ? x->k - y->k : x->t < y->t ? -1 : x->t > y->t;
}
static unsigned cell(int x, int y, int n) {
  return ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u) % (unsigned)n;
}
static int *g_next;
static int vertex(Bo *b, Pt p) {                              /* points closer than eps are one */
  double g = b->eps * 8;
  int cx = (int)floor(p.x / g), cy = (int)floor(p.y / g), x, y, i;
  unsigned h;
  for (y = cy - 1; y <= cy + 1; y++) for (x = cx - 1; x <= cx + 1; x++) for (i = b->hash[cell(x, y, b->nh)]; i >= 0; i = g_next[i]) if (dist(b->v[i], p) < b->eps * 4) return i;
  if (b->nv == b->cv) {
    b->cv = b->cv * 2 + 64;
    b->v = xrealloc(b->v, sizeof(Pt) * (size_t)b->cv);
    g_next = xrealloc(g_next, sizeof(int) * (size_t)b->cv);
  }
  h = cell(cx, cy, b->nh);
  b->v[b->nv] = p;
  g_next[b->nv] = b->hash[h];
  b->hash[h] = b->nv;
  return b->nv++;
}
typedef struct {
  const Piece *p;
  double x0, x1, y0, y1;
  int dir, line;
} Mono;
typedef struct {
  Mono *m;
  int n, nb, *at, *list;
  double y0, k;
} Rows;          /* bucket i lists the pieces that touch its strip */
static int row_of(const Rows *r, double y) {
  double v = (y - r->y0) * r->k;
  return v <= 0 ? 0 : v >= r->nb - 1 ? r->nb - 1 : (int)v;
}
static void rows_make(Rows *r) {
  int i, k, pass;
  double y1 = -1e300;
  r->y0 = 1e300;
  r->nb = CLAMP(r->n / 2, 1, 8192);
  for (i = 0; i < r->n; i++) {
    r->y0 = MIN(r->y0, r->m[i].y0);
    y1 = MAX(y1, r->m[i].y1);
  }
  r->k = r->n ? r->nb / MAX(y1 - r->y0, 1e-9) : 0;
  r->at = xalloc(sizeof(int) * (size_t)(r->nb + 2));
  r->list = NULL;
  for (pass = 0; pass < 2; pass++) {
    for (i = 0; i < r->n; i++) for (k = row_of(r, r->m[i].y0); k <= row_of(r, r->m[i].y1); k++) if (pass) r->list[r->at[k + 1]++] = i;
        else r->at[k + 2]++;
    if (!pass) {
      for (k = 2; k < r->nb + 2; k++) r->at[k] += r->at[k - 1];
      r->list = xalloc(sizeof(int) * (size_t)(r->at[r->nb + 1] + 1));
    }
  }
}
static void winding(const Rows *r, Pt p, int w[2]) {
  int i, z = row_of(r, p.y);
  w[0] = w[1] = 0;
  for (i = r->at[z]; i < r->at[z + 1]; i++) {
    const Mono *c = &r->m[r->list[i]];
    double a = 0, b = 1, t;
    int k;
    if (p.y < c->y0 || p.y >= c->y1 || p.x >= c->x1) continue;
    if (p.x > c->x0) {
      const Pt *q = c->p->q;
      if (c->line) {
        if (q[0].x + (q[3].x - q[0].x) * ((p.y - q[0].y) / (q[3].y - q[0].y)) <= p.x) continue;
      }
      else {
        for (k = 0; k < 48; k++) {
          t = (a + b) / 2;
          if ((bez_at(q, t).y <= p.y) == (c->dir > 0)) a = t;
          else b = t;
        }
        if (bez_at(q, (a + b) / 2).x <= p.x) continue;
      }
    }
    w[c->p->who] += c->dir;
  }
}
typedef struct {
  int piece, rev, from, to, used, next;
  double ang;
} Edge;
static int g_broken;                                         /* chains of the last operations that did not close */
static double turn(Pt d) {
  return atan2(d.y, d.x);
}
Path path_bool(const Path *pa, int ea, const Path *pb, int eb, int op) {
  Bo b;
  Path out = {0};
  Rc r = path_bounds(pa);
  int i, j, k, ne = 0, nm = 0, np0;
  Mono *mo;
  Rows rows;
  Edge *ed;
  int *head, *ord;
  double delta;
  memset(&b, 0, sizeof b);
  rc_add(&r, path_bounds(pb));
  if (!rc_ok(r)) return out;
  b.eps = MAX(1e-6, MAX(MAX(fabs(r.x0), fabs(r.x1)), MAX(fabs(r.y0), fabs(r.y1))) * 1e-9);
  bo_add(&b, pa, 0);
  bo_add(&b, pb, 1);
  /* meetings, swept from left to right */
  ord = xalloc(sizeof(int) * (size_t)(b.np + 1));
  np0 = b.np;
{ typedef struct {
      double x;
      int i;
    } K;
    K *key = xalloc(sizeof(K) * (size_t)(b.np + 1));
    int gap;
    for (i = 0; i < b.np; i++) key[i] = (K) {
      b.p[i].r.x0, i
    };
    for (gap = b.np / 2; gap > 0; gap = gap == 2 ? 1 : (int)(gap / 2.2)) for (i = gap; i < b.np; i++) {
        K t = key[i];
        for (j = i; j >= gap && key[j - gap].x > t.x; j -= gap) key[j] = key[j - gap];
        key[j] = t;
      }
    for (i = 0; i < b.np; i++) ord[i] = key[i].i;
    free(key);
  }
  for (i = 0; i < np0; i++) for (j = i + 1; j < np0; j++) {
      const Piece *p = &b.p[ord[i]], *q = &b.p[ord[j]];
      if (q->r.x0 > p->r.x1 + b.eps) break;
      if (q->r.y0 > p->r.y1 + b.eps || p->r.y0 > q->r.y1 + b.eps) continue;
      meet(&b, ord[i], ord[j]);
    }
  free(ord);
  /* the uncut pieces serve for the winding numbers */
  { Piece *whole = xalloc(sizeof(Piece) * (size_t)(np0 + 1));
    memcpy(whole, b.p, sizeof(Piece) * (size_t)np0);
    mo = xalloc(sizeof(Mono) * (size_t)(np0 + 1));
    for (i = 0; i < np0; i++) {
      Pt s = whole[i].q[0], e = whole[i].q[3];
      if (s.y == e.y) continue;
      mo[nm++] = (Mono) {
        &whole[i], MIN(s.x, e.x), MAX(s.x, e.x), MIN(s.y, e.y), MAX(s.y, e.y), e.y > s.y ? 1 : -1, b.s[whole[i].src].line
      };
    }
    rows.m = mo;
    rows.n = nm;
    rows_make(&rows);
    qsort(b.c, (size_t)b.nc, sizeof *b.c, cut_cmp);
    b.np = 0;
    for (i = 0, k = 0; i < np0; i++) {
      double t = 0, w = whole[i].t1 - whole[i].t0;
      Pt last = whole[i].q[0];
      for (; k < b.nc && b.c[k].k == i; k++) {
        Pt c = bez_at(whole[i].q, b.c[k].t);
        if (dist(c, last) < b.eps * 4 || dist(c, whole[i].q[3]) < b.eps * 4) continue;
        piece(&b, whole[i].src, whole[i].t0 + t * w, whole[i].t0 + b.c[k].t * w, whole[i].who);
        t = b.c[k].t;
        last = c;
      }
      piece(&b, whole[i].src, whole[i].t0 + t * w, whole[i].t1, whole[i].who);
    }
    b.nh = b.np * 2 + 17;
    b.hash = xalloc(sizeof(int) * (size_t)b.nh);
    for (i = 0; i < b.nh; i++) b.hash[i] = -1;
    for (i = 0; i < b.np; i++) {
      Piece *p = &b.p[i];
      p->v0 = vertex(&b, p->q[0]);
      p->v1 = vertex(&b, p->q[3]);
      if (p->v0 == p->v1 && MAX(p->r.x1 - p->r.x0, p->r.y1 - p->r.y0) < b.eps * 40) p->dead = 1;
    }
    head = xalloc(sizeof(int) * (size_t)(b.nv + 1));
    for (i = 0; i < b.nv; i++) head[i] = -1;
    ed = xalloc(sizeof(Edge) * (size_t)(b.np + 1));
    { int *same = xalloc(sizeof(int) * (size_t)(b.np + 1)), *h2 = xalloc(sizeof(int) * (size_t)(b.nv + 1));
      for (i = 0; i < b.nv; i++) h2[i] = -1;
      for (i = 0; i < b.np; i++) {                          /* drop doubles */
        Piece *p = &b.p[i];
        int a = MIN(p->v0, p->v1), z = MAX(p->v0, p->v1);
        Pt mid = bez_at(p->q, .5);
        double t;
        if (p->dead) continue;
        for (j = h2[a]; j >= 0; j = same[j]) {
          const Piece *q = &b.p[j];
          if (MAX(q->v0, q->v1) == z && bez_near(q->q, mid, &t) < b.eps * 40) break;
        }
        if (j >= 0) {
          Piece *q = &b.p[j];
          double d;
          Pt n;
          bez_near(q->q, mid, &t);
          n = bez_tan(q->q, t);
          d = dot(pt(-n.y, n.x), sub(mid, bez_at(q->q, t)));
          q->lo = MIN(q->lo, d);
          q->hi = MAX(q->hi, d);
          {
            Pt m2 = bez_at(q->q, .5);
            double u;
            bez_near(p->q, m2, &u);
            n = bez_tan(q->q, .5);
            d = dot(pt(-n.y, n.x), sub(bez_at(p->q, u), m2));
            q->lo = MIN(q->lo, d);
            q->hi = MAX(q->hi, d);
          }
          p->dead = 1;
          continue;
        }
        same[i] = h2[a];
        h2[a] = i;
      }
      free(same);
      free(h2);
    }
    for (i = 0; i < b.np; i++) {
      Piece *p = &b.p[i];
      Pt m, d, nn;
      int w[2], in[2];
      if (p->dead) continue;
      m = bez_at(p->q, .5);
      d = bez_tan(p->q, .5);
      nn = pt(-d.y, d.x);
      delta = b.eps * 1e-3;
      for (k = 0; k < 2; k++) {
        int A, B;
        winding(&rows, add(m, mul(nn, k ? p->lo - delta : p->hi + delta)), w);
        A = ea ? w[0] & 1 : w[0] != 0;
        B = eb ? w[1] & 1 : w[1] != 0;
        in[k] = op == BO_UNITE ? A || B : op == BO_MINUS ? A && !B : op == BO_AND ? A && B : A != B;
      }
      if (in[0] == in[1]) continue;
      { Edge *e = &ed[ne];
        e->piece = i;
        e->rev = !in[0];
        e->used = 0;
        e->from = e->rev ? p->v1 : p->v0;
        e->to = e->rev ? p->v0 : p->v1;
        e->ang = turn(e->rev ? sub(bez_at(p->q, .98), p->q[3]) : sub(bez_at(p->q, .02), p->q[0]));
        e->next = head[e->from];
        head[e->from] = ne++;
      }
    }
    free(whole);
  }
  /* chain: the wedge right after the way back, against the turn, belongs to the same area */
  for (i = 0; i < ne; i++) {
    int *run;
    Sub *s;
    int cn = 0, at = i, m;
    if (ed[i].used) continue;
    run = xalloc(sizeof(int) * (size_t)(ne + 1));
    for (;;) {
      const Piece *p = &b.p[ed[at].piece];
      double back = turn(ed[at].rev ? sub(bez_at(p->q, .02), p->q[0]) : sub(bez_at(p->q, .98), p->q[3])), best = 1e9;
      int pick = -1;
      ed[at].used = 1;
      run[cn++] = at;
      if (ed[at].to == ed[i].from) {
        int other = 0;
        for (k = head[ed[at].to]; k >= 0; k = ed[k].next) if (!ed[k].used) other = 1;
        if (!other) break;
      }
      for (k = head[ed[at].to]; k >= 0; k = ed[k].next) if (!ed[k].used || k == i) {
          double a = back - ed[k].ang;
          while (a <= 1e-9) a += 2 * PI;
          while (a > 2 * PI + 1e-9) a -= 2 * PI;
          if (a < best) {
            best = a;
            pick = k;
          }
        }
      if (pick < 0) {
        g_broken++;                       /* a hole in the chain: go on at the nearest loose end */
        double bd = 1e-2;
        for (k = 0; k < ne; k++) if (!ed[k].used || k == i) {
            double dd = dist(b.v[ed[k].from], b.v[ed[at].to]);
            if (dd < bd) {
              bd = dd;
              pick = k;
            }
          }
        if (pick < 0) break;
      }
      if (pick == i) break;
      at = pick;
    }
    /* join what came from one curve, and straight runs */
  { typedef struct {
        int src, line;
        double t0, t1;
        Pt a, b;
      } Run;
      Run *q = xalloc(sizeof(Run) * (size_t)(cn + 1));
      int pass;
      m = 0;
      for (k = 0; k < cn; k++) {
        const Edge *e = &ed[run[k]];
        const Piece *p = &b.p[e->piece];
        q[k] = (Run) {
          p->src, b.s[p->src].line, e->rev ? p->t1 : p->t0, e->rev ? p->t0 : p->t1, b.v[e->from], b.v[e->to]
        };
      }
      for (pass = 0; pass < 2; pass++) {
        for (m = 0, k = 0; k < cn; k++) {
          if (m) {
            Run *l = &q[m - 1];
            Run c = q[k];
            Pt u = unit(sub(l->b, l->a)), v = unit(sub(c.b, c.a));
            if (!l->line && l->src == c.src && fabs(l->t1 - c.t0) < 1e-7 && (l->t1 - l->t0) * (c.t1 - c.t0) > 0) {
              l->t1 = c.t1;
              l->b = c.b;
              continue;
            }
            if (l->line && c.line && fabs(cross(u, v)) < 1e-7 && dot(u, v) > 0) {
              l->b = c.b;
              continue;
            }
          }
          q[m++] = q[k];
        }
        cn = m;
        if (!pass && cn > 2) {
          Run t = q[0];  /* once more across the start */
          memmove(q, q + 1, sizeof(Run) * (size_t)(cn - 1));
          q[cn - 1] = t;
        }
      }
      if (m == 1 && !q[0].line) {                          /* a curve that meets itself: a loop needs two anchors */
        double h = (q[0].t0 + q[0].t1) / 2;
        q[1] = q[0];
        q[1].t0 = q[0].t1 = h;
        q[1].a = q[0].b = bez_at(b.s[q[0].src].q, h);
        m = 2;
      }
      if (m > 1) {
        s = path_sub(&out, 1);
        for (k = 0; k < m; k++) sub_add(s, q[k].a, q[k].a, q[k].a, 0);
        for (k = 0; k < m; k++) if (!q[k].line) {
            Pt c[4];
            int rev = q[k].t0 > q[k].t1;
            sub_curve(b.s[q[k].src].q, rev ? q[k].t1 : q[k].t0, rev ? q[k].t0 : q[k].t1, c);
            s->a[k].o = rev ? c[2] : c[1];
            s->a[(k + 1) % m].i = rev ? c[1] : c[2];
          }
        for (k = 0; k < m; k++) {
          Anchor *a = &s->a[k];
          Pt u = unit(sub(a->p, a->i)), v = unit(sub(a->o, a->p));
          a->smooth = dot(u, v) > .99999;
        }
        {
          Path one = { s, 1 };
          if (fabs(path_area(&one)) < 1e-5) path_del_sub(&out, out.n - 1);
        }
      }
      free(q);
    }
    free(run);
  }
  free(mo);
  free(rows.at);
  free(rows.list);
  free(ed);
  free(head);
  free(b.s);
  free(b.p);
  free(b.c);
  free(b.v);
  free(b.hash);
  free(g_next);
  g_next = NULL;
  return out;
}

/* ── memory and strings ────────────────────────────────────────────── */
void *xalloc(size_t n) {
  void *p = calloc(1, n ? n : 1);
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(3);
  }
  return p;
}
void *xrealloc(void *p, size_t n) {
  p = realloc(p, n ? n : 1);
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(3);
  }
  return p;
}
char *xstrdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = xalloc(n);
  memcpy(p, s, n);
  return p;
}
void buf_add(Buf *b, const void *p, size_t n) {
  if (b->n + n + 1 > b->cap) {
    b->cap = (b->n + n + 1) * 2;
    b->p = xrealloc(b->p, b->cap);
  }
  if (n) memcpy(b->p + b->n, p, n);
  b->n += n;
  b->p[b->n] = 0;
}
void buf_str(Buf *b, const char *s) {
  buf_add(b, s, strlen(s));
}
void buf_fmt(Buf *b, const char *f, ...) {
  char t[2048], *p = t;
  int n;
  va_list a;
  va_start(a, f);
  n = vsnprintf(t, sizeof t, f, a);
  va_end(a);
  if (n >= (int)sizeof t) {
    p = xalloc((size_t)n + 1);
    va_start(a, f);
    vsnprintf(p, (size_t)n + 1, f, a);
    va_end(a);
  }
  if (n > 0) buf_add(b, p, (size_t)n);
  if (p != t) free(p);
}
int u8_get(const char **s) {
  const unsigned char *p = (const unsigned char *)*s;
  int n, i;
  uint32_t c;
  if (!*p) return 0;
  n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
  if (n < 0) {
    (*s)++;
    return 0xFFFD;
  }
  c = n ? *p & (0x3F >> n) : *p;
  for (i = 1; i <= n; i++) {
    if ((p[i] & 0xC0) != 0x80) {
      *s += i;
      return 0xFFFD;
    }
    c = c << 6 | (p[i] & 0x3F);
  }
  *s += n + 1;
  return c ? (int)c : 0xFFFD;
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

/* ── objects ───────────────────────────────────────────────────────── */
const struct Blend blend_info[BM_COUNT] = { {"通常", "normal", "Normal"}, {"乗算", "multiply", "Multiply"}, {"スクリーン", "screen", "Screen"}, {"オーバーレイ", "overlay", "Overlay"}, {"比較 (暗)", "darken", "Darken"}, {"比較 (明)", "lighten", "Lighten"},
  {"覆い焼き", "color-dodge", "ColorDodge"}, {"焼き込み", "color-burn", "ColorBurn"}, {"ハードライト", "hard-light", "HardLight"}, {"ソフトライト", "soft-light", "SoftLight"}, {"差の絶対値", "difference", "Difference"}, {"除外", "exclusion", "Exclusion"},
  {"色相", "hue", "Hue"}, {"彩度", "saturation", "Saturation"}, {"カラー", "color", "Color"}, {"輝度", "luminosity", "Luminosity"}
};
void paint_solid(Paint *p, uint32_t c) {
  memset(p, 0, sizeof *p);
  p->kind = PT_SOLID;
  p->c = c;
}
void paint_grad(Paint *p, int kind, Rc r) {                  /* keeps the stops there are */
  double w = MAX(r.x1 - r.x0, 1e-6), h = MAX(r.y1 - r.y0, 1e-6);
  uint32_t c = p->kind == PT_SOLID ? p->c : 0x222222;
  if (p->kind != PT_LINEAR && p->kind != PT_RADIAL) {
    p->n = 2;
    p->s[0] = (Stop) {
      0, 1, c == 0xFFFFFF ? 0xF2994A : 0xFFFFFF
    };
    p->s[1] = (Stop) {
      1, 1, c
    };
  }
  p->kind = kind;
  p->m = kind == PT_LINEAR ? (Mat) {
    w, 0, 0, w, r.x0, (r.y0 + r.y1) / 2
} : (Mat) {
    w / 2, 0, 0, h / 2, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2
  };
}
Image *image_from(uint8_t *px, int w, int h) {
  Image *im = xalloc(sizeof *im);
  im->ref = 1;
  im->w = w;
  im->h = h;
  im->px = px;
  return im;
}
void image_drop(Image *im) {
  int i;
  if (!im || --im->ref > 0) return;
  for (i = 0; i < 12; i++) free(im->mip[i]);
  free(im->px);
  free(im->file);
  free(im);
}
Obj *obj_new(Doc *d, int kind) {
  Obj *o = xalloc(sizeof *o);
  o->ref = 1;
  o->id = ++d->ids;
  o->kind = kind;
  o->op = 1;
  o->lm = o->m = o->t.m = MAT_ID;
  o->st.w = 1;
  o->st.miter = 10;
  o->t.size = 24;
  o->fx[FX_SHADOW] = (Fx) {
    0, 0, .5f, 4, 4, 4
  };
  o->fx[FX_GLOW] = (Fx) {
    0, 0xFFD54A, .9f, 0, 0, 8
  };
  o->fx[FX_BLUR] = (Fx) {
    0, 0, 1, 0, 0, 4
  };
  return o;
}
static void uncache(Obj *o) {
  if (o->has_out) path_free(&o->out);
  o->has_out = o->has_bb = 0;
}
void obj_drop(Obj *o) {
  if (!o || --o->ref > 0) return;
  uncache(o);
  path_free(&o->path);
  free(o->t.s);
  image_drop(o->im);
  free(o);
}
static Obj *obj_dup(const Obj *a) {
  Obj *o = xalloc(sizeof *o);
  *o = *a;
  o->ref = 1;
  o->path = path_dup(&a->path);
  memset(&o->out, 0, sizeof o->out);
  o->has_out = o->has_bb = 0;
  if (a->t.s) o->t.s = xstrdup(a->t.s);
  if (o->im) o->im->ref++;
  return o;
}
Obj *obj_mut(Doc *d, int i) {
  Obj *o = d->s.v[i].o;
  if (o->ref > 1) {
    Obj *n = obj_dup(o);
    o->ref--;
    d->s.v[i].o = o = n;
  }
  uncache(o);
  return o;
}
void obj_path_set(Obj *o, Path p) {
  path_free(&o->path);
  o->path = p;
  o->live = LV_NONE;
  uncache(o);
}
void obj_live(Obj *o) {
  const double *l = o->lp;
  path_free(&o->path);
  if (o->live == LV_RECT) path_rect(&o->path, -l[0] / 2, -l[1] / 2, l[0], l[1], MIN(l[2], MIN(fabs(l[0]), fabs(l[1])) / 2));
  else if (o->live == LV_ELLIPSE) path_ellipse(&o->path, 0, 0, l[0] / 2, l[1] / 2);
  else if (o->live) path_star(&o->path, 0, 0, l[1], o->live == LV_STAR ? l[2] : 0, (int)l[0], l[3]);
  path_xform(&o->path, o->lm);
  uncache(o);
}
const Path *obj_outline(Obj *o) {
  if (o->kind != O_TEXT) return &o->path;
  if (!o->has_out) {
    o->out = text_outline(&o->t, &o->path);
    o->has_out = 1;
  }
  return &o->out;
}
static Rc text_box(const Text *t, const Path *on) {          /* the area lines take up, also when it is empty */
  Rc r = RC_NONE;
  TLay l;
  int i;
  if (t->mode == TX_AREA) return rc_xform(t->m, (Rc) {
    0, 0, t->w, t->h
  });
  if (t->mode == TX_PATH) return path_bounds(on);
  l = text_layout(t, on);
  for (i = 0; i < l.n; i++) {
    const TGlyph *g = &l.g[i];
    if (t->vert) {
      rc_pt(&r, pt(g->x - t->size / 2, g->y));
      rc_pt(&r, pt(g->x + t->size / 2, g->y + g->adv));
    }
    else {
      rc_pt(&r, pt(g->x, g->y - t->size * .88));
      rc_pt(&r, pt(g->x + g->adv, g->y + t->size * .16));
    }
  }
  free(l.g);
  return rc_xform(t->m, r);
}
static void obj_box(Obj *o) {
  double g = 0;
  const Stroke *s = &o->st;
  if (o->has_bb) return;
  if (o->kind == O_IMAGE) o->bb = o->im ? rc_xform(o->m, (Rc) {
    0, 0, o->im->w, o->im->h
  }) : RC_NONE;
  else if (o->kind == O_TEXT) o->bb = text_box(&o->t, &o->path);
  else o->bb = path_bounds(&o->path);
  o->vb = o->bb;
  if (o->kind == O_TEXT) rc_add(&o->vb, path_bounds(obj_outline(o)));
  if (o->kind != O_IMAGE && s->p.kind && s->w > 0 && (s->align != AL_INSIDE || s->a0 || s->a1)) {      /* exact, corners and arrows included */
    Poly f = {0}, k = {0};
    Pen pen = { s->w * (s->align ? 2 : 1), s->miter, {0}, 0, s->cap, s->join, s->a0, s->a1 };
    double tol = MAX(s->w * .02, .02);
    int i;
    path_flatten(obj_outline(o), MAT_ID, tol, &f);
    stroke_poly(&f, &pen, tol, &k);
    for (i = 0; i < k.n; i++) rc_pt(&o->vb, k.p[i]);
    poly_free(&f);
    poly_free(&k);
    g = tol;
  }
  o->vb = rc_grow(o->vb, g);
  o->has_bb = 1;
}
static Rc fx_grow(const Obj *o, Rc r) {
  Rc b = r;
  const Fx *f = o->fx;
  if (!rc_ok(r)) return r;
  if (f[FX_BLUR].on) b = rc_grow(b, f[FX_BLUR].r * 3);
  r = b;
  if (f[FX_SHADOW].on) {
    Rc s = rc_grow(b, f[FX_SHADOW].r * 3);
    s.x0 += f[FX_SHADOW].dx;
    s.x1 += f[FX_SHADOW].dx;
    s.y0 += f[FX_SHADOW].dy;
    s.y1 += f[FX_SHADOW].dy;
    rc_add(&r, s);
  }
  if (f[FX_GLOW].on) rc_add(&r, rc_grow(b, f[FX_GLOW].r * 3));
  return r;
}

/* ── the list ──────────────────────────────────────────────────────── */
int node_end(const Doc *d, int i) {
  int e = i + 1;
  while (e < d->s.n && d->s.v[e].d > d->s.v[i].d) e++;
  return e;
}
int node_up(const Doc *d, int i) {
  int k = d->s.v[i].d;
  while (--i >= 0) if (d->s.v[i].d < k) return i;
  return -1;
}
int node_shown(const Doc *d, int i) {
  for (; i >= 0; i = node_up(d, i)) if (d->s.v[i].hide) return 0;
  return 1;
}
int node_locked(const Doc *d, int i) {
  for (; i >= 0; i = node_up(d, i)) if (d->s.v[i].lock) return 1;
  return 0;
}
int node_find(const Doc *d, unsigned id) {
  int i;
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].o->id == id) return i;
  return -1;
}
int node_clip(const Doc *d, int i) {
  int j, e, c = -1;
  if (!d->s.v[i].o->clip) return -1;
  for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) c = j;
  return c;
}
Rc node_bounds(Doc *d, int i, int visual) {
  Obj *o = d->s.v[i].o;
  Rc r = RC_NONE;
  int j, e, c;
  if (o->kind > O_GROUP) {
    obj_box(o);
    return visual ? fx_grow(o, o->vb) : o->bb;
  }
  if ((c = node_clip(d, i)) >= 0) r = node_bounds(d, c, 0);
  else for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) if (!d->s.v[j].hide) rc_add(&r, node_bounds(d, j, visual));
  return visual ? fx_grow(o, r) : r;
}
int node_insert(Doc *d, int at, int depth, Obj *o) {
  d->s.v = xrealloc(d->s.v, sizeof(Node) * (size_t)(d->s.n + 1));
  memmove(d->s.v + at + 1, d->s.v + at, sizeof(Node) * (size_t)(d->s.n - at));
  memset(&d->s.v[at], 0, sizeof(Node));
  d->s.v[at].o = o;
  d->s.v[at].d = depth;
  d->s.n++;
  return at;
}
void node_remove(Doc *d, int i) {
  int e = node_end(d, i), j;
  for (j = i; j < e; j++) obj_drop(d->s.v[j].o);
  memmove(d->s.v + i, d->s.v + e, sizeof(Node) * (size_t)(d->s.n - e));
  d->s.n -= e - i;
}
int node_move(Doc *d, int from, int to, int depth) {
  int e = node_end(d, from), n = e - from, k, i, layer = d->s.v[from].o->kind == O_LAYER;
  Node *t;
  if (to > from && to < e) return from;
  t = xalloc(sizeof(Node) * (size_t)n);
  memcpy(t, d->s.v + from, sizeof(Node) * (size_t)n);
  memmove(d->s.v + from, d->s.v + e, sizeof(Node) * (size_t)(d->s.n - e));
  if (to >= e) to -= n;
  /* a depth that keeps the tree a tree: layers at the bottom, everything else in a layer or a group */
  if (layer) {
    depth = 0;
    while (to < d->s.n - n && d->s.v[to].d) to++;
  }
  else {
    if (!to) {
      if (d->s.n - n < 1) {
        memcpy(d->s.v, t, sizeof(Node) * (size_t)n);
        free(t);
        return 0;
      }
      to = 1;
    }
    {
      const Node *u = &d->s.v[to - 1];
      int hi = u->d + (u->o->kind <= O_GROUP), lo = to < d->s.n - n ? d->s.v[to].d : 1;
      depth = CLAMP(depth, MAX(lo, 1), MAX(hi, 1));
    }
  }
  for (k = depth - t[0].d, i = 0; i < n; i++) t[i].d += k;
  memmove(d->s.v + to + n, d->s.v + to, sizeof(Node) * (size_t)(d->s.n - n - to));
  memcpy(d->s.v + to, t, sizeof(Node) * (size_t)n);
  free(t);
  return to;
}
int layer_cur(Doc *d) {
  int i = node_find(d, d->s.layer), j;
  if (i < 0 || d->s.v[i].o->kind != O_LAYER) for (i = -1, j = 0; j < d->s.n; j++) if (d->s.v[j].o->kind == O_LAYER) i = j;
  if (i < 0) i = layer_add(d, NULL);
  d->s.layer = d->s.v[i].o->id;
  return i;
}
int layer_add(Doc *d, const char *name) {
  int i, n = 1, at = node_find(d, d->s.layer);
  Obj *o = obj_new(d, O_LAYER);
  for (i = 0; i < d->s.n; i++) n += d->s.v[i].o->kind == O_LAYER;
  if (name) snprintf(o->name, sizeof o->name, "%s", name);
  else snprintf(o->name, sizeof o->name, "レイヤー %d", n);
  i = node_insert(d, at >= 0 ? node_end(d, at) : d->s.n, 0, o);
  d->s.v[i].open = 1;
  d->s.layer = o->id;
  return i;
}
int doc_add(Doc *d, Obj *o) {
  int l = layer_cur(d), i = node_insert(d, node_end(d, l), 1, o);
  sel_none(d);
  d->s.v[i].sel = 1;
  return i;
}

/* ── history ───────────────────────────────────────────────────────── */
static void state_free(State *s) {
  int i;
  for (i = 0; i < s->n; i++) obj_drop(s->v[i].o);
  free(s->v);
  free(s->b);
  memset(s, 0, sizeof *s);
}
static State state_dup(const State *a) {
  State s = *a;
  int i;
  s.v = xalloc(sizeof(Node) * (size_t)(a->n + 1));
  if (a->n) memcpy(s.v, a->v, sizeof(Node) * (size_t)a->n);
  for (i = 0; i < s.n; i++) s.v[i].o->ref++;
  s.b = xalloc(sizeof(Board) * (size_t)(a->nb + 1));
  memcpy(s.b, a->b, sizeof(Board) * (size_t)a->nb);
  return s;
}
#define HISTORY 300
void doc_commit(Doc *d, const char *name) {
  int i;
  for (i = d->ih + 1; i < d->nh; i++) state_free(&d->hist[i]);
  d->nh = d->nh ? d->ih + 1 : 0;
  if (d->nh == HISTORY) {
    state_free(&d->hist[0]);
    memmove(d->hist, d->hist + 1, sizeof(State) * (size_t)--d->nh);
  }
  snprintf(d->s.name, sizeof d->s.name, "%s", name);
  d->s.serial = ++d->serial;
  d->hist = xrealloc(d->hist, sizeof(State) * (size_t)(d->nh + 1));
  d->hist[d->nh] = state_dup(&d->s);
  d->ih = d->nh++;
}
int doc_go(Doc *d, int i) {
  if (i < 0 || i >= d->nh) return 0;
  state_free(&d->s);
  d->s = state_dup(&d->hist[i]);
  d->ih = i;
  return 1;
}
void doc_revert(Doc *d) {
  doc_go(d, d->ih);
}
void doc_keep(Doc *d) {
  state_free(&d->hist[d->ih]);
  d->hist[d->ih] = state_dup(&d->s);
}
int doc_undo(Doc *d) {
  return doc_go(d, d->ih - 1);
}
int doc_redo(Doc *d) {
  return doc_go(d, d->ih + 1);
}
int doc_changed(const Doc *d) {
  return d->hist[d->ih].serial != d->saved;
}
void doc_saved(Doc *d) {
  d->saved = d->hist[d->ih].serial;
}
Doc *doc_new(double w, double h) {
  Doc *d = xalloc(sizeof *d);
  d->s.b = xalloc(sizeof(Board));
  d->s.nb = 1;
  d->s.b[0].r = (Rc) {
    0, 0, w, h
  };
  strcpy(d->s.b[0].name, "アートボード 1");
  layer_add(d, NULL);
  doc_commit(d, "新規");
  doc_saved(d);
  return d;
}
void doc_free(Doc *d) {
  int i;
  if (!d) return;
  for (i = 0; i < d->nh; i++) state_free(&d->hist[i]);
  free(d->hist);
  state_free(&d->s);
  free(d);
}
Board *board_at(Doc *d, Pt p) {
  int i;
  for (i = d->s.nb - 1; i >= 0; i--) {
    Rc r = d->s.b[i].r;
    if (p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1) return &d->s.b[i];
  }
  return NULL;
}

/* ── finding what is under a point ─────────────────────────────────── */
int obj_hit(Doc *d, int i, Pt p, double tol) {
  Obj *o = d->s.v[i].o;
  int s, k;
  double t, n;
  Rc r;
  Pt q;
  if (!rc_hit(rc_grow(node_bounds(d, i, 1), tol), (Rc) {
  p.x, p.y, p.x, p.y
})) return 0;
  if (o->kind == O_IMAGE) {
    q = mat_pt(mat_inv(o->m), p);
    return q.x >= 0 && q.y >= 0 && q.x <= o->im->w && q.y <= o->im->h;
  }
  if (o->kind == O_TEXT && o->t.mode != TX_PATH) {
    Text u = o->t;
    u.m = MAT_ID;
    q = mat_pt(mat_inv(o->t.m), p);
    r = rc_grow(text_box(&u, &o->path), tol / MAX(mat_size(o->t.m), 1e-9));
    return q.x >= r.x0 && q.x <= r.x1 && q.y >= r.y0 && q.y <= r.y1;
  }
  if (o->fill.kind && path_inside(obj_outline(o), p, o->evenodd)) return 1;
  n = o->path.n ? path_near(&o->path, p, &s, &k, &t) : 1e300;
  return n <= tol + (o->st.p.kind ? o->st.w / 2 * (o->st.align == AL_CENTER ? 1 : 2) : 0);
}
int doc_hit(Doc *d, Pt p, double tol, int deep) {
  int i, j, c;
  for (i = d->s.n - 1; i >= 0; i--) {
    if (d->s.v[i].o->kind <= O_GROUP || !node_shown(d, i) || node_locked(d, i) || !obj_hit(d, i, p, tol)) continue;
    for (j = node_up(d, i), c = i; j >= 0; c = j, j = node_up(d, j)) {
      int m = node_clip(d, j);
      if (m >= 0 && m != c && !path_inside(obj_outline(d->s.v[m].o), p, 0)) break;
    }
    if (j >= 0) continue;
    if (!deep) while (d->s.v[i].d > 1) i = node_up(d, i);
    return i;
  }
  return -1;
}

/* ── selection ─────────────────────────────────────────────────────── */
static int has_sel_anchor(const Path *p) {
  int s, k;
  for (s = 0; s < p->n; s++) for (k = 0; k < p->s[s].n; k++) if (p->s[s].a[k].sel) return 1;
  return 0;
}
void anchors_none(Doc *d) {
  int i, s, k;
  for (i = 0; i < d->s.n; i++) if (has_sel_anchor(&d->s.v[i].o->path)) {
      Obj *o = obj_mut(d, i);
      for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) o->path.s[s].a[k].sel = 0;
    }
}
int anchors_sel(const Doc *d) {
  int i, s, k, n = 0;
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].sel) {
      const Path *p = &d->s.v[i].o->path;
      for (s = 0; s < p->n; s++) for (k = 0; k < p->s[s].n; k++) n += p->s[s].a[k].sel;
    }
  return n;
}
void sel_none(Doc *d) {
  int i;
  anchors_none(d);
  for (i = 0; i < d->s.n; i++) d->s.v[i].sel = 0;
}
void sel_node(Doc *d, int i, int on) {                       /* a group and its members are never selected both */
  int j, e;
  if (d->s.v[i].o->kind == O_LAYER) {
    for (e = node_end(d, i), j = i + 1; j < e; j = node_end(d, j)) sel_node(d, j, on);
    return;
  }
  if (on) {
    for (j = node_up(d, i); j >= 0; j = node_up(d, j)) d->s.v[j].sel = 0;
    for (e = node_end(d, i), j = i + 1; j < e; j++) d->s.v[j].sel = 0;
  }
  d->s.v[i].sel = (uint8_t)on;
}
void sel_all(Doc *d) {
  int i;
  sel_none(d);
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].d == 1 && node_shown(d, i) && !node_locked(d, i)) d->s.v[i].sel = 1;
}
int sel_next(const Doc *d, int i) {
  for (i++; i < d->s.n; i++) if (d->s.v[i].sel) return i;
  return -1;
}
int sel_first(const Doc *d) {
  return sel_next(d, -1);
}
int sel_count(const Doc *d) {
  int i, n = 0;
  for (i = 0; i < d->s.n; i++) n += d->s.v[i].sel;
  return n;
}
Rc sel_bounds(Doc *d, int visual) {
  Rc r = RC_NONE;
  int i;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) rc_add(&r, node_bounds(d, i, visual));
  return r;
}
void sel_leaves(Doc *d, void (*fn)(Doc *, int, void *), void *ud) {
  int i, j, e;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) for (e = node_end(d, i), j = i; j < e; j++) if (d->s.v[j].o->kind > O_GROUP) fn(d, j, ud);
}
static int seg_in(Pt p, Pt q, Rc r) {                        /* Liang-Barsky */
  double t0 = 0, t1 = 1, dx = q.x - p.x, dy = q.y - p.y;
  int s;
  for (s = 0; s < 4; s++) {
    double e = s == 0 ? -dx : s == 1 ? dx : s == 2 ? -dy : dy, g = s == 0 ? p.x - r.x0 : s == 1 ? r.x1 - p.x : s == 2 ? p.y - r.y0 : r.y1 - p.y;
    if (e == 0) {
      if (g < 0) return 0;
    }
    else if (e < 0) t0 = MAX(t0, g / e);
    else t1 = MIN(t1, g / e);
  }
  return t0 <= t1;
}
static int touches(Doc *d, int i, Rc r) {                    /* does the object reach into the rectangle? */
  Rc b = node_bounds(d, i, 0);
  Obj *o = d->s.v[i].o;
  Poly f = {0};
  int k, j, a = 0, hit = 0;
  if (!rc_ok(b) || !rc_hit(b, r)) return 0;
  if (o->kind != O_PATH || (b.x0 >= r.x0 && b.x1 <= r.x1 && b.y0 >= r.y0 && b.y1 <= r.y1)) return 1;
  path_flatten(&o->path, MAT_ID, .2, &f);
  for (k = 0; k < f.ns && !hit; a = f.end[k++]) for (j = a; j < f.end[k] && !hit; j++) hit = seg_in(f.p[j], f.p[j + 1 < f.end[k] ? j + 1 : f.closed[k] ? a : j], r);
  poly_free(&f);
  return hit || (o->fill.kind && path_inside(&o->path, pt(r.x0, r.y0), o->evenodd));
}
void sel_rect(Doc *d, Rc r, int add_to) {
  int i, j;
  if (!add_to) sel_none(d);
  for (i = 0; i < d->s.n; i++) {
    if (d->s.v[i].o->kind <= O_GROUP || !node_shown(d, i) || node_locked(d, i) || !touches(d, i, r)) continue;
    for (j = i; d->s.v[j].d > 1; j = node_up(d, j)) {} sel_node(d, j, 1);
  }
}

/* ── moving things ─────────────────────────────────────────────────── */
void node_xform(Doc *d, int i, Mat m, int strokes) {
  int e = node_end(d, i), j, k;
  double z = mat_size(m);
  for (j = i; j < e; j++) {
    Obj *o = obj_mut(d, j);
    path_xform(&o->path, m);
    o->lm = mat_mul(m, o->lm);
    o->m = mat_mul(m, o->m);
    o->fill.m = mat_mul(m, o->fill.m);
    o->st.p.m = mat_mul(m, o->st.p.m);
    if (o->kind == O_TEXT) {
      if (o->t.mode == TX_PATH) {
        o->t.size *= z;
        o->t.lead *= z;
      }
      else o->t.m = mat_mul(m, o->t.m);
    }
    if (!strokes || fabs(z - 1) < 1e-9) continue;
    o->st.w *= z;
    for (k = 0; k < o->st.ndash; k++) o->st.dash[k] *= z;
    for (k = 0; k < FX_COUNT; k++) {
      o->fx[k].r *= (float)z;
      o->fx[k].dx *= (float)z;
      o->fx[k].dy *= (float)z;
    }
  }
}
void sel_xform(Doc *d, Mat m, int strokes) {
  int i;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) node_xform(d, i, m, strokes);
}
void anchors_xform(Doc *d, Mat m) {
  int i, s, k;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) {
    Obj *o;
    if (!has_sel_anchor(&d->s.v[i].o->path)) continue;
    o = obj_mut(d, i);
    o->live = LV_NONE;
    for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) {
        Anchor *a = &o->path.s[s].a[k];
        if (a->sel) {
          a->p = mat_pt(m, a->p);
          a->i = mat_pt(m, a->i);
          a->o = mat_pt(m, a->o);
        }
      }
  }
}
static void prune(Doc *d) {
  int i;  /* groups that became empty */
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].o->kind == O_GROUP && node_end(d, i) == i + 1) node_remove(d, i);
}
void sel_delete(Doc *d) {
  int i;
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel) node_remove(d, i);
  prune(d);
}
static int gather(Doc *d) {                                  /* make the selected nodes neighbours, at the place of the topmost; returns the first */
  int i, n = sel_count(d), k = 0, at, dep;
  unsigned *id = xalloc(sizeof *id * (size_t)(n + 1));
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) id[k++] = d->s.v[i].o->id;
  at = node_find(d, id[n - 1]);
  dep = d->s.v[at].d;
  for (k = n - 2; k >= 0; k--) {
    node_move(d, node_find(d, id[k]), at, dep);
    at = node_find(d, id[k]);
  }
  free(id);
  return at;
}
int sel_group(Doc *d, int clip) {
  int n = sel_count(d), i, k, e, dep, top = -1;
  Obj *g;
  if (n < 1 || (clip && n < 2)) return 0;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) top = i;
  if (clip && d->s.v[top].o->kind != O_PATH && d->s.v[top].o->kind != O_TEXT) return 0;
  if (clip) {
    Obj *c = obj_mut(d, top);
    c->fill.kind = c->st.p.kind = PT_NONE;
    c->op = 1;
    c->mode = 0;
  }
  i = gather(d);
  dep = d->s.v[i].d;
  for (e = i, k = 0; k < n; k++) e = node_end(d, e);
  for (k = i; k < e; k++) {
    d->s.v[k].d++;
    d->s.v[k].sel = 0;
  }
  g = obj_new(d, O_GROUP);
  g->clip = clip;
  strcpy(g->name, clip ? "クリップグループ" : "グループ");
  node_insert(d, i, dep, g);
  d->s.v[i].sel = 1;
  prune(d);
  return 1;
}
int sel_ungroup(Doc *d) {
  int i, j, e, n = 0;
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].sel && d->s.v[i].o->kind == O_GROUP) {
      int dep = d->s.v[i].d;
      e = node_end(d, i);
      for (j = i + 1; j < e; j++) if (--d->s.v[j].d == dep) d->s.v[j].sel = 1;
      obj_drop(d->s.v[i].o);
      memmove(d->s.v + i, d->s.v + i + 1, sizeof(Node) * (size_t)(d->s.n - i - 1));
      d->s.n--;
      n++;
      i = e - 2;
    }
  return n;
}
void sel_order(Doc *d, int how) {
  int n = sel_count(d), k = 0, i, j, p, e, up = how == OR_FORWARD || how == OR_BACK;
  unsigned *id = xalloc(sizeof *id * (size_t)(n + 1));
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) id[k++] = d->s.v[i].o->id;
  for (k = 0; k < n; k++) {                                /* the order of work keeps the order among the selected */
    i = node_find(d, id[up ? n - 1 - k : k]);
    p = node_up(d, i);
    e = p >= 0 ? node_end(d, p) : d->s.n;
    if (how == OR_FRONT) node_move(d, i, e, d->s.v[i].d);
    else if (how == OR_BACK) node_move(d, i, p + 1, d->s.v[i].d);
    else if (how == OR_FORWARD) {
      j = node_end(d, i);
      if (j < e && !d->s.v[j].sel) node_move(d, i, node_end(d, j), d->s.v[i].d);
    }
    else if (i > p + 1) {
      for (j = p + 1; node_end(d, j) < i; j = node_end(d, j)) {} if (!d->s.v[j].sel) node_move(d, i, j, d->s.v[i].d);
    }
  }
  free(id);
}
typedef struct {
  int i;
  double k, a, b;
} Al;
static int al_cmp(const void *a, const void *b) {
  const Al *x = a, *y = b;
  return x->k < y->k ? -1 : x->k > y->k;
}
void sel_align(Doc *d, int how, int board) {
  int n = sel_count(d), i, k = 0, x = how == AN_LEFT || how == AN_HCENTER || how == AN_RIGHT || how == AN_HSPACE;
  Rc r = sel_bounds(d, 0);
  if (!n) return;
  if (board || n == 1) {
    Board *b = board_at(d, pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2));
    r = b ? b->r : d->s.b[0].r;
  }
  if (how >= AN_HSPACE) {
    Al *l = xalloc(sizeof *l * (size_t)n);
    double sum = 0, at = x ? r.x0 : r.y0, gap;
    for (i = sel_first(d); i >= 0; i = sel_next(d, i)) {
      Rc b = node_bounds(d, i, 0);
      l[k].i = i;
      l[k].a = x ? b.x0 : b.y0;
      l[k].b = x ? b.x1 : b.y1;
      l[k].k = l[k].a + l[k].b;
      sum += l[k].b - l[k].a;
      k++;
    }
    qsort(l, (size_t)n, sizeof *l, al_cmp);
    gap = n > 1 ? ((x ? r.x1 - r.x0 : r.y1 - r.y0) - sum) / (n - 1) : 0;
    for (k = 0; n > 1 && k < n; k++) {
      double by = at - l[k].a;
      node_xform(d, l[k].i, x ? mat_move(by, 0) : mat_move(0, by), 0);
      at += l[k].b - l[k].a + gap;
    }
    free(l);
    return;
  }
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) {
    Rc b = node_bounds(d, i, 0);
    double dx = how == AN_LEFT ? r.x0 - b.x0 : how == AN_RIGHT ? r.x1 - b.x1 : (r.x0 + r.x1 - b.x0 - b.x1) / 2, dy = how == AN_TOP ? r.y0 - b.y0 : how == AN_BOTTOM ? r.y1 - b.y1 : (r.y0 + r.y1 - b.y0 - b.y1) / 2;
    if (rc_ok(b)) node_xform(d, i, x ? mat_move(dx, 0) : mat_move(0, dy), 0);
  }
}

/* ── shapes from shapes ────────────────────────────────────────────── */
static Path united(const Path *p, int eo) {                  /* where edges all but coincide the pieces may not fit: then again, shaken a little */
  Path none = {0}, q, r;
  int t, i, k;
  unsigned z = 12345;
  Rc b = path_bounds(p);
  double by = rc_ok(b) ? MAX(b.x1 - b.x0, b.y1 - b.y0) * 2e-6 : 0;
  g_broken = 0;
  r = path_bool(p, eo, &none, 0, BO_UNITE);
  for (t = 0; g_broken && t < 5; t++) {
    q = path_dup(p);
    path_free(&r);
    by *= 2;
    for (i = 0; i < q.n; i++) for (k = 0; k < q.s[i].n; k++) {
        Anchor *a = &q.s[i].a[k];
        Pt d;
        z = z * 1103515245 + 12345;
        d.x = ((z >> 16 & 1023) / 1023. - .5) * by;
        z = z * 1103515245 + 12345;
        d.y = ((z >> 16 & 1023) / 1023. - .5) * by;
        a->p = add(a->p, d);
        a->i = add(a->i, d);
        a->o = add(a->o, d);
      }
    g_broken = 0;
    r = path_bool(&q, eo, &none, 0, BO_UNITE);
    path_free(&q);
  }
  return r;
}
Path stroke_outline(Obj *o) {                                /* the area the stroke paints, with curves again */
  Poly f = {0}, s = {0};
  Path h, u, r;
  const Path *p = obj_outline(o);
  const Stroke *t = &o->st;
  Rc bb = path_bounds(p);
  double tol = MAX(CLAMP(t->w * .004, .005, .05), rc_ok(bb) ? MAX(bb.x1 - bb.x0, bb.y1 - bb.y0) * 3e-5 : 0);
  Pen pen = { t->w * (t->align ? 2 : 1), t->miter, {0}, t->ndash, t->cap, t->join, t->a0, t->a1 };
  memcpy(pen.dash, t->dash, sizeof pen.dash);
  path_flatten(p, MAT_ID, tol, &f);
  stroke_poly(&f, &pen, tol, &s);
  h = poly_path(&s);
  u = united(&h, 0);
  path_free(&h);
  poly_free(&f);
  poly_free(&s);
  r = path_refit(&u, tol * 3);
  path_free(&u);
  if (t->align) {
    u = path_bool(&r, 0, p, o->evenodd, t->align == AL_INSIDE ? BO_AND : BO_MINUS);
    path_free(&r);
    r = u;
  }
  return r;
}
static int leaves(Doc *d, int **out) {                       /* selected paths and texts, bottom to top */
  int i, j, e, n = 0;
  *out = xalloc(sizeof(int) * (size_t)(d->s.n + 1));
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) for (e = node_end(d, i), j = i; j < e; j++) if (d->s.v[j].o->kind == O_PATH || d->s.v[j].o->kind == O_TEXT) (*out)[n++] = j;
  return n;
}
static void look(Obj *to, const Obj *from) {
  to->fill = from->fill;
  to->st = from->st;
  to->op = from->op;
  to->mode = from->mode;
  memcpy(to->fx, from->fx, sizeof to->fx);
}
typedef struct {
  Path *f;
  Obj **st;
  int n, cap;
} Faces;
static void face_put(Faces *z, Path p, Obj *o) {
  if (!p.n) {
    path_free(&p);
    return;
  }
  if (z->n == z->cap) {
    z->cap = z->cap * 2 + 16;
    z->f = xrealloc(z->f, sizeof(Path) * (size_t)z->cap);
    z->st = xrealloc(z->st, sizeof(Obj *) * (size_t)z->cap);
  }
  z->f[z->n] = p;
  z->st[z->n++] = o;
}
int sel_faces(Doc *d, Path **face, Obj ***style) {
  int *l, n = leaves(d, &l), i, k;
  Path all = {0};
  Faces z = {0};
  for (i = 0; i < n; i++) {
    Obj *o = d->s.v[l[i]].o;
    const Path *p = obj_outline(o);
    int m = z.n;
    Path r, u;
    for (k = 0; k < m; k++) {
      Path in;
      if (!z.f[k].n || !rc_hit(path_bounds(&z.f[k]), path_bounds(p))) continue;
      in = path_bool(&z.f[k], 0, p, o->evenodd, BO_AND);
      if (!in.n) {
        path_free(&in);
        continue;
      }
      r = path_bool(&z.f[k], 0, p, o->evenodd, BO_MINUS);
      path_free(&z.f[k]);
      z.f[k] = r;
      face_put(&z, in, o);
    }
    r = path_bool(p, o->evenodd, &all, 0, BO_MINUS);
    face_put(&z, r, o);
    u = path_bool(&all, 0, p, o->evenodd, BO_UNITE);
    path_free(&all);
    all = u;
  }
  for (i = 0, k = 0; i < z.n; i++) if (z.f[i].n) {
      z.f[k] = z.f[i];
      z.st[k++] = z.st[i];
    }
    else path_free(&z.f[i]);
  path_free(&all);
  free(l);
  *face = z.f;
  *style = z.st;
  return k;
}
int sel_replace(Doc *d, Obj **o, int n, const char *group) {               /* put new objects where the topmost selected one was */
  int i, k, top = -1, at, dep;
  unsigned mark;
  Obj *m;
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].sel) top = i;
  if (top < 0) return 0;
  dep = d->s.v[top].d;
  m = obj_new(d, O_GROUP);
  mark = m->id;
  strcpy(m->name, group ? group : "");
  node_insert(d, node_end(d, top), dep, m);
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel) node_remove(d, i);
  at = node_find(d, mark);
  for (k = 0; k < n; k++) node_insert(d, at + 1 + k, dep + 1, o[k]);
  d->s.v[at].sel = 1;
  if (!group) sel_ungroup(d);
  prune(d);
  return 1;
}
int sel_pathfinder(Doc *d, int op) {
  int *l, n = leaves(d, &l), i, k, ok = 0;
  if (n < 2) {
    free(l);
    return 0;
  }
  if (op == PF_DIVIDE || op == PF_TRIM) {
    Path *f;
    Obj **st, **o;
    int m;
    if (op == PF_DIVIDE) m = sel_faces(d, &f, &st);
    else {
      Path above = {0};
      Faces z = {0};
      for (i = n - 1; i >= 0; i--) {
        Obj *b = d->s.v[l[i]].o;
        Path r = path_bool(obj_outline(b), b->evenodd, &above, 0, BO_MINUS), u = path_bool(&above, 0, obj_outline(b), b->evenodd, BO_UNITE);
        path_free(&above);
        above = u;
        face_put(&z, r, b);
      }
      path_free(&above);
      f = z.f;
      st = z.st;
      m = z.n;
      for (i = 0, k = m - 1; i < k; i++, k--) {
        Path t = f[i];
        Obj *s = st[i];
        f[i] = f[k];
        f[k] = t;
        st[i] = st[k];
        st[k] = s;
      }
    }
    o = xalloc(sizeof(Obj *) * (size_t)(m + 1));
    for (i = 0; i < m; i++) {
      o[i] = obj_new(d, O_PATH);
      look(o[i], st[i]);
      if (op == PF_TRIM) o[i]->st.p.kind = PT_NONE;
      o[i]->path = f[i];
    }
    if (m) ok = sel_replace(d, o, m, "グループ");
    free(o);
    free(f);
    free(st);
  } else {
    Obj *b = d->s.v[l[op == PF_MINUSBACK ? n - 1 : 0]].o, *s = op == PF_MINUS ? b : d->s.v[l[n - 1]].o, *r;
    Path acc = united(obj_outline(b), b->evenodd);
    for (k = 1; k < n; k++) {
      Obj *c = d->s.v[l[op == PF_MINUSBACK ? n - 1 - k : k]].o;
      Path t = path_bool(&acc, 0, obj_outline(c), c->evenodd, op == PF_UNITE ? BO_UNITE : op == PF_AND ? BO_AND : op == PF_XOR ? BO_XOR : BO_MINUS);
      path_free(&acc);
      acc = t;
    }
    if (acc.n) {
      r = obj_new(d, O_PATH);
      look(r, s);
      r->path = acc;
      ok = sel_replace(d, &r, 1, NULL);
    }
    else path_free(&acc);
  }
  free(l);
  return ok;
}
int sel_outline_stroke(Doc *d) {
  int *l, n = leaves(d, &l), i, m = 0;
  for (i = n - 1; i >= 0; i--) {
    int at = l[i], sel = d->s.v[at].sel;
    Obj *o = d->s.v[at].o, *s;
    if (!o->st.p.kind || o->st.w <= 0) continue;
    s = obj_new(d, O_PATH);
    s->path = stroke_outline(o);
    s->fill = o->st.p;
    s->op = o->op;
    s->mode = o->mode;
    m++;
    if (o->fill.kind) {
      o = obj_mut(d, at);
      o->st.p.kind = PT_NONE;
      node_insert(d, at + 1, d->s.v[at].d, s);
      d->s.v[at + 1].sel = (uint8_t)sel;
    }
    else {
      memcpy(s->fx, o->fx, sizeof s->fx);
      d->s.v[at].o = s;
      obj_drop(o);
    }
  }
  free(l);
  return m;
}
int sel_outline_text(Doc *d) {
  int *l, n = leaves(d, &l), i, m = 0;
  for (i = 0; i < n; i++) if (d->s.v[l[i]].o->kind == O_TEXT) {
      Obj *o = obj_mut(d, l[i]);
      Path p = path_dup(obj_outline(o));
      obj_path_set(o, p);
      o->kind = O_PATH;
      if (!*o->name) snprintf(o->name, sizeof o->name, "アウトライン");
      free(o->t.s);
      o->t.s = NULL;
      m++;
    }
  free(l);
  return m;
}
int sel_offset(Doc *d, double by, int join) {
  int *l, n = leaves(d, &l), i, m = 0;
  for (i = n - 1; i >= 0 && by != 0; i--) {
    Obj *o = d->s.v[l[i]].o, *r, *t = obj_new(d, O_PATH);
    Path s, q;
    t->path = path_dup(obj_outline(o));
    t->st.w = fabs(by) * 2;
    t->st.miter = 4;
    t->st.join = join;
    t->st.cap = CAP_ROUND;
    s = stroke_outline(t);
    obj_drop(t);
    q = path_bool(obj_outline(o), o->evenodd, &s, 0, by > 0 ? BO_UNITE : BO_MINUS);
    path_free(&s);
    if (!q.n) {
      path_free(&q);
      continue;
    }
    r = obj_new(d, O_PATH);
    look(r, o);
    r->path = q;
    node_insert(d, by > 0 ? l[i] : l[i] + 1, d->s.v[l[i]].d, r);
    m++;
  }
  free(l);
  return m;
}
int sel_simplify(Doc *d, double tol) {
  int *l, n = leaves(d, &l), i, m = 0;
  for (i = 0; i < n; i++) if (d->s.v[l[i]].o->kind == O_PATH) {
      Obj *o = obj_mut(d, l[i]);
      obj_path_set(o, path_refit(&o->path, tol));
      m++;
    }
  free(l);
  return m;
}
int sel_compound(Doc *d) {
  int *l, n = leaves(d, &l), i;
  Obj *r;
  if (n < 2) {
    free(l);
    return 0;
  }
  r = obj_new(d, O_PATH);
  look(r, d->s.v[l[0]].o);
  r->evenodd = 1;
  strcpy(r->name, "複合パス");
  for (i = 0; i < n; i++) path_join(&r->path, obj_outline(d->s.v[l[i]].o));
  free(l);
  return sel_replace(d, &r, 1, NULL);
}
static Obj *part(Doc *d, const Obj *from, int s) {
  Obj *r = obj_new(d, O_PATH);
  Path one = { &from->path.s[s], 1 };
  look(r, from);
  r->path = path_dup(&one);
  return r;
}
int sel_uncompound(Doc *d) {
  int i, k, m = 0;
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel && d->s.v[i].o->kind == O_PATH && d->s.v[i].o->path.n > 1) {
      Obj *o = d->s.v[i].o;
      int dep = d->s.v[i].d, n = o->path.n;
      for (k = 0; k < n; k++) {
        node_insert(d, i + 1 + k, dep, part(d, o, k));
        d->s.v[i + 1 + k].sel = 1;
      }
      node_remove(d, i);
      m++;
    }
  return m;
}
void sel_reverse(Doc *d) {
  int *l, n = leaves(d, &l), i, k;
  for (i = 0; i < n; i++) if (d->s.v[l[i]].o->kind == O_PATH) {
      Obj *o = obj_mut(d, l[i]);
      o->live = LV_NONE;
      for (k = 0; k < o->path.n; k++) sub_reverse(&o->path.s[k]);
    }
  free(l);
}
int sel_join(Doc *d) {                                       /* close one open path, or connect the nearest ends of several */
  int *l, n = leaves(d, &l), i, m = 0, a = -1, b = -1, ea = 0, eb = 0, x, y;
  double best = 1e300;
  Obj *o, *q;
  Sub *s, *t;
  for (i = 0; i < n; i++) {
    const Obj *z = d->s.v[l[i]].o;
    if (z->kind == O_PATH && z->path.n == 1 && !z->path.s[0].closed && z->path.s[0].n > 1) l[m++] = l[i];
  }
  if (!m) {
    free(l);
    return 0;
  }
  if (m == 1) {
    o = obj_mut(d, l[0]);
    s = &o->path.s[0];
    o->live = 0;
    if (s->n > 2 && dist(s->a[0].p, s->a[s->n - 1].p) < 1e-3) {
      s->a[0].i = s->a[s->n - 1].i;
      s->n--;
    }
    s->closed = 1;
    free(l);
    return 1;
  }
  for (i = 0; i < m; i++) for (x = i + 1; x < m; x++) for (y = 0; y < 4; y++) {
        const Sub *u = &d->s.v[l[i]].o->path.s[0], *v = &d->s.v[l[x]].o->path.s[0];
        double e = dist(u->a[y & 1 ? u->n - 1 : 0].p, v->a[y & 2 ? v->n - 1 : 0].p);
        if (e < best) {
          best = e;
          a = l[i];
          b = l[x];
          ea = y & 1;
          eb = y >> 1;
        }
      }
  o = obj_mut(d, a);
  q = obj_mut(d, b);
  s = &o->path.s[0];
  t = &q->path.s[0];
  o->live = 0;
  if (!ea) sub_reverse(s);
  if (eb) sub_reverse(t);
  x = 0;
  if (best < 1e-3) {
    s->a[s->n - 1].o = t->a[0].o;
    x = 1;
  }
  for (; x < t->n; x++) sub_add(s, t->a[x].p, t->a[x].i, t->a[x].o, t->a[x].smooth);
  node_remove(d, b);
  free(l);
  prune(d);
  if (m > 2) sel_join(d);
  return 1;
}

/* ── anchors ───────────────────────────────────────────────────────── */
int anchors_delete(Doc *d) {
  int i, s, k, m = 0;
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel && d->s.v[i].o->kind == O_PATH && has_sel_anchor(&d->s.v[i].o->path)) {
      Obj *o = obj_mut(d, i);
      o->live = LV_NONE;
      for (s = o->path.n - 1; s >= 0; s--) {
        for (k = o->path.s[s].n - 1; k >= 0; k--) if (o->path.s[s].a[k].sel) {
            sub_del(&o->path.s[s], k);
            m++;
          }
        if (o->path.s[s].n < 2) path_del_sub(&o->path, s);
      }
      if (!o->path.n) node_remove(d, i);
    }
  prune(d);
  return m;
}
static void smooth_one(Sub *s, int k) {
  Anchor *a = &s->a[k];
  int p = k ? k - 1 : s->closed ? s->n - 1 : -1, n = k + 1 < s->n ? k + 1 : s->closed ? 0 : -1;
  Pt t;
  if (p >= 0 && n >= 0) {
    t = unit(sub(s->a[n].p, s->a[p].p));
    a->i = sub(a->p, mul(t, dist(a->p, s->a[p].p) / 3));
    a->o = add(a->p, mul(t, dist(a->p, s->a[n].p) / 3));
  }
  a->smooth = 1;
}
void anchors_smooth(Doc *d, int smooth) {
  int i, s, k;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) if (d->s.v[i].o->kind == O_PATH && has_sel_anchor(&d->s.v[i].o->path)) {
      Obj *o = obj_mut(d, i);
      o->live = LV_NONE;
      for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) {
          Anchor *a = &o->path.s[s].a[k];
          if (!a->sel) continue;
          if (smooth) smooth_one(&o->path.s[s], k);
          else {
            a->i = a->o = a->p;
            a->smooth = 0;
          }
        }
    }
}
static void sub_open(Path *p, int s, int k) {                /* cut subpath s at its anchor k */
  Sub *a = &p->s[s], n = {0}, *z;
  int i;
  if (a->closed) {
    for (i = 0; i <= a->n; i++) {
      const Anchor *q = &a->a[(k + i) % a->n];
      sub_add(&n, q->p, q->i, q->o, q->smooth);
    }
    n.a[0].i = n.a[0].p;
    n.a[n.n - 1].o = n.a[n.n - 1].p;
    free(a->a);
    *a = n;
    return;
  }
  if (k <= 0 || k >= a->n - 1) return;
  for (i = k; i < a->n; i++) {
    Anchor *q = sub_add(&n, a->a[i].p, a->a[i].i, a->a[i].o, a->a[i].smooth);
    q->sel = a->a[i].sel;
  }
  n.a[0].i = n.a[0].p;
  a->n = k + 1;
  a->a[k].o = a->a[k].p;
  z = path_sub(p, 0);
  *z = n;
}
static void split_open(Doc *d, int i) {                      /* the pieces of an open path become objects of their own */
  Obj *o = d->s.v[i].o;
  int k, n = o->path.n;
  for (k = 0; k < n; k++) if (o->path.s[k].closed) return;
  if (n < 2) return;
  o = obj_mut(d, i);
  for (k = n - 1; k > 0; k--) {
    node_insert(d, i + 1, d->s.v[i].d, part(d, o, k));
    d->s.v[i + 1].sel = 1;
    path_del_sub(&o->path, k);
  }
}
int path_cut(Doc *d, int i, int s, int k, double t) {
  Obj *o = obj_mut(d, i);
  Sub *u = &o->path.s[s];
  int at = t < 1e-3 ? k : t > 1 - 1e-3 ? (k + 1) % u->n : sub_insert(u, k, t);
  if (!u->closed && (at == 0 || at == u->n - 1)) return 0;
  sub_open(&o->path, s, at);
  o->live = LV_NONE;
  split_open(d, i);
  return 1;
}
int anchors_cut(Doc *d) {
  int i, s, k, m = 0;
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel && d->s.v[i].o->kind == O_PATH && has_sel_anchor(&d->s.v[i].o->path)) {
      Obj *o = obj_mut(d, i);
      o->live = LV_NONE;
      for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) if (o->path.s[s].a[k].sel) {
            o->path.s[s].a[k].sel = 0;
            if (!o->path.s[s].closed && (k == 0 || k == o->path.s[s].n - 1)) continue;
            sub_open(&o->path, s, k);
            m++;
            k = -1;
          }
      split_open(d, i);
    }
  return m;
}
static Path cut_away(const Path *p, const Path *area) {      /* what lies outside, for lines without a fill */
  Path r = {0};
  int i, k, j, z;
  for (i = 0; i < p->n; i++) {
    const Sub *s = &p->s[i];
    int first = r.n, was = 1;
    for (k = 0; k < sub_segs(s); k++) {
      Pt q[4], a[4], b[4], c[4];
      double t0 = 0;
      int in = path_inside(area, s->a[k].p, 0);
      sub_seg(s, k, q);
      for (j = 1; j <= 64; j++) {
        double t = j / 64., x = 1;
        int now = path_inside(area, bez_at(q, t), 0);
        if (now == in && j < 64) continue;
        if (now != in) {
          double lo = (j - 1) / 64., hi = t;
          for (z = 0; z < 30; z++) {
            double m = (lo + hi) / 2;
            if (path_inside(area, bez_at(q, m), 0) == in) lo = m;
            else hi = m;
          }
          x = lo;
        }
        if (!in && x > t0) {
          bez_split(q, x, a, b);
          if (t0 > 0) bez_split(a, t0 / x, b, c);
          else memcpy(c, a, sizeof c);
          if (was) sub_add(path_sub(&r, 0), c[0], c[0], c[1], 0);
          else {
            Sub *u = &r.s[r.n - 1];
            u->a[u->n - 1].o = c[1];
          }
          sub_add(&r.s[r.n - 1], c[3], c[2], c[3], x == 1 ? s->a[(k + 1) % s->n].smooth : 0);
          was = 0;
        }
        if (now != in) {
          was = 1;
          t0 = x;
          in = now;
        }
      }
    }
    if (s->closed && r.n > first) {                      /* the piece over the start */
      Sub *a = &r.s[first], *e = &r.s[r.n - 1];
      Pt st = s->a[0].p;
      if (dist(a->a[0].p, st) > 1e-9 || dist(e->a[e->n - 1].p, st) > 1e-9) continue;
      if (a == e) {
        a->a[0].i = a->a[a->n - 1].i;
        a->n--;
        a->closed = 1;
      }
      else {
        e->a[e->n - 1].o = a->a[0].o;
        for (k = 1; k < a->n; k++) sub_add(e, a->a[k].p, a->a[k].i, a->a[k].o, a->a[k].smooth);
        path_del_sub(&r, first);
      }
    }
  }
  return r;
}
int sel_erase(Doc *d, const Path *area) {
  int i, m = 0, all = !sel_count(d);
  Rc r = path_bounds(area);
  for (i = d->s.n - 1; i >= 0; i--) {
    Obj *o = d->s.v[i].o;
    int j, on = all;
    Path q;
    if (o->kind != O_PATH || !node_shown(d, i) || node_locked(d, i) || !rc_hit(node_bounds(d, i, 1), r)) continue;
    for (j = i; j >= 0 && !on; j = node_up(d, j)) on = d->s.v[j].sel;
    if (!on) continue;
    q = o->fill.kind ? path_bool(&o->path, o->evenodd, area, 0, BO_MINUS) : cut_away(&o->path, area);
    m++;
    if (!q.n) {
      path_free(&q);
      node_remove(d, i);
      continue;
    }
    o = obj_mut(d, i);
    obj_path_set(o, q);
    if (o->fill.kind) o->evenodd = 0;
    else {
      int was = d->s.v[i].sel;
      j = d->s.n;
      split_open(d, i);
      for (j = d->s.n - j; j > 0; j--) d->s.v[i + j].sel = (uint8_t)was;
    }
  }
  prune(d);
  return m;
}

/* ── many from few ─────────────────────────────────────────────────── */
static void even_out(Sub *a, int n) {                        /* more anchors, on the longest segments */
  while (a->n < n && sub_segs(a)) {
    int k, b = 0;
    double best = -1;
    Pt q[4];
    for (k = 0; k < sub_segs(a); k++) {
      double l;
      sub_seg(a, k, q);
      l = dist(q[0], q[1]) + dist(q[1], q[2]) + dist(q[2], q[3]);
      if (l > best) {
        best = l;
        b = k;
      }
    }
    sub_insert(a, b, .5);
  }
}
static void line_up(Sub *a, Sub *b) {                        /* same direction, and the start that turns least */
  Path pa = { a, 1 }, pb = { b, 1 };
  int k, j, best = 0;
  double bd = 1e300;
  Anchor *t;
  Rc ra, rb;
  Pt o;
  if (!a->closed || !b->closed) return;
  if (path_area(&pa) * path_area(&pb) < 0) sub_reverse(b);
  ra = path_bounds(&pa);
  rb = path_bounds(&pb);
  o = pt((ra.x0 + ra.x1 - rb.x0 - rb.x1) / 2, (ra.y0 + ra.y1 - rb.y0 - rb.y1) / 2);
  for (k = 0; k < b->n; k++) {
    double e = 0;
    for (j = 0; j < a->n; j++) {
      Pt v = sub(a->a[j].p, add(b->a[(j + k) % b->n].p, o));
      e += dot(v, v);
    }
    if (e < bd - 1e-9) {
      bd = e;
      best = k;
    }
  }
  t = xalloc(sizeof(Anchor) * (size_t)b->n);
  for (j = 0; j < b->n; j++) t[j] = b->a[(j + best) % b->n];
  memcpy(b->a, t, sizeof(Anchor) * (size_t)b->n);
  free(t);
}
static uint32_t mix(uint32_t a, uint32_t b, double t) {
  int i;
  uint32_t o = 0;
  for (i = 0; i < 24; i += 8) {
    double x = a >> i & 255, y = b >> i & 255;
    o |= (uint32_t)lround(x + (y - x) * t) << i;
  }
  return o;
}
static Mat mat_lerp(Mat a, Mat b, double t) {
  return (Mat) {
    a.a + (b.a - a.a) * t, a.b + (b.b - a.b) * t, a.c + (b.c - a.c) * t, a.d + (b.d - a.d) * t, a.e + (b.e - a.e) * t, a.f + (b.f - a.f) * t
  };
}
static Paint paint_mix(const Paint *a, const Paint *b, double t) {
  Paint o = t < .5 ? *a : *b;
  int i;
  if (a->kind != b->kind || (a->kind > PT_SOLID && a->n != b->n)) return o;
  o.c = mix(a->c, b->c, t);
  o.m = mat_lerp(a->m, b->m, t);
  for (i = 0; i < a->n; i++) o.s[i] = (Stop) {
    (float)(a->s[i].t + (b->s[i].t - a->s[i].t) * t), (float)(a->s[i].a + (b->s[i].a - a->s[i].a) * t), mix(a->s[i].c, b->s[i].c, t)
  };
  return o;
}
int sel_blend(Doc *d, int steps) {
  int *l, n = leaves(d, &l), i, k, s, j, m = 0;
  Obj **o;
  if (n < 2 || steps < 1) {
    free(l);
    return 0;
  }
  steps = MIN(steps, 500);
  o = xalloc(sizeof(Obj *) * (size_t)((n - 1) * (steps + 1) + 1));
  for (i = 0; i + 1 < n; i++) {
    Obj *a = d->s.v[l[i]].o, *b = d->s.v[l[i + 1]].o;
    Path p = path_dup(obj_outline(a)), q = path_dup(obj_outline(b));
    int c = MIN(p.n, q.n);
    for (s = 0; s < c; s++) {
      even_out(&p.s[s], q.s[s].n);
      even_out(&q.s[s], p.s[s].n);
      if (p.s[s].n == q.s[s].n) line_up(&p.s[s], &q.s[s]);
    }
    a->ref++;
    o[m++] = a;
    for (k = 1; k <= steps; k++) {
      double t = (double)k / (steps + 1);
      Obj *r = obj_new(d, O_PATH);
      look(r, t < .5 ? a : b);
      r->evenodd = a->evenodd;
      r->fill = paint_mix(&a->fill, &b->fill, t);
      r->st.p = paint_mix(&a->st.p, &b->st.p, t);
      r->st.w = a->st.w + (b->st.w - a->st.w) * t;
      r->op = a->op + (b->op - a->op) * t;
      for (s = 0; s < c; s++) {
        const Sub *u = &p.s[s], *v = &q.s[s];
        Sub *w = path_sub(&r->path, u->closed && v->closed);
        for (j = 0; j < MIN(u->n, v->n); j++) sub_add(w, lerp(u->a[j].p, v->a[j].p, t), lerp(u->a[j].i, v->a[j].i, t), lerp(u->a[j].o, v->a[j].o, t), u->a[j].smooth && v->a[j].smooth);
      }
      o[m++] = r;
    }
    path_free(&p);
    path_free(&q);
  }
  d->s.v[l[n - 1]].o->ref++;
  o[m++] = d->s.v[l[n - 1]].o;
  k = sel_replace(d, o, m, "ブレンド");
  free(o);
  free(l);
  return k;
}
Clip sel_copy(Doc *d) {
  Clip c = {0};
  int i, j, e;
  for (i = sel_first(d); i >= 0; i = sel_next(d, i)) for (e = node_end(d, i), j = i; j < e; j++) {
      c.v = xrealloc(c.v, sizeof(Node) * (size_t)(c.n + 1));
      c.v[c.n] = d->s.v[j];
      c.v[c.n].d -= d->s.v[i].d;
      c.v[c.n].sel = j == i;
      c.v[c.n].o->ref++;
      c.n++;
    }
  return c;
}
void clip_free(Clip *c) {
  int i;
  for (i = 0; i < c->n; i++) obj_drop(c->v[i].o);
  free(c->v);
  memset(c, 0, sizeof *c);
}
static int clip_put(Doc *d, const Clip *c, int at, int dep) {
  int i;
  for (i = 0; i < c->n; i++) {
    Obj *o = obj_dup(c->v[i].o);
    o->id = ++d->ids;
    node_insert(d, at + i, dep + c->v[i].d, o);
    d->s.v[at + i].sel = c->v[i].sel;
    d->s.v[at + i].hide = c->v[i].hide;
  }
  return at + c->n;
}
void clip_paste(Doc *d, const Clip *c, double dx, double dy, int back) {
  int l = layer_cur(d);
  sel_none(d);
  clip_put(d, c, back ? l + 1 : node_end(d, l), 1);
  if (dx != 0 || dy != 0) sel_xform(d, mat_move(dx, dy), 0);
}
int sel_repeat(Doc *d, int kind, int n, int m, double a, double b) {
  Clip c = sel_copy(d);
  Rc r = sel_bounds(d, 0);
  double w = r.x1 - r.x0, h = r.y1 - r.y0;
  int x, y, i, top = -1, at, dep, k;
  Obj *g;
  Pt mid = pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
  unsigned id;
  if (!c.n || n < 1 || n * MAX(m, 1) > 5000) {
    clip_free(&c);
    return 0;
  }
  for (i = 0; i < d->s.n; i++) if (d->s.v[i].sel) top = i;
  dep = d->s.v[top].d;
  g = obj_new(d, O_GROUP);
  id = g->id;
  strcpy(g->name, kind == 0 ? "グリッドリピート" : kind == 1 ? "ラジアルリピート" : "ミラーリピート");
  at = node_insert(d, node_end(d, top), dep, g);
  for (y = 0; y < (kind ? 1 : m); y++) for (x = 0; x < (kind == 2 ? 2 : n); x++) {
      int s = node_end(d, at), e = clip_put(d, &c, s, dep + 1);
      Mat t = kind == 0 ? mat_move(x * (w + a), y * (h + b)) : kind == 1 ? mat_mul(mat_rot(360. * x / n, mid), mat_move(0, -a)) : x ? mat_scale(-1, 1, pt(r.x1 + a / 2, 0)) : MAT_ID;
      for (k = s; k < e; k = node_end(d, k)) node_xform(d, k, t, 0);
      for (k = s; k < e; k++) d->s.v[k].sel = 0;
    }
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.v[i].sel) node_remove(d, i);
  d->s.v[node_find(d, id)].sel = 1;
  clip_free(&c);
  return 1;
}
