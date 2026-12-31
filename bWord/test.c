/*
 * bWord
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - engine tests: editing, tables, layout, round trips, damaged input.   make test
 */
#include "word.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir(p, m) _mkdir(p)
#else
#include <sys/stat.h>
#endif

static int bad, checks;
#define OK(c) do { checks++; if (!(c)) { bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { char *a_ = (a); const char *b_ = (b); checks++; if (strcmp(a_, b_)) { bad++; printf("FAIL %s:%d\n  got  [%s]\n  want [%s]\n", __FILE__, __LINE__, a_, b_); } free(a_); } while (0)
static void at(Doc *d, int p, int o) {
  set_caret(d, (Pos) {
    p, o
  }, 0);
}
static void sel(Doc *d, int p, int o, int q, int r) {
  at(d, p, o);
  set_caret(d, (Pos) {
    q, r
  }, 1);
}

/* Everything the other modules rely on. */
static int sane(Doc *d) {
  int i, r, c, k;
  Layout *L;
  if (d->s.n < 1 || d->s.p[d->s.n - 1]->tbl) return 1;
  if (d->s.car.p >= d->s.n || d->s.car.o > d->s.p[d->s.car.p]->n || d->s.anc.p >= d->s.n || d->s.anc.o > d->s.p[d->s.anc.p]->n) return 2;
  for (k = 0; k < d->s.ntb; k++) {
    const Table *t = d->s.tb[k];
    int *own = xalloc(sizeof(int) * (size_t)(t->rows * t->cols)), rr, cc;
    for (i = 0; i < d->s.n && d->s.p[i]->tbl != t->id; i++) {}
    for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
        const Cell *e = &CELL(t, r, c);
        int n = 0;
        while (i < d->s.n && d->s.p[i]->tbl == t->id && d->s.p[i]->row == r && d->s.p[i]->col == c) {
          i++;
          n++;
        }
        if (!!n != !!e->cs) {
          free(own);
          return 3;
        }
        if (e->cs) {
          if (r + e->rs > t->rows || c + e->cs > t->cols) {
            free(own);
            return 4;
          }
          for (rr = r; rr < r + e->rs; rr++) for (cc = c; cc < c + e->cs; cc++) own[rr * t->cols + cc]++;
        }
      }
    for (r = 0; r < t->rows * t->cols; r++) if (own[r] != 1) {
        free(own);
        return 5;
      }
    free(own);
    for (; i < d->s.n; i++) if (d->s.p[i]->tbl == t->id) return 6;
  }
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->tbl && !tbl_find(d, d->s.p[i]->tbl)) return 7;
  L = doc_layout(d);
  int *seen = xalloc(sizeof(int) * (size_t)d->s.n), err = 0;
  for (i = 0; i < L->nv; i++) if (!L->v[i].rep) {
      const PLine *l = vline(d, &L->v[i]);
      if (l->a != seen[L->v[i].p] || l->b < l->a) err = 8;                  /* every character is on exactly one line */
      seen[L->v[i].p] = l->b;
      if (!isfinite(L->v[i].y) || L->v[i].page < 0 || L->v[i].page >= L->npages) err = 9;
    }
  for (i = 0; i < d->s.n; i++) if (seen[i] != d->s.p[i]->n) err = 10;
  free(seen);
  return err;
}

static void t_edit(void) {
  Doc *d = doc_new();
  Pos a, b;
  Stats st;
  CharFmt f;
  int i;
  ed_text(d, "Hello world\nこんにちは世界");
  EQ(doc_text(d), "Hello world\nこんにちは世界");
  OK(d->s.n == 2);
  sel(d, 0, 5, 1, 5);
  ed_type(d, '-');
  EQ(doc_text(d), "Hello-世界");
  doc_undo(d);
  EQ(doc_text(d), "Hello world\nこんにちは世界");
  doc_redo(d);
  EQ(doc_text(d), "Hello-世界");
  doc_undo(d);
  at(d, 0, 0);
  for (i = 0; i < 5; i++) ed_type(d, 'x');
  EQ(doc_text(d), "xxxxxHello world\nこんにちは世界");
  doc_undo(d);
  EQ(doc_text(d), "Hello world\nこんにちは世界");
  at(d, 1, 0);
  ed_backspace(d);
  EQ(doc_text(d), "Hello worldこんにちは世界");
  ed_enter(d);
  EQ(doc_text(d), "Hello world\nこんにちは世界");
  at(d, 0, 11);
  ed_delete(d);
  EQ(doc_text(d), "Hello worldこんにちは世界");
  doc_undo(d);
  sel(d, 0, 0, 0, 5);
  f = cur_fmt(d);
  f.b = 1;
  ed_char_fmt(d, &f, CF_B);
  OK(fmt_get(d->s.p[0]->t[0].f)->b && !fmt_get(d->s.p[0]->t[5].f)->b);
  at(d, 0, 11);
  f = cur_fmt(d);
  f.i = 1;
  ed_char_fmt(d, &f, CF_I);
  ed_type(d, '!');
  OK(fmt_get(d->s.p[0]->t[11].f)->i);
  OK(find_next(d, "WORLD", 1, (Pos) {
    0, 0
  }, 0, &a, &b) && a.o == 6 && b.o == 11);
  OK(!find_next(d, "WORLD", 0, (Pos) {
    0, 0
  }, 0, &a, &b));
  OK(find_next(d, "世界", 0, (Pos) {
    0, 0
  }, 0, &a, &b) && a.p == 1);
  OK(find_next(d, "Hello", 0, (Pos) {
    1, 0
  }, 1, &a, &b) && a.p == 0);
  OK(ed_replace_all(d, "l", "LL", 0) == 3);
  EQ(doc_text(d), "HeLLLLo worLLd!\nこんにちは世界");
  doc_undo(d);
  doc_stats(d, &st);
  OK(st.chars == 19 && st.words == 9 && st.paras == 2);
  word_at(d, (Pos) {
    1, 5
  }, &a, &b);
  OK(a.o == 5 && b.o == 7);
  /* lists */
  sel(d, 0, 0, 1, 3);
  ed_list(d, LS_NUMBER);
  doc_layout(d);
  OK(!strcmp(d->L->label[0], "1.") && !strcmp(d->L->label[1], "2."));
  at(d, 1, 0);
  ed_indent(d, 1);
  doc_layout(d);
  OK(!strcmp(d->L->label[1], "a."));
  ed_list(d, LS_NUMBER);
  OK(!d->s.p[1]->pf.list && !d->s.p[1]->pf.left);
  at(d, 1, 7);
  ed_list(d, LS_BULLET);
  ed_enter(d);
  OK(d->s.p[2]->pf.list == LS_BULLET);
  ed_enter(d);
  OK(d->s.n == 3 && !d->s.p[2]->pf.list);
  /* styles */
  at(d, 0, 0);
  ed_style(d, ST_H1);
  OK(d->s.p[0]->pf.style == ST_H1 && fmt_get(d->s.p[0]->t[0].f)->b);
  sel(d, 0, 0, 0, 12);
  f = cur_fmt(d);
  f.color = 0xFF0000;
  ed_char_fmt(d, &f, CF_COLOR);
  ed_style_from_sel(d, ST_H1);
  OK(d->s.st[ST_H1].cf.color == 0xFF0000);
  at(d, 0, 12);
  ed_enter(d);
  OK(d->s.p[1]->pf.style == ST_NORMAL);
  OK(sane(d) == 0);
  /* copy and paste */
  sel(d, 0, 6, 2, 2);
  Frag *g = frag_copy(d);
  at(d, 3, 0);
  ed_paste(d, g);
  frag_free(g);
  OK(sane(d) == 0);
  EQ(doc_text(d), "Hello world!\n\nこんにちは世界\nworld!\n\nこん");
  while (doc_undo(d)) {} EQ(doc_text(d), "");
  OK(!doc_dirty(d));
  while (doc_redo(d)) {} OK(doc_dirty(d));
  /* a footnote copied is a new footnote */
  at(d, 0, 5);
  ed_object(d, K_NOTE, note_add("注"));
  sel(d, 0, 4, 0, 7);
  g = frag_copy(d);
  at(d, 0, 0);
  ed_paste(d, g);
  frag_free(g);
  OK(fmt_get(d->s.p[0]->t[1].f)->kind == K_NOTE && fmt_get(d->s.p[0]->t[1].f)->obj != fmt_get(d->s.p[0]->t[8].f)->obj);
  doc_layout(d);
  OK(d->L->nnt == 2);
  doc_free(d);
}
static void t_table(void) {
  Doc *d = doc_new();
  int i, r0, c0, r1, c1;
  char s[8];
  ed_text(d, "before\nafter");
  at(d, 1, 0);
  ed_table(d, 3, 3);
  OK(sane(d) == 0 && d->s.n == 11);
  for (i = 0; i < 9; i++) {
    snprintf(s, sizeof s, "%c", 'A' + i);
    at(d, 1 + i, 0);
    ed_text(d, s);
  }
  EQ(doc_text(d), "before\nA\tB\tC\nD\tE\tF\nG\tH\tI\nafter");
  at(d, 5, 0);
  ed_table_op(d, TB_ROW_ABOVE);
  OK(sane(d) == 0);
  EQ(doc_text(d), "before\nA\tB\tC\n\t\t\nD\tE\tF\nG\tH\tI\nafter");
  doc_undo(d);
  at(d, 5, 0);
  ed_table_op(d, TB_COL_RIGHT);
  OK(sane(d) == 0);
  EQ(doc_text(d), "before\nA\tB\t\tC\nD\tE\t\tF\nG\tH\t\tI\nafter");
  doc_undo(d);
  sel(d, 1, 0, 5, 1);
  OK(sel_cells(d, &r0, &c0, &r1, &c1) && r1 == 1 && c1 == 1);
  OK(ed_table_op(d, TB_MERGE));
  OK(sane(d) == 0);
  {
    Table *t = d->s.tb[0];
    OK(CELL(t, 0, 0).cs == 2 && CELL(t, 0, 0).rs == 2);
  }
  at(d, tbl_first(d, d->s.tb[0]->id, 1, 2), 0);
  ed_table_op(d, TB_ROW_ABOVE);
  OK(sane(d) == 0 && CELL(d->s.tb[0], 0, 0).rs == 3);
  doc_undo(d);
  at(d, tbl_first(d, d->s.tb[0]->id, 0, 2), 0);
  OK(ed_table_op(d, TB_DEL_ROW));
  OK(sane(d) == 0 && d->s.tb[0]->rows == 2 && CELL(d->s.tb[0], 0, 0).cs == 2);
  doc_undo(d);
  at(d, 1, 0);
  ed_table_op(d, TB_SPLIT);
  OK(sane(d) == 0 && CELL(d->s.tb[0], 0, 0).cs == 1);
  at(d, 0, 0);
  set_caret(d, (Pos) {
    d->s.n - 1, 2
  }, 1);
  ed_delete(d);
  EQ(doc_text(d), "ter");
  OK(d->s.ntb == 0 && sane(d) == 0);
  doc_undo(d);
  OK(d->s.ntb == 1 && sane(d) == 0);
  i = tbl_last(d, d->s.tb[0]->id);
  at(d, i, 0);
  ed_tab_cell(d, 1);
  OK(d->s.tb[0]->rows == 4 && sane(d) == 0);
  sel(d, 0, 0, d->s.n - 1, 5);
  Frag *g = frag_copy(d);
  OK(g->ntb == 1);
  at(d, d->s.n - 1, 5);
  ed_paste(d, g);
  OK(d->s.ntb == 2 && sane(d) == 0);
  at(d, 2, 0);
  ed_paste(d, g);
  OK(sane(d) == 0);
  frag_free(g);
  ed_table_op(d, TB_DEL);
  OK(d->s.ntb == 1 && sane(d) == 0);
  doc_free(d);
}
static void t_layout(void) {
  Doc *d = doc_new();
  Layout *L;
  int i, aff = 0, pg, p2;
  float x, y, h, goal = -1;
  Pos p;
  for (i = 0; i < 120; i++) ed_text(d, "吾輩は猫である。名前はまだ無い。どこで生れたかとんと見当がつかぬ。何でも薄暗いじめじめした所でニャーニャー泣いていた事だけは記憶している。\n");
  L = doc_layout(d);
  OK(L->npages > 5 && sane(d) == 0);
  for (i = 0; i < L->nv; i++) {
    const VLine *v = &L->v[i];
    const PLine *l = vline(d, v);
    const Para *q = d->s.p[v->p];
    int hang = l->b > l->a && (q->t[l->b - 1].c == 0x3001 || q->t[l->b - 1].c == 0x3002);         /* may stand in the margin */
    OK(v->y + l->h <= L->mt + L->th + .2f);
    OK(l->x + l->w <= L->tw + (hang ? 11 : .1f) || l->b - l->a < 2);
    if (l->a) OK(q->t[l->a].c != 0x3002 && q->t[l->a].c != 0x3001 && q->t[l->a].c != 0x30FC);
    if (l->gaps) {
      float *xs = line_xs(q, l);
      OK(fabsf(xs[l->b - l->a] - L->tw) < (hang ? 11 : 1));
    }
  }
  for (i = 0; i < 200; i++) {                                               /* a click lands where the caret is drawn */
    p = (Pos) {
      i * 7 % 120, i * 13 % 60
    };
    caret_rect(d, p, 0, &pg, &x, &y, &h);
    Pos q = hit_test(d, pg, x + .05f, y + h / 2, &aff);
    OK(!pos_cmp(p, q));
  }
  at(d, 0, 0);
  p = (Pos) {
    0, 0
  };
  aff = 0;
  for (i = 0; i < L->nv + 5; i++) {
    Pos q = move_vert(d, p, 1, &goal, &aff);
    if (!pos_cmp(p, q)) break;
    p = q;
  }
  OK(p.p == d->s.n - 1 && i >= L->nv - 1);
  at(d, 0, 0);
  ed_style(d, ST_H1);
  at(d, 50, 0);
  ed_style(d, ST_H2);
  at(d, 1, 0);
  ed_toc(d);
  L = doc_layout(d);
  OK(d->s.p[1]->pf.style == ST_TOC1 && d->s.p[2]->pf.style == ST_TOC2 && sane(d) == 0);
  caret_rect(d, (Pos) {
    52, 0
  }, 0, &p2, &x, &y, &h);
  {
    char s[16];
    int k = d->s.p[2]->n;
    snprintf(s, sizeof s, "%d", p2 + 1);
    OK(d->s.p[2]->t[k - 1].c == (uint32_t)s[strlen(s) - 1]);
  }
  ed_toc(d);
  OK(d->s.p[1]->pf.style == ST_TOC1 && d->s.p[3]->pf.style != ST_TOC2);
  at(d, 60, 3);
  for (i = 0; i < 12; i++) ed_object(d, K_NOTE, note_add("脚注の本文です。ページの下に置かれます。"));
  L = doc_layout(d);
  OK(L->nnt == 12 && sane(d) == 0);
  for (i = 0; i < L->nnt; i++) OK(L->nt[i].no == i + 1 && L->nt[i].y + L->nt[i].h <= L->mt + L->th + .5f);
  doc_free(d);
  d = doc_new();
  ed_table(d, 60, 3);
  at(d, 0, 0);
  ed_table_op(d, TB_HEADER);
  at(d, 4, 0);
  for (i = 0; i < 90; i++) ed_text(d, "長いセル\n");
  L = doc_layout(d);
  OK(L->npages > 3 && sane(d) == 0);
  {
    int rep = 0;
    for (i = 0; i < L->nv; i++) rep += L->v[i].rep;
    OK(rep > 0);
  }
  doc_free(d);
}
static unsigned g_seed;
static int rnd(int n) {
  g_seed = g_seed * 1103515245u + 12345u;
  return n > 0 ? (int)((g_seed >> 12) % (unsigned)n) : 0;
}
/* Line heights as in Word, and that a DOCX keeps them */
static void t_spacing(void) {
  static const struct {
    int rule, line, grid;
    float h;
  } T[] = { {LINE_AUTO, 240, 0, 11.499f}, {LINE_AUTO, 360, 0, 17.2485f}, {LINE_EXACT, 400, 0, 20}, {LINE_LEAST, 480, 0, 24}, {LINE_LEAST, 100, 0, 11.499f},
    {LINE_AUTO, 240, 360, 18}, {LINE_AUTO, 480, 360, 36}, {LINE_EXACT, 400, 360, 20}, {LINE_LEAST, 400, 360, 36} };
  size_t i;
  for (i = 0; i < sizeof T / sizeof *T; i++) {
    Doc *d = doc_new(), *q;
    Buf b = {0};
    CharFmt f = *fmt_get(d->s.p[0]->ef);
    f.font = (uint16_t)str_id("Arial");
    f.hps = 20;
    ed_text(d, "Hxg");
    Para *p = d->s.p[0];
    for (int k = 0; k < p->n; k++) p->t[k].f = fmt_id(&f);
    p->pf.rule = (uint8_t)T[i].rule;
    p->pf.line = T[i].line;
    p->pf.ctx = 1;
    d->s.pg.grid = T[i].grid;
    d->s.rev++;
    Layout *L = doc_layout(d);
    OK(fabsf(vline(d, &L->v[0])->h - T[i].h) < .01f);
    docx_write(d, &b);
    q = docx_read((unsigned char *)b.p, b.n);
    OK(q && q->s.p[0]->pf.rule == T[i].rule && q->s.p[0]->pf.line == T[i].line && q->s.p[0]->pf.ctx && q->s.pg.grid == T[i].grid);
    if (q) doc_free(q);
    b.n = 0;
    rtf_write(d, &b);
    q = rtf_read((unsigned char *)b.p, b.n);
    OK(q && q->s.p[0]->pf.rule == T[i].rule && q->s.p[0]->pf.line == T[i].line);
    if (q) doc_free(q);
    free(b.p);
    doc_free(d);
  }
}
/* Older documents: the paragraph mark after a page break has a line of its own on the new page, spaces give way in
 * paragraphs that are not justified; and files that say nothing about normal text or the page. */
