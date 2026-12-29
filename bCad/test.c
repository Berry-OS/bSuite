/*
 * bCad
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - the engine against known volumes, areas and dimensions.  Run by "make test" with ASan and UBSan.
 */
#include "cad.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_bad, g_n;
static const char *g_dir = ".";
static int near_(double a, double b, double tol) {
  return fabs(a - b) <= tol * fmax(1, fabs(b));
}
#define OK(c, ...) do { g_n++; if (!(c)) { g_bad++; printf("test.c:%d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static Doc *load(const char *body) {
  Doc *d = doc_new();
  char err[300], *s = xalloc(strlen(body) + 20);
  int i;
  sprintf(s, "bcad 1\n%s", body);
  OK(doc_parse(d, s, err, sizeof err), "%s", err);
  doc_rebuild(d);
  for (i = 0; i < d->nf; i++) if (*d->f[i].err) OK(0, "%s: %s", d->f[i].name, d->f[i].err);
  free(s);
  return d;
}
/* bodies, volume, area (0: skip) */
static void solid(int line, const char *src, int bodies, double vol, double area, double tol) {
  Doc *d = load(src);
  const State *s = doc_state(d);
  double v = 0, a = 0;
  int i, open = 0;
  for (i = 0; i < s->n; i++) {
    Mass m = mesh_mass(s->b[i].m);
    v += m.vol;
    a += m.area;
    open += s->b[i].m->open;
  }
  OK(s->n == bodies, "line %d: %d bodies, not %d", line, s->n, bodies);
  OK(!open, "line %d: %d open edges", line, open);
  OK(near_(v, vol, tol), "line %d: volume %.9g, not %.9g", line, v, vol);
  if (area) OK(near_(a, area, tol), "line %d: area %.9g, not %.9g", line, a, area);
  doc_free(d);
}
#define SOLID(...) solid(__LINE__, __VA_ARGS__)
#define BOX "box 1 \"b\"\n width 40\n depth 30\n height 20\nend\n"
#define TOP "face 1 0 0 20 1 -2 0 0 1"
static void t_solids(void) {
  double pi = M_PI;
  SOLID(BOX, 1, 24000, 5200, 1e-9);
  SOLID("cylinder 1 \"c\"\n diameter 20\n height 30\nend\n", 1, pi * 3000, pi * 200 + pi * 600, 1e-9);
  SOLID("sphere 1 \"s\"\n diameter 30\nend\n", 1, pi * 4500, 0, 3e-3);
  SOLID("cone 1 \"c\"\n diameter 30\n diameter2 10\n height 12\nend\n", 1, pi * 4 * (225 + 75 + 25), 0, 2e-3);
  SOLID("torus 1 \"t\"\n diameter 40\n tube 10\nend\n", 1, 2 * pi * pi * 20 * 25, 0, 6e-3);
  SOLID(BOX "hole 2 \"h\"\n diameter 6\n at " TOP "\nend\n", 1, 24000 - pi * 180, 5200 - pi * 18 + pi * 120, 1e-9);
  SOLID(BOX "hole 2 \"h\"\n diameter 6\n type counterbore\n cdiameter 11\n cdepth 6\n at " TOP "\nend\n", 1, 24000 - pi * (30.25 * 6 + 9 * 14), 0, 1e-9);
  SOLID(BOX "hole 2 \"h\"\n through no\n depth 10\n tip flat\n at " TOP "\nend\n", 1, 24000 - pi * 90, 0, 1e-9);
  /* boxes that share faces, edges, or nothing */
  SOLID(BOX "box 2 \"b\"\n width 40\n depth 30\n height 5\n z 20\n op join\nend\n", 1, 30000, 2 * (1200 + 1000 + 750), 1e-9);
  SOLID(BOX "box 2 \"b\"\n width 10\n depth 30\n height 20\n x 15\n op cut\nend\n", 1, 18000, 2 * (900 + 600 + 600), 1e-9);
  SOLID(BOX "box 2 \"b\"\n width 10\n depth 10\n height 10\n x 100\n op join\nend\n", 2, 25000, 0, 1e-9);
  SOLID(BOX "box 2 \"b\"\n width 10\n depth 10\n height 50\n z -5\n op intersect\nend\n", 1, 2000, 0, 1e-9);
  SOLID(BOX "box 2 \"b\"\n width 10\n depth 50\n height 20\n op cut\nend\n", 1, 18000, 0, 1e-9);
  SOLID(BOX "cylinder 2 \"c\"\n diameter 30\n height 40\n z -10\n op join\nend\n", 1, 24000 + pi * 225 * 20, 0, 1e-6);
  /* crossing cylinders: Steinmetz */
  SOLID("cylinder 1 \"a\"\n diameter 20\n height 40\n z -20\nend\ncylinder 2 \"b\"\n diameter 20\n height 40\n z -20\n plane xz\n op intersect\nend\n", 1, 16. / 3 * 1000, 0, 4e-3);
  SOLID("cylinder 1 \"a\"\n diameter 20\n height 40\n z -20\nend\ncylinder 2 \"b\"\n diameter 14\n height 40\n z -20\n plane xz\n op cut\nend\n", 1, 9853.5, 0, 6e-2);
  SOLID("sphere 1 \"a\"\n diameter 20\nend\nsphere 2 \"b\"\n diameter 20\n x 10\n op intersect\nend\n", 1, pi * 5 / 12. * 1000, 0, 1e-2);
}
static void t_features(void) {
  double pi = M_PI;
  char t[3000];
  SOLID(BOX "fillet 2 \"f\"\n radius 3\n edges edge 1 20 15 10\nend\n", 1, 24000 - (9 - 9 * pi / 4) * 20, 0, 1e-6);
  SOLID(BOX "chamfer 2 \"f\"\n distance 3\n edges edge 1 20 15 10\nend\n", 1, 24000 - 90, 0, 1e-9);
  SOLID(BOX "chamfer 2 \"f\"\n distance 3\n angle 30\n edges edge 1 20 15 10\nend\n", 1, 24000 - 4.5 * tan(30 * DEG) * 20, 0, 1e-9);
  /* the edges around one face: mitred at the corners */
  SOLID(BOX "chamfer 2 \"f\"\n distance 2\n edges " TOP "\nend\n", 1, 18 * 1200 + 2. / 6 * (1200 + 4 * 38 * 28 + 36 * 26), 0, 1e-9);
  /* all twelve: rounded box = core + slabs + quarter cylinders + eighths of a ball */
  {
    double r = 4, a = 32, b = 22, c = 12;
    SOLID(BOX "fillet 2 \"f\"\n radius 4\n edges " TOP "\n edges face 1 0 0 0 1 -1 0 0 -1\n edges edge 1 20 15 10\n edges edge 1 -20 15 10\n edges edge 1 20 -15 10\n edges edge 1 -20 -15 10\nend\n", 1,
          a * b * c + 2 * r * (a * b + b * c + a * c) + pi * r * r * (a + b + c) + 4. / 3 * pi * r * r * r, 0, 1e-3);
  }
  /* the rim of a cylinder: Pappus */
  SOLID("cylinder 1 \"c\"\n diameter 20\n height 30\nend\nfillet 2 \"f\"\n radius 2\n edges edge 1 10 0 30\nend\n", 1, pi * 3000 - 2 * pi * (4 * 9 - pi * (8 + 8 / (3 * pi))), 0, 1e-3);
  /* a concave one: a post on a plate */
  SOLID("box 1 \"b\"\n width 40\n depth 40\n height 5\nend\ncylinder 2 \"c\"\n diameter 10\n height 25\n op join\nend\nfillet 3 \"f\"\n radius 3\n edges edge 1 5 0 5\nend\n", 1,
        8000 + pi * 500 + 2 * pi * (9 * 6.5 - pi * 9 / 4 * (8 - 4 / pi)), 0, 1e-3);
  SOLID("box 1 \"b\"\n width 40\n depth 30\n height 5\nend\nbox 2 \"c\"\n width 10\n depth 30\n height 20\n op join\nend\nfillet 3 \"f\"\n radius 3\n edges edge 1 5 0 5\nend\n", 1, 6000 + 4500 + (9 - 9 * pi / 4) * 30, 0, 1e-5);
  SOLID(BOX "shell 2 \"s\"\n thickness 2\n open " TOP "\nend\n", 1, 24000 - 36 * 26 * 18, 0, 1e-6);
  SOLID(BOX "shell 2 \"s\"\n thickness 2\n body body 1\nend\n", 1, 24000 - 36 * 26 * 16, 0, 1e-6);
  SOLID("cylinder 1 \"c\"\n diameter 20\n height 30\nend\nshell 2 \"s\"\n thickness 1\n open face 1 0 0 30 1 -2 0 0 1\nend\n", 1, pi * (3000 - 81 * 29), 0, 1e-3);
  SOLID(BOX "split 2 \"s\"\n bodies body 1\n plane yz\nend\n", 2, 24000, 5200 + 1200, 1e-9);
  SOLID(BOX "split 2 \"s\"\n keep front\n bodies body 1\n plane yz\nend\n", 1, 12000, 0, 1e-9);
  SOLID(BOX "move 2 \"m\"\n x 100\n angle 30\n copy yes\n bodies body 1\nend\n", 2, 48000, 0, 1e-9);
  SOLID(BOX "move 2 \"m\"\n scale 2\n bodies body 1\nend\n", 1, 24000 * 8, 5200 * 4, 1e-9);
  SOLID("box 1 \"b\"\n width 10\n depth 10\n height 10\n x 20\nend\nmirror 2 \"m\"\n op new\n source body 1\n plane yz\nend\n", 2, 2000, 0, 1e-9);
  SOLID("box 1 \"b\"\n width 10\n depth 10\n height 10\n x 5\nend\nmirror 2 \"m\"\n source body 1\n plane yz\nend\n", 1, 2000, 1000, 1e-9);
  SOLID(BOX "hole 2 \"h\"\n diameter 4\n at face 1 -15 -10 20 1 -2 0 0 1\nend\npattern 3 \"p\"\n count 4\n spacing 10\n count2 3\n spacing2 10\n source feature 2\n axis x\n axis2 y\nend\n", 1, 24000 - 12 * pi * 80, 0, 1e-9);
  SOLID("cylinder 1 \"c\"\n diameter 60\n height 5\nend\nhole 2 \"h\"\n diameter 6\n at face 1 20 0 5 1 -2 0 0 1\nend\ncircular 3 \"p\"\n count 8\n source feature 2\n axis z\nend\n", 1, pi * (4500 - 8 * 45), 0, 1e-9);
  SOLID(BOX "box 2 \"t\"\n width 10\n depth 10\n height 40\nend\ncombine 3 \"c\"\n op cut\n body body 1\n tools body 2\nend\n", 1, 22000, 0, 1e-9);
  SOLID(BOX "box 2 \"t\"\n width 10\n depth 10\n height 40\nend\ncombine 3 \"c\"\n op intersect\n keep yes\n body body 1\n tools body 2\nend\n", 2, 2000 + 4000, 0, 1e-9);
  /* push a face, on a plane above it */
  SOLID(BOX "extrude 2 \"e\"\n distance 5\n op join\n profile " TOP "\nend\n", 1, 30000, 2 * (1200 + 1000 + 750), 1e-9);
  SOLID("plane 1 \"p\"\n offset 25\n plane xy\nend\nbox 2 \"b\"\n width 10\n depth 10\n height 10\n plane feature 1\nend\n", 1, 1000, 0, 1e-9);
#define RECT(n, w, h, z) "sketch " #n " \"s\"\n plane " z "\n p 0 0\n p " #w " 0\n p " #w " " #h "\n p 0 " #h "\n line 0 1\n line 1 2\n line 2 3\n line 3 0\nend\n"
  SOLID(RECT(1, 10, 20, "xy") "extrude 2 \"e\"\n distance 7\n profile feature 1\nend\n", 1, 1400, 0, 1e-9);
  SOLID(RECT(1, 10, 20, "xz") "extrude 2 \"e\"\n distance 7\n side symmetric\n taper 0\n profile feature 1\nend\n", 1, 1400, 0, 1e-9);
  SOLID(RECT(1, 20, 20, "xy") "extrude 2 \"e\"\n distance 10\n taper 45\n profile region 1 5 5\nend\n", 1, 4000. / 3, 0, 1e-6);
  SOLID(RECT(1, 10, 20, "xy") "revolve 2 \"r\"\n profile feature 1\n axis y\nend\n", 1, pi * 2000, pi * (200 + 400), 1e-9);
  SOLID(RECT(1, 10, 20, "xy") "revolve 2 \"r\"\n angle 90\n profile feature 1\n axis line 1 1\nend\n", 1, pi * 500, 0, 1e-6);
  /* the holes in a profile, islands in them, and overlapping curves */
  SOLID("sketch 1 \"s\"\n plane xy\n p 0 0\n circle 0 10\n circle 0 8\n circle 0 3\nend\nextrude 2 \"e\"\n distance 10\n profile feature 1\nend\n", 2, pi * 10 * (100 - 64 + 9), 0, 1e-9);
  SOLID("sketch 1 \"s\"\n plane xy\n p 0 0\n p 5 0\n circle 0 5\n circle 1 5\nend\nextrude 2 \"e\"\n distance 1\n profile region 1 2.5 0\nend\n", 1, 2 * 25 * acos(.5) - 2.5 * sqrt(75), 0, 2e-3);
  SOLID("sketch 1 \"s\"\n plane xy\n p 0 0\n p 5 0\n circle 0 5\n circle 1 5\nend\nextrude 2 \"e\"\n distance 1\n profile feature 1\nend\n", 1, 50 * pi - (2 * 25 * acos(.5) - 2.5 * sqrt(75)), 0, 2e-3);
  /* a square tube around a corner, and a loft from square to square */
  snprintf(t, sizeof t, "%s%s", "sketch 1 \"s\"\n plane yz\n p -2 -2\n p 2 -2\n p 2 2\n p -2 2\n line 0 1\n line 1 2\n line 2 3\n line 3 0\nend\n",
           "sketch 2 \"p\"\n plane xy\n p 0 0\n p 30 0\n p 30 20\n line 0 1\n line 1 2\nend\nsweep 3 \"w\"\n profile feature 1\n path feature 2\nend\n");
  SOLID(t, 1, 16 * 50, 0, 1e-9);
  SOLID("sketch 1 \"a\"\n plane xy\n p -5 -5\n p 5 -5\n p 5 5\n p -5 5\n line 0 1\n line 1 2\n line 2 3\n line 3 0\nend\nplane 2 \"p\"\n offset 12\n plane xy\nend\n"
        "sketch 3 \"b\"\n plane feature 2\n p -2 -2\n p 2 -2\n p 2 2\n p -2 2\n line 0 1\n line 1 2\n line 2 3\n line 3 0\nend\nloft 4 \"l\"\n profile feature 1\n profile feature 3\nend\n", 1, 4 * (100 + 40 + 16), 0, 1e-9);
}
static void dim(Sketch *s, int kind, int a, int b, int c, double v) {
  char t[40];
  snprintf(t, sizeof t, "%g", v);
  a = sk_con(s, kind, a, b, c, t);
  s->c[a].v = v;
}
static void t_sketch(void) {
  Sketch *s = sk_new();
  int p[4], e[4], i, n;
  Region *r;
  p[0] = sk_pt(s, 1, 1), p[1] = sk_pt(s, 50, 3), p[2] = sk_pt(s, 52, 31), p[3] = sk_pt(s, -2, 28);
  for (i = 0; i < 4; i++) {
    int q[2];
    q[0] = p[i], q[1] = p[(i + 1) % 4];
    e[i] = sk_ent(s, E_LINE, 2, q, 0);
  }
  sk_solve(s, -1, 0, 0);
  OK(s->dof == 8, "dof %d", s->dof);
  sk_con(s, C_HORIZ, ~e[0], NONE, NONE, NULL), sk_con(s, C_VERT, ~e[1], NONE, NONE, NULL);
  sk_con(s, C_PARA, ~e[0], ~e[2], NONE, NULL), sk_con(s, C_PERP, ~e[0], ~e[3], NONE, NULL);
  dim(s, C_DIST, ~e[0], NONE, NONE, 60);
  dim(s, C_DIST, ~e[1], NONE, NONE, 40);
  OK(sk_solve(s, -1, 0, 0), "rectangle");
  OK(s->dof == 2, "dof %d", s->dof);
  sk_con(s, C_FIX, p[0], NONE, NONE, NULL);
  OK(sk_solve(s, -1, 0, 0) && s->dof == 0, "dof %d", s->dof);
  OK(near_(s->p[2].x - s->p[0].x, 60, 1e-7) && near_(s->p[2].y - s->p[0].y, 40, 1e-7), "corner %g %g", s->p[2].x, s->p[2].y);
  n = sk_regions(s, &r);
  OK(n == 1 && near_(r[0].area, 2400, 1e-7), "regions %d", n);
  regions_free(r, n);
  OK(sk_fillet(s, p[2], 5), "corner");
  OK(sk_solve(s, -1, 0, 0), "after the corner");
  n = sk_regions(s, &r);
  OK(n == 1 && near_(r[0].area, 2400 - 25 * (1 - M_PI / 4), 1e-4), "area %.9g", n ? r[0].area : 0);
  regions_free(r, n);
  n = s->ne;
  OK(sk_offset(s, e[0], 3) == 5, "offset");
  i = sk_regions(s, &r);
  OK(i == 2, "regions %d", i);
  regions_free(r, i);
  i = sk_con(s, C_DIST, ~e[0], NONE, NONE, "70");            /* against the other one */
  s->c[i].v = 70;
  OK(!sk_solve(s, -1, 0, 0) && s->bad, "a contradiction goes unseen");
  sk_free(s);
  s = sk_new();                                              /* a line tangent to two circles */
  p[0] = sk_pt(s, 0, 0), p[1] = sk_pt(s, 30, 0), p[2] = sk_pt(s, 1, 11), p[3] = sk_pt(s, 29, 6);
  sk_con(s, C_FIX, p[0], NONE, NONE, NULL), sk_con(s, C_FIX, p[1], NONE, NONE, NULL);
  e[0] = sk_ent(s, E_CIRCLE, 1, p, 10), e[1] = sk_ent(s, E_CIRCLE, 1, p + 1, 5), e[2] = sk_ent(s, E_LINE, 2, p + 2, 0);
  dim(s, C_DIAM, ~e[0], NONE, NONE, 20), dim(s, C_RADIUS, ~e[1], NONE, NONE, 5);
  sk_con(s, C_TANG, ~e[2], ~e[0], NONE, NULL), sk_con(s, C_TANG, ~e[1], ~e[2], NONE, NULL);
  sk_con(s, C_ON, p[2], ~e[0], NONE, NULL), sk_con(s, C_ON, p[3], ~e[1], NONE, NULL);
  OK(sk_solve(s, -1, 0, 0), "tangent");
  OK(near_(hypot(s->p[3].x - s->p[2].x, s->p[3].y - s->p[2].y), sqrt(900 - 25), 1e-4), "length %g", hypot(s->p[3].x - s->p[2].x, s->p[3].y - s->p[2].y));
  OK(sk_trim(s, e[0], v2(10, 0)) >= 0, "trim");
  sk_free(s);
  s = sk_new();                                              /* a cross; cut one arm off */
  p[0] = sk_pt(s, -10, 0), p[1] = sk_pt(s, 10, 0), p[2] = sk_pt(s, 0, -10), p[3] = sk_pt(s, 0, 10);
  e[0] = sk_ent(s, E_LINE, 2, p, 0), e[1] = sk_ent(s, E_LINE, 2, p + 2, 0);
  OK(sk_trim(s, e[0], v2(5, 0)) && s->ne == 3 && s->e[0].dead && near_(s->p[s->e[2].p[1]].x, 0, 1e-9), "trimmed line");
  sk_free(s);
}
static void t_doc(void) {
  Doc *d = doc_new(), *q;
  double v;
  char err[300], *a, *b, path[500];
  static const char *const ext[] = { "stl", "obj", "3mf", "glb", "gltf", "fbx", "dae", "blend", "ply", "off", "step", "svg", "pdf", "dxf", "bcad" };
  int i, k;
  size_t len, i_len;
  Feat *f;
  doc_set_param(d, "w", "20 mm"), doc_set_param(d, "n", "3"), doc_set_param(d, "幅", "w * n + 5");
#define EV(ex, dim, want) OK(doc_eval(d, ex, dim, &v, err, sizeof err) && near_(v, want, 1e-12), "%s = %g (%s)", ex, v, err)
  EV("2 * w + 5 mm", 1, 45); EV("1 in", 1, 25.4); EV("幅", 1, 65); EV("sqrt(w*w)", 1, 20); EV("-2^2 + 3*(4-1)", 0, 5); EV("sin(30 deg)*10", 1, 5); EV("max(w, 30)", 1, 30); EV("2 cm / 4", 1, 5); EV("w/2 + 1/2", 1, 10.5);
  OK(!doc_eval(d, "w * w", 1, &v, err, sizeof err), "an area is no length");
  OK(!doc_eval(d, "2 +", 1, &v, err, sizeof err) && !doc_eval(d, "zz", 1, &v, err, sizeof err) && !doc_eval(d, "1/0", 1, &v, err, sizeof err) && !doc_eval(d, "", 1, &v, err, sizeof err), "bad expressions pass");
  doc_set_param(d, "x", "y"), doc_set_param(d, "y", "x");
  OK(!doc_eval(d, "x", 1, &v, err, sizeof err), "a circle of names");
  d->unit = 1;
  EV("2", 1, 50.8); EV("w + 1", 1, 45.4); EV("10 mm", 1, 10);
  doc_free(d);
  /* STEP keeps round faces round */
  d = load("cylinder 1 \"c\"\n diameter 20\n height 30\nend\nfillet 2 \"f\"\n radius 2\n edges edge 1 10 0 30\nend\nchamfer 3 \"e\"\n distance 1\n edges edge 1 10 0 0\nend\n");
  snprintf(path, sizeof path, "%s/round.step", g_dir);
  OK(doc_export(d, path, 0, err, sizeof err), "%s", err);
  if ((a = (char *)file_read(path, &len))) {
    for (k = 0, b = a; (b = strstr(b, "=ADVANCED_FACE(")); b++) k++;
    OK(k == 5 && strstr(a, "TOROIDAL_SURFACE") && strstr(a, "CONICAL_SURFACE") && strstr(a, "CYLINDRICAL_SURFACE"), "%d faces in STEP", k);
    free(a);
  }
  doc_free(d);
  /* change a dimension: later features find their edges again */
  d = load("param h = 20\n" "box 1 \"b\"\n width 40\n depth 30\n height h\nend\nhole 2 \"h\"\n diameter 6\n at " TOP "\nend\nfillet 3 \"f\"\n radius 2\n edges edge 1 20 0 20 1 -2 1 1\nend\n");
  doc_commit(d);
  v = mesh_mass(doc_state(d)->b[0].m).vol;
  OK(near_(v, 24000 - M_PI * 180 - 30 * (4 - M_PI), 1e-5), "volume %g", v);
  doc_set_param(d, "h", "50");
  OK(!doc_rebuild(d), "rebuild: %s%s", d->f[1].err, d->f[2].err);
  doc_commit(d);
  v = mesh_mass(doc_state(d)->b[0].m).vol;
  OK(near_(v, 60000 - M_PI * 450 - 30 * (4 - M_PI), 1e-5), "volume %g", v);
  doc_undo(d, -1), doc_rebuild(d);
  OK(near_(mesh_mass(doc_state(d)->b[0].m).vol, 24000 - M_PI * 180 - 30 * (4 - M_PI), 1e-5), "undo");
  doc_undo(d, 1), doc_rebuild(d);
  OK(near_(mesh_mass(doc_state(d)->b[0].m).vol, v, 1e-9), "redo");
  OK(!doc_move(d, 1, 0) && !doc_move(d, 0, 2), "moved past what it needs");
  f = &d->f[1];
  f->off = 1, doc_touch(d, 1), doc_rebuild(d);
  OK(near_(mesh_mass(doc_state(d)->b[0].m).vol, 60000 - 30 * (4 - M_PI), 1e-5), "suppressed");
  f->off = 0, doc_touch(d, 1);
  f = doc_add(d, F_FILLET);                                  /* too large: says so and changes nothing */
  snprintf(f->ex[0], sizeof f->ex[0], "100");
  feat_ref(f, 0, ref_of_edge(&d->f[2].st.b[0], 0));
  OK(doc_rebuild(d) == 1 && doc_state(d)->n == 1, "a fillet of 100 on a box of 40");
  doc_del(d, d->nf - 1);
  doc_rebuild(d);
  for (i = 0; i < COUNT(ext); i++) {
    snprintf(path, sizeof path, "%s/t.%s", g_dir, ext[i]);
    k = doc_export(d, path, 0, err, sizeof err);
    OK(k == !!strcmp(ext[i], "dxf"), "%s: %s", ext[i], err);
  }
  a = doc_text(d);
  snprintf(path, sizeof path, "%s/t.bcad", g_dir);
  q = doc_open(path, err, sizeof err);
  OK(q != NULL, "%s", err);
  if (q) {
    b = doc_text(q);
    OK(!strcmp(a, b), "the file changes when it is opened and saved");
    free(b);
    doc_free(q);
  }
  for (i = 0; i < 10; i++) {                                 /* the mesh comes back the same size, and can be cut */
    snprintf(path, sizeof path, "%s/t.%s", g_dir, ext[i]);
    q = doc_open(path, err, sizeof err);
    OK(q && doc_state(q)->n == 1 && !doc_state(q)->b[0].m->open, "%s: %s", ext[i], err);
    if (!q) continue;
    OK(near_(mesh_mass(doc_state(q)->b[0].m).vol, v, 1e-3), "%s volume %g", ext[i], mesh_mass(doc_state(q)->b[0].m).vol);
    f = doc_add(q, F_BOX);
    f->opt[0] = OP_CUT;
    OK(!doc_rebuild(q) && !doc_state(q)->b[0].m->open, "%s: cut: %s", ext[i], q->f[1].err);
    doc_commit(q), doc_undo(q, -1), doc_rebuild(q);
    OK(near_(mesh_mass(doc_state(q)->b[0].m).vol, v, 1e-3), "undo with a mesh");
    doc_free(q);
  }
  snprintf(path, sizeof path, "%s/t.stl", g_dir);            /* a fine mesh goes into STEP as triangles, next to a body with round faces */
  if ((q = doc_open(path, err, sizeof err))) {
    Doc *z;
    f = doc_add(q, F_CYL), f->opt[0] = OP_NEW;
    doc_rebuild(q);
    OK(doc_state(q)->n == 2, "%d bodies", doc_state(q)->n);
    v = mesh_mass(doc_state(q)->b[0].m).vol;
    snprintf(path, sizeof path, "%s/coarse.step", g_dir);
    OK(doc_export(q, path, 0, err, sizeof err) && !*err, "coarse: %s", err);
    free(file_read(path, &len));
    step_fine = 20;
    snprintf(path, sizeof path, "%s/fine.step", g_dir);
    OK(doc_export(q, path, 0, err, sizeof err) && *err, "fine: no remark");
    step_fine = 50000;
    b = (char *)file_read(path, &i_len);
    OK(b && strstr(b, "=TESSELLATED_SOLID(") && strstr(b, "=CYLINDRICAL_SURFACE(") && strstr(b, "'AP242_") && i_len * 4 < len, "%zu bytes, was %zu", i_len, len);
    free(b);
    z = doc_open(path, err, sizeof err);
    OK(z && doc_state(z)->n == 2 && !*err, "fine: %s", err);
    if (z) {
      double w = 0;
      for (i = 0; i < doc_state(z)->n; i++) w += near_(mesh_mass(doc_state(z)->b[i].m).vol, v, 1e-6) && !doc_state(z)->b[i].m->open;
      OK(w == 1, "the fine body is not the same");
      doc_free(z);
    }
    doc_free(q);
  }
  {                                                          /* strips and fans, as other programs write them: a tetrahedron in metres */
    static const char t[] = "ISO-10303-21;\nDATA;\n#1=COORDINATES_LIST('',4,((0.,0.,0.),(1.,0.,0.),(0.,1.,0.),(0.,0.,1.)));\n"
      "#2=COMPLEX_TRIANGULATED_FACE('',#1,4,(),$,(4,3,2,1),((4,1,2,3)),((4,2,3,1)));\n#3=TESSELLATED_SOLID('tet',(#2),$);\n#4=TESSELLATED_SHAPE_REPRESENTATION('',(#3),#5);\n"
      "#5=(GEOMETRIC_REPRESENTATION_CONTEXT(3) GLOBAL_UNIT_ASSIGNED_CONTEXT((#6)) REPRESENTATION_CONTEXT('',''));\n#6=(LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT($,.METRE.));\nENDSEC;\nEND-ISO-10303-21;\n";
    snprintf(path, sizeof path, "%s/strip.step", g_dir);
    file_write(path, t, sizeof t - 1);
    q = doc_open(path, err, sizeof err);
    OK(q && doc_state(q)->n == 1 && doc_state(q)->b[0].m->nt == 4 && !doc_state(q)->b[0].m->open && near_(mesh_mass(doc_state(q)->b[0].m).vol, 1e9 / 6, 1e-9), "strips: %s", err);
    if (q) doc_free(q);
  }
  free(a);
  doc_free(d);
  d = doc_new();
  OK(!doc_parse(d, "bcad 1\nbox 1 \"b\"\n widht 3\nend\n", err, sizeof err) && strstr(err, "3"), "%s", err);
  doc_free(d);
  d = load("sketch 1 \"s\"\n plane xy\n p 0 0\n p 10 0\n p 10 10\n p 0 0\n line 0 1\n arc 0 1 2\n spline 0 1 2\n construction line 0 2\n circle 0 4\n text 0 5 \"a \\\"b\\\"\"\n constrain distance e0 - - \"10\" 5 -3\n constrain radius e4 - - \"4\" 1 1\nend\n");
  snprintf(path, sizeof path, "%s/s.dxf", g_dir);
  OK(doc_export(d, path, 0, err, sizeof err), "%s", err);
  q = doc_open(path, err, sizeof err);
  OK(q && q->f[0].sk->ne >= 4, "dxf: %s", err);
  doc_free(q);
  doc_free(d);
}
static double volume(const State *s) {
  double v = 0;
  int i;
  for (i = 0; i < s->n; i++) v += s->b[i].m->open ? 1e9 : mesh_mass(s->b[i].m).vol;
  return v;
}
static Doc *again(Doc *d, const char *file) {                /* written and read */
  char path[600], err[300] = "";
  Doc *q;
  snprintf(path, sizeof path, "%s/%s", g_dir, file);
  OK(doc_export(d, path, 0, err, sizeof err), "%s: %s", file, err);
  q = doc_open(path, err, sizeof err);
  OK(q != NULL, "%s: %s", file, err);
  return q ? q : doc_new();
}
static const char cyl_brep[] =                              /* a cylinder of radius 2, 3 high, as OpenCASCADE writes it */
  "CASCADE Topology V1, (c) Matra-Datavision\nLocations 0\nCurve2ds 6\n1 0 3 1 0\n2 0 0 1 0 0 1 2\n1 6.2831853071795862 0 0 1\n"
  "1 0 0 0 1\n1 0 0 1 0\n2 0 0 1 0 0 1 2\nCurves 3\n2 0 0 3 0 0 1 1 0 0 0 1 0 2\n1 2 0 0 0 0 1\n2 0 0 0 0 0 1 1 0 0 0 1 0 2\n"
  "Polygon3D 0\nPolygonOnTriangulations 0\nSurfaces 3\n2 0 0 0 0 0 1 1 0 0 0 1 0 2\n1 0 0 3 0 0 1 1 0 0 0 1 0\n1 0 0 0 0 0 1 1 0 0 0 1 0\n"
  "Triangulations 0\nTShapes 13\nVe\n1e-07\n2 0 3\n0 0\n0101101\n*\nEd\n 1e-07 1 1 0\n1  1 0 0 6.28318530717959\n2  1 1 0 0 6.28318530717959\n"
  "2  2 2 0 0 6.28318530717959\n0\n0101000\n+13 0 -13 0 *\nVe\n1e-07\n2 0 0\n0 0\n0101101\n*\nEd\n 1e-07 1 1 0\n1  2 0 0 3\n"
  "3  3 4CN 1 0 0 3\n0\n0101000\n-13 0 +11 0 *\nEd\n 1e-07 1 1 0\n1  3 0 0 6.28318530717959\n2  5 1 0 0 6.28318530717959\n2  6 3 0 0 6.28318530717959\n"
  "0\n0101000\n+11 0 -11 0 *\nWi\n0101100\n-12 0 +10 0 +9 0 -10 0 *\nFa\n0  1e-07 1 0\n0111000\n+8 0 *\nWi\n0101100\n+12 0 *\n"
  "Fa\n0  1e-07 2 0\n0111000\n+6 0 *\nWi\n0101100\n-9 0 *\nFa\n0  1e-07 3 0\n0111000\n-4 0 *\nSh\n0101100\n+7 0 +5 0 -3 0 *\n"
  "So\n1100000\n+2 0 *\n+1 0\n";
