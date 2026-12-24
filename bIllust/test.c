/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - the engine without a window: unit GROUP PART OUTDIR.  Built with ASan and UBSan.
 */
#include "il.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int bad, checks;
static const char *dir = ".";
#define OK(c) do { checks++; if (!(c)) { bad++; printf("  %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define NEAR(a, b, e) do { double x_ = (a), y_ = (b); checks++; if (!(fabs(x_ - y_) <= (e))) { bad++; printf("  %s:%d: %s = %g, not %g\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)
static unsigned rs = 1;
static unsigned rnd(void) {
  rs ^= rs << 13;
  rs ^= rs >> 17;
  rs ^= rs << 5;
  return rs;
}
static double rf(double a, double b) {
  return a + (b - a) * (rnd() % 100000) / 1e5;
}
static int rect(Doc *d, double x, double y, double w, double h, uint32_t c) {
  Obj *o = obj_new(d, O_PATH);
  path_rect(&o->path, x, y, w, h, 0);
  paint_solid(&o->fill, c);
  return doc_add(d, o);
}
static int oval(Doc *d, double x, double y, double r, uint32_t c) {
  Obj *o = obj_new(d, O_PATH);
  path_ellipse(&o->path, x, y, r, r);
  paint_solid(&o->fill, c);
  return doc_add(d, o);
}
static int text(Doc *d, const char *s, double x, double y, double size) {
  Obj *o = obj_new(d, O_TEXT);
  o->t.s = xstrdup(s);
  strcpy(o->t.font, "sans-serif");
  o->t.size = size;
  o->t.m = mat_move(x, y);
  paint_solid(&o->fill, 0x222222);
  return doc_add(d, o);
}
static double area(Obj *o) {
  return fabs(path_area(&o->path));
}
static uint32_t at(const uint8_t *p, int w, int x, int y) {
  p += (y * w + x) * 4;
  return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}
static int leaves(const Doc *d) {
  int i, n = 0;
  for (i = 0; i < d->s.n; i++) n += d->s.v[i].o->kind > O_GROUP;
  return n;
}
static int sound(const Doc *d) {                             /* the tree is a tree */
  int i;
  if (!d->s.n || d->s.v[0].d || d->s.v[0].o->kind != O_LAYER) return 0;
  for (i = 1; i < d->s.n; i++) {
    const Node *v = &d->s.v[i], *u = v - 1;
    if (v->o->ref < 1 || (v->d == 0) != (v->o->kind == O_LAYER) || v->d > u->d + 1 || (v->d == u->d + 1 && u->o->kind > O_GROUP)) return 0;
  }
  return 1;
}
static void all(Doc *d) {
  sel_all(d);
}