extern int zip_store;
static void t_older(void) {
  int i, k, n[2];
  for (i = 0; i < 2; i++) {
    Doc *d = doc_new();
    d->s.pg.brkmark = i;                                     /* an empty line behind a page break */
    ed_text(d, "a.");
    d->s.p[0]->t[1].c = '\f';                                  /* only files bring one in */
    ed_enter(d);
    ed_text(d, "b");
    n[i] = doc_layout(d)->nv;
    doc_free(d);
  }
  OK(n[1] == n[0] + 1);
  for (i = 0; i < 2; i++) {
    Doc *d = doc_new();
    CharFmt f = *fmt_get(d->s.p[0]->ef);
    f.font = (uint16_t)str_id("Arial");
    ed_text(d, "one two three four five six seven eight nine ten eleven");
    Para *p = d->s.p[0];
    for (k = 0; k < p->n; k++) p->t[k].f = fmt_id(&f);
    p->pf.align = AL_LEFT;
    d->s.pg.r = 1000;
    d->s.rev++;
    const Layout *L = doc_layout(d);
    const PLine *l = vline(d, &L->v[0]);
    d->s.pg.r = d->s.pg.w - d->s.pg.l - (int)(l->w * 20) + 60;            /* 3 pt too narrow for the text */
    d->s.pg.press = i;
    d->s.pg.outdent = 1;                                     /* a document from before Word 2013 */
    d->s.rev++;
    n[i] = doc_layout(d)->nv;
    doc_free(d);
  }
  OK(n[0] == 2 && n[1] == 1);
  Doc *d = doc_new(), *q;
  Buf b = {0};
  ed_text(d, "text");
  zip_store = 1;
  docx_write(d, &b);
  zip_store = 0;
  doc_free(d);
  static const char *const gone[] = { "<w:pgMar", "w:default=\"1\"", "w:val=\"Normal\"/><w:q", "w:val=\"Normal\"/><w:n" };
  for (i = 0; i < 4; i++) for (size_t o = 0, m = strlen(gone[i]); o + m < b.n; o++) if (!memcmp(b.p + o, gone[i], m)) b.p[o + 3] = 'x';
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q && q->s.pg.l == 1440 && q->s.pg.t == 1440 && q->s.st[ST_NORMAL].pf.align == AL_LEFT && q->s.st[ST_NORMAL].cf.hps == 20);
  if (q) doc_free(q);
  free(b.p);
}
static void t_random(int from, int seeds) {
  int s, k, e = 0;
  Frag *clip = NULL;
  for (s = from; s < from + seeds && !e; s++) {
    Doc *d = doc_new();
    g_seed = (unsigned)s * 7919u;
    int op = 0;
    for (k = 0; k < 160 && !e; k++) {
      Pos a = { rnd(d->s.n), 0 }, b = { rnd(d->s.n), 0 };
      a.o = rnd(d->s.p[a.p]->n + 1);
      b.o = rnd(d->s.p[b.p]->n + 1);
      set_caret(d, a, 0);
      if (rnd(3) == 0) set_caret(d, b, 1);
      CharFmt f = cur_fmt(d);
      ParaFmt p = d->s.p[d->s.car.p]->pf;
      switch (op = rnd(30)) {
      case 26:
      case 27:
        d->track = !d->track;
        break;
      case 28:
        ed_change(d, rnd(2));
        break;
      case 29:
        if (rnd(4) == 0) ed_change_all(d, rnd(2));
        break;
      case 0:
      case 1:
        ed_text(d, "The quick 日本語の文章。\nline");
        break;
      case 2:
        ed_enter(d);
        break;
      case 3:
      case 4:
        ed_backspace(d);
        break;
      case 5:
        ed_delete(d);
        break;
      case 6:
        f.b ^= 1;
        ed_char_fmt(d, &f, CF_B);
        break;
      case 7:
        ed_style(d, rnd(ST_COUNT));
        break;
      case 8:
        ed_list(d, rnd(3));
        break;
      case 9:
        ed_indent(d, rnd(2) ? 1 : -1);
        break;
      case 10:
      case 11:
        ed_table(d, 1 + rnd(4), 1 + rnd(4));
        break;
      case 12:
      case 13:
      case 14:
      case 15:
        ed_table_op(d, rnd(TB_HEADER + 1));
        break;
      case 16:
        ed_table_op(d, TB_MERGE);
        break;
      case 17:
        frag_free(clip);
        clip = frag_copy(d);
        break;
      case 18:
      case 19:
        ed_paste(d, clip);
        break;
      case 20: {
        int n = 1 + rnd(4);
        while (n--) doc_undo(d);
        break;
      }
      case 21:
        doc_redo(d);
        break;
      case 22:
        ed_tab_cell(d, rnd(2) ? 1 : -1);
        break;
      case 23:
        ed_object(d, K_NOTE, note_add("n"));
        break;
      case 24:
        p.align = (uint8_t)rnd(4);
        p.pgbrk = (uint8_t)(rnd(6) == 0);
        ed_para_fmt(d, &p, PF_ALIGN | PF_PGBRK);
        break;
      case 25:
        ed_replace_all(d, "quick", "速い", 0);
        break;
      }
      if ((e = sane(d))) printf("FAIL random seed %d step %d op %d: invariant %d\n", s, k, op, e);
      if (d->s.n > 3000) break;
    }
    checks++;
    if (e) bad++;
    doc_free(d);
  }
  frag_free(clip);
}
static const unsigned char PNG[] = { 0x89,'P','N','G',13,10,26,10,0,0,0,13,'I','H','D','R',0,0,0,1,0,0,0,1,8,2,0,0,0,0x90,0x77,0x53,0xDE,0,0,0,12,'I','D','A','T',8,0xD7,0x63,0xF8,0xCF,0xC0,0,0,3,1,1,0,0x18,0xDD,0x8D,0xB0,0,0,0,0,'I','E','N','D',0xAE,0x42,0x60,0x82 };
Doc *sample(void) {
  Doc *d = doc_new();
  CharFmt f;
  ParaFmt p;
  int i, t;
  d->s.title = str_id("四半期レポート & <概要>");
  ed_text(d, "四半期レポート\nbWord で作成した文書\n概要\nこの文書は、書式・表・脚注・図・リンクを含む見本です。日本語の禁則処理と両端揃えを確認するため、少し長めの文章を置いています。English words are mixed in, so that spacing between scripts can be checked as well.\n太字 斜体 下線 取り消し 赤字 蛍光 H2O x2\nりんご\nみかん\n温州\nぶどう\n手順を開く\n手順を保存する\n売上\n");
  at(d, 0, 0);
  ed_style(d, ST_TITLE);
  at(d, 1, 0);
  ed_style(d, ST_SUBTITLE);
  at(d, 2, 0);
  ed_style(d, ST_H1);
  at(d, 11, 0);
  ed_style(d, ST_H2);
#define FMT(a, b, m, set) sel(d, 4, a, 4, b); f = cur_fmt(d); set; ed_char_fmt(d, &f, m)
  FMT(0, 2, CF_B, f.b = 1);
  FMT(3, 5, CF_I, f.i = 1);
  FMT(6, 8, CF_U, f.u = U_DOUBLE);
  FMT(9, 13, CF_S, f.s = 1);
  FMT(14, 16, CF_COLOR, f.color = 0xD02020);
  FMT(17, 19, CF_HILITE, f.hilite = 0xFFF200);
  FMT(21, 22, CF_VA, f.va = VA_SUB);
  FMT(25, 26, CF_VA, f.va = VA_SUPER);
  sel(d, 5, 0, 8, 1);
  ed_list(d, LS_BULLET);
  at(d, 7, 0);
  ed_indent(d, 1);
  sel(d, 9, 0, 10, 1);
  ed_list(d, LS_NUMBER);
  at(d, 3, 4);
  ed_object(d, K_NOTE, note_add("脚注の例 <1> です。"));
  sel(d, 3, 10, 3, 12);
  ed_link(d, "https://example.com/?a=1&b=2", NULL);
  at(d, 12, 0);
  ed_table(d, 3, 3);
  t = d->s.tb[0]->id;
  {
    static const char *const c[9] = { "品目", "4月", "5月", "りんご", "120", "135", "合計", "255", "" };
    for (i = 0; i < 9; i++) {
      at(d, 12 + i, 0);
      ed_text(d, c[i]);
    }
  }
  at(d, 12, 0);
  ed_table_op(d, TB_HEADER);
  sel(d, 12, 0, 14, 0);
  ed_cell_shade(d, 0xDCEBDD);
  sel(d, 19, 0, 20, 0);
  ed_table_op(d, TB_MERGE);
  (void)t;
  at(d, d->s.n - 1, 0);
  ed_object(d, K_IMAGE, image_add(PNG, sizeof PNG, 90, 60));
  p = d->s.p[d->s.car.p]->pf;
  p.align = AL_CENTER;
  ed_para_fmt(d, &p, PF_ALIGN);
  ed_enter(d);
  ed_text(d, "図 1 赤い四角");
  ed_style(d, ST_CAPTION);
  ed_enter(d);
  ed_text(d, "最後のページ");
  p = d->s.p[d->s.car.p]->pf;
  p.pgbrk = 1;
  ed_para_fmt(d, &p, PF_PGBRK);
  ed_header(d, "{title}", AL_RIGHT, "{page} / {pages}", AL_CENTER);
  return d;
}
static void same_doc(Doc *a, Doc *b, const char *what, int strict) {
  int i, k, diff = 0;
  char *x = doc_text(a), *y = doc_text(b);
  checks++;
  if (strcmp(x, y)) {
    bad++;
    printf("FAIL %s text\n--- in\n%s\n--- out\n%s\n", what, x, y);
  }
  free(x);
  free(y);
  k = sane(b);
  if (k) printf("%s: invariant %d\n", what, k);
  OK(k == 0);
  if (a->s.n != b->s.n) {
    printf("%s: %d / %d paragraphs\n", what, a->s.n, b->s.n);
    bad++;
    return;
  }
  for (i = 0; i < a->s.n; i++) {
    const Para *p = a->s.p[i], *q = b->s.p[i];
    const ParaFmt *f = &p->pf, *g = &q->pf;
#define PC(m) if (f->m != g->m) { diff++; printf("%s: paragraph %d " #m " %d -> %d\n", what, i, (int)f->m, (int)g->m); }
    PC(style) PC(align) PC(list) PC(lvl) PC(pgbrk) if (strict) {
      PC(left) PC(first) PC(right) PC(before) PC(after) PC(line) PC(keep)
    }
    if (p->row != q->row || p->col != q->col || !p->tbl != !q->tbl) {
      diff++;
      printf("%s: paragraph %d cell\n", what, i);
    }
    for (k = 0; k < p->n && k < q->n; k++) {
      CharFmt u = *fmt_get(p->t[k].f), v = *fmt_get(q->t[k].f);
      if (u.kind == K_IMAGE && v.kind == K_IMAGE) {
        Image *m = image_get(u.obj), *n = image_get(v.obj);
        if (m->src != n->src || fabsf(m->w - n->w) > .5f) {
          diff++;
          printf("%s: image\n", what);
        }
      }
      if (u.kind == K_NOTE && v.kind == K_NOTE && strcmp(note_get(u.obj)->text, note_get(v.obj)->text)) {
        diff++;
        printf("%s: note [%s]\n", what, note_get(v.obj)->text);
      }
      u.obj = v.obj = 0;
      if (!strict && u.link) {
        u.u = v.u;
        u.color = v.color;
      }
      if (memcmp(&u, &v, sizeof u)) {
        diff++;
        printf("%s: paragraph %d char %d  b%d/%d i%d/%d u%d/%d s%d/%d va%d/%d k%d/%d hps%d/%d col%x/%x hl%x/%x font %s/%s link %s/%s\n", what, i, k, u.b, v.b, u.i, v.i, u.u, v.u, u.s, v.s, u.va, v.va, u.kind, v.kind, u.hps, v.hps, u.color, v.color, u.hilite, v.hilite, str_get(u.font), str_get(v.font), str_get(u.link), str_get(v.link));
        break;
      }
    }
  }
  if (a->s.ntb == b->s.ntb) for (i = 0; i < a->s.ntb; i++) {
      Table *t = a->s.tb[i], *u = b->s.tb[i];
      for (k = 0; k < t->rows * t->cols; k++) if (memcmp(&t->c[k], &u->c[k], sizeof(Cell))) {
          diff++;
          printf("%s: cell %d  %d,%d,%x / %d,%d,%x\n", what, k, t->c[k].cs, t->c[k].rs, t->c[k].shade, u->c[k].cs, u->c[k].rs, u->c[k].shade);
        }
      OK(t->borders == u->borders);
    }
  OK(a->s.ntb == b->s.ntb);
  OK(diff == 0);
  OK(!*b->lost);
  if (*b->lost) printf("%s: lost %s\n", what, b->lost);
}
static void t_columns(void) {
  Doc *d = doc_new(), *q;
  Layout *L;
  PageSetup g = d->s.pg;
  int i, n1, aff = 0, pg;
  float x, y, h, goal = -1;
  Buf b = {0};
  Pos p;
  for (i = 0; i < 90; i++) {
    char t[80];
    snprintf(t, sizeof t, "%s%d 段組みの確認に使う文章です。", i ? "\n" : "", i);
    ed_text(d, t);
  }
  n1 = doc_layout(d)->npages;
  g.cols = 2;
  g.gap = 425;
  g.sep = 1;
  ed_page(d, &g);
  L = doc_layout(d);
  OK(n1 == 3 && L->cols == 2 && L->npages == 2);
  OK(sane(d) == 0);
  for (i = 1; i < L->nv; i++) {
    const VLine *u = &L->v[i - 1], *v = &L->v[i];
    OK(v->page * 2 + v->col >= u->page * 2 + u->col);
    OK(v->x + vline(d, v)->w < L->ml + (L->cw + L->gap) * (float)v->col + L->cw + 1);
  }
  for (i = 0; i < L->nv && !L->v[i].col; i++) {}                       /* down from the foot of column 1 to the head of column 2, and back */
  p = (Pos) {
    L->v[i - 1].p, 2
  };
  Pos r = move_vert(d, p, 1, &goal, &aff);
  OK(r.p == L->v[i].p && r.o == 2);
  r = move_vert(d, r, -1, &goal, &aff);
  OK(pos_cmp(r, p) == 0);
  p = (Pos) {
    L->v[i].p, 3
  };
  caret_rect(d, p, 0, &pg, &x, &y, &h);
  OK(x > L->ml + L->cw);
  OK(pos_cmp(hit_test(d, pg, x + .1f, y + 2, &aff), p) == 0);
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q && !memcmp(&q->s.pg, &d->s.pg, sizeof q->s.pg) && !*q->lost);
  doc_free(q);
  b.n = 0;
  rtf_write(d, &b);
  q = rtf_read((unsigned char *)b.p, b.n);
  OK(q && !memcmp(&q->s.pg, &d->s.pg, sizeof q->s.pg));
  doc_free(q);
  free(b.p);
  at(d, 1, 3);
  ed_type(d, '\f');
  L = doc_layout(d);
  for (i = 0; i < L->nv && L->v[i].p < 2; i++) {} OK(L->v[i].page == 1 && L->v[i].col == 0);
  at(d, 4, 2);
  ed_object(d, K_NOTE, note_add("段の下の脚注"));
  L = doc_layout(d);
  OK(L->nnt == 1 && L->nt[0].page == 1 && fabsf(L->nt[0].x - L->ml) < .1f);
  at(d, 0, 0);
  ed_table(d, 2, 3);
  L = doc_layout(d);
  OK(L->nb == 6 && L->b[2].x + L->b[2].w < L->ml + L->cw + 12);
  OK(sane(d) == 0);
  g.cols = 99;
  ed_page(d, &g);
  OK(d->s.pg.cols <= 8 && page_colw(&d->s.pg) >= 900);
  doc_undo(d);
  OK(d->s.pg.cols == 2);
  doc_free(d);
}
static void t_comments(void) {
  Doc *d = doc_new(), *q;
  Buf b = {0}, c = {0};
  Pos x, y;
  char who[99], when[64];
  const char *s;
  int id;
  ed_text(d, "一行目の文章\n\n三行目の文章\n最後");
  ed_comment(d, (Pos) {
    0, 3
  }, (Pos) {
    2, 2
  }, "山田 <A>", "2026-01-02T03:04:05Z", "確認 & 修正\n二行目");
  ed_comment(d, (Pos) {
    3, 0
  }, (Pos) {
    3, 2
  }, "B", "", "末尾");
  OK(sane(d) == 0);
  id = comment_at(d, (Pos) {
    0, 4
  }, &x, &y);
  OK(id && pos_cmp(x, (Pos) {
    0, 3
  }) == 0 && pos_cmp(y, (Pos) {
    2, 2
  }) == 0);
  comment_parts(id, who, sizeof who, when, sizeof when, &s);
  OK(!strcmp(who, "山田 <A>") && !strcmp(when, "2026-01-02T03:04:05Z") && !strcmp(s, "確認 & 修正\n二行目"));
  OK(!comment_at(d, (Pos) {
    0, 2
  }, NULL, NULL));
  OK(comment_next(d, (Pos) {
    1, 0
  }, &x) && x.p == 3);
  OK(comment_next(d, (Pos) {
    3, 1
  }, &x) == id && x.p == 0 && x.o == 3);
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q != NULL);
  same_doc(d, q, "comments", 1);
  docx_write(q, &c);
  OK(c.n == b.n && !memcmp(b.p, c.p, b.n));
  doc_free(q);
  free(b.p);
  free(c.p);
  at(d, 2, 2);
  ed_text(d, "X");
  OK(!fmt_get(d->s.p[2]->t[2].f)->cmt);
  at(d, 0, 4);
  ed_text(d, "Y");
  OK(fmt_get(d->s.p[0]->t[4].f)->cmt == id);     /* typing after it is outside, within it inside */
  comment_at(d, (Pos) {
    0, 4
  }, &x, &y);
  ed_comment(d, x, y, "", "", "");
  OK(!comment_at(d, (Pos) {
    0, 4
  }, NULL, NULL) && !comment_at(d, (Pos) {
    2, 1
  }, NULL, NULL));
  doc_undo(d);
  OK(comment_at(d, (Pos) {
    0, 4
  }, NULL, NULL) == id);
  doc_free(d);
}
static void t_changes(int from, int seeds) {
  Doc *d, *q;
  Buf b = {0}, c = {0};
  Pos x, y;
  int s, k;
  char *u, *v;
#define TXT(e) do { u = doc_text(d); checks++; if (strcmp(u, e)) { bad++; printf("FAIL %d [%s] not [%s]\n", __LINE__, u, e); } free(u); } while (0)
  d = doc_new();
  ed_text(d, "abc def\n二行目\n三行目");
  d->track = 1;
  at(d, 0, 3);
  ed_text(d, "XY");
  TXT("abcXY def\n二行目\n三行目");
  ed_backspace(d);
  TXT("abcX def\n二行目\n三行目");
  OK(d->s.p[0]->n == 8);   /* an insertion taken back is gone */
  at(d, 0, 2);
  ed_backspace(d);
  ed_backspace(d);
  TXT("cX def\n二行目\n三行目");
  OK(d->s.p[0]->n == 8 && d->s.car.o == 0);
  at(d, 0, 5);
  ed_delete(d);
  ed_delete(d);
  TXT("cX f\n二行目\n三行目");
  OK(d->s.car.o == 7);
  at(d, 1, 0);
  ed_backspace(d);
  TXT("cX f二行目\n三行目");
  OK(d->s.n == 3);
  at(d, 1, 1);
  ed_enter(d);
  TXT("cX f二\n行目\n三行目");
  OK(sane(d) == 0);
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q && q->track && !*q->lost);
  same_doc(d, q, "changes", 1);
  for (k = 0; k < d->s.n; k++) OK(d->s.p[k]->mark == q->s.p[k]->mark);
  docx_write(q, &c);
  OK(c.n == b.n && !memcmp(b.p, c.p, b.n));
  doc_free(q);
  free(b.p);
  free(c.p);
  OK(change_at(d, (Pos) {
    0, 1
  }, &x, &y) && x.o == 0 && y.o == 2);
  at(d, 0, 1);
  OK(ed_change(d, 0));
  TXT("abcX f二\n行目\n三行目");
  doc_undo(d);
  OK(change_prev(d, (Pos) {
    1, 0
  }, &x) && x.p == 0);
  OK(change_prev(d, (Pos) {
    0, 1
  }, &y) && pos_cmp(y, x) >= 0);
  q = doc_final(d);
  ed_change_all(d, 1);
  u = doc_text(d);
  v = doc_text(q);
  OK(!strcmp(u, v) && !strcmp(u, "cX f二\n行目\n三行目"));
  free(u);
  free(v);
  doc_free(q);
  OK(!change_next(d, (Pos) {
    0, 0
  }, &x));
  doc_undo(d);
  ed_change_all(d, 0);
  TXT("abc def\n二行目\n三行目");
  OK(ed_replace_all(d, "行", "段", 0) == 2);
  TXT("abc def\n二段目\n三段目");
  OK(ed_replace_all(d, "行", "段", 0) == 0);
  ed_change_all(d, 0);
  TXT("abc def\n二行目\n三行目");
  sel(d, 0, 1, 2, 1);
  ed_text(d, "Z");
  TXT("aZ行目");
  sel(d, 0, 0, 2, 3);
  {
    Frag *g = frag_copy(d);
    d->track = 0;
    at(d, 2, 3);
    ed_text(d, "|");
    ed_paste(d, g);
    frag_free(g);
  }
  ed_change_all(d, 1);
  OK(sane(d) == 0);
  doc_free(d);
  for (s = from; s < from + seeds; s++) {                              /* whatever is done, rejecting it all brings the text back */
    Frag *clip = NULL;
    const char *base = "The quick brown fox\n\n吾輩は猫である。名前はまだ無い。\n段落 four\nlast";
    int e = 0;
    d = doc_new();
    g_seed = (unsigned)s * 104729u;
    ed_text(d, base);
    d->track = 1;
    for (k = 0; k < 120 && !e && d->s.n < 400; k++) {
      Pos a = { rnd(d->s.n), 0 }, z = { rnd(d->s.n), 0 };
      a.o = rnd(d->s.p[a.p]->n + 1);
      z.o = rnd(d->s.p[z.p]->n + 1);
      set_caret(d, a, 0);
      if (rnd(3) == 0) set_caret(d, z, 1);
      switch (rnd(12)) {
      case 0:
        ed_text(d, "新しい\ntext");
        break;
      case 1:
      case 2:
        ed_backspace(d);
        break;
      case 3:
      case 4:
        ed_delete(d);
        break;
      case 5:
        ed_enter(d);
        break;
      case 6:
        ed_type(d, 'q');
        break;
      case 7:
        frag_free(clip);
        clip = frag_copy(d);
        break;
      case 8:
        ed_paste(d, clip);
        break;
      case 9:
        ed_replace_all(d, "quick", "速い", 0);
        break;
      case 10:
        doc_undo(d);
        if (d->nundo < 1) doc_redo(d);
        break;
      case 11:
        ed_object(d, K_NOTE, note_add("n"));
        break;
      }
      if (rnd(4) == 0) author_set(rnd(2) ? "A" : "B");
      e = sane(d);
    }
    author_set("");
    {
      Buf b = {0};
      docx_write(d, &b);
      q = docx_read((unsigned char *)b.p, b.n);
      free(b.p);
      u = doc_text(d);
      v = doc_text(q);
      OK(!strcmp(u, v));
      free(u);
      free(v);
      ed_change_all(q, 0);
      u = doc_text(q);
      OK(!strcmp(u, base));
      free(u);
      doc_free(q);
    }
    OK(e == 0);
    q = doc_final(d);
    u = doc_text(d);
    v = doc_text(q);
    OK(!strcmp(u, v));
    free(u);
    free(v);
    doc_free(q);
    ed_change_all(d, 0);
    u = doc_text(d);
    checks++;
    if (strcmp(u, base)) {
      bad++;
      printf("FAIL reject, seed %d\n[%s]\n", s, u);
    }
    free(u);
    OK(sane(d) == 0);
    frag_free(clip);
    doc_free(d);
  }
}
static void t_two(void) {                               /* one person deletes what another inserted */
  Doc *d = doc_new(), *q;
  Buf b = {0}, c = {0};
  Pos x, y;
  char *u, who[200], when[80];
  int i, k;
  ed_text(d, "abc def");
  d->track = 1;
  author_set("A");
  at(d, 0, 3);
  ed_text(d, "XY\nZ");
  TXT("abcXY\nZ def");
  author_set("B");
  sel(d, 0, 4, 1, 1);
  ed_backspace(d);
  TXT("abcX def");
  OK(d->s.n == 2 && d->s.p[0]->n == 5 && d->s.p[1]->n == 5);
  i = change_at(d, (Pos) {
    0, 4
  }, &x, &y);
  OK(chg_kind(i) == 'D' && chg_origin(i) && x.p == 0 && x.o == 4 && y.p == 1 && y.o == 1);
  chg_parts(i, who, sizeof who, when, sizeof when);
  OK(!strcmp(who, "B") && strlen(when) == 20);
  chg_parts(chg_origin(i), who, sizeof who, when, sizeof when);
  OK(!strcmp(who, "A") && strlen(when) == 20);
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q && !*q->lost);
  same_doc(d, q, "two people", 1);
  for (k = 0; k < d->s.n; k++) OK(d->s.p[k]->mark == q->s.p[k]->mark);
  docx_write(q, &c);
  OK(c.n == b.n && !memcmp(b.p, c.p, b.n));
  doc_free(q);
  free(b.p);
  free(c.p);
  at(d, 0, 4);
  OK(ed_change(d, 0));
  TXT("abcXY\nZ def");
  i = change_at(d, (Pos) {
    0, 4
  }, &x, &y);
  OK(chg_kind(i) == 'I' && x.o == 3);
  doc_undo(d);
  at(d, 0, 4);
  OK(ed_change(d, 1));
  TXT("abcX def");
  OK(d->s.n == 1);
  doc_undo(d);
  ed_change_all(d, 0);
  TXT("abc def");
  OK(d->s.n == 1);
  doc_undo(d);
  ed_change_all(d, 1);
  TXT("abcX def");
  doc_undo(d);
  author_set("A");
  sel(d, 0, 3, 0, 4);
  ed_backspace(d);
  OK(d->s.p[0]->n == 4);
  TXT("abc def");
  author_set("");
  doc_free(d);
}
static void t_author(void) {
  Doc *d = doc_new(), *q;
  Buf b = {0};
  Pos x, y;
  char who[200], when[64], big[400];
  const char *s;
  int i;
  ed_text(d, "abc");
  d->track = 1;
  at(d, 0, 0);
  ed_text(d, "P");
  author_set("  山田 <&\"太郎\"\x1f\n ");
  OK(!strcmp(author(), "山田 <&\"太郎\""));
  ed_text(d, "Q");
  OK(change_at(d, (Pos) {
    0, 0
  }, &x, &y) && x.o == 0 && y.o == 1);
  OK(change_at(d, (Pos) {
    0, 1
  }, &x, &y) && x.o == 1 && y.o == 2);          /* two people, two changes */
  ed_comment(d, (Pos) {
    0, 2
  }, (Pos) {
    0, 4
  }, author(), "2026-01-01T00:00:00Z", "memo");
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  free(b.p);
  OK(q != NULL);
  comment_parts(comment_at(q, (Pos) {
    0, 3
  }, NULL, NULL), who, sizeof who, when, sizeof when, &s);
  OK(!strcmp(who, author()));
  i = change_at(q, (Pos) {
    0, 1
  }, &x, &y);
  OK(i && x.o == 1 && strstr(str_get(i), author()));
  doc_free(q);
  doc_free(d);
  *big = 0;
  for (i = 0; i < 100; i++) strcat(big, "漢");
  author_set(big);
  OK(strlen(author()) == 120);
  author_set(" ");
  OK(!strcmp(author(), "Author"));
}
static char *md_out(const Doc *d) {
  Buf b = {0};
  md_write(d, &b, "/d/");
  buf_str(&b, "");
  return b.p;
}
static Doc *md_in(const char *s) {
  return md_read((const unsigned char *)s, strlen(s), "/d/");
}
static void md_same(const char *s, int line) {                       /* written as it was read */
  Doc *d = md_in(s);
  char *o = md_out(d);
  int e = sane(d);
  checks++;
  if (strcmp(o, s) || e || *d->lost) {
    bad++;
    printf("FAIL %d markdown, invariant %d, lost [%s]\n--- in\n%s--- out\n%s", line, e, d->lost, s, o);
  }
  free(o);
  doc_free(d);
}
static void md_text_is(const char *s, const char *want, int line) {
  Doc *d = md_in(s);
  char *o = doc_text(d);
  checks++;
  if (strcmp(o, want)) {
    bad++;
    printf("FAIL %d markdown [%s] gives [%s] not [%s]\n", line, s, o, want);
  }
  free(o);
  doc_free(d);
}
#define MS(s) md_same(s, __LINE__)
#define MT(s, t) md_text_is(s, t, __LINE__)
static void t_md(int from, int seeds) {
  Doc *d, *q;
  char *a, *b;
  int s, k, i;
  const CharFmt *f;
  Pos z = { 0, 0 };
  MS("---\ntitle: x\ntags: [a, b]\n---\n\n# 見出し\n\n本文 **太字** と *斜体* と ***両方*** と ~~消す~~ と `code` です。\n\n#### 深い見出し\n");
  MS("- a\n- b\n  - c\n    1. d\n    2. e\n- f\n\n```\n  \n```\n\n1. one\n2. two\n\n   続き\n\n   ```sh\n   ls -l\n\n   \tcd\n   ```\n\n3. three\n\n段落\n\n4. four\n");
  MS("- a\n\n  > q\n  >\n  > r\n\n- b\n\n> - x\n>\n>   y\n>\n> - z\n");
  MS("- [ ] まだ\n- [x] 済み\n\n> 引用\n>\n> 二つめ\n\n```rust\nfn main() {}\n```\n\n```\nx\n```\n\n---\n\n<div align=\"center\">\n  <b>x</b>\n</div>\n");
  MS("| 名前 | 値 | 備考 |\n| --- | ---: | :---: |\n| a\\|b | **1** | `x\\|y` |\n| 二行<br>め | | <kbd>K</kbd> |\n");
  MS("[リンク](https://example.com/a_b) <https://example.com/> [![CI](https://x.y/b.svg)](https://x.y/) ![図](img/none.png) [変な](<a b(c>) H<sub>2</sub>O <u>下線</u> <mark>印</mark>\n");
  MS("# 目次\n\n[使い方](#使い方-1) [上](#目次) [無い](#nai)\n\n## 使い方\n\n## 使い方\n");
  MS("本文[^1]と[^2]。\n\n[^1]: 注\\*一\n[^2]: 二行\\\n    め\n");
  MS("\\# x\n\n1\\. y\n\n\\- z\n\nsnake_case_name \\_a\\_ 2 \\* 3 \\\\ \\<b> a < b & c \\&amp; \\!\\[x\\]\n\n一行\\\n二行\n");
  MS("x<strong>「あ」</strong>い\n");
  MT("a\nb\n\n日本\n語\n\nx  \ny", "a b\n日本語\nx\ny");
  MT("Title\n===\n\nSub\n---\n\n    code\n\ttab", "Title\nSub\ncode\ntab");
  MT("**「太字」**の *a*b* __x__ _y_ a_b_c", "「太字」の ab* x y a_b_c");
  MT("[a][r] [r] [no]\n\n[r]: http://x.y 'T'\n", "a r [no]");
  MT("* a\n* b\n+ c\n\n10) x\n11) y", "a\nb\nc\nx\ny");
  MT("&copy; &lt; &#x3042; \\&lt;", "© < あ &lt;");
  MT("- a\n\n  b\n- c\nlazy\n> q\nlazy2", "a\nb\nc lazy\nq lazy2");
  MT("", "");
  MT("a|b\n-|-\n1|2|3\n4\n", "a\tb\n1\t2\n4\t\n");
  d = md_in("**「太字」**の `c` [l](u)");
  f = fmt_get(d->s.p[0]->t[0].f);
  OK(f->b);
  f = fmt_get(d->s.p[0]->t[4].f);
  OK(!f->b);
  f = fmt_get(d->s.p[0]->t[8].f);
  OK(f->link && !strcmp(str_get(f->link), "u"));
  doc_free(d);
  d = sample();
  a = md_out(d);
  q = md_in(a);
  b = md_out(q);
  checks++;
  if (strcmp(a, b)) {
    bad++;
    printf("FAIL sample as markdown\n--- 1\n%.3000s\n--- 2\n%.3000s\n", a, b);
  }
  OK(strstr(a, "data:image/png;base64,") && strstr(a, "[^1]") && q->s.ntb == d->s.ntb);
  free(a);
  free(b);
  doc_free(q);
  doc_free(d);
  d = doc_new();
  d->track = 1;
  ed_text(d, "abc");
  author_set("B");
  sel(d, 0, 0, 0, 1);
  ed_backspace(d);
  author_set("");
  q = doc_final(d);
  a = md_out(q);
  OK(!strcmp(a, "bc\n"));
  free(a);
  doc_free(q);
  doc_free(d);
  /* formats while typing */
#define TYPE(s) for (const char *t_ = s; *t_; t_++) { ed_type(d, (unsigned char)*t_); if (strchr(" *`", *t_)) ed_autofmt(d); }
  for (k = 0; k < 2; k++) {
    d = doc_new();
    d->track = k;
    TYPE("## Head");
    OK(d->s.p[0]->pf.style == ST_H2);
    EQ(doc_text(d), "Head");
    ed_enter(d);
    TYPE("a **bo ld** c `x` y 2*3**4");
    EQ(doc_text(d), "Head\na bo ld c x y 2*3**4");
    f = fmt_get(d->s.p[1]->t[2].f);
    OK(f->b);
    f = fmt_get(d->s.p[1]->t[8].f);
    OK(!f->b);
    f = fmt_get(d->s.p[1]->t[10].f);
    OK(f->font == d->s.st[ST_CODE].cf.font);
    f = fmt_get(d->s.p[1]->t[12].f);
    OK(f->font != d->s.st[ST_CODE].cf.font);
    ed_enter(d);
    TYPE("1. ");
    OK(d->s.p[2]->pf.list == LS_NUMBER && !d->s.p[2]->n);
    doc_undo(d);
    OK(!d->s.p[2]->pf.list && d->s.p[2]->n == 3);
    OK(sane(d) == 0);
    doc_free(d);
  }
  for (s = from; s < from + seeds; s++) {                              /* anything written must read back the same */
    static const char *const w[] = { "word", " ", "*", "_", "「日本」", "語。", "`", "[x]", "(y)", "#", "- ", "1. ", ">", "\\", "|", "<b>", "&amp;", "!", "~~", "\n", "  ", "=", "é", "+", ":-", "a_b", "---" };
    g_seed = (unsigned)s * 15485863u;
    d = doc_new();
    for (k = 1 + rnd(8); k > 0; k--) {
      for (i = rnd(9); i > 0; i--) {
        CharFmt c = cur_fmt(d);
        int m = rnd(6);
        c.b = rnd(3) == 0;
        c.i = rnd(3) == 0;
        c.s = rnd(5) == 0;
        c.u = rnd(8) == 0;
        c.va = (uint8_t)(rnd(9) == 0 ? 1 + rnd(2) : 0);
        if (m == 0) c.font = d->s.st[ST_CODE].cf.font;
        else c.font = d->s.st[d->s.p[d->s.car.p]->pf.style].cf.font;
        d->pend = c;
        d->has_pend = 1;
        if (rnd(12) == 0) ed_link(d, "http://e.x/a_(b)", "link*");
        else {
          const char *t = w[rnd((int)(sizeof w / sizeof *w))];
          int u;
          while ((u = u8_get(&t))) {
            d->pend = c;
            d->has_pend = 1;
            ed_type(d, (uint32_t)u);
          }
        }
      }
      switch (rnd(7)) {
      case 0:
        ed_style(d, ST_H1 + rnd(3));
        break;
      case 1:
        ed_style(d, ST_QUOTE);
        break;
      case 2:
        ed_list(d, LS_BULLET);
        if (rnd(2)) ed_indent(d, 1);
        break;
      case 3:
        ed_list(d, LS_NUMBER);
        if (rnd(2)) ed_indent(d, 1);
        break;
      case 4:
        if (rnd(2)) ed_style(d, ST_CODE);
        break;
      }
      if (k > 1) {
        ed_enter(d);
        d->has_pend = 0;
        if (rnd(3) == 0) {
          ed_list(d, LS_NONE);
          ed_style(d, ST_NORMAL);
        }
      }
    }
    a = md_out(d);
    q = md_in(a);
    b = md_out(q);
    checks++;
    if (getenv("WC_DUMP")) {
      char nm[600];  /* to compare with other programs */
      FILE *o;
      for (i = 0; i < 2; i++) {
        char *t = i ? doc_text(d) : NULL;
        snprintf(nm, sizeof nm, "%s/%d.%s", getenv("WC_DUMP"), s, i ? "txt" : "md");
        if ((o = fopen(nm, "wb"))) {
          fputs(i ? t : a, o);
          fclose(o);
        }
        free(t);
      }
    }
    { Buf x = {0}, y = {0};
      char *t = doc_text(d), *u = doc_text(q), *c;
      for (c = t; *c; c++) if ((unsigned char)*c > 32) buf_add(&x, c, 1);
      for (c = u; *c; c++) if ((unsigned char)*c > 32) buf_add(&y, c, 1);
      buf_str(&x, "");
      buf_str(&y, "");
      if (strcmp(a, b) || strcmp(x.p, y.p) || sane(q)) {
        bad++;
        printf("FAIL markdown seed %d%s\n--- 1\n%s--- 2\n%s", s, strcmp(x.p, y.p) ? " (text)" : "", a, b);
      }
      free(t);
      free(u);
      free(x.p);
      free(y.p);
    }
    free(a);
    free(b);
    doc_free(q);
    doc_free(d);
    if (bad > 6) break;
  }
  (void)z;
}
static char *dup_s(const char *s) {
  char *p = xalloc(strlen(s) + 1);
  strcpy(p, s);
  return p;
}
static void t_pack(void) {
  Doc *d = sample(), *q;
  Buf b = {0};
  char *u;
  doc_pack(d, "/x/a.rtf", &b);
  q = doc_unpack((unsigned char *)b.p, b.n, "/x/a.rtf");
  OK(q != NULL);
  same_doc(d, q, "autosave", 1);
  doc_free(q);
  doc_free(d);
  b.n = 0;
  d = md_read((const unsigned char *)"```rust\nx\n```\n", 15, "/d/");
  doc_pack(d, "/d/a.md", &b);
  buf_str(&b, "");
  EQ(dup_s(b.p), "```rust\nx\n```\n");
  q = doc_unpack((unsigned char *)b.p, b.n, "/d/a.md");
  u = doc_text(q);
  OK(!strcmp(u, "x"));
  free(u);
  doc_free(q);
  b.n = 0;
  d->track = 1;
  at(d, 0, 1);
  ed_text(d, "y");
  doc_pack(d, "/d/a.md", &b);
  q = doc_unpack((unsigned char *)b.p, b.n, "/d/a.md");
  OK(q && change_next(q, (Pos) {
    0, 0
  }, &(Pos) {
    0, 0
  }));
  doc_free(q);
  doc_free(d);
  OK(!doc_unpack((const unsigned char *)"junk", 4, "a.docx"));
  free(b.p);
}
/* A small Pages document, put together field by field as Pages does it. */
static void pv(Buf *b, uint64_t v) {
  do {
    unsigned char c = (unsigned char)(v & 127);
    v >>= 7;
    if (v) c |= 128;
    buf_add(b, &c, 1);
  }
  while (v);
}
static void pu(Buf *b, int f, uint64_t v) {
  pv(b, (uint64_t)f << 3);
  pv(b, v);
}
static void pm(Buf *b, int f, Buf m) {
  pv(b, (uint64_t)f << 3 | 2);
  pv(b, m.n);
  if (m.n) buf_add(b, m.p, m.n);
  free(m.p);
}
static void ps(Buf *b, int f, const char *s) {
  Buf m = {0};
  buf_str(&m, s);
  pm(b, f, m);
}
static void pf(Buf *b, int f, float v) {
  pv(b, (uint64_t)f << 3 | 5);
  buf_add(b, &v, 4);
}
static void pd(Buf *b, int f, double v) {
  pv(b, (uint64_t)f << 3 | 1);
  buf_add(b, &v, 8);
}
static void pr(Buf *b, int f, uint64_t id) {
  Buf m = {0};
  pu(&m, 1, id);
  pm(b, f, m);
}
static void po(Buf *iwa, uint64_t id, int type, Buf m) {
  Buf a = {0}, i = {0};
  pu(&i, 1, (uint64_t)type);
  pu(&i, 3, m.n);
  pu(&a, 1, id);
  pm(&a, 2, i);
  pv(iwa, a.n);
  buf_add(iwa, a.p, a.n);
  if (m.n) buf_add(iwa, m.p, m.n);
  free(a.p);
  free(m.p);
}
static void run(Buf *b, int f, const int (*e)[2], int n) {
  Buf t = {0};
  int i;
  for (i = 0; i < n; i++) {
    Buf x = {0};
    pu(&x, 1, (uint64_t)e[i][0]);
    if (e[i][1]) pr(&x, 2, (uint64_t)e[i][1]);
    pm(&t, 1, x);
  }
  pm(b, f, t);
}
static void nums(Buf *b, int f, const int (*e)[2], int n) {
  Buf t = {0};
  int i;
  for (i = 0; i < n; i++) {
    Buf x = {0};
    pu(&x, 1, (uint64_t)e[i][0]);
    pu(&x, 2, (uint64_t)e[i][1]);
    pu(&x, 3, 0);
    pm(&t, 1, x);
  }
  pm(b, f, t);
}
static Buf named(const char *name, int parent) {
  Buf m = {0}, s = {0};
  if (name) ps(&s, 1, name);
  if (parent) pr(&s, 3, (uint64_t)parent);
  pm(&m, 1, s);
  return m;
}
static Buf story(const char *t) {
  Buf m = {0};
  pu(&m, 1, 5);
  ps(&m, 3, t);
  return m;
}
static Buf snap(const Buf *in) {                        /* literals and copies of every kind */
  Buf o = {0};
  size_t i = 0, lit = 0, k, best, at = 0;
  int turn = 0;
  pv(&o, in->n);
  for (;;) {
    for (best = 0, k = i > 1500 ? i - 1500 : 0; i < in->n && k < i; k++) {
      size_t l = 0;
      while (l < 60 && i + l < in->n && in->p[k + l] == in->p[i + l]) l++;
      if (l > best) best = l, at = k;
    }
    if (best < 4 && i < in->n) {
      i++;
      continue;
    }
    if (i > lit) {
      size_t l = i - lit - 1;
      unsigned char h[3] = { 61 << 2, (unsigned char)l, (unsigned char)(l >> 8) };
      if (l < 60) {
        h[0] = (unsigned char)(l << 2);
        buf_add(&o, h, 1);
      }
      else buf_add(&o, h, 3);
      buf_add(&o, in->p + lit, l + 1);
    }
    if (i >= in->n) return o;
    k = i - at;
    turn++;
    if (best < 12 && k < 2048) {
      unsigned char h[2] = { (unsigned char)(1 | (best - 4) << 2 | k >> 8 << 5), (unsigned char)k };
      buf_add(&o, h, 2);
    }
    else {
      unsigned char h[5] = { (unsigned char)((turn & 1 ? 2 : 3) | (best - 1) << 2), (unsigned char)k, (unsigned char)(k >> 8), 0, 0 };
      buf_add(&o, h, turn & 1 ? 3 : 5);
    }
    lit = i += best;
  }
}
static void le(Buf *b, uint32_t v, int n) {
  while (n--) {
    unsigned char c = (unsigned char)v;
    buf_add(b, &c, 1);
    v >>= 8;
  }
}
static void stored(Buf *z, Buf *cd, int *n, const char *name, const void *p, size_t len) {
  uint32_t at = (uint32_t)z->n;
  int i;
  for (i = 0; i < 2; i++) {
    Buf *b = i ? cd : z;
    le(b, i ? 0x02014b50 : 0x04034b50, 4);
    if (i) le(b, 20, 2);
    le(b, 20, 2);
    le(b, 0, 2);
    le(b, 0, 2);
    le(b, 0, 4);
    le(b, 0, 4);
    le(b, (uint32_t)len, 4);
    le(b, (uint32_t)len, 4);
    le(b, (uint32_t)strlen(name), 2);
    le(b, 0, 2);
    if (i) {
      le(b, 0, 2);
      le(b, 0, 2);
      le(b, 0, 2);
      le(b, 0, 4);
      le(b, at, 4);
    }
    buf_str(b, name);
  }
  buf_add(z, p, len);
  ++*n;
}
static void cell(Buf *row, Buf *off, int type, uint32_t flags, const void *v, size_t n, uint32_t style) {
  unsigned char h[12] = { 5, (unsigned char)type };
  le(off, (uint32_t)row->n, 2);
  h[8] = (unsigned char)flags;
  h[9] = (unsigned char)(flags >> 8);
  buf_add(row, h, 12);
  buf_add(row, v, n);
  if (style) le(row, style, 4);
  if (flags & 0x2000) le(row, 7, 4);
}
static Buf pages_sample(int plain) {
  static const unsigned char bmp[70] = { 'B', 'M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 16 };
  /*                  0       6           17        24   26   28   30      35 */
  const char *text = "題名𠮷A\nplain bold\nlink add del\none\nin\ntwo\n\xEF\xBF\xBC\nnote\x0E.\xEF\xBF\xBC\n\x05last";
  static const int st[][2] = { {0, 20}, {6, 21}, {17, 0}, {47, 21} }, ls[][2] = { {0, 30}, {30, 31}, {41, 30} }, lv[][2] = { {0, 0}, {34, 1}, {37, 0} }, sn[][2] = { {0, 0}, {30, 1}, {34, 0} }, cs[][2] = { {0, 0}, {12, 22}, {16, 0} }, at[][2] = { {41, 40}, {49, 41} }, sf[][2] = { {17, 45}, {21, 0} }, ad[][2] = { {22, 50}, {25, 0} }, de[][2] = { {26, 51}, {29, 0} }, cm[][2] = { {6, 55}, {11, 0} }, fn[][2] = { {47, 46} }, sec[][2] = { {0, 90} }, col[][2] = { {0, 91} };
  Buf w = {0}, m = {0}, x = {0}, y = {0}, z = {0}, cd = {0}, q = {0}, h = {0};
  int i, n = 0;
  unsigned char dec[16] = { 0x39, 0x30, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3C, 0x30 };   /* 12345 x 10^-2 */
#define OBJ(id, type) do { po(&w, id, type, m); m = (Buf){0}; } while (0)
  pr(&m, 3, 2);
  pr(&m, 4, 10);
  pf(&m, 30, 600);
  pf(&m, 31, 800);
  pf(&m, 32, 50);
  pf(&m, 33, 60);
  pf(&m, 34, 70);
  pf(&m, 35, 80);
  OBJ(1, 10000);
  pu(&x, 1, 0);
  {
    Buf r = {0};
    pr(&r, 1, 70);
    pm(&x, 4, r);
  }
  pm(&m, 1, x);
  x = (Buf) {
    0
  };
  OBJ(2, 10010);
  pu(&m, 1, 0);
  ps(&m, 3, text);
  run(&m, 5, st, 4);
  nums(&m, 6, lv, 3);
  run(&m, 7, ls, 3);
  run(&m, 8, cs, 3);
  run(&m, 9, at, 2);
  run(&m, 11, sf, 2);
  run(&m, 12, col, 1);
  nums(&m, 14, sn, 3);
  run(&m, 16, fn, 1);
  run(&m, 17, sec, 1);
  run(&m, 21, ad, 2);
  run(&m, 22, de, 2);
  run(&m, 23, cm, 2);
  OBJ(10, 2001);
  m = named("Title", 0);
  pu(&x, 1, 1);
  pf(&x, 3, 28);
  ps(&x, 5, "HelveticaNeue-BoldItalic");
  {
    Buf c = {0};
    pu(&c, 1, 1);
    pf(&c, 3, 1);
    pf(&c, 4, 0);
    pf(&c, 5, 0);
    pm(&x, 7, c);
  }
  pm(&m, 11, x);
  x = (Buf) {
    0
  };
  pu(&x, 1, 2);
  pf(&x, 20, 10);
  pm(&m, 12, x);
  x = (Buf) {
    0
  };
  OBJ(20, 2022);
  m = named(NULL, 23);
  pf(&x, 11, 36);
  pm(&m, 12, x);
  x = (Buf) {
    0
  };
  OBJ(21, 2022);
  m = named("Body", 23); /* its own parent: must not hang */ pf(&x, 3, 12);
  ps(&x, 5, "HiraMinProN-W3");
  pm(&m, 11, x);
  x = (Buf) {
    0
  };
  pf(&x, 7, 12);
  {
    Buf c = {0};
    pf(&c, 2, 1.5f);
    pm(&x, 13, c);
  }
  pm(&m, 12, x);
  x = (Buf) {
    0
  };
  OBJ(23, 2022);
  m = named("Strong", 0);
  pu(&x, 1, 1);
  pu(&x, 11, 1);
  pm(&m, 11, x);
  x = (Buf) {
    0
  };
  OBJ(22, 2021);
  m = named("None", 0);
  for (i = 0; i < 9; i++) pu(&m, 11, 0);
  OBJ(30, 2023);
  m = named("Numbered", 0);
  pu(&m, 11, 3);
  pu(&m, 11, 2);
  OBJ(31, 2023);
  pr(&m, 1, 60);
  OBJ(40, 2003);
  pr(&m, 1, 65);
  OBJ(41, 2003);
  ps(&m, 2, "https://example.com/?a=1&b");
  OBJ(45, 2032);
  m = story("the note");
  OBJ(46, 2001);
  pu(&m, 1, 1);
  pr(&m, 2, 52);
  pd(&x, 1, 700000000);
  pm(&m, 3, x);
  x = (Buf) {
    0
  };
  OBJ(50, 2060);
  pu(&m, 1, 2);
  pr(&m, 2, 52);
  OBJ(51, 2060);
  pr(&m, 2, 53);
  OBJ(52, 2062);
  ps(&m, 1, "Hana");
  OBJ(53, 212);
  pr(&m, 1, 56);
  OBJ(55, 2013);
  ps(&m, 1, "why?");
  pr(&m, 3, 53);
  OBJ(56, 3056);
  pr(&m, 2, 61);
  OBJ(60, 6000);
  /* table: 3 rows, 3 columns, the first two cells of row 0 joined, column 2 joined over rows 1 and 2 */
  pr(&x, 2, 62);
  {
    Buf t = {0}, e = {0};
    pu(&e, 1, 0);
    pr(&e, 2, 63);
    pm(&t, 1, e);
    pu(&t, 2, 256);
    pm(&x, 3, t);
  }
  pr(&x, 4, 64);
  pr(&x, 5, 66);
  pr(&x, 17, 67);
  pr(&x, 22, 68);
  pm(&m, 4, x);
  x = (Buf) {
    0
  };
  pu(&m, 6, 3);
  pu(&m, 7, 3);
  pu(&m, 9, 1);
  pf(&m, 17, 50);
  pr(&m, 24, 23);
  pr(&m, 25, 20);
  pu(&x, 2, 2);
  for (i = 0; i < 2; i++) {
    Buf e = {0}, a = {0}, b = {0}, c = {0}, d = {0}, r = {0}, s = {0};
    pu(&r, 1, i ? 2 : 0);
    if (!i) pu(&r, 2, 1);
    pu(&s, 1, i ? 1 : 0);
    if (i) pu(&s, 2, 2);
    pm(&d, 3, r);
    pm(&d, 4, s);
    pu(&c, 1, 67);
    pm(&c, 40, d);
    pm(&b, 1, c);
    pm(&a, 1, b);
    pu(&e, 1, (uint64_t)i);
    pm(&e, 2, a);
    pm(&x, 3, e);
  }
  {
    Buf o = {0};
    pm(&o, 2, x);
    x = (Buf) {
      0
    };
    pm(&m, 47, o);
  }
  OBJ(61, 6001);
  {
    Buf e = {0};
    pu(&e, 1, 1);
    pf(&e, 2, 120);
    pm(&m, 2, e);
  }
  OBJ(62, 6006);
  for (i = 0; i < 3; i++) {
    uint32_t k = 1;
    x = y = (Buf) {
      0
    };
    if (!i) {
      cell(&x, &y, 3, 8, &k, 4, 0);
      le(&y, 0xFFFF, 2);
      k = 2;
      cell(&x, &y, 3, 8 | 0x20, &k, 4, 5);
    }
    else if (i == 1) {
      cell(&x, &y, 2, 0x2001, dec, 16, 0);
      double t = 0.25;
      cell(&x, &y, 2, 2, &t, 8, 0);
      k = 3;
      cell(&x, &y, 9, 16, &k, 4, 0);
    }
    else {
      double t = 1;
      cell(&x, &y, 6, 2, &t, 8, 0);
      t = 700000000;
      cell(&x, &y, 5, 4, &t, 8, 0);
    }
    {
      Buf r = {0};
      pu(&r, 1, (uint64_t)i);
      pu(&r, 2, 3);
      pm(&r, 6, x);
      pm(&r, 7, y);
      pm(&m, 5, r);
    }
  }
  x = y = (Buf) {
    0
  };
  OBJ(63, 6002);
  for (i = 1; i < 3; i++) {
    Buf e = {0};
    pu(&e, 1, (uint64_t)i);
    ps(&e, 3, i == 1 ? "head" : "h2");
    pm(&m, 3, e);
  }
  OBJ(64, 6005);
  {
    Buf e = {0};
    pu(&e, 1, 5);
    pr(&e, 4, 69);
    pm(&m, 3, e);
  }
  OBJ(66, 6005);
  {
    Buf e = {0};
    pu(&e, 1, 3);
    pr(&e, 9, 71);
    pm(&m, 3, e);
  }
  OBJ(67, 6005);
  pr(&m, 1, 72);
  OBJ(71, 6218);
  m = story("r1\nr2");
  OBJ(72, 2001);
  {
    Buf e = {0}, f = {0};
    pu(&f, 1, 257);
    pu(&f, 2, 2);
    ps(&f, 3, "USD");
    pu(&f, 5, 1);
    pu(&e, 1, 7);
    pm(&e, 6, f);
    pm(&m, 3, e);
  }
  OBJ(68, 6005);
  {
    Buf c = {0}, f = {0}, p = {0};
    pu(&c, 1, 3);
    pf(&c, 11, 0.5f);
    pm(&f, 1, c);
    pm(&p, 1, f);
    m = named(NULL, 0);
    pm(&m, 11, p);
  }
  OBJ(69, 6004);
  {
    Buf s = {0}, g = {0}, d = {0};
    pf(&s, 1, 40);
    pf(&s, 2, 30);
    pm(&g, 2, s);
    pm(&d, 1, g);
    pm(&m, 1, d);
  }
  pr(&m, 11, 77);
  OBJ(65, 3005);
  pr(&m, 4, 73);
  OBJ(70, 2011);
  m = story("box");
  OBJ(73, 2001);
  pr(&m, 25, 92);
  OBJ(90, 10011);
  pr(&m, 1, 93);
  pr(&m, 1, 94);
  pr(&m, 1, 94);
  pr(&m, 2, 94);
  pr(&m, 2, 95);
  pr(&m, 2, 94);
  OBJ(92, 10143);
  m = story("Head");
  OBJ(93, 2001);
  m = story("");
  OBJ(94, 2001);
  m = story("p. \xEF\xBF\xBC");
  {
    static const int a[][2] = { {3, 96} };
    run(&m, 9, a, 1);
  }
  OBJ(95, 2001);
  pu(&m, 2, 0);
  OBJ(96, 2043);
  {
    Buf e = {0}, c = {0}, p = {0};
    pu(&e, 1, 2);
    pf(&e, 2, .05f);
    pm(&c, 1, e);
    pm(&p, 7, c);
    pm(&m, 11, p);
  }
  OBJ(91, 2024);
#undef OBJ
  if (plain) {
    pv(&q, w.n);
    {
      unsigned char t[3] = { 61 << 2, (unsigned char)(w.n - 1), (unsigned char)((w.n - 1) >> 8) };
      buf_add(&q, t, 3);
    }
    buf_add(&q, w.p, w.n);
  }
  else q = snap(&w);
  le(&h, 0, 1);
  le(&h, (uint32_t)q.n, 3);
  buf_add(&h, q.p, q.n);
  stored(&z, &cd, &n, "Index/Document.iwa", h.p, h.n);
  stored(&z, &cd, &n, "Data/dot-77.bmp", bmp, sizeof bmp);
  {
    uint32_t at0 = (uint32_t)z.n;
    buf_add(&z, cd.p, cd.n);
    le(&z, 0x06054b50, 4);
    le(&z, 0, 4);
    le(&z, (uint32_t)n, 2);
    le(&z, (uint32_t)n, 2);
    le(&z, (uint32_t)cd.n, 4);
    le(&z, at0, 4);
    le(&z, 0, 2);
  }
  free(w.p);
  free(q.p);
  free(h.p);
  free(cd.p);
  return z;
}
static const CharFmt *fmt_of(const Doc *d, const char *s, int k) {
  Pos a, b;
  if (!find_next(d, s, 0, (Pos) {
  0, 0
}, 0, &a, &b)) return fmt_get(0);
  return fmt_get(d->s.p[a.p]->t[a.o + k].f);
}
/* A Word 97 file made by hand: two paragraphs, the second centred with a bold word in it. */
enum { DOC97 = 512 * 21 };
static void put16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}
static void put32(unsigned char *p, unsigned v) {
  put16(p, v);
  put16(p + 2, v >> 16);
}
static void doc97_make(unsigned char *f) {
  static const char text[] = "Dear reader\rA bold word here\r";
  static const struct {
    const char *name;
    int type, child, right, start, size;
  } E[] = { {"Root Entry", 5, 1, -1, -2, 0}, {"WordDocument", 2, -1, 2, 2, 5120}, {"1Table", 2, -1, -1, 12, 4096} };
  unsigned char *w = f + 512 * 3, *t = f + 512 * 13, *q;
  unsigned n = sizeof text - 1, a = 1024, i, k;                    /* the text starts at 1024 */
  memset(f, 0, DOC97);
  memcpy(f, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
  put16(f + 24, 0x3E);
  put16(f + 26, 3);
  put16(f + 28, 0xFFFE);
  put16(f + 30, 9);
  put16(f + 32, 6);
  put32(f + 44, 1);
  put32(f + 48, 1);
  put32(f + 56, 4096);
  put32(f + 60, 0xFFFFFFFEu);
  put32(f + 68, 0xFFFFFFFEu);
  memset(f + 76, 255, 436);
  put32(f + 76, 0);
  q = f + 512;                                                      /* which sector follows which */
  memset(q, 255, 512);
  put32(q, 0xFFFFFFFDu);
  put32(q + 4, 0xFFFFFFFEu);
  for (i = 2; i < 20; i++) put32(q + 4 * i, i == 11 || i == 19 ? 0xFFFFFFFEu : i + 1);
  for (i = 0; i < 3; i++) {
    q = f + 1024 + 128 * i;
    for (k = 0; E[i].name[k]; k++) q[k * 2] = (unsigned char)E[i].name[k];
    put16(q + 64, k * 2 + 2);
    q[66] = (unsigned char)E[i].type;
    q[67] = 1;
    put32(q + 68, 0xFFFFFFFFu);
    put32(q + 72, (unsigned)E[i].right);
    put32(q + 76, (unsigned)E[i].child);
    put32(q + 116, (unsigned)E[i].start);
    put32(q + 120, (unsigned)E[i].size);
  }
  put16(w, 0xA5EC);
  put16(w + 2, 0xC1);
  put16(w + 10, 0x200);
  put16(w + 32, 14);
  put16(w + 62, 22);
  put32(w + 76, n);
  put16(w + 152, 0x5D);
  for (i = 0; i < n; i++) w[a + 2 * i] = (unsigned char)text[i];
  put32(w + 0x1A2, 0);                                              /* the pieces of the text */
  put32(w + 0x1A6, 21);
  t[0] = 2;
  put32(t + 1, 16);
  put32(t + 9, n);
  put32(t + 15, a);
  for (k = 0; k < 2; k++) {                                         /* where the formats are: page 4 letters, page 5 paragraphs */
    put32(w + 0xFA + 8 * k, 64 + 16 * k);
    put32(w + 0xFE + 8 * k, 12);
    put32(t + 64 + 16 * k, a);
    put32(t + 68 + 16 * k, a + 2 * n);
    put32(t + 72 + 16 * k, 4 + k);
  }
  q = w + 512 * 4;
  put32(q, a);
  put32(q + 4, a + 2 * 14);
  put32(q + 8, a + 2 * 18);
  put32(q + 12, a + 2 * n);
  q[17] = 200;
  memcpy(q + 400, "\x03\x35\x08\x01", 4);
  q[511] = 3;
  q = w + 512 * 5;
  put32(q, a);
  put32(q + 4, a + 2 * 12);
  put32(q + 8, a + 2 * n);
  q[12] = 100;
  q[25] = 110;
  q[200] = 2;
  memcpy(q + 220, "\x03\0\0\x61\x24\x01", 6);
  q[511] = 2;
}
static void t_doc97(void) {
  unsigned char *f = malloc(DOC97), *g = malloc(DOC97);
  char err[300] = "", *s;
  int i, k;
  doc97_make(f);
  Doc *d = doc97_read(f, DOC97, err, sizeof err);
  OK(d != NULL);
  if (d) {
    s = doc_text(d);
    OK(!strcmp(s, "Dear reader\nA bold word here") || !strcmp(s, "Dear reader\nA bold word here\n"));
    free(s);
    OK(d->s.n >= 2 && d->s.p[1]->pf.align == AL_CENTER && d->s.p[0]->pf.align == AL_LEFT);
    OK(d->s.n >= 2 && !fmt_get(d->s.p[1]->t[0].f)->b && fmt_get(d->s.p[1]->t[2].f)->b && fmt_get(d->s.p[1]->t[5].f)->b && !fmt_get(d->s.p[1]->t[7].f)->b);
    doc_free(d);
  }
  for (i = 0; i < 3000; i++) {                                      /* damaged ones may be refused, nothing worse */
    memcpy(g, f, DOC97);
    for (k = rnd(4); k >= 0; k--) {
      static const int at[] = { 0, 512, 1024, 512 * 3, 512 * 3 + 0xA2, 512 * 7, 512 * 8, 512 * 13 };
      g[at[rnd(8)] + rnd(128)] = (unsigned char)(rnd(3) ? rnd(256) : 255);
    }
    if ((d = doc97_read(g, i % 4 ? DOC97 : (size_t)(rnd(DOC97)), err, sizeof err))) {
      doc_layout(d);
      doc_free(d);
    }
  }
  free(f);
  free(g);
}
/* A text box is saved and read with its place, its look and its text. */
static void t_shape(void) {
  Doc *d = doc_new(), *q;
  Buf b = {0};
  Shape s;
  int i, n = 0;
  memset(&s, 0, sizeof s);
  s.x = 30;
  s.y = 40;
  s.w = 120;
  s.h = 50;
  s.lw = 1.5f;
  s.hrel = s.vrel = REL_PAGE;
  s.kind = SH_ROUND;
  s.fill = 0xFFEE88;
  s.line = 0x2040C0;
  s.valign = 1;
  s.in[0] = s.in[2] = 6;
  s.text = doc_new();
  ed_text(s.text, "箱の中");
  ed_text(d, "本文");
  ed_object(d, K_SHAPE, shape_add(&s));
  OK(doc_layout(d)->nsh == 1 && d->L->sh[0].x == 30 && d->L->sh[0].y == 40);
  OK(shape_top(&s) > 5 && s.text->L->nv == 1);
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  OK(q != NULL);
  if (q) for (i = 0; i < q->s.p[0]->n; i++) if (fmt_get(q->s.p[0]->t[i].f)->kind == K_SHAPE) {
        const Shape *z = shape_get(fmt_get(q->s.p[0]->t[i].f)->obj);
        char *t = z->text ? doc_text(z->text) : NULL;
        n++;
        OK(z->x == 30 && z->y == 40 && z->w == 120 && z->h == 50 && z->lw == 1.5f && z->kind == SH_ROUND && z->hrel == REL_PAGE && z->vrel == REL_PAGE);
        OK(z->fill == s.fill && z->line == s.line && z->valign == 1 && z->in[0] == 6);
        OK(t && !strncmp(t, "箱の中", 9));
        free(t);
      }
  OK(n == 1);
  b.n = 0;
  pdf_write(d, &b);
  OK(b.n > 500);
  free(b.p);
  doc_free(q);
  doc_free(d);
}
static void t_pages(void) {
  int k;
  char err[300] = "";
  for (k = 0; k < 2; k++) {
    Buf b = pages_sample(k);
    Doc *d = pages_read((unsigned char *)b.p, b.n, NULL, err, sizeof err);
    char *t;
    const Para *p;
    Table *T;
    char who[99], when[99];
    OK(d != NULL);
    if (!d) {
      printf("%s\n", err);
      free(b.p);
      return;
    }
    OK(sane(d) == 0);
    t = doc_text(d);
    EQ(t, "題名𠮷A\nplain bold\nlink add \none\nin\ntwo\nhead\th2\n$123.45\t0.25\tr1\nr2\nTRUE\t2023-03-08\nnote.\nlast\nbox");
    p = d->s.p[0];
    {
      const CharFmt *f = fmt_get(p->t[0].f);
      OK(p->pf.style == ST_TITLE && p->pf.align == AL_CENTER && p->pf.after == 200 && f->hps == 56 && f->b && f->i && f->color == 0xFF0000 && !strcmp(str_get(f->font), "Helvetica Neue"));
    }
    p = d->s.p[1];
    OK(p->pf.left == 720 && p->pf.first == 240 - 720 && p->pf.line == 360 && !p->pf.style && fmt_get(p->t[0].f)->hps == 24 && !strcmp(str_get(fmt_get(p->t[0].f)->font), "ヒラギノ明朝 ProN"));
    OK(!fmt_of(d, "plain", 0)->b && fmt_of(d, "bold", 0)->b && fmt_of(d, "bold", 3)->u == U_SINGLE);
    OK(!strcmp(str_get(fmt_of(d, "link", 0)->link), "https://example.com/?a=1&b") && !fmt_of(d, "link", 4)->link);
    OK(chg_kind(fmt_of(d, "add", 0)->chg) == 'I' && chg_kind(fmt_get(d->s.p[2]->t[11].f)->chg) == 'D' && !fmt_of(d, "add", 3)->chg);
    chg_parts(fmt_of(d, "add", 0)->chg, who, sizeof who, when, sizeof when);
    OK(!strcmp(who, "Hana") && !strncmp(when, "2023-03-08", 10));
    {
      const char *x = NULL;
      int c = fmt_of(d, "plain", 0)->cmt;
      OK(c);
      if (c) {
        comment_parts(c, who, sizeof who, when, sizeof when, &x);
        OK(!strcmp(who, "Hana") && !strcmp(x, "why?"));
      }
    }
    OK(d->s.p[2]->pf.list == 0 && d->s.p[3]->pf.list == LS_NUMBER && d->s.p[4]->pf.list == LS_BULLET && d->s.p[4]->pf.lvl == 1 && d->s.p[5]->pf.list == LS_NUMBER && d->s.p[5]->pf.num == d->s.p[3]->pf.num);
    OK(d->s.ntb == 1);
    T = d->s.tb[0];
    OK(T->rows == 3 && T->cols == 3 && T->header && T->colw[0] == 1000 && T->colw[2] == 1000 && T->colw[1] == 2400);
    OK(CELL(T, 0, 0).cs == 2 && CELL(T, 1, 2).rs == 2 && CELL(T, 0, 2).shade == 0x808080 && CELL(T, 0, 0).shade == NO_COLOR);
    {
      const CharFmt *f = fmt_of(d, "note", 4);
      OK(f->kind == K_NOTE && !strcmp(note_get(f->obj)->text, "the note"));
      f = fmt_of(d, "note", 6);
      OK(f->kind == K_IMAGE && image_get(f->obj)->w == 40 && image_get(f->obj)->h == 30);
    }
    OK(d->s.pg.w == 12000 && d->s.pg.h == 16000 && d->s.pg.l == 1000 && d->s.pg.r == 1200 && d->s.pg.t == 1400 && d->s.pg.b == 1600 && d->s.pg.cols == 2 && d->s.pg.gap == 490);
    EQ(dup_s(str_get(d->s.hdr)), "Head");
    EQ(dup_s(str_get(d->s.ftr)), "p. {page}");
    OK(d->s.hal == AL_LEFT && d->s.fal == AL_CENTER);
    OK(strstr(d->lost, "positions") && !strstr(d->lost, "some shapes"));
    {
      Pos a, c;
      OK(find_next(d, "last", 0, (Pos) {
        0, 0
      }, 0, &a, &c) && d->s.p[a.p]->pf.pgbrk);
    }
    {
      Buf x = {0};
      Doc *q;
      docx_write(d, &x);
      q = docx_read((unsigned char *)x.p, x.n);
      OK(q != NULL);
      if (q) {
        same_doc(d, q, "pages", 1);
        doc_free(q);
      }
      free(x.p);
    }
    doc_free(d);
    free(b.p);
  }
  {
    Buf z = {0}, cd = {0};
    int n = 0;
    stored(&z, &cd, &n, "index.xml.gz", "x", 1);
    {
      uint32_t at = (uint32_t)z.n;
      buf_add(&z, cd.p, cd.n);
      le(&z, 0x06054b50, 4);
      le(&z, 0, 4);
      le(&z, 1, 2);
      le(&z, 1, 2);
      le(&z, (uint32_t)cd.n, 4);
      le(&z, at, 4);
      le(&z, 0, 2);
    }
    OK(!pages_read((unsigned char *)z.p, z.n, NULL, err, sizeof err) && strstr(err, "'09"));
    free(z.p);
    free(cd.p);
  }
}
static void t_files(const char *dir) {
  static const char *const ext[] = { "docx", "rtf", "html", "txt", "pdf" };
  Doc *d = sample(), *q;
  int i;
  char p[1024], err[256];
  Buf b = {0};
  OK(sane(d) == 0);
  OK(doc_layout(d)->npages == 2);
  mkdir(dir, 0755);
  t_columns();
  t_comments();
  t_changes(1, 60);
  t_author();
  t_two();
  t_pack();
  t_pages();
  t_doc97();
  t_shape();
  for (i = 0; i < 5; i++) {
    snprintf(p, sizeof p, "%s/sample.%s", dir, ext[i]);
    if (!doc_save(d, p, err, sizeof err)) {
      printf("%s\n", err);
      OK(0);
    }
    if (i < 3) {
      q = doc_open(p, err, sizeof err);
      OK(q != NULL);
      if (q) {
        same_doc(d, q, ext[i], i == 0);
        OK(!memcmp(&d->s.pg, &q->s.pg, sizeof d->s.pg) || i == 2);
        if (!i) {
          OK(d->s.hdr == q->s.hdr && d->s.ftr == q->s.ftr && d->s.hal == q->s.hal && d->s.fal == q->s.fal && d->s.title == q->s.title);
        }
        doc_free(q);
      }
    }
  }
  OK(!doc_save(d, "x.xyz", err, sizeof err));
  /* the first trip numbers the lists from 1; the next one changes nothing */
  docx_write(d, &b);
  q = docx_read((unsigned char *)b.p, b.n);
  {
    Buf c = {0}, e = {0};
    Doc *r;
    docx_write(q, &c);
    r = docx_read((unsigned char *)c.p, c.n);
    docx_write(r, &e);
    OK(c.n == e.n && !memcmp(c.p, e.p, c.n));
    free(c.p);
    free(e.p);
    doc_free(r);
  }
  free(b.p);
  doc_free(q);
  doc_free(d);
  q = txt_read((const unsigned char *)"\x82\xB1\x82\xF1\x82\xC9\x82\xBF\x82\xCD\r\nabc", 15);
  EQ(doc_text(q), "こんにちは\nabc");
  doc_free(q);
  q = txt_read((const unsigned char *)"\xFF\xFE" "A\0\n\0\x42\x30", 8);
  EQ(doc_text(q), "A\nあ");
  doc_free(q);
  {
    const char *r = "{\\rtf1\\ansi\\ansicpg932{\\fonttbl{\\f0\\fcharset128 MS Gothic;}}\\f0 \\'93\\'fa\\'96\\'7b\\par\\uc2\\u26085\\'93\\'fa ok{\\b bold}}";
    q = rtf_read((const unsigned char *)r, strlen(r));
    EQ(doc_text(q), "日本\n日 okbold");
    doc_free(q);
  }
  {
    const char *h = "<html><body><h2>Title</h2><p>a <b>b</b>\n c&amp;d</p><ul><li>x<li>y<ol><li>z</ol></ul><table><tr><td rowspan=2>1<td>2</tr><tr><td>3</tr></table></body>";
    q = html_read((const unsigned char *)h, strlen(h));
    EQ(doc_text(q), "Title\na b c&d\nx\ny\nz\n1\t2\n3\n");
    OK(sane(q) == 0 && q->s.ntb == 1 && CELL(q->s.tb[0], 0, 0).rs == 2);
    doc_free(q);
  }
}
/* A zip file of plain (stored) texts: name, text, name, text ..., NULL. */
static unsigned char *pack(const char *const *t, size_t *len) {
  static unsigned char z[40000];
  unsigned char *p = z, dir[4000], *q = dir;
  int k = 0;
#define P2(p, v) (*p++ = (unsigned char)(v), *p++ = (unsigned char)((v) >> 8))
#define P4(p, v) (P2(p, (v) & 0xFFFF), P2(p, (v) >> 16))
  for (; t[0]; t += 2, k++) {
    size_t at = (size_t)(p - z), nn = strlen(t[0]), n = strlen(t[1]);
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
      crc ^= (unsigned char)t[1][i];
      for (int b = 0; b < 8; b++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    crc = ~crc;
    P4(p, 0x04034B50u); P2(p, 20); P4(p, 0); P4(p, 0); P4(p, crc); P4(p, n); P4(p, n); P2(p, nn); P2(p, 0);
    memcpy(p, t[0], nn); p += nn;
    memcpy(p, t[1], n); p += n;
    P4(q, 0x02014B50u); P2(q, 20); P2(q, 20); P4(q, 0); P4(q, 0); P4(q, crc); P4(q, n); P4(q, n); P2(q, nn); P4(q, 0); P4(q, 0); P4(q, 0); P4(q, at);
    memcpy(q, t[0], nn); q += nn;
  }
  size_t at = (size_t)(p - z), n = (size_t)(q - dir);
  memcpy(p, dir, n); p += n;
  P4(p, 0x06054B50u); P4(p, 0); P2(p, k); P2(p, k); P4(p, n); P4(p, at); P2(p, 0);
  *len = (size_t)(p - z);
  return z;
}
/* Borders, row heights and a header with a table are there after opening and again after saving. */
static void t_look(void) {
  static const char *const parts[] = {
    "[Content_Types].xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/><Override PartName=\"/word/header1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml\"/></Types>",
    "_rels/.rels",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>",
    "word/_rels/document.xml.rels",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/header\" Target=\"header1.xml\"/></Relationships>",
    "word/document.xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><w:body>"
    "<w:p><w:pPr><w:pBdr><w:bottom w:val=\"double\" w:sz=\"6\" w:space=\"0\" w:color=\"FF0000\"/></w:pBdr></w:pPr><w:r><w:t>one </w:t></w:r><w:r><w:rPr><w:bdr w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"0000FF\"/></w:rPr><w:t>boxed</w:t></w:r></w:p>"
    "<w:tbl><w:tblPr><w:tblBorders><w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/><w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/><w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/><w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/><w:insideH w:val=\"dotted\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/><w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/></w:tblBorders></w:tblPr><w:tblGrid><w:gridCol w:w=\"3000\"/><w:gridCol w:w=\"3000\"/></w:tblGrid>"
    "<w:tr><w:trPr><w:cantSplit/><w:trHeight w:val=\"900\" w:hRule=\"exact\"/></w:trPr><w:tc><w:tcPr><w:tcW w:w=\"3000\" w:type=\"dxa\"/><w:tcBorders><w:bottom w:val=\"thick\" w:sz=\"24\" w:space=\"0\" w:color=\"00FF00\"/></w:tcBorders><w:vAlign w:val=\"center\"/></w:tcPr><w:p><w:r><w:t>a</w:t></w:r></w:p></w:tc><w:tc><w:tcPr><w:tcW w:w=\"3000\" w:type=\"dxa\"/></w:tcPr><w:p><w:r><w:t>b</w:t></w:r></w:p></w:tc></w:tr>"
    "</w:tbl><w:p/><w:sectPr><w:headerReference w:type=\"default\" r:id=\"rId1\"/><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1440\" w:right=\"1440\" w:bottom=\"1440\" w:left=\"1440\" w:header=\"720\" w:footer=\"720\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>",
    "word/header1.xml",
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:hdr xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w=\"3000\"/><w:gridCol w:w=\"3000\"/></w:tblGrid><w:tr><w:tc><w:p><w:r><w:t>left</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>right</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p/></w:hdr>", NULL
  };
  size_t n;
  unsigned char *z = pack(parts, &n);
  Doc *d = docx_read(z, n);
  int pass;
  for (pass = 0; pass < 2; pass++) {
    OK(d && d->s.ntb == 1);
    if (!d || d->s.ntb != 1) break;
    const Edge *e = edge_get(d->s.p[0]->pf.edge[EG_BOTTOM]);
    OK(d->s.p[0]->pf.edge[EG_BOTTOM] && e->kind == ED_DOUBLE && e->sz == 6 && e->color == 0xFF0000);
    const CharFmt *f = fmt_get(d->s.p[0]->t[5].f);
    OK(f->bdr && edge_get(f->bdr)->kind == ED_SINGLE && edge_get(f->bdr)->color == 0x0000FF && !fmt_get(d->s.p[0]->t[0].f)->bdr);
    Table *t = d->s.tb[0];
    OK(CELL(t, 0, 0).rh == -900 && CELL(t, 0, 0).whole && CELL(t, 0, 0).valign == 1 && CELL(t, 0, 1).valign == 0);
    OK(edge_get(CELL(t, 0, 0).edge[EG_BOTTOM])->color == 0x00FF00 && edge_get(CELL(t, 0, 0).edge[EG_BOTTOM])->sz == 24);
    OK(edge_get(t->edge[EG_INH])->kind == ED_DOTTED && edge_get(t->edge[EG_TOP])->kind == ED_SINGLE);
    doc_layout(d);
    Doc *h = hf_doc(d, 0, 0);
    OK(h && h->s.ntb == 1);
    if (h) EQ(doc_text(h), "left\tright\n");
    if (pass) break;
    Buf b = {0};
    docx_write(d, &b);
    doc_free(d);
    d = docx_read((unsigned char *)b.p, b.n);
    free(b.p);
  }
  if (d) doc_free(d);
}
static void t_damage(int seed, int rounds) {                                            /* broken files must never crash (run with ASan) */
  Doc *d = sample(), *q;
  Buf f[7] = {{0}};
  char err[300];
  int i, k, r;
  unsigned char *t;
  docx_write(d, &f[0]);
  doc_layout(d);
  rtf_write(d, &f[1]);
  html_write(d, &f[2]);
  zip_store = 1;
  docx_write(d, &f[3]);
  zip_store = 0;
  md_write(d, &f[4], "");
  buf_str(&f[4], "\n\n[a][r] <div>\n\n[r]: x\n\n- [ ] a\n  1. b\n\n     c\n\n`` a ` ``\n");
  f[5] = pages_sample(0);
  f[6] = pages_sample(1);
  doc_free(d);
  g_seed = 42u + (unsigned)seed;
  for (r = 0; r < rounds; r++) for (i = 0; i < 7; i++) {
      size_t n = f[i].n;
      t = xrealloc(NULL, n + 1);
      memcpy(t, f[i].p, n);
      t[n] = 0;
      if (i != 3 && i < 5 && rnd(4) == 0) n = (size_t)rnd((int)n);
      for (k = rnd(30); k >= 0 && n; k--) {
        size_t o = (size_t)rnd((int)n);
        if (rnd(2)) t[o] = (unsigned char)rnd(256);
        else {
          size_t s = (size_t)rnd((int)n), l = (size_t)rnd(60);
          if (s + l < n && o + l < n) memmove(t + o, t + s, l);
        }
      }
      t[n] = 0;
      q = i >= 5 ? pages_read(t, n, NULL, err, sizeof err) : i == 0 || i == 3 ? docx_read(t, n) : i == 1 ? rtf_read(t, n) : i == 4 ? md_read(t, n, "") : html_read(t, n);
      free(t);
      checks++;
      if (q) {
        k = sane(q);
        if (k) {
          bad++;
          printf("FAIL damaged %d round %d: invariant %d\n", i, r, k);
        }
        doc_free(q);
      }
    }
  for (i = 0; i < 7; i++) free(f[i].p);
}
/* buf_fmt writes the numbers of files itself: always what printf would have written */
static void t_fmt(void) {
  static const char *const F[] = { "%g", "%.1g", "%.3g", "%.6g", "%.0f", "%.1f", "%.2f", "%.3f", "%.6f", "%f", "%.2f %.2f re f", "w:%gpt;" };
  static const char *const I[] = { "%d", "%02X", "%04X", "%06x", "%02d", "%05d", "%u", "%x" };
  uint64_t x = 88172645463325252ull;
  char want[400];
  Buf b = {0};
  int i, k = 0;
  for (i = 0; i < 40000; i++) {
    double v, m;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    m = (double)(x % 2000001) - 1e6;
    switch (i % 5) {
    case 0: v = m; break;                                                     /* whole */
    case 1: v = m / 100; break;                                               /* cents */
    case 2: v = pow(10, (double)(int)(x % 15) - 7) * (1 + (double)((int)(x >> 20 & 15) - 7) * 1e-7); break;   /* near a power of ten */
    case 3: v = (m + .5) / pow(10, (double)(x >> 30 & 7)); break;           /* halves */
    default: v = m * 1e-3 * pow(10, (double)(int)(x >> 40 & 15) - 8);
    }
    b.n = 0;
    buf_fmt(&b, F[i % (sizeof F / sizeof *F)], v, v * 3);
    snprintf(want, sizeof want, F[i % (sizeof F / sizeof *F)], v, v * 3);
    k += !strcmp(b.p, want);
    if (strcmp(b.p, want) && bad < 50) printf("  %s %.17g: [%s] want [%s]\n", F[i % (sizeof F / sizeof *F)], v, b.p, want);
    b.n = 0;
    buf_fmt(&b, I[i % (sizeof I / sizeof *I)], (int)m);
    snprintf(want, sizeof want, I[i % (sizeof I / sizeof *I)], (int)m);
    k += !strcmp(b.p, want);
  }
  OK(k == 80000);
  b.n = 0;
  buf_fmt(&b, "%zu %010zu %ld %lu %c%s%% %g %g", (size_t)123456789, (size_t)42, -7L, 9UL, 'q', "ok", -0.0, 1e300);
  snprintf(want, sizeof want, "%zu %010zu %ld %lu %c%s%% %g %g", (size_t)123456789, (size_t)42, -7L, 9UL, 'q', "ok", -0.0, 1e300);
  OK(!strcmp(b.p, want));
  free(b.p);
}
int main(int argc, char **argv) {
  const char *only = argc > 1 ? argv[1] : "", *dir = argc > 2 ? argv[2] : "build/test";
  int part = argc > 3 ? atoi(argv[3]) : 0;   /* parts can run side by side */
#define RUN(n, call) if (!*only || !strcmp(only, n)) { int b0 = bad; call; printf("%-8s %s\n", n, bad == b0 ? "ok" : "FAILED"); }
  RUN("edit", t_edit()) RUN("table", t_table()) RUN("layout", t_layout()) RUN("spacing", t_spacing()) RUN("older", t_older()) RUN("look", t_look()) RUN("random", t_random(1 + part * 50, 50)) RUN("files", t_files(dir)) RUN("md", t_md(1 + part * 400, 400)) RUN("damage", t_damage(part, 100)) RUN("fmt", t_fmt())
  printf("%d checks, %d failed\n", checks, bad);
  return bad != 0;
}