static void le_(Buf *b, size_t v, size_t n) {
  for (; n--; v >>= 8) buf_add(b, &(char){ (char)(v & 255) }, 1);
}
static void zip_plain(Buf *z, const char *const (*f)[2], int n) {      /* names and contents, not packed */
  Buf dir = {0};
  size_t end;
  int i;
  for (i = 0; i < n; i++) {
    size_t at = z->n, l = strlen(f[i][1]), nl = strlen(f[i][0]);
    le_(z, 0x04034b50, 4), le_(z, 20, 4), le_(z, 0, 4), le_(z, 0, 4), le_(z, 0, 2), le_(z, l, 4), le_(z, l, 4), le_(z, nl, 4);
    buf_add(z, f[i][0], nl), buf_add(z, f[i][1], l);
    le_(&dir, 0x02014b50, 4), le_(&dir, 20 | 20 << 16, 4), le_(&dir, 0, 4), le_(&dir, 0, 4), le_(&dir, 0, 4), le_(&dir, l, 4), le_(&dir, l, 4), le_(&dir, nl, 4), le_(&dir, 0, 4), le_(&dir, 0, 4), le_(&dir, 0, 2), le_(&dir, at, 4);
    buf_add(&dir, f[i][0], nl);
  }
  end = z->n;
  buf_add(z, dir.p, dir.n);
  le_(z, 0x06054b50, 4), le_(z, 0, 4), le_(z, (size_t)(n | n << 16), 4), le_(z, dir.n, 4), le_(z, end, 4), le_(z, 0, 2);
  free(dir.p);
}
static void t_freecad(void) {
#define PLACE(x, z, w) "<Property name=\"Placement\"><PropertyPlacement Px=\"" x "\" Py=\"0\" Pz=\"0\" Q0=\"0\" Q1=\"0\" Q2=\"" z "\" Q3=\"" w "\"/></Property>"
#define OBJ(n, label, more) "<Object name=\"" n "\"><Properties><Property name=\"Label\"><String value=\"" label "\"/></Property>" more "</Properties></Object>"
#define SHAPE "<Property name=\"Shape\"><Part file=\"c.brp\"/></Property>"
#define EYE(n, on, more) "<ViewProvider name=\"" n "\"><Property name=\"Visibility\"><Bool value=\"" on "\"/></Property>" more "</ViewProvider>"
  static const char *const f[][2] = {
    { "Document.xml", "<Document><Objects Count=\"6\"><Object type=\"PartDesign::Body\" name=\"Body\"/><Object type=\"PartDesign::Pad\" name=\"Pad\"/><Object type=\"Part::Feature\" name=\"Off\"/><Object type=\"App::Part\" name=\"Group\"/><Object type=\"Part::Feature\" name=\"In\"/><Object type=\"App::Link\" name=\"Link\"/></Objects><ObjectData Count=\"6\">"
      OBJ("Body", "軸 &lt;1&gt;", PLACE("0", "0", "1") SHAPE "<Property name=\"Group\"><LinkList count=\"1\"><Link value=\"Pad\"/></LinkList></Property>") OBJ("Pad", "Pad", SHAPE) OBJ("Off", "Off", SHAPE)
      OBJ("Group", "Group", PLACE("50", "0.70710678118654757", "0.70710678118654757") "<Property name=\"Group\"><LinkList count=\"1\"><Link value=\"In\"/></LinkList></Property>") OBJ("In", "In", SHAPE)
      OBJ("Link", "Link", PLACE("100", "0", "1") "<Property name=\"LinkedObject\"><XLink file=\"\" name=\"Body\"/></Property>") "</ObjectData></Document>" },
    { "GuiDocument.xml", "<Document>" EYE("Body", "true", "<Property name=\"ShapeColor\"><PropertyColor value=\"857870592\"/></Property>") EYE("Pad", "true", "") EYE("Off", "false", "") EYE("Group", "true", "") EYE("In", "true", "") EYE("Link", "true", "") "</Document>" },
    { "c.brp", cyl_brep },
  };
  const double v = M_PI * 12;
  char path[600], err[300] = "";
  Buf z = {0};
  Doc *d;
  const State *s;
  int i;
  snprintf(path, sizeof path, "%s/c.brep", g_dir);
  file_write(path, cyl_brep, sizeof cyl_brep - 1);
  d = doc_open(path, err, sizeof err);
  OK(d && doc_state(d)->n == 1 && near_(volume(doc_state(d)), v, 3e-3), "BRep: %s %g", err, d ? volume(doc_state(d)) : 0);
  if (d) doc_free(d);
  zip_plain(&z, f, COUNT(f));
  snprintf(path, sizeof path, "%s/c.FCStd", g_dir);
  file_write(path, z.p, z.n);
  free(z.p);
  d = doc_open(path, err, sizeof err);
  OK(d != NULL, "FCStd: %s", err);
  if (!d) return;
  s = doc_state(d);
  OK(s->n == 3 && near_(volume(s), 3 * v, 3e-3), "FCStd: %d bodies, %g", s->n, volume(s));
  OK(strstr(err, "hidden in FreeCAD, not read: 1") != NULL, "hidden ones: %s", err);
  OK(!strcmp(doc_look(d, s->b[0].id)->name, "軸 <1>") && doc_look(d, s->b[0].id)->color == 0x332211, "name %s, colour %06x", doc_look(d, s->b[0].id)->name, (unsigned)doc_look(d, s->b[0].id)->color);
  for (i = 0; i < s->n; i++) {
    V3 lo = s->b[i].m->lo, hi = s->b[i].m->hi;
    OK(near_((lo.x + hi.x) / 2 + 1, i * 50 + 1, 1e-3), "FCStd: body %d at %g", i, (lo.x + hi.x) / 2);
  }
  doc_free(d);
}
static void t_parts(void) {
#define ARM "bcad 1\nparam l = 40\nbox 1 \"arm\"\n width l\n depth 10\n height 4\nend\nhole 2 \"h\"\n diameter 6\n at face 1 10 0 4\nend\n"
  static const char arm[] = " | bcad 1\n | param l = 40\n | box 1 \"arm\"\n |  width l\n |  depth 10\n |  height 4\n | end\n | hole 2 \"h\"\n |  diameter 6\n |  at face 1 10 0 4\n | end\n";
  const double plate = 80 * 50 * 1.5, flange = M_PI / 4 * (9 - 2.25) * 50 + 17 * 1.5 * 50, hole = M_PI * 9 * 4;
  char t[3000], path[600], err[300], *a, *b;
  Doc *d, *q;
  const State *s;
  Clash *c;
  PartRow *r;
  Sheet h = {0};
  Dim m;
  Ref e;
  int i, k, code, view;
  /* sheet metal, bent and flat */
  d = load("box 1 \"p\"\n width 80\n depth 50\n height 1.5\nend\nflange 2 \"f\"\n length 20\n radius 1.5\n edges edge 1 40 0 1.5\nend\n");
  OK(near_(volume(doc_state(d)), plate + flange, 1e-3), "flange %g, not %g", volume(doc_state(d)), plate + flange);
  OK(near_(doc_state(d)->b[0].m->hi.x, 43, 1e-6), "the outside of the flange is at %g", doc_state(d)->b[0].m->hi.x);
  doc_free(d);
  d = load("box 1 \"p\"\n width 80\n depth 50\n height 1.5\nend\nflange 2 \"f\"\n length 20\n radius 1.5\n edges edge 1 40 0 1.5\nend\nunfold 3 \"u\"\n kfactor 0.44\n face face 1 0 0 1.5\nend\n");
  s = doc_state(d);
  OK(near_(s->b[0].m->hi.x - s->b[0].m->lo.x, 80 + 17 + M_PI / 2 * (1.5 + .44 * 1.5), 1e-4), "flat length %g", s->b[0].m->hi.x - s->b[0].m->lo.x);
  OK(near_(s->b[0].m->hi.z - s->b[0].m->lo.z, 1.5, 1e-6), "flat");
  doc_free(d);
  /* threads: closed, between core and full size, named, and simple in a drawing */
  for (i = 0; i < 2; i++) {
    d = load(i ? "box 1 \"b\"\n width 30\n depth 30\n height 12\nend\nhole 2 \"h\"\n diameter 8.5\n at face 1 0 0 12\nend\nthread 3 \"t\"\n face face 2 4.25 0 6\nend\n" : "cylinder 1 \"c\"\n diameter 10\n height 20\nend\nthread 3 \"t\"\n face face 1 5 0 10\nend\n");
    {
      double full = i ? 10800 - M_PI * 4.25 * 4.25 * 12 : M_PI * 25 * 20, v = volume(doc_state(d));
      OK(v < full * .995 && v > full * .7, "thread %d: %g of %g", i, v, full);
      OK(!strncmp(d->f[d->nf - 1].note, "M10", 3), "called %s", d->f[d->nf - 1].note);
      memset(&h, 0, sizeof h);
      OK(sheet_make(d, 0, &h) && h.own, "drawing of a thread");
      for (k = 0, code = 0; k < h.nt; k++) code |= strstr(h.t[k].s, "M10") != NULL;
      OK(code && h.nl < 1500, "%d lines, M10 %d", h.nl, code);
      sheet_free(&h);
    }
    doc_free(d);
  }
  /* parts: with other values, joined, moved, run into each other */
  snprintf(t, sizeof t, "part 1 \"A\"\n%send\npart 2 \"B\"\n params l=60\n x 100\n z 30\n ry 20\n%send\njoint 3 \"j\"\n motion turn\n from 0\n to 90\n facing face\n moving edge 2 10 0 4\n fixed edge 1 10 0 4\nend\n", arm, arm);
  d = load(t);
  s = doc_state(d);
  OK(s->n == 2 && near_(volume(s), 1600 + 2400 - 2 * hole, 1e-4), "%d bodies, %g", s->n, volume(s));
  OK(near_(s->b[1].m->lo.z, 4, 1e-5) && near_(s->b[1].m->hi.z, 8, 1e-5), "joined at %g to %g", s->b[1].m->lo.z, s->b[1].m->hi.z);
  OK(doc_clash(d, &c) == 0, "touching parts clash");
  free(c);
  k = doc_parts(d, &r);
  OK(k == 2, "%d kinds of parts", k);
  free(r);
  {
    V3 z = vsub(s->b[1].m->hi, s->b[1].m->lo), y;
    d->playing = 1, d->play = 1, doc_touch(d, 2), doc_rebuild(d);
    s = doc_state(d), y = vsub(s->b[1].m->hi, s->b[1].m->lo);
    OK(near_(z.x, y.y, 1e-5) && near_(z.y, y.x, 1e-5), "turned by 90: %g %g, %g %g", z.x, z.y, y.x, y.y);
    d->playing = 0, doc_touch(d, 2), doc_rebuild(d);
  }
  a = doc_text(d);
  q = doc_new();
  OK(doc_parse(q, a, err, sizeof err), "%s", err);
  doc_rebuild(q);
  b = doc_text(q);
  OK(!strcmp(a, b), "parts change when they are saved");
  OK(near_(volume(doc_state(q)), volume(doc_state(d)), 1e-9), "saved parts");
  free(a), free(b), doc_free(q);
  q = again(d, "pair.step");                                 /* STEP: two solids by their names, still round */
  s = doc_state(q);
  OK(s->n == 2 && near_(volume(s), volume(doc_state(d)), 1e-4), "STEP: %d bodies, %g", s->n, volume(s));
  OK(s->n == 2 && !strcmp(doc_look(q, s->b[0].id)->name, "A") && !strcmp(doc_look(q, s->b[1].id)->name, "B"), "names in STEP");
  for (i = k = 0; s->n && i < s->b[0].m->ns; i++) k += s->b[0].m->s[i].kind == SF_CYL && near_(s->b[0].m->s[i].r, 3, 1e-9);
  OK(k, "the hole is no cylinder any more");
  doc_free(q);
  snprintf(d->f[2].ex[0], sizeof d->f[2].ex[0], "-1"), doc_touch(d, 2), doc_rebuild(d);
  k = doc_clash(d, &c);
  OK(k == 1 && c[0].vol > 50, "%d clashes", k);
  free(c);
  doc_free(d);
  /* by the rim of a threaded hole, which is no circle any more */
  d = load("part 1 \"N\"\n | bcad 1\n | box 1 \"b\"\n |  width 14\n |  depth 14\n |  height 6.5\n | end\n | hole 2 \"h\"\n |  diameter 6.8\n |  at face 1 2 0 6.5\n | end\n | thread 3 \"t\"\n |  face face 1 5.4 0 3\n | end\nend\nbox 2 \"g\"\n op new\n x 100\nend\njoint 3 \"j\"\n moving edge 1 2 0 0\n fixed z\n facing same\nend\n");
  s = doc_state(d);
  OK(near_((s->b[0].m->lo.x + s->b[0].m->hi.x) / 2, -2, 1e-6) || near_((s->b[0].m->lo.x + s->b[0].m->hi.x) / 2, 2, 1e-6), "the nut is at %g", (s->b[0].m->lo.x + s->b[0].m->hi.x) / 2);
  doc_free(d);
  /* STEP of what other faces there are */
  d = load("box 1 \"b\"\n width 40\n depth 30\n height 20\nend\nfillet 2 \"f\"\n radius 4\n edges face 1 0 0 20\nend\ncone 3 \"c\"\n op new\n x 60\nend\ntorus 4 \"t\"\n op new\n y 60\nend\nsphere 5 \"s\"\n op new\n y -60\nend\n");
  q = again(d, "faces.step");
  OK(doc_state(q)->n == 4 && near_(volume(doc_state(q)), volume(doc_state(d)), 1e-3), "STEP %g, not %g", volume(doc_state(q)), volume(doc_state(d)));
  doc_free(q), doc_free(d);
  /* a drawing: automatic, then one's own dimensions, saved, and after a change */
  d = load("param w = 40\nbox 1 \"b\"\n width w\n depth 30\n height 20\nend\nhole 2 \"h\"\n diameter 6\n at face 1 5 0 20\nend\n");
  memset(&h, 0, sizeof h);
  OK(sheet_make(d, 0, &h) && h.ndim >= 5, "%d dimensions", h.ndim);
  for (i = k = 0; i < h.nt; i++) k += !strcmp(h.t[i].s, "40") || !strcmp(h.t[i].s, "30") || !strcmp(h.t[i].s, "20");
  OK(k >= 3, "the size is not on the drawing");
  k = sheet_pick(d, &h, h.v[0].cx, h.v[0].cy - 10 * h.v[0].k, .5, &view, &e, &code);
  OK(k && view == 0 && code == AT_LINE, "picked %d %d %d", k, view, code);
  OK(sheet_dim(d, &h, 0, &e, code, NULL, 0, h.v[0].cx, h.v[0].cy - 60, &m) && m.kind == DM_H, "a dimension from one edge");
  strcpy(m.text, "<> h7");
  h.ndim = 1, h.dim[0] = m;
  draw_keep(d, &h);
  sheet_free(&h);
  a = doc_text(d);
  q = doc_new();
  OK(doc_parse(q, a, err, sizeof err), "%s", err);
  b = doc_text(q);
  OK(!strcmp(a, b), "the drawing changes when it is saved");
  free(a), free(b);
  doc_set_param(q, "w", "70"), doc_touch(q, 0), doc_rebuild(q);
  OK(sheet_make(q, 0, &h) && h.ndim == 1 && !h.dim[0].bad, "own dimension");
  for (i = k = 0; i < h.nt; i++) k += !strcmp(h.t[i].s, "70 h7");
  OK(k == 1, "it does not follow the model");
  sheet_free(&h);
  export_drawing = 1;
  for (i = 0; i < 4; i++) {
    static const char *const x[] = { "pdf", "svg", "dxf", "png" };
    snprintf(path, sizeof path, "%s/drawing.%s", g_dir, x[i]);
    OK(doc_export(q, path, 0, err, sizeof err), "%s: %s", x[i], err);
  }
  export_drawing = 0;
  doc_free(q), doc_free(d);
}
static unsigned rnd(void) {
  static unsigned s = 12345;
  return s = s * 1103515245 + 12345, s >> 8;
}
static void t_random(int seed) {                             /* boxes, cylinders and balls anywhere: nothing may open, and volumes add up */
  int k, i, bad = 0;
  while (seed--) rnd();
  for (k = 0; k < 150; k++) {
    Doc *d = doc_new();
    const State *s;
    Mesh *a, *b, *u, *x, *c;
    double va, vb;
    for (i = 0; i < 2; i++) {
      static const int kind[] = { F_BOX, F_CYL, F_SPHERE, F_CONE, F_TORUS };
      Feat *f = doc_add(d, kind[rnd() % 5]);
      int j, grid = rnd() % 2;
      for (j = 0; j < NEX; j++) if (feat_info[f->kind].ex[j].key) {
          int pos = strlen(feat_info[f->kind].ex[j].key) == 1;
          double w = pos ? (double)(rnd() % 2000) / 100 - 10 : 5 + (double)(rnd() % 2500) / 100;
          if (grid) w = pos ? (int)(w / 5) * 5 : (int)(w / 5) * 5;
          if (f->kind == F_TORUS && j < 2) w = j ? 6 : 24;
          snprintf(f->ex[j], sizeof f->ex[j], "%g", w);
        }
      if (rnd() % 3 == 0) {
        Ref r = {0};
        r.kind = R_XZ;
        feat_ref(f, 0, r);
      }
    }
    if (doc_rebuild(d) || (s = doc_state(d))->n != 2) {
      doc_free(d);
      continue;
    }
    a = s->b[0].m, b = s->b[1].m;
    u = mesh_bool(a, b, OP_JOIN), x = mesh_bool(a, b, OP_AND), c = mesh_bool(a, b, OP_CUT);
#define VOL(m) ((m)->nt ? vol_raw(m) : 0)
    {
      double t[5];
      Mesh *m[5];
      int q, j;
      m[0] = a, m[1] = b, m[2] = u, m[3] = x, m[4] = c;
      for (q = 0; q < 5; q++) for (t[q] = 0, j = 0; j < m[q]->nt; j++) t[q] += vdot(m[q]->v[m[q]->t[j].v[0]], vcross(m[q]->v[m[q]->t[j].v[1]], m[q]->v[m[q]->t[j].v[2]])) / 6;
      va = t[0], vb = t[1];
      if (u->open || x->open || c->open || !near_(t[2] + t[3], va + vb, 1e-6) || !near_(t[4] + t[3], va, 1e-6)) {
        char *e = doc_text(d);
        bad++;
        printf("case %d: open %d %d %d, off by %g and %g\n", k, u->open, x->open, c->open, t[2] + t[3] - va - vb, t[4] + t[3] - va);
        if (getenv("V")) puts(e);
        free(e);
      }
    }
    mesh_free(u), mesh_free(x), mesh_free(c);
    doc_free(d);
  }
  OK(!bad, "%d of 150 random booleans", bad);
}
int main(int argc, char **argv) {
  const char *w = argc > 1 ? argv[1] : "all";
  int all = !strcmp(w, "all");
  if (argc > 2) g_dir = argv[2];
  if (all || !strcmp(w, "solids")) t_solids();
  if (all || !strcmp(w, "features")) t_features();
  if (all || !strcmp(w, "sketch")) t_sketch();
  if (all || !strcmp(w, "doc")) t_doc();
  if (all || !strcmp(w, "parts")) t_parts(), t_freecad();
  if (all || !strcmp(w, "random")) t_random(argc > 3 ? atoi(argv[3]) : 0);
  printf("%s: %d checks, %d failed\n", w, g_n, g_bad);
  return g_bad != 0;
}
