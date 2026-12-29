/*
 * bWord
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * word.c - the bWord engine: document model and editing, layout, files (DOCX, RTF, HTML, Markdown, text; Pages to read), PDF.
 * No UI; libc and the stb headers in luna-ui only.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "word.h"
#include "../common/tr.h"
static const char *as_written(const char *s) {
  return s;
}
const char *(*text_tr)(const char *) = as_written;
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <iconv.h>
#define HAVE_ICONV 1
#endif
#ifndef _WIN32
#include <dirent.h>
#endif


/* ════════════════════════════════════════════════════════════════════
 * Document: paragraphs shared between undo steps, editing, tables, search
 * ════════════════════════════════════════════════════════════════════ */
#define MAX_UNDO 400
enum { OP_NONE, OP_TYPE, OP_BACK, OP_DEL };
#include "../common/buf.h"
#include "../common/text.h"

/* ── memory, strings ───────────────────────────────────────────────── */
static char *xstrdup(const char *s) {
  size_t n = strlen(s) + 1;
  return memcpy(xrealloc(NULL, n), s, n);
}

void buf_u8(Buf *b, uint32_t c) {
  char t[4];
  buf_add(b, t, (size_t)u8_put(t, c));
}

int is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
         (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

static uint32_t hash_bytes(const void *p, size_t n) {
  const unsigned char *s = p;
  uint32_t h = 2166136261u;
  while (n--) h = (h ^ *s++) * 16777619u;
  return h;
}

static char **g_str;
static int g_nstr, *g_strh, g_strhc;
int str_id(const char *s) {
  if (!s || !*s) return 0;
  if (!g_nstr) {
    g_str = xalloc(sizeof *g_str * 65536);
    g_str[0] = xstrdup("");
    g_nstr = 1;
    g_strhc = 1 << 17;
    g_strh = xalloc(sizeof(int) * (size_t)g_strhc);
  }
  uint32_t h = hash_bytes(s, strlen(s)) & (uint32_t)(g_strhc - 1);
  for (; g_strh[h]; h = (h + 1) & (uint32_t)(g_strhc - 1)) if (!strcmp(g_str[g_strh[h]], s)) return g_strh[h];
  if (g_nstr >= 65536) return 0;
  g_str[g_nstr] = xstrdup(s);
  g_strh[h] = g_nstr;
  return g_nstr++;
}
const char *str_get(int id) {
  return id > 0 && id < g_nstr ? g_str[id] : "";
}

#define FCHUNK 1024
static CharFmt **g_fmt;
static uint32_t g_nfmt, *g_fmth, g_fmthc;
const CharFmt *fmt_get(uint32_t id) {
  return &g_fmt[id / FCHUNK][id % FCHUNK];
}
uint32_t fmt_id(const CharFmt *f) {
  static CharFmt lastf;
  static uint32_t last = 0xFFFFFFFFu;
  if (last != 0xFFFFFFFFu && !memcmp(f, &lastf, sizeof *f)) return last;
  if (g_nfmt * 2 >= g_fmthc) {
    uint32_t i, h, c = g_fmthc ? g_fmthc * 2 : 1024;
    free(g_fmth);
    g_fmth = xalloc(sizeof *g_fmth * c);
    g_fmthc = c;
    for (i = 0; i < g_nfmt; i++) {
      for (h = hash_bytes(fmt_get(i), sizeof *f) & (c - 1); g_fmth[h]; h = (h + 1) & (c - 1)) {} g_fmth[h] = i + 1;
    }
  }
  uint32_t h = hash_bytes(f, sizeof *f) & (g_fmthc - 1);
  for (; g_fmth[h]; h = (h + 1) & (g_fmthc - 1)) if (!memcmp(fmt_get(g_fmth[h] - 1), f, sizeof *f)) goto done;
  if (g_nfmt % FCHUNK == 0) {
    g_fmt = xrealloc(g_fmt, sizeof *g_fmt * (g_nfmt / FCHUNK + 1));
    g_fmt[g_nfmt / FCHUNK] = xalloc(sizeof(CharFmt) * FCHUNK);
  }
  g_fmt[g_nfmt / FCHUNK][g_nfmt % FCHUNK] = *f;
  g_fmth[h] = ++g_nfmt;
done:
  lastf = *f;
  last = g_fmth[h] - 1;
  return last;
}
void fmt_merge(CharFmt *d, const CharFmt *s, int m) {
  if (m & CF_B) d->b = s->b;
  if (m & CF_I) d->i = s->i;
  if (m & CF_U) d->u = s->u;
  if (m & CF_S) d->s = s->s;
  if (m & CF_VA) d->va = s->va;
  if (m & CF_FONT) d->font = s->font;
  if (m & CF_SIZE) d->hps = s->hps;
  if (m & CF_COLOR) d->color = s->color;
  if (m & CF_HILITE) d->hilite = s->hilite;
  if (m & CF_LINK) d->link = s->link;
  if (m & CF_CMT) d->cmt = s->cmt;
  if (m & CF_SP) d->sp = s->sp;
  if (m & CF_BDR) d->bdr = s->bdr;
  if (m & CF_SC) d->sc = s->sc;
  if (m & CF_KERN) d->kern = s->kern;
}

/* ── pictures, footnotes ───────────────────────────────────────────── */
static Image **g_img;
static int g_nimg;
Image *image_get(int id) {
  return id > 0 && id <= g_nimg ? g_img[id - 1] : NULL;
}
static int image_push(Image *im) {
  if (g_nimg >= 65535) {
    free(im);
    return 0;
  }
  g_img = xrealloc(g_img, sizeof *g_img * (size_t)(g_nimg + 1));
  g_img[g_nimg] = im;
  return ++g_nimg;
}
int image_add(const unsigned char *data, int len, float w, float h) {
  int pw = 0, ph = 0, i;
  unsigned char *px;
  const char *ext = len > 8 && !memcmp(data, "\x89PNG", 4) ? "png" : len > 3 && data[0] == 0xFF && data[1] == 0xD8 ? "jpg" :
                    len > 6 && !memcmp(data, "GIF8", 4) ? "gif" : len > 2 && data[0] == 'B' && data[1] == 'M' ? "bmp" : NULL;
  if (!ext) return 0;
  for (i = 1; i <= g_nimg; i++) {                    /* the same picture again */
    Image *q = image_get(i);
    if (q->src == i && q->len == len && !memcmp(q->data, data, (size_t)len)) return w > 0 && h > 0 ? image_resized(i, w, h) : i;
  }
  px = img_rgba(data, len, &pw, &ph);
  if (!px) return 0;
  free(px);
  Image *im = xalloc(sizeof *im);
  im->data = xrealloc(NULL, (size_t)len);
  memcpy(im->data, data, (size_t)len);
  im->len = len;
  strcpy(im->ext, ext);
  im->pw = pw;
  im->ph = ph;
  im->w = w > 0 ? w : (float)pw * .75f;
  im->h = h > 0 ? h : (float)ph * .75f;
  im->src = g_nimg + 1;
  return image_push(im);
}
int image_named(int id, int ref) {
  Image *s = image_get(id), *im;
  int i;
  if (!s) return 0;
  for (i = 1; i <= g_nimg; i++) if (g_img[i - 1]->src == s->src && g_img[i - 1]->w == s->w && g_img[i - 1]->h == s->h && g_img[i - 1]->ref == ref) return i;
  im = xalloc(sizeof *im);
  *im = *s;
  im->ref = ref;
  im->tex = 0;
  return image_push(im);
}
int image_resized(int id, float w, float h) {
  Image *s = image_get(id), *im;
  int i;
  if (!s) return 0;
  if (w < 4) w = 4;
  if (h < 4) h = 4;
  for (i = 1; i <= g_nimg; i++) if (g_img[i - 1]->src == s->src && g_img[i - 1]->w == w && g_img[i - 1]->h == h && g_img[i - 1]->ref == s->ref) return i;
  im = xalloc(sizeof *im);
  *im = *s;
  im->w = w;
  im->h = h;
  im->tex = 0;
  return image_push(im);
}
static Note **g_note;
static int g_nnote;
Note *note_get(int id) {
  return id > 0 && id <= g_nnote ? g_note[id - 1] : NULL;
}
int note_add(const char *s) {
  if (g_nnote >= 65535) return 0;
  Note *n = xalloc(sizeof *n);
  n->text = xstrdup(s);
  g_note = xrealloc(g_note, sizeof *g_note * (size_t)(g_nnote + 1));
  g_note[g_nnote] = n;
  return ++g_nnote;
}
static Shape **g_shape;
static int g_nshape;
Shape *shape_get(int id) {
  return id > 0 && id <= g_nshape ? g_shape[id - 1] : NULL;
}
int shape_add(const Shape *s) {
  if (g_nshape >= 65535) return 0;
  Shape *n = xalloc(sizeof *n);
  *n = *s;
  g_shape = xrealloc(g_shape, sizeof *g_shape * (size_t)(g_nshape + 1));
  g_shape[g_nshape] = n;
  return ++g_nshape;
}

/* ── paragraphs ────────────────────────────────────────────────────── */
Para *para_ref(Para *p) {
  p->ref++;
  return p;
}
void para_free(Para *p) {
  if (!p || --p->ref > 0) return;
  plan_free(p->lay);
  free(p->t);
  free(p);
}
Para *para_new(const Doc *d, int style) {
  Para *p = xalloc(sizeof *p);
  p->ref = 1;
  p->pf = d->s.st[style].pf;
  p->pf.style = (uint8_t)style;
  p->ef = fmt_id(&d->s.st[style].cf);
  return p;
}
static Para *para_dup(const Para *q) {
  Para *p = xalloc(sizeof *p);
  *p = *q;
  p->ref = 1;
  p->lay = NULL;
  p->cap = q->n;
  p->t = xrealloc(NULL, sizeof(Ch) * (size_t)(q->n + 1));
  if (q->n) memcpy(p->t, q->t, sizeof(Ch) * (size_t)q->n);
  return p;
}
Para *para_w(Doc *d, int i) {
  Para *p = d->s.p[i];
  if (p->ref > 1) {
    d->s.p[i] = para_dup(p);
    para_free(p);
    p = d->s.p[i];
  }
  plan_free(p->lay);
  p->lay = NULL;
  return p;
}
void para_put(Para *p, int at, const Ch *t, int n) {
  if (n <= 0) return;
  if (p->n + n > p->cap) {
    p->cap = (p->n + n) * 3 / 2 + 8;
    p->t = xrealloc(p->t, sizeof(Ch) * (size_t)p->cap);
  }
  memmove(p->t + at + n, p->t + at, sizeof(Ch) * (size_t)(p->n - at));
  memcpy(p->t + at, t, sizeof(Ch) * (size_t)n);
  p->n += n;
}
void para_del(Para *p, int at, int n) {
  if (n <= 0) return;
  memmove(p->t + at, p->t + at + n, sizeof(Ch) * (size_t)(p->n - at - n));
  p->n -= n;
}
void doc_insert_para(Doc *d, int at, Para *p) {
  State *s = &d->s;
  if (s->n % 256 == 0) s->p = xrealloc(s->p, sizeof *s->p * (size_t)(s->n + 256));
  memmove(s->p + at + 1, s->p + at, sizeof *s->p * (size_t)(s->n - at));
  s->p[at] = p;
  s->n++;
}
static void remove_paras(Doc *d, int at, int n) {
  State *s = &d->s;
  int i;
  if (n <= 0) return;
  for (i = 0; i < n; i++) para_free(s->p[at + i]);
  memmove(s->p + at, s->p + at + n, sizeof *s->p * (size_t)(s->n - at - n));
  s->n -= n;
  s->p = xrealloc(s->p, sizeof *s->p * (size_t)((s->n + 255) / 256 * 256 + (s->n == 0) * 256));
}

/* ── styles and new documents ──────────────────────────────────────── */
const char *const style_label[ST_COUNT] = { "Normal", "Heading 1", "Heading 2", "Heading 3", "Title", "Subtitle", "Quotation", "Code", "Caption", "Contents 1", "Contents 2", "Contents 3" };
const char *const style_docx[ST_COUNT][2] = { {"Normal", "Normal"}, {"Heading1", "heading 1"}, {"Heading2", "heading 2"}, {"Heading3", "heading 3"},
  {"Title", "Title"}, {"Subtitle", "Subtitle"}, {"Quote", "Quote"}, {"Code", "Code"}, {"Caption", "caption"}, {"TOC1", "toc 1"}, {"TOC2", "toc 2"}, {"TOC3", "toc 3"}
};

static void default_styles(State *s) {
  static const struct {
    int hps, b, i;
    uint32_t col;
    int al, left, before, after, line, keep;
  } D[ST_COUNT] = {
    {21, 0, 0, NO_COLOR, AL_JUSTIFY, 0, 0, 0, 100, 0},   {32, 1, 0, 0x1F3D2B, AL_LEFT, 0, 360, 120, 100, 1}, {26, 1, 0, 0x2C5A3F, AL_LEFT, 0, 280, 80, 100, 1},
    {23, 1, 0, 0x3E6B50, AL_LEFT, 0, 200, 60, 100, 1},   {52, 1, 0, 0x1F3D2B, AL_CENTER, 0, 0, 160, 100, 1}, {26, 0, 0, 0x6B7280, AL_CENTER, 0, 0, 320, 100, 0},
    {21, 0, 1, 0x4B5563, AL_LEFT, 720, 120, 120, 100, 0}, {19, 0, 0, 0x334155, AL_LEFT, 240, 60, 60, 110, 0}, {18, 1, 0, 0x4B5563, AL_CENTER, 0, 60, 160, 100, 0},
    {21, 0, 0, NO_COLOR, AL_LEFT, 0, 60, 20, 100, 0},    {21, 0, 0, NO_COLOR, AL_LEFT, 320, 20, 20, 100, 0}, {21, 0, 0, NO_COLOR, AL_LEFT, 640, 20, 20, 100, 0}
  };
  int i, body = str_id("游明朝"), head = str_id("游ゴシック"), code = str_id("Courier New");
  for (i = 0; i < ST_COUNT; i++) {
    Style *t = &s->st[i];
    memset(t, 0, sizeof *t);
    t->cf.font = (uint16_t)(i == ST_CODE ? code : (i >= ST_H1 && i <= ST_SUBTITLE) || i == ST_CAPTION ? head : body);
    t->cf.hps = (uint16_t)D[i].hps;
    t->cf.kern = 2;
    t->cf.b = (uint8_t)D[i].b;
    t->cf.i = (uint8_t)D[i].i;
    t->cf.color = D[i].col;
    t->cf.hilite = NO_COLOR;
    t->pf.style = (uint8_t)i;
    t->pf.align = (uint8_t)D[i].al;
    t->pf.left = D[i].left;
    t->pf.before = D[i].before;
    t->pf.after = D[i].after;
    t->pf.line = LINE_PCT(D[i].line);
    t->pf.keep = (uint8_t)D[i].keep;
  }
}
Doc *doc_new(void) {
  Doc *d = xalloc(sizeof *d);
  default_styles(&d->s);
  d->s.pg = (PageSetup) {
    .w = 11906, .h = 16838, .l = 1701, .r = 1701, .t = 1701, .b = 1701, .cols = 1, .gap = 425
  };      /* A4, 30 mm */
  d->s.hal = AL_RIGHT;
  d->s.fal = AL_CENTER;
  d->rev_next = 1;
  d->lrev = 0xFFFFFFFFu;
  doc_insert_para(d, 0, para_new(d, ST_NORMAL));
  return d;
}
static void table_unref(Table *t) {
  if (--t->ref == 0) {
    free(t->c);
    free(t);
  }
}
static void state_free(State *s) {
  int i;
  for (i = 0; i < s->n; i++) para_free(s->p[i]);
  for (i = 0; i < s->ntb; i++) table_unref(s->tb[i]);
  free(s->p);
  free(s->tb);
  memset(s, 0, sizeof *s);
}
static State state_copy(const State *s) {
  State c = *s;
  int i;
  c.p = xrealloc(NULL, sizeof *c.p * (size_t)((s->n + 255) / 256 * 256));
  memcpy(c.p, s->p, sizeof *c.p * (size_t)s->n);
  for (i = 0; i < s->n; i++) c.p[i]->ref++;
  c.tb = xrealloc(NULL, sizeof *c.tb * (size_t)(s->ntb + 1));
  for (i = 0; i < s->ntb; i++) {
    c.tb[i] = s->tb[i];
    c.tb[i]->ref++;
  }
  return c;
}
static void drop(State **st, int *n) {
  while (*n) state_free(&(*st)[--*n]);
}
void doc_free(Doc *d) {
  if (!d) return;
  drop(&d->undo, &d->nundo);
  drop(&d->redo, &d->nredo);
  free(d->undo);
  free(d->redo);
  state_free(&d->s);
  layout_free(d->L);
  free(d);
}
int doc_dirty(const Doc *d) {
  return d->s.rev != d->saved_rev;
}
void doc_saved(Doc *d) {
  d->saved_rev = d->s.rev;
  d->op = OP_NONE;
}

void doc_begin(Doc *d, int op) {
  if (!(op && op == d->op && !pos_cmp(d->op_at, d->s.car) && !has_sel(d) && d->nundo && d->s.rev != d->saved_rev)) {
    if (d->nundo == MAX_UNDO) {
      state_free(&d->undo[0]);
      memmove(d->undo, d->undo + 1, sizeof *d->undo * (MAX_UNDO - 1));
      d->nundo--;
    }
    if (!d->undo) d->undo = xalloc(sizeof *d->undo * MAX_UNDO);
    d->undo[d->nundo++] = state_copy(&d->s);
  }
  drop(&d->redo, &d->nredo);
  d->op = op;
  d->s.rev = d->rev_next++;
  d->aff = 0;
}
static int swap_state(Doc *d, State *from, int *nfrom, State **to, int *nto) {
  if (!*nfrom) return 0;
  if (!*to) *to = xalloc(sizeof **to * (MAX_UNDO + 1));
  if (*nto >= MAX_UNDO) return 0;
  (*to)[(*nto)++] = d->s;
  d->s = from[--*nfrom];
  d->op = OP_NONE;
  d->has_pend = 0;
  d->aff = 0;
  return 1;
}
int doc_undo(Doc *d) {
  return swap_state(d, d->undo, &d->nundo, &d->redo, &d->nredo);
}
int doc_redo(Doc *d) {
  return swap_state(d, d->redo, &d->nredo, &d->undo, &d->nundo);
}

/* ── positions ─────────────────────────────────────────────────────── */
int pos_cmp(Pos a, Pos b) {
  return a.p != b.p ? (a.p < b.p ? -1 : 1) : a.o != b.o ? (a.o < b.o ? -1 : 1) : 0;
}
int has_sel(const Doc *d) {
  return pos_cmp(d->s.car, d->s.anc) != 0;
}
void sel_range(const Doc *d, Pos *a, Pos *b) {
  int c = pos_cmp(d->s.car, d->s.anc) < 0;
  *a = c ? d->s.car : d->s.anc;
  *b = c ? d->s.anc : d->s.car;
}
static Pos clamp_pos(const Doc *d, Pos p) {
  if (p.p < 0) return (Pos) {
    0, 0
  };
  if (p.p >= d->s.n) {
    p.p = d->s.n - 1;
    p.o = d->s.p[p.p]->n;
  }
  if (p.o < 0) p.o = 0;
  if (p.o > d->s.p[p.p]->n) p.o = d->s.p[p.p]->n;
  return p;
}
void set_caret(Doc *d, Pos p, int extend) {
  p = clamp_pos(d, p);
  if (pos_cmp(p, d->s.car) || !extend) d->has_pend = 0;
  d->s.car = p;
  if (!extend) d->s.anc = p;
  d->op = OP_NONE;
  d->aff = 0;
}
static void put_caret(Doc *d, Pos p) {
  d->s.car = d->s.anc = d->op_at = clamp_pos(d, p);
}
static int same_cell(const Para *a, const Para *b) {
  return a->tbl == b->tbl && (!a->tbl || (a->row == b->row && a->col == b->col));
}

CharFmt cur_fmt(const Doc *d) {
  CharFmt f;
  Pos a, b;
  const Para *p;
  if (d->has_pend) return d->pend;
  sel_range(d, &a, &b);
  p = d->s.p[a.p];
  if (pos_cmp(a, b)) {
    while (a.o >= d->s.p[a.p]->n && a.p < b.p) {
      a.p++;
      a.o = 0;
    }
    p = d->s.p[a.p];
    f = *fmt_get(a.o < p->n ? p->t[a.o].f : p->ef);
  }
  else {
    f = *fmt_get(a.o > 0 ? p->t[a.o - 1].f : p->n ? p->t[0].f : p->ef);
    if (f.link && !(a.o < p->n && a.o > 0 && fmt_get(p->t[a.o].f)->link == f.link)) {   /* typing after a link leaves it */
      const CharFmt *e = fmt_get(p->ef);
      f.link = 0;
      f.u = e->u;
      f.color = e->color;
    }
    if (f.cmt && !(a.o < p->n && a.o > 0 && fmt_get(p->t[a.o].f)->cmt == f.cmt)) f.cmt = 0;
  }
  if (f.kind) {
    f.kind = 0;
    f.obj = 0;
    f.va = 0;
  }
  f.chg = 0;
  return f;
}

/* ── borders ───────────────────────────────────────────────────────── */
static Edge *g_edge;
static int g_nedge;
int edge_id(const Edge *e) {
  int i;
  for (i = 0; i < g_nedge; i++) if (!memcmp(&g_edge[i], e, sizeof *e)) return i + 1;
  if (g_nedge >= 65535) return 0;
  g_edge = xrealloc(g_edge, sizeof *g_edge * (size_t)(g_nedge + 1));
  g_edge[g_nedge++] = *e;
  return g_nedge;
}
const Edge *edge_get(int id) {
  static const Edge none = { NO_COLOR, ED_NONE, 0, 0, 0 };
  return id > 0 && id <= g_nedge ? &g_edge[id - 1] : &none;
}
/* The lines (even entries) and gaps across a border, in widths of the line. */
static const float ED_ACROSS[ED_KINDS][5] = { {0}, {1}, {1, 1, 1}, {1, 1, 1, 1, 1}, {1}, {1}, {1}, {1}, {1}, {1, .25f, .25f}, {.25f, .25f, 1} };
float edge_width(const Edge *e) {
  float w = 0;
  int i;
  if (e->kind >= ED_KINDS) return 0;
  for (i = 0; i < 5; i++) w += ED_ACROSS[e->kind][i];
  return w * (float)e->sz / 8;
}
void deco_rects(const VDeco *v, void (*rc)(void *u, float x, float y, float w, float h, uint32_t rgb), void *u) {
  static const float along[ED_KINDS][6] = { [ED_DOTTED] = {1, 1}, [ED_DASHED] = {3, 1}, [ED_DASHGAP] = {4, 1}, [ED_DOTDASH] = {3, 3, 6.75f, 3}, [ED_DOTDOT] = {3, 3, 6.75f, 3, 3, 3} };
  const Edge *e = edge_get(v->edge);
  float pt = (float)e->sz / 8, at = v->vert ? v->x - edge_width(e) / 2 : v->y, len = v->vert ? v->h : v->w, from = v->vert ? v->y : v->x, p, s;
  uint32_t rgb = e->color == NO_COLOR ? 0 : e->color;
  int i, k;
  if (!v->edge) {
    rc(u, v->x, v->y, v->w, v->h, v->shade);
    return;
  }
  if (e->kind == ED_NONE || e->kind >= ED_KINDS) return;
  for (i = 0; i < 5; i++) {
    float w = ED_ACROSS[e->kind][i] * pt;
    if (!(i & 1) && w > 0) for (p = 0, k = 0; p < len; p += s, k = along[e->kind][k + 1] > 0 && k < 5 ? k + 1 : 0) {
        s = along[e->kind][0] > 0 ? along[e->kind][k] * (pt < .25f ? .25f : pt) : len;
        float l = p + s > len ? len - p : s;
        if (k & 1) continue;
        if (v->vert) rc(u, at, from + p, w, l, rgb);
        else rc(u, from + p, at, l, w, rgb);
      }
    at += w;
  }
}
static int edge_line(void) {                             /* the usual border of a table */
  static int id;
  Edge e = { NO_COLOR, ED_SINGLE, 4, 0, 0 };
  return id ? id : (id = edge_id(&e));
}

/* ── tables: lookup ────────────────────────────────────────────────── */
Table *tbl_find(const Doc *d, int id) {
  int i;
  for (i = 0; i < d->s.ntb; i++) if (d->s.tb[i]->id == id) return d->s.tb[i];
  return NULL;
}
static Table *tbl_dup(const Table *t) {
  Table *q = xrealloc(NULL, sizeof *q);
  size_t n = sizeof(Cell) * (size_t)(t->rows * t->cols);
  *q = *t;
  q->ref = 1;
  q->c = xalloc(n);
  memcpy(q->c, t->c, n);
  return q;
}
static Table *tbl_w(Doc *d, int id) {
  int i;
  for (i = 0; i < d->s.ntb; i++) if (d->s.tb[i]->id == id) {
      Table *t = d->s.tb[i];
      if (t->ref > 1) {
        d->s.tb[i] = tbl_dup(t);
        t->ref--;
      }
      return d->s.tb[i];
    }
  return NULL;
}
static int g_tid;
static void tbl_push(Doc *d, Table *t) {
  d->s.tb = xrealloc(d->s.tb, sizeof *d->s.tb * (size_t)(d->s.ntb + 1));
  d->s.tb[d->s.ntb++] = t;
}
static void tbl_drop(Doc *d, int id) {
  int i;
  for (i = 0; i < d->s.ntb; i++) if (d->s.tb[i]->id == id) {
      table_unref(d->s.tb[i]);
      d->s.tb[i] = d->s.tb[--d->s.ntb];
      return;
    }
}
Table *tbl_new(Doc *d, int rows, int cols, int width) {
  Table *t = xalloc(sizeof *t);
  int i;
  t->ref = 1;
  t->id = ++g_tid;
  t->rows = rows;
  t->cols = cols;
  t->borders = 1;
  t->c = xalloc(sizeof(Cell) * (size_t)(rows * cols));
  for (i = 0; i < cols; i++) t->colw[i] = width / cols;
  t->pad[1] = t->pad[3] = 108;
  for (i = 0; i < rows * cols; i++) t->c[i] = (Cell) {
    .cs = 1, .rs = 1, .shade = NO_COLOR
  };
  tbl_push(d, t);
  return t;
}
int tbl_first(const Doc *d, int id, int row, int col) {
  int i;
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->tbl == id && d->s.p[i]->row == row && d->s.p[i]->col == col) return i;
  return -1;
}
int tbl_last(const Doc *d, int id) {
  int i;
  for (i = d->s.n - 1; i >= 0; i--) if (d->s.p[i]->tbl == id) return i;
  return -1;
}

void doc_normalize(Doc *d) {
  if (!d->s.n || d->s.p[d->s.n - 1]->tbl) doc_insert_para(d, d->s.n, para_new(d, ST_NORMAL));
  d->s.car = clamp_pos(d, d->s.car);
  d->s.anc = clamp_pos(d, d->s.anc);
}

/* ── tracked changes ───────────────────────────────────────────────── */
int chg_kind(int id) {
  int k = id ? str_get(id)[0] : 0;
  return k == 'B' ? 'D' : k;
}
int chg_id(int kind, const char *who, const char *when) {
  char s[300];
  snprintf(s, sizeof s, "%c\x1f%.200s\x1f%.60s", kind, who, when);
  return str_id(s);
}
void chg_parts(int id, char *who, size_t cap, char *when, size_t wcap) {
  const char *s = str_get(id), *t;
  int n;
  *who = *when = 0;
  if (!*s || s[1] != 31) return;
  s += 2;
  n = (int)strcspn(s, "\x1f");
  snprintf(who, cap, "%.*s", n, s);
  if (s[n]) {
    t = s + n + 1;
    snprintf(when, wcap, "%.*s", (int)strcspn(t, "\x1f"), t);
  }
}
int chg_origin(int id) {
  const char *s = str_get(id);
  char t[300];
  int i;
  if (*s != 'B') return 0;
  for (i = 0; i < 3; i++) {
    if (!(s = strchr(s, 31))) return 0;
    s++;
  }
  snprintf(t, sizeof t, "I\x1f%s", s);
  return str_id(t);
}
int chg_join(int a, int b) {
  char s[600];
  int t;
  if (!a || !b || chg_kind(a) == chg_kind(b)) return a ? a : b;
  if (chg_kind(a) == 'I') {
    t = a;  /* a deletes, b inserted */
    a = b;
    b = t;
  }
  if (chg_origin(a)) return a;
  snprintf(s, sizeof s, "B%s%s", str_get(a) + 1, str_get(b) + 1);
  return str_id(s);
}
static int chg_same_who(int a, int b) {
  char x[256], y[256], t[80];
  chg_parts(a, x, sizeof x, t, sizeof t);
  chg_parts(b, y, sizeof y, t, sizeof t);
  return !strcmp(x, y);
}
static char g_author[121];
const char *author(void) {
  return *g_author ? g_author : _("Author");
}
void author_set(const char *s) {                       /* control characters separate the fields of a change, so none get in */
  size_t n = 0, k;
  while (*s == ' ') s++;
  for (; *s; s += k) {
    for (k = 1; ((unsigned char)s[k] & 0xC0) == 0x80; k++) {}
    if ((unsigned char)*s < 32 || *s == 127) continue;
    if (n + k >= sizeof g_author) break;
    memcpy(g_author + n, s, k);
    n += k;
  }
  while (n && g_author[n - 1] == ' ') n--;
  g_author[n] = 0;
}
static uint16_t chg_now(const Doc *d, int kind) {      /* to the minute, so a stretch of typing is one change */
  char s[64];
  time_t t = time(NULL);
  if (!d->track) return 0;
  strftime(s, sizeof s, "%Y-%m-%dT%H:%M:00Z", gmtime(&t));
  return (uint16_t)chg_id(kind, author(), s);
}
const CharFmt *chg_look(const CharFmt *f, CharFmt *t) {
  int k = chg_kind(f->chg);
  if (!k) return f;
  *t = *f;
  t->color = k == 'D' ? 0xC62828 : 0x1F63C6;
  if (k == 'D') t->s = 1;
  if ((k == 'I' || chg_origin(f->chg)) && !t->u) t->u = U_SINGLE;
  return t;
}
enum { SW_DELETE, SW_ACCEPT, SW_REJECT, SW_REJECT_ALL };   /* rejecting the deletion of an insertion gives the insertion back; ALL takes both away */
/* What becomes of something with this mark: 1 it goes, 0 it stays with *to as its new mark. */
static int chg_fate(int id, int mode, uint16_t del, uint16_t *to) {
  int k = chg_kind(id), in = chg_origin(id);
  *to = 0;
  if (mode == SW_DELETE) {
    if (k == 'I' && chg_same_who(id, del)) return 1;                      /* one's own insertion leaves no trace */
    *to = (uint16_t)(k == 'D' ? id : chg_join(del, id));
    return 0;
  }
  if (mode == SW_ACCEPT) return k == 'D';
  if (in && mode == SW_REJECT) {
    *to = (uint16_t)in;
    return 0;
  }
  return k == 'I' || in;
}
static int sweep(Para *p, int a, int b, int mode, uint16_t del) {      /* returns how much of [a, b) is left */
  int k, w = a, gone = 0;
  uint32_t from = 0xFFFFFFFFu, to = 0;
  for (k = a; k < b; k++) {
    if (p->t[k].f != from) {
      CharFmt f = *fmt_get(from = p->t[k].f);
      gone = chg_fate(f.chg, mode, del, &f.chg);
      to = fmt_id(&f);
    }
    if (!gone) p->t[w++] = (Ch) {
      p->t[k].c, to
    };
  }
  para_del(p, w, b - w);
  return w - a;
}
static void cut_run(Doc *d, int i, int so, int j, int eo);
/* Goes from the end to the start, so joining paragraphs leaves the places still to visit alone. */
static Pos sweep_range(Doc *d, Pos a, Pos b, int mode) {
  int i;
  uint16_t del = mode == SW_DELETE ? chg_now(d, 'D') : 0, to;
  Pos end = b;
  for (i = b.p; i >= a.p; i--) {
    Para *p = para_w(d, i);
    int s = i == a.p ? a.o : 0, n = sweep(p, s, i == b.p ? b.o : p->n, mode, del);
    if (i == b.p) {
      end.o = s + n;
      continue;
    }
    if (i + 1 < d->s.n && same_cell(p, d->s.p[i + 1])) {
      if (chg_fate(p->mark, mode, del, &to)) {
        n = p->n;
        cut_run(d, i, n, i + 1, 0);
        if (end.p == i + 1) end = (Pos) {
          i, end.o + n
        };
        else end.p--;
      } else p->mark = to;
    } else if (mode != SW_DELETE) p->mark = 0;
  }
  return end;
}
/* The change of a character, or of the paragraph mark behind the last one. */
static int chg_get(const Doc *d, Pos p) {
  const Para *q = d->s.p[p.p];
  return p.o < q->n ? fmt_get(q->t[p.o].f)->chg : p.p + 1 < d->s.n && same_cell(q, d->s.p[p.p + 1]) ? q->mark : 0;
}
static int chg_same(int a, int b) {                    /* same kind, same author */
  const char *s = str_get(a), *t = str_get(b);
  size_t n;
  if (!a || !b || a == b) return a && b;
  n = 2 + strcspn(s + 2, "\x1f");
  return !strncmp(s, t, n) && t[n] == 31;
}
static int unit_prev(const Doc *d, Pos *p) {
  if (p->o) p->o--;
  else if (p->p) {
    p->p--;
    p->o = d->s.p[p->p]->n;
  }
  else return 0;
  return 1;
}
static int unit_next(const Doc *d, Pos *p) {
  if (p->o < d->s.p[p->p]->n) p->o++;
  else if (p->p + 1 < d->s.n) {
    p->p++;
    p->o = 0;
  }
  else return 0;
  return 1;
}
int change_at(const Doc *d, Pos p, Pos *a, Pos *b) {
  int id = chg_get(d, p);
  Pos s = p, e;
  if (!id) {
    if (!unit_prev(d, &s) || !(id = chg_get(d, s))) return 0;
  }
  e = s;
  {
    Pos q = s;
    while (unit_prev(d, &q) && chg_same(chg_get(d, q), id)) s = q;
  }
  do {
    if (!unit_next(d, &e)) break;
  }
  while (chg_same(chg_get(d, e), id));
  if (a) *a = s;
  if (b) *b = e;
  return id;
}
int change_next(const Doc *d, Pos p, Pos *at) {
  Pos q = {0, 0}, first = { -1, 0 };
  int last = 0, id, fid = 0;
  do {
    if ((id = chg_get(d, q)) && !chg_same(id, last)) {
      if (!fid) {
        fid = id;
        first = q;
      }
      if (pos_cmp(q, p) > 0) {
        *at = q;
        return id;
      }
    }
    last = id;
  } while (unit_next(d, &q));
  *at = first;
  return fid;
}
int change_prev(const Doc *d, Pos p, Pos *at) {
  Pos q = {0, 0}, s = p, best = { -1, 0 };
  int last = 0, id, any = 0, found = 0;
  change_at(d, p, &s, NULL);
  do {
    if ((id = chg_get(d, q)) && !chg_same(id, last)) {
      if (pos_cmp(q, s) < 0) {
        best = q;
        found = id;
      }
      else if (!found) {
        best = q;
        any = id;
      }
    }
    last = id;
  } while (unit_next(d, &q));
  *at = best;
  return found ? found : any;            /* none before: the last of all */
}
int ed_change(Doc *d, int accept) {
  Pos a, b, q;
  if (has_sel(d)) {
    sel_range(d, &a, &b);
    if (!chg_get(d, a) && (!change_next(d, a, &q) || pos_cmp(q, a) < 0 || pos_cmp(q, b) >= 0)) return 0;
  }
  else if (!change_at(d, d->s.car, &a, &b)) return 0;
  doc_begin(d, OP_NONE);
  b = sweep_range(d, a, b, accept ? SW_ACCEPT : SW_REJECT);
  doc_normalize(d);
  put_caret(d, b);
  return 1;
}
int ed_change_all(Doc *d, int accept) {
  Pos q, c = d->s.car;
  if (!change_next(d, (Pos) {
  0, 0
}, &q)) return 0;
  doc_begin(d, OP_NONE);
  sweep_range(d, (Pos) {
    0, 0
  }, (Pos) {
    d->s.n - 1, d->s.p[d->s.n - 1]->n
  }, accept ? SW_ACCEPT : SW_REJECT_ALL);
  doc_normalize(d);
  put_caret(d, c);
  return 1;
}
Doc *doc_final(const Doc *d) {
  Doc *n = doc_new();
  state_free(&n->s);
  n->s = state_copy(&d->s);
  ed_change_all(n, 1);
  return n;
}

/* ── deleting a range ──────────────────────────────────────────────── */
/* Removes [so, end of j at eo) inside one container and joins paragraph j to i. */
static void cut_run(Doc *d, int i, int so, int j, int eo) {
  Para *p = para_w(d, i);
  if (i == j) {
    para_del(p, so, eo - so);
    return;
  }
  const Para *q = d->s.p[j];
  para_del(p, so, p->n - so);
  if (!so && p->n == 0 && eo < q->n) {
    ParaFmt pf = q->pf;  /* the surviving text keeps its paragraph look */
    p->pf = pf;
    p->ef = q->ef;
  }
  para_put(p, so, q->t + eo, q->n - eo);
  p->mark = q->mark;
  remove_paras(d, i + 1, j - i);
}
static Pos delete_range(Doc *d, Pos a, Pos b) {        /* returns the place behind what is left of it */
  int i, j, ta = d->s.p[a.p]->tbl, tb = d->s.p[b.p]->tbl;
  if (pos_cmp(a, b) >= 0) return a;
  if (d->track) return sweep_range(d, a, b, SW_DELETE);
  if (same_cell(d->s.p[a.p], d->s.p[b.p])) cut_run(d, a.p, a.o, b.p, b.o);   /* takes tables in between along */
  else for (j = b.p; j >= a.p; j = i - 1) {
      const Para *q = d->s.p[j];
      for (i = j; i > a.p && same_cell(d->s.p[i - 1], q); i--) {}
      if (i > a.p && j < b.p && (!q->tbl || (q->tbl != ta && q->tbl != tb))) remove_paras(d, i, j - i + 1);
      else cut_run(d, i, i == a.p ? a.o : 0, j, j == b.p ? b.o : q->n);     /* cells are emptied, not removed */
    }
  for (i = d->s.ntb - 1; i >= 0; i--) if (tbl_last(d, d->s.tb[i]->id) < 0) tbl_drop(d, d->s.tb[i]->id);
  doc_normalize(d);
  return a;
}
static void delete_sel(Doc *d) {
  Pos a, b;
  sel_range(d, &a, &b);
  put_caret(d, delete_range(d, a, b));
}

/* ── typing ────────────────────────────────────────────────────────── */
static void ins_char(Doc *d, uint32_t c, uint32_t f) {
  Pos p = d->s.car;
  Ch t = { c, f };
  Para *q = para_w(d, p.p);
  if (d->track) {
    CharFmt g = *fmt_get(f);
    g.chg = chg_now(d, 'I');
    t.f = fmt_id(&g);
  }
  para_put(q, p.o, &t, 1);
  if (q->n == 1) q->ef = f;
  p.o++;
  put_caret(d, p);
}
void ed_type(Doc *d, uint32_t c) {
  CharFmt f = cur_fmt(d);
  if ((c < 32 && c != '\t' && c != '\n' && c != '\f') || c == 0x7F || c == 0xFFFC || c > 0x10FFFF) return;
  int sel = has_sel(d);
  doc_begin(d, OP_TYPE);
  if (sel) delete_sel(d);
  ins_char(d, c, fmt_id(&f));
  if (c == ' ' || c == 0x3002 || c == '.') d->op = OP_NONE;                /* undo goes back phrase by phrase */
  d->has_pend = 0;
}
static void split_para(Doc *d) {
  Pos p = d->s.car;
  Para *q = para_w(d, p.p), *r = para_dup(q);
  para_del(r, 0, p.o);
  para_del(q, p.o, q->n - p.o);
  r->bm = 0;
  r->md = 0;
  r->pf.pgbrk = 0;
  q->mark = chg_now(d, 'I');                 /* the old mark goes with the right piece */
  if (q->n) q->ef = q->t[q->n - 1].f;
  if (fmt_get(q->ef)->kind || fmt_get(q->ef)->link || fmt_get(q->ef)->cmt || fmt_get(q->ef)->chg) {
    CharFmt f = *fmt_get(q->ef);
    if (f.kind || f.link) f.va = 0;
    f.kind = 0;
    f.obj = f.link = f.cmt = f.chg = 0;
    q->ef = fmt_id(&f);
  }
  if (!r->n) {
    int st = q->pf.style;
    r->ef = q->ef;
    if ((st >= ST_H1 && st <= ST_SUBTITLE) || st == ST_CAPTION) {         /* body text follows a heading */
      r->pf = d->s.st[ST_NORMAL].pf;
      r->ef = fmt_id(&d->s.st[ST_NORMAL].cf);
    }
  }
  doc_insert_para(d, p.p + 1, r);
  put_caret(d, (Pos) {
    p.p + 1, 0
  });
}
int ed_autofmt(Doc *d) {
  static const char *const key[] = { "# ", "## ", "### ", "> ", "- ", "* ", "1. " };
  static const int what[] = { ST_H1, ST_H2, ST_H3, ST_QUOTE, -LS_BULLET, -LS_BULLET, -LS_NUMBER };
  Pos c = d->s.car;
  const Para *p = d->s.p[c.p];
  int i, k, n0 = d->nundo, end = 0, from, m;
  if (has_sel(d) || c.o < 2 || p->pf.style == ST_CODE || n0 > MAX_UNDO - 6) return 0;
#define IT(a, n) do { set_caret(d, (Pos){ c.p, a }, 0); set_caret(d, (Pos){ c.p, (a) + (n) }, 1); } while (0)
  if (p->t[c.o - 1].c == ' ' && c.o <= 4 && !p->pf.list && p->pf.style == ST_NORMAL) {
    for (i = 0; i < 7; i++) {
      for (k = 0; key[i][k] && k < c.o && p->t[k].c == (uint32_t)key[i][k]; k++) {} if (k == c.o && !key[i][k]) break;
    }
    if (i == 7) return 0;
    d->op = OP_NONE;
    IT(0, c.o);
    ed_backspace(d);
    set_caret(d, (Pos) {
      c.p, 0
    }, 0);
    if (what[i] < 0) ed_list(d, -what[i]);
    else ed_style(d, what[i]);
    end = d->s.car.o;
  } else {
    uint32_t q = p->t[c.o - 1].c;
    CharFmt f, g;
    m = q == '*' ? 2 : 1;
    if ((q != '*' && q != '`') || c.o < 2 * m + 1 || (m == 2 && p->t[c.o - 2].c != '*')) return 0;
    for (from = c.o - m - 1; from >= 0 && p->t[from].c != q && p->t[from].c != '\n'; from--) {}
    if (from < m - 1 || p->t[from].c != q || (m == 2 && p->t[from - 1].c != q) || (from >= m && p->t[from - m].c == q)) return 0;
    if (from == c.o - m - 1 || p->t[from + 1].c <= 32 || p->t[c.o - m - 1].c <= 32) return 0;
    from -= m - 1;
    k = c.o - from - 2 * m;
    g = cur_fmt(d);
    f = g;
    if (m == 2) f.b = 1;
    else f.font = d->s.st[ST_CODE].cf.font;
    d->op = OP_NONE;
    IT(c.o - m, m);
    ed_backspace(d);
    i = d->s.p[c.p]->n;
    IT(from, m);
    ed_backspace(d);
    if (d->s.p[c.p]->n == i) from += m;                                   /* recorded as deleted: the marks are still there */
    IT(from, k);
    ed_char_fmt(d, &f, m == 2 ? CF_B : CF_FONT);
    end = d->s.car.o;
    set_caret(d, (Pos) {
      c.p, end
    }, 0);
    d->pend = g;
    d->has_pend = 1;
  }
#undef IT
  while (d->nundo > n0 + 1) state_free(&d->undo[--d->nundo]);              /* one step: undo brings the typed characters back */
  d->op = OP_NONE;
  return 1;
}
void ed_enter(Doc *d) {
  CharFmt f = cur_fmt(d);
  int pend = d->has_pend;
  const Para *p = d->s.p[d->s.car.p];
  if (!has_sel(d) && !p->n && p->pf.list) {
    ed_list(d, LS_NONE);  /* Enter on an empty item ends the list */
    return;
  }
  doc_begin(d, OP_NONE);
  if (has_sel(d)) delete_sel(d);
  split_para(d);
  if (pend) {
    d->pend = f;
    d->has_pend = 1;
  }
}
static void type_run(Doc *d, const char *s, CharFmt f) {
  f.chg = chg_now(d, 'I');
  uint32_t id = fmt_id(&f), c;
  Ch *t = xrealloc(NULL, sizeof(Ch) * (strlen(s) + 1));
  int n = 0;
  while ((c = (uint32_t)u8_get(&s))) {
    if (c == '\r') {
      if (*s == '\n') continue;
      c = '\n';
    }
    if (c == '\n') {
      Pos p = d->s.car;
      para_put(para_w(d, p.p), p.o, t, n);
      p.o += n;
      put_caret(d, p);
      n = 0;
      split_para(d);
      continue;
    }
    if (c >= 32 ? c != 0x7F && c != 0xFFFC && c != 0xFEFF : c == '\t') t[n++] = (Ch) {
      c, id
    };
  }
  Pos p = d->s.car;
  para_put(para_w(d, p.p), p.o, t, n);
  p.o += n;
  put_caret(d, p);
  free(t);
}
void ed_text(Doc *d, const char *s) {
  CharFmt f = cur_fmt(d);
  doc_begin(d, OP_NONE);
  if (has_sel(d)) delete_sel(d);
  type_run(d, s, f);
  d->has_pend = 0;
}
static int is_combining(uint32_t c) {
  return (c >= 0x300 && c < 0x370) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0x200D || c == 0x3099 || c == 0x309A || (c >= 0x1F3FB && c <= 0x1F3FF);
}
void ed_backspace(Doc *d) {
  Pos p = d->s.car;
  const Para *q = d->s.p[p.p];
  if (has_sel(d)) {
    doc_begin(d, OP_NONE);
    delete_sel(d);
    return;
  }
  if (!p.o) {
    if (q->pf.list) {
      ed_list(d, LS_NONE);
      return;
    }
    if (q->pf.left > 0 || q->pf.first > 0) {
      ParaFmt f = q->pf;
      if (f.first > 0) f.first = 0;
      else f.left = f.left > 420 ? f.left - 420 : 0;
      ed_para_fmt(d, &f, PF_LEFT | PF_FIRST);
      return;
    }
    if (!p.p) return;
    if (!same_cell(d->s.p[p.p - 1], q)) {                                 /* after a table: only an empty paragraph can go */
      if (!q->tbl && !q->n && p.p + 1 < d->s.n && !d->s.p[p.p + 1]->tbl) {
        doc_begin(d, OP_NONE);
        remove_paras(d, p.p, 1);
        put_caret(d, (Pos) {
          p.p - 1, 1 << 30
        });
      }
      else if (!q->tbl || !d->s.p[p.p - 1]->tbl) set_caret(d, (Pos) {
        p.p - 1, 1 << 30
      }, 0);
      return;
    }
    doc_begin(d, OP_NONE);
    Pos a = { p.p - 1, d->s.p[p.p - 1]->n };
    if (!a.o && !d->track) {
      remove_paras(d, a.p, 1);
      put_caret(d, a);
    }
    else {
      delete_range(d, a, p);
      put_caret(d, a);
    }
    return;
  }
  doc_begin(d, OP_BACK);
  int n = 1;
  while (p.o - n > 0 && (is_combining(q->t[p.o - n].c) || q->t[p.o - n - 1].c == 0x200D)) n++;
  delete_range(d, (Pos) {
    p.p, p.o - n
  }, p);
  p.o -= n;
  put_caret(d, p);
}
void ed_delete(Doc *d) {
  Pos p = d->s.car;
  const Para *q = d->s.p[p.p];
  if (has_sel(d)) {
    doc_begin(d, OP_NONE);
    delete_sel(d);
    return;
  }
  if (p.o < q->n) {
    int n = 1;
    while (p.o + n < q->n && (is_combining(q->t[p.o + n].c) || q->t[p.o + n - 1].c == 0x200D)) n++;
    doc_begin(d, OP_DEL);
    put_caret(d, delete_range(d, p, (Pos) {
      p.p, p.o + n
    }));
    return;
  }
  if (p.p + 1 >= d->s.n || !same_cell(q, d->s.p[p.p + 1])) return;
  doc_begin(d, OP_NONE);
  put_caret(d, delete_range(d, p, (Pos) {
    p.p + 1, 0
  }));
}
void ed_object(Doc *d, int kind, int obj) {
  CharFmt f = cur_fmt(d);
  if (!obj) return;
  f.kind = (uint8_t)kind;
  f.obj = (uint16_t)obj;
  f.va = kind == K_NOTE ? VA_SUPER : VA_BASE;
  f.link = 0;
  doc_begin(d, OP_NONE);
  if (has_sel(d)) {
    if (kind == K_NOTE) put_caret(d, pos_cmp(d->s.car, d->s.anc) < 0 ? d->s.anc : d->s.car);
    else delete_sel(d);
  }
  ins_char(d, 0xFFFC, fmt_id(&f));
  Para *p = d->s.p[d->s.car.p];
  if (p->n == 1) {
    f.kind = 0;
    f.obj = 0;
    f.va = 0;
    p->ef = fmt_id(&f);
  }
}

/* ── formatting ────────────────────────────────────────────────────── */
static void fmt_range(Doc *d, Pos a, Pos b, const CharFmt *f, int mask) {
  int i, k;
  for (i = a.p; i <= b.p; i++) {
    Para *p = para_w(d, i);
    uint32_t from = 0xFFFFFFFFu, to = 0;
    int e = i == b.p ? b.o : p->n;
    for (k = i == a.p ? a.o : 0; k < e; k++) {
      if (p->t[k].f != from) {
        CharFmt c = *fmt_get(from = p->t[k].f);
        fmt_merge(&c, f, c.kind == K_NOTE ? mask & ~CF_VA : mask);
        to = fmt_id(&c);
      }
      p->t[k].f = to;
    }
    if (e == p->n && (i < b.p || !p->n)) {
      CharFmt c = *fmt_get(p->ef);
      fmt_merge(&c, f, mask & ~(CF_LINK | CF_CMT));
      p->ef = fmt_id(&c);
    }
  }
}
void ed_char_fmt(Doc *d, const CharFmt *f, int mask) {
  Pos a, b;
  if (!has_sel(d)) {
    CharFmt c = cur_fmt(d);
    fmt_merge(&c, f, mask);
    if (!d->s.p[d->s.car.p]->n) {
      doc_begin(d, OP_NONE);
      para_w(d, d->s.car.p)->ef = fmt_id(&c);
    }
    d->pend = c;
    d->has_pend = 1;
    return;
  }
  sel_range(d, &a, &b);
  doc_begin(d, OP_NONE);
  fmt_range(d, a, b, f, mask);
}
void ed_clear_fmt(Doc *d) {
  Pos a, b;
  int i;
  if (!has_sel(d)) {
    CharFmt f = d->s.st[d->s.p[d->s.car.p]->pf.style].cf;
    ed_char_fmt(d, &f, CF_LOOK);
    return;
  }
  sel_range(d, &a, &b);
  doc_begin(d, OP_NONE);
  for (i = a.p; i <= b.p; i++) fmt_range(d, (Pos) {
    i, i == a.p ? a.o : 0
  }, (Pos) {
    i, i == b.p ? b.o : d->s.p[i]->n
  }, &d->s.st[d->s.p[i]->pf.style].cf, CF_LOOK);
}
/* Paragraphs touched by the selection; one that ends exactly at a paragraph start leaves that one out. */
static void sel_paras(const Doc *d, int *a, int *b) {
  Pos p, q;
  sel_range(d, &p, &q);
  *a = p.p;
  *b = q.p > p.p && !q.o ? q.p - 1 : q.p;
}
void ed_para_fmt(Doc *d, const ParaFmt *f, int m) {
  int i, a, b;
  sel_paras(d, &a, &b);
  doc_begin(d, OP_NONE);
  for (i = a; i <= b; i++) {
    ParaFmt *q = &para_w(d, i)->pf;
    if (m & PF_ALIGN) q->align = f->align;
    if (m & PF_LEFT) q->left = f->left < 0 ? 0 : f->left;
    if (m & PF_FIRST) q->first = f->first < -q->left ? -q->left : f->first;
    if (m & PF_RIGHT) q->right = f->right < 0 ? 0 : f->right;
    if (m & PF_BEFORE) q->before = f->before;
    if (m & PF_AFTER) q->after = f->after;
    if (m & PF_LINE) {
      q->line = f->line;
      q->rule = f->rule;
    }
    if (m & PF_PGBRK) q->pgbrk = f->pgbrk;
  }
}
void ed_style(Doc *d, int st) {
  int i, a, b;
  if (st < 0 || st >= ST_COUNT) return;
  sel_paras(d, &a, &b);
  doc_begin(d, OP_NONE);
  d->has_pend = 0;
  for (i = a; i <= b; i++) {
    Para *p = para_w(d, i);
    uint8_t pg = p->pf.pgbrk;
    fmt_range(d, (Pos) {
      i, 0
    }, (Pos) {
      i, p->n
    }, &d->s.st[st].cf, CF_LOOK);
    p->pf = d->s.st[st].pf;
    p->pf.style = (uint8_t)st;
    p->pf.pgbrk = pg;
    p->ef = fmt_id(&d->s.st[st].cf);
  }
}
static int cf_diff(const CharFmt *a, const CharFmt *b) {
  return (a->b != b->b ? CF_B : 0) | (a->i != b->i ? CF_I : 0) | (a->u != b->u ? CF_U : 0) | (a->s != b->s ? CF_S : 0) | (a->va != b->va ? CF_VA : 0) |
         (a->font != b->font ? CF_FONT : 0) | (a->hps != b->hps ? CF_SIZE : 0) | (a->color != b->color ? CF_COLOR : 0) | (a->hilite != b->hilite ? CF_HILITE : 0);
}
/* Redefines a style from the caret and carries the change to every paragraph that uses it; text
 * formatted differently from the old style keeps those differences. */
void ed_style_from_sel(Doc *d, int st) {
  Pos a, b;
  int i, k;
  CharFmt nf = cur_fmt(d);
  ParaFmt np, op;
  Style old = d->s.st[st];
  sel_range(d, &a, &b);
  np = d->s.p[a.p]->pf;
  np.style = (uint8_t)st;
  np.pgbrk = 0;
  np.list = 0;
  np.num = 0;
  np.lvl = 0;
  nf.link = nf.cmt = 0;
  doc_begin(d, OP_NONE);
  d->s.st[st].cf = nf;
  d->s.st[st].pf = np;
  op = old.pf;
  int ch = cf_diff(&old.cf, &nf);
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.style == st) {
      Para *p = para_w(d, i);
      ParaFmt *q = &p->pf;
      for (k = 0; k <= p->n; k++) {
        uint32_t *id = k < p->n ? &p->t[k].f : &p->ef;
        CharFmt f = *fmt_get(*id);
        fmt_merge(&f, &nf, ch & ~cf_diff(&f, &old.cf));
        *id = fmt_id(&f);
      }
#define CARRY(x) if (q->x == op.x) q->x = np.x
      CARRY(align);
      CARRY(right);
      CARRY(before);
      CARRY(after);
      CARRY(line);
      if (!q->list) {
        CARRY(left);
        CARRY(first);
      }
#undef CARRY
    }
}
static void list_indent(ParaFmt *f) {
  f->left = 420 * (f->lvl + 1);
  f->first = -420;
}
void ed_list(Doc *d, int kind) {
  int i, a, b, num = 0, all = 1;
  sel_paras(d, &a, &b);
  for (i = a; i <= b; i++) if (d->s.p[i]->pf.list != kind) all = 0;
  if (all) kind = LS_NONE;
  doc_begin(d, OP_NONE);
  if (kind) {                                                               /* continue the list just above, else start one */
    if (a > 0 && same_cell(d->s.p[a - 1], d->s.p[a]) && d->s.p[a - 1]->pf.list == kind) num = d->s.p[a - 1]->pf.num;
    else for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.num >= num) num = d->s.p[i]->pf.num + 1;
    if (!num) num = 1;
  }
  for (i = a; i <= b; i++) {
    ParaFmt *f = &para_w(d, i)->pf;
    int had = f->list;
    f->list = (uint8_t)kind;
    f->num = (uint16_t)num;
    if (kind) {
      if (!had) f->lvl = 0;
      list_indent(f);
    }
    else if (had) {
      f->lvl = 0;
      f->left = d->s.st[f->style].pf.left;
      f->first = 0;
    }
  }
}
void ed_indent(Doc *d, int dir) {
  int i, a, b;
  sel_paras(d, &a, &b);
  doc_begin(d, OP_NONE);
  for (i = a; i <= b; i++) {
    ParaFmt *f = &para_w(d, i)->pf;
    if (f->list) {
      int l = f->lvl + dir;
      f->lvl = (uint8_t)(l < 0 ? 0 : l > 8 ? 8 : l);
      list_indent(f);
    }
    else {
      f->left += 420 * dir;
      if (f->left < 0) f->left = 0;
      if (f->first < -f->left) f->first = -f->left;
    }
  }
}
void ed_link(Doc *d, const char *url, const char *text) {
  CharFmt f = cur_fmt(d);
  int on = url && *url;
  Pos a, b;
  f.link = (uint16_t)str_id(url);
  if (!has_sel(d) && !on) return;
  if (!has_sel(d)) {
    doc_begin(d, OP_NONE);
    f.color = 0x0B5CAD;
    f.u = U_SINGLE;
    type_run(d, text && *text ? text : url, f);
    return;
  }
  sel_range(d, &a, &b);
  doc_begin(d, OP_NONE);
  f.color = on ? 0x0B5CAD : d->s.st[d->s.p[a.p]->pf.style].cf.color;
  f.u = on ? U_SINGLE : U_NONE;
  fmt_range(d, a, b, &f, CF_LINK | CF_COLOR | CF_U);
}
void ed_page(Doc *d, const PageSetup *pg) {
  PageSetup g = *pg;
  if (g.w < 2000) g.w = 2000;
  if (g.h < 2000) g.h = 2000;
  if (g.w > 31680) g.w = 31680;
  if (g.h > 31680) g.h = 31680;
  if (g.l < 0) g.l = 0;
  if (g.r < 0) g.r = 0;
  if (g.t < 0) g.t = 0;
  if (g.b < 0) g.b = 0;
  if (g.l + g.r > g.w - 1000) g.l = g.r = (g.w - 1000) / 2;
  if (g.t + g.b > g.h - 1000) g.t = g.b = (g.h - 1000) / 2;
  if (g.gap < 0) g.gap = 0;
  if (g.gap > 2880) g.gap = 2880;
  if (g.cols < 1) g.cols = 1;
  if (g.cols > 8) g.cols = 8;
  while (g.cols > 1 && page_colw(&g) < 900) g.cols--;
  doc_begin(d, OP_NONE);
  d->s.pg = g;
}
int page_colw(const PageSetup *g) {
  int n = g->cols > 1 ? g->cols : 1;
  return (g->w - g->l - g->r - g->gap * (n - 1)) / n;
}

/* ── comments: an attribute of the text they cover ─────────────────── */
static int cmt_of(const Doc *d, Pos p) {
  const Para *q = d->s.p[p.p];
  return p.o >= 0 && p.o < q->n ? fmt_get(q->t[p.o].f)->cmt : 0;
}
int comment_at(const Doc *d, Pos p, Pos *a, Pos *b) {
  int id = cmt_of(d, p), i;
  Pos s = p, e;
  if (!id && p.o) {
    s.o--;
    id = cmt_of(d, s);
  }
  if (!id) return 0;
  e = s;
  e.o++;
  for (;;) {                                         /* empty paragraphs inside belong to it */
    if (s.o) {
      Pos q = s;
      q.o--;
      if (cmt_of(d, q) != id) break;
      s = q;
      continue;
    }
    for (i = s.p - 1; i >= 0 && !d->s.p[i]->n; i--) {}
    if (i < 0 || cmt_of(d, (Pos) {
    i, d->s.p[i]->n - 1
    }) != id) break;
    s = (Pos) {
      i, d->s.p[i]->n - 1
    };
  }
  for (;;) {
    if (e.o < d->s.p[e.p]->n) {
      if (cmt_of(d, e) != id) break;
      e.o++;
      continue;
    }
    for (i = e.p + 1; i < d->s.n && !d->s.p[i]->n; i++) {}
    if (i >= d->s.n || cmt_of(d, (Pos) {
    i, 0
  }) != id) break;
    e = (Pos) {
      i, 1
    };
  }
  if (a) *a = s;
  if (b) *b = e;
  return id;
}
int comment_next(const Doc *d, Pos p, Pos *at) {
  int i, k, last = 0, pass, id;
  Pos first = { -1, 0 };
  for (pass = 0, i = 0; i < d->s.n; i++) for (k = 0; k < d->s.p[i]->n; k++) {
      Pos q = { i, k };
      if ((id = cmt_of(d, q)) && id != last) {
        if (first.p < 0) {
          first = q;
          pass = id;
        }
        if (pos_cmp(q, p) > 0) {
          *at = q;
          return id;
        }
      }
      last = id;
    }
  *at = first;
  return pass;
}
void comment_parts(int id, char *who, size_t cap, char *when, size_t wcap, const char **text) {
  const char *s = str_get(id), *a = strchr(s, 31), *b = a ? strchr(a + 1, 31) : NULL;
  if (!b) {
    *who = *when = 0;
    *text = s;
    return;
  }
  snprintf(who, cap, "%.*s", (int)(a - s), s);
  snprintf(when, wcap, "%.*s", (int)(b - a - 1), a + 1);
  *text = b + 1;
}
void ed_comment(Doc *d, Pos a, Pos b, const char *who, const char *when, const char *text) {
  CharFmt f;
  Buf s = {0};
  Pos c = d->s.car, n = d->s.anc;
  if (pos_cmp(a, b) >= 0) return;
  memset(&f, 0, sizeof f);
  if (*text) {
    buf_fmt(&s, "%s\x1f%s\x1f%s", who, when, text);
    f.cmt = (uint16_t)str_id(s.p);
    free(s.p);
  }
  doc_begin(d, OP_NONE);
  fmt_range(d, a, b, &f, CF_CMT);
  d->s.car = c;
  d->s.anc = n;
}
void ed_header(Doc *d, const char *h, int hal, const char *f, int fal) {
  doc_begin(d, OP_NONE);
  if (d->s.hdr != str_id(h) || d->s.hal != hal) memset(d->s.hbox[0], 0, sizeof d->s.hbox[0]);
  if (d->s.ftr != str_id(f) || d->s.fal != fal) memset(d->s.hbox[1], 0, sizeof d->s.hbox[1]);
  d->s.hdr = str_id(h);
  d->s.hal = (uint8_t)hal;
  d->s.ftr = str_id(f);
  d->s.fal = (uint8_t)fal;
}

/* ── fragments ─────────────────────────────────────────────────────── */
static Frag *frag_range(const Doc *d, Pos a, Pos b) {
  Frag *f = xalloc(sizeof *f);
  int i, k;
  f->p = xalloc(sizeof *f->p * (size_t)(b.p - a.p + 1));
  for (i = a.p; i <= b.p; i++) {
    Para *p = para_dup(d->s.p[i]);
    if (i == b.p) para_del(p, b.o, p->n - b.o);
    if (i == a.p) para_del(p, 0, a.o);
    sweep(p, 0, p->n, SW_ACCEPT, 0);
    p->mark = 0;                         /* copies the text as it will be */
    if (p->tbl) {                                                         /* only complete tables stay tables */
      int id = p->tbl, first = a.p, last = tbl_last(d, id);
      while (d->s.p[first]->tbl != id) first++;
      if (last > b.p || (first == a.p && (a.o || (first > 0 && d->s.p[first - 1]->tbl == id))) || (last == b.p && b.o < d->s.p[last]->n)) p->tbl = 0;
      else {
        for (k = 0; k < f->ntb && f->tb[k]->id != id; k++) {}
        if (k == f->ntb) {
          f->tb = xrealloc(f->tb, sizeof *f->tb * (size_t)(k + 1));
          f->tb[k] = tbl_find(d, id);
          f->tb[k]->ref++;
          f->ntb++;
        }
      }
    }
    f->p[f->n++] = p;
  }
  return f;
}
Frag *frag_copy(const Doc *d) {
  Pos a, b;
  if (!has_sel(d)) return NULL;
  sel_range(d, &a, &b);
  return frag_range(d, a, b);
}
void frag_free(Frag *f) {
  int i;
  if (!f) return;
  for (i = 0; i < f->n; i++) para_free(f->p[i]);
  for (i = 0; i < f->ntb; i++) table_unref(f->tb[i]);
  free(f->p);
  free(f->tb);
  free(f);
}
void ed_paste(Doc *d, const Frag *f) {
  int i, k, at;
  Pos c;
  if (!f || !f->n) return;
  doc_begin(d, OP_NONE);
  d->has_pend = 0;
  if (has_sel(d)) delete_sel(d);
  c = d->s.car;
  const Para *host = d->s.p[c.p];
  int tbl = host->tbl, row = host->row, col = host->col;
  if (f->n == 1 && !f->p[0]->tbl) {
    int empty = !host->n;
    Para *q = para_w(d, c.p);
    para_put(q, c.o, f->p[0]->t, f->p[0]->n);
    if (empty && f->p[0]->pf.style != q->pf.style) q->pf = f->p[0]->pf;
    put_caret(d, (Pos) {
      c.p, c.o + f->p[0]->n
    });
  } else {
    int *ids = xalloc(sizeof(int) * (size_t)(f->ntb + 1));
    if (!tbl) for (k = 0; k < f->ntb; k++) {
        Table *t = tbl_dup(f->tb[k]);
        ids[k] = t->id = ++g_tid;
        tbl_push(d, t);
      }
    split_para(d);
    at = c.p + 1;                                          /* left piece at c.p, right piece at `at` */
    for (i = 0; i < f->n; i++) {
      Para *p = para_dup(f->p[i]);
      for (k = 0; k < f->ntb && f->tb[k]->id != p->tbl; k++) {}
      if (tbl) {
        p->tbl = tbl;
        p->row = row;
        p->col = col;
      }
      else p->tbl = p->tbl && k < f->ntb ? ids[k] : 0;
      p->bm = 0;
      if (i == 0 && (!p->tbl || tbl)) {                                 /* first paragraph continues the left piece */
        Para *q = para_w(d, c.p);
        if (!q->n) {
          q->pf = p->pf;
          q->ef = p->ef;
        }
        para_put(q, q->n, p->t, p->n);
        para_free(p);
      } else if (i == f->n - 1 && (!p->tbl || tbl)) {                   /* the last one is joined by the right piece */
        Para *q = para_w(d, at);
        int n = p->n;
        if (!q->n) {
          q->pf = p->pf;
          q->ef = p->ef;
        }
        para_put(q, 0, p->t, n);
        para_free(p);
        put_caret(d, (Pos) {
          at, n
        });
        at = -1;
      } else doc_insert_para(d, at++, p);
    }
    if (at >= 0) put_caret(d, (Pos) {
      at, 0
    });
    free(ids);
  }
  if (d->track) for (i = c.p; i <= d->s.car.p; i++) {
      Para *p = para_w(d, i);
      CharFmt g;
      uint16_t id = chg_now(d, 'I');
      for (k = i == c.p ? c.o : 0; k < (i == d->s.car.p ? d->s.car.o : p->n); k++) {
        g = *fmt_get(p->t[k].f);
        g.chg = id;
        p->t[k].f = fmt_id(&g);
      }
      if (i < d->s.car.p) p->mark = id;
    }
  for (i = c.p; i <= d->s.car.p; i++) {                                     /* a copied footnote is a footnote of its own */
    const Para *p = d->s.p[i];
    for (k = i == c.p ? c.o : 0; k < p->n && (i < d->s.car.p || k < d->s.car.o); k++) if (fmt_get(p->t[k].f)->kind == K_NOTE) {
        CharFmt n = *fmt_get(p->t[k].f);
        n.obj = (uint16_t)note_add(note_get(n.obj)->text);
        para_w(d, i)->t[k].f = fmt_id(&n);
        p = d->s.p[i];
      }
  }
  doc_normalize(d);
}
static char *range_text(const Doc *d, Pos a, Pos b) {
  Buf o = {0};
  int i, k;
  buf_str(&o, "");
  for (i = a.p; i <= b.p; i++) {
    const Para *p = d->s.p[i];
    int e = i == b.p ? b.o : p->n;
    for (k = i == a.p ? a.o : 0; k < e; k++) if (p->t[k].c != 0xFFFC && chg_kind(fmt_get(p->t[k].f)->chg) != 'D') buf_u8(&o, p->t[k].c);
    if (i < b.p && !(chg_kind(p->mark) == 'D' && same_cell(p, d->s.p[i + 1]))) buf_str(&o, p->tbl && d->s.p[i + 1]->tbl == p->tbl && d->s.p[i + 1]->row == p->row && d->s.p[i + 1]->col != p->col ? "\t" : "\n");
  }
  return o.p;
}
char *sel_text(const Doc *d) {
  Pos a, b;
  sel_range(d, &a, &b);
  return range_text(d, a, b);
}
char *doc_text(const Doc *d) {
  return range_text(d, (Pos) {
    0, 0
  }, (Pos) {
    d->s.n - 1, d->s.p[d->s.n - 1]->n
  });
}

/* ── table editing ─────────────────────────────────────────────────── */
static Para *cell_para(Doc *d, const Table *t, int r, int c) {
  Para *p = para_new(d, ST_NORMAL);
  p->tbl = t->id;
  p->row = r;
  p->col = c;
  p->pf.after = 0;
  p->pf.align = AL_LEFT;
  return p;
}
static int cmp_cell(const void *x, const void *y) {
  const Para *a = *(Para *const *)x, *b = *(Para *const *)y;
  return a->row != b->row ? a->row - b->row : a->col != b->col ? a->col - b->col : a->cap - b->cap;   /* cap holds the old order */
}
/* Puts the paragraphs of a table back in row / column order and fills cells that have none. */
static void tbl_sort(Doc *d, Table *t) {
  int r, c, i, n, first = 0, last = tbl_last(d, t->id);
  while (d->s.p[first]->tbl != t->id) first++;
  n = last - first + 1;
  int *cap = xalloc(sizeof(int) * (size_t)n);
  for (i = 0; i < n; i++) {
    Para *p = para_w(d, first + i);
    cap[i] = p->cap;
    p->cap = i;
  }
  qsort(d->s.p + first, (size_t)n, sizeof *d->s.p, cmp_cell);
  for (i = 0; i < n; i++) {
    Para *p = d->s.p[first + i];
    p->cap = cap[p->cap];
  }
  free(cap);
  for (i = first, r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
      if (!CELL(t, r, c).cs) continue;
      if (i < d->s.n && d->s.p[i]->tbl == t->id && d->s.p[i]->row == r && d->s.p[i]->col == c) {
        while (i < d->s.n && d->s.p[i]->tbl == t->id && d->s.p[i]->row == r && d->s.p[i]->col == c) i++;
      }
      else doc_insert_para(d, i++, cell_para(d, t, r, c));
    }
}
static void owner_of(const Table *t, int r, int c, int *or_, int *oc) {
  int i, j;
  for (i = r; i >= 0; i--) for (j = c; j >= 0; j--) {
      const Cell *q = &CELL(t, i, j);
      if (q->cs && i + q->rs > r && j + q->cs > c) {
        *or_ = i;
        *oc = j;
        return;
      }
    }
  *or_ = r;
  *oc = c;
}
void ed_table(Doc *d, int rows, int cols) {
  int r, c, at;
  Table *t;
  if (rows < 1 || cols < 1 || rows > 500 || cols > MAX_TCOLS || d->s.p[d->s.car.p]->tbl || d->s.p[d->s.anc.p]->tbl) return;
  doc_begin(d, OP_NONE);
  if (has_sel(d)) delete_sel(d);
  if (d->s.car.o) split_para(d);
  at = d->s.car.p;
  t = tbl_new(d, rows, cols, page_colw(&d->s.pg));
  for (r = 0; r < rows; r++) for (c = 0; c < cols; c++) doc_insert_para(d, at + r * cols + c, cell_para(d, t, r, c));
  put_caret(d, (Pos) {
    at, 0
  });
  doc_normalize(d);
}
int sel_cells(const Doc *d, int *r0, int *c0, int *r1, int *c1) {
  Pos a, b;
  const Para *p, *q;
  const Table *t;
  int i, r, c, again = 1;
  sel_range(d, &a, &b);
  p = d->s.p[a.p];
  q = d->s.p[b.p];
  if (!p->tbl || p->tbl != q->tbl || !(t = tbl_find(d, p->tbl))) return 0;
  *r0 = p->row;
  *r1 = p->row;
  *c0 = p->col;
  *c1 = p->col;
  for (i = 0; i < 2; i++) {
    const Para *z = i ? q : p;
    const Cell *e = &CELL(t, z->row, z->col);
    if (z->row < *r0) *r0 = z->row;
    if (z->col < *c0) *c0 = z->col;
    if (z->row + e->rs - 1 > *r1) *r1 = z->row + e->rs - 1;
    if (z->col + e->cs - 1 > *c1) *c1 = z->col + e->cs - 1;
  }
  while (again) {                                                           /* grow until no merged cell is cut */
    again = 0;
    for (r = 0; r < t->rows; r++) for (c = 0; c < t->cols; c++) {
        const Cell *e = &CELL(t, r, c);
        int re = r + e->rs - 1, ce = c + e->cs - 1;
        if (!e->cs || re < *r0 || r > *r1 || ce < *c0 || c > *c1) continue;
        if (r < *r0) {
          *r0 = r;
          again = 1;
        }
        if (c < *c0) {
          *c0 = c;
          again = 1;
        }
        if (re > *r1) {
          *r1 = re;
          again = 1;
        }
        if (ce > *c1) {
          *c1 = ce;
          again = 1;
        }
      }
  }
  return p->tbl;
}
/* Inserts (add = 1) or deletes (add = 0) row or column `at`. */
static void tbl_line(Doc *d, Table *t, int cols, int at, int add) {
  int R = t->rows, C = t->cols, nr = R + (cols ? 0 : add ? 1 : -1), nc = C + (cols ? (add ? 1 : -1) : 0), r, c, i;
  Cell *n = xalloc(sizeof(Cell) * (size_t)(nr * nc + 1)), *old = t->c;
  for (r = 0; r < R; r++) for (c = 0; c < C; c++) {
      Cell e = old[r * C + c];
      int k = cols ? c : r, span = cols ? e.cs : e.rs, nk = k;
      if (!e.cs) continue;
      if (add) {
        if (k >= at) nk++;
        else if (k + span > at) span++;
      }
      else if (k > at) nk--;
      else if (k + span > at) {
        if (!--span) continue;  /* a merged cell starting here moves up into place */
      }
      if (cols) e.cs = (uint8_t)span;
      else e.rs = (uint8_t)span;
      n[(cols ? r : nk) * nc + (cols ? nk : c)] = e;
    }
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->tbl == t->id) {
      const Para *p = d->s.p[i];
      int k = cols ? p->col : p->row;
      const Cell *e = &old[p->row * C + p->col];
      if (!add && k == at && (cols ? e->cs : e->rs) < 2) {
        remove_paras(d, i--, 1);
        continue;
      }
      if (add ? k >= at : k > at) {
        Para *q = para_w(d, i);
        if (cols) q->col += add ? 1 : -1;
        else q->row += add ? 1 : -1;
      }
    }
  if (cols) {
    int total = 0, now = 0;
    for (i = 0; i < C; i++) total += t->colw[i];
    if (add) {
      int w = t->colw[at < C ? at : C - 1];
      memmove(t->colw + at + 1, t->colw + at, sizeof(int) * (size_t)(C - at));
      t->colw[at] = w;
    }
    else memmove(t->colw + at, t->colw + at + 1, sizeof(int) * (size_t)(C - at - 1));
    for (i = 0; i < nc; i++) now += t->colw[i];
    for (i = 0; i < nc && now > 0; i++) t->colw[i] = (int)((double)t->colw[i] * total / now);
  }
  t->c = n;
  t->rows = nr;
  t->cols = nc;
  free(old);
  if (add) for (i = 0; i < (cols ? nr : nc); i++) {
      int rr = cols ? i : at, cc = cols ? at : i, ro, co;
      owner_of(t, rr, cc, &ro, &co);
      if (ro == rr && co == cc && !CELL(t, rr, cc).cs) CELL(t, rr, cc) = (Cell) {
        .cs = 1, .rs = 1, .shade = NO_COLOR
      };
    }
  tbl_sort(d, t);
}
static void tbl_remove(Doc *d, int id) {
  int last = tbl_last(d, id), first = last;
  while (first > 0 && d->s.p[first - 1]->tbl == id) first--;
  remove_paras(d, first, last - first + 1);
  tbl_drop(d, id);
  doc_normalize(d);
  put_caret(d, (Pos) {
    first, 0
  });
}
int ed_table_op(Doc *d, int op) {
  int r0, c0, r1, c1, id = sel_cells(d, &r0, &c0, &r1, &c1), i, r, c, row, col;
  Table *t;
  if (!id) return 0;
  t = tbl_find(d, id);
  if ((op == TB_COL_LEFT || op == TB_COL_RIGHT) && t->cols >= MAX_TCOLS) return 0;
  if ((op == TB_ROW_ABOVE || op == TB_ROW_BELOW) && t->rows >= MAX_TROWS) return 0;
  if (op == TB_MERGE && ((r0 == r1 && c0 == c1) || r1 - r0 > 254)) return 0;
  if (op == TB_MERGE && CELL(t, r0, c0).rs > r1 - r0 && CELL(t, r0, c0).cs > c1 - c0) return 0;
  if (op == TB_SPLIT && CELL(t, r0, c0).cs == 1 && CELL(t, r0, c0).rs == 1) return 0;
  doc_begin(d, OP_NONE);
  t = tbl_w(d, id);
  row = r0;
  col = c0;
  switch (op) {
  case TB_ROW_ABOVE:
    tbl_line(d, t, 0, r0, 1);
    break;
  case TB_ROW_BELOW:
    tbl_line(d, t, 0, r1 + 1, 1);
    row = r1 + 1;
    break;
  case TB_COL_LEFT:
    tbl_line(d, t, 1, c0, 1);
    break;
  case TB_COL_RIGHT:
    tbl_line(d, t, 1, c1 + 1, 1);
    col = c1 + 1;
    break;
  case TB_DEL_ROW:
    if (r0 == 0 && r1 == t->rows - 1) {
      tbl_remove(d, id);
      return 1;
    }
    for (i = r1; i >= r0; i--) tbl_line(d, t, 0, i, 0);
    break;
  case TB_DEL_COL:
    if (c0 == 0 && c1 == t->cols - 1) {
      tbl_remove(d, id);
      return 1;
    }
    for (i = c1; i >= c0; i--) tbl_line(d, t, 1, i, 0);
    break;
  case TB_DEL:
    tbl_remove(d, id);
    return 1;
  case TB_BORDERS:
    t->borders = !t->borders;
    memset(t->edge, 0, sizeof t->edge);
    for (i = 0; i < t->rows * t->cols; i++) memset(t->c[i].edge, 0, sizeof t->c[i].edge);
    return 1;
  case TB_HEADER:
    t->header = !t->header;
    return 1;
  case TB_MERGE:
    for (i = d->s.n - 1; i >= 0; i--) {
      const Para *p = d->s.p[i];
      if (p->tbl != id || p->row < r0 || p->row > r1 || p->col < c0 || p->col > c1 || (p->row == r0 && p->col == c0)) continue;
      if (!p->n) remove_paras(d, i, 1);
      else {
        Para *q = para_w(d, i);
        q->row = r0;
        q->col = c0;
      }
    }
    for (r = r0; r <= r1; r++) for (c = c0; c <= c1; c++) CELL(t, r, c).cs = CELL(t, r, c).rs = 0;
    CELL(t, r0, c0).cs = (uint8_t)(c1 - c0 + 1);
    CELL(t, r0, c0).rs = (uint8_t)(r1 - r0 + 1);
    tbl_sort(d, t);
    break;
  case TB_SPLIT: {
    Cell e = CELL(t, r0, c0);
    for (r = r0; r < r0 + e.rs; r++) for (c = c0; c < c0 + e.cs; c++) {
        CELL(t, r, c) = e;
        CELL(t, r, c).cs = CELL(t, r, c).rs = 1;
      }
    tbl_sort(d, t);
    break;
  }
  }
  if (row >= t->rows) row = t->rows - 1;
  if (col >= t->cols) col = t->cols - 1;
  owner_of(t, row, col, &r, &c);
  i = tbl_first(d, id, r, c);
  put_caret(d, (Pos) {
    i < 0 ? 0 : i, 0
  });
  doc_normalize(d);
  return 1;
}
void ed_cell_shade(Doc *d, uint32_t rgb) {
  int r0, c0, r1, c1, r, c, id = sel_cells(d, &r0, &c0, &r1, &c1);
  Table *t;
  if (!id) return;
  doc_begin(d, OP_NONE);
  t = tbl_w(d, id);
  for (r = r0; r <= r1; r++) for (c = c0; c <= c1; c++) CELL(t, r, c).shade = rgb;
}
void ed_col_width(Doc *d, int id, int col, int tw) {                          /* moves the edge right of col; the neighbour gives way */
  Table *t = tbl_find(d, id);
  int sum;
  if (!t || col < 0 || col >= t->cols) return;
  doc_begin(d, OP_NONE);
  t = tbl_w(d, id);
  if (tw < 300) tw = 300;
  if (col + 1 < t->cols) {
    sum = t->colw[col] + t->colw[col + 1];
    if (tw > sum - 300) tw = sum - 300;
    t->colw[col + 1] = sum - tw;
  }
  t->colw[col] = tw;
}
int ed_tab_cell(Doc *d, int dir) {
  int i = d->s.car.p, id = d->s.p[i]->tbl, n = d->s.n;
  const Para *p = d->s.p[i];
  if (!id) return 0;
  while (i >= 0 && i < n && same_cell(d->s.p[i], p)) i += dir;
  if (i < 0) return 1;
  if (d->s.p[i]->tbl != id) {
    if (dir < 0) return 1;
    if (!ed_table_op(d, TB_ROW_BELOW)) return 1;                          /* Tab in the last cell adds a row */
    const Table *t = tbl_find(d, id);
    i = tbl_first(d, id, t->rows - 1, 0);
    set_caret(d, (Pos) {
      i < 0 ? 0 : i, 0
    }, 0);
    return 1;
  }
  if (dir < 0) while (i > 0 && same_cell(d->s.p[i - 1], d->s.p[i])) i--;
  set_caret(d, (Pos) {
    i, 0
  }, 0);
  for (n = i; n + 1 < d->s.n && same_cell(d->s.p[n + 1], d->s.p[i]); n++) {}
  set_caret(d, (Pos) {
    n, d->s.p[n]->n
  }, 1);
  return 1;
}

/* ── words, search, statistics ─────────────────────────────────────── */
static int ch_class(uint32_t c) {
  if (c == ' ' || c == '\t' || c == 0x3000 || c == '\n') return 0;
  if (c >= 0x3041 && c <= 0x309F) return 2;
  if ((c >= 0x30A1 && c <= 0x30FF) || (c >= 0xFF66 && c <= 0xFF9F)) return 3;
  if ((c >= 0x3400 && c <= 0x9FFF) || c == 0x3005) return 4;
  if (c < 128 ? (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' : c >= 0xC0 && c < 0x2000) return 1;
  return 5;
}
void word_at(const Doc *d, Pos p, Pos *a, Pos *b) {
  const Para *q = d->s.p[p.p];
  int i = p.o < q->n ? p.o : q->n - 1, k, e;
  *a = *b = p;
  if (i < 0) return;
  k = ch_class(q->t[i].c);
  for (e = i + 1; e < q->n && ch_class(q->t[e].c) == k && k != 5; e++) {}
  while (i > 0 && ch_class(q->t[i - 1].c) == k && k != 5) i--;
  a->o = i;
  b->o = e;
}
static uint32_t fold(uint32_t c) {
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0xFF21 && c <= 0xFF3A) return c - 0xFF21 + 'a';                  /* full width letters and digits match half width */
  if (c >= 0xFF41 && c <= 0xFF5A) return c - 0xFF41 + 'a';
  if (c >= 0xFF10 && c <= 0xFF19) return c - 0xFF10 + '0';
  if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
  return c;
}
static int match_at(const Para *p, int o, const uint32_t *w, int n, int nocase) {
  int i;
  if (o < 0 || o + n > p->n) return 0;
  for (i = 0; i < n; i++) if (nocase ? fold(p->t[o + i].c) != fold(w[i]) : p->t[o + i].c != w[i]) return 0;
  for (i = 0; i < n; i++) if (chg_kind(fmt_get(p->t[o + i].f)->chg) == 'D') return 0;
  return 1;
}
static int decode(const char *s, uint32_t **w) {
  int n = 0, c;
  *w = xalloc(sizeof(uint32_t) * (strlen(s) + 1));
  while ((c = u8_get(&s))) (*w)[n++] = (uint32_t)c;
  return n;
}
int find_next(const Doc *d, const char *needle, int nocase, Pos from, int back, Pos *a, Pos *b) {
  uint32_t *w;
  int n = decode(needle, &w), k, o, hit = 0, P = d->s.n;
  if (n) for (k = 0; k <= P && !hit; k++) {                                 /* wraps round; the first paragraph is looked at twice */
      int i = back ? ((from.p - k) % P + P) % P : (from.p + k) % P;
      const Para *p = d->s.p[i];
      if (back) {
        for (o = k ? p->n - n : from.o - n; o >= 0 && !(hit = match_at(p, o, w, n, nocase)); o--) {}
      }
      else for (o = k ? 0 : from.o; o + n <= p->n && !(hit = match_at(p, o, w, n, nocase)); o++) {}
      if (hit) {
        *a = (Pos) {
          i, o
        };
        *b = (Pos) {
          i, o + n
        };
      }
    }
  free(w);
  return hit;
}
/* Returns where the new text ends, counted from o. */
static int put_text(Doc *d, int i, int o, int del, const uint32_t *w, int n) {
  Para *p = para_w(d, i);
  uint32_t f = o < p->n ? p->t[o].f : p->ef;
  int k, left = 0;
  if (d->track) {
    CharFmt g = *fmt_get(f);
    left = sweep(p, o, o + del, SW_DELETE, chg_now(d, 'D'));
    g.chg = chg_now(d, 'I');
    f = fmt_id(&g);
    del = 0;
    o += left;
  }
  Ch *t = xalloc(sizeof(Ch) * (size_t)(n + 1));
  for (k = 0; k < n; k++) t[k] = (Ch) {
    w[k], f
  };
  para_del(p, o, del);
  para_put(p, o, t, n);
  free(t);
  return left + n;
}
int ed_replace_all(Doc *d, const char *needle, const char *with, int nocase) {
  uint32_t *w, *r;
  int n = decode(needle, &w), m = decode(with, &r), i, o, hits = 0;
  if (n) for (i = 0; i < d->s.n; i++) for (o = 0; o + n <= d->s.p[i]->n; o++) if (match_at(d->s.p[i], o, w, n, nocase)) {
          if (!hits++) doc_begin(d, OP_NONE);
          o += put_text(d, i, o, n, r, m) - 1;
        }
  free(w);
  free(r);
  if (hits) doc_normalize(d);
  return hits;
}
void ed_replace_sel(Doc *d, const char *with) {
  Pos a, b;
  uint32_t *r;
  int m;
  sel_range(d, &a, &b);
  if (a.p != b.p || a.o == b.o) return;
  m = decode(with, &r);
  doc_begin(d, OP_NONE);
  m = put_text(d, a.p, a.o, b.o - a.o, r, m);
  put_caret(d, (Pos) {
    a.p, a.o + m
  });
  free(r);
}
void doc_stats(const Doc *d, Stats *s) {
  int i, k;
  memset(s, 0, sizeof *s);
  for (i = 0; i < d->s.n; i++) {
    const Para *p = d->s.p[i];
    int in = 0;
    if (p->n) s->paras++;
    for (k = 0; k < p->n; k++) {
      uint32_t c = p->t[k].c;
      int cl = ch_class(c);
      if (chg_kind(fmt_get(p->t[k].f)->chg) == 'D') continue;
      if (c == 0xFFFC) {
        if (fmt_get(p->t[k].f)->kind == K_NOTE) s->notes++;
        in = 0;
        continue;
      }
      if (c == '\n' || c == '\f') {
        in = 0;
        continue;
      }
      s->chars++;
      if (cl) s->chars_ns++;
      if (is_cjk(c) && cl) {
        s->words++;  /* as Word counts Japanese: a character is a word */
        in = 0;
      }
      else if (cl && !in) {
        s->words++;
        in = 1;
      }
      else if (!cl) in = 0;
    }
  }
}

/* ── table of contents ─────────────────────────────────────────────── */
static int is_toc(const Para *p) {
  return !p->tbl && p->pf.style >= ST_TOC1 && p->pf.style <= ST_TOC3;
}
void ed_toc(Doc *d) {
  int i, k, at = -1, pass, n = 0;
  uint32_t bm = 0;
  doc_begin(d, OP_NONE);
  for (i = 0; i < d->s.n && at < 0; i++) if (is_toc(d->s.p[i])) at = i;
  if (at >= 0) {
    for (i = at; i < d->s.n && is_toc(d->s.p[i]); i++) {} remove_paras(d, at, i - at);
  }
  else {
    at = d->s.car.p;
    while (at > 0 && d->s.p[at]->tbl) at--;
    if (d->s.p[at]->tbl) at = 0;
  }
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->bm > bm) bm = d->s.p[i]->bm;
  for (pass = 0; pass < 3; pass++) {                                        /* the entries move the headings, so settle the page numbers */
    Layout *L = NULL;
    int *page = NULL, m = 0, j;
    if (pass) {
      d->lrev = 0xFFFFFFFFu;
      L = doc_layout(d);
      page = xalloc(sizeof(int) * (size_t)d->s.n);
      for (i = L->nv - 1; i >= 0; i--) page[L->v[i].p] = L->v[i].page + 1;
      for (i = 0; i < n; i++) para_free(d->s.p[at + i]);
    }
    Para **toc = NULL;
    for (i = 0; i < d->s.n; i++) {
      if (pass && i >= at && i < at + n) continue;
      const Para *h = d->s.p[i];
      int lv = h->pf.style - ST_H1;
      if (lv < 0 || lv > 2 || !h->n || h->tbl) continue;
      if (!h->bm) para_w(d, i)->bm = ++bm;
      h = d->s.p[i];
      Para *e = para_new(d, ST_TOC1 + lv);
      CharFmt f = d->s.st[ST_TOC1 + lv].cf;
      char s[32];
      const char *q;
      snprintf(s, sizeof s, "#_wc%u", h->bm);
      f.link = (uint16_t)str_id(s);
      for (k = 0; k < h->n; k++) if (h->t[k].c >= 32 && h->t[k].c != 0xFFFC && chg_kind(fmt_get(h->t[k].f)->chg) != 'D') {
          Ch c = { h->t[k].c, fmt_id(&f) };
          para_put(e, e->n, &c, 1);
        }
      snprintf(s, sizeof s, "\t%d", page ? page[i] : 1);
      for (q = s; *q; q++) {
        Ch c = { (uint32_t)*q, fmt_id(&f) };
        para_put(e, e->n, &c, 1);
      }
      e->pf.ntab = 1;
      e->pf.tab[0] = (TabStop) {
        page_colw(&d->s.pg), TAB_RIGHT, '.', {0, 0}
      };
      toc = xrealloc(toc, sizeof *toc * (size_t)(m + 1));
      toc[m++] = e;
    }
    free(page);
    if (!pass) {
      for (j = 0; j < m; j++) doc_insert_para(d, at + j, toc[j]);
      n = m;
    }
    else for (j = 0; j < m; j++) d->s.p[at + j] = toc[j];
    free(toc);
  }
  d->lrev = 0xFFFFFFFFu;
  doc_normalize(d);
  put_caret(d, (Pos) {
    at + n, 0
  });
}

/* ════════════════════════════════════════════════════════════════════
 * Layout: fonts, line breaking with Japanese rules, pagination, tables, footnotes, hit testing
 * ════════════════════════════════════════════════════════════════════ */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ── font files ────────────────────────────────────────────────────── */
struct Face {
  stbtt_fontinfo f;
  int id, ok, idx;
  float em, asc, height;
  char *key;
};
unsigned char *(*font_resource)(const char *, size_t *);
unsigned char *(*font_role)(int, size_t *);

const char *const font_list[] = { "游明朝", "游ゴシック", "ＭＳ 明朝", "ＭＳ ゴシック", "メイリオ", "Arial", "Calibri", "Verdana", "Times New Roman", "Georgia", "Courier New", NULL };


#include "../common/hint.h"
#define WORD_METRICS
#define FONT_ADVANCES
#include "../common/fonts.h"
int face_id(const Face *f) {
  return f->id;
}
int font_serif(const char *name) {
  int g = guess(name);
  return g == G_SERIF || g == G_MINCHO;
}
float text_width(const char *s, int font, float pt) {
  float w = 0;
  int c;
  while ((c = u8_get(&s))) w += font_glyph(font, 0, 0, (uint32_t)c).adv;
  return w * pt;
}

int glyph_outline(const GRef *g, Seg **out) {
  stbtt_vertex *v = NULL;
  int n, i;
  float s;
  *out = NULL;
  if (!g->face || !g->face->ok) return 0;
  n = stbtt_GetGlyphShape(&g->face->f, g->glyph, &v);
  s = g->face->em;
  float k = g->si ? .21f : 0, u = g->sx > 0 ? s * g->sx : s;
  *out = xalloc(sizeof(Seg) * (size_t)(n + 1));
  for (i = 0; i < n; i++) {
    Seg *q = &(*out)[i];
    q->op = v[i].type == STBTT_vmove ? 'M' : v[i].type == STBTT_vline ? 'L' : v[i].type == STBTT_vcurve ? 'Q' : 'C';
    q->y = (float)v[i].y * s;
    q->x = (float)v[i].x * u + q->y * k;
    q->cy = (float)v[i].cy * s;
    q->cx = (float)v[i].cx * u + q->cy * k;
    q->cy1 = (float)v[i].cy1 * s;
    q->cx1 = (float)v[i].cx1 * u + q->cy1 * k;
  }
  stbtt_FreeShape(&g->face->f, v);
  return n;
}
unsigned char *glyph_bitmap(const GRef *g, float px, float subx, int *w, int *h, int *xo, int *yo) {
  stbtt_vertex *v = NULL;
  int n, i, x0, y0, x1, y1;
  float s;
  *w = *h = *xo = *yo = 0;
  if (!g->face || !g->face->ok) return NULL;
  s = g->face->em * px;
  n = stbtt_GetGlyphShape(&g->face->f, g->glyph, &v);
  if (!n) return NULL;
  hint_outline(&g->face->f, v, n, s);
  if (g->sx > 0 && g->sx != 1) for (i = 0; i < n; i++) {
      v[i].x = (stbtt_vertex_type)((float)v[i].x * g->sx);
      v[i].cx = (stbtt_vertex_type)((float)v[i].cx * g->sx);
      v[i].cx1 = (stbtt_vertex_type)((float)v[i].cx1 * g->sx);
    }
  if (g->si) for (i = 0; i < n; i++) {
      v[i].x = (stbtt_vertex_type)(v[i].x + v[i].y * .21f);
      v[i].cx = (stbtt_vertex_type)(v[i].cx + v[i].cy * .21f);
      v[i].cx1 = (stbtt_vertex_type)(v[i].cx1 + v[i].cy1 * .21f);
    }
  /* bounds from the control points, so sheared outlines are covered too */
  float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
  for (i = 0; i < n; i++) {
    float X[3], Y[3];
    int m = 1, k;
    X[0] = v[i].x;
    Y[0] = v[i].y;
    if (v[i].type >= STBTT_vcurve) {
      X[m] = v[i].cx;
      Y[m++] = v[i].cy;
    }
    if (v[i].type == STBTT_vcubic) {
      X[m] = v[i].cx1;
      Y[m++] = v[i].cy1;
    }
    for (k = 0; k < m; k++) {
      if (X[k] < bx0) bx0 = X[k];
      if (X[k] > bx1) bx1 = X[k];
      if (Y[k] < by0) by0 = Y[k];
      if (Y[k] > by1) by1 = Y[k];
    }
  }
  int bold = g->sb ? (int)ceilf(px * .04f) : 0;
  x0 = (int)floorf(bx0 * s + subx);
  x1 = (int)ceilf(bx1 * s + subx) + 1;
  y0 = (int)floorf(-by1 * s);
  y1 = (int)ceilf(-by0 * s) + 1;
  if (x1 - x0 > 2000 || y1 - y0 > 2000 || x1 <= x0 || y1 <= y0) {
    stbtt_FreeShape(&g->face->f, v);
    return NULL;
  }
  stbtt__bitmap bm;
  bm.w = x1 - x0 + bold;
  bm.h = y1 - y0;
  bm.stride = bm.w;
  bm.pixels = xalloc((size_t)(bm.w * bm.h));
  stbtt_Rasterize(&bm, .35f, v, n, s, s, subx, 0, x0, y0, 1, NULL);
  stbtt_FreeShape(&g->face->f, v);
  if (bold) {                                        /* smear by a fraction of a pixel */
    float a = px * .04f;
    int x, y;
    for (y = 0; y < bm.h; y++) for (x = bm.w - 1; x > 0; x--) {
        unsigned char *q = bm.pixels + y * bm.w + x;
        float t = q[0];
        int k;
        for (k = 1; k <= bold && k <= x; k++) {
          float f = a - (float)(k - 1);
          t += q[-k] * (f > 1 ? 1 : f);
        }
        q[0] = (unsigned char)(t > 255 ? 255 : t);
      }
  }
  *w = bm.w;
  *h = bm.h;
  *xo = x0;
  *yo = y0;
  return bm.pixels;
}
void glyph_bitmap_free(unsigned char *p) {
  free(p);
}

/* ── breaking a paragraph into lines ───────────────────────────────── */
#define TW(x) ((float)(x) / 20.f)
void plan_free(PLay *l) {
  if (l) {
    free(l->l);
    free(l);
  }
}

static int in_set(uint32_t c, const uint16_t *s) {
  for (; *s; s++) if (*s == c) return 1;
  return 0;
}
static int no_start(uint32_t c) {                      /* gyoto kinsoku, at the standard level: small kana and the long vowel may begin a line */
  static const uint16_t s[] = { 0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x30FB, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF01, 0x309B, 0x309C, 0x30FD, 0x30FE, 0x309D, 0x309E, 0x3005, 0x2019, 0x201D, 0xFF09,
                                0x3015, 0xFF3D, 0xFF5D, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0xFF05, 0x00B0, 0x2030, 0x2032, 0x2033, 0x2103, 0xFF61, 0xFF63, ',', '.', ':', ';',
                                '?', '!', ')', ']', '}', '%', 0 };
  return in_set(c, s);
}
static int no_end(uint32_t c) {                        /* gyomatsu kinsoku */
  static const uint16_t s[] = { 0x2018, 0x201C, 0xFF08, 0x3014, 0xFF3B, 0xFF5B, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0xFFE5, 0xFF04, 0xFF62, 0x2030, '$', '(', '[', '\\', '{', 0 };
  return in_set(c, s);
}
static int is_space(uint32_t c) {
  return c == ' ' || c == 0x3000;
}
static int can_break(uint32_t a, uint32_t b) {
  if (is_space(b)) return 0;
  if (is_space(a) || a == '\t') return 1;
  if (a == 0xA0 || b == 0xA0) return 0;
  if (no_start(b) || no_end(a)) return 0;
  if (is_cjk(a) || is_cjk(b)) return b != 0xFFFC;
  return a == '-' || a == 0x2014 || a == 0x2013 || a == '/';
}
static int may_break(const Para *p, int k) {             /* before character k */
  uint32_t a = p->t[k - 1].c, b = p->t[k].c;
  return can_break(a, b) || (p->pf.nokin & 1 && !is_space(b) && b > 32 && b != 0xFFFC && (is_cjk(a) || is_cjk(b)));
}
static float g_cspace, g_tab = 36;                       /* of the document being laid out: added to every letter; default tab stops */
static int g_press;                                      /* bit 0: punctuation may be squeezed; bit 1: spaces next to Japanese text are half an em wide; bit 5: lines are filled the way of Word 2013 and later */
enum { PRESS_NEW = 32 };
static int jp_space(const Para *p, int i) {              /* a space, or one of several, with Japanese text at one end */
  int a = i, b = i + 1;
  if ((i && p->t[i - 1].c == ' ') || (b < p->n && p->t[b].c == ' ')) return 1;
  while (a > 0 && p->t[a - 1].c == ' ') a--;
  while (b < p->n && p->t[b].c == ' ') b++;
  return (a > 0 && is_cjk(p->t[a - 1].c)) || (b < p->n && is_cjk(p->t[b].c));
}
/* How much of the character grid's extra space a character gets: Latin fonts stay as they are except for Century, the usual one. */
static float cell_part(uint32_t c, int font, float w) {
  static int id[5];
  int i;
  if (!id[0]) {
    static const char *const n[5] = { "Century", "ＭＳ 明朝", "ＭＳ ゴシック", "MS Mincho", "MS Gothic" };
    for (i = 0; i < 5; i++) id[i] = str_id(n[i]);
  }
  if (is_cjk(c)) return 1;
  if (font == id[0]) return (c >= 0x2460 && c < 0x2500) || c == 0x21D2 || c == 0x21D4 ? 0 : g_press & 2 ? .5f : 1;
  for (i = 1; i < 5; i++) if (font == id[i]) return w < .75f ? .5f : 1;
  return 0;
}
static float ch_width(const Para *p, int i, float avail) {
  const Ch *t = &p->t[i];
  const CharFmt *f = fmt_get(t->f);
  float pt = (float)f->hps / 2;
  if (t->c == 0xFFFC) {
    if (f->kind == K_IMAGE) {
      const Image *im = image_get(f->obj);
      float w = im ? im->w : 0;
      return w > avail && avail > 10 ? avail : w;
    }
    if (f->kind == K_NOTE) {
      char s[16];
      const Note *n = note_get(f->obj);
      snprintf(s, sizeof s, "%d", n ? n->no : 1);
      return text_width(s, f->font, pt * .62f);
    }
    return 0;
  }
  if (t->c < 32) return 0;
  if (f->va) pt *= .62f;
  float w = t->c == ' ' && g_press & 2 && jp_space(p, i) ? .5f : font_glyph(f->font, f->b, f->i, t->c).adv;
  return w * pt * (f->sc ? (float)f->sc / 100 : 1) + TW(f->sp) + (g_cspace != 0 && !p->pf.nosnap ? g_cspace * cell_part(t->c, f->font, w) : 0);
}
/* A quarter of an em between Japanese and Latin letters or digits */
static int is_kana_kanji(uint32_t c) {
  return (c >= 0x3041 && c <= 0x30FF && c != 0x30FB) || (c >= 0x3300 && c < 0x3400) || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF) || c == 0x3005 || c == 0x3006;
}
static int is_latin(uint32_t c) {
  return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= 0xC0 && c < 0x250 && c != 0xD7 && c != 0xF7) || (c >= 0x370 && c < 0x530);
}
/* 、。，． may stand in the margin at the end of a line. */
static int hangs(uint32_t c) {
  return c == 0x3001 || c == 0x3002 || c == 0xFF0C || c == 0xFF0E;
}
/* These may stand in the margin at the end of a line. */
static int hangs_out(uint32_t c) {
  static const uint16_t s[] = { ',', '.', 0x2019, 0x201D, 0x3001, 0x3002, 0x300D, 0x300F, 0x3011, 0xFF09, 0xFF0C, 0xFF0E, 0xFF3D, 0xFF5D, 0xFF61, 0 };
  return in_set(c, s);
}
/* 1: opening, 2: closing, 3: in the middle */
static int punct(uint32_t c) {
  if (hangs(c) || c == 0xFF09 || c == 0xFF3D || c == 0xFF5D) return 2;
  if (c == 0xFF08 || c == 0xFF3B || c == 0xFF5B) return 1;
  if (c >= 0x3008 && c <= 0x3017 && c != 0x3012 && c != 0x3013) return 1 + (int)(c & 1);
  return c == 0x30FB || c == 0xFF1A || c == 0xFF1B ? 3 : 0;
}
static float auto_gap(const Para *p, int i, int end) {             /* after character i of a line: kerning, or the space to another script */
  if (i + 1 >= end) return 0;
  uint32_t a = p->t[i].c, b = p->t[i + 1].c;
  if (a > 32 && b > 32 && a < 0x250 && b < 0x250) {
    const CharFmt *f = fmt_get(p->t[i].f), *g = fmt_get(p->t[i + 1].f);
    if (f->font != g->font || f->hps != g->hps || f->b != g->b || f->i != g->i || f->va != g->va || f->kind || g->kind) return 0;
    if (!f->kern || f->hps < f->kern) return 0;
    GRef x = font_glyph(f->font, f->b, f->i, a), y = font_glyph(f->font, f->b, f->i, b);
    return font_kern(&x, &y) * (float)f->hps / (f->va ? 3.2f : 2);
  }
  if (a > 0x2000) {                                    /* punctuation gives half of its box to the punctuation after it */
    int ka = punct(a), kb = punct(b);
    const CharFmt *f = fmt_get(p->t[i].f);
    if (ka && kb && (ka == 2 || kb == 1) && (p->pf.nosnap || fabsf(g_cspace) < .001f) && f->kern && f->hps >= f->kern) {
      float w = font_glyph(f->font, f->b, f->i, a).adv, to = w > .99f ? .5f : hangs(a) ? .664f : .5f;
      return w > to ? (to - w) * (float)f->hps / 2 : 0;
    }
  }
  if (p->pf.noauto) return 0;
  if (!((is_kana_kanji(a) && is_latin(b)) || (is_latin(a) && is_kana_kanji(b)))) return 0;
  const CharFmt *f = fmt_get(p->t[i].f);
  return (is_latin(a) ? font_gap(f->font) : .25f) * (float)f->hps / 2;
}
/* Width of a tab at x (from the text margin); *stop gets its kind. */
static float tab_width(const Para *p, float x, float limit, int i, int end, uint8_t *leader) {
  int k;
  float follow = 0;
  if (leader) *leader = 0;
  for (k = 0; k < p->pf.ntab; k++) {
    float s = TW(p->pf.tab[k].pos);
    int kind = p->pf.tab[k].kind;
    if (s <= x + .5f) continue;
    if (s > limit + 1) s = limit;
    if (leader) *leader = p->pf.tab[k].leader;
    if (kind != TAB_LEFT) for (i++; i < end && p->t[i].c != '\t' && p->t[i].c != '\n' && p->t[i].c != '\f'; i++) follow += ch_width(p, i, 1e9f);
    s -= kind == TAB_RIGHT ? follow : kind == TAB_CENTER ? follow / 2 : 0;
    return s > x ? s - x : 0;
  }
  if (p->pf.first < 0 && x < TW(p->pf.left) - .5f) return TW(p->pf.left) - x;
  return (floorf(x / g_tab + .01f) + 1) * g_tab - x;
}
/* The look of a list level. It is kept as one string; what is not set follows the end mark of the paragraph. In the text
 * "\1".."\11" and the style of the number + 32 as a code point stand for the number of that level. */
typedef struct {
  int start, follow;                  /* first number; what follows: 0 tab, 1 space, 2 nothing */
  int hps, b, i, color;               /* 0, -1, -1, -1: not set */
  char font[96];                      /* "": not set */
  const char *text;
} Label;
static int label_make(const Label *l) {
  Buf b = {0};
  buf_fmt(&b, "%d %d %d %d %d %d \x1f%s\x1f%s", l->start, l->follow, l->hps, l->b, l->i, l->color, l->font, l->text);
  int id = str_id(b.p);
  free(b.p);
  return id;
}
static void label_get(int id, Label *l) {
  const char *s = str_get(id), *a = strchr(s, 0x1f), *t = a ? strchr(a + 1, 0x1f) : NULL;
  memset(l, 0, sizeof *l);
  l->b = l->i = l->color = -1;
  l->text = "";
  if (!t || sscanf(s, "%d %d %d %d %d %d", &l->start, &l->follow, &l->hps, &l->b, &l->i, &l->color) != 6) return;
  snprintf(l->font, sizeof l->font, "%.*s", (int)CLAMP(t - a - 1, 0, 95), a + 1);
  l->text = t + 1;
}
CharFmt label_fmt(const Para *p) {
  CharFmt f = *fmt_get(p->n && !p->pf.lab ? p->t[0].f : p->ef);
  if (p->pf.lab) {
    Label l;
    label_get(p->pf.lab, &l);
    if (l.hps > 0) f.hps = (uint16_t)l.hps;
    if (l.b >= 0) f.b = l.b != 0;
    if (l.i >= 0) f.i = l.i != 0;
    if (l.color >= 0) f.color = (uint32_t)l.color;
    if (*l.font) f.font = (uint16_t)str_id(l.font);
    f.hilite = NO_COLOR;
    f.va = 0;
  }
  f.kind = 0;
  f.obj = f.link = f.cmt = f.chg = 0;
  f.u = f.s = 0;
  return f;
}
static float label_width(const Para *p, const char *label) {
  if (!*label) return 0;
  CharFmt f = label_fmt(p);
  return text_width(label, f.font, (float)f.hps / 2);
}
static float g_grid;                                     /* pitch of the line grid of the document being laid out; 0 = none */
static void line_metrics(const Para *p, PLine *l, float avail) {
  float asc = 0, desc = 0, img = 0;
  int i;
  uint32_t last = 0xFFFFFFFFu;
  int jp = -1;
  float tall = 0, high = 0, ms = 0;                       /* the largest font by height and its factor; size of a font like MS Mincho */
  for (i = l->a; i < l->b || i == l->a; i++) {
    uint32_t id = i < p->n && l->b > l->a ? p->t[i].f : p->ef;
    if (i < l->b && p->t[i].c == '\f') {                    /* a page break counts like the paragraph mark, and only when alone */
      if (l->b - l->a > 1) continue;
      id = p->ef;
    }
    const CharFmt *f;
    if (id != p->ef && p->t[i].c == 0xFFFC && fmt_get(id)->kind == K_SHAPE) {              /* takes no room */
      if (i + 1 < l->b || asc > 0) continue;
      id = p->ef;
    }
    float a, h, pt;
    if (i < p->n && l->b > l->a && p->t[i].c == 0xFFFC && (f = fmt_get(id))->kind == K_IMAGE) {
      const Image *im = image_get(f->obj);
      if (im) {
        float ih = im->w > avail && avail > 10 ? im->h * avail / im->w : im->h;
        if (ih > img) img = ih;
      }
      if (l->b - l->a == 1 && asc == 0) break;
      continue;
    }
    int cjk = i < l->b && is_cjk(p->t[i].c);
    if (id == last && (cjk <= jp)) continue;
    jp = id == last ? cjk | jp : cjk;
    last = id;
    f = fmt_get(id);
    pt = (float)f->hps / 2;
    if (word_metrics(f->font, f->b, f->i, &a, &h)) {
      if (h < 1.4f) ms = pt;
    } else if (cjk && !(g_press & 16)) {                 /* Japanese text in a Latin font: MS Mincho steps in */
      a = 1.0078f;
      h = 1.2969f;
    }
    if (h * pt > tall) {
      tall = h * pt;
      high = h;
    }
    if (a * pt > asc) asc = a * pt;
    if ((h - a) * pt > desc) desc = (h - a) * pt;
  }
  if (p->pf.list && p->pf.lab && l->a == 0 && g_press & 4) {        /* labels only count in the older documents */
    CharFmt q = label_fmt(p);
    float pt = (float)q.hps / 2, a, h;
    if (q.hps > fmt_get(p->ef)->hps && .9864f * pt > asc) asc = .9864f * pt;
    if (word_metrics(q.font, q.b, q.i, &a, &h) && h < 1.4f) ms = pt;
  }
  int snap = g_grid > 0 && !p->pf.nosnap && !(p->pf.rule == LINE_LEAST && p->pf.line <= 0);        /* "at least 0" leaves the grid */
  if (ms > 0 && !snap && (p->pf.rule == LINE_LEAST ? high > 1.6f : !p->pf.rule && high > 1.4f && high < 1.6f && fabsf(tall - high * ms) < .01f)) {
    float lead = high > 1.6f ? .15f / 1.3f * tall : .1526f * ms;       /* the space above goes below where these fonts are mixed */
    asc -= lead;
    desc += lead;
  }
  float h = asc + desc, v = (float)(p->pf.line > 0 || p->pf.rule == LINE_LEAST ? p->pf.line : 240) / (p->pf.rule ? 20.f : 240.f);
  l->asc = asc;
  l->h = h;
  if (p->pf.rule == LINE_EXACT) {
    l->h = v;
    l->asc = .8f * v;
    return;
  }
  if (p->pf.rule == LINE_LEAST && v > h) l->h = v;
  if (snap) {                                              /* in the middle of as many rows as it needs */
    float w = ceilf(l->h / g_grid - .001f) * g_grid;
    if (!p->pf.rule && g_grid * v > w) w = g_grid * v;
    l->over = (w - h) / 2;
    if (l->h > g_grid && h < g_grid) l->asc += w * .5018f + .08f * v - .695f * h - .06f;      /* measured */
    else l->asc += (w - h) / 2;
    l->h = w;
  }
  else if (p->pf.rule) l->asc += l->h - h;
  else if (!p->pf.rule) {
    l->h = h * v;
    if (v > 1) l->over = h * v - h;
    if (v < 1) l->asc = asc * v;
  }
  if (img > l->asc) {
    l->h += img + 2 - l->asc;
    l->asc = img + 2;
  }
}
/* What can give way in a line, or take more space. */
typedef struct {
  float mark, ideo, gap, lat;                            /* halves of punctuation, U+3000, space between the scripts, Latin spaces */
  int nmark, njp, nlat, nideo, ngap;
} Give;
/* The free half of a punctuation mark in points, in a line that ends before character end; 0 where another mark took it already. */
static float half_box(const Para *p, int i, int first, int end) {
  uint32_t c = p->t[i].c;
  if (c < 0x3001 || !punct(c)) return 0;
  const CharFmt *f = fmt_get(p->t[i].f);
  float w = font_glyph(f->font, f->b, f->i, c).adv, pt = (float)f->hps / 2;
  int k = punct(c);
  if (w < .99f || f->kind || (k == 1 && i == first && (i || !p->pf.list))) return 0;       /* at the start of a line, but not after a label */
  if (k != 1 && auto_gap(p, i, end) < 0) return 0;
  return (pt + (p->pf.nosnap ? 0 : g_cspace)) / 2;
}
static void give(Give *g, const Para *p, int i, int first, float w, float gap) {
  uint32_t c = p->t[i].c;
  float h = half_box(p, i, first, p->n);
  if (h > 0) {
    g->mark += h;
    g->nmark++;
  }
  if (c == 0x3000) {
    g->ideo += w / 2;
    g->nideo++;
  }
  else if (c == ' ') {
    g->lat += w;
    g->nlat++;
  }
  else if (is_cjk(c)) g->njp++;
  if (gap > 0 && (is_cjk(c) || (i + 1 < p->n && is_cjk(p->t[i + 1].c)))) {
    g->gap += gap;
    g->ngap++;
  }
}
/* A Latin space gives up to this part of its width. */
static float shrink(int justify) {
  return g_press & PRESS_NEW ? justify ? .25f : 0 : g_press & 1 ? .19f : 0;
}
static float can_give(const Give *g, int justify, float spare) {
  float v = 0, lat = g->lat * shrink(justify);
  if (g_press & PRESS_NEW) {                             /* the more there is to squeeze, the longer a line may be (measured) */
    int on = g_press & 1;
    float room = (on ? g->ideo + g->mark : 0) + g->gap / 2;
    if (!justify) return 0;
    v = spare * ((on ? .63f * (float)g->nmark + .9f * (float)g->nideo : 0) + .065f * (float)g->ngap);
    if (v > room) v = room;
  }
  else {
    if (g_press & 1) v = g->ideo > 0 || g->mark > 0 ? g->ideo + g->mark : justify ? g->gap / 2 : 0;
    if (v > spare) v = spare;                            /* squeezing has to be less work than stretching the line without the word */
  }
  if (v < 0) v = 0;
  return !g->njp && lat > v ? lat : v;
}
static int takes(const Para *p, int i, int latin) {      /* does justification space go after this character? */
  uint32_t c = p->t[i].c;
  return is_space(c) || (!latin && (is_cjk(c) || is_cjk(p->t[i + 1].c)));
}
/* Sets a line that begins at l->x and ends before character e (without the spaces at its end). */
static void fit(const Para *p, PLine *l, int e, float lim) {
  Give g;
  float w = 0, gap, cw, need, last = 0, lh = 0;
  int q, tabs = l->a, just = p->pf.align == AL_JUSTIFY, latin, press = g_press & 1 && (just || !(g_press & PRESS_NEW));
  memset(&g, 0, sizeof g);
  for (q = l->a; q < e; q++) {
    if (p->t[q].c == '\t') {
      w += tab_width(p, l->x + w, lim, q, p->n, NULL);
      tabs = q + 1;
      memset(&g, 0, sizeof g);
      continue;
    }
    cw = ch_width(p, q, l->avail);
    gap = auto_gap(p, q, e);
    if (q + 1 == e && (hangs_out(p->t[q].c) || punct(p->t[q].c) == 2)) {
      last = hangs_out(p->t[q].c) ? cw : 0;
      lh = half_box(p, q, l->a, e);
    } else give(&g, p, q, l->a, cw, gap);
    w += cw + gap;
  }
  l->w = w;
  need = w - l->avail;
  if (need > .05f) {
    float room = g.ideo + g.mark;
    if (!press) need -= last;
    else if (lh > 0 && need <= lh + .05f) need -= lh;
    else if (room > 0 && need <= room + .05f) {}
    else if (room > 0 && lh > 0 && need - lh <= room + .05f) need -= lh;
    else need -= last;
    if (need > .05f) {
      if (g.lat > 0 && !g.njp && need <= g.lat * shrink(just) + .06f) l->wide = -need / g.lat;
      else if (press && !just) {
        for (q = l->a; q < e && need > .05f; q++) if ((cw = half_box(p, q, l->a, e)) > 0) {
            need -= cw;
            l->w -= cw;
            l->half++;
          }
      } else if (press && room > 0) {                /* the wide spaces first, then the marks */
        float a = need < g.ideo ? need : g.ideo;
        if (g.ideo > 0) l->wide = -a / (2 * g.ideo);
        if (g.mark > 0) l->sqz = (need - a) / g.mark;
        if (g.gap > 0 && need > room) l->gap = (room - need) / g.gap;
      }
      else if (just && g.gap > 0 && g.njp) l->gap = -need / g.gap;
      else if (just && g.lat > 0) l->wide = -need / g.lat;
      if (l->gap < -1) l->gap = -1;
      if (l->sqz > 1) l->sqz = 1;
      if (l->wide < -.5f) l->wide = -.5f;
    }
  }
  if (!just || l->brk) return;
  latin = g.nlat > g.njp;
  for (q = tabs; q + 1 < e; q++) l->gaps += takes(p, q, latin);
  if (need >= 0 || !l->gaps) return;
  if (g.gap > 0) {
    l->gap = -need / g.gap;
    if (l->gap > 1) l->gap = 1;
    need += l->gap * g.gap;
  }
  if (need < 0) l->add = -need / (float)l->gaps;
}
static PLay *plan(Para *p, float width, const char *label) {
  float lw = label_width(p, label), left = TW(p->pf.left), right = TW(p->pf.right);
  int i = 0, cap = 0, just = p->pf.align == AL_JUSTIFY;
  if (p->lay && fabsf(p->lay->w - width) < .01f && fabsf(p->lay->label - lw) < .01f && p->lay->grid == g_grid && p->lay->cspace == g_cspace && p->lay->tab == g_tab && p->lay->press == g_press) return p->lay;
  plan_free(p->lay);
  PLay *L = p->lay = xalloc(sizeof *L);
  L->w = width;
  L->label = lw;
  L->grid = g_grid;
  L->cspace = g_cspace;
  L->tab = g_tab;
  L->press = g_press;
  if (left > width - 30) left = width > 30 ? width - 30 : 0;
  if (left + right > width - 30) right = 0;
  do {
    PLine l;
    Give g;
    float x, x0, xb, xe, lim = width - right;        /* xb: end of the line if it is broken at brk */
    int brk = -1, k;
    memset(&l, 0, sizeof l);
    memset(&g, 0, sizeof g);
    l.a = i;
    x0 = left + (L->nl ? 0 : TW(p->pf.first));
    if (x0 < left && x0 < 0) x0 = left < 0 ? left : 0;
    if (!L->nl && p->pf.list) {
      float e = x0 + lw;
      x0 = e > left ? e : left;
    }
    x = xb = xe = x0;
    for (k = i; k < p->n; k++) {
      uint32_t c = p->t[k].c;
      float w, gap, over;
      if (k > i && may_break(p, k)) {
        brk = k;
        xb = xe;
      }
      if (c == '\n' || c == '\f') {
        k++;
        l.brk = c == '\f' ? 2 : 1;
        break;
      }
      w = c == '\t' ? tab_width(p, x, lim, k, p->n, NULL) : ch_width(p, k, lim - x0);
      over = x + w - lim;
      if (over > .05f && k > i && !is_space(c)) {
        Give t = g;
        int hang = !(p->pf.nokin & 2) && !p->tbl && (just || !(g_press & PRESS_NEW)) && hangs_out(c) && !(k + 1 < p->n && no_start(p->t[k + 1].c));
        if (!hang) give(&t, p, k, i, w, 0);
        /* a mark that closes stands in the margin where the text before it fits */
        if ((hang ? over - w : over) > can_give(&t, just, lim - xb) + .05f) {
          k = brk > i ? brk : k;
          break;
        }
      }
      gap = auto_gap(p, k, p->n);
      give(&g, p, k, i, w, gap);
      if (c == '\t') memset(&g, 0, sizeof g);
      if (!is_space(c)) xe = x + w;
      x += w + gap;
    }
    l.b = k;
    if (k >= p->n && !l.brk) l.brk = 1;
    int e = l.b;
    while (e > l.a && (is_space(p->t[e - 1].c) || p->t[e - 1].c < 32) && p->t[e - 1].c != '\t') e--;
    l.avail = lim - x0;
    l.x = x0;
    fit(p, &l, e, lim);
    int al = p->pf.frame ? p->pf.frame - 1 : p->pf.align;
    if (al == AL_CENTER) l.x += (l.avail - l.w) / 2;
    else if (al == AL_RIGHT) l.x += l.avail - l.w;
    if (l.x < 0 && left >= 0) l.x = 0;
    line_metrics(p, &l, lim - x0);
    if (L->nl == cap) {
      cap = cap * 2 + 4;
      L->l = xrealloc(L->l, sizeof(PLine) * (size_t)cap);
    }
    L->l[L->nl++] = l;
    i = l.b;
  } while (i < p->n);
  if (p->n && (p->t[p->n - 1].c == '\n' || (g_press & 8 && p->t[p->n - 1].c == '\f'))) {    /* the empty line after a final line break, in older documents a page break too */
    PLine l = { .a = p->n, .b = p->n, .x = left, .avail = width - right - left, .brk = 1 };
    line_metrics(p, &l, l.avail);
    L->l = xrealloc(L->l, sizeof(PLine) * (size_t)(L->nl + 1));
    L->l[L->nl++] = l;
  }
  return L;
}
float *line_xs(const Para *p, const PLine *l) {
  static float *xs;
  static int cap;
  int n = l->b - l->a, i, tabs = l->a, e = l->b, half = l->half, jp = 0, lat = 0, ideo = 0, latin;
  float x = l->x;
  if (n + 2 > cap) {
    cap = n * 2 + 64;
    xs = xrealloc(xs, sizeof *xs * (size_t)cap);
  }
  while (e > l->a && is_space(p->t[e - 1].c)) e--;
  for (i = l->a; i < e; i++) {
    if (p->t[i].c == '\t') {
      tabs = i + 1;
      jp = lat = ideo = 0;
    }
    else if (p->t[i].c == ' ') lat++;
    else if (p->t[i].c == 0x3000) ideo = 1;
    else if (is_cjk(p->t[i].c)) jp++;
  }
  latin = lat > jp;
  for (i = l->a; i < l->b; i++) {
    uint32_t c = p->t[i].c;
    float w, gap, h = 0, after = 0;
    if (c == '\t') {
      xs[i - l->a] = x;
      x += tab_width(p, x, l->x + l->avail, i, p->n, NULL);
      continue;
    }
    w = ch_width(p, i, l->avail);
    gap = auto_gap(p, i, e);
    if (i >= tabs && i < e) {
      if ((l->sqz > 0 || half) && (h = half_box(p, i, l->a, e)) > 0 && (i + 1 < e || punct(c) != 2)) {
        if (l->sqz > 0) h *= l->sqz;
        else half--;
        if (punct(c) == 2) after = h;
        else if (punct(c) == 1) x -= h;
        else {
          x -= h / 2;
          after = h / 2;
        }
      }
      if (c == (ideo ? 0x3000 : ' ') && l->wide < 0) w += w * l->wide;
      if (gap > 0 && l->gap != 0 && (is_cjk(c) || (i + 1 < e && is_cjk(p->t[i + 1].c)))) gap += gap * l->gap;
      if (l->add > 0 && i + 1 < e && takes(p, i, latin)) w += l->add;
    }
    xs[i - l->a] = x;
    x += w + gap - after;
  }
  xs[n] = x;
  return xs;
}

/* ── pages ─────────────────────────────────────────────────────────── */
typedef struct {
  Doc *d;
  Layout *L;
  int page;
  float y, *noteh;
  int cnh;
  float *part;                        /* where the text of the cells ends on each page of a row on several, from page part0 on */
  int part0, npart;
  float hdr;                          /* height of the table header repeated on the pages a row goes on to */
} Flow;

void layout_free(Layout *L) {
  if (!L) return;
  free(L->v);
  free(L->b);
  free(L->nt);
  free(L->pv);
  free(L->label);
  free(L->sh);
  free(L->dc);
  for (int i = 0; i < L->nhf; i++) doc_free(L->hf[i]);
  free(L->hf);
  free(L);
}
const PLine *vline(const Doc *d, const VLine *v) {
  return &d->s.p[v->p]->lay->l[v->li];
}

static float *noteh(Flow *f, int page) {
  if (page >= f->cnh) {
    int n = page * 2 + 16;
    f->noteh = xrealloc(f->noteh, sizeof(float) * (size_t)n);
    memset(f->noteh + f->cnh, 0, sizeof(float) * (size_t)(n - f->cnh));
    f->cnh = n;
  }
  return &f->noteh[page];
}
#define UNIT .12f                                       /* Word places lines on a grid of 1/600 inch */
static float page_top(const Layout *L, int page) {
  return page < L->cols ? L->mt0 : L->mt;
}
static void add_deco(Flow *f, VDeco v);
static void add_line(Flow *f, int p, int li, int page, float x, float y, int rep) {
  Layout *L = f->L;
  const Para *q = f->d->s.p[p];
  if (!li && !rep) for (int i = 0; i < q->n; i++) if (q->t[i].c == 0xFFFC && fmt_get(q->t[i].f)->kind == K_SHAPE) {      /* what is anchored here */
        const Shape *s = shape_get(fmt_get(q->t[i].f)->obj);
        if (!s) continue;
        if (L->nsh == L->csh) {
          L->csh = L->csh * 2 + 16;
          L->sh = xrealloc(L->sh, sizeof *L->sh * (size_t)L->csh);
        }
        float bx = s->hrel == REL_PAGE ? 0 : s->hrel == REL_MARGIN ? L->ml : x, by = s->vrel == REL_PAGE ? 0 : s->vrel == REL_MARGIN ? page_top(L, page) : y;
        if (s->hal) bx += ((s->hrel == REL_PAGE ? L->pw : s->hrel == REL_MARGIN ? L->tw : L->cw) - s->w) * (float)(s->hal - 1) / 2;
        else bx += s->x;
        if (s->val && s->vrel != REL_TEXT) by += ((s->vrel == REL_PAGE ? L->ph : L->th) - s->h) * (float)(s->val - 1) / 2;
        else by += s->y;
        L->sh[L->nsh++] = (VShape) {
          page, fmt_get(q->t[i].f)->obj, bx, by
        };
      }
  float asc = f->d->s.p[p]->lay->l[li].asc;
  y = ceilf((y + asc) / UNIT - .5f) * UNIT - asc;
  if (L->nv == L->cv) {
    L->cv = L->cv * 2 + 256;
    L->v = xrealloc(L->v, sizeof *L->v * (size_t)L->cv);
  }
  L->v[L->nv++] = (VLine) {
    p, li, page, x, y, rep, 0
  };
  const PLine *z = &q->lay->l[li];
  for (int i = z->a, e; i < z->b; i = e) {                               /* boxes around text */
    int id = fmt_get(q->t[i].f)->bdr;
    for (e = i + 1; e < z->b && fmt_get(q->t[e].f)->bdr == id; e++) {}
    if (!id || edge_width(edge_get(id)) <= 0) continue;
    const float *xs = line_xs(q, z);
    float w = edge_width(edge_get(id)), a = x + xs[i - z->a], b = x + xs[e - z->a], a1 = 0, h1 = 0, u, v;
    const CharFmt *cf = fmt_get(q->t[i].f);
    if (!word_metrics(cf->font, cf->b, cf->i, &a1, &h1)) h1 = 1.3f, a1 = 1;
    u = y + asc - a1 * (float)cf->hps / 2;
    v = u + h1 * (float)cf->hps / 2;
    for (int k = 0; k < 4; k++) add_deco(f, (VDeco) {
      page, k == 3 ? b : a, k == 1 ? v - w : u, k < 2 ? b - a : 0, k < 2 ? 0 : v - u, 0, (uint16_t)id, k > 1
    });
  }
  if (page >= L->npages) L->npages = page + 1;
}
static void add_box(Flow *f, VBox b) {
  Layout *L = f->L;
  if (L->nb == L->cb) {
    L->cb = L->cb * 2 + 64;
    L->b = xrealloc(L->b, sizeof *L->b * (size_t)L->cb);
  }
  L->b[L->nb++] = b;
  if (b.page >= L->npages) L->npages = b.page + 1;
}
#define NOTE_PT 9.f
static Para *note_para(Doc *d, Note *n) {
  if (!n->para) {
    CharFmt cf = d->s.st[ST_NORMAL].cf;
    const char *s = n->text;
    int c;
    n->para = xalloc(sizeof *n->para);
    n->para->ref = 1;
    n->para->pf.line = LINE_PCT(100);
    cf.hps = (uint16_t)(NOTE_PT * 2);
    n->para->ef = fmt_id(&cf);
    while ((c = u8_get(&s))) {
      Ch t = { (uint32_t)c, n->para->ef };
      para_put(n->para, n->para->n, &t, 1);
    }
  }
  return n->para;
}
static float note_height(Flow *f, int id) {
  Note *n = note_get(id);
  float h = 0;
  int i;
  if (!n) return 0;
  PLay *q = plan(note_para(f->d, n), f->L->tw - 16, "");
  for (i = 0; i < q->nl; i++) h += q->l[i].h;
  return h;
}
/* Total height of the footnotes referenced from a line. */
static float line_notes(Flow *f, const Para *p, const PLine *l) {
  float h = 0;
  int i;
  for (i = l->a; i < l->b; i++) if (p->t[i].c == 0xFFFC && fmt_get(p->t[i].f)->kind == K_NOTE) h += note_height(f, fmt_get(p->t[i].f)->obj);
  return h;
}
static void place_notes(Flow *f, const Para *p, const PLine *l, int page) {
  Layout *L = f->L;
  int i;
  for (i = l->a; i < l->b; i++) if (p->t[i].c == 0xFFFC && fmt_get(p->t[i].f)->kind == K_NOTE) {
      int id = fmt_get(p->t[i].f)->obj;
      Note *n = note_get(id);
      float h = note_height(f, id), *t = noteh(f, page);
      if (!n) continue;
      if (*t == 0) *t = 10;                          /* rule and space above the first note */
      if (L->nnt == L->cnt) {
        L->cnt = L->cnt * 2 + 16;
        L->nt = xrealloc(L->nt, sizeof *L->nt * (size_t)L->cnt);
      }
      L->nt[L->nnt++] = (VNote) {
        page, id, n->no, L->ml, *t, h
      };
      *t += h;
    }
}
static float bottom(Flow *f, float extra) {
  float n = *noteh(f, f->page), e = extra > 0 && n == 0 ? extra + 10 : extra;
  float t = n + e;
  if (t > f->L->th * .7f) t = f->L->th * .7f;
  return f->L->mt + f->L->th - t;
}
static void next_page(Flow *f) {
  f->page++;
  f->y = page_top(f->L, f->page);
  if (f->page >= f->L->npages) f->L->npages = f->page + 1;
}

/* A column counts as a page while flowing; this one starts on a new sheet. */
static void new_sheet(Flow *f) {
  int n = f->L->cols;
  f->page += n - 1 - f->page % n;
  next_page(f);
}

/* Contextual spacing: list items and the like stand close together. */
static int same_kind(const Doc *d, int i, int j) {
  if (i < 0 || j < 0 || i >= d->s.n || j >= d->s.n) return 0;
  const Para *a = d->s.p[i], *b = d->s.p[j];
  return a->pf.style == b->pf.style && a->pf.list == b->pf.list && a->pf.num == b->pf.num && a->tbl == b->tbl && a->row == b->row && a->col == b->col;
}
static float space_after(const Doc *d, int i) {
  return d->s.p[i]->pf.ctx && same_kind(d, i, i + 1) ? 0 : TW(d->s.p[i]->pf.after);
}
static float space_before(const Doc *d, int i) {
  const Para *p = d->s.p[i], *q = i ? d->s.p[i - 1] : NULL;
  float b = p->pf.ctx && same_kind(d, i - 1, i) ? 0 : TW(p->pf.before), a;
  if (d->s.pg.addsp || !q || q->tbl != p->tbl || (p->tbl && (q->row != p->row || q->col != p->col))) return b;
  a = space_after(d, i - 1);
  return b > a ? b - a : 0;
}
/* A character grid leaves room for whole cells only. */
static float line_room(const Doc *d, const Para *p, float w) {
  float c = (float)d->s.st[ST_NORMAL].cf.hps / 2 + g_cspace;
  return g_cspace != 0 && !(g_press & PRESS_NEW) && !p->pf.nosnap && c > 1 && c < w ? floorf(w / c + .001f) * c : w;
}
static void add_deco(Flow *f, VDeco v) {
  Layout *L = f->L;
  if (L->ndc == L->cdc) {
    L->cdc = L->cdc * 2 + 64;
    L->dc = xrealloc(L->dc, sizeof *L->dc * (size_t)L->cdc);
  }
  L->dc[L->ndc++] = v;
}
/* Paragraphs with the same borders and indents share one frame. */
static int same_frame(const Doc *d, int i, int j) {
  if (i < 0 || j < 0 || i >= d->s.n || j >= d->s.n) return 0;
  const Para *p = d->s.p[i], *q = d->s.p[j];
  const ParaFmt *a = &p->pf, *b = &q->pf;
  return !memcmp(a->edge, b->edge, sizeof a->edge) && a->left + (a->first < 0 ? a->first : 0) == b->left + (b->first < 0 ? b->first : 0) && a->right == b->right && p->tbl == q->tbl && (!p->tbl || (p->row == q->row && p->col == q->col));
}
static float edge_room(int id) {
  const Edge *e = edge_get(id);
  return id ? edge_width(e) + e->space : 0;
}
static int framed(const ParaFmt *f) {
  return f->edge[0] | f->edge[1] | f->edge[2] | f->edge[3];
}
/* What the borders of paragraph i take above its text and below it, and the space around it: that stays outside the frame. */
static float frame_top(const Doc *d, int i) {
  const ParaFmt *f = &d->s.p[i]->pf;
  if (!framed(f)) return 0;
  if (!same_frame(d, i - 1, i)) return edge_room(f->edge[EG_TOP]);
  return f->edge[EG_INH] ? edge_room(f->edge[EG_INH]) : 0;
}
static float frame_bottom(const Doc *d, int i) {
  const ParaFmt *f = &d->s.p[i]->pf;
  if (!framed(f)) return 0;
  if (!same_frame(d, i, i + 1)) return edge_room(f->edge[EG_BOTTOM]);
  return f->edge[EG_INH] ? edge_get(f->edge[EG_INH])->space : 0;
}
/* Draws the part of paragraph i whose lines stand from y0 to y1; the text area begins at x and is w wide. */
static void frame_put(Flow *f, int i, int page, float x, float w, float y0, float y1, int first, int last) {
  const ParaFmt *q = &f->d->s.p[i]->pf;
  const Edge *e[4];
  float a = x + TW(q->left + (q->first < 0 ? q->first : 0)), b = x + w - TW(q->right), wd[4], t, u;
  int k, box = framed(q), up = first && same_frame(f->d, i - 1, i), down = last && same_frame(f->d, i, i + 1);
  if (!box && !q->shd) return;
  for (k = 0; k < 4; k++) {
    e[k] = edge_get(q->edge[k]);
    wd[k] = edge_width(e[k]);
  }
  if (box) {
    if (q->edge[EG_LEFT]) a -= e[EG_LEFT]->space;
    if (q->edge[EG_RIGHT]) b += e[EG_RIGHT]->space;
    y0 -= first ? up ? frame_top(f->d, i) : (float)e[EG_TOP]->space : 0;                    /* now the inner sides of the borders */
    y1 += last ? down ? frame_bottom(f->d, i) + (space_after(f->d, i) + space_before(f->d, i + 1)) : (float)e[EG_BOTTOM]->space : 0;
  }
  if (q->shd) add_deco(f, (VDeco) {
    page, a, y0, b - a, y1 - y0, q->shd - 1, 0, 0
  });
  if (!box) return;
  t = y0 - (first && !up ? wd[EG_TOP] : 0);
  u = y1 + (last && !down ? wd[EG_BOTTOM] : 0);
  for (k = EG_LEFT; k <= EG_RIGHT; k += 2) if (wd[k] > 0) add_deco(f, (VDeco) {
    page, k == EG_LEFT ? a - wd[k] / 2 : b + wd[k] / 2, t, 0, u - t, 0, q->edge[k], 1
  });
  a -= wd[EG_LEFT];
  b += wd[EG_RIGHT];
  if (first && !up && wd[EG_TOP] > 0) add_deco(f, (VDeco) {
    page, a, t, b - a, 0, 0, q->edge[EG_TOP], 0
  });
  if (up && q->edge[EG_INH]) add_deco(f, (VDeco) {
    page, a, y0, b - a, 0, 0, q->edge[EG_INH], 0
  });
  if (last && !down && wd[EG_BOTTOM] > 0) add_deco(f, (VDeco) {
    page, a, y1, b - a, 0, 0, q->edge[EG_BOTTOM], 0
  });
}
static void flow_para(Flow *f, int i) {
  Doc *d = f->d;
  Para *p = d->s.p[i];
  Layout *L = f->L;
  int k, n;
  float w = line_room(d, p, L->tw);
  PLay *q = plan(p, w, L->label[i]);
  n = q->nl;
  if (p->pf.frame) {
    float y = f->y;
    for (k = 0; k < n; y += q->l[k++].h) add_line(f, i, k, f->page, L->ml, y, 0);
    return;
  }
  if (p->pf.pgbrk && (f->y > page_top(L, f->page) || f->page % L->cols || (L->nv && L->v[L->nv - 1].page == f->page))) new_sheet(f);
  if (f->y > page_top(L, f->page) || !i || p->pf.pgbrk) f->y += space_before(d, i);
  if (p->pf.keep && f->y > page_top(L, f->page) && i + 1 < d->s.n) {               /* a heading stays with what follows */
    float need = 0;
    const Para *nx = d->s.p[i + 1];
    for (k = 0; k < n; k++) need += q->l[k].h;
    need += space_after(d, i) + (nx->tbl ? 20 : space_before(d, i + 1) + plan(d->s.p[i + 1], line_room(d, nx, L->tw), L->label[i + 1])->l[0].h * (nx->tbl ? 1 : 2));
    if (f->y + need > bottom(f, 0) && need < L->th * .6f) next_page(f);
  }
  float y0, end = frame_bottom(d, i);
  int from = 0;
  f->y += frame_top(d, i);
  y0 = f->y;
  for (k = 0; k < n; k++) {
    const PLine *l = &q->l[k];
    float nh = line_notes(f, p, l), more = k == n - 1 ? end : 0;
    if (f->y > page_top(L, f->page)) {
      int over = f->y + l->h + (more > 0 ? more : -l->over) > bottom(f, nh) + .01f;
      if (!over && !p->pf.split && n > 1 && (k == 0 || k == n - 2) && !l->brk) {    /* no widows, no orphans */
        const PLine *m = &q->l[k + 1];
        if (f->y + l->h + m->h - m->over > bottom(f, nh + line_notes(f, p, m)) + .01f) over = k == 0 || n > 3;
      }
      if (over) {
        if (k > from) frame_put(f, i, f->page, L->ml, L->tw, y0, f->y, !from, 0);
        next_page(f);
        if (!k) f->y += frame_top(d, i);
        from = k;
        y0 = f->y;
      }
    }
    add_line(f, i, k, f->page, L->ml, f->y, 0);
    place_notes(f, p, l, f->page);
    f->y += l->h;
    if (l->brk == 2) {
      frame_put(f, i, f->page, L->ml, L->tw, y0, f->y, !from, k == n - 1);
      new_sheet(f);
      from = k + 1;
      y0 = f->y;
    }
  }
  if (from < n) {
    frame_put(f, i, f->page, L->ml, L->tw, y0, f->y, !from, 1);
    f->y += end;
  }
  f->y += space_after(d, i);
}

#define PADX 5.4f
/* The border a cell wants on one side: its own, or the one of the table. */
static int cell_edge(const Table *t, int r, int c, int side) {
  const Cell *e = &CELL(t, r, c);
  int k = side;
  if (e->edge[side]) return e->edge[side];
  if (!t->borders) return 0;
  if (side == EG_TOP && r) k = EG_INH;
  if (side == EG_LEFT && c) k = EG_INV;
  if (side == EG_BOTTOM && r + e->rs < t->rows) k = EG_INH;
  if (side == EG_RIGHT && c + e->cs < t->cols) k = EG_INV;
  if (t->edge[k]) return t->edge[k];
  for (k = 0; k < 6; k++) if (t->edge[k]) return 0;
  return edge_line();
}
/* The border above (side EG_TOP) or left of the grid place r, c, which may lie one behind the last: the wider one of both cells. */
static int grid_edge(const Table *t, int r, int c, int side) {
  int up = side == EG_TOP, r1 = r - up, c1 = c - !up, a = 0, b = 0, ra = -1, ca = -1, rb = -2, cb = -2;
  if (r < t->rows && c < t->cols) {
    owner_of(t, r, c, &rb, &cb);
    b = cell_edge(t, rb, cb, side);
  }
  if (r1 >= 0 && c1 >= 0) {
    owner_of(t, r1, c1, &ra, &ca);
    a = cell_edge(t, ra, ca, up ? EG_BOTTOM : EG_RIGHT);
  }
  if (ra == rb && ca == cb) return 0;                                 /* inside a merged cell */
  return edge_width(edge_get(a)) > edge_width(edge_get(b)) ? a : b;
}
static float row_rule(const Table *t, int r) {                        /* the borders above a row take this much of its height */
  float w = 0, v;
  int c;
  for (c = 0; c < t->cols; c++) if ((v = edge_width(edge_get(grid_edge(t, r, c, EG_TOP)))) > w) w = v;
  return w;
}
static void rule_put(Flow *f, const Table *t, const float *x, int r, int page, float y) {
  int c, k, e;
  for (c = 0; c < t->cols; c = k) {
    e = grid_edge(t, r, c, EG_TOP);
    for (k = c + 1; k < t->cols && grid_edge(t, r, k, EG_TOP) == e; k++) {}
    if (edge_width(edge_get(e)) <= 0) continue;
    int q = r < t->rows ? r : r - 1;
    float a = x[c] - edge_width(edge_get(grid_edge(t, q, c, EG_LEFT))) / 2, b = x[k] + edge_width(edge_get(grid_edge(t, q, k, EG_LEFT))) / 2;
    add_deco(f, (VDeco) {
      page, a, y, b - a, 0, 0, (uint16_t)e, 0
    });
  }
}
/* The borders of one row, or of its part on a page. */
static void row_edges(Flow *f, const Table *t, const float *x, int r, int page, float y0, float y1, int last) {
  int c, e;
  float w = last ? row_rule(t, r + 1) : 0;
  rule_put(f, t, x, r, page, y0);
  for (c = 0; c <= t->cols; c++) if ((e = grid_edge(t, r, c, EG_LEFT)) && edge_width(edge_get(e)) > 0) add_deco(f, (VDeco) {
    page, x[c], y0, 0, y1 + w - y0, 0, (uint16_t)e, 1
  });
  if (last) rule_put(f, t, x, r + 1, page, y1);
}
static float cell_pad(const Table *t, const Cell *e, int k) {
  return TW(e->pads >> k & 1 ? e->pad[k] : t->pad[k]);
}
static float cell_plan(Flow *f, int *i, int row, int col, const Table *t, float w, float rule) {
  Doc *d = f->d;
  const Cell *e = &CELL(t, row, col);
  w -= cell_pad(t, e, 1) + cell_pad(t, e, 3);
  float h = rule + cell_pad(t, e, 0) + cell_pad(t, e, 2);
  int k;
  for (; *i < d->s.n; (*i)++) {
    Para *p = d->s.p[*i];
    if (p->tbl != t->id || p->row != row || p->col != col) break;
    PLay *q = plan(p, w > 12 ? w : 12, f->L->label[*i]);
    h += space_before(d, *i) + frame_top(d, *i) + frame_bottom(d, *i) + space_after(d, *i);
    for (k = 0; k < q->nl; k++) h += q->l[k].h;
  }
  return h;
}
/* How many lines from k on stay in this room when the paragraph is divided: no single line is left alone. */
static int stay(const Para *p, int k, float room) {
  int n = p->lay->nl - k, m;
  for (m = 0; m < n && (room -= p->lay->l[k + m].h) > -.01f; m++) {}
  if (m < n && !p->pf.split) {
    if (n - m < 2) m = n - 2;
    if (!k && m < 2) m = 0;
  }
  return m > 0 ? m : 0;
}
static int row_splits(Flow *f, const Table *t, const int *at, const float *ch, int r, float rule, float room) {
  Doc *d = f->d;
  int c, id = t->id;
  float text = 0;
  for (c = 0; c < t->cols; c++) {
    const Cell *e = &CELL(t, r, c);
    int i = at[c];
    if (e->whole || e->rh < 0) return 0;
    if (!e->cs || i >= d->s.n || d->s.p[i]->tbl != id || d->s.p[i]->row != r || d->s.p[i]->col != c) continue;
    if (ch[c] > text) text = ch[c];
    if (!stay(d->s.p[i], 0, room - rule - cell_pad(t, e, 0) - cell_pad(t, e, 2) - space_before(d, i) - frame_top(d, i))) return 0;
  }
  for (c = 0; c < t->cols; c++) if (CELL(t, r, c).rh && text <= TW(CELL(t, r, c).rh) + rule) return 0;
  return text > 0;
}
/* Sets the paragraphs of one cell from (page, y), down by `down`; lines that do not fit go on to the next page. */
static void cell_put(Flow *f, int i, const Table *t, float x, int *page, float *y, int split, int rep, float rule, float down) {
  Doc *d = f->d;
  const Para *c = d->s.p[i];
  int k, id = c->tbl, row = c->row, col = c->col;
  const Cell *e = &CELL(t, row, col);
  float end = f->L->mt + f->L->th - cell_pad(t, e, 2);
  rule += cell_pad(t, e, 0);
  *y += rule + down;
  x += cell_pad(t, e, 1);
  for (; i < d->s.n && d->s.p[i]->tbl == id && d->s.p[i]->row == row && d->s.p[i]->col == col; i++) {
    const Para *p = d->s.p[i];
    int from = 0, stop = p->lay->nl;
    float y0;
    *y += space_before(d, i) + frame_top(d, i);
    y0 = *y;
    if (split) stop = stay(p, 0, end - *y);
    for (k = 0; k < p->lay->nl; k++) {
      const PLine *l = &p->lay->l[k];
      if (k == stop) {
        if (*y > page_top(f->L, *page) + f->hdr + rule) {
          if (k > from) frame_put(f, i, *page, x, p->lay->w, y0, *y, !from, 0);
          int q = *page - f->part0;
          if (q >= f->npart) {
            f->part = xrealloc(f->part, sizeof *f->part * (size_t)(q + 1));
            while (f->npart <= q) f->part[f->npart++] = 0;
          }
          if (*y + cell_pad(t, e, 2) > f->part[q]) f->part[q] = *y + cell_pad(t, e, 2);
          ++*page;
          *y = y0 = page_top(f->L, *page) + f->hdr + rule;
          from = k;
          stop = k + stay(p, k, end - *y);
        }
        if (k == stop) stop++;                                         /* higher than a page */
      }
      add_line(f, i, k, *page, x, *y, rep);
      if (!rep) place_notes(f, p, l, *page);
      *y += l->h;
    }
    frame_put(f, i, *page, x, p->lay->w, y0, *y, !from, 1);
    *y += frame_bottom(d, i) + space_after(d, i);
  }
  *y += cell_pad(t, e, 2);
}
/* Repeats the first row at the top of a page (-1: only looks). Returns its height, 0 if it is not repeated. */
static float table_header(Flow *f, const Table *t, const float *x, const int *at, const float *ch, const float *h, float rule, int r, int page) {
  int c;
  if (!t->header || !r || h[0] >= f->L->th / 3) return 0;
  for (c = 0; c < t->cols; c++) if (CELL(t, 0, c).cs && CELL(t, 0, c).rs > 1) return 0;
  if (page < 0) return h[0];
  float y0 = page_top(f->L, page);
  for (c = 0; c < t->cols; c++) if (CELL(t, 0, c).cs) {
      int pg = page;
      float y = y0;
      add_box(f, (VBox) {
        pg, t->id, -1, c, x[c], y, x[c + CELL(t, 0, c).cs] - x[c], h[0], CELL(t, 0, c).shade, t->borders
      });
      cell_put(f, at[c], t, x[c], &pg, &y, 0, 1, rule, CELL(t, 0, c).valign ? (h[0] - ch[c]) * (CELL(t, 0, c).valign == 1 ? .5f : 1) : 0);
    }
  row_edges(f, t, x, 0, page, y0, y0 + h[0], 0);
  return h[0];
}
static int flow_table(Flow *f, int i0) {
  Doc *d = f->d;
  Layout *L = f->L;
  int id = d->s.p[i0]->tbl, r, c, i = i0, k, R, C;
  Table *t = tbl_find(d, id);
  float x[MAX_TCOLS + 1], sum = 0, scale = 1;
  if (!t) {
    flow_para(f, i0);
    return i0 + 1;
  }
  R = t->rows;
  C = t->cols;
  for (c = 0; c < C; c++) sum += TW(t->colw[c]);
  if (sum > L->pw - L->ml && sum > L->tw + PADX * 2) scale = L->tw / sum;
  x[0] = L->ml;
  if (t->align == AL_CENTER) x[0] += (L->tw - sum * scale) / 2;
  else if (t->align == AL_RIGHT) x[0] += L->tw - sum * scale;
  else x[0] += TW(t->ind) + (d->s.pg.outdent ? -TW(t->pad[1]) : edge_width(edge_get(grid_edge(t, 0, 0, EG_LEFT))) / 2);
  for (c = 0; c < C; c++) x[c + 1] = x[c] + TW(t->colw[c]) * scale;
  float *h = xalloc(sizeof(float) * (size_t)R), *rule = xalloc(sizeof(float) * (size_t)(R + 1));
  int *at = xalloc(sizeof(int) * (size_t)(R * C));
  float *ch = xalloc(sizeof(float) * (size_t)(R * C));
  for (r = 0; r <= R; r++) rule[r] = row_rule(t, r);
  for (r = 0; r < R; r++) {
    int rh = 0;
    for (c = 0; c < C; c++) {
      const Cell *e = &CELL(t, r, c);
      at[r * C + c] = i;
      if (!e->cs) continue;
      if (e->rh) rh = e->rh;
      ch[r * C + c] = cell_plan(f, &i, r, c, t, x[c + e->cs] - x[c], rule[r]);
      if (e->rs == 1 && ch[r * C + c] > h[r]) h[r] = ch[r * C + c];
    }
    if (rh > 0 && TW(rh) + rule[r] > h[r]) h[r] = TW(rh) + rule[r];
    if (rh < 0) h[r] = -TW(rh);
  }
  for (r = 0; r < R; r++) for (c = 0; c < C; c++) {                 /* merged cells stretch their last row */
      const Cell *e = &CELL(t, r, c);
      float s = 0;
      if (e->cs && e->rs > 1) {
        for (k = r; k < r + e->rs; k++) s += h[k];
        if (ch[r * C + c] > s) h[r + e->rs - 1] += ch[r * C + c] - s;
      }
    }
  for (r = 0; r < R;) {
    int g = r + 1;
    float gh = h[r], notes = 0;                       /* rows tied together by merged cells */
    for (k = r; k < g; k++) for (c = 0; c < C; c++) while (CELL(t, k, c).cs && k + CELL(t, k, c).rs > g) gh += h[g++];
    for (k = at[r * C]; k < d->s.n && d->s.p[k]->tbl == id && d->s.p[k]->row < g; k++) {
      int q;
      for (q = 0; q < d->s.p[k]->lay->nl; q++) notes += line_notes(f, d->s.p[k], &d->s.p[k]->lay->l[q]);
    }
    int tall = gh > L->th - (t->header && r ? h[0] : 0);
    float room = bottom(f, notes) - f->y;
    int cut = gh > room && g == r + 1 && row_splits(f, t, at + r * C, ch + r * C, r, rule[r], room);
    if (!cut && f->y > page_top(L, f->page) && gh > room) {
      if (r) rule_put(f, t, x, r, f->page, f->y);                    /* what is above the break ends with a border, too */
      next_page(f);
      f->y += table_header(f, t, x, at, ch, h, rule[0], r, f->page);
    }
    if (!cut && (!tall || g > r + 1)) {
      for (k = r; k < g; k++) {
        for (c = 0; c < C; c++) {
          const Cell *e = &CELL(t, k, c);
          float s = 0, room;
          int q, pg = f->page;
          float y = f->y;
          if (!e->cs) continue;
          for (q = k; q < k + e->rs; q++) s += h[q];
          add_box(f, (VBox) {
            f->page, id, k, c, x[c], f->y, x[c + e->cs] - x[c], s, e->shade, t->borders
          });
          room = s - ch[k * C + c];
          cell_put(f, at[k * C + c], t, x[c], &pg, &y, g > r + 1 && tall, 0, rule[k], e->valign && room > 0 ? room * (e->valign == 1 ? .5f : 1) : 0);
        }
        row_edges(f, t, x, k, f->page, f->y, f->y + h[k], k == R - 1);
        f->y += h[k];
        if (f->y > L->mt + L->th && k + 1 < g) next_page(f);
      }
    } else {                                                         /* one row on several pages */
      f->hdr = table_header(f, t, x, at, ch, h, rule[0], r, -1);
      f->part0 = f->page;
      f->npart = 0;
      int last = f->page, from = f->page;
      float yend = f->y, y0 = f->y;
      for (c = 0; c < C; c++) if (CELL(t, r, c).cs) {
          int pg = from;
          float y = y0;
          cell_put(f, at[r * C + c], t, x[c], &pg, &y, 1, 0, rule[r], 0);
          if (pg > last || (pg == last && y > yend)) {
            last = pg;
            yend = y;
          }
        }
      for (k = from; k <= last; k++) {
        float a = k == from ? y0 : page_top(L, k) + table_header(f, t, x, at, ch, h, rule[0], r, k), b = k == last ? yend : k - from < f->npart && f->part[k - from] > a ? f->part[k - from] : L->mt + L->th;
        for (c = 0; c < C; c++) if (CELL(t, r, c).cs) {
            add_box(f, (VBox) {
              k, id, r, c, x[c], a, x[c + CELL(t, r, c).cs] - x[c], b - a, CELL(t, r, c).shade, t->borders
            });
          }
        row_edges(f, t, x, r, k, a, b, k < last || r == R - 1);
      }
      f->page = last;
      f->y = yend;
      f->hdr = 0;
      if (last >= L->npages) L->npages = last + 1;
    }
    r = g;
  }
  f->y += rule[R];
  free(h);
  free(rule);
  free(at);
  free(ch);
  return i > i0 ? i : i0 + 1;
}

static void roman(int n, char *o) {
  static const struct {
    int v;
    const char *s;
  } T[] = { {100, "c"}, {90, "xc"}, {50, "l"}, {40, "xl"}, {10, "x"}, {9, "ix"}, {5, "v"}, {4, "iv"}, {1, "i"} };
  int i;
  *o = 0;
  if (n > 399) {
    snprintf(o, 12, "%d", n);
    return;
  }
  for (i = 0; i < 9; i++) while (n >= T[i].v) {
      strcat(o, T[i].s);
      n -= T[i].v;
    }
}
/* The number n in a style of Word's list: 0 decimal, 1/2 roman, 3/4 letters ... */
static void number_text(Buf *b, int n, int nfc) {
  static const char *const digit[] = { "〇", "一", "二", "三", "四", "五", "六", "七", "八", "九" };
  static const char *const iroha = "イロハニホヘトチリヌルヲワカヨタレソツネナラムウヰノオクヤマケフコエテアサキユメミシヱヒモセスン";
  static const char *const aiueo = "アイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワヲン";
  char r[40];
  int i;
  switch (nfc) {
    case 1: case 2:
      roman(n, r);
      for (i = 0; nfc == 1 && r[i]; i++) if (r[i] >= 'a') r[i] -= 32;
      buf_str(b, r);
      return;
    case 3: case 4:
      for (i = 0; i <= (n - 1) / 26 && i < 8 && n > 0; i++) buf_fmt(b, "%c", (nfc == 3 ? 'A' : 'a') + (n - 1) % 26);
      return;
    case 10: case 11: case 16: case 17:                             /* Japanese numbers up to 99, or digit by digit */
      if (n > 0 && n < 100 && nfc != 10) {
        if (n >= 20) buf_str(b, digit[n / 10]);
        if (n >= 10) buf_str(b, "十");
        if (n % 10) buf_str(b, digit[n % 10]);
        return;
      }
      snprintf(r, sizeof r, "%d", n);
      for (i = 0; r[i]; i++) buf_str(b, r[i] >= '0' ? digit[r[i] - '0'] : "−");
      return;
    case 12: case 13: case 20: case 21: {
      const char *s = nfc == 12 || nfc == 20 ? aiueo : iroha;
      if (n > 0 && n <= (int)strlen(s) / 3) {
        int c = 0;
        for (i = 0; i < n; i++) c = u8_get(&s);
        if (nfc == 12 || nfc == 13) {                                /* the half-width letters */
          static const char *const h = "アイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン";
          const char *q = h;
          int k = 0, x;
          while ((x = u8_get(&q)) && x != c) k++;
          if (x) c = k == 43 ? 0xFF9C : k == 44 ? 0xFF9D : k < 35 ? 0xFF71 + k : k < 38 ? 0xFF94 + k - 35 : 0xFF97 + k - 38;
        }
        buf_u8(b, (uint32_t)c);
        return;
      }
      break;
    }
    case 14: case 19:
      snprintf(r, sizeof r, "%d", n);
      for (i = 0; r[i]; i++) buf_u8(b, r[i] >= '0' ? 0xFF10u + (uint32_t)(r[i] - '0') : 0xFF0D);
      return;
    case 18: if (n > 0 && n <= 20) {
        buf_u8(b, 0x2460u + (uint32_t)n - 1);
        return;
      }
      break;
    case 22: buf_fmt(b, "%02d", n); return;
    case 255: case 23: return;
  }
  buf_fmt(b, "%d", n);
}
static void labels(Doc *d, Layout *L) {
  static int (*cnt)[9];
  static int cap;
  int i, k, max = 0;
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.num > max) max = d->s.p[i]->pf.num;
  if (max >= cap) {
    cap = max + 64;
    cnt = xrealloc(cnt, sizeof *cnt * (size_t)cap);
  }
  memset(cnt, 0, sizeof *cnt * (size_t)(max + 1));
  L->label = xalloc(sizeof *L->label * (size_t)d->s.n);
  L->nlabel = d->s.n;
  for (i = 0; i < d->s.n; i++) {
    const ParaFmt *f = &d->s.p[i]->pf;
    int n, lv = f->lvl > 8 ? 8 : f->lvl;
    char r[32];
    if (f->list && f->lab) {
      Buf b = {0};
      int st, c;
      Label lb;
      label_get(f->lab, &lb);
      const char *s = lb.text;
      st = lb.start;
      if (f->list == LS_NUMBER) {
        int *q = cnt[f->num];
        q[lv] = q[lv] ? q[lv] + 1 : st + 1;                            /* kept one higher, 0 = not counted yet */
        for (k = lv + 1; k < 9; k++) q[k] = 0;
      }
      buf_str(&b, "");
      while ((c = u8_get(&s))) if (c < 10) {
          int nfc = u8_get(&s) - 32;
          number_text(&b, cnt[f->num][c - 1] > 1 ? cnt[f->num][c - 1] - 1 : 1, nfc);
        } else buf_u8(&b, (uint32_t)c);
      snprintf(L->label[i], sizeof *L->label, "%s", b.n < sizeof *L->label ? b.p : "…");
      free(b.p);
      continue;
    }
    if (f->list == LS_BULLET) strcpy(L->label[i], lv % 3 == 0 ? "•" : lv % 3 == 1 ? "◦" : "▪");
    if (f->list != LS_NUMBER) continue;
    n = ++cnt[f->num][lv];
    for (k = lv + 1; k < 9; k++) cnt[f->num][k] = 0;
    if (lv % 3 == 0) snprintf(L->label[i], 16, "%d.", n);
    else if (lv % 3 == 1) {
      if (n <= 26) snprintf(L->label[i], 16, "%c.", 'a' + n - 1);
      else snprintf(L->label[i], 16, "%d.", n);
    }
    else {
      roman(n, r);
      snprintf(L->label[i], 16, "%.13s.", r);
    }
  }
}
/* Lays out the text of a header (below y) or footer (above y). Returns its height. */
static float hf_layout(Doc *t, const PageSetup *g, float y, int foot) {
  PageSetup q = *g;
  float h = 0;
  int k;
  q.cols = 1;
  q.b = q.hh = q.first = 0;
  q.h = 31680;
  for (k = 0; k <= foot; k++) {
    q.t = foot ? k ? (int)((y - h) * 20 + .5f) : 0 : (int)(y * 20 + .5f);
    if (q.t < 0) q.t = 0;
    if (memcmp(&q, &t->s.pg, sizeof q)) {
      t->s.pg = q;
      t->lrev = t->s.rev - 1;
    }
    doc_layout(t);
    h = t->L->end - TW(q.t);
  }
  return h;
}
static Doc *hf_text(const Doc *d, int foot, int page) {
  const Shape *s = shape_get(d->s.hbox[foot][!page && d->s.pg.first]);
  return s ? s->text : NULL;
}
static float hf_edge(const PageSetup *g, const Layout *L, int foot) {       /* the outer side of the header or footer */
  return foot ? L->ph - TW(g->fd ? g->fd : 720) : TW(g->hd ? g->hd : 720);
}
Layout *doc_layout(Doc *d) {
  int i, k, no = 0;
  Flow f;
  Layout *L;
  const PageSetup *g = &d->s.pg;
  if (d->L && d->lrev == d->s.rev && d->L->nlabel == d->s.n) return d->L;
  layout_free(d->L);
  L = d->L = xalloc(sizeof *L);
  L->pw = TW(g->w);
  L->ph = TW(g->h);
  L->ml = TW(g->l);
  L->mt = TW(CLAMP(g->hh ? (g->hd ? g->hd : 720) + g->hh : 0, g->t, g->h / 2 > g->t ? g->h / 2 : g->t));
  L->tw = TW(g->w - g->l - g->r);
  L->th = TW(g->h - g->b) - L->mt;
  L->mt0 = g->first ? TW(g->t) : L->mt;
  for (k = 0; k < 2; k++) if (d->s.hbox[0][k] || d->s.hbox[1][k]) {                /* the text gives way to high headers and footers */
      Doc *t = hf_text(d, 0, !k);
      float v = t ? hf_edge(g, L, 0) + hf_layout(t, g, hf_edge(g, L, 0), 0) : 0, u;
      if (v > L->ph / 2) v = L->ph / 2;
      if (v < TW(g->t)) v = TW(g->t);
      if (k) L->mt0 = v;
      else {
        L->mt = L->mt0 = v;
        t = hf_text(d, 1, 1);
        u = t ? hf_edge(g, L, 1) - hf_layout(t, g, hf_edge(g, L, 1), 1) : L->ph;
        if (u > L->ph - TW(g->b)) u = L->ph - TW(g->b);
        if (u < L->mt + 72) u = L->mt + 72;
        L->th = u - L->mt;
      }
    }
    else if (k && g->first) L->mt0 = TW(g->t);
  L->npages = 1;
  L->cols = g->cols > 1 ? g->cols : 1;
  L->gap = TW(g->gap);
  L->cw = TW(page_colw(g));
  if (L->cols > 1) L->tw = L->cw;
  for (i = 0; i < d->s.n; i++) {                                       /* footnotes are numbered in reading order */
    const Para *p = d->s.p[i];
    for (k = 0; k < p->n; k++) if (p->t[k].c == 0xFFFC && fmt_get(p->t[k].f)->kind == K_NOTE) {
        Note *n = note_get(fmt_get(p->t[k].f)->obj);
        no++;
        if (n && n->no != no) {
          n->no = no;
          plan_free(d->s.p[i]->lay);
          d->s.p[i]->lay = NULL;
        }
      }
  }
  labels(d, L);
  g_grid = TW(g->grid);
  g_cspace = (float)g->cspace / 4096;
  g_tab = g->tab > 0 ? TW(g->tab) : 36;
  g_press = (g->press != 0) | (g->bal != 0) << 1 | (g->addsp != 0) << 2 | (g->brkmark != 0) << 3 | (g->noea != 0) << 4 | (g->outdent ? 0 : PRESS_NEW);
  memset(&f, 0, sizeof f);
  f.d = d;
  f.L = L;
  f.y = L->mt0;
  for (i = 0; i < d->s.n;) if (d->s.p[i]->tbl) i = flow_table(&f, i);
    else flow_para(&f, i++);
  L->end = f.y;
  for (i = 0; i < L->nnt; i++) L->nt[i].y += L->mt + L->th - *noteh(&f, L->nt[i].page);
  free(f.noteh);
  free(f.part);
  if ((k = L->cols) > 1) {
    float dx = L->cw + L->gap;
    for (i = 0; i < L->nv; i++) {
      VLine *v = &L->v[i];
      v->col = v->page % k;
      v->x += dx * (float)v->col;
      v->page /= k;
    }
    for (i = 0; i < L->nb; i++) {
      VBox *b = &L->b[i];
      b->x += dx * (float)(b->page % k);
      b->page /= k;
    }
    for (i = 0; i < L->ndc; i++) {
      VDeco *b = &L->dc[i];
      b->x += dx * (float)(b->page % k);
      b->page /= k;
    }
    for (i = 0; i < L->nsh; i++) {
      VShape *b = &L->sh[i];
      if (shape_get(b->id)->hrel == REL_TEXT) b->x += dx * (float)(b->page % k);
      b->page /= k;
    }
    for (i = 0; i < L->nnt; i++) {
      VNote *t = &L->nt[i];
      t->x += dx * (float)(t->page % k);
      t->page /= k;
    }
    L->npages = (L->npages + k - 1) / k;
    L->tw = TW(g->w - g->l - g->r);
  }
  /* lines of table cells can run ahead over a page end; order everything by page for drawing */
  L->pv = xalloc(sizeof(int) * (size_t)(L->npages + 1));
  for (i = 0; i <= L->npages; i++) L->pv[i] = L->nv;
  for (i = L->nv - 1; i >= 0; i--) L->pv[L->v[i].page] = i;
  for (i = L->npages - 1; i >= 0; i--) if (L->pv[i] > L->pv[i + 1]) L->pv[i] = L->pv[i + 1];
  d->lrev = d->s.rev;
  for (i = 1; i < L->nsh; i++) {
    VShape v = L->sh[i];
    for (k = i; k && shape_get(L->sh[k - 1].id)->z > shape_get(v.id)->z; k--) L->sh[k] = L->sh[k - 1];
    L->sh[k] = v;
  }
  for (i = 0; i < L->nsh; i++) {                                       /* the texts of the boxes, set like the document */
    const Shape *s = shape_get(L->sh[i].id);
    if (!s->text) continue;
    PageSetup q = *g;
    q.cols = 1;
    q.w = (int)(s->w * 20);
    q.l = (int)(s->in[0] * 20);
    q.r = (int)(s->in[2] * 20);
    q.t = q.b = 0;
    q.h = 31680;
    if (memcmp(&q, &s->text->s.pg, sizeof q)) {
      s->text->s.pg = q;
      s->text->lrev = s->text->s.rev - 1;
    }
    doc_layout(s->text);
  }
  return L;
}
Doc *hf_doc(Doc *d, int foot, int page) {
  Layout *L = doc_layout(d);
  Doc *t = hf_text(d, foot, page), *q;
  int i, k = page * 2 + foot;
  if (!t || page >= L->npages) return NULL;
  for (i = 0; i < t->s.n; i++) {
    const Para *p = t->s.p[i];
    int j;
    for (j = 0; j < p->n && p->t[j].c != '{'; j++) {}
    if (j < p->n) break;
  }
  if (i == t->s.n) {
    if (!t->L || t->lrev != t->s.rev) hf_layout(t, &d->s.pg, hf_edge(&d->s.pg, L, foot), foot);
    return t;
  }
  if (!L->hf) {
    L->nhf = L->npages * 2;
    L->hf = xalloc(sizeof *L->hf * (size_t)L->nhf);
  }
  if ((q = L->hf[k])) return q;
  q = L->hf[k] = doc_new();
  state_free(&q->s);
  q->s = state_copy(&t->s);
  for (i = 0; i < q->s.n; i++) {
    static const char *const tk[] = { "{page}", "{pages}", "{title}", "{date}" };
    int j, v;
    for (j = 0; j < q->s.p[i]->n; j++) for (v = 0; v < 4; v++) {
        const Para *p = q->s.p[i];
        int n = (int)strlen(tk[v]), a = 0, c;
        while (a < n && j + a < p->n && p->t[j + a].c == (uint32_t)tk[v][a]) a++;
        if (a < n) continue;
        char s[512];
        const char *z = s;
        uint32_t fm = p->t[j].f;
        Para *w = para_w(q, i);
        expand_tokens(d, tk[v], page + 1, L->npages, s, sizeof s);
        para_del(w, j, n);
        while ((c = u8_get(&z))) {
          Ch o = { (uint32_t)c, fm };
          para_put(w, j++, &o, 1);
        }
        j--;
        break;
      }
  }
  hf_layout(q, &d->s.pg, hf_edge(&d->s.pg, L, foot), foot);
  return q;
}
int hf_place(Doc *d, const Layout *L, int foot, int page, char *s, size_t cap, CharFmt *f, float *pt, float *x, float *y) {
  const PageSetup *g = &d->s.pg;
  int id = foot ? d->s.ftr : d->s.hdr, al = foot ? d->s.fal : d->s.hal;
  uint32_t fm = foot ? d->s.ffmt : d->s.hfmt;
  float w, tw = TW(g->w - g->l - g->r), asc, h;
  if (!id || (!page && g->first) || d->s.hbox[foot][0]) return 0;
  expand_tokens(d, str_get(id), page + 1, L->npages, s, cap);
  *f = fm ? *fmt_get(fm - 1) : d->s.st[ST_NORMAL].cf;
  *pt = fm ? (float)f->hps / 2 : 9;
  w = text_width(s, f->font, *pt);
  *x = al == AL_CENTER ? L->ml + (tw - w) / 2 : al == AL_RIGHT ? L->ml + tw - w : L->ml;
  if (fm) {
    if (!word_metrics(f->font, f->b, f->i, &asc, &h)) font_metrics(f->font, f->b, f->i, &asc, &h);
    *y = foot ? L->ph - TW(g->fd ? g->fd : 720) - (h - asc) * *pt : TW(g->hd ? g->hd : 720) + asc * *pt;
  } else {
    f->color = 0x4B5563;
    *y = foot ? L->ph - (L->ph - L->mt - L->th) * .45f : L->mt * .55f;
  }
  return 1;
}
/* Where the text of a box begins. */
float shape_top(const Shape *s) {
  const Layout *T = s->text->L;
  float h = 0, room = s->h - s->in[1] - s->in[3];
  if (T->nv) h = T->v[T->nv - 1].y + vline(s->text, &T->v[T->nv - 1])->h;
  return s->in[1] + (s->valign && h < room ? (room - h) * (s->valign == 1 ? .5f : 1) : 0);
}

/* ── caret and mouse ───────────────────────────────────────────────── */
int find_vline(const Doc *d, Pos p, int aff) {
  const Layout *L = d->L;
  int lo = 0, hi = L->nv - 1, i, best = 0;
  /* paragraphs come in order except for repeated header rows, which sit between two of them */
  while (lo < hi) {
    int m = (lo + hi) / 2, q = m;
    while (q < hi && L->v[q].rep) q++;
    if (L->v[q].rep || L->v[q].p >= p.p) hi = m;
    else lo = q + 1;
  }
  for (i = lo; i < L->nv; i++) {
    if (L->v[i].rep) continue;
    if (L->v[i].p != p.p) {
      if (L->v[i].p > p.p) break;
      continue;
    }
    const PLine *l = vline(d, &L->v[i]);
    best = i;
    if (p.o < l->b || (p.o == l->b && (aff || l->brk == 1) && !(l->b > l->a && d->s.p[p.p]->t[l->b - 1].c == '\n' && !aff))) break;
  }
  return best;
}
int caret_rect(Doc *d, Pos p, int aff, int *page, float *x, float *y, float *h) {
  Layout *L = doc_layout(d);
  int i = find_vline(d, p, aff);
  const VLine *v = &L->v[i];
  const PLine *l = vline(d, v);
  const Para *q = d->s.p[v->p];
  float a, hh, pt, *xs = line_xs(q, l);
  int k = p.o - l->a, n = l->b - l->a;
  if (k < 0) k = 0;
  if (k > n) k = n;
  const CharFmt *f = fmt_get(p.o > l->a && p.o <= q->n ? q->t[p.o - 1].f : p.o < q->n ? q->t[p.o].f : q->ef);
  pt = (float)f->hps / 2;
  font_metrics(f->font, f->b, f->i, &a, &hh);
  *page = v->page;
  *x = v->x + xs[k];
  *y = v->y + l->asc - a * pt;
  *h = hh * pt;
  return i;
}
static Pos pos_on(const Doc *d, const VLine *v, float x, int *aff) {
  const PLine *l = vline(d, v);
  const Para *p = d->s.p[v->p];
  float *xs = line_xs(p, l);
  int k = 0, n = l->b - l->a;
  if (n && p->t[l->b - 1].c < 32 && p->t[l->b - 1].c != '\t') n--;       /* stay before a line break */
  while (k < n && x - v->x > (xs[k] + xs[k + 1]) / 2) k++;
  if (aff) *aff = k == l->b - l->a && !l->brk;
  return (Pos) {
    v->p, l->a + k
  };
}
Pos hit_test(Doc *d, int page, float x, float y, int *aff) {
  Layout *L = doc_layout(d);
  int i, best = -1, cell = -1, col;
  float bd = 1e18f;
  if (page < 0) page = 0;
  if (page >= L->npages) page = L->npages - 1;
  for (i = 0; i < L->nb; i++) {
    const VBox *b = &L->b[i];
    if (b->page == page && b->row >= 0 && x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) cell = i;
  }
  col = L->cols > 1 ? (int)floorf((x - L->ml + L->gap / 2) / (L->cw + L->gap)) : 0;
  if (col >= L->cols) col = L->cols - 1;
  if (col < 0) col = 0;
  for (; col >= 0 && best < 0; col--) for (i = L->pv[page]; i < L->nv; i++) {      /* an empty column: the one before */
      const VLine *v = &L->v[i];
      const PLine *l;
      const Para *p;
      float dy, dx = 0, e;
      if (v->page != page || v->rep || v->col != col) {
        if (v->page > page + 1) break;
        continue;
      }
      p = d->s.p[v->p];
      l = vline(d, v);
      if (cell >= 0 && (p->tbl != L->b[cell].tbl || p->row != L->b[cell].row || p->col != L->b[cell].col)) continue;
      dy = y < v->y ? v->y - y : y > v->y + l->h ? y - v->y - l->h : 0;
      if (p->tbl && cell < 0) dx = x < v->x ? v->x - x : x > v->x + l->avail ? x - v->x - l->avail : 0;
      e = dy * 1000 + dx;
      if (e < bd) {
        bd = e;
        best = i;
      }
    }
  if (best < 0) {                                                       /* a page without lines, e.g. the tail of a merged cell */
    for (i = L->nv - 1; i > 0 && (L->v[i].page > page || L->v[i].rep); i--) {}
    best = i;
  }
  return pos_on(d, &L->v[best], x, aff);
}
Pos move_vert(Doc *d, Pos p, int dir, float *goal, int *aff) {
  int page, i, k, best = -1;
  float x, y, h, by = 0, cx = 0;
  Layout *L;
  i = caret_rect(d, p, *aff, &page, &x, &y, &h);
  L = d->L;
  if (*goal < 0) *goal = x;
  float ly = L->v[i].y;
  page = L->v[i].page;
  /* the nearest row of lines above or below, then the line of that row closest to the goal */
  for (k = i + dir; k >= 0 && k < L->nv; k += dir) {
    const VLine *v = &L->v[k];
    if (v->rep) continue;
    cx = (float)(v->col - L->v[i].col) * (L->cw + L->gap);              /* keep the place within the column */
    if (v->page == page && v->col == L->v[i].col && (dir > 0 ? v->y <= ly + .5f : v->y >= ly - .5f)) continue;
    const Para *a = d->s.p[L->v[i].p], *b = d->s.p[v->p];
    float r = v->x + vline(d, v)->avail;
    if (b->tbl && !(b->tbl == a->tbl && b->row == a->row && b->col == a->col) && (*goal + cx < v->x - PADX - 1 || *goal + cx > r + PADX + 1)) {
      if (best < 0) best = k;
      if (dir > 0 ? b->row > (a->tbl == b->tbl ? a->row + 1 : 0) : 0) break;
      continue;
    }
    if (a->tbl && b->tbl == a->tbl && b->row == a->row && b->col != a->col) continue;
    best = k;
    by = v->y;
    break;
  }
  (void)by;
  if (best < 0) {
    *aff = 0;
    return dir < 0 ? (Pos) {
      0, 0
} : (Pos) {
      d->s.n - 1, d->s.p[d->s.n - 1]->n
    };
  }
  *goal += (float)(L->v[best].col - L->v[i].col) * (L->cw + L->gap);
  return pos_on(d, &L->v[best], *goal, aff);
}
Pos line_edge(Doc *d, Pos p, int end, int *aff) {
  doc_layout(d);
  const VLine *v = &d->L->v[find_vline(d, p, *aff)];
  const PLine *l = vline(d, v);
  const Para *q = d->s.p[v->p];
  int o = l->a;
  *aff = 0;
  if (end) {
    o = l->b;
    if (o > l->a && q->t[o - 1].c < 32 && q->t[o - 1].c != '\t') o--;
    else if (!l->brk) {
      if (is_space(q->t[o - 1].c)) o--;
      else *aff = 1;
    }
  }
  return (Pos) {
    v->p, o
  };
}
void expand_tokens(const Doc *d, const char *s, int page, int pages, char *out, size_t cap) {
  size_t n = 0;
  char t[256];
  out[0] = 0;
  while (*s && n + 1 < cap) {
    const char *r = NULL;
    if (*s == '{') {
      if (!strncmp(s, "{page}", 6)) {
        snprintf(t, sizeof t, "%d", page);
        r = s + 6;
      }
      else if (!strncmp(s, "{pages}", 7)) {
        snprintf(t, sizeof t, "%d", pages);
        r = s + 7;
      }
      else if (!strncmp(s, "{title}", 7)) {
        snprintf(t, sizeof t, "%s", str_get(d->s.title));
        r = s + 7;
      }
      else if (!strncmp(s, "{date}", 6)) {
        time_t now = time(NULL);
        struct tm *m = localtime(&now);
        snprintf(t, sizeof t, "%d/%d/%d", m->tm_year + 1900, m->tm_mon + 1, m->tm_mday);
        r = s + 6;
      }
    }
    if (r) {
      size_t k = strlen(t);
      if (n + k >= cap) break;
      memcpy(out + n, t, k);
      n += k;
      s = r;
    }
    else out[n++] = *s++;
    out[n] = 0;
  }
}

/* ════════════════════════════════════════════════════════════════════
 * Files.  Input is untrusted: every reader is bounded.
 * ════════════════════════════════════════════════════════════════════ */
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_TGA
#define STBI_MAX_DIMENSIONS 16384
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../common/deflate.h"
#include "stb_image_write.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

unsigned char *img_rgba(const unsigned char *data, int len, int *w, int *h) {
  int c;
  if (!stbi_info_from_memory(data, len, w, h, &c) || (double)*w * *h > 60e6) return NULL;
  return stbi_load_from_memory(data, len, w, h, &c, 4);
}
int zlib_pack(const void *p, size_t n, Buf *out) {
  size_t len;
  uint8_t *z = df_zlib(p, n, &len);
  if (!z) return 0;
  buf_add(out, z, len);
  free(z);
  return 1;
}

/* ── old encodings ─────────────────────────────────────────────────── */
static void legacy(const char *s, size_t n, int cp, Buf *out) {
#ifdef _WIN32
  int w = MultiByteToWideChar((UINT)cp, 0, s, (int)n, NULL, 0), k;
  wchar_t *t = xalloc(sizeof *t * (size_t)(w + 1));
  MultiByteToWideChar((UINT)cp, 0, s, (int)n, t, w);
  k = WideCharToMultiByte(CP_UTF8, 0, t, w, NULL, 0, NULL, NULL);
  char *u = xalloc((size_t)k + 1);
  WideCharToMultiByte(CP_UTF8, 0, t, w, u, k, NULL, NULL);
  buf_add(out, u, (size_t)k);
  free(u);
  free(t);
#else
  size_t i = 0;
#ifdef HAVE_ICONV
  char name[16];
  iconv_t h;
  snprintf(name, sizeof name, "CP%d", cp);
  if ((h = iconv_open("UTF-8", name)) != (iconv_t)-1) {
    char *in = (char *)(uintptr_t)s, tmp[512];
    while (n) {
      char *o = tmp;
      size_t left = sizeof tmp;
      size_t r = iconv(h, &in, &n, &o, &left);
      buf_add(out, tmp, sizeof tmp - left);
      if (r == (size_t)-1 && errno != E2BIG) {
        if (!n) break;
        in++;
        n--;
        buf_u8(out, 0xFFFD);
      }
    }
    iconv_close(h);
    return;
  }
#endif
  (void)cp;
  for (; i < n; i++) buf_u8(out, (unsigned char)s[i]);
#endif
}
static int valid_utf8(const unsigned char *p, size_t n) {
  size_t i = 0;
  int k;
  while (i < n) {
    int c = p[i++];
    if (!c) return 0;
    k = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
    if (k < 0) return 0;
    while (k--) if (i >= n || (p[i++] & 0xC0) != 0x80) return 0;
  }
  return 1;
}
static char *to_utf8(const unsigned char *p, size_t n) {
  Buf b = {0};
  size_t i;
  buf_str(&b, "");
  if (n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) {
    p += 3;
    n -= 3;
  }
  if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) {
    int le = p[0] == 0xFF;
    for (i = 2; i + 1 < n; i += 2) {
      uint32_t c = le ? p[i] | (uint32_t)p[i + 1] << 8 : p[i + 1] | (uint32_t)p[i] << 8;
      if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
        uint32_t e = le ? p[i + 2] | (uint32_t)p[i + 3] << 8 : p[i + 3] | (uint32_t)p[i + 2] << 8;
        if (e >= 0xDC00 && e < 0xE000) {
          c = 0x10000 + ((c - 0xD800) << 10) + (e - 0xDC00);
          i += 2;
        }
      }
      if (c) buf_u8(&b, c);
    }
  } else if (valid_utf8(p, n)) buf_add(&b, p, n);
  else legacy((const char *)p, n, 932, &b);
  return b.p;
}

/* ── building a document while reading ─────────────────────────────── */
static Doc *start(void) {
  Doc *d = doc_new();
  return d;
}
static void put_cp(Para *p, uint32_t c, uint32_t f) {
  Ch t = { c, f };
  if ((c >= 32 && c != 0x7F && c != 0xFEFF) || c == '\t' || c == '\n' || c == '\f') para_put(p, p->n, &t, 1);
}
static void push_para(Doc *d, Para *p, int *cap) {
  if (d->s.n == *cap) {
    *cap = *cap * 2 + 256;
    *cap = (*cap + 255) / 256 * 256;
    d->s.p = xrealloc(d->s.p, sizeof *d->s.p * (size_t)*cap);
  }
  d->s.p[d->s.n++] = p;
}
static void begin_doc(Doc *d) {
  para_free(d->s.p[0]);
  d->s.n = 0;
}
static Doc *finish(Doc *d) {
  PageSetup *g = &d->s.pg;
  if (g->hd == 720) g->hd = 0;
  if (g->fd == 720) g->fd = 0;
  if ((g->hd ? g->hd : 720) + g->hh <= g->t) g->hh = 0;                  /* room enough */
  uint16_t *map = xalloc(65536 * sizeof *map);
  int i, n = 0;                   /* numbered lists count 1, 2, 3... whatever the file called them */
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.list == LS_BULLET) d->s.p[i]->pf.num = 0;
    else if (d->s.p[i]->pf.list == LS_NUMBER) {
      uint16_t *m = &map[d->s.p[i]->pf.num];
      if (!*m) *m = (uint16_t)++n;
      d->s.p[i]->pf.num = *m;
    }
  free(map);
  d->s.p = xrealloc(d->s.p, sizeof *d->s.p * (size_t)((d->s.n + 255) / 256 * 256 + 256));
  doc_normalize(d);
  d->s.car = d->s.anc = (Pos) {
    0, 0
  };
  d->saved_rev = d->s.rev;
  d->lrev = 0xFFFFFFFFu;
  return d;
}
static void lose(Doc *d, const char *what) {
  if (strstr(d->lost, what)) return;
  if (strlen(d->lost) + strlen(what) + 4 < sizeof d->lost) {
    if (*d->lost) strcat(d->lost, _(", "));
    strcat(d->lost, what);
  }
}

/* Tables are read as rows of cells with their own paragraphs, then turned into the grid. */
typedef struct {
  Para **p;
  int n, span, vm, w;                 /* w: the width the cell asks for, twips, 0 = none */
  uint32_t shade;
  uint16_t edge[4];
  int16_t pad[4];
  uint8_t pads, valign;
} RCell;       /* vm: 1 starts a vertical merge, 2 continues it */
typedef struct {
  RCell *c;
  int n, h, skip, after, whole;       /* h, whole: as Cell.rh; grid columns left out before the first cell */
} RRow;
typedef struct {
  RRow *r;
  int n, borders, header, ngrid;
  int grid[MAX_TCOLS];
  int margin, pad[4], ind;            /* pad counts when margin is set */
  uint16_t edge[6];
  int align;
} RTable;
static void rt_row(RTable *t) {
  t->r = xrealloc(t->r, sizeof *t->r * (size_t)(t->n + 1));
  memset(&t->r[t->n++], 0, sizeof *t->r);
}
static RCell *rt_cell(RTable *t) {
  if (!t->n) rt_row(t);
  RRow *r = &t->r[t->n - 1];
  r->c = xrealloc(r->c, sizeof *r->c * (size_t)(r->n + 1));
  memset(&r->c[r->n], 0, sizeof *r->c);
  r->c[r->n].span = 1;
  r->c[r->n].shade = NO_COLOR;
  return &r->c[r->n++];
}
static void rc_add(RCell *c, Para *p) {
  c->p = xrealloc(c->p, sizeof *c->p * (size_t)(c->n + 1));
  c->p[c->n++] = p;
}
/* Cells that all say how wide they are, and agree, are right where the grid says something else. */
static void rt_widths(RTable *t) {
  int w[MAX_TCOLS] = {0}, r, k, c;
  for (r = 0; r < t->n; r++) {
    if (t->r[r].skip || t->r[r].after) return;
    for (k = c = 0; k < t->r[r].n; c += t->r[r].c[k++].span) {
      const RCell *e = &t->r[r].c[k];
      if (!e->w || c + e->span > t->ngrid) return;
      if (e->span > 1) continue;
      if (w[c] && abs(w[c] - e->w) > 20) return;
      w[c] = e->w;
    }
  }
  int all = 0;
  for (c = 0; c < t->ngrid; c++) {
    if (!w[c]) return;
    all += w[c] - t->grid[c];
  }
  if (all > 20) return;                                                     /* they ask for more than there is */
  for (r = 0; r < t->n; r++) for (k = c = 0; k < t->r[r].n; k++) {
      int j, sum = 0;
      for (j = 0; j < t->r[r].c[k].span; j++) sum += w[c++];
      if (abs(sum - t->r[r].c[k].w) > 20 * j) return;
    }
  memcpy(t->grid, w, sizeof(int) * (size_t)t->ngrid);
}
static void rt_done(Doc *d, RTable *t, int *cap) {
  int r, c, k, j, cols = t->ngrid;
  Table *T;
  for (r = 0; r < t->n; r++) {
    for (k = c = 0; k < t->r[r].n; k++) c += t->r[r].c[k].span;
    if (c > cols) cols = c;
  }
  if (cols > MAX_TCOLS) {
    cols = MAX_TCOLS;
    lose(d, _("a table with more than 63 columns"));
  }
  int R = t->n > MAX_TROWS ? MAX_TROWS : t->n;
  if (cols && R) {
    T = tbl_new(d, R, cols, page_colw(&d->s.pg));
    T->borders = (uint8_t)t->borders;
    for (k = j = 0; k < 6; k++) j += t->edge[k] && t->edge[k] == edge_line();
    if (T->borders && j < 6) memcpy(T->edge, t->edge, sizeof T->edge);
    T->align = (uint8_t)t->align;
    T->header = (uint8_t)t->header;
    T->ind = (int16_t)CLAMP(t->ind, -4000, 20000);
    if (t->margin) for (k = 0; k < 4; k++) T->pad[k] = (int16_t)CLAMP(t->pad[k], 0, 1440);
    if (t->ngrid == cols) for (c = 0; c < cols; c++) if (t->grid[c] > 0) T->colw[c] = t->grid[c] > 31680 ? 31680 : t->grid[c];
    for (r = 0; r < R; r++) for (k = c = 0; k < t->r[r].n && c < cols; c += t->r[r].c[k++].span) {
        RCell *e = &t->r[r].c[k];
        Cell *o = &CELL(T, r, c);
        if (e->span > cols - c) e->span = cols - c;
        o->shade = e->shade;
        memcpy(o->edge, e->edge, sizeof o->edge);
        memcpy(o->pad, e->pad, sizeof o->pad);
        o->pads = e->pads;
        o->valign = e->valign;
        for (j = 0; j < e->span; j++) {
          CELL(T, r, c + j).rh = (int16_t)CLAMP(t->r[r].h, -31680, 31680);
          CELL(T, r, c + j).whole = (uint8_t)t->r[r].whole;
        }
        for (j = 1; j < e->span; j++) CELL(T, r, c + j).cs = CELL(T, r, c + j).rs = 0;
        if (e->vm == 2 && r > 0) {                                       /* join the cell above when it has the same width */
          int u = r - 1;
          while (u > 0 && !CELL(T, u, c).cs) u--;
          if (CELL(T, u, c).cs == e->span && u + CELL(T, u, c).rs == r && CELL(T, u, c).rs < 250) {
            CELL(T, u, c).rs++;
            o->cs = o->rs = 0;
            continue;
          }
        }
        o->cs = (uint8_t)e->span;
        o->rs = 1;
      }
    for (r = 0; r < R; r++) {
      int *used = xalloc(sizeof(int) * (size_t)cols);
      for (k = c = 0; k < t->r[r].n && c < cols; c += t->r[r].c[k++].span) used[c] = k + 1;
      for (c = 0; c < cols; c++) if (CELL(T, r, c).cs) {
          RCell *e = used[c] ? &t->r[r].c[used[c] - 1] : NULL;
          int n = e ? e->n : 0;
          for (j = 0; j < (n ? n : 1); j++) {
            Para *p = n ? para_ref(e->p[j]) : para_new(d, ST_NORMAL);
            p->tbl = T->id;
            p->row = r;
            p->col = c;
            push_para(d, p, cap);
          }
        }
      free(used);
    }
  }
  for (r = 0; r < t->n; r++) {
    for (k = 0; k < t->r[r].n; k++) {
      for (j = 0; j < t->r[r].c[k].n; j++) para_free(t->r[r].c[k].p[j]);
      free(t->r[r].c[k].p);
    }
    free(t->r[r].c);
  }
  free(t->r);
  memset(t, 0, sizeof *t);
}

/* ── ZIP ───────────────────────────────────────────────────────────── */
typedef struct {
  const unsigned char *p;
  size_t n;
} Zip;
typedef struct {
  Buf out, cd;
  int n;
} ZipW;
int zip_store;                                                               /* tests: leave the parts uncompressed */
#include "../common/zip.h"

/* ── XML ───────────────────────────────────────────────────────────── */
enum { X_END, X_OPEN, X_CLOSE, X_TEXT };
typedef struct {
  const char *p, *e;
  char name[64];
  const char *as, *ae;
  int empty, pend;
  const char *ts, *te;
} Xml;
static int xml_next(Xml *x) {
  if (x->pend) {
    x->pend = 0;
    return X_CLOSE;
  }
  while (x->p < x->e) {
    if (*x->p != '<') {
      x->ts = x->p;
      while (x->p < x->e && *x->p != '<') x->p++;
      x->te = x->p;
      return X_TEXT;
    }
    if (x->e - x->p >= 9 && !memcmp(x->p, "<![CDATA[", 9)) {
      x->ts = x->p += 9;
      while (x->p < x->e && !(x->e - x->p >= 3 && !memcmp(x->p, "]]>", 3))) x->p++;
      x->te = x->p;
      x->p = x->e - x->p >= 3 ? x->p + 3 : x->e;
      return X_TEXT;
    }
    if (x->e - x->p >= 4 && !memcmp(x->p, "<!--", 4)) {
      while (x->p < x->e && !(x->e - x->p >= 3 && !memcmp(x->p, "-->", 3))) x->p++;
      x->p = x->e - x->p >= 3 ? x->p + 3 : x->e;
      continue;
    }
    int close = x->p + 1 < x->e && x->p[1] == '/';
    const char *s = x->p + 1 + close, *q = s;
    size_t n;
    char in = 0;
    while (q < x->e && *q != '>' && *q != '/' && (unsigned char)*q > ' ') q++;
    n = (size_t)(q - s);
    if (n > 63) n = 63;
    memcpy(x->name, s, n);
    x->name[n] = 0;
    x->as = q;
    for (; q < x->e && (in || *q != '>'); q++) {
      if (in) {
        if (*q == in) in = 0;
      }
      else if (*q == '"' || *q == '\'') in = *q;
    }
    x->ae = q;
    x->p = q < x->e ? q + 1 : q;
    if (x->name[0] == '?' || x->name[0] == '!') continue;
    if (close) return X_CLOSE;
    x->empty = q > x->as && q[-1] == '/';
    x->pend = x->empty;
    return X_OPEN;
  }
  return X_END;
}
static int entity(const char **s, const char *e) {
  const char *p = *s + 1, *q = p;
  int c = 0;
  while (q < e && q - p < 12 && *q != ';') q++;
  if (q >= e || *q != ';') {
    ++*s;
    return '&';
  }
  if (*p == '#') {
    c = p[1] == 'x' || p[1] == 'X' ? (int)strtol(p + 2, NULL, 16) : atoi(p + 1);
    if (c <= 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
  }
  else {
    static const struct {
      const char *n;
      int c;
    } T[] = { {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0}, {"copy", 0xA9}, {"reg", 0xAE}, {"yen", 0xA5}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bull", 0x2022}, {"middot", 0xB7}, {"times", 0xD7}, {"trade", 0x2122}, {"euro", 0x20AC}, {"rarr", 0x2192}, {"larr", 0x2190} };
    size_t i;
    for (i = 0; i < sizeof T / sizeof *T; i++) if (strlen(T[i].n) == (size_t)(q - p) && !memcmp(T[i].n, p, (size_t)(q - p))) c = T[i].c;
    if (!c) {
      ++*s;
      return '&';
    }
  }
  *s = q + 1;
  return c;
}
static int next_cp(const char **s, const char *e) {
  if (*s >= e) return 0;
  if (**s == '&') return entity(s, e);
  if (!**s) {
    ++*s;
    return 0xFFFD;
  }
  int c = u8_get(s);
  if (*s > e) *s = e;
  return c;
}
static int same_ci(const char *a, const char *b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) if ((a[i] | (a[i] >= 'A' && a[i] <= 'Z' ? 32 : 0)) != (b[i] | (b[i] >= 'A' && b[i] <= 'Z' ? 32 : 0))) return 0;
  return 1;
}
static int xml_attr(const Xml *x, const char *name, char *out, size_t cap) {
  const char *p = x->as;
  size_t nl = strlen(name), n = 0;
  out[0] = 0;
  while (p < x->ae) {
    while (p < x->ae && ((unsigned char)*p <= ' ' || *p == '/')) p++;
    const char *k = p, *v, *ve;
    while (p < x->ae && *p != '=' && (unsigned char)*p > ' ' && *p != '/') p++;
    size_t kl = (size_t)(p - k);
    while (p < x->ae && (unsigned char)*p <= ' ') p++;
    v = ve = p;
    if (p < x->ae && *p == '=') {
      p++;
      while (p < x->ae && (unsigned char)*p <= ' ') p++;
      if (p < x->ae && (*p == '"' || *p == '\'')) {
        char q = *p++;
        v = p;
        while (p < x->ae && *p != q) p++;
        ve = p;
        if (p < x->ae) p++;
      }
      else {
        v = p;
        while (p < x->ae && (unsigned char)*p > ' ') p++;
        ve = p;
      }
    } else if (!kl) p++;
    if (kl == nl && same_ci(k, name, nl)) {
      while (v < ve) {
        char t[4];
        int c = next_cp(&v, ve), l = u8_put(t, (uint32_t)c);
        if (n + (size_t)l >= cap) break;
        memcpy(out + n, t, (size_t)l);
        n += (size_t)l;
      }
      out[n] = 0;
      return 1;
    }
  }
  return 0;
}
static int xml_int(const Xml *x, const char *name, int def) {
  char t[32];
  double v;
  if (!xml_attr(x, name, t, sizeof t) || !*t) return def;
  v = strtod(t, NULL);
  return v > 1e6 ? 1000000 : v < -1e6 ? -1000000 : (int)v;
}
static void esc(Buf *b, const char *s) {
  for (; *s; s++) if (*s == '&') buf_str(b, "&amp;");
    else if (*s == '<') buf_str(b, "&lt;");
    else if (*s == '>') buf_str(b, "&gt;");
    else if (*s == '"') buf_str(b, "&quot;");
    else buf_add(b, s, 1);
}
static void esc_cp(Buf *b, uint32_t c) {
  char t[5];
  t[u8_put(t, c)] = 0;
  esc(b, t);
}

/* ── DOCX: reading ─────────────────────────────────────────────────── */
typedef struct {
  CharFmt f;
  int set;
  uint16_t ea, hint;
} RPr;                    /* ea: East Asian font; hint: it is for “ ” … → as well */
typedef struct {
  ParaFmt f;
  int set, left_set;
} PPr;
enum { PS_ALIGN = 1, PS_LEFT = 2, PS_FIRST = 4, PS_RIGHT = 8, PS_BEFORE = 16, PS_AFTER = 32, PS_LINE = 64, PS_LIST = 128, PS_KEEP = 256, PS_BRK = 512, PS_TABS = 1024, PS_CTX = 2048, PS_SNAP = 4096, PS_AUTO = 8192, PS_SPLIT = 16384, PS_SHD = 32768, PS_KIN = 65536, PS_HANG = 131072 };
enum { TAB_CLEAR = 255 };              /* only while reading */
#define R_EA 0x10000
typedef struct {
  char id[64], based[64], name[64];
  RPr r;
  PPr p;
  int chr, map;
  struct DTbl {
    uint16_t edge[6];
    int16_t pad[4];
    uint8_t pads, align, def;
  } t;                                /* of a table style */
} DStyle;
typedef struct {
  int num, abs, on, start[9];         /* on: a bit for each level that starts anew, at start[] */
} NumMap;
typedef struct {
  Doc *d;
  Zip z;
  int cap;
  DStyle *st;
  int nst;
  RPr defr;
  PPr defp;
  int nofont;                                        /* the file does not say what normal text is */
  int defst, margins;                                /* the default paragraph style; did a section give the margins? */
  char major[2][64], minor[2][64];
  struct {
    int id;
    uint8_t bullet[9], none[9], ind[9];
    int left[9], first[9], start[9];
    uint8_t nfc[9], follow[9], sym[9];
    char text[9][64];
    RPr look[9];
  } *abs;
  int nabs;
  NumMap *num;
  int nnum;
  struct {
    char id[64], target[256];
    int ext;
  } *rel;
  int nrel;
  struct {
    char *text;
    int id;
  } *fn;
  int nfn;
  struct {
    int id, str;
  } *cm;
  int ncm;
  int on[8], non, *cs, ncs;      /* comments; those open at the moment */
  struct {
    char name[80];
    uint32_t bm;
  } *bm;
  int nbm;
  uint32_t next_bm;
  char part[2][2][64];                /* header, footer; of all pages, of the first */
  int hf;                             /* reading one of them: page numbers become {page} */
  int nest;                           /* boxes within boxes */
} Dx;

static int on_val(const Xml *x) {
  char t[16];
  return !xml_attr(x, "w:val", t, sizeof t) || !(!strcmp(t, "0") || !strcmp(t, "false") || !strcmp(t, "none") || !strcmp(t, "off"));
}
static uint32_t hexcol(const char *s) {
  char *e;
  unsigned long v;
  if (!s[0] || !strcmp(s, "auto")) return NO_COLOR;
  v = strtoul(s, &e, 16);
  return *e || e - s != 6 ? NO_COLOR : (uint32_t)v;
}
static uint32_t hilite_color(const char *s) {
  static const struct {
    const char *n;
    uint32_t c;
  } T[] = { {"yellow", 0xFFFF00}, {"green", 0x00FF00}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"blue", 0x0000FF}, {"red", 0xFF0000}, {"darkBlue", 0x000080}, {"darkCyan", 0x008080}, {"darkGreen", 0x008000}, {"darkMagenta", 0x800080}, {"darkRed", 0x800000}, {"darkYellow", 0x808000}, {"darkGray", 0x808080}, {"lightGray", 0xC0C0C0}, {"black", 0} };
  size_t i;
  for (i = 0; i < sizeof T / sizeof *T; i++) if (!strcmp(T[i].n, s)) return T[i].c;
  return NO_COLOR;
}
static void dx_theme_font(Dx *D, const Xml *x, const char *attr, int ea, uint16_t *out) {
  char t[64];
  const char *n;
  if (!xml_attr(x, attr, t, sizeof t)) return;
  n = !strncmp(t, "major", 5) ? D->major[ea] : D->minor[ea];
  if (*n) *out = (uint16_t)str_id(n);
}
static int dx_edge(const Xml *x);
static uint32_t dx_shade(const Xml *x);
static void dx_rpr(Dx *D, const Xml *x, RPr *r) {
  const char *n = x->name;
  char t[128];
  if (!strcmp(n, "w:b")) {
    r->f.b = (uint8_t)on_val(x);
    r->set |= CF_B;
  }
  else if (!strcmp(n, "w:i")) {
    r->f.i = (uint8_t)on_val(x);
    r->set |= CF_I;
  }
  else if (!strcmp(n, "w:strike") || !strcmp(n, "w:dstrike")) {
    r->f.s = (uint8_t)on_val(x);
    r->set |= CF_S;
  }
  else if (!strcmp(n, "w:u")) {
    xml_attr(x, "w:val", t, sizeof t);
    r->f.u = !strcmp(t, "none") ? U_NONE : !strcmp(t, "double") ? U_DOUBLE : !strncmp(t, "dott", 4) || !strncmp(t, "dash", 4) ? U_DOTTED : U_SINGLE;
    r->set |= CF_U;
  }
  else if (!strcmp(n, "w:color")) {
    xml_attr(x, "w:val", t, sizeof t);
    r->f.color = hexcol(t);
    r->set |= CF_COLOR;
  }
  else if (!strcmp(n, "w:bdr")) {
    r->f.bdr = (uint16_t)dx_edge(x);
    r->set |= CF_BDR;
  }
  else if (!strcmp(n, "w:highlight")) {
    xml_attr(x, "w:val", t, sizeof t);
    r->f.hilite = hilite_color(t);
    r->set |= CF_HILITE;
  }
  else if (!strcmp(n, "w:shd")) {
    if (!(r->set & CF_HILITE)) {
      r->f.hilite = dx_shade(x);
      r->set |= CF_HILITE;
    }
  }
  else if (!strcmp(n, "w:sz")) {
    int v = xml_int(x, "w:val", 21);
    r->f.hps = (uint16_t)(v < 2 ? 2 : v > 800 ? 800 : v);
    r->set |= CF_SIZE;
  }
  else if (!strcmp(n, "w:spacing")) {
    r->f.sp = (int16_t)CLAMP(xml_int(x, "w:val", 0), -400, 2000);
    r->set |= CF_SP;
  }
  else if (!strcmp(n, "w:kern")) {
    r->f.kern = (uint16_t)CLAMP(xml_int(x, "w:val", 0), 0, 3276);
    r->set |= CF_KERN;
  }
  else if (!strcmp(n, "w:w")) {
    int v = CLAMP(xml_int(x, "w:val", 100), 1, 600);
    r->f.sc = (uint16_t)(v == 100 ? 0 : v);
    r->set |= CF_SC;
  }
  else if (!strcmp(n, "w:vertAlign")) {
    xml_attr(x, "w:val", t, sizeof t);
    r->f.va = !strcmp(t, "superscript") ? VA_SUPER : !strcmp(t, "subscript") ? VA_SUB : VA_BASE;
    r->set |= CF_VA;
  }
  else if (!strcmp(n, "w:rFonts")) {
    uint16_t a = 0, e = 0;
    if (xml_attr(x, "w:ascii", t, sizeof t) && *t) a = (uint16_t)str_id(t);
    if (xml_attr(x, "w:eastAsia", t, sizeof t) && *t) e = (uint16_t)str_id(t);
    if (xml_attr(x, "w:hint", t, sizeof t)) r->hint = 1 + !strcmp(t, "eastAsia");
    dx_theme_font(D, x, "w:asciiTheme", 0, &a);
    dx_theme_font(D, x, "w:eastAsiaTheme", 1, &e);
    if (a) {
      r->f.font = a;
      r->set |= CF_FONT;
    }
    if (e) {
      r->ea = e;
      r->set |= R_EA;
    }
  }
}
static void rpr_over(RPr *a, const RPr *b) {
  fmt_merge(&a->f, &b->f, b->set & 0xFFFF);
  if (b->set & R_EA) a->ea = b->ea;
  if (b->hint) a->hint = b->hint;
  a->set |= b->set;
}
static void set_line(ParaFmt *f, long v, int rule) {
  f->rule = (uint8_t)rule;
  f->line = (int32_t)(rule == LINE_LEAST ? CLAMP(v, 0, 31680) : rule ? CLAMP(v, 20, 31680) : CLAMP(v, 24, 2400));
}
/* The colour of w:shd: the pattern is mixed into the fill. */
static uint32_t dx_shade(const Xml *x) {
  char t[32];
  uint32_t fill, ink;
  int k, pct = 0;
  xml_attr(x, "w:fill", t, sizeof t);
  fill = hexcol(t);
  xml_attr(x, "w:color", t, sizeof t);
  ink = hexcol(t);
  xml_attr(x, "w:val", t, sizeof t);
  if (!strncmp(t, "pct", 3)) pct = atoi(t + 3) * 10;
  if (pct == 120) pct = 125;
  if (pct == 370) pct = 375;
  if (pct == 620) pct = 625;
  if (pct == 870) pct = 875;
  if (!strcmp(t, "solid")) pct = 1000;
  if (pct <= 0 || pct > 1000) return fill;
  if (fill == NO_COLOR) fill = 0xFFFFFF;
  if (ink == NO_COLOR) ink = 0;
  uint32_t o = 0;
  for (k = 0; k < 24; k += 8) o |= (uint32_t)(((int)(fill >> k & 255) * (1000 - pct) + (int)(ink >> k & 255) * pct + 500) / 1000) << k;
  return o;
}
static int dx_edge(const Xml *x) {
  static const struct {
    const char *n;
    uint8_t k;
  } K[] = { {"none", ED_NONE}, {"nil", ED_NONE}, {"double", ED_DOUBLE}, {"triple", ED_TRIPLE}, {"dotted", ED_DOTTED}, {"dashed", ED_DASHED}, {"dashSmallGap", ED_DASHGAP}, {"dotDash", ED_DOTDASH}, {"dotDotDash", ED_DOTDOT}, {"dashDotStroked", ED_DOTDASH} };
  Edge e = { NO_COLOR, ED_SINGLE, 4, 0, 0 };
  char t[64];
  size_t k;
  xml_attr(x, "w:val", t, sizeof t);
  for (k = 0; k < sizeof K / sizeof *K; k++) if (!strcmp(t, K[k].n)) e.kind = K[k].k;
  if (!strncmp(t, "thinThick", 9)) e.kind = ED_THINTHICK;
  if (!strncmp(t, "thickThin", 9)) e.kind = ED_THICKTHIN;
  e.sz = (uint8_t)CLAMP(xml_int(x, "w:sz", 4), 2, 96);
  e.space = (uint8_t)CLAMP(xml_int(x, "w:space", 0), 0, 31);
  if (!strcmp(t, "nil")) e.space = 0;
  if (!e.kind) e.sz = 0;
  else {
    xml_attr(x, "w:color", t, sizeof t);
    e.color = hexcol(t);
  }
  return edge_id(&e);
}
/* The side an element like w:top or w:insideH is for, or -1. */
static int dx_side(const char *n) {
  static const char *const s[] = { "w:top", "w:left", "w:bottom", "w:right", "w:insideH", "w:insideV", "w:start", "w:end" };
  int k;
  for (k = 0; k < 8; k++) if (!strcmp(n, s[k])) return k == 6 ? EG_LEFT : k == 7 ? EG_RIGHT : k;
  return -1;
}
static void dx_ppr(Dx *D, const Xml *x, PPr *p, int *numid) {
  const char *n = x->name;
  char t[64];
  ParaFmt *f = &p->f;
  int v;
  (void)D;
  if (!strcmp(n, "w:jc")) {
    xml_attr(x, "w:val", t, sizeof t);
    f->align = !strcmp(t, "center") ? AL_CENTER : !strcmp(t, "right") || !strcmp(t, "end") ? AL_RIGHT : !strcmp(t, "both") || !strcmp(t, "distribute") ? AL_JUSTIFY : AL_LEFT;
    p->set |= PS_ALIGN;
  }
  else if (!strcmp(n, "w:ind")) {
    if ((v = xml_int(x, "w:left", xml_int(x, "w:start", -99999))) != -99999) {
      f->left = CLAMP(v, -1400, 31680);
      p->set |= PS_LEFT;
    }
    if ((v = xml_int(x, "w:right", xml_int(x, "w:end", -99999))) != -99999) {
      f->right = CLAMP(v, -1400, 31680);
      p->set |= PS_RIGHT;
    }
    if ((v = xml_int(x, "w:hanging", -99999)) != -99999) {
      f->first = -v;
      p->set |= PS_FIRST;
    }
    else if ((v = xml_int(x, "w:firstLine", -99999)) != -99999) {
      f->first = v;
      p->set |= PS_FIRST;
    }
  } else if (!strcmp(n, "w:spacing")) {
    if ((v = xml_int(x, "w:before", -1)) >= 0) {
      f->before = v;
      p->set |= PS_BEFORE;
    }
    if ((v = xml_int(x, "w:after", -1)) >= 0) {
      f->after = v;
      p->set |= PS_AFTER;
    }
    if ((v = xml_int(x, "w:line", -1)) >= 0 && (xml_attr(x, "w:lineRule", t, sizeof t), v > 0 || !strcmp(t, "atLeast"))) {
      set_line(f, v, !strcmp(t, "exact") ? LINE_EXACT : !strcmp(t, "atLeast") ? LINE_LEAST : LINE_AUTO);
      p->set |= PS_LINE;
    }
  } else if (!strcmp(n, "w:contextualSpacing")) {
    f->ctx = (uint8_t)on_val(x);
    p->set |= PS_CTX;
  } else if (!strcmp(n, "w:snapToGrid")) {
    f->nosnap = !on_val(x);
    p->set |= PS_SNAP;
  } else if (!strcmp(n, "w:autoSpaceDE")) {
    f->noauto = !on_val(x);
    p->set |= PS_AUTO;
  } else if (!strcmp(n, "w:framePr") && D->hf) {
    char t[32];
    if (xml_attr(x, "w:xAlign", t, sizeof t)) {
      f->frame = (uint8_t)(!strcmp(t, "center") ? 2 : !strcmp(t, "right") || !strcmp(t, "outside") ? 3 : 1);
    }
  } else if (!strcmp(n, "w:kinsoku")) {
    f->nokin = (uint8_t)((f->nokin & ~1) | !on_val(x));
    p->set |= PS_KIN;
  } else if (!strcmp(n, "w:overflowPunct")) {
    f->nokin = (uint8_t)((f->nokin & ~2) | (on_val(x) ? 0 : 2));
    p->set |= PS_HANG;
  } else if (!strcmp(n, "w:widowControl")) {
    f->split = !on_val(x);
    p->set |= PS_SPLIT;
  } else if (!strcmp(n, "w:keepNext")) {
    f->keep = (uint8_t)on_val(x);
    p->set |= PS_KEEP;
  }
  else if (!strcmp(n, "w:pageBreakBefore")) {
    f->pgbrk = (uint8_t)on_val(x);
    p->set |= PS_BRK;
  }
  else if ((v = !strcmp(n, "w:between") ? EG_INH : dx_side(n)) >= 0 && v <= EG_INH) f->edge[v] = (uint16_t)dx_edge(x);
  else if (!strcmp(n, "w:shd")) {
    uint32_t rgb;
    rgb = dx_shade(x);
    f->shd = rgb == NO_COLOR ? 0 : rgb + 1;
    p->set |= PS_SHD;
  }
  else if (!strcmp(n, "w:ilvl")) {
    v = xml_int(x, "w:val", 0);
    f->lvl = (uint8_t)(v < 0 ? 0 : v > 8 ? 8 : v);
  }
  else if (!strcmp(n, "w:numId")) {
    *numid = xml_int(x, "w:val", 0);
    p->set |= PS_LIST;
  }
  else if (!strcmp(n, "w:tab") && f->ntab < MAX_TABS) {
    xml_attr(x, "w:val", t, sizeof t);
    if (strcmp(t, "bar") && (v = xml_int(x, "w:pos", 0)) > 0) {
      TabStop s = { v, (uint8_t)(!strcmp(t, "clear") ? TAB_CLEAR : !strcmp(t, "right") || !strcmp(t, "end") ? TAB_RIGHT : !strcmp(t, "center") ? TAB_CENTER : TAB_LEFT), 0, {0, 0} };
      xml_attr(x, "w:leader", t, sizeof t);
      if (!strcmp(t, "dot") || !strcmp(t, "middleDot")) s.leader = '.';
      int k = f->ntab++;
      while (k > 0 && f->tab[k - 1].pos > s.pos) {
        f->tab[k] = f->tab[k - 1];
        k--;
      }
      f->tab[k] = s;
      p->set |= PS_TABS;
    }
  }
}
static void ppr_over(ParaFmt *a, const PPr *p) {
  const ParaFmt *b = &p->f;
  int s = p->set;
  if (s & PS_ALIGN) a->align = b->align;
  if (s & PS_LEFT) a->left = b->left;
  if (s & PS_FIRST) a->first = b->first;
  if (s & PS_RIGHT) a->right = b->right;
  if (s & PS_BEFORE) a->before = b->before;
  if (s & PS_AFTER) a->after = b->after;
  if (s & PS_LINE) {
    a->line = b->line;
    a->rule = b->rule;
  }
  if (s & PS_CTX) a->ctx = b->ctx;
  if (s & PS_SNAP) a->nosnap = b->nosnap;
  if (s & PS_AUTO) a->noauto = b->noauto;
  if (s & PS_KIN) a->nokin = (uint8_t)((a->nokin & ~1) | (b->nokin & 1));
  if (s & PS_HANG) a->nokin = (uint8_t)((a->nokin & ~2) | (b->nokin & 2));
  if (s & PS_SPLIT) a->split = b->split;
  if (s & PS_SHD) a->shd = b->shd;
  for (int k = 0; k < 5; k++) if (b->edge[k]) a->edge[k] = b->edge[k];
  if (s & PS_KEEP) a->keep = b->keep;
  if (s & PS_BRK) a->pgbrk = b->pgbrk;
  if (s & PS_LIST) {
    a->list = b->list;
    a->num = b->num;
    a->lab = b->lab;
    a->lvl = b->lvl;
  }
  if (s & PS_TABS) {
    for (int i = 0; i < b->ntab; i++) {                    /* the stops of a style stay unless they are cleared */
      int k, j;
      for (k = j = 0; k < a->ntab; k++) if (abs(a->tab[k].pos - b->tab[i].pos) > 15) a->tab[j++] = a->tab[k];
      a->ntab = (uint8_t)j;
      if (b->tab[i].kind == TAB_CLEAR || j == MAX_TABS) continue;
      for (k = a->ntab++; k > 0 && a->tab[k - 1].pos > b->tab[i].pos; k--) a->tab[k] = a->tab[k - 1];
      a->tab[k] = b->tab[i];
    }
    memset(a->tab + a->ntab, 0, sizeof *a->tab * (size_t)(MAX_TABS - a->ntab));
  }
}
/* The names of the number styles, in the order Word counts them. */
static const char *const nfc_name[] = { "decimal", "upperRoman", "lowerRoman", "upperLetter", "lowerLetter", "ordinal", "cardinalText", "ordinalText", "hex", "chicago", "ideographDigital", "japaneseCounting", "aiueo", "iroha", "decimalFullWidth", "decimalHalfWidth", "japaneseLegal", "japaneseDigitalTenThousand", "decimalEnclosedCircle", "decimalFullWidth2", "aiueoFullWidth", "irohaFullWidth", "decimalZero", "bullet" };
enum { NFCS = sizeof nfc_name / sizeof *nfc_name };
static uint32_t sym_char(const char *font, uint32_t c);
static uint32_t sym_code(const char *font, uint32_t c);
static int dx_label(const Dx *D, int num, int abs, int lv) {
  static const char *const own[] = { "•", "◦", "▪" };
  static const uint8_t style[] = { 0, 4, 2 };
  const char *s = D->abs[abs].text[lv];
  int start = D->num[num].on >> lv & 1 ? D->num[num].start[lv] : D->abs[abs].start[lv], c, id;
  char std[8];
  Buf b = {0};
  snprintf(std, sizeof std, "%%%d.", lv + 1);
  if (!D->abs[abs].follow[lv] && start == 1 && (D->abs[abs].bullet[lv] ? !strcmp(s, own[lv % 3]) : !strcmp(s, std) && D->abs[abs].nfc[lv] == style[lv % 3])) return 0;
  buf_str(&b, "");
  while ((c = u8_get(&s))) {
    if (c == '%' && *s >= '1' && *s <= '9' && !D->abs[abs].bullet[lv]) {
      int k = *s++ - '1';
      buf_u8(&b, (uint32_t)k + 1);
      buf_u8(&b, 32u + D->abs[abs].nfc[k]);
    }
    else if (c >= 32) buf_u8(&b, D->abs[abs].sym[lv] ? sym_char(D->abs[abs].sym[lv] == 1 ? "Symbol" : "Wingdings", (uint32_t)c) : (uint32_t)c);
  }
  const RPr *q = &D->abs[abs].look[lv];
  Label l = { CLAMP(start, 0, 32000), D->abs[abs].follow[lv], q->set & CF_SIZE ? q->f.hps : 0, q->set & CF_B ? q->f.b : -1, q->set & CF_I ? q->f.i : -1, q->set & CF_COLOR && q->f.color != NO_COLOR ? (int)q->f.color : -1, "", b.p };
  s = b.p;
  c = u8_get(&s);
  if (c >= 32 && is_cjk((uint32_t)c) && q->ea) snprintf(l.font, sizeof l.font, "%s", str_get(q->ea));
  else if (q->set & CF_FONT) snprintf(l.font, sizeof l.font, "%s", str_get(q->f.font));
  id = label_make(&l);
  free(b.p);
  return id;
}
static void dx_list(Dx *D, PPr *p, int numid) {
  int i, k;
  p->f.list = LS_NONE;
  p->f.num = 0;
  p->f.lab = 0;
  if (numid <= 0) return;
  for (i = 0; i < D->nnum; i++) if (D->num[i].num == numid) for (k = 0; k < D->nabs; k++) if (D->abs[k].id == D->num[i].abs) {
          if (D->abs[k].none[p->f.lvl]) return;
          p->f.list = D->abs[k].bullet[p->f.lvl] ? LS_BULLET : LS_NUMBER;
          p->f.num = (uint16_t)(D->num[i].on ? CLAMP(numid, 1, 29999) : 30000 + k % 30000);        /* lists of the same definition count on */
          p->f.lab = (uint16_t)dx_label(D, i, k, p->f.lvl);
          if (!(p->set & PS_LEFT)) {
            p->f.left = D->abs[k].ind[p->f.lvl] ? D->abs[k].left[p->f.lvl] : 420 * (p->f.lvl + 1);
            p->f.first = D->abs[k].ind[p->f.lvl] ? D->abs[k].first[p->f.lvl] : -420;
            p->set |= PS_LEFT | PS_FIRST;
          }
          else if (!(p->set & PS_FIRST)) {
            p->f.first = D->abs[k].ind[p->f.lvl] ? D->abs[k].first[p->f.lvl] : -420;
            p->set |= PS_FIRST;
          }
          return;
        }
}
static DStyle *dx_style(Dx *D, const char *id) {
  int i;
  for (i = D->nst - 1; i >= 0; i--) if (!strcmp(D->st[i].id, id)) return &D->st[i];
  return NULL;
}
static void dx_resolve(Dx *D, const DStyle *s, RPr *r, ParaFmt *p, int depth) {
  const DStyle *b;
  if (*s->based && depth < 12 && (b = dx_style(D, s->based)) && b != s) dx_resolve(D, b, r, p, depth + 1);
  rpr_over(r, &s->r);
  if (p) ppr_over(p, &s->p);
}
static char *dx_part(Dx *D, const char *name, Xml *x) {
  size_t n;
  char *s = (char *)zip_get(&D->z, name, &n);
  memset(x, 0, sizeof *x);
  if (s) {
    x->p = s;
    x->e = s + n;
  }
  return s;
}
static void dx_rels(Dx *D, const char *part) {
  Xml x;
  char *s = dx_part(D, part, &x), t[64];
  int e;
  D->nrel = 0;
  if (!s) return;
  while ((e = xml_next(&x))) if (e == X_OPEN && !strcmp(x.name, "Relationship")) {
      D->rel = xrealloc(D->rel, sizeof *D->rel * (size_t)(D->nrel + 1));
      xml_attr(&x, "Id", D->rel[D->nrel].id, 64);
      xml_attr(&x, "Target", D->rel[D->nrel].target, 256);
      xml_attr(&x, "TargetMode", t, sizeof t);
      D->rel[D->nrel++].ext = !strcmp(t, "External");
    }
  free(s);
}
static const char *dx_rel(Dx *D, const char *id) {
  int i;
  for (i = 0; i < D->nrel; i++) if (!strcmp(D->rel[i].id, id)) return D->rel[i].target;
  return NULL;
}
static void dx_themes(Dx *D) {
  Xml x;
  char *s = dx_part(D, "word/theme/theme1.xml", &x), t[64];
  int e, k = 0;
  if (!s) return;
  while ((e = xml_next(&x))) if (e == X_OPEN) {
      char (*f)[64] = k == 1 ? D->major : k == 2 ? D->minor : NULL;
      if (!strcmp(x.name, "a:majorFont")) k = 1;
      else if (!strcmp(x.name, "a:minorFont")) k = 2;
      else if (f && !strcmp(x.name, "a:latin")) xml_attr(&x, "typeface", f[0], 64);
      else if (f && !strcmp(x.name, "a:ea")) {
        xml_attr(&x, "typeface", t, 64);
        if (*t) strcpy(f[1], t);
      }
      else if (f && !strcmp(x.name, "a:font") && xml_attr(&x, "script", t, 64) && !strcmp(t, "Jpan") && !*f[1]) xml_attr(&x, "typeface", f[1], 64);
    } else if (e == X_CLOSE && !strncmp(x.name, "a:m", 3)) k = 0;
  free(s);
}
/* The part of w:tblPr that tables and table styles have in common. in: 1 within w:tblBorders, 2 within w:tblCellMar. */
static void dx_tblpr(const Xml *x, struct DTbl *t, int *in) {
  char v[32];
  int k = dx_side(x->name);
  if (!strcmp(x->name, "w:tblBorders")) *in = 1;
  else if (!strcmp(x->name, "w:tblCellMar")) *in = 2;
  else if (*in == 1 && k >= 0) t->edge[k] = (uint16_t)dx_edge(x);
  else if (*in == 2 && k >= 0 && k < 4) {
    t->pad[k] = (int16_t)CLAMP(xml_int(x, "w:w", 0), 0, 1440);
    t->pads |= (uint8_t)(1 << k);
  }
  else if (!strcmp(x->name, "w:jc")) {
    xml_attr(x, "w:val", v, sizeof v);
    t->align = !strcmp(v, "center") ? AL_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? AL_RIGHT : AL_LEFT;
  }
}
static void dx_tblstyle(Dx *D, const DStyle *s, struct DTbl *t, int depth) {
  const DStyle *b;
  int k;
  if (*s->based && depth < 12 && (b = dx_style(D, s->based)) && b != s) dx_tblstyle(D, b, t, depth + 1);
  for (k = 0; k < 6; k++) if (s->t.edge[k]) t->edge[k] = s->t.edge[k];
  for (k = 0; k < 4; k++) if (s->t.pads >> k & 1) t->pad[k] = s->t.pad[k];
  if (s->t.align) t->align = s->t.align;
}
/* A document may name another font that is to stand in for one that is missing. */
static void dx_fonts(Dx *D) {
  Xml x;
  char *s = dx_part(D, "word/fontTable.xml", &x), t[64], a[64];
  int e, last = -1;
  *t = 0;
  while (s && (e = xml_next(&x))) if (e == X_OPEN) {
      if (!strcmp(x.name, "w:font")) {
        xml_attr(&x, "w:name", t, sizeof t);
        last = -1;
      }
      else if (last >= 0 && !strcmp(x.name, "w:charset") && xml_attr(&x, "w:val", a, sizeof a)) {
        long v = strtol(a, NULL, 16);
        g_alt[last].cjk = v == 0x80 || v == 0x81 || v == 0x86 || v == 0x88;
      }
      else if (!strcmp(x.name, "w:altName") && *t && xml_attr(&x, "w:val", a, sizeof a) && *a) {
        a[strcspn(a, ",;")] = 0;
        if (*a && strcmp(a, t) && !font_alt(str_id(t))) {
          g_alt = xrealloc(g_alt, sizeof *g_alt * (size_t)(g_nalt + 1));
          g_alt[g_nalt].font = str_id(t);
          g_alt[g_nalt].cjk = 0;
          last = g_nalt;
          g_alt[g_nalt++].alt = str_id(a);
        }
      }
    }
  free(s);
}
static void dx_styles(Dx *D) {
  static const struct {
    const char *n;
    int s;
  } M[] = { {"normal", ST_NORMAL}, {"heading 1", ST_H1}, {"heading 2", ST_H2}, {"heading 3", ST_H3}, {"heading 4", ST_H3}, {"heading 5", ST_H3}, {"title", ST_TITLE}, {"subtitle", ST_SUBTITLE}, {"quote", ST_QUOTE}, {"intense quote", ST_QUOTE},
    {"code", ST_CODE}, {"html preformatted", ST_CODE}, {"plain text", ST_CODE}, {"caption", ST_CAPTION}, {"toc 1", ST_TOC1}, {"toc 2", ST_TOC2}, {"toc 3", ST_TOC3}
  };
  Xml x;
  char *s = dx_part(D, "word/styles.xml", &x), t[64];
  int e, inr = 0, inp = 0, dr = 0, dp = 0, num = 0, i, cond = 0, tpr = 0, tin = 0;
  size_t k;
  DStyle *c = NULL;
  D->defst = -1;
  if (s) D->defr.f.kern = 0;
  while (s && (e = xml_next(&x))) {
    if (!strcmp(x.name, "w:tblStylePr") && e != X_TEXT) {     /* the look of the first row and the like */
      cond = e == X_OPEN;
      continue;
    }
    if (cond) continue;
    if (e == X_OPEN) {
      if (!strcmp(x.name, "w:rPrDefault")) dr = 1;
      else if (!strcmp(x.name, "w:pPrDefault")) dp = 1;
      else if (!strcmp(x.name, "w:style")) {
        D->st = xrealloc(D->st, sizeof *D->st * (size_t)(D->nst + 1));
        c = &D->st[D->nst++];
        memset(c, 0, sizeof *c);
        c->map = -1;
        num = 0;
        xml_attr(&x, "w:styleId", c->id, 64);
        xml_attr(&x, "w:type", t, 64);
        c->chr = !strcmp(t, "character");
        xml_attr(&x, "w:default", t, 64);
        if (!c->chr && !strcmp(t, "1") && D->defst < 0) {
          char ty[32];
          xml_attr(&x, "w:type", ty, 32);
          if (!strcmp(ty, "paragraph")) D->defst = D->nst - 1;
        }
        xml_attr(&x, "w:type", t, 64);
        if (!strcmp(t, "table")) {
          c->chr = 2;
          xml_attr(&x, "w:default", t, 64);
          c->t.def = !strcmp(t, "1");
        }
      } else if (c && !strcmp(x.name, "w:name")) {
        xml_attr(&x, "w:val", c->name, 64);
        for (k = 0; c->name[k]; k++) if (c->name[k] >= 'A' && c->name[k] <= 'Z') c->name[k] += 32;
      }
      else if (c && !strcmp(x.name, "w:basedOn")) xml_attr(&x, "w:val", c->based, 64);
      else if (!strcmp(x.name, "w:rPr")) inr = 1;
      else if (!strcmp(x.name, "w:pPr")) inp = 1;
      else if (!strcmp(x.name, "w:tblPr")) tpr = 1;
      else if (tpr && c) dx_tblpr(&x, &c->t, &tin);
      else if (inr && (c || dr)) dx_rpr(D, &x, c ? &c->r : &D->defr);
      else if (inp && (c || dp)) dx_ppr(D, &x, c ? &c->p : &D->defp, &num);
    } else if (e == X_CLOSE) {
      if (!strcmp(x.name, "w:rPr")) inr = 0;
      else if (!strcmp(x.name, "w:pPr")) {
        inp = 0;
        if (c && (c->p.set & PS_LIST)) dx_list(D, &c->p, num);
      }
      else if (!strcmp(x.name, "w:tblPr")) tpr = 0;
      else if (!strcmp(x.name, "w:tblBorders") || !strcmp(x.name, "w:tblCellMar")) tin = 0;
      else if (!strcmp(x.name, "w:rPrDefault")) dr = 0;
      else if (!strcmp(x.name, "w:pPrDefault")) dp = 0;
      else if (!strcmp(x.name, "w:style")) c = NULL;
    }
  }
  free(s);
  uint8_t taken[ST_COUNT] = {0};
  for (i = 0; i < D->nst; i++) for (k = 0; k < sizeof M / sizeof *M; k++) if (!D->st[i].chr && !strcmp(D->st[i].name, M[k].n)) D->st[i].map = M[k].s;
  for (i = 0; i < D->nst && D->defst < 0; i++) if (D->st[i].map == ST_NORMAL) D->defst = i;
  if (D->defst < 0) {                                /* files of some programs do not say what normal text is: it has no look of its own */
    D->st = xrealloc(D->st, sizeof *D->st * (size_t)(D->nst + 1));
    memset(&D->st[D->nst], 0, sizeof *D->st);
    strcpy(D->st[D->nst].id, "Normal");
    strcpy(D->st[D->nst].name, "normal");
    D->defst = D->nst++;
    D->nofont = 1;
    D->defp.f.split = 1;                             /* nor that single lines may not stand alone */
    D->defp.set |= PS_SPLIT;
  }
  D->st[D->defst].map = ST_NORMAL;
  for (i = 0; i < D->nst; i++) if (D->st[i].map >= 0 && !taken[D->st[i].map] && dx_style(D, D->st[i].id) == &D->st[i]) {     /* the file's look replaces the built-in styles */
      Style *u = &D->d->s.st[D->st[i].map];
      RPr r = D->defr;
      int m = D->st[i].map;
      taken[m] = 1;
      u->pf.keep = 0;
      u->pf.align = AL_LEFT;
      u->pf.left = u->pf.first = u->pf.right = u->pf.before = u->pf.after = 0;
      u->pf.line = 240;
      u->pf.rule = u->pf.ctx = 0;
      u->pf.ntab = 0;
      u->pf.shd = 0;
      memset(u->pf.edge, 0, sizeof u->pf.edge);
      ppr_over(&u->pf, &D->defp);
      dx_resolve(D, &D->st[i], &r, &u->pf, 0);
      u->pf.list = 0;
      u->pf.num = 0;
      u->pf.lvl = 0;
      u->pf.pgbrk = 0;
      if (r.ea) r.f.font = r.ea;                                             /* Japanese text decides the style's font */
      u->cf = r.f;
    }
}
static void dx_numbering(Dx *D) {
  Xml x;
  char *s = dx_part(D, "word/numbering.xml", &x), t[32];
  int e, a = -1, lv = 0, n = -1, inr = 0;
  if (!s) return;
  while ((e = xml_next(&x))) if (e == X_CLOSE) {
      if (!strcmp(x.name, "w:rPr")) inr = 0;
    }
    else if (e == X_OPEN) {
      if (!strcmp(x.name, "w:rPr")) inr = 1;
      else if (!strcmp(x.name, "w:abstractNum")) {
        D->abs = xrealloc(D->abs, sizeof *D->abs * (size_t)(D->nabs + 1));
        a = D->nabs++;
        memset(&D->abs[a], 0, sizeof *D->abs);
        D->abs[a].id = xml_int(&x, "w:abstractNumId", 0);
        for (lv = 8; lv > 0; lv--) D->abs[a].start[lv] = 1;
        D->abs[a].start[0] = 1;
      }
      else if (!strcmp(x.name, "w:lvl")) {
        lv = xml_int(&x, "w:ilvl", 0);
        if (lv < 0 || lv > 8) lv = 8;
      }
      else if (!strcmp(x.name, "w:numFmt") && a >= 0 && n < 0) {
        xml_attr(&x, "w:val", t, sizeof t);
        D->abs[a].bullet[lv] = !strcmp(t, "bullet");
        D->abs[a].none[lv] = !strcmp(t, "none");
        for (e = NFCS - 1; e > 0 && strcmp(t, nfc_name[e]); e--) {}
        D->abs[a].nfc[lv] = (uint8_t)e;
      }
      else if (!strcmp(x.name, "w:start") && a >= 0 && n < 0) D->abs[a].start[lv] = xml_int(&x, "w:val", 1);
      else if (!strcmp(x.name, "w:lvlText") && a >= 0 && n < 0) xml_attr(&x, "w:val", D->abs[a].text[lv], sizeof D->abs[a].text[lv]);
      else if (!strcmp(x.name, "w:suff") && a >= 0 && n < 0) {
        xml_attr(&x, "w:val", t, sizeof t);
        D->abs[a].follow[lv] = !strcmp(t, "space") ? 1 : !strcmp(t, "nothing") ? 2 : 0;
      }
      else if (a >= 0 && n < 0 && inr) dx_rpr(D, &x, &D->abs[a].look[lv]);
      if (!strcmp(x.name, "w:rFonts") && a >= 0 && n < 0) {
        xml_attr(&x, "w:ascii", t, sizeof t);
        D->abs[a].sym[lv] = !strcmp(t, "Symbol") ? 1 : !strcmp(t, "Wingdings") ? 2 : 0;
      }
      else if (!strcmp(x.name, "w:lvlOverride") && D->nnum && n >= 0) {
        lv = CLAMP(xml_int(&x, "w:ilvl", 0), 0, 8);
      }
      else if (!strcmp(x.name, "w:startOverride") && D->nnum && n >= 0) {
        D->num[D->nnum - 1].on |= 1 << lv;
        D->num[D->nnum - 1].start[lv] = xml_int(&x, "w:val", 1);
      }
      else if (!strcmp(x.name, "w:ind") && a >= 0 && n < 0) {
        int h = xml_int(&x, "w:hanging", -99999), v = xml_int(&x, "w:left", xml_int(&x, "w:start", 0));
        D->abs[a].ind[lv] = 1;
        D->abs[a].left[lv] = v < 0 ? 0 : v;
        D->abs[a].first[lv] = h != -99999 ? -h : xml_int(&x, "w:firstLine", 0);
      }
      else if (!strcmp(x.name, "w:num")) {
        n = xml_int(&x, "w:numId", 0);
      }
      else if (!strcmp(x.name, "w:abstractNumId") && n >= 0) {
        D->num = xrealloc(D->num, sizeof *D->num * (size_t)(D->nnum + 1));
        memset(&D->num[D->nnum], 0, sizeof *D->num);
        D->num[D->nnum].num = n;
        D->num[D->nnum++].abs = xml_int(&x, "w:val", 0);
      }
    }
  free(s);
}
/* Header, footer or footnote parts as plain text; PAGE and NUMPAGES become tokens. */
static void add_text(Buf *b, const Xml *x) {
  const char *p = x->ts;
  while (p < x->te) buf_u8(b, (uint32_t)next_cp(&p, x->te));
}
static void field_token(Buf *b, const char *in) {
  while (*in == ' ') in++;
  if (!strncasecmp(in, "PAGE", 4) && !strchr("REre", in[4] ? in[4] : ' ')) buf_str(b, "{page}");
  else if (!strncasecmp(in, "NUMPAGES", 8)) buf_str(b, "{pages}");
  else if (!strncasecmp(in, "TITLE", 5)) buf_str(b, "{title}");
  else if (!strncasecmp(in, "DATE", 4)) buf_str(b, "{date}");
}
static char *dx_simple(Dx *D, const char *part, int *align, int *height, uint32_t *look) {
  Xml x;
  char *s = dx_part(D, part, &x), t[128];
  int e, in = 0, instr = 0, fld = 0, skip = 0, tok = 0, pars = 0, exact = 0, inp = 0;
  RPr rp = D->defr, rr = rp;
  float sum = 0, asc, h;
  Buf b = {0}, c = {0};
  if (!s) return NULL;
  buf_str(&b, "");
  buf_str(&c, "");
  while ((e = xml_next(&x))) {
    if (e == X_OPEN) {
      if (!strcmp(x.name, "w:t")) in = 1;
      else if (!strcmp(x.name, "w:instrText")) instr = 1;
      else if (!strcmp(x.name, "w:tab") && !skip) buf_str(&b, " ");
      else if (!strcmp(x.name, "w:p")) {
        if (pars++ && b.n && b.p[b.n - 1] != ' ') buf_str(&b, " ");
        exact = 0;
        rr = rp = D->defr;
        if (D->defst >= 0) {
          ParaFmt none = {0};
          dx_resolve(D, &D->st[D->defst], &rp, &none, 0);
          rr = rp;
        }
      }
      else if (!strcmp(x.name, "w:pPr")) inp = 1;
      else if (!strcmp(x.name, "w:pStyle")) {
        ParaFmt none = {0};
        const DStyle *q;
        xml_attr(&x, "w:val", t, sizeof t);
        rp = D->defr;
        if ((q = dx_style(D, t))) dx_resolve(D, q, &rp, &none, 0);
        rr = rp;
      }
      else if (!strcmp(x.name, "w:r")) rr = rp;
      else if (!inp && x.name[0] == 'w') dx_rpr(D, &x, &rr);
      if (!strcmp(x.name, "w:spacing") && xml_int(&x, "w:line", 0) > 0) {
        xml_attr(&x, "w:lineRule", t, sizeof t);
        exact = !strcmp(t, "exact") ? xml_int(&x, "w:line", 0) : 0;
      }
      else if (!strcmp(x.name, "w:jc") && align) {
        xml_attr(&x, "w:val", t, sizeof t);
        *align = !strcmp(t, "center") ? AL_CENTER : !strcmp(t, "right") || !strcmp(t, "end") ? AL_RIGHT : AL_LEFT;
      }
      else if (!strcmp(x.name, "w:fldSimple")) {
        size_t n = b.n;
        xml_attr(&x, "w:instr", t, sizeof t);
        field_token(&b, t);
        tok = b.n > n;
        if (tok) skip = 1;
      }
      else if (!strcmp(x.name, "w:fldChar")) {
        xml_attr(&x, "w:fldCharType", t, sizeof t);
        if (!strcmp(t, "begin")) {
          c.n = 0;
          fld = 1;
        }
        else if (!strcmp(t, "separate")) {
          size_t n = b.n;
          buf_str(&c, "");
          field_token(&b, c.p);
          fld = 2;
          skip = b.n > n;
        }
        else {
          if (fld == 1) {
            buf_str(&c, "");
            field_token(&b, c.p);
          }
          fld = skip = 0;
        }
      }
      else if (!strcmp(x.name, "w:drawing") || !strcmp(x.name, "w:pict") || !strcmp(x.name, "w:tbl")) {
        if (!align) lose(D->d, _("pictures and tables in footnotes"));
      }
    } else if (e == X_CLOSE) {
      if (!strcmp(x.name, "w:p") && height) {
        const CharFmt *n = &rr.f;
        if (!word_metrics(n->font, 0, 0, &asc, &h)) font_metrics(n->font, 0, 0, &asc, &h);
        sum += exact ? (float)exact : h * 10 * (float)n->hps;
      }
      if (!strcmp(x.name, "w:pPr")) inp = 0;
      if (!strcmp(x.name, "w:t")) in = 0;
      else if (!strcmp(x.name, "w:instrText")) instr = 0;
      else if (!strcmp(x.name, "w:fldSimple")) skip = 0;
    }
    else if (in) {
      const char *q = x.ts;
      if (look && !*look) {
        CharFmt f = rr.f;
        if (rr.ea && is_cjk((uint32_t)next_cp(&q, x.te))) f.font = rr.ea;
        f.kind = 0;
        f.obj = f.link = f.cmt = f.chg = 0;
        f.va = f.u = f.s = 0;
        *look = fmt_id(&f) + 1;
      }
      if (!skip) add_text(&b, &x);
    }
    else if (instr) add_text(&c, &x);
  }
  free(c.p);
  free(s);
  size_t i = 0;
  while (b.p[i] == ' ') i++;
  memmove(b.p, b.p + i, b.n - i + 1);
  if (height) *height = (int)CLAMP(sum + .5f, 0, 31680);
  return b.p;
}
static void dx_notes(Dx *D) {
  size_t n;
  char *s = (char *)zip_get(&D->z, "word/footnotes.xml", &n), t[32];
  Xml x;
  int e, id = 0, in = 0, pars = 0;
  Buf b = {0};
  if (!s) return;
  memset(&x, 0, sizeof x);
  x.p = s;
  x.e = s + n;
  buf_str(&b, "");
  while ((e = xml_next(&x))) {
    if (e == X_OPEN) {
      if (!strcmp(x.name, "w:footnote")) {
        id = xml_int(&x, "w:id", 0);
        xml_attr(&x, "w:type", t, sizeof t);
        if (*t && strcmp(t, "normal")) id = -1;
        b.n = 0;
        pars = 0;
        buf_str(&b, "");
      }
      else if (!strcmp(x.name, "w:t")) in = 1;
      else if (!strcmp(x.name, "w:p") && pars++) buf_str(&b, "\n");
    } else if (e == X_CLOSE) {
      if (!strcmp(x.name, "w:t")) in = 0;
      else if (!strcmp(x.name, "w:footnote") && id >= 0) {
        char *p = b.p;
        while (*p == ' ') p++;
        D->fn = xrealloc(D->fn, sizeof *D->fn * (size_t)(D->nfn + 1));
        D->fn[D->nfn].id = id;
        D->fn[D->nfn].text = xrealloc(NULL, strlen(p) + 1);
        strcpy(D->fn[D->nfn++].text, p);
      }
    } else if (in) add_text(&b, &x);
  }
  free(b.p);
  free(s);
}
static void dx_comments(Dx *D) {
  size_t n;
  char *s = (char *)zip_get(&D->z, "word/comments.xml", &n), who[200] = "", when[64] = "";
  Xml x;
  int e, id = 0, in = 0, pars = 0;
  Buf b = {0}, t = {0};
  if (!s) return;
  memset(&x, 0, sizeof x);
  x.p = s;
  x.e = s + n;
  buf_str(&b, "");
  while ((e = xml_next(&x))) {
    if (e == X_OPEN) {
      if (!strcmp(x.name, "w:comment")) {
        id = xml_int(&x, "w:id", 0);
        xml_attr(&x, "w:author", who, sizeof who);
        xml_attr(&x, "w:date", when, sizeof when);
        b.n = 0;
        pars = 0;
        buf_str(&b, "");
      }
      else if (!strcmp(x.name, "w:t")) in = 1;
      else if (!strcmp(x.name, "w:br") || (!strcmp(x.name, "w:p") && pars++)) buf_str(&b, "\n");
    } else if (e == X_CLOSE) {
      if (!strcmp(x.name, "w:t")) in = 0;
      else if (!strcmp(x.name, "w:comment")) {
        t.n = 0;
        buf_fmt(&t, "%s\x1f%s\x1f%s", who, when, b.p);
        D->cm = xrealloc(D->cm, sizeof *D->cm * (size_t)(D->ncm + 1));
        D->cm[D->ncm].id = id;
        D->cm[D->ncm++].str = str_id(t.p);
      }
    } else if (in) add_text(&b, &x);
  }
  free(b.p);
  free(t.p);
  free(s);
}
/* The open comments as one: replies cover the same text as the comment they answer. */
static uint16_t dx_open(Dx *D) {
  int i, k, r = 0;
  Buf t = {0};
  for (i = 0; i < D->non; i++) for (k = 0; k < D->ncm; k++) if (D->cm[k].id == D->on[i]) {
        char who[200], when[64];
        const char *s;
        if (!r) {
          r = D->cm[k].str;
          buf_str(&t, str_get(r));
          break;
        }
        comment_parts(D->cm[k].str, who, sizeof who, when, sizeof when, &s);
        buf_fmt(&t, "\n%s: %s", who, s);
        lose(D->d, _("replies to comments"));
        break;
      }
  if (r) r = str_id(t.p);
  free(t.p);
  return (uint16_t)r;
}
static uint32_t dx_bookmark(Dx *D, const char *name) {
  int i;
  for (i = 0; i < D->nbm; i++) if (!strcmp(D->bm[i].name, name)) return D->bm[i].bm;
  D->bm = xrealloc(D->bm, sizeof *D->bm * (size_t)(D->nbm + 1));
  snprintf(D->bm[D->nbm].name, 80, "%s", name);
  return D->bm[D->nbm++].bm = ++D->next_bm;
}
static uint16_t dx_anchor(Dx *D, const char *a) {
  char t[32];
  snprintf(t, sizeof t, "#_wc%u", dx_bookmark(D, a));
  return (uint16_t)str_id(t);
}

static int on_str(const char *t) {
  return strcmp(t, "0") && strcmp(t, "false") && strcmp(t, "off");
}
static int is_chg(const char *n) {
  return !strcmp(n, "w:ins") || !strcmp(n, "w:del") || !strcmp(n, "w:moveFrom") || !strcmp(n, "w:moveTo");
}
/* A drawing that stands at a place of its own, while it is read. */
typedef struct {
  Shape s;
  int on, axis, text, ln, sp;         /* text: 1 posOffset, 2 align */
} DBox;
static uint32_t dx_hex(Xml *x, uint32_t old) {
  char t[32];
  xml_attr(x, "val", t, sizeof t);
  return strlen(t) == 6 ? (uint32_t)strtoul(t, NULL, 16) : old;
}
static int dx_shape(Dx *D, Xml *x, DBox *b) {              /* 1: the tag has been dealt with */
  const char *n = x->name;
  char t[64];
  Shape *s = &b->s;
  (void)D;
  if (!strcmp(n, "wp:positionH") || !strcmp(n, "wp:positionV")) {
    int k;
    b->axis = n[11] == 'V';
    xml_attr(x, "relativeFrom", t, sizeof t);
    k = !strcmp(t, "page") ? REL_PAGE : !strcmp(t, "column") || !strcmp(t, "paragraph") || !strcmp(t, "character") || !strcmp(t, "line") ? REL_TEXT : REL_MARGIN;
    if (b->axis) s->vrel = (uint8_t)k;
    else s->hrel = (uint8_t)k;
  }
  else if (!strcmp(n, "wp:posOffset")) b->text = 1;
  else if (!strcmp(n, "wp:align")) b->text = 2;
  else if (!strcmp(n, "wp:extent")) {
    xml_attr(x, "cx", t, sizeof t);
    s->w = (float)CLAMP(atof(t) / 12700, 0, 5000);
    xml_attr(x, "cy", t, sizeof t);
    s->h = (float)CLAMP(atof(t) / 12700, 0, 5000);
  }
  else if (!strcmp(n, "wps:spPr") || !strcmp(n, "pic:spPr")) b->sp = 1;
  else if (b->sp && !strcmp(n, "a:xfrm")) s->up = (uint8_t)((xml_int(x, "flipV", 0) != 0) != (xml_int(x, "flipH", 0) != 0));
  else if (b->sp && !strcmp(n, "a:ln")) {
    b->ln = 1;
    s->line = 0;
    s->lw = (float)CLAMP(xml_int(x, "w", 9525), 0, 1270000) / 12700;
  }
  else if (b->sp && !strcmp(n, "a:noFill")) *(b->ln ? &s->line : &s->fill) = NO_COLOR;
  else if (b->sp && !strcmp(n, "a:srgbClr")) *(b->ln ? &s->line : &s->fill) = dx_hex(x, 0);
  else if (b->sp && !strcmp(n, "a:prstGeom")) {
    xml_attr(x, "prst", t, sizeof t);
    s->kind = !strcmp(t, "rect") ? SH_RECT : !strcmp(t, "roundRect") ? SH_ROUND : !strcmp(t, "ellipse") ? SH_OVAL : !strcmp(t, "line") || !strcmp(t, "straightConnector1") ? SH_LINE : SH_PLAIN;
  }
  else if (!strcmp(n, "wps:bodyPr")) {
    static const char *const e[] = { "lIns", "tIns", "rIns", "bIns" };
    for (int i = 0; i < 4; i++) s->in[i] = (float)CLAMP(xml_int(x, e[i], i & 1 ? 45720 : 91440), 0, 12700000) / 12700;
    xml_attr(x, "anchor", t, sizeof t);
    s->valign = !strcmp(t, "ctr") ? 1 : !strcmp(t, "b") ? 2 : 0;
  }
  else return 0;
  return 1;
}
static void dx_shape_end(DBox *b, const char *n) {
  if (!strcmp(n, "wp:posOffset") || !strcmp(n, "wp:align")) b->text = 0;
  else if (!strcmp(n, "a:ln")) b->ln = 0;
  else if (!strcmp(n, "wps:spPr") || !strcmp(n, "pic:spPr")) b->sp = 0;
}
static void dx_shape_text(Xml *x, DBox *b) {
  char t[32];
  size_t n = (size_t)(x->te - x->ts);
  if (n >= sizeof t) return;
  memcpy(t, x->ts, n);
  t[n] = 0;
  if (b->text == 1) *(b->axis ? &b->s.y : &b->s.x) = (float)CLAMP(atof(t) / 12700, -5000, 5000);
  else *(b->axis ? &b->s.val : &b->s.hal) = !strcmp(t, "left") || !strcmp(t, "top") || !strcmp(t, "inside") ? 1 : !strcmp(t, "center") ? 2 : 3;
}
static int dx_token(Para *p, const char *ins, uint32_t f) {               /* a field of a header; 0: not one that is worked out here */
  Buf b = {0};
  const char *q;
  int n;
  field_token(&b, ins);
  for (q = b.p; p && b.n && *q; q++) put_cp(p, (uint32_t)(unsigned char)*q, f);
  n = b.n > 0;
  free(b.p);
  return n;
}
static void rt_look(RTable *t, const struct DTbl *s) {
  int k;
  memcpy(t->edge, s->edge, sizeof t->edge);
  for (k = 0; k < 6; k++) if (edge_get(t->edge[k])->kind) t->borders = 1;
  t->margin = 1;
  for (k = 0; k < 4; k++) t->pad[k] = s->pad[k];
  t->align = s->align;
}
static void dx_body(Dx *D, const char *s, const char *end) {
  Xml x;
  char t[512];
  int e, i, depth = 0, skip = 0, itext = 0, instr = 0, numid = 0, inr = 0, inp = 0, fld = 0;
  Para *p = NULL;
  RPr pr, rr, mark;
  PPr pp;
  DStyle *ps = NULL;
  RTable tb;
  uint16_t link = 0, flink = 0, cmt = 0, chg = 0, pmark = 0, outer[8];
  int trpr = 0, nchg = 0;
  Buf ins = {0};
  float iw = 0, ih = 0;
  uint32_t bm = 0, fcache_a = 0, fcache_e = 0;
  int fdirty = 1, tcpr = 0, tblpr = 0, tin = 0, tcin = 0;
  struct DTbl tt;
  const DStyle *ts = NULL;
  int hide = 0;                                        /* within the old value of a page number */
  DBox box = {0};
  Doc *d = D->d;
  begin_doc(d);
  memset(&tb, 0, sizeof tb);
  memset(&x, 0, sizeof x);
  x.p = s;
  x.e = end;
  memset(&pr, 0, sizeof pr);
  memset(&rr, 0, sizeof rr);
  memset(&mark, 0, sizeof mark);
  memset(&pp, 0, sizeof pp);
  while ((e = xml_next(&x))) {
    const char *nm = x.name;
    if (skip) {
      if (e == X_OPEN) skip++;
      else if (e == X_CLOSE) skip--;
      continue;
    }
    if (e == X_OPEN) {
      if (!strcmp(nm, "mc:Fallback") || !strcmp(nm, "w:rPrChange") || !strcmp(nm, "w:pPrChange") || !strcmp(nm, "w:sectPrChange") || !strcmp(nm, "w:tblPrChange") || !strcmp(nm, "w:trPrChange") || !strcmp(nm, "w:tcPrChange") || !strcmp(nm, "w:tblGridChange") || !strcmp(nm, "w:pgBorders") || !strcmp(nm, "w:tblPrExChange") || !strcmp(nm, "m:oMath") || !strcmp(nm, "w:tblPrEx")) {
        if (nm[0] == 'm' && nm[1] == ':') lose(d, _("equations"));
        else if (!strcmp(nm, "w:pgBorders")) lose(d, _("page borders"));
        else if (nm[0] == 'w' && strcmp(nm, "w:tblPrEx")) lose(d, _("tracked formatting changes"));
        skip = 1;
        continue;
      }
      if (box.on && dx_shape(D, &x, &box)) continue;
      if (!strcmp(nm, "w:txbxContent")) {
        Xml y = x;
        int deep = 1, k;
        while (deep && (k = xml_next(&y))) if (!strcmp(y.name, nm)) deep += k == X_OPEN ? 1 : k == X_CLOSE ? -1 : 0;
        if (box.on && !box.s.text && D->nest < 3) {
          Doc *keep = D->d;
          int cap = D->cap;
          D->nest++;
          D->d = start();
          memcpy(D->d->s.st, d->s.st, sizeof d->s.st);
          D->cap = 0;
          dx_body(D, x.p, y.p);
          box.s.text = finish(D->d);
          D->d = keep;
          D->cap = cap;
          D->nest--;
        }
        else lose(d, _("text boxes"));
        x = y;
        continue;
      }
      if (is_chg(nm)) {
        int kd = !strcmp(nm, "w:del") || !strcmp(nm, "w:moveFrom") ? 'D' : 'I';
        char who[200], when[64];
        xml_attr(&x, "w:author", who, sizeof who);
        xml_attr(&x, "w:date", when, sizeof when);
        if (nm[2] == 'm') lose(d, _("moved text"));
        if (trpr) lose(d, _("tracked table rows"));
        else if (inp) {
          if (inr) pmark = (uint16_t)chg_join(pmark, chg_id(kd, who, when));
        }
        else {
          if (nchg < (int)(sizeof outer / sizeof *outer)) outer[nchg] = chg;
          nchg++;
          chg = (uint16_t)chg_join(chg, chg_id(kd, who, when));
          fdirty = 1;
        }
        continue;
      }
      if (!strcmp(nm, "w:trPr")) trpr = 1;
      else if (!strcmp(nm, "w:cellIns") || !strcmp(nm, "w:cellDel") || !strcmp(nm, "w:cellMerge")) lose(d, _("tracked table rows"));
      if (!strcmp(nm, "w:p")) {
        para_free(p);                                        /* one within another, in damaged files */
        p = para_new(d, ST_NORMAL);
        memset(&pp, 0, sizeof pp);
        numid = 0;
        ps = D->defst >= 0 ? &D->st[D->defst] : NULL;
        pr = D->defr;
        fdirty = 1;
        memset(&mark, 0, sizeof mark);
        if (ps) {
          ParaFmt dummy = p->pf;
          dx_resolve(D, ps, &pr, &dummy, 0);
        }
        if (bm) {
          p->bm = bm;
          bm = 0;
        }
        pmark = 0;
        rr = pr;
      } else if (!strcmp(nm, "w:pPr")) inp = 1;
      else if (!strcmp(nm, "w:rPr")) {
        inr = 1;
        if (!inp) {
          rr = pr;
          fdirty = 1;
        }
      }
      else if (inp && !strcmp(nm, "w:pStyle")) {
        DStyle *q;
        xml_attr(&x, "w:val", t, 64);
        if ((q = dx_style(D, t))) ps = q;
      }
      else if (inp && !inr && strcmp(nm, "w:sectPr") && !strcmp(nm, "w:numPr")) pp.set |= PS_LIST;
      else if (inr && !strcmp(nm, "w:rStyle")) {
        DStyle *q;
        xml_attr(&x, "w:val", t, 64);
        if (!inp && (q = dx_style(D, t))) {
          dx_resolve(D, q, &rr, NULL, 0);
          fdirty = 1;
        }
      }
      else if (inr && !inp) {
        dx_rpr(D, &x, &rr);
        fdirty = 1;
        if (!strcmp(nm, "w:vanish") && on_val(&x)) lose(d, _("hidden text"));
      }
      else if (inr && inp) dx_rpr(D, &x, &mark);
      else if (!strcmp(nm, "w:sectPr")) {
        if (inp) lose(d, _("page setup of each section"));
      }
      else if (!strcmp(nm, "w:pgSz")) {
        d->s.pg.w = xml_int(&x, "w:w", 11906);
        d->s.pg.h = xml_int(&x, "w:h", 16838);
        if (d->s.pg.w < 2000) d->s.pg.w = 2000;
        if (d->s.pg.h < 2000) d->s.pg.h = 2000;
        if (d->s.pg.w > 31680) d->s.pg.w = 31680;
        if (d->s.pg.h > 31680) d->s.pg.h = 31680;
      }
      else if (!strcmp(nm, "w:pgMar")) {
        D->margins = 1;
        PageSetup *g = &d->s.pg;
        g->l = abs(xml_int(&x, "w:left", 1701));
        g->r = abs(xml_int(&x, "w:right", 1701));
        g->t = abs(xml_int(&x, "w:top", 1701));
        g->b = abs(xml_int(&x, "w:bottom", 1701));
        g->hd = CLAMP(xml_int(&x, "w:header", 720), 0, 15000);
        g->fd = CLAMP(xml_int(&x, "w:footer", 720), 0, 15000);
        if (g->l + g->r > g->w - 1000) g->l = g->r = (g->w - 1000) / 2;
        if (g->t + g->b > g->h - 1000) g->t = g->b = (g->h - 1000) / 2;
      }
      else if (!strcmp(nm, "w:docGrid")) {
        xml_attr(&x, "w:type", t, 64);
        d->s.pg.grid = *t && strcmp(t, "default") ? CLAMP(xml_int(&x, "w:linePitch", 0), 0, 31680) : 0;
        d->s.pg.cspace = !strcmp(t, "linesAndChars") || !strcmp(t, "snapToChars") ? CLAMP(xml_int(&x, "w:charSpace", 0), -100000, 400000) : 0;
        if (!d->s.pg.cspace && (!strcmp(t, "linesAndChars") || !strcmp(t, "snapToChars"))) d->s.pg.cspace = 1;
      }
      else if (!strcmp(nm, "w:cols")) {
        PageSetup *g = &d->s.pg;
        if (inp) continue;
        g->cols = CLAMP(xml_int(&x, "w:num", 1), 1, 8);
        g->gap = CLAMP(xml_int(&x, "w:space", 720), 0, 2880);
        xml_attr(&x, "w:sep", t, 64);
        g->sep = *t && on_str(t);
        xml_attr(&x, "w:equalWidth", t, 64);
        if (g->cols > 1 && *t && !on_str(t)) lose(d, _("separate column widths"));
        while (g->cols > 1 && page_colw(g) < 900) g->cols--;
      }
      else if (!strcmp(nm, "w:titlePg")) d->s.pg.first = on_val(&x);
      else if (!strcmp(nm, "w:headerReference") || !strcmp(nm, "w:footerReference")) {
        char ty[32], id[64];
        const char *r;
        xml_attr(&x, "w:type", ty, 32);
        xml_attr(&x, "r:id", id, 64);
        if (strcmp(ty, "default") && strcmp(ty, "first")) lose(d, _("headers for even pages"));
        else if ((r = dx_rel(D, id))) snprintf(D->part[nm[2] == 'f'][*ty == 'f'], 64, "%s", r);
      }
      else if (inp) dx_ppr(D, &x, &pp, &numid);
      else if (!strcmp(nm, "w:r")) {
        rr = pr;
        fdirty = 1;
      }
      else if (!strcmp(nm, "w:t") || !strcmp(nm, "w:delText")) itext = 1;
      else if (!strcmp(nm, "w:instrText")) instr = 1;
      else if (D->hf && !strcmp(nm, "w:fldSimple")) {
        xml_attr(&x, "w:instr", t, sizeof t);
        hide = dx_token(p, t, fmt_id(&rr.f));
      }
      else if (p && (!strcmp(nm, "w:tab") || !strcmp(nm, "w:br") || !strcmp(nm, "w:cr") || !strcmp(nm, "w:noBreakHyphen"))) {
        CharFmt f = rr.f;
        f.cmt = cmt;
        f.chg = chg;
        uint32_t c = nm[2] == 't' ? '\t' : nm[2] == 'n' ? 0x2011 : '\n';
        if (!strcmp(nm, "w:br")) {
          xml_attr(&x, "w:type", t, 64);
          if (!strcmp(t, "page") && depth) continue;                 /* cells do not break pages */
          if (!strcmp(t, "page")) c = '\f';
          else if (!strcmp(t, "column")) c = '\n';
        }
        f.link = link ? link : flink;
        put_cp(p, c, fmt_id(&f));
      } else if (!strcmp(nm, "w:hyperlink")) {
        const char *r;
        xml_attr(&x, "r:id", t, 64);
        link = 0;
        if (*t && (r = dx_rel(D, t))) link = (uint16_t)str_id(r);
        else if (xml_attr(&x, "w:anchor", t, 80) && *t) link = dx_anchor(D, t);
      }
      else if (!strcmp(nm, "w:bookmarkStart")) {
        xml_attr(&x, "w:name", t, 80);
        if (*t && strcmp(t, "_GoBack")) {
          uint32_t b = dx_bookmark(D, t);
          if (p) {
            if (!p->bm) p->bm = b;
            else for (i = 0; i < D->nbm; i++) if (D->bm[i].bm == b) D->bm[i].bm = p->bm;
          }
          else bm = b;
        }
      }
      else if (!strcmp(nm, "w:fldChar")) {
        xml_attr(&x, "w:fldCharType", t, 64);
        if (!strcmp(t, "begin")) {
          if (!fld++) {
            ins.n = 0;
            buf_str(&ins, "");
          }
        }
        else if (D->hf && fld == 1 && !hide && dx_token(p, ins.p, fmt_id(&rr.f))) hide = strcmp(t, "end") != 0;
        else if (!strcmp(t, "separate") && fld == 1) {
          char *h = strstr(ins.p, "HYPERLINK"), *q, *z;
          if (h && (q = strchr(h, '"')) && (z = strchr(q + 1, '"'))) {
            *z = 0;
            flink = strstr(h, "\\l") && strstr(h, "\\l") < q ? dx_anchor(D, q + 1) : (uint16_t)str_id(q + 1);
          }
        } else if (!strcmp(t, "end")) {
          if (fld && !--fld) flink = 0;
          if (!fld) hide = 0;
        }
      } else if (!strcmp(nm, "w:footnoteReference") && p) {
        int id = xml_int(&x, "w:id", 0);
        for (i = 0; i < D->nfn; i++) if (D->fn[i].id == id) {
            CharFmt f = rr.f;
            f.cmt = cmt;
            f.chg = chg;
            f.kind = K_NOTE;
            f.obj = (uint16_t)note_add(D->fn[i].text);
            f.va = VA_SUPER;
            Ch c = { 0xFFFC, fmt_id(&f) };
            para_put(p, p->n, &c, 1);
          }
      } else if (!strcmp(nm, "w:endnoteReference")) lose(d, _("endnotes"));
      else if (!strcmp(nm, "w:commentRangeStart")) {
        if (D->non < 8) D->on[D->non++] = xml_int(&x, "w:id", -1);
        cmt = dx_open(D);
        fdirty = 1;
        for (i = 0; i < D->ncs && D->cs[i] != D->on[D->non - 1]; i++) {} if (i == D->ncs) {
          D->cs = xrealloc(D->cs, sizeof(int) * (size_t)(i + 1));
          D->cs[D->ncs++] = D->on[D->non - 1];
        }
      }
      else if (!strcmp(nm, "w:commentRangeEnd")) {
        int id = xml_int(&x, "w:id", -1), k;
        for (i = k = 0; i < D->non; i++) if (D->on[i] != id) D->on[k++] = D->on[i];
        D->non = k;
        cmt = dx_open(D);
        fdirty = 1;
      }
      else if (!strcmp(nm, "w:commentReference")) {                /* one without a range goes to the character before it */
        int id = xml_int(&x, "w:id", -1), k, was;
        for (i = 0; i < D->ncs && D->cs[i] != id; i++) {}
        for (k = 0; k < D->ncm && D->cm[k].id != id; k++) {}
        if (i == D->ncs && k < D->ncm) {
          was = p && p->n ? fmt_get(p->t[p->n - 1].f)->cmt : 1;
          if (was) lose(d, _("comments that belong to no text"));
          else {
            CharFmt f = *fmt_get(p->t[p->n - 1].f);
            f.cmt = (uint16_t)D->cm[k].str;
            p->t[p->n - 1].f = fmt_id(&f);
          }
        }
      }
      else if (!strcmp(nm, "wp:extent")) {
        iw = (float)xml_int(&x, "cx", 0);
        ih = (float)xml_int(&x, "cy", 0);
        char v[32];
        xml_attr(&x, "cx", v, 32);
        iw = (float)(atof(v) / 12700);
        xml_attr(&x, "cy", v, 32);
        ih = (float)(atof(v) / 12700);
        if (iw > 5000 || ih > 5000 || iw < 0 || ih < 0) iw = ih = 0;
      }
      else if (!strcmp(nm, "wp:anchor") && !box.on) {
        memset(&box, 0, sizeof box);
        box.on = 1;
        box.s.fill = box.s.line = NO_COLOR;
        box.s.lw = .75f;
        box.s.kind = SH_PLAIN;
        box.s.in[0] = box.s.in[2] = 7.2f;
        box.s.in[1] = box.s.in[3] = 3.6f;
        box.s.below = (uint8_t)(xml_int(&x, "behindDoc", 0) != 0);
        box.s.z = xml_int(&x, "relativeHeight", 0);
      }
      else if (!strcmp(nm, "c:chart") || !strcmp(nm, "dgm:relIds")) lose(d, _("charts/SmartArt"));
      else if (p && (!strcmp(nm, "a:blip") || !strcmp(nm, "v:imagedata"))) {
        const char *r;
        size_t len;
        unsigned char *im;
        int id = 0;
        xml_attr(&x, nm[0] == 'a' ? "r:embed" : "r:id", t, 64);
        if ((r = dx_rel(D, t)) && strlen(r) < 200) {
          char q[256];
          snprintf(q, sizeof q, r[0] == '/' ? "%s" : "word/%s", r[0] == '/' ? r + 1 : r);
          if ((im = zip_get(&D->z, q, &len))) {
            if (len < 0x7FFFFFFF) id = image_add(im, (int)len, iw, ih);
            free(im);
          }
        }
        if (id && box.on) box.s.image = id;
        else if (id) {
          CharFmt f = rr.f;
          f.cmt = cmt;
          f.chg = chg;
          f.kind = K_IMAGE;
          f.obj = (uint16_t)id;
          f.va = 0;
          f.link = 0;
          Ch c = { 0xFFFC, fmt_id(&f) };
          para_put(p, p->n, &c, 1);
        }
        else lose(d, _("pictures in unknown formats"));
        iw = ih = 0;
      } else if (!strcmp(nm, "w:tbl")) {
        if (!depth++) {
          memset(&tb, 0, sizeof tb);
          memset(&tt, 0, sizeof tt);
          for (ts = NULL, i = 0; i < D->nst; i++) if (D->st[i].chr == 2 && D->st[i].t.def) ts = &D->st[i];
          if (ts) dx_tblstyle(D, ts, &tt, 0);
        } else lose(d, _("nested tables"));
      }
      else if (depth == 1 && !strcmp(nm, "w:gridCol")) {
        if (tb.ngrid < MAX_TCOLS) tb.grid[tb.ngrid++] = xml_int(&x, "w:w", 0);
      }
      else if (depth == 1 && !strcmp(nm, "w:tr")) rt_row(&tb);
      else if (depth == 1 && !strcmp(nm, "w:tblHeader")) {
        if (tb.n == 1) tb.header = on_val(&x);
      }
      else if (depth == 1 && !strcmp(nm, "w:tc")) rt_cell(&tb);
      else if (!strcmp(nm, "w:tcPr")) tcpr = 1;
      else if (depth == 1 && trpr && !strcmp(nm, "w:cantSplit") && tb.n) tb.r[tb.n - 1].whole = on_val(&x);
      else if (depth == 1 && !strcmp(nm, "w:trHeight") && tb.n) {
        int v = CLAMP(xml_int(&x, "w:val", 0), 0, 31680);
        xml_attr(&x, "w:hRule", t, 64);
        tb.r[tb.n - 1].h = !strcmp(t, "exact") ? -v : v;
      }
      else if (depth == 1 && !strcmp(nm, "w:tblPr")) tblpr = 1;
      else if (depth == 1 && tblpr && !strcmp(nm, "w:tblStyle")) {
        const DStyle *q;
        xml_attr(&x, "w:val", t, 64);
        if ((q = dx_style(D, t))) {
          ts = q;
          memset(&tt, 0, sizeof tt);
          dx_tblstyle(D, q, &tt, 0);
        }
      }
      else if (depth == 1 && tblpr && !strcmp(nm, "w:tblInd")) {
        xml_attr(&x, "w:type", t, 64);
        if (!strcmp(t, "dxa")) tb.ind = xml_int(&x, "w:w", 0);
      }
      else if (depth == 1 && tblpr) dx_tblpr(&x, &tt, &tin);
      else if (depth == 1 && tcpr && tb.n && tb.r[tb.n - 1].n) {
        RCell *c = &tb.r[tb.n - 1].c[tb.r[tb.n - 1].n - 1];
        if (!strcmp(nm, "w:gridSpan")) {
          c->span = xml_int(&x, "w:val", 1);
          if (c->span < 1) c->span = 1;
          if (c->span > MAX_TCOLS) c->span = MAX_TCOLS;
        }
        else if (!strcmp(nm, "w:tcW")) {
          xml_attr(&x, "w:type", t, 64);
          c->w = !strcmp(t, "dxa") ? CLAMP(xml_int(&x, "w:w", 0), 0, 31680) : 0;
        }
        else if (!strcmp(nm, "w:vMerge")) {
          xml_attr(&x, "w:val", t, 64);
          c->vm = !strcmp(t, "restart") ? 1 : 2;
        }
        else if (!strcmp(nm, "w:shd")) {
          c->shade = dx_shade(&x);
        }
        else if (!strcmp(nm, "w:vAlign")) {
          xml_attr(&x, "w:val", t, 64);
          c->valign = !strcmp(t, "center") ? 1 : !strcmp(t, "bottom") ? 2 : 0;
        }
        else if (!strcmp(nm, "w:tcBorders")) tcin = 1;
        else if (!strcmp(nm, "w:tcMar")) tcin = 2;
        else if (tcin && (i = dx_side(nm)) >= 0 && i < 4) {
          if (tcin == 1) c->edge[i] = (uint16_t)dx_edge(&x);
          else {
            c->pad[i] = (int16_t)CLAMP(xml_int(&x, "w:w", 0), 0, 1440);
            c->pads |= (uint8_t)(1 << i);
          }
        }
      }
    } else if (e == X_CLOSE) {
      if (!strcmp(nm, "w:pPr") && p) {
        inp = 0;
        ParaFmt base = p->pf;
        int m = ps ? ps->map : -1, up = 0;
        DStyle *q = ps;
        while (q && m < 0 && up++ < 12) {
          q = *q->based ? dx_style(D, q->based) : NULL;  /* an unknown style counts as its nearest known ancestor */
          m = q ? q->map : -1;
        }
        if (m < 0) m = ST_NORMAL;
        base = (ParaFmt) {
          0
        };
        base.line = 240;
        ppr_over(&base, &D->defp);
        pr = D->defr;
        if (depth && ts) dx_resolve(D, ts, &pr, &base, 0);          /* the style of a table comes before the one of its text */
        if (ps) dx_resolve(D, ps, &pr, &base, 0);
        if (pp.set & PS_LIST) dx_list(D, &pp, numid);
        ppr_over(&base, &pp);
        base.style = (uint8_t)m;
        if (base.first < -base.left && base.left >= 0) base.first = -base.left;
        p->pf = base;
        RPr mk = pr;
        rpr_over(&mk, &mark);
        CharFmt f = mk.f;
        p->ef = fmt_id(&f);
        rr = pr;
        fdirty = 1;
      } else if (!strcmp(nm, "w:rPr")) inr = 0;
      else if (!strcmp(nm, "w:t") || !strcmp(nm, "w:delText")) itext = 0;
      else if (!strcmp(nm, "w:trPr")) trpr = 0;
      else if (is_chg(nm)) {
        if (!inp && !trpr && nchg) {
          nchg--;
          chg = nchg < (int)(sizeof outer / sizeof *outer) ? outer[nchg] : 0;
          fdirty = 1;
        }
      }
      else if (box.on && !strcmp(nm, "wp:anchor")) {
        CharFmt f = rr.f;
        int id;
        f.kind = K_SHAPE;
        f.va = 0;
        f.link = 0;
        f.cmt = cmt;
        f.chg = chg;
        if (!box.s.image && !box.s.text && box.s.kind == SH_PLAIN) lose(d, _("some shapes"));
        else if (p && (id = shape_add(&box.s))) {
          f.obj = (uint16_t)id;
          Ch c = { 0xFFFC, fmt_id(&f) };
          para_put(p, p->n, &c, 1);
          box.s.text = NULL;
        }
        doc_free(box.s.text);
        box.on = 0;
      }
      else if (box.on) dx_shape_end(&box, nm);
      else if (!strcmp(nm, "w:instrText")) instr = 0;
      else if (!strcmp(nm, "w:fldSimple")) hide = 0;
      else if (!strcmp(nm, "w:hyperlink")) link = 0;
      else if (!strcmp(nm, "w:p") && p) {
        p->mark = pmark;
        if (depth && tb.n && tb.r[tb.n - 1].n) rc_add(&tb.r[tb.n - 1].c[tb.r[tb.n - 1].n - 1], p);
        else push_para(d, p, &D->cap);
        p = NULL;
      } else if (!strcmp(nm, "w:tcPr")) tcpr = tcin = 0;
      else if (!strcmp(nm, "w:tcBorders") || !strcmp(nm, "w:tcMar")) tcin = 0;
      else if (!strcmp(nm, "w:tblBorders") || !strcmp(nm, "w:tblCellMar")) tin = 0;
      else if (!strcmp(nm, "w:tblPr")) tblpr = 0;
      else if (!strcmp(nm, "w:tbl") && depth && !--depth) {
        rt_look(&tb, &tt);
        rt_widths(&tb), rt_done(d, &tb, &D->cap);
      }
    } else if (box.on && box.text) {
      dx_shape_text(&x, &box);
    } else if (itext && p && !hide) {
      const char *q = x.ts;
      if (fdirty) {
        CharFmt f = rr.f;
        f.cmt = cmt;
        f.chg = chg;
        f.link = link ? link : flink;
        fcache_a = fmt_id(&f);
        if (rr.ea) f.font = rr.ea;
        fcache_e = fmt_id(&f);
        fdirty = 0;
      }
      if ((link ? link : flink) != fmt_get(fcache_a)->link) {
        CharFmt f = rr.f;
        f.cmt = cmt;
        f.chg = chg;
        f.link = link ? link : flink;
        fcache_a = fmt_id(&f);
        if (rr.ea) f.font = rr.ea;
        fcache_e = fmt_id(&f);
      }
      while (q < x.te) {
        uint32_t c = (uint32_t)next_cp(&q, x.te);
        if (c == '\n') c = ' ';
        if (c != 0xFFFC) put_cp(p, c, is_cjk(c) || (rr.hint == 2 && c >= 0x2010 && c < 0x2700) ? fcache_e : fcache_a);
      }
    } else if (instr) add_text(&ins, &x);
  }
  if (p) para_free(p);
  if (depth) {
    rt_look(&tb, &tt);
    rt_widths(&tb), rt_done(d, &tb, &D->cap);
  }
  free(ins.p);
  doc_free(box.s.text);
}
Doc *docx_read(const unsigned char *data, size_t size) {
  Dx D;
  char *s, t[512];
  int e, i;
  size_t n;
  memset(&D, 0, sizeof D);
  D.z.p = data;
  D.z.n = size;
  if (!(s = (char *)zip_get(&D.z, "word/document.xml", &n))) return NULL;
  Doc *d = D.d = start();
  D.defr.f.color = D.defr.f.hilite = NO_COLOR;
  D.defr.f.hps = 20;
  D.defr.f.kern = 2;
  D.defr.f.font = (uint16_t)str_id("Times New Roman");
  D.defr.ea = 0;
  D.defp.f.line = 240;
  D.defp.set = PS_LINE;
  dx_themes(&D);
  dx_fonts(&D);
  dx_numbering(&D);
  dx_styles(&D);
  dx_notes(&D);
  dx_comments(&D);
  dx_rels(&D, "word/_rels/document.xml.rels");
  dx_body(&D, s, s + n);
  free(s);
  d->s.pg.noea = !D.defr.ea && (D.nofont || (D.defst >= 0 && !(D.st[D.defst].r.set & R_EA)));
  if (!D.margins) d->s.pg.l = d->s.pg.r = d->s.pg.t = d->s.pg.b = 1440;
  {
    Xml c;
    char *q = dx_part(&D, "word/settings.xml", &c);
    d->s.pg.outdent = 1;
    if (q) {
      while ((e = xml_next(&c))) if (e == X_OPEN) {
          if (!strcmp(c.name, "w:trackRevisions")) d->track = on_val(&c);
          else if (!strcmp(c.name, "w:defaultTabStop")) {
            d->s.pg.tab = CLAMP(xml_int(&c, "w:val", 720), 0, 31680);
            if (d->s.pg.tab == 720) d->s.pg.tab = 0;                 /* the usual one */
          }
          else if (!strcmp(c.name, "w:balanceSingleByteDoubleByteWidth")) d->s.pg.bal = on_val(&c);
          else if (!strcmp(c.name, "w:splitPgBreakAndParaMark")) d->s.pg.brkmark = on_val(&c);
          else if (!strcmp(c.name, "w:doNotUseHTMLParagraphAutoSpacing")) d->s.pg.addsp = on_val(&c);
          else if (!strcmp(c.name, "w:characterSpacingControl")) {
            xml_attr(&c, "w:val", t, 64);
            d->s.pg.press = !strncmp(t, "compress", 8);
          }
          else if (!strcmp(c.name, "w:compatSetting")) {
            xml_attr(&c, "w:name", t, 64);
            if (!strcmp(t, "compatibilityMode")) d->s.pg.outdent = xml_int(&c, "w:val", 12) < 15;
          }
        }
      free(q);
    }
  }
  for (i = 0; i < 2; i++) {
    const char *q = D.part[i][0];
    if (*q) {
      char nm[96];
      int al = AL_LEFT;
      snprintf(nm, sizeof nm, q[0] == '/' ? "%s" : "word/%s", q[0] == '/' ? q + 1 : q);
      char *h = dx_simple(&D, nm, &al, i ? NULL : &d->s.pg.hh, i ? &d->s.ffmt : &d->s.hfmt);
      if (i) {
        d->s.ftr = str_id(h);
        d->s.fal = (uint8_t)al;
      }
      else {
        d->s.hdr = str_id(h);
        d->s.hal = (uint8_t)al;
      }
      free(h);
    }
  }
  for (i = 0; i < 4; i++) {
    const char *q = D.part[i >> 1][i & 1];
    char nm[96], rel[120];
    Shape z;
    if (!*q || (i & 1 && !d->s.pg.first)) continue;
    snprintf(nm, sizeof nm, q[0] == '/' ? "%s" : "word/%s", q[0] == '/' ? q + 1 : q);
    const char *base = strrchr(nm, '/');
    if (!base) continue;
    snprintf(rel, sizeof rel, "%.*s/_rels/%s.rels", (int)(base - nm), nm, base + 1);
    if (!(s = (char *)zip_get(&D.z, nm, &n))) continue;
    dx_rels(&D, rel);
    memset(&z, 0, sizeof z);
    z.fill = z.line = NO_COLOR;
    z.kind = SH_PLAIN;
    D.d = start();
    memcpy(D.d->s.st, d->s.st, sizeof d->s.st);
    D.d->s.pg.first = 0;
    D.cap = 0;
    D.hf = 1;
    dx_body(&D, s, s + n);
    z.text = finish(D.d);
    if (*z.text->lost) lose(d, _("parts of the header/footer"));
    D.d = d;
    D.hf = 0;
    free(s);
    d->s.hbox[i >> 1][i & 1] = shape_add(&z);
  }
  {
    Xml c;
    char *q = dx_part(&D, "docProps/core.xml", &c);
    int in = 0;
    Buf b = {0};
    if (q) {
      while ((e = xml_next(&c))) if (e == X_TEXT) {
          if (in) add_text(&b, &c);
        }
        else in = e == X_OPEN && !strcmp(c.name, "dc:title");
      if (b.n) d->s.title = str_id(b.p);
      free(b.p);
      free(q);
    }
  }
  for (i = 0; i < D.nfn; i++) free(D.fn[i].text);
  free(D.fn);
  free(D.st);
  free(D.abs);
  free(D.num);
  free(D.rel);
  free(D.bm);
  free(D.cm);
  free(D.cs);
  return finish(d);
}
static void w_edge(Buf *b, const char *side, int id);

/* ── DOCX: writing ─────────────────────────────────────────────────── */
typedef struct {
  const Doc *d;
  Buf b, rel, notes, media;
  ZipW z;
  int nrel, nnote, nimg;
  int *img, nimgs;
  int *links, nlinks;
  Buf cmts;
  int cmt, ncmt, nchg;
  int hf;                             /* a header: {page} becomes a field */
  int numoff, nummax;                 /* the lists of a text box get numbers of their own */
  struct {
    int num, lab[9], left[9], first[9];
  } *lst;                             /* the lists with a look of their own */
  int nlst;
} Dw;
static void w_rpr_(Buf *b, const CharFmt *f, const CharFmt *base, int noea) {  /* base NULL: everything; noea: no font for Japanese */
#define DIFF(m) (!base || f->m != base->m)
  if (DIFF(font)) {
    const char *n = str_get(f->font);
    buf_str(b, "<w:rFonts w:ascii=\"");
    esc(b, n);
    buf_str(b, "\" w:hAnsi=\"");
    esc(b, n);
    if (!noea) {
      buf_str(b, "\" w:eastAsia=\"");
      esc(b, n);
    }
    buf_str(b, "\" w:cs=\"");
    esc(b, n);
    buf_str(b, "\"/>");
  }
  if (base ? f->b != base->b : f->b) buf_fmt(b, "<w:b w:val=\"%d\"/>", f->b);
  if (base ? f->i != base->i : f->i) buf_fmt(b, "<w:i w:val=\"%d\"/>", f->i);
  if (base ? f->s != base->s : f->s) buf_fmt(b, "<w:strike w:val=\"%d\"/>", f->s);
  if (base ? f->color != base->color : f->color != NO_COLOR) {
    if (f->color == NO_COLOR) buf_str(b, "<w:color w:val=\"auto\"/>");
    else buf_fmt(b, "<w:color w:val=\"%06X\"/>", f->color);
  }
  if (DIFF(sp) && (base || f->sp)) buf_fmt(b, "<w:spacing w:val=\"%d\"/>", f->sp);
  if (DIFF(sc) && (base || f->sc)) buf_fmt(b, "<w:w w:val=\"%d\"/>", f->sc ? f->sc : 100);
  if (DIFF(kern) && (base || f->kern)) buf_fmt(b, "<w:kern w:val=\"%d\"/>", f->kern);
  if (DIFF(hps)) buf_fmt(b, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", f->hps, f->hps);
  if (base ? f->u != base->u : f->u) buf_fmt(b, "<w:u w:val=\"%s\"/>", f->u == U_NONE ? "none" : f->u == U_DOUBLE ? "double" : f->u == U_DOTTED ? "dotted" : "single");
  if (base ? f->bdr != base->bdr : f->bdr) w_edge(b, "bdr", f->bdr ? f->bdr : edge_id(&(Edge) {
    .color = NO_COLOR
  }));
  if (base ? f->hilite != base->hilite : f->hilite != NO_COLOR) {
    if (f->hilite == NO_COLOR) buf_str(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>");
    else buf_fmt(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", f->hilite);
  }
  if (base ? f->va != base->va : f->va) buf_fmt(b, "<w:vertAlign w:val=\"%s\"/>", f->va == VA_SUPER ? "superscript" : f->va == VA_SUB ? "subscript" : "baseline");
#undef DIFF
}
static void w_rpr(Buf *b, const CharFmt *f, const CharFmt *base) {
  w_rpr_(b, f, base, 0);
}
static void w_edge(Buf *b, const char *side, int id) {
  static const char *const nm[ED_KINDS] = { "nil", "single", "double", "triple", "dotted", "dashed", "dashSmallGap", "dotDash", "dotDotDash", "thinThickSmallGap", "thickThinSmallGap" };
  const Edge *e = edge_get(id);
  if (!id) return;
  buf_fmt(b, "<w:%s w:val=\"%s\" w:sz=\"%d\" w:space=\"%d\"", side, !e->kind && e->space ? "none" : nm[e->kind], e->sz, e->space);
  if (e->color == NO_COLOR) buf_str(b, " w:color=\"auto\"/>");
  else buf_fmt(b, " w:color=\"%06X\"/>", e->color);
}
static const char *const side_name[6] = { "top", "left", "bottom", "right", "insideH", "insideV" };
static const char *const jc_name[4] = { "left", "center", "right", "both" };
static void w_ppr(Buf *b, const ParaFmt *f, const ParaFmt *base) {            /* in the order the schema wants */
  int i;
  if (base ? f->keep != base->keep : f->keep) buf_fmt(b, "<w:keepNext w:val=\"%d\"/>", f->keep);
  if (f->frame) buf_fmt(b, "<w:framePr w:wrap=\"auto\" w:vAnchor=\"text\" w:hAnchor=\"margin\" w:xAlign=\"%s\" w:y=\"1\"/>", f->frame == 2 ? "center" : f->frame == 3 ? "right" : "left");
  if (base ? f->split != base->split : f->split) buf_fmt(b, "<w:widowControl w:val=\"%d\"/>", !f->split);
  if (f->pgbrk) buf_str(b, "<w:pageBreakBefore/>");
  if (f->list) buf_fmt(b, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", f->lvl, f->list == LS_BULLET && !f->lab ? 1 : f->num + 1);
  if (memcmp(f->edge, base ? base->edge : (const uint16_t[5]) {0}, sizeof f->edge)) {
    buf_str(b, "<w:pBdr>");
    for (i = 0; i < 5; i++) if (f->edge[i]) w_edge(b, i < 4 ? side_name[i] : "between", f->edge[i]);
      else if (base && base->edge[i]) buf_fmt(b, "<w:%s w:val=\"nil\"/>", i < 4 ? side_name[i] : "between");
    buf_str(b, "</w:pBdr>");
  }
  if (base ? f->shd != base->shd : f->shd) {
    if (f->shd) buf_fmt(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", f->shd - 1);
    else buf_str(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>");
  }
  if ((f->ntab || (base && base->ntab)) && (!base || f->ntab != base->ntab || memcmp(f->tab, base->tab, sizeof f->tab))) {
    buf_str(b, "<w:tabs>");
    for (i = 0; base && i < base->ntab; i++) {
      int k;
      for (k = 0; k < f->ntab && f->tab[k].pos != base->tab[i].pos; k++) {}
      if (k == f->ntab) buf_fmt(b, "<w:tab w:val=\"clear\" w:pos=\"%d\"/>", base->tab[i].pos);
    }
    for (i = 0; i < f->ntab; i++) buf_fmt(b, "<w:tab w:val=\"%s\"%s w:pos=\"%d\"/>", f->tab[i].kind == TAB_RIGHT ? "right" : f->tab[i].kind == TAB_CENTER ? "center" : "left", f->tab[i].leader ? " w:leader=\"dot\"" : "", f->tab[i].pos);
    buf_str(b, "</w:tabs>");
  }
  int kin = f->nokin ^ (base ? base->nokin : 0);
  if (kin & 1) buf_fmt(b, "<w:kinsoku w:val=\"%d\"/>", !(f->nokin & 1));
  if (kin & 2) buf_fmt(b, "<w:overflowPunct w:val=\"%d\"/>", !(f->nokin & 2));
  if (base ? f->noauto != base->noauto : f->noauto) buf_fmt(b, "<w:autoSpaceDE w:val=\"%d\"/><w:autoSpaceDN w:val=\"%d\"/>", !f->noauto, !f->noauto);
  if (base ? f->nosnap != base->nosnap : f->nosnap) buf_fmt(b, "<w:snapToGrid w:val=\"%d\"/>", !f->nosnap);
  if (!base || f->before != base->before || f->after != base->after || f->line != base->line || f->rule != base->rule) buf_fmt(b, "<w:spacing w:before=\"%d\" w:after=\"%d\" w:line=\"%d\" w:lineRule=\"%s\"/>", f->before, f->after, f->line, f->rule == LINE_EXACT ? "exact" : f->rule ? "atLeast" : "auto");
  if (!base || f->list || f->left != base->left || f->first != base->first || f->right != base->right) buf_fmt(b, "<w:ind w:left=\"%d\" w:right=\"%d\" w:%s=\"%d\"/>", f->left, f->right, f->first < 0 ? "hanging" : "firstLine", abs(f->first));
  if (base ? f->ctx != base->ctx : f->ctx) buf_fmt(b, "<w:contextualSpacing w:val=\"%d\"/>", f->ctx);
  if (!base || f->align != base->align) buf_fmt(b, "<w:jc w:val=\"%s\"/>", jc_name[f->align & 3]);
}
static void w_text(Buf *b, const Para *p, int i, int e, int del) {
  int open = 0;
  const char *end = del ? "</w:delText>" : "</w:t>";
  for (; i < e; i++) {
    uint32_t c = p->t[i].c;
    int sp = c == '\t' || c == '\n' || c == '\f';
    if (sp) {
      if (open) buf_str(b, end);
      open = 0;
      buf_str(b, c == '\t' ? "<w:tab/>" : c == '\n' ? "<w:br/>" : "<w:br w:type=\"page\"/>");
      continue;
    }
    if (!open) {
      buf_str(b, del ? "<w:delText xml:space=\"preserve\">" : "<w:t xml:space=\"preserve\">");
      open = 1;
    }
    esc_cp(b, c);
  }
  if (open) buf_str(b, end);
}
static void w_note_text(Buf *b, const char *s) {
  buf_str(b, "<w:p><w:pPr><w:spacing w:after=\"0\"/></w:pPr><w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr><w:footnoteRef/></w:r><w:r><w:rPr><w:sz w:val=\"18\"/></w:rPr><w:t xml:space=\"preserve\"> ");
  for (; *s; s++) if (*s == '\n') buf_str(b, "</w:t><w:br/><w:t xml:space=\"preserve\">");
    else {
      char t[2] = { *s, 0 };
      esc(b, t);
    }
  buf_str(b, "</w:t></w:r></w:p>");
}
static const char *w_chg(Dw *w, int id, const char *end) {     /* returns the closing tag */
  char who[256], when[80];
  int del = chg_kind(id) == 'D', in = chg_origin(id);
  if (in) w_chg(w, in, end);                                                /* the insertion goes around the deletion */
  chg_parts(id, who, sizeof who, when, sizeof when);
  buf_fmt(&w->b, "<w:%s w:id=\"%d\" w:author=\"", del ? "del" : "ins", 900000 + w->nchg++);
  esc(&w->b, who);
  if (*when) {
    buf_str(&w->b, "\" w:date=\"");
    esc(&w->b, when);
  }
  buf_fmt(&w->b, "\"%s", end);
  return in ? "</w:del></w:ins>" : del ? "</w:del>" : "</w:ins>";
}
static void w_cmt(Dw *w, int c) {
  char who[200], when[64];
  const char *s;
  if (c == w->cmt) return;
  if (w->cmt) buf_fmt(&w->b, "<w:commentRangeEnd w:id=\"%d\"/><w:r><w:commentReference w:id=\"%d\"/></w:r>", w->ncmt - 1, w->ncmt - 1);
  if ((w->cmt = c)) {
    buf_fmt(&w->b, "<w:commentRangeStart w:id=\"%d\"/>", w->ncmt);
    comment_parts(c, who, sizeof who, when, sizeof when, &s);
    buf_fmt(&w->cmts, "<w:comment w:id=\"%d\" w:author=\"", w->ncmt++);
    esc(&w->cmts, who);
    if (*when) {
      buf_str(&w->cmts, "\" w:date=\"");
      esc(&w->cmts, when);
    }
    buf_str(&w->cmts, "\"><w:p><w:r><w:t xml:space=\"preserve\">");
    for (; *s; s++) if (*s == '\n') buf_str(&w->cmts, "</w:t></w:r></w:p><w:p><w:r><w:t xml:space=\"preserve\">");
      else {
        char t[2] = { *s, 0 };
        esc(&w->cmts, t);
      }
    buf_str(&w->cmts, "</w:t></w:r></w:p></w:comment>");
  }
}
static int w_image(Dw *w, const Image *im) {                /* the id of its relation */
  int k;
  char nm[64];
  for (k = 0; k < w->nimgs && w->img[k * 2] != im->src; k++) {}
  if (k == w->nimgs) {
    w->img = xrealloc(w->img, sizeof(int) * 2 * (size_t)(k + 1));
    w->img[k * 2] = im->src;
    w->img[k * 2 + 1] = ++w->nrel;
    w->nimgs++;
    snprintf(nm, sizeof nm, "word/media/image%d.%s", im->src, im->ext);
    zip_add(&w->z, nm, im->data, (size_t)im->len, 0);
    buf_fmt(&w->rel, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"media/image%d.%s\"/>", w->nrel, im->src, im->ext);
  }
  return w->img[k * 2 + 1];
}
static void w_para(Dw *w, const Para *p);
static int w_table(Dw *w, int i);
static void w_shape(Dw *w, const Shape *s) {
  static const char *const geo[] = { "rect", "roundRect", "ellipse", "line", "rect" }, *const at[] = { "margin", "page", "column", "paragraph" };
  static const char *const ha[] = { "", "left", "center", "right" }, *const va[] = { "", "top", "center", "bottom" };
  Buf *b = &w->b;
  long cx = (long)(s->w * 12700), cy = (long)(s->h * 12700);
  const Image *im = s->image ? image_get(s->image) : NULL;
  int i, id = ++w->nimg;
  buf_fmt(b, "%s<w:drawing><wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\" relativeHeight=\"%d\" behindDoc=\"%d\" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/><wp:positionH relativeFrom=\"%s\">", im ? "" : "<mc:AlternateContent><mc:Choice Requires=\"wps\">", s->z, s->below, at[s->hrel]);
  if (s->hal) buf_fmt(b, "<wp:align>%s</wp:align>", ha[s->hal]);
  else buf_fmt(b, "<wp:posOffset>%ld</wp:posOffset>", (long)(s->x * 12700));
  buf_fmt(b, "</wp:positionH><wp:positionV relativeFrom=\"%s\">", at[s->vrel == REL_TEXT ? 3 : s->vrel]);
  if (s->val) buf_fmt(b, "<wp:align>%s</wp:align>", va[s->val]);
  else buf_fmt(b, "<wp:posOffset>%ld</wp:posOffset>", (long)(s->y * 12700));
  buf_fmt(b, "</wp:positionV><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:wrapNone/><wp:docPr id=\"%d\" name=\"Shape %d\"/><a:graphic>", cx, cy, id, id);
  if (im) buf_fmt(b, "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"image%d\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr>", id, im->src, w_image(w, im));
  else buf_fmt(b, "<a:graphicData uri=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"><wps:wsp><wps:cNvSpPr%s/><wps:spPr>", s->text ? " txBox=\"1\"" : "");
  buf_fmt(b, "<a:xfrm%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>", s->up ? " flipV=\"1\"" : "", cx, cy, geo[s->kind]);
  if (s->fill == NO_COLOR || s->kind == SH_PLAIN) buf_str(b, "<a:noFill/>");
  else buf_fmt(b, "<a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill>", s->fill);
  if (s->line == NO_COLOR || s->kind == SH_PLAIN) buf_str(b, "<a:ln><a:noFill/></a:ln>");
  else buf_fmt(b, "<a:ln w=\"%ld\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:ln>", (long)(s->lw * 12700), s->line);
  if (im) buf_str(b, "</pic:spPr></pic:pic>");
  else {
    buf_str(b, "</wps:spPr>");
    if (s->text) {
      const Doc *d = w->d, *t = s->text;
      int cmt = w->cmt, off = w->numoff;
      w->d = t;
      w->cmt = 0;
      w->numoff = w->nummax;
      for (i = 0; i < t->s.n; i++) if (t->s.p[i]->pf.list == LS_NUMBER && w->numoff + t->s.p[i]->pf.num > w->nummax) w->nummax = w->numoff + t->s.p[i]->pf.num;
      buf_str(b, "<wps:txbx><w:txbxContent>");
      for (i = 0; i < t->s.n;) if (t->s.p[i]->tbl) i = w_table(w, i);
        else w_para(w, t->s.p[i++]);
      if (t->s.n && t->s.p[t->s.n - 1]->tbl) buf_str(b, "<w:p/>");
      buf_str(b, "</w:txbxContent></wps:txbx>");
      w->d = d;
      w->cmt = cmt;
      w->numoff = off;
    }
    buf_str(b, "<wps:bodyPr");
    for (i = 0; i < 4; i++) buf_fmt(b, " %cIns=\"%ld\"", "ltrb"[i], (long)(s->in[i] * 12700));
    buf_fmt(b, " anchor=\"%s\"/></wps:wsp>", s->valign == 1 ? "ctr" : s->valign ? "b" : "t");
  }
  buf_fmt(b, "</a:graphicData></a:graphic></wp:anchor></w:drawing>%s", im ? "" : "</mc:Choice></mc:AlternateContent>");
}
enum { LST_BASE = 30000 };             /* the ids of the lists with a look of their own */
static void w_para(Dw *w, const Para *p) {
  const Doc *d = w->d;
  const Style *st = &d->s.st[p->pf.style];
  int i = 0, e, k;
  Buf *b = &w->b;
  buf_str(b, "<w:p><w:pPr>");
  if (p->pf.style) buf_fmt(b, "<w:pStyle w:val=\"%s\"/>", style_docx[p->pf.style][0]);
  ParaFmt pf = p->pf;
  if (pf.list == LS_NUMBER) pf.num = (uint16_t)(pf.num + w->numoff);
  if (pf.list && pf.lab) {
    int v = pf.lvl > 8 ? 8 : pf.lvl, num = pf.list == LS_BULLET ? -1 : pf.num;
    for (k = 0; k < w->nlst && (w->lst[k].num != num || (w->lst[k].lab[v] && w->lst[k].lab[v] != pf.lab)); k++) {}
    if (k == w->nlst) {
      w->lst = xrealloc(w->lst, sizeof *w->lst * (size_t)(k + 1));
      memset(&w->lst[w->nlst++], 0, sizeof *w->lst);
      w->lst[k].num = num;
    }
    if (!w->lst[k].lab[v]) {
      w->lst[k].lab[v] = pf.lab;
      w->lst[k].left[v] = pf.left;
      w->lst[k].first[v] = pf.first;
    }
    pf.num = (uint16_t)(LST_BASE + k - 1);
  }
  w_ppr(b, &pf, &st->pf);
  buf_str(b, "<w:rPr>");
  if (p->mark) w_chg(w, p->mark, "/>");
  w_rpr(b, fmt_get(p->ef), &st->cf);
  buf_str(b, "</w:rPr></w:pPr>");
  if (p->bm) buf_fmt(b, "<w:bookmarkStart w:id=\"%u\" w:name=\"_wc%u\"/>", p->bm, p->bm);
  int link = 0;
  while (i < p->n) {
    const CharFmt *f = fmt_get(p->t[i].f);
    CharFmt g = *f;
    for (e = i + 1; e < p->n && p->t[e].f == p->t[i].f && f->kind == K_TEXT; e++) {}
    if (f->cmt != w->cmt && link) {
      buf_str(b, "</w:hyperlink>");
      link = 0;
    }
    w_cmt(w, f->cmt);
    if (f->link != link) {
      if (link) buf_str(b, "</w:hyperlink>");
      if ((link = f->link)) {
        const char *u = str_get(link);
        if (*u == '#') {
          buf_str(b, "<w:hyperlink w:anchor=\"");
          esc(b, u + 1);
          buf_str(b, "\" w:history=\"1\">");
        }
        else {
          buf_fmt(&w->rel, "<Relationship Id=\"rId%d\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink\" Target=\"", ++w->nrel);
          esc(&w->rel, u);
          buf_str(&w->rel, "\" TargetMode=\"External\"/>");
          buf_fmt(b, "<w:hyperlink r:id=\"rId%d\" w:history=\"1\">", w->nrel);
        }
      }
    }
    const char *cend = f->chg ? w_chg(w, f->chg, ">") : "";
    buf_str(b, "<w:r><w:rPr>");
    g.kind = 0;
    g.obj = 0;
    w_rpr(b, &g, &st->cf);
    buf_str(b, "</w:rPr>");
    if (f->kind == K_NOTE) {
      Note *n = note_get(f->obj);
      int id = ++w->nnote;
      buf_fmt(b, "<w:footnoteReference w:id=\"%d\"/>", id);
      buf_fmt(&w->notes, "<w:footnote w:id=\"%d\">", id);
      w_note_text(&w->notes, n ? n->text : "");
      buf_str(&w->notes, "</w:footnote>");
    }
    else if (f->kind == K_SHAPE) {
      if (shape_get(f->obj)) w_shape(w, shape_get(f->obj));
    }
    else if (f->kind == K_IMAGE) {
      Image *im = image_get(f->obj);
      long cx, cy;
      if (im) {
        k = w_image(w, im);
        cx = (long)(im->w * 12700);
        cy = (long)(im->h * 12700);
        w->nimg++;
        buf_fmt(b, "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"image%d\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>", cx, cy, w->nimg, w->nimg, w->nimg, im->src, k);
        buf_fmt(b, "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing>", cx, cy);
      }
    } else if (w->hf) {
      static const char *const tk[4][2] = { {"{page}", "PAGE"}, {"{pages}", "NUMPAGES"}, {"{title}", "TITLE"}, {"{date}", "DATE"} };
      int from = i, j, v;
      for (j = i; j < e; j++) for (v = 0; v < 4; v++) {
          int n = (int)strlen(tk[v][0]), a = 0;
          while (a < n && j + a < e && p->t[j + a].c == (uint32_t)tk[v][0][a]) a++;
          if (a < n) continue;
          if (j > from) w_text(b, p, from, j, 0);
          buf_fmt(b, "</w:r><w:fldSimple w:instr=\" %s \"><w:r><w:rPr>", tk[v][1]);
          w_rpr(b, &g, &st->cf);
          buf_str(b, "</w:rPr><w:t>1</w:t></w:r></w:fldSimple><w:r><w:rPr>");
          w_rpr(b, &g, &st->cf);
          buf_str(b, "</w:rPr>");
          j += n - 1;
          from = j + 1;
          break;
        }
      if (from < e) w_text(b, p, from, e, 0);
    } else w_text(b, p, i, e, chg_kind(f->chg) == 'D');
    buf_str(b, "</w:r>");
    buf_str(b, cend);
    i = e;
  }
  if (link) buf_str(b, "</w:hyperlink>");
  if (p == d->s.p[d->s.n - 1]) w_cmt(w, 0);
  if (p->bm) buf_fmt(b, "<w:bookmarkEnd w:id=\"%u\"/>", p->bm);
  buf_str(b, "</w:p>");
}
static int w_table(Dw *w, int i) {
  const Doc *d = w->d;
  int id = d->s.p[i]->tbl, r, c, k;
  const Table *t = tbl_find(d, id);
  Buf *b = &w->b;
  if (!t) return i + 1;
  buf_str(b, "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>");
  if (t->align) buf_fmt(b, "<w:jc w:val=\"%s\"/>", jc_name[t->align & 3]);
  if (t->ind) buf_fmt(b, "<w:tblInd w:w=\"%d\" w:type=\"dxa\"/>", t->ind);
  if (t->borders) {
    for (k = 0; k < 6 && !t->edge[k]; k++) {}
    buf_str(b, "<w:tblBorders>");
    for (r = 0; r < 6; r++) w_edge(b, side_name[r], k == 6 ? edge_line() : t->edge[r]);
    buf_str(b, "</w:tblBorders>");
  }
  else buf_str(b, "<w:tblBorders><w:insideH w:val=\"nil\"/></w:tblBorders>");
  buf_str(b, "<w:tblLayout w:type=\"fixed\"/>");
  buf_fmt(b, "<w:tblCellMar><w:top w:w=\"%d\" w:type=\"dxa\"/><w:left w:w=\"%d\" w:type=\"dxa\"/><w:bottom w:w=\"%d\" w:type=\"dxa\"/><w:right w:w=\"%d\" w:type=\"dxa\"/></w:tblCellMar>", t->pad[0], t->pad[1], t->pad[2], t->pad[3]);
  buf_str(b, "</w:tblPr><w:tblGrid>");
  for (c = 0; c < t->cols; c++) buf_fmt(b, "<w:gridCol w:w=\"%d\"/>", t->colw[c]);
  buf_str(b, "</w:tblGrid>");
  for (r = 0; r < t->rows; r++) {
    buf_str(b, "<w:tr>");
    for (k = c = 0; c < t->cols; c++) if (CELL(t, r, c).rh) k = CELL(t, r, c).rh;
    int whole = 0;
    for (c = 0; c < t->cols; c++) whole |= CELL(t, r, c).whole;
    if (k || whole || (!r && t->header)) {
      buf_fmt(b, "<w:trPr>%s", whole ? "<w:cantSplit/>" : "");
      if (k) buf_fmt(b, "<w:trHeight w:val=\"%d\"%s/>", abs(k), k < 0 ? " w:hRule=\"exact\"" : "");
      buf_fmt(b, "%s</w:trPr>", !r && t->header ? "<w:tblHeader/>" : "");
    }
    for (c = 0; c < t->cols;) {
      const Cell *e = &CELL(t, r, c), *o = e;
      int wd = 0, span, cont = 0, u = r;
      if (!e->cs) {
        while (u > 0 && !CELL(t, u, c).cs) u--;
        o = &CELL(t, u, c);
        cont = 1;
      }
      span = o->cs ? o->cs : 1;
      for (k = c; k < c + span && k < t->cols; k++) wd += t->colw[k];
      buf_fmt(b, "<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/>", wd);
      if (span > 1) buf_fmt(b, "<w:gridSpan w:val=\"%d\"/>", span);
      if (cont) buf_str(b, "<w:vMerge/>");
      else if (e->rs > 1) buf_str(b, "<w:vMerge w:val=\"restart\"/>");
      if (o->edge[0] | o->edge[1] | o->edge[2] | o->edge[3]) {
        buf_str(b, "<w:tcBorders>");
        for (k = 0; k < 4; k++) w_edge(b, side_name[k], o->edge[k]);
        buf_str(b, "</w:tcBorders>");
      }
      if (o->shade != NO_COLOR) buf_fmt(b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", o->shade);
      if (o->pads) {
        buf_str(b, "<w:tcMar>");
        for (k = 0; k < 4; k++) if (o->pads >> k & 1) buf_fmt(b, "<w:%s w:w=\"%d\" w:type=\"dxa\"/>", side_name[k], o->pad[k]);
        buf_str(b, "</w:tcMar>");
      }
      if (o->valign) buf_fmt(b, "<w:vAlign w:val=\"%s\"/>", o->valign == 1 ? "center" : "bottom");
      buf_str(b, "</w:tcPr>");
      if (cont) buf_str(b, "<w:p/>");
      else while (i < d->s.n && d->s.p[i]->tbl == id && d->s.p[i]->row == r && d->s.p[i]->col == c) w_para(w, d->s.p[i++]);
      buf_str(b, "</w:tc>");
      c += span;
    }
    buf_str(b, "</w:tr>");
  }
  buf_str(b, "</w:tbl>");
  if (i < d->s.n && d->s.p[i]->tbl) buf_str(b, "<w:p/>");                    /* two tables in a row would melt into one */
  return i;
}
#define NS "xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\" xmlns:wps=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\" xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\""
#define XHEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
static void w_fldrun(Buf *b, const char *ins, uint32_t look) {
  Buf r = {0};
  buf_str(&r, "<w:r><w:rPr>");
  if (look) w_rpr(&r, fmt_get(look - 1), NULL);
  buf_str(&r, "</w:rPr>");
  buf_fmt(b, "%s<w:fldChar w:fldCharType=\"begin\"/></w:r>%s<w:instrText xml:space=\"preserve\"> %s </w:instrText></w:r>%s<w:fldChar w:fldCharType=\"separate\"/></w:r>%s<w:t>1</w:t></w:r>%s<w:fldChar w:fldCharType=\"end\"/></w:r>", r.p, r.p, ins, r.p, r.p, r.p);
  free(r.p);
}
static void w_hf(Dw *w, const char *part, const char *tag, const char *s, int al, int height, uint32_t look) {
  Buf b = {0};
  static const char *const tk[4][2] = { {"{page}", "PAGE"}, {"{pages}", "NUMPAGES"}, {"{title}", "TITLE"}, {"{date}", "DATE"} };
  int k, open = 0;
  buf_fmt(&b, XHEAD "<w:%s " NS "><w:p><w:pPr>", tag);
  if (height > 0) buf_fmt(&b, "<w:spacing w:line=\"%d\" w:lineRule=\"exact\"/>", height);
  buf_fmt(&b, "<w:jc w:val=\"%s\"/></w:pPr>", jc_name[al & 3]);
  while (*s) {
    for (k = 0; k < 4; k++) if (!strncmp(s, tk[k][0], strlen(tk[k][0]))) break;
    if (k < 4) {
      if (open) buf_str(&b, "</w:t></w:r>");
      open = 0;
      w_fldrun(&b, tk[k][1], look);
      s += strlen(tk[k][0]);
      continue;
    }
    if (!open) {
      buf_str(&b, "<w:r><w:rPr>");
      if (look) w_rpr(&b, fmt_get(look - 1), NULL);
      buf_str(&b, "</w:rPr><w:t xml:space=\"preserve\">");
      open = 1;
    }
    char t[2] = { *s++, 0 };
    esc(&b, t);
  }
  if (open) buf_str(&b, "</w:t></w:r>");
  buf_fmt(&b, "</w:p></w:%s>", tag);
  zip_add(&w->z, part, b.p, b.n, 1);
  free(b.p);
}
void docx_write(const Doc *d, Buf *out) {
  Dw w;
  Buf t = {0}, body = {0};
  int i, k, max = 0;
  const PageSetup *g = &d->s.pg;
  memset(&w, 0, sizeof w);
  w.d = d;
  w.nrel = 10;                                                         /* up to here they are given away */
  buf_str(&w.rel, "");
  buf_str(&w.notes, "");
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.list == LS_NUMBER && d->s.p[i]->pf.num > max) max = d->s.p[i]->pf.num;
  w.nummax = max;
  for (i = 0; i < d->s.n;) if (d->s.p[i]->tbl) i = w_table(&w, i);
    else w_para(&w, d->s.p[i++]);
  Buf text = w.b;
  static const char *const hname[2][2] = { {"header1", "header2"}, {"footer1", "footer2"} };
  int first = g->first;
  for (i = 0; i < 4; i++) {                                             /* headers and footers that are documents */
    const Shape *z = shape_get(d->s.hbox[i >> 1][i & 1]);
    if (!z || !z->text) continue;
    char nm[64];
    const Doc *q = z->text;
    w.d = q;
    w.cmt = 0;
    w.hf = 1;
    w.numoff = w.nummax;
    for (k = 0; k < q->s.n; k++) if (q->s.p[k]->pf.list == LS_NUMBER && w.numoff + q->s.p[k]->pf.num > w.nummax) w.nummax = w.numoff + q->s.p[k]->pf.num;
    memset(&w.b, 0, sizeof w.b);
    buf_fmt(&w.b, XHEAD "<w:%s " NS ">", i >> 1 ? "ftr" : "hdr");
    for (k = 0; k < q->s.n;) if (q->s.p[k]->tbl) k = w_table(&w, k);
      else w_para(&w, q->s.p[k++]);
    if (q->s.n && q->s.p[q->s.n - 1]->tbl) buf_str(&w.b, "<w:p/>");
    buf_fmt(&w.b, "</w:%s>", i >> 1 ? "ftr" : "hdr");
    snprintf(nm, sizeof nm, "word/%s.xml", hname[i >> 1][i & 1]);
    zip_add(&w.z, nm, w.b.p, w.b.n, 1);
    free(w.b.p);
  }
  w.b = text;
  w.d = d;
  w.hf = w.numoff = 0;
  buf_fmt(&body, XHEAD "<w:document " NS "><w:body>");
  buf_add(&body, w.b.p, w.b.n);
  buf_str(&body, "<w:sectPr>");
  int part[2][2] = { {d->s.hdr || g->hh || d->s.hbox[0][0], first && d->s.hbox[0][1]}, {d->s.ftr || d->s.hbox[1][0], first && d->s.hbox[1][1]} };
  static const char *const hid[2][2] = { {"rId4", "rId9"}, {"rId5", "rId10"} };
  for (i = 0; i < 4; i++) if (part[i >> 1][i & 1]) buf_fmt(&body, "<w:%sReference w:type=\"%s\" r:id=\"%s\"/>", i >> 1 ? "footer" : "header", i & 1 ? "first" : "default", hid[i >> 1][i & 1]);
  buf_fmt(&body, "<w:pgSz w:w=\"%d\" w:h=\"%d\"%s/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" w:left=\"%d\" w:header=\"%d\" w:footer=\"%d\" w:gutter=\"0\"/>", g->w, g->h, g->w > g->h ? " w:orient=\"landscape\"" : "", g->t, g->r, g->b, g->l, g->hd ? g->hd : 720, g->fd ? g->fd : 720);
  if (g->cols > 1) buf_fmt(&body, "<w:cols w:num=\"%d\" w:space=\"%d\"%s/>", g->cols, g->gap, g->sep ? " w:sep=\"1\"" : "");
  if (g->first) buf_str(&body, "<w:titlePg/>");
  if (g->grid) buf_fmt(&body, "<w:docGrid w:type=\"%s\" w:linePitch=\"%d\" w:charSpace=\"%d\"/>", g->cspace ? "linesAndChars" : "lines", g->grid, g->cspace);
  buf_str(&body, "</w:sectPr></w:body></w:document>");
  zip_add(&w.z, "word/document.xml", body.p, body.n, 1);
  free(body.p);
  free(w.b.p);

  buf_str(&t, XHEAD "<w:styles " NS "><w:docDefaults><w:rPrDefault><w:rPr/></w:rPrDefault><w:pPrDefault/></w:docDefaults>");
  for (i = 0; i < ST_COUNT; i++) {
    ParaFmt f = d->s.st[i].pf;
    f.pgbrk = f.list = 0;
    buf_fmt(&t, "<w:style w:type=\"paragraph\"%s w:styleId=\"%s\"><w:name w:val=\"%s\"/>%s<w:next w:val=\"%s\"/><w:qFormat/><w:pPr>", i ? "" : " w:default=\"1\"", style_docx[i][0], style_docx[i][1], i ? "<w:basedOn w:val=\"Normal\"/>" : "", (i >= ST_H1 && i <= ST_SUBTITLE) ? "Normal" : style_docx[i][0]);
    w_ppr(&t, &f, NULL);
    if (i >= ST_H1 && i <= ST_H3) buf_fmt(&t, "<w:outlineLvl w:val=\"%d\"/>", i - ST_H1);
    buf_str(&t, "</w:pPr><w:rPr>");
    w_rpr_(&t, &d->s.st[i].cf, i ? &(CharFmt) {
      .color = d->s.st[0].cf.color, .hilite = d->s.st[0].cf.hilite, .font = d->s.st[0].cf.font, .hps = d->s.st[0].cf.hps, .b = d->s.st[0].cf.b, .i = d->s.st[0].cf.i, .u = d->s.st[0].cf.u, .s = d->s.st[0].cf.s, .va = d->s.st[0].cf.va
    } : NULL, !i && d->s.pg.noea);
    buf_str(&t, "</w:rPr></w:style>");
  }
  buf_str(&t, "</w:styles>");
  zip_add(&w.z, "word/styles.xml", t.p, t.n, 1);
  t.n = 0;

  buf_str(&t, XHEAD "<w:numbering " NS ">");
  for (k = 0; k < 2; k++) {
    buf_fmt(&t, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", k);
    for (i = 0; i < 9; i++) buf_fmt(&t, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"1\"/><w:numFmt w:val=\"%s\"/><w:lvlText w:val=\"%s%.0d%s\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"420\"/></w:pPr></w:lvl>", i, !k ? "bullet" : i % 3 == 0 ? "decimal" : i % 3 == 1 ? "lowerLetter" : "lowerRoman", !k ? (i % 3 == 0 ? "•" : i % 3 == 1 ? "◦" : "▪") : "%", k ? i + 1 : 0, k ? "." : "", 420 * (i + 1));
    buf_str(&t, "</w:abstractNum>");
  }
  for (k = 0; k < w.nlst; k++) {
    int nfc[9] = {0};
    buf_fmt(&t, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"multilevel\"/>", k + 2);
    for (i = 8; i >= 0; i--) if (w.lst[k].lab[i]) {                    /* a level tells the styles of the numbers above it, too */
        int c;
        Label l;
        label_get(w.lst[k].lab[i], &l);
        const char *q = l.text;
        while ((c = u8_get(&q))) if (c < 10) nfc[c - 1] = u8_get(&q) - 32;
      }
    for (i = 0; i < 9; i++) {
      int c;
      Label l;
      label_get(w.lst[k].lab[i], &l);
      const char *q = l.text;
      int st = w.lst[k].lab[i] ? l.start : 1, fo = l.follow;
      buf_fmt(&t, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/>%s<w:lvlText w:val=\"", i, st, w.lst[k].num < 0 ? "bullet" : nfc_name[nfc[i] >= 0 && nfc[i] < NFCS ? nfc[i] : 0], fo == 1 ? "<w:suff w:val=\"space\"/>" : fo ? "<w:suff w:val=\"nothing\"/>" : "");
      while ((c = u8_get(&q))) if (c < 10) {
          buf_fmt(&t, "%%%d", c);
          u8_get(&q);
        } else {
          Buf z = {0};
          buf_u8(&z, sym_code(l.font, (uint32_t)c));
          esc(&t, z.p);
          free(z.p);
        }
      buf_fmt(&t, "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:%s=\"%d\"/></w:pPr><w:rPr>", w.lst[k].left[i], w.lst[k].first[i] < 0 ? "hanging" : "firstLine", abs(w.lst[k].first[i]));
      if (*l.font) {
        buf_str(&t, "<w:rFonts");
        for (c = 0; c < 3; c++) {
          buf_fmt(&t, " w:%s=\"", c == 0 ? "ascii" : c == 1 ? "hAnsi" : "eastAsia");
          esc(&t, l.font);
          buf_str(&t, "\"");
        }
        buf_str(&t, "/>");
      }
      if (l.b >= 0) buf_fmt(&t, "<w:b w:val=\"%d\"/>", l.b);
      if (l.i >= 0) buf_fmt(&t, "<w:i w:val=\"%d\"/>", l.i);
      if (l.color >= 0) buf_fmt(&t, "<w:color w:val=\"%06X\"/>", (unsigned)l.color);
      if (l.hps > 0) buf_fmt(&t, "<w:sz w:val=\"%d\"/>", l.hps);
      buf_str(&t, "</w:rPr></w:lvl>");
    }
    buf_str(&t, "</w:abstractNum>");
  }
  buf_str(&t, "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
  char *used = xalloc((size_t)max + 1);
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.list == LS_NUMBER) used[d->s.p[i]->pf.num] = 1;
  for (i = 1; i <= w.nummax; i++) if (i > max || used[i]) buf_fmt(&t, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"1\"/><w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"1\"/></w:lvlOverride></w:num>", i + 1);
  for (k = 0; k < w.nlst; k++) buf_fmt(&t, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", LST_BASE + k, k + 2);
  free(w.lst);
  free(used);
  buf_str(&t, "</w:numbering>");
  zip_add(&w.z, "word/numbering.xml", t.p, t.n, 1);
  t.n = 0;

  buf_str(&t, XHEAD "<w:footnotes " NS "><w:footnote w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/></w:r></w:p></w:footnote><w:footnote w:type=\"continuationSeparator\" w:id=\"0\"><w:p><w:r><w:continuationSeparator/></w:r></w:p></w:footnote>");
  buf_add(&t, w.notes.p, w.notes.n);
  buf_str(&t, "</w:footnotes>");
  zip_add(&w.z, "word/footnotes.xml", t.p, t.n, 1);
  t.n = 0;
  if (w.ncmt) {
    buf_str(&t, XHEAD "<w:comments " NS ">");
    buf_add(&t, w.cmts.p, w.cmts.n);
    buf_str(&t, "</w:comments>");
    zip_add(&w.z, "word/comments.xml", t.p, t.n, 1);
    t.n = 0;
  }
  free(w.cmts.p);
  {
    buf_fmt(&t, XHEAD "<w:settings " NS ">%s<w:defaultTabStop w:val=\"%d\"/><w:characterSpacingControl w:val=\"%s\"/><w:compat>%s%s%s<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"%d\"/></w:compat></w:settings>", d->track ? "<w:trackRevisions/>" : "", g->tab > 0 ? g->tab : 720, g->press ? "compressPunctuation" : "doNotCompress", g->bal ? "<w:balanceSingleByteDoubleByteWidth/>" : "", g->addsp ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : "", g->brkmark ? "<w:splitPgBreakAndParaMark/>" : "", g->outdent ? 14 : 15);
    zip_add(&w.z, "word/settings.xml", t.p, t.n, 1);
    t.n = 0;
  }
  if ((d->s.hdr || g->hh) && !d->s.hbox[0][0]) w_hf(&w, "word/header1.xml", "hdr", str_get(d->s.hdr), d->s.hal, g->hh, d->s.hfmt);
  if (d->s.ftr && !d->s.hbox[1][0]) w_hf(&w, "word/footer1.xml", "ftr", str_get(d->s.ftr), d->s.fal, 0, d->s.ffmt);

  if (g_nalt) {
    buf_str(&t, XHEAD "<w:fonts " NS ">");
    for (i = 0; i < g_nalt; i++) {
      buf_str(&t, "<w:font w:name=\"");
      esc(&t, str_get(g_alt[i].font));
      buf_str(&t, "\"><w:altName w:val=\"");
      esc(&t, str_get(g_alt[i].alt));
      buf_fmt(&t, "\"/><w:charset w:val=\"%s\"/></w:font>", g_alt[i].cjk ? "80" : "00");
    }
    buf_str(&t, "</w:fonts>");
    zip_add(&w.z, "word/fontTable.xml", t.p, t.n, 1);
    t.n = 0;
  }

#define RT "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
  buf_str(&t, XHEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" RT "styles\" Target=\"styles.xml\"/><Relationship Id=\"rId2\" Type=\"" RT "numbering\" Target=\"numbering.xml\"/><Relationship Id=\"rId3\" Type=\"" RT "footnotes\" Target=\"footnotes.xml\"/>");
  for (i = 0; i < 4; i++) if (part[i >> 1][i & 1]) buf_fmt(&t, "<Relationship Id=\"%s\" Type=\"" RT "%s\" Target=\"%s.xml\"/>", hid[i >> 1][i & 1], i >> 1 ? "footer" : "header", hname[i >> 1][i & 1]);
  if (w.ncmt) buf_str(&t, "<Relationship Id=\"rId6\" Type=\"" RT "comments\" Target=\"comments.xml\"/>");
  buf_str(&t, "<Relationship Id=\"rId7\" Type=\"" RT "settings\" Target=\"settings.xml\"/>");
  if (g_nalt) buf_str(&t, "<Relationship Id=\"rId8\" Type=\"" RT "fontTable\" Target=\"fontTable.xml\"/>");
  buf_add(&t, w.rel.p, w.rel.n);
  buf_str(&t, "</Relationships>");
  zip_add(&w.z, "word/_rels/document.xml.rels", t.p, t.n, 1);
  t.n = 0;
  for (i = 0; i < 4; i++) if (d->s.hbox[i >> 1][i & 1] && w.rel.n) {                /* pictures and links have the same ids there */
      char nm[64];
      snprintf(nm, sizeof nm, "word/_rels/%s.xml.rels", hname[i >> 1][i & 1]);
      buf_str(&t, XHEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
      buf_add(&t, w.rel.p, w.rel.n);
      buf_str(&t, "</Relationships>");
      zip_add(&w.z, nm, t.p, t.n, 1);
      t.n = 0;
    }
  buf_str(&t, XHEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" RT "officeDocument\" Target=\"word/document.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>");
  zip_add(&w.z, "_rels/.rels", t.p, t.n, 1);
  t.n = 0;
  buf_str(&t, XHEAD "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>");
  esc(&t, str_get(d->s.title));
  buf_str(&t, "</dc:title></cp:coreProperties>");
  zip_add(&w.z, "docProps/core.xml", t.p, t.n, 1);
  t.n = 0;
#define CT "application/vnd.openxmlformats-officedocument.wordprocessingml."
  buf_str(&t, XHEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/><Override PartName=\"/word/document.xml\" ContentType=\"" CT "document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"" CT "styles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"" CT "numbering+xml\"/><Override PartName=\"/word/footnotes.xml\" ContentType=\"" CT "footnotes+xml\"/>");
  for (i = 0; i < 4; i++) if (part[i >> 1][i & 1]) buf_fmt(&t, "<Override PartName=\"/word/%s.xml\" ContentType=\"" CT "%s+xml\"/>", hname[i >> 1][i & 1], i >> 1 ? "footer" : "header");
  if (w.ncmt) buf_str(&t, "<Override PartName=\"/word/comments.xml\" ContentType=\"" CT "comments+xml\"/>");
  buf_str(&t, "<Override PartName=\"/word/settings.xml\" ContentType=\"" CT "settings+xml\"/>");
  if (g_nalt) buf_str(&t, "<Override PartName=\"/word/fontTable.xml\" ContentType=\"" CT "fontTable+xml\"/>");
  buf_str(&t, "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>");
  zip_add(&w.z, "[Content_Types].xml", t.p, t.n, 1);
  free(t.p);
  free(w.rel.p);
  free(w.notes.p);
  free(w.img);
  zip_end(&w.z, out);
}

/* ── RTF ───────────────────────────────────────────────────────────── */
typedef struct {
  CharFmt f;
  ParaFmt p;
  int uc, dest, intbl, cs;
} RtfS;       /* dest: 0 text, 1 skip, 2 fonts, 3 colours, 4 picture, 5 field instruction, 6 footnote, 7 title, 8 header, 9 footer */
Doc *rtf_read(const unsigned char *s, size_t n) {
  size_t i = 0;
  int cap = 0, sp = 0, cpg = 1252, k;
  RtfS st[128];
  Para *p;
  RTable tb;
  int cells[MAX_TCOLS], ncell = 0;
  uint32_t cshade[MAX_TCOLS], shade = NO_COLOR;
  int cvm[MAX_TCOLS], vm = 0, chm[MAX_TCOLS], hm = 0;
  struct {
    int id, cs;
    char name[96];
  } *ft = NULL;
  int nft = 0, curft = -1;
  uint32_t *col = NULL, rgb = 0;
  int ncol = 0, skipn = 0, inrow = 0;
  Buf by = {0}, pic = {0}, ins = {0}, note = {0}, title = {0};
  int hexn = -1;
  float pw = 0, ph = 0;
  uint16_t link = 0;
  Buf hf[2] = {{0}};
  int skiprslt = 0, link_sp = 0, note_sp = 0, pic_sp = 0, ttl_sp = 0, star = 0, haveimg = 0;
  if (n < 5 || memcmp(s, "{\\rtf", 5)) return NULL;
  Doc *d = start();
  begin_doc(d);
  memset(st, 0, sizeof st);
  memset(&tb, 0, sizeof tb);
  d->s.st[ST_NORMAL].cf.hps = 24;
  d->s.st[ST_NORMAL].pf.align = AL_LEFT;
  d->s.st[ST_NORMAL].pf.line = 240;
  st[0].f = d->s.st[ST_NORMAL].cf;
  st[0].uc = 1;
  st[0].p.line = 240;
  p = para_new(d, ST_NORMAL);
  p->pf = st[0].p;
#define S st[sp]
#define FLUSH() do { if (by.n) { Buf u = {0}; int cp_ = S.cs ? S.cs : cpg; legacy(by.p, by.n, cp_, &u); const char *q_ = u.p ? u.p : ""; int c_; while ((c_ = u8_get(&q_))) OUT((uint32_t)c_); free(u.p); by.n = 0; } } while (0)
#undef OUT                                          /* windows.h has one */
#define OUT(ch) do { uint32_t c__ = (ch); if (S.dest == 0) { CharFmt f__ = S.f; f__.link = link; if (link) { f__.u = U_SINGLE; } put_cp(p, c__, fmt_id(&f__)); } else if (S.dest == 2 && curft >= 0) { if (c__ != ';') { size_t l__ = strlen(ft[curft].name); if (l__ < 90) { l__ += (size_t)u8_put(ft[curft].name + l__, c__); ft[curft].name[l__] = 0; } } } else if (S.dest == 5) buf_u8(&ins, c__); else if (S.dest == 6) buf_u8(&note, c__); else if (S.dest == 7) buf_u8(&title, c__); else if (S.dest >= 8) buf_u8(&hf[S.dest - 8], c__); } while (0)
  while (i < n) {
    int c = s[i++];
    if (skipn > 0 && c != '{' && c != '}' && c != '\\' && c != '\r' && c != '\n') {
      skipn--;
      continue;
    }
    if (c == '{') {
      FLUSH();
      skipn = 0;
      if (sp < 127) {
        sp++;
        st[sp] = st[sp - 1];
      }
      else break;
      star = 0;
      continue;
    }
    if (c == '}') {
      FLUSH();
      skipn = 0;
      if (!sp) break;                                                    /* one too many: the document ends here */
      if (pic_sp && sp == pic_sp) {
        int id = pic.n && pic.n < 0x7FFFFFFF ? image_add((unsigned char *)pic.p, (int)pic.n, pw, ph) : 0;
        if (id) {
          CharFmt f = st[sp - 1].f;
          f.kind = K_IMAGE;
          f.obj = (uint16_t)id;
          f.va = 0;
          Ch t = { 0xFFFC, fmt_id(&f) };
          para_put(p, p->n, &t, 1);
          haveimg = 1;
        }
        else if (pic.n && !haveimg) lose(d, _("pictures in unknown formats"));
        pic.n = 0;
        pic_sp = 0;
        hexn = -1;
        pw = ph = 0;
      }
      if (note_sp && sp == note_sp) {
        const char *q;
        buf_str(&note, "");
        q = note.p;
        while (*q == ' ') q++;
        CharFmt f = st[sp - 1].f;
        f.kind = K_NOTE;
        f.va = VA_SUPER;
        f.obj = (uint16_t)note_add(q);
        Ch t = { 0xFFFC, fmt_id(&f) };
        para_put(p, p->n, &t, 1);
        note.n = 0;
        note_sp = 0;
      }
      if (S.dest >= 8 && st[sp - 1].dest != S.dest) {
        int k9 = S.dest - 8;
        buf_str(&hf[k9], "");
        if (k9) {
          d->s.ftr = str_id(hf[1].p);
          d->s.fal = S.p.align;
        }
        else {
          d->s.hdr = str_id(hf[0].p);
          d->s.hal = S.p.align;
        }
      }
      if (S.dest == 5 && st[sp - 1].dest != 5) {
        char *h, *z;
        int up = st[sp - 1].dest;
        buf_str(&ins, "");
        if (up >= 8) {
          size_t n0 = hf[up - 8].n;
          field_token(&hf[up - 8], ins.p);
          skiprslt = hf[up - 8].n > n0;
          ins.n = 0;
          ins.p[0] = 0;
        }
        if ((h = strstr(ins.p, "HYPERLINK")) && (h = strchr(h, '"')) && (z = strchr(h + 1, '"'))) {
          *z = 0;
          link = (uint16_t)str_id(h + 1);
          link_sp = sp - 1;
        }
        ins.n = 0;
      }
      if (link && sp <= link_sp) link = 0;
      if (ttl_sp && sp == ttl_sp) ttl_sp = 0;
      sp--;
      continue;
    }
    if (c == '\r' || c == '\n') continue;
    if (c != '\\') {
      if (S.dest == 4) {
        int h = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
        if (h >= 0) {
          if (hexn < 0) hexn = h;
          else {
            unsigned char v = (unsigned char)(hexn << 4 | h);
            buf_add(&pic, &v, 1);
            hexn = -1;
          }
        }
        continue;
      }
      if (S.dest == 3) {
        if (c == ';') {
          col = xrealloc(col, sizeof *col * (size_t)(ncol + 1));
          col[ncol] = ncol ? rgb : NO_COLOR;
          ncol++;
          rgb = 0;
        }
        continue;
      }
      if (c >= 0x80) {
        char b = (char)c;
        buf_add(&by, &b, 1);
      }
      else if (by.n && ((unsigned char)by.p[by.n - 1] >= 0x80) && S.cs == 932) {
        char b = (char)c;
        buf_add(&by, &b, 1);
      }
      else {
        FLUSH();
        OUT((uint32_t)c);
      }
      continue;
    }
    if (i >= n) break;
    c = s[i];
    if (!((c | 32) >= 'a' && (c | 32) <= 'z')) {
      i++;
      if (c == '\'') {
        int h = 0, j;
        for (j = 0; j < 2 && i < n; j++, i++) {
          int v = s[i] | 32;
          h = h << 4 | (v >= 'a' && v <= 'f' ? v - 'a' + 10 : v & 15);
        }
        if (skipn > 0) skipn--;
        else {
          char b = (char)h;
          buf_add(&by, &b, 1);
        }
        continue;
      }
      FLUSH();
      if (skipn > 0) {
        skipn--;
        continue;
      }
      if (c == '*') star = 1;
      else if (c == '~') OUT(0xA0);
      else if (c == '_') OUT(0x2011);
      else if (c == '\n' || c == '\r') {
        i--;
        goto par;
      }
      else if (c == '\\' || c == '{' || c == '}') OUT((uint32_t)c);
      continue;
    }
    char w[32];
    int wl = 0, neg = 0, has = 0;
    long v = 0;
    while (i < n && (s[i] | 32) >= 'a' && (s[i] | 32) <= 'z') {
      if (wl < 31) w[wl++] = (char)s[i];
      i++;
    }
    w[wl] = 0;
    if (i < n && s[i] == '-') {
      neg = 1;
      i++;
    }
    while (i < n && s[i] >= '0' && s[i] <= '9') {
      if (v < 100000000) v = v * 10 + (s[i] - '0');
      i++;
      has = 1;
    }
    if (neg) v = -v;
    if (i < n && s[i] == ' ') i++;
    int on = !has || v;
#define W(x) !strcmp(w, x)
    if (W("bin")) {
      if (v > 0) {
        size_t b = (size_t)v > n - i ? n - i : (size_t)v;
        if (S.dest == 4) buf_add(&pic, s + i, b);
        i += b;
      }
      continue;
    }
    FLUSH();
    if (W("u")) {
      static uint32_t hi;
      uint32_t u = (uint32_t)(v < 0 ? v + 65536 : v);
      if (u >= 0xD800 && u < 0xDC00) hi = u;
      else {
        if (u >= 0xDC00 && u < 0xE000 && hi) u = 0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00);
        hi = 0;
        if (u && u < 0x110000 && !(u >= 0xD800 && u < 0xE000)) OUT(u);
      }
      skipn = S.uc;
      continue;
    }
    if (skipn > 0) {
      skipn--;
      continue;
    }
    if (star) {
      star = 0;
      if (!(W("fldinst") || W("shppict"))) {
        S.dest = 1;
        continue;
      }
    }
    if (W("uc")) S.uc = (int)(v < 0 ? 0 : v);
    else if (W("ansicpg")) cpg = (int)v;
    else if (W("fonttbl")) S.dest = 2;
    else if (W("colortbl")) S.dest = 3;
    else if (W("stylesheet") || W("headerl") || W("headerf") || W("footerl") || W("footerf") || W("nonshppict") || W("generator") || W("listtext") || W("pntext") || W("bkmkstart") || W("bkmkend") || W("author") || W("operator") || W("creatim") || W("revtim") || W("comment") || W("company") || W("object")) {
      if (w[0] == 'h' || w[0] == 'f') lose(d, _("headers/footers of RTF"));
      S.dest = 1;
    }
    else if (W("header") || W("headerr")) {
      S.dest = 8;
      hf[0].n = 0;
    }
    else if (W("footer") || W("footerr")) {
      S.dest = 9;
      hf[1].n = 0;
    }
    else if (W("fldrslt")) {
      if (skiprslt) S.dest = 1;
      skiprslt = 0;
    }
    else if (W("chpgn") || W("chdate")) {
      if (S.dest >= 8) buf_str(&hf[S.dest - 8], w[2] == 'p' ? "{page}" : "{date}");
    }
    else if (W("title")) {
      S.dest = 7;
      ttl_sp = sp;
    }
    else if (W("info")) {}
    else if (W("pict")) {
      S.dest = 4;
      pic_sp = sp;
      pic.n = 0;
    }
    else if (W("fldinst")) {
      S.dest = 5;
      ins.n = 0;
    }
    else if (W("footnote")) {
      S.dest = 6;
      note_sp = sp;
      note.n = 0;
    }
    else if (S.dest == 1) {}
    else if (W("f")) {
      if (S.dest == 2) {
        for (k = 0; k < nft && ft[k].id != (int)v; k++) {} if (k == nft) {
          ft = xrealloc(ft, sizeof *ft * (size_t)(nft + 1));
          memset(&ft[nft++], 0, sizeof *ft);
        }
        ft[k].id = (int)v;
        ft[k].name[0] = 0;
        curft = k;
        S.cs = 0;
      }
      else for (k = 0; k < nft; k++) if (ft[k].id == (int)v) {
            S.f.font = (uint16_t)str_id(ft[k].name);
            S.cs = ft[k].cs;
          }
    } else if (W("fcharset")) {
      int m = v == 128 ? 932 : v == 134 ? 936 : v == 129 ? 949 : v == 136 ? 950 : v == 204 ? 1251 : v == 161 ? 1253 : v == 238 ? 1250 : 0;
      if (curft >= 0) ft[curft].cs = m;
      S.cs = m;
    }
    else if (W("red")) rgb = (rgb & 0xFFFF) | (uint32_t)(v & 255) << 16;
    else if (W("green")) rgb = (rgb & 0xFF00FF) | (uint32_t)(v & 255) << 8;
    else if (W("blue")) rgb = (rgb & 0xFFFF00) | (uint32_t)(v & 255);
    else if (W("picwgoal")) pw = (float)v / 20;
    else if (W("pichgoal")) ph = (float)v / 20;
    else if (W("picscalex")) {
      if (v > 0 && v < 2000) pw *= (float)v / 100;
    }
    else if (W("picscaley")) {
      if (v > 0 && v < 2000) ph *= (float)v / 100;
    }
    else if (W("plain")) {
      S.f = d->s.st[ST_NORMAL].cf;
      S.cs = 0;
    }
    else if (W("b")) S.f.b = (uint8_t)!!on;
    else if (W("i")) S.f.i = (uint8_t)!!on;
    else if (W("strike") || W("striked")) S.f.s = (uint8_t)!!on;
    else if (W("ul")) S.f.u = on ? U_SINGLE : U_NONE;
    else if (W("uldb")) S.f.u = on ? U_DOUBLE : U_NONE;
    else if (W("uld")) S.f.u = on ? U_DOTTED : U_NONE;
    else if (W("ulnone")) S.f.u = U_NONE;
    else if (W("super")) S.f.va = on ? VA_SUPER : 0;
    else if (W("sub")) S.f.va = on ? VA_SUB : 0;
    else if (W("nosupersub")) S.f.va = 0;
    else if (W("fs")) S.f.hps = (uint16_t)(v < 2 ? 2 : v > 800 ? 800 : v);
    else if (W("cf")) S.f.color = v >= 0 && v < ncol ? col[v] : NO_COLOR;
    else if (W("highlight") || W("cb") || W("chcbpat")) S.f.hilite = v > 0 && v < ncol ? col[v] : NO_COLOR;
    else if (W("pard")) {
      memset(&S.p, 0, sizeof S.p);
      S.p.line = 240;
      S.intbl = 0;
      p->pf = S.p;
    }
    else if (W("ql")) S.p.align = AL_LEFT;
    else if (W("qc")) S.p.align = AL_CENTER;
    else if (W("qr")) S.p.align = AL_RIGHT;
    else if (W("qj")) S.p.align = AL_JUSTIFY;
    else if (W("li")) S.p.left = (int)(v < 0 ? 0 : v > 20000 ? 20000 : v);
    else if (W("ri")) S.p.right = (int)(v < 0 ? 0 : v > 20000 ? 20000 : v);
    else if (W("fi")) S.p.first = (int)(v > 20000 ? 20000 : v < -20000 ? -20000 : v);
    else if (W("sb")) S.p.before = (int)(v < 0 ? 0 : v > 20000 ? 20000 : v);
    else if (W("sa")) S.p.after = (int)(v < 0 ? 0 : v > 20000 ? 20000 : v);
    else if (W("sl")) {
      if (v) set_line(&S.p, labs(v), v < 0 ? LINE_EXACT : LINE_LEAST);         /* \slmult1 follows for a multiple */
    }
    else if (W("slmult") && v == 1 && S.p.rule) set_line(&S.p, S.p.line, LINE_AUTO);
    else if (W("keepn")) S.p.keep = 1;
    else if (W("pagebb")) S.p.pgbrk = 1;
    else if (W("wcstyle")) {
      if (v >= 0 && v < ST_COUNT) S.p.style = (uint8_t)v;
    }
    else if (W("outlinelevel")) {
      if (v >= 0 && v < 3 && !S.p.style) S.p.style = (uint8_t)(ST_H1 + v);
    }
    else if (W("wclist")) S.p.list = (uint8_t)(v > 0 && v < 3 ? v : 0);
    else if (W("wcnum")) S.p.num = (uint16_t)v;
    else if (W("wclvl")) S.p.lvl = (uint8_t)(v < 0 || v > 8 ? 0 : v);
    else if (W("tx") && S.p.ntab < MAX_TABS && v > 0) S.p.tab[S.p.ntab++].pos = (int32_t)v;
    else if (W("paperw")) {
      if (v > 2000 && v < 31680) d->s.pg.w = (int)v;
    }
    else if (W("paperh")) {
      if (v > 2000 && v < 31680) d->s.pg.h = (int)v;
    }
    else if (W("margl")) d->s.pg.l = (int)v;
    else if (W("margr")) d->s.pg.r = (int)v;
    else if (W("margt")) d->s.pg.t = (int)v;
    else if (W("margb")) d->s.pg.b = (int)v;
    else if (W("cols")) d->s.pg.cols = (int)CLAMP(v, 1, 8);
    else if (W("colsx")) d->s.pg.gap = (int)CLAMP(v, 0, 2880);
    else if (W("linebetcol")) d->s.pg.sep = 1;
    else if (W("intbl")) S.intbl = 1;
    else if (W("trowd")) {
      ncell = 0;
      shade = NO_COLOR;
      vm = hm = 0;
    }
    else if (W("clcbpat")) shade = v > 0 && v < ncol ? col[v] : NO_COLOR;
    else if (W("clvmgf")) vm = 1;
    else if (W("clvmrg")) vm = 2;
    else if (W("clmgf")) hm = 1;
    else if (W("clmrg")) hm = 2;
    else if (W("cellx")) {
      if (ncell < MAX_TCOLS) {
        cells[ncell] = (int)v;
        cshade[ncell] = shade;
        cvm[ncell] = vm;
        chm[ncell++] = hm;
      }
      shade = NO_COLOR;
      vm = hm = 0;
    }
    else if (W("cell")) {
      if (!inrow) {
        rt_row(&tb);
        inrow = 1;
        tb.borders = 1;
      }
      RCell *q = NULL;
      RRow *r = &tb.r[tb.n - 1];
      if (!r->n) q = rt_cell(&tb);
      else q = &r->c[r->n - 1];
      p->pf = S.p;
      p->ef = fmt_id(&S.f);
      rc_add(q, p);
      p = para_new(d, ST_NORMAL);
      rt_cell(&tb);
    } else if (W("row")) {
      if (inrow) {
        RRow *r = &tb.r[tb.n - 1];
        if (r->n && !r->c[r->n - 1].n) r->n--;
        for (k = 0; k < r->n && k < ncell; k++) {
          r->c[k].shade = cshade[k];
          r->c[k].vm = cvm[k];
        }
        for (k = r->n - 1; k > 0; k--) if (k < ncell && chm[k] == 2) {
            int j;
            r->c[k - 1].span += r->c[k].span;
            for (j = 0; j < r->c[k].n; j++) para_free(r->c[k].p[j]);
            free(r->c[k].p);
            memmove(&r->c[k], &r->c[k + 1], sizeof *r->c * (size_t)(r->n - k - 1));
            r->n--;
          }
        if (ncell > tb.ngrid) {
          tb.ngrid = ncell;
          for (k = 0; k < ncell; k++) tb.grid[k] = cells[k] - (k ? cells[k - 1] : 0);
        }
      }
      inrow = 0;
    } else if (W("par") || W("sect")) {
par:
      if (S.dest == 6) {
        buf_str(&note, "\n");
        continue;
      }
      if (S.dest) continue;
      p->pf = S.p;
      p->ef = fmt_id(&S.f);
      if (S.intbl) {
        if (!inrow) {
          rt_row(&tb);
          inrow = 1;
          tb.borders = 1;
        }
        RRow *r = &tb.r[tb.n - 1];
        rc_add(r->n ? &r->c[r->n - 1] : rt_cell(&tb), p);
      } else {
        if (tb.n && !inrow) rt_done(d, &tb, &cap);
        push_para(d, p, &cap);
      }
      p = para_new(d, ST_NORMAL);
      p->pf = S.p;
    } else if (W("line")) OUT('\n');
    else if (W("page")) OUT('\f');
    else if (W("tab")) OUT('\t');
    else if (W("emdash")) OUT(0x2014);
    else if (W("endash")) OUT(0x2013);
    else if (W("bullet")) OUT(0x2022);
    else if (W("lquote")) OUT(0x2018);
    else if (W("rquote")) OUT(0x2019);
    else if (W("ldblquote")) OUT(0x201C);
    else if (W("rdblquote")) OUT(0x201D);
  }
#undef W
  if (tb.n) {
    if (inrow) {
      RRow *r = &tb.r[tb.n - 1];
      if (r->n && !r->c[r->n - 1].n) r->n--;
    }
    rt_done(d, &tb, &cap);
  }
  if (p->n || !d->s.n) push_para(d, p, &cap);
  else para_free(p);
  if (title.n) {
    buf_str(&title, "");
    d->s.title = str_id(title.p);
  }
  {
    PageSetup *g = &d->s.pg;
    if (g->cols == 1) {
      g->gap = 425;
      g->sep = 0;
    }
    if (g->l < 0 || g->r < 0 || g->l + g->r > g->w - 1000) g->l = g->r = (g->w - 1000) / 4;
    if (g->t < 0 || g->b < 0 || g->t + g->b > g->h - 1000) g->t = g->b = (g->h - 1000) / 4;
    while (g->cols > 1 && page_colw(g) < 900) g->cols--;
  }
  free(ft);
  free(col);
  free(by.p);
  free(pic.p);
  free(ins.p);
  free(note.p);
  free(title.p);
  free(hf[0].p);
  free(hf[1].p);
#undef S
#undef OUT
#undef FLUSH
  return finish(d);
}

typedef struct {
  Buf b;
  uint32_t *col;
  int ncol;
  int *font, nfont;
} Rw;
static int rw_col(Rw *w, uint32_t c) {
  int i;
  if (c == NO_COLOR) return 0;
  for (i = 0; i < w->ncol; i++) if (w->col[i] == c) return i + 1;
  w->col = xrealloc(w->col, sizeof *w->col * (size_t)(w->ncol + 1));
  w->col[w->ncol] = c;
  return ++w->ncol;
}
static int rw_font(Rw *w, int f) {
  int i;
  for (i = 0; i < w->nfont; i++) if (w->font[i] == f) return i;
  w->font = xrealloc(w->font, sizeof *w->font * (size_t)(w->nfont + 1));
  w->font[w->nfont] = f;
  return w->nfont++;
}
static void rw_cp(Buf *b, uint32_t c) {
  if (c == '\\' || c == '{' || c == '}') buf_fmt(b, "\\%c", (int)c);
  else if (c == '\t') buf_str(b, "\\tab ");
  else if (c == '\n') buf_str(b, "\\line ");
  else if (c == '\f') buf_str(b, "\\page ");
  else if (c < 128) {
    char t = (char)c;
    buf_add(b, &t, 1);
  }
  else if (c < 0x10000) buf_fmt(b, "\\u%d?", (int)(int16_t)c);
  else {
    c -= 0x10000;
    buf_fmt(b, "\\u%d?\\u%d?", (int)(int16_t)(0xD800 + (c >> 10)), (int)(int16_t)(0xDC00 + (c & 1023)));
  }
}
static void rw_str(Buf *b, const char *s) {
  int c;
  while ((c = u8_get(&s))) rw_cp(b, (uint32_t)c);
}
static void rw_fmt(Rw *w, const CharFmt *f) {
  buf_fmt(&w->b, "\\plain\\f%d\\fs%d", rw_font(w, f->font), f->hps);
  if (f->b) buf_str(&w->b, "\\b");
  if (f->i) buf_str(&w->b, "\\i");
  if (f->s) buf_str(&w->b, "\\strike");
  if (f->u) buf_str(&w->b, f->u == U_DOUBLE ? "\\uldb" : f->u == U_DOTTED ? "\\uld" : "\\ul");
  if (f->va) buf_str(&w->b, f->va == VA_SUPER ? "\\super" : "\\sub");
  if (f->color != NO_COLOR) buf_fmt(&w->b, "\\cf%d", rw_col(w, f->color));
  if (f->hilite != NO_COLOR) {
    int c = rw_col(w, f->hilite);
    buf_fmt(&w->b, "\\highlight%d\\chcbpat%d", c, c);
  }
  buf_str(&w->b, " ");
}
static void rw_para(Rw *w, const Doc *d, int idx) {
  const Para *p = d->s.p[idx];
  const ParaFmt *f = &p->pf;
  int i, k;
  uint32_t last = 0xFFFFFFFFu;
  Buf *b = &w->b;
  buf_fmt(b, "\\pard%s\\q%c\\li%d\\fi%d\\ri%d\\sb%d\\sa%d\\sl%d\\slmult%d", p->tbl ? "\\intbl" : "", "lcrj"[f->align & 3], f->left, f->first, f->right, f->before, f->after, f->rule == LINE_EXACT ? -f->line : f->line, !f->rule);
  if (f->keep) buf_str(b, "\\keepn");
  if (f->pgbrk) buf_str(b, "\\pagebb");
  if (f->style >= ST_H1 && f->style <= ST_H3) buf_fmt(b, "\\outlinelevel%d", f->style - ST_H1);
  if (f->style) buf_fmt(b, "\\wcstyle%d", f->style);                         /* unknown words are ignored by other programs */
  if (f->list) buf_fmt(b, "\\wclist%d\\wcnum%d\\wclvl%d\\tx%d", f->list, f->num, f->lvl, f->left);
  for (i = 0; i < f->ntab; i++) buf_fmt(b, "%s%s\\tx%d", f->tab[i].kind == TAB_RIGHT ? "\\tqr" : f->tab[i].kind == TAB_CENTER ? "\\tqc" : "", f->tab[i].leader ? "\\tldot" : "", f->tab[i].pos);
  if (f->list && d->L && idx < d->L->nlabel) {
    buf_str(b, "{\\listtext ");
    rw_str(b, d->L->label[idx]);
    buf_str(b, "\\tab}");
  }
  for (i = 0; i < p->n; i++) {
    const CharFmt *c = fmt_get(p->t[i].f);
    if (c->link && (!i || fmt_get(p->t[i - 1].f)->link != c->link)) {
      buf_str(b, "{\\field{\\*\\fldinst{HYPERLINK \"");
      rw_str(b, str_get(c->link));
      buf_str(b, "\"}}{\\fldrslt ");
      last = 0xFFFFFFFFu;
    }
    if (p->t[i].f != last) {
      rw_fmt(w, c);
      last = p->t[i].f;
    }
    if (c->kind == K_IMAGE) {
      Image *im = image_get(c->obj);
      static const char hx[] = "0123456789abcdef";
      Buf t = {0};
      if (im && (!strcmp(im->ext, "png") || !strcmp(im->ext, "jpg"))) {
        buf_fmt(b, "{\\pict\\%sblip\\picw%d\\pich%d\\picwgoal%d\\pichgoal%d ", im->ext[0] == 'p' ? "png" : "jpeg", im->pw, im->ph, (int)(im->w * 20), (int)(im->h * 20));
        for (k = 0; k < im->len; k++) {
          char q[2] = { hx[im->data[k] >> 4], hx[im->data[k] & 15] };
          buf_add(&t, q, 2);
        }
        buf_add(b, t.p, t.n);
        buf_str(b, "}");
        free(t.p);
      }
    }
    else if (c->kind == K_SHAPE) {}
    else if (c->kind == K_NOTE) {
      Note *n = note_get(c->obj);
      buf_str(b, "\\chftn{\\footnote\\pard\\plain\\fs18\\chftn  ");
      rw_str(b, n ? n->text : "");
      buf_str(b, "}");
      last = 0xFFFFFFFFu;
    }
    else rw_cp(b, p->t[i].c);
    if (c->link && (i + 1 == p->n || fmt_get(p->t[i + 1].f)->link != c->link)) {
      buf_str(b, "}}");
      last = 0xFFFFFFFFu;
    }
  }
  if (!p->n) rw_fmt(w, fmt_get(p->ef));
}
void rtf_write(const Doc *d, Buf *out) {
  Rw w;
  int i, r, c, k;
  const PageSetup *g = &d->s.pg;
  memset(&w, 0, sizeof w);
  rw_font(&w, d->s.st[ST_NORMAL].cf.font);
  for (i = 0; i < d->s.n;) {
    int id = d->s.p[i]->tbl;
    const Table *t = id ? tbl_find(d, id) : NULL;
    if (!t) {
      rw_para(&w, d, i++);
      buf_str(&w.b, "\\par\n");
      continue;
    }
    for (r = 0; r < t->rows; r++) {
      int x = 0;
      buf_str(&w.b, "\\trowd\\trgaph108\\trleft0");
      if (!r && t->header) buf_str(&w.b, "\\trhdr");
      for (c = 0; c < t->cols; c++) {
        int u = r, v = c;
        const Cell *o;
        while (!CELL(t, u, v).cs || u + CELL(t, u, v).rs <= r || v + CELL(t, u, v).cs <= c) {
          if (v > 0) v--;
          else if (u > 0) {
            u--;
            v = c;
          }
          else break;
        }
        o = &CELL(t, u, v);
        x += t->colw[c];
        if (o->cs > 1) buf_str(&w.b, v == c ? "\\clmgf" : "\\clmrg");
        if (o->rs > 1) buf_str(&w.b, u == r ? "\\clvmgf" : "\\clvmrg");
        if (t->borders) buf_str(&w.b, "\\clbrdrt\\brdrs\\brdrw10\\clbrdrl\\brdrs\\brdrw10\\clbrdrb\\brdrs\\brdrw10\\clbrdrr\\brdrs\\brdrw10");
        if (o->shade != NO_COLOR) buf_fmt(&w.b, "\\clcbpat%d", rw_col(&w, o->shade));
        buf_fmt(&w.b, "\\cellx%d", x);
      }
      buf_str(&w.b, "\n");
      for (c = 0; c < t->cols; c++) {
        for (k = 0; i < d->s.n && d->s.p[i]->tbl == id && d->s.p[i]->row == r && d->s.p[i]->col == c; i++, k++) {
          if (k) buf_str(&w.b, "\\par\n");
          rw_para(&w, d, i);
        }
        buf_str(&w.b, k ? "\\cell\n" : "\\pard\\intbl\\cell\n");
      }
      buf_str(&w.b, "\\row\n");
    }
    if (i < d->s.n && d->s.p[i]->tbl) buf_str(&w.b, "\\pard\\par\n");
  }
  buf_str(out, "{\\rtf1\\ansi\\ansicpg932\\uc1\\deff0{\\fonttbl");
  for (i = 0; i < w.nfont; i++) {
    buf_fmt(out, "{\\f%d\\fnil ", i);
    rw_str(out, str_get(w.font[i]));
    buf_str(out, ";}");
  }
  buf_str(out, "}{\\colortbl;");
  for (i = 0; i < w.ncol; i++) buf_fmt(out, "\\red%d\\green%d\\blue%d;", (int)(w.col[i] >> 16 & 255), (int)(w.col[i] >> 8 & 255), (int)(w.col[i] & 255));
  buf_str(out, "}{\\info{\\title ");
  rw_str(out, str_get(d->s.title));
  buf_fmt(out, "}}\\paperw%d\\paperh%d\\margl%d\\margr%d\\margt%d\\margb%d\n", g->w, g->h, g->l, g->r, g->t, g->b);
  if (g->cols > 1) buf_fmt(out, "\\cols%d\\colsx%d%s", g->cols, g->gap, g->sep ? "\\linebetcol" : "");
  for (k = 0; k < 2; k++) {
    const char *s = str_get(k ? d->s.ftr : d->s.hdr);
    if (!*s) continue;
    buf_fmt(out, "{\\%s\\pard\\q%c ", k ? "footer" : "header", "lcrj"[(k ? d->s.fal : d->s.hal) & 3]);
    while (*s) {
      if (!strncmp(s, "{page}", 6)) {
        buf_str(out, "\\chpgn ");
        s += 6;
      }
      else if (!strncmp(s, "{pages}", 7)) {
        buf_str(out, "{\\field{\\*\\fldinst NUMPAGES}{\\fldrslt 1}}");
        s += 7;
      }
      else if (!strncmp(s, "{title}", 7)) {
        rw_str(out, str_get(d->s.title));
        s += 7;
      }
      else if (!strncmp(s, "{date}", 6)) {
        buf_str(out, "\\chdate ");
        s += 6;
      }
      else rw_cp(out, (uint32_t)u8_get(&s));
    }
    buf_str(out, "\\par}\n");
  }
  buf_add(out, w.b.p, w.b.n);
  buf_str(out, "}");
  free(w.b.p);
  free(w.col);
  free(w.font);
}

/* ── DOC: Word 97-2003 ─────────────────────────────────────────────── */
#include "../common/cats_doc.h"
typedef struct {
  Doc *d;
  cats_doc w;
  int cap;
  uint16_t *font;                     /* interned names */
  uint32_t *fc[3];                    /* fmt_id() + 1 of each format: with the Latin, East Asian and other font */
  int code;                           /* in the instruction of a field */
  int nest;                            /* boxes within boxes */
} D97;
/* Characters of the Symbol and Wingdings fonts as Unicode. */
static uint32_t sym_char(const char *font, uint32_t c) {
  static const uint16_t sym[] = {
    0x20, 0x21, 0x2200, 0x23, 0x2203, 0x25, 0x26, 0x220B, 0x28, 0x29, 0x2217, 0x2B, 0x2C, 0x2212, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0x2245, 0x391, 0x392, 0x3A7, 0x394, 0x395, 0x3A6, 0x393, 0x397, 0x399, 0x3D1, 0x39A, 0x39B, 0x39C, 0x39D, 0x39F, 0x3A0, 0x398, 0x3A1, 0x3A3, 0x3A4, 0x3A5, 0x3C2, 0x3A9, 0x39E, 0x3A8, 0x396, 0x5B, 0x2234, 0x5D, 0x22A5, 0x5F,
    0x203E, 0x3B1, 0x3B2, 0x3C7, 0x3B4, 0x3B5, 0x3C6, 0x3B3, 0x3B7, 0x3B9, 0x3D5, 0x3BA, 0x3BB, 0x3BC, 0x3BD, 0x3BF, 0x3C0, 0x3B8, 0x3C1, 0x3C3, 0x3C4, 0x3C5, 0x3D6, 0x3C9, 0x3BE, 0x3C8, 0x3B6, 0x7B, 0x7C, 0x7D, 0x223C, 0x20
  }, hi[] = {
    0x20AC, 0x3D2, 0x2032, 0x2264, 0x2044, 0x221E, 0x192, 0x2663, 0x2666, 0x2665, 0x2660, 0x2194, 0x2190, 0x2191, 0x2192, 0x2193, 0xB0, 0xB1, 0x2033, 0x2265, 0xD7, 0x221D, 0x2202, 0x2022, 0xF7, 0x2260, 0x2261, 0x2248, 0x2026, 0x7C, 0x2014, 0x21B5
  };
  static const struct {
    uint8_t c;
    uint16_t u;
  } W[] = { {0x21, 0x270F}, {0x22, 0x2702}, {0x28, 0x260E}, {0x2A, 0x2709}, {0x36, 0x231B}, {0x37, 0x2328}, {0x41, 0x270C}, {0x45, 0x261C}, {0x46, 0x261E}, {0x47, 0x261D}, {0x48, 0x261F}, {0x4A, 0x263A}, {0x4C, 0x2639}, {0x52, 0x263C}, {0x54, 0x2744},
    {0x58, 0x2720}, {0x59, 0x2721}, {0x6C, 0x25CF}, {0x6D, 0x274D}, {0x6E, 0x25A0}, {0x6F, 0x25A1}, {0x70, 0x25A1}, {0x71, 0x2751}, {0x72, 0x2752}, {0x73, 0x2B27}, {0x74, 0x29EB}, {0x75, 0x25C6}, {0x76, 0x2756}, {0x77, 0x2B25}, {0x9E, 0xB7},
    {0x9F, 0x2022}, {0xA1, 0x25CB}, {0xA7, 0x25AA}, {0xA8, 0x25FB}, {0xAA, 0x2726}, {0xAB, 0x2605}, {0xAC, 0x2736}, {0xB2, 0x2727}, {0xB6, 0x2606}, {0xD8, 0x27A2}, {0xDF, 0x2190}, {0xE0, 0x2192}, {0xE1, 0x2191}, {0xE2, 0x2193}, {0xE8, 0x2794},
    {0xEF, 0x21E6}, {0xF0, 0x21E8}, {0xF1, 0x21E7}, {0xF2, 0x21E9}, {0xFB, 0x2718}, {0xFC, 0x2714}, {0xFD, 0x2612}, {0xFE, 0x2611}
  };
  size_t i;
  int wing = !strncmp(font, "Wingdings", 9);
  if (!wing && strcmp(font, "Symbol")) return c;
  if (c >= 0xF000 && c < 0xF100) c -= 0xF000;
  if (c >= 0x100) return c;                               /* Unicode already */
  if (wing) {
    if (c >= 0x81 && c <= 0x8A) return 0x2460 + c - 0x81;
    if (c >= 0x8C && c <= 0x95) return 0x2776 + c - 0x8C;
    for (i = 0; i < sizeof W / sizeof *W; i++) if (W[i].c == c) return W[i].u;
    return c < 0x21 ? c : 0x25A0;
  }
  return c >= 0x20 && c < 0x80 ? sym[c - 0x20] : c >= 0xA0 && c < 0xC0 ? hi[c - 0xA0] : c;
}
/* The way back: the private character of the font, or c itself. */
static uint32_t sym_code(const char *font, uint32_t c) {
  uint32_t k;
  if (c >= 0x80 && (!strcmp(font, "Symbol") || !strcmp(font, "Wingdings"))) for (k = 0x21; k < 0x100; k++) if (sym_char(font, k) == c) return 0xF000 + k;
  return c;
}
static int is_symfont(const char *n) {
  return !strcmp(n, "Symbol") || !strncmp(n, "Wingdings", 9);
}
static CharFmt d97_chr(const D97 *D, const cats_doc_chr *c, int ea) {
  CharFmt f;
  int k = c->font[ea];
  memset(&f, 0, sizeof f);
  f.font = k < D->w.nfont ? D->font[k] : (uint16_t)str_id("Times New Roman");
  f.hps = (uint16_t)CLAMP((int)c->hps, 2, 800);
  f.color = c->color;
  f.hilite = c->hilite != NO_COLOR ? c->hilite : c->shade;
  f.b = c->b != 0;
  f.i = c->i != 0;
  f.s = c->strike || c->dstrike;
  f.u = c->u == 0 || c->u == 5 ? U_NONE : c->u == 3 ? U_DOUBLE : c->u == 4 || c->u == 7 || c->u == 9 || c->u == 10 ? U_DOTTED : U_SINGLE;
  f.va = c->va;
  f.sp = (int16_t)CLAMP(c->space, -400, 2000);
  f.kern = c->kern;
  f.sc = c->scale == 100 || !c->scale ? 0 : (uint16_t)CLAMP(c->scale, 1, 600);
  if (c->del || c->ins) f.chg = (uint16_t)chg_id(c->del ? 'D' : 'I', "", "");
  return f;
}
static uint32_t d97_fmt(D97 *D, int cf, int ea) {
  uint32_t *q = &D->fc[ea][cf];
  if (!*q) {
    CharFmt f = d97_chr(D, &D->w.chr[cf], ea);
    *q = fmt_id(&f) + 1;
  }
  return *q - 1;
}
static ParaFmt d97_para(const D97 *D, const cats_doc_pap *s) {
  ParaFmt f;
  int i;
  memset(&f, 0, sizeof f);
  f.left = CLAMP(s->left, 0, 31680);
  f.right = CLAMP(s->right, 0, 31680);
  f.first = s->first < -f.left ? -f.left : s->first;
  f.before = s->autobefore ? 280 : CLAMP(s->before, 0, 31680);
  f.after = s->autoafter ? 280 : CLAMP(s->after, 0, 31680);
  f.align = (uint8_t)(s->align > 3 ? AL_JUSTIFY : s->align);
  if (s->multi) set_line(&f, s->line > 0 ? s->line : 240, LINE_AUTO);
  else if (s->line < 0) set_line(&f, -s->line, LINE_EXACT);
  else set_line(&f, s->line, LINE_LEAST);
  f.keep = s->keepnext != 0;
  f.pgbrk = s->pagebreak != 0;
  f.ctx = s->ctx != 0;
  f.nosnap = !s->snap;
  f.split = !s->widow;
  f.noauto = !s->autode && !s->autodn;
  for (i = 0; i < s->ntab && f.ntab < MAX_TABS; i++) if (s->tab[i].pos > 0 && s->tab[i].kind < 4) {
      TabStop t = { s->tab[i].pos, (uint8_t)(s->tab[i].kind == 1 ? TAB_CENTER : s->tab[i].kind >= 2 ? TAB_RIGHT : TAB_LEFT), s->tab[i].leader ? '.' : 0, {0, 0} };
      f.tab[f.ntab++] = t;
    }
  (void)D;
  return f;
}
static void d97_list(D97 *D, const cats_doc_pap *s, const cats_doc_chr *mark, ParaFmt *f) {
  const cats_doc_lvl *l = cats_doc_list_level(&D->w, s->list, s->lvl);
  cats_doc_chr c;
  Buf b = {0};
  int i;
  if (!l || l->nfc == 255 || (!l->ntext && l->nfc != 23)) return;
  memset(&c, 0, sizeof c);
  c.font[0] = 0xFFFF;
  cats_doc_level(&D->w, l, NULL, &c);
  const char *font = c.font[0] < D->w.nfont ? D->w.font[c.font[0]] : "";
  buf_str(&b, "");
  for (i = 0; i < l->ntext; i++) {
    int k = l->text[i];
    if (k < 9) {
      const cats_doc_lvl *q = cats_doc_list_level(&D->w, s->list, k);
      buf_u8(&b, (uint32_t)k + 1);
      buf_u8(&b, 32u + (uint32_t)(l->legal ? 0 : q ? q->nfc : 0));
    } else if (k >= 32) buf_u8(&b, sym_char(font, (uint32_t)k));
  }
  const cats_doc_lfo *o = &D->w.lfo[s->list - 1];
  f->list = l->nfc == 23 ? LS_BULLET : LS_NUMBER;
  f->lvl = s->lvl;
  f->num = (uint16_t)(o->over[s->lvl].on || o->list < 0 ? s->list + 2000 : o->list + 1);    /* lists of the same definition count on */
  c = *mark;
  cats_doc_level(&D->w, l, NULL, &c);
  const char *t = b.p;
  uint32_t u = (uint32_t)u8_get(&t);
  CharFmt m = d97_chr(D, mark, 0), g = d97_chr(D, &c, u < 0x80 ? 0 : is_cjk(u) ? 1 : 2);
  Label lb = { CLAMP(o->over[s->lvl].on & 1 ? o->over[s->lvl].start : l->start, 0, 32000), l->follow, g.hps == m.hps ? 0 : g.hps, g.b == m.b ? -1 : g.b, g.i == m.i ? -1 : g.i, g.color == m.color || g.color == NO_COLOR ? -1 : (int)g.color, "", b.p };
  if (g.font != m.font) snprintf(lb.font, sizeof lb.font, "%s", str_get(g.font));
  f->lab = (uint16_t)label_make(&lb);
  free(b.p);
}
static int d97_note(const D97 *D, int cp, char **text) {
  const cats_doc *w = &D->w;
  int k, i, e;
  for (k = 0; k < 2; k++) {
    int n = k ? w->nen : w->nfn;
    const int *ref = k ? w->enref : w->fnref, *txt = k ? w->entxt : w->fntxt;
    for (i = 0; i < n; i++) if (ref[i] == cp) {
        int base = w->story[k ? CATS_DOC_ENDNOTES : CATS_DOC_FOOTNOTES], a = base + txt[i];
        Buf b = {0};
        buf_str(&b, "");
        for (e = base + txt[i + 1]; a < e && a < w->n; a++) {
          uint32_t c = w->text[a];
          if (c >= 32) buf_u8(&b, c);
          else if ((c == 13 || c == 11) && a + 1 < e) buf_str(&b, "\n");
        }
        char *s = b.p;
        while (*s == ' ') s++;
        *text = xrealloc(NULL, strlen(s) + 1);
        strcpy(*text, s);
        free(b.p);
        return 1 + k;
      }
  }
  return 0;
}
static int d97_image(const cats_doc_pic *q, float w, float h) {
  if (!q->data) return 0;
  if (!strcmp(q->type, "dib") && q->size > 40) {                       /* a BMP without its first 14 bytes */
    const unsigned char *s = q->data;
    uint32_t bits = CD_U16(s + 14), used = CD_U32(s + 32), off = 14 + CD_U32(s) + 4 * (used ? used : bits <= 8 ? 1u << bits : 0);
    unsigned char *b = xalloc(q->size + 14);
    uint32_t n = (uint32_t)q->size + 14;
    int id, k;
    b[0] = 'B';
    b[1] = 'M';
    for (k = 0; k < 4; k++) {
      b[2 + k] = (unsigned char)(n >> 8 * k);
      b[10 + k] = (unsigned char)(off >> 8 * k);
    }
    memcpy(b + 14, s, q->size);
    id = image_add(b, (int)n, w, h);
    free(b);
    return id;
  }
  return q->packed || q->size > 0x7FFFFFFF ? 0 : image_add(q->data, (int)q->size, w, h);
}
/* The text a..b of one paragraph without its mark. Fields give their result, a link its address. */
static void d97_shape(D97 *D, Para *p, const CharFmt *cf, const cats_doc_anchor *a, int k, float x, float y, float w, float h);
static void d97_text(D97 *D, Para *p, int a, int b, int *depth, uint16_t *link, Buf *ins) {
  const cats_doc *w = &D->w;
  Doc *d = D->d;
  int k;
  for (k = a; k < b; k++) {
    uint32_t c = w->text[k], f;
    const cats_doc_chr *q = &w->chr[w->cf[k]];
    CharFmt g;
    if (c == 19) {                                                    /* the instruction up to 20, the result up to 21 */
      if (!(*depth)++) {
        ins->n = 0;
        buf_str(ins, "");
        D->code = 1;
      }
      continue;
    }
    if (c == 20) {
      if (*depth == 1) {
        char *h = strstr(ins->p, "HYPERLINK"), *x, *z;
        D->code = 0;
        if (h && (x = strchr(h, '"')) && (z = strchr(x + 1, '"'))) {
          *z = 0;
          *link = (uint16_t)(memchr(h, '\\', (size_t)(x - h)) ? 0 : str_id(x + 1));
        }
      }
      continue;
    }
    if (c == 21) {
      if (*depth && !--*depth) *link = 0, D->code = 0;
      continue;
    }
    if (D->code) {
      if (*depth == 1 && c >= 32) buf_u8(ins, c);
      continue;
    }
    if (!c) continue;
    if (q->hidden) {
      lose(d, _("hidden text"));
      continue;
    }
    if (c == 1 && q->spec) {
      cats_doc_pic pic;
      int id = 0;
      if (q->ole || q->data) continue;
      if (cats_doc_picture(w, q->pic, &pic)) id = d97_image(&pic, (float)pic.w / 20, (float)pic.h / 20);
      if (!id) {
        lose(d, _("pictures in unknown formats"));
        continue;
      }
      g = d97_chr(D, q, 0);
      g.kind = K_IMAGE;
      g.obj = (uint16_t)id;
      g.va = 0;
      Ch t = { 0xFFFC, fmt_id(&g) };
      para_put(p, p->n, &t, 1);
      continue;
    }
    if (c == 2 && q->spec) {
      char *s = NULL;
      if (d97_note(D, k, &s)) {
        g = d97_chr(D, q, 0);
        g.kind = K_NOTE;
        g.obj = (uint16_t)note_add(s);
        g.va = VA_SUPER;
        Ch t = { 0xFFFC, fmt_id(&g) };
        para_put(p, p->n, &t, 1);
        free(s);
      }
      continue;
    }
    if (c == 8 && q->spec) {
      int m, z;
      g = d97_chr(D, q, 0);
      for (m = 0; m < w->nanc && (w->anc[m].hdr || w->anc[m].cp != k); m++) {}
      if (m < w->nanc) for (z = 0; z < w->nshp; z++) if (w->shp[z].spid == w->anc[m].spid) {
            const cats_doc_anchor *n = &w->anc[m];
            d97_shape(D, p, &g, n, z, (float)n->x0 / 20, (float)n->y0 / 20, (float)(n->x1 - n->x0) / 20, (float)(n->y1 - n->y0) / 20);
            break;
          }
      continue;
    }
    if (q->sym) {
      const char *n = q->symf < w->nfont ? w->font[q->symf] : "";
      c = sym_char(n, q->symc);
      g = d97_chr(D, q, 0);
      if (!is_symfont(n) && q->symf < w->nfont) g.font = D->font[q->symf];
      put_cp(p, c, fmt_id(&g));
      continue;
    }
    if (c == 11 || c == 14) c = '\n';
    else if (c == 12) c = '\f';
    else if (c == 30) c = 0x2011;
    else if (c == 31 || (c < 32 && c != 9)) continue;
    int ea = c < 0x80 ? 0 : is_cjk(c) ? 1 : 2;
    if (c >= 0xF000 && c < 0xF100 && q->font[2] < w->nfont) c = sym_char(w->font[q->font[2]], c);
    if (q->caps && ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c < 0xFF && c != 0xF7) || (c >= 0xFF41 && c <= 0xFF5A))) c -= 32;
    f = d97_fmt(D, w->cf[k], ea);
    if (*link) {
      g = *fmt_get(f);
      g.link = *link;
      f = fmt_id(&g);
    }
    put_cp(p, c, f);
  }
}
static Para *d97_make(D97 *D, const cats_doc_par *q);
static int d97_table(D97 *D, int i0, int end);
static Doc *d97_box(D97 *D, int k) {                       /* the text of box k */
  const cats_doc *w = &D->w;
  Doc *d = D->d, *t;
  int cap = D->cap, i, end, depth = 0, a, b;
  uint16_t link = 0;
  Buf ins = {0};
  if (k < 1 || k >= w->ntxbx || D->nest > 2) return NULL;
  D->nest++;
  a = w->story[CATS_DOC_TEXTBOXES] + w->txbx[k - 1];
  b = w->story[CATS_DOC_TEXTBOXES] + w->txbx[k];
  t = D->d = start();
  D->cap = 0;
  memcpy(t->s.st, d->s.st, sizeof t->s.st);
  begin_doc(t);
  for (i = 0; i < w->npar && w->par[i].a < a; i++) {}
  for (end = i; end < w->npar && w->par[end].b <= b; end++) {}
  while (i < end) {
    const cats_doc_par *q = &w->par[i];
    uint32_t c = w->text[q->b - 1];
    if (q->f.in_table) {
      i = d97_table(D, i, end);
      continue;
    }
    Para *p = d97_make(D, q);
    d97_text(D, p, q->a, c == 13 || c == 12 || c == 7 ? q->b - 1 : q->b, &depth, &link, &ins);
    push_para(t, p, &D->cap);
    i++;
  }
  if (t->s.n > 1 && !t->s.p[t->s.n - 1]->n) para_free(t->s.p[--t->s.n]);      /* the end of the story */
  free(ins.p);
  D->d = d;
  D->cap = cap;
  D->nest--;
  return finish(t);
}
static void d97_shape(D97 *D, Para *p, const CharFmt *cf, const cats_doc_anchor *a, int k, float x, float y, float w, float h) {
  const cats_doc_shape *s = &D->w.shp[k];
  Shape o;
  int i;
  if (s->group) {
    float sx = s->gx1 > s->gx0 ? w / (float)(s->gx1 - s->gx0) : 0, sy = s->gy1 > s->gy0 ? h / (float)(s->gy1 - s->gy0) : 0;
    for (i = k + 1; i < D->w.nshp; i++) if (D->w.shp[i].parent == k) {
        const cats_doc_shape *c = &D->w.shp[i];
        d97_shape(D, p, cf, a, i, x + (float)(c->x0 - s->gx0) * sx, y + (float)(c->y0 - s->gy0) * sy, (float)(c->x1 - c->x0) * sx, (float)(c->y1 - c->y0) * sy);
      }
    return;
  }
  memset(&o, 0, sizeof o);
  o.x = x;
  o.y = y;
  o.w = w;
  o.h = h;
  o.hrel = a->hrel;
  o.vrel = a->vrel;
  o.below = a->below;
  o.valign = s->anchor % 3;
  o.fill = s->filled ? s->fill : NO_COLOR;
  o.line = s->lined ? s->line : NO_COLOR;
  o.lw = (float)s->lw / 12700;
  o.z = k;
  o.up = s->flipy != s->flipx;
  for (i = 0; i < 4; i++) o.in[i] = (float)s->ins[i] / 12700 + (s->lined ? o.lw / 2 : 0);
  o.kind = s->type == 20 || s->type == 32 ? SH_LINE : s->type == 2 || s->type == 176 || s->type == 116 ? SH_ROUND : s->type == 3 || s->type == 120 ? SH_OVAL : s->type == 1 || s->type == 202 || s->type == 75 || s->type == 109 || s->text ? SH_RECT : SH_PLAIN;
  if (s->blip) {
    cats_doc_pic pic;
    if (cats_doc_blip(&D->w, s->blip, &pic)) o.image = d97_image(&pic, w, h);
    if (!o.image) lose(D->d, _("pictures in unknown formats"));
    if (o.image && s->fill == 0xFFFFFF) o.fill = NO_COLOR;
  }
  if (s->wordart && *s->wordart && h > 1) {               /* letters as large as their frame */
    float n, pt = h > 400 ? 400 : h;
    CharFmt f = *cf;
    const char *z = s->wordart;
    int c;
    f.kind = K_TEXT;
    f.obj = 0;
    f.font = (uint16_t)str_id(*s->wafont ? s->wafont : "ＭＳ Ｐゴシック");
    f.hps = (uint16_t)CLAMP((int)(pt * 2), 2, 800);
    f.color = s->filled ? s->fill : s->line;
    n = text_width(z, f.font, pt);
    f.sc = n > 0 ? (uint16_t)CLAMP((int)(w / n * 100), 1, 600) : 0;
    o.text = start();
    Para *q = o.text->s.p[0];
    memset(&q->pf, 0, sizeof q->pf);
    q->pf.line = CLAMP((int)(h * 20), 1, 31680);
    q->pf.rule = LINE_EXACT;
    while ((c = u8_get(&z))) if (c >= 32) put_cp(q, (uint32_t)c, fmt_id(&f));
    q->ef = fmt_id(&f);
    memset(o.in, 0, sizeof o.in);
    o.kind = SH_PLAIN;
  }
  else if (s->text) o.text = d97_box(D, s->text);
  if (o.kind == SH_PLAIN && !o.text && !o.image) {
    lose(D->d, _("some shapes"));
    return;
  }
  CharFmt f = *cf;
  f.kind = K_SHAPE;
  f.va = 0;
  if (!(f.obj = (uint16_t)shape_add(&o))) return;
  Ch t = { 0xFFFC, fmt_id(&f) };
  para_put(p, p->n, &t, 1);
}
static int d97_edge_id(const cats_doc_brc *b) {
  Edge e = { b->color == CATS_DOC_AUTO ? NO_COLOR : b->color, ED_SINGLE, b->width, b->space, 0 };
  if (b->none) return 0;
  switch (b->type) {
  case 0:
    return 0;
  case 3:
    e.kind = ED_DOUBLE;
    break;
  case 6:
    e.kind = ED_DOTTED;
    break;
  case 7:
    e.kind = ED_DASHED;
    break;
  case 8:
    e.kind = ED_DOTDASH;
    break;
  case 9:
    e.kind = ED_DOTDOT;
    break;
  case 10:
    e.kind = ED_TRIPLE;
    break;
  case 22:
    e.kind = ED_DASHGAP;
    break;
  default:
    if (b->type >= 11 && b->type <= 19) e.kind = b->type % 3 == 2 ? ED_THINTHICK : ED_THICKTHIN;
  }
  if (!e.sz) e.sz = 2;
  return edge_id(&e);
}
static Para *d97_make(D97 *D, const cats_doc_par *q) {
  Para *p = para_new(D->d, ST_NORMAL);
  int sti = q->f.istd < D->w.nsty ? D->w.sty[q->f.istd].sti : 0;
  p->pf = d97_para(D, &q->f);
  p->pf.style = (uint8_t)(sti >= 1 && sti <= 3 ? ST_H1 + sti - 1 : sti == 62 ? ST_TITLE : sti == 74 ? ST_SUBTITLE : sti == 34 ? ST_CAPTION : sti >= 19 && sti <= 21 ? ST_TOC1 + sti - 19 : ST_NORMAL);
  if (q->f.list) d97_list(D, &q->f, &D->w.chr[q->mark], &p->pf);
  for (int k = 0; k < 5; k++) p->pf.edge[k] = (uint16_t)d97_edge_id(&q->f.brc[k]);
  p->pf.shd = q->f.shade == CATS_DOC_AUTO ? 0 : q->f.shade + 1;
  p->ef = d97_fmt(D, (int)q->mark, 0);
  return p;
}
/* Header and footer as one line of text with tokens for the fields. */
static int d97_header(D97 *D, int k, uint8_t *align, uint32_t *look) {
  const cats_doc *w = &D->w;
  int base = w->story[CATS_DOC_HEADERS], a, b, i, code = 0, skip = 0, id;
  Buf t = {0}, in = {0};
  if (k + 1 > w->nhdr) return 0;
  a = base + w->hdr[k];
  b = base + w->hdr[k + 1];
  if (b > w->n) b = w->n;
  buf_str(&t, "");
  buf_str(&in, "");
  for (i = a; i < b; i++) {
    uint32_t c = w->text[i];
    if (c == 19) {
      code = 1;
      in.n = 0;
      buf_str(&in, "");
    } else if (c == 20 || c == 21) {
      if (code) {
        size_t n = t.n;
        field_token(&t, in.p);
        skip = t.n > n;
      }
      code = 0;
      if (c == 21) skip = 0;
    } else if (code) {
      if (c >= 32) buf_u8(&in, c);
    } else if (!skip && c >= 32) {
      if (!*look && c != 32) {
        CharFmt f = d97_chr(D, &w->chr[w->cf[i]], is_cjk(c));
        f.va = f.u = f.s = 0;
        *look = fmt_id(&f) + 1;
      }
      buf_u8(&t, c);
    }
    else if ((c == 9 || c == 13) && t.n && t.p[t.n - 1] != ' ' && i + 2 < b) buf_str(&t, " ");
    else if ((c == 1 || c == 8) && w->chr[w->cf[i]].spec) lose(D->d, _("pictures and tables in headers/footers"));
  }
  while (t.n && t.p[t.n - 1] == ' ') t.p[--t.n] = 0;
  for (i = 0; i < w->npar; i++) if (a >= w->par[i].a && a < w->par[i].b) *align = (uint8_t)(w->par[i].f.align == 1 ? AL_CENTER : w->par[i].f.align == 2 ? AL_RIGHT : AL_LEFT);
  for (i = a; i < b; i++) if (w->text[i] == 19 || w->text[i] >= 32) {                       /* page numbers in a frame of their own */
      int j;
      for (j = 0; j < w->npar; j++) if (i >= w->par[j].a && i < w->par[j].b && w->par[j].f.frame) *align = (uint8_t)(w->par[j].f.fx == -4 ? AL_CENTER : w->par[j].f.fx == -8 ? AL_RIGHT : *align);
      break;
    }
  id = t.n ? str_id(t.p) : 0;
  free(t.p);
  free(in.p);
  return id;
}
/* Rows with edges of their own become one grid. */
static int d97_edge(const int32_t *x, int n, int32_t v) {
  int i;
  for (i = 0; i < n; i++) if (abs(x[i] - v) <= 12) return i;
  return -1;
}
static int d97_table(D97 *D, int i0, int end) {
  cats_doc *w = &D->w;
  Doc *d = D->d;
  int i, e, k, c, n = 0, depth = 0;
  int32_t x[MAX_TCOLS + 1];
  uint16_t link = 0;
  Buf ins = {0};
  RTable tb;
  for (e = i0; e < end && w->par[e].f.in_table; e++) {
    const cats_doc_row *r = w->par[e].row;
    if (!r || w->par[e].f.depth > 1) continue;
    for (k = 0; k <= r->n; k++) if (d97_edge(x, n, r->x[k]) < 0 && n <= MAX_TCOLS) {
        for (c = n++; c > 0 && x[c - 1] > r->x[k]; c--) x[c] = x[c - 1];
        x[c] = r->x[k];
      }
  }
  memset(&tb, 0, sizeof tb);
  if (n > 1) {
    tb.ngrid = n - 1;
    for (k = 0; k < n - 1; k++) tb.grid[k] = x[k + 1] - x[k];
  }
  for (i = i0; i < e;) {
    int z = i, cell = 0;
    while (z < e && !(w->par[z].row && w->par[z].f.depth <= 1)) z++;
    const cats_doc_row *r = z < e ? w->par[z].row : NULL;
    if (r && !tb.margin) {
      tb.margin = 1;
      for (k = 0; k < 4; k++) tb.pad[k] = r->pad[k] >= 0 ? r->pad[k] : k & 1 ? r->gap : 0;
      if (n > 0) tb.ind = x[0] + tb.pad[1];
    }
    rt_row(&tb);
    if (r) tb.r[tb.n - 1].h = r->height;
    if (r && r->align && !tb.align) tb.align = r->align == 1 ? AL_CENTER : AL_RIGHT;
    RCell *o = NULL;
    for (; i < z; i++) {
      const cats_doc_par *q = &w->par[i];
      if (q->f.depth > 1) lose(d, _("nested tables"));
      if (q->f.inner_end) continue;
      if (!o) {
        o = rt_cell(&tb);
        if (r && cell < r->n) {
          const cats_doc_cell *s = &r->c[cell];
          int a = d97_edge(x, n, r->x[cell]), b = d97_edge(x, n, r->x[cell + 1]);
          o->span = a >= 0 && b > a ? b - a : 1;
          o->shade = s->shade;
          o->vm = s->vfirst ? 1 : s->vmerge ? 2 : 0;
          for (k = 0; k < 4; k++) {
            const cats_doc_brc *u = &s->brc[k];
            if (u->none || !u->type) u = &r->brc[k == 0 && i0 < i && tb.n > 1 ? 4 : k == 2 && z + 1 < e ? 4 : k == 1 && cell ? 5 : k == 3 && cell + 1 < r->n ? 5 : k];
            o->edge[k] = (uint16_t)d97_edge_id(u);
            if (s->pad[k] >= 0) {
              o->pad[k] = s->pad[k];
              o->pads |= (uint8_t)(1 << k);
            }
          }
          o->valign = s->valign;
        }
      }
      Para *p = d97_make(D, q);
      d97_text(D, p, q->a, q->b - 1, &depth, &link, &ins);
      if (r && cell < r->n && r->c[cell].merged) para_free(p);
      else rc_add(o, p);
      if (w->text[q->b - 1] == 7 && q->f.depth <= 1) {
        cell++;
        o = NULL;
      }
    }
    if (r && r->header && tb.n == 1) tb.header = 1;
    i = z < e ? z + 1 : e;
  }
  free(ins.p);
  rt_done(d, &tb, &D->cap);
  return e > i0 ? e : i0 + 1;
}
Doc *doc97_read(const unsigned char *data, size_t size, char *err, size_t ecap) {
  D97 D;
  cats_doc *w = &D.w;
  int i, k, r, depth = 0, main_end;
  uint16_t link = 0;
  Buf ins = {0};
  memset(&D, 0, sizeof D);
  if ((r = cats_doc_decode(data, size, w)) != CATS_DOC_OK) {
    if (r == CATS_DOC_ERR_ENCRYPTED) snprintf(err, ecap, _("Documents with a password are not supported"));
    else if (r == CATS_DOC_ERR_OLD) snprintf(err, ecap, _("Documents of Word 95 or older are not supported"));
    return NULL;
  }
  Doc *d = D.d = start();
  D.font = xalloc(sizeof *D.font * (size_t)(w->nfont + 1));
  for (i = 0; i < w->nfont; i++) D.font[i] = (uint16_t)str_id(*w->font[i] ? w->font[i] : "Times New Roman");
  for (i = 0; i < 3; i++) D.fc[i] = xalloc(sizeof(uint32_t) * (size_t)(w->nchr + 1));
  if (w->nsec) {
    const cats_doc_sec *s = &w->sec[0];
    PageSetup *g = &d->s.pg;
    if (w->nsec > 1) lose(d, _("page setup of each section"));
    g->w = CLAMP(s->w, 2000, 31680);
    g->h = CLAMP(s->h, 2000, 31680);
    g->l = CLAMP(s->left + s->gutter, 0, 15000);
    g->r = CLAMP(s->right, 0, 15000);
    g->t = CLAMP(abs(s->top), 0, 15000);
    g->b = CLAMP(abs(s->bottom), 0, 15000);
    if (g->l + g->r > g->w - 1000) g->l = g->r = (g->w - 1000) / 2;
    if (g->t + g->b > g->h - 1000) g->t = g->b = (g->h - 1000) / 2;
    g->cols = CLAMP(s->cols, 1, 8);
    g->gap = CLAMP(s->gap, 0, 2880);
    g->sep = s->sep;
    while (g->cols > 1 && page_colw(g) < 900) g->cols--;
    g->grid = s->grid ? CLAMP(s->pitch, 0, 31680) : 0;
    g->cspace = s->grid == 1 || s->grid == 3 ? s->cspace ? s->cspace : 1 : 0;
    g->tab = CLAMP(w->deftab, 0, 31680);
    g->press = w->press > 0;
    g->bal = g->addsp = 1;
    g->hd = CLAMP(s->header, 0, 15000);
    g->fd = CLAMP(s->footer, 0, 15000);
    g->outdent = g->brkmark = 1;
  }
  for (i = 0; i < w->nsty; i++) {                                         /* the built-in styles take the look of the file */
    const cats_doc_style *s = &w->sty[i];
    k = s->kind != 1 ? -1 : s->sti == 0 ? ST_NORMAL : s->sti <= 3 ? ST_H1 + s->sti - 1 : s->sti == 62 ? ST_TITLE : s->sti == 74 ? ST_SUBTITLE : s->sti == 34 ? ST_CAPTION : s->sti >= 19 && s->sti <= 21 ? ST_TOC1 + s->sti - 19 : -1;
    if (k < 0) continue;
    d->s.st[k].cf = d97_chr(&D, &s->chr, 1);
    d->s.st[k].pf = d97_para(&D, &s->pap);
    d->s.st[k].pf.style = (uint8_t)k;
    d->s.st[k].pf.pgbrk = 0;
  }
  begin_doc(d);
  main_end = w->story[1];
  int end = 0;
  while (end < w->npar && w->par[end].a < main_end) end++;
  for (i = 0; i < end;) {
    const cats_doc_par *q = &w->par[i];
    if (q->f.in_table) {
      i = d97_table(&D, i, end);
      continue;
    }
    uint32_t c = w->text[q->b - 1];
    if (c == 13 && i + 1 < end && !w->par[i + 1].f.in_table) {             /* hidden with its mark: not there at all */
      for (k = q->a; k < q->b && w->chr[w->cf[k]].hidden; k++) {}
      if (k == q->b) {
        lose(d, _("hidden text"));
        i++;
        continue;
      }
    }
    Para *p = d97_make(&D, q);
    d97_text(&D, p, q->a, c == 13 || c == 12 || c == 7 ? q->b - 1 : q->b, &depth, &link, &ins);
    if (c == 12 && i + 1 < end) put_cp(p, '\f', p->ef);
    push_para(d, p, &D.cap);
    i++;
  }
  if (w->nhdr >= 12) {
    d->s.hdr = d97_header(&D, 7, &d->s.hal, &d->s.hfmt);
    d->s.pg.first = w->nsec && w->sec[0].title;
    int a = w->story[CATS_DOC_HEADERS] + w->hdr[7], b = w->story[CATS_DOC_HEADERS] + w->hdr[8];
    float sum = 0, asc, h;
    for (i = 0; i < w->npar; i++) if (w->par[i].a >= a && w->par[i].b < b) {              /* the last mark is not part of it */
        CharFmt f = d97_chr(&D, &w->chr[w->par[i].mark], 0);
        if (!word_metrics(f.font, f.b, f.i, &asc, &h)) font_metrics(f.font, f.b, f.i, &asc, &h);
        sum += h * (float)f.hps / 2;
      }
    d->s.pg.hh = (int)(sum * 20 + .5f);
    d->s.ftr = d97_header(&D, 9, &d->s.fal, &d->s.ffmt);
  }
  if (w->story[CATS_DOC_COMMENTS + 1] > w->story[CATS_DOC_COMMENTS]) lose(d, _("Comment"));
  free(ins.p);
  free(D.font);
  for (i = 0; i < 3; i++) free(D.fc[i]);
  cats_doc_free(w);
  return finish(d);
}

/* ── HTML ──────────────────────────────────────────────────────────── */
static void b64(Buf *b, const unsigned char *p, int n) {
  static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int i;
  for (i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    char t[4] = { a[v >> 18], a[v >> 12 & 63], i + 1 < n ? a[v >> 6 & 63] : '=', i + 2 < n ? a[v & 63] : '=' };
    buf_add(b, t, 4);
  }
}
static void h_span(Buf *b, const CharFmt *f, const CharFmt *s) {
  buf_str(b, "<span style=\"");
  if (f->font != s->font) {
    buf_str(b, "font-family:'");
    esc(b, str_get(f->font));
    buf_fmt(b, "',%s;", font_serif(str_get(f->font)) ? "serif" : "sans-serif");
  }
  if (f->hps != s->hps) buf_fmt(b, "font-size:%gpt;", f->hps / 2.);
  if (f->b != s->b) buf_fmt(b, "font-weight:%s;", f->b ? "bold" : "normal");
  if (f->i != s->i) buf_fmt(b, "font-style:%s;", f->i ? "italic" : "normal");
  if (f->u || f->s) buf_fmt(b, "text-decoration:%s%s;", f->u == U_DOUBLE ? "underline double " : f->u == U_DOTTED ? "underline dotted " : f->u ? "underline " : "", f->s ? "line-through" : "");
  if (f->color != s->color && f->color != NO_COLOR) buf_fmt(b, "color:#%06x;", f->color);
  if (f->hilite != NO_COLOR) buf_fmt(b, "background-color:#%06x;", f->hilite);
  if (f->va) buf_fmt(b, "vertical-align:%s;font-size:.65em;", f->va == VA_SUPER ? "super" : "sub");
  buf_str(b, "\">");
}
static void h_para(Buf *b, const Doc *d, const Para *p, const char *tag, int *notes) {
  static const char *const al[4] = { "left", "center", "right", "justify" };
  const ParaFmt *f = &p->pf, *s = &d->s.st[f->style].pf;
  int i, e;
  buf_fmt(b, "<%s", tag);
  if (f->style > ST_H3) buf_fmt(b, " class=\"%s\"", style_docx[f->style][0]);
  if (p->bm) buf_fmt(b, " id=\"_wc%u\"", p->bm);
  buf_str(b, " style=\"");
  if (f->align != (f->style ? s->align : AL_LEFT)) buf_fmt(b, "text-align:%s;", al[f->align & 3]);
  if (!f->list && f->left != s->left) buf_fmt(b, "margin-left:%gpt;", f->left / 20.);
  if (!f->list && f->first != s->first) buf_fmt(b, "text-indent:%gpt;", f->first / 20.);
  if (f->rule) buf_fmt(b, "line-height:%gpt;", f->line / 20.);
  else if (f->line != s->line || s->rule) buf_fmt(b, "line-height:%g;", f->line * .013 / 2.4);
  if (f->pgbrk) buf_str(b, "page-break-before:always;");
  buf_str(b, "\">");
  for (i = 0; i < p->n; i = e) {
    const CharFmt *c = fmt_get(p->t[i].f);
    for (e = i + 1; e < p->n && p->t[e].f == p->t[i].f && !c->kind; e++) {}
    if (c->link) {
      buf_str(b, "<a href=\"");
      esc(b, str_get(c->link));
      buf_str(b, "\">");
    }
    if (c->kind == K_IMAGE) {
      Image *im = image_get(c->obj);
      if (im) {
        buf_fmt(b, "<img style=\"width:%gpt;height:%gpt\" src=\"data:image/%s;base64,", im->w, im->h, !strcmp(im->ext, "jpg") ? "jpeg" : im->ext);
        b64(b, im->data, im->len);
        buf_str(b, "\" alt=\"\">");
      }
    }
    else if (c->kind == K_SHAPE) {}
    else if (c->kind == K_NOTE) {
      ++*notes;
      buf_fmt(b, "<sup><a href=\"#fn%d\" id=\"fr%d\">%d</a></sup>", *notes, *notes, *notes);
    }
    else {
      CharFmt q = *c;
      int k;
      q.link = 0;
      int span = memcmp(&q, &d->s.st[f->style].cf, sizeof q) != 0;
      if (span) h_span(b, c, &d->s.st[f->style].cf);
      for (k = i; k < e; k++) {
        uint32_t u = p->t[k].c;
        if (u == '\n') buf_str(b, "<br>");
        else if (u == '\f') buf_str(b, "<br style=\"page-break-after:always\">");
        else if (u == '\t') buf_str(b, "<span style=\"white-space:pre\">\t</span>");
        else if (u == ' ' && k + 1 < e && p->t[k + 1].c == ' ') buf_str(b, "&nbsp;");
        else esc_cp(b, u);
      }
      if (span) buf_str(b, "</span>");
    }
    if (c->link) buf_str(b, "</a>");
  }
  if (!p->n) buf_str(b, "<br>");
  buf_fmt(b, "</%s>\n", tag);
}
void html_write(const Doc *d, Buf *b) {
  static const char *const tag[ST_COUNT] = { "p", "h1", "h2", "h3", "p", "p", "blockquote", "pre", "p", "p", "p", "p" };
  static const char *const al[4] = { "left", "center", "right", "justify" };
  int i, k, lv = 0, kind[9] = {0}, notes = 0, r, c;
  buf_str(b, "<!DOCTYPE html>\n<html lang=\"ja\"><head><meta charset=\"utf-8\"><title>");
  esc(b, str_get(d->s.title));
  buf_fmt(b, "</title><style>\n@page{margin:%gpt %gpt %gpt %gpt}\nbody{max-width:%gpt;margin:2em auto;padding:0 1em}\ntable{border-collapse:collapse;margin:4pt 0}td{padding:2pt 5pt;vertical-align:top}table.b td{border:1px solid #444}\nli>p{margin:0;display:inline}\n", d->s.pg.t / 20., d->s.pg.r / 20., d->s.pg.b / 20., d->s.pg.l / 20., (d->s.pg.w - d->s.pg.l - d->s.pg.r) / 20.);
  if (d->s.pg.cols > 1) buf_fmt(b, "@media print,(min-width:600px){body{column-count:%d;column-gap:%gpt%s}}\n", d->s.pg.cols, d->s.pg.gap / 20., d->s.pg.sep ? ";column-rule:1px solid #888" : "");
  for (i = 0; i < ST_COUNT; i++) {
    const Style *s = &d->s.st[i];
    buf_fmt(b, i <= ST_H3 ? "%s{" : ".%s{", i <= ST_H3 ? tag[i] : style_docx[i][0]);
    buf_str(b, "font-family:'");
    esc(b, str_get(s->cf.font));
    buf_fmt(b, "',%s;font-size:%gpt;font-weight:%s;font-style:%s;text-align:%s;margin:%gpt 0 %gpt %gpt;line-height:%g;", i == ST_CODE ? "monospace" : font_serif(str_get(s->cf.font)) ? "serif" : "sans-serif", s->cf.hps / 2., s->cf.b ? "bold" : "normal", s->cf.i ? "italic" : "normal", al[s->pf.align & 3], s->pf.before / 20., s->pf.after / 20., s->pf.left / 20., (s->pf.rule ? 240 : s->pf.line) * .013 / 2.4);
    if (s->cf.color != NO_COLOR) buf_fmt(b, "color:#%06x", s->cf.color);
    buf_str(b, "}\n");
  }
  buf_str(b, "</style></head><body>\n");
  for (i = 0; i <= d->s.n;) {
    const Para *p = i < d->s.n ? d->s.p[i] : NULL;
    int want = p && p->pf.list && !p->tbl ? p->pf.lvl + 1 : 0;
    while (lv > want || (lv && lv == want && kind[lv - 1] != p->pf.list)) buf_fmt(b, "</li></%s>\n", kind[--lv] == LS_BULLET ? "ul" : "ol");
    if (!p) break;
    if (p->tbl) {
      const Table *t = tbl_find(d, p->tbl);
      int id = p->tbl;
      if (!t) {
        i++;
        continue;
      }
      buf_fmt(b, "<table%s>\n", t->borders ? " class=\"b\"" : "");
      for (r = 0; r < t->rows; r++) {
        buf_str(b, "<tr>");
        for (c = 0; c < t->cols; c++) {
          const Cell *e = &CELL(t, r, c);
          int w = 0;
          if (!e->cs) continue;
          for (k = c; k < c + e->cs; k++) w += t->colw[k];
          buf_fmt(b, "<td style=\"width:%gpt;", w / 20.);
          if (e->shade != NO_COLOR) buf_fmt(b, "background-color:#%06x", e->shade);
          buf_str(b, "\"");
          if (e->cs > 1) buf_fmt(b, " colspan=\"%d\"", e->cs);
          if (e->rs > 1) buf_fmt(b, " rowspan=\"%d\"", e->rs);
          buf_str(b, ">");
          for (; i < d->s.n && d->s.p[i]->tbl == id && d->s.p[i]->row == r && d->s.p[i]->col == c; i++) h_para(b, d, d->s.p[i], tag[d->s.p[i]->pf.style], &notes);
          buf_str(b, "</td>");
        }
        buf_str(b, "</tr>\n");
      }
      buf_str(b, "</table>\n");
      continue;
    }
    if (want) {
      if (lv == want) buf_str(b, "</li>\n");
      while (lv < want) {
        kind[lv++] = p->pf.list;
        buf_str(b, p->pf.list == LS_BULLET ? "<ul>" : "<ol>");
        if (lv < want) buf_str(b, "<li>");
      }
      buf_str(b, "<li>");
    }
    h_para(b, d, p, tag[p->pf.style], &notes);
    i++;
  }
  if (notes) {
    int n = 0;
    buf_str(b, "<hr><div style=\"font-size:9pt\">\n");
    for (i = 0; i < d->s.n; i++) for (k = 0; k < d->s.p[i]->n; k++) {
        const CharFmt *f = fmt_get(d->s.p[i]->t[k].f);
        if (f->kind == K_NOTE) {
          n++;
          buf_fmt(b, "<p id=\"fn%d\"><a href=\"#fr%d\">%d</a> ", n, n, n);
          esc(b, note_get(f->obj)->text);
          buf_str(b, "</p>\n");
        }
      }
    buf_str(b, "</div>\n");
  }
  buf_str(b, "</body></html>\n");
}

static uint32_t css_color(const char *s) {
  static const struct {
    const char *n;
    uint32_t c;
  } T[] = { {"black", 0}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000}, {"blue", 0x0000FF}, {"yellow", 0xFFFF00}, {"gray", 0x808080}, {"grey", 0x808080}, {"orange", 0xFFA500}, {"purple", 0x800080}, {"navy", 0x000080}, {"teal", 0x008080} };
  size_t i;
  int r, g, b;
  char h[7];
  while (*s == ' ') s++;
  if (*s == '#') {
    size_t n = strspn(s + 1, "0123456789abcdefABCDEF");
    if (n == 3) {
      snprintf(h, 7, "%c%c%c%c%c%c", s[1], s[1], s[2], s[2], s[3], s[3]);
      return hexcol(h);
    }
    if (n == 6) {
      memcpy(h, s + 1, 6);
      h[6] = 0;
      return hexcol(h);
    }
    return NO_COLOR;
  }
  if (sscanf(s, "rgb(%d,%d,%d", &r, &g, &b) == 3 || sscanf(s, "rgba(%d,%d,%d", &r, &g, &b) == 3) return (uint32_t)((r & 255) << 16 | (g & 255) << 8 | (b & 255));
  for (i = 0; i < sizeof T / sizeof *T; i++) if (!strncmp(s, T[i].n, strlen(T[i].n))) return T[i].c;
  return NO_COLOR;
}
static double css_pt(const char *s, double em) {
  char *e;
  double v = strtod(s, &e);
  if (e == s) return -1;
  if (!strncmp(e, "px", 2)) return v * .75;
  if (!strncmp(e, "em", 2) || !strncmp(e, "rem", 3)) return v * em;
  if (*e == '%') return v * em / 100;
  if (!strncmp(e, "mm", 2)) return v * 72 / 25.4;
  if (!strncmp(e, "cm", 2)) return v * 72 / 2.54;
  if (!strncmp(e, "in", 2)) return v * 72;
  return v;
}
static void css_apply(const char *css, CharFmt *f, ParaFmt *p, float *w, float *h, uint32_t *cell) {
  char k[40], v[200];
  double x;
  while (*css) {
    size_t n = strcspn(css, ":;"), a = 0, i;
    const char *q;
    while (a < n && (unsigned char)css[a] <= ' ') a++;
    for (i = 0; a + i < n && i < 39 && (unsigned char)css[a + i] > ' '; i++) k[i] = (char)(css[a + i] | (css[a + i] >= 'A' && css[a + i] <= 'Z' ? 32 : 0));
    k[i] = 0;
    css += n;
    if (*css != ':') {
      if (*css) css++;
      continue;
    }
    css++;
    while (*css == ' ') css++;
    n = strcspn(css, ";");
    i = n < 199 ? n : 199;
    memcpy(v, css, i);
    v[i] = 0;
    css += n;
    if (*css) css++;
    if (!strcmp(k, "font-weight")) f->b = !strncmp(v, "bold", 4) || atoi(v) >= 600;
    else if (!strcmp(k, "font-style")) f->i = strstr(v, "italic") || strstr(v, "oblique");
    else if (!strncmp(k, "text-decoration", 15)) {
      if (strstr(v, "underline")) f->u = strstr(v, "double") ? U_DOUBLE : strstr(v, "dotted") ? U_DOTTED : U_SINGLE;
      if (strstr(v, "line-through")) f->s = 1;
      if (!strncmp(v, "none", 4)) f->u = f->s = 0;
    }
    else if (!strcmp(k, "color")) f->color = css_color(v);
    else if (!strncmp(k, "background", 10)) {
      if (cell) *cell = css_color(v);
      else f->hilite = css_color(v);
    }
    else if (!strcmp(k, "font-size")) {
      if (!(f->va && strstr(v, "em")) && (x = css_pt(v, f->hps / 2.)) > 0 && x < 400) f->hps = (uint16_t)(x * 2 + .5);
    }
    else if (!strcmp(k, "font-family")) {
      q = v;
      while (*q == ' ' || *q == '\'' || *q == '"') q++;
      n = strcspn(q, ",'\"");
      if (n && n < 90) {
        char nm[96];
        memcpy(nm, q, n);
        nm[n] = 0;
        if (strcmp(nm, "serif") && strcmp(nm, "sans-serif") && strcmp(nm, "inherit") && strcmp(nm, "system-ui")) f->font = (uint16_t)str_id(nm);
      }
    }
    else if (!strcmp(k, "vertical-align")) f->va = !strncmp(v, "super", 5) ? VA_SUPER : !strncmp(v, "sub", 3) ? VA_SUB : f->va;
    else if (p && !strcmp(k, "text-align")) p->align = !strncmp(v, "center", 6) ? AL_CENTER : !strncmp(v, "right", 5) ? AL_RIGHT : !strncmp(v, "justify", 7) ? AL_JUSTIFY : AL_LEFT;
    else if (p && !strcmp(k, "text-indent")) {
      x = strtod(v, NULL) < 0 ? -css_pt(v + strspn(v, " -"), f->hps / 2.) : css_pt(v, f->hps / 2.);
      if (x > -500 && x < 500) p->first = (int)(x * 20);
    }
    else if (p && !strcmp(k, "margin-left")) {
      if ((x = css_pt(v, f->hps / 2.)) >= 0 && x < 1000) p->left = (int)(x * 20);
    }
    else if (p && !strncmp(k, "page-break-before", 17)) p->pgbrk = !strncmp(v, "always", 6);
    else if (!strcmp(k, "width") && w) {
      if ((x = css_pt(v, 0)) > 0) *w = (float)x;
    }
    else if (!strcmp(k, "height") && h) {
      if ((x = css_pt(v, 0)) > 0) *h = (float)x;
    }
  }
}
static int unb64(const char *s, Buf *b) {
  uint32_t v = 0;
  int n = 0;
  for (; *s; s++) {
    int c = *s, k = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (k < 0) continue;
    v = v << 6 | (uint32_t)k;
    if (++n % 4 == 0) {
      char t[3] = { (char)(v >> 16), (char)(v >> 8), (char)v };
      buf_add(b, t, 3);
      v = 0;
    }
  }
  if (n % 4 == 2) {
    char t = (char)(v >> 4);
    buf_add(b, &t, 1);
  }
  else if (n % 4 == 3) {
    char t[2] = { (char)(v >> 10), (char)(v >> 2) };
    buf_add(b, t, 2);
  }
  return b->n > 0;
}
typedef struct {
  char tag[16];
  CharFmt f;
  ParaFmt p;
  int pre;
} HtS;
static int h_note(const char *src, int n, Buf *b) {                           /* text of a footnote written by html_write */
  char k[32];
  const char *p, *e;
  snprintf(k, sizeof k, "<p id=\"fn%d\">", n);
  if (!(p = strstr(src, k)) || !(p = strstr(p, "</a> ")) || !(e = strstr(p, "</p>"))) return 0;
  for (p += 5; p < e;) buf_u8(b, (uint32_t)next_cp(&p, e));
  buf_str(b, "");
  return 1;
}
Doc *html_read(const unsigned char *data, size_t size) {
  char *src = to_utf8(data, size), *css = xalloc(8192);
  Xml x;
  int e, sp = 0, cap = 0, i, list[9] = {0}, lnum[9] = {0}, lv = 0, nextnum = 1, tdepth = 0, li = 0, title = 0;
  HtS st[200];
  Para *p = NULL;
  RTable tb;
  uint32_t nbm = 0;
  Buf ttl = {0};
  Doc *d = start();
  begin_doc(d);
  memset(&x, 0, sizeof x);
  memset(&tb, 0, sizeof tb);
  memset(st, 0, sizeof st);
  x.p = src;
  x.e = src + strlen(src);
  st[0].f = d->s.st[ST_NORMAL].cf;
  st[0].p = d->s.st[ST_NORMAL].pf;
  st[0].p.align = AL_LEFT;
#define T(s) !strcmp(x.name, s)
#define NEED() do { if (!p) { p = para_new(d, ST_NORMAL); p->pf = st[sp].p; p->ef = fmt_id(&st[sp].f); if (lv && !tdepth) { p->pf.lvl = (uint8_t)(lv - 1); p->pf.left = 420 * lv; if (li) { p->pf.list = (uint8_t)list[lv - 1]; p->pf.num = (uint16_t)lnum[lv - 1]; p->pf.first = -420; li = 0; } else p->pf.first = 0; } } } while (0)
#define END() do { if (p) { while (p->n && p->t[p->n - 1].c == ' ') p->n--; if (tdepth && tb.n && tb.r[tb.n - 1].n) rc_add(&tb.r[tb.n - 1].c[tb.r[tb.n - 1].n - 1], p); else push_para(d, p, &cap); p = NULL; } } while (0)
  while ((e = xml_next(&x))) {
    for (i = 0; x.name[i]; i++) if (x.name[i] >= 'A' && x.name[i] <= 'Z') x.name[i] += 32;
    if (e == X_OPEN) {
      int blk = T("p") || T("div") || T("h1") || T("h2") || T("h3") || T("h4") || T("h5") || T("h6") || T("blockquote") || T("pre") || T("li") || T("ul") || T("ol") || T("table") || T("section") || T("article") || T("header") || T("footer") || T("body") || T("dt") || T("dd") || T("tr") || T("td") || T("th") || T("hr");
      if (T("style") || T("script")) {
        const char *end = T("style") ? "</style" : "</script";
        size_t l = strlen(end);
        if (x.pend) continue;
        while (x.p < x.e && !((size_t)(x.e - x.p) >= l && same_ci(x.p, end, l))) x.p++;
        continue;
      }
      if (T("title")) {
        title = 1;
        continue;
      }
      if (T("p") && xml_attr(&x, "id", css, 16) && !strncmp(css, "fn", 2) && css[2] >= '0' && css[2] <= '9' && strstr(x.p, "</p>")) {
        END();
        x.p = strstr(x.p, "</p>") + 4;
        continue;
      }
      if (T("a") && xml_attr(&x, "href", css, 64) && !strncmp(css, "#fn", 3) && strstr(x.p, "</a>")) {
        Buf nt = {0};
        if (h_note(src, atoi(css + 3), &nt)) {
          NEED();
          CharFmt f = st[sp].f;
          f.kind = K_NOTE;
          f.va = VA_SUPER;
          f.link = 0;
          f.obj = (uint16_t)note_add(nt.p);
          Ch c = { 0xFFFC, fmt_id(&f) };
          para_put(p, p->n, &c, 1);
          x.p = strstr(x.p, "</a>") + 4;
          free(nt.p);
          continue;
        }
      }
      if (blk) END();
      if (T("br")) {
        x.pend = 0;
        NEED();
        xml_attr(&x, "style", css, 8192);
        put_cp(p, strstr(css, "page-break-after:always") ? '\f' : '\n', fmt_id(&st[sp].f));
        continue;
      }
      if (T("img")) {
        char *at = xalloc((size_t)(x.ae - x.as) + 1), *q;
        float w = 0, h = 0;
        Buf im = {0};
        int id = 0;
        CharFmt f = st[sp].f;
        x.pend = 0;
        w = (float)xml_int(&x, "width", 0) * .75f;
        h = (float)xml_int(&x, "height", 0) * .75f;
        xml_attr(&x, "style", css, 8192);
        css_apply(css, &f, NULL, &w, &h, NULL);
        xml_attr(&x, "src", at, (size_t)(x.ae - x.as) + 1);
        if (!strncmp(at, "data:image/", 11) && (q = strstr(at, "base64,")) && unb64(q + 7, &im) && im.n < 0x7FFFFFFF) id = image_add((unsigned char *)im.p, (int)im.n, h > 0 ? w : 0, w > 0 ? h : 0);
        if (id) {
          NEED();
          f = st[sp].f;
          f.kind = K_IMAGE;
          f.obj = (uint16_t)id;
          f.va = 0;
          Ch c = { 0xFFFC, fmt_id(&f) };
          para_put(p, p->n, &c, 1);
        }
        else lose(d, _("linked pictures"));
        free(at);
        free(im.p);
        continue;
      }
      if (T("hr") || T("meta") || T("link") || T("input") || T("base") || T("col") || T("wbr")) {
        x.pend = 0;
        continue;
      }
      if (x.pend) {
        x.pend = 0;
        continue;
      }
      if (sp < 199) {
        sp++;
        st[sp] = st[sp - 1];
      }
      else continue;
      HtS *s = &st[sp];
      snprintf(s->tag, sizeof s->tag, "%.15s", x.name);
      int hs = -1;
      char cls[64];
      if (x.name[0] == 'h' && x.name[1] >= '1' && x.name[1] <= '6' && !x.name[2]) hs = x.name[1] <= '3' ? ST_H1 + x.name[1] - '1' : ST_H3;
      if (T("blockquote")) hs = ST_QUOTE;
      if (T("pre")) {
        hs = ST_CODE;
        s->pre = 1;
      }
      if (blk && xml_attr(&x, "class", cls, sizeof cls)) for (i = ST_TITLE; i < ST_COUNT; i++) if (!strcmp(cls, style_docx[i][0])) hs = i;
      if (hs >= 0) {
        int pre = s->pre;
        s->f = d->s.st[hs].cf;
        s->p = d->s.st[hs].pf;
        s->pre = pre;
      }
      if (T("b") || T("strong") || T("th")) s->f.b = 1;
      else if (T("i") || T("em") || T("cite")) s->f.i = 1;
      else if (T("u") || T("ins")) s->f.u = U_SINGLE;
      else if (T("s") || T("del") || T("strike")) s->f.s = 1;
      else if (T("sup")) s->f.va = VA_SUPER;
      else if (T("sub")) s->f.va = VA_SUB;
      else if (T("code") || T("kbd") || T("tt")) s->f.font = d->s.st[ST_CODE].cf.font;
      else if (T("mark")) s->f.hilite = 0xFFFF00;
      else if (T("a")) {
        char h[1024];
        xml_attr(&x, "href", h, sizeof h);
        if (*h) {
          s->f.link = (uint16_t)str_id(h);
          s->f.u = U_SINGLE;
          s->f.color = 0x0B5CAD;
        }
      }
      else if (T("font")) {
        char c[32];
        if (xml_attr(&x, "color", c, sizeof c)) s->f.color = css_color(c);
      }
      else if (T("ul") || T("ol")) {
        if (lv < 9) {
          list[lv] = T("ul") ? LS_BULLET : LS_NUMBER;
          lnum[lv] = lv && T("ol") && list[lv - 1] == LS_NUMBER ? lnum[lv - 1] : nextnum++;
          lv++;
        }
      }
      else if (T("li")) li = 1;
      else if (T("table")) {
        if (!tdepth++) {
          char c[16];
          memset(&tb, 0, sizeof tb);
          xml_attr(&x, "class", c, sizeof c);
          tb.borders = 1;
        }
        else lose(d, _("nested tables"));
      }
      else if (T("tr") && tdepth == 1) rt_row(&tb);
      else if ((T("td") || T("th")) && tdepth == 1) {
        RCell *c = rt_cell(&tb);
        int v = xml_int(&x, "colspan", 1);
        c->span = v < 1 ? 1 : v > MAX_TCOLS ? MAX_TCOLS : v;
        c->vm = xml_int(&x, "rowspan", 1) > 1 ? 1 : 0;
        if (c->vm) c->vm = -xml_int(&x, "rowspan", 1);
        xml_attr(&x, "style", css, 8192);
        css_apply(css, &s->f, &s->p, NULL, NULL, &c->shade);
        if (T("th") && tb.n == 1) tb.header = 1;
        s->p.after = 0;
        continue;
      }
      if (xml_attr(&x, "style", css, 8192)) css_apply(css, &s->f, blk ? &s->p : NULL, NULL, NULL, NULL);
      if (blk && !T("body") && !T("div") && xml_attr(&x, "id", cls, sizeof cls) && !strncmp(cls, "_wc", 3)) {
        NEED();
        p->bm = (uint32_t)atoi(cls + 3);
        if (p->bm > nbm) nbm = p->bm;
      }
    } else if (e == X_CLOSE) {
      int k = sp;
      if (T("title")) {
        title = 0;
        continue;
      }
      if (T("p") || T("div") || (x.name[0] == 'h' && x.name[1] >= '1' && x.name[1] <= '6') || T("blockquote") || T("pre") || T("li") || T("dt") || T("dd") || T("td") || T("th") || T("tr") || T("ul") || T("ol") || T("table")) {
        if ((T("p") || T("li")) && !p && k > 0 && !strcmp(st[k].tag, x.name) && (T("p") || li)) NEED();
        if (p && p->n && p->t[p->n - 1].c == '\n') p->n--;             /* a trailing <br> does not show */
        END();
      }
      while (k > 0 && strcmp(st[k].tag, x.name)) k--;
      if (k > 0) sp = k - 1;
      if ((T("ul") || T("ol")) && lv) {
        lv--;
        li = 0;
      }
      if (T("table") && tdepth && !--tdepth) {
        int r, c, q;                                                   /* rowspan: put continuation cells into the rows below */
        for (r = 0; r < tb.n; r++) for (c = q = 0; c < tb.r[r].n; q += tb.r[r].c[c++].span) if (tb.r[r].c[c].vm < 0) {
              int rs = -tb.r[r].c[c].vm, sn = tb.r[r].c[c].span, j;
              tb.r[r].c[c].vm = 1;
              for (j = r + 1; j < tb.n && j < r + rs && j < r + 250; j++) {
                RRow *z = &tb.r[j];
                int at = 0, pos = 0;
                while (at < z->n && pos < q) pos += z->c[at++].span;
                z->c = xrealloc(z->c, sizeof *z->c * (size_t)(z->n + 1));
                memmove(&z->c[at + 1], &z->c[at], sizeof *z->c * (size_t)(z->n - at));
                z->n++;
                memset(&z->c[at], 0, sizeof *z->c);
                z->c[at].span = sn;
                z->c[at].vm = 2;
                z->c[at].shade = NO_COLOR;
              }
            }
        rt_done(d, &tb, &cap);
      }
    } else {
      const char *q = x.ts;
      if (title) {
        add_text(&ttl, &x);
        continue;
      }
      if (tdepth && (!tb.n || !tb.r[tb.n - 1].n)) continue;
      while (q < x.te) {
        uint32_t c = (uint32_t)next_cp(&q, x.te);
        if (!st[sp].pre) {
          if (c == '\n' || c == '\r' || (c == '\t' && st[sp].tag[0] != 's')) c = ' ';
          if (c == ' ' && (!p || !p->n || p->t[p->n - 1].c == ' ' || p->t[p->n - 1].c == '\n')) continue;
        }
        else if (c == '\r') continue;
        NEED();
        if (c != 0xFFFC) put_cp(p, c, fmt_id(&st[sp].f));
      }
    }
  }
  END();
  if (tb.n) rt_done(d, &tb, &cap);
  if (ttl.n) d->s.title = str_id(ttl.p);
  free(ttl.p);
  free(src);
  free(css);
#undef T
#undef NEED
#undef END
  return finish(d);
}

/* ── plain text, files ─────────────────────────────────────────────── */
Doc *txt_read(const unsigned char *data, size_t n) {
  char *u = to_utf8(data, n);
  const char *s = u;
  int c, cap = 0;
  Doc *d = start();
  begin_doc(d);
  Para *p = para_new(d, ST_NORMAL);
  uint32_t f;
  p->pf.align = AL_LEFT;
  f = p->ef;
  while ((c = u8_get(&s))) {
    if (c == '\r') {
      if (*s == '\n') continue;
      c = '\n';
    }
    if (c == '\n') {
      push_para(d, p, &cap);
      p = para_new(d, ST_NORMAL);
      p->pf.align = AL_LEFT;
    }
    else if (c != 0xFFFC) put_cp(p, (uint32_t)c, f);
  }
  if (p->n || !d->s.n) push_para(d, p, &cap);
  else para_free(p);
  free(u);
  return finish(d);
}
static int ext_is(const char *path, const char *e) {
  const char *x = path_ext(path);
  return strlen(x) == strlen(e) && same_ci(x, e, strlen(e));
}


/* ════════════════════════════════════════════════════════════════════
 * Markdown (CommonMark, tables, ~~strike~~, task lists, footnotes)
 * What has no counterpart in a document must survive opening and saving: HTML tags, rules and pictures that
 * cannot be loaded stay as grey source text (MD_RAW), and Para.md keeps the language of a code block, the
 * depth of a deep heading or the front matter.  What is dropped all the same is reported with lose().
 * ════════════════════════════════════════════════════════════════════ */
#define MD_RAW 0x7A7A7Cu
enum { MB = 1, MI = 2, MS = 4, MU = 8, MM = 16, MSUP = 32, MSUB = 64, MCODE = 128, MRAW = 256 };
static const struct {
  const char *tag;
  int bit;
} md_tags[] = { {"b", MB}, {"strong", MB}, {"i", MI}, {"em", MI}, {"s", MS}, {"del", MS}, {"strike", MS}, {"u", MU}, {"ins", MU}, {"mark", MM}, {"sup", MSUP}, {"sub", MSUB} };
#define MD_NTAGS (int)(sizeof md_tags / sizeof *md_tags)
static int md_apunct(uint32_t c) {
  return c < 128 && c > 32 && strchr("!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~", (int)c) != NULL;
}
static int md_alnum(uint32_t c) {
  return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
}
static int md_ws(uint32_t c) {
  return c <= 32 || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028;
}
static int md_punct(uint32_t c) {
  return md_apunct(c) || (c >= 0xA1 && c <= 0xBF) || c == 0xD7 || c == 0xF7 || (c >= 0x2010 && c <= 0x2BFF) || (c >= 0x3001 && c <= 0x3004) || (c >= 0x3008 && c <= 0x3020) || c == 0x30FB || (c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) || c == 0xFFFC || c >= 0x1F000;
}

/* ── reading: characters ───────────────────────────────────────────── */
typedef struct {
  const char *s;
  int n;
} Ln;
typedef struct {
  uint32_t c;
  uint16_t st, link, kind, obj;
} Tk;            /* c 0: used up */
typedef struct {
  int at, n, orig, ch, op, cl;
} Dl;                         /* a run of * _ or ~ */
typedef struct {
  char *id;
  Buf text;
  int note, used;
} Def;
typedef struct {
  Doc *d;
  int cap;
  const char *dir;
  Tk *tk;
  int ntk, ctk;
  Dl *dl;
  int ndl, cdl;
  Def *def;
  int ndef;
  int pend, pnum, plv, ptask;                                               /* list item waiting for its first paragraph */
  int ids, cnt, cid, depth;
} Md;
static void md_tok(Md *m, uint32_t c, int st, int link) {
  if (m->ntk == m->ctk) m->tk = xrealloc(m->tk, sizeof *m->tk * (size_t)(m->ctk = m->ctk * 2 + 256));
  m->tk[m->ntk++] = (Tk) {
    c, (uint16_t)st, (uint16_t)link, 0, 0
  };
}
static void md_raw(Md *m, const char *s, const char *e, int st, int link) {
  while (s < e) {
    int c = u8_get(&s);
    if (c) md_tok(m, (uint32_t)c, st | MRAW, link);
    else s++;
  }
}
static uint32_t md_peek(const char *s, const char *e) {
  return s < e ? (uint32_t)u8_get(&s) : 0;
}
static void md_emph(Md *m, int base) {
  int c, o, i;
  for (c = base; c < m->ndl; c++) while (m->dl[c].cl && m->dl[c].n > 0) {
      Dl *b = &m->dl[c], *a = NULL;
      int use, bit;
      for (o = c - 1; o >= base && o >= c - 100; o--) {
        a = &m->dl[o];
        if (a->ch == b->ch && a->op && a->n > 0 && !((a->cl || b->op) && (a->orig + b->orig) % 3 == 0 && (a->orig % 3 || b->orig % 3))) break;
      }
      if (o < base || o < c - 100) break;
      use = a->n >= 2 && b->n >= 2 ? 2 : 1;
      bit = b->ch == '~' ? MS : use == 2 ? MB : MI;
      for (i = a->at + a->n; i < b->at; i++) m->tk[i].st |= (uint16_t)bit;
      for (i = 0; i < use; i++) {
        m->tk[a->at + --a->n].c = 0;
        m->tk[b->at++].c = 0;
        b->n--;
      }
      for (o++; o < c; o++) m->dl[o].op = m->dl[o].cl = 0;
    }
  m->ndl = base;
}
static Def *md_def(Md *m, const char *s, int n, int note) {
  int i;
  for (i = 0; i < m->ndef; i++) if (m->def[i].note == note && (int)strlen(m->def[i].id) == n && same_ci(m->def[i].id, s, (size_t)n)) return &m->def[i];
  return NULL;
}
/* "(dest "title")" behind a link text; returns the place behind it. */
static const char *md_dest(Md *m, const char *s, const char *e, Buf *url, int paren) {
  int depth = 0;
  const char *q, *stop;
#define WS() while (s < e && (*s == ' ' || *s == '\n' || *s == '\t')) s++
  WS();
  if (s < e && *s == '<') {
    for (q = ++s; q < e && *q != '>' && *q != '\n'; q++) {} if (q >= e || *q != '>') return NULL;
    stop = q;
    q++;
  }
  else {
    for (q = s; q < e && (unsigned char)*q > 32; q++) {
      if (*q == '\\' && q + 1 < e && md_apunct((unsigned char)q[1])) {
        q++;
        continue;
      }
      if (*q == '(') depth++;
      else if (*q == ')' && depth-- == 0) break;
    }
    stop = q;
  }
  while (s < stop) {
    if (*s == '\\' && s + 1 < stop && md_apunct((unsigned char)s[1])) {
      buf_add(url, s + 1, 1);
      s += 2;
    }
    else if (*s == '&') buf_u8(url, (uint32_t)next_cp(&s, stop));
    else buf_add(url, s++, 1);
  }
  buf_str(url, "");
  s = q;
  WS();
  if (s < e && (*s == '"' || *s == '\'' || (*s == '(' && paren))) {
    char z = *s == '(' ? ')' : *s;
    for (s++; s < e && *s != z; s++) if (*s == '\\') s++;
    if (s >= e) return NULL;
    s++;
    WS();
    lose(m->d, _("titles of links"));
  }
  if (!paren) return s;
  return s < e && *s == ')' ? s + 1 : NULL;
#undef WS
}
static int md_image(Md *m, const char *url, const char *src, const char *e) {
  unsigned char *b = NULL;
  size_t n = 0;
  Buf t = {0};
  int id = 0;
  Image *im;
  float w = (float)page_colw(&m->d->s.pg) / 20;
  const char *q;
  if (!strncmp(url, "data:image/", 11)) {
    if ((q = strstr(url, "base64,")) && unb64(q + 7, &t) && t.n < 0x7FFFFFFF) id = image_add((unsigned char *)t.p, (int)t.n, 0, 0);
    free(t.p);
  }
  else if (m->dir && !strstr(url, "://")) {
    char p[2048];
    int abs = *url == '/' || (*url && url[1] == ':');
    Buf u = {0};
    for (q = url; *q; q++) {
      int v = 0;
      if (*q == '%' && sscanf(q + 1, "%2x", (unsigned *)&v) == 1 && v > 0 && q[1] && q[2]) {
        char c = (char)v;
        buf_add(&u, &c, 1);
        q += 2;
      }
      else buf_add(&u, q, 1);
    }
    buf_str(&u, "");
    if (snprintf(p, sizeof p, "%s%s", abs ? "" : m->dir, u.p) < (int)sizeof p && (b = file_read(p, &n)) && n < 0x7FFFFFFF) id = image_add(b, (int)n, 0, 0);
    free(b);
    free(u.p);
    if (id) {
      Buf r = {0};
      buf_fmt(&r, "%s\x1f", m->dir);
      buf_add(&r, src, (size_t)(e - src));
      buf_str(&r, "");
      id = image_named(id, str_id(r.p));
      free(r.p);
    }
  }
  if (id && (im = image_get(id))->w > w) id = image_resized(id, w, im->h * w / im->w);
  return id;
}
static const char *md_tag_end(const char *s, const char *e) {               /* s at '<'; behind the tag, or NULL */
  const char *q = s + 1, *cap = e - s > 8000 ? s + 8000 : e;
  char in = 0;
  if (cap - s >= 7 && !memcmp(s, "<!--", 4)) {
    for (q = s + 4; q + 3 <= cap; q++) if (!memcmp(q, "-->", 3)) return q + 3;
    return NULL;
  }
  if (q < cap && *q == '/') q++;
  if (q >= cap || !md_alnum((unsigned char)*q) || (*q >= '0' && *q <= '9')) return NULL;
  while (q < cap && (md_alnum((unsigned char)*q) || *q == '-')) q++;
  if (q < cap && *q != '>' && *q != '/' && *q != ' ' && *q != '\n' && *q != '\t') return NULL;
  for (; q < cap; q++) {
    if (in) {
      if (*q == in) in = 0;
    }
    else if (*q == '"' || *q == '\'') in = *q;
    else if (*q == '>') return q + 1;
    else if (*q == '<') return NULL;
  }
  return NULL;
}
/* The character in the source in front of s, as the rules for * and _ want it. */
static uint32_t md_prev(const char *s, const char *a) {
  const char *q = s;
  if (q <= a) return 0;
  do q--;
  while (q > a && ((unsigned char)*q & 0xC0) == 0x80);
  return (uint32_t)u8_get(&q);
}
static void md_inline(Md *m, const char *s, const char *e, int st, int link, int depth) {
  const char *s0 = s;
  int base = m->ndl, first = m->ntk, i;
#define PREV() (m->ntk > first ? m->tk[m->ntk - 1].c : 0)
  while (s < e) {
    const char *q;
    char c = *s;
    if (c == '\\' && s + 1 < e && (s[1] == '\n' || md_apunct((unsigned char)s[1]))) {
      md_tok(m, (unsigned char)s[1], st, link);
      s += 2;
      continue;
    }
    if (c == '\n') {
      uint32_t a = PREV(), b = md_peek(s + 1, e);
      if (!(is_cjk(a) && is_cjk(b)) && a != '\n') md_tok(m, ' ', st, link);
      s++;
      continue;
    }
    if (c == '`') {
      int n = 0, k;
      const char *z;
      while (s + n < e && s[n] == '`') n++;
      for (z = s + n; z < e; z += k) {
        for (k = 0; z + k < e && z[k] == '`'; k++) {} if (k == n) break;
        if (!k) k = 1;
      }
      if (z >= e || z - s > 100000) {
        for (i = 0; i < n; i++) md_tok(m, '`', st, link);
        s += n;
        continue;
      }
      q = s + n;
      s = z + n;
      if (z - q > 1 && (*q == ' ' || *q == '\n') && (z[-1] == ' ' || z[-1] == '\n')) {
        const char *t = q;
        while (t < z && (*t == ' ' || *t == '\n')) t++;
        if (t < z) {
          q++;
          z--;
        }
      }
      while (q < z) {
        int u = u8_get(&q);
        if (u) md_tok(m, u == '\n' ? ' ' : (uint32_t)u, st | MCODE, link);
        else q++;
      }
      continue;
    }
    if (c == '*' || c == '_' || c == '~') {
      int n = 0, lf, rf;
      uint32_t a = md_prev(s, s0), b;
      while (s + n < e && s[n] == c) n++;
      b = md_peek(s + n, e);
      /* CommonMark leaves **「太字」**の alone; next to Japanese text no space is needed here */
      lf = !md_ws(b) && (!md_punct(b) || md_ws(a) || md_punct(a) || (c != '_' && is_cjk(a)));
      rf = !md_ws(a) && (!md_punct(a) || md_ws(b) || md_punct(b) || (c != '_' && is_cjk(b)));
      if (c != '~' || n == 2) {
        if (m->ndl == m->cdl) m->dl = xrealloc(m->dl, sizeof *m->dl * (size_t)(m->cdl = m->cdl * 2 + 64));
        m->dl[m->ndl++] = (Dl) {
          m->ntk, n, n, c, c == '_' ? lf && (!rf || md_punct(a)) : lf, c == '_' ? rf && (!lf || md_punct(b)) : rf
        };
      }
      for (i = 0; i < n; i++) md_tok(m, (unsigned char)c, st, link);
      s += n;
      continue;
    }
    if (c == '<') {
      char nm[16];
      int n = 0, off;
      if ((q = memchr(s, '>', (size_t)(e - s))) && q - s < 2000 && !link) {   /* <https://...> and <name@host> */
        const char *t;
        int bad = 0, at = 0, sch;
        for (t = s + 1; t < q; t++) {
          if ((unsigned char)*t <= 32 || *t == '<') bad = 1;
          if (*t == '@') at = 1;
        }
        sch = !bad && ((q - s > 8 && same_ci(s + 1, "http", 4)) || (q - s > 8 && same_ci(s + 1, "mailto:", 7)));
        if (sch || (!bad && at && md_alnum((unsigned char)s[1]) && !memchr(s, '"', (size_t)(q - s)))) {
          Buf u = {0};
          if (!sch) buf_str(&u, "mailto:");
          buf_add(&u, s + 1, (size_t)(q - s - 1));
          buf_str(&u, "");
          int l = str_id(u.p);
          free(u.p);
          for (t = s + 1; t < q;) {
            int v = u8_get(&t);
            if (v) md_tok(m, (uint32_t)v, st, l);
            else t++;
          }
          s = q + 1;
          continue;
        }
      }
      if ((q = md_tag_end(s, e))) {
        off = s[1] == '/';
        for (n = 0; n < 15 && s + 1 + off + n < q && md_alnum((unsigned char)s[1 + off + n]); n++) nm[n] = (char)(s[1 + off + n] | 32);
        nm[n] = 0;
        for (i = 0; i < MD_NTAGS; i++) if (!strcmp(nm, md_tags[i].tag)) break;
        if (!strcmp(nm, "br")) {
          md_tok(m, '\n', st, link);
          s = q;
          continue;
        }
        if (i < MD_NTAGS && s[1 + off + n] == '>') {
          if (off) st &= ~md_tags[i].bit;
          else st |= md_tags[i].bit;
          s = q;
          continue;
        }
        md_raw(m, s, q, st, link);
        s = q;
        continue;
      }
    }
    if ((c == '[' || (c == '!' && s + 1 < e && s[1] == '[')) && depth < 8) {
      int img = c == '!', lvl = 0, l = 0;
      const char *t = s + img + 1, *z, *cap = e - t > 6000 ? t + 6000 : e;
      Buf u = {0};
      Def *df = NULL;
      for (z = t; z < cap; z++) {
        if (*z == '\\') {
          z++;
          continue;
        }
        if (*z == '`') {
          int n = 0;
          const char *y;
          while (z + n < cap && z[n] == '`') n++;
          for (y = z + n; y + n <= cap && memcmp(y, z, (size_t)n); y++) {} if (y + n <= cap) z = y + n - 1;
          else z += n - 1;
          continue;
        }
        if (*z == '[') lvl++;
        else if (*z == ']' && lvl-- == 0) break;
      }
      if (z < cap) {
        q = NULL;
        if (!img && *t == '^' && (df = md_def(m, t + 1, (int)(z - t - 1), 1))) {
          df->used = 1;
          int f0 = m->ntk;
          Buf nt = {0};
          md_inline(m, df->text.p, df->text.p + strlen(df->text.p), 0, 0, 8);
          for (i = f0; i < m->ntk; i++) if (m->tk[i].c && !m->tk[i].kind) buf_u8(&nt, m->tk[i].c);
          m->ntk = f0;
          buf_str(&nt, "");
          md_tok(m, 0xFFFC, st, 0);
          m->tk[m->ntk - 1].kind = K_NOTE;
          m->tk[m->ntk - 1].obj = (uint16_t)note_add(nt.p);
          free(nt.p);
          s = z + 1;
          continue;
        }
        if (z + 1 < e && z[1] == '(') q = md_dest(m, z + 2, e, &u, 1);
        if (!q) {                                                      /* [text][id], [id][], [id] */
          const char *a = t, *b = z;
          u.n = 0;
          q = z + 1;
          if (q < e && *q == '[') {
            const char *y = memchr(q, ']', (size_t)(e - q));
            if (y && y - q < 1000) {
              if (y > q + 1) {
                a = q + 1;
                b = y;
              }
              q = y + 1;
            }
          }
          if ((df = md_def(m, a, (int)(b - a), 0))) {
            df->used = 1;
            buf_str(&u, df->text.p);
          }
          else q = NULL;
        }
        if (q && img) {
          int id = md_image(m, u.p, s, q);
          free(u.p);
          if (id) {
            md_tok(m, 0xFFFC, st, link);
            m->tk[m->ntk - 1].kind = K_IMAGE;
            m->tk[m->ntk - 1].obj = (uint16_t)id;
          }
          else if (df) {
            Buf r = {0};
            buf_str(&r, "![");
            buf_add(&r, t, (size_t)(z - t));
            buf_fmt(&r, "](%s)", df->text.p);
            md_raw(m, r.p, r.p + strlen(r.p), st, link);
            free(r.p);
          }
          else md_raw(m, s, q, st, link);
          s = q;
          continue;
        }
        if (q && !link) {
          l = str_id(u.p);
          free(u.p);
          if (z > t) md_inline(m, t, z, st, l, depth + 1);
          else md_raw(m, s, q, st, 0);
          s = q;
          continue;
        }
        free(u.p);
      }
      if (img) {
        md_tok(m, '!', st, link);
        s++;
      }
      md_tok(m, '[', st, link);
      s++;
      continue;
    }
    if (c == 'h' && !link && !md_alnum(md_prev(s, s0)) && e - s > 8 && (!memcmp(s, "http://", 7) || !memcmp(s, "https://", 8))) {
      int op = 0;
      for (q = s; q < e && (unsigned char)*q > 32 && (unsigned char)*q < 128 && !strchr("<>\"`\\*|", *q); q++) {}
      for (;;) {
        const char *t;
        if (q <= s + 8) break;
        if (strchr("?!.,:;_~'", q[-1])) {
          q--;
          continue;
        }
        if (q[-1] == ')') {
          for (op = 0, t = s; t < q; t++) op += *t == '(' ? 1 : *t == ')' ? -1 : 0;
          if (op < 0) {
            q--;
            continue;
          }
        }
        if (q[-1] == ']') {
          q--;
          continue;
        }
        break;
      }
      if (q > s + 8) {
        Buf u = {0};
        int l;
        buf_add(&u, s, (size_t)(q - s));
        buf_str(&u, "");
        l = str_id(u.p);
        free(u.p);
        while (s < q) md_tok(m, (unsigned char)*s++, st, l);
        continue;
      }
    }
    i = next_cp(&s, e);
    if (i && i != 0xFFFC) md_tok(m, (uint32_t)i, st, link);
  }
  md_emph(m, base);
#undef PREV
}

/* ── reading: blocks ───────────────────────────────────────────────── */
static int md_ind(Ln l, int *bytes) {
  int i, c = 0;
  for (i = 0; i < l.n && (l.s[i] == ' ' || l.s[i] == '\t'); i++) c = l.s[i] == '\t' ? (c / 4 + 1) * 4 : c + 1;
  if (bytes) *bytes = i;
  return c;
}
static int md_blank(Ln l) {
  int b;
  md_ind(l, &b);
  return b == l.n;
}
static Ln md_strip(Ln l, int cols) {
  int i, c = 0;
  for (i = 0; i < l.n && c < cols && (l.s[i] == ' ' || l.s[i] == '\t'); i++) c = l.s[i] == '\t' ? (c / 4 + 1) * 4 : c + 1;
  return (Ln) {
    l.s + i, l.n - i
  };
}
static Ln md_trim(Ln l) {
  int b;
  md_ind(l, &b);
  l.s += b;
  l.n -= b;
  while (l.n && (l.s[l.n - 1] == ' ' || l.s[l.n - 1] == '\t')) l.n--;
  return l;
}
static int md_run(Ln l, char c) {
  int i = 0;
  while (i < l.n && l.s[i] == c) i++;
  return i;
}
static int md_head(Ln l) {
  int n = md_run(l = md_trim(l), '#');
  return n && n <= 6 && (n == l.n || l.s[n] == ' ' || l.s[n] == '\t') ? n : 0;
}
static int md_fence(Ln l) {
  int n, i;
  l = md_trim(l);
  if (!l.n || (*l.s != '`' && *l.s != '~') || (n = md_run(l, *l.s)) < 3) return 0;
  if (*l.s == '`') for (i = n; i < l.n; i++) if (l.s[i] == '`') return 0;
  return n;
}
static int md_hr(Ln l) {
  int i, k = 0;
  l = md_trim(l);
  if (!l.n || !strchr("-*_", *l.s)) return 0;
  for (i = 0; i < l.n; i++) if (l.s[i] == *l.s) k++;
    else if (l.s[i] != ' ' && l.s[i] != '\t') return 0;
  return k >= 3;
}
typedef struct {
  int kind, num, ch, w, empty;
} Mk;
static int md_mark(Ln l, Mk *k) {
  int b, c = md_ind(l, &b), i = b, sp, x;
  Ln r;
  if (c > 3 || i >= l.n) return 0;
  if (strchr("-+*", l.s[i])) {
    k->kind = LS_BULLET;
    k->num = 1;
    k->ch = l.s[i++];
  }
  else {
    for (k->num = 0; i < l.n && i - b < 9 && l.s[i] >= '0' && l.s[i] <= '9'; i++) k->num = k->num * 10 + l.s[i] - '0';
    if (i == b || i >= l.n || (l.s[i] != '.' && l.s[i] != ')')) return 0;
    k->kind = LS_NUMBER;
    k->ch = l.s[i++];
  }
  if (i < l.n && l.s[i] != ' ' && l.s[i] != '\t') return 0;
  r = (Ln) {
    l.s + i, l.n - i
  };
  k->empty = md_blank(r);
  sp = md_ind(r, &x);
  k->w = c + i - b + (k->empty || sp > 4 ? 1 : sp);
  return i;
}
static int md_html(Ln l, int inpara) {                                       /* 1: up to a blank line, 2: comment, 3: script and the like */
  static const char blk[] = " address article aside blockquote body center details dialog dd div dl dt fieldset figcaption figure footer form h1 h2 h3 h4 h5 h6 head header hr html iframe legend li link main menu nav ol p picture section summary table tbody td tfoot th thead title tr ul ";
  char t[24];
  int i = 1, n = 1;
  const char *q;
  l = md_trim(l);
  if (l.n < 2 || *l.s != '<') return 0;
  if (l.n >= 4 && !memcmp(l.s, "<!--", 4)) return 2;
  if (l.s[1] == '!' || l.s[1] == '?') return 1;
  if (l.s[1] == '/') i++;
  for (t[0] = ' '; i < l.n && n < 20 && md_alnum((unsigned char)l.s[i]); i++) t[n++] = (char)(l.s[i] | (l.s[i] >= 'A' ? 32 : 0));
  if (n == 1) return 0;
  t[n] = 0;
  if (!strcmp(t, " script") || !strcmp(t, " style") || !strcmp(t, " pre") || !strcmp(t, " textarea")) return 3;
  t[n] = ' ';
  t[n + 1] = 0;
  if (strstr(blk, t)) return 1;
  t[n] = 0;
  for (i = 0; i < MD_NTAGS; i++) if (!strcmp(t + 1, md_tags[i].tag)) return 0;
  return !inpara && strcmp(t, " br") && (q = md_tag_end(l.s, l.s + l.n)) && q == l.s + l.n;
}
static int md_starts(Ln l) {
  Mk k;
  return md_ind(l, NULL) < 4 && (md_head(l) || md_fence(l) || md_hr(l) || *md_trim(l).s == '>' || md_html(l, 1) || (md_mark(l, &k) && !k.empty && k.num == 1));
}
static Para *md_para(Md *m, int style, int q, int lv) {
  Doc *d = m->d;
  Para *p = para_new(d, style == ST_NORMAL && q ? ST_QUOTE : style);
  if (style == ST_NORMAL && !q) p->pf.align = AL_LEFT;
  if (m->pend) {
    p->pf.list = (uint8_t)m->pend;
    p->pf.num = (uint16_t)m->pnum;
    p->pf.lvl = (uint8_t)m->plv;
    p->pf.left = 420 * (m->plv + 1);
    p->pf.first = -420;
    if (m->ptask) {
      put_cp(p, m->ptask == 1 ? 0x2610 : 0x2611, p->ef);
      put_cp(p, ' ', p->ef);
    }
    m->pend = m->ptask = 0;
  }
  else p->pf.left += 420 * lv;
  return p;
}
static void md_flush(Md *m, int q) {
  if (m->pend) push_para(m->d, md_para(m, ST_NORMAL, q, 0), &m->cap);
}
static void md_put(Md *m, Para *p, const char *s, size_t n, int st) {
  int i;
  const Style *y = &m->d->s.st[p->pf.style];
  uint32_t f = 0;
  Tk last;
  memset(&last, 0xFF, sizeof last);
  m->ntk = m->ndl = 0;
  md_inline(m, s, s + n, st, 0, 0);
  while (m->ntk && (!m->tk[m->ntk - 1].c || m->tk[m->ntk - 1].c == '\n')) m->ntk--;
  for (i = 0; i < m->ntk; i++) {
    Tk k = m->tk[i];
    if (!k.c) continue;
    if (k.st != last.st || k.link != last.link || k.kind || last.kind) {
      CharFmt c = y->cf;
      const Style *co = &m->d->s.st[ST_CODE];
      if (k.st & MB) c.b = 1;
      if (k.st & MI) c.i = 1;
      if (k.st & MS) c.s = 1;
      if (k.st & MU) c.u = U_SINGLE;
      if (k.st & MM) c.hilite = 0xFFFF00;
      if (k.st & (MSUP | MSUB)) c.va = k.st & MSUP ? VA_SUPER : VA_SUB;
      if (k.link) {
        c.link = k.link;
        c.u = U_SINGLE;
        c.color = 0x0B5CAD;
      }
      if (k.st & (MCODE | MRAW)) c.font = co->cf.font;
      if (k.st & MRAW) c.color = MD_RAW;
      if (k.kind) {
        c.kind = (uint8_t)k.kind;
        c.obj = k.obj;
        c.va = k.kind == K_NOTE ? VA_SUPER : 0;
      }
      f = fmt_id(&c);
      last = k;
    }
    if (k.kind) {
      Ch c = { 0xFFFC, f };
      para_put(p, p->n, &c, 1);
    }
    else put_cp(p, k.c == '\f' ? ' ' : k.c, f);
  }
}
static int md_cells(Ln l, Ln *c, int max) {
  int i, a, n = 0;
  l = md_trim(l);
  if (l.n && *l.s == '|') {
    l.s++;
    l.n--;
  }
  for (i = a = 0; i <= l.n; i++) {
    if (i < l.n && l.s[i] == '\\') {
      i++;
      continue;
    }
    if (i >= l.n || l.s[i] == '|') {
      if (i >= l.n && i > l.n) i = l.n;
      if (i == l.n && n && md_blank((Ln) {
      l.s + a, i - a
    })) break;
      if (n < max) c[n] = md_trim((Ln) {
        l.s + a, i - a
      });
      n++;
      a = i + 1;
    }
  }
  return n > max ? max : n;
}
static int md_table(Ln a, Ln b, int *al) {                                   /* the number of columns when b is a delimiter row for a */
  Ln c[MAX_TCOLS], h[MAX_TCOLS];
  int n, i, k;
  b = md_trim(b);
  if (!b.n || !strchr("|:-", *b.s) || !memchr(a.s, '|', (size_t)a.n) || (n = md_cells(b, c, MAX_TCOLS)) < 1 || md_cells(a, h, MAX_TCOLS) != n) return 0;
  for (i = 0; i < n; i++) {
    int l, r;
    if (!c[i].n) return 0;
    l = c[i].s[0] == ':';
    r = c[i].n > 1 && c[i].s[c[i].n - 1] == ':';
    for (k = l; k < c[i].n - r; k++) if (c[i].s[k] != '-') return 0;
    if (c[i].n - l - r < 1) return 0;
    al[i] = l && r ? AL_CENTER : r ? AL_RIGHT : AL_LEFT;
  }
  return n;
}
/* "[id]: target" or "[^id]: text"; returns how many lines it takes.  store NULL: only when it is known. */
static int md_isdef(Md *m, const Ln *l, int n, int store) {
  Ln a = l[0];
  int i, note, k = 1;
  const char *z;
  Buf b = {0};
  if (md_ind(a, NULL) > 3) return 0;
  a = md_trim(a);
  if (a.n < 4 || *a.s != '[') return 0;
  for (i = 1; i < a.n && a.s[i] != ']' && a.s[i] != '['; i++) if (a.s[i] == '\\') i++;
  if (i >= a.n - 1 || a.s[i] != ']' || a.s[i + 1] != ':' || i == 1) return 0;
  note = a.s[1] == '^';
  if (note && i == 2) return 0;
  if (note) while (k < n && (md_blank(l[k]) ? k + 1 < n && md_ind(l[k + 1], NULL) >= 4 && !md_blank(l[k + 1]) : md_ind(l[k], NULL) >= 4 || (!md_blank(l[k - 1]) && !md_starts(l[k]) && *md_trim(l[k]).s != '['))) k++;
  if (!store) return md_def(m, a.s + 1 + note, i - 1 - note, note) ? k : 0;
  z = a.s + i + 2;
  if (note) {
    int j;
    Ln t = md_trim((Ln) {
      z, (int)(a.s + a.n - z)
    });
    buf_add(&b, t.s, (size_t)t.n);
    for (j = 1; j < k; j++) {
      t = md_trim(l[j]);
      if (!t.n) continue;
      buf_str(&b, md_blank(l[j - 1]) ? "\\\n" : "\n");
      buf_add(&b, t.s, (size_t)t.n);
    }
    buf_str(&b, "");
  }
  else {
    const char *q = md_dest(m, z, a.s + a.n, &b, 0);
    if (!q || q != a.s + a.n || (!b.n && a.n > i + 2)) {
      free(b.p);
      return 0;
    }
    if (!b.p) buf_str(&b, "");
  }
  if (md_def(m, a.s + 1 + note, i - 1 - note, note)) {
    free(b.p);
    return k;
  }
  m->def = xrealloc(m->def, sizeof *m->def * (size_t)(m->ndef + 1));
  Def *f = &m->def[m->ndef++];
  f->id = xalloc((size_t)i);
  memcpy(f->id, a.s + 1 + note, (size_t)(i - 1 - note));
  f->text = b;
  f->note = note;
  f->used = 0;
  return k;
}
static void md_code(Md *m, const Ln *l, int n, int cut, const char *info, int q, int lv) {
  Para *p;
  int i;
  uint32_t f;
  md_flush(m, q);
  if (q) lose(m->d, _("code inside quotes (moved out of the quote)"));
  p = md_para(m, ST_CODE, 0, lv);
  f = p->ef;
  p->md = (uint16_t)str_id(info);
  for (i = 0; i < n; i++) {
    Ln t = md_strip(l[i], cut);
    const char *s = t.s, *e = t.s + t.n;
    if (i) put_cp(p, '\n', f);
    while (s < e) {
      int c = u8_get(&s);
      if (!c) {
        s++;
        continue;
      }
      if (c != 0xFFFC) put_cp(p, (uint32_t)c, f);
    }
  }
  push_para(m->d, p, &m->cap);
}
static void md_rawp(Md *m, const Ln *l, int n, int q, int lv) {
  Para *p = md_para(m, ST_NORMAL, q, lv);
  int i;
  CharFmt f = *fmt_get(p->ef);
  uint32_t id;
  f.font = m->d->s.st[ST_CODE].cf.font;
  f.color = MD_RAW;
  id = fmt_id(&f);
  for (i = 0; i < n; i++) {
    const char *s = l[i].s, *e = s + l[i].n;
    if (i) put_cp(p, '\n', id);
    while (s < e) {
      int c = u8_get(&s);
      if (!c) {
        s++;
        continue;
      }
      if (c != 0xFFFC) put_cp(p, (uint32_t)c, id);
    }
  }
  push_para(m->d, p, &m->cap);
}
static void md_blocks(Md *m, const Ln *l, int n, int q, int lv) {
  int i = 0, j, k, id = 0, lkind = 0, lch = 0, al[MAX_TCOLS];
  Mk mk;
  if (++m->depth > 24) {
    while (i < n) {
      Para *p = md_para(m, ST_NORMAL, q, lv);
      md_put(m, p, md_trim(l[i]).s, (size_t)md_trim(l[i]).n, 0);
      push_para(m->d, p, &m->cap);
      i++;
    }
    m->depth--;
    return;
  }
  while (i < n) {
    Ln a = l[i], t = md_trim(a);
    int in = md_ind(a, NULL);
    if (!t.n) {
      i++;
      continue;
    }
    if (in >= 4) {                                                        /* indented code */
      for (j = i, k = i; j < n && (md_blank(l[j]) || md_ind(l[j], NULL) >= 4); j++) if (!md_blank(l[j])) k = j + 1;
      md_code(m, l + i, k - i, 4, "`", q, lv);
      i = k;
      lkind = 0;
      continue;
    }
    if ((k = md_fence(a))) {
      Buf b = {0};
      Ln info = md_trim((Ln) {
        t.s + k, t.n - k
      });
      for (j = i + 1; j < n; j++) {
        Ln z = md_trim(l[j]);
        if (z.n >= k && md_ind(l[j], NULL) < 4 && md_run(z, *t.s) == z.n) break;
      }
      buf_str(&b, "`");
      buf_add(&b, info.s, (size_t)info.n);
      buf_str(&b, "");
      md_code(m, l + i + 1, j - i - 1, in, b.p, q, lv);
      free(b.p);
      i = j + 1;
      lkind = 0;
      continue;
    }
    if ((k = md_head(a))) {
      Para *p;
      int h = k;
      if (q) lose(m->d, _("headings inside quotes (moved out of the quote)"));
      p = md_para(m, k > 3 ? ST_H3 : ST_H1 + k - 1, 0, lv);
      if (k > 3) {
        p->md = (uint16_t)str_id(&"######"[6 - k]);
      }
      t.s += h;
      t.n -= h;
      t = md_trim(t);
      for (k = t.n; k && t.s[k - 1] == '#'; k--) {}
      if (!k || t.s[k - 1] == ' ' || t.s[k - 1] == '\t') t.n = k;
      t = md_trim(t);
      md_put(m, p, t.s, (size_t)t.n, 0);
      push_para(m->d, p, &m->cap);
      i++;
      lkind = 0;
      continue;
    }
    if (md_hr(a)) {
      md_rawp(m, &t, 1, q, lv);
      i++;
      lkind = 0;
      continue;
    }
    if (*t.s == '>') {
      Ln *s = xalloc(sizeof *s * (size_t)(n - i));
      int c = 0;
      md_flush(m, q);
      if (q) lose(m->d, _("nested quotes (made into one level)"));
      for (j = i; j < n; j++) {
        Ln z = md_trim(l[j]);
        if (!z.n) break;
        if (md_ind(l[j], NULL) < 4 && *z.s == '>') {
          int b;
          md_ind(l[j], &b);
          z = (Ln) {
            l[j].s + b + 1, l[j].n - b - 1
          };
          if (z.n && *z.s == ' ') {
            z.s++;
            z.n--;
          }
          s[c++] = z;
        }
        else if (!md_starts(l[j]) && c && !md_blank(s[c - 1]) && !md_fence(s[c - 1])) s[c++] = z;
        else break;
      }
      md_blocks(m, s, c, 1, lv);
      free(s);
      i = j;
      lkind = 0;
      continue;
    }
    if (md_mark(a, &mk)) {
      Ln *s;
      int c = 0, b;
      char ck;
      md_flush(m, q);
      if (lkind != mk.kind || lch != mk.ch) {
        lkind = mk.kind;
        lch = mk.ch;
        if (lkind == LS_NUMBER && !lv && mk.num > 1 && mk.num == m->cnt + 1) id = m->cid;     /* goes on after an interruption */
        else {
          id = ++m->ids & 0x7FFF;
          if (lkind == LS_NUMBER && mk.num != 1) lose(m->d, _("first numbers of lists"));
          if (!lv && lkind == LS_NUMBER) {
            m->cid = id;
            m->cnt = 0;
          }
        }
      }
      if (!lv && lkind == LS_NUMBER) m->cnt++;
      s = xalloc(sizeof *s * (size_t)(n - i));
      b = md_mark(a, &mk);
      {
        Ln r = { a.s + b, a.n - b };
        int sp = md_ind(r, NULL);
        s[c++] = md_strip(r, mk.empty || sp > 4 ? 1 : sp);
      }
      for (j = i + 1; j < n; j++) {
        if (md_blank(l[j])) {
          if (mk.empty && c == 1) break;
          s[c++] = (Ln) {
            l[j].s, 0
          };
        }
        else if (md_ind(l[j], NULL) >= mk.w) s[c++] = md_strip(l[j], mk.w);
        else {
          Mk o;
          if (md_blank(s[c - 1]) || md_starts(l[j]) || md_mark(l[j], &o) || md_fence(s[c - 1])) break;
          s[c++] = md_trim(l[j]);
        }
      }
      while (c > 1 && !s[c - 1].n) c--;
      m->pend = lkind;
      m->pnum = id;
      m->plv = lv > 8 ? 8 : lv;
      if (s[0].n > 3 && s[0].s[0] == '[' && s[0].s[2] == ']' && s[0].s[3] == ' ' && ((ck = s[0].s[1]) == ' ' || ck == 'x' || ck == 'X')) {
        m->ptask = ck == ' ' ? 1 : 2;
        s[0].s += 4;
        s[0].n -= 4;
      }
      md_blocks(m, s, c, q, lv + 1 > 9 ? 9 : lv + 1);
      md_flush(m, q);
      free(s);
      i = j;
      continue;
    }
    if ((k = md_html(a, 0))) {
      for (j = i; j < n; j++) {
        Ln z = md_trim(l[j]);
        int x, hit = 0;
        if (k == 1) {
          if (!z.n) break;
          continue;
        }
        for (x = 0; x < z.n && !hit; x++) hit = k == 2 ? z.n - x >= 3 && !memcmp(z.s + x, "-->", 3) : z.n - x >= 5 && z.s[x] == '<' && z.s[x + 1] == '/' && (same_ci(z.s + x + 2, "pre", 3) || (z.n - x >= 7 && same_ci(z.s + x + 2, "style", 5)) || (z.n - x >= 8 && same_ci(z.s + x + 2, "script", 6)) || (z.n - x >= 10 && same_ci(z.s + x + 2, "textarea", 8)));
        if (hit) {
          j++;
          break;
        }
      }
      if (j == i + 1 && t.n == 8 && !memcmp(t.s, "<!-- -->", 8)) md_flush(m, q);
      else md_rawp(m, l + i, j - i, q, lv);   /* that one only keeps two lists apart */
      i = j;
      lkind = 0;
      continue;
    }
    if (i + 1 < n && (k = md_table(a, l[i + 1], al))) {
      RTable tb;
      Ln c[MAX_TCOLS];
      int x, nc, r;
      memset(&tb, 0, sizeof tb);
      tb.borders = tb.header = 1;
      tb.ngrid = 0;
      md_flush(m, q);
      if (q) lose(m->d, _("tables inside quotes (moved out of the quote)"));
      for (r = 0, j = i; j < n && !md_blank(l[j]) && (r < 2 || !md_starts(l[j])); j++, r++) {
        if (r == 1) continue;
        nc = md_cells(l[j], c, k);
        rt_row(&tb);
        for (x = 0; x < k; x++) {
          RCell *e = rt_cell(&tb);
          Para *p = para_new(m->d, ST_NORMAL);
          Buf b = {0};
          int y;
          e->span = 1;
          p->pf.align = (uint8_t)al[x];
          if (x < nc) for (y = 0; y < c[x].n; y++) if (!(c[x].s[y] == '\\' && y + 1 < c[x].n && c[x].s[y + 1] == '|')) buf_add(&b, c[x].s + y, 1);
          buf_str(&b, "");
          md_put(m, p, b.p, b.n, r ? 0 : MB);
          free(b.p);
          rc_add(e, p);
        }
      }
      rt_done(m->d, &tb, &m->cap);
      i = j;
      lkind = 0;
      continue;
    }
    if ((k = md_isdef(m, l + i, n - i, 0))) {
      i += k;
      continue;
    }
    { /* paragraph */
      Buf b = {0};
      int h = 0;
      Para *p;
      for (j = i; j < n; j++) {
        Ln z = md_trim(l[j]);
        int hard;
        if (!z.n || (j > i && md_starts(l[j]) && !(*z.s == '-' && md_run(z, '-') == z.n)) || (j > i && j + 1 < n && md_table(l[j], l[j + 1], al))) break;
        if (j > i && md_ind(l[j], NULL) < 4 && (md_run(z, '=') == z.n || md_run(z, '-') == z.n)) {
          h = *z.s == '=' ? 1 : 2;
          j++;
          break;
        }
        hard = l[j].n > 1 && l[j].s[l[j].n - 1] == ' ' && l[j].s[l[j].n - 2] == ' ';
        if (j > i) buf_str(&b, "\n");
        buf_add(&b, z.s, (size_t)z.n);
        if (hard && j + 1 < n && !md_blank(l[j + 1])) buf_str(&b, "\\");
      }
      buf_str(&b, "");
      if (h && q) lose(m->d, _("headings inside quotes (moved out of the quote)"));
      p = md_para(m, h ? ST_H1 + h - 1 : ST_NORMAL, h ? 0 : q, lv);
      md_put(m, p, b.p, b.n, 0);
      push_para(m->d, p, &m->cap);
      free(b.p);
      i = j;
      lkind = 0;
    }
  }
  m->depth--;
}
/* The names GitHub gives to headings, for links inside a document. */
static char *md_slug(const Para *p) {
  Buf b = {0};
  int k;
  for (k = 0; k < p->n; k++) {
    uint32_t c = p->t[k].c;
    if (c == 0xFFFC || c == '\n') continue;
    if (c == ' ') buf_str(&b, "-");
    else if (c < 128 ? md_alnum(c) || c == '-' || c == '_' : !md_punct(c) && c != 0x3000) buf_u8(&b, c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  buf_str(&b, "");
  return b.p;
}
typedef struct {
  char *s;
  int p;
} Slug;
static Slug *md_slugs(const Doc *d, int *n) {
  Slug *v = NULL;
  int i, k, dup;
  *n = 0;
  for (i = 0; i < d->s.n; i++) if (d->s.p[i]->pf.style >= ST_H1 && d->s.p[i]->pf.style <= ST_TITLE && d->s.p[i]->n && !d->s.p[i]->tbl) {
      char *s = md_slug(d->s.p[i]);
      for (dup = k = 0; k < *n && *n < 5000; k++) {
        size_t l = strlen(s);
        if (!strncmp(v[k].s, s, l) && (!v[k].s[l] || (v[k].s[l] == '-' && atoi(v[k].s + l + 1) == dup && dup))) {
          dup++;
        }
      }
      if (dup) {
        char t[16];
        Buf b = {0};
        snprintf(t, sizeof t, "-%d", dup);
        buf_str(&b, s);
        buf_str(&b, t);
        free(s);
        s = b.p;
      }
      v = xrealloc(v, sizeof *v * (size_t)(*n + 1));
      v[(*n)++] = (Slug) {
        s, i
      };
    }
  return v;
}
Doc *md_read(const unsigned char *data, size_t size, const char *dir) {
  char *u = to_utf8(data, size), *s = u, *e;
  Md m;
  Ln *l = NULL;
  int n = 0, c = 0, i = 0, j, k, fence = 0;
  Slug *sl;
  memset(&m, 0, sizeof m);
  m.dir = dir;
  m.d = start();
  begin_doc(m.d);
  if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
  for (;; s = e + 1) {
    for (e = s; *e && *e != '\n' && *e != '\r'; e++) {}
    if (n == c) l = xrealloc(l, sizeof *l * (size_t)(c = c * 2 + 256));
    l[n++] = (Ln) {
      s, (int)(e - s)
    };
    if (!*e) break;
    if (*e == '\r' && e[1] == '\n') e++;
  }
  if (l[0].n == 3 && !memcmp(l[0].s, "---", 3)) for (j = 1; j < n; j++) if (l[j].n == 3 && (!memcmp(l[j].s, "---", 3) || !memcmp(l[j].s, "...", 3))) {
        md_code(&m, l + 1, j - 1, 0, "-", 0, 0);
        i = j + 1;
        break;
      }
  for (j = i; j < n; j++) {
    if (md_fence(l[j])) fence = !fence;
    else if (!fence && (j == i || md_blank(l[j - 1]) || (l[j - 1].n && *md_trim(l[j - 1]).s == '['))) {
      k = md_isdef(&m, l + j, n - j, 1);
      if (k) j += k - 1;
    }
  }
  md_blocks(&m, l + i, n - i, 0, 0);
  for (j = 0; j < m.ndef; j++) {
    if (!m.def[j].used) lose(m.d, m.def[j].note ? _("unused footnotes") : _("unused link definitions"));
    free(m.def[j].id);
    free(m.def[j].text.p);
  }
  if (!m.d->s.n) push_para(m.d, para_new(m.d, ST_NORMAL), &m.cap);
  if ((sl = md_slugs(m.d, &k))) {                                           /* links to headings become bookmarks */
    uint32_t bm = 0;
    int from = -1, to = 0;
    for (i = 0; i < m.d->s.n; i++) {
      Para *p = m.d->s.p[i];
      for (j = 0; j < p->n; j++) {
        CharFmt f = *fmt_get(p->t[j].f);
        const char *h = str_get(f.link);
        if (!f.link || *h != '#') continue;
        if (f.link != from) {
          from = to = f.link;
          for (c = 0; c < k; c++) if (!strcmp(sl[c].s, h + 1)) {
              char t[32];
              Para *y = m.d->s.p[sl[c].p];
              if (!y->bm) y->bm = ++bm;
              snprintf(t, sizeof t, "#_wc%u", y->bm);
              to = str_id(t);
              break;
            }
        }
        f.link = (uint16_t)to;
        p->t[j].f = fmt_id(&f);
      }
    }
    for (c = 0; c < k; c++) free(sl[c].s);
    free(sl);
  }
  free(m.tk);
  free(m.dl);
  free(m.def);
  free(l);
  free(u);
  return finish(m.d);
}

/* ── writing ───────────────────────────────────────────────────────── */
enum { MH = 1, MT = 2 };                                                     /* in a heading, in a table */
typedef struct {
  const Doc *d;
  const char *dir;
  Buf notes;
  int nnotes;
  Slug *sl;
  int nsl;
} Mw;
static int md_bits(const Mw *w, const Para *p, const CharFmt *f, int bold0) {
  const CharFmt *s = &w->d->s.st[p->pf.style].cf;
  uint16_t code = w->d->s.st[ST_CODE].cf.font;
  int b = 0;
  if (f->font == code && s->font != code) b = f->color == MD_RAW ? MRAW : MCODE;
  if (f->b && !s->b && !bold0) b |= MB;
  if (f->i && !s->i) b |= MI;
  if (f->s && !s->s) b |= MS;
  if (f->u && !s->u && !f->link) b |= MU;
  if (f->hilite != NO_COLOR && f->hilite != s->hilite) b |= MM;
  if (f->va && !f->kind) b |= f->va == VA_SUPER ? MSUP : MSUB;
  return b;
}
static void md_url(Buf *b, const char *u) {
  int odd = !*u;
  const char *q;
  for (q = u; *q; q++) if ((unsigned char)*q <= 32 || *q == '(' || *q == ')' || *q == '<') odd = 1;
  if (odd) buf_str(b, "<");
  for (q = u; *q; q++) if (*q == '<') buf_str(b, "%3C");
    else if (*q == '>') buf_str(b, "%3E");
    else if (*q == '\n') buf_str(b, "%0A");
    else if (*q == '\\' || *q == '|') {
      buf_str(b, *q == '|' ? "%7C" : "\\\\");
    }
    else buf_add(b, q, 1);
  if (odd) buf_str(b, ">");
}
static const char *const md_open[7][2] = { {"**", "<strong>"}, {"*", "<em>"}, {"~~", "<del>"}, {"<u>", "<u>"}, {"<mark>", "<mark>"}, {"<sup>", "<sup>"}, {"<sub>", "<sub>"} };
static const char *const md_shut[7][2] = { {"**", "</strong>"}, {"*", "</em>"}, {"~~", "</del>"}, {"</u>", "</u>"}, {"</mark>", "</mark>"}, {"</sup>", "</sup>"}, {"</sub>", "</sub>"} };
static void md_text(Mw *w, Buf *b, const Para *p, int a, int e, int mode, int bold0) {
  uint32_t before = 0;
  int opened = -1, n, i, j, k, sp = 0, stk[8], var[8], at[8], link = 0, bol = 1;
  uint32_t star = 0;
  int *bit, *lk;
  size_t shut_at = (size_t)-1, from = b->n;
#define C(i) (p->t[a + (i)].c)
#define F(i) fmt_get(p->t[a + (i)].f)
#define LEAF(i) (bit[i] & (MCODE | MRAW) || F(i)->kind)
  while (e > a && (p->t[e - 1].c == '\n' || p->t[e - 1].c == '\f')) e--;
  if ((n = e - a) <= 0) return;
  bit = xalloc(sizeof *bit * (size_t)(n + 1));
  lk = xalloc(sizeof *lk * (size_t)(n + 1));
  for (i = 0; i < n; i++) {
    bit[i] = md_bits(w, p, F(i), bold0);
    lk[i] = F(i)->link;
  }
  for (k = 0; k < 7; k++) for (i = 0; i < n; i = j) {                       /* emphasis neither starts nor ends with a space */
      int q, z;
      for (j = i; j < n && (bit[j] >> k & 1) == (bit[i] >> k & 1) && lk[j] == lk[i]; j++) {}
      if (!(bit[i] >> k & 1)) continue;
      for (q = i; q < j && !LEAF(q) && md_ws(C(q)); q++) bit[q] &= ~(1 << k);
      for (z = j - 1; z >= q && !LEAF(z) && md_ws(C(z)); z--) bit[z] &= ~(1 << k);
    }
  for (i = 0; i <= n; i++) {
    int want = i < n ? bit[i] & 127 : 0, l = i < n ? lk[i] : 0, keep;
    uint32_t c, nx;
    for (keep = 0; keep < sp && l == link && (want >> stk[keep] & 1); keep++) {}
    while (sp > keep) {
      sp--;
      buf_str(b, md_shut[stk[sp]][var[sp]]);
      shut_at = b->n;
      star = var[sp] || stk[sp] > 2 ? 0 : (uint32_t)md_shut[stk[sp]][0][0];
    }
    if (l != link) {
      if (link) {
        const char *u = str_get(link);
        buf_str(b, "](");
        if (!strncmp(u, "#_wc", 4)) {
          for (k = 0; k < w->nsl; k++) if ((int)w->d->s.p[w->sl[k].p]->bm == atoi(u + 4)) {
              buf_str(b, "#");
              md_url(b, w->sl[k].s);
              break;
            }
        }
        else md_url(b, u);
        buf_str(b, ")");
      }
      link = l;
      if (link) {                                                        /* the address itself: <https://...> */
        const char *u = str_get(link), *q = u;
        int plain = 1, off = !strncmp(u, "mailto:", 7) ? 7 : 0;
        q += off;
        for (j = i; j < n && lk[j] == link; j++) {
          if ((bit[j] & ~MU) || F(j)->kind || (unsigned char)*q <= 32 || (uint32_t)u8_get(&q) != C(j) || C(j) == '<' || C(j) == '>' || C(j) == '|') {
            plain = 0;
            break;
          }
        }
        if (plain && !*q && (off || !strncmp(u, "http://", 7) || !strncmp(u, "https://", 8))) {
          buf_fmt(b, "<%s>", u + off);
          link = 0;
          i = j - 1;
          bol = 0;
          for (k = 0; k < sp; k++) {} continue;
        }
        buf_str(b, "[");
        bol = 0;
      }
    }
    if (i >= n) break;
    while (sp < 7) {                                                       /* open the one that lasts longest first */
      int best = -1, end = -1, lim = n;
      uint32_t p0, n0, p1, n1;
      int tag = 0;
      for (k = 0; k < sp; k++) for (j = i; j < lim; j++) if (!(bit[j] >> stk[k] & 1) || lk[j] != l) {
            lim = j;
            break;
          }
      for (k = 0; k < 7; k++) if (want >> k & 1) {
          for (j = 0; j < sp && stk[j] != k; j++) {} if (j < sp) continue;
          for (j = i; j < lim && (bit[j] >> k & 1) && lk[j] == l; j++) {} if (j > end) {
            end = j;
            best = k;
          }
        }
      if (best < 0) break;
      if (best < 3) {                                                    /* would CommonMark see these marks? otherwise use tags */
        p0 = !i || C(i - 1) == '\n' ? (mode & MT ? ' ' : 0) : lk[i - 1] != l || LEAF(i - 1) ? '!' : C(i - 1);
        n0 = LEAF(i) ? '!' : C(i);
        p1 = LEAF(end - 1) ? '!' : C(end - 1);
        n1 = end >= n || C(end) == '\n' ? 0 : lk[end] != l || LEAF(end) ? '!' : C(end);
        { int held = 1 << best;
          for (k = 0; k < sp; k++) held |= 1 << stk[k];
          if (best < 2) {
            for (j = i; j < lim && (bit[j] >> !best & 1) && lk[j] == l; j++) {} if (j == end) held |= MB | MI;  /* *** opens and closes both */
          }
          if (want & ~held) n0 = '!';
          if (bit[end - 1] & 127 & ~held) p1 = '!';
        }   /* other marks in between */
        tag = (md_punct(n0) && !md_ws(p0) && !md_punct(p0)) || (md_punct(p1) && !md_ws(n1) && !md_punct(n1)) || (b->n == shut_at && star == (uint32_t)md_open[best][0][0]) || md_ws(n0) || md_ws(p1);
        if (opened != i) {
          before = md_prev(b->p + b->n, b->p + from);
          opened = i;
        }
        for (k = 0; k < sp; k++) if (!var[k] && md_open[stk[k]][0][0] == md_open[best][0][0] && best < 2 && stk[k] < 2 && !(md_ws(before) || (md_punct(before) && !md_punct(n0) && !(want & ~(1 << best))))) tag |= at[k] != i;   /* it could be taken for the end of the outer one */
      }
      at[sp] = i;
      stk[sp] = best;
      var[sp++] = tag;
      buf_str(b, md_open[best][tag]);
      bol = 0;
    }
    c = C(i);
    nx = i + 1 < n ? C(i + 1) : 0;
    if (F(i)->kind == K_SHAPE) continue;
    if (F(i)->kind == K_NOTE) {
      Note *t = note_get(F(i)->obj);
      const char *q = t ? t->text : "";
      buf_fmt(b, "[^%d]", ++w->nnotes);
      buf_fmt(&w->notes, "[^%d]: ", w->nnotes);
      for (; *q; q++) if (*q == '\n') buf_str(&w->notes, "\\\n    ");
        else {
          if (strchr("\\`*_[]<~&", *q)) buf_str(&w->notes, "\\");
          buf_add(&w->notes, q, 1);
        }
      buf_str(&w->notes, "\n");
      bol = 0;
      continue;
    }
    if (F(i)->kind == K_IMAGE) {
      Image *im = image_get(F(i)->obj);
      const char *r = im ? str_get(im->ref) : "", *q = strchr(r, 31);
      bol = 0;
      if (!im) continue;
      if (q && w->dir && strlen(w->dir) == (size_t)(q - r) && !strncmp(r, w->dir, (size_t)(q - r))) buf_str(b, q + 1);
      else {
        buf_fmt(b, "![](data:image/%s;base64,", !strcmp(im->ext, "jpg") ? "jpeg" : im->ext);
        b64(b, im->data, im->len);
        buf_str(b, ")");
      }
      continue;
    }
    if (bit[i] & (MCODE | MRAW)) {
      int raw = bit[i] & MRAW, run = 0, max = 0, pad;
      for (j = i; j < n && bit[j] == bit[i] && lk[j] == l && !F(j)->kind; j++) {
        run = C(j) == '`' ? run + 1 : 0;
        if (run > max) max = run;
      }
      pad = !raw && (C(i) == '`' || C(j - 1) == '`' || (md_ws(C(i)) && md_ws(C(j - 1))));
      if (pad) {
        for (k = i; k < j && C(k) == ' '; k++) {} if (k == j) pad = 0;
      }
      if (!raw) {
        for (k = 0; k <= max; k++) buf_str(b, "`");
        if (pad) buf_str(b, " ");
      }
      for (k = i; k < j; k++) {
        c = C(k);
        if (c == '|' && mode & MT) buf_str(b, "\\|");
        else if (c == '\n' || c == '\f') buf_str(b, raw && !(mode & MT) ? "\n" : " ");
        else buf_u8(b, c);
      }
      if (!raw) {
        if (pad) buf_str(b, " ");
        for (k = 0; k <= max; k++) buf_str(b, "`");
      }
      i = j - 1;
      bol = 0;
      continue;
    }
    if (c == '\n' || c == '\f') {
      if (mode & MH) {
        if (!bol) buf_str(b, " ");
      }
      else if (mode & MT) buf_str(b, "<br>");
      else {
        buf_str(b, "\\\n");
        bol = 1;
      }
      continue;
    }
    if ((c == ' ' || c == '\t') && (bol || i == n - 1 || (nx == '\n' && !(mode & MH) && !LEAF(i + 1)))) {
      buf_fmt(b, "&#%d;", (int)c);
      bol = 0;
      continue;
    }
    {
      int esc1 = 0;
      uint32_t pv = i && lk[i - 1] == l && !LEAF(i - 1) && bit[i - 1] == bit[i] ? C(i - 1) : 0, n2 = i + 1 < n && bit[i + 1] == bit[i] && lk[i + 1] == l ? nx : 0;
      if (c == '\\' || c == '`' || c == '*' || c == '[' || c == ']' || c == '~') esc1 = 1;
      else if (c == '_') esc1 = !(md_alnum(pv) && md_alnum(n2));
      else if (c == '|') esc1 = mode & MT;
      else if (c == '<') esc1 = md_alnum(nx) || nx == '/' || nx == '!' || nx == '?';
      else if (c == '!') esc1 = i + 1 < n && (nx == '[' || lk[i + 1] != l || F(i + 1)->kind);
      else if (c == '&') {
        if (nx == '#' || md_alnum(nx)) for (j = i + 1; j < n && j < i + 34; j++) {
            if (C(j) == ';') {
              esc1 = 1;
              break;
            }
            if (!md_alnum(C(j)) && C(j) != '#') break;
          }
      }
      else if (c == '#') esc1 = bol || ((mode & MH) && (!nx || nx == '#'));
      else if (bol && (c == '>' || c == '=')) esc1 = 1;
      else if (bol && (c == '+' || c == '-' || c == ':')) esc1 = !nx || nx == ' ' || nx == '\t' || nx == '\n' || nx == '-' || nx == '|';
      else if (bol && c >= '0' && c <= '9') {
        for (j = i; j < n && j < i + 9 && C(j) >= '0' && C(j) <= '9'; j++) {}
        if (j < n && (C(j) == '.' || C(j) == ')') && (j + 1 >= n || md_ws(C(j + 1)))) {
          for (; i < j; i++) buf_u8(b, C(i));
          buf_str(b, "\\");
          c = C(i);
        }
      }
      if (esc1) buf_str(b, "\\");
      buf_u8(b, c);
      bol = 0;
    }
  }
  free(bit);
  free(lk);
#undef C
#undef F
#undef LEAF
}
static void md_lines(Buf *b, const char *first, const char *rest, const char *s) {
  const char *e;
  int k = 0;
  do {
    e = strchr(s, '\n');
    buf_str(b, k++ ? rest : first);
    buf_add(b, s, e ? (size_t)(e - s) : strlen(s));
    if (e == s || !*s) while (b->n && b->p[b->n - 1] == ' ') b->n--;
    buf_str(b, "\n");
    s = e ? e + 1 : NULL;
  }
  while (s);
}
void md_write(const Doc *d, Buf *b, const char *dir) {
  int i, j, k, r, c, lctx = -1, cur[10] = {0}, cnt[10] = {0}, kind[10] = {0}, ind[11] = {0}, pq = 0, pitem = 0, first = 1, lq = 0, *c0 = xalloc(sizeof(int) * 65536);
  char oldq[80] = "";
  Mw w;
  memset(&w, 0, sizeof w);
  w.d = d;
  w.dir = dir;
  w.sl = md_slugs(d, &w.nsl);
  for (i = 0; i < d->s.n;) {
    const Para *p = d->s.p[i];
    int st = p->pf.style, q = st == ST_QUOTE, toc = st >= ST_TOC1 && st <= ST_TOC3, item = p->pf.list || toc, lv = 0;
    Buf t = {0};
    char pre[80], rest[80], qp[80] = "";
    if (p->tbl) {
      const Table *T = tbl_find(d, p->tbl);
      int id = p->tbl, al[MAX_TCOLS] = {0};
      if (!T) {
        i++;
        continue;
      }
      for (j = i; j < d->s.n && d->s.p[j]->tbl == id; j++) if (d->s.p[j]->row <= 1 && d->s.p[j]->col < MAX_TCOLS) al[d->s.p[j]->col] = d->s.p[j]->pf.align;
      if (!first) buf_str(b, "\n");
      for (r = 0; r < T->rows; r++) {
        buf_str(b, "|");
        for (c = 0; c < T->cols; c++) {
          int any = 0;
          buf_str(b, " ");
          for (; i < d->s.n && d->s.p[i]->tbl == id && d->s.p[i]->row == r && d->s.p[i]->col == c; i++) {
            const Para *x = d->s.p[i];
            if (any && x->n) buf_str(b, "<br>");
            if (x->n) any = 1;
            if (x->pf.list && x->n) buf_str(b, "• ");
            md_text(&w, b, x, 0, x->n, MT, !r);
          }
          buf_str(b, any ? " |" : "|");
        }
        buf_str(b, "\n");
        if (!r) {
          buf_str(b, "|");
          for (c = 0; c < T->cols; c++) buf_str(b, al[c] == AL_CENTER ? " :---: |" : al[c] == AL_RIGHT ? " ---: |" : " --- |");
          buf_str(b, "\n");
        }
      }
      lctx = -1;
      pq = pitem = first = 0;
      *oldq = 0;
      continue;
    }
    if (!p->n && !item && st != ST_CODE) {
      i++;
      continue;
    }
    if (st == ST_CODE && !p->pf.list) {
      const char *md = str_get(p->md);
      int run = 0, max = 2, front = !i && *md == '-';
      Buf f = {0};
      for (j = i; j < d->s.n && (j == i || (d->s.p[j]->pf.style == ST_CODE && !d->s.p[j]->md && !d->s.p[j]->tbl && !d->s.p[j]->pf.list)); j++) {
        const Para *x = d->s.p[j];
        if (j > i) buf_str(&t, "\n");
        for (k = 0; k < x->n; k++) {
          uint32_t u = x->t[k].c;
          run = u == '`' ? run + 1 : 0;
          if (run > max) max = run;
          if (u != 0xFFFC && u != '\f') buf_u8(&t, u);
        }
        run = 0;
      }
      buf_str(&t, "");
      i = j;
      if (front) {
        if (t.n) buf_fmt(b, "---\n%s\n---\n", t.p);
        else buf_str(b, "---\n---\n");
        free(t.p);
        first = 0;
        continue;
      }
      for (k = 0; k <= max; k++) buf_str(&f, "`");
      k = lctx >= 0 && !lq ? CLAMP((p->pf.left - d->s.st[st].pf.left) / 420, 0, lctx + 1) : 0;
      if (!k) lctx = -1;
      else lctx = k - 1;
      snprintf(pre, sizeof pre, "%*s", ind[k], "");
      if (!first) buf_str(b, "\n");
      buf_fmt(b, "%s%s%s\n", pre, f.p, *md == '`' ? md + 1 : "");
      if (t.n) md_lines(b, pre, pre, t.p);
      buf_fmt(b, "%s%s\n", pre, f.p);
      free(t.p);
      free(f.p);
      pq = pitem = first = 0;
      *oldq = 0;
      continue;
    }
    {
      size_t body = 0;
      int a = 0, e = p->n, h = st >= ST_H1 && st <= ST_H3 ? st - ST_H1 + 1 : st == ST_TITLE ? 1 : 0;
      if (toc) for (k = p->n - 1; k > 0; k--) if (p->t[k].c == '\t') {
            e = k;
            break;
          }
      if (item && e > 1 && (p->t[0].c == 0x2610 || p->t[0].c == 0x2611) && p->t[1].c == ' ') {
        buf_str(&t, p->t[0].c == 0x2610 ? "[ ] " : "[x] ");
        a = 2;
      }
      if (h) {
        const char *md = str_get(p->md);
        buf_fmt(&t, "%s ", st == ST_H3 && *md == '#' ? md : &"###"[3 - h]);
      }
      body = t.n;
      md_text(&w, &t, p, a, e, h ? MH : 0, 0);
      body = t.n - body;
      buf_str(&t, "");
      if (item && !body) {
        t.n = 0;
        buf_str(&t, "<!-- -->");
      };
      if (!item && !body) {
        free(t.p);
        i++;
        continue;
      }
    }
    if (item) {
      if (q != lq) lctx = -1;
      lq = q;
      if (q) strcpy(qp, "> ");
      int kd = toc ? LS_BULLET : p->pf.list, num = toc ? 0 : p->pf.num, sep = 0, turn;
      char mark[24];
      lv = toc ? st - ST_TOC1 : p->pf.lvl;
      if (lv > lctx + 1) lv = lctx + 1;
      if (lv > 8) lv = 8;
      turn = !lv && lctx >= 0 && kind[0] != kd;
      if (lv > lctx || kind[lv] != kd || cur[lv] != num) {
        sep = lv <= lctx && kind[lv] == kd && kd == LS_NUMBER;
        cnt[lv] = !lv && kd == LS_NUMBER ? c0[num & 65535] : 0;
        if (sep && cnt[lv]) cnt[lv] = 0;
      }
      kind[lv] = kd;
      cur[lv] = num;
      cnt[lv]++;
      if (!lv && kd == LS_NUMBER) c0[num & 65535] = cnt[0];
      if (kd == LS_BULLET) strcpy(mark, "- ");
      else snprintf(mark, sizeof mark, "%d. ", cnt[lv]);
      if (sep) buf_fmt(b, "%s%s%*s<!-- -->\n", pitem ? "" : q ? ">\n" : "\n", q ? "> " : "", ind[lv], "");
      else if (!first && (!pitem || q != pq || turn)) buf_str(b, q && !strcmp(qp, oldq) ? ">\n" : "\n");
      ind[lv + 1] = ind[lv] + (int)strlen(mark);
      snprintf(pre, sizeof pre, "%s%*s%s", q ? "> " : "", ind[lv], "", mark);
      snprintf(rest, sizeof rest, "%s%*s", q ? "> " : "", ind[lv + 1], "");
      lctx = lv;
    } else {
      k = lctx >= 0 && (q || !lq) ? CLAMP((p->pf.left - d->s.st[st].pf.left) / 420, 0, lctx + 1) : 0;
      if (!k) lctx = -1;
      else lctx = k - 1;
      if (k && lq) {
        strcpy(qp, "> ");
        snprintf(pre, sizeof pre, "> %*s", ind[k], "");
      }
      else {
        snprintf(pre, sizeof pre, "%*s%s", k ? ind[k] : 0, "", q ? "> " : "");
        if (q) strcpy(qp, pre);
      }
      strcpy(rest, pre);
      if (!first) {
        if (q && !strcmp(qp, oldq)) buf_fmt(b, "%.*s\n", (int)strlen(qp) - 1, qp);
        else buf_str(b, "\n");
      }
    }
    md_lines(b, pre, rest, t.p);
    free(t.p);
    pq = q;
    pitem = item;
    first = 0;
    i++;
    strcpy(oldq, qp);
  }
  if (w.notes.n) {
    buf_str(b, "\n");
    buf_add(b, w.notes.p, w.notes.n);
  }
  if (!b->n) buf_str(b, "\n");
  for (k = 0; k < w.nsl; k++) free(w.sl[k].s);
  free(w.sl);
  free(w.notes.p);
  free(c0);
}

/* ════════════════════════════════════════════════════════════════════
 * Apple Pages (2013 and later), reading only.  A .pages file is a ZIP (or a folder with an Index.zip) of
 * .iwa parts: Snappy blocks that hold protobuf messages, each with a type and a number by which others
 * refer to it.  The format is not published; what is read here was worked out from documents.  Unknown
 * parts are skipped, and what cannot be shown is reported with lose().
 * ════════════════════════════════════════════════════════════════════ */
typedef struct {
  const unsigned char *p, *e;
} Pb;                           /* a protobuf message */
typedef struct {
  int f, w;
  uint64_t v;
  Pb m;
} Pf;                           /* one field of it */
static int pb_var(Pb *b, uint64_t *v) {
  int s;
  *v = 0;
  for (s = 0; s < 64 && b->p < b->e; s += 7) {
    unsigned c = *b->p++;
    *v |= (uint64_t)(c & 127) << s;
    if (c < 128) return 1;
  }
  return 0;
}
static int pb_next(Pb *b, Pf *o) {
  uint64_t k;
  int i, n;
  if (b->p >= b->e || !pb_var(b, &k) || k >> 3 > 0xFFFFFF || !(k >> 3)) return 0;
  o->f = (int)(k >> 3);
  o->w = (int)(k & 7);
  o->v = 0;
  o->m.p = o->m.e = NULL;
  if (o->w == 0) return pb_var(b, &o->v);
  if (o->w == 2) {
    if (!pb_var(b, &k) || k > (uint64_t)(b->e - b->p)) return 0;
    o->m.p = b->p;
    o->m.e = b->p += k;
    return 1;
  }
  n = o->w == 1 ? 8 : o->w == 5 ? 4 : 0;
  if (!n || b->e - b->p < n) return 0;
  for (i = 0; i < n; i++) o->v |= (uint64_t)*b->p++ << 8 * i;
  return 1;
}
static int pb_find(Pb b, int f, Pf *o) {
  while (pb_next(&b, o)) if (o->f == f) return 1;
  return 0;
}
static Pb pb_sub(Pb b, int f) {
  Pf o;
  while (pb_next(&b, &o)) if (o.f == f && o.w == 2) return o.m;
  return (Pb) {
    NULL, NULL
  };
}
static uint64_t pb_u(Pb b, int f, uint64_t def) {
  Pf o;
  return pb_find(b, f, &o) && o.w == 0 ? o.v : def;
}
static double rd_f64(uint64_t v) {
  double d;
  memcpy(&d, &v, 8);
  return d;
}
static float pb_f(Pb b, int f, float def) {
  Pf o;
  double d;
  if (!pb_find(b, f, &o) || (o.w != 5 && o.w != 1)) return def;
  if (o.w == 5) {
    uint32_t u = (uint32_t)o.v;
    float g;
    memcpy(&g, &u, 4);
    d = g;
  }
  else d = rd_f64(o.v);
  return d > -20000 && d < 20000 ? (float)d : def;                         /* false for NaN, too */
}
static uint64_t pb_ref(Pb b, int f) {
  return pb_u(pb_sub(b, f), 1, 0);
}
static void pb_str(Pb b, int f, char *o, size_t cap) {
  Pb s = pb_sub(b, f);
  size_t n = (size_t)(s.e - s.p);
  if (n >= cap) n = cap - 1;
  if (n) memcpy(o, s.p, n);
  o[n] = 0;
  if (!valid_utf8((unsigned char *)o, n)) *o = 0;
}

typedef struct {
  uint64_t id;
  int type;
  Pb m;
} PgObj;
typedef struct {
  uint64_t key;
  Pb m;
} PgKey;
typedef struct {
  Doc *d;
  int cap;
  PgObj *o;
  int no, co;
  char **buf;
  int nbuf;
  size_t total;
  long long budget;
  Zip z, in;
  const char *dir;
} Pg;
static int pg_cmp(const void *a, const void *b) {
  uint64_t x = ((const PgObj *)a)->id, y = ((const PgObj *)b)->id;
  return x < y ? -1 : x > y;
}
static int pg_kcmp(const void *a, const void *b) {
  uint64_t x = ((const PgKey *)a)->key, y = ((const PgKey *)b)->key;
  return x < y ? -1 : x > y;
}
static const PgObj *pg_obj(const Pg *G, uint64_t id) {
  PgObj k = { id, 0, { NULL, NULL } };
  return id && G->no ? bsearch(&k, G->o, (size_t)G->no, sizeof k, pg_cmp) : NULL;
}
static int pg_type(const Pg *G, uint64_t id) {
  const PgObj *o = pg_obj(G, id);
  return o ? o->type : 0;
}
static Pb pg_msg(const Pg *G, uint64_t id) {
  const PgObj *o = pg_obj(G, id);
  return o ? o->m : (Pb) {
    NULL, NULL
  };
}

static int unsnap(Pb b, Buf *o) {
  uint64_t n;
  size_t from = o->n, end;
  if (!pb_var(&b, &n) || n > 1u << 20) return 0;                            /* Pages writes blocks of 64 KiB */
  end = from + (size_t)n;
  if (end + 1 > o->cap) {
    o->cap = end * 3 / 2 + 1;
    o->p = xrealloc(o->p, o->cap);
  }
  while (b.p < b.e) {
    unsigned t = *b.p++, k = t & 3;
    size_t l = t >> 2, back = 0, i, x = k == 0 ? (l >= 60 ? l - 59 : 0) : k == 3 ? 4 : k;
    if ((size_t)(b.e - b.p) < x) return 0;
    for (i = 0; i < x; i++) back |= (size_t)b.p[i] << 8 * i;
    b.p += x;
    if (!k) {
      if (x) l = back;
      l++;
      if (l > (size_t)(b.e - b.p) || l > end - o->n) return 0;
      memcpy(o->p + o->n, b.p, l);
      o->n += l;
      b.p += l;
      continue;
    }
    if (k == 1) {
      back |= (size_t)(t >> 5) << 8;
      l = (t >> 2 & 7) + 4;
    }
    else l++;
    if (!back || back > o->n - from || l > end - o->n) return 0;
    for (i = 0; i < l; i++, o->n++) o->p[o->n] = o->p[o->n - back];
  }
  o->p[o->n] = 0;
  return o->n == end;
}
static void pg_part(Pg *G, const unsigned char *p, size_t n) {
  Buf b = {0};
  Pb s;
  uint64_t l;
  while (n >= 4 && !p[0]) {
    size_t k = p[1] | (size_t)p[2] << 8 | (size_t)p[3] << 16;
    if (k > n - 4 || G->total + b.n > 256u << 20 || !unsnap((Pb) {
    p + 4, p + 4 + k
  }, &b)) break;
    p += 4 + k;
    n -= 4 + k;
  }
  if (!b.n) {
    free(b.p);
    return;
  }
  G->total += b.n;
  G->buf = xrealloc(G->buf, sizeof *G->buf * (size_t)(G->nbuf + 1));
  G->buf[G->nbuf++] = b.p;
  s.p = (unsigned char *)b.p;
  s.e = s.p + b.n;
  while (pb_var(&s, &l) && l <= (uint64_t)(s.e - s.p)) {
    Pb a = { s.p, s.p + l };
    uint64_t id = pb_u(a, 1, 0);
    int first = 1;
    Pf f;
    s.p += l;
    while (pb_next(&a, &f)) if (f.f == 2 && f.w == 2) {
        uint64_t k = pb_u(f.m, 3, 0);
        if (k > (uint64_t)(s.e - s.p)) return;
        if (first && G->no < 4000000) {
          if (G->no == G->co) {
            G->co = G->co * 2 + 1024;
            G->o = xrealloc(G->o, sizeof *G->o * (size_t)G->co);
          }
          G->o[G->no++] = (PgObj) {
            id, (int)(pb_u(f.m, 1, 0) & 0xFFFFFF), { s.p, s.p + k }
          };
        }
        first = 0;
        s.p += k;
      }
  }
}
/* Calls f for the names in the archive until it returns nonzero. */
static int zip_each(const Zip *z, int (*f)(void *, const char *), void *arg) {
  size_t e, cd;
  int i, n, r = 0;
  char nm[512];
  if (z->n < 22) return 0;
  for (e = z->n - 22; rd32(z->p + e) != 0x06054b50; e--) if (!e || z->n - e > 66000) return 0;
  n = (int)rd16(z->p + e + 10);
  cd = rd32(z->p + e + 16);
  for (i = 0; i < n && !r && cd + 46 <= z->n && rd32(z->p + cd) == 0x02014b50; i++) {
    size_t l = rd16(z->p + cd + 28);
    if (l > z->n - cd - 46) break;
    if (l < sizeof nm) {
      memcpy(nm, z->p + cd + 46, l);
      nm[l] = 0;
      r = f(arg, nm);
    }
    cd += 46 + l + rd16(z->p + cd + 30) + rd16(z->p + cd + 32);
  }
  return r;
}
static int pg_load(void *g, const char *nm) {
  Pg *G = g;
  size_t l = strlen(nm), n;
  unsigned char *p;
  if (l > 4 && !strcmp(nm + l - 4, ".iwa") && G->nbuf < 5000 && (p = zip_get(&G->in, nm, &n))) {
    pg_part(G, p, n);
    free(p);
  }
  return 0;
}
static int pg_is_old(void *u, const char *nm) {
  (void)u;
  return !strcmp(nm, "index.xml") || !strcmp(nm, "index.xml.gz") || !strcmp(nm, "index.apxl");
}
static int pg_is_locked(void *u, const char *nm) {
  (void)u;
  return !strncmp(nm, ".iwp", 4);
}

/* ── a text runs along with tables of "from this character on" ─────── */
typedef struct {
  Pb b, cur, nx;
  uint32_t at;
  int fresh;
} PgRun;
static void run_load(PgRun *r) {
  Pf f;
  while (pb_next(&r->b, &f)) if (f.f == 1 && f.w == 2) {
      r->nx = f.m;
      r->at = (uint32_t)pb_u(f.m, 1, 0);
      return;
    }
  r->at = 0xFFFFFFFFu;
}
static void run_open(PgRun *r, Pb story, int field) {
  memset(r, 0, sizeof *r);
  r->b = pb_sub(story, field);
  run_load(r);
}
static void run_to(PgRun *r, uint32_t i) {
  r->fresh = 0;
  while (r->at <= i && r->at != 0xFFFFFFFFu) {
    r->cur = r->nx;
    r->fresh = 1;
    run_load(r);
  }
}

static uint32_t pg_color(Pb c, uint32_t def) {
  float v[4];
  int i, m = (int)pb_u(c, 1, 0);
  if (m == 1) for (i = 0; i < 3; i++) v[i] = pb_f(c, 3 + i, 0);
  else if (m == 2) {
    float k = pb_f(c, 10, 0);
    for (i = 0; i < 3; i++) v[i] = (1 - pb_f(c, 7 + i, 0)) * (1 - k);
  }
  else if (m == 3) v[0] = v[1] = v[2] = pb_f(c, 11, 0);
  else return def;
  for (i = 0; i < 3; i++) v[i] = CLAMP(v[i], 0, 1) * 255 + .5f;
  return (uint32_t)v[0] << 16 | (uint32_t)v[1] << 8 | (uint32_t)v[2];
}
/* "HelveticaNeue-LightItalic" -> "Helvetica Neue", with the weight in the format */
static void pg_font(const char *ps, CharFmt *f) {
  static const char *const jp[][2] = { {"HiraMin", "ヒラギノ明朝 ProN"}, {"HiraginoSerif", "ヒラギノ明朝 ProN"}, {"HiraKaku", "ヒラギノ角ゴ ProN"}, {"HiraginoSans", "ヒラギノ角ゴ ProN"}, {"HiraMaru", "ヒラギノ丸ゴ ProN"}, {"YuMin", "游明朝"}, {"YuGo", "游ゴシック"}, {"TimesNewRoman", "Times New Roman"}, {"CourierNew", "Courier New"}, {"Arial", "Arial"} };
  char o[96];
  const char *s, *dash = strchr(ps, '-');
  size_t n = 0, i;
  if (*ps == '.' || !*ps) return;
  if (dash) {
    f->b = strstr(dash, "Bold") || strstr(dash, "Heavy") || strstr(dash, "Black") || !strcmp(dash, "-W6") || !strcmp(dash, "-W7") || !strcmp(dash, "-W8");
    f->i = strstr(dash, "Italic") || strstr(dash, "Oblique");
  }
  for (i = 0; i < sizeof jp / sizeof *jp; i++) if (!strncmp(ps, jp[i][0], strlen(jp[i][0]))) {
      f->font = (uint16_t)str_id(jp[i][1]);
      return;
    }
  for (s = ps; *s && s != dash && n < sizeof o - 2; s++) {
    if (s > ps && *s >= 'A' && *s <= 'Z' && s[-1] >= 'a' && s[-1] <= 'z') o[n++] = ' ';
    o[n++] = *s;
  }
  o[n] = 0;
  if (n && valid_utf8((unsigned char *)o, n)) f->font = (uint16_t)str_id(o);
}
static void pg_chars(Pb c, CharFmt *f) {                                     /* character properties over those of the parent */
  Pf o;
  char nm[96];
  int b = -1, i = -1;
  float z;
  while (pb_next(&c, &o)) switch (o.f) {
    case 1:
      b = o.v != 0;
      break;
    case 2:
      i = o.v != 0;
      break;
    case 5:
      if (o.w == 2 && o.m.e - o.m.p < 90) {
        memcpy(nm, o.m.p, (size_t)(o.m.e - o.m.p));
        nm[o.m.e - o.m.p] = 0;
        pg_font(nm, f);
      }
      break;
    case 7:
      if (o.w == 2) {
        f->color = pg_color(o.m, f->color);
        if (!f->color) f->color = NO_COLOR;
      }
      break;
    case 10:
      f->va = o.v == 1 ? VA_SUPER : o.v == 2 ? VA_SUB : VA_BASE;
      break;
    case 11:
      f->u = o.v == 2 ? U_DOUBLE : o.v ? U_SINGLE : U_NONE;
      break;
    case 12:
      f->s = o.v != 0;
      break;
    case 26:
      if (o.w == 2) f->hilite = pg_color(o.m, f->hilite);
      break;
    case 3:
      if (o.w == 5) {
        uint32_t u = (uint32_t)o.v;
        memcpy(&z, &u, 4);
        if (z >= 1 && z <= 1000) f->hps = (uint16_t)(z * 2 + .5f);
      }
      break;
    }
  if (b == 1) f->b = 1;                                                     /* 0 leaves a bold face bold */
  if (i == 1) f->i = 1;
}
static void pg_cstyle(const Pg *G, uint64_t id, CharFmt *f, int depth) {
  const PgObj *o = pg_obj(G, id);
  uint64_t up;
  if (!o || (o->type != 2021 && o->type != 2022)) return;
  if ((up = pb_ref(pb_sub(o->m, 1), 3)) && depth < 12) pg_cstyle(G, up, f, depth + 1);
  pg_chars(pb_sub(o->m, 11), f);
}
static int tw(float pt) {
  pt *= 20;
  return (int)(pt < 0 ? pt - .5f : pt + .5f);
}
static int pg_map(const char *s) {
  static const struct {
    const char *n;
    int st;
  } m[] = { {"Title", ST_TITLE}, {"タイトル", ST_TITLE}, {"Subtitle", ST_SUBTITLE}, {"サブタイトル", ST_SUBTITLE}, {"Heading", ST_H1}, {"Heading 1", ST_H1}, {"見出し", ST_H1}, {"見出し 1", ST_H1}, {"Heading 2", ST_H2}, {"Subheading", ST_H2}, {"見出し 2", ST_H2}, {"小見出し", ST_H2}, {"Heading 3", ST_H3}, {"見出し 3", ST_H3}, {"Caption", ST_CAPTION}, {"キャプション", ST_CAPTION}, {"Quote", ST_QUOTE}, {"引用", ST_QUOTE} };
  size_t i;
  for (i = 0; i < sizeof m / sizeof *m; i++) if (!strcmp(m[i].n, s)) return m[i].st;
  return ST_NORMAL;
}
/* pf->first is the distance from the margin here, as in the file; pg_para() makes it relative. */
static void pg_pstyle(const Pg *G, uint64_t id, CharFmt *f, ParaFmt *q, int depth) {
  const PgObj *o = pg_obj(G, id);
  Pb s, c;
  Pf t;
  uint64_t up;
  char nm[96], *r;
  if (!o || o->type != 2022) return;
  s = pb_sub(o->m, 1);
  if ((up = pb_ref(s, 3)) && depth < 12) pg_pstyle(G, up, f, q, depth + 1);
  pb_str(s, 1, nm, sizeof nm);
  if (*nm) {
    q->style = (uint8_t)pg_map(nm);
    if (!q->style) {
      pb_str(s, 2, nm, sizeof nm);
      if ((r = strstr(nm, "paragraphstyle-"))) q->style = (uint8_t)pg_map(r + 15);
    }
  }
  pg_chars(pb_sub(o->m, 11), f);
  for (c = pb_sub(o->m, 12); pb_next(&c, &t); ) {
    Pb one = { NULL, NULL };
    float v = 0;
    if (t.w == 5) {
      uint32_t u = (uint32_t)t.v;
      memcpy(&v, &u, 4);
      if (!(v > -5000 && v < 5000)) v = 0;
    }
    switch (t.f) {
    case 1:
      q->align = t.v == 1 ? AL_RIGHT : t.v == 2 ? AL_CENTER : t.v == 3 ? AL_JUSTIFY : AL_LEFT;
      break;
    case 7:
      q->first = tw(v);
      break;
    case 10:
      q->keep = t.v != 0;
      break;
    case 11:
      q->left = tw(v);
      break;
    case 13:
      if (t.w == 2) {
        float a = pb_f(t.m, 2, 1);
        int mode = (int)pb_u(t.m, 1, 0);
        a = mode ? (f->hps ? a / (f->hps * .6f) : 1) : a;
        q->line = (int)(CLAMP(a, .5f, 10) * 240 + .5f);
      }
      break;
    case 14:
      q->pgbrk = t.v != 0;
      break;
    case 19:
      q->right = tw(v);
      break;
    case 20:
      q->after = tw(v < 0 ? 0 : v);
      break;
    case 21:
      q->before = tw(v < 0 ? 0 : v);
      break;
    case 25:
      q->ntab = 0;
      memset(q->tab, 0, sizeof q->tab);
      one = t.m;
      {
        Pf e;
        while (one.p && q->ntab < MAX_TABS && pb_next(&one, &e)) if (e.f == 1 && e.w == 2) {
            TabStop *k = &q->tab[q->ntab];
            int al = (int)pb_u(e.m, 2, 0);
            k->pos = tw(pb_f(e.m, 1, 0));
            k->kind = al == 1 ? TAB_CENTER : al == 2 ? TAB_RIGHT : TAB_LEFT;
            k->leader = pb_sub(e.m, 3).p != pb_sub(e.m, 3).e;
            if (k->pos > 0 && (!q->ntab || k->pos > k[-1].pos)) q->ntab++;
            else memset(k, 0, sizeof *k);
          }
      }
      break;
    }
  }
}
static Para *pg_para(Pg *G, uint64_t style, CharFmt *f) {
  Para *p = para_new(G->d, ST_NORMAL);
  ParaFmt q = {0};
  q.line = 240;
  *f = G->d->s.st[ST_NORMAL].cf;
  f->hps = 24;
  pg_pstyle(G, style, f, &q, 0);
  q.left = CLAMP(q.left, 0, 20000);
  q.right = CLAMP(q.right, 0, 20000);
  q.first = CLAMP(q.first, 0, 20000) - q.left;
  p->pf = q;
  p->ef = fmt_id(f);
  return p;
}
static int pg_list(const Pg *G, uint64_t id, int lv) {                       /* a repeated field: one entry for each level */
  int up = 0, k, last;
  Pf o;
  for (; up < 12 && pg_type(G, id) == 2023; up++) {
    Pb m = pg_msg(G, id);
    for (k = 0, last = -1; pb_next(&m, &o); ) if (o.f == 11 && o.w == 0 && k++ <= lv) last = (int)o.v;
    if (last >= 0) return last == 3 ? LS_NUMBER : last ? LS_BULLET : LS_NONE;
    id = pb_ref(pb_sub(pg_msg(G, id), 1), 3);
  }
  return LS_NONE;
}
static uint64_t pg_story_of(const Pg *G, uint64_t id) {                       /* a text, or the first one an object refers to */
  Pb m;
  Pf o;
  if (pg_type(G, id) == 2001) return id;
  for (m = pg_msg(G, id); pb_next(&m, &o); ) if (o.w == 2) {
      uint64_t r = pb_u(o.m, 1, 0);
      if (pg_type(G, r) == 2001) return r;
    }
  return 0;
}
static void pg_text(Pg *G, uint64_t id, Buf *t) {
  Pb m = pg_msg(G, id);
  Pf o;
  if (pg_type(G, id) != 2001) return;
  while (pb_next(&m, &o)) if (o.f == 3 && o.w == 2) {
      G->budget -= o.m.e - o.m.p;
      if (G->budget > 0 && valid_utf8(o.m.p, (size_t)(o.m.e - o.m.p))) buf_add(t, o.m.p, (size_t)(o.m.e - o.m.p));
    }
  buf_str(t, "");
}
static void pg_plain(Pg *G, uint64_t id, Buf *o) {                           /* headers and footnotes: no formats */
  Buf t = {0};
  const char *s;
  int c;
  uint32_t i = 0;
  PgRun at;
  size_t from = o->n;
  pg_text(G, id, &t);
  run_open(&at, pg_msg(G, id), 9);
  for (s = t.p; s && (c = u8_get(&s)); i += c > 0xFFFF ? 2 : 1) {
    run_to(&at, i);
    if (c == 0xFFFC || c < 32 || c == 0x2028 || c == 0x2029) {
      uint64_t r = at.fresh ? pb_ref(at.cur, 2) : 0;
      if (c == 0xFFFC && pg_type(G, r) == 2043) buf_str(o, pb_u(pg_msg(G, r), 2, 0) == 1 ? "{pages}" : "{page}");
      else if (c == 0xFFFC && r) lose(G->d, _("pictures in headers and footnotes"));
      else if ((c == '\n' || c == '\t' || c > 0x2000) && o->n > from) buf_str(o, " ");
    } else buf_u8(o, (uint32_t)c);
  }
  while (o->n > from && o->p[o->n - 1] == ' ') o->p[--o->n] = 0;
  free(t.p);
}

/* ── pictures, text boxes and tables ───────────────────────────────── */
typedef struct {
  char tail[40], found[512];
} PgFind;
static int pg_find(void *a, const char *nm) {
  PgFind *f = a;
  const char *q;
  if (strncmp(nm, "Data/", 5) || !(q = strrchr(nm, '-')) || strncmp(q, f->tail, strlen(f->tail))) return 0;
  strcpy(f->found, nm);
  return 1;
}
static unsigned char *pg_data(Pg *G, uint64_t id, size_t *n) {
  PgFind f;
  Pb m;
  Pf o;
  int i, k;
  unsigned char *p;
  char nm[256], path[1400];
  if (!id) return NULL;
  snprintf(f.tail, sizeof f.tail, "-%llu.", (unsigned long long)id);
  if (zip_each(&G->z, pg_find, &f) && (p = zip_get(&G->z, f.found, n))) return p;
  for (i = 0; i < G->no; i++) if (G->o[i].type == 11006) for (m = G->o[i].m; pb_next(&m, &o); ) if (o.f == 4 && o.w == 2 && pb_u(o.m, 1, 0) == id) for (k = 4; k > 2; k--) {
            pb_str(o.m, k, nm, sizeof nm);
            if (!*nm || strchr(nm, '/') || strchr(nm, '\\')) continue;
            snprintf(path, sizeof path, "Data/%s", nm);
            if ((p = zip_get(&G->z, path, n))) return p;
            if (G->dir && snprintf(path, sizeof path, "%s/Data/%s", G->dir, nm) < (int)sizeof path && (p = file_read(path, n))) return p;
          }
  return NULL;
}
static int pg_image(Pg *G, uint64_t id) {
  Pb m = pg_msg(G, id), sz = pb_sub(pb_sub(pb_sub(m, 1), 1), 2), ms;
  float w = pb_f(sz, 1, 0), h = pb_f(sz, 2, 0), max = (float)page_colw(&G->d->s.pg) / 20;
  static const int from[] = { 11, 13, 12 };
  int i, im = 0;
  size_t n;
  for (i = 0; i < 3 && !im; i++) {
    unsigned char *p = pg_data(G, pb_ref(m, from[i]), &n);
    if (p && n < 0x7FFFFFFF && (G->budget -= (long long)n) > 0) im = image_add(p, (int)n, 0, 0);
    free(p);
  }
  if (!im) {
    lose(G->d, _("pictures in unknown formats"));
    return 0;
  }
  ms = pb_sub(pb_sub(pb_sub(pg_msg(G, pb_ref(m, 5)), 1), 1), 2);
  if (pb_f(ms, 1, w) < w - 1 || pb_f(ms, 2, h) < h - 1) lose(G->d, _("picture cropping"));
  if (w < 1 || h < 1) {
    w = image_get(im)->w;
    h = image_get(im)->h;
  }
  if (w > max) {
    h *= max / w;
    w = max;
  }
  return image_resized(im, w, h);
}
static void pg_put_image(Pg *G, Para *p, uint64_t id, CharFmt f) {
  int im = pg_image(G, id);
  Ch c = { 0xFFFC, 0 };
  if (!im) return;
  f.kind = K_IMAGE;
  f.obj = (uint16_t)im;
  f.va = 0;
  f.link = 0;
  c.f = fmt_id(&f);
  para_put(p, p->n, &c, 1);
}
static void pg_out(Pg *G, RCell *cell, Para *p) {
  if (cell) rc_add(cell, p);
  else push_para(G->d, p, &G->cap);
}
static void pg_story(Pg *G, uint64_t id, RCell *cell, int depth);
static void pg_table(Pg *G, uint64_t model, int depth);
static void pg_draw(Pg *G, uint64_t id, RCell *cell, int depth) {
  Pb m = pg_msg(G, id);
  Pf o;
  uint64_t r;
  CharFmt f;
  Para *p;
  Buf t = {0};
  if (depth > 8 || (G->budget -= 64) < 0) return;
  switch (pg_type(G, id)) {
  case 3005:
    p = pg_para(G, 0, &f);
    pg_put_image(G, p, id, f);
    if (p->n) pg_out(G, cell, p);
    else para_free(p);
    break;
  case 2011:
    if (!(r = pb_ref(m, 4))) r = pb_ref(m, 2);
    pg_text(G, r, &t);
    if (t.n) pg_story(G, r, cell, depth + 1);
    else lose(G->d, _("shapes"));
    free(t.p);
    break;
  case 3008:
    while (pb_next(&m, &o)) if (o.f == 2 && o.w == 2) pg_draw(G, pb_u(o.m, 1, 0), cell, depth + 1);
    break;
  case 6000:
    if (cell) lose(G->d, _("nested tables"));
    else pg_table(G, pb_ref(m, 2), depth + 1);
    break;
  case 3004:
  case 3009:
    lose(G->d, _("shapes"));
    break;
  case 0:
    break;
  default:
    lose(G->d, _("charts, videos and the like"));
  }
}
static void pg_story(Pg *G, uint64_t id, RCell *cell, int depth) {
  Pb m = pg_msg(G, id);
  Buf t = {0};
  PgRun ps, pd, ls, cs, at, sf, sn, fn, ex[8];
  const char *s;
  uint32_t i = 0;
  int c, k, begin = 1, brk = 0, num = 0, moved = 0;
  Para *p = NULL;
  CharFmt base, f;
  uint32_t fid = 0;
  uint64_t style = 0, list = 0, was = 0, *q = NULL;
  int nq = 0;
  memset(&base, 0, sizeof base);
  f = base;
  if (depth > 8 || (G->budget -= 64) < 0) return;
  pg_text(G, id, &t);
  run_open(&ps, m, 5);
  run_open(&pd, m, 6);
  run_open(&ls, m, 7);
  run_open(&cs, m, 8);
  run_open(&at, m, 9);
  run_open(&sf, m, 11);
  run_open(&sn, m, 14);
  run_open(&fn, m, 16);
  for (k = 0; k < 8; k++) run_open(&ex[k], m, 20 + k);
  for (s = t.p ? t.p : ""; ; i += c > 0xFFFF ? 2 : 1) {
    int any = begin;
    uint64_t r;
    c = u8_get(&s);
    if (begin) {
      int lv, start;
      run_to(&ps, i);
      run_to(&pd, i);
      run_to(&ls, i);
      run_to(&sn, i);
      if ((r = pb_ref(ps.cur, 2))) style = r;                           /* none: as before */
      if ((r = pb_ref(ls.cur, 2))) list = r;
      p = pg_para(G, style, &base);
      lv = (int)CLAMP(pb_u(pd.cur, 2, 0), 0, 8);
      start = (int)(pb_u(sn.cur, 2, 0) & 0xFFFF);
      if (brk) {
        p->pf.pgbrk = 1;
        brk = 0;
      }
      if ((k = pg_list(G, list, lv))) {
        p->pf.list = (uint8_t)k;
        p->pf.lvl = (uint8_t)lv;
        p->pf.left = 420 * (lv + 1);
        p->pf.first = -420;
        p->pf.ntab = 0;
        memset(p->pf.tab, 0, sizeof p->pf.tab);
        if (k == LS_NUMBER) {
          if (start || !num || list != was) {
            num = ++G->d->op;
            if (start > 1) lose(G->d, _("first numbers of lists"));
          }
          was = list;
          p->pf.num = (uint16_t)num;
        }
      }
      begin = 0;
    }
    run_to(&cs, i);
    run_to(&sf, i);
    run_to(&at, i);
    run_to(&fn, i);
    any |= cs.fresh | sf.fresh;
    for (k = 0; k < 8; k++) {
      run_to(&ex[k], i);
      any |= ex[k].fresh;
    }
    if (any) {
      f = base;
      pg_cstyle(G, pb_ref(cs.cur, 2), &f, 0);
      r = pb_ref(sf.cur, 2);
      if (pg_type(G, r) == 2032) {
        char u[1100];
        pb_str(pg_msg(G, r), 2, u, sizeof u);
        if (strchr(u, ':')) {
          f.link = (uint16_t)str_id(u);
          if (!f.u) f.u = U_SINGLE;
        }
        else if (*u) lose(G->d, _("links inside the document"));
      }
      for (k = 0; k < 8; k++) {
        char who[200], when[40] = "";
        Pb x;
        double z;
        time_t w;
        struct tm *tm;
        r = pb_ref(ex[k].cur, 2);
        x = pg_msg(G, r);
        if (pg_type(G, r) == 2060) {                                  /* a tracked change; who made it is in its session */
          pb_str(pg_msg(G, pb_ref(pg_msg(G, pb_ref(x, 2)), 2)), 1, who, sizeof who);
          {
            Pf o;
            z = pb_find(pb_sub(x, 3), 1, &o) && o.w == 1 ? rd_f64(o.v) : -1;
          }
          if (z > 0 && z < 4e9) {
            w = (time_t)(z + 978307200);
            if ((tm = gmtime(&w))) strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", tm);
          }
          f.chg = (uint16_t)chg_join(f.chg, chg_id(pb_u(x, 1, 1) == 2 ? 'D' : 'I', *who ? who : _("Author"), when));
        } else if (pg_type(G, r) == 2013) {                           /* a highlight with a comment */
          Pb y = pg_msg(G, pb_ref(x, 1));
          Pb tx = pb_sub(y, 1);
          Buf o = {0};
          pb_str(pg_msg(G, pb_ref(y, 3)), 1, who, sizeof who);
          if (tx.e > tx.p && tx.e - tx.p < 20000 && valid_utf8(tx.p, (size_t)(tx.e - tx.p))) {
            buf_fmt(&o, "%s\x1f\x1f", *who ? who : _("Author"));
            buf_add(&o, tx.p, (size_t)(tx.e - tx.p));
            buf_str(&o, "");
            f.cmt = (uint16_t)str_id(o.p);
            free(o.p);
          }
        }
      }
      fid = fmt_id(&f);
    }
    if (fn.fresh || (at.fresh && pg_type(G, pb_ref(at.cur, 2)) == 2008)) {
      uint64_t n = pg_story_of(G, pb_ref(fn.fresh ? fn.cur : at.cur, 2));
      if (n) {
        Buf o = {0};
        CharFmt g = f;
        Ch x = { 0xFFFC, 0 };
        const char *z;
        pg_plain(G, n, &o);
        buf_str(&o, "");
        for (z = o.p; *z == ' '; z++) {} g.kind = K_NOTE;
        g.link = 0;
        g.va = VA_SUPER;
        g.obj = (uint16_t)note_add(z);
        x.f = fmt_id(&g);
        para_put(p, p->n, &x, 1);
        free(o.p);
        if (c == 0xFFFC || (c && c < 32 && c != '\n' && c != '\t')) continue;
      }
    }
    if (c == 0xFFFC) {
      r = at.fresh ? pb_ref(at.cur, 2) : 0;
      if (pg_type(G, r) == 2003) {
        r = pb_ref(pg_msg(G, r), 1);
        if (pg_type(G, r) == 3005) pg_put_image(G, p, r, f);
        else {
          if (nq % 64 == 0) q = xrealloc(q, sizeof *q * (size_t)(nq + 64));
          q[nq++] = r;
        }
      }
      else if (pg_type(G, r) == 2240 || pg_type(G, r) == 2241) lose(G->d, _("Contents"));
      else if (r && pg_type(G, r) != 2008) lose(G->d, _("page numbers and the like in the text"));
      continue;
    }
    if (c && c != '\n' && c != 4 && c != 5 && c != 12 && c != 0x2029) {
      put_cp(p, c == 0x2028 ? '\n' : (uint32_t)c, fid);
      continue;
    }
    /* the end of a paragraph; objects anchored in it follow */
    brk = c == 4 || c == 5;
    if (c == 12) lose(G->d, _("column breaks"));
    if (!p->n && !cell && !p->pf.pgbrk && ((nq && c) || (brk && G->d->s.n && moved))) para_free(p);
    else pg_out(G, cell, p);
    p = NULL;
    moved = 1;
    for (k = 0; k < nq; k++) pg_draw(G, q[k], cell, depth + 1);
    nq = 0;
    begin = 1;
    if (!c) break;
  }
  free(q);
  free(t.p);
}
typedef struct {
  PgKey *k;
  int n;
} PgList;
static PgList pg_keys(const Pg *G, uint64_t id) {
  PgList l = { NULL, 0 };
  Pb m = pg_msg(G, id);
  Pf o;
  int cap = 0;
  if (pg_type(G, id) != 6005) return l;
  while (pb_next(&m, &o)) if (o.f == 3 && o.w == 2) {
      if (l.n == cap) {
        cap = cap * 2 + 64;
        l.k = xrealloc(l.k, sizeof *l.k * (size_t)cap);
      }
      l.k[l.n].key = pb_u(o.m, 1, 0);
      l.k[l.n++].m = o.m;
    }
  if (l.n) qsort(l.k, (size_t)l.n, sizeof *l.k, pg_kcmp);
  return l;
}
static Pb pg_key(const PgList *l, uint64_t key) {
  PgKey k = { key, { NULL, NULL } }, *r = l->n ? bsearch(&k, l->k, (size_t)l->n, sizeof k, pg_kcmp) : NULL;
  return r ? r->m : k.m;
}
static void pg_number(double v, Pb fmt, int money, Buf *o) {                 /* fmt: 1 kind, 2 decimals, 3 currency, 5 thousands separator */
  int type = (int)pb_u(fmt, 1, 0), dec = (int)CLAMP(pb_u(fmt, 2, 253), 0, 253);
  char t[400], cur[16];
  const char *s = t, *dot;
  if (type == 258) v *= 100;
  if (dec <= 20) snprintf(t, sizeof t, "%.*f", dec, v);
  else snprintf(t, sizeof t, fabs(v) < 1e15 ? "%.12g" : "%.15g", v);
  if (*s == '-') {
    buf_str(o, "-");
    s++;
  }
  if (type == 257 || money) {
    pb_str(fmt, 3, cur, sizeof cur);
    if (*cur) buf_str(o, !strcmp(cur, "USD") ? "$" : !strcmp(cur, "JPY") || !strcmp(cur, "CNY") ? "¥" : !strcmp(cur, "EUR") ? "€" : !strcmp(cur, "GBP") ? "£" : cur);
  }
  dot = strchr(s, '.');
  if (!dot) dot = s + strlen(s);
  for (; *s; s++) {
    buf_add(o, s, 1);
    if (pb_u(fmt, 5, 0) && !strchr(t, 'e') && s < dot - 1 && (dot - 1 - s) % 3 == 0) buf_str(o, ",");
  }
  if (type == 258) buf_str(o, "%");
}
static uint32_t pg_fill(const Pg *G, uint64_t id) {
  int k;
  for (k = 0; k < 12 && pg_type(G, id) == 6004; k++) {
    Pb c = pb_sub(pb_sub(pb_sub(pg_msg(G, id), 11), 1), 1);
    if (c.p) return pg_color(c, NO_COLOR);
    id = pb_ref(pb_sub(pg_msg(G, id), 1), 3);
  }
  return NO_COLOR;
}
static void pg_cell(Pg *G, RCell *e, const unsigned char *c, const unsigned char *end, const PgList l[4], Pb t, int zone, int depth) {
  static const uint32_t wide[] = { 16, 8, 8 };
  uint32_t fl = 0, v[20] = {0};
  const unsigned char *at[3] = { NULL, NULL, NULL };
  int i, type = 0;
  Buf o = {0};
  uint64_t style = pb_ref(t, 24 + zone), look = pb_ref(t, 18 + zone), rich = 0;
  CharFmt f;
  Para *p;
  double x = 0;
  if (c && end - c >= 12 && c[0] == 5) {
    type = c[1];
    fl = rd32(c + 8);
    c += 12;
    for (i = 0; i < 20; i++) if (fl >> i & 1) {
        size_t n = i < 3 ? wide[i] : 4;
        if ((size_t)(end - c) < n) {
          fl &= (1u << i) - 1;
          break;
        }
        if (i < 3) at[i] = c;
        else v[i] = rd32(c);
        c += n;
      }
  }
  if (fl & 0x20) {
    uint64_t r = pb_ref(pg_key(&l[1], v[5]), 4);
    if (r) look = r;
  }
  if (fl & 0x40) {
    uint64_t r = pb_ref(pg_key(&l[1], v[6]), 4);
    if (r) style = r;
  }
  e->shade = pg_fill(G, look);
  if (at[0]) {
    const unsigned char *b = at[0];
    int ex = ((b[15] & 127) << 7 | b[14] >> 1) - 0x1820;
    x = b[14] & 1;
    for (i = 13; i >= 0; i--) x = x * 256 + b[i];
    x = ex < 0 ? x / pow(10, -ex) : x * pow(10, ex);
    if (b[15] & 128) x = -x;
    if (!(fabs(x) < 1e300)) x = 0;
  }
  else if (at[1]) x = rd_f64((uint64_t)rd32(at[1]) | (uint64_t)rd32(at[1] + 4) << 32);
  if (type == 9 && fl & 0x10) rich = pg_story_of(G, pb_ref(pg_key(&l[2], v[4]), 9));
  else if (type == 3 && fl & 8) {
    Pb s = pb_sub(pg_key(&l[0], v[3]), 3);
    if (s.e > s.p && valid_utf8(s.p, (size_t)(s.e - s.p)) && (G->budget -= s.e - s.p) > 0) buf_add(&o, s.p, (size_t)(s.e - s.p));
  }
  else if ((type == 2 || type == 10) && (at[0] || at[1])) pg_number(x, pb_sub(pg_key(&l[3], fl & 0x4000 ? v[14] : v[13]), 6), type == 10, &o);
  else if (type == 5 && at[2]) {
    double z = rd_f64((uint64_t)rd32(at[2]) | (uint64_t)rd32(at[2] + 4) << 32);
    time_t w;
    struct tm *tm;
    char b[40];
    if (z > -6e10 && z < 2e11) {
      w = (time_t)(z + 978307200);
      if ((tm = gmtime(&w)) && strftime(b, sizeof b, "%Y-%m-%d", tm)) buf_str(&o, b);
    }
  }
  else if (type == 6) buf_str(&o, x != 0 ? "TRUE" : "FALSE");
  else if (type == 7) lose(G->d, _("durations in tables"));
  if (rich) pg_story(G, rich, e, depth + 1);
  if (!e->n) {
    const char *s;
    int k;
    buf_str(&o, "");
    p = pg_para(G, style, &f);
    for (s = o.p; (k = u8_get(&s)); ) if (k == '\n' || k == 0x2028 || k == 0x2029) put_cp(p, '\n', p->ef);
      else if (k != 0xFFFC) put_cp(p, (uint32_t)k, p->ef);
    rc_add(e, p);
  }
  free(o.p);
}
static void pg_table(Pg *G, uint64_t model, int depth) {
  Pb t = pg_msg(G, model), ds = pb_sub(t, 4), b, u;
  Pf o, w;
  int R, C, r, c, k, hr, hc, fr;
  PgList l[4];
  RTable T;
  const unsigned char **at;
  unsigned char *span, *cov, *vm;
  float dw = pb_f(t, 17, 98), ts;
  if (pg_type(G, model) != 6001) return;
  R = (int)CLAMP(pb_u(t, 6, 0), 0, MAX_TROWS + 1);
  C = (int)CLAMP(pb_u(t, 7, 0), 0, MAX_TCOLS + 1);
  if (R > MAX_TROWS) {
    R = MAX_TROWS;
    lose(G->d, _("a table with more than 4000 rows"));
  }
  if (C > MAX_TCOLS) {
    C = MAX_TCOLS;
    lose(G->d, _("a table with more than 63 columns"));
  }
  if (!R || !C || (G->budget -= (long long)R * C * 64) < 0) return;
  k = R * C;
  at = xalloc(sizeof *at * 2 * (size_t)k);
  span = xalloc((size_t)k);
  cov = xalloc((size_t)k);
  vm = xalloc((size_t)k);
  l[0] = pg_keys(G, pb_ref(ds, 4));
  l[1] = pg_keys(G, pb_ref(ds, 5));
  l[2] = pg_keys(G, pb_ref(ds, 17));
  l[3] = pg_keys(G, pb_ref(ds, 22));
  hr = (int)CLAMP(pb_u(t, 9, 0), 0, 9999);
  hc = (int)CLAMP(pb_u(t, 10, 0), 0, 9999);
  fr = (int)CLAMP(pb_u(t, 11, 0), 0, 9999);
  ts = (float)CLAMP(pb_u(pb_sub(ds, 3), 2, 256), 1, 65536);
  for (b = pb_sub(ds, 3); pb_next(&b, &o); ) if (o.f == 1 && o.w == 2 && pg_type(G, pb_ref(o.m, 2)) == 6002) {
      double top = (double)ts * (double)pb_u(o.m, 1, 0);
      for (u = pg_msg(G, pb_ref(o.m, 2)); pb_next(&u, &w); ) if (w.f == 5 && w.w == 2) {
          Pb data = pb_sub(w.m, 6), off = pb_sub(w.m, 7);
          double rr = top + (double)pb_u(w.m, 1, 0);
          int by = pb_u(w.m, 8, 0) ? 4 : 1;
          if (rr >= R) continue;
          for (c = 0, r = (int)rr; c < C && off.e - off.p >= 2 * (c + 1); c++) {
            size_t x = rd16(off.p + 2 * c);
            if (x != 0xFFFF && (x *= (size_t)by) < (size_t)(data.e - data.p)) {
              at[2 * (r * C + c)] = data.p + x;
              at[2 * (r * C + c) + 1] = data.e;
            }
          }
        }
    }
  for (u = pb_sub(pb_sub(t, 47), 2); pb_next(&u, &o); ) if (o.f == 3 && o.w == 2) for (b = pb_sub(pb_sub(o.m, 2), 1); pb_next(&b, &w); ) if (w.f == 1 && w.w == 2 && pb_u(w.m, 1, 0) == 67) {   /* merged cells: a range each */
          Pb x = pb_sub(pb_sub(w.m, 40), 3), y = pb_sub(pb_sub(w.m, 40), 4);
          uint64_t c0 = pb_u(x, 1, 0), c1 = pb_u(x, 2, c0), r0 = pb_u(y, 1, 0), r1 = pb_u(y, 2, r0);
          int ok = x.p && y.p && c0 <= c1 && r0 <= r1 && c1 < (uint64_t)C && r1 < (uint64_t)R;
          for (r = (int)r0; ok && r <= (int)r1; r++) for (c = (int)c0; c <= (int)c1; c++) if (cov[r * C + c] || span[r * C + c]) ok = 0;
          for (r = (int)r0; ok && r <= (int)r1; r++) {
            span[r * C + (int)c0] = (unsigned char)(c1 - c0 + 1);
            vm[r * C + (int)c0] = r1 > r0 ? (r == (int)r0 ? 1 : 2) : 0;
            for (c = (int)c0 + 1; c <= (int)c1; c++) cov[r * C + c] = 1;
          }
        }
  memset(&T, 0, sizeof T);
  T.borders = 1;
  T.header = hr > 0;
  T.ngrid = C;
  for (c = 0; c < C; c++) T.grid[c] = tw(CLAMP(dw, 5, 1500));
  for (u = pg_msg(G, pb_ref(ds, 2)); pb_next(&u, &o); ) if (o.f == 2 && o.w == 2) {
      uint64_t i = pb_u(o.m, 1, ~0ull);
      float z = pb_f(o.m, 2, 0);
      if (i < (uint64_t)C && z >= 5) T.grid[i] = tw(z);
    }
  {
    int sum = 0, room = page_colw(&G->d->s.pg);
    for (c = 0; c < C; c++) sum += T.grid[c];
    if (sum > room) for (c = 0; c < C; c++) T.grid[c] = (int)((double)T.grid[c] * room / sum);
  }
  for (r = 0; r < R; r++) {
    rt_row(&T);
    for (c = 0; c < C; c++) if (!cov[r * C + c]) {
        RCell *e = rt_cell(&T);
        int i = r * C + c;
        e->span = span[i] ? span[i] : 1;
        e->vm = vm[i];
        pg_cell(G, e, at[2 * i], at[2 * i + 1], l, t, r < hr ? 1 : r >= R - fr ? 3 : c < hc ? 2 : 0, depth);
      }
  }
  if (G->d->s.n && G->d->s.p[G->d->s.n - 1]->tbl) push_para(G->d, para_new(G->d, ST_NORMAL), &G->cap);   /* two tables in a row stay two */
  rt_done(G->d, &T, &G->cap);
  for (k = 0; k < 4; k++) free(l[k].k);
  free(at);
  free(span);
  free(cov);
  free(vm);
}
static void pg_page(Pg *G, Pb doc, Pb body) {
  PageSetup *g = &G->d->s.pg;
  Pb c;
  PgRun r;
  int k, side;
  float gap;
  g->w = CLAMP(tw(pb_f(doc, 30, 595)), 2000, 31680);
  g->h = CLAMP(tw(pb_f(doc, 31, 842)), 2000, 31680);
  g->l = CLAMP(tw(pb_f(doc, 32, 72)), 0, 31680);
  g->r = CLAMP(tw(pb_f(doc, 33, 72)), 0, 31680);
  g->t = CLAMP(tw(pb_f(doc, 34, 72)), 0, 31680);
  g->b = CLAMP(tw(pb_f(doc, 35, 72)), 0, 31680);
  if (g->l + g->r > g->w - 1000) g->l = g->r = (g->w - 1000) / 2;
  if (g->t + g->b > g->h - 1000) g->t = g->b = (g->h - 1000) / 2;
  run_open(&r, body, 12);
  run_to(&r, 0);
  c = pb_sub(pb_sub(pg_msg(G, pb_ref(r.cur, 2)), 11), 7);
  if (pb_sub(c, 1).p) {
    g->cols = (int)CLAMP(pb_u(pb_sub(c, 1), 1, 1), 1, 8);
    gap = pb_f(pb_sub(c, 1), 2, 0);
    g->gap = CLAMP((int)(gap * (float)(g->w - g->l - g->r)), 0, 2880);
  }
  else if (c.p != c.e) {
    g->cols = 2;
    g->gap = 720;
    lose(G->d, _("separate column widths"));
  }
  while (g->cols > 1 && page_colw(g) < 900) g->cols--;
  if (r.at != 0xFFFFFFFFu) lose(G->d, _("columns that change on the way"));
  /* headers: the first section that has any; three fields side by side become one line */
  for (side = 1; side < 3; side++) {
    int done = 0;
    for (run_open(&r, body, 17); !done && r.at != 0xFFFFFFFFu; ) {
      Pb pt;
      Pf o;
      Buf b = {0};
      int slot = 0, al = AL_LEFT, n = 0;
      r.cur = r.nx;
      run_load(&r);
      pt = pg_msg(G, pb_ref(pg_msg(G, pb_ref(r.cur, 2)), 25));
      while (pb_next(&pt, &o)) if (o.f == side && o.w == 2) {
          Buf x = {0};
          pg_plain(G, pb_u(o.m, 1, 0), &x);
          if (x.n) {
            if (n++) buf_str(&b, "　");
            else al = slot;
            buf_add(&b, x.p, x.n);
          }
          slot++;
          free(x.p);
        }
      if (n) {
        buf_str(&b, "");
        k = str_id(b.p);
        al = n > 1 ? AL_CENTER : CLAMP(al, 0, 2);
        if (side == 1) {
          G->d->s.hdr = k;
          G->d->s.hal = (uint8_t)al;
        }
        else {
          G->d->s.ftr = k;
          G->d->s.fal = (uint8_t)al;
        }
        done = 1;
        if (n > 1) lose(G->d, _("left and right parts of the header"));
      }
      free(b.p);
    }
  }
}
/* dir: the folder, when the document is one; data is its Index.zip then */
Doc *pages_read(const unsigned char *data, size_t size, const char *dir, char *err, size_t cap) {
  Pg G;
  unsigned char *in = NULL;
  size_t n;
  Pb doc, m, u;
  Pf o, e;
  uint64_t body = 0;
  int i;
  Doc *d = NULL;
  memset(&G, 0, sizeof G);
  G.z.p = data;
  G.z.n = size;
  G.in = G.z;
  G.dir = dir;
  G.budget = 1ll << 29;
  if ((in = zip_get(&G.z, "Index.zip", &n))) {
    G.in.p = in;
    G.in.n = n;
  }
  if (zip_each(&G.z, pg_is_locked, NULL)) snprintf(err, cap, _("Pages documents with a password cannot be opened. Remove the password in Pages"));
  else if (zip_each(&G.z, pg_is_old, NULL)) snprintf(err, cap, _("Documents of Pages '09 or older are not supported. Open and save them with a current Pages"));
  else {
    zip_each(&G.in, pg_load, &G);
    if (G.no) qsort(G.o, (size_t)G.no, sizeof *G.o, pg_cmp);
    if (pg_type(&G, 1) == 10000) body = pb_ref(pg_msg(&G, 1), 4);
    else if (G.no) snprintf(err, cap, _("Not a Pages document (Numbers and Keynote files cannot be opened)"));
  }
  if (pg_type(&G, 1) == 10000) {
    doc = pg_msg(&G, 1);
    d = G.d = start();
    begin_doc(d);
    pg_page(&G, doc, pg_msg(&G, body));
    pg_story(&G, body, NULL, 0);
    for (m = pg_msg(&G, pb_ref(doc, 3)); pb_next(&m, &o); ) if (o.f == 1 && o.w == 2)   /* what lies freely on the pages comes after the text */
        for (u = o.m; pb_next(&u, &e); ) if (e.f > 1 && e.w == 2) {
            Pf x;
            Pb y = e.m;
            while (pb_next(&y, &x)) if (x.f == 1 && x.w == 2) {
                uint64_t id = pb_u(x.m, 1, 0);
                if (pg_type(&G, id)) {
                  lose(d, _("positions of pictures and text boxes"));
                  pg_draw(&G, id, NULL, 1);
                }
              }
          }
    if (!d->s.n) push_para(d, para_new(d, ST_NORMAL), &G.cap);
    d->op = 0;
    if (G.budget < 0) lose(d, _("a part that is too large"));
    finish(d);
  }
  for (i = 0; i < G.nbuf; i++) free(G.buf[i]);
  free(G.buf);
  free(G.o);
  free(in);
  return d;
}

/* ════════════════════════════════════════════════════════════════════
 * Opening and saving
 * ════════════════════════════════════════════════════════════════════ */
static int is_md(const char *p) {
  return ext_is(p, "md") || ext_is(p, "markdown") || ext_is(p, "mdown") || ext_is(p, "mkd");
}
static char *dir_of(const char *path) {
  size_t n = strlen(path);
  char *s;
  while (n && path[n - 1] != '/' && path[n - 1] != '\\') n--;
  s = xalloc(n + 1);
  memcpy(s, path, n);
  return s;
}
#ifdef _WIN32
static wchar_t *widen(const char *s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t *w = xalloc(sizeof *w * (size_t)(n + 1));
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
static FILE *u_open(const char *p, const char *m) {
  wchar_t *w = widen(p), *k = widen(m);
  FILE *f = _wfopen(w, k);
  free(w);
  free(k);
  return f;
}
static int u_replace(const char *a, const char *b) {
  wchar_t *x = widen(a), *y = widen(b);
  int ok = MoveFileExW(x, y, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  free(x);
  free(y);
  return ok;
}
static void u_remove(const char *p) {
  wchar_t *w = widen(p);
  _wremove(w);
  free(w);
}
#else
#define u_open fopen
#define u_replace(a, b) (!rename(a, b))
#define u_remove remove
#endif
FILE *file_open(const char *path, const char *mode) {
  return u_open(path, mode);
}
int file_replace(const char *a, const char *b) {
  return u_replace(a, b);
}
void file_remove(const char *p) {
  u_remove(p);
}
void doc_pack(const Doc *d, const char *path, Buf *b) {
  Pos q;
  char *dir;                                                         /* DOCX has no place for what Para.md holds, Markdown none for changes and comments */
  if (!is_md(path) || change_next(d, (Pos) {
  0, 0
}, &q) || comment_next(d, (Pos) {
  0, 0
}, &q)) {
    docx_write(d, b);
    return;
  }
  dir = dir_of(path);
  md_write(d, b, dir);
  free(dir);
}
Doc *doc_unpack(const unsigned char *p, size_t n, const char *path) {
  char *dir;
  Doc *d;
  if (n >= 4 && !memcmp(p, "PK\3\4", 4)) return docx_read(p, n);
  if (!is_md(path)) return NULL;
  dir = dir_of(path);
  d = md_read(p, n, dir);
  free(dir);
  return d;
}
Doc *doc_open(const char *path, char *err, size_t cap) {
  FILE *f;
  Buf b = {0};
  char t[65536];
  const char *folder = NULL;
  size_t n;
  Doc *d;
  if (ext_is(path, "pages") && snprintf(t, sizeof t, "%s/Index.zip", path) < (int)sizeof t && (f = u_open(t, "rb"))) folder = path;
  else f = u_open(path, "rb");
  *err = 0;
  if (!f) {
    snprintf(err, cap, _("Cannot open the file: %s"), strerror(errno));
    return NULL;
  }
  while ((n = fread(t, 1, sizeof t, f)) > 0 && b.n < 1u << 30) buf_add(&b, t, n);
  if (ferror(f)) {
    snprintf(err, cap, _("An error occurred while reading"));
    fclose(f);
    free(b.p);
    return NULL;
  }
  fclose(f);
  buf_str(&b, "");
  if (b.n >= 4 && !memcmp(b.p, "PK\3\4", 4)) {
    d = folder ? NULL : docx_read((unsigned char *)b.p, b.n);
    if (!d) d = pages_read((unsigned char *)b.p, b.n, folder, err, cap);
  }
  else if (b.n >= 8 && !memcmp(b.p, "\xD0\xCF\x11\xE0", 4)) {
    if (!(d = doc97_read((unsigned char *)b.p, b.n, err, cap)) && !*err) snprintf(err, cap, _("Not a Word document, damaged, or protected with a password"));
  }
  else if (b.n >= 5 && !memcmp(b.p, "{\\rtf", 5)) d = rtf_read((unsigned char *)b.p, b.n);
  else if (ext_is(path, "html") || ext_is(path, "htm")) d = html_read((unsigned char *)b.p, b.n);
  else if (ext_is(path, "docx") || ext_is(path, "pdf") || ext_is(path, "pages")) d = NULL;
  else if (is_md(path)) {
    char *dir = dir_of(path);
    d = md_read((unsigned char *)b.p, b.n, dir);
    free(dir);
  }
  else d = txt_read((unsigned char *)b.p, b.n);
  free(b.p);
  if (!d && !*err) snprintf(err, cap, _("This document cannot be read (damaged or in an unknown format)"));
  return d;
}
int doc_save(Doc *d, const char *path, char *err, size_t cap) {
  Buf b = {0};
  FILE *f;
  char tmp[4096];
  int ok;
  Doc *own = NULL;
  if (ext_is(path, "rtf") || ext_is(path, "html") || ext_is(path, "htm") || ext_is(path, "txt") || is_md(path)) {
    Pos q;
    if (change_next(d, (Pos) {
    0, 0
  }, &q)) d = own = doc_final(d);
  }
  if (ext_is(path, "docx")) docx_write(d, &b);
  else if (ext_is(path, "rtf")) {
    doc_layout(d);
    rtf_write(d, &b);
  }
  else if (ext_is(path, "html") || ext_is(path, "htm")) html_write(d, &b);
  else if (is_md(path)) {
    char *dir = dir_of(path);
    md_write(d, &b, dir);
    free(dir);
  }
  else if (ext_is(path, "pdf")) pdf_write(d, &b);
  else if (ext_is(path, "txt")) {
    char *s = doc_text(d);
    buf_str(&b, s);
    if (b.n && b.p[b.n - 1] != '\n') buf_str(&b, "\n");
    free(s);
  }
  else if (ext_is(path, "pages")) {
    snprintf(err, cap, _("Pages files cannot be written. Pages opens files saved as .docx"));
    return 0;
  }
  else {
    snprintf(err, cap, _("The file name must end in .docx .rtf .html .md .txt or .pdf"));
    return 0;
  }
  doc_free(own);
  /* write beside the target first, so a full disk never destroys the old file */
  if (snprintf(tmp, sizeof tmp, "%s.wc-tmp", path) >= (int)sizeof tmp || !(f = u_open(tmp, "wb"))) {
    snprintf(err, cap, _("Cannot write: %s"), strerror(errno));
    free(b.p);
    return 0;
  }
  ok = fwrite(b.p, 1, b.n, f) == b.n;
  if (fclose(f)) ok = 0;
  if (!ok || !u_replace(tmp, path)) {
    snprintf(err, cap, _("Could not save: %s"), strerror(errno));
    u_remove(tmp);
    free(b.p);
    return 0;
  }
  free(b.p);
  return 1;
}

/* ════════════════════════════════════════════════════════════════════
 * PDF.  Glyph outlines become Type 3 fonts with a ToUnicode map: works with any font the screen uses
 * (also collections and CFF), looks the same everywhere and stays searchable.
 * ════════════════════════════════════════════════════════════════════ */
typedef struct {
  GRef g;
  uint32_t cp;
} PG;
typedef struct {
  PG *g;
  int n;
} PFont;                /* 255 glyphs each, code = index + 1 */
typedef struct {
  int src, obj;
} PImg;
typedef struct {
  int page;
  float x0, y0, x1, y1;
  int link;
} PLink;
typedef struct {
  Buf *o;
  size_t *off;
  int nobj;
  PFont *f;
  int nf;
  PImg *im;
  int nim;
  PLink *lk;
  int nlk;
  int *hash, hc, hn;
  Buf c;
  float ph;
  Doc *d;
  int page;
} Pdf;

static int obj_new(Pdf *p) {
  p->off = xrealloc(p->off, sizeof *p->off * (size_t)(p->nobj + 2));
  p->off[++p->nobj] = 0;
  return p->nobj;
}
static void obj_begin(Pdf *p, int id) {
  p->off[id] = p->o->n;
  buf_fmt(p->o, "%d 0 obj\n", id);
}
static void obj_stream(Pdf *p, int id, const char *dict, const void *data, size_t n, int pack) {
  Buf z = {0};
  if (pack && !zlib_pack(data, n, &z)) pack = 0;
  obj_begin(p, id);
  buf_fmt(p->o, "<<%s%s/Length %zu>>\nstream\n", dict, pack ? "/Filter/FlateDecode" : "", pack ? z.n : n);
  buf_add(p->o, pack ? z.p : data, pack ? z.n : n);
  buf_str(p->o, "\nendstream\nendobj\n");
  free(z.p);
}
static int glyph_code(Pdf *p, const GRef *g, uint32_t cp) {   /* font * 256 + code */
  uint32_t h;
  int k;
  if (p->hn * 2 >= p->hc) {
    int oc = p->hc, *old = p->hash;
    p->hc = oc ? oc * 2 : 1024;
    p->hash = xalloc(sizeof(int) * (size_t)p->hc);
    for (k = 0; k < oc; k++) if (old[k]) {
        const PG *q = &p->f[old[k] >> 8].g[(old[k] & 255) - 1];
        for (h = (q->cp * 31u + (uint32_t)q->g.glyph * 7u + (uint32_t)face_id(q->g.face) + q->g.sb * 3u + q->g.si * 5u) & (uint32_t)(p->hc - 1); p->hash[h]; h = (h + 1) & (uint32_t)(p->hc - 1)) {} p->hash[h] = old[k];
      }
    free(old);
  }
  for (h = (cp * 31u + (uint32_t)g->glyph * 7u + (uint32_t)face_id(g->face) + g->sb * 3u + g->si * 5u) & (uint32_t)(p->hc - 1); p->hash[h]; h = (h + 1) & (uint32_t)(p->hc - 1)) {
    const PG *q = &p->f[p->hash[h] >> 8].g[(p->hash[h] & 255) - 1];
    if (q->cp == cp && q->g.glyph == g->glyph && q->g.face == g->face && q->g.sx == g->sx && q->g.sb == g->sb && q->g.si == g->si) return p->hash[h];
  }
  if (!p->nf || p->f[p->nf - 1].n == 255) {
    p->f = xrealloc(p->f, sizeof *p->f * (size_t)(p->nf + 1));
    p->f[p->nf].g = xalloc(sizeof(PG) * 255);
    p->f[p->nf++].n = 0;
  }
  PFont *f = &p->f[p->nf - 1];
  f->g[f->n].g = *g;
  f->g[f->n].cp = cp;
  f->n++;
  p->hn++;
  return p->hash[h] = (p->nf - 1) << 8 | f->n;
}
static void color(Pdf *p, uint32_t c, int stroke) {
  if (c == NO_COLOR) c = 0;
  buf_fmt(&p->c, "%.3f %.3f %.3f %s\n", (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., stroke ? "RG" : "rg");
}
static void rect(Pdf *p, float x, float y, float w, float h, uint32_t c) {
  color(p, c, 0);
  buf_fmt(&p->c, "%.2f %.2f %.2f %.2f re f\n", x, p->ph - y - h, w, h);
}
static void put_ch(Pdf *p, uint32_t c, const CharFmt *f, float pt, float x, float y) {
  GRef g = font_glyph(f->font, f->b, f->i, c);
  int code;
  if (!g.face || c < 32) return;
  code = glyph_code(p, &g, c);
  buf_fmt(&p->c, "/F%d 1 Tf %.3f 0 0 %.3f %.2f %.2f Tm <%02X> Tj\n", code >> 8, pt * (f->sc ? (float)f->sc / 100 : 1), pt, x + g.dx * pt, p->ph - y, code & 255);
}
static void put_str(Pdf *p, const char *s, const CharFmt *f, float pt, float x, float y) {
  int c;
  color(p, f->color, 0);
  if (f->b) color(p, f->color, 1);                       /* made-up bold letters have an outline */
  buf_str(&p->c, "BT\n");
  while ((c = u8_get(&s))) {
    put_ch(p, (uint32_t)c, f, pt, x, y);
    x += font_glyph(f->font, f->b, f->i, (uint32_t)c).adv * pt;
  }
  buf_str(&p->c, "ET\n");
}
static int img_obj(Pdf *p, Image *im) {
  int i, w, h, n, id, m = 0, alpha = 0;
  char dict[256];
  unsigned char *px, *rgb, *a;
  const unsigned char *s = im->data;
  for (i = 0; i < p->nim; i++) if (p->im[i].src == im->src) return p->im[i].obj;
  id = obj_new(p);
  p->im = xrealloc(p->im, sizeof *p->im * (size_t)(p->nim + 1));
  p->im[p->nim++] = (PImg) {
    im->src, id
  };
  if (!strcmp(im->ext, "jpg")) {                     /* baseline and progressive JPEG go in as they are */
    int comps = 0;
    for (i = 2; i + 9 < im->len && s[i] == 0xFF;) {
      int k = s[i + 1];
      if (k == 0xFF) {
        i++;
        continue;
      }
      if (k >= 0xC0 && k <= 0xC2) {
        comps = s[i + 9];
        break;
      }
      if (k == 0xDA) break;
      i += 2 + (s[i + 2] << 8 | s[i + 3]);
    }
    if (comps == 1 || comps == 3) {
      snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/%s/Filter/DCTDecode", im->pw, im->ph, comps == 1 ? "DeviceGray" : "DeviceRGB");
      obj_stream(p, id, dict, s, (size_t)im->len, 0);
      return id;
    }
  }
  px = img_rgba(im->data, im->len, &w, &h);
  if (!px) {
    obj_begin(p, id);
    buf_str(p->o, "null\nendobj\n");
    return id;
  }
  n = w * h;
  rgb = xrealloc(NULL, (size_t)n * 3);
  a = xrealloc(NULL, (size_t)n);
  for (i = 0; i < n; i++) {
    memcpy(rgb + i * 3, px + i * 4, 3);
    a[i] = px[i * 4 + 3];
    if (a[i] != 255) alpha = 1;
  }
  if (alpha) {
    m = obj_new(p);
    snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray", w, h);
    obj_stream(p, m, dict, a, (size_t)n, 1);
  }
  n = snprintf(dict, sizeof dict, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB", w, h);
  if (m) snprintf(dict + n, sizeof dict - (size_t)n, "/SMask %d 0 R", m);
  obj_stream(p, id, dict, rgb, (size_t)w * (size_t)h * 3, 1);
  free(px);
  free(rgb);
  free(a);
  return id;
}
static void draw_line(Pdf *p, const Para *q, const PLine *l, float x, float y, const char *label) {
  float *t = line_xs(q, l), *xs;
  int i, k, n = l->b - l->a, chg = 0;
  float base = y + l->asc;
  xs = xalloc(sizeof(float) * (size_t)(n + 1));
  memcpy(xs, t, sizeof(float) * (size_t)(n + 1));
  if (label && *label) {
    CharFmt f = label_fmt(q);
    float lx = x + (float)(q->pf.left + q->pf.first) / 20;
    put_str(p, label, &f, f.hps / 2.f, lx < x ? x : lx, base);
  }
  for (i = 0; i < n; i = k) {
    CharFmt look;
    const CharFmt *f = chg_look(fmt_get(q->t[l->a + i].f), &look);
    float pt = f->hps / 2.f, by = base, x0 = x + xs[i], x1;
    int j;
    for (k = i + 1; k < n && q->t[l->a + k].f == q->t[l->a + i].f; k++) {}
    x1 = x + xs[k];
    chg |= f->chg;
    if (f->hilite != NO_COLOR) rect(p, x0, y, x1 - x0, l->h, f->hilite);
    if (f->link) {
      p->lk = xrealloc(p->lk, sizeof *p->lk * (size_t)(p->nlk + 1));
      p->lk[p->nlk++] = (PLink) {
        p->page, x0, p->ph - y - l->h, x1, p->ph - y, f->link
      };
    }
    if (f->kind == K_IMAGE) {
      Image *im = image_get(f->obj);
      if (!im) continue;
      for (j = i; j < k; j++) {
        float w = xs[j + 1] - xs[j];
        if (l->gaps) w = im->w < w ? im->w : w;
        float h = im->h * w / im->w;
        int o = img_obj(p, im);
        buf_fmt(&p->c, "q %.2f 0 0 %.2f %.2f %.2f cm /I%d Do Q\n", w, h, x + xs[j], p->ph - base, o);
      }
      continue;
    }
    if (f->kind == K_NOTE) {
      for (j = i; j < k; j++) {
        char s[16];
        Note *nt = note_get(f->obj);
        snprintf(s, sizeof s, "%d", nt ? nt->no : 1);
        put_str(p, s, f, pt * .62f, x + xs[j], base - pt * .35f);
      }
      continue;
    }
    if (f->va) {
      by += f->va == VA_SUPER ? -pt * .35f : pt * .12f;
      pt *= .62f;
    }
    color(p, f->color, 0);
    if (f->b) color(p, f->color, 1);                       /* made-up bold letters have an outline */
    buf_str(&p->c, "BT\n");
    for (j = i; j < k; j++) {
      uint32_t c = q->t[l->a + j].c;
      if (c == '\t') {
        for (int m = 0; m < q->pf.ntab; m++) if (q->pf.tab[m].leader) {
            float dx = font_glyph(f->font, 0, 0, '.').adv * pt * 1.6f, e;
            for (e = floorf((x + xs[j]) / dx + 1.5f) * dx; e + dx < x + xs[j + 1]; e += dx) put_ch(p, '.', f, pt, e, by);
            break;
          }
      }
      else put_ch(p, c, f, pt, x + xs[j], by);
    }
    buf_str(&p->c, "ET\n");
    { float th = pt * .05f < .4f ? .4f : pt * .05f, e = x1;
      int z = k;
      while (z > i && k == n && q->t[l->a + z - 1].c == ' ') e = x + xs[--z];
      if (f->u == U_DOTTED) {
        color(p, f->color, 1);
        buf_fmt(&p->c, "%.2f w [%.2f %.2f] 0 d %.2f %.2f m %.2f %.2f l S [] 0 d\n", th, th * 1.5f, th * 1.5f, x0, p->ph - by - pt * .13f, e, p->ph - by - pt * .13f);
      }
      else if (f->u) {
        rect(p, x0, by + pt * .11f, e - x0, th, f->color);
        if (f->u == U_DOUBLE) rect(p, x0, by + pt * .11f + th * 2, e - x0, th, f->color);
      }
      if (f->s) rect(p, x0, by - pt * .3f, e - x0, th, f->color);
    }
  }
  if (l->b == q->n && q->mark) {
    CharFmt f = *fmt_get(q->ef);
    f.color = chg_kind(q->mark) == 'D' ? 0xC62828 : 0x1F63C6;
    f.u = f.s = 0;
    chg = 1;
    put_str(p, "¶", &f, f.hps / 2.f, x + xs[n] + 1, base);
  }
  if (chg && !q->tbl) rect(p, x - 10, y, 1.2f, l->h, 0xC62828);
  free(xs);
}
static void draw_doc(Pdf *p, const Doc *d, float x, float y);
static void hf(Pdf *p, const Layout *L, int foot, int page) {
  char s[512];
  CharFmt f;
  float pt, x, y;
  const Doc *t = hf_doc(p->d, foot, page);
  if (t) draw_doc(p, t, 0, 0);
  else if (hf_place(p->d, L, foot, page, s, sizeof s, &f, &pt, &x, &y)) put_str(p, s, &f, pt, x, y);
}
static void pstr(Buf *o, const char *s) {
  int c;
  buf_str(o, "<FEFF");
  while ((c = u8_get(&s))) {
    if (c >= 0x10000) {
      c -= 0x10000;
      buf_fmt(o, "%04X%04X", 0xD800 + (c >> 10), 0xDC00 + (c & 1023));
    }
    else buf_fmt(o, "%04X", c);
  }
  buf_str(o, ">");
}

static struct {
  Pdf *p;
  float x, y;
} g_deco;
static void deco_rc(void *u, float x, float y, float w, float h, uint32_t rgb) {
  (void)u;
  rect(g_deco.p, g_deco.x + x, g_deco.y + y, w, h, rgb);
}
static void decos(Pdf *p, const Layout *L, int page, float x, float y, int fill) {       /* the shading or the borders on a page */
  int i;
  g_deco.p = p;
  g_deco.x = x;
  g_deco.y = y;
  for (i = 0; i < L->ndc; i++) if (L->dc[i].page == page && (L->dc[i].edge == 0) == fill) deco_rects(&L->dc[i], deco_rc, NULL);
}
static void draw_shape(Pdf *p, const VShape *v) {
  const Shape *s = shape_get(v->id);
  Buf *b = &p->c;
  float x = v->x, y = p->ph - v->y, w = s->w, h = s->h;
  int f = s->fill != NO_COLOR, l = s->line != NO_COLOR;
  const char *op = f && l ? "B" : f ? "f" : "S";
  if (s->image) buf_fmt(b, "q %.2f 0 0 %.2f %.2f %.2f cm /I%d Do Q\n", w, h, x, y - h, img_obj(p, image_get(s->image)));
  if (s->kind != SH_PLAIN && (f || l)) {
    if (f) color(p, s->fill, 0);
    if (l) {
      color(p, s->line, 1);
      buf_fmt(b, "%.2f w\n", s->lw);
    }
    if (s->kind == SH_LINE) {
      if (l) buf_fmt(b, "%.2f %.2f m %.2f %.2f l S\n", x, s->up ? y - h : y, x + w, s->up ? y : y - h);
    }
    else if (s->kind == SH_RECT) buf_fmt(b, "%.2f %.2f %.2f %.2f re %s\n", x, y - h, w, h, op);
    else {                                                 /* four quarters of a circle and the straight parts between them */
      float rx = s->kind == SH_OVAL ? w / 2 : (w < h ? w : h) / 6, ry = s->kind == SH_OVAL ? h / 2 : rx, kx = rx * .4477f, ky = ry * .4477f;
      buf_fmt(b, "%.2f %.2f m %.2f %.2f l %.2f %.2f %.2f %.2f %.2f %.2f c\n", x + rx, y, x + w - rx, y, x + w - kx, y, x + w, y - ky, x + w, y - ry);
      buf_fmt(b, "%.2f %.2f l %.2f %.2f %.2f %.2f %.2f %.2f c\n", x + w, y - h + ry, x + w, y - h + ky, x + w - kx, y - h, x + w - rx, y - h);
      buf_fmt(b, "%.2f %.2f l %.2f %.2f %.2f %.2f %.2f %.2f c\n", x + rx, y - h, x + kx, y - h, x, y - h + ky, x, y - h + ry);
      buf_fmt(b, "%.2f %.2f l %.2f %.2f %.2f %.2f %.2f %.2f c h %s\n", x, y - ry, x, y - ky, x + kx, y, x + rx, y, op);
    }
  }
  if (!s->text) return;
  draw_doc(p, s->text, v->x, v->y + shape_top(s));
}
/* A text box, header or footer with its upper left corner at x, y. */
static void draw_doc(Pdf *p, const Doc *d, float x, float y) {
  const Layout *T = d->L;
  int i, k;
  for (k = 0; k < 2; k++) {
    for (i = 0; i < T->nsh; i++) if (!T->sh[i].page && (shape_get(T->sh[i].id)->below == 0) == k) {
        VShape v = T->sh[i];
        v.x += x;
        v.y += y;
        draw_shape(p, &v);
      }
    if (k) return;
    for (i = 0; i < T->nb; i++) if (!T->b[i].page && T->b[i].shade != NO_COLOR) rect(p, x + T->b[i].x, y + T->b[i].y, T->b[i].w, T->b[i].h, T->b[i].shade);
    decos(p, T, 0, x, y, 1);
    for (i = 0; i < T->nv; i++) if (!T->v[i].page) draw_line(p, d->s.p[T->v[i].p], vline(d, &T->v[i]), x + T->v[i].x, y + T->v[i].y, T->v[i].li ? NULL : T->label[T->v[i].p]);
    decos(p, T, 0, x, y, 0);
  }
}
void pdf_write(Doc *d, Buf *o) {
  Pdf p;
  Layout *L = doc_layout(d);
  int i, k, pg, *cont, *pobj, *fobj, cat, pages, res, info;
  size_t x;
  Buf t = {0};
  memset(&p, 0, sizeof p);
  p.o = o;
  p.d = d;
  p.ph = L->ph;
  buf_str(o, "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n");
  cat = obj_new(&p);
  pages = obj_new(&p);
  res = obj_new(&p);
  info = obj_new(&p);
  cont = xalloc(sizeof(int) * (size_t)L->npages);
  pobj = xalloc(sizeof(int) * (size_t)L->npages);
  for (pg = 0; pg < L->npages; pg++) {
    p.page = pg;
    p.c.n = 0;
    buf_str(&p.c, "");
    for (i = 0; i < L->nsh; i++) if (L->sh[i].page == pg && shape_get(L->sh[i].id)->below) draw_shape(&p, &L->sh[i]);
    for (i = 0; i < L->nb; i++) if (L->b[i].page == pg && L->b[i].shade != NO_COLOR) rect(&p, L->b[i].x, L->b[i].y, L->b[i].w, L->b[i].h, L->b[i].shade);
    decos(&p, L, pg, 0, 0, 1);
    for (i = L->pv[pg]; i < L->nv; i++) if (L->v[i].page == pg) {
        const VLine *v = &L->v[i];
        draw_line(&p, d->s.p[v->p], vline(d, v), v->x, v->y, v->li ? NULL : L->label[v->p]);
      }
      else if (L->v[i].page > pg + 1) break;
    decos(&p, L, pg, 0, 0, 0);
    if (d->s.pg.sep) for (i = 1; i < L->cols; i++) {
        float sx = L->ml + (L->cw + L->gap) * (float)i - L->gap / 2;
        buf_fmt(&p.c, "0.5 w 0.4 G %.2f %.2f m %.2f %.2f l S\n", sx, L->ph - L->mt, sx, L->ph - L->mt - L->th);
      }
    for (i = k = 0; i < L->nnt; i++) if (L->nt[i].page == pg) {
        Note *n = note_get(L->nt[i].id);
        float y = L->nt[i].y;
        int j;
        char s[16];
        float nx = L->nt[i].x;
        if (i && L->nt[i - 1].page == pg && L->nt[i - 1].x != nx) k = 0;
        CharFmt f = d->s.st[ST_NORMAL].cf;
        if (!k++) buf_fmt(&p.c, "0.5 w 0.4 G %.2f %.2f m %.2f %.2f l S\n", nx, L->ph - y + 5, nx + 144, L->ph - y + 5);
        snprintf(s, sizeof s, "%d", L->nt[i].no);
        put_str(&p, s, &f, 6.5f, nx, y + 7);
        for (j = 0; j < n->para->lay->nl; j++) {
          draw_line(&p, n->para, &n->para->lay->l[j], nx + 16, y, NULL);
          y += n->para->lay->l[j].h;
        }
      }
    for (i = 0; i < L->nsh; i++) if (L->sh[i].page == pg && !shape_get(L->sh[i].id)->below) draw_shape(&p, &L->sh[i]);
    hf(&p, L, 0, pg);
    hf(&p, L, 1, pg);
    cont[pg] = obj_new(&p);
    pobj[pg] = obj_new(&p);
    obj_stream(&p, cont[pg], "", p.c.p, p.c.n, 1);
  }
  for (pg = 0; pg < L->npages; pg++) {
    obj_begin(&p, pobj[pg]);
    buf_fmt(o, "<</Type/Page/Parent %d 0 R/MediaBox[0 0 %.2f %.2f]/Resources %d 0 R/Contents %d 0 R/Annots[", pages, L->pw, L->ph, res, cont[pg]);
    for (i = 0; i < p.nlk; i++) if (p.lk[i].page == pg) {
        const char *u = str_get(p.lk[i].link);
        if (*u == '#') {
          unsigned bm = !strncmp(u, "#_wc", 4) ? (unsigned)atoi(u + 4) : 0;
          for (k = 0; bm && k < d->s.n && d->s.p[k]->bm != bm; k++) {} if (!bm || k == d->s.n) continue;
          k = find_vline(d, (Pos) {
            k, 0
          }, 0);
          buf_fmt(o, "<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[%.2f %.2f %.2f %.2f]/Dest[%d 0 R/XYZ 0 %.2f 0]>>", p.lk[i].x0, p.lk[i].y0, p.lk[i].x1, p.lk[i].y1, pobj[L->v[k].page], L->ph - L->v[k].y);
        }
        else {
          buf_fmt(o, "<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[%.2f %.2f %.2f %.2f]/A<</S/URI/URI(", p.lk[i].x0, p.lk[i].y0, p.lk[i].x1, p.lk[i].y1);
          for (; *u; u++) {
            if (strchr("()\\", *u)) buf_str(o, "\\");
            if ((unsigned char)*u < 32 || (unsigned char)*u > 126) buf_fmt(o, "%%%02X", (unsigned char)*u);
            else buf_add(o, u, 1);
          }
          buf_str(o, ")>>>>");
        }
      }
    buf_str(o, "]>>\nendobj\n");
  }
  fobj = xalloc(sizeof(int) * (size_t)(p.nf + 1));
  for (i = 0; i < p.nf; i++) {
    PFont *f = &p.f[i];
    int *g = xalloc(sizeof(int) * (size_t)f->n), um = obj_new(&p);
    for (k = 0; k < f->n; k++) {
      Seg *s;
      int n = glyph_outline(&f->g[k].g, &s), j, open = 0;
      float cx = 0, cy = 0;
      t.n = 0;
      buf_fmt(&t, "%.1f 0 -1000 -1000 3000 3000 d1\n", f->g[k].g.adv * 1000);
      if (f->g[k].g.sb) buf_str(&t, "35 w 1 j\n");
      for (j = 0; j < n; j++) {
        float X = s[j].x * 1000, Y = s[j].y * 1000, a = s[j].cx * 1000, b = s[j].cy * 1000;
        if (s[j].op == 'M') {
          if (open) buf_str(&t, "h ");
          buf_fmt(&t, "%.1f %.1f m\n", X, Y);
          open = 1;
        }
        else if (s[j].op == 'L') buf_fmt(&t, "%.1f %.1f l\n", X, Y);
        else if (s[j].op == 'Q') buf_fmt(&t, "%.1f %.1f %.1f %.1f %.1f %.1f c\n", cx + (a - cx) * 2 / 3, cy + (b - cy) * 2 / 3, X + (a - X) * 2 / 3, Y + (b - Y) * 2 / 3, X, Y);
        else buf_fmt(&t, "%.1f %.1f %.1f %.1f %.1f %.1f c\n", a, b, s[j].cx1 * 1000, s[j].cy1 * 1000, X, Y);
        cx = X;
        cy = Y;
      }
      if (n) buf_str(&t, f->g[k].g.sb ? "h B" : "h f");
      free(s);
      g[k] = obj_new(&p);
      obj_stream(&p, g[k], "", t.p, t.n, 1);
    }
    t.n = 0;
    buf_str(&t, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /WC def /CMapType 2 def 1 begincodespacerange <00> <FF> endcodespacerange\n");
    for (k = 0; k < f->n; k++) {
      uint32_t c = f->g[k].cp;
      if (k % 100 == 0) buf_fmt(&t, "%s%d beginbfchar\n", k ? "endbfchar\n" : "", f->n - k > 100 ? 100 : f->n - k);
      if (c < 0x10000) buf_fmt(&t, "<%02X> <%04X>\n", k + 1, c);
      else buf_fmt(&t, "<%02X> <%04X%04X>\n", k + 1, 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 1023));
    }
    buf_str(&t, "endbfchar endcmap CMapName currentdict /CMap defineresource pop end end");
    obj_stream(&p, um, "", t.p, t.n, 1);
    fobj[i] = obj_new(&p);
    obj_begin(&p, fobj[i]);
    buf_fmt(o, "<</Type/Font/Subtype/Type3/FontBBox[-1000 -1000 3000 3000]/FontMatrix[.001 0 0 .001 0 0]/FirstChar 1/LastChar %d/ToUnicode %d 0 R/Resources<<>>/Encoding<</Type/Encoding/Differences[1", f->n, um);
    for (k = 0; k < f->n; k++) buf_fmt(o, "/g%d", k + 1);
    buf_str(o, "]>>/Widths[");
    for (k = 0; k < f->n; k++) buf_fmt(o, "%.1f ", f->g[k].g.adv * 1000);
    buf_str(o, "]/CharProcs<<");
    for (k = 0; k < f->n; k++) buf_fmt(o, "/g%d %d 0 R", k + 1, g[k]);
    buf_str(o, ">>>>\nendobj\n");
    free(g);
    free(f->g);
  }
  obj_begin(&p, res);
  buf_str(o, "<</Font<<");
  for (i = 0; i < p.nf; i++) buf_fmt(o, "/F%d %d 0 R", i, fobj[i]);
  buf_str(o, ">>/XObject<<");
  for (i = 0; i < p.nim; i++) buf_fmt(o, "/I%d %d 0 R", p.im[i].obj, p.im[i].obj);
  buf_str(o, ">>>>\nendobj\n");
  obj_begin(&p, pages);
  buf_fmt(o, "<</Type/Pages/Count %d/Kids[", L->npages);
  for (i = 0; i < L->npages; i++) buf_fmt(o, "%d 0 R ", pobj[i]);
  buf_str(o, "]>>\nendobj\n");
  obj_begin(&p, cat);
  buf_fmt(o, "<</Type/Catalog/Pages %d 0 R/Lang(ja)>>\nendobj\n", pages);
  obj_begin(&p, info);
  buf_str(o, "<</Producer(" WC_NAME ")/Title ");
  pstr(o, str_get(d->s.title));
  buf_str(o, ">>\nendobj\n");
  x = o->n;
  buf_fmt(o, "xref\n0 %d\n0000000000 65535 f \n", p.nobj + 1);
  for (i = 1; i <= p.nobj; i++) buf_fmt(o, "%010zu 00000 n \n", p.off[i]);
  buf_fmt(o, "trailer\n<</Size %d/Root %d 0 R/Info %d 0 R>>\nstartxref\n%zu\n%%%%EOF\n", p.nobj + 1, cat, info, x);
  free(p.off);
  free(p.f);
  free(p.im);
  free(p.lk);
  free(p.hash);
  free(p.c.p);
  free(t.p);
  free(cont);
  free(pobj);
  free(fobj);
}
