/*
 * bPre
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - `make test`: the engine with the address and undefined behaviour sanitizers.
 */
#include "pre.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int fails, checks;
#define OK(c) do { checks++; if (!(c)) { fails++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static unsigned rnd_ = 1;
static unsigned rnd(unsigned n) {
  rnd_ = rnd_ * 1103515245u + 12345u;
  return (rnd_ >> 12) % n;
}
static char *all(const Body *b) {
  return body_text(b, (Pos) {
    0, 0
  }, body_end(b));
}
static int is(const Body *b, const char *s) {
  char *t = all(b);
  int r = !strcmp(t, s);
  if (!r) printf("  got \"%s\"\n", t);
  free(t);
  return r;
}
static int same(const State *a, const State *b, int i) {
  uint8_t *p = slide_pixels(a, i, 480, 270, 0), *q = slide_pixels(b, i, 480, 270, 0);
  int k, r = 1;
  for (k = 0; k < 480 * 270 * 4 && r; k++) r = abs(p[k] - q[k]) < 24;
  free(p);
  free(q);
  return r;
}
static Deck *again(const Deck *d) {
  Buf b = {0};
  char e[300] = "";
  Deck *q;
  pptx_write(d, &b);
  q = pptx_read((unsigned char *)b.p, b.n, e, sizeof e);
  if (!q) printf("  %s\n", e);
  free(b.p);
  return q;
}

