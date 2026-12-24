/*
 * bPhoto
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - engine tests: compositing, history, selections, tools, files, damaged input.   make test
 */
#include "ph.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TEST_DIR
#define TEST_DIR "build/test"
#endif

static int bad, checks;
#define OK(c) do { checks++; if (!(c)) { bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static unsigned S = 1;
static unsigned rn(void) {
  S ^= S << 13;
  S ^= S >> 17;
  S ^= S << 5;
  return S;
}
static int R(int a, int b) {
  return a + (int)(rn() % (unsigned)(b - a + 1));
}
static uint32_t at(Doc *d, int x, int y) {
  const uint8_t *p;
  doc_update(d);
  p = d->comp + ((size_t)y * (size_t)d->w + (size_t)x) * 4;
  return (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}
static int nearc(uint32_t a, uint32_t b, int t) {
  int i;
  for (i = 0; i < 32; i += 8) if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > t) return 0;
  return 1;
}
static Brush brush(float size, float hard) {
  Brush b = { 0 };
  b.size = size;
  b.hard = hard;
  b.op = b.flow = 100;
  b.space = 15;
  b.round = 100;
  b.mode = BM_NORMAL;
  return b;
}
static void line(Doc *d, int tool, float x0, float y0, float x1, float y1, uint32_t c, Brush b) {
  Stroke s;
  memset(&s, 0, sizeof s);
  s.dx = 20;
  if (stroke_begin(d, &s, tool, &b, c, x0, y0, 1)) {
    stroke_to(d, &s, x1, y1, 1);
    stroke_end(d, &s);
  }
}
/* What everything else relies on. */
static int sane(Doc *d) {
  int i, k = 0;
  if (d->n && (d->cur < 0 || d->cur >= d->n)) return 1;
  if (!d->n && d->cur != -1) return 2;
  for (i = d->n - 1; i >= 0; i--) {
    const Layer *l = &d->l[i];
    int j;
    if (l->depth < 0 || l->depth > k) return 3;
    k = l->depth + (l->kind == L_GROUP);
    if (l->px.w && !l->px.d) return 4;
    if (l->has_mask && !l->mask.d) return 5;
    for (j = 0; j < i; j++) if (d->l[j].id == l->id) return 6;
  }
  if (d->has_sel && (d->sel.w != d->w || d->sel.h != d->h || !d->sel.d || EMPTY(d->selb))) return 7;
  if (d->on_mask && !d->l[d->cur].has_mask) return 8;
  return 0;
}
/* The incrementally repaired composite equals one made from scratch. */
static int comp_ok(Doc *d) {
  size_t n = (size_t)d->w * (size_t)d->h * 4, i;
  uint8_t *t = xalloc(n);
  int r = 1;
  doc_update(d);
  doc_render(d, (Rect) {
    0, 0, d->w, d->h
  }, t);
  for (i = 0; i < n; i++) if (t[i] != d->comp[i]) {
      r = 0;
      break;
    }
  free(t);
  return r;
}
static uint8_t *snap(Doc *d) {
  size_t n = (size_t)d->w * (size_t)d->h * 4;
  uint8_t *t = xalloc(n + 8);
  doc_update(d);
  memcpy(t, &d->w, 4);
  memcpy(t + 4, &d->h, 4);
  memcpy(t + 8, d->comp, n);
  return t;
}
static int same(Doc *d, const uint8_t *t, int tol) {
  size_t n = (size_t)d->w * (size_t)d->h * 4, i;
  doc_update(d);
  if (memcmp(t, &d->w, 4) || memcmp(t + 4, &d->h, 4)) return 0;
  for (i = 0; i < n; i++) if (abs(t[8 + i] - d->comp[i]) > tol && d->comp[i | 3]) return 0;
  return 1;
}