static void t_geom(void) {
  Path a = {0}, b = {0}, c;
  int k, op;
  path_rect(&a, 0, 0, 100, 100, 0);
  path_ellipse(&b, 100, 50, 30, 30);
  c = path_bool(&a, 0, &b, 0, BO_UNITE);
  NEAR(fabs(path_area(&c)), 10000 + PI * 450, 3);
  OK(c.n == 1);
  path_free(&c);
  c = path_bool(&a, 0, &b, 0, BO_MINUS);
  NEAR(fabs(path_area(&c)), 10000 - PI * 450, 3);
  path_free(&c);
  c = path_bool(&a, 0, &b, 0, BO_AND);
  NEAR(fabs(path_area(&c)), PI * 450, 3);
  path_free(&c);
  path_free(&a);
  path_free(&b);
  for (k = 0; k < 400; k++) {
    int i, j;
    a = (Path) {
      0
    };
    b = (Path) {
      0
    };
    for (j = 0; j < 2; j++) {
      Path *p = j ? &b : &a;
      double x = rf(20, 80), y = rf(20, 80);
      switch (rnd() % 4) {
      case 0:
        path_rect(p, x, y, rf(5, 60), rf(5, 60), rf(0, 8));
        break;
      case 1:
        path_ellipse(p, x, y, rf(5, 40), rf(5, 40));
        break;
      case 2:
        path_star(p, x, y, rf(10, 40), rf(5, 20), 3 + (int)(rnd() % 5), 0);
        break;
      default: {
        Sub *s = path_sub(p, 1);
        for (i = 0; i < 5; i++) sub_add(s, pt(rf(0, 100), rf(0, 100)), pt(rf(0, 100), rf(0, 100)), pt(rf(0, 100), rf(0, 100)), 0);
      }
      }
    }
    op = (int)(rnd() % 4);
    c = path_bool(&a, 0, &b, 0, op);
    for (i = 0; i < 60; i++) {
      Pt q = pt(rf(0, 100), rf(0, 100));
      int s, g, A, B, w;
      double t;
      if (path_near(&a, q, &s, &g, &t) < .05 || path_near(&b, q, &s, &g, &t) < .05) continue;
      A = path_inside(&a, q, 0);
      B = path_inside(&b, q, 0);
      w = op == BO_UNITE ? A || B : op == BO_MINUS ? A && !B : op == BO_AND ? A && B : A != B;
      OK((path_inside(&c, q, 1) != 0) == w);
    }
    path_free(&a);
    path_free(&b);
    path_free(&c);
  }
}
static void t_edit(void) {
  Doc *d = doc_new(400, 300);
  int i, n;
  Obj *o;
  Clip c;
  Path *f;
  Obj **st;
  doc_commit(d, "new");
  i = rect(d, 10, 10, 100, 50, 0xFF0000);
  doc_commit(d, "rect");
  OK(sound(d) && sel_count(d) == 1 && doc_changed(d));
  sel_xform(d, mat_move(20, 0), 1);
  NEAR(sel_bounds(d, 0).x0, 30, 1e-9);
  doc_commit(d, "move");
  OK(doc_undo(d));
  NEAR(node_bounds(d, i, 0).x0, 10, 1e-9);
  OK(doc_redo(d));
  NEAR(node_bounds(d, i, 0).x0, 30, 1e-9);
  rect(d, 80, 20, 100, 50, 0x00FF00);
  oval(d, 200, 100, 30, 0x0000FF);
  all(d);
  OK(sel_count(d) == 3);
  sel_align(d, AN_TOP, 0);
  for (n = 0, i = sel_first(d); i >= 0; i = sel_next(d, i)) {
    NEAR(node_bounds(d, i, 0).y0, 10, 1e-6);
    n++;
  }
  OK(n == 3);
  sel_align(d, AN_HSPACE, 0);
  doc_commit(d, "align");
  i = sel_group(d, 0);
  OK(i >= 0 && sound(d) && sel_count(d) == 1);
  doc_commit(d, "group");
  c = sel_copy(d);
  clip_paste(d, &c, 10, 10, 0);
  clip_free(&c);
  OK(sound(d) && leaves(d) == 6);
  OK(sel_ungroup(d) && sound(d) && sel_count(d) == 3);
  sel_order(d, OR_BACK);
  OK(sound(d));
  sel_order(d, OR_FRONT);
  OK(sound(d));
  sel_delete(d);
  OK(leaves(d) == 3 && sound(d));
  while (doc_undo(d)) OK(sound(d));
  OK(leaves(d) == 0);
  while (doc_redo(d)) OK(sound(d));
  doc_free(d);
  /* pathfinder: area is what counts */
  for (n = 0; n <= PF_MINUSBACK; n++) {
    double s = 0;
    d = doc_new(200, 200);
    rect(d, 0, 0, 60, 60, 1);
    rect(d, 30, 30, 60, 60, 2);
    all(d);
    OK(sel_pathfinder(d, n));
    OK(sound(d));
    for (i = 0; i < d->s.n; i++) if (d->s.v[i].o->kind == O_PATH) s += area(d->s.v[i].o);
    NEAR(s, n == PF_UNITE || n == PF_DIVIDE || n == PF_TRIM ? 6300 : n == PF_AND ? 900 : n == PF_XOR ? 5400 : 2700, .1);
    doc_free(d);
  }
  d = doc_new(200, 200);
  oval(d, 50, 50, 30, 1);
  oval(d, 80, 50, 30, 2);
  oval(d, 65, 75, 30, 3);
  all(d);
  n = sel_faces(d, &f, &st);
  OK(n == 7);
  {
    double s = 0;
    for (i = 0; i < n; i++) {
      s += fabs(path_area(&f[i]));
      path_free(&f[i]);
    }
    OK(s > 4000 && s < 8500);
  }
  free(f);
  free(st);
  OK(sel_group(d, 1) >= 0);
  OK(node_clip(d, sel_first(d)) >= 0);
  OK(sel_ungroup(d));
  doc_free(d);
  d = doc_new(200, 200);
  i = rect(d, 20, 20, 60, 60, 1);
  o = obj_mut(d, i);
  paint_solid(&o->st.p, 2);
  o->st.w = 10;
  NEAR(node_bounds(d, i, 1).x0, 15, .25);
  OK(sel_offset(d, 5, JOIN_MITER));
  OK(sound(d));
  sel_none(d);
  sel_node(d, node_find(d, o->id), 1);
  OK(sel_outline_stroke(d));
  OK(sound(d));
  doc_free(d);
  d = doc_new(200, 200);
  rect(d, 20, 20, 20, 20, 0);
  oval(d, 150, 150, 20, 0xFFFFFF);
  all(d);
  OK(sel_blend(d, 5));
  OK(sound(d) && leaves(d) == 7);
  doc_free(d);
  for (n = 0; n < 3; n++) {
    d = doc_new(200, 200);
    rect(d, 20, 20, 20, 20, 0);
    OK(sel_repeat(d, n, 4, 3, 30, 30));
    OK(sound(d) && leaves(d) == (n == 0 ? 12 : n == 1 ? 4 : 2));
    doc_free(d);
  }
  d = doc_new(200, 200);
  rect(d, 20, 20, 20, 20, 0);
  rect(d, 25, 25, 5, 5, 0);
  all(d);
  OK(sel_compound(d) && leaves(d) == 1);
  OK(sel_uncompound(d) && leaves(d) == 2);
  {
    Path e = {0};
    path_rect(&e, 0, 22, 100, 2, 0);
    all(d);
    OK(sel_erase(d, &e));
    OK(sound(d));
    path_free(&e);
  }
  doc_free(d);
  d = doc_new(200, 200);
  i = rect(d, 0, 0, 50, 50, 1);
  OK(doc_hit(d, pt(25, 25), 2, 0) == i);
  OK(doc_hit(d, pt(90, 25), 2, 0) < 0);
  OK(path_cut(d, i, 0, 0, .5));
  d->s.v[i].lock = 1;
  OK(doc_hit(d, pt(25, 25), 2, 0) < 0);
  doc_free(d);
}
static void t_text(void) {
  Doc *d = doc_new(600, 400);
  int i = text(d, "Hello, 世界", 20, 100, 48), k;
  Obj *o = d->s.v[i].o;
  TLay l = text_layout(&o->t, NULL);
  Pt a, b;
  Rc r;
  Path p;
  OK(l.n == 10 && l.lines == 1);
  for (k = 1; k < l.n; k++) OK(l.g[k].x > l.g[k - 1].x);
  NEAR(l.g[l.n - 1].x, text_run(&o->t, o->t.s), .6);
  free(l.g);
  r = node_bounds(d, i, 0);
  OK(rc_ok(r) && r.x0 > 15 && r.y0 < 80 && r.x1 > 200);
  p = text_outline(&o->t, NULL);
  OK(p.n >= 8);
  path_free(&p);
  text_caret(&o->t, NULL, 0, &a, &b);
  NEAR(a.x, 20, .5);
  OK(b.y > a.y);
  OK(text_hit(&o->t, NULL, pt(0, 90)) == 0);
  OK(text_hit(&o->t, NULL, pt(500, 90)) == (int)strlen(o->t.s));
  for (k = 0; k < 5; k++) {
    text_caret(&o->t, NULL, k, &a, &b);
    OK(text_hit(&o->t, NULL, pt(a.x + 1, 90)) == k);
  }
  o = obj_mut(d, i);
  free(o->t.s);
  o->t.s = xstrdup("吾輩は猫である。名前はまだ無い。どこで生れたかとんと見当がつかぬ。The quick brown fox jumps over the lazy dog.");
  o->t.mode = TX_AREA;
  o->t.w = 200;
  o->t.h = 200;
  o->t.size = 16;
  l = text_layout(&o->t, NULL);
  OK(l.lines > 3);
  for (k = 0; k < l.n - 1; k++) {
    OK(l.g[k].x + (l.g[k].cp == ' ' || l.g[k].cp == 0x3002 ? 0 : l.g[k].adv) < 201);
    if (k && l.g[k].line != l.g[k - 1].line) OK(l.g[k].cp != 0x3002);
  }
  free(l.g);
  o->t.vert = 1;
  l = text_layout(&o->t, NULL);
  OK(l.lines > 1);
  OK(l.g[1].y > l.g[0].y);
  free(l.g);
  o->t.vert = 0;
  o->t.mode = TX_PATH;
  path_ellipse(&o->path, 300, 200, 100, 100);
  o->has_bb = o->has_out = 0;
  r = node_bounds(d, i, 0);
  OK(rc_ok(r) && r.x1 - r.x0 > 100);
  all(d);
  OK(sel_outline_text(d));
  OK(sound(d) && leaves(d) >= 1);
  doc_free(d);
}
static void t_paint(void) {
  Doc *d = doc_new(100, 100);
  int w, h, i, k;
  Obj *o;
  uint8_t *p;
  Surf s;
  i = rect(d, 10, 10, 50, 50, 0xFF0000);
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK(w == 100 && h == 100);
  OK(at(p, w, 5, 5) == 0xFFFFFF);
  OK(at(p, w, 30, 30) == 0xFF0000);
  free(p);
  p = render_board(d, d->s.b[0].r, 2, 1, &w, &h);
  OK(w == 200 && p[3] == 0 && p[(60 * 200 + 60) * 4 + 3] == 255);
  free(p);
  o = obj_mut(d, i);
  o->op = .5;
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK(abs((int)(at(p, w, 30, 30) & 255) - 127) <= 2);
  free(p);
  o->op = 1;
  paint_grad(&o->fill, PT_LINEAR, (Rc) {
    10, 10, 60, 60
  });
  o->fill.s[0].c = 0;
  o->fill.s[1].c = 0xFFFFFF;
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK((at(p, w, 12, 30) & 255) < 30 && (at(p, w, 57, 30) & 255) > 220 && abs((int)(at(p, w, 35, 30) & 255) - 128) < 12);
  free(p);
  paint_solid(&o->fill, 0xFF0000);
  i = rect(d, 30, 30, 50, 50, 0x00FF00);
  obj_mut(d, i)->mode = BM_MULTIPLY;
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK(at(p, w, 45, 45) == 0 && at(p, w, 70, 70) == 0x00FF00);
  free(p);
  for (k = 0; k < BM_COUNT; k++) {
    obj_mut(d, i)->mode = k;
    p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
    free(p);
  }
  obj_mut(d, i)->mode = 0;
  all(d);
  sel_group(d, 1);
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK(at(p, w, 20, 20) == 0xFFFFFF && at(p, w, 45, 45) == 0xFF0000 && at(p, w, 70, 70) == 0xFFFFFF);
  free(p);
  doc_free(d);
  d = doc_new(100, 100);
  i = rect(d, 30, 30, 40, 40, 0xFF0000);
  o = obj_mut(d, i);
  o->fx[FX_SHADOW] = (Fx) {
    1, 0, 1, 10, 10, 4
  };
  o->has_bb = 0;
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  OK(at(p, w, 50, 50) == 0xFF0000 && (at(p, w, 75, 75) & 255) < 60 && at(p, w, 20, 20) == 0xFFFFFF);
  free(p);
  o->fx[FX_BLUR] = (Fx) {
    1, 0, 1, 0, 0, 10
  };
  o->fx[FX_GLOW] = (Fx) {
    1, 0xFF, 1, 0, 0, 10
  };
  o->has_bb = 0;
  p = render_board(d, d->s.b[0].r, 1, 0, &w, &h);
  free(p);
  s = surf_new(-20, -20, 64, 64);
  render(d, &s, mat_rot(30, pt(0, 0)), 0);
  render(d, &s, mat_scale(30, 30, pt(50, 50)), 1);
  surf_free(&s);
  doc_free(d);
}
static Doc *sample(void) {
  Doc *d = doc_new(300, 200);
  int i;
  Obj *o;
  Path p = {0};
  uint8_t *px = xalloc(16 * 16 * 4);
  int k;
  for (k = 0; k < 256; k++) {
    px[k * 4] = (uint8_t)k;
    px[k * 4 + 1] = 80;
    px[k * 4 + 3] = (uint8_t)(k & 8 ? 255 : 128);
  }
  i = rect(d, 10, 10, 80, 50, 0xE8442E);
  o = obj_mut(d, i);
  o->live = LV_RECT;
  o->lp[0] = 80;
  o->lp[1] = 50;
  o->lp[2] = 12;
  o->lm = mat_move(10, 10);
  obj_live(o);
  paint_solid(&o->st.p, 0x123456);
  o->st.w = 4;
  o->st.align = AL_INSIDE;
  strcpy(o->name, "角丸 <\"&>");
  i = oval(d, 150, 50, 35, 0);
  o = obj_mut(d, i);
  paint_grad(&o->fill, PT_RADIAL, (Rc) {
    115, 15, 185, 85
  });
  o->fill.s[0].a = .5f;
  o->mode = BM_MULTIPLY;
  o->op = .8;
  i = rect(d, 200, 20, 60, 40, 0x22AA66);
  o = obj_mut(d, i);
  o->fx[FX_SHADOW] = (Fx) {
    1, 0x000000, .5f, 4, 5, 6
  };
  paint_grad(&o->fill, PT_LINEAR, (Rc) {
    200, 20, 260, 60
  });
  o = obj_new(d, O_PATH);
  {
    Sub *s = path_sub(&o->path, 0);
    sub_add(s, pt(20, 120), pt(20, 120), pt(60, 80), 0);
    sub_add(s, pt(100, 120), pt(60, 160), pt(100, 120), 0);
  }
  paint_solid(&o->st.p, 0x0000AA);
  o->st.w = 3;
  o->st.ndash = 2;
  o->st.dash[0] = 8;
  o->st.dash[1] = 4;
  o->st.a1 = ARR_TRIANGLE;
  o->st.cap = CAP_ROUND;
  doc_add(d, o);
  text(d, "ベクター & <Text>\n二行目", 120, 130, 20);
  i = text(d, "回転", 40, 180, 24);
  obj_mut(d, i)->t.m = mat_mul(mat_move(40, 180), mat_rot(-20, pt(0, 0)));
  o = obj_mut(d, i);
  paint_solid(&o->st.p, 0xFF0000);
  o->st.w = 1;
  o->fx[FX_GLOW] = (Fx) {
    1, 0xFFAA00, .8f, 0, 0, 5
  };
  i = text(d, "along the path", 0, 0, 14);
  o = obj_mut(d, i);
  o->t.mode = TX_PATH;
  path_ellipse(&o->path, 250, 150, 30, 30);
  doc_add(d, obj_image(d, image_from(px, 16, 16), pt(150, 100), 30, 30));
  rect(d, 100, 90, 30, 30, 0x555500);
  oval(d, 115, 105, 12, 0);
  i = sel_first(d);
  sel_node(d, i - 1, 1);
  sel_group(d, 1);
  layer_add(d, "上のレイヤー");
  path_star(&p, 270, 90, 20, 10, 5, 0);
  o = obj_new(d, O_PATH);
  o->path = p;
  paint_solid(&o->fill, 0xFFCC00);
  doc_add(d, o);
  d->s.b = xrealloc(d->s.b, sizeof(Board) * 2);
  d->s.b[1] = (Board) { { 320, 0, 420, 100 }, "二枚目"
  };
  d->s.nb = 2;
  doc_commit(d, "sample");
  return d;
}
static double differ(Doc *a, Doc *b) {
  int w, h, w2, h2, i;
  double s = 0;
  uint8_t *p = render_board(a, a->s.b[0].r, 2, 0, &w, &h), *q = render_board(b, b->s.b[0].r, 2, 0, &w2, &h2);
  if (w != w2 || h != h2) s = 1e9;
  else for (i = 0; i < w * h * 4; i++) s += abs(p[i] - q[i]);
  free(p);
  free(q);
  return s / (w * h * 4.);
}
static void t_svg(void) {
  Doc *d = sample(), *e;
  size_t n, m;
  char err[200] = "", *s = svg_write(d, SVG_NATIVE, -1, &n), *t;
  int i;
  Obj *o;
  uint32_t c;
  float a;
  Path p = {0};
  Buf b = {0};
  e = svg_read(s, n, err, sizeof err);
  OK(e != NULL);
  if (!e) {
    puts(err);
    return;
  }
  OK(sound(e) && e->s.n == d->s.n && e->s.nb == 2 && !strcmp(e->s.b[1].name, "二枚目") && !*e->lost);
  if (*e->lost) puts(e->lost);
  for (i = 0; i < MIN(e->s.n, d->s.n); i++) {
    Rc x = node_bounds(d, i, 1), y = node_bounds(e, i, 1);
    OK(d->s.v[i].d == e->s.v[i].d && d->s.v[i].o->kind == e->s.v[i].o->kind);
    NEAR(x.x0, y.x0, .02);
    NEAR(x.y1, y.y1, .02);
    NEAR(x.x1, y.x1, .02);
    OK(d->s.v[i].o->live == e->s.v[i].o->live);
  }
  NEAR(differ(d, e), 0, .15);
  t = svg_write(e, SVG_NATIVE, -1, &m);
  {
    Doc *g = svg_read(t, m, err, sizeof err);
    char *u = svg_write(g, SVG_NATIVE, -1, &n);
    OK(n == m && !memcmp(t, u, n));
    free(u);
    doc_free(g);
  }
  free(t);
  free(s);
  doc_free(e);
  s = svg_write(d, SVG_PLAIN, 0, &n);
  OK(!strstr(s, "<text") && !strstr(s, "data-b-live"));
  e = svg_read(s, n, err, sizeof err);
  OK(e && sound(e));
  {
    double x = differ(d, e);
    if (x > 3) printf("  plain differs by %g\n", x);
    OK(x < 3);
  }
  free(s);
  doc_free(e);
  doc_free(d);
  s = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100' width='400' height='200'><style>.a{fill:#f00}.b,#q{stroke:blue;stroke-width:2}</style><defs><linearGradient id='g'><stop offset='0' stop-color='red'/><stop offset='100%' stop-color='rgb(0,0,255)' stop-opacity='.5'/></linearGradient><linearGradient id='h' href='#g' x1='0' y1='0' x2='0' y2='1'/><clipPath id='c'><circle cx='50' cy='50' r='20'/></clipPath><symbol id='s' viewBox='0 0 10 10'><rect width='10' height='10'/></symbol><path id='w' d='M0 50h100'/></defs>"
      "<rect class='a b' x='10' y='10' width='30' height='20' rx='4'/><g transform='translate(50 0) scale(2)' fill='url(#h)' opacity='.5'><path d='M0,0a5,5 0 0110 0v10z'/><circle r='5'/></g><rect width='100' height='100' clip-path='url(#c)'/><use href='#s' x='100' y='10' width='20' height='20'/><text x='10' y='90' font-size='12' font-family='Helvetica'>Hello <tspan font-weight='bold' fill='hsl(120,100%,25%)'>bold</tspan></text><text><textPath href='#w'>path</textPath></text><polygon points='1,1 5,1 5,5'/><ellipse cx='150' cy='50' rx='10' ry='5' style='fill:none;stroke:#0008;stroke-dasharray:3'/></svg>";
  e = svg_read(s, strlen(s), err, sizeof err);
  OK(e != NULL && sound(e));
  NEAR(e->s.b[0].r.x1, 400, .01);
  OK(leaves(e) == 11);
  if (leaves(e) != 11) for (i = 0; i < e->s.n; i++) printf("  %*s%d %s\n", e->s.v[i].d * 2, "", e->s.v[i].o->kind, e->s.v[i].o->name);
  for (i = 0; e->s.v[i].o->kind != O_PATH; i++) {} o = e->s.v[i].o;
  OK(o->fill.c == 0xFF0000 && o->st.p.c == 0xFF);
  NEAR(o->st.w, 4, 1e-6);
  NEAR(node_bounds(e, i, 0).x1, 80, 1e-6);
  for (i++; e->s.v[i].o->kind != O_PATH; i++) {} o = e->s.v[i].o;
  OK(o->fill.kind == PT_LINEAR && o->fill.n == 2);
  NEAR(o->fill.s[1].a, .5, .01);
  {
    Rc r = node_bounds(e, i, 0);
    NEAR(mat_pt(o->fill.m, pt(1, 0)).y, r.y1, .01);
    NEAR(r.x1, 140, .01);
  }
  doc_free(e);
  OK(parse_color("#abc", &c, &a) && c == 0xAABBCC);
  OK(parse_color("RebeccaPurple", &c, &a) && c == 0x663399);
  OK(parse_color("rgba(255, 0 ,0,.25)", &c, &a) && c == 0xFF0000 && a == .25f);
  OK(parse_color("red", &c, &a) && c == 0xFF0000);
  OK(!parse_color("notacolor", &c, &a));
  OK(parse_color("tan", &c, &a) && c == 0xD2B48C);
  path_parse(&p, "M10-20.5.5l1e1,0-5 5zm5 5q10 0 10 10t10 10s5 5 9 9");
  path_write(&b, &p);
  OK(p.n >= 1);
  free(b.p);
  path_free(&p);
  {
    unsigned char q[7] = { 0, 1, 2, 250, 251, 252, 253 };
    for (i = 0; i <= 7; i++) {
      unsigned char *z;
      size_t k;
      Buf x = {0};
      buf_str(&x, "");
      b64_put(&x, q, (size_t)i);
      z = b64_get(x.p, &k);
      OK(k == (size_t)i && !memcmp(z, q, k));
      free(z);
      free(x.p);
    }
  }
}
static void t_files(void) {
  Doc *d = sample(), *e;
  char p[600], err[200] = "";
  static const char *const x[] = { "svg", "pdf", "png", "jpg" };
  int i;
  Obj *o;
  uint8_t *px;
  int w, h;
  for (i = 0; i < 4; i++) {
    size_t n;
    unsigned char *b;
    snprintf(p, sizeof p, "%s/out.%s", dir, x[i]);
    OK(doc_export(d, p, i == 1 ? -1 : 0, 2, 0, err, sizeof err));
    b = file_read(p, &n);
    OK(b && n > 500);
    free(b);
    if (i != 1) {
      e = doc_open(p, err, sizeof err);
      OK(e && sound(e));
      if (e) doc_free(e);
    }
  }
  snprintf(p, sizeof p, "%s/日本語.svg", dir);
  OK(doc_save(d, p, err, sizeof err) && !doc_changed(d));
  e = doc_open(p, err, sizeof err);
  OK(e && !strcmp(e->path, p) && !doc_changed(e));
  if (e) doc_free(e);
  OK(!doc_open("/nonexistent", err, sizeof err) && *err);
  doc_free(d);
  d = doc_new(100, 100);
  rect(d, 0, 0, 100, 100, 0xFFFFFF);
  oval(d, 50, 50, 30, 0xCC0000);
  rect(d, 45, 45, 10, 10, 0x0000CC);
  px = render_board(d, d->s.b[0].r, 3, 0, &w, &h);
  doc_free(d);
  d = doc_new(100, 100);
  o = obj_image(d, image_from(px, w, h), pt(50, 50), 100, 100);
  i = doc_add(d, o);
  OK(image_trace(d, i, 3, .8) == 3);
  OK(sound(d));
  {
    double a[3] = {0};
    int k = 0;
    for (i = 0; i < d->s.n; i++) if (d->s.v[i].o->kind == O_PATH && k < 3) a[k++] = area(d->s.v[i].o);
    NEAR(a[0], 10000, 80);
    NEAR(a[1], PI * 900, 40);
    NEAR(a[2], 100, 12);
  }
  doc_free(d);
}
static void t_random(int part) {
  Doc *d = sample();
  int k;
  Clip c = {0};
  rs = 77 + (unsigned)part * 1000;
  for (k = 0; k < 2500; k++) {
    int i, op, n = d->s.n, big = 0, j;
    for (i = 0; i < n; i++) for (j = 0; j < d->s.v[i].o->path.n; j++) big += d->s.v[i].o->path.s[j].n;
    if (n > 160 || big > 1500) {
      all(d);
      sel_delete(d);
      rect(d, rf(0, 200), rf(0, 200), 40, 40, rnd() & 0xFFFFFF);
    }
    switch (op = (int)(rnd() % 34)) {
    case 0:
      rect(d, rf(0, 200), rf(0, 200), rf(1, 90), rf(1, 90), rnd() & 0xFFFFFF);
      break;
    case 1:
      oval(d, rf(0, 200), rf(0, 200), rf(1, 50), rnd() & 0xFFFFFF);
      break;
    case 2:
      text(d, "乱数 Az", rf(0, 200), rf(0, 200), rf(5, 40));
      break;
    case 3:
    case 4:
    case 5:
      sel_none(d);
      for (i = 0; i < 3; i++) {
        n = doc_hit(d, pt(rf(0, 300), rf(0, 200)), 5, rnd() & 1);
        if (n >= 0) sel_node(d, n, 1);
      }
      break;
    case 6:
      all(d);
      break;
    case 7:
      sel_rect(d, (Rc) {
        rf(0, 100), rf(0, 100), rf(100, 300), rf(100, 300)
      }, rnd() & 1);
      break;
    case 8:
      sel_xform(d, mat_move(rf(-30, 30), rf(-30, 30)), 1);
      break;
    case 9:
      sel_xform(d, mat_rot(rf(0, 360), pt(100, 100)), 1);
      break;
    case 10:
      sel_xform(d, mat_scale(rf(.5, 1.5), rf(.5, 1.5), pt(100, 100)), rnd() & 1);
      break;
    case 11:
      sel_group(d, rnd() % 3 == 0);
      break;
    case 12:
      sel_ungroup(d);
      break;
    case 13:
      sel_order(d, (int)(rnd() % 4));
      break;
    case 14:
      sel_align(d, (int)(rnd() % 8), rnd() & 1);
      break;
    case 15:
      if (sel_count(d) < 8) sel_pathfinder(d, (int)(rnd() % 7));
      break;
    case 16:
      sel_delete(d);
      break;
    case 17:
      clip_free(&c);
      c = sel_copy(d);
      break;
    case 18:
      if (c.n && c.n < 40) clip_paste(d, &c, 5, 5, rnd() & 1);
      break;
    case 19:
      layer_add(d, "L");
      break;
    case 20:
      if (sel_count(d) < 6) sel_outline_stroke(d);
      break;
    case 21:
      sel_outline_text(d);
      break;
    case 22:
      if (sel_count(d) < 6) sel_offset(d, rf(-6, 8), (int)(rnd() % 3));
      break;
    case 23:
      sel_simplify(d, rf(.1, 3));
      break;
    case 24:
      sel_compound(d);
      break;
    case 25:
      sel_uncompound(d);
      break;
    case 26:
      sel_join(d);
      break;
    case 27:
      if (sel_count(d) == 2) sel_blend(d, 3);
      break;
    case 28:
      if (sel_count(d) == 1) sel_repeat(d, (int)(rnd() % 3), 3, 2, 30, 30);
      break;
    case 29: {
      Path e = {0};
      path_ellipse(&e, rf(0, 300), rf(0, 200), 15, 15);
      sel_erase(d, &e);
      path_free(&e);
    }
    break;
    case 30:
      n = sel_first(d);
      if (n >= 0) node_move(d, n, (int)(rnd() % (unsigned)(d->s.n + 1)), 1 + (int)(rnd() % 3));
      break;
    case 31:
      n = sel_first(d);
      if (n >= 0) {
        Obj *o = obj_mut(d, n);
        o->mode = (int)(rnd() % BM_COUNT);
        o->op = rf(0, 1);
        o->st.align = (int)(rnd() % 3);
        paint_solid(&o->st.p, rnd() & 0xFFFFFF);
        o->st.w = rf(0, 9);
      }
      break;
    case 32:
      for (i = 0; i < 4; i++) doc_undo(d);
      break;
    default:
      doc_redo(d);
    }
    if (getenv("V")) {
      printf("%d op %d nodes %d big %d\n", k, op, d->s.n, big);
      fflush(stdout);
    }
    checks++;
    if (!sound(d)) {
      printf("  op %d step %d\n", op, k);
      OK(0);
      break;
    }
    if (rnd() % 3 == 0) doc_commit(d, "step");
    if (k % 100 == 0) {
      size_t m;
      char err[100], *s = svg_write(d, SVG_NATIVE, -1, &m);
      Doc *e = svg_read(s, m, err, sizeof err);
      Buf b = {0};
      int w, h;
      uint8_t *p = render_board(d, d->s.b[0].r, .5, 0, &w, &h);
      OK(e && sound(e) && leaves(e) <= leaves(d));
      if (e) doc_free(e);
      free(p);
      free(s);
      pdf_write(d, -1, &b);
      free(b.p);
    }
    if (bad > 10) break;
  }
  clip_free(&c);
  doc_free(d);
}
static void t_damage(int part) {                             /* broken files must not break the program */
  Doc *d = sample();
  size_t n;
  char err[200], *s = svg_write(d, SVG_NATIVE, -1, &n), *t = xalloc(n + 1);
  int k, j;
  doc_free(d);
  rs = 5 + (unsigned)part;
  for (k = 0; k < 500; k++) {
    size_t m = n;
    Doc *e;
    memcpy(t, s, n + 1);
    for (j = 0; j < 1 + (int)(rnd() % 12); j++) {
      size_t a = rnd() % n;
      switch (rnd() % 4) {
      case 0:
        t[a] = (char)rnd();
        break;
      case 1:
        t[a] = "<>\"/-.0 9e"[rnd() % 10];
        break;
      case 2:
        m = a;
        break;
      default: {
        size_t b = rnd() % n, l = rnd() % 60, r = n - MAX(a, b);
        l = MIN(l, r);
        memmove(t + a, t + b, l);
      }
      }
    }
    e = svg_read(t, m, err, sizeof err);
    if (e) {
      OK(sound(e));
      if (k % 5 == 0 && rc_ok(e->s.b[0].r)) {
        Surf z = surf_new(0, 0, 120, 80);
        render(e, &z, mat_scale(.4, .4, pt(0, 0)), 0);
        surf_free(&z);
      }
      doc_free(e);
    }
    checks++;
  }
  free(t);
  free(s);
}
int main(int c, char **v) {
  const char *g = c > 1 ? v[1] : "geom";
  int part = c > 2 ? atoi(v[2]) : 0;
  if (c > 3) {
    char m[600];
    dir = v[3];
    snprintf(m, sizeof m, "mkdir -p '%s'", dir);
    if (system(m)) return 1;
  }
  if (!strcmp(g, "geom")) t_geom();
  else if (!strcmp(g, "edit")) t_edit();
  else if (!strcmp(g, "text")) t_text();
  else if (!strcmp(g, "paint")) t_paint();
  else if (!strcmp(g, "svg")) t_svg();
  else if (!strcmp(g, "files")) t_files();
  else if (!strcmp(g, "random")) t_random(part);
  else if (!strcmp(g, "damage")) t_damage(part);
  else return 2;
  printf("%-9s%d  %6d checks, %d wrong\n", g, part, checks, bad);
  return bad != 0;
}