static void texts(void) {
  Deck *d = deck_new();
  Shape *s;
  Fmt f = fmt_none();
  PFmt p;
  int id;
  Pos a, b;
  ed_insert(d, shape_make(K_SHAPE, G_ROUND, 100, 100, 300, 200));
  OK(d->nsel == 1);
  id = d->sel[0];
  ed_edit(d, id, 0, 0, 1);
  ed_text(d, "Hello world");
  ed_enter(d);
  ed_text(d, "二行目");
  s = shape_find(slide_cur(d), id);
  OK(is(&s->b, "Hello world\n二行目"));
  word_at(&s->b, (Pos) {
    0, 7
  }, &a, &b);
  OK(a.o == 6 && b.o == 11);
  d->anc = a;
  d->car = b;
  f.b = T_ON;
  f.color = 0xFF0000;
  ed_fmt(d, &f, F_B | F_COLOR);
  OK(cur_fmt(d).b == T_ON && cur_fmt(d).color == 0xFF0000);
  ed_text(d, "bPre");
  s = shape_find(slide_cur(d), id);
  OK(is(&s->b, "Hello bPre\n二行目"));
  OK(fmt_get(s->b.p[0].t[7].f)->b == T_ON);
  memset(&p, 0, sizeof p);
  p.align = AL_RIGHT;
  ed_pfmt(d, &p, P_ALIGN);
  OK(cur_pfmt(d).align == AL_RIGHT);
  d->car = d->anc = (Pos) {
    1, 0
  };
  ed_erase(d, -1);
  s = shape_find(slide_cur(d), id);
  OK(is(&s->b, "Hello bPre二行目"));
  OK(deck_undo(d));
  s = shape_find(slide_cur(d), id);
  OK(is(&s->b, "Hello bPre\n二行目"));
  OK(deck_redo(d));
  OK(deck_dirty(d));
  while (deck_undo(d)) {} OK(slide_cur(d)->n < 3 && !deck_dirty(d));
  while (deck_redo(d)) {} OK(is(&shape_find(slide_cur(d), id)->b, "Hello bPre二行目"));
  ed_edit(d, id, 0, 0, 0);
  d->car = d->anc = (Pos) {
    0, 2
  };
  {
    Ch t[3] = { {'A', 0}, {'\n', 0}, {'B', 0} };
    ed_put(d, t, 3);
  }
  OK(is(&shape_find(slide_cur(d), id)->b, "HeA\nBllo bPre二行目"));
  OK(ed_replace_all(d, "LLO", "LLO!", 1) == 1);
  OK(is(&shape_find(slide_cur(d), id)->b, "HeA\nBLLO! bPre二行目"));
  OK(deck_find(d, "二行", 0, 0));
  OK(!deck_find(d, "ない", 0, 0));
  ed_edit(d, -1, 0, 0, 0);
  ed_text(d, "ノート");
  OK(is(&slide_cur(d)->notes, "ノート"));
  deck_free(d);
}
static void shapes(void) {
  Deck *d = deck_new();
  Rect r = { 0, 0, 0, 0 };
  int a, b, k, x;
  Clip *c;
  Slide *s;
  ed_insert(d, shape_make(K_SHAPE, G_RECT, 100, 100, 100, 50));
  a = d->sel[0];
  ed_insert(d, shape_make(K_SHAPE, G_ELLIPSE, 300, 200, 100, 50));
  b = d->sel[0];
  {
    Shape l = shape_make(K_LINE, geo_find("straightConnector1"), 0, 0, 10, 10);
    l.c0 = a;
    l.s0 = 3;
    l.c1 = b;
    l.s1 = 1;
    ed_insert(d, l);
    x = d->sel[0];
    slide_glue(slide_w(d, 0));
  }
  OK(fabsf(shape_find(slide_cur(d), x)->x - 200) < .1f && fabsf(shape_find(slide_cur(d), x)->w - 100) < .1f);
  sel_clear(d);
  sel_add(d, a, 0);
  ed_move(d, 10, 5, 0);
  s = slide_cur(d);
  OK(shape_find(s, a)->x == 110 && fabsf(shape_find(s, x)->x - 210) < .1f);
  sel_add(d, b, 0);
  ed_align(d, AR_TOP);
  s = slide_cur(d);
  OK(shape_find(s, a)->y == shape_find(s, b)->y);
  ed_group(d);
  s = slide_cur(d);
  OK(shape_find(s, a)->grp && shape_find(s, a)->grp == shape_find(s, b)->grp);
  sel_clear(d);
  sel_add(d, b, 0);
  OK(d->nsel == 2 && sel_box(d, &r) && fabsf(r.w - 290) < .5f);
  {
    Slide *from = slide_cur(d);
    Rect t = r;
    from->ref++;
    deck_begin(d, 0);
    t.w *= 2;
    ed_resize(d, from, r, t);
    OK(fabsf(shape_find(slide_cur(d), a)->w - 200) < .5f);
    slide_unref(from);
  }
  ed_rotate(d, 90);
  ed_flip(d, 0);
  ed_order(d, Z_BACK);
  OK(shape_index(slide_cur(d), a) == 0);
  c = clip_copy(d);
  k = slide_cur(d)->n;
  ed_paste(d, c, 10);
  OK(slide_cur(d)->n == k + 2 && d->nsel == 2);
  clip_free(c);
  ed_ungroup(d);
  ed_delete_sel(d);
  OK(slide_cur(d)->n == k);
  sel_clear(d);
  sel_add(d, a, 0);
  ed_delete_sel(d);
  s = slide_cur(d);
  OK(!shape_find(s, b) && shape_find(s, x)->c0 == 0);
  while (deck_undo(d)) {} while (deck_redo(d)) {} ed_slide_dup(d);
  OK(d->s.n == 2 && d->s.cur == 1);
  ed_slide_add(d, 2, 1);
  ed_slide_move(d, 2, 0);
  OK(d->s.n == 3);
  d->s.cur = 0;
  ed_slide_del(d);
  OK(d->s.n == 2);
  for (k = 0; k < ntheme; k++) {
    deck_begin(d, 0);
    deck_theme(d, k);
  }
  deck_begin(d, 0);
  deck_size(d, 720, 540);
  OK(d->s.w == 720);
  deck_free(d);
}
static void tables(void) {
  Deck *d = deck_new();
  Shape q = shape_make(K_TABLE, G_RECT, 50, 50, 600, 120);
  int id;
  Table *t;
  q.tb = table_new(3, 3, 600, 40);
  ed_insert(d, q);
  id = d->sel[0];
  ed_edit(d, id, 0, 0, 0);
  ed_text(d, "左上");
#define T_ (t = shape_find(slide_cur(d), id)->tb)
  OK(ed_table(d, TB_ROW_BELOW));
  OK(T_->rows == 4);
  OK(ed_table(d, TB_COL_RIGHT));
  OK(T_->cols == 4);
  d->er = d->ec = 0;
  OK(ed_table(d, TB_MERGE_RIGHT));
  OK(T_ && CELL(t, 0, 0).cs == 2);
  OK(ed_table(d, TB_MERGE_DOWN));
  OK(T_ && CELL(t, 0, 0).rs == 2);
  {
    Deck *e = again(d);
    OK(e && e->s.n == 1);
    if (e) {
      Slide *s = e->s.s[0];
      int i, f = 0;
      for (i = 0; i < s->n; i++) if (s->s[i].tb) f = CELL(s->s[i].tb, 0, 0).cs == 2 && CELL(s->s[i].tb, 0, 0).rs == 2;
      OK(f);
      deck_free(e);
    }
  }
  OK(ed_table(d, TB_SPLIT));
  OK(T_ && CELL(t, 0, 0).cs == 1 && is(&CELL(t, 0, 0).b, "左上"));
  OK(ed_table(d, TB_DEL_ROW));
  OK(ed_table(d, TB_DEL_COL));
  OK(T_->rows == 3 && T_->cols == 3);
  for (int i = 0; i < 12; i++) ed_tab_cell(d, 1);
  OK(T_->rows >= 3);
  ed_cell_fill(d, 0x123456);
  deck_free(d);
  {
    Chart *k = chart_new(CH_COL, 1, 1), *c = chart_from_tsv("\tA\tB\n一月\t1\t2.5\n二月\t\t-4\n", k);
    char *s;
    OK(c && c->ns == 2 && c->nc == 2);
    if (c) {
      OK(isnan(c->v[1]) && c->v[3] == -4);
      s = chart_tsv(c);
      OK(strstr(s, "二月") != NULL);
      free(s);
      chart_free(c);
    }
    chart_free(k);
  }
}
static void anims(void) {
  Deck *d = deck_new();
  Slide *s;
  int id;
  AState a;
  ed_insert(d, shape_make(K_SHAPE, G_RECT, 10, 10, 50, 50));
  id = d->sel[0];
  ed_anim(d, AN_ENTR, FX_FADE, 0);
  ed_anim(d, AN_EXIT, FX_FLY, 0);
  s = slide_cur(d);
  OK(anim_steps(s) == 2);
  a = anim_state(s, id, 0, -1, 0, 0);
  OK(!a.vis);
  a = anim_state(s, id, 0, -1, 1, 100);
  OK(a.vis && a.al == 1);
  a = anim_state(s, id, 0, -1, 2, 100);
  OK(!a.vis);
  {
    Deck *q = again(d);
    OK(q && q->s.s[0]->na == 2 && q->s.s[0]->an[1].cls == AN_EXIT && q->s.s[0]->an[1].fx == FX_FLY);
    if (q) deck_free(q);
  }
  ed_anim(d, -1, 0, 0);
  OK(slide_cur(d)->na == 0);
  deck_free(d);
}
static void files(const char *dir) {
  char p[600], e[300] = "", *o;
  Deck *d = deck_sample(), *q;
  int i;
  Buf b = {0};
  static const char *const ext[] = { "pptx", "pdf", "png", "txt" };
  OK(deck_sample != NULL && d->s.n == 7);
  for (i = 0; i < 4; i++) {
    snprintf(p, sizeof p, "%s/サンプル.%s", dir, ext[i]);
    OK(deck_save(d, p, e, sizeof e));
  }
  snprintf(p, sizeof p, "%s/サンプル.pptx", dir);
  q = deck_open(p, e, sizeof e);
  OK(q != NULL);
  if (q) {
    OK(!*q->lost && q->s.n == d->s.n && q->s.nlay == d->s.nlay);
    for (i = 0; i < d->s.n; i++) {
      const Slide *x = d->s.s[i], *y = q->s.s[i];
      OK(x->n == y->n && x->na == y->na && x->tr.type == y->tr.type && x->tr.dir == y->tr.dir && body_len(&x->notes) == body_len(&y->notes));
      OK(same(&d->s, &q->s, i));
    }
    deck_free(q);
  }
  OK(!deck_open("/nonexistent.pptx", e, sizeof e) && *e);
  pdf_write(d, 1, &b);
  OK(b.n > 5000 && !memcmp(b.p, "%PDF", 4));
  free(b.p);
  o = deck_outline(d);
  OK(strstr(o, "Today") != NULL);
  q = text_read(o);
  OK(q && q->s.n == d->s.n);
  if (q) deck_free(q);
  free(o);
  deck_free(d);
  d = deck_new();
  for (i = 0; i < ngeo; i++) {
    Shape a = shape_make(geos[i].group == 'l' ? K_LINE : K_SHAPE, i, (float)(i % 14) * 65 + 10, (float)(i / 14) * 55 + 5, 55, 45);
    shape_label(&a, "あ");
    a.rot = (float)(i % 5) * 10;
    a.fh = i % 3 == 1;
    ed_insert(d, a);
  }
  q = again(d);
  OK(q != NULL);
  if (q) {
    OK(q->s.s[0]->n == d->s.s[0]->n);
    OK(same(&d->s, &q->s, 0));
    deck_free(q);
  }
  deck_free(d);
}
static void broken(void) {                                                       /* damaged files must fail or load, never crash */
  Deck *d = deck_sample(), *q;
  Buf b = {0};
  int i, k, ok = 0;
  char e[300];
  uint8_t *px;
  zip_store = 1;
  pptx_write(d, &b);
  zip_store = 0;
  deck_free(d);
  for (i = 0; i < 260; i++) {
    size_t n = b.n;
    unsigned char *p = xdup(b.p, b.n);
    int m = 1 + (int)rnd(12);
    if (i % 10 == 0) n = rnd((unsigned)b.n);
    else for (k = 0; k < m; k++) {
        size_t at = rnd((unsigned)n - 8);
        if (rnd(3)) {
          while (at < n - 8 && !(p[at] >= '0' && p[at] <= '9')) at++;
          p[at] = (unsigned char)"0987-e.\""[rnd(8)];
        }
        else if (rnd(2)) p[at] = (unsigned char)rnd(256);
        else memmove(p + at, p + rnd((unsigned)n - 8), 8);
      }
    q = pptx_read(p, n, e, sizeof e);
    if (q) {
      ok++;
      if (i % 8 == 1 && q->s.n) {
        px = slide_pixels(&q->s, (int)rnd((unsigned)q->s.n), 160, 90, 0);
        free(px);
        Buf w = {0};
        pptx_write(q, &w);
        free(w.p);
      }
      deck_free(q);
    }
    free(p);
  }
  OK(ok > 20);
  free(b.p);
  printf("  %d of 260 damaged files could be read\n", ok);
}
static void monkey(void) {                                                       /* random editing, undo and redo */
  Deck *d = deck_sample();
  int i, k;
  for (i = 0; i < 4000; i++) {
    Slide *s = slide_cur(d);
    Fmt f = fmt_none();
    PFmt p;
    memset(&p, 0, sizeof p);
    switch (rnd(24)) {
    case 0:
      ed_slide_add(d, (int)rnd((unsigned)d->s.n + 1), (int)rnd(NLAY));
      break;
    case 1:
      if (d->s.n > 1) ed_slide_del(d);
      break;
    case 2:
      ed_slide_dup(d);
      break;
    case 3:
      ed_slide_move(d, d->s.cur, (int)rnd((unsigned)d->s.n + 1));
      break;
    case 4:
      d->s.cur = (int)rnd((unsigned)d->s.n);
      sel_clear(d);
      break;
    case 5:
    case 6:
    case 7:
      if (s->n) {
        sel_add(d, s->s[rnd((unsigned)s->n)].id, 1);
      }
      break;
    case 8:
      if (s->n) {
        Shape *a = &s->s[rnd((unsigned)s->n)];
        if (a->kind == K_SHAPE) ed_edit(d, a->id, 0, 0, 1);
        else if (a->tb) ed_edit(d, a->id, 0, 0, 0);
      }
      break;
    case 9:
      ed_text(d, "あa b\nc");
      break;
    case 10:
      ed_erase(d, rnd(2) ? 1 : -1);
      break;
    case 11:
      ed_enter(d);
      break;
    case 12:
      f.size = (uint16_t)(80 + rnd(400));
      ed_fmt(d, &f, F_SIZE);
      break;
    case 13:
      p.lvl = rnd(2) ? 1 : -1;
      ed_pfmt(d, &p, P_LVL);
      break;
    case 14:
      ed_table(d, (int)rnd(9));
      break;
    case 15:
      ed_move(d, 5, -3, (int)rnd(3));
      break;
    case 16:
      ed_group(d);
      break;
    case 17:
      ed_ungroup(d);
      break;
    case 18:
      ed_anim(d, (int)rnd(4) - 1, (int)rnd(FX_COUNT), (int)rnd(2));
      break;
    case 19:
      ed_delete_sel(d);
      break;
    case 20: {
      Clip *c = clip_copy(d);
      ed_paste(d, c, 9);
      clip_free(c);
      break;
    }
    case 21:
      for (k = (int)rnd(6); k--;) deck_undo(d);
      break;
    case 22:
      for (k = (int)rnd(6); k--;) deck_redo(d);
      break;
    case 23:
      ed_insert(d, shape_make(K_SHAPE, (int)rnd((unsigned)ngeo), 50, 50, 90, 60));
      break;
    }
    if (d->s.n > 30) while (d->s.n > 8) ed_slide_del(d);
    if (i % 200 == 0) {
      uint8_t *px = slide_pixels(&d->s, d->s.cur, 160, 90, 0);
      free(px);
    }
    if (i % 800 == 799) {
      Deck *q = again(d);
      OK(q && q->s.n == d->s.n);
      if (q) deck_free(q);
    }
    if (!d->s.n || d->s.cur < 0 || d->s.cur >= d->s.n) {
      OK(0);
      break;
    }
  }
  OK(i == 4000);
  deck_free(d);
}
int main(int c, char **v) {
  texts();
  shapes();
  tables();
  anims();
  files(c > 1 ? v[1] : ".");
  broken();
  monkey();
  printf("%d checks, %d failed\n", checks, fails);
  return fails != 0;
}