static void t_comp(void) {
  Doc *d = doc_new(300, 200, 0x808080, 0);
  Layer *l;
  float b[3] = { .5f, .25f, 1 }, s[3] = { .5f, .5f, .5f }, o[3];
  int m;
  OK(at(d, 5, 5) == 0xFF808080);
  layer_add(d, L_PIXEL, "a");
  fill_mask(d, NULL, 0xFF0000, 1, 0);
  OK(at(d, 0, 0) == 0xFFFF0000);
  l = doc_cur(d);
  l->op = .5f;
  layer_touch(d, l);
  OK(nearc(at(d, 9, 9), 0xFFC04040, 1));
  l->mode = BM_MULTIPLY;
  l->op = 1;
  layer_touch(d, l);
  OK(nearc(at(d, 9, 9), 0xFF800000, 1));
  l->mode = BM_SCREEN;
  layer_touch(d, l);
  OK(nearc(at(d, 9, 9), 0xFFFF8080, 1));
  blend_rgb(BM_MULTIPLY, b, s, o);
  OK(fabsf(o[0] - .25f) < 1e-5f);
  blend_rgb(BM_DIFFERENCE, b, s, o);
  OK(fabsf(o[1] - .25f) < 1e-5f);
  blend_rgb(BM_LUMINOSITY, b, s, o);
  OK(fabsf(.3f * o[0] + .59f * o[1] + .11f * o[2] - .5f) < 1e-3f);
  for (m = 1; m < BM_COUNT; m++) {
    int i;
    for (i = 0; i < 200; i++) {
      int k;
      for (k = 0; k < 3; k++) {
        b[k] = (float)R(0, 255) / 255;
        s[k] = (float)R(0, 255) / 255;
      }
      blend_rgb(m, b, s, o);
      for (k = 0; k < 3; k++) if (!(o[k] >= -.001f && o[k] <= 1.001f)) {
          OK(!"blend range");
          m = BM_COUNT;
          i = 200;
          break;
        }
    }
  }
  /* a clipped layer shows only on its base */
  l->mode = BM_NORMAL;
  layer_touch(d, l);
  sel_rect(d, 0, 0, 100, 200, 0, SEL_NEW, 0);
  sel_invert(d);
  clear_sel(d);
  sel_none(d);
  OK(at(d, 150, 5) == 0xFF808080 && at(d, 50, 5) == 0xFFFF0000);
  l = layer_add(d, L_PIXEL, "clip");
  fill_mask(d, NULL, 0x0000FF, 1, 0);
  doc_cur(d)->clip = 1;
  doc_dirty_all(d);
  OK(at(d, 50, 5) == 0xFF0000FF && at(d, 150, 5) == 0xFF808080);
  /* adjustment, masked */
  l = layer_add(d, L_ADJ, "inv");
  adj_init(&l->adj, OP_INVERT);
  l->clip = 0;
  doc_dirty_all(d);
  OK(at(d, 50, 5) == 0xFFFFFF00 && at(d, 150, 5) == 0xFF7F7F7F);
  sel_rect(d, 0, 0, 300, 100, 0, SEL_NEW, 0);
  layer_mask_add(d, l, 0);
  sel_none(d);
  OK(at(d, 50, 5) == 0xFFFFFF00 && at(d, 50, 150) == 0xFF0000FF);
  /* groups: pass through and isolated */
  layer_group(d);
  OK(d->l[d->cur].kind == L_GROUP && sane(d) == 0 && at(d, 50, 5) == 0xFFFFFF00);
  doc_cur(d)->mode = BM_NORMAL;
  doc_dirty_all(d);
  OK(at(d, 50, 5) == 0xFF0000FF);
  doc_cur(d)->vis = 0;
  doc_dirty_all(d);
  OK(at(d, 50, 5) == 0xFF0000FF);
  layer_ungroup(d);
  OK(sane(d) == 0 && d->n == 4 && at(d, 50, 5) == 0xFFFFFF00);
  {
    uint8_t *t = snap(d);
    doc_stamp(d);
    OK(same(d, t, 1));
    doc_flatten(d);
    OK(same(d, t, 0) && d->n == 1);
    free(t);
  }
  doc_free(d);
  /* effects reach outside of the layer and follow it */
  d = doc_new(200, 200, 0xFFFFFF, 0);
  layer_add(d, L_PIXEL, "b");
  sel_rect(d, 50, 50, 100, 100, 0, SEL_NEW, 0);
  fill_mask(d, NULL, 0x00FF00, 1, 0);
  sel_none(d);
  l = doc_cur(d);
  l->fx[FX_STROKE].on = 1;
  l->fx[FX_STROKE].size = 5;
  l->fx[FX_STROKE].color = 0xFF0000;
  layer_touch(d, l);
  OK(at(d, 47, 70) == 0xFFFF0000 && at(d, 60, 70) == 0xFF00FF00 && at(d, 40, 70) == 0xFFFFFFFF);
  layer_move(d, 1, 30, 0);
  OK(at(d, 77, 70) == 0xFFFF0000 && at(d, 47, 70) == 0xFFFFFFFF);
  OK(comp_ok(d));
  {
    uint8_t *t = snap(d);
    layer_raster(d, doc_cur(d));
    OK(same(d, t, 1) && !layer_fx(doc_cur(d)));
    free(t);
  }
  doc_free(d);
}
static void t_sel(void) {
  Doc *d = doc_new(200, 150, 0xFFFFFF, 0);
  int x;
  long n = 0;
  size_t i;
  sel_rect(d, 10, 20, 60, 70, 0, SEL_NEW, 0);
  OK(d->selb.x == 10 && d->selb.y == 20 && d->selb.w == 50 && d->selb.h == 50);
  sel_rect(d, 60, 20, 80, 70, 0, SEL_ADD, 0);
  OK(d->selb.w == 70);
  sel_rect(d, 0, 0, 30, 150, 0, SEL_SUB, 0);
  OK(d->selb.x == 30);
  sel_rect(d, 0, 0, 40, 150, 0, SEL_AND, 0);
  OK(d->selb.w == 10);
  sel_modify(d, SM_GROW, 5);
  OK(d->selb.x == 25 && d->selb.w == 20);
  sel_modify(d, SM_SHRINK, 5);
  OK(abs(d->selb.x - 30) <= 1 && abs(d->selb.w - 10) <= 1);
  sel_rect(d, 50, 25, 150, 125, 1, SEL_NEW, 0);
  for (i = 0; i < 200 * 150; i++) n += d->sel.d[i];
  OK(fabs((double)n / 255 / (3.14159 * 2500) - 1) < .005);
  sel_invert(d);
  OK(sel_at(d, 100, 75) == 0 && sel_at(d, 1, 1) == 255);
  sel_rect(d, 300, 300, 400, 400, 0, SEL_NEW, 0);
  OK(!d->has_sel);
  sel_rect(d, 50, 50, 100, 100, 0, SEL_NEW, 0);
  fill_mask(d, NULL, 0xFF0000, 1, 0);
  sel_none(d);
  sel_wand(d, 60, 60, 20, 1, 0, SEL_NEW);
  OK(d->selb.w == 50 && d->selb.h == 50);
  sel_color(d, 0xFFFFFF, 20, SEL_NEW);
  OK(sel_at(d, 1, 1) == 255 && sel_at(d, 70, 70) == 0);
  sel_rect(d, 50, 50, 100, 100, 0, SEL_NEW, 0);
  sel_modify(d, SM_FEATHER, 5);
  x = sel_at(d, 50, 75);
  OK(x > 110 && x < 150);
  sel_modify(d, SM_BORDER, 6);
  OK(sane(d) == 0);
  doc_free(d);
}
static void t_tools(void) {
  Doc *d = doc_new(300, 200, 0xFFFFFF, 0);
  Brush b = brush(20, 100);
  Xform f;
  Layer *l;
  int i, x, y;
  uint8_t *t;
  Adj a;
  line(d, PT_BRUSH, 50, 100, 250, 100, 0x000000, b);
  OK(at(d, 150, 100) == 0xFF000000 && at(d, 150, 93) == 0xFF000000 && at(d, 150, 115) == 0xFFFFFFFF);
  OK(comp_ok(d));
  doc_commit(d, "線");
  doc_undo(d);
  OK(at(d, 150, 100) == 0xFFFFFFFF);
  doc_redo(d);
  OK(at(d, 150, 100) == 0xFF000000);
  b.op = 50;
  line(d, PT_BRUSH, 50, 30, 250, 30, 0x000000, b);
  OK(nearc(at(d, 150, 30), 0xFF808080, 2));            /* strokes do not pile up on themselves */
  b.op = 100;
  line(d, PT_ERASER, 50, 100, 250, 100, 0, b);
  OK(at(d, 150, 100) >> 24 == 0);
  line(d, PT_PENCIL, 10.5f, 180.5f, 10.5f, 180.5f, 0xFF0000, brush(1, 100));
  OK(at(d, 10, 180) == 0xFFFF0000 && at(d, 11, 180) == 0xFFFFFFFF && at(d, 10, 181) == 0xFFFFFFFF);
  doc_free(d);
  /* a spot on a gradient is healed */
  d = doc_new(300, 200, 0xFFFFFF, 0);
  gradient(d, GR_LINEAR, 0, 0, 300, 0, 0x203040, 0xE0C0A0, 0, 1, 0);
  t = snap(d);
  line(d, PT_BRUSH, 150, 100, 153, 100, 0x000000, brush(12, 100));
  OK(!same(d, t, 30));
  line(d, PT_SPOT, 150, 100, 154, 100, 0, brush(24, 80));
  OK(same(d, t, 14));
  free(t);
  sel_rect(d, 100, 60, 130, 90, 0, SEL_NEW, 0);
  t = snap(d);
  fill_mask(d, NULL, 0, 1, 0);
  OK(heal_fill(d));
  OK(same(d, t, 14));
  free(t);
  sel_none(d);
  doc_free(d);
  /* transform: identity keeps every pixel, a quarter turn four times as well */
  d = doc_new(120, 90, 0, 1);
  for (i = 0; i < 40; i++) line(d, PT_BRUSH, (float)R(0, 119), (float)R(0, 89), (float)R(0, 119), (float)R(0, 89), rn() & 0xFFFFFF, brush((float)R(1, 9), 100));
  t = snap(d);
  OK(xform_begin(d, &f));
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  OK(same(d, t, 1));
  for (i = 0; i < 4; i++) doc_rotate(d, 1);
  OK(same(d, t, 1));
  doc_flip(d, 0);
  doc_flip(d, 1);
  doc_rotate(d, 2);
  OK(same(d, t, 1));
  layer_flip(d, doc_cur(d), 0);
  layer_flip(d, doc_cur(d), 0);
  OK(same(d, t, 1));
  free(t);
  sel_rect(d, 20, 20, 60, 60, 0, SEL_NEW, 0);
  OK(xform_begin(d, &f));
  for (i = 0; i < 4; i++) f.q[i * 2] += 30;
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  OK(d->selb.x >= 49 && d->selb.x <= 51 && comp_ok(d));
  doc_free(d);
  d = doc_new(100, 100, 0x336699, 0);
  xform_begin(d, &f);
  f.q[0] = f.q[6] = 25;
  f.q[2] = f.q[4] = 75;
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  OK(at(d, 50, 50) == 0xFF336699 && at(d, 10, 50) == 0);
  doc_free(d);
  /* geometry */
  d = doc_new(100, 60, 0x336699, 0);
  doc_resize(d, 50, 30, 2);
  OK(d->w == 50 && at(d, 0, 0) == 0xFF336699 && at(d, 49, 29) == 0xFF336699);
  doc_crop(d, (Rect) {
    -10, -10, 70, 50
  });
  OK(d->w == 70 && at(d, 0, 0) == 0 && at(d, 10, 10) == 0xFF336699);
  OK(doc_trim(d) && d->w == 50 && d->h == 30);
  doc_straighten(d, 90);
  OK(d->w == 30 && d->h == 50 && at(d, 15, 25) == 0xFF336699);
  doc_free(d);
  /* every operation runs, stays inside the selection and leaves flat areas as they should be */
  for (i = 0; i < OP_COUNT; i++) {
    int k;
    d = doc_new(80, 60, 0x4080C0, 0);
    line(d, PT_BRUSH, 10, 10, 70, 50, 0xFFC020, brush(9, 50));
    sel_rect(d, 20, 10, 60, 50, 0, SEL_NEW, 0);
    for (k = 0; k < 3; k++) {
      int q;
      adj_init(&a, i);
      if (k) for (q = 0; q < op_info[i].n; q++) a.p[q] = k == 1 ? op_info[i].p[q].lo : op_info[i].p[q].hi;
      layer_op(d, doc_cur(d), &a);
    }
    OK(at(d, 2, 30) == 0xFF4080C0 && sane(d) == 0 && comp_ok(d));
    doc_free(d);
  }
  for (i = OP_GAUSS; i <= OP_MEDIAN; i++) {
    d = doc_new(64, 48, 0x4080C0, 0);
    adj_init(&a, i);
    layer_op(d, doc_cur(d), &a);
    OK(nearc(at(d, 0, 0), 0xFF4080C0, 1) && nearc(at(d, 63, 47), 0xFF4080C0, 1) && nearc(at(d, 30, 20), 0xFF4080C0, 1));
    doc_free(d);
  }
  {
    uint8_t g[101];
    int s = 0;
    memset(g, 0, sizeof g);
    g[50] = 255;
    blur_gauss(g, 101, 1, 1, 5);
    for (x = 0; x < 101; x++) s += g[x];
    OK(abs(s - 255) < 40 && abs(g[45] - g[55]) <= 1);
  }
  {
    Curve c = { 3, { 0, 128, 255 }, { 0, 180, 255 } };
    uint8_t o[256];
    curve_eval(&c, o);
    OK(o[0] == 0 && o[128] == 180 && o[255] == 255);
    for (x = 1, y = 1; x < 256; x++) y &= o[x] >= o[x - 1];
    OK(y);
  }
  {
    uint8_t *p = xalloc(64 * 64 * 4), *q;
    memset(p, 200, 64 * 64 * 4);
    q = resample(p, 64, 64, 4, 17, 200, 2);
    for (y = 1, i = 0; i < 17 * 200 * 4; i++) y &= abs(q[i] - 200) <= 1;
    OK(y);
    free(p);
    free(q);
  }
  /* text */
  d = doc_new(400, 200, 0xFFFFFF, 0);
  l = layer_add(d, L_TEXT, "t");
  strcpy(l->text.s, "Hello\nこんにちは");
  l->text.x = 20;
  l->text.y = 80;
  text_draw(l);
  layer_touch(d, l);
  OK(l->px.w > 100 && l->px.h > 60);
  {
    float cx, c0, c1;
    text_caret(&l->text, 5, &cx, &c0, &c1);
    OK(cx > 60 && text_hit(&l->text, cx, (c0 + c1) / 2) == 5);
    OK(text_hit(&l->text, 0, 160) == 6);
  }
  t = snap(d);
  layer_raster(d, l);
  OK(same(d, t, 0));
  free(t);
  doc_free(d);
}
static Doc *rich(int w, int h) {
  Doc *d = doc_new(w, h, 0xE8E0D0, 0);
  Layer *l;
  int i;
  for (i = 0; i < 6; i++) line(d, PT_BRUSH, (float)R(0, w), (float)R(0, h), (float)R(0, w), (float)R(0, h), rn() & 0xFFFFFF, brush((float)R(5, 40), (float)R(0, 100)));
  layer_add(d, L_PIXEL, "図形 🎨");
  sel_rect(d, w * .2f, h * .2f, w * .7f, h * .8f, 1, SEL_NEW, 0);
  fill_mask(d, NULL, 0x2060C0, 1, 0);
  sel_none(d);
  layer_move(d, d->cur, -30, 15);
  doc_cur(d)->mode = BM_OVERLAY;
  doc_cur(d)->op = 200 / 255.f;
  l = layer_add(d, L_PIXEL, "clip");
  gradient(d, GR_RADIAL, 10, 10, (float)w, (float)h, 0xFFFF00, 0xFF0080, 0, 1, 0);
  l = doc_cur(d);
  l->clip = 1;
  layer_group(d);
  layer_group(d);
  doc_cur(d)->mode = BM_NORMAL;
  doc_cur(d)->open = 0;
  doc_cur(d)->op = 1;
  l = layer_add(d, L_ADJ, "カーブ");
  adj_init(&l->adj, OP_CURVES);
  l->adj.cv[0].n = 3;
  l->adj.cv[0].x[1] = 100;
  l->adj.cv[0].y[1] = 140;
  l->adj.cv[0].x[2] = l->adj.cv[0].y[2] = 255;
  sel_rect(d, 0, 0, w / 2.f, (float)h, 0, SEL_NEW, 0);
  layer_mask_add(d, l, 0);
  sel_none(d);
  d->on_mask = 0;
  l = layer_add(d, L_ADJ, "hs");
  adj_init(&l->adj, OP_HUESAT);
  l->adj.p[0] = 40;
  l = layer_add(d, L_ADJ, "lv");
  adj_init(&l->adj, OP_LEVELS);
  l->adj.p[0] = 10;
  l->adj.p[1] = 1.25f;
  l->adj.p[7] = 240;
  doc_dirty_all(d);
  doc_commit(d, "rich");
  return d;
}
static void t_files(void) {
  static const char *const ext[] = { "bph", "psd", "png", "jpg", "bmp", "tga" };
  Doc *d, *e;
  char p[sizeof(TEST_DIR) + 32], err[200];
  uint8_t *t;
  int i;
  for (i = 0; i < 6; i++) {
    d = rich(300, 220);
    t = snap(d);
    snprintf(p, sizeof p, TEST_DIR "/a.%s", ext[i]);
    OK(doc_save(d, p, 95, err, sizeof err));
    e = doc_open(p, err, sizeof err);
    OK(e != NULL);
    if (!e) printf("  %s: %s\n", p, err);
    if (e) {
      OK(sane(e) == 0);
      OK(same(e, t, i == 3 ? 60 : 0));
      if (i < 2) {
        int k;
        OK(e->n == d->n);
        for (k = 0; k < MIN(e->n, d->n); k++) OK(!strcmp(e->l[k].name, d->l[k].name) && e->l[k].depth == d->l[k].depth && e->l[k].kind == d->l[k].kind && e->l[k].mode == d->l[k].mode && e->l[k].clip == d->l[k].clip && e->l[k].has_mask == d->l[k].has_mask);
        OK(!*e->lost);
      }
      doc_free(e);
    }
    free(t);
    doc_free(d);
  }
  /* text and effects: editable in bph, same look in psd */
  d = doc_new(300, 200, 0xFFFFFF, 0);
  {
    Layer *l = layer_add(d, L_TEXT, "文字");
    strcpy(l->text.s, "写真 Photo");
    l->text.size = 40;
    l->text.x = 30;
    l->text.y = 90;
    text_draw(l);
    l->fx[FX_STROKE].on = l->fx[FX_SHADOW].on = 1;
    l->fx[FX_STROKE].color = 0xFF0000;
    layer_touch(d, l);
  }
  doc_commit(d, "t");
  t = snap(d);
  OK(*save_loses(d, "psd") && !*save_loses(d, "bph"));
  e = NULL;
  OK(doc_save(d, TEST_DIR "/t.bph", 0, err, 200) && (e = doc_open(TEST_DIR "/t.bph", err, 200)) && same(e, t, 0) && !strcmp(e->l[1].text.s, "写真 Photo"));
  doc_free(e);
  e = NULL;
  OK(doc_save(d, TEST_DIR "/t.psd", 0, err, 200) && (e = doc_open(TEST_DIR "/t.psd", err, 200)) && same(e, t, 2));
  doc_free(e);
  free(t);
  doc_free(d);
  d = doc_new(40, 30, 0, 1);
  line(d, PT_BRUSH, 5, 5, 30, 20, 0xFF0000, brush(8, 0));
  t = snap(d);
  e = NULL;
  OK(doc_save(d, TEST_DIR "/a.png", 0, err, 200) && (e = doc_open(TEST_DIR "/a.png", err, 200)) && same(e, t, 0));
  doc_free(e);
  free(t);
  OK(!doc_save(d, TEST_DIR "/a.xyz", 0, err, 200));
  OK(!doc_save(d, "build/none/a.png", 0, err, 200));
  doc_free(d);
}
static double area(const Img *m) {
  double s = 0;
  size_t i, n = (size_t)m->w * (size_t)m->h;
  for (i = 0; i < n; i++) s += m->d[i];
  return s / 255;
}
static void mapq(Xform *f, float a, float k, float dx, float dy) {
  float c = cosf(a) * k, s = sinf(a) * k, mx = 0, my = 0;
  int i;
  for (i = 0; i < 4; i++) {
    mx += f->q[i * 2] / 4;
    my += f->q[i * 2 + 1] / 4;
  }
  for (i = 0; i < 4; i++) {
    float u = f->q[i * 2] - mx, v = f->q[i * 2 + 1] - my;
    f->q[i * 2] = mx + u * c - v * s + dx;
    f->q[i * 2 + 1] = my + u * s + v * c + dy;
  }
}
static void t_vector(void) {
  Rect all = { 0, 0, 400, 300 };
  Path *p = path_shape(SH_ELLIPSE, 100, 50, 300, 250, 0, 0, 0), *q;
  Img m = path_mask(p, all, 0, 0), k;
  Doc *d, *e;
  Layer *l;
  uint8_t *t;
  char err[200];
  int i, part = 9;
  float u = 0;
  Xform f;
  /* outlines: areas, holes, hits, splitting, tracing back */
  OK(p->n == 4 && fabs(area(&m) / 31415.9 - 1) < .002);
  OK(path_near(p, 200, 51, 3, &u) >= 0);
  i = path_near(p, 271, 80, 5, &u);
  OK(i >= 0 && u > 0 && u < 1);
  if (i < 0) {
    img_free(&m);
    path_drop(&p);
    return;
  }
  i = path_split(&p, i, u);
  OK(i > 0 && p->n == 5);
  k = path_mask(p, all, 0, 0);
  OK(fabs(area(&k) - area(&m)) < 12);
  img_free(&k);
  OK(path_hit(p, p->v[i].x + 1, p->v[i].y, 4, -1, &part) == i && !part);
  OK(path_hit(p, p->v[i].ox, p->v[i].oy, 1, i, &part) == i && part == 2);
  path_del(&p, i, 0);
  OK(p->n == 4);
  path_drop(&p);
  p = path_shape(SH_ELLIPSE, 100, 50, 300, 250, 0, 0, 0);
  q = path_own(&p, p->n + 4);
  {
    Path *r = path_shape(SH_RECT, 150, 100, 250, 200, 0, 0, 0);
    memcpy(q->v + 4, r->v, sizeof(Node) * 4);
    path_drop(&r);
  }
  k = path_mask(p, all, 0, 0);
  OK(fabs(area(&k) - (area(&m) - 10000)) < 12);
  OK(img_at(&k, 200, 150) == 0 && img_at(&k, 120, 150) == 255);
  img_free(&k);
  k = path_mask(p, all, 0, 1);
  OK(fabs(area(&k) - area(&m)) < 12);
  img_free(&k);
  path_del(&p, 5, 1);
  OK(p->n == 4);
  path_del(&p, 0, 0);
  OK(p->n == 3 && p->v[0].start && p->v[0].closed);
  path_drop(&p);
  img_free(&m);
  path_add(&p, 50, 50, 1, 0);
  path_add(&p, 150, 50, 0, 0);
  m = path_mask(p, all, 20, 1);
  OK(fabs(area(&m) - (2000 + 314.16)) < 4 && path_next(p, 1) == -1);
  img_free(&m);
  path_drop(&p);
  d = doc_new(400, 300, 0xFFFFFF, 0);
  sel_rect(d, 60, 40, 200, 180, 1, SEL_NEW, 0);
  sel_rect(d, 250, 100, 350, 200, 0, SEL_ADD, 0);
  sel_rect(d, 280, 130, 300, 150, 0, SEL_SUB, 0);
  p = path_trace(d);
  OK(p && p->n < 60);
  m = path_mask(p, all, 0, 0);
  {
    double bad_ = 0;
    int x, y;
    for (y = 0; y < 300; y++) for (x = 0; x < 400; x++) bad_ += abs(img_at(&m, x, y) - sel_at(d, x, y));
    OK(bad_ / 255 < 90);
    if (bad_ / 255 >= 90) printf("  trace: %d nodes, %.0f px off\n", p->n, bad_ / 255);
  }
  img_free(&m);
  sel_none(d);
  d->work = p;
  doc_commit(d, "p");
  path_drop(&d->work);
  doc_commit(d, "q");
  doc_undo(d);
  OK(d->work && d->work->n == p->n);
  path_brush(d, d->work, PT_BRUSH, &(Brush) {
    .size = 6, .hard = 100, .op = 100, .flow = 100, .space = 10, .round = 100, .mode = BM_NORMAL
  }, 0xFF0000);
  OK(at(d, 250, 150) == 0xFFFF0000 && at(d, 130, 110) == 0xFFFFFFFF);
  doc_free(d);
  /* shape layers stay sharp and come back from files */
  d = doc_new(400, 300, 0xFFFFFF, 0);
  l = shape_add(d, path_shape(SH_RECT, 20, 20, 40, 40, 0, 0, 0), 0x2060C0, "s");
  OK(at(d, 30, 30) == 0xFF2060C0 && at(d, 41, 30) == 0xFFFFFFFF);
  OK(xform_begin(d, &f));
  for (i = 0; i < 4; i++) {
    f.q[i * 2] = f.q[i * 2] * 5 + 50;
    f.q[i * 2 + 1] = f.q[i * 2 + 1] * 5;
  }
  xform_apply(d, &f, 0);
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  l = doc_cur(d);
  OK(l->kind == L_SHAPE && at(d, 150, 100) == 0xFF2060C0 && at(d, 149, 100) == 0xFFFFFFFF && at(d, 249, 199) == 0xFF2060C0 && at(d, 250, 199) == 0xFFFFFFFF);
  layer_move(d, 1, 10, 5);
  OK(at(d, 159, 110) == 0xFFFFFFFF && at(d, 160, 110) == 0xFF2060C0);
  shape_draw(d, doc_cur(d));
  layer_touch(d, doc_cur(d));
  OK(at(d, 159, 110) == 0xFFFFFFFF && at(d, 160, 110) == 0xFF2060C0 && comp_ok(d));
  shape_add(d, path_shape(SH_STAR, 200, 20, 300, 120, 0, 0, 5), 0xE04020, "星");
  shape_add(d, path_shape(SH_ROUND, 20, 180, 120, 280, 0, 20, 0), 0x40A040, "角");
  d->work = path_shape(SH_ELLIPSE, 10, 10, 90, 60, 0, 0, 0);
  doc_commit(d, "s");
  t = snap(d);
  OK(!*save_loses(d, "psd"));
  for (i = 0; i < 2; i++) {
    const char *n = i ? TEST_DIR "/v.psd" : TEST_DIR "/v.bph";
    e = doc_save(d, n, 0, err, 200) ? doc_open(n, err, 200) : NULL;
    OK(e != NULL);
    if (e) {
      int j;
      OK(same(e, t, i ? 2 : 0));
      OK(e->n == d->n);
      OK(e->work && e->work->n == 4 && e->work->v[0].closed && fabsf(e->work->v[1].ix - d->work->v[1].ix) < .01f);
      for (j = 1; j < e->n; j++) OK(e->l[j].kind == L_SHAPE && e->l[j].path->n == d->l[j].path->n && e->l[j].sh.fill == d->l[j].sh.fill && !strcmp(e->l[j].name, d->l[j].name));
      OK(!*e->lost);
      doc_free(e);
    }
  }
  free(t);
  doc_rotate(d, 1);
  doc_rotate(d, 3);
  doc_flip(d, 0);
  doc_flip(d, 0);
  doc_resize(d, 800, 600, 2);
  OK(at(d, 319, 220) == 0xFFFFFFFF && at(d, 320, 220) == 0xFF2060C0);
  doc_cur(d)->sh.width = 8;
  shape_draw(d, doc_cur(d));
  layer_touch(d, doc_cur(d));
  OK(*save_loses(d, "psd") && at(d, 140, 362) == 0xFF000000);
  doc_free(d);
  {
    Text x;
    text_init(&x);
    strcpy(x.s, "O8あ");
    x.x = 20;
    x.y = 150;
    x.size = 100;
    p = path_text(&x);
    m = path_mask(p, (Rect) {
      0, 0, 500, 300
    }, 0, 1);
    d = doc_new(500, 300, 0, 1);
    l = layer_add(d, L_TEXT, "t");
    l->text = x;
    text_draw(l);
    {
      double s = 0;
      for (i = 0; i < l->px.w * l->px.h; i++) s += l->px.d[i * 4 + 3];
      OK(p && fabs(area(&m) / (s / 255) - 1) < .01);
    }
    img_free(&m);
    path_drop(&p);
    doc_free(d);
  }
  /* smart objects: small and back is lossless; groups can be opened, changed and put back */
  d = doc_new(200, 150, 0, 1);
  for (i = 0; i < 40; i++) line(d, PT_BRUSH, (float)R(10, 189), (float)R(10, 139), (float)R(10, 189), (float)R(10, 139), rn() & 0xFFFFFF, brush((float)R(1, 9), 100));
  t = snap(d);
  OK(smart_make(d) && doc_cur(d)->kind == L_SMART && same(d, t, 0));
  OK(xform_begin(d, &f));
  mapq(&f, .7f, .1f, 5, 3);
  xform_apply(d, &f, 0);
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  OK(!same(d, t, 40));
  doc_commit(d, "x");
  OK(xform_begin(d, &f));
  mapq(&f, -.7f, 10, -5, -3);
  xform_apply(d, &f, 1);
  xform_end(d, &f);
  OK(same(d, t, 3));
  for (i = 0; i < 4; i++) doc_rotate(d, 1);
  doc_flip(d, 1);
  layer_flip(d, doc_cur(d), 1);
  OK(comp_ok(d));
  free(t);
  doc_free(d);
  d = doc_new(200, 150, 0xFFFFFF, 0);
  shape_add(d, path_shape(SH_RECT, 20, 20, 60, 60, 0, 0, 0), 0xFF0000, "a");
  layer_group(d);
  shape_add(d, path_shape(SH_RECT, 50, 50, 90, 90, 0, 0, 0), 0x00FF00, "b");
  OK(d->n == 4);
  d->cur = 3;
  t = snap(d);
  OK(smart_make(d) && d->n == 2 && same(d, t, 0) && sane(d) == 0);
  free(t);
  doc_commit(d, "m");
  l = doc_cur(d);
  e = smart_open(l, err, 200);
  OK(e && e->n == 2 && e->w == 70 && e->l[0].kind == L_SHAPE);
  if (e) {
    e->l[0].sh.fill = 0x0000FF;
    shape_draw(e, &e->l[0]);
    layer_touch(e, &e->l[0]);
    smart_set(d, doc_cur(d), e);
    OK(at(d, 25, 25) == 0xFF0000FF && at(d, 80, 80) == 0xFF00FF00 && at(d, 19, 25) == 0xFFFFFFFF);
    doc_free(e);
  }
  doc_revert(d);
  e = NULL;
  OK(doc_save(d, TEST_DIR "/v.bph", 0, err, 200) && (e = doc_open(TEST_DIR "/v.bph", err, 200)) && e->l[1].kind == L_SMART);
  if (e) {
    Doc *g = smart_open(&e->l[1], err, 200);
    OK(g && g->n == 2);
    if (g) doc_free(g);
    l = smart_add(e, d, "p");
    OK(l->kind == L_SMART && l->px.w <= 200);
    doc_free(e);
  }
  doc_free(d);
  /* the quick packing of the automatic copies */
  d = rich(301, 203);
  t = snap(d);
  {
    Buf b = { 0 };
    doc_pack(d, &b);
    e = doc_load((uint8_t *)b.p, b.n, err, 200);
    OK(e && same(e, t, 0) && e->n == d->n);
    if (e) doc_free(e);
    free(b.p);
  }
  free(t);
  doc_free(d);
  OK(hist_bytes() == 0);
}
static void t_random(int seed) {                                 /* any sequence of commands keeps the document sound, and history is exact */
  int run, i;
  S = (unsigned)seed * 7919u + 17;
  for (run = 0; run < 12; run++) {
    Doc *d = doc_new(R(20, 330), R(20, 300), 0xFFFFFF, R(0, 1));
    uint8_t *h[80];
    int nh = 0;
    h[nh++] = snap(d);
    for (i = 0; i < 60; i++) {
      Layer *l = doc_cur(d);
      int c = R(0, 47), W = d->w, H = d->h, s;
      Adj a;
      float x = (float)R(-20, W + 20), y = (float)R(-20, H + 20), X = (float)R(-20, W + 20), Y = (float)R(-20, H + 20);
      uint32_t q = rn() & 0xFFFFFF;
      switch (c) {
      case 0:
      case 1:
      case 2: {
        static const int tl[] = { PT_BRUSH, PT_PENCIL, PT_ERASER, PT_CLONE, PT_HEAL, PT_SPOT, PT_BLUR, PT_SHARPEN, PT_SMUDGE, PT_DODGE, PT_BURN, PT_SPONGE };
        Brush b = brush((float)R(1, 40), (float)R(0, 100));
        b.mode = R(0, 3) ? BM_NORMAL : R(1, BM_COUNT - 1);
        b.scatter = R(0, 4) ? 0 : 100;
        line(d, tl[R(0, 11)], x, y, X, Y, q, b);
        break;
      }
      case 3:
        layer_add(d, L_PIXEL, "p");
        break;
      case 4:
        if (d->n < 12) layer_dup(d, d->cur);
        break;
      case 5:
        if (d->n > 1 && layer_first(d, d->cur) + d->n - d->cur > 1) layer_del(d, d->cur);
        break;
      case 6:
      case 7:
        layer_shift(d, d->cur, R(0, 1) ? 1 : -1);
        break;
      case 8:
        layer_group(d);
        break;
      case 9:
        layer_ungroup(d);
        break;
      case 10:
        layer_merge(d);
        break;
      case 11:
        if (!R(0, 4)) doc_flatten(d);
        break;
      case 12:
        l = layer_add(d, L_ADJ, "a");
        do s = R(0, OP_ADJ_COUNT - 1);
        while (!adj_can_layer(s));
        adj_init(&l->adj, s);
        if (op_info[s].n) l->adj.p[0] = op_info[s].p[0].hi;
        break;
      case 13:
        layer_mask_add(d, l, R(0, 1));
        break;
      case 14:
        layer_mask_drop(d, l, R(0, 1));
        break;
      case 15:
        l->clip ^= 1;
        doc_dirty_all(d);
        break;
      case 16:
        l->mode = R(l->kind == L_GROUP ? 0 : 1, BM_COUNT - 1);
        layer_damage(d, l);
        break;
      case 17:
        l->op = (float)R(0, 10) / 10;
        layer_damage(d, l);
        break;
      case 18:
        sel_rect(d, x, y, X, Y, R(0, 1), R(0, 3), (float)R(0, 6));
        break;
      case 19:
        sel_none(d);
        break;
      case 20:
        sel_invert(d);
        break;
      case 21:
        sel_modify(d, R(0, 4), (float)R(1, 9));
        break;
      case 22:
        sel_wand(d, (int)x, (int)y, 30, 1, 1, R(0, 3));
        break;
      case 23:
        fill_mask(d, NULL, q, 1, R(1, BM_COUNT - 1));
        break;
      case 24:
        clear_sel(d);
        break;
      case 25:
        bucket(d, (int)x, (int)y, q, 20, R(0, 1), R(0, 1), 1);
        break;
      case 26:
        gradient(d, R(0, 4), x, y, X, Y, q, ~q & 0xFFFFFF, R(0, 1), 1, 0);
        break;
      case 27: {
        Xform f;
        if (xform_begin(d, &f)) {
          for (s = 0; s < 8; s++) f.q[s] += (float)R(-15, 15);
          xform_apply(d, &f, 0);
          xform_apply(d, &f, 1);
          xform_end(d, &f);
        }
        break;
      }
      case 28:
        layer_move(d, d->cur, R(-20, 20), R(-20, 20));
        break;
      case 29:
        doc_rotate(d, R(1, 3));
        break;
      case 30:
        doc_flip(d, R(0, 1));
        break;
      case 31:
        if (W > 30 && H > 30) doc_crop(d, (Rect) {
          R(-5, 9), R(-5, 9), W - 10, H - 10
        });
        break;
      case 32:
        doc_resize(d, CLAMP(W * R(5, 15) / 10, 8, 400), CLAMP(H * R(5, 15) / 10, 8, 400), R(0, 2));
        break;
      case 33:
      case 34:
        if (l->kind == L_PIXEL || l->has_mask) {
          adj_init(&a, R(0, OP_COUNT - 1));
          if (l->kind != L_PIXEL) d->on_mask = 1;
          layer_op(d, l, &a);
        }
        break;
      case 35:
        l->fx[R(0, 4)].on ^= 1;
        layer_touch(d, l);
        doc_dirty_all(d);
        break;
      case 36:
        l = layer_add(d, L_TEXT, "t");
        strcpy(l->text.s, "あAg");
        l->text.size = (float)R(5, 60);
        l->text.x = x;
        l->text.y = y;
        l->text.color = q;
        text_draw(l);
        layer_touch(d, l);
        break;
      case 37:
        if (HAS_PX(l)) layer_raster(d, l);
        break;
      case 38:
        heal_fill(d);
        break;
      case 39: {
        int t = R(-1, d->n - 1), f = layer_first(d, d->cur);
        if (t < f || t > d->cur) layer_drop(d, d->cur, t, -1);
        break;
      }
      case 42:
      case 43: {
        Path *q2 = path_shape(R(0, 6), x, y, X, Y, (float)R(1, 9), 8, R(3, 9));
        if (R(0, 1)) {
          shape_add(d, q2, q, "sh");
          if (R(0, 1)) {
            doc_cur(d)->sh.width = (float)R(1, 20);
            shape_draw(d, doc_cur(d));
            layer_touch(d, doc_cur(d));
          }
        }
        else {
          path_drop(&d->work);
          d->work = q2;
        }
        break;
      }
      case 44:
        smart_make(d);
        break;
      case 45: {
        Path **w = path_target(d);
        if (*w) {
          path_del(w, R(0, (*w)->n - 1), !R(0, 3));
          if (l->kind == L_SHAPE) {
            layer_damage(d, l);
            shape_draw(d, l);
            layer_touch(d, l);
          }
        }
        break;
      }
      case 46:
        if (d->has_sel) {
          path_drop(&d->work);
          d->work = path_trace(d);
        }
        break;
      case 47:
        if (d->work) {
          Path **w = &d->work;
          int j;
          float u = .3f;
          j = path_split(w, R(0, (*w)->n - 1), u);
          if (j >= 0) path_brush(d, *w, PT_BRUSH, &(Brush) {
            .size = 5, .hard = 50, .op = 80, .flow = 100, .space = 20, .round = 100, .mode = BM_NORMAL
          }, q);
        }
        break;
      case 40:
        stroke_sel(d, q, (float)R(1, 8), R(0, 2));
        break;
      case 41:
        d->on_mask = l->has_mask && R(0, 1);
        d->cur = R(0, d->n - 1);
        if (!d->l[d->cur].has_mask) d->on_mask = 0;
        break;
      }
      s = sane(d);
      OK(s == 0);
      if (s) {
        printf("  seed %d run %d step %d command %d: %d\n", seed, run, i, c, s);
        return;
      }
      if (getenv("V")) printf("%d:%d cur %d kind %d n %d mask %d fx %d\n", i, c, d->cur, d->l[d->cur].kind, d->n, d->on_mask, layer_fx(&d->l[d->cur]));
      if (!comp_ok(d)) {
        OK(!"composite");
        printf("  seed %d run %d step %d command %d\n", seed, run, i, c);
        return;
      }
      if (R(0, 9) == 0) {
        doc_revert(d);
        OK(sane(d) == 0);
        if (!same(d, h[nh - 1], 0)) {
          OK(!"revert");
          printf("  seed %d run %d step %d command %d\n", seed, run, i, c);
          return;
        }
      }
      else {
        doc_commit(d, "x");
        h[nh++] = snap(d);
      }
    }
    for (i = nh - 2; i >= 0; i--) {
      if (!doc_undo(d) || !same(d, h[i], 0) || sane(d)) {
        OK(!"undo");
        printf("  seed %d run %d at %d\n", seed, run, i);
        return;
      }
    }
    for (i = 1; i < nh; i++) if (!doc_redo(d) || !same(d, h[i], 0)) {
        OK(!"redo");
        printf("  seed %d run %d at %d\n", seed, run, i);
        return;
      }
    {
      char err[200], f[2][sizeof(TEST_DIR) + 32];
      Doc *e = NULL;
      for (i = 0; i < 2; i++) snprintf(f[i], sizeof f[i], TEST_DIR "/r%d.%s", seed, i ? "psd" : "bph");
      OK(doc_save(d, f[0], 0, err, 200) && (e = doc_open(f[0], err, 200)) != NULL && same(e, h[nh - 1], 0));
      if (e) doc_free(e);
      OK(doc_save(d, f[1], 0, err, 200));
      e = doc_open(f[1], err, 200);
      OK(e && sane(e) == 0);
      if (e) doc_free(e);
    }
    for (i = 0; i < nh; i++) free(h[i]);
    doc_free(d);
  }
  OK(hist_bytes() == 0);
}
static void t_damage(int seed) {
  static const char *const ext[] = { "bph", "psd", "png", "jpg", "bmp", "tga" };
  int i, k;
  char p[sizeof(TEST_DIR) + 32], err[200];
  Doc *d;
  S = (unsigned)seed * 104729u + 3;
  d = rich(90, 70);
  shape_add(d, path_shape(SH_STAR, 10, 10, 60, 60, 0, 0, 5), 0xFF00, "s");
  d->cur = 0;
  smart_make(d);
  d->work = path_shape(SH_ELLIPSE, 5, 5, 50, 40, 0, 0, 0);
  doc_commit(d, "v");
  for (i = 0; i < 6; i++) {
    unsigned char *b, *c;
    size_t n;
    snprintf(p, sizeof p, TEST_DIR "/d%d.%s", seed, ext[i]);
    OK(doc_save(d, p, 80, err, 200));
    b = file_read(p, &n);
    c = xalloc(n + 1);
    for (k = 0; k < (i < 2 ? 500 : 60); k++) {
      size_t m = R(0, 3) ? n : (size_t)R(0, (int)n);
      int j, z = R(1, 6);
      Doc *e;
      memcpy(c, b, n);
      for (j = 0; j < z; j++) c[(size_t)R(0, R(0, 1) ? 400 : (int)n - 1) % n] = (unsigned char)(R(0, 1) ? rn() : R(0, 1) ? 255 : 0);
      {
        unsigned char *x = xalloc(m);
        memcpy(x, c, m);
        e = doc_load(x, m, err, 200);
        free(x);
      }
      if (e) {
        if ((double)e->w * e->h < 1e6) doc_update(e);
        if (sane(e)) {
          OK(!"sane");
          printf("  %s seed %d pass %d: %d\n", ext[i], seed, k, sane(e));
        }
        doc_free(e);
      }
    }
    free(b);
    free(c);
  }
  doc_free(d);
  OK(1);
}
static void t_color(void) {
  static const char *const ext[] = { "bph", "png", "tif", "psd" };
  Doc *d = doc_new(96, 72, 0x336699, 0);
  char path[sizeof(TEST_DIR) + 32], err[200];
  for (int mode = 1; mode <= 2; mode++) {
    doc_mode(d, mode);
    doc_commit(d, "mode");
    OK(d->deep == mode && d->l[0].px.ex);
    OK(doc_undo(d) && d->deep == mode - 1);
    OK(doc_redo(d) && d->deep == mode);
    for (int i = 0; i < 4; i++) {
      snprintf(path, sizeof path, TEST_DIR "/color%d.%s", mode, ext[i]);
      int saved = doc_export(d, path, 95, 0, i == 1 ? PF_P3 : PF_SRGB, err, sizeof err);
      Doc *e = saved ? doc_open(path, err, sizeof err) : NULL;
      OK(e && e->w == d->w && e->h == d->h);
      if (e) {
        OK(e->deep == (mode == 2 && i == 1 ? 0 : mode));
        OK(nearc(at(e, 12, 12), at(d, 12, 12), 4));
        doc_free(e);
      } else printf("%s: %s\n", path, err);
    }
  }
  doc_free(d);
}
int main(int c, char **v) {
  const char *t = c > 1 ? v[1] : "";
  int n = c > 2 ? atoi(v[2]) : 0;
  if (!strcmp(t, "color")) t_color();
  else if (!strcmp(t, "comp")) t_comp();
  else if (!strcmp(t, "sel")) t_sel();
  else if (!strcmp(t, "tools")) t_tools();
  else if (!strcmp(t, "files")) t_files();
  else if (!strcmp(t, "vector")) t_vector();
  else if (!strcmp(t, "random")) t_random(n);
  else if (!strcmp(t, "damage")) t_damage(n);
  else return 2;
  printf("%-6s %d: %d checks, %d failed\n", t, n, checks, bad);
  return bad != 0;
}
