/*
 * bSheet
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * sheet.c - the engine: workbook, number formats, formulas, functions, files.
 * Needs nothing but libc. The parts are marked with ==== lines.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef min
#undef max
#elif defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
#include <iconv.h>
#define HAVE_ICONV 1
#endif
#include "sheet.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* ==== workbook, cells, styles, undo ===================================== */
/* ── memory ──────────────────────────────────────────────────────────── */
#include "../common/buf.h"
#include "../common/deflate.h"
#include "../common/cats_xls.h"
static void oom(void) {
  fputs("bsheet: out of memory\n", stderr);
  abort();
}
void *xmalloc(size_t n) {
  void *p = malloc(n ? n : 1);
  if (!p) oom();
  return p;
}
void *xcalloc(size_t n, size_t m) {
  void *p = calloc(n ? n : 1, m ? m : 1);
  if (!p) oom();
  return p;
}
char *xstrndup(const char *s, size_t n) {
  char *p = xmalloc(n + 1);
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}
char *xstrdup(const char *s) {
  return xstrndup(s ? s : "", s ? strlen(s) : 0);
}


/* The evaluation arena: chunks used as a stack, released by ar_reset(). */
static struct {
  char *p;
  size_t size, base;
} g_chunk[48];
static int g_nchunk, g_cur;
static size_t g_used;
void *ar_alloc(size_t n) {
  n = (n + 15) & ~(size_t)15;
  while (g_nchunk == 0 || g_used + n > g_chunk[g_cur].size) {
    size_t base = g_nchunk ? g_chunk[g_cur].base + g_chunk[g_cur].size : 0;
    if (g_nchunk && g_cur + 1 < g_nchunk) {
      g_cur++;
      g_used = 0;
      if (g_chunk[g_cur].size < n) {
        g_chunk[g_cur].p = xrealloc(g_chunk[g_cur].p, n);
        g_chunk[g_cur].size = n;
      }
      g_chunk[g_cur].base = base;
      continue;
    }
    size_t size = (size_t)1 << (16 + (g_nchunk < 10 ? g_nchunk : 10));
    if (size < n) size = n;
    if (g_nchunk == 48) oom();
    g_cur = g_nchunk++;
    g_chunk[g_cur].p = xmalloc(size);
    g_chunk[g_cur].size = size;
    g_chunk[g_cur].base = base;
    g_used = 0;
  }
  void *r = g_chunk[g_cur].p + g_used;
  g_used += n;
  return r;
}
char *ar_strn(const char *s, size_t n) {
  char *p = ar_alloc(n + 1);
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}
size_t ar_mark(void) {
  return g_nchunk ? g_chunk[g_cur].base + g_used : 0;
}
void ar_reset(size_t m) {
  if (!g_nchunk) return;
  while (g_cur > 0 && g_chunk[g_cur].base > m) g_cur--;
  g_used = m - g_chunk[g_cur].base;
}

/* ── text ────────────────────────────────────────────────────────────── */
int utf8_next(const char **pp) {
  const unsigned char *p = (const unsigned char *)*pp;
  int c = *p, n = 1;
  if (c >= 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
    c = (c & 7) << 18 | (p[1] & 63) << 12 | (p[2] & 63) << 6 | (p[3] & 63);
    n = 4;
  } else if (c >= 0xE0 && c < 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
    c = (c & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63);
    n = 3;
  } else if (c >= 0xC0 && c < 0xE0 && (p[1] & 0xC0) == 0x80) {
    c = (c & 31) << 6 | (p[1] & 63);
    n = 2;
  }
  if (*p) *pp += n;
  return c;
}
int utf8_put(int cp, char *o) {
  if (cp < 0x80) {
    o[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    o[0] = (char)(0xC0 | cp >> 6);
    o[1] = (char)(0x80 | (cp & 63));
    return 2;
  }
  if (cp < 0x10000) {
    o[0] = (char)(0xE0 | cp >> 12);
    o[1] = (char)(0x80 | (cp >> 6 & 63));
    o[2] = (char)(0x80 | (cp & 63));
    return 3;
  }
  o[0] = (char)(0xF0 | cp >> 18);
  o[1] = (char)(0x80 | (cp >> 12 & 63));
  o[2] = (char)(0x80 | (cp >> 6 & 63));
  o[3] = (char)(0x80 | (cp & 63));
  return 4;
}
int str_icmp(const char *a, const char *b) {
  for (;; a++, b++) {
    int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
    if (x != y) return x < y ? -1 : 1;
    if (!x) return 0;
  }
}
int str_ieq(const char *a, const char *b) {
  return str_icmp(a, b) == 0;
}

const char *err_name(int e) {
  static const char *n[E_COUNT] = { "", "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A",
                                    "#SPILL!", "#CALC!", "#CIRC!"
                                  };
  return e > 0 && e < E_COUNT ? n[e] : "#VALUE!";
}

/* ── styles ──────────────────────────────────────────────────────────── */
/* Names of fonts are kept for the life of the program. */
static char **g_fontname;
static int g_nfontname;
int font_id(const char *name) {
  if (!name || !*name) return 0;
  for (int i = 0; i < g_nfontname; i++) if (!strcmp(g_fontname[i], name)) return i + 1;
  if (g_nfontname == 65535) return 0;
  g_fontname = xrealloc(g_fontname, sizeof *g_fontname * (size_t)(g_nfontname + 1));
  size_t n = strlen(name) + 1;
  g_fontname[g_nfontname] = memcpy(xmalloc(n), name, n);
  return ++g_nfontname;
}
const char *font_name(int id) {
  return id > 0 && id <= g_nfontname ? g_fontname[id - 1] : "";
}
static Rich *g_rich;
static int g_nrich;
static int rich_add(const char *text, const Run *run, int n) {
  if (g_nrich >= 65000 || n < 1) return 0;
  if (!(g_nrich & 255)) g_rich = xrealloc(g_rich, sizeof(Rich) * (size_t)(g_nrich + 256));
  Rich *r = &g_rich[g_nrich++];
  r->text = xstrdup(text);
  r->run = xmalloc(sizeof(Run) * (size_t)n);
  memcpy(r->run, run, sizeof(Run) * (size_t)n);
  r->n = n;
  return g_nrich;
}
const Rich *rich_text(const Style *st, const char *text) {
  return st->rich && st->rich <= g_nrich && !strcmp(g_rich[st->rich - 1].text, text) ? &g_rich[st->rich - 1] : NULL;
}
Style style_default(void) {
  Style s;
  memset(&s, 0, sizeof s);
  s.color = s.fill = NO_COLOR;
  for (int i = 0; i < 4; i++) s.bcolor[i] = 0;
  s.size = 11;
  return s;
}
static uint32_t style_hash(const Style *s) {
  const uint8_t *p = (const uint8_t *)s;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof *s; i++) h = (h ^ p[i]) * 16777619u;
  return h ^ h >> 15;
}
static void style_put(Book *b, int id) {
  uint32_t m = (uint32_t)b->cshash - 1, i = style_hash(&b->styles[id]) & m;
  while (b->shash[i]) i = (i + 1) & m;
  b->shash[i] = id + 1;
}
int style_intern(Book *b, const Style *in) {
  Style s;
  memset(&s, 0, sizeof s);            /* padding and bytes after the terminator must not matter */
#define SF(f) s.f = in->f
  SF(color);
  SF(fill);
  SF(bold);
  SF(italic);
  SF(underline);
  SF(strike);
  SF(halign);
  SF(valign);
  SF(wrap);
  SF(indent);
  SF(size);
  SF(unlocked);
  SF(conceal);
  SF(shrink);
  SF(font);
  SF(diag);
  SF(dcolor);
  SF(rich);
  SF(rot);
  memcpy(s.bcolor, in->bcolor, sizeof s.bcolor);
  memcpy(s.border, in->border, sizeof s.border);
  if (strcmp(in->fmt, "General")) memcpy(s.fmt, in->fmt, strnlen(in->fmt, sizeof s.fmt - 1));
  if (b->shash) {
    uint32_t m = (uint32_t)b->cshash - 1;
    for (uint32_t i = style_hash(&s) & m; b->shash[i]; i = (i + 1) & m)
      if (!memcmp(&b->styles[b->shash[i] - 1], &s, sizeof s)) return b->shash[i] - 1;
  }
  if (b->nstyle >= 65535) return 0;
  if (b->nstyle == b->cap_style) {
    b->cap_style = b->cap_style ? b->cap_style * 2 : 16;
    b->styles = xrealloc(b->styles, sizeof(Style) * (size_t)b->cap_style);
  }
  b->styles[b->nstyle++] = s;
  if (b->nstyle * 2 > b->cshash) {
    free(b->shash);
    b->cshash = b->cshash ? b->cshash * 2 : 64;
    while (b->cshash < b->nstyle * 2) b->cshash *= 2;
    b->shash = xcalloc((size_t)b->cshash, sizeof(int));
    for (int i = 0; i < b->nstyle; i++) style_put(b, i);
  } else style_put(b, b->nstyle - 1);
  return b->nstyle - 1;
}

/* ── shared text ─────────────────────────────────────────────────────── */
typedef struct PStr {
  struct PStr *next;
  uint32_t hash;
  int ref;
  char s[];
} PStr;
static PStr **g_str;
static uint32_t g_cstr, g_nstr, g_str_freed;
#define PSTR(p) ((PStr *)((char *)(uintptr_t)(p) - offsetof(PStr, s)))
const char *str_ref(const char *t) {
  uint32_t h = 2166136261u;
  size_t n = 0;
  for (; t[n]; n++) h = (h ^ (uint8_t)t[n]) * 16777619u;
  h ^= h >> 15;
  if (g_cstr) for (PStr *p = g_str[h & (g_cstr - 1)]; p; p = p->next) if (p->hash == h && !strcmp(p->s, t)) {
        p->ref++;
        return p->s;
      }
  if (g_nstr >= g_cstr) {
    uint32_t c = g_cstr ? g_cstr * 2 : 256;
    PStr **q = xcalloc(c, sizeof *q);
    for (uint32_t i = 0; i < g_cstr; i++) for (PStr *p = g_str[i], *nx; p; p = nx) {
        nx = p->next;
        p->next = q[p->hash & (c - 1)];
        q[p->hash & (c - 1)] = p;
      }
    free(g_str);
    g_str = q;
    g_cstr = c;
  }
  PStr *p = xmalloc(sizeof *p + n + 1);
  memcpy(p->s, t, n + 1);
  p->hash = h;
  p->ref = 1;
  p->next = g_str[h & (g_cstr - 1)];
  g_str[h & (g_cstr - 1)] = p;
  g_nstr++;
  return p->s;
}
const char *str_again(const char *s) {
  if (s) PSTR(s)->ref++;
  return s;
}
void str_unref(const char *s) {
  if (!s || --PSTR(s)->ref) return;
  PStr *p = PSTR(s), **q = &g_str[p->hash & (g_cstr - 1)];
  while (*q != p) q = &(*q)->next;
  *q = p->next;
  g_nstr--;
  g_str_freed++;
  free(p);
}
static void val_free(Val *v) {
  if (v->t == T_STR) str_unref(v->u.s);
  *v = v_empty();
}
static Val val_own(Val v) {
  if (v.t == T_STR) v.u.s = str_ref(v.u.s);
  else if (v.t > T_ERR) v = v_err(E_VALUE);
  return v;
}
static Val val_again(Val v) {
  if (v.t == T_STR) str_again(v.u.s);  /* of a cell's value */
  return v;
}

/* ── shared formulas ─────────────────────────────────────────────────────
 * The text, with every reference written as 1, kind | '#' << 3, four `$`
 * bits and four numbers; a byte 1 of the text itself as 1, 0. */
static Fml **g_fml;
static uint32_t g_cfml, g_nfml;
typedef struct {
  int kind, hash;
  uint8_t abs[4];
  int g[4];
} FRef;
#define FREF_LEN (3 + 4 * sizeof(int))
static int fref_read(const char *t, FRef *q) {
  q->kind = t[1] & 7;
  q->hash = t[1] >> 3;
  if (!q->kind) return 2;
  for (int i = 0; i < 4; i++) q->abs[i] = (t[2] >> i) & 1;
  memcpy(q->g, t + 3, sizeof q->g);
  return (int)FREF_LEN;
}
static Range fref_at(const FRef *q, int r, int c) {
  return mk_range(q->g[0] + (q->abs[0] ? 0 : r), q->g[1] + (q->abs[1] ? 0 : c), q->g[2] + (q->abs[2] ? 0 : r), q->g[3] + (q->abs[3] ? 0 : c));
}
static Fml *fml_put(const char *t, size_t n, int r, int c, int sheets) {      /* finds or adds it; counts one use */
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)t[i]) * 1099511628211ull;
  h ^= h >> 29;
  if (g_cfml) for (Fml *f = g_fml[h & (g_cfml - 1)]; f; f = f->next) if (f->hash == h && f->n == (int)n && !memcmp(f->t, t, n)) {
        f->ref++;
        return f;
      }
  if (g_nfml >= g_cfml) {
    uint32_t k = g_cfml ? g_cfml * 2 : 256;
    Fml **q = xcalloc(k, sizeof *q);
    for (uint32_t i = 0; i < g_cfml; i++) for (Fml *f = g_fml[i], *nx; f; f = nx) {
        nx = f->next;
        f->next = q[f->hash & (k - 1)];
        q[f->hash & (k - 1)] = f;
      }
    free(g_fml);
    g_fml = q;
    g_cfml = k;
  }
  Fml *f = xcalloc(1, sizeof *f + n + 1);
  memcpy(f->t, t, n);
  f->n = (int)n;
  f->hash = h;
  f->ref = 1;
  f->r = r;
  f->c = c;
  f->sheets = (uint8_t)sheets;
  f->next = g_fml[h & (g_cfml - 1)];
  g_fml[h & (g_cfml - 1)] = f;
  g_nfml++;
  return f;
}
static Fml *fml_make(const char *text, int r, int c) {
  static Buf o;
  Tok t;
  int sheets = 0;
  o.n = 0;
  for (int p = 0, n; n = lex(text, p, &t), t.k != TK_END; p = n) {
    const char *s = text + t.pos;
    if (t.k != TK_REF) {
      for (int i = 0; i < t.len; i++) {
        buf_add(&o, s + i, 1);
        if (s[i] == 1) buf_add(&o, "", 1);
      }
      continue;
    }
    if (t.sheet_len) sheets = 1;
    buf_add(&o, s, (size_t)t.sheet_len);
    if (t.kind == 3) t.abs[0] = t.abs[2] = 1;
    if (t.kind == 4) t.abs[1] = t.abs[3] = 1;
    char q[FREF_LEN] = { 1, (char)(t.kind | t.hash << 3), (char)(t.abs[0] | t.abs[1] << 1 | t.abs[2] << 2 | t.abs[3] << 3) };
    int g[4] = { t.g.r0 - (t.abs[0] ? 0 : r), t.g.c0 - (t.abs[1] ? 0 : c), t.g.r1 - (t.abs[2] ? 0 : r), t.g.c1 - (t.abs[3] ? 0 : c) };
    memcpy(q + 3, g, sizeof g);
    buf_add(&o, q, sizeof q);
  }
  if (!o.p) buf_str(&o, "");
  return fml_put(o.p, o.n, r, c, sheets);
}
static char *fml_text(const Fml *f, int r, int c) {
  Buf o = { 0 };
  char t[64];
  FRef q;
  buf_str(&o, "");
  for (int i = 0; i < f->n;) {
    const char *e = memchr(f->t + i, 1, (size_t)(f->n - i));
    int j = e ? (int)(e - f->t) : f->n;
    buf_add(&o, f->t + i, (size_t)(j - i));
    i = j;
    if (i >= f->n) break;
    i += fref_read(f->t + i, &q);
    if (!q.kind) {
      buf_add(&o, "\1", 1);
      continue;
    }
    ref_text(t, sizeof t, fref_at(&q, r, c), q.abs, q.kind);
    buf_str(&o, t);
    if (q.hash) buf_str(&o, "#");
  }
  return o.p;
}
static int fml_fits(const Fml *f, int r, int c) {      /* no reference leaves the sheet or turns around */
  FRef q;
  for (int i = 0; i < f->n;) {
    const char *e = memchr(f->t + i, 1, (size_t)(f->n - i));
    if (!e) break;
    i = (int)(e - f->t);
    i += fref_read(e, &q);
    if (!q.kind) continue;
    Range g = fref_at(&q, r, c);
    if (g.r0 < 0 || g.c0 < 0 || g.r1 >= MAX_ROWS || g.c1 >= MAX_COLS || g.r0 > g.r1 || g.c0 > g.c1) return 0;
  }
  return 1;
}
static Fml *fml_again(Fml *f) {
  if (f && f->priv) return fml_put(f->t, (size_t)f->n, f->r, f->c, f->sheets);
  if (f) f->ref++;
  return f;
}
static void fml_unref(Fml *f) {
  if (!f || --f->ref) return;
  if (!f->priv) {
    Fml **q = &g_fml[f->hash & (g_cfml - 1)];
    while (*q != f) q = &(*q)->next;
    *q = f->next;
    g_nfml--;
  }
  ast_free(f->ast);
  free(f);
}
static void cell_spill_size(Cell *x, int sr, int sc) {   /* sizes are per cell, so these formulas stop being shared */
  Fml *f = x->x.f;
  if (f->sr == sr && f->sc == sc) return;
  if (!f->priv) {
    Fml *p = xmalloc(sizeof *p + (size_t)f->n + 1);
    memcpy(p, f, sizeof *p + (size_t)f->n + 1);
    p->ref = 1;
    p->priv = 1;
    p->ast = NULL;
    p->next = NULL;
    p->r = x->r;
    p->c = x->c;
    fml_unref(f);
    x->x.f = f = p;
  }
  f->sr = sr;
  f->sc = sc;
}
char *cell_formula(const Cell *c) {
  Fml *f = cell_fml(c);
  return f ? fml_text(f, c->r, c->c) : NULL;
}

/* ── sheets and books ────────────────────────────────────────────────── */
static void cell_free(Cell *c) {
  if (!(c->flags & CF_USED)) return;
  val_free(&c->v);
  fml_unref(cell_fml(c));
  c->flags = 0;
  c->x.f = NULL;
}
static void blk_unref(Blk *b) {
  if (!b || --b->ref) return;
  blk_unref(b->snap);
  for (int i = 0; i < 16; i++) cell_free(&b->c[i]);
  free(b);
}
/* Before anything the user could undo is written to a cell. */
static void cell_touch(Cell *x, int r) {
  Blk *b = (Blk *)((char *)(x - (r & 15)) - offsetof(Blk, c));
  if (b->snap) {
    blk_unref(b->snap);
    b->snap = NULL;
  }
}
static Blk **blk_slot(Sheet *s, int r, int c) {
  if (c >= s->ncc) {
    int n = c + 1;
    s->cc = xrealloc(s->cc, sizeof(CellCol) * (size_t)n);
    memset(s->cc + s->ncc, 0, sizeof(CellCol) * (size_t)(n - s->ncc));
    s->ncc = n;
  }
  CellCol *k = &s->cc[c];
  int p = r >> 10;
  if (p >= k->npg) {
    k->pg = xrealloc(k->pg, sizeof(Blk **) * (size_t)(p + 1));
    memset(k->pg + k->npg, 0, sizeof(Blk **) * (size_t)(p + 1 - k->npg));
    k->npg = p + 1;
  }
  if (!k->pg[p]) k->pg[p] = xcalloc(64, sizeof(Blk *));
  return &k->pg[p][(r >> 4) & 63];
}
static Cell *cell_place(Sheet *s, int r, int c) {       /* an unused cell becomes used */
  Blk **b = blk_slot(s, r, c);
  if (!*b) {
    *b = xcalloc(1, sizeof(Blk));
    (*b)->ref = 1;
  }
  Cell *x = &(*b)->c[r & 15];
  cell_touch(x, r);
  x->r = (uint32_t)r & 0xFFFFF;
  x->c = (uint32_t)c & 0x3FFF;
  x->flags = CF_USED;
  s->count++;
  if (r > s->maxr) s->maxr = r;
  if (c > s->maxc) s->maxc = c;
  return x;
}
Cell *cell_make(Sheet *s, int r, int c) {
  Cell *p = cell_get(s, r, c);
  if (p) return p;
  int st = cell_style_id(s, r, c);
  p = cell_place(s, r, c);
  p->st = (uint32_t)st & 0xFFFF;
  return p;
}
Cell *cell_each(const Sheet *s, CellIt *it) {
  for (; it->c < s->ncc; it->c++, it->b = 0) {
    const CellCol *k = &s->cc[it->c];
    for (; it->b < k->npg * 64; it->b++, it->k = 0) {
      Blk **pg = k->pg[it->b >> 6];
      if (!pg) {
        it->b |= 63;
        continue;
      }
      Blk *b = pg[it->b & 63];
      if (b) while (it->k < 16) {
          Cell *x = &b->c[it->k++];
          if (x->flags & CF_USED) return x;
        }
    }
  }
  return NULL;
}
int row_band(const Sheet *s, int r, int *cols) {
  int n = 0, p = r >> 10;
  for (int c = 0; c < s->ncc; c++) if (p < s->cc[c].npg && s->cc[c].pg[p] && s->cc[c].pg[p][(r >> 4) & 63]) cols[n++] = c;
  return n;
}
static void cells_free(CellCol *cc, int n) {
  for (int c = 0; c < n; c++) {
    for (int p = 0; p < cc[c].npg; p++) if (cc[c].pg[p]) {
        for (int i = 0; i < 64; i++) blk_unref(cc[c].pg[p][i]);
        free(cc[c].pg[p]);
      }
    free(cc[c].pg);
  }
  free(cc);
}
void blob_unref(Blob *b) {
  if (b && !--b->ref) {
    free(b->p);
    free(b);
  }
}
static void valid_unref(Valid *v);
static void pivot_strings(Pivot *p, int copy);
PageSetup page_default(void) {
  return (PageSetup) {
    .paper = PAPER_A4, .scale = 100, .fit_w = 1, .rep1 = -1, .margin = { 0.7, 0.7, 0.75, 0.75 }, .edge = { 0.3, 0.3 }
  };
}
static void sheet_free(Sheet *s) {
  for (int i = 0; i < s->nnote; i++) {
    str_unref(s->notes[i].text);
    str_unref(s->notes[i].author);
  }
  for (int i = 0; i < s->nlink; i++) str_unref(s->links[i].url);
  for (int i = 0; i < s->npic; i++) blob_unref(s->pics[i].b);
  for (int i = 0; i < s->nvalid; i++) valid_unref(&s->valids[i]);
  for (int i = 0; i < s->npivot; i++) pivot_strings(&s->pivots[i], 0);
  free(s->tables);
  free(s->notes);
  free(s->links);
  free(s->pics);
  free(s->valids);
  free(s->pivots);
  str_unref(s->code);
  cells_free(s->cc, s->ncc);
  free(s->cols);
  free(s->rows);
  free(s->ry);
  free(s->merges);
  free(s->conds);
  free(s->charts);
  for (int i = 0; i < s->nfcol; i++) {
    for (int k = 0; k < s->fcols[i].n; k++) free(s->fcols[i].hide[k]);
    free(s->fcols[i].hide);
  }
  free(s->fcols);
  free(s);
}
Book *book_new(int n) {
  Book *b = xcalloc(1, sizeof *b);
  Style d = style_default();
  style_intern(b, &d);
  b->next_id = 1;
  b->all_dirty = 1;
  for (int i = 0; i < n; i++) book_add_sheet(b, NULL, i);
  return b;
}
void book_free(Book *b) {
  if (!b) return;
  dep_reset(b);
  blob_unref(b->vba);
  str_unref(b->code);
  for (int i = 0; i < b->nsheet; i++) sheet_free(b->sheets[i]);
  for (int i = 0; i < b->nname; i++) {
    free(b->names[i].f);
    ast_free(b->names[i].ast);
  }
  free(b->sheets);
  free(b->styles);
  free(b->shash);
  free(b->names);
  free(b->dirty);
  free(b->vol);
  free(b);
}
static void *dup_array(const void *p, int n, size_t sz) {
  if (!n) return NULL;
  void *q = xmalloc((size_t)n * sz);
  memcpy(q, p, (size_t)n * sz);
  return q;
}
/* Copies of a workbook: for the undo list (cells that did not change since the
 * last such copy are shared with it), back from there, or simply another one. */
enum { COPY_LIVE, COPY_FREEZE, COPY_THAW };
static size_t g_copied;                /* bytes of new blocks */
static Blk *blk_copy(Blk *o, int how) {
  if (how == COPY_FREEZE && o->snap) {
    o->snap->ref++;
    return o->snap;
  }
  Blk *b = xmalloc(sizeof *b);
  *b = *o;
  b->ref = 1;
  b->snap = NULL;
  g_copied += sizeof *b;
  for (int i = 0; i < 16; i++) {
    Cell *x = &b->c[i];
    if (!(x->flags & CF_USED)) continue;
    if ((x->flags & CF_SPILLED) && how == COPY_LIVE) {
      val_again(x->v);
      continue;
    }
    if (x->flags & CF_SPILLED) {
      x->x.f = NULL;
      x->v = v_empty();
    }
    else if (x->x.f) {
      x->x.f = fml_again(x->x.f);
      if (how == COPY_LIVE) val_again(x->v);
      else x->v = v_empty();
    }
    else val_again(x->v);
    x->flags = CF_USED;
    x->state = CS_CLEAN;
  }
  if (how == COPY_FREEZE) {
    o->snap = b;
    b->ref = 2;
  }
  if (how == COPY_THAW) {
    b->snap = o;
    o->ref++;
  }
  return b;
}
static Sheet *sheet_clone(Book *b, const Sheet *o, int how) {
  Sheet *s = xmalloc(sizeof *s);
  *s = *o;
  s->b = b;
  s->ry = NULL;
  s->cc = xcalloc((size_t)o->ncc, sizeof(CellCol));
  for (int c = 0; c < o->ncc; c++) {
    const CellCol *k = &o->cc[c];
    if (!k->npg) continue;
    s->cc[c].npg = k->npg;
    s->cc[c].pg = xcalloc((size_t)k->npg, sizeof(Blk **));
    for (int p = 0; p < k->npg; p++) if (k->pg[p]) {
        s->cc[c].pg[p] = xcalloc(64, sizeof(Blk *));
        g_copied += 64 * sizeof(Blk *);
        for (int i = 0; i < 64; i++) if (k->pg[p][i]) s->cc[c].pg[p][i] = blk_copy(k->pg[p][i], how);
      }
  }
  s->cols = dup_array(o->cols, o->ncols, sizeof *o->cols);
  s->rows = dup_array(o->rows, o->nrows, sizeof *o->rows);
  s->merges = dup_array(o->merges, o->nmerge, sizeof *o->merges);
  s->conds = dup_array(o->conds, o->ncond, sizeof *o->conds);
  s->charts = dup_array(o->charts, o->nchart, sizeof *o->charts);
  s->tables = dup_array(o->tables, o->ntable, sizeof *o->tables);
  s->notes = dup_array(o->notes, o->nnote, sizeof *o->notes);
  s->links = dup_array(o->links, o->nlink, sizeof *o->links);
  s->pics = dup_array(o->pics, o->npic, sizeof *o->pics);
  s->valids = dup_array(o->valids, o->nvalid, sizeof *o->valids);
  s->pivots = dup_array(o->pivots, o->npivot, sizeof *o->pivots);
  for (int i = 0; i < s->nnote; i++) {
    str_again(s->notes[i].text);
    str_again(s->notes[i].author);
  }
  for (int i = 0; i < s->nlink; i++) str_again(s->links[i].url);
  for (int i = 0; i < s->npic; i++) s->pics[i].b->ref++;
  for (int i = 0; i < s->nvalid; i++) {
    const char **p = &s->valids[i].f1;
    for (int k = 0; k < 6; k++) str_again(p[k]);
  }
  for (int i = 0; i < s->npivot; i++) pivot_strings(&s->pivots[i], 1);
  str_again(s->code);
  s->fcols = dup_array(o->fcols, o->nfcol, sizeof *o->fcols);
  for (int i = 0; i < s->nfcol; i++) {
    s->fcols[i].hide = xcalloc((size_t)s->fcols[i].n, sizeof(char *));
    for (int k = 0; k < s->fcols[i].n; k++) s->fcols[i].hide[k] = xstrdup(o->fcols[i].hide[k]);
  }
  return s;
}
static Book *book_copy(const Book *o, int how) {
  Book *b = xcalloc(1, sizeof *b);
  b->active = o->active;
  b->next_id = o->next_id;
  memcpy(b->lost, o->lost, sizeof b->lost);
  if ((b->vba = o->vba)) b->vba->ref++;
  b->code = str_again(o->code);
  b->nstyle = b->cap_style = o->nstyle;
  b->styles = dup_array(o->styles, o->nstyle, sizeof(Style));
  b->nname = o->nname;
  b->names = dup_array(o->names, o->nname, sizeof(Name));
  for (int i = 0; i < b->nname; i++) {
    b->names[i].f = xstrdup(o->names[i].f);
    b->names[i].ast = NULL;
  }
  b->nsheet = o->nsheet;
  b->sheets = xcalloc((size_t)o->nsheet, sizeof(Sheet *));
  for (int i = 0; i < o->nsheet; i++) b->sheets[i] = sheet_clone(b, o->sheets[i], how);
  return b;
}
Book *book_clone(const Book *o) {
  return book_copy(o, COPY_LIVE);
}
Sheet *book_sheet_named(const Book *b, const char *name, size_t n) {
  for (int i = 0; i < b->nsheet; i++) {
    const char *q = b->sheets[i]->name;
    if (strlen(q) != n) continue;
    size_t k = 0;
    while (k < n && tolower((unsigned char)q[k]) == tolower((unsigned char)name[k])) k++;
    if (k == n) return b->sheets[i];
  }
  return NULL;
}
Sheet *book_sheet_id(const Book *b, int id) {
  for (int i = 0; i < b->nsheet; i++) if (b->sheets[i]->id == id) return b->sheets[i];
  return NULL;
}
static void sheets_insert(Book *b, Sheet *s, int at) {
  if (at < 0 || at > b->nsheet) at = b->nsheet;
  b->sheets = xrealloc(b->sheets, sizeof(Sheet *) * (size_t)(b->nsheet + 1));
  memmove(b->sheets + at + 1, b->sheets + at, sizeof(Sheet *) * (size_t)(b->nsheet - at));
  b->sheets[at] = s;
  b->nsheet++;
}
Sheet *book_add_sheet(Book *b, const char *name, int at) {
  Sheet *s = xcalloc(1, sizeof *s);
  s->b = b;
  s->id = b->next_id++;
  s->tab = NO_COLOR;
  s->maxr = s->maxc = -1;
  s->gridlines = 1;
  s->page = page_default();
  if (name && *name) snprintf(s->name, sizeof s->name, "%s", name);
  else for (int i = 1;; i++) {
      snprintf(s->name, sizeof s->name, "Sheet%d", i);
      if (!book_sheet_named(b, s->name, strlen(s->name))) break;
    }
  sheets_insert(b, s, at);
  return s;
}
void book_delete_sheet(Book *b, int at) {
  if (b->nsheet < 2 || at < 0 || at >= b->nsheet) return;
  Sheet *s = b->sheets[at];
  memmove(b->sheets + at, b->sheets + at + 1, sizeof(Sheet *) * (size_t)(b->nsheet - at - 1));
  b->nsheet--;
  if (b->active >= b->nsheet || b->active > at) b->active--;
  if (b->active < 0) b->active = 0;
  dep_reset(b);
  sheet_free(s);
  book_dirty_all(b);
}
static void each_formula(Book *b, char *(*fn)(const char *f, Sheet *home, void *ud), void *ud, int cells) {
#define REWRITE(p, home) do { char *n_ = fn(p, home, ud); if (n_) { free(p); (p) = n_; } } while (0)
#define REWRITE_FIX(a, home) do { char *n_ = (a)[0] ? fn(a, home, ud) : NULL; \
        if (n_) { snprintf(a, sizeof(a), "%s", n_); free(n_); } } while (0)
  for (int i = 0; i < b->nsheet; i++) {
    Sheet *s = b->sheets[i];
    CellIt it = { 0 };
    for (Cell *x; cells && (x = cell_each(s, &it));) {
      char *t = cell_formula(x), *n = t ? fn(t, s, ud) : NULL;
      if (n) {
        cell_touch(x, x->r);
        fml_unref(x->x.f);
        x->x.f = fml_make(n, x->r, x->c);
      }
      free(t);
      free(n);
    }
    for (int k = 0; k < s->nchart; k++) for (int j = 0; j < s->charts[k].nser; j++) {
        Series *e = &s->charts[k].ser[j];
        if (e->name[0] == '=') {
          char *n = fn(e->name + 1, s, ud);
          if (n) {
            snprintf(e->name, sizeof e->name, "=%s", n);
            free(n);
          }
        }
        REWRITE_FIX(e->cat, s);
        REWRITE_FIX(e->val, s);
      }
    for (int k = 0; k < s->nvalid; k++) for (int j = 0; j < 2; j++) {
        const char **p = j ? &s->valids[k].f2 : &s->valids[k].f1;
        char *n = **p ? fn(*p, s, ud) : NULL;
        if (n) {
          str_unref(*p);
          *p = str_ref(n);
          free(n);
        }
      }
    for (int k = 0; k < s->npivot; k++) {
      char *n = fn(s->pivots[k].src, s, ud);
      if (n) {
        str_unref(s->pivots[k].src);
        s->pivots[k].src = str_ref(n);
        free(n);
      }
    }
    for (int k = 0; k < s->nlink; k++) if (s->links[k].url[0] == '#') {
        char *n = fn(s->links[k].url + 1, s, ud), t[512];
        if (n) {
          snprintf(t, sizeof t, "#%s", n);
          str_unref(s->links[k].url);
          s->links[k].url = str_ref(t);
          free(n);
        }
      }
    for (int k = 0; k < s->ncond; k++) if (s->conds[k].type == CR_FORMULA) REWRITE_FIX(s->conds[k].f1, s);
  }
  for (int i = 0; i < b->nname; i++) {
    REWRITE(b->names[i].f, b->sheets[0]);
    ast_free(b->names[i].ast);
    b->names[i].ast = NULL;
  }
}
struct RenameUd {
  const char *from, *to;
};
static char *rename_cb(const char *f, Sheet *home, void *ud) {
  struct RenameUd *u = ud;
  (void)home;
  return formula_rename_sheet(f, u->from, u->to);
}
int book_rename_sheet(Book *b, int at, const char *name) {
  size_t n = strlen(name);
  if (!n || n >= sizeof b->sheets[0]->name || strpbrk(name, "[]:*?/\\") || name[0] == '\'' || name[n - 1] == '\'') return 0;
  Sheet *dup = book_sheet_named(b, name, n);
  if (dup && dup != b->sheets[at]) return 0;
  char old[sizeof b->sheets[0]->name];
  snprintf(old, sizeof old, "%s", b->sheets[at]->name);
  struct RenameUd u = { old, name };
  each_formula(b, rename_cb, &u, 1);
  snprintf(b->sheets[at]->name, sizeof old, "%s", name);
  dep_reset(b);
  book_dirty_all(b);
  return 1;
}
void book_move_sheet(Book *b, int from, int to) {
  if (from == to || from < 0 || to < 0 || from >= b->nsheet || to >= b->nsheet) return;
  int act = b->sheets[b->active]->id;
  Sheet *s = b->sheets[from];
  memmove(b->sheets + from, b->sheets + from + 1, sizeof(Sheet *) * (size_t)(b->nsheet - from - 1));
  b->nsheet--;
  sheets_insert(b, s, to);
  for (int i = 0; i < b->nsheet; i++) if (b->sheets[i]->id == act) b->active = i;
}
Sheet *book_copy_sheet(Book *b, int at) {
  Sheet *s = sheet_clone(b, b->sheets[at], COPY_LIVE);
  s->id = b->next_id++;
  for (int i = 2;; i++) {
    snprintf(s->name, sizeof s->name, "%.50s (%d)", b->sheets[at]->name, i);
    if (!book_sheet_named(b, s->name, strlen(s->name))) break;
  }
  str_unref(s->code);
  s->code = NULL;
  for (int i = 0; i < s->ntable; i++) for (int k = 2;; k++) {
      char t[64];
      snprintf(t, sizeof t, "%.50s_%d", b->sheets[at]->tables[i].name, k);
      if (!table_named(b, t, strlen(t), NULL) && !book_name_get(b, t)) {
        strcpy(s->tables[i].name, t);
        break;
      }
    }
  sheets_insert(b, s, at + 1);
  dep_reset(b);
  book_dirty_all(b);
  return s;
}
const char *book_name_get(const Book *b, const char *name) {
  for (int i = 0; i < b->nname; i++) if (str_ieq(b->names[i].name, name)) return b->names[i].f;
  return NULL;
}
int book_name_set(Book *b, const char *name, const char *f) {
  int i;
  for (i = 0; i < b->nname; i++) if (str_ieq(b->names[i].name, name)) break;
  if (!f) {
    if (i == b->nname) return 0;
    free(b->names[i].f);
    ast_free(b->names[i].ast);
    memmove(b->names + i, b->names + i + 1, sizeof(Name) * (size_t)(b->nname - i - 1));
    b->nname--;
  } else {
    Tok t;
    size_t n = strlen(name);
    if (!n || n >= sizeof b->names[0].name || (size_t)lex(name, 0, &t) != n || t.k != TK_NAME) return 0;
    if (i == b->nname) {
      b->names = xrealloc(b->names, sizeof(Name) * (size_t)(b->nname + 1));
      memset(&b->names[i], 0, sizeof(Name));
      snprintf(b->names[i].name, sizeof b->names[i].name, "%s", name);
      b->nname++;
    }
    char *nf = xstrdup(f);
    free(b->names[i].f);
    ast_free(b->names[i].ast);
    b->names[i].ast = NULL;
    b->names[i].f = nf;
  }
  dep_reset(b);
  book_dirty_all(b);
  return 1;
}

/* ── columns and rows ────────────────────────────────────────────────── */
ColInfo *col_info(Sheet *s, int c, int make) {
  if (c >= s->ncols) {
    if (!make) return NULL;
    s->cols = xrealloc(s->cols, sizeof(ColInfo) * (size_t)(c + 1));
    memset(s->cols + s->ncols, 0, sizeof(ColInfo) * (size_t)(c + 1 - s->ncols));
    s->ncols = c + 1;
  }
  return &s->cols[c];
}
RowInfo *row_info(Sheet *s, int r, int make) {
  if (r >= s->nrows) {
    if (!make) return NULL;
    int n = r + 1 + (r < 1024 ? 64 : 0);
    if (n > MAX_ROWS) n = MAX_ROWS;
    s->rows = xrealloc(s->rows, sizeof(RowInfo) * (size_t)n);
    memset(s->rows + s->nrows, 0, sizeof(RowInfo) * (size_t)(n - s->nrows));
    s->nrows = n;
  }
  if (make) rows_changed(s);
  return &s->rows[r];
}
int col_width(const Sheet *s, int c) {
  if (c >= s->ncols) return def_width(s);
  return s->cols[c].hidden ? 0 : s->cols[c].w ? s->cols[c].w : def_width(s);
}
int row_height(const Sheet *s, int r) {
  if (r >= s->nrows) return def_height(s);
  const RowInfo *i = &s->rows[r];
  return i->hidden || i->filtered ? 0 : i->h ? i->h : def_height(s);
}

void rows_changed(Sheet *s) {
  free(s->ry);
  s->ry = NULL;
}
static void rows_sum(const Sheet *cs) {
  Sheet *s = (Sheet *)cs;
  if (s->ry) return;
  s->nry = s->nrows / 64 + 1;
  s->ry = xmalloc(sizeof(double) * (size_t)s->nry);
  double y = 0;
  for (int r = 0; r < s->nry * 64; r++) {
    if (!(r & 63)) s->ry[r >> 6] = y;
    y += row_height(s, r);
  }
}
double row_top(const Sheet *s, int r) {
  rows_sum(s);
  int k = r >> 6, from;
  double y;
  if (k >= s->nry) {
    from = s->nry * 64;
    k = s->nry - 1;
    y = s->ry[k] + (double)(r - from) * def_height(s);
    for (int i = k * 64; i < from; i++) y += row_height(s, i);
    return y;
  }
  y = s->ry[k];
  for (int i = k * 64; i < r; i++) y += row_height(s, i);
  return y;
}
int row_at_y(const Sheet *s, double y) {
  if (y < 0) return 0;
  rows_sum(s);
  int a = 0, z = s->nry - 1;
  while (a < z) {
    int m = (a + z + 1) / 2;
    if (s->ry[m] <= y) a = m;
    else z = m - 1;
  }
  y -= s->ry[a];
  for (int r = a * 64; r < s->nry * 64; r++) {
    int h = row_height(s, r);
    if (y < h) return r;
    y -= h;
  }
  y = s->nry * 64 + floor(y / def_height(s));
  return y < MAX_ROWS ? (int)y : MAX_ROWS - 1;
}

/* ── journal (undo) ──────────────────────────────────────────────────── */
typedef struct Snap {
  int sid, r;
  uint16_t c, st;
  Fml *f;
  Val v;
} Snap;
typedef struct Journal {
  Book *full;
  size_t bytes;
  Snap *s;
  int n, cap;
  int sheet, r, c;
} Journal;

static void journal_free(Journal *j) {
  if (!j) return;
  for (int i = 0; i < j->n; i++) {
    val_free(&j->s[i].v);
    fml_unref(j->s[i].f);
  }
  free(j->s);
  book_free(j->full);
  free(j);
}
static void snap_add(Journal *j, Sheet *s, int r, int c) {
  if (j->n == j->cap) {
    j->cap = j->cap ? j->cap * 2 : 16;
    j->s = xrealloc(j->s, sizeof(Snap) * (size_t)j->cap);
  }
  Snap *p = &j->s[j->n++];
  Cell *x = cell_get(s, r, c);
  memset(p, 0, sizeof *p);
  p->sid = s->id;
  p->r = r;
  p->c = (uint16_t)c;
  p->st = (uint16_t)cell_style_id(s, r, c);
  if (!x || (x->flags & CF_SPILLED)) return;
  if (x->x.f) p->f = fml_again(x->x.f);
  else p->v = val_again(x->v);
}
void journal_touch(Sheet *s, int r, int c) {
  Journal *j = s->b->jr;
  if (j && !j->full) snap_add(j, s, r, c);
}

/* ── writing cells ───────────────────────────────────────────────────── */
static void spill_clear(Sheet *s, Cell *a) {
  int sr = a->x.f->sr, sc = a->x.f->sc;
  a->x.f->sr = a->x.f->sc = 0;
  for (int r = a->r; r < (int)a->r + sr; r++) for (int c = a->c; c < (int)a->c + sc; c++) {
      Cell *x = cell_get(s, r, c);
      if (x && (x->flags & CF_SPILLED) && x->x.from.r == (int)a->r && x->x.from.c == (int)a->c) {
        val_free(&x->v);
        x->flags &= ~(uint32_t)CF_SPILLED;
        x->x.f = NULL;
        book_dirty_cell(s, x);
      }
    }
}
void cell_drop_spill(Sheet *s, Cell *a) {
  Fml *f = cell_fml(a);
  if (f && f->sr) spill_clear(s, a);
}

static Cell *cell_reset(Sheet *s, int r, int c) {
  journal_touch(s, r, c);
  Cell *x = cell_make(s, r, c);
  cell_touch(x, r);
  if (x->flags & CF_SPILLED) {        /* typing over a spilled value blocks its formula */
    Cell *a = cell_get(s, x->x.from.r, x->x.from.c);
    if (a) book_dirty_cell(s, a);
  } else if (x->x.f) {
    cell_drop_spill(s, x);
    fml_unref(x->x.f);
  }
  x->x.f = NULL;
  val_free(&x->v);
  x->flags &= CF_VOLATILE | CF_USED;  /* still listed in b->vol; harmless */
  x->state = CS_CLEAN;
  book_dirty_cell(s, x);
  return x;
}
void cell_set_val(Sheet *s, int r, int c, Val v) {
  v = val_own(v);
  cell_reset(s, r, c)->v = v;
}
static void cell_put_fml(Sheet *s, int r, int c, Fml *f) {
  cell_reset(s, r, c)->x.f = f;
}
void cell_set_formula(Sheet *s, int r, int c, const char *f) {
  cell_put_fml(s, r, c, fml_make(f, r, c));
}
void cell_set_fml(Sheet *s, int r, int c, Fml *f) {
  if (fml_fits(f, r, c)) {
    cell_put_fml(s, r, c, fml_again(f));
    return;
  }
  char *t = fml_text(f, f->r, f->c), *n = formula_shift(t, r - f->r, c - f->c);
  cell_set_formula(s, r, c, n);
  free(t);
  free(n);
}
void cell_clear(Sheet *s, int r, int c) {
  Cell *x = cell_get(s, r, c);
  if (x && !(x->flags & CF_SPILLED) && (x->x.f || x->v.t != T_EMPTY)) cell_reset(s, r, c);
}
int cell_style_id(const Sheet *s, int r, int c) {
  const Cell *x = cell_get(s, r, c);
  if (x) return x->st;
  if (r < s->nrows && s->rows[r].st) return s->rows[r].st;
  if (c < s->ncols) return s->cols[c].st;
  return 0;
}
const Style *cell_style(const Sheet *s, int r, int c) {
  return &s->b->styles[cell_style_id(s, r, c)];
}
static void cell_restyle(Sheet *s, int r, int c, int id) {
  journal_touch(s, r, c);
  Cell *x = cell_make(s, r, c);
  cell_touch(x, r);
  x->st = (uint32_t)id & 0xFFFF;
}
void cell_set_style(Sheet *s, int r, int c, const Style *st) {
  int id = style_intern(s->b, st);
  if (cell_style_id(s, r, c) == id) return;
  cell_restyle(s, r, c, id);
}
void cell_set_input(Sheet *s, int r, int c, const char *text) {
  if (!*text) {
    cell_clear(s, r, c);
    return;
  }
  const Style *st = cell_style(s, r, c);
  int is_text = !strcmp(st->fmt, "@");
  if (text[0] == '=' && text[1] && !is_text) {
    cell_set_formula(s, r, c, text + 1);
    return;
  }
  if (text[0] == '\'') {
    cell_set_val(s, r, c, v_str(text + 1));
    return;
  }
  Val v;
  char fmt[64] = "";
  if (!is_text && parse_input(text, &v, fmt)) {
    cell_set_val(s, r, c, v);
    if (fmt[0] && !st->fmt[0]) {
      Style n = *cell_style(s, r, c);
      snprintf(n.fmt, sizeof n.fmt, "%s", fmt);
      cell_set_style(s, r, c, &n);
    }
    return;
  }
  cell_set_val(s, r, c, v_str(text));
  if (strchr(text, '\n')) {
    Style n = *cell_style(s, r, c);
    n.wrap = 1;
    cell_set_style(s, r, c, &n);
  }
}
char *cell_edit_text(const Sheet *s, int r, int c) {
  const Cell *x = cell_get(s, r, c);
  char out[128];
  if (!x) return xstrdup("");
  char *f = cell_formula(x);
  if (f) {
    size_t n = strlen(f);
    f = xrealloc(f, n + 2);
    memmove(f + 1, f, n + 1);
    f[0] = '=';
    return f;
  }
  if (x->flags & CF_SPILLED) return xstrdup("");
  const char *fmt = s->b->styles[x->st].fmt;
  switch (x->v.t) {
  case T_NUM:
    if (fmt_is_date(fmt)) {
      double n = x->v.u.n, day = floor(n), frac = n - day;
      const char *f = n < 1 && n >= 0 ? "h:mm:ss" : frac > 1e-9 ? "yyyy/m/d h:mm:ss" : "yyyy/m/d";
      fmt_value(f, x->v, out, sizeof out, NULL);
    } else if (strchr(fmt, '%')) {
      fmt_edit(x->v.u.n * 100, out, sizeof out - 1);
      strcat(out, "%");
    } else fmt_edit(x->v.u.n, out, sizeof out);
    return xstrdup(out);
  case T_BOOL:
    return xstrdup(x->v.u.n ? "TRUE" : "FALSE");
  case T_ERR:
    return xstrdup(err_name(x->v.u.e));
  case T_STR: {
    Val v;
    char f2[64];
    const char *t = x->v.u.s;
    if (strcmp(fmt, "@") && (t[0] == '=' || t[0] == '\'' || parse_input(t, &v, f2))) {
      size_t n = strlen(t);
      char *p = xmalloc(n + 2);
      p[0] = '\'';
      memcpy(p + 1, t, n + 1);
      return p;
    }
    return xstrdup(t);
  }
  }
  return xstrdup("");
}
void cell_display(const Sheet *s, int r, int c, char *out, size_t cap, uint32_t *color) {
  const Cell *x = cell_get(s, r, c);
  out[0] = 0;
  if (x) fmt_value(s->b->styles[x->st].fmt, x->v, out, cap, color);
}

/* ── ranges ──────────────────────────────────────────────────────────── */
Range used_range(const Sheet *s) {
  Range g = { 0, 0, -1, -1 };
  for (int c = s->ncc - 1; c >= 0; c--) for (int r = s->cc[c].npg * 1024 - 1; r > g.r1 || (g.c1 < c && r >= 0); r--) {
      if (!(~r & 1023) && !s->cc[c].pg[r >> 10]) {
        r -= 1023;
        continue;
      }
      const Cell *x = cell_get(s, r, c);
      if (!x || (x->v.t == T_EMPTY && !x->x.f)) continue;
      if (r > g.r1) g.r1 = r;
      if (c > g.c1) g.c1 = c;
    }
  return g;
}
Range print_range(const Sheet *s) {
  Range g = used_range(s);
  uint8_t *look = xcalloc((size_t)s->b->nstyle + 1, 1);
  for (int i = 0; i < s->b->nstyle; i++) {
    const Style *q = &s->b->styles[i];
    look[i] = q->border[0] || q->border[1] || q->border[2] || q->border[3] || q->diag || q->fill != NO_COLOR;
  }
  for (int c = 0; c < s->ncc; c++) for (int p = 0; p < s->cc[c].npg; p++) if (s->cc[c].pg[p]) for (int k = 0; k < 64; k++) {
          const Blk *b = s->cc[c].pg[p][k];
          for (int i = 0; b && i < 16; i++) if (b->c[i].flags & CF_USED && b->c[i].st < s->b->nstyle && look[b->c[i].st]) {
              int r = p << 10 | k << 4 | i;
              if (r > g.r1) g.r1 = r;
              if (c > g.c1) g.c1 = c;
            }
        }
  free(look);
  for (int i = 0; i < s->nmerge; i++) if (s->merges[i].r0 <= g.r1 && s->merges[i].c0 <= g.c1) {
      if (s->merges[i].r1 > g.r1) g.r1 = s->merges[i].r1;
      if (s->merges[i].c1 > g.c1) g.c1 = s->merges[i].c1;
    }
  return g;
}
static Range clip_used(const Sheet *s, Range g) {
  if (g.r1 > s->maxr) g.r1 = s->maxr;
  if (g.c1 > s->maxc) g.c1 = s->maxc;
  return g;
}
static int filled(const Sheet *s, int r, int c) {
  const Cell *x = cell_get(s, r, c);
  return x && x->v.t != T_EMPTY;
}
Range data_region(const Sheet *s, int r, int c) {
  Range g = { r, c, r, c };
  for (int grew = 1; grew;) {
    grew = 0;
#define EDGE(cond, r_, c0_, c1_, r1_, set) if (cond) { int hit = 0; \
        for (int i = r_; i <= r1_ && !hit; i++) for (int k = c0_; k <= c1_ && !hit; k++) hit = filled(s, i, k); \
        if (hit) { set; grew = 1; } }
    int cl = g.c0 ? g.c0 - 1 : 0, rt = g.r0 ? g.r0 - 1 : 0;
    EDGE(g.r0 > 0, g.r0 - 1, cl, g.c1 + 1, g.r0 - 1, g.r0--)
    EDGE(g.r1 < s->maxr, g.r1 + 1, cl, g.c1 + 1, g.r1 + 1, g.r1++)
    EDGE(g.c0 > 0, rt, g.c0 - 1, g.c0 - 1, g.r1 + 1, g.c0--)
    EDGE(g.c1 < s->maxc, rt, g.c1 + 1, g.c1 + 1, g.r1 + 1, g.c1++)
  }
  return g;
}
void range_style(Sheet *s, Range g, StyleFn fn, void *ud) {
  Book *b = s->b;
  int cols = g.r0 == 0 && g.r1 == MAX_ROWS - 1, rows = !cols && g.c0 == 0 && g.c1 == MAX_COLS - 1;
  if (cols || rows) {
    for (int i = cols ? g.c0 : g.r0; i <= (cols ? g.c1 : g.r1); i++) {
      uint16_t *id = cols ? &col_info(s, i, 1)->st : &row_info(s, i, 1)->st;
      Style st = b->styles[*id];
      fn(&st, ud);
      *id = (uint16_t)style_intern(b, &st);
    }
    CellIt it = { 0 };
    int was = -1, now = 0;
    for (Cell *x; (x = cell_each(s, &it));) if (in_range(g, x->r, x->c)) {
        if ((int)x->st != was) {
          Style st = b->styles[was = x->st];
          fn(&st, ud);
          now = style_intern(b, &st);
        }
        if (now != was) {
          cell_touch(x, x->r);
          x->st = (uint32_t)now & 0xFFFF;
        }
      }
    return;
  }
  int last = -1, last_new = 0;        /* neighbours usually share a style */
  for (int r = g.r0; r <= g.r1; r++) for (int c = g.c0; c <= g.c1; c++) {
      int id = cell_style_id(s, r, c);
      if (id != last) {
        Style st = b->styles[id];
        fn(&st, ud);
        last = id;
        last_new = style_intern(b, &st);
      }
      if (last_new == id) continue;
      cell_restyle(s, r, c, last_new);
    }
}
static void style_reset_fn(Style *st, void *ud) {
  (void)ud;
  *st = style_default();
}
void range_clear(Sheet *s, Range g, int what) {
  if (what != CLR_FORMAT) {
    Range u = clip_used(s, g);
    for (int r = u.r0; r <= u.r1; r++) for (int c = u.c0; c <= u.c1; c++) cell_clear(s, r, c);
  }
  if (what == CLR_ALL) {
    for (int i = 0; i < s->nnote; i++) if (in_range(g, s->notes[i].r, s->notes[i].c)) {
        note_set(s, s->notes[i].r, s->notes[i].c, NULL, NULL);
        i--;
      }
    if (s->nlink) link_set(s, g, NULL);
    if (s->nvalid) valid_set(s, g, NULL);
  }
  if (what != CLR_CONTENT) {
    range_style(s, g, style_reset_fn, NULL);
    for (int i = s->ncond - 1; i >= 0; i--) {
      Range q = s->conds[i].g;
      if (q.r0 >= g.r0 && q.r1 <= g.r1 && q.c0 >= g.c0 && q.c1 <= g.c1) {
        memmove(s->conds + i, s->conds + i + 1, sizeof(CondRule) * (size_t)(s->ncond - i - 1));
        s->ncond--;
      }
    }
  }
}
Range *merge_at(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->nmerge; i++) if (in_range(s->merges[i], r, c)) return &s->merges[i];
  return NULL;
}
int range_unmerge(Sheet *s, Range g) {
  int n = 0;
  for (int i = s->nmerge - 1; i >= 0; i--) {
    Range m = s->merges[i];
    if (m.r1 < g.r0 || m.r0 > g.r1 || m.c1 < g.c0 || m.c0 > g.c1) continue;
    s->merges[i] = s->merges[--s->nmerge];
    n++;
  }
  return n;
}
void range_merge(Sheet *s, Range g) {
  range_unmerge(s, g);
  if (g.r0 == g.r1 && g.c0 == g.c1) return;
  Range u = clip_used(s, g);
  int have = filled(s, g.r0, g.c0);
  for (int r = u.r0; r <= u.r1; r++) for (int c = u.c0; c <= u.c1; c++) {
      if (r == g.r0 && c == g.c0) continue;
      if (!have && filled(s, r, c)) {  /* keep the first value, as Excel does */
        char *t = cell_edit_text(s, r, c);
        cell_set_input(s, g.r0, g.c0, t);
        free(t);
        have = 1;
      }
      cell_clear(s, r, c);
    }
  s->merges = xrealloc(s->merges, sizeof(Range) * (size_t)(s->nmerge + 1));
  s->merges[s->nmerge++] = g;
}

/* ── inserting and deleting rows / columns ───────────────────────────── */
int idx_adjust(int *a, int *b, int at, int n) {   /* 0 = the whole span was deleted */
  if (n > 0) {
    if (*a >= at) *a += n;
    if (*b >= at) *b += n;
    return 1;
  }
  int cnt = -n, end = at + cnt;
  if (*a >= at && *b < end) return 0;
  if (*a >= end) *a -= cnt;
  else if (*a > at) *a = at;
  if (*b >= end) *b -= cnt;
  else if (*b >= at) *b = at - 1;
  return *b >= *a;
}
static int range_adjust(Range *g, int is_row, int at, int n) {
  int *a = is_row ? &g->r0 : &g->c0, *b = is_row ? &g->r1 : &g->c1, max = is_row ? MAX_ROWS : MAX_COLS;
  if (*a == 0 && *b == max - 1) return 1;
  if (!idx_adjust(a, b, at, n)) return 0;
  if (*b >= max) *b = max - 1;
  return *a < max;
}
struct AdjUd {
  Sheet *target;
  int is_row, at, n;
};
static char *adjust_cb(const char *f, Sheet *home, void *ud) {
  struct AdjUd *u = ud;
  return formula_adjust(f, home, u->target, u->is_row, u->at, u->n);
}
/* The formula of a cell (r, c) that ends up at (nr, nc). Mostly everything it reads moves along: then it is the same one. */
static Fml *fml_adjust(Fml *f, int r, int c, int nr, int nc, const Sheet *home, const Sheet *target, int is_row, int at, int n) {
  int same = 1, on = home == target, moved = nr != r || nc != c, hi = n < 0 ? at - n : at;
  FRef q;
  if (!on && !f->sheets) return fml_again(f);
  if (f->sheets) same = 0;
  for (int i = 0; i < f->n && same;) {
    const char *e = memchr(f->t + i, 1, (size_t)(f->n - i));
    if (!e) break;
    i = (int)(e - f->t) + fref_read(e, &q);
    if (!q.kind || q.kind == (is_row ? 3 : 4)) continue;
    Range g = fref_at(&q, r, c);
    for (int k = 0; k < 2; k++) {
      int v = is_row ? (k ? g.r1 : g.r0) : (k ? g.c1 : g.c0), abs = q.abs[(k ? 2 : 0) + !is_row];
      if (!(v < at ? abs || !moved : v >= hi && !abs && moved && v + n < (is_row ? MAX_ROWS : MAX_COLS))) same = 0;
    }
  }
  if (same) return fml_again(f);
  char *t = fml_text(f, r, c), *k = formula_adjust(t, home, target, is_row, at, n);
  f = fml_make(k ? k : t, nr, nc);
  free(t);
  free(k);
  return f;
}
static void shift_cells(Book *b, Sheet *s, int is_row, int at, int n) {
  int cnt = n < 0 ? -n : 0, max = is_row ? MAX_ROWS : MAX_COLS;
  double px0 = 0, px1 = 0;
  dep_reset(b);
  if (n < 0) {
    for (int i = 0; i < at; i++) px0 += is_row ? row_height(s, i) : col_width(s, i);
    for (int i = at; i < at + cnt; i++) px1 += is_row ? row_height(s, i) : col_width(s, i);
    px1 += px0;
  } else for (int i = 0; i < at; i++) px0 += is_row ? row_height(s, i) : col_width(s, i);
  for (int k = 0; k < b->nsheet; k++) if (b->sheets[k] != s) {
      CellIt it = { 0 };
      for (Cell *x; (x = cell_each(b->sheets[k], &it));) if (cell_fml(x) && x->x.f->sheets) {
          Fml *f = fml_adjust(x->x.f, x->r, x->c, x->r, x->c, b->sheets[k], s, is_row, at, n);
          if (f != x->x.f) cell_touch(x, x->r);
          fml_unref(x->x.f);
          x->x.f = f;
        }
    }
  Sheet old = *s;
  CellIt it = { 0 };
  s->cc = NULL;
  s->ncc = s->count = 0;
  s->maxr = s->maxc = -1;
  for (Cell *x; (x = cell_each(&old, &it));) {
    int r = x->r, c = x->c, p = is_row ? r : c;
    if (p >= at) {
      if (p < at + cnt || p + n >= max) continue;
      if (is_row) r += n;
      else c += n;
    }
    Cell *y = cell_place(s, r, c);
    y->st = x->st;
    if (x->flags & CF_SPILLED) continue;
    if (x->x.f) y->x.f = fml_adjust(x->x.f, x->r, x->c, r, c, s, s, is_row, at, n);
    else {
      y->v = x->v;
      x->v = v_empty();
    }
  }
  cells_free(old.cc, old.ncc);
  rows_changed(s);
  if (is_row ? s->nrows > at : s->ncols > at) {
    size_t sz = is_row ? sizeof(RowInfo) : sizeof(ColInfo);
    int len = is_row ? s->nrows : s->ncols, tail;
    if (n > 0) {
      if (is_row) row_info(s, len + n > max ? max - 1 : len + n - 1, 1);
      else col_info(s, len + n > max ? max - 1 : len + n - 1, 1);
    }
    char *p = is_row ? (char *)s->rows : (char *)s->cols;
    int now = is_row ? s->nrows : s->ncols;
    if (n > 0) {
      tail = now - at - n;
      if (tail > 0) memmove(p + (size_t)(at + n) * sz, p + (size_t)at * sz, (size_t)tail * sz);
      for (int i = at; i < at + n && i < now; i++) {  /* new lines look like the one before */
        if (at > 0) memcpy(p + (size_t)i * sz, p + (size_t)(at - 1) * sz, sz);
        else memset(p + (size_t)i * sz, 0, sz);
        if (is_row) s->rows[i].hidden = s->rows[i].filtered = 0;
        else s->cols[i].hidden = 0;
      }
    } else {
      tail = now - at - cnt;
      if (tail > 0) memmove(p + (size_t)at * sz, p + (size_t)(at + cnt) * sz, (size_t)tail * sz);
      else tail = 0;
      if (is_row) s->nrows = at + tail;
      else s->ncols = at + tail;
    }
  }
#define KEEP2(arr, cnt_, get, drop) do { int w = 0; for (int i = 0; i < cnt_; i++) \
        if (range_adjust(&(get), is_row, at, n)) { if (w != i) arr[w] = arr[i]; w++; } else { drop; } cnt_ = w; } while (0)
#define KEEP(arr, cnt_, get) KEEP2(arr, cnt_, get, (void)0)
  KEEP(s->merges, s->nmerge, s->merges[i]);
  KEEP(s->conds, s->ncond, s->conds[i].g);
  KEEP2(s->links, s->nlink, s->links[i].g, str_unref(s->links[i].url));
  KEEP2(s->valids, s->nvalid, s->valids[i].g, valid_unref(&s->valids[i]));
  for (int i = 0; i < s->nnote; i++) {
    Note *q = &s->notes[i];
    Range g = { q->r, q->c, q->r, q->c };
    if (range_adjust(&g, is_row, at, n)) {
      q->r = g.r0;
      q->c = g.c0;
    }
    else {
      str_unref(q->text);
      str_unref(q->author);
      *q = s->notes[--s->nnote];
      i--;
    }
  }
  for (int i = 0; i < s->ntable; i++) {
    Table *t = &s->tables[i];
    int h0 = t->g.r0, h1 = t->g.r1, c0 = t->g.c0, c1 = t->g.c1;
    if (!range_adjust(&t->g, is_row, at, n) || t->g.r1 < t->g.r0 + t->header) {
      s->tables[i--] = s->tables[--s->ntable];
      continue;
    }
    if (is_row && n < 0) {
      if (at <= h0 && at + cnt > h0) t->header = 0;
      if (at <= h1 && at + cnt > h1) t->totals = 0;
    }
    if (!is_row && n > 0 && at > c0 && at <= c1 && t->header) for (int k = 0; k < n; k++) {
        char nm[32];
        snprintf(nm, sizeof nm, "Column%d", at - c0 + k + 1);
        cell_set_val(s, t->g.r0, at + k, v_str(nm));
      }
  }
  for (int i = 0; i < s->npivot; i++) {
    Pivot *q = &s->pivots[i];
    int ok = q->out.r1 >= q->out.r0 ? range_adjust(&q->out, is_row, at, n) : 0;
    if (ok) {
      q->r = q->out.r0;
      q->c = q->out.c0;
    }
    else {
      pivot_strings(q, 0);
      s->pivots[i--] = s->pivots[--s->npivot];
    }
  }
  if (s->page.has_area && !range_adjust(&s->page.area, is_row, at, n)) s->page.has_area = 0;
  if (is_row && s->page.rep1 >= s->page.rep0 && !idx_adjust(&s->page.rep0, &s->page.rep1, at, n)) {
    s->page.rep0 = 0;
    s->page.rep1 = -1;
  }
  if (s->has_filter) {
    if (!range_adjust(&s->filter, is_row, at, n)) filter_clear(s);
    else if (!is_row) {
      int w = 0;
      for (int i = 0; i < s->nfcol; i++) {
        int a = s->fcols[i].col, z = a;
        if (idx_adjust(&a, &z, at, n)) {
          s->fcols[i].col = a;
          s->fcols[w++] = s->fcols[i];
        }
      }
      s->nfcol = w;
    }
  }
  for (int i = 0; i < s->nchart + s->npic; i++) {
    double *q = i < s->nchart ? (is_row ? &s->charts[i].y : &s->charts[i].x) : is_row ? &s->pics[i - s->nchart].y : &s->pics[i - s->nchart].x;
    if (n > 0 && *q >= px0) *q += n * (is_row ? def_height(s) : def_width(s));
    if (n < 0 && *q >= px1) *q -= px1 - px0;
    else if (n < 0 && *q > px0) *q = px0;
  }
  struct AdjUd u = { s, is_row, at, n };
  each_formula(b, adjust_cb, &u, 0);
  book_dirty_all(b);
}
void insert_cells(Book *b, Sheet *s, int is_row, int at, int n) {
  int styled = at > 0;
  shift_cells(b, s, is_row, at, n);
  if (styled) {                        /* new rows take the format of the row above */
    int lim = is_row ? s->maxc : s->maxr;
    for (int k = 0; k <= lim; k++) {
      int id = is_row ? cell_style_id(s, at - 1, k) : cell_style_id(s, k, at - 1);
      if (id) for (int i = at; i < at + n; i++) cell_restyle(s, is_row ? i : k, is_row ? k : i, id);
    }
  }
}
void delete_cells(Book *b, Sheet *s, int is_row, int at, int n) {
  shift_cells(b, s, is_row, at, -n);
}

/* ── copy, fill, sort ────────────────────────────────────────────────── */
typedef struct Clip {
  int rows, cols;
  Snap *s;
} Clip;
static Clip clip_take(Sheet *s, Range g) {
  Clip k = { g.r1 - g.r0 + 1, g.c1 - g.c0 + 1, NULL };
  Journal j = { 0 };
  j.cap = k.rows * k.cols;
  j.s = xmalloc(sizeof(Snap) * (size_t)j.cap);
  for (int r = g.r0; r <= g.r1; r++) for (int c = g.c0; c <= g.c1; c++) snap_add(&j, s, r, c);
  k.s = j.s;
  return k;
}
static void clip_free(Clip *k) {
  for (int i = 0; i < k->rows * k->cols; i++) {
    val_free(&k->s[i].v);
    fml_unref(k->s[i].f);
  }
  free(k->s);
}
static void put_snap(Sheet *s, int r, int c, const Snap *p, int from_r, int from_c, int keep_refs) {
  if (p->f) {
    if (!keep_refs && fml_fits(p->f, r, c)) {
      cell_put_fml(s, r, c, fml_again(p->f));
      return;
    }
    char *t = fml_text(p->f, from_r, from_c), *f = keep_refs ? NULL : formula_shift(t, r - from_r, c - from_c);
    cell_set_formula(s, r, c, f ? f : t);
    free(t);
    free(f);
  } else if (p->v.t == T_EMPTY) cell_clear(s, r, c);
  else cell_set_val(s, r, c, p->v);
}
struct MoveUd {
  Sheet *from, *to;
  Range g;
  int dr, dc;
};
static char *move_cb(const char *f, Sheet *home, void *ud) {
  /* references that lie inside the moved block follow it */
  struct MoveUd *u = ud;
  Buf o = { 0 };
  Tok t;
  int pos = 0, changed = 0;
  for (;;) {
    int next = lex(f, pos, &t);
    if (t.k == TK_END) break;
    Sheet *on = t.k == TK_REF ? (t.sheet_len ? tok_sheet(home->b, f, &t) : home) : NULL;
    if (on == u->from && t.kind <= 2 && t.g.r0 >= u->g.r0 && t.g.r1 <= u->g.r1 && t.g.c0 >= u->g.c0 && t.g.c1 <= u->g.c1) {
      char q[160], ref[64];
      Range g = { t.g.r0 + u->dr, t.g.c0 + u->dc, t.g.r1 + u->dr, t.g.c1 + u->dc };
      if (u->to != home) {
        sheet_quote(u->to->name, q, sizeof q);
        buf_str(&o, q);
        buf_str(&o, "!");
      }
      ref_text(ref, sizeof ref, g, t.abs, t.kind);
      buf_str(&o, ref);
      if (t.hash) buf_str(&o, "#");
      changed = 1;
    } else buf_add(&o, f + t.pos, (size_t)t.len);
    pos = next;
  }
  if (!changed) {
    free(o.p);
    return NULL;
  }
  return o.p;
}
void range_copy(Sheet *from, Range src, Sheet *to, int r, int c, int mode, int transpose, int cut) {
  src = mk_range(src.r0, src.c0, src.r1 > from->maxr && src.r1 > src.r0 ? (from->maxr > src.r0 ? from->maxr : src.r0) : src.r1,
                 src.c1 > from->maxc && src.c1 > src.c0 ? (from->maxc > src.c0 ? from->maxc : src.c0) : src.c1);
  Clip k = clip_take(from, src);
  /* values as they are now, for "paste values" */
  Val *vals = NULL;
  if (mode == PASTE_VALUES) {
    vals = xcalloc((size_t)(k.rows * k.cols), sizeof(Val));
    for (int i = 0; i < k.rows * k.cols; i++) {
      Cell *x = cell_get(from, src.r0 + i / k.cols, src.c0 + i % k.cols);
      if (x) vals[i] = val_again(x->v);
    }
  }
  struct {
    Note *n;
    int nn;
    Link *l;
    int nl;
    Valid *v;
    int nv;
  } x = { 0 };       /* what hangs on the cells */
  if (mode == PASTE_ALL) {
    for (int i = 0; i < from->nnote; i++) if (in_range(src, from->notes[i].r, from->notes[i].c)) {
        x.n = xrealloc(x.n, sizeof(Note) * (size_t)(x.nn + 1));
        x.n[x.nn] = from->notes[i];
        str_again(x.n[x.nn].text);
        str_again(x.n[x.nn++].author);
      }
    for (int i = 0; i < from->nlink; i++) if (in_range(src, from->links[i].g.r0, from->links[i].g.c0)) {
        x.l = xrealloc(x.l, sizeof(Link) * (size_t)(x.nl + 1));
        x.l[x.nl] = from->links[i];
        str_again(x.l[x.nl++].url);
      }
    for (int i = 0; i < from->nvalid; i++) {
      Range g = from->valids[i].g, k = { g.r0 > src.r0 ? g.r0 : src.r0, g.c0 > src.c0 ? g.c0 : src.c0, g.r1 < src.r1 ? g.r1 : src.r1, g.c1 < src.c1 ? g.c1 : src.c1 };
      if (k.r0 > k.r1 || k.c0 > k.c1) continue;
      x.v = xrealloc(x.v, sizeof(Valid) * (size_t)(x.nv + 1));
      x.v[x.nv] = from->valids[i];
      x.v[x.nv].g = k;
      const char **p = &x.v[x.nv++].f1;
      char *a = formula_shift(p[0], k.r0 - g.r0, k.c0 - g.c0), *b = formula_shift(p[1], k.r0 - g.r0, k.c0 - g.c0);
      p[0] = str_ref(a);
      p[1] = str_ref(b);
      for (int j = 2; j < 6; j++) str_again(p[j]);
      free(a);
      free(b);
    }
  }
  if (cut) range_clear(from, src, CLR_ALL);
  for (int i = 0; i < k.rows; i++) for (int j = 0; j < k.cols; j++) {
      const Snap *p = &k.s[i * k.cols + j];
      int tr = r + (transpose ? j : i), tc = c + (transpose ? i : j);
      if (tr >= MAX_ROWS || tc >= MAX_COLS) continue;
      if (mode == PASTE_VALUES) {
        Val v = vals[i * k.cols + j];
        if (v.t == T_EMPTY) cell_clear(to, tr, tc);
        else cell_set_val(to, tr, tc, v);
      } else if (mode != PASTE_FORMATS) put_snap(to, tr, tc, p, p->r, p->c, cut);
      if (mode == PASTE_ALL || mode == PASTE_FORMATS) {
        Style st = from->b->styles[p->st];
        cell_set_style(to, tr, tc, &st);
      }
    }
  if (mode == PASTE_ALL) {
    Range d = { r, c, r + (transpose ? k.cols : k.rows) - 1, c + (transpose ? k.rows : k.cols) - 1 };
    if (d.r1 >= MAX_ROWS) d.r1 = MAX_ROWS - 1;
    if (d.c1 >= MAX_COLS) d.c1 = MAX_COLS - 1;
    for (int i = 0; i < to->nnote; i++) if (in_range(d, to->notes[i].r, to->notes[i].c)) {
        note_set(to, to->notes[i].r, to->notes[i].c, NULL, NULL);
        i--;
      }
    if (to->nlink) link_set(to, d, NULL);
    if (to->nvalid) valid_set(to, d, NULL);
#define MOVED(g_) (transpose ? mk_range(r + (g_).c0 - src.c0, c + (g_).r0 - src.r0, r + (g_).c1 - src.c0, c + (g_).r1 - src.r0) : \
                               mk_range(r + (g_).r0 - src.r0, c + (g_).c0 - src.c0, r + (g_).r1 - src.r0, c + (g_).c1 - src.c0))
    for (int i = 0; i < x.nn; i++) {
      Range g = mk_range(x.n[i].r, x.n[i].c, x.n[i].r, x.n[i].c);
      g = MOVED(g);
      if (g.r1 < MAX_ROWS && g.c1 < MAX_COLS) note_set(to, g.r0, g.c0, x.n[i].author, x.n[i].text);
      str_unref(x.n[i].text);
      str_unref(x.n[i].author);
    }
    for (int i = 0; i < x.nl; i++) {
      Range g = MOVED(x.l[i].g);
      if (g.r1 < MAX_ROWS && g.c1 < MAX_COLS) link_set(to, g, x.l[i].url);
      str_unref(x.l[i].url);
    }
    for (int i = 0; i < x.nv; i++) {
      Range g = MOVED(x.v[i].g);
      char *a = formula_shift(x.v[i].f1, g.r0 - x.v[i].g.r0, g.c0 - x.v[i].g.c0), *b = formula_shift(x.v[i].f2, g.r0 - x.v[i].g.r0, g.c0 - x.v[i].g.c0);
      Valid q = x.v[i];
      q.f1 = cut ? q.f1 : a;
      q.f2 = cut ? q.f2 : b;
      if (g.r1 < MAX_ROWS && g.c1 < MAX_COLS) valid_set(to, g, &q);
      valid_unref(&x.v[i]);
      free(a);
      free(b);
    }
    free(x.n);
    free(x.l);
    free(x.v);
  }
  if (vals) {
    for (int i = 0; i < k.rows * k.cols; i++) val_free(&vals[i]);
    free(vals);
  }
  clip_free(&k);
  if (cut) {
    struct MoveUd u = { from, to, src, r - src.r0, c - src.c0 };
    each_formula(to->b, move_cb, &u, 1);
    dep_reset(to->b);
    book_dirty_all(to->b);
  }
}

static const char *const g_lists[][13] = {
  { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", NULL },
  { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", NULL },
  { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December", NULL },
  { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec", NULL },
  { "日", "月", "火", "水", "木", "金", "土", NULL },
  { "日曜日", "月曜日", "火曜日", "水曜日", "木曜日", "金曜日", "土曜日", NULL },
  { "1月", "2月", "3月", "4月", "5月", "6月", "7月", "8月", "9月", "10月", "11月", "12月", NULL },
  { "Q1", "Q2", "Q3", "Q4", NULL },
};
static int list_find(const char *t, int *item) {
  for (size_t l = 0; l < sizeof g_lists / sizeof g_lists[0]; l++)
    for (int i = 0; g_lists[l][i]; i++) if (str_ieq(g_lists[l][i], t)) {
        *item = i;
        return (int)l;
      }
  return -1;
}
/* Fills one line: n source snapshots, then the cell `k` places past the start (k may be negative). */
static void fill_one(Sheet *s, const Snap *const *src, int n, int k, int r, int c, int from_r, int from_c) {
  int m = ((k % n) + n) % n;
  const Snap *p = src[m];
  int nums = 0, item;
  for (int i = 0; i < n; i++) nums += !src[i]->f && src[i]->v.t == T_NUM;
  Style st = s->b->styles[p->st];
  if (p->f) put_snap(s, r, c, p, from_r, from_c, 0);
  else if (nums == n && (n > 1 || fmt_is_date(st.fmt))) {
    double sx = 0, sy = 0, sxx = 0, sxy = 0, b, a;
    for (int i = 0; i < n; i++) {
      sx += i;
      sy += src[i]->v.u.n;
      sxx += (double)i * i;
      sxy += i * src[i]->v.u.n;
    }
    if (n > 1) {
      b = (n * sxy - sx * sy) / (n * sxx - sx * sx);
      a = (sy - b * sx) / n;
    }
    else {
      b = 1;
      a = sy;
    }
    double v = a + b * k, q = 1e10;
    if (fabs(v) < 1e5) v = floor(v * q + 0.5) / q;
    cell_set_val(s, r, c, v_num(v));
  } else if (p->v.t == T_STR && n == 1) {
    int l = list_find(p->v.u.s, &item);
    const char *t = p->v.u.s;
    size_t len = strlen(t), d = len;
    while (d > 0 && isdigit((unsigned char)t[d - 1])) d--;
    if (l >= 0) {
      int cnt = 0;
      while (g_lists[l][cnt]) cnt++;
      cell_set_val(s, r, c, v_str(g_lists[l][(((item + k) % cnt) + cnt) % cnt]));
    } else if (d < len && len - d < 9) {
      char *o = xmalloc(len + 16);
      int v = atoi(t + d) + k;
      snprintf(o, len + 16, "%.*s%0*d", (int)d, t, t[d] == '0' ? (int)(len - d) : 1, v < 0 ? -v : v);
      cell_set_val(s, r, c, v_str(o));
      free(o);
    } else cell_set_val(s, r, c, p->v);
  } else put_snap(s, r, c, p, from_r, from_c, 0);
  cell_set_style(s, r, c, &st);
}
void range_fill(Sheet *s, Range a, Range d) {
  Clip k = clip_take(s, a);
  int vert = d.r0 < a.r0 || d.r1 > a.r1, n = vert ? k.rows : k.cols;
  const Snap **line = xmalloc(sizeof(Snap *) * (size_t)n);
  for (int j = 0; j < (vert ? k.cols : k.rows); j++) {
    for (int i = 0; i < n; i++) line[i] = &k.s[vert ? i * k.cols + j : j * k.cols + i];
    for (int q = vert ? d.r0 : d.c0; q <= (vert ? d.r1 : d.c1); q++) {
      int off = q - (vert ? a.r0 : a.c0);
      if (off >= 0 && off < n) continue;
      int m = ((off % n) + n) % n;
      if (vert) fill_one(s, line, n, off, q, a.c0 + j, a.r0 + m, a.c0 + j);
      else fill_one(s, line, n, off, a.r0 + j, q, a.r0 + j, a.c0 + m);
    }
  }
  free(line);
  clip_free(&k);
}

int val_cmp(Val a, Val b) {
  static const int rank[] = { 0, 1, 3, 2, 4, 5, 5, 5 };
  if (a.t == T_EMPTY && b.t != T_EMPTY) a = b.t == T_STR ? v_str("") : b.t == T_BOOL ? v_bool(0) : v_num(0);
  if (b.t == T_EMPTY && a.t != T_EMPTY) b = a.t == T_STR ? v_str("") : a.t == T_BOOL ? v_bool(0) : v_num(0);
  if (rank[a.t] != rank[b.t]) return rank[a.t] < rank[b.t] ? -1 : 1;
  if (a.t == T_STR) return str_icmp(a.u.s, b.u.s);
  if (a.t == T_ERR) return a.u.e - b.u.e;
  if (a.t == T_EMPTY) return 0;
  return a.u.n < b.u.n ? -1 : a.u.n > b.u.n;
}
typedef struct {
  Val v;
  int row;
} SortKey;
static int g_sort_desc;
static int sort_cmp(const void *x, const void *y) {
  const SortKey *a = x, *b = y;
  int c;
  if ((a->v.t == T_EMPTY) != (b->v.t == T_EMPTY)) return a->v.t == T_EMPTY ? 1 : -1;  /* blanks last */
  c = val_cmp(a->v, b->v);
  if (g_sort_desc) c = -c;
  return c ? c : a->row - b->row;
}
void range_sort(Sheet *s, Range g, int col, int desc) {
  if (g.r1 > s->maxr) g.r1 = s->maxr;
  if (g.c1 > s->maxc) g.c1 = s->maxc;
  int n = g.r1 - g.r0 + 1;
  if (n < 2 || g.c1 < g.c0) return;
  SortKey *key = xmalloc(sizeof *key * (size_t)n);
  for (int i = 0; i < n; i++) {
    Cell *x = cell_get(s, g.r0 + i, col);
    key[i].v = x ? val_again(x->v) : v_empty();
    key[i].row = i;
  }
  g_sort_desc = desc;
  qsort(key, (size_t)n, sizeof *key, sort_cmp);
  Clip k = clip_take(s, g);
  for (int i = 0; i < n; i++) {
    if (key[i].row != i) for (int j = 0; j < k.cols; j++) {
        const Snap *p = &k.s[key[i].row * k.cols + j];
        put_snap(s, g.r0 + i, g.c0 + j, p, p->r, p->c, 0);
        if (cell_style_id(s, g.r0 + i, g.c0 + j) != p->st) cell_restyle(s, g.r0 + i, g.c0 + j, p->st);
      }
    val_free(&key[i].v);
  }
  clip_free(&k);
  free(key);
}

/* ── filter ──────────────────────────────────────────────────────────── */
FilterCol *filter_col(Sheet *s, int col, int make) {
  for (int i = 0; i < s->nfcol; i++) if (s->fcols[i].col == col) return &s->fcols[i];
  if (!make) return NULL;
  s->fcols = xrealloc(s->fcols, sizeof(FilterCol) * (size_t)(s->nfcol + 1));
  memset(&s->fcols[s->nfcol], 0, sizeof(FilterCol));
  s->fcols[s->nfcol].col = col;
  return &s->fcols[s->nfcol++];
}
void filter_clear(Sheet *s) {
  for (int i = 0; i < s->nfcol; i++) {
    for (int k = 0; k < s->fcols[i].n; k++) free(s->fcols[i].hide[k]);
    free(s->fcols[i].hide);
  }
  free(s->fcols);
  s->fcols = NULL;
  s->nfcol = s->has_filter = 0;
  for (int i = 0; i < s->nrows; i++) s->rows[i].filtered = 0;
  rows_changed(s);
}
void filter_set(Sheet *s, Range g) {
  filter_clear(s);
  s->filter = g;
  s->has_filter = 1;
}
void filter_apply(Sheet *s) {
  char t[512];
  for (int i = 0; i < s->nrows; i++) s->rows[i].filtered = 0;
  rows_changed(s);
  if (!s->has_filter) return;
  for (int r = s->filter.r0 + 1; r <= s->filter.r1; r++) for (int i = 0; i < s->nfcol; i++) {
      if (!s->fcols[i].n) continue;
      cell_display(s, r, s->fcols[i].col, t, sizeof t, NULL);
      for (int k = 0; k < s->fcols[i].n; k++) if (!strcmp(s->fcols[i].hide[k], t)) {
          row_info(s, r, 1)->filtered = 1;
          break;
        }
    }
}

/* ── clipboard text ──────────────────────────────────────────────────── */
char *range_to_tsv(const Sheet *s, Range g, char sep, int formulas) {
  Buf o = { 0 };
  char *t = xmalloc(32768);
  g = mk_range(g.r0, g.c0, g.r1 > s->maxr && g.r1 > g.r0 ? (s->maxr > g.r0 ? s->maxr : g.r0) : g.r1,
               g.c1 > s->maxc && g.c1 > g.c0 ? (s->maxc > g.c0 ? s->maxc : g.c0) : g.c1);
  buf_str(&o, "");
  for (int r = g.r0; r <= g.r1; r++) {
    if (r < s->nrows && s->rows[r].filtered) continue;
    for (int c = g.c0; c <= g.c1; c++) {
      const Cell *x = cell_get(s, r, c);
      if (c > g.c0) buf_add(&o, &sep, 1);
      if (!x) continue;
      const char *p = t;
      if (x->v.t == T_STR && !cell_fml(x)) p = x->v.u.s;
      else if (formulas && cell_fml(x)) {
        char *f = cell_formula(x);
        snprintf(t, 32768, "=%s", f);
        free(f);
      }
      else cell_display(s, r, c, t, 32768, NULL);
      char bad[4] = { sep, '\n', '"', 0 };
      if (!strpbrk(p, bad)) {
        buf_str(&o, p);
        continue;
      }
      buf_str(&o, "\"");
      for (; *p; p++) {
        if (*p == '"') buf_str(&o, "\"");
        buf_add(&o, p, 1);
      }
      buf_str(&o, "\"");
    }
    buf_str(&o, "\n");
  }
  free(t);
  return o.p;
}
void tsv_paste(Sheet *s, int r, int c, const char *p, char sep, Range *out) {
  Buf f = { 0 };
  int r0 = r, c0 = c, cmax = c, cc = c;
  while (*p) {
    f.n = 0;
    buf_str(&f, "");
    if (*p == '"') {
      for (p++; *p && !(*p == '"' && p[1] != '"'); p++) {
        if (*p == '"') p++;
        buf_add(&f, p, 1);
      }
      if (*p) p++;
    }
    while (*p && *p != sep && *p != '\n' && *p != '\r') buf_add(&f, p++, 1);
    if (r < MAX_ROWS && cc < MAX_COLS && (f.n || *p == sep || cc > c0 || *p)) cell_set_input(s, r, cc, f.p);
    if (cc > cmax) cmax = cc;
    if (*p == sep) {
      p++;
      cc++;
      continue;
    }
    if (*p == '\r') p++;
    if (*p == '\n') p++;
    if (!*p) break;
    r++;
    cc = c0;
  }
  if (out) *out = mk_range(r0, c0, r, cmax);
  free(f.p);
}

#define UNDO_BYTES ((size_t)(sizeof(void *) > 4 ? 256 : 64) << 20)   /* the oldest steps go first */
/* ── undo ────────────────────────────────────────────────────────────── */
void doc_init(Doc *d, Book *b) {
  memset(d, 0, sizeof *d);
  d->b = b;
}
static void list_clear(Journal ***l, int *n) {
  for (int i = 0; i < *n; i++) journal_free((*l)[i]);
  free(*l);
  *l = NULL;
  *n = 0;
}
void doc_free(Doc *d) {
  if (d->b) {
    journal_free(d->b->jr);
    d->b->jr = NULL;
  }
  list_clear(&d->undo, &d->nundo);
  list_clear(&d->redo, &d->nredo);
  book_free(d->b);
  d->b = NULL;
}
static Journal *journal_new(Book *b) {
  Journal *j = xcalloc(1, sizeof *j);
  Sheet *s = b->sheets[b->active];
  j->sheet = s->id;
  j->r = s->cur_r;
  j->c = s->cur_c;
  return j;
}
void doc_begin(Doc *d) {
  if (!d->b->jr) d->b->jr = journal_new(d->b);
}
void doc_begin_full(Doc *d) {
  if (d->b->jr) return;
  d->b->jr = journal_new(d->b);
  g_copied = 0;
  d->b->jr->full = book_copy(d->b, COPY_FREEZE);
  d->b->jr->bytes = g_copied;
}
static void push(Journal ***l, int *n, Journal *j) {
  *l = xrealloc(*l, sizeof(Journal *) * (size_t)(*n + 1));
  (*l)[(*n)++] = j;
}
void doc_end(Doc *d) {
  Journal *j = d->b->jr;
  d->b->jr = NULL;
  d->serial++;
  if (!j) return;
  if (!j->full && !j->n) {
    journal_free(j);
    return;
  }
  list_clear(&d->redo, &d->nredo);
  push(&d->undo, &d->nundo, j);
  size_t bytes = 0;
  int drop = d->nundo > 200 ? d->nundo - 200 : 0;
  for (int i = d->nundo - 1; i >= drop; i--) {
    bytes += d->undo[i]->bytes + sizeof(Snap) * (size_t)d->undo[i]->cap;
    if (bytes > UNDO_BYTES && i < d->nundo - 1) {
      drop = i + 1;
      break;
    }
  }
  if (drop) {
    for (int i = 0; i < drop; i++) journal_free(d->undo[i]);
    memmove(d->undo, d->undo + drop, sizeof(Journal *) * (size_t)(d->nundo - drop));
    d->nundo -= drop;
  }
}
static int step(Doc *d, Journal ***from, int *nfrom, Journal ***to, int *nto) {
  if (!*nfrom || d->b->jr) return 0;
  Journal *j = (*from)[--*nfrom], *inv;
  if (j->full) {
    Book *cur = d->b;
    inv = journal_new(cur);
    g_copied = 0;
    inv->full = book_copy(cur, COPY_FREEZE);
    inv->bytes = g_copied;
    d->b = book_copy(j->full, COPY_THAW);
    cur->jr = NULL;
    book_free(cur);
    book_dirty_all(d->b);
  } else {
    inv = journal_new(d->b);
    d->b->jr = inv;
    for (int i = j->n - 1; i >= 0; i--) {
      Snap *p = &j->s[i];
      Sheet *s = book_sheet_id(d->b, p->sid);
      if (!s) continue;
      Cell *x = cell_reset(s, p->r, p->c);
      if (p->f) x->x.f = fml_again(p->f);
      else x->v = val_again(p->v);
      x->st = p->st;
    }
    d->b->jr = NULL;
  }
  for (int i = 0; i < d->b->nsheet; i++) if (d->b->sheets[i]->id == j->sheet) {
      Sheet *s = d->b->sheets[i];
      d->b->active = i;
      s->cur_r = s->anc_r = j->r;
      s->cur_c = s->anc_c = j->c;
    }
  journal_free(j);
  push(to, nto, inv);
  d->serial++;
  book_recalc(d->b);
  for (int i = 0; i < d->b->nsheet; i++) filter_apply(d->b->sheets[i]);
  return 1;
}
int doc_undo(Doc *d) {
  return step(d, &d->undo, &d->nundo, &d->redo, &d->nredo);
}
void doc_drop(Doc *d) {
  if (doc_undo(d) && d->nredo) journal_free(d->redo[--d->nredo]);  /* undo for good */
}
int doc_redo(Doc *d) {
  return step(d, &d->redo, &d->nredo, &d->undo, &d->nundo);
}

/* ==== number formats and typed input ==================================== */
/* ── the 1900 date system, including its 29 February 1900 ────────────── */
static long civil_days(long y, int m, int d) {          /* days since 1970-01-01 */
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  long yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
double date_serial(int y, int m, int d) {
  int t = y * 12 + m - 1;
  y = t >= 0 ? t / 12 : (t - 11) / 12;
  m = t - y * 12 + 1;
  long n = civil_days(y, m, 1) + d - 1 + 25569;
  return n < 61 ? n - 1 : n;
}
void serial_date(double s, int *y, int *m, int *d) {
  long n = (long)floor(s);
  if (n == 60) {
    *y = 1900;
    *m = 2;
    *d = 29;
    return;
  }
  if (n < 60) n++;
  long z = n - 25569 + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
  long doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  *d = (int)(doy - (153 * mp + 2) / 5 + 1);
  *m = (int)(mp < 10 ? mp + 3 : mp - 9);
  *y = (int)(yoe + era * 400 + (*m <= 2));
}
int serial_weekday(double s) {
  return (int)(((long)floor(s) + 6) % 7 + 7) % 7;
}

/* ── plain numbers ───────────────────────────────────────────────────── */
static void strip_zeros(char *t) {
  char *e = strchr(t, 'E'), *dot = strchr(t, '.');
  if (!dot) return;
  char *q = e ? e : t + strlen(t), *end = q;
  while (q > dot && q[-1] == '0') q--;
  if (q - 1 == dot) q--;
  memmove(q, end, strlen(end) + 1);
}
void fmt_general(double v, char *o, size_t cap) {
  double a = fabs(v);
  char t[64];
  if (a == 0) {
    snprintf(o, cap, "0");
    return;
  }
  if (a >= 99999999999.5 || a < 1e-4) {
    snprintf(t, sizeof t, "%.5E", v);
    strip_zeros(t);
  } else {
    int id = a >= 1 ? (int)floor(log10(a)) + 1 : 1, dec = 10 - id;
    double p = 1;
    for (int n = 0; n <= dec && n <= 6; n++, p *= 10) {
      double k = rint(a * p);
      if (k / p == a) {                                    /* a is k / 10^n: those are the digits, without printf */
        uint64_t q = (uint64_t)k, P = (uint64_t)p;
        int i = (int)sizeof t;
        t[--i] = 0;
        for (; n > 0 && q % 10 == 0; n--) q /= 10, P /= 10;
        for (; n > 0; n--, q /= 10) t[--i] = (char)('0' + q % 10);
        if (P > 1) t[--i] = '.';
        do t[--i] = (char)('0' + q % 10);
        while (q /= 10);
        if (v < 0) t[--i] = '-';
        snprintf(o, cap, "%s", t + i);
        return;
      }
    }
    snprintf(t, sizeof t, "%.*f", dec < 0 ? 0 : dec, v);
    strip_zeros(t);
    if (!strcmp(t, "-0")) strcpy(t, "0");
  }
  snprintf(o, cap, "%s", t);
}
void fmt_edit(double v, char *o, size_t cap) {
  char t[64];
  snprintf(t, sizeof t, "%.15G", v);
  double a = fabs(v);
  if (strchr(t, 'E') && a < 1e21 && a >= 1e-9) {
    snprintf(t, sizeof t, "%.*f", a < 1 ? (int)(15 - floor(log10(a))) : 0, v);
    strip_zeros(t);
  }
  snprintf(o, cap, "%s", t);
}

/* ── format codes ────────────────────────────────────────────────────── */
typedef struct {
  char *p;
  size_t n, cap;
} Out;
static void put(Out *o, const char *s, size_t n) {
  if (o->n + n >= o->cap) n = o->cap - 1 - o->n;
  memcpy(o->p + o->n, s, n);
  o->n += n;
  o->p[o->n] = 0;
}
static void puts_(Out *o, const char *s) {
  put(o, s, strlen(s));
}

/* Length of one element: a quoted string, \x, [..], _x, *x or one UTF-8 character. */
static int elem(const char *p) {
  if (*p == '"') {
    const char *e = strchr(p + 1, '"');
    return e ? (int)(e - p) + 1 : (int)strlen(p);
  }
  if (*p == '[') {
    const char *e = strchr(p, ']');
    return e ? (int)(e - p) + 1 : (int)strlen(p);
  }
  if ((*p == '\\' || *p == '_' || *p == '*') && p[1]) {
    const char *q = p + 1;
    utf8_next(&q);
    return (int)(q - p);
  }
  const char *q = p;
  utf8_next(&q);
  return (int)(q - p);
}
static int is_elapsed(const char *p, int n) {               /* [h] [mm] [ss] */
  char c = (char)tolower((unsigned char)p[1]);
  if (n < 3 || !strchr("hms", c)) return 0;
  for (int i = 1; i < n - 1; i++) if (tolower((unsigned char)p[i]) != c) return 0;
  return 1;
}
static int sec_is_date(const char *p, const char *end) {
  for (int n; p < end; p += n) {
    n = elem(p);
    if (*p == '[' && is_elapsed(p, n)) return 1;
    if (*p == '[' || *p == '"' || *p == '\\' || *p == '_' || *p == '*') continue;
    if (!strncasecmp(p, "General", 7)) return 0;
    if (strchr("yYmMdDhHsS", *p)) return 1;
    if (!strncmp(p, "ggge", 4) || !strncmp(p, "aaa", 3)) return 1;
  }
  return 0;
}
int fmt_is_date(const char *f) {
  const char *e = f;
  while (*e && *e != ';') e += elem(e);
  return sec_is_date(f, e);
}
static void literal(Out *o, const char *p, int n) {
  if (*p == '"') {
    if (n > 2) put(o, p + 1, (size_t)n - (p[n - 1] == '"' ? 2 : 1));
  }
  else if (*p == '\\') put(o, p + 1, (size_t)n - 1);
  else if (*p == '_') puts_(o, " ");
  else if (*p == '*') {}
  else if (*p == '[') {                                   /* [$€-407] */
    if (p[1] == '$') {
      int k = 2;
      while (k < n - 1 && p[k] != '-') k++;
      put(o, p + 2, (size_t)k - 2);
    }
  } else put(o, p, (size_t)n);
}
static void date_section(Out *o, const char *p, const char *end, double v) {
  static const char *const mon[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
  static const char *const wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
  static const char *const jw[] = { "日", "月", "火", "水", "木", "金", "土" };
  int y, m, d, ampm = 0, frac = 0, last_h = 0;
  for (const char *q = p; q < end; q += elem(q)) {
    if (!strncasecmp(q, "AM/PM", 5) || !strncasecmp(q, "A/P", 3)) ampm = 1;
    if (*q == '.' && q[1] == '0') {
      frac = 0;
      while (q[1 + frac] == '0') frac++;
    }
  }
  double unit = 86400 * pow(10, frac), t = floor(v * unit + 0.5);
  double day = floor(t / unit), sec = (t - day * unit) / pow(10, frac);
  int is = (int)floor(sec), H = is / 3600, M = is / 60 % 60, S = is % 60;
  serial_date(day, &y, &m, &d);
  char b[64];
  while (p < end) {
    int c = tolower((unsigned char)*p), n = 1;
    if (!strncasecmp(p, "AM/PM", 5)) {
      puts_(o, H < 12 ? "AM" : "PM");
      p += 5;
      continue;
    }
    if (!strncasecmp(p, "A/P", 3)) {
      puts_(o, H < 12 ? "A" : "P");
      p += 3;
      continue;
    }
    if (*p == '[' && is_elapsed(p, elem(p))) {
      n = elem(p);
      double tot = floor(t / pow(10, frac));
      c = tolower((unsigned char)p[1]);
      snprintf(b, sizeof b, "%0*.0f", n - 2, floor(c == 'h' ? tot / 3600 : c == 'm' ? tot / 60 : tot));
      puts_(o, b);
      last_h = c == 'h';
      p += n;
      continue;
    }
    if (*p == '"' || *p == '\\' || *p == '_' || *p == '*' || *p == '[') {
      n = elem(p);
      literal(o, p, n);
      p += n;
      continue;
    }
    if (strchr("ymdhsage", c) && c) {
      while (p + n < end && tolower((unsigned char)p[n]) == c) n++;
      b[0] = 0;
      if (c == 'y') snprintf(b, sizeof b, n > 2 ? "%04d" : "%02d", n > 2 ? y : y % 100);
      else if (c == 'd') {
        if (n == 3) snprintf(b, sizeof b, "%.3s", wd[serial_weekday(day)]);
        else if (n > 3) snprintf(b, sizeof b, "%s", wd[serial_weekday(day)]);
        else snprintf(b, sizeof b, "%0*d", n, d);
      } else if (c == 'a' && n >= 3) snprintf(b, sizeof b, "%s%s", jw[serial_weekday(day)], n > 3 ? "曜日" : "");
      else if (c == 'g' || c == 'e') {
        static const struct {
          int from;
          const char *a, *b, *c;
        } era[] = {
          { 43586, "R", "令", "令和" }, { 32516, "H", "平", "平成" }, { 9856, "S", "昭", "昭和" }, { 4595, "T", "大", "大正" }, { 0, "M", "明", "明治" }
        };
        static const int y0[] = { 2019, 1989, 1926, 1912, 1868 };
        int k = 0;
        while (k < 4 && day < era[k].from) k++;
        if (c == 'g') snprintf(b, sizeof b, "%s", n == 1 ? era[k].a : n == 2 ? era[k].b : era[k].c);
        else snprintf(b, sizeof b, "%0*d", n, y - y0[k] + 1);
      } else if (c == 'h') {
        int h = ampm ? (H + 11) % 12 + 1 : H;
        snprintf(b, sizeof b, "%0*d", n > 2 ? 2 : n, h);
      }
      else if (c == 's') snprintf(b, sizeof b, "%0*d", n > 2 ? 2 : n, S);
      else if (c == 'm') {
        int minute = last_h && n <= 2;
        for (const char *q = p + n; !minute && n <= 2 && q < end; q += elem(q)) {
          if (*q == 's' || *q == 'S') minute = 1;
          if (*q != ':' && *q != ' ') break;
        }
        if (minute) snprintf(b, sizeof b, "%0*d", n, M);
        else if (n <= 2) snprintf(b, sizeof b, "%0*d", n, m);
        else snprintf(b, sizeof b, n == 3 ? "%.3s" : n == 5 ? "%.1s" : "%s", mon[m - 1]);
      }
      puts_(o, b);
      last_h = c == 'h';
      p += n;
      continue;
    }
    if (*p == '.' && frac && p[1] == '0') {
      snprintf(b, sizeof b, "%.*f", frac, sec - is);
      puts_(o, b + 1);
      p += 1 + frac;
      continue;
    }
    n = elem(p);
    put(o, p, (size_t)n);
    p += n;
  }
}
static double nudge(double v) {
  return v + v * 2e-15;  /* 1.005 is stored as 1.00499999999999989 */
}

static void num_section(Out *o, const char *p, const char *end, double v) {
  int ni = 0, nd = 0, comma = 0, scale = 0, pct = 0, ex = 0, exd = 0, slash = 0, st = 0;
  const char *last = NULL;
  for (const char *q = p; q < end;) {
    int n = elem(q);
    if (strchr("0#?", *q)) {
      if (st == 0) {
        ni++;
        last = q;
      }
      else if (st == 1) nd++;
      else exd++;
    }
    else if (*q == '.' && st == 0) st = 1;
    else if (*q == '%') pct++;
    else if (*q == '/' && ni) slash = 1;
    else if ((*q == 'E' || *q == 'e') && (q[1] == '+' || q[1] == '-')) {
      ex = q[1];
      st = 2;
      n = 2;
    }
    q += n;
  }
  for (const char *q = p; q < end; q += elem(q)) if (*q == ',') {
      if (last && q < last) comma = 1;
      else if (last && (q[-1] == ',' || strchr("0#?", q[-1]))) scale++;
    }
  for (int i = 0; i < pct; i++) v *= 100;
  for (int i = 0; i < scale; i++) v /= 1000;
  char dig[400], es[16] = "";
  if (slash) {                                            /* # ?/?  or  # ??/16 */
    const char *s = p;
    while (s < end && *s != '/') s += elem(s);
    int w = 0, fixed = atoi(s + 1);
    for (const char *q = s + 1; q < end && strchr("0#?", *q); q++) w++;
    double ip = floor(v), fr = v - ip;
    long bn = 0, bd = 1;
    int whole = 0;
    for (const char *q = p; q < s; q += elem(q)) if (*q == ' ') whole = 1;
    if (!whole) {
      fr = v;
      ip = 0;
    }
    if (fixed > 0) {
      bd = fixed;
      bn = (long)floor(fr * bd + 0.5);
    }
    else {
      long max = w >= 3 ? 999 : w == 2 ? 99 : 9;
      double best = 2;
      for (long k = 1; k <= max; k++) {
        double nn = floor(fr * (double)k + 0.5), e = fabs(fr - nn / (double)k);
        if (e < best - 1e-12) {
          best = e;
          bn = (long)nn;
          bd = k;
        }
      }
    }
    if (whole && bn == bd) {
      ip++;
      bn = 0;
    }
    char t[80];
    if (!bn) snprintf(t, sizeof t, "%.0f", ip);
    else if (whole && ip > 0) snprintf(t, sizeof t, "%.0f %ld/%ld", ip, bn, bd);
    else snprintf(t, sizeof t, "%ld/%ld", bn, bd);
    puts_(o, t);
    return;
  }
  if (ex) {
    int e = v == 0 ? 0 : (int)floor(log10(v));
    if (ni > 1) e = (int)floor((double)e / ni) * ni;
    v = v / pow(10, e);
    snprintf(dig, sizeof dig, "%.*f", nd, nudge(v));
    if (ni == 1 && v != 0 && !strncmp(dig, "10", 2)) {
      e++;
      snprintf(dig, sizeof dig, "%.*f", nd, nudge(v / 10));
    }
    snprintf(es, sizeof es, "%s%0*d", e < 0 ? "-" : ex == '+' ? "+" : "", exd, abs(e));
  } else snprintf(dig, sizeof dig, "%.*f", nd, nudge(v));
  char *dot = strchr(dig, '.'), *fr = dot ? dot + 1 : dig + strlen(dig);
  int dn = dot ? (int)(dot - dig) : (int)strlen(dig);
  if (dn == 1 && dig[0] == '0') dn = 0;                   /* only a 0 placeholder shows a lone zero */
  int seen = 0, di = 0, fseen = 0;
  st = 0;
  for (const char *q = p; q < end;) {
    int n = elem(q);
    if (strchr("0#?", *q)) {
      if (st == 0) {
        int left = ni - seen;                       /* placeholders from here on */
        int emit = seen == 0 && dn > ni ? dn - ni + 1 : 1;
        for (int k = 0; k < emit; k++) {
          int pos = seen == 0 && dn > ni ? dn - k : left;   /* place value, 1 = units */
          if (pos <= dn) {
            put(o, &dig[di++], 1);
          }
          else if (*q == '0') puts_(o, "0");
          else {
            if (*q == '?') puts_(o, " ");
            continue;
          }
          if (comma && pos > 1 && pos % 3 == 1) puts_(o, ",");
        }
        seen++;
      } else if (st == 1) {
        int tail = 1;                               /* '#' hides trailing zeros */
        for (int k = fseen; fr[k]; k++) if (fr[k] != '0') tail = 0;
        if (*q == '0' || !tail) put(o, fr + fseen, 1);
        else if (*q == '?') puts_(o, " ");
        fseen++;
      }
      q += n;
      continue;
    }
    if (*q == '.' && st == 0) {
      if (!ni && dn) put(o, dig, (size_t)dn);
      puts_(o, ".");
      st = 1;
    }
    else if (*q == ',') {
      if (!last) puts_(o, ",");
    }
    else if (st < 2 && (*q == 'E' || *q == 'e') && (q[1] == '+' || q[1] == '-')) {
      puts_(o, "E");
      puts_(o, es);
      q += 2;
      while (q < end && strchr("0#?", *q)) q++;
      st = 2;
      continue;
    } else literal(o, q, n);
    q += n;
  }
}
static const struct {
  const char *n;
  uint32_t c;
} g_colors[] = { { "Black", 0 }, { "Red", 0xFF0000 }, { "Blue", 0x0000FF }, { "Green", 0x00B050 }, { "White", 0xFFFFFF }, { "Yellow", 0xFFFF00 }, { "Magenta", 0xFF00FF }, { "Cyan", 0x00FFFF }, { "黒", 0 }, { "赤", 0xFF0000 }, { "青", 0x0000FF }, { "緑", 0x00B050 } };

void fmt_value(const char *f, Val v, char *out, size_t cap, uint32_t *color) {
  Out o = { out, 0, cap };
  out[0] = 0;
  if (v.t == T_EMPTY) return;
  if (v.t == T_BOOL) {
    puts_(&o, v.u.n ? "TRUE" : "FALSE");
    return;
  }
  if (v.t == T_ERR) {
    puts_(&o, err_name(v.u.e));
    return;
  }
  if (v.t != T_NUM && v.t != T_STR) return;
  if (!*f || !strcasecmp(f, "General") || (v.t == T_NUM && !strcmp(f, "@"))) {
    if (v.t == T_STR) puts_(&o, v.u.s);
    else fmt_general(v.u.n, out, cap);
    return;
  }
  const char *s[4], *e[4];
  int n = 0;
  for (const char *p = f; n < 4; p++) {
    s[n] = p;
    while (*p && *p != ';') p += elem(p);
    e[n++] = p;
    if (!*p) break;
  }
  int k;
  double x = v.t == T_NUM ? v.u.n : 0;
  int neg = x < 0;
  if (v.t == T_STR) {
    k = n == 4 ? 3 : -1;
    if (n < 4) for (int i = 0; i < n; i++) for (const char *p = s[i]; p < e[i]; p += elem(p)) if (*p == '@') k = i;
    if (k < 0) {
      puts_(&o, v.u.s);
      return;
    }
  } else {
    /* conditions such as [>=100] take over from sign-based selection */
    int cond = 0;
    k = -1;
    for (int i = 0; i < n && i < 3; i++) {
      int has = 0, ok = 0;
      for (const char *p = s[i]; p < e[i] && *p == '['; p += elem(p)) if (strchr("<>=", p[1])) {
          has = cond = 1;
          const char *q = p + 1;
          char a = *q++, b = strchr("=>", *q) && *q ? *q++ : 0;
          double lim = strtod(q, NULL);
          ok = a == '<' ? (b == '=' ? x <= lim : b == '>' ? x != lim : x < lim) : a == '>' ? (b == '=' ? x >= lim : x > lim) : x == lim;
        }
      if (k < 0 && (has ? ok : cond)) k = i;
    }
    if (cond) {
      if (k < 0) k = n - 1;
    }
    else {
      k = neg && n > 1 ? 1 : x == 0 && n > 2 ? 2 : 0;
      if (k == 1) neg = 0;
    }
    if (k == 0 && neg && !sec_is_date(s[k], e[k])) { /* a value that rounds to zero loses its sign */
      char t[400];
      Out z = { t, 0, sizeof t };
      const char *p = s[k];
      num_section(&z, p, e[k], -x);
      if (strpbrk(t, "123456789") || !strpbrk(t, "0")) puts_(&o, "-");
    }
    x = fabs(x);
  }
  const char *p = s[k], *end = e[k];
  while (p < end && *p == '[' && !is_elapsed(p, elem(p)) && p[1] != '$') {
    if (color) for (size_t i = 0; i < sizeof g_colors / sizeof g_colors[0]; i++) {
        size_t l = strlen(g_colors[i].n);
        if (!strncasecmp(p + 1, g_colors[i].n, l) && p[1 + l] == ']') *color = g_colors[i].c;
      }
    p += elem(p);
  }
  if (v.t == T_STR) {
    for (int m; p < end; p += m) {
      m = elem(p);
      if (*p == '@') puts_(&o, v.u.s);
      else literal(&o, p, m);
    }
    return;
  }
  const char *g = p;
  while (g < end && strncasecmp(g, "General", 7)) g += elem(g);
  if (g < end) {
    char t[64];
    fmt_general(x, t, sizeof t);
    for (int m; p < end; p += m) {
      if (p == g) {
        puts_(&o, t);
        m = 7;
      }
      else {
        m = elem(p);
        literal(&o, p, m);
      }
    }
  } else if (sec_is_date(p, end)) {
    if (v.u.n < 0 || x > 2958466) {
      out[0] = 0;
      o.n = 0;
      puts_(&o, "########");
    }
    else date_section(&o, p, end, x);
  } else num_section(&o, p, end, x);
}
void fmt_decimals(const char *f, int delta, char out[64]) {
  char src[64];
  size_t k = 0;
  snprintf(src, sizeof src, "%s", *f && strcasecmp(f, "General") ? f : "0");
  if (fmt_is_date(src) || !strcmp(src, "@")) {
    snprintf(out, 64, "%s", src);
    return;
  }
  for (const char *p = src; *p;) {                        /* each section on its own */
    const char *end = p, *last = NULL, *dot = NULL;
    while (*end && *end != ';') {
      if (strchr("0#?", *end)) {
        if (!dot) last = end;
      }
      else if (*end == '.') dot = end;
      end += elem(end);
    }
    for (; p < end;) {
      int n = elem(p);
      if (p == dot) {
        int c = 0;
        while (strchr("0#?", p[1 + c]) && p[1 + c]) c++;
        p += 1 + c;
        c += delta;
        if (c > 0 && k + (size_t)c + 2 < 64) {
          out[k++] = '.';
          while (c-- > 0) out[k++] = '0';
        }
        continue;
      }
      if (k + (size_t)n >= 62) break;
      memcpy(out + k, p, (size_t)n);
      k += (size_t)n;
      if (p == last && !dot && delta > 0) {
        out[k++] = '.';
        out[k++] = '0';
      }
      p += n;
    }
    p = end;
    if (*p == ';') {
      if (k < 62) out[k++] = ';';
      p++;
    }
  }
  out[k] = 0;
}

/* ── reading typed input ─────────────────────────────────────────────── */
static int digits(const char **p, int max, int *n) {
  int v = 0, k = 0;
  while (isdigit((unsigned char)**p) && k < max) {
    v = v * 10 + (**p - '0');
    (*p)++;
    k++;
  }
  *n = k;
  return v;
}
static int valid_date(int y, int m, int d) {
  if (y < 1900 || y > 9999 || m < 1 || m > 12 || d < 1) return 0;
  return d <= (int)(date_serial(y, m + 1, 1) - date_serial(y, m, 1)) || (y == 1900 && m == 2 && d == 29);
}
static int this_year(void) {
  time_t t = time(NULL);
  return localtime(&t)->tm_year + 1900;
}
static int full_year(int y, int n) {
  return n > 2 ? y : y < 30 ? 2000 + y : 1900 + y;
}
static int month_name(const char **p) {
  static const char *const m[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
  static const char *const l[] = { "january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december" };
  for (int i = 0; i < 12; i++) {
    size_t n = strlen(l[i]);
    if (!strncasecmp(*p, l[i], n) && !isalpha((unsigned char)(*p)[n])) {
      *p += n;
      return i + 1;
    }
    if (!strncasecmp(*p, m[i], 3) && !isalpha((unsigned char)(*p)[3])) {
      *p += 3;
      return i + 1;
    }
  }
  return 0;
}
static int scan_date(const char **pp, double *v, char *f) {
  const char *p = *pp;
  int n1, n2, n3, a, b, c, y, m, d;
  static const char Y[] = "年", M[] = "月", D[] = "日";
  static const struct {
    const char *n[2];
    int y;
  } era[] = { { { "R", "令和" }, 2018 }, { { "H", "平成" }, 1988 }, { { "S", "昭和" }, 1925 }, { { "T", "大正" }, 1911 }, { { "M", "明治" }, 1867 } };
  for (int i = 0; i < 10; i++) if (!strncasecmp(p, era[i / 2].n[i & 1], strlen(era[i / 2].n[i & 1]))) {      /* H24.4.1 */
      const char *q = p + strlen(era[i / 2].n[i & 1]);
      int k = !strncmp(q, "元", 3);
      if (k) q += 3;
      y = k ? 1 : digits(&q, 2, &n1);
      int ja = !strncmp(q, Y, 3);
      if ((!k && !n1) || (!ja && *q != '.' && *q != '/')) break;
      char sep = *q;
      q += ja ? 3 : 1;
      m = digits(&q, 2, &n2);
      if (!n2 || (ja ? strncmp(q, M, 3) : *q != sep)) break;
      q += ja ? 3 : 1;
      d = digits(&q, 2, &n3);
      if (!n3 || (ja && strncmp(q, D, 3)) || !valid_date(y + era[i / 2].y, m, d)) break;
      strcpy(f, ja ? "[$-411]ggge\"年\"m\"月\"d\"日\"" : "[$-411]ge.m.d");
      *v = date_serial(y + era[i / 2].y, m, d);
      *pp = q + (ja ? 3 : 0);
      return 1;
    }
  a = digits(&p, 4, &n1);
  if (!n1) {                                              /* Mar 5, 2026 */
    if (!(m = month_name(&p))) return 0;
    while (*p == ' ' || *p == '-') p++;
    d = digits(&p, 4, &n2);
    if (!n2) return 0;
    if (n2 == 4) {
      y = d;
      d = 1;
      strcpy(f, "mmm-yy");
    }
    else {
      const char *q = p;
      while (*q == ',' || *q == ' ' || *q == '-') q++;
      y = digits(&q, 4, &n3);
      if (n3 == 4) {
        p = q;
        strcpy(f, "d-mmm-yy");
      }
      else {
        y = this_year();
        strcpy(f, "d-mmm");
      }
    }
  } else if (!strncmp(p, Y, 3)) {
    p += 3;
    y = full_year(a, n1);
    m = digits(&p, 2, &n2);
    if (!n2 || strncmp(p, M, 3)) return 0;
    p += 3;
    d = digits(&p, 2, &n3);
    if (n3) {
      if (strncmp(p, D, 3)) return 0;
      p += 3;
      strcpy(f, "yyyy\"年\"m\"月\"d\"日\"");
    }
    else {
      d = 1;
      strcpy(f, "yyyy\"年\"m\"月\"");
    }
  } else if (!strncmp(p, M, 3)) {
    p += 3;
    m = a;
    y = this_year();
    d = digits(&p, 2, &n3);
    if (!n3 || strncmp(p, D, 3)) return 0;
    p += 3;
    strcpy(f, "m\"月\"d\"日\"");
  } else if (*p == '/' || *p == '-') {
    char sep = *p++;
    if (isalpha((unsigned char)*p)) {                   /* 5-Mar-2026 */
      d = a;
      if (!(m = month_name(&p))) return 0;
      if (*p == sep) {
        p++;
        y = digits(&p, 4, &n3);
        if (!n3) return 0;
        y = full_year(y, n3);
        strcpy(f, "d-mmm-yy");
      }
      else {
        y = this_year();
        strcpy(f, "d-mmm");
      }
    } else {
      b = digits(&p, 4, &n2);
      if (!n2) return 0;
      if (*p == sep) {
        p++;
        c = digits(&p, 4, &n3);
        if (!n3) return 0;
        if (n1 == 4 || (n3 <= 2 && n1 <= 2 && a > 12)) {
          y = full_year(a, n1);
          m = b;
          d = c;
        }
        else {
          y = full_year(c, n3);
          m = a;
          d = b;
        }
        strcpy(f, "yyyy/m/d");
      } else if (n1 == 4) {
        y = a;
        m = b;
        d = 1;
        strcpy(f, "yyyy/m");
      }
      else if (n2 <= 2) {
        y = this_year();
        m = a;
        d = b;
        strcpy(f, "m/d");
      }
      else {
        y = b;
        m = a;
        d = 1;
        strcpy(f, "yyyy/m");
      }
    }
  } else return 0;
  if (!valid_date(y, m, d)) return 0;
  *v = date_serial(y, m, d);
  *pp = p;
  return 1;
}
static int scan_time(const char **pp, double *v, char *f) {
  const char *p = *pp;
  int n, h = digits(&p, 4, &n), m = 0, sec = 0, has_s = 0;
  double fr = 0;
  if (!n) return 0;
  if (*p == ':') {
    p++;
    m = digits(&p, 2, &n);
    if (!n || m > 59) return 0;
    if (*p == ':') {
      p++;
      sec = digits(&p, 2, &n);
      if (!n || sec > 59) return 0;
      has_s = 1;
      if (*p == '.') {
        char *e;
        fr = strtod(p, &e);
        p = e;
      }
    }
  }
  const char *q = p;
  while (*q == ' ') q++;
  int ap = !strncasecmp(q, "AM", 2) ? 1 : !strncasecmp(q, "PM", 2) ? 2 : 0;
  if (!ap && p == *pp + n && !strchr(*pp, ':')) return 0;
  if (ap) {
    if (h < 1 || h > 12) return 0;
    h = h % 12 + (ap == 2 ? 12 : 0);
    p = q + 2;
  }
  *v = (h * 3600.0 + m * 60 + sec + fr) / 86400;
  strcpy(f, h > 23 ? "[h]:mm:ss" : ap ? (has_s ? "h:mm:ss AM/PM" : "h:mm AM/PM") : has_s ? "h:mm:ss" : "h:mm");
  *pp = p;
  return 1;
}
int parse_input(const char *t, Val *v, char fmt[64]) {
  char f2[64], b[80];
  double d, tm;
  fmt[0] = 0;
  while (*t == ' ') t++;
  size_t n = strlen(t);
  while (n && t[n - 1] == ' ') n--;
  if (!n || n > 63) return 0;
  memcpy(b, t, n);
  b[n] = 0;
  if (!strcasecmp(b, "TRUE") || !strcasecmp(b, "FALSE")) {
    *v = v_bool(tolower((unsigned char)b[0]) == 't');
    return 1;
  }
  if (b[0] == '#') {
    for (int e = 1; e < E_CIRC; e++) if (!strcasecmp(b, err_name(e))) {
        *v = v_err(e);
        return 1;
      }
    return 0;
  }
  const char *p = b;
  /* number with sign, currency, separators, percent */
  int neg = 0, par = 0, pct = 0, comma = 0, bad = 0, dec = -1;
  const char *cur = NULL;
  char num[80];
  int k = 0;
  if (*p == '(' && b[n - 1] == ')') {
    par = 1;
    p++;
    b[n - 1] = 0;
  }
  if (*p == '-') {
    neg = 1;
    p++;
  }
  else if (*p == '+') p++;
  if (*p == '$') {
    cur = "$";
    p++;
  }
  else if (!strncmp(p, "¥", 2)) {
    cur = "¥";
    p += 2;
  }
  else if (!strncmp(p, "￥", 3)) {
    cur = "¥";
    p += 3;
  }
  else if (!strncmp(p, "€", 3)) {
    cur = "€";
    p += 3;
  }
  if (cur && *p == '-') {
    neg = 1;
    p++;
  }
  if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
    const char *st = p;
    for (; *p && !bad; p++) {
      if (isdigit((unsigned char)*p)) {
        num[k++] = *p;
        if (dec >= 0) dec++;
      }
      else if (*p == ',' && dec < 0 && p > st && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && !isdigit((unsigned char)p[4])) comma = 1;
      else if (*p == '.' && dec < 0) {
        num[k++] = '.';
        dec = 0;
      }
      else if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char)p[1]) || ((p[1] == '+' || p[1] == '-') && isdigit((unsigned char)p[2])))) {
        num[k++] = *p++;
        num[k++] = *p;
        while (isdigit((unsigned char)p[1])) num[k++] = *++p;
        strcpy(fmt, "0.00E+00");
      } else if (*p == '%' && !p[1]) pct = 1;
      else bad = 1;
    }
    if (!bad) {
      num[k] = 0;
      d = strtod(num, NULL);
      if (pct) d /= 100;
      if (neg != par) d = -d;
      if (!isfinite(d)) return 0;
      *v = v_num(d);
      if (pct) strcpy(fmt, dec > 0 ? "0.00%" : "0%");
      else if (cur) snprintf(fmt, 64, dec > 0 ? "\"%s\"#,##0.00" : "\"%s\"#,##0", cur);
      else if (comma) strcpy(fmt, dec > 0 ? "#,##0.00" : "#,##0");
      return 1;
    }
  }
  if (neg || cur || par) return 0;
  fmt[0] = 0;
  p = b;
  if (scan_date(&p, &d, fmt)) {
    if (!*p) {
      *v = v_num(d);
      return 1;
    }
    if (*p == ' ' || *p == 'T') {
      while (*p == ' ' || *p == 'T') p++;
      if (scan_time(&p, &tm, f2) && !*p) {
        *v = v_num(d + tm);
        strcpy(fmt, "yyyy/m/d h:mm");
        return 1;
      }
    }
    fmt[0] = 0;
    return 0;
  }
  p = b;
  if (scan_time(&p, &tm, fmt) && !*p) {
    *v = v_num(tm);
    return 1;
  }
  fmt[0] = 0;
  return 0;
}

/* ==== evaluator types =================================================== */
typedef enum { N_NUM, N_STR, N_BOOL, N_ERR, N_REF, N_NAME, N_CALL, N_BIN, N_UN, N_PCT, N_ARRAY, N_MISSING, N_INVOKE, N_TABLE } NodeKind;
enum { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_POW, OP_CAT, OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE, OP_RANGE, OP_UNION };
typedef struct Node {
  NodeKind k;
  int op, n;                 /* operator / function index / argument count */
  int rows, cols;            /* N_ARRAY */
  double num;
  const char *str;           /* string, name, or sheet name of a reference */
  Range g;
  int hash;
  uint8_t abs[4];            /* parts of g that do not move with the cell */
  struct Node **a;
} Node;

typedef struct Env {
  const char *name;
  Val v;
  struct Env *up;
} Env;
typedef struct Lambda {
  int n;
  const char **param;
  Node *body;
  Env *env;
  int dr, dc;
} Lambda;
typedef struct Ctx {
  Book *b;
  Sheet *s;
  int r, c;
  Env *env;
  int depth;
  int dr, dc;
} Ctx;   /* dr, dc: from where the tree was parsed to here */
static Range node_range(const Node *n, int dr, int dc) {
  Range g = n->g;
  if (!n->abs[0]) g.r0 += dr;
  if (!n->abs[1]) g.c0 += dc;
  if (!n->abs[2]) g.r1 += dr;
  if (!n->abs[3]) g.c1 += dc;
  return g;
}

/* sig: one letter per argument, the last one repeats.
 *   s scalar: references and arrays are mapped element by element
 *   e like s, but errors are passed to the function instead of returned
 *   a anything as it is (reference, array, value) */
typedef Val (*FnImpl)(Ctx *x, Val *a, int n);
typedef Val (*FnLazy)(Ctx *x, Node *call);
typedef struct Func {
  const char *name;
  int min, max;
  const char *sig;
  FnImpl fn;
  FnLazy lazy;
  int vol;
  const char *help;
} Func;
extern const Func g_funcs[];
extern const int g_nfuncs;

extern int g_abort;            /* a dependency has to be calculated first */
Val eval(Ctx *x, const Node *n);
Val cell_value(Ctx *x, Sheet *s, int r, int c);
Val deref(Ctx *x, Val v);      /* one-cell reference -> its value; larger -> array */
Val scalar(Ctx *x, Val v);     /* first element of anything */
Val to_num(Val v);             /* T_NUM or T_ERR */
Val to_str(Val v);             /* T_STR or T_ERR */
int to_bool(Val v, int *out);  /* 0 or an error code */
Val arr_new(int rows, int cols);
void val_dims(Val v, int *rows, int *cols);
Val val_at(Ctx *x, Val v, int r, int c);     /* element, broadcasting single rows/columns */
Val lambda_call(Ctx *x, Val f, Val *a, int n);
Val binop(Ctx *x, int op, Val a, Val b);
Val ref_val(Sheet *s, Range g);
Range ref_clip(const Ref *r);  /* limited to the used range */

/* ==== formulas: lexer, parser, evaluation, recalculation ================ */
/* ── lexer ───────────────────────────────────────────────────────────── */
void col_name(int c, char out[8]) {
  char t[8];
  int n = 0;
  for (c++; c > 0 && n < 7; c = (c - 1) / 26) t[n++] = (char)('A' + (c - 1) % 26);
  for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
  out[n] = 0;
}
static int is_id(int c) {
  return isalnum(c) || c == '_' || c == '.' || c >= 0x80 || c == '\\' || c == '?';
}
/* [$]COL → column, or -1 */
static int scan_col(const char *s, int *p, uint8_t *abs) {
  int i = *p, c = 0, n = 0;
  *abs = s[i] == '$';
  if (*abs) i++;
  while (isalpha((unsigned char)s[i]) && n < 4) {
    c = c * 26 + (toupper((unsigned char)s[i]) - 'A' + 1);
    i++;
    n++;
  }
  if (!n || n > 3 || c > MAX_COLS) return -1;
  *p = i;
  return c - 1;
}
static int scan_row(const char *s, int *p, uint8_t *abs) {
  int i = *p, r = 0, n = 0;
  *abs = s[i] == '$';
  if (*abs) i++;
  if (s[i] == '0') return -1;
  while (isdigit((unsigned char)s[i]) && n < 8) {
    r = r * 10 + (s[i] - '0');
    i++;
    n++;
  }
  if (!n || r > MAX_ROWS) return -1;
  *p = i;
  return r - 1;
}
static int swap_int(int *a, int *b) {
  if (*a <= *b) return 0;
  int t = *a;
  *a = *b;
  *b = t;
  return 1;
}
/* A1, A1:B2, A:B, 1:2 at s+p */
static int scan_ref(const char *s, int p, Tok *t) {
  int i = p, j;
  uint8_t ac, ar, bc, br, x;
  int c = scan_col(s, &i, &ac);
  if (c >= 0) {
    int r = scan_row(s, &i, &ar);
    if (r >= 0) {
      if (is_id((unsigned char)s[i]) || s[i] == '(' || s[i] == '!') return 0;
      t->kind = 1;
      t->g = mk_range(r, c, r, c);
      t->abs[0] = t->abs[2] = ar;
      t->abs[1] = t->abs[3] = ac;
      if (s[i] == ':') {
        j = i + 1;
        int c2 = scan_col(s, &j, &bc), r2 = c2 >= 0 ? scan_row(s, &j, &br) : -1;
        if (r2 >= 0 && !is_id((unsigned char)s[j]) && s[j] != '(' && s[j] != '!') {
          t->kind = 2;
          t->g.r1 = r2;
          t->g.c1 = c2;
          t->abs[2] = br;
          t->abs[3] = bc;
          if (swap_int(&t->g.r0, &t->g.r1)) {
            x = t->abs[0];
            t->abs[0] = t->abs[2];
            t->abs[2] = x;
          }
          if (swap_int(&t->g.c0, &t->g.c1)) {
            x = t->abs[1];
            t->abs[1] = t->abs[3];
            t->abs[3] = x;
          }
          i = j;
        }
      }
      return i;
    }
    if (s[i] == ':') {
      j = i + 1;
      int c2 = scan_col(s, &j, &bc);
      if (c2 >= 0 && !is_id((unsigned char)s[j]) && s[j] != '(' && s[j] != '!') {
        t->kind = 3;
        t->g = mk_range(0, c, MAX_ROWS - 1, c2);
        t->abs[0] = t->abs[2] = 1;
        t->abs[1] = ac;
        t->abs[3] = bc;
        swap_int(&t->g.c0, &t->g.c1);
        return j;
      }
    }
    return 0;
  }
  i = p;
  int r = scan_row(s, &i, &ar);
  if (r >= 0 && s[i] == ':') {
    j = i + 1;
    int r2 = scan_row(s, &j, &br);
    if (r2 >= 0 && !is_id((unsigned char)s[j])) {
      t->kind = 4;
      t->g = mk_range(r, 0, r2, MAX_COLS - 1);
      t->abs[1] = t->abs[3] = 1;
      t->abs[0] = ar;
      t->abs[2] = br;
      swap_int(&t->g.r0, &t->g.r1);
      return j;
    }
  }
  return 0;
}
int lex(const char *s, int p, Tok *t) {
  memset(t, 0, sizeof *t);
  t->pos = p;
  unsigned char c = (unsigned char)s[p];
  int i = p, e;
#define DONE(kind_, end) do { t->k = (kind_); i = (end); t->len = i - p; return i; } while (0)
  if (!c) DONE(TK_END, p);
  if (isspace(c)) {
    while (isspace((unsigned char)s[i])) i++;
    DONE(TK_SPACE, i);
  }
  if (c == '"') {
    for (i++; s[i]; i++) if (s[i] == '"') {
        if (s[i + 1] == '"') i++;
        else break;
      }
    if (!s[i]) DONE(TK_BAD, i);
    DONE(TK_STR, i + 1);
  }
  /* sheet prefix */
  int sh = 0;
  if (c == '\'') {
    for (i++; s[i]; i++) if (s[i] == '\'') {
        if (s[i + 1] == '\'') i++;
        else break;
      }
    if (!s[i] || s[i + 1] != '!') DONE(TK_BAD, s[i] ? i + 1 : i);
    sh = i + 2 - p;
  } else if (is_id(c) && !isdigit(c)) {
    while (is_id((unsigned char)s[i])) i++;
    if (s[i] == '!') sh = i + 1 - p;
  }
  if ((e = scan_ref(s, p + sh, t))) {
    t->sheet_len = sh;
    if (s[e] == '#' && t->kind == 1) {
      t->hash = 1;
      e++;
    }
    DONE(TK_REF, e);
  }
  if (sh) {
    if (!strncmp(s + p + sh, "#REF!", 5)) DONE(TK_ERR, p + sh + 5);
    DONE(TK_BAD, p + sh);
  }
  if (isdigit(c) || (c == '.' && isdigit((unsigned char)s[p + 1]))) {
    i = p;
    while (isdigit((unsigned char)s[i])) i++;
    if (s[i] == '.') {
      i++;
      while (isdigit((unsigned char)s[i])) i++;
    }
    if ((s[i] == 'e' || s[i] == 'E') && (isdigit((unsigned char)s[i + 1]) ||
                                         ((s[i + 1] == '+' || s[i + 1] == '-') && isdigit((unsigned char)s[i + 2])))) {
      i += 2;
      while (isdigit((unsigned char)s[i])) i++;
    }
    DONE(TK_NUM, i);
  }
  if (is_id(c)) {
    i = p;
    while (is_id((unsigned char)s[i])) i++;
    if (s[i] != '[') DONE(s[i] == '(' ? TK_FUNC : TK_NAME, i);
  }
  if (is_id(c) || c == '[') {        /* Table1[...], [@Column] */
    int depth = 0;
    for (; s[i]; i++) {
      if (s[i] == '\'' && s[i + 1]) i++;
      else if (s[i] == '[') depth++;
      else if (s[i] == ']' && !--depth) DONE(TK_TABLE, i + 1);
    }
    DONE(TK_BAD, i);
  }
  if (c == '#') {
    for (e = 1; e < E_COUNT; e++) {
      size_t n = strlen(err_name(e));
      if (!strncmp(s + p, err_name(e), n)) DONE(TK_ERR, p + (int)n);
    }
    DONE(TK_BAD, p + 1);
  }
  switch (c) {
  case '(':
    DONE(TK_LP, p + 1);
  case ')':
    DONE(TK_RP, p + 1);
  case ',':
    DONE(TK_COMMA, p + 1);
  case ';':
    DONE(TK_SEMI, p + 1);
  case '{':
    DONE(TK_LB, p + 1);
  case '}':
    DONE(TK_RB, p + 1);
  case '<':
    DONE(TK_OP, s[p + 1] == '=' || s[p + 1] == '>' ? p + 2 : p + 1);
  case '>':
    DONE(TK_OP, s[p + 1] == '=' ? p + 2 : p + 1);
  case '+':
  case '-':
  case '*':
  case '/':
  case '^':
  case '&':
  case '=':
  case '%':
  case '@':
  case ':':
    DONE(TK_OP, p + 1);
  }
  DONE(TK_BAD, p + 1);
#undef DONE
}
Sheet *tok_sheet(const Book *b, const char *f, const Tok *t) {
  char n[128];
  const char *p = f + t->pos;
  int len = t->sheet_len - 1, k = 0;
  if (*p == '\'') {
    p++;
    len -= 2;
  }
  for (int i = 0; i < len && k < 127; i++) {
    n[k++] = p[i];
    if (p[i] == '\'') i++;
  }
  return book_sheet_named(b, n, (size_t)k);
}
void sheet_quote(const char *name, char *o, size_t cap) {
  int plain = !isdigit((unsigned char)name[0]);
  Tok t;
  for (const char *p = name; *p; p++) if (!is_id((unsigned char)*p) || *p == '?' || *p == '\\') plain = 0;
  if (plain) {
    lex(name, 0, &t);
    plain = t.k == TK_NAME;
  }
  if (plain) {
    snprintf(o, cap, "%s", name);
    return;
  }
  size_t k = 0;
  o[k++] = '\'';
  for (const char *p = name; *p && k + 4 < cap; p++) {
    o[k++] = *p;
    if (*p == '\'') o[k++] = '\'';
  }
  o[k++] = '\'';
  o[k] = 0;
}
int ref_text(char *o, size_t cap, Range g, const uint8_t a[4], int kind) {
  static const uint8_t none[4];
  char c0[8], c1[8];
  if (!a) a = none;
  col_name(g.c0, c0);
  col_name(g.c1, c1);
#define D(i) (a[i] ? "$" : "")
  if (kind == 1) return snprintf(o, cap, "%s%s%s%d", D(1), c0, D(0), g.r0 + 1);
  if (kind == 3) return snprintf(o, cap, "%s%s:%s%s", D(1), c0, D(3), c1);
  if (kind == 4) return snprintf(o, cap, "%s%d:%s%d", D(0), g.r0 + 1, D(2), g.r1 + 1);
  return snprintf(o, cap, "%s%s%s%d:%s%s%s%d", D(1), c0, D(0), g.r0 + 1, D(3), c1, D(2), g.r1 + 1);
}
int parse_ref(const char *s, Range *g) {
  Tok t;
  memset(&t, 0, sizeof t);
  int e = scan_ref(s, 0, &t);
  if (!e || s[e]) return 0;
  *g = t.g;
  return t.kind;
}

/* ── rewriting references inside formula text ────────────────────────── */
static void put_ref(Buf *o, const char *f, const Tok *t, Range g) {
  char r[64];
  buf_add(o, f + t->pos, (size_t)t->sheet_len);
  if (g.r0 < 0 || g.c0 < 0 || g.r1 >= MAX_ROWS || g.c1 >= MAX_COLS) {
    buf_str(o, "#REF!");
    return;
  }
  ref_text(r, sizeof r, g, t->abs, t->kind);
  buf_str(o, r);
  if (t->hash) buf_str(o, "#");
}
char *formula_shift(const char *f, int dr, int dc) {
  Buf o = { 0 };
  Tok t;
  buf_str(&o, "");
  for (int p = 0, n; n = lex(f, p, &t), t.k != TK_END; p = n) {
    if (t.k != TK_REF) {
      buf_add(&o, f + t.pos, (size_t)t.len);
      continue;
    }
    Range g = t.g;
    if (t.kind != 3) {
      if (!t.abs[0]) g.r0 += dr;
      if (!t.abs[2]) g.r1 += dr;
    }
    if (t.kind != 4) {
      if (!t.abs[1]) g.c0 += dc;
      if (!t.abs[3]) g.c1 += dc;
    }
    if (g.r0 > g.r1) {
      int x = g.r0;
      g.r0 = g.r1;
      g.r1 = x;
      uint8_t y = t.abs[0];
      t.abs[0] = t.abs[2];
      t.abs[2] = y;
    }
    if (g.c0 > g.c1) {
      int x = g.c0;
      g.c0 = g.c1;
      g.c1 = x;
      uint8_t y = t.abs[1];
      t.abs[1] = t.abs[3];
      t.abs[3] = y;
    }
    put_ref(&o, f, &t, g);
  }
  return o.p;
}
int idx_adjust(int *a, int *b, int at, int n);
char *formula_adjust(const char *f, const Sheet *home, const Sheet *target, int is_row, int at, int n) {
  Buf o = { 0 };
  Tok t;
  int changed = 0;
  for (int p = 0, nx; nx = lex(f, p, &t), t.k != TK_END; p = nx) {
    if (t.k == TK_REF && t.kind != (is_row ? 3 : 4) && (t.sheet_len ? tok_sheet(home->b, f, &t) : home) == target) {
      Range g = t.g;
      int ok = is_row ? idx_adjust(&g.r0, &g.r1, at, n) : idx_adjust(&g.c0, &g.c1, at, n);
      if (!ok) g.r0 = -1;
      if (memcmp(&g, &t.g, sizeof g)) {
        put_ref(&o, f, &t, g);
        changed = 1;
        continue;
      }
    }
    buf_add(&o, f + t.pos, (size_t)t.len);
  }
  if (!changed) {
    free(o.p);
    return NULL;
  }
  return o.p;
}
char *formula_rename_sheet(const char *f, const char *from, const char *to) {
  Buf o = { 0 };
  Tok t;
  char qf[160], qt[160];
  int changed = 0;
  if (!strchr(f, '!')) return NULL;
  sheet_quote(from, qf, sizeof qf);
  sheet_quote(to, qt, sizeof qt);
  size_t nf = strlen(from), nq = strlen(qf);
  for (int p = 0, n; n = lex(f, p, &t), t.k != TK_END; p = n) {
    const char *s = f + t.pos;
    size_t sl = (size_t)t.sheet_len;
    if (t.k == TK_REF && sl && ((sl == nf + 1 && !strncmp(s, from, nf)) || (sl == nq + 1 && !strncmp(s, qf, nq)))) {
      buf_str(&o, qt);
      buf_str(&o, "!");
      buf_add(&o, s + sl, (size_t)t.len - sl);
      changed = 1;
    } else buf_add(&o, s, (size_t)t.len);
  }
  if (!changed) {
    free(o.p);
    return NULL;
  }
  return o.p;
}

/* ── parser ──────────────────────────────────────────────────────────── */
typedef struct Block {
  struct Block *next;
  size_t used, cap;
} Block;
typedef struct Ast {
  Node *root;
  Block *mem;
  int vol;
} Ast;
typedef struct Parser {
  const char *f;
  int next;
  Tok t;
  Ast *a;
  const char *err;
  int depth;
} Parser;

static void *pa(Parser *p, size_t n) {
  n = (n + 15) & ~(size_t)15;
  Block *b = p->a->mem;
  if (!b || b->used + n > b->cap) {
    size_t cap = n > 960 ? n : 960;
    b = xmalloc(sizeof(Block) + 16 + cap);
    b->next = p->a->mem;
    b->used = 0;
    b->cap = cap;
    p->a->mem = b;
  }
  char *r = (char *)(b + 1) + b->used;
  r += (16 - ((uintptr_t)(b + 1) & 15)) & 15;
  b->used += n;
  memset(r, 0, n);
  return r;
}
void ast_free(Ast *a) {
  if (!a) return;
  for (Block *b = a->mem, *n; b; b = n) {
    n = b->next;
    free(b);
  }
  free(a);
}
static char *pstr(Parser *p, const char *s, size_t n) {
  char *r = pa(p, n + 1);
  memcpy(r, s, n);
  return r;
}
static Node *node(Parser *p, NodeKind k) {
  Node *n = pa(p, sizeof *n);
  n->k = k;
  return n;
}
static void adv(Parser *p) {
  do p->next = lex(p->f, p->next, &p->t);
  while (p->t.k == TK_SPACE);
}
static Node *fail(Parser *p, const char *e) {
  if (!p->err) p->err = e;
  return node(p, N_ERR);
}
static int is_op(Parser *p, const char *o) {
  return p->t.k == TK_OP && p->t.len == (int)strlen(o) && !strncmp(p->f + p->t.pos, o, (size_t)p->t.len);
}
static Node *expr(Parser *p, int prec);

static Node *push_arg(Parser *p, Node *n, Node *a, int *cap) {
  if (n->n == *cap) {
    *cap = *cap ? *cap * 2 : 4;
    Node **v = pa(p, sizeof(Node *) * (size_t)*cap);
    if (n->n) memcpy(v, n->a, sizeof(Node *) * (size_t)n->n);
    n->a = v;
  }
  n->a[n->n++] = a;
  return n;
}
static void args(Parser *p, Node *n) {
  int cap = 0;
  adv(p);
  if (p->t.k == TK_RP) {
    adv(p);
    return;
  }
  for (;;) {
    push_arg(p, n, p->t.k == TK_COMMA || p->t.k == TK_RP ? node(p, N_MISSING) : expr(p, 0), &cap);
    if (p->err) return;
    if (p->t.k == TK_COMMA) {
      adv(p);
      continue;
    }
    if (p->t.k == TK_RP) {
      adv(p);
      return;
    }
    fail(p, "missing )");
    return;
  }
}
static Node *primary(Parser *p) {
  Tok t = p->t;
  const char *s = p->f + t.pos;
  Node *n;
  char buf[64];
  switch (t.k) {
  case TK_NUM:
    n = node(p, N_NUM);
    snprintf(buf, sizeof buf, "%.*s", t.len, s);
    n->num = strtod(buf, NULL);
    adv(p);
    return n;
  case TK_STR: {
    n = node(p, N_STR);
    char *o = pa(p, (size_t)t.len);
    int k = 0;
    for (int i = 1; i < t.len - 1; i++) {
      o[k++] = s[i];
      if (s[i] == '"') i++;
    }
    n->str = o;
    adv(p);
    return n;
  }
  case TK_ERR:
    n = node(p, N_ERR);
    n->op = E_REF;
    for (int e = 1; e < E_COUNT; e++) if (!strncmp(s, err_name(e), strlen(err_name(e)))) n->op = e;
    adv(p);
    return n;
  case TK_REF:
    n = node(p, N_REF);
    n->g = t.g;
    n->hash = t.hash;
    memcpy(n->abs, t.abs, 4);
    if (t.kind == 3) n->abs[0] = n->abs[2] = 1;
    if (t.kind == 4) n->abs[1] = n->abs[3] = 1;
    if (t.sheet_len) {
      const char *q = s;
      int len = t.sheet_len - 1, k = 0;
      if (*q == '\'') {
        q++;
        len -= 2;
      }
      char *o = pa(p, (size_t)len + 1);
      for (int i = 0; i < len; i++) {
        o[k++] = q[i];
        if (q[i] == '\'') i++;
      }
      n->str = o;
    }
    adv(p);
    return n;
  case TK_NAME:
    if (t.len == 4 && !strncasecmp(s, "TRUE", 4)) {
      n = node(p, N_BOOL);
      n->num = 1;
    }
    else if (t.len == 5 && !strncasecmp(s, "FALSE", 5)) n = node(p, N_BOOL);
    else {
      n = node(p, N_NAME);
      n->str = pstr(p, s, (size_t)t.len);
    }
    adv(p);
    return n;
  case TK_TABLE:
    n = node(p, N_TABLE);
    n->str = pstr(p, s, (size_t)t.len);
    adv(p);
    return n;
  case TK_FUNC: {
    int id = func_find(s, (size_t)t.len);
    adv(p);
    if (id >= 0) {
      n = node(p, N_CALL);
      n->op = id;
      args(p, n);
      if (!p->err && (n->n < g_funcs[id].min || (g_funcs[id].max >= 0 && n->n > g_funcs[id].max)))
        return fail(p, n->n < g_funcs[id].min ? "too few arguments" : "too many arguments");
      if (g_funcs[id].vol) p->a->vol = 1;
    } else {                       /* a LET variable or defined name holding a LAMBDA */
      n = node(p, N_INVOKE);
      Node *f = node(p, N_NAME);
      f->str = pstr(p, s, (size_t)t.len);
      args(p, n);
      Node **v = pa(p, sizeof(Node *) * (size_t)(n->n + 1));
      v[0] = f;
      if (n->n) memcpy(v + 1, n->a, sizeof(Node *) * (size_t)n->n);
      n->a = v;
      n->n++;
    }
    return n;
  }
  case TK_LP: {
    adv(p);
    n = expr(p, 0);
    int cap = 0;
    if (p->t.k == TK_COMMA) {      /* (A1,B2) union */
      Node *u = node(p, N_BIN);
      u->op = OP_UNION;
      push_arg(p, u, n, &cap);
      while (p->t.k == TK_COMMA) {
        adv(p);
        push_arg(p, u, expr(p, 0), &cap);
      }
      n = u;
    }
    if (p->t.k != TK_RP) return fail(p, "missing )");
    adv(p);
    return n;
  }
  case TK_LB: {
    n = node(p, N_ARRAY);
    int cap = 0, cols = 0;
    n->rows = 1;
    adv(p);
    for (;;) {
      int neg = 0;
      if (is_op(p, "-")) {
        neg = 1;
        adv(p);
      }
      else if (is_op(p, "+")) adv(p);
      Node *e = primary(p);
      if (e->k > N_ERR) return fail(p, "bad array constant");
      if (neg) e->num = -e->num;
      push_arg(p, n, e, &cap);
      cols++;
      if (p->t.k == TK_COMMA) {
        adv(p);
        continue;
      }
      if (n->cols && n->cols != cols) return fail(p, "array rows differ in length");
      n->cols = cols;
      cols = 0;
      if (p->t.k == TK_SEMI) {
        n->rows++;
        adv(p);
        continue;
      }
      if (p->t.k == TK_RB) {
        adv(p);
        return n;
      }
      return fail(p, "missing }");
    }
  }
  case TK_END:
    return fail(p, "unexpected end");
  default:
    return fail(p, "unexpected character");
  }
}
static Node *postfix(Parser *p) {
  Node *n = primary(p);
  for (;;) {
    if (p->err) return n;
    if (p->t.k == TK_LP && (n->k == N_CALL || n->k == N_INVOKE)) {      /* LAMBDA(x,x+1)(2) */
      Node *c = node(p, N_INVOKE);
      args(p, c);
      Node **v = pa(p, sizeof(Node *) * (size_t)(c->n + 1));
      v[0] = n;
      if (c->n) memcpy(v + 1, c->a, sizeof(Node *) * (size_t)c->n);
      c->a = v;
      c->n++;
      n = c;
    } else if (is_op(p, ":")) {
      Node *b = node(p, N_BIN);
      b->op = OP_RANGE;
      int cap = 0;
      adv(p);
      push_arg(p, b, n, &cap);
      push_arg(p, b, primary(p), &cap);
      n = b;
    } else return n;
  }
}
static Node *unary(Parser *p) {
  if (++p->depth > 400) return fail(p, "nested too deeply");
  Node *n;
  if (is_op(p, "-") || is_op(p, "+") || is_op(p, "@")) {
    char o = p->f[p->t.pos];
    adv(p);
    Node *a = unary(p);
    int cap = 0;
    n = o == '+' ? a : push_arg(p, node(p, N_UN), a, &cap);
    if (o == '@') n->op = 1;
  } else {
    n = postfix(p);
    while (is_op(p, "%")) {
      int cap = 0;
      n = push_arg(p, node(p, N_PCT), n, &cap);
      adv(p);
    }
  }
  p->depth--;
  return n;
}
static Node *expr(Parser *p, int prec) {
  static const struct {
    const char *s;
    int op, prec;
  } ops[] = {
    { "=", OP_EQ, 1 }, { "<>", OP_NE, 1 }, { "<=", OP_LE, 1 }, { ">=", OP_GE, 1 }, { "<", OP_LT, 1 }, { ">", OP_GT, 1 },
    { "&", OP_CAT, 2 }, { "+", OP_ADD, 3 }, { "-", OP_SUB, 3 }, { "*", OP_MUL, 4 }, { "/", OP_DIV, 4 }, { "^", OP_POW, 5 }
  };
  Node *l = unary(p);
  while (!p->err && p->t.k == TK_OP) {
    size_t i;
    for (i = 0; i < sizeof ops / sizeof ops[0]; i++) if (is_op(p, ops[i].s)) break;
    if (i == sizeof ops / sizeof ops[0] || ops[i].prec <= prec) break;
    adv(p);
    Node *b = node(p, N_BIN);
    int cap = 0;
    b->op = ops[i].op;
    push_arg(p, b, l, &cap);
    push_arg(p, b, expr(p, ops[i].prec), &cap);
    l = b;
  }
  return l;
}
static Ast *parse(const char *f, const char **err) {
  Parser p = { 0 };
  p.f = f;
  p.a = xcalloc(1, sizeof(Ast));
  adv(&p);
  p.a->root = expr(&p, 0);
  if (!p.err && p.t.k != TK_END) fail(&p, "unexpected character");
  if (p.err) {
    Node *n = node(&p, N_ERR);
    n->op = E_NAME;
    p.a->root = n;
  }
  if (err) *err = p.err;
  return p.a;
}
const char *formula_check(const char *f) {
  const char *e;
  ast_free(parse(f, &e));
  return e;
}

/* ── evaluator ───────────────────────────────────────────────────────── */
int g_abort;
static Cell *g_need;
static Sheet *g_need_s;   /* what the aborted evaluation is waiting for */
static int g_depth;
static void calc_cell(Book *b, Sheet *s, Cell *c);

Val arr_new(int rows, int cols) {
  Val v;
  if (rows < 1 || cols < 1 || (double)rows * cols > 2e7) return v_err(E_CALC);
  v.t = T_ARR;
  v.u.a = ar_alloc(sizeof(Arr));
  v.u.a->rows = rows;
  v.u.a->cols = cols;
  v.u.a->v = ar_alloc(sizeof(Val) * (size_t)rows * (size_t)cols);
  memset(v.u.a->v, 0, sizeof(Val) * (size_t)rows * (size_t)cols);
  return v;
}
Val ref_val(Sheet *s, Range g) {
  Val v;
  v.t = T_REF;
  v.u.r = ar_alloc(sizeof(Ref));
  v.u.r->s = s;
  v.u.r->g = g;
  return v;
}
Range ref_clip(const Ref *r) {
  Range g = r->g;
  if (g.r1 > r->s->maxr) g.r1 = r->s->maxr;
  if (g.c1 > r->s->maxc) g.c1 = r->s->maxc;
  return g;
}
Val cell_value(Ctx *x, Sheet *s, int r, int c) {
  Cell *k = cell_get(s, r, c);
  if (!k) return v_empty();
  if (k->state != CS_CLEAN && cell_fml(k)) {
    if (k->state == CS_BUSY) return v_err(E_CIRC);
    if (g_depth >= 40) {           /* let the driver do it first: long chains must not eat the C stack */
      if (!g_abort) {
        g_abort = 1;
        g_need = k;
        g_need_s = s;
      }
      return v_err(E_CIRC);
    }
    calc_cell(x->b, s, k);
    if (g_abort) return v_err(E_CIRC);
  }
  return k->v;
}
void val_dims(Val v, int *r, int *c) {
  *r = *c = 1;
  if (v.t == T_ARR) {
    *r = v.u.a->rows;
    *c = v.u.a->cols;
  }
  else if (v.t == T_REF) {
    *r = v.u.r->g.r1 - v.u.r->g.r0 + 1;
    *c = v.u.r->g.c1 - v.u.r->g.c0 + 1;
  }
}
Val val_at(Ctx *x, Val v, int r, int c) {
  int R, C;
  if (v.t != T_ARR && v.t != T_REF) return v;
  val_dims(v, &R, &C);
  if (R == 1) r = 0;
  if (C == 1) c = 0;
  if (r >= R || c >= C) return v_err(E_NA);
  if (v.t == T_ARR) return v.u.a->v[r * C + c];
  return cell_value(x, v.u.r->s, v.u.r->g.r0 + r, v.u.r->g.c0 + c);
}
Val deref(Ctx *x, Val v) {
  if (v.t != T_REF) return v;
  Ref *f = v.u.r;
  if (f->g.r0 == f->g.r1 && f->g.c0 == f->g.c1) return cell_value(x, f->s, f->g.r0, f->g.c0);
  Range u = ref_clip(f), g = f->g;
  /* whole columns and rows end where the data ends */
  if (g.r1 == MAX_ROWS - 1) g.r1 = u.r1 < g.r0 ? g.r0 : u.r1;
  if (g.c1 == MAX_COLS - 1) g.c1 = u.c1 < g.c0 ? g.c0 : u.c1;
  int R = g.r1 - g.r0 + 1, C = g.c1 - g.c0 + 1;
  Val a = arr_new(R, C);
  if (a.t != T_ARR) return a;
  for (int r = g.r0; r <= u.r1; r++) for (int c = g.c0; c <= u.c1; c++) {
      a.u.a->v[(r - g.r0) * C + (c - g.c0)] = cell_value(x, f->s, r, c);
      if (g_abort) return v_err(E_CIRC);
    }
  return a;
}
Val scalar(Ctx *x, Val v) {
  if (v.t == T_ARR || v.t == T_REF) v = val_at(x, v, 0, 0);
  if (v.t == T_FN) return v_err(E_CALC);
  return v;
}
Val to_num(Val v) {
  switch (v.t) {
  case T_NUM:
  case T_ERR:
    return v;
  case T_BOOL:
    return v_num(v.u.n);
  case T_EMPTY:
    return v_num(0);
  case T_STR: {
    Val o;
    char f[64];
    if (parse_input(v.u.s, &o, f) && o.t == T_NUM) return o;
    return v_err(E_VALUE);
  }
  }
  return v_err(E_VALUE);
}
Val to_str(Val v) {
  char t[64];
  switch (v.t) {
  case T_STR:
  case T_ERR:
    return v;
  case T_BOOL:
    return v_str(v.u.n ? "TRUE" : "FALSE");
  case T_EMPTY:
    return v_str("");
  case T_NUM:
    fmt_edit(v.u.n, t, sizeof t);
    return v_str(ar_strn(t, strlen(t)));
  }
  return v_err(E_VALUE);
}
int to_bool(Val v, int *o) {
  if (v.t == T_ERR) return v.u.e;
  if (v.t == T_STR) {
    if (str_ieq(v.u.s, "TRUE")) {
      *o = 1;
      return 0;
    }
    if (str_ieq(v.u.s, "FALSE")) {
      *o = 0;
      return 0;
    }
    return E_VALUE;
  }
  if (v.t > T_ERR) return E_VALUE;
  *o = v.u.n != 0;
  return 0;
}
static Val bin1(int op, Val a, Val b) {
  if (a.t == T_ERR) return a;
  if (b.t == T_ERR) return b;
  if (a.t > T_ERR || b.t > T_ERR) return v_err(E_VALUE);
  if (op >= OP_EQ) {
    int c = val_cmp(a, b);
    switch (op) {
    case OP_EQ:
      return v_bool(c == 0);
    case OP_NE:
      return v_bool(c != 0);
    case OP_LT:
      return v_bool(c < 0);
    case OP_GT:
      return v_bool(c > 0);
    case OP_LE:
      return v_bool(c <= 0);
    default:
      return v_bool(c >= 0);
    }
  }
  if (op == OP_CAT) {
    a = to_str(a);
    b = to_str(b);
    size_t n = strlen(a.u.s), m = strlen(b.u.s);
    if (n + m > 32767) return v_err(E_VALUE);
    char *p = ar_alloc(n + m + 1);
    memcpy(p, a.u.s, n);
    memcpy(p + n, b.u.s, m + 1);
    return v_str(p);
  }
  a = to_num(a);
  b = to_num(b);
  if (a.t == T_ERR) return a;
  if (b.t == T_ERR) return b;
  double x = a.u.n, y = b.u.n, r;
  switch (op) {
  case OP_ADD:
  case OP_SUB:
    r = op == OP_ADD ? x + y : x - y;
    /* results lost in the last bits count as zero: =0.1+0.2-0.3 */
    if (r != 0 && fabs(r) < 1e-15 * (fabs(x) > fabs(y) ? fabs(x) : fabs(y))) r = 0;
    break;
  case OP_MUL:
    r = x * y;
    break;
  case OP_DIV:
    if (y == 0) return v_err(E_DIV0);
    r = x / y;
    break;
  default:
    if (x == 0 && y == 0) return v_err(E_NUM);
    if (x == 0 && y < 0) return v_err(E_DIV0);
    r = pow(x, y);
  }
  return isfinite(r) ? v_num(r) : v_err(E_NUM);
}
Val binop(Ctx *x, int op, Val a, Val b) {
  a = deref(x, a);
  b = deref(x, b);
  if (g_abort) return v_err(E_CIRC);
  if (a.t != T_ARR && b.t != T_ARR) return bin1(op, a, b);
  int r0, c0, r1, c1;
  val_dims(a, &r0, &c0);
  val_dims(b, &r1, &c1);
  int R = r0 > r1 ? r0 : r1, C = c0 > c1 ? c0 : c1;
  Val o = arr_new(R, C);
  if (o.t != T_ARR) return o;
  for (int r = 0; r < R; r++) for (int c = 0; c < C; c++)
      o.u.a->v[r * C + c] = bin1(op, val_at(x, a, r, c), val_at(x, b, r, c));
  return o;
}
Val lambda_call(Ctx *x, Val f, Val *a, int n) {
  if (f.t == T_ERR) return f;
  if (f.t != T_FN) return v_err(E_VALUE);
  Lambda *l = f.u.f;
  if (n > l->n) return v_err(E_VALUE);
  if (++x->depth > 200) {
    x->depth--;
    return v_err(E_NUM);
  }
  Env *save = x->env, *e = l->env;
  for (int i = 0; i < l->n; i++) {
    Env *k = ar_alloc(sizeof *k);
    k->name = l->param[i];
    k->v = i < n ? a[i] : v_empty();
    k->up = e;
    e = k;
  }
  int dr = x->dr, dc = x->dc;
  x->env = e;
  x->dr = l->dr;
  x->dc = l->dc;
  Val r = eval(x, l->body);
  x->env = save;
  x->dr = dr;
  x->dc = dc;
  x->depth--;
  return r;
}
static int table_ref(Book *b, Sheet *home, int r, int c, const char *f, Sheet **on, Range *g);
static Val eval_name(Ctx *x, const char *name) {
  for (Env *e = x->env; e; e = e->up) if (str_ieq(e->name, name)) return e->v;
  int i = 0;
  while (i < x->b->nname && !str_ieq(x->b->names[i].name, name)) i++;
  if (i == x->b->nname) {
    Sheet *on;
    Range g;
    int e = table_ref(x->b, x->s, x->r, x->c, name, &on, &g);
    return e ? v_err(E_NAME) : ref_val(on, g);
  }
  if (x->depth > 50) return v_err(E_CIRC);
  Name *k = &x->b->names[i];
  if (!k->ast) k->ast = parse(k->f, NULL);
  Env *save = x->env;
  int dr = x->dr, dc = x->dc;
  x->env = NULL;
  x->dr = x->dc = 0;
  x->depth++;
  Val v = eval(x, k->ast->root);
  x->depth--;
  x->env = save;
  x->dr = dr;
  x->dc = dc;
  return v;
}
static Val call(Ctx *x, const Node *n) {
  const Func *f = &g_funcs[n->op];
  if (f->lazy) return f->lazy(x, (Node *)n);
  Val *a = ar_alloc(sizeof(Val) * (size_t)(n->n + 1));
  int R = 1, C = 1, map = 0, len = (int)strlen(f->sig);
  for (int i = 0; i < n->n; i++) {
    char k = len ? f->sig[i < len ? i : len - 1] : 'a';
    a[i] = eval(x, n->a[i]);
    if (g_abort) return v_err(E_CIRC);
    if (k == 'a') continue;
    a[i] = deref(x, a[i]);
    if (g_abort) return v_err(E_CIRC);
    if (a[i].t == T_ARR) {
      int r, c;
      val_dims(a[i], &r, &c);
      if (r > R) R = r;
      if (c > C) C = c;
      map = 1;
    } else if (a[i].t == T_FN) return v_err(E_VALUE);
    else if (a[i].t == T_ERR && k == 's') return a[i];
  }
  if (!map) return f->fn(x, a, n->n);
  Val o = arr_new(R, C), *b = ar_alloc(sizeof(Val) * (size_t)(n->n + 1));
  if (o.t != T_ARR) return o;
  for (int r = 0; r < R; r++) for (int c = 0; c < C; c++) {
      Val err = v_empty();
      for (int i = 0; i < n->n; i++) {
        char k = f->sig[i < len ? i : len - 1];
        b[i] = k == 'a' ? a[i] : val_at(x, a[i], r, c);
        if (k == 's' && b[i].t == T_ERR && err.t != T_ERR) err = b[i];
      }
      Val v = err.t == T_ERR ? err : scalar(x, f->fn(x, b, n->n));
      if (g_abort) return v_err(E_CIRC);
      o.u.a->v[r * C + c] = v;
    }
  return o;
}
Val eval(Ctx *x, const Node *n) {
  if (g_abort) return v_err(E_CIRC);
  switch (n->k) {
  case N_NUM:
    return v_num(n->num);
  case N_STR:
    return v_str(n->str);
  case N_BOOL:
    return v_bool(n->num != 0);
  case N_ERR:
    return v_err(n->op);
  case N_MISSING:
    return v_empty();
  case N_REF: {
    Sheet *s = n->str ? book_sheet_named(x->b, n->str, strlen(n->str)) : x->s;
    if (!s) return v_err(E_REF);
    Range g = node_range(n, x->dr, x->dc);
    if (n->hash) {
      cell_value(x, s, g.r0, g.c0);
      Cell *c = cell_get(s, g.r0, g.c0);
      Fml *f = c ? cell_fml(c) : NULL;
      if (!f || !f->sr) return v_err(E_REF);
      g.r1 = g.r0 + f->sr - 1;
      g.c1 = g.c0 + f->sc - 1;
    }
    return ref_val(s, g);
  }
  case N_NAME:
    return eval_name(x, n->str);
  case N_TABLE: {
    Sheet *on;
    Range g;
    int e = table_ref(x->b, x->s, x->r, x->c, n->str, &on, &g);
    return e ? v_err(e) : ref_val(on, g);
  }
  case N_ARRAY: {
    Val o = arr_new(n->rows, n->cols);
    if (o.t == T_ARR) for (int i = 0; i < n->rows * n->cols; i++) o.u.a->v[i] = eval(x, n->a[i]);
    return o;
  }
  case N_PCT:
    return binop(x, OP_DIV, eval(x, n->a[0]), v_num(100));
  case N_UN: {
    Val v = eval(x, n->a[0]);
    if (!n->op) return binop(x, OP_MUL, v, v_num(-1));
    if (v.t == T_REF) {            /* @A1:A9: the cell in this row or column */
      Range g = v.u.r->g;
      if (g.c0 == g.c1 && x->r >= g.r0 && x->r <= g.r1) return cell_value(x, v.u.r->s, x->r, g.c0);
      if (g.r0 == g.r1 && x->c >= g.c0 && x->c <= g.c1) return cell_value(x, v.u.r->s, g.r0, x->c);
      if (g.r0 != g.r1 || g.c0 != g.c1) return v_err(E_VALUE);
    }
    return scalar(x, v);
  }
  case N_BIN: {
    if (n->op == OP_UNION) {       /* joined into one column of values */
      int total = 0, k = 0, r, c;
      Val *v = ar_alloc(sizeof(Val) * (size_t)n->n);
      for (int i = 0; i < n->n; i++) {
        v[i] = deref(x, eval(x, n->a[i]));
        val_dims(v[i], &r, &c);
        total += r * c;
      }
      Val o = arr_new(total, 1);
      for (int i = 0; i < n->n && o.t == T_ARR; i++) {
        val_dims(v[i], &r, &c);
        for (int j = 0; j < r * c; j++) o.u.a->v[k++] = val_at(x, v[i], j / c, j % c);
      }
      return o;
    }
    Val a = eval(x, n->a[0]), b = eval(x, n->a[1]);
    if (n->op == OP_RANGE) {
      if (a.t == T_ERR) return a;
      if (b.t == T_ERR) return b;
      if (a.t != T_REF || b.t != T_REF || a.u.r->s != b.u.r->s) return v_err(E_VALUE);
      Range p = a.u.r->g, q = b.u.r->g;
      return ref_val(a.u.r->s, mk_range(p.r0 < q.r0 ? p.r0 : q.r0, p.c0 < q.c0 ? p.c0 : q.c0,
                                        p.r1 > q.r1 ? p.r1 : q.r1, p.c1 > q.c1 ? p.c1 : q.c1));
    }
    return binop(x, n->op, a, b);
  }
  case N_CALL:
    return call(x, n);
  case N_INVOKE: {
    Val f = eval(x, n->a[0]);
    Val *a = ar_alloc(sizeof(Val) * (size_t)n->n);
    for (int i = 1; i < n->n; i++) a[i - 1] = eval(x, n->a[i]);
    return lambda_call(x, f, a, n->n - 1);
  }
  }
  return v_err(E_VALUE);
}
Val book_eval(Book *b, Sheet *s, int r, int c, const char *f) {
  static size_t mark;
  static int have;
  static Ast *last;
  if (have) ar_reset(mark);
  ast_free(last);
  mark = ar_mark();
  have = 1;
  last = parse(f, NULL);
  Ctx x = { b, s, r, c, NULL, 0, 0, 0 };
  for (;;) {
    g_abort = 0;
    Val v = eval(&x, last->root);
    if (!g_abort) v = deref(&x, v);
    if (!g_abort) return v;
    g_abort = 0;
    book_dirty_cell(g_need_s, g_need);
    book_recalc(b);
  }
}
int resolve_ref(Book *b, Sheet *home, const char *f, Ref *o) {
  Tok t;
  int n = lex(f, 0, &t);
  if (t.k == TK_REF && !f[n]) {
    o->s = t.sheet_len ? tok_sheet(b, f, &t) : home;
    o->g = t.g;
    return o->s != NULL;
  }
  const char *g = t.k == TK_NAME && !f[n] ? book_name_get(b, f) : NULL;
  if (g) return lex(g, 0, &t) && t.k == TK_REF ? resolve_ref(b, home, g, o) : 0;
  return (t.k == TK_NAME || t.k == TK_TABLE) && !f[n] && !table_ref(b, home, -1, -1, f, &o->s, &o->g);
}

/* ── dependency index ────────────────────────────────────────────────────
 * Every reference of a formula is registered in the 16 x 4 cell tiles it
 * touches. Very large ones are kept apart, once per range however many
 * formulas read it, and checked against every change until they are hit. */
typedef struct {
  Cell *c;
  Sheet *cs;
  int sid;
  Range g;
} DepRef;
typedef struct {
  uint64_t key;
  int n, cap;
  int *ref;
} Tile;
typedef struct {
  uint64_t key;
  int sid;
  Range g;
} Big;
typedef struct DepIndex {
  DepRef *ref;
  int nref, cref;
  Tile *tile;
  int ctile, ntile;
  Big *big;
  int nbig, cbig;
  int built;
} DepIndex;

static void lut_clear(void);
void dep_reset(Book *b) {
  DepIndex *d = b->dep;
  lut_clear();
  if (d) {
    for (int i = 0; i < d->ctile; i++) free(d->tile[i].ref);
    free(d->tile);
    free(d->ref);
    free(d->big);
    free(d);
    b->dep = NULL;
    for (int i = 0; i < b->nsheet; i++) {
      CellIt it = { 0 };
      for (Cell *x; (x = cell_each(b->sheets[i], &it));) x->flags &= ~(uint32_t)(CF_INDEXED | CF_VOLATILE);
    }
  }
  b->ndirty = b->nvol = 0;
}
static uint64_t tile_key(int sid, int r, int c) {
  return ((uint64_t)sid << 40 | (uint64_t)r << 16 | (uint64_t)c) + 1;
}
static Tile *tile_find(DepIndex *d, uint64_t key, int make) {
  if (make && d->ntile * 2 >= d->ctile) {
    Tile *old = d->tile;
    int n = d->ctile;
    d->ctile = n ? n * 2 : 1024;
    d->tile = xcalloc((size_t)d->ctile, sizeof(Tile));
    for (int i = 0; i < n; i++) if (old[i].key) {
        size_t k = (size_t)((old[i].key * 0x9E3779B97F4A7C15ull) >> 24) & (size_t)(d->ctile - 1);
        while (d->tile[k].key) k = (k + 1) & (size_t)(d->ctile - 1);
        d->tile[k] = old[i];
      }
    free(old);
  }
  if (!d->ctile) return NULL;
  size_t k = (size_t)((key * 0x9E3779B97F4A7C15ull) >> 24) & (size_t)(d->ctile - 1);
  while (d->tile[k].key && d->tile[k].key != key) k = (k + 1) & (size_t)(d->ctile - 1);
  if (d->tile[k].key) return &d->tile[k];
  if (!make) return NULL;
  d->tile[k].key = key;
  d->ntile++;
  return &d->tile[k];
}
static void int_push(int **v, int *n, int *cap, int x) {
  if (*n == *cap) {
    *cap = *cap ? *cap * 2 : 4;
    *v = xrealloc(*v, sizeof(int) * (size_t)*cap);
  }
  (*v)[(*n)++] = x;
}
static void dep_add(DepIndex *d, Cell *c, Sheet *cs, int sid, Range g) {
  if (d->nref == d->cref) {
    d->cref = d->cref ? d->cref + d->cref / 2 : 256;
    d->ref = xrealloc(d->ref, sizeof(DepRef) * (size_t)d->cref);
  }
  int id = d->nref++;
  d->ref[id] = (DepRef) {
    c, cs, sid, g
  };
  int64_t tiles = ((int64_t)(g.r1 >> 4) - (g.r0 >> 4) + 1) * ((g.c1 >> 2) - (g.c0 >> 2) + 1);
  if (tiles > 256) {
    uint64_t key = (uint64_t)sid * 0x9E3779B97F4A7C15ull;
    key = (key ^ ((uint64_t)g.r0 << 32 | (uint64_t)g.r1)) * 0xD6E8FEB86659FD93ull;
    key ^= key >> 32;
    key = (key ^ ((uint64_t)g.c0 << 32 | (uint64_t)g.c1)) * 0xD6E8FEB86659FD93ull;
    key ^= key >> 32;
    key |= 1ull << 63;
    Tile *t = tile_find(d, key, 1);
    if (!t->n) {
      if (d->nbig == d->cbig) {
        d->cbig = d->cbig ? d->cbig * 2 : 16;
        d->big = xrealloc(d->big, sizeof(Big) * (size_t)d->cbig);
      }
      d->big[d->nbig++] = (Big) {
        key, sid, g
      };
    }
    int_push(&t->ref, &t->n, &t->cap, id);
    return;
  }
  for (int r = g.r0 >> 4; r <= g.r1 >> 4; r++) for (int k = g.c0 >> 2; k <= g.c1 >> 2; k++) {
      Tile *t = tile_find(d, tile_key(sid, r, k), 1);
      int_push(&t->ref, &t->n, &t->cap, id);
    }
}
static void dep_walk(DepIndex *d, Book *b, Cell *c, Sheet *cs, const Node *n, int dr, int dc, int depth) {
  if (n->k == N_REF) {
    Sheet *s = n->str ? book_sheet_named(b, n->str, strlen(n->str)) : cs;
    if (s) dep_add(d, c, cs, s->id, node_range(n, dr, dc));
  } else if (n->k == N_NAME && depth < 20) {
    const char *f = book_name_get(b, n->str);
    if (f) {
      Ast *a = parse(f, NULL);
      if (a->vol) c->flags |= CF_VOLATILE;
      dep_walk(d, b, c, cs, a->root, 0, 0, depth + 1);
      ast_free(a);
    } else goto table;
  } else if (n->k == N_TABLE) {
    Sheet *on;
    Range g;
table:
    if (!table_ref(b, cs, c->r, c->c, n->str, &on, &g)) {
      dep_add(d, c, cs, on->id, g);
      const Table *t = table_at(on, g.r0, g.c0);      /* and the titles the column was found by */
      if (n->k == N_TABLE && t && t->header) dep_add(d, c, cs, on->id, mk_range(t->g.r0, t->g.c0, t->g.r0, t->g.c1));
    } else if (n->k == N_TABLE) c->flags |= CF_VOLATILE;
  } else if (n->k == N_BIN && n->op == OP_RANGE && n->a[0]->k == N_REF && n->a[1]->k == N_REF) {
    Sheet *s = n->a[0]->str ? book_sheet_named(b, n->a[0]->str, strlen(n->a[0]->str)) : cs;
    Range p = node_range(n->a[0], dr, dc), q = node_range(n->a[1], dr, dc);
    if (s) dep_add(d, c, cs, s->id, mk_range(p.r0 < q.r0 ? p.r0 : q.r0, p.c0 < q.c0 ? p.c0 : q.c0,
                     p.r1 > q.r1 ? p.r1 : q.r1, p.c1 > q.c1 ? p.c1 : q.c1));
    return;
  } else if (n->k == N_BIN && n->op == OP_RANGE) c->flags |= CF_VOLATILE;
  for (int i = 0; i < n->n; i++) dep_walk(d, b, c, cs, n->a[i], dr, dc, depth);
}
static void vol_add(Book *b, Cell *c) {
  for (int i = b->nvol - 1; i >= 0 && i >= b->nvol - 8; i--) if (b->vol[i] == c) return;
  if (b->nvol == b->cap_vol) {
    b->cap_vol = b->cap_vol ? b->cap_vol * 2 : 16;
    b->vol = xrealloc(b->vol, sizeof(Cell *) * (size_t)b->cap_vol);
  }
  b->vol[b->nvol++] = c;
}
static Ast *fml_ast(Fml *f) {
  if (!f->ast) {
    const char *err;
    char *t = fml_text(f, f->r, f->c);
    f->ast = parse(t, &err);
    f->bad = err != NULL;
    free(t);
  }
  return f->ast;
}
static void cell_index(Book *b, Sheet *s, Cell *c) {
  Fml *f = cell_fml(c);
  if (!f || (c->flags & CF_INDEXED)) return;
  Ast *a = fml_ast(f);
  int was = c->flags & CF_VOLATILE;
  if (a->vol) c->flags |= CF_VOLATILE;
  dep_walk(b->dep, b, c, s, a->root, (int)c->r - f->r, (int)c->c - f->c, 0);
  if ((c->flags & CF_VOLATILE) && !was) vol_add(b, c);
  c->flags |= CF_INDEXED;
}
/* b->dirty holds changed cells; ownership of the sheet is found through a parallel list */
static Sheet **g_dirty_s;
static int g_cdirty_s;
#define EDITED(s, c_) ((s)->cc[c_].edits++)
static void dirty_push(Book *b, Sheet *s, Cell *c) {
  if (b->ndirty == b->cap_dirty) {
    b->cap_dirty = b->cap_dirty ? b->cap_dirty * 2 : 256;
    b->dirty = xrealloc(b->dirty, sizeof(Cell *) * (size_t)b->cap_dirty);
  }
  if (b->ndirty >= g_cdirty_s) {
    g_cdirty_s = b->cap_dirty * 2;
    g_dirty_s = xrealloc(g_dirty_s, sizeof(Sheet *) * (size_t)g_cdirty_s);
  }
  g_dirty_s[b->ndirty] = s;
  b->dirty[b->ndirty++] = c;
  EDITED(s, c->c);
}
void book_dirty_cell(Sheet *s, Cell *c) {
  /* only one book is edited at a time; loading and cloning start from book_dirty_all() */
  if (cell_fml(c)) c->state = CS_DIRTY;
  EDITED(s, c->c);
  if (!s->b->all_dirty) dirty_push(s->b, s, c);
}
void book_dirty_all(Book *b) {
  b->all_dirty = 1;
  b->ndirty = 0;
  lut_clear();
}

/* ── recalculation ───────────────────────────────────────────────────── */
static int val_same(Val a, Val b) {
  return a.t == b.t && (a.t == T_STR ? !strcmp(a.u.s, b.u.s) : a.t == T_ERR ? a.u.e == b.u.e : a.u.n == b.u.n);
}
static void store(Book *b, Sheet *s, Cell *c, Val v) {
  int R = 1, C = 1;
  if (v.t == T_ARR) {
    R = v.u.a->rows;
    C = v.u.a->cols;
  }
  if (R * C == 1 && v.t == T_ARR) v = v.u.a->v[0];
  Val top = v.t == T_ARR ? v.u.a->v[0] : v;
  if (top.t == T_EMPTY) top = v_num(0);
  if (top.t > T_ERR) top = v_err(top.t == T_FN ? E_CALC : E_VALUE);
  if (v.t == T_ARR) {
    int block = (int)c->r + R > MAX_ROWS || (int)c->c + C > MAX_COLS;
    for (int r = 0; r < R && !block; r++) for (int k = 0; k < C && !block; k++) {
        if (!r && !k) continue;
        Cell *q = cell_get(s, c->r + r, c->c + k);
        if (!q) continue;
        if (q->flags & CF_SPILLED ? q->x.from.r != (int)c->r || q->x.from.c != (int)c->c : q->x.f || q->v.t != T_EMPTY) block = 1;
      }
    if (block) {
      cell_drop_spill(s, c);
      top = v_err(E_SPILL);
      if (!(c->flags & CF_VOLATILE)) {
        c->flags |= CF_VOLATILE;  /* retried until there is room */
        vol_add(b, c);
      }
    } else {
      if (c->x.f->sr != R || c->x.f->sc != C) cell_drop_spill(s, c);
      for (int r = 0; r < R; r++) for (int k = 0; k < C; k++) {
          if (!r && !k) continue;
          Val e = v.u.a->v[r * C + k];
          if (e.t > T_ERR) e = v_err(E_CALC);
          if (e.t == T_EMPTY) e = v_num(0);
          Cell *q = cell_make(s, c->r + r, c->c + k);
          if ((q->flags & CF_SPILLED) && val_same(q->v, e)) continue;
          e = val_own(e);
          val_free(&q->v);
          q->v = e;
          q->flags |= CF_SPILLED;
          q->x.from.r = c->r;
          q->x.from.c = c->c;
          dirty_push(b, s, q);
        }
      cell_spill_size(c, R, C);
    }
  } else cell_drop_spill(s, c);
  if (val_same(c->v, top)) return;
  top = val_own(top);
  val_free(&c->v);
  c->v = top;
  EDITED(s, c->c);
}
/* On return either the cell is clean, or g_abort is set and it is still dirty. */
static void calc_cell(Book *b, Sheet *s, Cell *c) {
  Fml *f = cell_fml(c);
  if (!f || c->state == CS_CLEAN) return;
  size_t m = ar_mark();
  Ast *a = fml_ast(f);
  Ctx x = { b, s, c->r, c->c, NULL, 0, (int)c->r - f->r, (int)c->c - f->c };
  c->state = CS_BUSY;
  g_depth++;
  Val v = deref(&x, eval(&x, a->root));
  g_depth--;
  if (g_abort) c->state = CS_DIRTY;
  else {
    store(b, s, c, v);
    c->state = CS_CLEAN;
  }
  ar_reset(m);
}
typedef struct {
  Sheet *s;
  Cell *c;
} CItem;
static void calc_driver(Book *b, Sheet *s, Cell *c) {
  static CItem *st;
  static int cap;
  int n = 0;
  for (;;) {
    if (n == cap) {
      cap = cap ? cap * 2 : 64;
      st = xrealloc(st, sizeof(CItem) * (size_t)cap);
    }
    st[n++] = (CItem) {
      s, c
    };
    while (n) {
      CItem it = st[n - 1];
      g_abort = 0;
      g_depth = 0;
      it.c->state = CS_DIRTY;
      calc_cell(b, it.s, it.c);
      if (g_abort) {              /* wait for g_need; anything reading this cell meanwhile is circular */
        it.c->state = CS_BUSY;
        s = g_need_s;
        c = g_need;
        break;
      }
      n--;
    }
    g_abort = 0;
    if (!n) break;
  }
  if (cap > 65536) {
    free(st);
    st = NULL;
    cap = 0;
  }
}
void book_recalc(Book *b) {
  static int busy;
  if (busy) return;
  if (!b->all_dirty && b->dep && !b->ndirty && !b->nvol) return;
  busy = 1;
  int all = b->all_dirty;
  if (all) {
    b->all_dirty = 0;
    dep_reset(b);
  }
  if (!b->dep) b->dep = xcalloc(1, sizeof(DepIndex));
  if (!b->dep->built) {
    b->dep->built = 1;
    for (int pass = 0; pass < 1 + all; pass++) for (int i = 0; i < b->nsheet; i++) {
        CellIt it = { 0 };
        for (Cell *c; (c = cell_each(b->sheets[i], &it));) {
          if (!cell_fml(c)) continue;
          if (!pass) {
            cell_index(b, b->sheets[i], c);
            if (all) c->state = CS_DIRTY;
          }
          else if (c->state != CS_CLEAN) calc_driver(b, b->sheets[i], c);
        }
      }
  }
  for (int i = 0; i < b->nvol; i++) {
    Cell *c = b->vol[i];
    if (!cell_fml(c)) continue;
    for (int k = 0; k < b->nsheet; k++) if (cell_get(b->sheets[k], c->r, c->c) == c && !all) book_dirty_cell(b->sheets[k], c);
  }
  CItem *work = NULL;
  int cw = 0;
  int *act = NULL;
  for (int round = 0; round < 50 && b->ndirty; round++) {
    /* spread from the changed cells to everything that reads them */
    DepIndex *d = b->dep;
    int nw = 0, n = b->ndirty;
    if (cw < n) {
      cw = n;
      work = xrealloc(work, sizeof(CItem) * (size_t)cw);
    }
    for (int i = 0; i < n; i++) {
      work[nw++] = (CItem) {
        g_dirty_s[i], b->dirty[i]
      };
      if (cell_fml(b->dirty[i])) {
        cell_index(b, g_dirty_s[i], b->dirty[i]);
        b->dirty[i]->state = CS_DIRTY;
      }
    }
    b->ndirty = 0;
    int na = d->nbig;
    act = xrealloc(act, sizeof(int) * (size_t)(na + 1));
    for (int i = 0; i < na; i++) act[i] = i;
#define REACH(id) do { DepRef *r = &d->ref[id]; \
            if (!cell_fml(r->c) || r->c->state == CS_DIRTY) break; \
            r->c->state = CS_DIRTY; \
            EDITED(r->cs, r->c->c); \
            if (nw == cw) { cw = cw * 2 + 64; work = xrealloc(work, sizeof(CItem) * (size_t)cw); } \
            work[nw++] = (CItem){ r->cs, r->c }; } while (0)
    for (int w = 0; w < nw; w++) {
      CItem it = work[w];
      int r = it.c->r, c = it.c->c, sid = it.s->id;
      Tile *t = tile_find(d, tile_key(sid, r >> 4, c >> 2), 0);
      for (int i = 0; t && i < t->n; i++) {
        const DepRef *q = &d->ref[t->ref[i]];
        if (q->sid == sid && in_range(q->g, r, c)) REACH(t->ref[i]);
      }
      for (int k = 0; k < na;) {
        const Big *g = &d->big[act[k]];
        if (g->sid != sid || !in_range(g->g, r, c)) {
          k++;
          continue;
        }
        t = tile_find(d, g->key, 0);
        for (int i = 0; i < t->n; i++) REACH(t->ref[i]);
        act[k] = act[--na];
      }
    }
    for (int i = 0; i < nw; i++) if (work[i].c->state != CS_CLEAN) calc_driver(b, work[i].s, work[i].c);
  }                                   /* new spilled values need another round */
  b->ndirty = 0;
  free(work);
  free(act);
  busy = 0;
}

int func_count(void) {
  return g_nfuncs;
}
const char *func_name(int i) {
  return g_funcs[i].name;
}
const char *func_help(int i) {
  return g_funcs[i].help;
}
int func_find(const char *name, size_t n) {
  static short hash[2048];
  static int ready;
  unsigned h;
#define FH(s, n) do { h = 5381; for (size_t k_ = 0; k_ < (n); k_++) h = h * 33 + (unsigned)toupper((unsigned char)(s)[k_]); h &= 2047; } while (0)
  if (!ready) {
    for (int i = 0; i < g_nfuncs; i++) {
      FH(g_funcs[i].name, strlen(g_funcs[i].name));
      while (hash[h]) h = (h + 1) & 2047;
      hash[h] = (short)(i + 1);
    }
    ready = 1;
  }
  if (n > 6 && !strncasecmp(name, "_xlfn.", 6)) {
    name += 6;
    n -= 6;
  }
  if (n > 6 && !strncasecmp(name, "_xlws.", 6)) {
    name += 6;
    n -= 6;
  }
  FH(name, n);
  for (; hash[h]; h = (h + 1) & 2047) {
    const char *q = g_funcs[hash[h] - 1].name;
    if (strlen(q) == n && !strncasecmp(q, name, n)) return hash[h] - 1;
  }
  return -1;
}

/* ==== worksheet functions =============================================== */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define F(name) static Val name(Ctx *x, Val *a, int n)
#define UNUSED (void)x; (void)a; (void)n
#define NUM(var, i, def) double var = (def); if (n > (i) && a[i].t != T_EMPTY) { Val v_ = to_num(a[i]); if (v_.t == T_ERR) return v_; var = v_.u.n; }
#define STR(var, i, def) const char *var = (def); if (n > (i)) { Val v_ = to_str(a[i]); if (v_.t == T_ERR) return v_; var = v_.u.s; }
#define BOOL(var, i, def) int var = (def); if (n > (i) && a[i].t != T_EMPTY) { int e_ = to_bool(a[i], &var); if (e_) return v_err(e_); }
#define ABORTED if (g_abort) return v_err(E_CIRC)
static Val fin(double d) {
  return isfinite(d) ? v_num(d) : v_err(E_NUM);
}

/* ── walking arguments ───────────────────────────────────────────────── */
typedef struct {
  double *v;
  int n, cap;
} Nums;
static void nums_add(Nums *o, double d) {
  if (o->n == o->cap) {
    int c = o->cap ? o->cap * 2 : 64;
    double *p = ar_alloc(sizeof(double) * (size_t)c);
    if (o->n) memcpy(p, o->v, sizeof(double) * (size_t)o->n);
    o->v = p;
    o->cap = c;
  }
  o->v[o->n++] = d;
}
static void nums_room(Nums *o, int more) {
  double *p = ar_alloc(sizeof(double) * (size_t)(o->n + more));
  if (o->n) memcpy(p, o->v, sizeof(double) * (size_t)o->n);
  o->v = p;
  o->cap = o->n + more;
}
/* Numbers among the arguments. Text and booleans count only when given directly. */
static int nums(Ctx *x, Val *a, int n, Nums *o) {
  for (int i = 0; i < n; i++) {
    if (a[i].t == T_REF) {
      Range g = ref_clip(a[i].u.r);
      Sheet *s = a[i].u.r->s;
      if (g.r1 < g.r0 || g.c1 < g.c0) continue;
      if (o->n + (g.r1 - g.r0 + 1) > o->cap && g.c0 == g.c1) nums_room(o, g.r1 - g.r0 + 1);
      for (int r = g.r0; r <= g.r1; r++) for (int c = g.c0; c <= g.c1; c++) {
          if (g.c0 == g.c1) {            /* down one column, a block at a time */
            const CellCol *k = &s->cc[c];
            Blk **pg = r >> 10 < k->npg ? k->pg[r >> 10] : NULL;
            if (!pg) {
              r |= 1023;
              continue;
            }
            const Blk *b = pg[(r >> 4) & 63];
            if (!b) {
              r |= 15;
              continue;
            }
            int e = (r | 15) < g.r1 ? r | 15 : g.r1;
            for (; r <= e; r++) {
              const Cell *q = &b->c[r & 15];
              if (q->state != CS_CLEAN || (q->v.t != T_NUM && q->v.t != T_EMPTY && q->v.t != T_STR)) break;
              if (q->v.t == T_NUM) nums_add(o, q->v.u.n);
            }
            if (r > e) {
              r = e;
              continue;
            }
          }
          Val v = cell_value(x, s, r, c);
          if (g_abort) return E_CIRC;
          if (v.t == T_NUM) nums_add(o, v.u.n);
          else if (v.t == T_ERR) return v.u.e;
        }
    } else if (a[i].t == T_ARR) {
      for (int k = 0; k < a[i].u.a->rows * a[i].u.a->cols; k++) {
        Val v = a[i].u.a->v[k];
        if (v.t == T_NUM) nums_add(o, v.u.n);
        else if (v.t == T_ERR) return v.u.e;
      }
    } else {
      Val v = to_num(a[i]);
      if (v.t == T_ERR) return v.u.e;
      nums_add(o, v.u.n);
    }
  }
  return 0;
}
#define NUMS(o, from) Nums o = { 0 }; do { int e_ = nums(x, a + (from), n - (from), &o); if (e_) return v_err(e_); } while (0)
static int dcmp(const void *p, const void *q) {
  double a = *(const double *)p, b = *(const double *)q;
  return a < b ? -1 : a > b;
}

F(f_sum) {
  NUMS(o, 0);
  double s = 0, c = 0;
  for (int i = 0; i < o.n; i++) {
    double y = o.v[i] - c, t = s + y;
    c = t - s - y;
    s = t;
  }
  return fin(s);
}
F(f_product) {
  NUMS(o, 0);
  double s = 1;
  for (int i = 0; i < o.n; i++) s *= o.v[i];
  return fin(o.n ? s : 0);
}
F(f_sumsq) {
  NUMS(o, 0);
  double s = 0;
  for (int i = 0; i < o.n; i++) s += o.v[i] * o.v[i];
  return fin(s);
}
F(f_average) {
  NUMS(o, 0);
  if (!o.n) return v_err(E_DIV0);
  double s = 0;
  for (int i = 0; i < o.n; i++) s += o.v[i];
  return fin(s / o.n);
}
F(f_max) {
  NUMS(o, 0);
  double m = o.n ? o.v[0] : 0;
  for (int i = 1; i < o.n; i++) if (o.v[i] > m) m = o.v[i];
  return v_num(m);
}
F(f_min) {
  NUMS(o, 0);
  double m = o.n ? o.v[0] : 0;
  for (int i = 1; i < o.n; i++) if (o.v[i] < m) m = o.v[i];
  return v_num(m);
}
static Val counter(Ctx *x, Val *a, int n, int mode) {      /* 0 numbers, 1 non-empty, 2 blank */
  double k = 0;
  for (int i = 0; i < n; i++) {
    int R, C;
    if (a[i].t != T_REF && a[i].t != T_ARR) {
      k += mode == 0 ? to_num(a[i]).t == T_NUM && a[i].t != T_EMPTY : mode == 1 ? 1 : a[i].t == T_EMPTY;
      continue;
    }
    val_dims(a[i], &R, &C);
    if (mode == 2) k += (double)R * C;
    if (a[i].t == T_REF) {
      Range g = ref_clip(a[i].u.r);
      R = g.r1 - g.r0 + 1;
      C = g.c1 - g.c0 + 1;
    }
    for (int r = 0; r < R; r++) for (int c = 0; c < C; c++) {
        Val v = a[i].t == T_REF ? cell_value(x, a[i].u.r->s, a[i].u.r->g.r0 + r, a[i].u.r->g.c0 + c) : a[i].u.a->v[r * C + c];
        ABORTED;
        if (mode == 0) k += v.t == T_NUM;
        else if (mode == 1) k += v.t != T_EMPTY;
        else k -= !(v.t == T_EMPTY || (v.t == T_STR && !*v.u.s));
      }
  }
  return v_num(k);
}
F(f_count) {
  return counter(x, a, n, 0);
}
F(f_counta) {
  return counter(x, a, n, 1);
}
F(f_countblank) {
  return counter(x, a, n, 2);
}

/* ── statistics ──────────────────────────────────────────────────────── */
static double mean(const Nums *o) {
  double s = 0;
  for (int i = 0; i < o->n; i++) s += o->v[i];
  return s / o->n;
}
static double devsq(const Nums *o) {
  double m = mean(o), s = 0;
  for (int i = 0; i < o->n; i++) s += (o->v[i] - m) * (o->v[i] - m);
  return s;
}
F(f_vars) {
  NUMS(o, 0);
  return o.n < 2 ? v_err(E_DIV0) : v_num(devsq(&o) / (o.n - 1));
}
F(f_varp) {
  NUMS(o, 0);
  return o.n < 1 ? v_err(E_DIV0) : v_num(devsq(&o) / o.n);
}
F(f_stdevs) {
  NUMS(o, 0);
  return o.n < 2 ? v_err(E_DIV0) : v_num(sqrt(devsq(&o) / (o.n - 1)));
}
F(f_stdevp) {
  NUMS(o, 0);
  return o.n < 1 ? v_err(E_DIV0) : v_num(sqrt(devsq(&o) / o.n));
}
F(f_devsq) {
  NUMS(o, 0);
  return o.n < 1 ? v_err(E_NUM) : v_num(devsq(&o));
}
F(f_avedev) {
  NUMS(o, 0);
  if (!o.n) return v_err(E_NUM);
  double m = mean(&o), s = 0;
  for (int i = 0; i < o.n; i++) s += fabs(o.v[i] - m);
  return v_num(s / o.n);
}
F(f_geomean) {
  NUMS(o, 0);
  double s = 0;
  if (!o.n) return v_err(E_NUM);
  for (int i = 0; i < o.n; i++) {
    if (o.v[i] <= 0) return v_err(E_NUM);
    s += log(o.v[i]);
  }
  return v_num(exp(s / o.n));
}
F(f_harmean) {
  NUMS(o, 0);
  double s = 0;
  if (!o.n) return v_err(E_NUM);
  for (int i = 0; i < o.n; i++) {
    if (o.v[i] <= 0) return v_err(E_NUM);
    s += 1 / o.v[i];
  }
  return v_num(o.n / s);
}
F(f_median) {
  NUMS(o, 0);
  if (!o.n) return v_err(E_NUM);
  qsort(o.v, (size_t)o.n, sizeof(double), dcmp);
  return v_num(o.n & 1 ? o.v[o.n / 2] : (o.v[o.n / 2 - 1] + o.v[o.n / 2]) / 2);
}
F(f_mode) {
  NUMS(o, 0);
  int best = 1;
  double m = 0;
  Nums s = o;
  s.v = ar_alloc(sizeof(double) * (size_t)(o.n + 1));
  memcpy(s.v, o.v, sizeof(double) * (size_t)o.n);
  qsort(s.v, (size_t)s.n, sizeof(double), dcmp);
  for (int i = 0, j; i < s.n; i = j) {
    for (j = i; j < s.n && s.v[j] == s.v[i]; j++) {} if (j - i > best) {
      best = j - i;
      m = s.v[i];
    }
  }
  return best < 2 ? v_err(E_NA) : v_num(m);
}
F(f_skew) {
  NUMS(o, 0);
  if (o.n < 3) return v_err(E_DIV0);
  double m = mean(&o), s = sqrt(devsq(&o) / (o.n - 1)), t = 0;
  if (s == 0) return v_err(E_DIV0);
  for (int i = 0; i < o.n; i++) t += pow((o.v[i] - m) / s, 3);
  return v_num(t * o.n / ((o.n - 1.0) * (o.n - 2.0)));
}
F(f_kurt) {
  NUMS(o, 0);
  if (o.n < 4) return v_err(E_DIV0);
  double k = o.n, m = mean(&o), s = sqrt(devsq(&o) / (k - 1)), t = 0;
  if (s == 0) return v_err(E_DIV0);
  for (int i = 0; i < o.n; i++) t += pow((o.v[i] - m) / s, 4);
  return v_num(t * k * (k + 1) / ((k - 1) * (k - 2) * (k - 3)) - 3 * (k - 1) * (k - 1) / ((k - 2) * (k - 3)));
}
static Val nth(Ctx *x, Val *a, Val kv, int large) {
  Nums o = { 0 };
  int e = nums(x, a, 1, &o);
  if (e) return v_err(e);
  kv = to_num(kv);
  if (kv.t == T_ERR) return kv;
  int k = (int)ceil(kv.u.n);
  if (k < 1 || k > o.n) return v_err(E_NUM);
  qsort(o.v, (size_t)o.n, sizeof(double), dcmp);
  return v_num(o.v[large ? o.n - k : k - 1]);
}
F(f_large) {
  (void)n;
  return nth(x, a, a[1], 1);
}
F(f_small) {
  (void)n;
  return nth(x, a, a[1], 0);
}
static Val pctl(Ctx *x, Val *a, double p, int exc) {
  Nums o = { 0 };
  int e = nums(x, a, 1, &o);
  if (e) return v_err(e);
  if (!o.n || p < 0 || p > 1) return v_err(E_NUM);
  qsort(o.v, (size_t)o.n, sizeof(double), dcmp);
  double k = exc ? p * (o.n + 1) - 1 : p * (o.n - 1);
  if (k < 0 || k > o.n - 1) return v_err(E_NUM);
  int i = (int)floor(k);
  return v_num(i + 1 < o.n ? o.v[i] + (k - i) * (o.v[i + 1] - o.v[i]) : o.v[i]);
}
F(f_percentile) {
  NUM(p, 1, 0);
  return pctl(x, a, p, 0);
}
F(f_percentile_exc) {
  NUM(p, 1, 0);
  return pctl(x, a, p, 1);
}
F(f_quartile) {
  NUM(p, 1, 0);
  p = floor(p);
  return p < 0 || p > 4 ? v_err(E_NUM) : pctl(x, a, p / 4, 0);
}
F(f_quartile_exc) {
  NUM(p, 1, 0);
  return pctl(x, a, floor(p) / 4, 1);
}
F(f_percentrank) {
  NUM(v, 1, 0);
  NUM(sig, 2, 3);
  Nums o = { 0 };
  int e = nums(x, a, 1, &o);
  if (e) return v_err(e);
  if (!o.n) return v_err(E_NUM);
  qsort(o.v, (size_t)o.n, sizeof(double), dcmp);
  if (v < o.v[0] || v > o.v[o.n - 1]) return v_err(E_NA);
  if (o.n == 1) return v_num(1);
  int i = 0;
  while (i < o.n && o.v[i] < v) i++;
  double r = o.v[i] == v ? i : i - 1 + (v - o.v[i - 1]) / (o.v[i] - o.v[i - 1]), q = pow(10, floor(sig));
  return v_num(floor(r / (o.n - 1) * q + 1e-9) / q);
}
static Val rank(Ctx *x, Val *a, int n, int avg) {
  NUM(v, 0, 0);
  NUM(asc, 2, 0);
  Nums o = { 0 };
  int e = nums(x, a + 1, 1, &o), before = 0, same = 0;
  if (e) return v_err(e);
  for (int i = 0; i < o.n; i++) {
    before += asc ? o.v[i] < v : o.v[i] > v;
    same += o.v[i] == v;
  }
  return !same ? v_err(E_NA) : v_num(before + 1 + (avg ? (same - 1) / 2.0 : 0));
}
F(f_rank) {
  return rank(x, a, n, 0);
}
F(f_rank_avg) {
  return rank(x, a, n, 1);
}
F(f_trimmean) {
  NUM(p, 1, 0);
  Nums o = { 0 };
  int e = nums(x, a, 1, &o);
  if (e) return v_err(e);
  if (p < 0 || p >= 1 || !o.n) return v_err(E_NUM);
  qsort(o.v, (size_t)o.n, sizeof(double), dcmp);
  int k = (int)(o.n * p / 2);
  Nums q = { o.v + k, o.n - 2 * k, 0 };
  return v_num(mean(&q));
}
static int pairs(Ctx *x, Val p, Val q, Nums *u, Nums *v) {
  int r0, c0, r1, c1;
  p = deref(x, p);
  q = deref(x, q);
  if (g_abort) return E_CIRC;
  val_dims(p, &r0, &c0);
  val_dims(q, &r1, &c1);
  if (r0 * c0 != r1 * c1) return E_NA;
  for (int i = 0; i < r0 * c0; i++) {
    Val s = val_at(x, p, i / c0, i % c0), t = val_at(x, q, i / c1, i % c1);
    if (s.t == T_ERR) return s.u.e;
    if (t.t == T_ERR) return t.u.e;
    if (s.t == T_NUM && t.t == T_NUM) {
      nums_add(u, s.u.n);
      nums_add(v, t.u.n);
    }
  }
  return u->n ? 0 : E_DIV0;
}
static double sxy(const Nums *u, const Nums *v) {
  double a = mean(u), b = mean(v), s = 0;
  for (int i = 0; i < u->n; i++) s += (u->v[i] - a) * (v->v[i] - b);
  return s;
}
#define PAIRS Nums u = { 0 }, v = { 0 }; do { int e_ = pairs(x, a[0], a[1], &u, &v); if (e_) return v_err(e_); } while (0); (void)n
F(f_correl) {
  PAIRS;
  double d = sqrt(devsq(&u) * devsq(&v));
  return d == 0 ? v_err(E_DIV0) : v_num(sxy(&u, &v) / d);
}
F(f_rsq) {
  Val r = f_correl(x, a, n);
  return r.t == T_NUM ? v_num(r.u.n * r.u.n) : r;
}
F(f_covarp) {
  PAIRS;
  return v_num(sxy(&u, &v) / u.n);
}
F(f_covars) {
  PAIRS;
  return u.n < 2 ? v_err(E_DIV0) : v_num(sxy(&u, &v) / (u.n - 1));
}
F(f_slope) {
  PAIRS;
  double d = devsq(&v);
  return d == 0 ? v_err(E_DIV0) : v_num(sxy(&u, &v) / d);
}
F(f_intercept) {
  PAIRS;
  double d = devsq(&v);
  return d == 0 ? v_err(E_DIV0) : v_num(mean(&u) - sxy(&u, &v) / d * mean(&v));
}
F(f_forecast) {
  NUM(p, 0, 0);
  a++;
  PAIRS;
  double d = devsq(&v);
  if (d == 0) return v_err(E_DIV0);
  double b = sxy(&u, &v) / d;
  return v_num(mean(&u) + b * (p - mean(&v)));
}
static double ncdf(double z) {
  return 0.5 * erfc(-z / sqrt(2));
}
static double ninv(double p) {              /* bisection is plenty: 60 halvings */
  double lo = -40, hi = 40;
  for (int i = 0; i < 100; i++) {
    double m = (lo + hi) / 2;
    if (ncdf(m) < p) lo = m;
    else hi = m;
  }
  return (lo + hi) / 2;
}
F(f_normdist) {
  NUM(v, 0, 0);
  NUM(m, 1, 0);
  NUM(s, 2, 1);
  BOOL(c, 3, 1);
  UNUSED;
  if (s <= 0) return v_err(E_NUM);
  double z = (v - m) / s;
  return v_num(c ? ncdf(z) : exp(-z * z / 2) / (s * sqrt(2 * M_PI)));
}
F(f_normsdist) {
  NUM(z, 0, 0);
  BOOL(c, 1, 1);
  UNUSED;
  return v_num(c ? ncdf(z) : exp(-z * z / 2) / sqrt(2 * M_PI));
}
F(f_norminv) {
  NUM(p, 0, 0);
  NUM(m, 1, 0);
  NUM(s, 2, 1);
  UNUSED;
  return p <= 0 || p >= 1 || s <= 0 ? v_err(E_NUM) : v_num(m + s * ninv(p));
}
F(f_standardize) {
  NUM(v, 0, 0);
  NUM(m, 1, 0);
  NUM(s, 2, 1);
  UNUSED;
  return s <= 0 ? v_err(E_NUM) : v_num((v - m) / s);
}
F(f_confidence) {
  NUM(al, 0, 0);
  NUM(s, 1, 0);
  NUM(k, 2, 0);
  UNUSED;
  return al <= 0 || al >= 1 || s <= 0 || k < 1 ? v_err(E_NUM) : v_num(ninv(1 - al / 2) * s / sqrt(floor(k)));
}
static double lchoose(double n, double k) {
  return lgamma(n + 1) - lgamma(k + 1) - lgamma(n - k + 1);
}
F(f_binom) {
  NUM(k, 0, 0);
  NUM(t, 1, 0);
  NUM(p, 2, 0);
  BOOL(c, 3, 0);
  UNUSED;
  k = floor(k);
  t = floor(t);
  if (k < 0 || k > t || p < 0 || p > 1 || t > 1e6) return v_err(E_NUM);
  double s = 0;
  for (double i = c ? 0 : k; i <= k; i++) s += p == 0 ? i == 0 : p == 1 ? i == t : exp(lchoose(t, i) + i * log(p) + (t - i) * log1p(-p));
  return v_num(s);
}
F(f_poisson) {
  NUM(k, 0, 0);
  NUM(m, 1, 0);
  BOOL(c, 2, 0);
  UNUSED;
  k = floor(k);
  if (k < 0 || m < 0 || k > 1e6) return v_err(E_NUM);
  double s = 0;
  for (double i = c ? 0 : k; i <= k; i++) s += m == 0 ? i == 0 : exp(i * log(m) - m - lgamma(i + 1));
  return v_num(s);
}
F(f_expon) {
  NUM(v, 0, 0);
  NUM(l, 1, 0);
  BOOL(c, 2, 0);
  UNUSED;
  return v < 0 || l <= 0 ? v_err(E_NUM) : v_num(c ? 1 - exp(-l * v) : l * exp(-l * v));
}
F(f_gammaln) {
  NUM(v, 0, 0);
  UNUSED;
  return v <= 0 ? v_err(E_NUM) : v_num(lgamma(v));
}
F(f_gamma) {
  NUM(v, 0, 0);
  UNUSED;
  return v <= 0 && v == floor(v) ? v_err(E_NUM) : fin(tgamma(v));
}
F(f_frequency) {
  Nums d = { 0 }, b = { 0 };
  int e = nums(x, a, 1, &d);
  if (!e) e = nums(x, a + 1, 1, &b);
  if (e) return v_err(e);
  (void)n;
  qsort(b.v, (size_t)b.n, sizeof(double), dcmp);
  Val o = arr_new(b.n + 1, 1);
  for (int i = 0; i <= b.n; i++) o.u.a->v[i] = v_num(0);
  for (int i = 0; i < d.n; i++) {
    int k = 0;
    while (k < b.n && d.v[i] > b.v[k]) k++;
    o.u.a->v[k].u.n++;
  }
  return o;
}
F(f_subtotal) {
  NUM(fn, 0, 0);
  int k = (int)fn, hid = k > 100;
  if (hid) k -= 100;
  if (k < 1 || k > 11) return v_err(E_VALUE);
  /* skips filtered rows (and hidden ones for 101-111) and other SUBTOTALs */
  Nums o = { 0 };
  double cnt = 0;
  for (int i = 1; i < n; i++) {
    if (a[i].t != T_REF) return v_err(E_VALUE);
    Sheet *s = a[i].u.r->s;
    Range g = ref_clip(a[i].u.r);
    for (int r = g.r0; r <= g.r1; r++) {
      if (r < s->nrows && (s->rows[r].filtered || (hid && s->rows[r].hidden))) continue;
      for (int c = g.c0; c <= g.c1; c++) {
        Cell *q = cell_get(s, r, c);
        if (q && cell_fml(q) && !strncasecmp(q->x.f->t, "SUBTOTAL(", 9)) continue;
        Val v = cell_value(x, s, r, c);
        ABORTED;
        if (v.t == T_ERR && k != 2 && k != 3) return v;
        if (v.t == T_NUM) nums_add(&o, v.u.n);
        cnt += v.t != T_EMPTY;
      }
    }
  }
  static const FnImpl fns[] = { NULL, f_average, NULL, NULL, f_max, f_min, f_product, f_stdevs, f_stdevp, f_sum, f_vars, f_varp };
  if (k == 2) return v_num(o.n);
  if (k == 3) return v_num(cnt);
  Val arr = arr_new(1, o.n ? o.n : 1);
  for (int i = 0; i < o.n; i++) arr.u.a->v[i] = v_num(o.v[i]);
  return fns[k](x, &arr, 1);
}

/* ── criteria: COUNTIF and friends ───────────────────────────────────── */
static int wild(const char *p, const char *s) {
  for (; *p; ) {
    if (*p == '*') {
      while (*p == '*') p++;
      if (!*p) return 1;
      for (; *s; utf8_next(&s)) if (wild(p, s)) return 1;
      return wild(p, s);
    }
    if (!*s) return 0;
    if (*p == '?') {
      p++;
      utf8_next(&s);
      continue;
    }
    if (*p == '~' && p[1]) p++;
    if (tolower((unsigned char)*p) != tolower((unsigned char)*s)) return 0;
    p++;
    s++;
  }
  return !*s;
}
typedef struct {
  int op;
  Val v;
  int wild;
  uint32_t freed;
  const char *seen[32];
  uint8_t ok[32];
} Crit;
static Crit crit(Val c) {
  Crit k = { .op = OP_EQ, .v = c };
  char f[64];
  if (c.t == T_EMPTY) {
    k.v = v_num(0);
    return k;
  }
  if (c.t != T_STR) return k;
  const char *s = c.u.s;
  int had = 1;
  if (!strncmp(s, "<>", 2)) {
    k.op = OP_NE;
    s += 2;
  }
  else if (!strncmp(s, "<=", 2)) {
    k.op = OP_LE;
    s += 2;
  }
  else if (!strncmp(s, ">=", 2)) {
    k.op = OP_GE;
    s += 2;
  }
  else if (*s == '<') {
    k.op = OP_LT;
    s++;
  }
  else if (*s == '>') {
    k.op = OP_GT;
    s++;
  }
  else if (*s == '=') s++;
  else had = 0;
  if (!*s) {
    k.v = had ? v_empty() : v_str("");
    return k;
  }
  if (!parse_input(s, &k.v, f)) {
    k.v = v_str(s);
    k.wild = strpbrk(s, "*?~") != NULL;
  }
  return k;
}
static int crit_test(const Crit *k, Val v) {
  int eq;
  if (k->op == OP_EQ || k->op == OP_NE) {
    if (k->v.t == T_EMPTY) eq = v.t == T_EMPTY;
    else if (k->v.t == T_STR) eq = !*k->v.u.s ? v.t == T_EMPTY || (v.t == T_STR && !*v.u.s)
                                     : v.t == T_STR && (k->wild ? wild(k->v.u.s, v.u.s) : str_ieq(k->v.u.s, v.u.s));
    else if (v.t == T_STR && k->v.t == T_NUM) {
      Val q = to_num(v);
      eq = q.t == T_NUM && q.u.n == k->v.u.n;
    }
    else eq = v.t == k->v.t && (v.t == T_ERR ? v.u.e == k->v.u.e : v.u.n == k->v.u.n);
    return k->op == OP_EQ ? eq : !eq;
  }
  if (v.t != k->v.t || v.t == T_ERR || v.t == T_EMPTY) return 0;
  int c = val_cmp(v, k->v);
  return k->op == OP_LT ? c < 0 : k->op == OP_GT ? c > 0 : k->op == OP_LE ? c <= 0 : c >= 0;
}
static int crit_ok(Crit *k, Val v) {      /* cells with the same text share it, so remember the answer */
  if (v.t != T_STR) return crit_test(k, v);
  if (k->freed != g_str_freed) {
    memset(k->seen, 0, sizeof k->seen);
    k->freed = g_str_freed;
  }
  unsigned h = (unsigned)((uintptr_t)v.u.s >> 4) * 0x9E3779B1u >> 27;
  if (k->seen[h] != v.u.s) {
    k->ok[h] = (uint8_t)crit_test(k, v);
    k->seen[h] = v.u.s;
  }
  return k->ok[h];
}
/* pairs of (range, criterion) in a[0..n); mode: 0 count 1 sum 2 average 3 max 4 min */
static Val ifs(Ctx *x, Val target, Val *a, int n, int mode) {
  int R, C, r1, c1, np = n / 2, R0;
  val_dims(a[0], &R, &C);
  for (int i = 0; i < np; i++) {
    val_dims(a[i * 2], &r1, &c1);
    if (r1 != R || c1 != C) return v_err(E_VALUE);
  }
  Crit *k = ar_alloc(sizeof(Crit) * (size_t)np);
  for (int i = 0; i < np; i++) k[i] = crit(scalar(x, a[i * 2 + 1]));
  R0 = R;
  int lim = 0, clim = 0;              /* rows below every used range cannot matter, except for blank criteria */
  for (int i = 0; i < np; i++) if (a[i * 2].t == T_REF) {
      Range g = ref_clip(a[i * 2].u.r);
      if (g.r1 - g.r0 + 1 > lim) lim = g.r1 - g.r0 + 1;
      if (g.c1 - g.c0 + 1 > clim) clim = g.c1 - g.c0 + 1;
    } else {
      lim = R;
      clim = C;
    }
  if (mode && target.t == T_REF) {
    Range g = ref_clip(target.u.r);
    if (g.r1 - g.r0 + 1 > lim) lim = g.r1 - g.r0 + 1;
    if (g.c1 - g.c0 + 1 > clim) clim = g.c1 - g.c0 + 1;
  }
  if (R > lim) R = lim;
  int Cu = C > clim ? clim : C;
  double s = 0, cnt = 0, best = 0;
  for (int r = 0; r < R; r++) for (int c = 0; c < Cu; c++) {
      int ok = 1;
      for (int i = 0; i < np && ok; i++) ok = crit_ok(&k[i], val_at(x, a[i * 2], r, c));
      ABORTED;
      if (!ok) continue;
      if (!mode) {
        cnt++;
        continue;
      }
      Val v = target.t == T_REF ? cell_value(x, target.u.r->s, target.u.r->g.r0 + r, target.u.r->g.c0 + c) : val_at(x, target, r, c);
      ABORTED;
      if (v.t == T_ERR) return v;
      if (v.t != T_NUM) continue;
      s += v.u.n;
      if (!cnt || (mode == 3 ? v.u.n > best : v.u.n < best)) best = v.u.n;
      cnt++;
    }
  if (!mode) {
    int blank = 1;
    for (int i = 0; i < np; i++) blank &= crit_ok(&k[i], v_empty());
    return v_num(cnt + (blank ? (double)R0 * C - (double)R * Cu : 0));
  }
  if (mode == 2) return cnt ? v_num(s / cnt) : v_err(E_DIV0);
  return v_num(mode == 1 ? s : best);
}
static Val ifs_map(Ctx *x, Val target, Val *a, int n, int mode) {   /* an array of criteria gives an array of results */
  int R = 1, C = 1, r, c;
  if (n & 1) return v_err(E_VALUE);
  for (int i = 0; i < n; i += 2) if (a[i].t != T_REF && a[i].t != T_ARR) return v_err(E_VALUE);
  for (int i = 1; i < n; i += 2) {
    a[i] = deref(x, a[i]);
    ABORTED;
    val_dims(a[i], &r, &c);
    if (r > R) R = r;
    if (c > C) C = c;
  }
  if (R * C == 1) return ifs(x, target, a, n, mode);
  Val o = arr_new(R, C), *b = ar_alloc(sizeof(Val) * (size_t)n);
  if (o.t != T_ARR) return o;
  for (int i = 0; i < R * C; i++) {
    for (int k = 0; k < n; k++) b[k] = k & 1 ? val_at(x, a[k], i / C, i % C) : a[k];
    o.u.a->v[i] = ifs(x, target, b, n, mode);
    ABORTED;
  }
  return o;
}
F(f_countif) {
  return ifs_map(x, a[0], a, n, 0);
}
F(f_sumif) {
  return ifs_map(x, n > 2 ? a[2] : a[0], a, 2, 1);
}
F(f_averageif) {
  return ifs_map(x, n > 2 ? a[2] : a[0], a, 2, 2);
}
F(f_sumifs) {
  return ifs_map(x, a[0], a + 1, n - 1, 1);
}
F(f_averageifs) {
  return ifs_map(x, a[0], a + 1, n - 1, 2);
}
F(f_maxifs) {
  return ifs_map(x, a[0], a + 1, n - 1, 3);
}
F(f_minifs) {
  return ifs_map(x, a[0], a + 1, n - 1, 4);
}

/* ── mathematics ─────────────────────────────────────────────────────── */
#define MATH1(name, e) F(name) { NUM(v, 0, 0); UNUSED; return fin(e); }
MATH1(f_abs, fabs(v)) MATH1(f_sign, (v > 0) - (v < 0)) MATH1(f_exp, exp(v)) MATH1(f_int, floor(v))
MATH1(f_sqrt, v < 0 ? NAN : sqrt(v)) MATH1(f_ln, v <= 0 ? NAN : log(v)) MATH1(f_log10, v <= 0 ? NAN : log10(v))
MATH1(f_sin, sin(v)) MATH1(f_cos, cos(v)) MATH1(f_tan, tan(v)) MATH1(f_asin, asin(v)) MATH1(f_acos, acos(v)) MATH1(f_atan, atan(v))
MATH1(f_sinh, sinh(v)) MATH1(f_cosh, cosh(v)) MATH1(f_tanh, tanh(v)) MATH1(f_asinh, asinh(v)) MATH1(f_acosh, acosh(v)) MATH1(f_atanh, atanh(v))
MATH1(f_degrees, v * 180 / M_PI) MATH1(f_radians, v * M_PI / 180) MATH1(f_sqrtpi, v < 0 ? NAN : sqrt(v * M_PI))
MATH1(f_even, (v < 0 ? -1 : 1) * ceil(fabs(v) / 2) * 2) MATH1(f_odd, (v < 0 ? -1 : 1) * (ceil((fabs(v) - 1) / 2) * 2 + 1 < 1 ? 1 : ceil((fabs(v) - 1) / 2) * 2 + 1))
MATH1(f_fact, v < 0 ? NAN : floor(tgamma(floor(v) + 1) + 0.5))
F(f_pi) {
  UNUSED;
  return v_num(M_PI);
}
F(f_atan2) {
  NUM(p, 0, 0);
  NUM(q, 1, 0);
  UNUSED;
  return p == 0 && q == 0 ? v_err(E_DIV0) : v_num(atan2(q, p));
}
F(f_power) {
  return binop(x, OP_POW, a[0], n > 1 ? a[1] : v_num(1));
}
F(f_log) {
  NUM(v, 0, 0);
  NUM(b, 1, 10);
  UNUSED;
  return v <= 0 || b <= 0 ? v_err(E_NUM) : b == 1 ? v_err(E_DIV0) : v_num(log(v) / log(b));
}
static double round_to(double v, double d, int mode) {       /* 0 half away from zero, 1 up, -1 down */
  double p = pow(10, trunc(d)), q = fabs(v) * p, r;
  if (!isfinite(p) || !isfinite(q) || q > 1e15) return v;
  double eps = q * 1e-15 * 4;                               /* 1.005 * 100 = 100.49999999999999 */
  if (mode == 0) r = floor(q + 0.5 + eps);
  else if (mode > 0) r = ceil(q - eps);
  else r = floor(q + eps);
  r /= p;
  return v < 0 ? -r : r;
}
F(f_round) {
  NUM(v, 0, 0);
  NUM(d, 1, 0);
  UNUSED;
  return fin(round_to(v, d, 0));
}
F(f_roundup) {
  NUM(v, 0, 0);
  NUM(d, 1, 0);
  UNUSED;
  return fin(round_to(v, d, 1));
}
F(f_rounddown) {
  NUM(v, 0, 0);
  NUM(d, 1, 0);
  UNUSED;
  return fin(round_to(v, d, -1));
}
F(f_mround) {
  NUM(v, 0, 0);
  NUM(m, 1, 0);
  UNUSED;
  if (m == 0) return v_num(0);
  if (v * m < 0) return v_err(E_NUM);
  return v_num(floor(v / m + 0.5 + 1e-12) * m);
}
F(f_ceiling) {
  NUM(v, 0, 0);
  NUM(m, 1, 1);
  UNUSED;
  if (m == 0) return v_num(0);
  if (v > 0 && m < 0) return v_err(E_NUM);
  return v_num(ceil(v / m - 1e-12) * m);
}
F(f_floor) {
  NUM(v, 0, 0);
  NUM(m, 1, 1);
  UNUSED;
  if (m == 0) return v_err(E_DIV0);
  if (v > 0 && m < 0) return v_err(E_NUM);
  return v_num(floor(v / m + 1e-12) * m);
}
F(f_ceilmath) {
  NUM(v, 0, 0);
  NUM(m, 1, 1);
  NUM(o, 2, 0);
  UNUSED;
  m = fabs(m);
  return m == 0 ? v_num(0) : v_num(v < 0 && o != 0 ? -ceil(-v / m - 1e-12) * m : ceil(v / m - 1e-12) * m);
}
F(f_floormath) {
  NUM(v, 0, 0);
  NUM(m, 1, 1);
  NUM(o, 2, 0);
  UNUSED;
  m = fabs(m);
  return m == 0 ? v_num(0) : v_num(v < 0 && o != 0 ? -floor(-v / m + 1e-12) * m : floor(v / m + 1e-12) * m);
}
F(f_mod) {
  NUM(v, 0, 0);
  NUM(m, 1, 0);
  UNUSED;
  if (m == 0) return v_err(E_DIV0);
  double r = fmod(v, m);
  if (r != 0 && (r < 0) != (m < 0)) r += m;
  return v_num(r);
}
F(f_quotient) {
  NUM(v, 0, 0);
  NUM(m, 1, 0);
  UNUSED;
  return m == 0 ? v_err(E_DIV0) : v_num(trunc(v / m));
}
static double gcd2(double a, double b) {
  while (b > 0) {
    double t = fmod(a, b);
    a = b;
    b = t;
  }
  return a;
}
F(f_gcd) {
  NUMS(o, 0);
  double g = 0;
  for (int i = 0; i < o.n; i++) {
    if (o.v[i] < 0) return v_err(E_NUM);
    g = gcd2(g, floor(o.v[i]));
  }
  return v_num(g);
}
F(f_lcm) {
  NUMS(o, 0);
  double g = 1;
  for (int i = 0; i < o.n; i++) {
    double v = floor(o.v[i]);
    if (v < 0) return v_err(E_NUM);
    if (v == 0) return v_num(0);
    g = g / gcd2(g, v) * v;
  }
  return fin(g);
}
F(f_combin) {
  NUM(t, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  t = floor(t);
  k = floor(k);
  if (t < 0 || k < 0 || k > t) return v_err(E_NUM);
  double r = 1;
  if (k > t - k) k = t - k;
  for (double i = 1; i <= k && isfinite(r); i++) r = r * (t - k + i) / i;
  return fin(floor(r + 0.5));
}
F(f_permut) {
  NUM(t, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  t = floor(t);
  k = floor(k);
  if (t < 0 || k < 0 || k > t) return v_err(E_NUM);
  double r = 1;
  for (double i = 0; i < k && isfinite(r); i++) r *= t - i;
  return fin(r);
}
F(f_bitand) {
  NUM(p, 0, 0);
  NUM(q, 1, 0);
  UNUSED;
  return p < 0 || q < 0 ? v_err(E_NUM) : v_num((double)((uint64_t)p & (uint64_t)q));
}
F(f_bitor) {
  NUM(p, 0, 0);
  NUM(q, 1, 0);
  UNUSED;
  return p < 0 || q < 0 ? v_err(E_NUM) : v_num((double)((uint64_t)p | (uint64_t)q));
}
F(f_bitxor) {
  NUM(p, 0, 0);
  NUM(q, 1, 0);
  UNUSED;
  return p < 0 || q < 0 ? v_err(E_NUM) : v_num((double)((uint64_t)p ^ (uint64_t)q));
}
static uint64_t rnd(void) {
  static uint64_t s;
  if (!s) s = (uint64_t)time(NULL) * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)&s;
  uint64_t z = (s += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}
static double rnd01(void) {
  return (double)(rnd() >> 11) / 9007199254740992.0;
}
F(f_rand) {
  UNUSED;
  return v_num(rnd01());
}
F(f_randbetween) {
  NUM(p, 0, 0);
  NUM(q, 1, 0);
  UNUSED;
  p = ceil(p);
  q = floor(q);
  return q < p ? v_err(E_NUM) : v_num(p + floor(rnd01() * (q - p + 1)));
}
F(f_randarray) {
  NUM(r, 0, 1);
  NUM(c, 1, 1);
  NUM(p, 2, 0);
  NUM(q, 3, 1);
  BOOL(w, 4, 0);
  UNUSED;
  Val o = arr_new((int)r, (int)c);
  if (o.t == T_ARR) for (int i = 0; i < (int)r * (int)c; i++) o.u.a->v[i] = v_num(w ? ceil(p) + floor(rnd01() * (floor(q) - ceil(p) + 1)) : p + rnd01() * (q - p));
  return o;
}
F(f_sumproduct) {
  int R, C, r, c;
  double s = 0;
  for (int i = 0; i < n; i++) {
    a[i] = deref(x, a[i]);
    ABORTED;
  }
  val_dims(a[0], &R, &C);
  for (int i = 1; i < n; i++) {
    val_dims(a[i], &r, &c);
    if (r != R || c != C) return v_err(E_VALUE);
  }
  for (int k = 0; k < R * C; k++) {
    double p = 1;
    for (int i = 0; i < n; i++) {
      Val v = val_at(x, a[i], k / C, k % C);
      if (v.t == T_ERR) return v;
      p *= v.t == T_NUM ? v.u.n : 0;
    }
    s += p;
  }
  return fin(s);
}
static Val matrix(Ctx *x, Val v, int *R, int *C) {
  v = deref(x, v);
  ABORTED;
  val_dims(v, R, C);
  Val o = arr_new(*R, *C);
  for (int i = 0; i < *R * *C && o.t == T_ARR; i++) {
    Val e = val_at(x, v, i / *C, i % *C);
    if (e.t != T_NUM) return v_err(E_VALUE);
    o.u.a->v[i] = e;
  }
  return o;
}
F(f_mmult) {
  int r, k, k2, c;
  (void)n;
  Val p = matrix(x, a[0], &r, &k), q = matrix(x, a[1], &k2, &c);
  if (p.t == T_ERR) return p;
  if (q.t == T_ERR) return q;
  if (k != k2) return v_err(E_VALUE);
  Val o = arr_new(r, c);
  for (int i = 0; i < r; i++) for (int j = 0; j < c; j++) {
      double s = 0;
      for (int t = 0; t < k; t++) s += p.u.a->v[i * k + t].u.n * q.u.a->v[t * c + j].u.n;
      o.u.a->v[i * c + j] = v_num(s);
    }
  return o;
}
static double gauss(double *m, int n, int w) {               /* reduces n rows of width w; returns the determinant */
  double det = 1;
  for (int i = 0; i < n; i++) {
    int p = i;
    for (int r = i + 1; r < n; r++) if (fabs(m[r * w + i]) > fabs(m[p * w + i])) p = r;
    if (fabs(m[p * w + i]) < 1e-14) return 0;
    if (p != i) {
      for (int c = 0; c < w; c++) {
        double t = m[i * w + c];
        m[i * w + c] = m[p * w + c];
        m[p * w + c] = t;
      }
      det = -det;
    }
    double d = m[i * w + i];
    det *= d;
    for (int c = 0; c < w; c++) m[i * w + c] /= d;
    for (int r = 0; r < n; r++) if (r != i) {
        double f = m[r * w + i];
        if (f != 0) for (int c = 0; c < w; c++) m[r * w + c] -= f * m[i * w + c];
      }
  }
  return det;
}
static Val invdet(Ctx *x, Val v, int inv) {
  int r, c;
  v = matrix(x, v, &r, &c);
  if (v.t == T_ERR) return v;
  if (r != c || r > 500) return v_err(E_VALUE);
  int w = inv ? 2 * r : r;
  double *m = ar_alloc(sizeof(double) * (size_t)(r * w));
  for (int i = 0; i < r; i++) for (int j = 0; j < w; j++) m[i * w + j] = j < r ? v.u.a->v[i * r + j].u.n : j - r == i;
  double d = gauss(m, r, w);
  if (!inv) return v_num(d);
  if (d == 0) return v_err(E_NUM);
  for (int i = 0; i < r * r; i++) v.u.a->v[i] = v_num(m[i / r * w + r + i % r]);
  return v;
}
F(f_mdeterm) {
  (void)n;
  return invdet(x, a[0], 0);
}
F(f_minverse) {
  (void)n;
  return invdet(x, a[0], 1);
}
static Val to_base(double v, int b, int pad) {
  char t[80];
  int k = 79;
  uint64_t u = (uint64_t)v;
  t[k] = 0;
  do {
    t[--k] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[u % (unsigned)b];
    u /= (unsigned)b;
  }
  while (u && k > 0);
  while (79 - k < pad && k > 0) t[--k] = '0';
  return v_str(ar_strn(t + k, (size_t)(79 - k)));
}
static Val from_base(const char *s, int b) {
  double v = 0;
  for (; *s; s++) {
    int d = isdigit((unsigned char)*s) ? *s - '0' : isalpha((unsigned char)*s) ? toupper((unsigned char)*s) - 'A' + 10 : 99;
    if (d >= b) return v_err(E_NUM);
    v = v * b + d;
  }
  return v_num(v);
}
F(f_base) {
  NUM(v, 0, 0);
  NUM(b, 1, 10);
  NUM(p, 2, 0);
  UNUSED;
  return v < 0 || b < 2 || b > 36 || v > 9e15 || p > 70 ? v_err(E_NUM) : to_base(floor(v), (int)b, (int)p);
}
F(f_decimal) {
  STR(s, 0, "");
  NUM(b, 1, 10);
  UNUSED;
  return b < 2 || b > 36 ? v_err(E_NUM) : from_base(s, (int)b);
}
static Val dec2(Val *a, int n, int b, double lim) {
  NUM(v, 0, 0);
  NUM(p, 1, 0);
  v = trunc(v);
  if (v < -lim || v >= lim || p < 0 || p > 10) return v_err(E_NUM);
  return to_base(v < 0 ? v + 2 * lim : v, b, v < 0 ? 10 : (int)p);
}
static Val dec_from(Val *a, int n, int b, double lim) {
  STR(s, 0, "");
  if (strlen(s) > 10) return v_err(E_NUM);
  Val v = from_base(s, b);
  if (v.t == T_NUM && v.u.n >= lim) v.u.n -= 2 * lim;
  return v;
}
F(f_dec2bin) {
  (void)x;
  return dec2(a, n, 2, 512);
}
F(f_dec2oct) {
  (void)x;
  return dec2(a, n, 8, 536870912.0);
}
F(f_dec2hex) {
  (void)x;
  return dec2(a, n, 16, 549755813888.0);
}
F(f_bin2dec) {
  (void)x;
  return dec_from(a, n, 2, 512);
}
F(f_oct2dec) {
  (void)x;
  return dec_from(a, n, 8, 536870912.0);
}
F(f_hex2dec) {
  (void)x;
  return dec_from(a, n, 16, 549755813888.0);
}
F(f_roman) {
  NUM(v, 0, 0);
  UNUSED;
  static const int k[] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
  static const char *const t[] = { "M", "CM", "D", "CD", "C", "XC", "L", "XL", "X", "IX", "V", "IV", "I" };
  char o[64] = "";
  int i = (int)v;
  if (i < 0 || i > 3999) return v_err(E_VALUE);
  for (int j = 0; j < 13; j++) while (i >= k[j]) {
      strcat(o, t[j]);
      i -= k[j];
    }
  return v_str(ar_strn(o, strlen(o)));
}

/* ── logic ───────────────────────────────────────────────────────────── */
static Val logic(Ctx *x, Val *a, int n, int mode) {          /* 0 and, 1 or, 2 xor */
  int seen = 0, acc = mode == 0;
  for (int i = 0; i < n; i++) {
    Val v = deref(x, a[i]);
    int R, C, b, arr = a[i].t == T_REF || v.t == T_ARR;
    ABORTED;
    val_dims(v, &R, &C);
    for (int k = 0; k < R * C; k++) {
      Val e = val_at(x, v, k / C, k % C);
      if (arr && (e.t == T_STR || e.t == T_EMPTY)) continue;
      int er = to_bool(e, &b);
      if (er) return v_err(er);
      seen = 1;
      acc = mode == 0 ? acc && b : mode == 1 ? acc || b : acc ^ b;
    }
  }
  return seen ? v_bool(acc) : v_err(E_VALUE);
}
F(f_and) {
  return logic(x, a, n, 0);
}
F(f_or) {
  return logic(x, a, n, 1);
}
F(f_xor) {
  return logic(x, a, n, 2);
}
F(f_not) {
  BOOL(b, 0, 0);
  UNUSED;
  return v_bool(!b);
}
F(f_true) {
  UNUSED;
  return v_bool(1);
}
F(f_false) {
  UNUSED;
  return v_bool(0);
}
static Val l_if(Ctx *x, Node *c) {
  Val t = deref(x, eval(x, c->a[0]));
  int b;
  ABORTED;
  if (t.t != T_ARR) {
    int e = to_bool(t, &b);
    if (e) return v_err(e);
    if (b) return c->a[1]->k == N_MISSING ? v_num(0) : eval(x, c->a[1]);
    return c->n > 2 ? (c->a[2]->k == N_MISSING ? v_num(0) : eval(x, c->a[2])) : v_bool(0);
  }
  Val p = deref(x, eval(x, c->a[1])), q = c->n > 2 ? deref(x, eval(x, c->a[2])) : v_bool(0);
  ABORTED;
  int R, C, r, k;
  val_dims(t, &R, &C);
  val_dims(p, &r, &k);
  if (r > R) R = r;
  if (k > C) C = k;
  val_dims(q, &r, &k);
  if (r > R) R = r;
  if (k > C) C = k;
  Val o = arr_new(R, C);
  for (int i = 0; i < R * C && o.t == T_ARR; i++) {
    int e = to_bool(val_at(x, t, i / C, i % C), &b);
    o.u.a->v[i] = e ? v_err(e) : val_at(x, b ? p : q, i / C, i % C);
  }
  return o;
}
static Val iferr(Ctx *x, Node *c, int na) {
  Val v = deref(x, eval(x, c->a[0]));
  ABORTED;
#define BAD(q) ((q).t == T_ERR && (!na || (q).u.e == E_NA))
  if (v.t != T_ARR) return BAD(v) ? eval(x, c->a[1]) : v;
  int hit = 0, m = v.u.a->rows * v.u.a->cols;
  for (int i = 0; i < m; i++) hit |= BAD(v.u.a->v[i]);
  if (!hit) return v;
  Val alt = deref(x, eval(x, c->a[1])), o = arr_new(v.u.a->rows, v.u.a->cols);
  ABORTED;
  for (int i = 0; i < m; i++) o.u.a->v[i] = BAD(v.u.a->v[i]) ? val_at(x, alt, i / v.u.a->cols, i % v.u.a->cols) : v.u.a->v[i];
  return o;
}
static Val l_iferror(Ctx *x, Node *c) {
  return iferr(x, c, 0);
}
static Val l_ifna(Ctx *x, Node *c) {
  return iferr(x, c, 1);
}
static Val l_ifs(Ctx *x, Node *c) {
  for (int i = 0; i + 1 < c->n; i += 2) {
    int b, e = to_bool(scalar(x, eval(x, c->a[i])), &b);
    ABORTED;
    if (e) return v_err(e);
    if (b) return eval(x, c->a[i + 1]);
  }
  return v_err(E_NA);
}
static Val l_switch(Ctx *x, Node *c) {
  Val v = scalar(x, eval(x, c->a[0]));
  ABORTED;
  if (v.t == T_ERR) return v;
  int i;
  for (i = 1; i + 1 < c->n; i += 2) {
    Val k = scalar(x, eval(x, c->a[i]));
    ABORTED;
    if (k.t != T_ERR && val_cmp(v, k) == 0) return eval(x, c->a[i + 1]);
  }
  return i < c->n ? eval(x, c->a[i]) : v_err(E_NA);
}
static Val l_choose(Ctx *x, Node *c) {
  Val v = to_num(scalar(x, eval(x, c->a[0])));
  ABORTED;
  if (v.t == T_ERR) return v;
  int i = (int)v.u.n;
  return i < 1 || i >= c->n ? v_err(E_VALUE) : eval(x, c->a[i]);
}
static Val l_let(Ctx *x, Node *c) {
  Env *save = x->env;
  if (!(c->n & 1)) return v_err(E_VALUE);
  for (int i = 0; i + 1 < c->n; i += 2) {
    if (c->a[i]->k != N_NAME) {
      x->env = save;
      return v_err(E_NAME);
    }
    Env *e = ar_alloc(sizeof *e);
    e->name = c->a[i]->str;
    e->v = eval(x, c->a[i + 1]);
    e->up = x->env;
    x->env = e;
  }
  Val v = eval(x, c->a[c->n - 1]);
  x->env = save;
  return v;
}
static Val l_lambda(Ctx *x, Node *c) {
  Val v;
  Lambda *l = ar_alloc(sizeof *l);
  l->n = c->n - 1;
  l->param = ar_alloc(sizeof(char *) * (size_t)c->n);
  for (int i = 0; i < l->n; i++) {
    if (c->a[i]->k != N_NAME) return v_err(E_VALUE);
    l->param[i] = c->a[i]->str;
  }
  l->body = c->a[c->n - 1];
  l->env = x->env;
  l->dr = x->dr;
  l->dc = x->dc;
  v.t = T_FN;
  v.u.f = l;
  return v;
}
F(f_map) {
  int R = 1, C = 1, r, c;
  for (int i = 0; i < n - 1; i++) {
    a[i] = deref(x, a[i]);
    ABORTED;
    val_dims(a[i], &r, &c);
    if (r > R) R = r;
    if (c > C) C = c;
  }
  Val o = arr_new(R, C), *b = ar_alloc(sizeof(Val) * (size_t)n);
  for (int k = 0; k < R * C && o.t == T_ARR; k++) {
    for (int i = 0; i < n - 1; i++) b[i] = val_at(x, a[i], k / C, k % C);
    o.u.a->v[k] = scalar(x, lambda_call(x, a[n - 1], b, n - 1));
    ABORTED;
  }
  return o;
}
static Val fold(Ctx *x, Val *a, int scan) {
  int R, C;
  Val acc = deref(x, a[0]), v = deref(x, a[1]), b[2];
  ABORTED;
  val_dims(v, &R, &C);
  Val o = scan ? arr_new(R, C) : v_empty();
  for (int k = 0; k < R * C; k++) {
    b[0] = acc;
    b[1] = val_at(x, v, k / C, k % C);
    acc = deref(x, lambda_call(x, a[2], b, 2));
    ABORTED;
    if (scan) o.u.a->v[k] = scalar(x, acc);
  }
  return scan ? o : acc;
}
F(f_reduce) {
  (void)n;
  return fold(x, a, 0);
}
F(f_scan) {
  (void)n;
  return fold(x, a, 1);
}
static Val slice(Ctx *x, Val v, int r0, int c0, int R, int C) {
  Val o = arr_new(R, C);
  if (o.t == T_ARR) for (int i = 0; i < R * C; i++) o.u.a->v[i] = val_at(x, v, r0 + i / C, c0 + i % C);
  return o;
}
static Val by(Ctx *x, Val *a, int rows) {
  int R, C;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  Val o = rows ? arr_new(R, 1) : arr_new(1, C);
  for (int i = 0; i < (rows ? R : C); i++) {
    Val s = rows ? slice(x, v, i, 0, 1, C) : slice(x, v, 0, i, R, 1);
    o.u.a->v[i] = scalar(x, lambda_call(x, a[1], &s, 1));
    ABORTED;
  }
  return o;
}
F(f_byrow) {
  (void)n;
  return by(x, a, 1);
}
F(f_bycol) {
  (void)n;
  return by(x, a, 0);
}
F(f_makearray) {
  NUM(r, 0, 1);
  NUM(c, 1, 1);
  Val o = arr_new((int)r, (int)c), b[2];
  for (int k = 0; o.t == T_ARR && k < (int)r * (int)c; k++) {
    b[0] = v_num(k / (int)c + 1);
    b[1] = v_num(k % (int)c + 1);
    o.u.a->v[k] = scalar(x, lambda_call(x, a[2], b, 2));
    ABORTED;
  }
  return o;
}

/* ── lookup and arrays ───────────────────────────────────────────────── */
static int vec_len(Val v) {
  int r, c;
  if (v.t == T_REF) {
    Range g = ref_clip(v.u.r);
    r = g.r1 - g.r0 + 1;
    c = g.c1 - g.c0 + 1;
    if (v.u.r->g.r0 == v.u.r->g.r1) return c;
    return r;
  }
  val_dims(v, &r, &c);
  return r == 1 ? c : r;
}
static Val vec_at(Ctx *x, Val v, int i) {
  int r, c;
  val_dims(v, &r, &c);
  return r == 1 ? val_at(x, v, 0, i) : val_at(x, v, i, 0);
}
/* Tables for exact lookups in part of a column, made when it is searched a second time. They
 * hold for one value of the column's change counter. */
typedef struct {
  const Sheet *s;
  int c, r0, len, cap, tick;
  uint32_t edits;
  int *slot;
} Lut;
static Lut g_lut[8];
static int g_tick;
static void lut_clear(void) {
  for (int i = 0; i < 8; i++) if (g_lut[i].s) {
      free(g_lut[i].slot);
      memset(&g_lut[i], 0, sizeof g_lut[i]);
    }
}
static uint32_t val_hash(Val v) {
  uint64_t h = (uint64_t)v.t;
  if (v.t == T_STR) for (const char *p = v.u.s; *p; p++) h = (h ^ (uint64_t)tolower((unsigned char)*p)) * 1099511628211ull;
  else {
    double d = v.u.n + 0.0;
    memcpy(&h, &d, 8);
    h = (h ^ (uint64_t)v.t) * 0x9E3779B97F4A7C15ull;
  }
  return (uint32_t)(h ^ h >> 32);
}
static int lut_find(Ctx *x, Val key, Sheet *s, int c, int r0, int len) {      /* -2: search yourself */
  if (len < 32 || c >= s->ncc) return -2;
  Lut *l = NULL, *old = &g_lut[0];
  for (int i = 0; i < 8; i++) {
    if (g_lut[i].s == s && g_lut[i].c == c && g_lut[i].r0 == r0 && g_lut[i].len == len) l = &g_lut[i];
    if (g_lut[i].tick < old->tick) old = &g_lut[i];
  }
  if (!l || (l->edits != s->cc[c].edits)) {
    if (!l) l = old;
    free(l->slot);
    *l = (Lut) {
      s, c, r0, len, 0, ++g_tick, s->cc[c].edits, NULL
    };
    return -2;
  }
  l->tick = ++g_tick;
  if (!l->slot) {
    for (int i = 0; i < len; i++) {
      cell_value(x, s, r0 + i, c);
      if (g_abort) return -1;
    }
    if (l->s != s || l->c != c || l->r0 != r0 || l->len != len) return -2;      /* the slot went to a formula on the way */
    l->edits = s->cc[c].edits;
    l->cap = 64;
    while (l->cap < len * 2) l->cap *= 2;
    l->slot = xcalloc((size_t)l->cap, sizeof(int));
    for (int i = 0; i < len; i++) {
      const Cell *k = cell_get(s, r0 + i, c);
      if (!k || k->v.t == T_EMPTY || k->v.t == T_ERR) continue;
      uint32_t h = val_hash(k->v) & (uint32_t)(l->cap - 1);
      for (; l->slot[h]; h = (h + 1) & (uint32_t)(l->cap - 1)) {
        const Cell *q = cell_get(s, r0 + l->slot[h] - 1, c);
        if (q->v.t == k->v.t && !val_cmp(q->v, k->v)) break;
      }
      if (!l->slot[h]) l->slot[h] = i + 1;
    }
  }
  for (uint32_t h = val_hash(key) & (uint32_t)(l->cap - 1); l->slot[h]; h = (h + 1) & (uint32_t)(l->cap - 1)) {
    const Cell *q = cell_get(s, r0 + l->slot[h] - 1, c);
    if (q && q->v.t == key.t && !val_cmp(q->v, key)) return l->slot[h] - 1;
  }
  return -1;
}
/* mode: 0 exact, -1 exact or next smaller, 1 exact or next larger, 2 wildcard; step: 1 or -1 */
static int find_in(Ctx *x, Val key, Val v, int col, int vert, int len, int mode, int step) {
  int best = -1;
  Val bv = v_empty();
  if (key.t == T_EMPTY) key = v_num(0);
  if (mode == 0 && vert && step > 0 && v.t == T_REF && (key.t == T_NUM || key.t == T_STR || key.t == T_BOOL)) {
    int i = lut_find(x, key, v.u.r->s, v.u.r->g.c0 + col, v.u.r->g.r0, len);
    if (i > -2) return i;
  }
  for (int k = 0; k < len; k++) {
    int i = step > 0 ? k : len - 1 - k;
    Val e = vert ? val_at(x, v, i, col) : val_at(x, v, col, i);
    if (g_abort) return -1;
    if (e.t == T_EMPTY || e.t == T_ERR || (e.t != key.t && !(mode == 2))) continue;
    if (mode == 2 && key.t == T_STR ? e.t == T_STR && wild(key.u.s, e.u.s) : e.t == key.t && val_cmp(e, key) == 0) return i;
    if (mode == 0 || mode == 2) continue;
    int c = val_cmp(e, key);
    if ((mode < 0 ? c < 0 : c > 0) && (best < 0 || (mode < 0 ? val_cmp(e, bv) > 0 : val_cmp(e, bv) < 0))) {
      best = i;
      bv = e;
    }
  }
  return best;
}
static int sorted_in(Ctx *x, Val key, Val v, int col, int vert, int len) {   /* last value <= key */
  int hit = -1;
  if (key.t == T_EMPTY) key = v_num(0);
  for (int i = 0; i < len; i++) {
    Val e = vert ? val_at(x, v, i, col) : val_at(x, v, col, i);
    if (g_abort) return -1;
    if (e.t != key.t) continue;
    if (val_cmp(e, key) > 0) break;
    hit = i;
  }
  return hit;
}
static Val hv(Ctx *x, Val *a, int n, int vert) {
  NUM(k, 2, 1);
  BOOL(ap, 3, 1);
  int R, C;
  if (a[1].t != T_REF && a[1].t != T_ARR) return v_err(E_VALUE);
  val_dims(a[1], &R, &C);
  int len = vert ? R : C, other = vert ? C : R, i = (int)k - 1;
  if (i < 0) return v_err(E_VALUE);
  if (i >= other) return v_err(E_REF);
  if (a[1].t == T_REF) {
    Range g = ref_clip(a[1].u.r);
    len = vert ? g.r1 - g.r0 + 1 : g.c1 - g.c0 + 1;
  }
  int at = ap ? sorted_in(x, a[0], a[1], 0, vert, len)
           : find_in(x, a[0], a[1], 0, vert, len, a[0].t == T_STR && strpbrk(a[0].u.s, "*?~") ? 2 : 0, 1);
  ABORTED;
  if (at < 0) return v_err(E_NA);
  return vert ? val_at(x, a[1], at, i) : val_at(x, a[1], i, at);
}
F(f_vlookup) {
  return hv(x, a, n, 1);
}
F(f_hlookup) {
  return hv(x, a, n, 0);
}
F(f_match) {
  NUM(m, 2, 1);
  int R, C;
  val_dims(a[1], &R, &C);
  if (R > 1 && C > 1) return v_err(E_NA);
  int len = vec_len(a[1]), vert = R > 1 || C == 1, i;
  if (m > 0) i = sorted_in(x, a[0], a[1], 0, vert, len);
  else if (m == 0) i = find_in(x, a[0], a[1], 0, vert, len, a[0].t == T_STR && strpbrk(a[0].u.s, "*?~") ? 2 : 0, 1);
  else i = find_in(x, a[0], a[1], 0, vert, len, 1, 1);
  ABORTED;
  return i < 0 ? v_err(E_NA) : v_num(i + 1);
}
F(f_xmatch) {
  NUM(m, 2, 0);
  NUM(d, 3, 1);
  int R, C;
  val_dims(a[1], &R, &C);
  int i = find_in(x, a[0], a[1], 0, R > 1 || C == 1, vec_len(a[1]), (int)m, d < 0 ? -1 : 1);
  ABORTED;
  return i < 0 ? v_err(E_NA) : v_num(i + 1);
}
F(f_lookup) {
  int R, C, i;
  val_dims(a[1], &R, &C);
  int vert = R >= C;
  i = sorted_in(x, a[0], a[1], 0, vert, a[1].t == T_REF ? (vert ? ref_clip(a[1].u.r).r1 - a[1].u.r->g.r0 + 1 : ref_clip(a[1].u.r).c1 - a[1].u.r->g.c0 + 1) : vert ? R : C);
  ABORTED;
  if (i < 0) return v_err(E_NA);
  if (n > 2) return vec_at(x, a[2], i);
  return vert ? val_at(x, a[1], i, C - 1) : val_at(x, a[1], R - 1, i);
}
static Val l_xlookup(Ctx *x, Node *c) {
  Val v[6];
  int R, C, R2, C2;
  for (int i = 0; i < 6; i++) v[i] = i < c->n && i != 3 ? eval(x, c->a[i]) : v_empty();
  ABORTED;
  Val key = deref(x, v[0]), m = to_num(scalar(x, v[4])), d = to_num(scalar(x, v[5]));
  ABORTED;
  if (m.t == T_ERR) return m;
  val_dims(v[1], &R, &C);
  val_dims(v[2], &R2, &C2);
  int vert = R > 1 || C == 1, len = vec_len(v[1]);
  if (vert ? R2 != R : C2 != C) return v_err(E_VALUE);
  int kr, kc;
  val_dims(key, &kr, &kc);
  Val o = kr * kc > 1 ? arr_new(kr, kc) : v_empty();
  for (int k = 0; k < kr * kc; k++) {
    Val key1 = val_at(x, key, k / kc, k % kc), r;
    if (key1.t == T_ERR) r = key1;
    else {
      int i = find_in(x, key1, v[1], 0, vert, len, (int)m.u.n, d.t == T_NUM && d.u.n < 0 ? -1 : 1);
      ABORTED;
      if (i < 0) r = c->n > 3 && c->a[3]->k != N_MISSING ? eval(x, c->a[3]) : v_err(E_NA);
      else if (kr * kc > 1 || (vert ? C2 : R2) == 1) r = vert ? val_at(x, v[2], i, 0) : val_at(x, v[2], 0, i);
      else if (v[2].t == T_REF) {
        Range g = v[2].u.r->g;
        r = ref_val(v[2].u.r->s, vert ? mk_range(g.r0 + i, g.c0, g.r0 + i, g.c1) : mk_range(g.r0, g.c0 + i, g.r1, g.c0 + i));
      }
      else r = vert ? slice(x, v[2], i, 0, 1, C2) : slice(x, v[2], 0, i, R2, 1);
    }
    if (kr * kc == 1) return r;
    o.u.a->v[k] = scalar(x, r);
  }
  return o;
}
F(f_index) {
  int R, C;
  NUM(r, 1, 0);
  NUM(c, 2, 0);
  val_dims(a[0], &R, &C);
  if (n == 2 && R == 1 && C > 1) {
    c = r;
    r = 1;
  }
  if (r < 0 || c < 0) return v_err(E_VALUE);
  if (r > R || c > C) return v_err(E_REF);
  int r0 = r ? (int)r - 1 : 0, r1 = r ? r0 : R - 1, c0 = c ? (int)c - 1 : 0, c1 = c ? c0 : C - 1;
  if (a[0].t == T_REF) {
    Range g = a[0].u.r->g;
    return ref_val(a[0].u.r->s, mk_range(g.r0 + r0, g.c0 + c0, g.r0 + r1, g.c0 + c1));
  }
  return r0 == r1 && c0 == c1 ? val_at(x, a[0], r0, c0) : slice(x, a[0], r0, c0, r1 - r0 + 1, c1 - c0 + 1);
}
F(f_offset) {
  if (a[0].t != T_REF) return v_err(E_VALUE);
  Range g = a[0].u.r->g;
  (void)x;
  NUM(r, 1, 0);
  NUM(c, 2, 0);
  NUM(h, 3, g.r1 - g.r0 + 1);
  NUM(w, 4, g.c1 - g.c0 + 1);
  int r0 = g.r0 + (int)r, c0 = g.c0 + (int)c;
  if (h == 0 || w == 0) return v_err(E_REF);
  if (h < 0) {
    r0 += (int)h + 1;
    h = -h;
  }
  if (w < 0) {
    c0 += (int)w + 1;
    w = -w;
  }
  if (r0 < 0 || c0 < 0 || r0 + h > MAX_ROWS || c0 + w > MAX_COLS) return v_err(E_REF);
  return ref_val(a[0].u.r->s, mk_range(r0, c0, r0 + (int)h - 1, c0 + (int)w - 1));
}
F(f_indirect) {
  STR(s, 0, "");
  Ref r;
  return resolve_ref(x->b, x->s, s, &r) ? ref_val(r.s, r.g) : v_err(E_REF);
}
static Val seq(int from, int cnt, int vert) {
  Val o = vert ? arr_new(cnt, 1) : arr_new(1, cnt);
  for (int i = 0; i < cnt && o.t == T_ARR; i++) o.u.a->v[i] = v_num(from + i);
  return o;
}
F(f_row) {
  if (!n) return v_num(x->r + 1);
  if (a[0].t != T_REF) return v_err(E_VALUE);
  Range g = a[0].u.r->g;
  return g.r0 == g.r1 ? v_num(g.r0 + 1) : seq(g.r0 + 1, g.r1 - g.r0 + 1, 1);
}
F(f_column) {
  if (!n) return v_num(x->c + 1);
  if (a[0].t != T_REF) return v_err(E_VALUE);
  Range g = a[0].u.r->g;
  return g.c0 == g.c1 ? v_num(g.c0 + 1) : seq(g.c0 + 1, g.c1 - g.c0 + 1, 0);
}
F(f_rows) {
  int r, c;
  UNUSED;
  if (a[0].t == T_ERR) return a[0];
  val_dims(a[0], &r, &c);
  return v_num(r);
}
F(f_columns) {
  int r, c;
  UNUSED;
  if (a[0].t == T_ERR) return a[0];
  val_dims(a[0], &r, &c);
  return v_num(c);
}
F(f_address) {
  NUM(r, 0, 1);
  NUM(c, 1, 1);
  NUM(m, 2, 1);
  STR(sh, 4, "");
  UNUSED;
  if (r < 1 || c < 1 || r > MAX_ROWS || c > MAX_COLS) return v_err(E_VALUE);
  uint8_t ab[4] = { m == 1 || m == 2, m == 1 || m == 3, 0, 0 };
  char t[64], q[160], o[256];
  ref_text(t, sizeof t, mk_range((int)r - 1, (int)c - 1, (int)r - 1, (int)c - 1), ab, 1);
  if (*sh) sheet_quote(sh, q, sizeof q);
  snprintf(o, sizeof o, "%s%s%s", *sh ? q : "", *sh ? "!" : "", t);
  return v_str(ar_strn(o, strlen(o)));
}
F(f_transpose) {
  int R, C;
  (void)n;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  Val o = arr_new(C, R);
  for (int i = 0; i < R * C && o.t == T_ARR; i++) o.u.a->v[(i % C) * R + i / C] = val_at(x, v, i / C, i % C);
  return o;
}
F(f_sequence) {
  NUM(r, 0, 1);
  NUM(c, 1, 1);
  NUM(s, 2, 1);
  NUM(d, 3, 1);
  UNUSED;
  Val o = arr_new((int)r, (int)c);
  if (o.t == T_ARR) for (int i = 0; i < (int)r * (int)c; i++) o.u.a->v[i] = v_num(s + i * d);
  return o;
}
static Val pick(Ctx *x, Val v, const int *idx, int cnt, int rows) {        /* rows or columns by index */
  int R, C;
  val_dims(v, &R, &C);
  if (!cnt) return v_err(E_CALC);
  Val o = rows ? arr_new(cnt, C) : arr_new(R, cnt);
  if (o.t != T_ARR) return o;
  for (int i = 0; i < cnt; i++) for (int k = 0; k < (rows ? C : R); k++) {
      if (rows) o.u.a->v[i * C + k] = val_at(x, v, idx[i], k);
      else o.u.a->v[k * cnt + i] = val_at(x, v, k, idx[i]);
    }
  return o;
}
F(f_filter) {
  int R, C, r, c, cnt = 0, b;
  Val v = deref(x, a[0]), m = deref(x, a[1]);
  ABORTED;
  if (m.t == T_ERR) return m;
  val_dims(v, &R, &C);
  val_dims(m, &r, &c);
  int rows = c == 1 && r == R, len = rows ? R : C;
  if (!rows && !(r == 1 && c == C)) return v_err(E_VALUE);
  int *idx = ar_alloc(sizeof(int) * (size_t)len);
  for (int i = 0; i < len; i++) {
    int e = to_bool(rows ? val_at(x, m, i, 0) : val_at(x, m, 0, i), &b);
    if (e) return v_err(e);
    if (b) idx[cnt++] = i;
  }
  if (!cnt) return n > 2 ? a[2] : v_err(E_CALC);
  return pick(x, v, idx, cnt, rows);
}
static struct {
  Ctx *x;
  Val key[8];
  int desc[8], n, rows;
} g_sort;
static int sort_idx(const void *p, const void *q) {
  int i = *(const int *)p, j = *(const int *)q;
  for (int k = 0; k < g_sort.n; k++) {
    Val a = g_sort.rows ? val_at(g_sort.x, g_sort.key[k], i, 0) : val_at(g_sort.x, g_sort.key[k], 0, i);
    Val b = g_sort.rows ? val_at(g_sort.x, g_sort.key[k], j, 0) : val_at(g_sort.x, g_sort.key[k], 0, j);
    if ((a.t == T_EMPTY) != (b.t == T_EMPTY)) return a.t == T_EMPTY ? 1 : -1;
    int c = val_cmp(a, b);
    if (c) return g_sort.desc[k] ? -c : c;
  }
  return i - j;
}
static Val sort_run(Ctx *x, Val v, int rows) {
  int R, C;
  val_dims(v, &R, &C);
  int len = rows ? R : C, *idx = ar_alloc(sizeof(int) * (size_t)len);
  for (int i = 0; i < len; i++) idx[i] = i;
  g_sort.x = x;
  g_sort.rows = rows;
  qsort(idx, (size_t)len, sizeof(int), sort_idx);
  return pick(x, v, idx, len, rows);
}
F(f_sort) {
  NUM(k, 1, 1);
  NUM(o, 2, 1);
  BOOL(bycol, 3, 0);
  int R, C;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  if (k < 1 || k > (bycol ? R : C)) return v_err(E_VALUE);
  g_sort.n = 1;
  g_sort.desc[0] = o < 0;
  g_sort.key[0] = bycol ? slice(x, v, (int)k - 1, 0, 1, C) : slice(x, v, 0, (int)k - 1, R, 1);
  return sort_run(x, v, !bycol);
}
F(f_sortby) {
  int R, C, r, c, m = 0, rows = 1;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  for (int i = 1; i < n && m < 8; i += 2) {
    Val k = deref(x, a[i]), o = i + 1 < n ? to_num(scalar(x, a[i + 1])) : v_num(1);
    ABORTED;
    if (o.t == T_ERR) return o;
    val_dims(k, &r, &c);
    rows = c == 1;
    if (rows ? r != R : c != C || r != 1) return v_err(E_VALUE);
    g_sort.key[m] = k;
    g_sort.desc[m++] = o.u.n < 0;
  }
  g_sort.n = m;
  return sort_run(x, v, rows);
}
F(f_unique) {
  BOOL(bycol, 1, 0);
  BOOL(once, 2, 0);
  int R, C, cnt = 0;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  int len = bycol ? C : R, w = bycol ? R : C, *idx = ar_alloc(sizeof(int) * (size_t)len), *seen = ar_alloc(sizeof(int) * (size_t)len);
  for (int i = 0; i < len; i++) {
    int k, j = 0;
    for (k = 0; k < cnt; k++) {
      for (j = 0; j < w; j++) {
        Val p = bycol ? val_at(x, v, j, i) : val_at(x, v, i, j), q = bycol ? val_at(x, v, j, idx[k]) : val_at(x, v, idx[k], j);
        if (p.t != q.t || val_cmp(p, q)) break;
      }
      if (j == w) break;
    }
    if (k < cnt) seen[k]++;
    else {
      idx[cnt] = i;
      seen[cnt++] = 1;
    }
  }
  if (once) {
    int m = 0;
    for (int i = 0; i < cnt; i++) if (seen[i] == 1) idx[m++] = idx[i];
    cnt = m;
  }
  return pick(x, v, idx, cnt, !bycol);
}
static Val takedrop(Ctx *x, Val *a, int n, int drop) {
  int R, C;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  NUM(r, 1, drop ? 0 : R);
  NUM(c, 2, drop ? 0 : C);
  int r0 = 0, r1 = R, c0 = 0, c1 = C;
#define TD(k, lo, hi, N) if (drop) { if (k >= 0) lo = (int)k; else hi = N + (int)k; } else { if (k >= 0) hi = k < N ? (int)k : N; else lo = -k < N ? N + (int)k : 0; }
  TD(r, r0, r1, R) TD(c, c0, c1, C)
  return r1 <= r0 || c1 <= c0 ? v_err(E_CALC) : slice(x, v, r0, c0, r1 - r0, c1 - c0);
}
F(f_take) {
  return takedrop(x, a, n, 0);
}
F(f_drop) {
  return takedrop(x, a, n, 1);
}
static Val choosers(Ctx *x, Val *a, int n, int rows) {
  int R, C;
  Val v = deref(x, a[0]);
  NUMS(o, 1);
  ABORTED;
  val_dims(v, &R, &C);
  int *idx = ar_alloc(sizeof(int) * (size_t)(o.n + 1)), len = rows ? R : C;
  for (int i = 0; i < o.n; i++) {
    int k = (int)o.v[i];
    if (k < 0) k = len + k + 1;
    if (k < 1 || k > len) return v_err(E_VALUE);
    idx[i] = k - 1;
  }
  return pick(x, v, idx, o.n, rows);
}
F(f_chooserows) {
  return choosers(x, a, n, 1);
}
F(f_choosecols) {
  return choosers(x, a, n, 0);
}
static Val stack(Ctx *x, Val *a, int n, int vert) {
  int R = 0, C = 0, r, c, at = 0;
  for (int i = 0; i < n; i++) {
    a[i] = deref(x, a[i]);
    ABORTED;
    val_dims(a[i], &r, &c);
    if (vert) {
      R += r;
      if (c > C) C = c;
    }
    else {
      C += c;
      if (r > R) R = r;
    }
  }
  Val o = arr_new(R, C);
  if (o.t != T_ARR) return o;
  for (int i = 0; i < R * C; i++) o.u.a->v[i] = v_err(E_NA);
  for (int i = 0; i < n; i++) {
    val_dims(a[i], &r, &c);
    for (int k = 0; k < r * c; k++) o.u.a->v[vert ? (at + k / c) * C + k % c : (k / c) * C + at + k % c] = val_at(x, a[i], k / c, k % c);
    at += vert ? r : c;
  }
  return o;
}
F(f_vstack) {
  return stack(x, a, n, 1);
}
F(f_hstack) {
  return stack(x, a, n, 0);
}
static Val flat(Ctx *x, Val *a, int n, int col) {
  NUM(ign, 1, 0);
  BOOL(bycol, 2, 0);
  int R, C, k = 0;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  Val *t = ar_alloc(sizeof(Val) * (size_t)(R * C));
  for (int i = 0; i < R * C; i++) {
    Val e = bycol ? val_at(x, v, i % R, i / R) : val_at(x, v, i / C, i % C);
    if (((int)ign & 1 && e.t == T_EMPTY) || ((int)ign & 2 && e.t == T_ERR)) continue;
    t[k++] = e;
  }
  Val o = col ? arr_new(k, 1) : arr_new(1, k);
  if (o.t == T_ARR) memcpy(o.u.a->v, t, sizeof(Val) * (size_t)k);
  return o;
}
F(f_tocol) {
  return flat(x, a, n, 1);
}
F(f_torow) {
  return flat(x, a, n, 0);
}
static Val wrap(Ctx *x, Val *a, int n, int rows) {
  NUM(w, 1, 1);
  Val v = deref(x, a[0]), pad = n > 2 ? a[2] : v_err(E_NA);
  ABORTED;
  int len = vec_len(v), k = (int)w;
  if (k < 1) return v_err(E_NUM);
  int m = (len + k - 1) / k;
  Val o = rows ? arr_new(m, k) : arr_new(k, m);
  for (int i = 0; i < m * k && o.t == T_ARR; i++) o.u.a->v[rows ? i : (i % k) * m + i / k] = i < len ? vec_at(x, v, i) : pad;
  return o;
}
F(f_wraprows) {
  return wrap(x, a, n, 1);
}
F(f_wrapcols) {
  return wrap(x, a, n, 0);
}
F(f_expand) {
  int R, C;
  Val v = deref(x, a[0]);
  ABORTED;
  val_dims(v, &R, &C);
  NUM(r, 1, R);
  NUM(c, 2, C);
  if (r < R || c < C) return v_err(E_VALUE);
  Val o = arr_new((int)r, (int)c), pad = n > 3 ? scalar(x, a[3]) : v_err(E_NA);
  for (int i = 0; i < (int)r * (int)c && o.t == T_ARR; i++) o.u.a->v[i] = i / (int)c < R && i % (int)c < C ? val_at(x, v, i / (int)c, i % (int)c) : pad;
  return o;
}
F(f_formulatext) {
  UNUSED;
  if (a[0].t != T_REF) return v_err(E_VALUE);
  Cell *c = cell_get(a[0].u.r->s, a[0].u.r->g.r0, a[0].u.r->g.c0);
  char *f = c ? cell_formula(c) : NULL;
  if (!f) return v_err(E_NA);
  size_t k = strlen(f);
  char *p = ar_alloc(k + 2);
  p[0] = '=';
  memcpy(p + 1, f, k + 1);
  free(f);
  return v_str(p);
}
F(f_hyperlink) {
  (void)x;
  return n > 1 ? a[1] : a[0];
}

/* ── text ────────────────────────────────────────────────────────────── */
static int ulen(const char *s) {
  int n = 0;
  while (*s) {
    utf8_next(&s);
    n++;
  }
  return n;
}
static const char *uskip(const char *s, double n) {
  while (n >= 1 && *s) {
    utf8_next(&s);
    n--;
  }
  return s;
}
F(f_len) {
  STR(s, 0, "");
  UNUSED;
  return v_num(ulen(s));
}
F(f_lenb) {
  STR(s, 0, "");
  UNUSED;
  double k = 0;
  while (*s) k += utf8_next(&s) < 128 ? 1 : 2;
  return v_num(k);
}
F(f_left) {
  STR(s, 0, "");
  NUM(k, 1, 1);
  UNUSED;
  return k < 0 ? v_err(E_VALUE) : v_str(ar_strn(s, (size_t)(uskip(s, k) - s)));
}
F(f_right) {
  STR(s, 0, "");
  NUM(k, 1, 1);
  UNUSED;
  if (k < 0) return v_err(E_VALUE);
  int l = ulen(s);
  return v_str(k >= l ? s : uskip(s, l - floor(k)));
}
F(f_mid) {
  STR(s, 0, "");
  NUM(p, 1, 1);
  NUM(k, 2, 0);
  UNUSED;
  if (p < 1 || k < 0) return v_err(E_VALUE);
  s = uskip(s, floor(p) - 1);
  return v_str(ar_strn(s, (size_t)(uskip(s, k) - s)));
}
static Val casing(Val *a, int n, int mode) {
  STR(s, 0, "");
  char *o = ar_strn(s, strlen(s));
  int word = 0;
  for (char *p = o; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (mode == 0) *p = (char)tolower(c);
    else if (mode == 1) *p = (char)toupper(c);
    else {
      *p = (char)(word ? tolower(c) : toupper(c));
      word = isalpha(c) != 0;
    }
  }
  return v_str(o);
}
F(f_lower) {
  (void)x;
  return casing(a, n, 0);
}
F(f_upper) {
  (void)x;
  return casing(a, n, 1);
}
F(f_proper) {
  (void)x;
  return casing(a, n, 2);
}
F(f_trim) {
  STR(s, 0, "");
  UNUSED;
  char *o = ar_alloc(strlen(s) + 1), *q = o;
  while (*s == ' ') s++;
  for (; *s; s++) if (*s != ' ' || (s[1] && s[1] != ' ')) *q++ = *s;
  *q = 0;
  return v_str(o);
}
F(f_clean) {
  STR(s, 0, "");
  UNUSED;
  char *o = ar_alloc(strlen(s) + 1), *q = o;
  for (; *s; s++) if ((unsigned char)*s >= 32) *q++ = *s;
  *q = 0;
  return v_str(o);
}
typedef struct {
  char *p;
  size_t n, cap;
} ABuf;
static void ab(ABuf *b, const char *s, size_t n) {
  if (b->n + n + 1 > b->cap) {
    size_t c = (b->n + n + 1) * 2;
    char *q = ar_alloc(c);
    if (b->n) memcpy(q, b->p, b->n);
    b->p = q;
    b->cap = c;
  }
  memcpy(b->p + b->n, s, n);
  b->n += n;
  b->p[b->n] = 0;
}
static Val join(Ctx *x, Val *a, int n, const char *sep, int skip) {
  ABuf b = { 0 };
  int first = 1;
  ab(&b, "", 0);
  for (int i = 0; i < n; i++) {
    Val v = deref(x, a[i]);
    int R, C;
    ABORTED;
    val_dims(v, &R, &C);
    for (int k = 0; k < R * C; k++) {
      Val s = to_str(val_at(x, v, k / C, k % C));
      if (s.t == T_ERR) return s;
      if (skip && !*s.u.s) continue;
      if (!first) ab(&b, sep, strlen(sep));
      first = 0;
      ab(&b, s.u.s, strlen(s.u.s));
      if (b.n > 32767) return v_err(E_CALC);
    }
  }
  return v_str(b.p);
}
F(f_concat) {
  return join(x, a, n, "", 0);
}
F(f_textjoin) {
  Val d = to_str(scalar(x, a[0]));
  int sk = 1;
  Val s = scalar(x, a[1]);
  ABORTED;
  if (d.t == T_ERR) return d;
  if (s.t != T_EMPTY) {
    int e = to_bool(s, &sk);
    if (e) return v_err(e);
  }
  return join(x, a + 2, n - 2, d.u.s, sk);
}
F(f_find) {
  STR(t, 0, "");
  STR(s, 1, "");
  NUM(p, 2, 1);
  UNUSED;
  if (p < 1 || p > ulen(s) + 1) return v_err(E_VALUE);
  const char *h = strstr(uskip(s, floor(p) - 1), t);
  if (!h) return v_err(E_VALUE);
  int k = 1;
  for (const char *q = s; q < h; k++) utf8_next(&q);
  return v_num(k);
}
F(f_search) {
  STR(t, 0, "");
  STR(s, 1, "");
  NUM(p, 2, 1);
  UNUSED;
  if (p < 1 || p > ulen(s) + 1) return v_err(E_VALUE);
  size_t l = strlen(t);
  char *w = ar_alloc(l + 2);
  memcpy(w, t, l);
  w[l] = '*';
  w[l + 1] = 0;
  int k = (int)p;
  for (const char *q = uskip(s, floor(p) - 1);; k++) {
    if (wild(w, q)) return v_num(k);
    if (!*q) break;
    utf8_next(&q);
  }
  return v_err(E_VALUE);
}
F(f_substitute) {
  STR(s, 0, "");
  STR(o, 1, "");
  STR(r, 2, "");
  NUM(k, 3, 0);
  UNUSED;
  ABuf b = { 0 };
  size_t l = strlen(o);
  int i = 0;
  if (!l) return v_str(s);
  ab(&b, "", 0);
  for (const char *h; (h = strstr(s, o)); s = h + l) {
    ab(&b, s, (size_t)(h - s));
    if (k == 0 || ++i == (int)k) ab(&b, r, strlen(r));
    else ab(&b, o, l);
  }
  ab(&b, s, strlen(s));
  return v_str(b.p);
}
F(f_replace) {
  STR(s, 0, "");
  NUM(p, 1, 1);
  NUM(k, 2, 0);
  STR(r, 3, "");
  UNUSED;
  if (p < 1 || k < 0) return v_err(E_VALUE);
  ABuf b = { 0 };
  const char *q = uskip(s, floor(p) - 1);
  ab(&b, s, (size_t)(q - s));
  ab(&b, r, strlen(r));
  q = uskip(q, k);
  ab(&b, q, strlen(q));
  return v_str(b.p);
}
F(f_rept) {
  STR(s, 0, "");
  NUM(k, 1, 0);
  UNUSED;
  size_t l = strlen(s);
  if (k < 0 || l * floor(k) > 32767) return v_err(E_VALUE);
  ABuf b = { 0 };
  ab(&b, "", 0);
  for (int i = 0; i < (int)k; i++) ab(&b, s, l);
  return v_str(b.p);
}
F(f_text) {
  STR(f, 1, "");
  UNUSED;
  char *t = ar_alloc(1024);
  Val v = a[0];
  if (v.t == T_STR) {
    Val q = to_num(v);
    if (q.t == T_NUM) v = q;
  }
  if (v.t == T_EMPTY) v = v_num(0);
  fmt_value(f, v, t, 1024, NULL);
  return v_str(t);
}
F(f_value) {
  UNUSED;
  if (a[0].t == T_BOOL) return v_err(E_VALUE);
  return to_num(a[0]);
}
F(f_numbervalue) {
  STR(s, 0, "");
  STR(d, 1, ".");
  STR(g, 2, ",");
  UNUSED;
  char t[128];
  int k = 0;
  for (; *s && k < 127; s++) {
    if (*s == *g && *g) continue;
    if (*s == ' ') continue;
    t[k++] = *s == *d ? '.' : *s;
  }
  t[k] = 0;
  return k ? to_num(v_str(t)) : v_num(0);
}
F(f_exact) {
  STR(s, 0, "");
  STR(t, 1, "");
  UNUSED;
  return v_bool(!strcmp(s, t));
}
F(f_char) {
  NUM(k, 0, 0);
  UNUSED;
  if (k < 1 || k > 0x10FFFF || (k >= 0xD800 && k < 0xE000)) return v_err(E_VALUE);
  char *o = ar_alloc(8);
  o[utf8_put((int)k, o)] = 0;
  return v_str(o);
}
F(f_code) {
  STR(s, 0, "");
  UNUSED;
  return *s ? v_num(utf8_next(&s)) : v_err(E_VALUE);
}
F(f_t) {
  (void)n;
  Val v = scalar(x, a[0]);
  return v.t == T_STR || v.t == T_ERR ? v : v_str("");
}
F(f_n) {
  (void)n;
  Val v = scalar(x, a[0]);
  return v.t == T_NUM || v.t == T_ERR ? v : v.t == T_BOOL ? v_num(v.u.n) : v_num(0);
}
static const char *nth_hit(const char *s, const char *d, int k, size_t l) {
  const char *h = NULL;
  if (k > 0) {
    for (const char *q = s; k > 0; k--) {
      h = strstr(q, d);
      if (!h) return NULL;
      q = h + l;
    }
    return h;
  }
  int total = 0;
  for (const char *q = s; (q = strstr(q, d)); q += l) total++;
  return total + k + 1 < 1 ? NULL : nth_hit(s, d, total + k + 1, l);
}
static Val beforeafter(Val *a, int n, int after) {
  STR(s, 0, "");
  STR(d, 1, "");
  NUM(k, 2, 1);
  size_t l = strlen(d);
  if (k == 0 || !l) return v_err(E_VALUE);
  const char *h = nth_hit(s, d, (int)k, l);
  if (!h) return n > 5 ? a[5] : v_err(E_NA);
  return v_str(after ? h + l : ar_strn(s, (size_t)(h - s)));
}
F(f_textbefore) {
  (void)x;
  return beforeafter(a, n, 0);
}
F(f_textafter) {
  (void)x;
  return beforeafter(a, n, 1);
}
F(f_textsplit) {
  STR(s, 0, "");
  STR(cd, 1, "");
  STR(rd, 2, "");
  BOOL(ign, 3, 0);
  (void)x;
  size_t cl = strlen(cd), rl = strlen(rd);
  if (!cl && !rl) return v_err(E_VALUE);
  int R = 0, C = 0, pass, r, c;
  Val o = v_empty(), pad = n > 5 ? a[5] : v_err(E_NA);
  for (pass = 0; pass < 2; pass++) {
    const char *p = s, *st = s;
    if (pass) {
      o = arr_new(R, C);
      if (o.t != T_ARR) return o;
      for (int i = 0; i < R * C; i++) o.u.a->v[i] = pad;
    }
    r = c = 0;
    for (;; ) {
      int ce = cl && !strncmp(p, cd, cl), re = rl && !strncmp(p, rd, rl);
      if (!*p || ce || re) {
        if (!(ign && p == st)) {
          if (pass) o.u.a->v[r * C + c] = v_str(ar_strn(st, (size_t)(p - st)));
          c++;
        }
        if (c > C && !pass) C = c;
        if (!*p) break;
        if (re && !ce) {
          r++;
          c = 0;
          p += rl;
        }
        else p += cl;
        st = p;
      } else p++;
    }
    if (!pass) {
      R = r + 1;
      if (!C) return v_err(E_CALC);
    }
  }
  return o;
}
static Val money(Val *a, int n, const char *sym, int def) {
  NUM(v, 0, 0);
  NUM(d, 1, def);
  char f[96], *t = ar_alloc(400);
  int k = 0;
  v = round_to(v, d, 0);
  if (d < 0) d = 0;
  if (d > 20) return v_err(E_VALUE);
  k = snprintf(f, sizeof f, "\"%s\"#,##0%s", sym, d > 0 ? "." : "");
  for (int i = 0; i < (int)d; i++) f[k++] = '0';
  f[k] = 0;
  fmt_value(f, v_num(v), t, 400, NULL);
  return v_str(t);
}
F(f_dollar) {
  (void)x;
  return money(a, n, "$", 2);
}
F(f_yen) {
  (void)x;
  return money(a, n, "¥", 0);
}
F(f_fixed) {
  BOOL(nc, 2, 0);
  (void)x;
  Val v = money(a, n > 2 ? 2 : n, "", 2);
  if (nc && v.t == T_STR) {
    char *q = (char *)v.u.s;
    for (const char *p = q; *p; p++) if (*p != ',') *q++ = *p;
    *q = 0;
  }
  return v;
}
F(f_encodeurl) {
  STR(s, 0, "");
  UNUSED;
  ABuf b = { 0 };
  ab(&b, "", 0);
  for (; *s; s++) {
    char h[4];
    if (isalnum((unsigned char)*s) || strchr("-_.~", *s)) ab(&b, s, 1);
    else {
      snprintf(h, sizeof h, "%%%02X", (unsigned char)*s);
      ab(&b, h, 3);
    }
  }
  return v_str(b.p);
}

/* ── information ─────────────────────────────────────────────────────── */
#define IS(name, e) F(name) { UNUSED; Val v = a[0]; return v_bool(e); }
IS(f_isblank, v.t == T_EMPTY) IS(f_iserror, v.t == T_ERR) IS(f_iserr, v.t == T_ERR && v.u.e != E_NA) IS(f_isna, v.t == T_ERR && v.u.e == E_NA)
IS(f_isnumber, v.t == T_NUM) IS(f_istext, v.t == T_STR) IS(f_isnontext, v.t != T_STR) IS(f_islogical, v.t == T_BOOL) IS(f_isref, v.t == T_REF)
F(f_iseven) {
  NUM(v, 0, 0);
  UNUSED;
  return v_bool(fmod(trunc(fabs(v)), 2) == 0);
}
F(f_isodd) {
  NUM(v, 0, 0);
  UNUSED;
  return v_bool(fmod(trunc(fabs(v)), 2) == 1);
}
F(f_isformula) {
  UNUSED;
  if (a[0].t != T_REF) return v_err(E_VALUE);
  Cell *c = cell_get(a[0].u.r->s, a[0].u.r->g.r0, a[0].u.r->g.c0);
  return v_bool(c && cell_fml(c));
}
F(f_na) {
  UNUSED;
  return v_err(E_NA);
}
F(f_type) {
  (void)n;
  int R, C;
  val_dims(a[0], &R, &C);
  if (R * C > 1) return v_num(64);
  Val v = scalar(x, a[0]);
  return v_num(v.t == T_STR ? 2 : v.t == T_BOOL ? 4 : v.t == T_ERR ? 16 : 1);
}
F(f_errortype) {
  UNUSED;
  static const int k[] = { 0, 1, 2, 3, 4, 5, 6, 7, 9, 14, 0 };
  return a[0].t != T_ERR ? v_err(E_NA) : v_num(k[a[0].u.e]);
}
F(f_sheet) {
  Sheet *s = x->s;
  if (n && a[0].t == T_REF) s = a[0].u.r->s;
  for (int i = 0; i < x->b->nsheet; i++) if (x->b->sheets[i] == s) return v_num(i + 1);
  return v_err(E_NA);
}
F(f_sheets) {
  UNUSED;
  return v_num(x->b->nsheet);
}

/* ── dates ───────────────────────────────────────────────────────────── */
static double now_serial(void) {
  time_t t = time(NULL);
  struct tm *l = localtime(&t);
  return date_serial(l->tm_year + 1900, l->tm_mon + 1, l->tm_mday) + (l->tm_hour * 3600 + l->tm_min * 60 + l->tm_sec) / 86400.0;
}
F(f_now) {
  UNUSED;
  return v_num(now_serial());
}
F(f_today) {
  UNUSED;
  return v_num(floor(now_serial()));
}
F(f_date) {
  NUM(y, 0, 0);
  NUM(m, 1, 0);
  NUM(d, 2, 0);
  UNUSED;
  if (y < 0 || y > 9999) return v_err(E_NUM);
  if (y < 1900) y += 1900;
  double s = date_serial((int)y, (int)floor(m), 1) + floor(d) - 1;
  return s < 0 || s > 2958465 ? v_err(E_NUM) : v_num(s);
}
F(f_time) {
  NUM(h, 0, 0);
  NUM(m, 1, 0);
  NUM(s, 2, 0);
  UNUSED;
  double t = (floor(h) * 3600 + floor(m) * 60 + floor(s)) / 86400;
  return t < 0 ? v_err(E_NUM) : v_num(t - floor(t));
}
static Val part(Val *a, int n, int what) {
  int y, m, d;
  NUM(s, 0, 0);
  if (s < 0 || s > 2958466) return v_err(E_NUM);
  if (what < 3) {
    serial_date(s, &y, &m, &d);
    return v_num(what == 0 ? y : what == 1 ? m : d);
  }
  int t = (int)floor((s - floor(s)) * 86400 + 0.5) % 86400;
  return v_num(what == 3 ? t / 3600 : what == 4 ? t / 60 % 60 : t % 60);
}
F(f_year) {
  (void)x;
  return part(a, n, 0);
}
F(f_month) {
  (void)x;
  return part(a, n, 1);
}
F(f_day) {
  (void)x;
  return part(a, n, 2);
}
F(f_hour) {
  (void)x;
  return part(a, n, 3);
}
F(f_minute) {
  (void)x;
  return part(a, n, 4);
}
F(f_second) {
  (void)x;
  return part(a, n, 5);
}
F(f_weekday) {
  NUM(s, 0, 0);
  NUM(t, 1, 1);
  UNUSED;
  if (s < 0) return v_err(E_NUM);
  int w = serial_weekday(s);
  if (t == 1) return v_num(w + 1);
  if (t == 2) return v_num((w + 6) % 7 + 1);
  if (t == 3) return v_num((w + 6) % 7);
  if (t >= 11 && t <= 17) return v_num((w - ((int)t - 10) + 7) % 7 + 1);
  return v_err(E_NUM);
}
F(f_isoweeknum) {
  NUM(s, 0, 0);
  UNUSED;
  int y, m, d;
  s = floor(s);
  double th = s - (serial_weekday(s) + 6) % 7 + 3;
  serial_date(th, &y, &m, &d);
  return v_num(floor((th - date_serial(y, 1, 1)) / 7) + 1);
}
F(f_weeknum) {
  NUM(s, 0, 0);
  NUM(t, 1, 1);
  if (t == 21) return f_isoweeknum(x, a, n);
  int y, m, d, st = t == 2 || t == 11 ? 1 : t >= 12 && t <= 17 ? ((int)t - 10) % 7 : 0;
  serial_date(s, &y, &m, &d);
  double j = date_serial(y, 1, 1);
  return v_num(floor((floor(s) - j + (serial_weekday(j) - st + 7) % 7) / 7) + 1);
}
static int mdays(int y, int m) {
  return (int)(date_serial(y, m + 1, 1) - date_serial(y, m, 1));
}
F(f_edate) {
  NUM(s, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  int y, m, d;
  serial_date(s, &y, &m, &d);
  int t = y * 12 + m - 1 + (int)k;
  y = t / 12;
  m = t % 12 + 1;
  if (y < 1900 || y > 9999) return v_err(E_NUM);
  int md = mdays(y, m);
  return v_num(date_serial(y, m, d < md ? d : md));
}
F(f_eomonth) {
  NUM(s, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  int y, m, d;
  serial_date(s, &y, &m, &d);
  return v_num(date_serial(y, m + (int)k + 1, 1) - 1);
}
F(f_days) {
  NUM(e, 0, 0);
  NUM(s, 1, 0);
  UNUSED;
  return v_num(floor(e) - floor(s));
}
static double d360(double s, double e, int eu) {
  int y, m, d, y2, m2, d2;
  serial_date(s, &y, &m, &d);
  serial_date(e, &y2, &m2, &d2);
  if (eu) {
    if (d == 31) d = 30;
    if (d2 == 31) d2 = 30;
  }
  else {
    if (d == mdays(y, m) && (m == 2 || d == 31)) d = 30;
    if (d2 == 31 && d >= 30) d2 = 30;
  }
  return (y2 - y) * 360.0 + (m2 - m) * 30 + d2 - d;
}
F(f_days360) {
  NUM(s, 0, 0);
  NUM(e, 1, 0);
  BOOL(eu, 2, 0);
  UNUSED;
  return v_num(d360(s, e, eu));
}
F(f_yearfrac) {
  NUM(s, 0, 0);
  NUM(e, 1, 0);
  NUM(b, 2, 0);
  UNUSED;
  s = floor(s);
  e = floor(e);
  if (s > e) {
    double t = s;
    s = e;
    e = t;
  }
  int y, m, d, y2, m2, d2;
  if (b == 0) return v_num(d360(s, e, 0) / 360);
  if (b == 4) return v_num(d360(s, e, 1) / 360);
  if (b == 2) return v_num((e - s) / 360);
  if (b == 3) return v_num((e - s) / 365);
  serial_date(s, &y, &m, &d);
  serial_date(e, &y2, &m2, &d2);
  double yr = (date_serial(y2 + 1, 1, 1) - date_serial(y, 1, 1)) / (y2 - y + 1);
  if (y2 == y || (y2 == y + 1 && (m2 < m || (m2 == m && d2 <= d)))) {
    yr = 365;
    for (int q = y; q <= y2; q++) if (mdays(q, 2) == 29 && date_serial(q, 2, 29) >= s && date_serial(q, 2, 29) <= e) yr = 366;
    if (y == y2 && mdays(y, 2) == 29) yr = 366;
  }
  return v_num((e - s) / yr);
}
F(f_datedif) {
  NUM(s, 0, 0);
  NUM(e, 1, 0);
  STR(u, 2, "d");
  UNUSED;
  int y, m, d, y2, m2, d2;
  if (e < s) return v_err(E_NUM);
  serial_date(s, &y, &m, &d);
  serial_date(e, &y2, &m2, &d2);
  int mo = (y2 - y) * 12 + m2 - m - (d2 < d);
  if (str_ieq(u, "d")) return v_num(floor(e) - floor(s));
  if (str_ieq(u, "m")) return v_num(mo);
  if (str_ieq(u, "y")) return v_num(mo / 12);
  if (str_ieq(u, "ym")) return v_num(mo % 12);
  if (str_ieq(u, "md")) return v_num(d2 >= d ? d2 - d : floor(e) - date_serial(y2, m2 - 1, d));
  if (str_ieq(u, "yd")) return v_num(floor(e) - date_serial(m2 < m || (m2 == m && d2 < d) ? y2 - 1 : y2, m, d));
  return v_err(E_NUM);
}
static int off_day(double d, const Nums *h) {
  int w = serial_weekday(d);
  if (w == 0 || w == 6) return 1;
  for (int i = 0; i < h->n; i++) if (floor(h->v[i]) == d) return 1;
  return 0;
}
F(f_networkdays) {
  NUM(s, 0, 0);
  NUM(e, 1, 0);
  Nums h = { 0 };
  if (n > 2) {
    int er = nums(x, a + 2, 1, &h);
    if (er) return v_err(er);
  }
  int sg = 1;
  double k = 0;
  s = floor(s);
  e = floor(e);
  if (s > e) {
    double t = s;
    s = e;
    e = t;
    sg = -1;
  }
  if (e - s > 1e6) return v_err(E_NUM);
  for (double d = s; d <= e; d++) k += !off_day(d, &h);
  return v_num(sg * k);
}
F(f_workday) {
  NUM(s, 0, 0);
  NUM(k, 1, 0);
  Nums h = { 0 };
  if (n > 2) {
    int er = nums(x, a + 2, 1, &h);
    if (er) return v_err(er);
  }
  s = floor(s);
  int st = k < 0 ? -1 : 1;
  if (fabs(k) > 1e6) return v_err(E_NUM);
  for (k = floor(fabs(k)); k > 0;) {
    s += st;
    if (s < 0) return v_err(E_NUM);
    if (!off_day(s, &h)) k--;
  }
  return v_num(s);
}
F(f_datevalue) {
  STR(s, 0, "");
  UNUSED;
  Val v;
  char f[64];
  return parse_input(s, &v, f) && v.t == T_NUM && fmt_is_date(f) ? v_num(floor(v.u.n)) : v_err(E_VALUE);
}
F(f_timevalue) {
  STR(s, 0, "");
  UNUSED;
  Val v;
  char f[64];
  return parse_input(s, &v, f) && v.t == T_NUM && fmt_is_date(f) ? v_num(v.u.n - floor(v.u.n)) : v_err(E_VALUE);
}

/* ── money ───────────────────────────────────────────────────────────── */
static double pmt(double r, double k, double pv, double fv, int t) {
  if (r == 0) return -(pv + fv) / k;
  double q = pow(1 + r, k);
  return -(r * (fv + pv * q)) / ((1 + r * t) * (q - 1));
}
static double fvf(double r, double k, double p, double pv, int t) {
  if (r == 0) return -(pv + p * k);
  double q = pow(1 + r, k);
  return -(pv * q + p * (1 + r * t) * (q - 1) / r);
}
static double ipmt(double r, double per, double k, double pv, double fv, int t) {
  double p = pmt(r, k, pv, fv, t);
  if (t && per == 1) return 0;
  double i = fvf(r, per - 1, p, pv, t) * r;
  return t ? i / (1 + r) : i;
}
F(f_pmt) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  NUM(pv, 2, 0);
  NUM(fv, 3, 0);
  NUM(t, 4, 0);
  UNUSED;
  return k == 0 ? v_err(E_NUM) : fin(pmt(r, k, pv, fv, t != 0));
}
F(f_ipmt) {
  NUM(r, 0, 0);
  NUM(p, 1, 0);
  NUM(k, 2, 0);
  NUM(pv, 3, 0);
  NUM(fv, 4, 0);
  NUM(t, 5, 0);
  UNUSED;
  return p < 1 || p > k ? v_err(E_NUM) : fin(ipmt(r, p, k, pv, fv, t != 0));
}
F(f_ppmt) {
  NUM(r, 0, 0);
  NUM(p, 1, 0);
  NUM(k, 2, 0);
  NUM(pv, 3, 0);
  NUM(fv, 4, 0);
  NUM(t, 5, 0);
  UNUSED;
  return p < 1 || p > k ? v_err(E_NUM) : fin(pmt(r, k, pv, fv, t != 0) - ipmt(r, p, k, pv, fv, t != 0));
}
static Val cum(Val *a, int n, int prin) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  NUM(pv, 2, 0);
  NUM(s, 3, 0);
  NUM(e, 4, 0);
  NUM(t, 5, 0);
  if (r <= 0 || k < 1 || s < 1 || e < s || e > k) return v_err(E_NUM);
  double z = 0;
  for (double p = s; p <= e; p++) {
    double i = ipmt(r, p, k, pv, 0, t != 0);
    z += prin ? pmt(r, k, pv, 0, t != 0) - i : i;
  }
  return fin(z);
}
F(f_cumipmt) {
  (void)x;
  return cum(a, n, 0);
}
F(f_cumprinc) {
  (void)x;
  return cum(a, n, 1);
}
F(f_fv) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  NUM(p, 2, 0);
  NUM(pv, 3, 0);
  NUM(t, 4, 0);
  UNUSED;
  return fin(fvf(r, k, p, pv, t != 0));
}
F(f_pv) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  NUM(p, 2, 0);
  NUM(fv, 3, 0);
  NUM(t, 4, 0);
  UNUSED;
  if (r == 0) return v_num(-(fv + p * k));
  double q = pow(1 + r, k);
  return fin(-(fv + p * (1 + r * (t != 0)) * (q - 1) / r) / q);
}
F(f_nper) {
  NUM(r, 0, 0);
  NUM(p, 1, 0);
  NUM(pv, 2, 0);
  NUM(fv, 3, 0);
  NUM(t, 4, 0);
  UNUSED;
  if (r == 0) return p == 0 ? v_err(E_DIV0) : v_num(-(pv + fv) / p);
  double z = p * (1 + r * (t != 0)) / r;
  return fin(log((z - fv) / (pv + z)) / log(1 + r));
}
F(f_rate) {
  NUM(k, 0, 0);
  NUM(p, 1, 0);
  NUM(pv, 2, 0);
  NUM(fv, 3, 0);
  NUM(t, 4, 0);
  NUM(g, 5, 0.1);
  UNUSED;
  double r0 = g, r1 = g * 1.1 + 0.001, f0 = fvf(r0, k, p, pv, t != 0) - fv, f1;
  for (int i = 0; i < 100; i++) {
    f1 = fvf(r1, k, p, pv, t != 0) - fv;
    if (fabs(r1 - r0) < 1e-13 || f1 == 0) return fin(r1);
    if (f1 == f0) break;
    double r2 = r1 - f1 * (r1 - r0) / (f1 - f0);
    if (r2 <= -1) r2 = (r1 - 1) / 2;
    r0 = r1;
    f0 = f1;
    r1 = r2;
  }
  return v_err(E_NUM);
}
F(f_npv) {
  Val rv = to_num(scalar(x, a[0]));
  if (rv.t == T_ERR) return rv;
  NUMS(o, 1);
  double s = 0;
  if (rv.u.n == -1) return v_err(E_DIV0);
  for (int i = 0; i < o.n; i++) s += o.v[i] / pow(1 + rv.u.n, i + 1);
  return fin(s);
}
static double xnpv(double r, const Nums *v, const Nums *d) {
  double s = 0;
  for (int i = 0; i < v->n; i++) s += v->v[i] / pow(1 + r, d ? (d->v[i] - d->v[0]) / 365 : i);
  return s;
}
static Val solve_irr(const Nums *v, const Nums *d) {        /* scan for a sign change, then halve */
  double lo = -0.9999, f0 = xnpv(lo, v, d);
  for (double hi = -0.95; hi < 1e4; hi = hi < 1 ? hi + 0.05 : hi * 1.3) {
    double f1 = xnpv(hi, v, d);
    if (f0 == 0) return v_num(lo);
    if ((f0 < 0) != (f1 < 0)) {
      for (int i = 0; i < 200; i++) {
        double m = (lo + hi) / 2, f = xnpv(m, v, d);
        if ((f < 0) == (f0 < 0)) lo = m;
        else hi = m;
      }
      return v_num((lo + hi) / 2);
    }
    lo = hi;
    f0 = f1;
  }
  return v_err(E_NUM);
}
F(f_irr) {
  (void)n;
  Nums o = { 0 };
  int e = nums(x, a, 1, &o);
  return e ? v_err(e) : solve_irr(&o, NULL);
}
F(f_xirr) {
  PAIRS;
  return solve_irr(&u, &v);
}
F(f_xnpv) {
  NUM(r, 0, 0);
  a++;
  PAIRS;
  return fin(xnpv(r, &u, &v));
}
F(f_sln) {
  NUM(c, 0, 0);
  NUM(s, 1, 0);
  NUM(l, 2, 0);
  UNUSED;
  return l == 0 ? v_err(E_DIV0) : v_num((c - s) / l);
}
F(f_syd) {
  NUM(c, 0, 0);
  NUM(s, 1, 0);
  NUM(l, 2, 0);
  NUM(p, 3, 0);
  UNUSED;
  return l < 1 || p < 1 || p > l ? v_err(E_NUM) : v_num((c - s) * (l - p + 1) * 2 / (l * (l + 1)));
}
F(f_ddb) {
  NUM(c, 0, 0);
  NUM(s, 1, 0);
  NUM(l, 2, 0);
  NUM(p, 3, 0);
  NUM(k, 4, 2);
  UNUSED;
  if (l < 1 || p < 1 || p > l) return v_err(E_NUM);
  double b = c, d = 0;
  for (int i = 1; i <= (int)p; i++) {
    d = b * k / l;
    if (b - d < s) d = b - s;
    if (d < 0) d = 0;
    b -= d;
  }
  return v_num(d);
}
F(f_effect) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  k = floor(k);
  return r <= 0 || k < 1 ? v_err(E_NUM) : v_num(pow(1 + r / k, k) - 1);
}
F(f_nominal) {
  NUM(r, 0, 0);
  NUM(k, 1, 0);
  UNUSED;
  k = floor(k);
  return r <= 0 || k < 1 ? v_err(E_NUM) : v_num((pow(1 + r, 1 / k) - 1) * k);
}
F(f_rri) {
  NUM(k, 0, 0);
  NUM(p, 1, 0);
  NUM(f, 2, 0);
  UNUSED;
  return k <= 0 || p == 0 ? v_err(E_NUM) : fin(pow(f / p, 1 / k) - 1);
}

/* ── the table ───────────────────────────────────────────────────────── */
#define P(n, lo, hi, sig, f, h) { n, lo, hi, sig, f, NULL, 0, h }
#define V(n, lo, hi, sig, f, h) { n, lo, hi, sig, f, NULL, 1, h }
#define L(n, lo, hi, f, h) { n, lo, hi, "a", NULL, f, 0, h }
const Func g_funcs[] = {
  P("SUM", 1, -1, "a", f_sum, "number1, [number2], ..."), P("AVERAGE", 1, -1, "a", f_average, "number1, [number2], ..."),
  P("COUNT", 1, -1, "a", f_count, "value1, [value2], ..."), P("COUNTA", 1, -1, "a", f_counta, "value1, [value2], ..."),
  P("COUNTBLANK", 1, 1, "a", f_countblank, "range"), P("MAX", 1, -1, "a", f_max, "number1, [number2], ..."), P("MIN", 1, -1, "a", f_min, "number1, [number2], ..."),
  P("PRODUCT", 1, -1, "a", f_product, "number1, [number2], ..."), P("SUMSQ", 1, -1, "a", f_sumsq, "number1, [number2], ..."),
  P("SUMPRODUCT", 1, -1, "a", f_sumproduct, "array1, [array2], ..."), P("SUBTOTAL", 2, -1, "sa", f_subtotal, "function_num, ref1, ..."),
  P("SUMIF", 2, 3, "a", f_sumif, "range, criteria, [sum_range]"), P("SUMIFS", 3, -1, "a", f_sumifs, "sum_range, range1, criteria1, ..."),
  P("COUNTIF", 2, 2, "a", f_countif, "range, criteria"), P("COUNTIFS", 2, -1, "a", f_countif, "range1, criteria1, ..."),
  P("AVERAGEIF", 2, 3, "a", f_averageif, "range, criteria, [average_range]"), P("AVERAGEIFS", 3, -1, "a", f_averageifs, "average_range, range1, criteria1, ..."),
  P("MAXIFS", 3, -1, "a", f_maxifs, "max_range, range1, criteria1, ..."), P("MINIFS", 3, -1, "a", f_minifs, "min_range, range1, criteria1, ..."),
  P("MEDIAN", 1, -1, "a", f_median, "number1, ..."), P("MODE", 1, -1, "a", f_mode, "number1, ..."), P("MODE.SNGL", 1, -1, "a", f_mode, "number1, ..."),
  P("STDEV", 1, -1, "a", f_stdevs, "number1, ..."), P("STDEV.S", 1, -1, "a", f_stdevs, "number1, ..."), P("STDEVP", 1, -1, "a", f_stdevp, "number1, ..."), P("STDEV.P", 1, -1, "a", f_stdevp, "number1, ..."),
  P("VAR", 1, -1, "a", f_vars, "number1, ..."), P("VAR.S", 1, -1, "a", f_vars, "number1, ..."), P("VARP", 1, -1, "a", f_varp, "number1, ..."), P("VAR.P", 1, -1, "a", f_varp, "number1, ..."),
  P("DEVSQ", 1, -1, "a", f_devsq, "number1, ..."), P("AVEDEV", 1, -1, "a", f_avedev, "number1, ..."), P("GEOMEAN", 1, -1, "a", f_geomean, "number1, ..."), P("HARMEAN", 1, -1, "a", f_harmean, "number1, ..."),
  P("SKEW", 1, -1, "a", f_skew, "number1, ..."), P("KURT", 1, -1, "a", f_kurt, "number1, ..."),
  P("LARGE", 2, 2, "as", f_large, "array, k"), P("SMALL", 2, 2, "as", f_small, "array, k"),
  P("PERCENTILE", 2, 2, "as", f_percentile, "array, k"), P("PERCENTILE.INC", 2, 2, "as", f_percentile, "array, k"), P("PERCENTILE.EXC", 2, 2, "as", f_percentile_exc, "array, k"),
  P("QUARTILE", 2, 2, "as", f_quartile, "array, quart"), P("QUARTILE.INC", 2, 2, "as", f_quartile, "array, quart"), P("QUARTILE.EXC", 2, 2, "as", f_quartile_exc, "array, quart"),
  P("PERCENTRANK", 2, 3, "ass", f_percentrank, "array, x, [significance]"), P("PERCENTRANK.INC", 2, 3, "ass", f_percentrank, "array, x, [significance]"),
  P("RANK", 2, 3, "sas", f_rank, "number, ref, [order]"), P("RANK.EQ", 2, 3, "sas", f_rank, "number, ref, [order]"), P("RANK.AVG", 2, 3, "sas", f_rank_avg, "number, ref, [order]"),
  P("TRIMMEAN", 2, 2, "as", f_trimmean, "array, percent"), P("CORREL", 2, 2, "a", f_correl, "array1, array2"), P("PEARSON", 2, 2, "a", f_correl, "array1, array2"),
  P("RSQ", 2, 2, "a", f_rsq, "known_ys, known_xs"), P("COVAR", 2, 2, "a", f_covarp, "array1, array2"), P("COVARIANCE.P", 2, 2, "a", f_covarp, "array1, array2"), P("COVARIANCE.S", 2, 2, "a", f_covars, "array1, array2"),
  P("SLOPE", 2, 2, "a", f_slope, "known_ys, known_xs"), P("INTERCEPT", 2, 2, "a", f_intercept, "known_ys, known_xs"), P("FORECAST", 3, 3, "saa", f_forecast, "x, known_ys, known_xs"), P("FORECAST.LINEAR", 3, 3, "saa", f_forecast, "x, known_ys, known_xs"),
  P("NORM.DIST", 4, 4, "s", f_normdist, "x, mean, stdev, cumulative"), P("NORMDIST", 4, 4, "s", f_normdist, "x, mean, stdev, cumulative"), P("NORM.S.DIST", 1, 2, "s", f_normsdist, "z, cumulative"), P("NORMSDIST", 1, 1, "s", f_normsdist, "z"),
  P("NORM.INV", 3, 3, "s", f_norminv, "probability, mean, stdev"), P("NORMINV", 3, 3, "s", f_norminv, "probability, mean, stdev"), P("NORM.S.INV", 1, 1, "s", f_norminv, "probability"), P("NORMSINV", 1, 1, "s", f_norminv, "probability"),
  P("STANDARDIZE", 3, 3, "s", f_standardize, "x, mean, stdev"), P("CONFIDENCE", 3, 3, "s", f_confidence, "alpha, stdev, size"), P("CONFIDENCE.NORM", 3, 3, "s", f_confidence, "alpha, stdev, size"),
  P("BINOM.DIST", 4, 4, "s", f_binom, "successes, trials, probability, cumulative"), P("BINOMDIST", 4, 4, "s", f_binom, "successes, trials, probability, cumulative"),
  P("POISSON.DIST", 3, 3, "s", f_poisson, "x, mean, cumulative"), P("POISSON", 3, 3, "s", f_poisson, "x, mean, cumulative"), P("EXPON.DIST", 3, 3, "s", f_expon, "x, lambda, cumulative"),
  P("GAMMA", 1, 1, "s", f_gamma, "x"), P("GAMMALN", 1, 1, "s", f_gammaln, "x"), P("FREQUENCY", 2, 2, "a", f_frequency, "data_array, bins_array"),
  P("ABS", 1, 1, "s", f_abs, "number"), P("SIGN", 1, 1, "s", f_sign, "number"), P("SQRT", 1, 1, "s", f_sqrt, "number"), P("SQRTPI", 1, 1, "s", f_sqrtpi, "number"), P("EXP", 1, 1, "s", f_exp, "number"),
  P("LN", 1, 1, "s", f_ln, "number"), P("LOG", 1, 2, "s", f_log, "number, [base]"), P("LOG10", 1, 1, "s", f_log10, "number"), P("POWER", 2, 2, "s", f_power, "number, power"),
  P("INT", 1, 1, "s", f_int, "number"), P("TRUNC", 1, 2, "s", f_rounddown, "number, [digits]"), P("ROUND", 1, 2, "s", f_round, "number, digits"), P("ROUNDUP", 1, 2, "s", f_roundup, "number, digits"), P("ROUNDDOWN", 1, 2, "s", f_rounddown, "number, digits"),
  P("MROUND", 2, 2, "s", f_mround, "number, multiple"), P("CEILING", 1, 2, "s", f_ceiling, "number, significance"), P("FLOOR", 1, 2, "s", f_floor, "number, significance"),
  P("CEILING.MATH", 1, 3, "s", f_ceilmath, "number, [significance], [mode]"), P("FLOOR.MATH", 1, 3, "s", f_floormath, "number, [significance], [mode]"),
  P("EVEN", 1, 1, "s", f_even, "number"), P("ODD", 1, 1, "s", f_odd, "number"), P("MOD", 2, 2, "s", f_mod, "number, divisor"), P("QUOTIENT", 2, 2, "s", f_quotient, "numerator, denominator"),
  P("GCD", 1, -1, "a", f_gcd, "number1, ..."), P("LCM", 1, -1, "a", f_lcm, "number1, ..."), P("FACT", 1, 1, "s", f_fact, "number"), P("COMBIN", 2, 2, "s", f_combin, "number, chosen"), P("PERMUT", 2, 2, "s", f_permut, "number, chosen"),
  P("PI", 0, 0, "", f_pi, ""), P("DEGREES", 1, 1, "s", f_degrees, "angle"), P("RADIANS", 1, 1, "s", f_radians, "angle"),
  P("SIN", 1, 1, "s", f_sin, "number"), P("COS", 1, 1, "s", f_cos, "number"), P("TAN", 1, 1, "s", f_tan, "number"), P("ASIN", 1, 1, "s", f_asin, "number"), P("ACOS", 1, 1, "s", f_acos, "number"), P("ATAN", 1, 1, "s", f_atan, "number"), P("ATAN2", 2, 2, "s", f_atan2, "x, y"),
  P("SINH", 1, 1, "s", f_sinh, "number"), P("COSH", 1, 1, "s", f_cosh, "number"), P("TANH", 1, 1, "s", f_tanh, "number"), P("ASINH", 1, 1, "s", f_asinh, "number"), P("ACOSH", 1, 1, "s", f_acosh, "number"), P("ATANH", 1, 1, "s", f_atanh, "number"),
  P("BITAND", 2, 2, "s", f_bitand, "number1, number2"), P("BITOR", 2, 2, "s", f_bitor, "number1, number2"), P("BITXOR", 2, 2, "s", f_bitxor, "number1, number2"),
  V("RAND", 0, 0, "", f_rand, ""), V("RANDBETWEEN", 2, 2, "s", f_randbetween, "bottom, top"), V("RANDARRAY", 0, 5, "s", f_randarray, "[rows], [columns], [min], [max], [whole]"),
  P("MMULT", 2, 2, "a", f_mmult, "array1, array2"), P("MDETERM", 1, 1, "a", f_mdeterm, "array"), P("MINVERSE", 1, 1, "a", f_minverse, "array"),
  P("BASE", 2, 3, "s", f_base, "number, radix, [min_length]"), P("DECIMAL", 2, 2, "s", f_decimal, "text, radix"), P("ROMAN", 1, 2, "s", f_roman, "number"),
  P("DEC2BIN", 1, 2, "s", f_dec2bin, "number, [places]"), P("DEC2OCT", 1, 2, "s", f_dec2oct, "number, [places]"), P("DEC2HEX", 1, 2, "s", f_dec2hex, "number, [places]"), P("BIN2DEC", 1, 1, "s", f_bin2dec, "number"), P("OCT2DEC", 1, 1, "s", f_oct2dec, "number"), P("HEX2DEC", 1, 1, "s", f_hex2dec, "number"),
  L("IF", 2, 3, l_if, "logical_test, value_if_true, [value_if_false]"), L("IFS", 2, -1, l_ifs, "test1, value1, ..."), L("IFERROR", 2, 2, l_iferror, "value, value_if_error"), L("IFNA", 2, 2, l_ifna, "value, value_if_na"),
  L("SWITCH", 3, -1, l_switch, "expression, value1, result1, ..., [default]"), L("CHOOSE", 2, -1, l_choose, "index, value1, ..."),
  P("AND", 1, -1, "a", f_and, "logical1, ..."), P("OR", 1, -1, "a", f_or, "logical1, ..."), P("XOR", 1, -1, "a", f_xor, "logical1, ..."), P("NOT", 1, 1, "s", f_not, "logical"), P("TRUE", 0, 0, "", f_true, ""), P("FALSE", 0, 0, "", f_false, ""),
  L("LET", 3, -1, l_let, "name1, value1, ..., calculation"), L("LAMBDA", 1, -1, l_lambda, "[parameter, ...], calculation"), P("MAP", 2, -1, "a", f_map, "array1, ..., lambda"), P("REDUCE", 3, 3, "a", f_reduce, "initial_value, array, lambda"), P("SCAN", 3, 3, "a", f_scan, "initial_value, array, lambda"),
  P("BYROW", 2, 2, "a", f_byrow, "array, lambda"), P("BYCOL", 2, 2, "a", f_bycol, "array, lambda"), P("MAKEARRAY", 3, 3, "ssa", f_makearray, "rows, columns, lambda"),
  P("VLOOKUP", 3, 4, "sass", f_vlookup, "lookup_value, table, col_index, [approximate]"), P("HLOOKUP", 3, 4, "sass", f_hlookup, "lookup_value, table, row_index, [approximate]"), P("LOOKUP", 2, 3, "sa", f_lookup, "lookup_value, lookup_vector, [result_vector]"),
  L("XLOOKUP", 3, 6, l_xlookup, "lookup_value, lookup_array, return_array, [if_not_found], [match_mode], [search_mode]"), P("XMATCH", 2, 4, "sass", f_xmatch, "lookup_value, lookup_array, [match_mode], [search_mode]"),
  P("MATCH", 2, 3, "sas", f_match, "lookup_value, lookup_array, [match_type]"), P("INDEX", 2, 3, "ass", f_index, "array, row, [column]"), V("OFFSET", 3, 5, "as", f_offset, "reference, rows, cols, [height], [width]"), V("INDIRECT", 1, 2, "s", f_indirect, "ref_text"),
  P("ROW", 0, 1, "a", f_row, "[reference]"), P("COLUMN", 0, 1, "a", f_column, "[reference]"), P("ROWS", 1, 1, "a", f_rows, "array"), P("COLUMNS", 1, 1, "a", f_columns, "array"), P("ADDRESS", 2, 5, "s", f_address, "row, column, [abs], [a1], [sheet]"),
  P("TRANSPOSE", 1, 1, "a", f_transpose, "array"), P("FILTER", 2, 3, "a", f_filter, "array, include, [if_empty]"), P("SORT", 1, 4, "as", f_sort, "array, [sort_index], [order], [by_col]"), P("SORTBY", 2, -1, "a", f_sortby, "array, by_array1, [order1], ..."),
  P("UNIQUE", 1, 3, "as", f_unique, "array, [by_col], [exactly_once]"), P("SEQUENCE", 1, 4, "s", f_sequence, "rows, [columns], [start], [step]"), P("TAKE", 2, 3, "as", f_take, "array, rows, [columns]"), P("DROP", 2, 3, "as", f_drop, "array, rows, [columns]"),
  P("CHOOSEROWS", 2, -1, "a", f_chooserows, "array, row1, ..."), P("CHOOSECOLS", 2, -1, "a", f_choosecols, "array, col1, ..."), P("VSTACK", 1, -1, "a", f_vstack, "array1, ..."), P("HSTACK", 1, -1, "a", f_hstack, "array1, ..."),
  P("TOCOL", 1, 3, "as", f_tocol, "array, [ignore], [by_column]"), P("TOROW", 1, 3, "as", f_torow, "array, [ignore], [by_column]"), P("WRAPROWS", 2, 3, "as", f_wraprows, "vector, count, [pad]"), P("WRAPCOLS", 2, 3, "as", f_wrapcols, "vector, count, [pad]"), P("EXPAND", 2, 4, "as", f_expand, "array, rows, [columns], [pad]"),
  P("FORMULATEXT", 1, 1, "a", f_formulatext, "reference"), P("HYPERLINK", 1, 2, "s", f_hyperlink, "link, [name]"),
  P("LEFT", 1, 2, "s", f_left, "text, [count]"), P("RIGHT", 1, 2, "s", f_right, "text, [count]"), P("MID", 3, 3, "s", f_mid, "text, start, count"), P("LEN", 1, 1, "s", f_len, "text"), P("LENB", 1, 1, "s", f_lenb, "text"),
  P("LOWER", 1, 1, "s", f_lower, "text"), P("UPPER", 1, 1, "s", f_upper, "text"), P("PROPER", 1, 1, "s", f_proper, "text"), P("TRIM", 1, 1, "s", f_trim, "text"), P("CLEAN", 1, 1, "s", f_clean, "text"),
  P("CONCAT", 1, -1, "a", f_concat, "text1, ..."), P("CONCATENATE", 1, -1, "s", f_concat, "text1, ..."), P("TEXTJOIN", 3, -1, "a", f_textjoin, "delimiter, ignore_empty, text1, ..."),
  P("FIND", 2, 3, "s", f_find, "find_text, within_text, [start]"), P("SEARCH", 2, 3, "s", f_search, "find_text, within_text, [start]"), P("SUBSTITUTE", 3, 4, "s", f_substitute, "text, old_text, new_text, [instance]"), P("REPLACE", 4, 4, "s", f_replace, "old_text, start, count, new_text"),
  P("REPT", 2, 2, "s", f_rept, "text, times"), P("TEXT", 2, 2, "s", f_text, "value, format"), P("VALUE", 1, 1, "s", f_value, "text"), P("NUMBERVALUE", 1, 3, "s", f_numbervalue, "text, [decimal], [group]"), P("EXACT", 2, 2, "s", f_exact, "text1, text2"),
  P("CHAR", 1, 1, "s", f_char, "number"), P("CODE", 1, 1, "s", f_code, "text"), P("UNICHAR", 1, 1, "s", f_char, "number"), P("UNICODE", 1, 1, "s", f_code, "text"), P("T", 1, 1, "a", f_t, "value"), P("N", 1, 1, "a", f_n, "value"),
  P("TEXTBEFORE", 2, 6, "s", f_textbefore, "text, delimiter, [instance]"), P("TEXTAFTER", 2, 6, "s", f_textafter, "text, delimiter, [instance]"), P("TEXTSPLIT", 2, 6, "s", f_textsplit, "text, col_delimiter, [row_delimiter], [ignore_empty]"),
  P("FIXED", 1, 3, "s", f_fixed, "number, [decimals], [no_commas]"), P("DOLLAR", 1, 2, "s", f_dollar, "number, [decimals]"), P("YEN", 1, 2, "s", f_yen, "number, [decimals]"), P("ENCODEURL", 1, 1, "s", f_encodeurl, "text"),
  P("ISBLANK", 1, 1, "e", f_isblank, "value"), P("ISERROR", 1, 1, "e", f_iserror, "value"), P("ISERR", 1, 1, "e", f_iserr, "value"), P("ISNA", 1, 1, "e", f_isna, "value"), P("ISNUMBER", 1, 1, "e", f_isnumber, "value"), P("ISTEXT", 1, 1, "e", f_istext, "value"),
  P("ISNONTEXT", 1, 1, "e", f_isnontext, "value"), P("ISLOGICAL", 1, 1, "e", f_islogical, "value"), P("ISREF", 1, 1, "a", f_isref, "value"), P("ISEVEN", 1, 1, "s", f_iseven, "number"), P("ISODD", 1, 1, "s", f_isodd, "number"), P("ISFORMULA", 1, 1, "a", f_isformula, "reference"),
  P("NA", 0, 0, "", f_na, ""), P("TYPE", 1, 1, "a", f_type, "value"), P("ERROR.TYPE", 1, 1, "e", f_errortype, "error"), P("SHEET", 0, 1, "a", f_sheet, "[reference]"), P("SHEETS", 0, 0, "", f_sheets, ""),
  V("NOW", 0, 0, "", f_now, ""), V("TODAY", 0, 0, "", f_today, ""), P("DATE", 3, 3, "s", f_date, "year, month, day"), P("TIME", 3, 3, "s", f_time, "hour, minute, second"),
  P("YEAR", 1, 1, "s", f_year, "date"), P("MONTH", 1, 1, "s", f_month, "date"), P("DAY", 1, 1, "s", f_day, "date"), P("HOUR", 1, 1, "s", f_hour, "time"), P("MINUTE", 1, 1, "s", f_minute, "time"), P("SECOND", 1, 1, "s", f_second, "time"),
  P("WEEKDAY", 1, 2, "s", f_weekday, "date, [type]"), P("WEEKNUM", 1, 2, "s", f_weeknum, "date, [type]"), P("ISOWEEKNUM", 1, 1, "s", f_isoweeknum, "date"), P("EDATE", 2, 2, "s", f_edate, "start_date, months"), P("EOMONTH", 2, 2, "s", f_eomonth, "start_date, months"),
  P("DAYS", 2, 2, "s", f_days, "end_date, start_date"), P("DAYS360", 2, 3, "s", f_days360, "start_date, end_date, [european]"), P("YEARFRAC", 2, 3, "s", f_yearfrac, "start_date, end_date, [basis]"), P("DATEDIF", 3, 3, "s", f_datedif, "start_date, end_date, unit"),
  P("NETWORKDAYS", 2, 3, "ssa", f_networkdays, "start_date, end_date, [holidays]"), P("WORKDAY", 2, 3, "ssa", f_workday, "start_date, days, [holidays]"), P("DATEVALUE", 1, 1, "s", f_datevalue, "text"), P("TIMEVALUE", 1, 1, "s", f_timevalue, "text"),
  P("PMT", 3, 5, "s", f_pmt, "rate, nper, pv, [fv], [type]"), P("IPMT", 4, 6, "s", f_ipmt, "rate, per, nper, pv, [fv], [type]"), P("PPMT", 4, 6, "s", f_ppmt, "rate, per, nper, pv, [fv], [type]"), P("CUMIPMT", 6, 6, "s", f_cumipmt, "rate, nper, pv, start, end, type"), P("CUMPRINC", 6, 6, "s", f_cumprinc, "rate, nper, pv, start, end, type"),
  P("FV", 3, 5, "s", f_fv, "rate, nper, pmt, [pv], [type]"), P("PV", 3, 5, "s", f_pv, "rate, nper, pmt, [fv], [type]"), P("NPER", 3, 5, "s", f_nper, "rate, pmt, pv, [fv], [type]"), P("RATE", 3, 6, "s", f_rate, "nper, pmt, pv, [fv], [type], [guess]"),
  P("NPV", 2, -1, "a", f_npv, "rate, value1, ..."), P("IRR", 1, 2, "a", f_irr, "values, [guess]"), P("XIRR", 2, 3, "a", f_xirr, "values, dates"), P("XNPV", 3, 3, "saa", f_xnpv, "rate, values, dates"),
  P("SLN", 3, 3, "s", f_sln, "cost, salvage, life"), P("SYD", 4, 4, "s", f_syd, "cost, salvage, life, per"), P("DDB", 4, 5, "s", f_ddb, "cost, salvage, life, period, [factor]"), P("EFFECT", 2, 2, "s", f_effect, "nominal_rate, npery"), P("NOMINAL", 2, 2, "s", f_nominal, "effect_rate, npery"), P("RRI", 3, 3, "s", f_rri, "nper, pv, fv"),
};
const int g_nfuncs = (int)(sizeof g_funcs / sizeof g_funcs[0]);

/* ==== tables, notes, validation, pivot reports ========================== */
/* ── tables ──────────────────────────────────────────────────────────── */
Table *table_at(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->ntable; i++) if (in_range(s->tables[i].g, r, c)) return &s->tables[i];
  return NULL;
}
Table *table_named(const Book *b, const char *name, size_t n, Sheet **on) {
  for (int i = 0; i < b->nsheet; i++) for (int k = 0; k < b->sheets[i]->ntable; k++) {
      Table *t = &b->sheets[i]->tables[k];
      if (strlen(t->name) == n && !strncasecmp(t->name, name, n)) {
        if (on) *on = b->sheets[i];
        return t;
      }
    }
  return NULL;
}
void table_col_name(const Sheet *s, const Table *t, int c, char *o, size_t cap) {
  *o = 0;
  if (t->header) cell_display(s, t->g.r0, c, o, cap, NULL);
  if (!*o) snprintf(o, cap, "Column%d", c - t->g.c0 + 1);
}
static int table_col(const Sheet *s, const Table *t, const char *name) {
  char q[256];
  for (int c = t->g.c0; c <= t->g.c1; c++) {
    table_col_name(s, t, c, q, sizeof q);
    if (str_ieq(q, name)) return c;
  }
  return -1;
}
/* Table1[Col], Table1[[#Headers],[A]:[B]], [@Col] ... seen from cell (r, c); 0 or an error code */
static int table_ref(Book *b, Sheet *home, int r, int c, const char *f, Sheet **on, Range *g) {
  const char *p = strchr(f, '[');
  size_t n = p ? (size_t)(p - f) : strlen(f);
  Table *t = n ? table_named(b, f, n, on) : table_at(home, r, c);
  if (!n) *on = home;
  if (!t) return n ? E_NAME : E_VALUE;
  int hdr = 0, dat = 0, tot = 0, row = 0, c0 = -1, c1 = -1, bad = 0;
  if (p) {
    char q[256];
    int nested;
    p++;
    if (*p == '@') {
      row = 1;
      p++;
    }
    nested = *p == '[';
    while (*p && *p != ']') {
      size_t k = 0;
      if (nested) {
        while (*p == ' ' || *p == ',') p++;
        if (*p != '[') {
          bad = *p && *p != ']';
          break;
        }
        p++;
      }
      while (*p && *p != ']') {
        if (*p == '\'' && p[1]) p++;
        if (k < sizeof q - 1) q[k++] = *p;
        p++;
      }
      q[k] = 0;
      if (nested && *p) p++;
      int span = nested && *p == ':';
      if (span) p++;
      if (*q == '#') {
        if (str_ieq(q, "#All")) hdr = dat = tot = 1;
        else if (str_ieq(q, "#Headers")) hdr = 1;
        else if (str_ieq(q, "#Data")) dat = 1;
        else if (str_ieq(q, "#Totals")) tot = 1;
        else if (str_ieq(q, "#This Row")) row = 1;
        else bad = 1;
      } else if (k) {
        int i = table_col(*on, t, q);
        if (i < 0) return E_REF;
        if (c0 < 0) c0 = i;
        c1 = i;
      }
      if (!nested) break;
    }
  }
  if (bad) return E_REF;
  if (c0 < 0) {
    c0 = t->g.c0;
    c1 = t->g.c1;
  }
  int d0 = t->g.r0 + t->header, d1 = t->g.r1 - t->totals;
  if (row) {
    if (*on != home || r < d0 || r > d1) return E_VALUE;
    d0 = d1 = r;
  }
  else if (hdr || tot) {
    if (hdr && !dat && !tot) {
      if (!t->header) return E_REF;
      d1 = d0 = t->g.r0;
    }
    else if (tot && !dat && !hdr) {
      if (!t->totals) return E_REF;
      d0 = d1 = t->g.r1;
    }
    else {
      if (hdr) d0 = t->g.r0;
      if (tot) d1 = t->g.r1;
    }
  }
  *g = mk_range(d0, c0 < c1 ? c0 : c1, d1, c0 < c1 ? c1 : c0);
  return 0;
}
static int table_name_ok(Book *b, const char *name, const Table *self) {
  Tok k;
  size_t n = strlen(name);
  if (!n || n > 60 || (size_t)lex(name, 0, &k) != n || k.k != TK_NAME || book_name_get(b, name)) return 0;
  Table *t = table_named(b, name, n, NULL);
  return !t || t == self;
}
Table *table_add(Sheet *s, Range g, const char *name, const char *style, uint32_t color) {
  char t[64];
  for (int i = 0; i < s->ntable; i++) {
    Range q = s->tables[i].g;
    if (!(q.r1 < g.r0 || q.r0 > g.r1 || q.c1 < g.c0 || q.c0 > g.c1)) return NULL;
  }
  if (name && *name && table_name_ok(s->b, name, NULL)) snprintf(t, sizeof t, "%s", name);
  else for (int i = 1;; i++) {
      snprintf(t, sizeof t, "Table%d", i);
      if (table_name_ok(s->b, t, NULL)) break;
    }
  s->tables = xrealloc(s->tables, sizeof(Table) * (size_t)(s->ntable + 1));
  Table *q = &s->tables[s->ntable++];
  memset(q, 0, sizeof *q);
  strcpy(q->name, t);
  q->g = g;
  q->header = 1;
  q->banded = 1;
  q->color = color;
  snprintf(q->style, sizeof q->style, "%s", style ? style : "TableStyleMedium2");
  for (int c = g.c0; c <= g.c1; c++) {          /* every column needs a name of its own */
    char a[256], z[256], n[300];
    cell_display(s, g.r0, c, a, sizeof a, NULL);
    snprintf(n, sizeof n, "%s", a);
    for (int k = 1, again = 1; again || !*n; k++) {
      again = 0;
      if (!*n) {
        snprintf(n, sizeof n, "Column%d", c - g.c0 + 1);
        if (k > 1) snprintf(n, sizeof n, "Column%d_%d", c - g.c0 + 1, k);
      }
      for (int j = g.c0; j < c && !again; j++) {
        cell_display(s, g.r0, j, z, sizeof z, NULL);
        again = str_ieq(z, n);
      }
      if (again) snprintf(n, sizeof n, "%s%d", *a ? a : "Column", k + 1);
    }
    if (strcmp(a, n)) cell_set_val(s, g.r0, c, v_str(n));
  }
  dep_reset(s->b);
  book_dirty_all(s->b);
  return q;
}
struct TabUd {
  Sheet *s;
  const Table *t;
  const char *from, *to;
  int whole;
};
static char *table_cb(const char *f, Sheet *home, void *ud) {
  struct TabUd *u = ud;
  Buf o = { 0 };
  Tok t;
  int changed = 0;
  size_t nn = strlen(u->t->name);
  for (int p = 0, nx; nx = lex(f, p, &t), t.k != TK_END; p = nx) {
    const char *s = f + t.pos, *br = t.k == TK_TABLE ? memchr(s, '[', (size_t)t.len) : NULL;
    size_t k = br ? (size_t)(br - s) : t.k == TK_NAME ? (size_t)t.len : 0;
    int ours = (br || (t.k == TK_NAME && u->whole)) && (k ? k == nn && !strncasecmp(s, u->t->name, k) : home == u->s);
    if (!ours) {
      buf_add(&o, s, (size_t)t.len);
      continue;
    }
    if (u->whole) {
      buf_str(&o, k ? u->to : "");
      buf_add(&o, s + k, (size_t)t.len - k);
      changed |= k > 0;
      continue;
    }
    size_t i = k;
    while (i < (size_t)t.len) {              /* each innermost [name] or @name */
      char q[256];
      size_t a = i, m = 0;
      while (a < (size_t)t.len && strchr("[]@,: ", s[a])) a++;
      buf_add(&o, s + i, a - i);
      for (i = a; i < (size_t)t.len && s[i] != ']' && s[i] != '['; i++) {
        if (s[i] == '\'' && i + 1 < (size_t)t.len) i++;
        if (m < 255) q[m++] = s[i];
      }
      q[m] = 0;
      if (m && str_ieq(q, u->from)) {
        int wrap = a && s[a - 1] == '@';   /* [@Some name] is only valid for plain names */
        if (wrap) buf_str(&o, "[");
        for (const char *z = u->to; *z; z++) {
          if (strchr("[]#'@", *z)) buf_str(&o, "'");
          buf_add(&o, z, 1);
        }
        if (wrap) buf_str(&o, "]");
        changed = 1;
      } else buf_add(&o, s + a, i - a);
    }
  }
  if (!changed) {
    free(o.p);
    return NULL;
  }
  return o.p;
}
int table_rename(Sheet *s, Table *t, const char *name) {
  if (!table_name_ok(s->b, name, t)) return 0;
  struct TabUd u = { s, t, NULL, name, 1 };
  each_formula(s->b, table_cb, &u, 1);
  snprintf(t->name, sizeof t->name, "%s", name);
  dep_reset(s->b);
  book_dirty_all(s->b);
  return 1;
}
void table_header_changed(Sheet *s, const Table *t, const char *from, const char *to) {   /* formulas follow a new column title */
  if (!*from || !*to || !strcmp(from, to)) return;
  struct TabUd u = { s, t, from, to, 0 };
  each_formula(s->b, table_cb, &u, 1);
  dep_reset(s->b);
  book_dirty_all(s->b);
}
/* After something was typed at (r, c): a table directly above or to the left takes it in. */
int table_would_grow(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->ntable; i++) {
    const Table *t = &s->tables[i];
    Range g = t->g;
    if (table_at(s, r, c)) return 0;
    if (!t->totals && r == g.r1 + 1 && c >= g.c0 && c <= g.c1) return i + 1;
    if (t->header && c == g.c1 + 1 && r == g.r0) return i + 1;
  }
  return 0;
}
void table_grow(Sheet *s, int i, int r, int c) {
  Table *t = &s->tables[i - 1];
  if (r > t->g.r1) {
    for (int k = t->g.c0; k <= t->g.c1; k++) {
      Cell *up = cell_get(s, r - 1, k);
      if (!up || r - 1 < t->g.r0 + t->header) continue;
      if (cell_style_id(s, r, k) != (int)up->st && !cell_style_id(s, r, k)) cell_restyle(s, r, k, up->st);
      if (k != c && !filled(s, r, k) && cell_fml(up)) cell_set_fml(s, r, k, up->x.f);
    }
    t->g.r1 = r;
  } else t->g.c1 = c;
  dep_reset(s->b);
  book_dirty_all(s->b);
}
void table_remove(Sheet *s, int i) {              /* the cells stay; formulas that used the name get plain references */
  memmove(s->tables + i, s->tables + i + 1, sizeof(Table) * (size_t)(s->ntable - i - 1));
  s->ntable--;
  dep_reset(s->b);
  book_dirty_all(s->b);
}
/* How a table colours a cell; explicit cell formats come on top. */
int table_look(const Sheet *s, int r, int c, uint32_t *fill, uint32_t *color, int *bold, int *edge) {
  const Table *t = s->ntable ? table_at(s, r, c) : NULL;
  if (!t || t->color == NO_COLOR) return 0;
  uint32_t light = 0, line = 0;
  for (int i = 0; i < 24; i += 8) {
    uint32_t v = (t->color >> i) & 255;
    light |= (v + (255 - v) * 21 / 25) << i;
    line |= (v + (255 - v) / 2) << i;
  }
  int head = t->header && r == t->g.r0, tot = t->totals && r == t->g.r1;
  *fill = head ? t->color : !tot && t->banded && !((r - t->g.r0 - t->header) & 1) ? light : NO_COLOR;
  *color = head ? 0xFFFFFF : NO_COLOR;
  *bold = head || tot;
  *edge = (int)line;
  return tot ? 2 : 1;
}

/* ── notes and links ─────────────────────────────────────────────────── */
const Note *note_at(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->nnote; i++) if (s->notes[i].r == r && s->notes[i].c == c) return &s->notes[i];
  return NULL;
}
const Link *link_at(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->nlink; i++) if (in_range(s->links[i].g, r, c)) return &s->links[i];
  return NULL;
}
void note_set(Sheet *s, int r, int c, const char *author, const char *text) {
  for (int i = 0; i < s->nnote; i++) if (s->notes[i].r == r && s->notes[i].c == c) {
      str_unref(s->notes[i].text);
      str_unref(s->notes[i].author);
      s->notes[i] = s->notes[--s->nnote];
      break;
    }
  if (!text || !*text) return;
  s->notes = xrealloc(s->notes, sizeof(Note) * (size_t)(s->nnote + 1));
  s->notes[s->nnote++] = (Note) {
    r, c, str_ref(text), str_ref(author ? author : "")
  };
}
void link_set(Sheet *s, Range g, const char *url) {
  int w = 0;
  for (int i = 0; i < s->nlink; i++) {
    Range q = s->links[i].g;
    if (q.r0 >= g.r0 && q.r1 <= g.r1 && q.c0 >= g.c0 && q.c1 <= g.c1) str_unref(s->links[i].url);
    else s->links[w++] = s->links[i];
  }
  s->nlink = w;
  if (!url || !*url) return;
  s->links = xrealloc(s->links, sizeof(Link) * (size_t)(w + 1));
  s->links[s->nlink++] = (Link) {
    g, str_ref(url)
  };
}
void pic_add(Sheet *s, Blob *b, double x, double y, double w, double h) {      /* takes over one use of b */
  s->pics = xrealloc(s->pics, sizeof(Pic) * (size_t)(s->npic + 1));
  s->pics[s->npic++] = (Pic) {
    b, x, y, w, h
  };
}
Blob *blob_new(const void *p, size_t n, const char *ext) {
  Blob *b = xcalloc(1, sizeof *b);
  b->ref = 1;
  b->n = n;
  b->p = xmalloc(n);
  memcpy(b->p, p, n);
  snprintf(b->ext, sizeof b->ext, "%s", ext);
  return b;
}
/* png, jpeg, gif or bmp by its first bytes, with the size in pixels; NULL otherwise */
const char *image_kind(const uint8_t *p, size_t n, int *w, int *h) {
#define BE16(q) ((q)[0] << 8 | (q)[1])
#define LE16(q) ((q)[0] | (q)[1] << 8)
  if (n > 24 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) {
    *w = BE16(p + 18);
    *h = BE16(p + 22);
    if (p[16] | p[17] | p[20] | p[21]) return NULL;
    return *w && *h ? "png" : NULL;
  }
  if (n > 10 && !memcmp(p, "GIF8", 4)) {
    *w = LE16(p + 6);
    *h = LE16(p + 8);
    return *w && *h ? "gif" : NULL;
  }
  if (n > 26 && p[0] == 'B' && p[1] == 'M') {
    *w = LE16(p + 18);
    *h = LE16(p + 22);
    if (p[25] & 128) *h = 65536 - *h;
    return *w && *h ? "bmp" : NULL;
  }
  if (n > 4 && p[0] == 0xFF && p[1] == 0xD8) for (size_t i = 2; i + 9 < n;) {
      if (p[i] != 0xFF) return NULL;
      int m = p[i + 1];
      if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
        *h = BE16(p + i + 5);
        *w = BE16(p + i + 7);
        return *w && *h ? "jpeg" : NULL;
      }
      if (m == 0xFF) {
        i++;
        continue;
      }
      i += 2 + (size_t)BE16(p + i + 2);
    }
  return NULL;
}

/* ── data validation ─────────────────────────────────────────────────── */
const Valid *valid_at(const Sheet *s, int r, int c) {
  for (int i = s->nvalid - 1; i >= 0; i--) if (in_range(s->valids[i].g, r, c)) return &s->valids[i];
  return NULL;
}
static void valid_unref(Valid *v) {
  const char **p = &v->f1;
  for (int i = 0; i < 6; i++) {
    str_unref(p[i]);
    p[i] = NULL;
  }
}
static void valid_push(Sheet *s, Valid v) {
  const char **p = &v.f1;
  for (int i = 0; i < 6; i++) p[i] = str_ref(p[i] ? p[i] : "");
  s->valids = xrealloc(s->valids, sizeof(Valid) * (size_t)(s->nvalid + 1));
  s->valids[s->nvalid++] = v;
}
void valid_set(Sheet *s, Range g, const Valid *v) {      /* NULL removes; rules partly under g keep the rest */
  int n = s->nvalid;
  for (int i = 0; i < n; i++) {
    Valid q = s->valids[i];
    Range k = q.g;
    if (k.r1 < g.r0 || k.r0 > g.r1 || k.c1 < g.c0 || k.c0 > g.c1) continue;
    Range part[4] = { { k.r0, k.c0, g.r0 - 1, k.c1 }, { g.r1 + 1, k.c0, k.r1, k.c1 },
      { k.r0 > g.r0 ? k.r0 : g.r0, k.c0, k.r1 < g.r1 ? k.r1 : g.r1, g.c0 - 1 }, { k.r0 > g.r0 ? k.r0 : g.r0, g.c1 + 1, k.r1 < g.r1 ? k.r1 : g.r1, k.c1 }
    };
    for (int j = 0; j < 4; j++) if (part[j].r0 <= part[j].r1 && part[j].c0 <= part[j].c1) {
        Valid z = q;
        z.g = part[j];
        char *a = formula_shift(q.f1, z.g.r0 - k.r0, z.g.c0 - k.c0), *b = formula_shift(q.f2, z.g.r0 - k.r0, z.g.c0 - k.c0);
        z.f1 = a;
        z.f2 = b;
        valid_push(s, z);
        free(a);
        free(b);
      }
    s->valids[i].g.r0 = -1;
  }
  int w = 0;
  for (int i = 0; i < s->nvalid; i++) if (s->valids[i].g.r0 < 0) valid_unref(&s->valids[i]);
    else s->valids[w++] = s->valids[i];
  s->nvalid = w;
  if (v) {
    Valid z = *v;
    z.g = g;
    valid_push(s, z);
  }
}
static Val valid_num(Sheet *s, const Valid *v, const char *f, int r, int c) {
  Val o;
  char fmt[64];
  if (parse_input(f, &o, fmt)) return o;
  char *q = formula_shift(f, r - v->g.r0, c - v->g.c0);
  o = book_eval(s->b, s, r, c, q);
  free(q);
  return o.t == T_ARR ? o.u.a->v[0] : o.t == T_EMPTY ? v_num(0) : o;
}
/* The choices of a list rule, as malloc'd text separated by newlines; NULL if it is no list */
char *valid_list(Sheet *s, const Valid *v, int r, int c) {
  Buf o = { 0 };
  char t[1024];
  if (v->type != DV_LIST) return NULL;
  buf_str(&o, "");
  if (v->f1[0] == '"') {
    size_t n = strlen(v->f1);
    for (const char *p = v->f1 + 1; p < v->f1 + n - 1;) {
      const char *e = memchr(p, ',', (size_t)(v->f1 + n - 1 - p));
      if (!e) e = v->f1 + n - 1;
      while (p < e && *p == ' ') p++;
      if (e > p) {
        buf_add(&o, p, (size_t)(e - p));
        buf_str(&o, "\n");
      }
      p = e + 1;
    }
    return o.p;
  }
  char *q = formula_shift(v->f1, r - v->g.r0, c - v->g.c0);
  Ref ref;
  if (resolve_ref(s->b, s, q, &ref)) {
    Range g = ref_clip(&ref);
    for (int i = g.r0; i <= g.r1; i++) for (int k = g.c0; k <= g.c1; k++) {
        cell_display(ref.s, i, k, t, sizeof t, NULL);
        if (*t) {
          buf_str(&o, t);
          buf_str(&o, "\n");
        }
      }
  } else {
    Val a = book_eval(s->b, s, r, c, q);
    int R, C;
    val_dims(a, &R, &C);
    for (int i = 0; i < R * C; i++) {
      fmt_value("", a.t == T_ARR ? a.u.a->v[i] : a, t, sizeof t, NULL);
      if (*t) {
        buf_str(&o, t);
        buf_str(&o, "\n");
      }
    }
  }
  free(q);
  return o.p;
}
int valid_ok(Sheet *s, const Valid *v, int r, int c) {   /* judges the value the cell has now */
  char t[1024];
  Cell *x = cell_get(s, r, c);
  Val a = x ? x->v : v_empty();
  if (a.t == T_EMPTY) return v->blank || v->type == DV_ANY;
  if (v->type == DV_ANY) return 1;
  if (v->type == DV_LIST) {
    char *l = valid_list(s, v, r, c);
    int ok = 0;
    cell_display(s, r, c, t, sizeof t, NULL);
    for (char *p = l, *e; !ok && (e = strchr(p, '\n')); p = e + 1) {
      *e = 0;
      Val q;
      char fmt[64];
      ok = !strcmp(p, t) || (a.t == T_NUM && parse_input(p, &q, fmt) && q.t == T_NUM && q.u.n == a.u.n) || (v->f1[0] != '"' && str_ieq(p, t));
    }
    free(l);
    return ok;
  }
  if (v->type == DV_CUSTOM) {
    Val q = valid_num(s, v, v->f1, r, c);
    return (q.t == T_BOOL || q.t == T_NUM) && q.u.n != 0;
  }
  double n;
  if (v->type == DV_LENGTH) {
    cell_display(s, r, c, t, sizeof t, NULL);
    n = 0;
    for (const char *p = a.t == T_STR ? a.u.s : t; *p; utf8_next(&p)) n++;
  }
  else if (a.t != T_NUM) return 0;
  else n = a.u.n;
  if (v->type == DV_WHOLE && n != floor(n)) return 0;
  Val lo = valid_num(s, v, v->f1, r, c);
  if (lo.t != T_NUM) return 1;
  double p = lo.u.n, q = p;
  if (v->op <= DO_OUTSIDE) {
    Val hi = valid_num(s, v, v->f2, r, c);
    if (hi.t != T_NUM) return 1;
    q = hi.u.n;
  }
  switch (v->op) {
  case DO_BETWEEN:
    return n >= p && n <= q;
  case DO_OUTSIDE:
    return n < p || n > q;
  case DO_EQ:
    return n == p;
  case DO_NE:
    return n != p;
  case DO_GT:
    return n > p;
  case DO_LT:
    return n < p;
  case DO_GE:
    return n >= p;
  default:
    return n <= p;
  }
}

static uint8_t *base64_in(const char *p, const char *e, size_t *n);
/* ── sheet protection ────────────────────────────────────────────────── */
static void sha512(const uint8_t *p, size_t n, uint8_t out[64]) {
  static uint64_t K[80], H0[8];
  if (!K[0]) {                                                   /* fractional parts of the roots of the first primes */
    int k = 0;
    for (int q = 2; k < 80; q++) {
      int prime = 1;
      for (int d = 2; d * d <= q; d++) if (q % d == 0) {
          prime = 0;
          break;
        }
      if (!prime) continue;
      for (int cube = 0; cube < 2; cube++) {
        if (!cube && k >= 8) continue;
        /* the largest x with x^2 (or x^3) <= q * 2^(64 * 2 or 3), digit by digit in 32-bit limbs */
        uint64_t x = 0;
        uint32_t whole = 1;
        while (cube ? (whole + 1) * (whole + 1) * (whole + 1) <= (uint32_t)q : (whole + 1) * (whole + 1) <= (uint32_t)q) whole++;
        for (int bit = 63; bit >= 0; bit--) {
          uint64_t t = x | 1ull << bit;
          uint32_t a[3] = { (uint32_t)t, (uint32_t)(t >> 32), whole }, m[9] = { 1 };
          int len = 1;
          for (int e = 0; e < 2 + cube; e++) {
            uint32_t o[9] = { 0 };
            for (int i = 0; i < len; i++) {
              uint64_t c = 0;
              for (int j = 0; j < 3; j++) {
                c += (uint64_t)m[i] * a[j] + o[i + j];
                o[i + j] = (uint32_t)c;
                c >>= 32;
              }
              for (int j = i + 3; c && j < 9; j++) {
                c += o[j];
                o[j] = (uint32_t)c;
                c >>= 32;
              }
            }
            len = len + 3 > 9 ? 9 : len + 3;
            memcpy(m, o, sizeof m);
          }
          if (m[cube ? 6 : 4] < (uint32_t)q) x = t;
        }
        if (cube) K[k] = x;
        else H0[k] = x;
      }
      k++;
    }
  }
  uint64_t h[8];
  memcpy(h, H0, sizeof h);
  uint8_t b[128];
  for (size_t i = 0, end = (n + 17 + 127) / 128 * 128; i < end; i += 128) {
    size_t k = i < n ? n - i < 128 ? n - i : 128 : 0;
    memset(b, 0, sizeof b);
    if (k) memcpy(b, p + i, k);
    if (k < 128 && i + k == n) b[k] = 0x80;
    if (i + 128 == end) for (int j = 0; j < 8; j++) b[127 - j] = (uint8_t)((uint64_t)n * 8 >> (8 * j));
    uint64_t w[80], v[8];
    for (int j = 0; j < 16; j++) {
      w[j] = 0;
      for (int q = 0; q < 8; q++) w[j] = w[j] << 8 | b[j * 8 + q];
    }
#define ROR(x, s) ((x) >> (s) | (x) << (64 - (s)))
    for (int j = 16; j < 80; j++) w[j] = w[j - 16] + (ROR(w[j - 15], 1) ^ ROR(w[j - 15], 8) ^ w[j - 15] >> 7) + w[j - 7] + (ROR(w[j - 2], 19) ^ ROR(w[j - 2], 61) ^ w[j - 2] >> 6);
    memcpy(v, h, sizeof v);
    for (int j = 0; j < 80; j++) {
      uint64_t t1 = v[7] + (ROR(v[4], 14) ^ ROR(v[4], 18) ^ ROR(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[j] + w[j];
      uint64_t t2 = (ROR(v[0], 28) ^ ROR(v[0], 34) ^ ROR(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
      memmove(v + 1, v, 7 * sizeof *v);
      v[4] += t1;
      v[0] = t1 + t2;
    }
#undef ROR
    for (int j = 0; j < 8; j++) h[j] += v[j];
  }
  for (int i = 0; i < 64; i++) out[i] = (uint8_t)(h[i / 8] >> (56 - i % 8 * 8));
}
static void prot_hash(const char *pw, const uint8_t *salt, size_t ns, int spin, uint8_t out[64]) {      /* ISO/IEC 29500, 18.3.1.85 */
  Buf b = { 0 };
  buf_add(&b, salt, ns);
  while (*pw) {
    int c = utf8_next(&pw);
    uint16_t u[2] = { (uint16_t)c, 0 };
    int k = 1;
    if (c > 0xFFFF) {
      u[0] = (uint16_t)(0xD7C0 + (c >> 10));
      u[1] = (uint16_t)(0xDC00 | (c & 0x3FF));
      k = 2;
    }
    for (int i = 0; i < k; i++) {
      uint8_t q[2] = { (uint8_t)u[i], (uint8_t)(u[i] >> 8) };
      buf_add(&b, q, 2);
    }
  }
  sha512((uint8_t *)b.p, b.n, out);
  free(b.p);
  uint8_t t[68];
  for (int i = 0; i < spin; i++) {
    memcpy(t, out, 64);
    for (int k = 0; k < 4; k++) t[64 + k] = (uint8_t)(i >> (8 * k));
    sha512(t, 68, out);
  }
}
static int prot_old(const char *pw) {                              /* the 16-bit hash of older files */
  size_t n = strlen(pw);
  int h = 0;
  for (size_t i = n; i > 0; i--) {
    h = (h >> 14 & 1) | (h << 1 & 0x7FFF);
    h ^= (uint8_t)pw[i - 1];
  }
  h = (h >> 14 & 1) | (h << 1 & 0x7FFF);
  return h ^ (int)n ^ 0xCE4B;
}
void sheet_protect(Sheet *s, const char *pw, unsigned deny) {
  Protect *p = &s->prot;
  memset(p, 0, sizeof *p);
  p->on = 1;
  p->deny = (uint16_t)deny;
  if (!pw || !*pw) return;
  static uint32_t count;
  struct {
    time_t t;
    clock_t c;
    uint32_t n;
    const void *a, *b;
    char pw[64];
  } seed;
  uint8_t h[64];
  Buf o = { 0 };
  memset(&seed, 0, sizeof seed);
  seed.t = time(NULL);
  seed.c = clock();
  seed.n = ++count;
  seed.a = s;
  seed.b = &seed;
  snprintf(seed.pw, sizeof seed.pw, "%s", pw);
  sha512((uint8_t *)&seed, sizeof seed, h);
  base64_out(&o, h, 16);
  snprintf(p->salt, sizeof p->salt, "%s", o.p);
  p->spin = 100000;
  strcpy(p->alg, "SHA-512");
  uint8_t salt[16];
  memcpy(salt, h, 16);
  prot_hash(pw, salt, 16, p->spin, h);
  o.n = 0;
  base64_out(&o, h, 64);
  snprintf(p->hash, sizeof p->hash, "%s", o.p);
  free(o.p);
}
int sheet_password_ok(const Sheet *s, const char *pw) {            /* -1: cannot tell */
  const Protect *p = &s->prot;
  if (!*p->hash) return 1;
  if (!*p->alg) return prot_old(pw) == (int)strtol(p->hash, NULL, 16);
  if (strcmp(p->alg, "SHA-512") || p->spin < 0 || p->spin > 10000000) return -1;
  size_t ns;
  uint8_t h[64], *salt = base64_in(p->salt, p->salt + strlen(p->salt), &ns);
  prot_hash(pw, salt, ns, p->spin, h);
  free(salt);
  Buf o = { 0 };
  base64_out(&o, h, 64);
  int ok = !strcmp(o.p, p->hash);
  free(o.p);
  return ok;
}
int cells_locked(const Sheet *s, Range g) {
  if (!s->prot.on) return 0;
  if ((double)(g.r1 - g.r0 + 1) * (g.c1 - g.c0 + 1) > 200000) return 1;
  for (int r = g.r0; r <= g.r1; r++) for (int c = g.c0; c <= g.c1; c++) if (!cell_style(s, r, c)->unlocked) return 1;
  return 0;
}
static const char *const g_prot_names[PR_COUNT] = { "formatCells", "formatColumns", "formatRows", "insertColumns", "insertRows", "insertHyperlinks", "deleteColumns", "deleteRows", "sort", "autoFilter", "pivotTables", "objects", "scenarios", "selectLockedCells", "selectUnlockedCells" };

/* ── pivot reports ───────────────────────────────────────────────────── */
int sheet_ja;                          /* reports in Japanese */
static const char *const g_pfn[2][PA_COUNT_] = { { "Sum of ", "Count of ", "Average of ", "Max of ", "Min of ", "Product of ", "Count numbers of " },
  { "合計 / ", "個数 / ", "平均 / ", "最大 / ", "最小 / ", "積 / ", "数値の個数 / " }
};
static void field_free(PField *f) {
  str_unref(f->name);
  for (int i = 0; i < f->nhide; i++) str_unref(f->hide[i]);
  free(f->hide);
}
static void pivot_strings(Pivot *p, int copy) {
  PField *f = p->f;
  for (int i = 0; i < PV_MAX; i++) {
    if (!copy) {
      field_free(&f[i]);
      continue;
    }
    str_again(f[i].name);
    f[i].hide = dup_array(f[i].hide, f[i].nhide, sizeof(char *));
    for (int k = 0; k < f[i].nhide; k++) str_again(f[i].hide[k]);
  }
  if (copy) str_again(p->src);
  else str_unref(p->src);
}
int pivot_source(Book *b, Sheet *home, const char *src, Ref *o) {
  Table *t = table_named(b, src, strlen(src), &o->s);
  if (t) {
    o->g = t->g;
    o->g.r1 -= t->totals;
    return t->header && o->g.r1 > o->g.r0;
  }
  if (!resolve_ref(b, home, src, o)) return 0;
  o->g = ref_clip(o);
  return o->g.r1 > o->g.r0;
}
void pivot_field_set(PField *f, const char *name, int where, int fn) {
  field_free(f);
  memset(f, 0, sizeof *f);
  if (name) f->name = str_ref(name);
  f->where = name ? where : 0;
  f->fn = fn;
}
int pivot_add(Sheet *s, const char *src, int r, int c) {
  s->pivots = xrealloc(s->pivots, sizeof(Pivot) * (size_t)(s->npivot + 1));
  Pivot *p = &s->pivots[s->npivot];
  memset(p, 0, sizeof *p);
  p->src = str_ref(src);
  p->r = r;
  p->c = c;
  p->out = mk_range(r, c, r - 1, c - 1);
  p->grand_r = p->grand_c = p->subtotal = 1;
  return s->npivot++;
}
int pivot_at(const Sheet *s, int r, int c) {
  for (int i = 0; i < s->npivot; i++) if (in_range(s->pivots[i].out, r, c)) return i;
  return -1;
}
static void pivot_clear(Sheet *s, Pivot *p) {
  if (p->out.r1 >= p->out.r0) range_clear(s, p->out, CLR_ALL);
  p->out = mk_range(p->r, p->c, p->r - 1, p->c - 1);
}
void pivot_remove(Sheet *s, int i, int keep_cells) {
  if (!keep_cells) pivot_clear(s, &s->pivots[i]);
  pivot_strings(&s->pivots[i], 0);
  memmove(s->pivots + i, s->pivots + i + 1, sizeof(Pivot) * (size_t)(s->npivot - i - 1));
  s->npivot--;
}
typedef struct {
  Val v;
  const char *t;
} PItem;     /* t: shared display text; equal text, same item */
static int pitem_cmp(const void *a, const void *b) {
  const PItem *x = a, *y = b;
  int e = (x->v.t == T_EMPTY) - (y->v.t == T_EMPTY);
  if (e) return e;
  e = val_cmp(x->v, y->v);
  return e ? e : strcmp(x->t, y->t);
}
typedef struct {
  double sum, prod, min, max;
  int n, num;
} PAcc;
static void pacc_add(PAcc *a, Val v) {
  if (v.t != T_EMPTY) a->n++;
  if (v.t != T_NUM) return;
  double d = v.u.n;
  if (!a->num++) {
    a->min = a->max = d;
    a->prod = 1;
  }
  a->sum += d;
  a->prod *= d;
  if (d < a->min) a->min = d;
  if (d > a->max) a->max = d;
}
static Val pacc_val(const PAcc *a, int fn) {
  if (fn == PA_COUNT) return a->n ? v_num(a->n) : v_empty();
  if (fn == PA_COUNTNUM) return a->n ? v_num(a->num) : v_empty();
  if (!a->n) return v_empty();
  if (!a->num) return fn == PA_AVERAGE ? v_err(E_DIV0) : v_num(0);
  return v_num(fn == PA_SUM ? a->sum : fn == PA_AVERAGE ? a->sum / a->num : fn == PA_MAX ? a->max : fn == PA_MIN ? a->min : a->prod);
}
/* One side of the report: the distinct item tuples in order, and the lines made of them. */
typedef struct {
  int nf, n, *key;
  int nline, *line, *level, *hits;
} PSide;       /* level = nf: a leaf; less: subtotal of the first `level` fields */
static int g_side_nf;
static int side_cmp(const void *a, const void *b) {
  const int *x = a, *y = b;
  for (int i = 0; i < g_side_nf; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
  return 0;
}
static void side_line(PSide *s, int key, int level) {
  s->line = xrealloc(s->line, sizeof(int) * (size_t)(s->nline + 1));
  s->level = xrealloc(s->level, sizeof(int) * (size_t)(s->nline + 1));
  s->line[s->nline] = key;
  s->level[s->nline++] = level;
}
static PSide side_make(int *const *item, int nf, int n, int sub, int grand) {   /* item[field][row]; -1 in item[0]: row left out */
  PSide s = { .nf = nf };
  int w = nf ? nf : 1, k = 0;
  s.key = xmalloc(sizeof(int) * (size_t)w * (size_t)(n + 1));
  if (nf) {
    for (int i = 0; i < n; i++) {
      for (int f = 0; f < nf; f++) s.key[k * w + f] = item[f][i];
      k++;
      if (k > 1 && !memcmp(s.key + (k - 1) * w, s.key + (k - 2) * w, sizeof(int) * (size_t)w)) k--;
    }
    g_side_nf = nf;
    qsort(s.key, (size_t)k, sizeof(int) * (size_t)w, side_cmp);
    for (int i = 0; i < k; i++) if (!s.n || side_cmp(s.key + i * w, s.key + (s.n - 1) * w)) {
        memmove(s.key + s.n * w, s.key + i * w, sizeof(int) * (size_t)w);
        s.n++;
      }
  } else {
    s.n = 1;
    s.key[0] = 0;
  }
  for (int i = 0; i < s.n; i++) {
    side_line(&s, i, nf);
    for (int l = nf - 1; l > 0 && sub; l--) if (i + 1 == s.n || memcmp(s.key + i * w, s.key + (i + 1) * w, sizeof(int) * (size_t)l)) side_line(&s, i, l);
  }
  if (nf && grand) side_line(&s, s.n - 1, 0);
  int last[PV_MAX + 1];                       /* the lines a row counts for: its leaf, the subtotals above it, the grand total */
  s.hits = xmalloc(sizeof(int) * (size_t)s.n * (size_t)(nf + 1));
  for (int l = 0; l <= nf; l++) last[l] = -1;
  for (int i = s.nline - 1; i >= 0; i--) {
    for (int l = s.level[i]; l <= nf; l++) last[l] = l == s.level[i] ? i : -1;
    if (s.level[i] == nf) for (int l = 0; l <= nf; l++) s.hits[s.line[i] * (nf + 1) + l] = last[l];
  }
  return s;
}
static void side_free(PSide *s) {
  free(s->key);
  free(s->line);
  free(s->level);
  free(s->hits);
}
static const int *side_hits(const PSide *s, const int *key) {      /* nf + 1 lines, -1: none */
  int lo = 0, hi = s->n - 1, w = s->nf ? s->nf : 1;
  g_side_nf = s->nf;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (side_cmp(s->key + m * w, key) < 0) lo = m + 1;
    else hi = m;
  }
  return s->hits + lo * (s->nf + 1);
}
static void pivot_mark(Style *st, void *ud) {
  const uint32_t *u = ud;
  if (u[0] != NO_COLOR) st->fill = u[0];
  if (u[1]) st->bold = 1;
  if (u[2]) {
    st->border[SIDE_T] = BS_THIN;
    st->bcolor[SIDE_T] = u[2];
  }
}
static void pivot_put(Sheet *s, int r, int c, Val v, const char *fmt) {
  if (v.t != T_EMPTY) cell_set_val(s, r, c, v);
  if (fmt && *fmt) {
    Style st = *cell_style(s, r, c);
    snprintf(st.fmt, sizeof st.fmt, "%s", fmt);
    cell_set_style(s, r, c, &st);
  }
}
/* Fills the report in again. NULL when done, otherwise why not (and nothing changed). */
const char *pivot_refresh(Sheet *s, int idx) {
  Pivot *p = &s->pivots[idx];
  Book *b = s->b;
  Ref src;
  const char *why = NULL;
  char t[600];
  book_recalc(b);
  if (!pivot_source(b, s, p->src, &src)) return "The source range of the report is not valid.";
  if (src.s == s && !(src.g.r1 < p->out.r0 || src.g.r0 > p->out.r1 || src.g.c1 < p->out.c0 || src.g.c0 > p->out.c1)) return "The report must not cover its source.";
  int n = src.g.r1 - src.g.r0, nr = 0, nc = 0, nv = 0, nf = 0, col[PV_MAX], R[PV_MAX], C[PV_MAX], V[PV_MAX], F[PV_MAX];
  PItem *items[PV_MAX] = { 0 };
  int *item[PV_MAX] = { 0 }, nitem[PV_MAX] = { 0 };
  uint8_t *skip = xcalloc((size_t)n + 1, 1);
  for (int i = 0; i < PV_MAX; i++) {
    PField *f = &p->f[i];
    if (!f->where) continue;
    col[i] = -1;
    for (int c = src.g.c0; c <= src.g.c1; c++) {
      cell_display(src.s, src.g.r0, c, t, sizeof t, NULL);
      if (str_ieq(t, f->name)) {
        col[i] = c;
        break;
      }
    }
    if (col[i] < 0) {
      why = "A field of the report is missing in its source.";
      goto done;
    }
    if (f->where == PW_VALUE) {
      V[nv++] = i;
      continue;
    }
    if (f->where == PW_ROW) R[nr++] = i;
    else if (f->where == PW_COL) C[nc++] = i;
    else F[nf++] = i;
    PItem *raw = xmalloc(sizeof(PItem) * (size_t)n);
    for (int r = 0; r < n; r++) {
      const Cell *x = cell_get(src.s, src.g.r0 + 1 + r, col[i]);
      cell_display(src.s, src.g.r0 + 1 + r, col[i], t, sizeof t, NULL);
      raw[r].t = str_ref(t);
      raw[r].v = x && *t ? x->v : v_empty();
      for (int k = 0; k < f->nhide; k++) if (raw[r].t == f->hide[k]) skip[r] = 1;     /* shared text: same pointer */
    }
    PItem *all = dup_array(raw, n, sizeof(PItem));
    int *id = xmalloc(sizeof(int) * (size_t)n);
    qsort(all, (size_t)n, sizeof(PItem), pitem_cmp);
    items[i] = xmalloc(sizeof(PItem) * (size_t)n);
    for (int r = 0; r < n; r++) {
      if (!r || all[r].t != all[r - 1].t) items[i][nitem[i]++] = all[r];
      id[r] = nitem[i] - 1;
    }
    item[i] = xmalloc(sizeof(int) * (size_t)n);
    for (int r = 0; r < n; r++) {
      const PItem *q = bsearch(&raw[r], all, (size_t)n, sizeof(PItem), pitem_cmp);
      item[i][r] = q ? id[q - all] : 0;
    }
    for (int r = 0; r < n; r++) str_unref(raw[r].t);
    free(raw);
    free(all);
    free(id);
  }
done:
  if (why || !(nr + nc + nv)) {
    if (!why) why = "Choose at least one field.";
    for (int i = 0; i < PV_MAX; i++) {
      free(items[i]);
      free(item[i]);
    }
    free(skip);
    return why;
  }
  /* keep the rows that pass the filters */
  int m = 0;
  int *rows = xmalloc(sizeof(int) * (size_t)(n + 1));
  for (int r = 0; r < n; r++) if (!skip[r]) rows[m++] = r;
  int *ri[PV_MAX], *ci[PV_MAX];
  for (int i = 0; i < nr; i++) {
    ri[i] = xmalloc(sizeof(int) * (size_t)(m + 1));
    for (int k = 0; k < m; k++) ri[i][k] = item[R[i]][rows[k]];
  }
  for (int i = 0; i < nc; i++) {
    ci[i] = xmalloc(sizeof(int) * (size_t)(m + 1));
    for (int k = 0; k < m; k++) ci[i][k] = item[C[i]][rows[k]];
  }
  PSide a = side_make(ri, nr, m, p->subtotal, p->grand_r), z = side_make(ci, nc, m, p->subtotal, p->grand_c);
  int vw = nv ? nv : 1, left = nr ? nr : 1, two = nc > 0, top = nf ? nf + 1 : 0, hrows = two ? nc + 1 : 1, cr = two && nv < 2;
  int64_t cells = (int64_t)a.nline * z.nline * vw;
  Range out = mk_range(p->r, p->c, p->r + top + hrows + a.nline - 1, p->c + left + (nv || nc ? z.nline * vw : 0) - 1);
  if (nf && out.c1 < p->c + 1) out.c1 = p->c + 1;
  if (!m) why = "The filters leave no rows.";
  else if (cells > 4000000 || out.r1 >= MAX_ROWS || out.c1 >= MAX_COLS) why = "The report would be too large.";
  for (int i = 0; i < s->npivot && !why; i++) {
    Range q = s->pivots[i].out;
    if (i != idx && !(q.r1 < out.r0 || q.r0 > out.r1 || q.c1 < out.c0 || q.c0 > out.c1)) why = "The report would cover another report.";
  }
  if (!why && src.s == s && !(src.g.r1 < out.r0 || src.g.r0 > out.r1 || src.g.c1 < out.c0 || src.g.c0 > out.c1)) why = "The report must not cover its source.";
  for (int r = out.r0; r <= out.r1 && !why; r++) for (int c = out.c0; c <= out.c1; c++) if (!in_range(p->out, r, c) && filled(s, r, c)) {
        why = "There is other data where the report would go.";
        break;
      }
  if (!why) {
    PAcc *acc = xcalloc((size_t)cells, sizeof(PAcc));
    char fmt[PV_MAX][64];
    for (int i = 0; i < nv; i++) {
      fmt[i][0] = 0;
      int fn = p->f[V[i]].fn;
      if (fn != PA_COUNT && fn != PA_COUNTNUM) for (int k = 0; k < m && !fmt[i][0] && k < 50; k++) strcpy(fmt[i], cell_style(src.s, src.g.r0 + 1 + rows[k], col[V[i]])->fmt);
    }
    for (int k = 0; k < m; k++) {
      int kr[PV_MAX] = { 0 }, kc[PV_MAX] = { 0 };
      for (int i = 0; i < nr; i++) kr[i] = ri[i][k];
      for (int i = 0; i < nc; i++) kc[i] = ci[i][k];
      const int *hr = side_hits(&a, kr), *hc = side_hits(&z, kc);
      for (int v = 0; v < nv; v++) {
        const Cell *x = cell_get(src.s, src.g.r0 + 1 + rows[k], col[V[v]]);
        if (x) for (int i = 0; i <= nr; i++) for (int j = 0; j <= nc; j++) if (hr[i] >= 0 && hc[j] >= 0) pacc_add(&acc[((int64_t)hr[i] * z.nline + hc[j]) * vw + v], x->v);
      }
    }
    const char *grand = sheet_ja ? "総計" : "Grand Total", *blank = sheet_ja ? "(空白)" : "(blank)", *total = sheet_ja ? " 集計" : " Total";
    /* item texts are read back from the source before the old report goes */
    pivot_clear(s, p);
    p->out = out;
    for (int i = 0; i < nf; i++) {
      const PField *f = &p->f[F[i]];
      pivot_put(s, p->r + i, p->c, v_str(f->name), NULL);
      if (!f->nhide) snprintf(t, sizeof t, "%s", sheet_ja ? "(すべて)" : "(All)");
      else snprintf(t, sizeof t, sheet_ja ? "(%d 件を除外)" : "(%d hidden)", f->nhide);
      pivot_put(s, p->r + i, p->c + 1, v_str(t), NULL);
    }
    int hr = p->r + top, br = hr + hrows;
#define PV_LABEL(v) (snprintf(t, sizeof t, "%s%s", g_pfn[sheet_ja][p->f[V[v]].fn], p->f[V[v]].name), v_str(t))
#define PV_ITEM(fi, k) (items[fi][k].v.t == T_EMPTY ? v_str(blank) : items[fi][k].v)
    for (int i = 0; i < nr; i++) pivot_put(s, br - 1, p->c + i, v_str(p->f[R[i]].name), NULL);
    if (cr) {
      if (nv) pivot_put(s, hr, p->c, PV_LABEL(0), NULL);
      *t = 0;
      for (int i = 0; i < nc; i++) {
        size_t l = strlen(t);
        snprintf(t + l, 500 - l, "%s%s", i ? " / " : "", p->f[C[i]].name);
      }
      pivot_put(s, hr, p->c + left, v_str(t), NULL);
    }
    for (int j = 0; j < z.nline; j++) {
      int c = p->c + left + j * vw, lv = z.level[j];
      const int *key = z.key + z.line[j] * (nc ? nc : 1);
      if (two) {
        if (!lv) pivot_put(s, hr + cr, c, v_str(grand), NULL);
        else for (int i = 0; i < lv; i++) {
            if (j && lv == nc && z.level[j - 1] == nc && i < nc - 1 && !memcmp(key, z.key + z.line[j - 1] * nc, sizeof(int) * (size_t)(i + 1))) continue;
            if (lv < nc && i < lv - 1) continue;
            if (lv < nc) {
              fmt_value(cell_style(src.s, src.g.r0 + 1, col[C[i]])->fmt, PV_ITEM(C[i], key[i]), t, 500, NULL);
              strcat(t, total);
              pivot_put(s, hr + cr + i, c, v_str(t), NULL);
            }
            else pivot_put(s, hr + cr + i, c, PV_ITEM(C[i], key[i]), cell_style(src.s, src.g.r0 + 1, col[C[i]])->fmt);
          }
      }
      if (!two || nv > 1) for (int v = 0; v < nv; v++) pivot_put(s, br - 1, c + v, PV_LABEL(v), NULL);
    }
    for (int i = 0; i < a.nline; i++) {
      int r = br + i, lv = a.level[i];
      const int *key = a.key + a.line[i] * (nr ? nr : 1);
      if (!nr) pivot_put(s, r, p->c, nv == 1 && !two ? PV_LABEL(0) : v_str(grand), NULL);
      else if (!lv) pivot_put(s, r, p->c, v_str(grand), NULL);
      else if (lv < nr) {
        fmt_value(cell_style(src.s, src.g.r0 + 1, col[R[lv - 1]])->fmt, PV_ITEM(R[lv - 1], key[lv - 1]), t, 500, NULL);
        strcat(t, total);
        pivot_put(s, r, p->c + lv - 1, v_str(t), NULL);
      }
      else for (int k = 0; k < nr; k++) {
          if (i && k < nr - 1 && a.level[i - 1] == nr && !memcmp(key, a.key + a.line[i - 1] * nr, sizeof(int) * (size_t)(k + 1))) continue;
          pivot_put(s, r, p->c + k, PV_ITEM(R[k], key[k]), cell_style(src.s, src.g.r0 + 1, col[R[k]])->fmt);
        }
      for (int j = 0; j < z.nline; j++) for (int v = 0; v < nv; v++) pivot_put(s, r, p->c + left + j * vw + v, pacc_val(&acc[((int64_t)i * z.nline + j) * vw + v], p->f[V[v]].fn), fmt[v]);
      if (lv < nr) {
        uint32_t u[3] = { NO_COLOR, 1, lv ? 0 : 0x8FA79B };
        range_style(s, mk_range(r, p->c, r, out.c1), pivot_mark, u);
      }
    }
    uint32_t u[3] = { 0xDCEBE2, 1, 0 };
    range_style(s, mk_range(hr, p->c, br - 1, out.c1), pivot_mark, u);
    for (int j = 0; j < z.nline && two; j++) if (z.level[j] < nc) {
        uint32_t q[3] = { NO_COLOR, 1, 0 };
        range_style(s, mk_range(br, p->c + left + j * vw, out.r1, p->c + left + j * vw + vw - 1), pivot_mark, q);
      }
    free(acc);
  }
  side_free(&a);
  side_free(&z);
  for (int i = 0; i < nr; i++) free(ri[i]);
  for (int i = 0; i < nc; i++) free(ci[i]);
  for (int i = 0; i < PV_MAX; i++) {
    free(items[i]);
    free(item[i]);
  }
  free(rows);
  free(skip);
  return why;
}

/* ==== files: deflate and zip ======================================== */

static const uint16_t g_lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t g_lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t g_dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t g_dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

typedef struct {
  const uint8_t *p, *end;
  uint32_t bits;
  int nb, bad;
} BitIn;
typedef struct {
  uint16_t cnt[16], sym[288];
  uint16_t fast[512];        /* the next 9 bits: length << 9 | symbol, 0 = longer (huff_get bit by bit) */
} Huff;
static uint32_t bits_in(BitIn *b, int n) {
  while (b->nb < n) {
    if (b->p >= b->end) {
      b->bad = 1;
      return 0;
    }
    b->bits |= (uint32_t)*b->p++ << b->nb;
    b->nb += 8;
  }
  uint32_t v = b->bits & ((1u << n) - 1);
  b->bits >>= n;
  b->nb -= n;
  return v;
}
static void huff_make(Huff *h, const uint8_t *len, int n) {
  uint16_t off[16] = { 0 };
  memset(h->cnt, 0, sizeof h->cnt);
  for (int i = 0; i < n; i++) h->cnt[len[i]]++;
  h->cnt[0] = 0;
  for (int i = 1; i < 15; i++) off[i + 1] = (uint16_t)(off[i] + h->cnt[i]);
  for (int i = 0; i < n; i++) if (len[i]) h->sym[off[len[i]]++] = (uint16_t)i;
  for (int v = 0; v < 512; v++) {                            /* what huff_get finds for these 9 bits */
    int code = 0, first = 0, idx = 0;
    h->fast[v] = 0;
    for (int l = 1; l < 10; l++) {
      code |= v >> (l - 1) & 1;
      int c = h->cnt[l];
      if (code - c < first) {
        h->fast[v] = (uint16_t)(l << 9 | h->sym[idx + code - first]);
        break;
      }
      idx += c;
      first = (first + c) << 1;
      code <<= 1;
    }
  }
}
static int huff_get(BitIn *b, const Huff *h) {
  while (b->nb < 9 && b->p < b->end) {
    b->bits |= (uint32_t)*b->p++ << b->nb;
    b->nb += 8;
  }
  int f = h->fast[b->bits & 511];
  if (f && f >> 9 <= b->nb) {
    b->bits >>= f >> 9;
    b->nb -= f >> 9;
    return f & 511;
  }
  int code = 0, first = 0, idx = 0;
  for (int l = 1; l < 16; l++) {
    code |= (int)bits_in(b, 1);
    if (b->bad) return -1;
    int c = h->cnt[l];
    if (code - c < first) return h->sym[idx + code - first];
    idx += c;
    first = (first + c) << 1;
    code <<= 1;
  }
  return -1;
}
static uint8_t *inflate_raw(const uint8_t *p, size_t n, size_t size) {   /* NULL unless exactly size bytes come out */
  BitIn b = { p, p + n, 0, 0, 0 };
  uint8_t *o = malloc(size + 1);
  size_t k = 0;
  int last = 0;
  if (!o) return NULL;
  while (!last && !b.bad) {
    last = (int)bits_in(&b, 1);
    int type = (int)bits_in(&b, 2);
    if (type == 0) {
      b.p -= b.nb / 8;                                       /* whole bytes that huff_get read ahead */
      b.bits = 0;
      b.nb = 0;
      if (b.end - b.p < 4) break;
      size_t l = (size_t)b.p[0] | (size_t)b.p[1] << 8;
      b.p += 4;
      if ((size_t)(b.end - b.p) < l || size - k < l) {
        b.bad = 1;
        break;
      }
      memcpy(o + k, b.p, l);
      k += l;
      b.p += l;
      continue;
    }
    if (type == 3) {
      b.bad = 1;
      break;
    }
    uint8_t len[320] = { 0 };
    Huff L, D;
    int nl = 288, nd = 30;
    if (type == 1) {
      for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      for (int i = 0; i < 30; i++) len[288 + i] = 5;
    } else {
      static const uint8_t ord[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
      uint8_t cl[19] = { 0 };
      nl = (int)bits_in(&b, 5) + 257;
      nd = (int)bits_in(&b, 5) + 1;
      int nc = (int)bits_in(&b, 4) + 4;
      if (nl > 286 || nd > 30) {
        b.bad = 1;
        break;
      }
      for (int i = 0; i < nc; i++) cl[ord[i]] = (uint8_t)bits_in(&b, 3);
      huff_make(&L, cl, 19);
      for (int i = 0; i < nl + nd && !b.bad;) {
        int s = huff_get(&b, &L), rep = 1, v = s;
        if (s < 0) {
          b.bad = 1;
          break;
        }
        if (s == 16) {
          if (!i) {
            b.bad = 1;
            break;
          }
          v = len[i - 1];
          rep = 3 + (int)bits_in(&b, 2);
        }
        else if (s == 17) {
          v = 0;
          rep = 3 + (int)bits_in(&b, 3);
        }
        else if (s == 18) {
          v = 0;
          rep = 11 + (int)bits_in(&b, 7);
        }
        if (i + rep > nl + nd) {
          b.bad = 1;
          break;
        }
        while (rep--) len[i++] = (uint8_t)v;
      }
      if (b.bad) break;
    }
    huff_make(&L, len, nl);
    huff_make(&D, len + nl, nd);
    for (;;) {
      int s = huff_get(&b, &L);
      if (s < 0) {
        b.bad = 1;
        break;
      }
      if (s == 256) break;
      if (s < 256) {
        if (k >= size) {
          b.bad = 1;
          break;
        }
        o[k++] = (uint8_t)s;
        continue;
      }
      if (s > 285) {
        b.bad = 1;
        break;
      }
      size_t l = g_lbase[s - 257] + bits_in(&b, g_lext[s - 257]);
      int d = huff_get(&b, &D);
      if (d < 0 || d > 29) {
        b.bad = 1;
        break;
      }
      size_t dist = g_dbase[d] + bits_in(&b, g_dext[d]);
      if (dist > k || l > size - k) {
        b.bad = 1;
        break;
      }
      for (; l; l--, k++) o[k] = o[k - dist];
    }
  }
  if (b.bad || k != size) {
    free(o);
    return NULL;
  }
  o[size] = 0;
  return o;
}
void deflate_raw(Buf *o, const uint8_t *p, size_t n) {
  buf_room(o, DF_BOUND(n));
  o->n += df_raw((uint8_t *)o->p + o->n, p, n, 1);
  o->p[o->n] = 0;
}

typedef struct {
  char *name;
  uint32_t crc, csize, size, off;
  int method;
} ZEnt;
typedef struct {
  Buf o;
  ZEnt *e;
  int n;
} ZOut;
static void le(Buf *b, uint32_t v, int n) {
  for (; n--; v >>= 8) {
    uint8_t c = (uint8_t)v;
    buf_add(b, &c, 1);
  }
}
static void zip_add(ZOut *z, const char *name, Buf *d) {
  z->e = xrealloc(z->e, sizeof(ZEnt) * (size_t)(z->n + 1));
  ZEnt *e = &z->e[z->n++];
  Buf c = { 0 };
  if (!strstr(name, "media/")) deflate_raw(&c, (const uint8_t *)d->p, d->n);
  if (!c.n || c.n >= d->n) {
    free(c.p);
    c = *d;
    d->p = NULL;
  }
  e->method = c.p == NULL || c.n < d->n ? 8 : 0;
  e->name = xstrdup(name);
  e->crc = df_crc32(0, (const uint8_t *)(d->p ? d->p : c.p), d->n);
  e->size = (uint32_t)d->n;
  e->csize = (uint32_t)c.n;
  e->off = (uint32_t)z->o.n;
  le(&z->o, 0x04034b50, 4);
  le(&z->o, 20, 2);
  le(&z->o, 0x800, 2);
  le(&z->o, (uint32_t)e->method, 2);
  le(&z->o, 0, 2);
  le(&z->o, 0x21, 2);
  le(&z->o, e->crc, 4);
  le(&z->o, e->csize, 4);
  le(&z->o, e->size, 4);
  le(&z->o, (uint32_t)strlen(name), 2);
  le(&z->o, 0, 2);
  buf_str(&z->o, name);
  buf_add(&z->o, c.p, c.n);
  free(c.p);
  free(d->p);
  memset(d, 0, sizeof *d);
}
static void zip_end(ZOut *z) {
  uint32_t at = (uint32_t)z->o.n;
  for (int i = 0; i < z->n; i++) {
    ZEnt *e = &z->e[i];
    le(&z->o, 0x02014b50, 4);
    le(&z->o, 20, 2);
    le(&z->o, 20, 2);
    le(&z->o, 0x800, 2);
    le(&z->o, (uint32_t)e->method, 2);
    le(&z->o, 0, 2);
    le(&z->o, 0x21, 2);
    le(&z->o, e->crc, 4);
    le(&z->o, e->csize, 4);
    le(&z->o, e->size, 4);
    le(&z->o, (uint32_t)strlen(e->name), 2);
    le(&z->o, 0, 2);
    le(&z->o, 0, 2);
    le(&z->o, 0, 2);
    le(&z->o, 0, 2);
    le(&z->o, 0, 4);
    le(&z->o, e->off, 4);
    buf_str(&z->o, e->name);
    free(e->name);
  }
  uint32_t sz = (uint32_t)z->o.n - at;
  le(&z->o, 0x06054b50, 4);
  le(&z->o, 0, 4);
  le(&z->o, (uint32_t)z->n, 2);
  le(&z->o, (uint32_t)z->n, 2);
  le(&z->o, sz, 4);
  le(&z->o, at, 4);
  le(&z->o, 0, 2);
  free(z->e);
}
static uint32_t rd(const uint8_t *p, int n) {
  uint32_t v = 0;
  while (n--) v = v << 8 | p[n];
  return v;
}
typedef struct {
  const uint8_t *p;
  size_t n, cd;
  int cnt;
} ZIn;
static int zip_open(ZIn *z, const void *data, size_t n) {
  z->p = data;
  z->n = n;
  if (n < 22) return 0;
  for (size_t i = n - 22;; i--) {
    if (rd(z->p + i, 4) == 0x06054b50) {
      z->cnt = (int)rd(z->p + i + 10, 2);
      z->cd = rd(z->p + i + 16, 4);
      return z->cd < n;
    }
    if (!i || n - i > 66000) return 0;
  }
}
/* Entry i: its name (not terminated) and header; returns the offset of the next one or 0. */
static size_t zip_ent(const ZIn *z, size_t at, const char **name, size_t *nn) {
  if (at + 46 > z->n || rd(z->p + at, 4) != 0x02014b50) return 0;
  *nn = rd(z->p + at + 28, 2);
  *name = (const char *)z->p + at + 46;
  size_t next = at + 46 + *nn + rd(z->p + at + 30, 2) + rd(z->p + at + 32, 2);
  return next > z->n ? 0 : next;
}
static int zip_has(const ZIn *z, const char *part) {
  const char *nm;
  size_t nn, l = strlen(part);
  for (size_t at = z->cd, i = 0, nx; i < (size_t)z->cnt && (nx = zip_ent(z, at, &nm, &nn)); at = nx, i++)
    for (size_t k = 0; k + l <= nn; k++) if (!strncasecmp(nm + k, part, l)) return 1;
  return 0;
}
static char *zip_get(const ZIn *z, const char *name, size_t *size) {      /* malloc'd, NUL-terminated */
  const char *nm;
  size_t nn;
  if (*name == '/') name++;
  for (size_t at = z->cd, i = 0, nx; i < (size_t)z->cnt && (nx = zip_ent(z, at, &nm, &nn)); at = nx, i++) {
    if (nn != strlen(name) || strncasecmp(nm, name, nn)) continue;
    const uint8_t *h = z->p + at;
    size_t cs = rd(h + 20, 4), us = rd(h + 24, 4), off = rd(h + 42, 4);
    int method = (int)rd(h + 10, 2);
    if (off + 30 > z->n || rd(z->p + off, 4) != 0x04034b50) return NULL;
    off += 30 + rd(z->p + off + 26, 2) + rd(z->p + off + 28, 2);
    if (off > z->n || cs > z->n - off || us > 1u << 30 || us / 1100 > cs + 1) return NULL;
    char *o = NULL;
    if (method == 8) o = (char *)inflate_raw(z->p + off, cs, us);
    else if (method == 0 && cs == us) o = xstrndup((const char *)z->p + off, us);
    if (o && size) *size = us;
    return o;
  }
  return NULL;
}

/* ==== files: XLSX reader ============================================ */
typedef struct {
  const char *p;
  int kind;
  const char *tag;
  int ntag;
  const char *at, *ae;
  int empty;
} Xml;  /* kind 1 open, 2 close, 3 text */
static int xml_next(Xml *x) {
  if (x->empty) {
    x->empty = 0;
    x->kind = 2;
    return 1;
  }
  for (;;) {
    const char *p = x->p;
    if (!p || !*p) return 0;
    if (*p != '<') {
      x->tag = p;
      x->p = strchr(p, '<');
      if (!x->p) x->p = p + strlen(p);
      x->ntag = (int)(x->p - p);
      x->kind = 3;
      return 1;
    }
    if (!strncmp(p, "<!--", 4)) {
      p = strstr(p, "-->");
      x->p = p ? p + 3 : NULL;
      continue;
    }
    if (!strncmp(p, "<![CDATA[", 9)) {
      const char *e = strstr(p, "]]>");
      if (!e) return 0;
      x->tag = p + 9;
      x->ntag = (int)(e - p - 9);
      x->p = e + 3;
      x->kind = 4;
      return 1;
    }
    if (p[1] == '?' || p[1] == '!') {
      p = strchr(p, '>');
      x->p = p ? p + 1 : NULL;
      continue;
    }
    x->kind = p[1] == '/' ? 2 : 1;
    p += x->kind;
    const char *t = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '/' && *p != '>') {
      if (*p == ':') t = p + 1;
      p++;
    }
    x->tag = t;
    x->ntag = (int)(p - t);
    x->at = p;
    char q = 0;
    for (; *p && (q || *p != '>'); p++) {
      if (q) {
        if (*p == q) q = 0;
      }
      else if (*p == '"' || *p == '\'') q = *p;
    }
    if (!*p) return 0;
    x->empty = x->kind == 1 && p[-1] == '/';
    x->ae = p;
    x->p = p + 1;
    return 1;
  }
}
static int tag_is(const Xml *x, const char *n) {
  return (int)strlen(n) == x->ntag && !memcmp(x->tag, n, (size_t)x->ntag);
}
#define OPEN(n) (x.kind == 1 && tag_is(&x, n))
#define CLOSE(n) (x.kind == 2 && tag_is(&x, n))
static int xml_plain(char c) {                              /* xml_text copies it as it is */
  return c != '&' && c != '\r' && c != '_';
}
static void xml_text(Buf *o, const char *p, size_t n) {
  const char *e = p + n;
  while (p < e) {
    if (xml_plain(*p)) {                                       /* a run of plain bytes at once */
      const char *q = p + 1;
      while (q < e && xml_plain(*q)) q++;
      buf_add(o, p, (size_t)(q - p));
      p = q;
      continue;
    }
    if (*p == '&') {
      const char *s = memchr(p, ';', (size_t)(e - p < 12 ? e - p : 12));
      if (s) {
        static const char *const k[] = { "amp;", "lt;", "gt;", "quot;", "apos;" };
        int hit = 0;
        for (int i = 0; i < 5; i++) if (!strncmp(p + 1, k[i], strlen(k[i]))) {
            buf_add(o, &"&<>\"'"[i], 1);
            hit = 1;
          }
        if (p[1] == '#') {
          char u[8];
          long c = p[2] == 'x' ? strtol(p + 3, NULL, 16) : strtol(p + 2, NULL, 10);
          if (c > 0 && c < 0x110000) buf_add(o, u, (size_t)utf8_put((int)c, u));
          hit = 1;
        }
        if (hit) {
          p = s + 1;
          continue;
        }
      }
    }
    if (*p == '\r') {
      p++;
      continue;
    }
    if (*p == '_' && e - p >= 7 && p[1] == 'x' && p[6] == '_') {   /* _x000D_ */
      char h[5] = { p[2], p[3], p[4], p[5], 0 }, *q;
      long c = strtol(h, &q, 16);
      if (!*q) {
        char u[8];
        if (c && c != 13) buf_add(o, u, (size_t)utf8_put((int)c, u));
        p += 7;
        continue;
      }
    }
    buf_add(o, p++, 1);
  }
}
static const char *attr_raw(const Xml *x, const char *name, size_t *n) {
  size_t l = strlen(name);
  for (const char *p = x->at; p < x->ae;) {
    while (p < x->ae && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '/')) p++;
    const char *k = p;
    while (p < x->ae && *p != '=') p++;
    const char *ke = p;
    while (ke > k && ke[-1] == ' ') ke--;
    if (p >= x->ae) break;
    for (p++; p < x->ae && *p == ' ';) p++;
    if (p >= x->ae) break;
    char q = *p++;
    const char *v = p;
    while (p < x->ae && *p != q) p++;
    if ((size_t)(ke - k) == l && !memcmp(k, name, l)) {
      *n = (size_t)(p - v);
      return v;
    }
    p++;
  }
  return NULL;
}
static int attr(const Xml *x, const char *name, char *o, size_t cap) {
  size_t n;
  const char *v = attr_raw(x, name, &n);
  *o = 0;
  if (!v) return 0;
  size_t i = 0;
  while (i < n && xml_plain(v[i])) i++;
  if (i == n) {                                              /* nothing to decode: what xml_text would give */
    if (n >= cap) {
      n = cap - 1;
      while (n && (v[n] & 0xC0) == 0x80) n--;
    }
    memcpy(o, v, n);
    o[n] = 0;
    return 1;
  }
  Buf b = { 0 };
  buf_str(&b, "");
  xml_text(&b, v, n);
  if (b.n >= cap) {
    b.n = cap - 1;
    while (b.n && (b.p[b.n] & 0xC0) == 0x80) b.n--;
  }
  memcpy(o, b.p, b.n);
  o[b.n] = 0;
  free(b.p);
  return 1;
}
static double attr_num(const Xml *x, const char *name, double def) {
  char t[64];
  return attr(x, name, t, sizeof t) && *t ? strtod(t, NULL) : def;
}
static int attr_bool(const Xml *x, const char *name, int def) {
  char t[16];
  if (!attr(x, name, t, sizeof t)) return def;
  return *t == '1' || *t == 't';
}

typedef struct {
  char id[64], target[256];
  char *url;
} Rel;
typedef struct {
  Rel *r;
  int n;
} Rels;
static Rels rels_read(const ZIn *z, const char *part) {      /* targets relative to the package root */
  char path[600], dir[300] = "";
  const char *sl = strrchr(part, '/');
  Rels o = { 0 };
  if (sl) snprintf(dir, sizeof dir, "%.*s", (int)(sl - part) + 1, part);
  snprintf(path, sizeof path, "%s_rels/%s.rels", dir, sl ? sl + 1 : part);
  char *t = zip_get(z, path, NULL);
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  while (t && xml_next(&x)) if (OPEN("Relationship")) {
      char tg[256], full[600];
      o.r = xrealloc(o.r, sizeof(Rel) * (size_t)(o.n + 1));
      Rel *r = &o.r[o.n++];
      attr(&x, "Id", r->id, sizeof r->id);
      r->url = NULL;
      r->target[0] = 0;
      if (attr(&x, "TargetMode", tg, sizeof tg) && !strcmp(tg, "External")) {
        char u[2084];
        attr(&x, "Target", u, sizeof u);
        r->url = xstrdup(u);
        continue;
      }
      attr(&x, "Target", tg, sizeof tg);
      if (*tg == '/') snprintf(full, sizeof full, "%s", tg + 1);
      else {
        char d[300];
        const char *q = tg;
        snprintf(d, sizeof d, "%s", dir);
        while (!strncmp(q, "../", 3)) {
          q += 3;
          size_t l = strlen(d);
          if (l) l--;
          while (l && d[l - 1] != '/') l--;
          d[l] = 0;
        }
        snprintf(full, sizeof full, "%s%s", d, q);
      }
      snprintf(r->target, sizeof r->target, "%.255s", full);
    }
  free(t);
  return o;
}
static void rels_free(Rels *r) {
  for (int i = 0; i < r->n; i++) free(r->r[i].url);
  free(r->r);
}
static const char *rel_of(const Rels *r, const char *id) {
  for (int i = 0; i < r->n; i++) if (!strcmp(r->r[i].id, id)) return r->r[i].target;
  return NULL;
}

static const char *const g_builtin[50] = { "", "0", "0.00", "#,##0", "#,##0.00", 0, 0, 0, 0, "0%", "0.00%", "0.00E+00", "# ?/?", "# ?\?/?\?", "yyyy/m/d", "d-mmm-yy", "d-mmm", "mmm-yy", "h:mm AM/PM", "h:mm:ss AM/PM", "h:mm", "h:mm:ss", "yyyy/m/d h:mm",
                                           [37] = "#,##0;(#,##0)", [38] = "#,##0;[Red](#,##0)", [39] = "#,##0.00;(#,##0.00)", [40] = "#,##0.00;[Red](#,##0.00)", [45] = "mm:ss", [46] = "[h]:mm:ss", [47] = "mm:ss.0", [48] = "##0.0E+0", [49] = "@"
                                         };
/* The numbers from 27 on mean something else in every language; these are the Japanese ones. Only read, never written. */
static const char *builtin_fmt(int id) {
#define JA_ERA "[$-411]ggge\"年\"m\"月\"d\"日\""
#define JA_YM "yyyy\"年\"m\"月\""
#define JA_MD "m\"月\"d\"日\""
  static const char *const a[10] = { "[$-411]ge.m.d", JA_ERA, JA_ERA, "m/d/yy", JA_YM "d\"日\"", "h\"時\"mm\"分\"", "h\"時\"mm\"分\"ss\"秒\"", JA_YM, JA_MD, "[$-411]ge.m.d" },
                           *const c[9] = { "[$-411]ge.m.d", JA_ERA, JA_YM, JA_MD, JA_ERA, JA_YM, JA_MD, "[$-411]ge.m.d", JA_ERA };
  return id < 1 || id > 58 ? NULL : id >= 50 ? c[id - 50] : id >= 27 && id <= 36 ? a[id - 27] : g_builtin[id];
}
typedef struct {
  uint32_t color, fill, bcolor[4];
  uint8_t border[4], bold, italic, underline, strike, diag;
  uint32_t dcolor;
  uint16_t font;
  float size;
  char fmt[64];
} Xf;
/* The first font of a workbook gives its columns and rows their size: the width of a digit on the screen (px) and on paper
 * (dots of 600 dpi), and the height of a row on the screen (n) and on paper (p). Measured; the first line is for fonts
 * that are not listed. */
typedef struct {
  uint8_t digit, dots, n;
  uint16_t p;
  uint8_t known;
} BaseFont;
#define BASE_SIZES 10
static const float BASE_SIZE[BASE_SIZES] = { 6, 8, 9, 10, 10.5f, 11, 12, 14, 16, 18 };
static const struct {
  const char *name;
  BaseFont f[BASE_SIZES];
} BASE_FONT[] = {
  {"", {{4, 25, 18, 102}, {5, 33, 18, 102}, {6, 38, 18, 102}, {7, 42, 18, 102}, {7, 44, 18, 102}, {7, 46, 18, 102}, {8, 50, 18, 102}, {9, 58, 18, 102}, {11, 67, 18, 102}, {12, 75, 18, 102}}},
  {"Calibri", {{4, 25, 11, 69}, {6, 34, 15, 90}, {6, 38, 16, 99}, {7, 42, 17, 109}, {7, 45, 19, 116}, {7, 47, 20, 121}, {8, 51, 21, 130}, {10, 59, 25, 150}, {11, 67, 28, 171}, {12, 76, 31, 191}}},
  {"Calibri Light", {{4, 25, 11, 69}, {6, 34, 15, 90}, {6, 38, 16, 99}, {7, 42, 17, 109}, {7, 45, 19, 116}, {8, 47, 20, 121}, {8, 51, 21, 130}, {10, 59, 25, 150}, {11, 67, 28, 171}, {12, 76, 31, 191}}},
  {"Arial", {{4, 28, 11, 67}, {6, 37, 15, 85}, {7, 42, 16, 93}, {7, 46, 17, 103}, {8, 49, 18, 110}, {8, 51, 19, 114}, {9, 56, 20, 123}, {11, 65, 24, 143}, {12, 74, 27, 161}, {13, 83, 31, 181}}},
  {"Arial Narrow", {{4, 25, 20, 113}, {5, 33, 20, 113}, {6, 38, 20, 113}, {7, 42, 20, 113}, {7, 44, 20, 113}, {7, 46, 20, 113}, {8, 50, 20, 113}, {9, 58, 20, 113}, {11, 67, 20, 113}, {12, 75, 20, 113}}},
  {"Verdana", {{5, 32, 11, 68}, {7, 43, 14, 88}, {8, 48, 15, 100}, {8, 53, 17, 108}, {9, 56, 18, 114}, {10, 58, 19, 122}, {10, 64, 20, 129}, {12, 74, 24, 150}, {13, 85, 28, 169}, {15, 95, 30, 189}}},
  {"Times New Roman", {{4, 25, 11, 67}, {6, 34, 15, 87}, {6, 38, 16, 96}, {6, 42, 17, 106}, {7, 44, 18, 112}, {7, 46, 20, 116}, {8, 50, 21, 126}, {9, 59, 25, 145}, {11, 67, 27, 165}, {12, 75, 31, 184}}},
  {"Aptos Narrow", {{4, 25, 11, 72}, {6, 34, 15, 95}, {6, 38, 16, 106}, {7, 42, 18, 116}, {7, 45, 19, 122}, {8, 47, 20, 127}, {8, 51, 21, 137}, {10, 59, 25, 159}, {11, 67, 28, 180}, {12, 76, 32, 201}}},
  {"Aptos", {{4, 27, 11, 72}, {6, 36, 15, 95}, {6, 40, 16, 106}, {7, 44, 18, 116}, {7, 47, 19, 122}, {8, 49, 20, 127}, {9, 53, 21, 137}, {10, 62, 25, 159}, {11, 71, 28, 180}, {13, 80, 32, 201}}},
  {"Cambria", {{4, 28, 11, 67}, {6, 37, 14, 87}, {7, 42, 16, 96}, {7, 46, 17, 105}, {8, 49, 18, 112}, {8, 51, 19, 115}, {9, 55, 21, 125}, {11, 65, 24, 145}, {12, 74, 27, 164}, {13, 83, 30, 184}}},
  {"Tahoma", {{4, 27, 11, 68}, {6, 37, 14, 89}, {7, 41, 15, 98}, {7, 45, 17, 108}, {8, 48, 18, 114}, {8, 50, 19, 119}, {9, 55, 20, 129}, {10, 64, 24, 149}, {11, 73, 26, 168}, {13, 82, 30, 189}}},
  {"Segoe UI", {{4, 27, 13, 79}, {6, 36, 14, 102}, {6, 40, 19, 114}, {7, 45, 19, 124}, {8, 47, 21, 130}, {8, 50, 22, 138}, {9, 54, 23, 148}, {10, 63, 27, 171}, {11, 72, 34, 192}, {13, 81, 35, 218}}},
  {"Century", {{4, 28, 11, 68}, {6, 37, 17, 88}, {7, 42, 18, 98}, {7, 46, 17, 108}, {8, 49, 18, 114}, {8, 51, 19, 119}, {9, 56, 21, 128}, {11, 65, 24, 148}, {12, 74, 27, 168}, {13, 83, 30, 188}}},
  {"Courier New", {{5, 30, 11, 61}, {7, 40, 15, 79}, {7, 45, 16, 88}, {8, 50, 18, 96}, {8, 53, 19, 103}, {9, 55, 20, 107}, {10, 60, 21, 115}, {11, 70, 25, 133}, {13, 80, 28, 151}, {14, 90, 32, 167}}},
  {"Consolas", {{4, 27, 11, 67}, {6, 37, 15, 87}, {7, 41, 16, 96}, {7, 46, 17, 105}, {8, 48, 19, 111}, {8, 51, 20, 116}, {9, 55, 21, 125}, {10, 64, 25, 145}, {12, 73, 27, 163}, {13, 82, 31, 184}}},
  {"Georgia", {{5, 31, 11, 66}, {8, 41, 15, 85}, {8, 46, 16, 94}, {9, 51, 17, 104}, {9, 54, 18, 108}, {9, 56, 19, 113}, {10, 61, 20, 122}, {12, 72, 24, 141}, {13, 82, 27, 160}, {15, 92, 31, 180}}},
  {"Trebuchet MS", {{4, 26, 12, 71}, {6, 35, 18, 92}, {6, 39, 20, 103}, {7, 44, 20, 113}, {7, 46, 19, 118}, {8, 48, 22, 124}, {8, 52, 24, 133}, {10, 61, 25, 154}, {11, 70, 28, 174}, {13, 79, 31, 195}}},
  {"ＭＳ Ｐゴシック|ＭＳ ゴシック|ＭＳ 明朝|ＭＳ Ｐ明朝|MS PGothic|MS Gothic|MS Mincho|MS PMincho|MS UI Gothic", {{4, 25, 12, 60}, {6, 34, 14, 77}, {6, 38, 15, 85}, {7, 42, 16, 93}, {7, 44, 17, 98}, {8, 46, 18, 102}, {8, 50, 19, 110}, {10, 59, 23, 127}, {11, 67, 25, 143}, {12, 75, 28, 160}}},
  {"游ゴシック|Yu Gothic", {{4, 28, 13, 87}, {6, 37, 17, 113}, {7, 42, 21, 128}, {7, 46, 22, 140}, {8, 49, 23, 149}, {8, 51, 25, 154}, {9, 56, 26, 164}, {11, 65, 32, 192}, {12, 74, 34, 219}, {13, 83, 40, 245}}},
  {"游ゴシック Light|Yu Gothic Light", {{4, 27, 13, 87}, {6, 36, 17, 113}, {6, 40, 21, 127}, {7, 45, 22, 140}, {8, 47, 23, 148}, {8, 49, 24, 153}, {9, 54, 26, 166}, {10, 63, 32, 194}, {11, 71, 34, 221}, {13, 80, 40, 245}}},
  {"游明朝|Yu Mincho", {{4, 27, 13, 89}, {6, 36, 17, 115}, {7, 41, 21, 129}, {7, 45, 22, 141}, {8, 48, 23, 150}, {8, 50, 24, 155}, {9, 54, 26, 167}, {10, 63, 32, 193}, {11, 72, 34, 220}, {13, 81, 40, 246}}},
  {"メイリオ|Meiryo", {{5, 31, 13, 86}, {7, 42, 19, 112}, {7, 47, 20, 126}, {8, 52, 22, 138}, {9, 55, 23, 145}, {9, 57, 25, 152}, {10, 62, 26, 164}, {12, 73, 30, 190}, {13, 83, 33, 216}, {15, 93, 38, 242}}},
  {"Meiryo UI", {{5, 31, 11, 75}, {7, 42, 16, 97}, {7, 47, 16, 109}, {8, 52, 19, 118}, {9, 55, 20, 124}, {9, 57, 21, 131}, {10, 62, 22, 141}, {12, 73, 26, 164}, {13, 83, 28, 185}, {15, 93, 32, 208}}},
  {"BIZ UDPゴシック|BIZ UDPGothic", {{6, 38, 12, 60}, {8, 51, 15, 77}, {9, 57, 16, 85}, {10, 63, 16, 93}, {11, 67, 17, 98}, {11, 70, 18, 102}, {12, 76, 19, 110}, {14, 89, 22, 127}, {16, 101, 25, 143}, {18, 114, 28, 160}}},
  {"BIZ UDゴシック|BIZ UDGothic", {{4, 25, 12, 60}, {6, 34, 15, 77}, {6, 38, 16, 85}, {7, 42, 16, 93}, {7, 44, 17, 98}, {8, 46, 18, 102}, {8, 50, 19, 110}, {10, 59, 22, 127}, {11, 67, 25, 143}, {12, 75, 28, 160}}},
  {"HGPｺﾞｼｯｸM", {{5, 29, 12, 60}, {6, 39, 14, 77}, {7, 44, 15, 85}, {8, 48, 16, 93}, {8, 51, 17, 98}, {9, 54, 18, 102}, {9, 58, 19, 110}, {11, 68, 23, 127}, {12, 77, 25, 143}, {14, 87, 28, 160}}},
  {"HG丸ｺﾞｼｯｸM-PRO|HGMaruGothicMPRO", {{6, 37, 12, 60}, {8, 50, 14, 77}, {9, 56, 15, 85}, {10, 62, 16, 93}, {10, 65, 17, 98}, {11, 68, 18, 102}, {12, 74, 19, 110}, {14, 87, 23, 127}, {16, 99, 25, 143}, {18, 111, 28, 160}}},
  {"SimSun|宋体", {{4, 25, 12, 65}, {6, 34, 14, 84}, {6, 38, 15, 94}, {7, 42, 16, 103}, {7, 44, 17, 108}, {8, 46, 18, 113}, {8, 50, 19, 122}, {10, 59, 25, 141}, {11, 67, 27, 160}, {12, 75, 30, 179}}},
  {"Microsoft YaHei", {{5, 29, 13, 75}, {6, 39, 18, 99}, {7, 44, 19, 109}, {8, 49, 22, 121}, {8, 52, 23, 125}, {9, 54, 22, 130}, {9, 59, 23, 144}, {11, 69, 27, 163}, {12, 78, 30, 185}, {14, 88, 33, 208}}}
};
typedef struct {
  ZIn z;
  Book *b;
  uint32_t theme[12], index[64];
  char **ss;
  int *srich;                    /* the look of the parts of each shared text, see rich_add() */
  int nss;
  int *xf, nxf;                  /* cellXfs index -> style */
  int digit;                     /* px of a digit in the first font: the unit of column widths */
  BaseFont base;                 /* what that font makes of columns and rows */
  char jpan[2][64];              /* major and minor font of the theme for Japanese: it stands in for theme fonts, as in the Japanese Excel */
  Xf *dxf;
  int ndxf;
  int d1904;
} Rd;
/* Lighter or darker with hue and saturation kept, as the file format says. */
static uint32_t tinted(uint32_t c, double t) {
  double v[3], lo = 255, hi = 0;
  uint32_t o = 0;
  for (int i = 0; i < 3; i++) {
    v[i] = (c >> (16 - 8 * i)) & 255;
    lo = fmin(lo, v[i]);
    hi = fmax(hi, v[i]);
  }
  double l = (lo + hi) / 510, m = t < 0 ? l * (1 + t) : l + (1 - l) * t, half = (hi - lo) / 510;
  double k = half > 0 ? (1 - fabs(2 * m - 1)) / (1 - fabs(2 * l - 1)) : 0;                /* the spread around the middle */
  for (int i = 0; i < 3; i++) {
    double q = (m + (v[i] / 255 - l) * k) * 255;
    o |= (uint32_t)(fmin(fmax(q, 0), 255) + 0.5) << (16 - 8 * i);
  }
  return o;
}
static const uint32_t g_index[64] = { 0, 0xFFFFFF, 0xFF0000, 0xFF00, 0xFF, 0xFFFF00, 0xFF00FF, 0xFFFF, 0, 0xFFFFFF, 0xFF0000, 0xFF00, 0xFF, 0xFFFF00, 0xFF00FF, 0xFFFF,
                                    0x800000, 0x8000, 0x80, 0x808000, 0x800080, 0x8080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x66CC, 0xCCCCFF,
                                    0x80, 0xFF00FF, 0xFFFF00, 0xFFFF, 0x800080, 0x800000, 0x8080, 0xFF, 0xCCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
                                    0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x3366, 0x339966, 0x3300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333
                                  };
static uint32_t color_of(const Rd *R, const Xml *x) {
  char t[16];
  uint32_t c;
  if (attr(x, "rgb", t, sizeof t)) c = (uint32_t)strtoul(strlen(t) == 8 ? t + 2 : t, NULL, 16) & 0xFFFFFF;
  else if (attr(x, "theme", t, sizeof t)) {
    int i = atoi(t);
    if (i < 0 || i > 11) return NO_COLOR;
    c = R->theme[i < 4 ? i ^ 1 : i];
  }
  else if (attr(x, "indexed", t, sizeof t)) {
    int i = atoi(t);
    if (i < 0 || i > 63) return NO_COLOR;
    c = R->index[i];
  }
  else return NO_COLOR;
  double k = attr_num(x, "tint", 0);
  return k ? tinted(c, k < -1 ? -1 : k > 1 ? 1 : k) : c;
}
static void fmt_store(char o[64], const char *f) {
  char t[512];
  snprintf(t, sizeof t, "%s", str_ieq(f, "General") ? "" : f);
  while (strlen(t) > 63) {
    char *s = strrchr(t, ';');
    if (!s) {
      *t = 0;
      break;
    }
    *s = 0;
  }
  strcpy(o, t);
}
static void theme_read(Rd *R) {
  static const uint32_t def[12] = { 0, 0xFFFFFF, 0x44546A, 0xE7E6E6, 0x4472C4, 0xED7D31, 0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72 };
  memcpy(R->theme, def, sizeof def);
  char *t = zip_get(&R->z, "xl/theme/theme1.xml", NULL), v[16];
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  int in = 0, k = 0;
  while (t && xml_next(&x)) {
    if (OPEN("clrScheme")) in = 1;
    if (OPEN("majorFont")) in = 2;
    if (OPEN("minorFont")) in = 3;
    if (CLOSE("clrScheme") || CLOSE("majorFont")) in = 0;
    if (CLOSE("minorFont")) break;
    if (in > 1 && OPEN("font") && attr(&x, "script", v, sizeof v) && !strcmp(v, "Jpan")) attr(&x, "typeface", R->jpan[in - 2], sizeof R->jpan[0]);
    if (in != 1 || x.kind != 1 || k >= 12) continue;
    if (tag_is(&x, "srgbClr") && attr(&x, "val", v, sizeof v)) R->theme[k++] = (uint32_t)strtoul(v, NULL, 16) & 0xFFFFFF;
    else if (tag_is(&x, "sysClr") && attr(&x, "lastClr", v, sizeof v)) R->theme[k++] = (uint32_t)strtoul(v, NULL, 16) & 0xFFFFFF;
  }
  free(t);
}
static BaseFont base_font(const char *name, float size) {
  size_t i, n = strlen(name);
  int k, z = 0;
  if (!(size > 0)) size = 11;
  for (i = sizeof BASE_FONT / sizeof *BASE_FONT - 1; i > 0; i--) {
    const char *q = BASE_FONT[i].name;
    if (!n) continue;
    while ((q = strstr(q, name)) && ((q > BASE_FONT[i].name && q[-1] != '|') || (q[n] && q[n] != '|'))) q++;
    if (q && n) break;
  }
  for (k = 1; k < BASE_SIZES; k++) if (fabsf(BASE_SIZE[k] - size) < fabsf(BASE_SIZE[z] - size)) z = k;
  BaseFont f = BASE_FONT[i].f[z];
  f.known = i > 0;
  float g = size / BASE_SIZE[z];
  if (g != 1) {
    f.digit = (uint8_t)fminf(fmaxf(floorf((float)f.digit * g + .5f), 1), 255);
    f.dots = (uint8_t)fminf(fmaxf(floorf((float)f.dots * g + .5f), 1), 255);
  }
  return f;
}
int font_row(const char *name, float size) {
  static char last[128];                                   /* asked for every cell: the same font again and again */
  static float last_size = -1;
  static int last_row;
  int z = 0, k;
  size_t n = strlen(name);
  if (size == last_size && n < sizeof last && !memcmp(name, last, n + 1)) return last_row;
  BaseFont f = base_font(name, size);
  for (k = 1; k < BASE_SIZES; k++) if (fabsf(BASE_SIZE[k] - size) < fabsf(BASE_SIZE[z] - size)) z = k;
  k = f.known && size > 0 ? (int)ceilf((float)f.n * size / BASE_SIZE[z] - .01f) : 0;
  if (n < sizeof last) {
    memcpy(last, name, n + 1);
    last_size = size;
    last_row = k;
  }
  return k;
}
static void base_paper(Sheet *s, BaseFont f) {
  s->prx = (float)f.dots / ((float)f.digit * 6.25f);
  s->pry = (float)f.p / ((float)f.n * 6.25f);
}
static const char *const g_border_names[BS_COUNT] = { "none", "thin", "medium", "thick", "dashed", "double", "hair", "dotted", "mediumDashed", "dashDot", "mediumDashDot", "dashDotDot", "mediumDashDotDot", "slantDashDot" };
static uint8_t border_style(const char *v) {
  for (int i = 0; i < BS_COUNT; i++) if (!strcmp(v, g_border_names[i])) return (uint8_t)i;
  return *v ? BS_THIN : BS_NONE;
}
static void styles_read(Rd *R, const char *path) {
  char *t = zip_get(&R->z, path, NULL), v[512];
#undef PUSH
  typedef struct {
    int id;
    char f[64];
  } NF;
  NF *nf = NULL;
  int nnf = 0;
  Xf *font = NULL, *fill = NULL, *bord = NULL, *cur = NULL, none = { .color = NO_COLOR, .fill = NO_COLOR, .bcolor = { 0 }, .size = 0 };
  char base[128] = "";
  int nfont = 0, nfill = 0, nbord = 0, sec = 0, side = -1, bgfirst = 0;   /* sec: 1 fonts 2 fills 3 borders 4 cellXfs 5 dxfs */
  Style st = style_default();
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
#define PUSH(a, n) (a = xrealloc(a, sizeof *a * (size_t)(n + 1)), a[n] = none, cur = &a[n++])
  memcpy(R->index, g_index, sizeof g_index);
  char *pal = t ? strstr(t, "indexedColors>") : NULL, *pe = pal ? strstr(pal + 8, "indexedColors>") : NULL;     /* it stands behind the colours that use it */
  for (int k = 0; pe && k < 64 && (pal = strstr(pal, "rgb=\"")) && pal < pe; k++) R->index[k] = (uint32_t)strtoul((pal += 5), NULL, 16) & 0xFFFFFF;
  while (t && xml_next(&x)) {
    if (x.kind == 2) {
      if (tag_is(&x, "fonts") || tag_is(&x, "fills") || tag_is(&x, "borders") || tag_is(&x, "cellXfs") || tag_is(&x, "dxfs")) {
        sec = 0;
        cur = NULL;
      }
      if (sec == 4 && tag_is(&x, "xf")) {
        R->xf = xrealloc(R->xf, sizeof(int) * (size_t)(R->nxf + 1));
        R->xf[R->nxf++] = style_intern(R->b, &st);
      }
      continue;
    }
    if (x.kind != 1) continue;
    if (tag_is(&x, "numFmt")) {
      attr(&x, "formatCode", v, sizeof v);
      if (sec == 5 && cur) fmt_store(cur->fmt, v);
      else {
        nf = xrealloc(nf, sizeof(NF) * (size_t)(nnf + 1));
        nf[nnf].id = (int)attr_num(&x, "numFmtId", 0);
        fmt_store(nf[nnf++].f, v);
      }
    }
    if (!sec) {
      sec = tag_is(&x, "fonts") ? 1 : tag_is(&x, "fills") ? 2 : tag_is(&x, "borders") ? 3 : tag_is(&x, "cellXfs") ? 4 : tag_is(&x, "dxfs") ? 5 : 0;
      continue;
    }
    if (sec == 1 && nfont == 1 && attr(&x, "val", v, sizeof v)) {
      if (tag_is(&x, "name") && !*base) snprintf(base, sizeof base, "%.127s", v);
      if (tag_is(&x, "scheme") && (!strcmp(v, "major") || !strcmp(v, "minor")) && *R->jpan[v[1] == 'i']) snprintf(base, sizeof base, "%s", R->jpan[v[1] == 'i']);
    }
    if (sec == 1 && nfont && tag_is(&x, "name") && attr(&x, "val", v, sizeof v)) font[nfont - 1].font = (uint16_t)font_id(v);
    if (sec == 1 && tag_is(&x, "font")) PUSH(font, nfont);
    else if (sec == 2 && tag_is(&x, "fill")) PUSH(fill, nfill);
    else if (sec == 3 && tag_is(&x, "border")) {
      PUSH(bord, nbord);
      bord[nbord - 1].diag = (uint8_t)(attr_bool(&x, "diagonalUp", 0) | attr_bool(&x, "diagonalDown", 0) << 1);
    }
    else if (sec == 5 && tag_is(&x, "dxf")) PUSH(R->dxf, R->ndxf);
    else if (sec == 4) {
      if (tag_is(&x, "xf")) {
        st = style_default();
        int f = (int)attr_num(&x, "fontId", 0), l = (int)attr_num(&x, "fillId", 0), b = (int)attr_num(&x, "borderId", 0), n = (int)attr_num(&x, "numFmtId", 0);
        if (f >= 0 && f < nfont) {
          Xf *q = &font[f];
          st.bold = q->bold;
          st.italic = q->italic;
          st.underline = q->underline;
          st.strike = q->strike;
          if (q->size) st.size = q->size;
          st.color = q->color == 0 ? st.color : q->color;
          st.font = q->font;
        }
        if (l >= 0 && l < nfill) st.fill = fill[l].fill;
        if (b >= 0 && b < nbord) {
          memcpy(st.border, bord[b].border, 4);
          st.diag = bord[b].diag;
          st.dcolor = bord[b].dcolor;
          memcpy(st.bcolor, bord[b].bcolor, sizeof st.bcolor);
        }
        if (builtin_fmt(n)) fmt_store(st.fmt, builtin_fmt(n));
        for (int i = 0; i < nnf; i++) if (nf[i].id == n) strcpy(st.fmt, nf[i].f);
      } else if (tag_is(&x, "protection")) {
        st.unlocked = !attr_bool(&x, "locked", 1);
        st.conceal = (uint8_t)attr_bool(&x, "hidden", 0);
      }
      else if (tag_is(&x, "alignment")) {
        attr(&x, "horizontal", v, sizeof v);
        st.halign = !strcmp(v, "left") ? HA_LEFT : !strcmp(v, "right") ? HA_RIGHT : !strncmp(v, "center", 6) ? HA_CENTER : !strcmp(v, "distributed") ? HA_SPREAD : HA_GENERAL;
        int rot = (int)attr_num(&x, "textRotation", 0);
        st.rot = (uint16_t)(rot > 0 && (rot <= 180 || rot == 255) ? rot : 0);
        attr(&x, "vertical", v, sizeof v);
        st.valign = !strcmp(v, "center") || !strcmp(v, "distributed") ? VA_MIDDLE : !strcmp(v, "top") ? VA_TOP : VA_BOTTOM;
        st.wrap = (uint8_t)attr_bool(&x, "wrapText", 0);
        st.shrink = (uint8_t)attr_bool(&x, "shrinkToFit", 0);
        double in = attr_num(&x, "indent", 0);
        st.indent = (uint8_t)(in < 0 ? 0 : in > 15 ? 15 : in);
      }
    }
    if (!cur || sec == 4) continue;
    if (tag_is(&x, "b")) cur->bold = (uint8_t)attr_bool(&x, "val", 1);
    else if (tag_is(&x, "i")) cur->italic = (uint8_t)attr_bool(&x, "val", 1);
    else if (tag_is(&x, "strike")) cur->strike = (uint8_t)attr_bool(&x, "val", 1);
    else if (tag_is(&x, "u")) {
      attr(&x, "val", v, sizeof v);
      cur->underline = strcmp(v, "none") != 0;
    }
    else if (tag_is(&x, "sz")) {
      cur->size = (float)attr_num(&x, "val", 11);
      if (!(cur->size >= 1 && cur->size <= 409)) cur->size = 11;
    }
    else if (tag_is(&x, "patternFill")) {
      attr(&x, "patternType", v, sizeof v);
      bgfirst = !strcmp(v, "none") || !strcmp(v, "gray125");
    }
    else if (tag_is(&x, "fgColor")) {
      if (!bgfirst) cur->fill = color_of(R, &x);
    }
    else if (tag_is(&x, "bgColor")) {
      if (sec == 5) {
        uint32_t c = color_of(R, &x);
        if (c != NO_COLOR) cur->fill = c;
      }
    }
    else if (tag_is(&x, "left") || tag_is(&x, "right") || tag_is(&x, "top") || tag_is(&x, "bottom")) {
      side = *x.tag == 'l' ? SIDE_L : *x.tag == 'r' ? SIDE_R : *x.tag == 't' ? SIDE_T : SIDE_B;
      attr(&x, "style", v, sizeof v);
      cur->border[side] = border_style(v);
    } else if (tag_is(&x, "diagonal")) {
      side = -2;
      attr(&x, "style", v, sizeof v);
      if (sec == 3 && nbord) bord[nbord - 1].diag = border_style(v) && bord[nbord - 1].diag ? (uint8_t)(bord[nbord - 1].diag | border_style(v) << 2) : 0;
    }
    else if (tag_is(&x, "color")) {
      uint32_t c = color_of(R, &x);
      if (sec == 3 || (sec == 5 && side >= 0 && cur->border[side])) {
        if (side >= 0) cur->bcolor[side] = c == NO_COLOR ? 0 : c;
        else if (side == -2) cur->dcolor = c == NO_COLOR ? 0 : c;
      }
      else cur->color = c;
    }
  }
#undef PUSH
  if (nfont) {
    R->base = base_font(base, font[0].size);
    R->b->font0 = (uint16_t)font_id(base);
    R->b->size0 = font[0].size > 0 ? font[0].size : 11;
    R->b->digit = R->base.digit;
  }
  R->digit = R->base.digit;
  free(t);
  free(nf);
  free(font);
  free(fill);
  free(bord);
}
/* The parts of a text while it is read: <r><rPr>...</rPr><t>...</t></r> */
#define OPENP(n) (x->kind == 1 && tag_is(x, n))
typedef struct {
  Run *r;
  int n, cap, in;
} Runs;
static void run_tag(const Rd *R, Runs *q, const Xml *x, size_t at) {
  char v[256];
  if (OPENP("r")) {
    if (q->n == q->cap) q->r = xrealloc(q->r, sizeof(Run) * (size_t)(q->cap = q->cap ? q->cap * 2 : 8));
    q->r[q->n++] = (Run) {
      .at = (int)at, .color = NO_COLOR
    };
    return;
  }
  if (OPENP("rPr")) q->in = 1;
  else if (x->kind == 2 && tag_is(x, "rPr")) q->in = 0;
  if (!q->in || !q->n || x->kind != 1) return;
  Run *r = &q->r[q->n - 1];
  if (tag_is(x, "rPr")) r->size = 11;
  else if (tag_is(x, "b")) r->bold = (uint8_t)attr_bool(x, "val", 1);
  else if (tag_is(x, "i")) r->italic = (uint8_t)attr_bool(x, "val", 1);
  else if (tag_is(x, "strike")) r->strike = (uint8_t)attr_bool(x, "val", 1);
  else if (tag_is(x, "u")) {
    attr(x, "val", v, sizeof v);
    r->underline = strcmp(v, "none") != 0;
  }
  else if (tag_is(x, "sz")) {
    r->size = (float)attr_num(x, "val", 11);
    if (!(r->size >= 1 && r->size <= 409)) r->size = 11;
  }
  else if (tag_is(x, "color")) {
    r->color = color_of(R, x);
    if (r->color == 0) r->color = NO_COLOR;                        /* black is the colour of the theme, as for cells */
  }
  else if (tag_is(x, "rFont") && attr(x, "val", v, sizeof v)) r->font = (uint16_t)font_id(v);
  else if (tag_is(x, "vertAlign") && attr(x, "val", v, sizeof v)) r->raise = !strcmp(v, "superscript") ? 1 : !strcmp(v, "subscript") ? 2 : 0;
}
static int runs_done(Runs *q, const char *text) {
  int id = 0;
  for (int i = 0; i < q->n && !id; i++) if (q->r[i].size > 0) id = rich_add(text, q->r, q->n);
  q->n = q->in = 0;
  return id;
}
static void strings_read(Rd *R, const char *path) {
  char *t = zip_get(&R->z, path, NULL);
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Buf b = { 0 };
  int in = 0, ph = 0, cap = 0;
  Runs q = { 0 };
  while (t && xml_next(&x)) {
    run_tag(R, &q, &x, b.n);
    if (OPEN("si")) {
      b.n = 0;
      buf_str(&b, "");
    }
    else if (OPEN("t")) in = 1;
    else if (CLOSE("t")) in = 0;
    else if (OPEN("rPh")) ph = 1;
    else if (CLOSE("rPh")) ph = 0;
    else if (x.kind == 3 && in && !ph) xml_text(&b, x.tag, (size_t)x.ntag);
    else if (x.kind == 4 && in && !ph) buf_add(&b, x.tag, (size_t)x.ntag);
    else if (CLOSE("si")) {
      if (R->nss == cap) {
        R->ss = xrealloc(R->ss, sizeof(char *) * (size_t)(cap = cap ? cap * 2 : 256));
        R->srich = xrealloc(R->srich, sizeof(int) * (size_t)cap);
      }
      R->srich[R->nss] = runs_done(&q, b.p);
      R->ss[R->nss++] = xstrdup(b.p);
    }
  }
  free(q.r);
  free(b.p);
  free(t);
}
/* Formula text of the file -> ours: drops _xlfn. and friends, ANCHORARRAY(A1) -> A1# */
static char *formula_in(const char *f) {
  Buf o = { 0 };
  int q = 0, anchor[32], depth = 0, na = 0;
  buf_str(&o, "");
  if (*f == '=') f++;
  while (*f) {
    if (*f == '"' || *f == '\'') {
      if (!q) q = *f;
      else if (q == *f) q = 0;
    }
    if (!q) {
      if (!strncasecmp(f, "_xlfn.", 6) || !strncasecmp(f, "_xlws.", 6) || !strncasecmp(f, "_xlpm.", 6)) {
        f += 6;
        continue;
      }
      if (!strncasecmp(f, "ANCHORARRAY(", 12) && na < 32) {
        f += 12;
        anchor[na++] = depth++;
        continue;
      }
      if (*f == '(') depth++;
      if (*f == ')') {
        depth--;
        if (na && anchor[na - 1] == depth) {
          na--;
          buf_str(&o, "#");
          f++;
          continue;
        }
      }
      if (*f == '\n') {
        buf_str(&o, " ");
        f++;
        continue;
      }
      if (!strncasecmp(f, "[[#This Row],", 13)) {      /* [[#This Row],[Col]] -> [@Col] */
        const char *a = f + 13, *e = a;
        int plain = *a == '[';
        for (e = a + 1; plain && *e && *e != ']'; e++) if (!isalnum((unsigned char)*e) && (unsigned char)*e < 0x80 && *e != '_') plain = 0;
        buf_str(&o, "[@");
        if (plain && *e && e[1] == ']') {
          buf_add(&o, a + 1, (size_t)(e - a - 1));
          f = e + 1;
        }
        else f = a;
        continue;
      }
      if (!strncasecmp(f, "[#This Row]]", 12)) {
        buf_str(&o, "@]");
        f += 12;
        continue;
      }
    }
    buf_add(&o, f++, 1);
  }
  return o.p;
}
static void lost(Book *b, const char *what) {
  size_t n = strlen(b->lost);
  if (!strstr(b->lost, what)) snprintf(b->lost + n, sizeof b->lost - n, "%s%s", n ? ", " : "", what);
}

static void chart_read(Rd *R, Sheet *s, const char *path, double px, double py, double pw, double ph) {
  char *t = zip_get(&R->z, path, NULL), v[64];
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Chart c = { .type = -1, .x = px, .y = py, .w = pw, .h = ph };
  Buf b = { 0 };
  int in = 0, where = 0, ref = 0;                          /* where: 1 title 2 tx 3 cat 4 val */
  while (t && xml_next(&x)) {
    if (x.kind == 1) {
      int k = tag_is(&x, "barChart") || tag_is(&x, "bar3DChart") ? CH_COLUMN : tag_is(&x, "lineChart") || tag_is(&x, "line3DChart") ? CH_LINE : tag_is(&x, "areaChart") ? CH_AREA :
              tag_is(&x, "pieChart") || tag_is(&x, "pie3DChart") ? CH_PIE : tag_is(&x, "doughnutChart") ? CH_DOUGHNUT : tag_is(&x, "scatterChart") ? CH_SCATTER : -1;
      if (k >= 0 && c.type < 0) c.type = k;
      if (tag_is(&x, "barDir") && attr(&x, "val", v, sizeof v) && !strcmp(v, "bar")) c.type = CH_BAR;
      if (tag_is(&x, "grouping") && attr(&x, "val", v, sizeof v) && c.type == CH_COLUMN && !strncmp(v, "stack", 5)) c.type = CH_STACKED;
      if (tag_is(&x, "legend")) c.legend = 1;
      if (tag_is(&x, "title") && !in && !c.title[0]) where = 1;
      if (tag_is(&x, "ser")) {
        in = 1;
        if (c.nser < 24) memset(&c.ser[c.nser], 0, sizeof c.ser[0]);
      }
      if (in && tag_is(&x, "tx")) where = 2;
      if (in && (tag_is(&x, "cat") || tag_is(&x, "xVal"))) where = 3;
      if (in && (tag_is(&x, "val") || tag_is(&x, "yVal")) && !attr(&x, "val", v, sizeof v)) where = 4;
      ref = tag_is(&x, "f") || tag_is(&x, "t") || (where == 2 && tag_is(&x, "v") && !b.n) ? 1 + tag_is(&x, "f") : 0;
    } else if (x.kind == 3 && ref && where) {
      b.n = 0;
      xml_text(&b, x.tag, (size_t)x.ntag);
      if (where == 1 && ref == 1) {
        size_t l = strlen(c.title);
        snprintf(c.title + l, sizeof c.title - l, "%.*s", (int)b.n, b.p);
      }
      else if (c.nser < 24 && b.n < 126) {
        Series *e = &c.ser[c.nser];
        if (where == 2) {
          if (ref == 2) snprintf(e->name, sizeof e->name, "=%s", b.p);
          else if (!e->name[0]) snprintf(e->name, sizeof e->name, "%s", b.p);
        }
        else if (ref == 2) snprintf(where == 3 ? e->cat : e->val, 128, "%s", b.p);
      }
      b.n = 0;
    } else if (x.kind == 2) {
      ref = 0;
      if (tag_is(&x, "title") || tag_is(&x, "tx") || tag_is(&x, "cat") || tag_is(&x, "xVal") || (tag_is(&x, "val") && where == 4) || tag_is(&x, "yVal")) where = 0;
      if (tag_is(&x, "ser")) {
        in = 0;
        if (c.nser < 24 && c.ser[c.nser].val[0]) c.nser++;
      }
    }
  }
  free(b.p);
  free(t);
  if (c.type < 0) {
    lost(R->b, "charts of other kinds");
    return;
  }
  s->charts = xrealloc(s->charts, sizeof(Chart) * (size_t)(s->nchart + 1));
  s->charts[s->nchart++] = c;
}
#define EMU 9525.0
static double col_x(const Sheet *s, int c) {
  double x = 0;
  for (int i = 0; i < c; i++) x += col_width(s, i);
  return x;
}
static double row_y(const Sheet *s, int r) {
  double y = 0;
  for (int i = 0; i < r; i++) y += row_height(s, i);
  return y;
}
static char *text_of(Xml *x, Buf *b, const char *end) {      /* all text up to </end> */
  b->n = 0;
  buf_str(b, "");
  while (xml_next(x) && !(x->kind == 2 && tag_is(x, end))) if (x->kind == 3 || x->kind == 4) {
      if (x->kind == 3) xml_text(b, x->tag, (size_t)x->ntag);
      else buf_add(b, x->tag, (size_t)x->ntag);
    }
  return b->p;
}
static void notes_read(Rd *R, Sheet *s, const char *path) {
  char *t = zip_get(&R->z, path, NULL), v[64];
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Buf b = { 0 };
  char **au = NULL;
  int na = 0;
  while (t && xml_next(&x)) {
    if (OPEN("author")) {
      au = xrealloc(au, sizeof(char *) * (size_t)(na + 1));
      au[na++] = xstrdup(x.empty ? "" : text_of(&x, &b, "author"));
    }
    else if (OPEN("comment") && attr(&x, "ref", v, sizeof v)) {
      Range g;
      int id = (int)attr_num(&x, "authorId", 0);
      if (!parse_ref(v, &g)) continue;
      Buf o = { 0 };
      buf_str(&o, "");
      while (xml_next(&x) && !CLOSE("comment")) {
        if (OPEN("rPh") && !x.empty) text_of(&x, &b, "rPh");
        else if (OPEN("t") && !x.empty) buf_str(&o, text_of(&x, &b, "t"));
      }
      /* Excel puts the author in front as "Name:\n" */
      const char *a = id >= 0 && id < na ? au[id] : "", *q = o.p;
      size_t l = strlen(a);
      if (l && !strncmp(q, a, l) && q[l] == ':') {
        q += l + 1;
        while (*q == '\n' || *q == '\r') q++;
      }
      note_set(s, g.r0, g.c0, a, q);
      free(o.p);
    }
  }
  for (int i = 0; i < na; i++) free(au[i]);
  free(au);
  free(b.p);
  free(t);
}
static void table_read(Rd *R, Sheet *s, const char *path) {
  char *t = zip_get(&R->z, path, NULL), v[1024], nm[64] = "";
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Range g;
  Table q = { .header = 1, .color = NO_COLOR };
  FilterCol *fc = NULL;
  (void)fc;
  while (t && xml_next(&x)) {
    if (OPEN("table")) {
      if (!attr(&x, "ref", v, sizeof v) || !parse_ref(v, &g)) break;
      attr(&x, "displayName", nm, sizeof nm);
      q.g = g;
      q.header = attr_num(&x, "headerRowCount", 1) > 0;
      q.totals = attr_num(&x, "totalsRowCount", 0) > 0;
    } else if (OPEN("autoFilter") && !s->has_filter && attr(&x, "ref", v, sizeof v) && parse_ref(v, &g)) {
      s->filter = g;
      s->has_filter = 1;
    }
    else if (OPEN("tableStyleInfo")) {
      if (!attr(&x, "name", q.style, sizeof q.style)) continue;
      int k = atoi(q.style + strcspn(q.style, "0123456789"));
      q.banded = (uint8_t)attr_bool(&x, "showRowStripes", 0);
      if (k > 0) q.color = (k - 1) % 7 ? R->theme[3 + (k - 1) % 7] : 0x404040;
    }
  }
  if (*nm && !table_named(R->b, nm, strlen(nm), NULL)) {
    strcpy(q.name, nm);
    s->tables = xrealloc(s->tables, sizeof(Table) * (size_t)(s->ntable + 1));
    s->tables[s->ntable++] = q;
  }
  free(t);
}
static void hide_push(PField *f, const char *t) {
  f->hide = xrealloc(f->hide, sizeof(char *) * (size_t)(f->nhide + 1));
  f->hide[f->nhide++] = str_ref(t);
}
/* A pivot table of another program: its layout is taken over, the cells are already there. */
static void pivot_read(Rd *R, Sheet *s, const char *path) {
  char *t = zip_get(&R->z, path, NULL), v[512], src[400] = "", sh[128] = "";
  Rels rl = rels_read(&R->z, path);
  char *c = NULL;
  for (int i = 0; i < rl.n && !c; i++) if (strstr(rl.r[i].target, "pivotCacheDefinition")) c = zip_get(&R->z, rl.r[i].target, NULL);
  struct {
    const char *name;
    const char **item;
    int n;
  } *fd = NULL;
  int nf = 0, where = 0, cur_ = -1, k = 0, pi = -1;
  Xml x = { c, 0, 0, 0, 0, 0, 0 };
  while (c && xml_next(&x)) {
    if (x.kind != 1) continue;
    if (tag_is(&x, "worksheetSource")) {
      if (attr(&x, "sheet", v, sizeof v)) sheet_quote(v, sh, sizeof sh);
      if (attr(&x, "ref", v, sizeof v)) snprintf(src, sizeof src, "%s%s%s", sh, *sh ? "!" : "", v);
      else if (attr(&x, "name", v, sizeof v)) snprintf(src, sizeof src, "%s", v);
    } else if (tag_is(&x, "cacheField")) {
      fd = xrealloc(fd, sizeof *fd * (size_t)(nf + 1));
      attr(&x, "name", v, sizeof v);
      memset(&fd[nf], 0, sizeof *fd);
      fd[nf++].name = str_ref(v);
    } else if (nf && (tag_is(&x, "s") || tag_is(&x, "n") || tag_is(&x, "d") || tag_is(&x, "b") || tag_is(&x, "e") || tag_is(&x, "m"))) {
      if (tag_is(&x, "m") || !attr(&x, "v", v, sizeof v)) *v = 0;
      if (tag_is(&x, "n") && *v) fmt_general(strtod(v, NULL), v, sizeof v);
      fd[nf - 1].item = xrealloc(fd[nf - 1].item, sizeof(char *) * (size_t)(fd[nf - 1].n + 1));
      fd[nf - 1].item[fd[nf - 1].n++] = str_ref(v);
    }
  }
  Range out = { 0, 0, -1, -1 };
  int gr = 1, gc = 1, np = 0;
  x = (Xml) {
    t, 0, 0, 0, 0, 0, 0
  };
  PField f[PV_MAX];
  memset(f, 0, sizeof f);
  struct {
    int fld, item, *hid, n;
  } *hd = nf ? xcalloc((size_t)nf, sizeof *hd) : NULL;
  int **order = nf ? xcalloc((size_t)nf, sizeof *order) : NULL, *norder = nf ? xcalloc((size_t)nf, sizeof *norder) : NULL;
#define PA_ADD(i, w, fn_) do { if ((i) >= 0 && (i) < nf && np < PV_MAX) { f[np].name = str_ref(fd[i].name); f[np].where = (w); f[np++].fn = (fn_); } } while (0)
  while (t && *src && nf && xml_next(&x)) {
    if (x.kind != 1) continue;
    if (tag_is(&x, "pivotTableDefinition")) {
      gc = attr_bool(&x, "rowGrandTotals", 1);
      gr = attr_bool(&x, "colGrandTotals", 1);
    }
    else if (tag_is(&x, "location") && attr(&x, "ref", v, sizeof v)) parse_ref(v, &out);
    else if (tag_is(&x, "pivotField")) cur_++;
    else if (tag_is(&x, "item") && cur_ >= 0 && cur_ < nf) {
      k = (int)attr_num(&x, "x", -1);
      order[cur_] = xrealloc(order[cur_], sizeof(int) * (size_t)(norder[cur_] + 1));
      order[cur_][norder[cur_]++] = k;
      if (attr_bool(&x, "h", 0) && k >= 0 && k < fd[cur_].n) {
        hd[cur_].hid = xrealloc(hd[cur_].hid, sizeof(int) * (size_t)(hd[cur_].n + 1));
        hd[cur_].hid[hd[cur_].n++] = k;
      }
    } else if (tag_is(&x, "rowFields")) where = PW_ROW;
    else if (tag_is(&x, "colFields")) where = PW_COL;
    else if (tag_is(&x, "field")) {
      k = (int)attr_num(&x, "x", -1);
      PA_ADD(k, where, 0);
    }
    else if (tag_is(&x, "pageField")) {
      k = (int)attr_num(&x, "fld", -1);
      PA_ADD(k, PW_FILTER, 0);
      int it = (int)attr_num(&x, "item", -1);
      if (k >= 0 && k < nf && it >= 0 && it < norder[k]) {
        it = order[k][it];
        for (int i = 0; i < fd[k].n; i++) if (i != it) {
            hd[k].hid = xrealloc(hd[k].hid, sizeof(int) * (size_t)(hd[k].n + 1));
            hd[k].hid[hd[k].n++] = i;
          }
      }
    } else if (tag_is(&x, "dataField")) {
      static const char *const fn[] = { "sum", "count", "average", "max", "min", "product", "countNums" };
      int q = 0;
      if (attr(&x, "subtotal", v, sizeof v)) for (int i = 0; i < 7; i++) if (!strcmp(v, fn[i])) q = i;
      PA_ADD((int)attr_num(&x, "fld", -1), PW_VALUE, q);
    }
  }
  if (np && out.r1 >= out.r0) {
    pi = pivot_add(s, src, out.r0, out.c0);
    Pivot *p = &s->pivots[pi];
    p->out = out;
    p->grand_r = (uint8_t)gr;
    p->grand_c = (uint8_t)gc;
    int nflt = 0;
    for (int i = 0; i < np; i++) {
      p->f[i] = f[i];
      nflt += f[i].where == PW_FILTER;
      if (f[i].where != PW_VALUE) for (int j = 0; j < nf; j++) if (fd[j].name == f[i].name) for (int m = 0; m < hd[j].n; m++) hide_push(&p->f[i], fd[j].item[hd[j].hid[m]]);
    }
    if (nflt && out.r0 > nflt) {
      p->r -= nflt + 1;  /* the file counts the filters apart */
      p->out.r0 = p->r;
    }
    lost(R->b, "pivot tables (other programs will see them as plain cells)");
  } else {
    lost(R->b, "some pivot tables");
    for (int i = 0; i < np; i++) str_unref(f[i].name);
  }
  for (int i = 0; i < nf; i++) {
    str_unref(fd[i].name);
    for (int j = 0; j < fd[i].n; j++) str_unref(fd[i].item[j]);
    free(fd[i].item);
    free(hd[i].hid);
    free(order[i]);
  }
  free(fd);
  free(hd);
  free(order);
  free(norder);
  rels_free(&rl);
  free(c);
  free(t);
}
static void own_read(Rd *R, const char *path) {         /* our pivot reports */
  char *t = zip_get(&R->z, path, NULL), v[1024];
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Pivot *p = NULL;
  int n = 0;
  if (t && (strstr(t, "urn:bsheet:1") || strstr(t, "urn:lunasheet:1"))) while (xml_next(&x)) {
      if (x.kind != 1) continue;
      if (tag_is(&x, "pivot")) {
        Range g;
        p = NULL;
        n = 0;
        attr(&x, "sheet", v, sizeof v);
        Sheet *s = book_sheet_named(R->b, v, strlen(v));
        if (!s || !attr(&x, "out", v, sizeof v) || !parse_ref(v, &g)) continue;
        attr(&x, "src", v, sizeof v);
        int at = pivot_add(s, v, g.r0, g.c0);
        p = &s->pivots[at];
        p->out = g;
        p->grand_r = (uint8_t)attr_bool(&x, "totals", 1);
        p->grand_c = (uint8_t)attr_bool(&x, "coltotals", 1);
        p->subtotal = (uint8_t)attr_bool(&x, "subtotals", 1);
      } else if (p && tag_is(&x, "field") && n < PV_MAX && attr(&x, "name", v, sizeof v)) {
        int w = (int)attr_num(&x, "where", 0), f = (int)attr_num(&x, "fn", 0);
        pivot_field_set(&p->f[n++], v, w < 1 || w > 4 ? PW_ROW : w, f < 0 || f >= PA_COUNT_ ? 0 : f);
      } else if (p && n && tag_is(&x, "hide")) {
        attr(&x, "v", v, sizeof v);
        hide_push(&p->f[n - 1], v);
      }
    }
  free(t);
}
static void drawing_read(Rd *R, Sheet *s, const char *path) {
  char *t = zip_get(&R->z, path, NULL), id[64];
  Rels rl = rels_read(&R->z, path);
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  double v[2][4] = { { 0 } }, ext[2] = { 0 }, pos[2] = { 0 };
  int side = 0, f = -1;
  while (t && xml_next(&x)) {
    if (x.kind == 1) {
      if (tag_is(&x, "twoCellAnchor") || tag_is(&x, "oneCellAnchor") || tag_is(&x, "absoluteAnchor")) {
        memset(v, 0, sizeof v);
        ext[0] = ext[1] = pos[0] = pos[1] = 0;
        side = 0;
      }
      else if (tag_is(&x, "from")) side = 1;
      else if (tag_is(&x, "to")) side = 2;
      else if (tag_is(&x, "ext") && !ext[0] && attr(&x, "cx", id, sizeof id)) {
        ext[0] = attr_num(&x, "cx", 0) / EMU;
        ext[1] = attr_num(&x, "cy", 0) / EMU;
      }
      else if (tag_is(&x, "pos")) {
        pos[0] = attr_num(&x, "x", 0) / EMU;
        pos[1] = attr_num(&x, "y", 0) / EMU;
      }
      else if (tag_is(&x, "sp") || tag_is(&x, "cxnSp")) lost(R->b, "shapes");
      else if ((tag_is(&x, "chart") && attr(&x, "r:id", id, sizeof id)) || (tag_is(&x, "blip") && attr(&x, "r:embed", id, sizeof id))) {
        int pic = tag_is(&x, "blip");
        double q[4];
        for (int k = 0; k < 2; k++) {
          int c = (int)v[k][0], r = (int)v[k][2];
          if (c < 0 || c >= MAX_COLS) c = 0;
          if (r < 0 || r >= MAX_ROWS) r = 0;
          q[k * 2] = col_x(s, c) + v[k][1] / EMU;
          q[k * 2 + 1] = row_y(s, r) + v[k][3] / EMU;
        }
        double w = q[2] > q[0] ? q[2] - q[0] : ext[0], h = q[3] > q[1] ? q[3] - q[1] : ext[1];
        const char *p = rel_of(&rl, id);
        if (p && pic) {
          size_t n;
          int iw, ih;
          char *d = zip_get(&R->z, p, &n);
          const char *kd = d ? image_kind((uint8_t *)d, n, &iw, &ih) : NULL;
          if (kd) pic_add(s, blob_new(d, n, kd), q[0] + pos[0], q[1] + pos[1], w > 1 && w < 1e5 ? w : iw, h > 1 && h < 1e5 ? h : ih);
          else lost(R->b, "some images");
          free(d);
        } else if (p) chart_read(R, s, p, q[0] + pos[0], q[1] + pos[1], w > 40 && w < 1e5 ? w : 420, h > 30 && h < 1e5 ? h : 260);
      }
      f = tag_is(&x, "col") ? 0 : tag_is(&x, "colOff") ? 1 : tag_is(&x, "row") ? 2 : tag_is(&x, "rowOff") ? 3 : -1;
    } else if (x.kind == 3) {
      if (side && f >= 0) v[side - 1][f] = strtod(x.tag, NULL);
    }
    else {
      f = -1;
      if (tag_is(&x, "from") || tag_is(&x, "to")) side = 0;
    }
  }
  rels_free(&rl);
  free(t);
}
static void cond_done(Rd *R, Sheet *s, CondRule k, const char *sqref, int prio, int **prios) {
  (void)R;
  char t[1024];
  snprintf(t, sizeof t, "%s", sqref);
  for (char *p = strtok(t, " "); p; p = strtok(NULL, " ")) {
    if (!parse_ref(p, &k.g)) continue;
    int at = s->ncond;
    s->conds = xrealloc(s->conds, sizeof(CondRule) * (size_t)(s->ncond + 1));
    *prios = xrealloc(*prios, sizeof(int) * (size_t)(s->ncond + 1));
    while (at && (*prios)[at - 1] > prio) {
      s->conds[at] = s->conds[at - 1];
      (*prios)[at] = (*prios)[at - 1];
      at--;
    }
    s->conds[at] = k;
    (*prios)[at] = prio;
    s->ncond++;
  }
}
typedef struct {
  char **keep;
  int n, blank, col;
} FIn;
static void sheet_read(Rd *R, Sheet *s, const char *path) {
  char *t = zip_get(&R->z, path, NULL), v[1024], typ[16] = "", sq[1024] = "";
  Rels rl = rels_read(&R->z, path);
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  Buf b = { 0 }, f = { 0 };
  Range *arr = NULL;
  int narr = 0;
  struct Sh {
    int r, c, si;
    char *f;
  } *sh = NULL;
  int nsh = 0;
  FIn *fin_ = NULL;
  int nfin = 0;
  CondRule k;
  int kon = 0, nf = 0, ncol = 0, prio = 0, *prios = NULL;
  int r = -1, c = -1, st = 0, txt = 0, isf = 0, si = -1, cell = 0, skipf = 0, brk = 0;
  Runs runs = { 0 };
  int tall = 0;
  struct {
    int on;
    Valid v;
    char *f[2], *t[4], *sq;
  } dv;
#define DV_FREE() do { \
    for (int i = 0; i < 2; i++) free(dv.f[i]); \
    for (int i = 0; i < 4; i++) free(dv.t[i]); \
    free(dv.sq); \
    memset(&dv, 0, sizeof dv); \
  } while (0)
  memset(&dv, 0, sizeof dv);
  memset(&k, 0, sizeof k);
  if (!t) lost(R->b, "unreadable sheets");
  while (t && xml_next(&x)) {
    if (x.kind == 3 || x.kind == 4) {
      if (txt) {
        Buf *o = txt == 2 ? &f : &b;
        if (x.kind == 3) xml_text(o, x.tag, (size_t)x.ntag);
        else buf_add(o, x.tag, (size_t)x.ntag);
      }
      continue;
    }
    if (cell) run_tag(R, &runs, &x, b.n);
    if (tag_is(&x, "oddHeader") || tag_is(&x, "oddFooter")) {
      if (x.kind == 1) {
        b.n = 0;
        buf_str(&b, "");
      }
      else if (b.n) s->page.hf[tag_is(&x, "oddFooter")] = str_ref(b.p);
      txt = x.kind == 1;
      continue;
    }
    if (x.kind == 1) {
      if (tag_is(&x, "row")) {
        r = (int)attr_num(&x, "r", r + 2) - 1;
        c = -1;
        if (r < 0 || r >= MAX_ROWS) {
          r = MAX_ROWS - 1;
          continue;
        }
        double ht = attr_num(&x, "ht", 0);
        tall = ht > 0;
        int hid = attr_bool(&x, "hidden", 0), cs = attr_bool(&x, "customFormat", 0) ? (int)attr_num(&x, "s", 0) : 0;
        int fixed = attr_bool(&x, "customHeight", 0);
        if (ht > 0 || hid || fixed || (cs > 0 && cs < R->nxf && R->xf[cs])) {
          RowInfo *i = row_info(s, r, 1);
          i->fixed = (uint8_t)fixed;
          if (ht > 0 && ht < 410 && (int)(ht / 0.75 + 0.5) != def_height(s)) i->h = (int)((i->exact = (float)(ht / 0.75)) + 0.5f);
          i->hidden = (uint8_t)hid;
          if (cs > 0 && cs < R->nxf) i->st = (uint16_t)R->xf[cs];
        }
      } else if (tag_is(&x, "c")) {
        Range g;
        cell = 1;
        c++;
        if (attr(&x, "r", v, sizeof v) && parse_ref(v, &g)) {
          r = g.r0;
          c = g.c0;
        }
        if (r < 0) r = 0;
        attr(&x, "t", typ, sizeof typ);
        st = (int)attr_num(&x, "s", 0);
        if (tall) row_info(s, r, 1)->used = 1;
        b.n = f.n = 0;
        isf = 0;
        runs.n = runs.in = 0;
        si = -1;
        skipf = 0;
        buf_str(&b, "");
        buf_str(&f, "");
      } else if (cell && tag_is(&x, "f")) {
        Range g;
        txt = 2;
        isf = 1;
        attr(&x, "t", v, sizeof v);
        if (!strcmp(v, "shared")) si = (int)attr_num(&x, "si", -1);
        if (!strcmp(v, "dataTable")) skipf = 1;
        if (!strcmp(v, "array") && attr(&x, "ref", v, sizeof v) && parse_ref(v, &g)) {
          arr = xrealloc(arr, sizeof(Range) * (size_t)(narr + 1));
          arr[narr++] = g;
        }
      } else if (cell && (tag_is(&x, "v") || tag_is(&x, "t"))) txt = 1;
      else if (cell && tag_is(&x, "rPh")) txt = 0;
      else if (tag_is(&x, "col") && ncol < 100000) {
        int a = (int)attr_num(&x, "min", 1) - 1, z = (int)attr_num(&x, "max", 1) - 1, cs = (int)attr_num(&x, "style", 0), hid = attr_bool(&x, "hidden", 0);
        double w = attr_num(&x, "width", 0);
        int custom = attr_bool(&x, "customWidth", 0) || hid || (w > 0 && w < 256 && (int)(w * R->digit + 0.5) != def_width(s));   /* some programs leave the mark out */
        if (z >= MAX_COLS) z = MAX_COLS - 1;
        if (custom || (cs > 0 && cs < R->nxf && R->xf[cs])) for (int i = a < 0 ? 0 : a; i <= z; i++, ncol++) {
            ColInfo *q = col_info(s, i, 1);
            if (custom && w > 0 && w < 256) q->w = (int)((q->exact = (float)(w * R->digit)) + 0.5f);
            q->hidden = (uint8_t)hid;
            if (cs > 0 && cs < R->nxf) q->st = (uint16_t)R->xf[cs];
          }
      } else if (tag_is(&x, "sheetFormatPr")) {
        double w = attr_num(&x, "defaultColWidth", 0);
        double dh = attr_num(&x, "defaultRowHeight", 0);
        if (dh >= 3 && dh < 410) s->defh = R->base.known && !attr_bool(&x, "customHeight", 0) ? R->base.n : (int)(dh / 0.75 + 0.5);
        s->defw = w > 0 && w < 256 ? (int)(w * R->digit + 0.5) : (R->digit * 8 + 12) / 8 * 8;
      } else if (tag_is(&x, "sheetView")) s->gridlines = attr_bool(&x, "showGridLines", 1);
      else if (tag_is(&x, "pane") && attr(&x, "state", v, sizeof v) && !strncmp(v, "frozen", 6)) {
        double fr = attr_num(&x, "ySplit", 0), fc = attr_num(&x, "xSplit", 0);
        s->frozen_r = fr > 0 && fr < 200 ? (int)fr : 0;
        s->frozen_c = fc > 0 && fc < 100 ? (int)fc : 0;
      } else if (tag_is(&x, "selection") && attr(&x, "activeCell", v, sizeof v)) {
        Range g;
        if (parse_ref(v, &g)) {
          s->cur_r = s->anc_r = g.r0;
          s->cur_c = s->anc_c = g.c0;
        }
      }
      else if (tag_is(&x, "tabColor")) s->tab = color_of(R, &x);
      else if (tag_is(&x, "mergeCell") && attr(&x, "ref", v, sizeof v)) {
        Range g;
        if (parse_ref(v, &g)) {
          s->merges = xrealloc(s->merges, sizeof(Range) * (size_t)(s->nmerge + 1));
          s->merges[s->nmerge++] = g;
        }
      } else if (tag_is(&x, "autoFilter") && attr(&x, "ref", v, sizeof v)) {
        Range g;
        if (parse_ref(v, &g)) {
          s->filter = g;
          s->has_filter = 1;
        }
      }
      else if (tag_is(&x, "filterColumn")) {
        fin_ = xrealloc(fin_, sizeof(FIn) * (size_t)(nfin + 1));
        memset(&fin_[nfin], 0, sizeof(FIn));
        fin_[nfin].col = -1;
        fin_[nfin++].col = (int)attr_num(&x, "colId", 0);
      }
      else if (tag_is(&x, "filters") && nfin) fin_[nfin - 1].blank = attr_bool(&x, "blank", 0);
      else if (tag_is(&x, "filter") && nfin && attr(&x, "val", v, sizeof v)) {
        FIn *q = &fin_[nfin - 1];
        q->keep = xrealloc(q->keep, sizeof(char *) * (size_t)(q->n + 1));
        q->keep[q->n++] = xstrdup(v);
      }
      else if (tag_is(&x, "conditionalFormatting")) attr(&x, "sqref", sq, sizeof sq);
      else if (tag_is(&x, "cfRule") && *sq) {
        char op[32];
        memset(&k, 0, sizeof k);
        k.color = k.fill = NO_COLOR;
        kon = 1;
        nf = 0;
        prio = (int)attr_num(&x, "priority", 1);
        attr(&x, "type", v, sizeof v);
        attr(&x, "operator", op, sizeof op);
        int d = (int)attr_num(&x, "dxfId", -1);
        if (d >= 0 && d < R->ndxf) {
          k.color = R->dxf[d].color;
          k.fill = R->dxf[d].fill;
        }
        k.rank = (int)attr_num(&x, "rank", 10);
        if (!strcmp(v, "cellIs")) {
          static const char *const o[] = { "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual", "equal", "notEqual", "between" };
          kon = 0;
          for (int i = 0; i < 7; i++) if (!strcmp(op, o[i])) {
              k.type = CR_GT + i;
              kon = 1;
            }
        } else if (!strcmp(v, "containsText")) {
          k.type = CR_CONTAINS;
          attr(&x, "text", k.f1, sizeof k.f1);
          nf = 9;
        }
        else if (!strcmp(v, "duplicateValues")) k.type = CR_DUPLICATE;
        else if (!strcmp(v, "uniqueValues")) k.type = CR_UNIQUE;
        else if (!strcmp(v, "top10")) {
          k.type = attr_bool(&x, "bottom", 0) ? CR_BOTTOM : CR_TOP;
          if (attr_bool(&x, "percent", 0)) k.rank = -k.rank;
        }
        else if (!strcmp(v, "aboveAverage")) k.type = attr_bool(&x, "aboveAverage", 1) ? CR_ABOVE : CR_BELOW;
        else if (!strcmp(v, "expression")) k.type = CR_FORMULA;
        else if (!strcmp(v, "dataBar")) k.type = CR_BAR;
        else if (!strcmp(v, "colorScale")) k.type = CR_SCALE;
        else if (!strcmp(v, "iconSet")) k.type = CR_ICONS;
        else kon = 0;
        if (!kon) lost(R->b, "some conditional formats");
      } else if (kon && tag_is(&x, "color")) {
        uint32_t q = color_of(R, &x);
        if (k.type == CR_BAR) k.fill = q;
        else if (k.nscale < 3) k.scale[k.nscale++] = q;
      }
      else if (kon && tag_is(&x, "formula")) {
        b.n = 0;
        buf_str(&b, "");
        txt = 1;
      }
      else if (tag_is(&x, "drawing") && attr(&x, "r:id", v, sizeof v)) {
        const char *p = rel_of(&rl, v);
        if (p) drawing_read(R, s, p);
      }
      else if (tag_is(&x, "dataValidation")) {
        static const char *const ty[] = { "none", "whole", "decimal", "list", "date", "time", "textLength", "custom" };
        static const char *const op[] = { "between", "notBetween", "equal", "notEqual", "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual" };
        static const char *const at[] = { "errorTitle", "error", "promptTitle", "prompt" };
        DV_FREE();                                           /* a damaged file may not have closed the last one */
        dv.on = 1;
        attr(&x, "type", v, sizeof v);
        for (int i = 0; i < 8; i++) if (!strcmp(v, ty[i])) dv.v.type = (uint8_t)i;
        attr(&x, "operator", v, sizeof v);
        for (int i = 0; i < 8; i++) if (!strcmp(v, op[i])) dv.v.op = (uint8_t)i;
        attr(&x, "errorStyle", v, sizeof v);
        dv.v.level = !strcmp(v, "warning") ? 1 : !strcmp(v, "information") ? 2 : 0;
        if (!attr_bool(&x, "showErrorMessage", 0)) dv.v.level = 3;
        dv.v.blank = (uint8_t)attr_bool(&x, "allowBlank", 0);
        dv.v.nodrop = (uint8_t)attr_bool(&x, "showDropDown", 0);
        for (int i = 0; i < 4; i++) {
          attr(&x, at[i], v, sizeof v);
          dv.t[i] = xstrdup(v);
        }
        if (attr(&x, "sqref", v, sizeof v)) dv.sq = xstrdup(v);
      } else if (dv.on && (tag_is(&x, "formula1") || tag_is(&x, "formula2") || tag_is(&x, "f") || tag_is(&x, "sqref"))) {
        b.n = 0;
        buf_str(&b, "");
        txt = 1;
      }
      else if (tag_is(&x, "hyperlink") && attr(&x, "ref", v, sizeof v)) {
        Range g;
        char u[2100] = "";
        if (!parse_ref(v, &g)) continue;
        if (attr(&x, "r:id", v, sizeof v)) for (int i = 0; i < rl.n; i++) if (!strcmp(rl.r[i].id, v) && rl.r[i].url) snprintf(u, sizeof u, "%s", rl.r[i].url);
        if (attr(&x, "location", v, sizeof v)) {
          size_t l = strlen(u);
          snprintf(u + l, sizeof u - l, "#%s", v);
        }
        if (*u) {
          s->links = xrealloc(s->links, sizeof(Link) * (size_t)(s->nlink + 1));
          s->links[s->nlink++] = (Link) {
            g, str_ref(u)
          };
        }
      } else if (tag_is(&x, "sheetPr")) {
        if (attr(&x, "codeName", v, sizeof v)) s->code = str_ref(v);
      }
      else if (tag_is(&x, "pageSetUpPr")) s->page.fit = (uint8_t)attr_bool(&x, "fitToPage", 0);
      else if (tag_is(&x, "rowBreaks")) brk = 1;
      else if (tag_is(&x, "colBreaks")) brk = 2;
      else if (tag_is(&x, "brk")) {
        double q = attr_num(&x, "id", 0);
        if (brk == 1 && q > 0 && q < MAX_ROWS) row_info(s, (int)q, 1)->brk = 1;
        if (brk == 2 && q > 0 && q < MAX_COLS) col_info(s, (int)q, 1)->brk = 1;
      }
      else if (tag_is(&x, "printOptions")) {
        s->page.grid = (uint8_t)attr_bool(&x, "gridLines", 0);
        s->page.heads = (uint8_t)attr_bool(&x, "headings", 0);
        s->page.center = (uint8_t)attr_bool(&x, "horizontalCentered", 0);
        s->page.middle = (uint8_t)attr_bool(&x, "verticalCentered", 0);
      }
      else if (tag_is(&x, "pageMargins")) {
        static const char *const m[] = { "left", "right", "top", "bottom" };
        for (int i = 0; i < 4; i++) {
          double q = attr_num(&x, m[i], 0.7);
          s->page.margin[i] = q >= 0 && q < 5 ? q : 0.7;
        }
        for (int i = 0; i < 2; i++) {
          double q = attr_num(&x, i ? "footer" : "header", 0.3);
          s->page.edge[i] = q >= 0 && q < 5 ? q : 0.3;
        }
      }
      else if (tag_is(&x, "pageSetup")) {
        PageSetup *p = &s->page;
        p->paper = (int)attr_num(&x, "paperSize", PAPER_LETTER);
        p->scale = (int)attr_num(&x, "scale", 100);
        if (p->scale < 10 || p->scale > 400) p->scale = 100;
        p->fit_w = (int)attr_num(&x, "fitToWidth", 1);
        p->fit_h = (int)attr_num(&x, "fitToHeight", 1);
        p->landscape = attr(&x, "orientation", v, sizeof v) && !strcmp(v, "landscape");
      }
      else if (tag_is(&x, "sheetProtection")) {
        Protect *p = &s->prot;
        memset(p, 0, sizeof *p);
        p->on = (uint8_t)attr_bool(&x, "sheet", 0);
        for (int i = 0; i < PR_COUNT; i++) if (attr_bool(&x, g_prot_names[i], i < PR_OBJECTS)) p->deny |= (uint16_t)(1u << i);
        if (attr(&x, "hashValue", v, sizeof v)) {
          snprintf(p->hash, sizeof p->hash, "%.99s", v);
          attr(&x, "algorithmName", v, sizeof v);
          snprintf(p->alg, sizeof p->alg, "%.15s", *v ? v : "?");
          attr(&x, "saltValue", v, sizeof v);
          snprintf(p->salt, sizeof p->salt, "%.47s", v);
          p->spin = (int)attr_num(&x, "spinCount", 0);
        }
        else if (attr(&x, "password", v, sizeof v)) snprintf(p->hash, sizeof p->hash, "%.8s", v);
      }
      continue;
    }
    /* closing tags */
    if (dv.on && x.kind == 2 && (tag_is(&x, "formula1") || tag_is(&x, "formula2"))) {
      int i = tag_is(&x, "formula2");
      txt = 0;
      free(dv.f[i]);
      dv.f[i] = formula_in(b.p);
    }
    else if (dv.on && tag_is(&x, "sqref")) {
      txt = 0;
      free(dv.sq);
      dv.sq = xstrdup(b.p);
    }
    else if (dv.on && tag_is(&x, "dataValidation")) {
      Range g, first = { 0 };
      int any = 0;
      dv.v.f1 = dv.f[0];
      dv.v.f2 = dv.f[1];
      dv.v.title = dv.t[0];
      dv.v.error = dv.t[1];
      dv.v.ptitle = dv.t[2];
      dv.v.prompt = dv.t[3];
      for (char *p = dv.sq ? strtok(dv.sq, " ") : NULL; p; p = strtok(NULL, " ")) {
        if (!parse_ref(p, &g)) continue;
        if (!any++) first = g;
        Valid q = dv.v;
        q.g = g;
        char *a = formula_shift(q.f1 ? q.f1 : "", g.r0 - first.r0, g.c0 - first.c0), *z = formula_shift(q.f2 ? q.f2 : "", g.r0 - first.r0, g.c0 - first.c0);
        q.f1 = a;
        q.f2 = z;
        valid_push(s, q);
        free(a);
        free(z);
      }
      DV_FREE();
    } else if (tag_is(&x, "f") || tag_is(&x, "v") || tag_is(&x, "t")) txt = 0;
    else if (tag_is(&x, "formula") && kon) {
      txt = 0;
      if (nf < 2) {
        char *q = formula_in(b.p);
        if (strlen(q) < 127) strcpy(nf ? k.f2 : k.f1, q);
        else kon = 0;
        free(q);
      }
      nf++;
    } else if (tag_is(&x, "cfRule")) {
      if (kon && k.type == CR_SCALE && k.nscale < 2) kon = 0;
      if (kon) cond_done(R, s, k, sq, prio, &prios);
      kon = 0;
    } else if (tag_is(&x, "c") && cell) {
      cell = 0;
      int in_arr = 0;
      for (int i = 0; i < narr && !isf; i++) if (in_range(arr[i], r, c)) in_arr = 1;
      char *fm = NULL;
      if (isf && !skipf) {
        if (f.n) {
          fm = formula_in(f.p);
          if (si >= 0) {
            sh = xrealloc(sh, sizeof *sh * (size_t)(nsh + 1));
            sh[nsh].r = r;
            sh[nsh].c = c;
            sh[nsh].si = si;
            sh[nsh++].f = xstrdup(fm);
          }
        } else if (si >= 0) {
          int i = nsh - 1;
          while (i >= 0 && sh[i].si != si) i--;
          if (i >= 0) fm = formula_shift(sh[i].f, r - sh[i].r, c - sh[i].c);
        }
      }
      int rich = 0;
      Fml *fo = fm ? fml_make(fm, r, c) : NULL;
      free(fm);
      if (fo && (fml_ast(fo), fo->bad)) {
        lost(R->b, "formulas this app cannot read (kept as values)");
        fml_unref(fo);
        fo = NULL;
      }
      if (fo) cell_put_fml(s, r, c, fo);
      else if (!in_arr && b.n) {
        Val q = v_empty();
        if (!strcmp(typ, "s")) {
          int i = atoi(b.p);
          if (i >= 0 && i < R->nss) {
            q = v_str(R->ss[i]);
            rich = R->srich[i];
          }
        }
        else if (!strcmp(typ, "str") || !strcmp(typ, "inlineStr")) {
          q = v_str(b.p);
          rich = runs_done(&runs, b.p);
        }
        else if (!strcmp(typ, "b")) q = v_bool(*b.p == '1');
        else if (!strcmp(typ, "e")) {
          q = v_err(E_VALUE);
          for (int i = 1; i < E_COUNT; i++) if (!strcmp(b.p, err_name(i))) q = v_err(i);
        }
        else {
          char *e;
          double d = strtod(b.p, &e);
          if (e != b.p && isfinite(d)) {
            if (R->d1904 && st >= 0 && st < R->nxf && fmt_is_date(R->b->styles[R->xf[st]].fmt)) d += 1462;
            q = v_num(d);
          }
          else q = v_str(b.p);
        }
        if (q.t == T_STR && !*q.u.s) q = v_empty();
        if (q.t != T_EMPTY) cell_set_val(s, r, c, q);
      }
      if (st >= 0 && st < R->nxf && (R->xf[st] || cell_get(s, r, c) || cell_style_id(s, r, c))) cell_make(s, r, c)->st = (uint16_t)R->xf[st];
      Cell *rc = rich ? cell_get(s, r, c) : NULL;
      if (rc) {
        Style k = R->b->styles[rc->st];
        k.rich = (uint16_t)rich;
        rc->st = (uint16_t)style_intern(R->b, &k);
      }
    }
  }
  for (int i = 0; i < rl.n; i++) {
    const char *p = rl.r[i].target;
    if (strstr(p, "threadedComment")) lost(R->b, "comment threads (kept as notes)");
    else if (strstr(p, "comments")) notes_read(R, s, p);
    else if (strstr(p, "tables/table")) table_read(R, s, p);
    else if (strstr(p, "pivotTable")) pivot_read(R, s, p);
  }
  if (s->has_filter && nfin) {
    book_recalc(R->b);
    char q[1024];
    for (int i = 0; i < nfin; i++) {
      int fc = s->filter.c0 + fin_[i].col;
      if (fin_[i].col < 0 || fc > s->filter.c1 || (!fin_[i].n && !fin_[i].blank)) continue;
      FilterCol *o = filter_col(s, fc, 1);
      for (int rr = s->filter.r0 + 1; rr <= s->filter.r1 && rr <= s->maxr; rr++) {
        cell_display(s, rr, fc, q, sizeof q, NULL);
        int keep = !*q && fin_[i].blank;
        for (int j = 0; j < fin_[i].n && !keep; j++) keep = str_ieq(q, fin_[i].keep[j]);
        for (int j = 0; j < o->n && !keep; j++) keep = !strcmp(q, o->hide[j]);
        if (!keep) {
          o->hide = xrealloc(o->hide, sizeof(char *) * (size_t)(o->n + 1));
          o->hide[o->n++] = xstrdup(q);
        }
      }
    }
    for (int i = s->filter.r0; i <= s->filter.r1 && i < s->nrows; i++) s->rows[i].hidden = 0;
    filter_apply(s);
  }
  for (int i = 0; i < nfin; i++) {
    for (int j = 0; j < fin_[i].n; j++) free(fin_[i].keep[j]);
    free(fin_[i].keep);
  }
  for (int i = 0; i < nsh; i++) free(sh[i].f);
  DV_FREE();
#undef DV_FREE
  free(fin_);
  free(sh);
  free(arr);
  free(prios);
  free(b.p);
  free(f.p);
  rels_free(&rl);
  free(runs.r);
  free(t);
}
/* ==== files: old Excel workbooks (.xls) ============================= */
static uint32_t xls_mix(uint32_t a, uint32_t b, int part) {      /* part of 16 of a on b */
  uint32_t o = 0;
  for (int i = 16; i >= 0; i -= 8) o |= (((a >> i & 255) * (uint32_t)part + (b >> i & 255) * (uint32_t)(16 - part) + 8) / 16) << i;
  return o;
}
static Style xls_style(const cats_xls *x, const cats_xls_xf *f) {
  static const uint8_t bs[14] = { BS_NONE, BS_THIN, BS_MEDIUM, BS_DASHED, BS_DOTTED, BS_THICK, BS_DOUBLE, BS_HAIR, BS_MDASHED, BS_DASHDOT, BS_MDASHDOT, BS_DASHDOTDOT, BS_MDASHDOTDOT, BS_SLANT };
  static const uint8_t ink[19] = { 0, 16, 8, 12, 4, 8, 8, 8, 8, 8, 12, 4, 4, 4, 4, 4, 6, 2, 1 };
  Style st = style_default();
  const char *nf = cats_xls_format(x, f->fmt);
  if (!nf) nf = builtin_fmt(f->fmt);
  if (nf) fmt_store(st.fmt, nf);
  if (f->font >= 0 && f->font < x->nfont) {
    const cats_xls_font *q = &x->font[f->font];
    st.font = (uint16_t)font_id(q->name);
    st.bold = q->bold;
    st.italic = q->italic;
    st.underline = q->under != 0;
    st.strike = q->strike;
    if (q->size >= 20 && q->size <= 8180) st.size = (float)q->size / 20;
    if (q->color && q->color != CATS_XLS_AUTO) st.color = q->color;
  }
  if (f->pattern == 1) st.fill = f->fg == CATS_XLS_AUTO ? 0 : f->fg;
  else if (f->pattern && f->pattern < 19) st.fill = xls_mix(f->fg == CATS_XLS_AUTO ? 0 : f->fg, f->bg == CATS_XLS_AUTO ? 0xFFFFFF : f->bg, ink[f->pattern]);
  for (int i = 0; i < 4; i++) {                                  /* both count left, right, top, bottom */
    st.border[i] = f->border[i] < 14 ? bs[f->border[i]] : BS_THIN;
    st.bcolor[i] = f->bcolor[i] == CATS_XLS_AUTO ? 0 : f->bcolor[i];
  }
  st.halign = f->halign == 1 ? HA_LEFT : f->halign == 2 || f->halign == 6 ? HA_CENTER : f->halign == 3 ? HA_RIGHT : f->halign == 7 ? HA_SPREAD : HA_GENERAL;
  st.valign = f->valign == 0 ? VA_TOP : f->valign == 1 || f->valign == 4 ? VA_MIDDLE : VA_BOTTOM;
  st.wrap = f->wrap;
  st.shrink = f->shrink;
  st.indent = f->indent;
  st.unlocked = !f->locked;
  st.conceal = f->hidden;
  return st;
}
static Range xls_range(const cats_xls_range *g) {
  return mk_range(g->r0 < g->r1 ? g->r0 : g->r1, g->c0 < g->c1 ? g->c0 : g->c1, g->r0 < g->r1 ? g->r1 : g->r0, g->c0 < g->c1 ? g->c1 : g->c0);
}
static void xls_cond(Book *b, Sheet *s, const cats_xls_cond *q) {
  static const int8_t ty[9] = { -1, CR_BETWEEN, CR_FORMULA, CR_EQ, CR_NE, CR_GT, CR_LT, CR_GE, CR_LE };
  CondRule k;
  memset(&k, 0, sizeof k);
  k.g = xls_range(&q->g);
  k.color = q->color;
  k.fill = q->fill;
  k.rank = 10;
  k.type = q->type == 2 ? CR_FORMULA : q->op < 9 ? ty[q->op] : -1;
  int dr = k.g.r0 - q->r, dc = k.g.c0 - q->c, two = q->type == 1 && q->op < 3;
  char *f = q->f1 ? formula_shift(q->f1, dr, dc) : NULL, *z = q->f2 ? formula_shift(q->f2, dr, dc) : NULL;
  int n = -1;
  if (k.type >= 0 && f && (z || !two)) {
    if (q->type == 1 && q->op == 2) {                            /* outside of two values */
      char at[24];
      ref_text(at, sizeof at, mk_range(k.g.r0, k.g.c0, k.g.r0, k.g.c0), NULL, 1);
      n = snprintf(k.f1, sizeof k.f1, "OR(%s<%s,%s>%s)", at, f, at, z);
    } else {
      n = snprintf(k.f1, sizeof k.f1, "%s", f);
      if (two && snprintf(k.f2, sizeof k.f2, "%s", z) >= (int)sizeof k.f2) n = -1;
    }
  }
  free(f);
  free(z);
  if (n < 0 || n >= (int)sizeof k.f1) {
    lost(b, "some conditional formats");
    return;
  }
  s->conds = xrealloc(s->conds, sizeof(CondRule) * (size_t)(s->ncond + 1));
  s->conds[s->ncond++] = k;
}
static void xls_sheet(const cats_xls *x, const cats_xls_sheet *q, Sheet *s, const int *xf, int digit) {
#define XF(i) ((i) >= 0 && (i) < x->nxf ? (uint16_t)xf[i] : 0)
  Book *b = s->b;
  s->defw = q->stdw ? (int)(q->stdw / 256. * digit + .5) : (digit * (q->defw > 0 && q->defw < 256 ? q->defw : 8) + 12) / 8 * 8;
  if (q->defh >= 60 && q->defh < 8200) s->defh = (int)(q->defh / 15. + .5);
  for (int i = 0; i < q->ncol; i++) {
    const cats_xls_col *k = &q->col[i];
    int w = (int)(k->width / 256. * digit + .5);
    if (w != def_width(s) || k->hidden || XF(k->xf)) for (int c = k->c0; c <= k->c1; c++) {
        ColInfo *o = col_info(s, c, 1);
        if (w > 0 && w != def_width(s)) o->w = w, o->exact = (float)(k->width / 256. * digit);
        o->hidden = (uint8_t)(k->hidden || !w);
        o->st = XF(k->xf);
      }
  }
  for (int i = 0; i < q->nrow; i++) {
    const cats_xls_row *k = &q->row[i];
    int h = (int)(k->height / 15. + .5);
    if ((h == def_height(s) || !h) && !k->hidden && !XF(k->xf)) continue;
    RowInfo *o = row_info(s, k->r, 1);
    if (h > 0 && h < 547 && h != def_height(s)) o->h = h, o->exact = (float)k->height / 15, o->fixed = 1;
    o->hidden = k->hidden;
    o->st = XF(k->xf);
  }
  rows_changed(s);
  for (int i = 0; i < q->ncell; i++) {
    const cats_xls_cell *k = &q->cell[i];
    int st = XF(k->xf);
    Fml *fo = k->f ? fml_make(k->f, k->r, k->c) : NULL;
    if (fo && (fml_ast(fo), fo->bad)) {
      fml_unref(fo);
      fo = NULL;
    }
    if (!fo && (k->f || k->nof)) lost(b, "formulas this app cannot read (kept as values)");
    if (fo) cell_put_fml(s, k->r, k->c, fo);
    else if (!k->arr || k->f || k->nof) {                        /* the rest of an array formula is filled by its first cell */
      Val v = v_empty();
      if (k->type == CATS_XLS_NUM && isfinite(k->n)) v = v_num(k->n + (x->d1904 && fmt_is_date(b->styles[st].fmt) ? 1462 : 0));
      else if (k->type == CATS_XLS_BOOL) v = v_bool(k->n != 0);
      else if (k->type == CATS_XLS_STR && k->s && *k->s) v = v_str(k->s);
      else if (k->type == CATS_XLS_ERR) {
        v = v_err(E_VALUE);
        for (int e = 1; e < E_COUNT; e++) if (!strcmp(cats_xls_error((int)k->n), err_name(e))) v = v_err(e);
      }
      if (v.t != T_EMPTY) cell_set_val(s, k->r, k->c, v);
    }
    if (st || cell_get(s, k->r, k->c) || cell_style_id(s, k->r, k->c)) cell_make(s, k->r, k->c)->st = (uint16_t)st;
  }
#undef XF
  if (q->nmerge) s->merges = xmalloc(sizeof(Range) * (size_t)q->nmerge);
  for (int i = 0; i < q->nmerge; i++) {
    Range g = xls_range(&q->merge[i]);
    if (g.c1 < MAX_COLS) s->merges[s->nmerge++] = g;
  }
  for (int i = 0; i < q->nlink; i++) {
    s->links = xrealloc(s->links, sizeof(Link) * (size_t)(s->nlink + 1));
    s->links[s->nlink++] = (Link) {
      xls_range(&q->link[i].g), str_ref(q->link[i].url)
    };
  }
  for (int i = 0; i < q->nnote; i++) note_set(s, q->note[i].r, q->note[i].c, q->note[i].author, q->note[i].text);
  for (int i = 0; i < q->ncond; i++) xls_cond(b, s, &q->cond[i]);
  for (int i = 0; i < q->nvalid; i++) {
    const cats_xls_valid *k = &q->valid[i];
    Range g = xls_range(&k->g);
    if (k->type > 7 || k->op > 7) continue;
    char *f1 = formula_shift(k->f1 ? k->f1 : "", g.r0 - k->r, g.c0 - k->c), *f2 = formula_shift(k->f2 ? k->f2 : "", g.r0 - k->r, g.c0 - k->c);
    valid_push(s, (Valid) {
      g, (uint8_t)k->type, (uint8_t)k->op, k->blank, k->nodrop, (uint8_t)(k->level > 3 ? 0 : k->level), f1, f2, k->t[0], k->t[1], k->t[2], k->t[3]
    });
    free(f1);
    free(f2);
  }
  for (int i = 0; i < q->npic; i++) {
    const cats_xls_pic *k = &q->pic[i];
    int iw, ih, c0 = (int)k->c0, r0 = (int)k->r0, c1 = (int)k->c1, r1 = (int)k->r1;
    const char *kd = image_kind(k->p, k->n, &iw, &ih);
    double px = col_x(s, c0) + (k->c0 - c0) * col_width(s, c0), py = row_y(s, r0) + (k->r0 - r0) * row_height(s, r0);
    double w = col_x(s, c1) + (k->c1 - c1) * col_width(s, c1) - px, h = row_y(s, r1) + (k->r1 - r1) * row_height(s, r1) - py;
    if (kd) pic_add(s, blob_new(k->p, k->n, kd), px, py, w > 1 && w < 1e5 ? w : iw, h > 1 && h < 1e5 ? h : ih);
    else lost(b, "some images");
  }
  s->gridlines = !q->nogrid;
  s->tab = q->tab;
  if (q->frozen) {
    s->frozen_r = q->frow < 200 ? q->frow : 0;
    s->frozen_c = q->fcol < 100 ? q->fcol : 0;
  }
  s->cur_r = s->anc_r = q->crow;
  s->cur_c = s->anc_c = q->ccol;
  PageSetup *p = &s->page;
  p->paper = q->paper ? q->paper : 1;                            /* none set: Letter, as the format says */
  p->scale = q->scale < 10 || q->scale > 400 ? 100 : q->scale;
  p->fit_w = q->fitw;
  p->fit_h = q->fith;
  p->fit = q->fit;
  p->landscape = q->landscape;
  p->grid = q->pgrid;
  p->heads = q->pheads;
  p->center = q->center;
  p->middle = q->middle;
  for (int i = 0; i < q->nbrk; i++) {
    int at = q->brk[i];
    if (at > 0 && at < MAX_ROWS) row_info(s, at, 1)->brk = 1;
    else if (at < 0 && -at < MAX_COLS) col_info(s, -at, 1)->brk = 1;
  }
  for (int i = 0; i < 4; i++) p->margin[i] = q->margin[i] >= 0 && q->margin[i] < 5 ? q->margin[i] : .7;
  if (q->protect) {
    s->prot.on = 1;
    s->prot.deny = PR_DEFAULT;
    if (q->password) snprintf(s->prot.hash, sizeof s->prot.hash, "%04X", (unsigned)q->password & 0xFFFF);
  }
}
static Book *xls_read(const void *data, size_t n, char *err, size_t errcap) {
  cats_xls x;
  int e = cats_xls_decode(data, n, &x);
  if (e != CATS_XLS_OK) {
    snprintf(err, errcap, "%s", e == CATS_XLS_ERR_OLD ? "Workbooks of Excel 95 and older are not supported." : e == CATS_XLS_ERR_DAMAGED ? "The workbook is damaged." :
             e == CATS_XLS_ERR_ENCRYPTED ? "Password-protected workbooks are not supported." : "This is not an Excel workbook, or it is protected with a password.");
    return NULL;
  }
  Book *b = book_new(0);
  Sheet **sh = xcalloc((size_t)x.nsheet, sizeof *sh);
  int *xf = xcalloc((size_t)x.nxf + 1, sizeof *xf), digit = 7;
  BaseFont base = base_font("Calibri", 11);
  for (int i = 0; i < x.nxf; i++) {
    Style st = xls_style(&x, &x.xf[i]);
    xf[i] = style_intern(b, &st);
  }
  if (x.nfont) {
    const char *name = x.font[0].name;
    base = base_font(name, x.font[0].size >= 20 ? (float)x.font[0].size / 20 : 11);
    digit = base.digit;
    b->font0 = (uint16_t)font_id(name);
    b->size0 = x.font[0].size >= 20 ? (float)x.font[0].size / 20 : 11;
    b->digit = (uint8_t)digit;
  }
  /* sheets first, so that formulas find each other; then the names, then the contents */
  for (int i = 0; i < x.nsheet; i++) if (!x.sheet[i].chart) {
      sh[i] = book_add_sheet(b, x.sheet[i].name, b->nsheet);
      sh[i]->hidden = x.sheet[i].state != 0;
    }
  for (int i = 0; i < x.nname; i++) {
    const cats_xls_name *q = &x.name[i];
    if (!q->f || q->builtin || !strncmp(q->name, "_xl", 3)) continue;
    if (!formula_check(q->f)) book_name_set(b, q->name, q->f);
  }
  for (int i = 0; i < x.nsheet; i++) if (sh[i]) {
      xls_sheet(&x, &x.sheet[i], sh[i], xf, digit);
      base_paper(sh[i], base);
    }
  for (int i = 0; i < x.nname; i++) {
    const cats_xls_name *q = &x.name[i];
    Sheet *s = q->sheet > 0 && q->sheet <= x.nsheet ? sh[q->sheet - 1] : NULL;
    if (!s || !q->f || !q->builtin) continue;
    Tok k;
    for (int at = 0; at = lex(q->f, at, &k), k.k != TK_END && k.k != TK_BAD;) if (k.k == TK_REF) {
        if (q->builtin == 6 && !s->page.has_area) {
          s->page.area = k.g;
          s->page.has_area = 1;
        }
        if (q->builtin == 7 && k.kind == 4) {
          s->page.rep0 = k.g.r0;
          s->page.rep1 = k.g.r1;
        }
        if (q->builtin == 13 && x.sheet[q->sheet - 1].filter) {
          s->filter = k.g;
          s->has_filter = 1;
        }
      }
  }
  static const char *const parts[] = { "charts", "shapes", "macros", "external links", "pivot tables (other programs will see them as plain cells)", "some conditional formats" };
  for (int i = 0; i < 6; i++) if (x.has >> i & 1) lost(b, parts[i]);
  int act = x.active >= 0 && x.active < x.nsheet && sh[x.active] ? x.active : 0;
  b->active = 0;
  for (int i = 0; i < b->nsheet; i++) if (b->sheets[i] == sh[act]) b->active = i;
  free(sh);
  free(xf);
  cats_xls_free(&x);
  if (!b->nsheet) {
    book_free(b);
    snprintf(err, errcap, "The workbook has no worksheets.");
    return NULL;
  }
  while (b->sheets[b->active]->hidden && b->active + 1 < b->nsheet) b->active++;
  if (b->sheets[b->active]->hidden) {
    b->active = 0;
    b->sheets[0]->hidden = 0;
  }
  book_dirty_all(b);
  return b;
}

Book *xlsx_read(const void *data, size_t n, char *err, size_t errcap) {
  if (n > 8 && !memcmp(data, "\xD0\xCF\x11\xE0", 4)) return xls_read(data, n, err, errcap);
  Rd R;
  char v[512], id[64], path[256] = "xl/workbook.xml";
  memset(&R, 0, sizeof R);
  R.base = base_font("Calibri", 11);
  R.digit = R.base.digit;
  if (!zip_open(&R.z, data, n)) {
    snprintf(err, errcap, "This is not an XLSX file.");
    return NULL;
  }
  Rels top = rels_read(&R.z, "");
  for (int i = 0; i < top.n; i++) if (strstr(top.r[i].target, "workbook")) snprintf(path, sizeof path, "%s", top.r[i].target);
  rels_free(&top);
  char *t = zip_get(&R.z, path, NULL);
  if (!t) {
    snprintf(err, errcap, "The workbook is damaged (%s is missing).", path);
    return NULL;
  }
  Rels rl = rels_read(&R.z, path);
  R.b = book_new(0);
  Book *b = R.b;
  theme_read(&R);
  for (int i = 0; i < rl.n; i++) {
    if (strstr(rl.r[i].target, "styles.xml")) styles_read(&R, rl.r[i].target);
    if (strstr(rl.r[i].target, "haredStrings")) strings_read(&R, rl.r[i].target);
  }
  /* sheets first, so that formulas find each other; then their contents */
  typedef struct {
    Sheet *s;
    char path[256];
  } SP;
  SP *sp = NULL;
  int nsp = 0, act = 0;
  Xml x = { t, 0, 0, 0, 0, 0, 0 };
  while (xml_next(&x)) {
    if (OPEN("workbookPr")) {
      R.d1904 = attr_bool(&x, "date1904", 0);
      if (attr(&x, "codeName", v, 64)) b->code = str_ref(v);
    }
    if (OPEN("workbookView")) act = (int)attr_num(&x, "activeTab", 0);
    if (OPEN("sheet") && b->nsheet < 1000) {
      attr(&x, "name", v, sizeof b->sheets[0]->name);
      attr(&x, "r:id", id, sizeof id);
      const char *p = rel_of(&rl, id);
      if (!p || !strstr(p, "sheet")) {
        lost(b, "chart sheets");
        continue;
      }
      Sheet *s = book_add_sheet(b, v, b->nsheet);
      attr(&x, "state", v, sizeof v);
      s->hidden = strstr(v, "idden") != NULL;
      sp = xrealloc(sp, sizeof(SP) * (size_t)(nsp + 1));
      sp[nsp].s = s;
      snprintf(sp[nsp++].path, 256, "%s", p);
    }
  }
  for (int i = 0; i < nsp; i++) {
    sheet_read(&R, sp[i].s, sp[i].path);
    base_paper(sp[i].s, R.base);
  }
  x = (Xml) {
    t, 0, 0, 0, 0, 0, 0
  };
  while (xml_next(&x)) if (OPEN("definedName") && attr(&x, "name", v, 64)) {
      int on = (int)attr_num(&x, "localSheetId", -1), own = !strncmp(v, "_xlnm.", 6);
      if (!xml_next(&x) || x.kind != 3) continue;
      Buf q = { 0 };
      xml_text(&q, x.tag, (size_t)x.ntag);
      char *f = formula_in(q.p ? q.p : "");
      if (own) {
        PageSetup *p = on >= 0 && on < nsp ? &sp[on].s->page : NULL;
        Tok k;
        for (int at = 0; p && (at = lex(f, at, &k)), p && k.k != TK_END && k.k != TK_BAD;) if (k.k == TK_REF) {
            if (!strcmp(v, "_xlnm.Print_Area") && !p->has_area) {
              p->area = k.g;
              p->has_area = 1;
            }
            if (!strcmp(v, "_xlnm.Print_Titles") && k.kind == 4) {
              p->rep0 = k.g.r0;
              p->rep1 = k.g.r1;
            }
          }
        free(f);
        free(q.p);
        continue;
      }
      if (!formula_check(f)) book_name_set(b, v, f);
      free(f);
      free(q.p);
    }
  for (int i = 0; i < rl.n; i++) {
    size_t m;
    if (strstr(rl.r[i].target, "customXml/item")) own_read(&R, rl.r[i].target);
    else if (strstr(rl.r[i].target, "vbaProject")) {
      char *d = zip_get(&R.z, rl.r[i].target, &m);
      if (d && !b->vba) b->vba = blob_new(d, m, "bin");
      free(d);
    }
  }
  static const char *const parts[][2] = { { "xl/slicers", "slicers" }, { "xl/timelines", "timelines" }, { "xl/externalLinks", "external links" } };
  for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) if (zip_has(&R.z, parts[i][0])) lost(b, parts[i][1]);
  if (R.nxf) b->normal = R.xf[0];
  for (int i = 0; i < R.nss; i++) free(R.ss[i]);
  free(R.srich);
  free(R.ss);
  free(R.xf);
  free(R.dxf);
  free(sp);
  rels_free(&rl);
  free(t);
  if (!b->nsheet) {
    book_free(b);
    snprintf(err, errcap, "The workbook has no worksheets.");
    return NULL;
  }
  b->active = act >= 0 && act < b->nsheet ? act : 0;
  while (b->sheets[b->active]->hidden && b->active + 1 < b->nsheet) b->active++;
  if (b->sheets[b->active]->hidden) {
    b->active = 0;
    b->sheets[0]->hidden = 0;
  }
  book_dirty_all(b);
  return b;
}

/* ==== files: XLSX writer ============================================ */
static void esc(Buf *o, const char *s) {
  for (;;) {
    const char *p = s;
    while ((unsigned char)*p >= 32 ? *p != '&' && *p != '<' && *p != '>' && *p != '"' : *p == '\t') p++;
    buf_add(o, s, (size_t)(p - s));
    if (!*p) return;
    buf_str(o, *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : *p == '"' ? "&quot;" : *p == '\n' ? "&#10;" : "");
    s = p + 1;
  }
}
/* functions newer than the original file format carry a prefix in the file */
static const char *fn_prefix(const char *f, int n) {
  static const char *const k[] = { "CONCAT", "TEXTJOIN", "IFS", "SWITCH", "MAXIFS", "MINIFS", "XLOOKUP", "XMATCH", "LET", "LAMBDA", "MAP", "REDUCE", "SCAN", "BYROW", "BYCOL", "MAKEARRAY", "SORTBY", "UNIQUE", "SEQUENCE", "RANDARRAY", "TAKE", "DROP", "CHOOSEROWS", "CHOOSECOLS", "VSTACK", "HSTACK", "TOCOL", "TOROW", "WRAPROWS", "WRAPCOLS", "EXPAND", "TEXTBEFORE", "TEXTAFTER", "TEXTSPLIT", "IFNA", "XOR", "GAMMA", "BITAND", "BITOR", "BITXOR", "BASE", "DECIMAL", "UNICHAR", "UNICODE", "NUMBERVALUE", "ENCODEURL", "DAYS", "ISOWEEKNUM", "RRI", "FORMULATEXT", "ISFORMULA", "SHEET", "SHEETS" };
  if ((n == 6 && !strncasecmp(f, "FILTER", 6)) || (n == 4 && !strncasecmp(f, "SORT", 4))) return "_xlfn._xlws.";
  for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if ((int)strlen(k[i]) == n && !strncasecmp(k[i], f, (size_t)n)) return "_xlfn.";
  return memchr(f, '.', (size_t)n) && strncasecmp(f, "ERROR.", 6) ? "_xlfn." : "";
}
static int fn_len(const char *s, const Tok *t) {
  int n = t->len;
  while (n && (s[t->pos + n - 1] == '(' || s[t->pos + n - 1] == ' ')) n--;
  return n;
}
/* *dyn: the formula works on arrays, so Excel must not reduce it to one cell */
static const Sheet *g_out_s;
static int g_out_r = -1, g_out_c;      /* the cell being written, for [@Column] */
static void table_out(Buf *o, const char *s, size_t n) {
  const char *br = memchr(s, '[', n);
  const Table *t = br == s && g_out_s && g_out_r >= 0 ? table_at(g_out_s, g_out_r, g_out_c) : NULL;
  if (t) buf_str(o, t->name);
  buf_add(o, s, (size_t)(br - s));
  n -= (size_t)(br - s);
  if (br[1] != '@') {
    buf_add(o, br, n);
    return;
  }
  buf_str(o, "[[#This Row]");
  if (n > 3) {
    buf_str(o, ",");
    if (br[2] != '[') buf_str(o, "[");
    buf_add(o, br + 2, n - 3);
    if (br[2] != '[') buf_str(o, "]");
  }
  buf_str(o, "]");
}
static char *formula_out(const char *f, int *dyn) {
  static const char *const arrfn[] = { "FILTER", "SORT", "SORTBY", "UNIQUE", "SEQUENCE", "RANDARRAY", "TAKE", "DROP", "CHOOSEROWS", "CHOOSECOLS", "VSTACK", "HSTACK", "TOCOL", "TOROW", "WRAPROWS", "WRAPCOLS", "EXPAND", "TEXTSPLIT", "MAP", "SCAN", "BYROW", "BYCOL", "MAKEARRAY", "LAMBDA", "REDUCE", "LET", "TRANSPOSE", "MMULT", "MINVERSE", "FREQUENCY", "XLOOKUP" };
  Tok t;
  Buf o = { 0 };
  struct {
    int kind, arg;
  } st[64];
  struct {
    const char *p;
    int n;
  } par[64];
  int depth = 0, np = 0, kind = 0, prev_op = 0;
  if (dyn) *dyn = 0;
  /* first pass: the names LET and LAMBDA introduce */
  for (int at = 0; (at = lex(f, at, &t)), t.k != TK_END && t.k != TK_BAD;) {
    int n = fn_len(f, &t);
    if (t.k == TK_FUNC) kind = n == 3 && !strncasecmp(f + t.pos, "LET", 3) ? 1 : n == 6 && !strncasecmp(f + t.pos, "LAMBDA", 6) ? 2 : 0;
    if (t.k == TK_LP && depth < 64) {
      st[depth].kind = kind;
      st[depth++].arg = 0;
      kind = 0;
    }
    if (t.k == TK_RP && depth) depth--;
    if (t.k == TK_COMMA && depth) st[depth - 1].arg++;
    if (t.k == TK_NAME && depth && np < 64 && (st[depth - 1].kind == 2 || (st[depth - 1].kind == 1 && !(st[depth - 1].arg & 1)))) {
      Tok q;
      int a2 = lex(f, at, &q);
      while (q.k == TK_SPACE) a2 = lex(f, a2, &q);
      if (q.k == TK_COMMA) {
        par[np].p = f + t.pos;
        par[np++].n = t.len;
      }
    }
  }
  buf_str(&o, "");
  int last = 0;
  for (int at = 0; (at = lex(f, at, &t)), t.k != TK_END && t.k != TK_BAD;) {
    buf_add(&o, f + last, (size_t)(t.pos - last));
    last = t.pos + t.len;
    int n = t.k == TK_FUNC ? fn_len(f, &t) : t.len, hit = 0;
    if (t.k == TK_NAME || t.k == TK_FUNC) for (int i = 0; i < np && !hit; i++) hit = par[i].n == n && !strncasecmp(par[i].p, f + t.pos, (size_t)n);
    if (hit) buf_str(&o, "_xlpm.");
    else if (t.k == TK_FUNC) {
      buf_str(&o, fn_prefix(f + t.pos, n));
      if (dyn) for (size_t i = 0; i < sizeof arrfn / sizeof arrfn[0]; i++) if ((int)strlen(arrfn[i]) == n && !strncasecmp(arrfn[i], f + t.pos, (size_t)n)) *dyn = 1;
    }
    if (t.k == TK_REF && t.hash) {
      buf_fmt(&o, "_xlfn.ANCHORARRAY(%.*s)", t.len - 1, f + t.pos);
      if (dyn) *dyn = 1;
    }
    else if (t.k == TK_TABLE) table_out(&o, f + t.pos, (size_t)t.len);
    else buf_add(&o, f + t.pos, (size_t)t.len);
    if (dyn && (t.k == TK_REF || t.k == TK_RB)) {        /* a range next to an operator is an array calculation */
      Tok q;
      int a2 = lex(f, at, &q);
      while (q.k == TK_SPACE) a2 = lex(f, a2, &q);
      if (t.k == TK_RB || t.kind > 1) if (prev_op || q.k == TK_OP || (last == (int)strlen(f) && !depth && t.pos == 0)) *dyn = 1;
    }
    if (t.k != TK_SPACE) prev_op = t.k == TK_OP;
  }
  buf_str(&o, f + last);
  return o.p;
}
#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_M "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define NS_R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define CT "application/vnd.openxmlformats-officedocument."
static void dxf_color(Buf *o, const char *tag, uint32_t c) {
  buf_fmt(o, "<%s rgb=\"FF%06X\"/>", tag, c);
}
/* Pixels of a digit in the first font that is written: the unit of column widths. */
static int base_digit(const Book *b) {
  return b->font0 && b->digit ? b->digit : 7;
}
static void styles_write(ZOut *z, const Book *b) {
  static const char *const ha[] = { "general", "left", "center", "right", "distributed" }, *const va[] = { "bottom", "center", "top" };
  Buf o = { 0 }, fo = { 0 }, fi = { 0 }, bo = { 0 }, xf = { 0 }, nf = { 0 };
  int nnf = 0;
  const Style *f = &b->styles[b->normal > 0 && b->normal < b->nstyle ? b->normal : 0];     /* stays the first format of the file */
  for (int i = 0; i < b->nstyle; i++) {
    const Style *s = &b->styles[i];
    int id = 0;
    if (*s->fmt) {
      for (int k = 1; k < 50 && !id; k++) if (g_builtin[k] && k != 14 && k != 22 && (k < 37 || k > 40) && !strcmp(g_builtin[k], s->fmt)) id = k;
      for (int k = 0; k < i && !id; k++) if (!strcmp(b->styles[k].fmt, s->fmt)) id = 164 + k;
      if (!id) {
        id = 164 + i;
        nnf++;
        buf_fmt(&nf, "<numFmt numFmtId=\"%d\" formatCode=\"", id);
        esc(&nf, s->fmt);
        buf_str(&nf, "\"/>");
      }
    }
    buf_fmt(&fo, "<font>%s%s%s%s<sz val=\"%g\"/>", s->bold ? "<b/>" : "", s->italic ? "<i/>" : "", s->strike ? "<strike/>" : "", s->underline ? "<u/>" : "", (i ? s : f)->size);
    if (s->color != NO_COLOR) dxf_color(&fo, "color", s->color);
    else buf_str(&fo, "<color theme=\"1\"/>");
    int fn = s->font ? s->font : i ? 0 : f->font ? f->font : b->font0;
    if (fn) {
      buf_str(&fo, "<name val=\"");
      esc(&fo, font_name(fn));
      buf_str(&fo, "\"/></font>");
    } else buf_str(&fo, "<name val=\"Calibri\"/><family val=\"2\"/></font>");
    if (s->fill != NO_COLOR) {
      buf_str(&fi, "<fill><patternFill patternType=\"solid\">");
      dxf_color(&fi, "fgColor", s->fill);
      buf_str(&fi, "<bgColor indexed=\"64\"/></patternFill></fill>");
    }
    else buf_str(&fi, "<fill><patternFill patternType=\"none\"/></fill>");
    buf_fmt(&bo, "<border%s%s>", s->diag & 1 ? " diagonalUp=\"1\"" : "", s->diag & 2 ? " diagonalDown=\"1\"" : "");
    static const char *const side[] = { "left", "right", "top", "bottom" };
    for (int k = 0; k < 4; k++) {
      if (!s->border[k]) {
        buf_fmt(&bo, "<%s/>", side[k]);
        continue;
      }
      buf_fmt(&bo, "<%s style=\"%s\">", side[k], g_border_names[s->border[k] % BS_COUNT]);
      dxf_color(&bo, "color", s->bcolor[k] & 0xFFFFFF);
      buf_fmt(&bo, "</%s>", side[k]);
    }
    if (s->diag) {
      buf_fmt(&bo, "<diagonal style=\"%s\">", g_border_names[(s->diag >> 2) % BS_COUNT]);
      dxf_color(&bo, "color", s->dcolor & 0xFFFFFF);
      buf_str(&bo, "</diagonal></border>");
    }
    else buf_str(&bo, "<diagonal/></border>");
    buf_fmt(&xf, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\" applyAlignment=\"1\" applyProtection=\"1\"><alignment horizontal=\"%s\" vertical=\"%s\"%s", id, i + 1, i + 2, i, ha[s->halign % 5], va[s->valign % 3], s->wrap ? " wrapText=\"1\"" : "");
    if (s->indent) buf_fmt(&xf, " indent=\"%d\"", s->indent);
    if (s->shrink) buf_str(&xf, " shrinkToFit=\"1\"");
    if (s->rot) buf_fmt(&xf, " textRotation=\"%d\"", s->rot);
    buf_str(&xf, "/>");
    if (s->unlocked || s->conceal) buf_fmt(&xf, "<protection locked=\"%d\" hidden=\"%d\"/>", !s->unlocked, s->conceal);
    buf_str(&xf, "</xf>");
  }
  buf_str(&o, HEAD "<styleSheet xmlns=\"" NS_M "\">");
  if (nnf) {
    buf_fmt(&o, "<numFmts count=\"%d\">", nnf);
    buf_add(&o, nf.p, nf.n);
    buf_str(&o, "</numFmts>");
  }
  buf_fmt(&o, "<fonts count=\"%d\"><font><sz val=\"%g\"/><color theme=\"1\"/><name val=\"", b->nstyle + 1, b->font0 ? b->size0 : 11);
  esc(&o, b->font0 ? font_name(b->font0) : "Calibri");                 /* the columns are measured with this one */
  buf_str(&o, "\"/></font>");
  buf_add(&o, fo.p, fo.n);
  buf_fmt(&o, "</fonts><fills count=\"%d\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>", b->nstyle + 2);
  buf_add(&o, fi.p, fi.n);
  buf_fmt(&o, "</fills><borders count=\"%d\">", b->nstyle);
  buf_add(&o, bo.p, bo.n);
  buf_fmt(&o, "</borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"%d\">", b->nstyle);
  buf_add(&o, xf.p, xf.n);
  buf_str(&o, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>");
  int nd = 0;
  Buf d = { 0 };
  for (int i = 0; i < b->nsheet; i++) for (int k = 0; k < b->sheets[i]->ncond; k++) {
      const CondRule *c = &b->sheets[i]->conds[k];
      nd++;
      buf_str(&d, "<dxf>");
      if (c->color != NO_COLOR) {
        buf_str(&d, "<font>");
        dxf_color(&d, "color", c->color & 0xFFFFFF);
        buf_str(&d, "</font>");
      }
      if (c->fill != NO_COLOR) {
        buf_str(&d, "<fill><patternFill>");
        dxf_color(&d, "bgColor", c->fill & 0xFFFFFF);
        buf_str(&d, "</patternFill></fill>");
      }
      buf_str(&d, "</dxf>");
    }
  buf_fmt(&o, "<dxfs count=\"%d\">", nd);
  if (d.n) buf_add(&o, d.p, d.n);
  buf_str(&o, "</dxfs></styleSheet>");
  zip_add(z, "xl/styles.xml", &o);
  free(fo.p);
  free(fi.p);
  free(bo.p);
  free(xf.p);
  free(nf.p);
  free(d.p);
}
static void chart_write(ZOut *z, const Chart *c, int id) {
  static const uint32_t pal[] = { 0x1F7A43, 0xE08A2C, 0x3B7DD8, 0xC2473F, 0x8A5FBF, 0x2AA5A0, 0xD9B32E, 0x7A8794 };
  Buf o = { 0 };
  char name[64];
  int pie = c->type == CH_PIE || c->type == CH_DOUGHNUT, sc = c->type == CH_SCATTER, bar = c->type == CH_COLUMN || c->type == CH_BAR || c->type == CH_STACKED;
  const char *el = bar ? "barChart" : c->type == CH_LINE ? "lineChart" : c->type == CH_AREA ? "areaChart" : c->type == CH_PIE ? "pieChart" : sc ? "scatterChart" : "doughnutChart";
  buf_str(&o, HEAD "<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"" NS_R "\"><c:roundedCorners val=\"0\"/><c:chart>");
  if (*c->title) {
    buf_str(&o, "<c:title><c:tx><c:rich><a:bodyPr/><a:p><a:r><a:rPr lang=\"en-US\" sz=\"1400\"/><a:t>");
    esc(&o, c->title);
    buf_str(&o, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
  }
  buf_fmt(&o, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/><c:%s>", !*c->title, el);
  if (bar) buf_fmt(&o, "<c:barDir val=\"%s\"/><c:grouping val=\"%s\"/>", c->type == CH_BAR ? "bar" : "col", c->type == CH_STACKED ? "stacked" : "clustered");
  else if (c->type == CH_LINE || c->type == CH_AREA) buf_str(&o, "<c:grouping val=\"standard\"/>");
  else if (sc) buf_str(&o, "<c:scatterStyle val=\"lineMarker\"/>");
  buf_fmt(&o, "<c:varyColors val=\"%d\"/>", pie);
  for (int i = 0; i < c->nser; i++) {
    const Series *e = &c->ser[i];
    uint32_t col = pal[i % 8];
    buf_fmt(&o, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", i, i);
    if (e->name[0] == '=') {
      buf_str(&o, "<c:tx><c:strRef><c:f>");
      esc(&o, e->name + 1);
      buf_str(&o, "</c:f></c:strRef></c:tx>");
    }
    else if (e->name[0]) {
      buf_str(&o, "<c:tx><c:v>");
      esc(&o, e->name);
      buf_str(&o, "</c:v></c:tx>");
    }
    if (c->type == CH_LINE) buf_fmt(&o, "<c:spPr><a:ln w=\"28575\"><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></a:ln></c:spPr><c:marker><c:symbol val=\"none\"/></c:marker>", col);
    else if (sc) buf_str(&o, "<c:spPr><a:ln w=\"19050\"><a:noFill/></a:ln></c:spPr>");
    else if (!pie) buf_fmt(&o, "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill></c:spPr>", col);
    if (bar) buf_str(&o, "<c:invertIfNegative val=\"0\"/>");
    if (e->cat[0]) {
      buf_str(&o, sc ? "<c:xVal><c:numRef><c:f>" : "<c:cat><c:strRef><c:f>");
      esc(&o, e->cat);
      buf_str(&o, sc ? "</c:f></c:numRef></c:xVal>" : "</c:f></c:strRef></c:cat>");
    }
    buf_str(&o, sc ? "<c:yVal><c:numRef><c:f>" : "<c:val><c:numRef><c:f>");
    esc(&o, e->val);
    buf_str(&o, sc ? "</c:f></c:numRef></c:yVal>" : "</c:f></c:numRef></c:val>");
    if (c->type == CH_LINE || sc) buf_str(&o, "<c:smooth val=\"0\"/>");
    buf_str(&o, "</c:ser>");
  }
  if (bar) buf_fmt(&o, "<c:gapWidth val=\"60\"/>%s", c->type == CH_STACKED ? "<c:overlap val=\"100\"/>" : "");
  if (c->type == CH_LINE) buf_str(&o, "<c:marker val=\"1\"/>");
  if (pie) buf_str(&o, "<c:firstSliceAng val=\"0\"/>");
  if (c->type == CH_DOUGHNUT) buf_str(&o, "<c:holeSize val=\"58\"/>");
  if (!pie) buf_str(&o, "<c:axId val=\"111\"/><c:axId val=\"222\"/>");
  buf_fmt(&o, "</c:%s>", el);
  if (!pie) {
    int hz = c->type == CH_BAR;
    buf_fmt(&o, "<c:%s><c:axId val=\"111\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/><c:numFmt formatCode=\"General\" sourceLinked=\"1\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/><c:crossAx val=\"222\"/><c:crosses val=\"autoZero\"/></c:%s>", sc ? "valAx" : "catAx", hz ? "l" : "b", sc ? "valAx" : "catAx");
    buf_fmt(&o, "<c:valAx><c:axId val=\"222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/><c:majorGridlines><c:spPr><a:ln w=\"9525\"><a:solidFill><a:srgbClr val=\"D9D9D9\"/></a:solidFill></a:ln></c:spPr></c:majorGridlines><c:numFmt formatCode=\"General\" sourceLinked=\"1\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/><c:crossAx val=\"111\"/><c:crosses val=\"autoZero\"/></c:valAx>", hz ? "b" : "l");
  }
  buf_str(&o, "</c:plotArea>");
  if (c->legend) buf_fmt(&o, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/></c:legend>", pie ? "r" : "b");
  buf_str(&o, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart></c:chartSpace>");
  snprintf(name, sizeof name, "xl/charts/chart%d.xml", id);
  zip_add(z, name, &o);
}
static void range_attr(char *o, size_t cap, Range g) {
  const uint8_t rel[4] = { 0 };
  ref_text(o, cap, g, rel, g.r0 == g.r1 && g.c0 == g.c1 ? 1 : 2);
}
/* shared strings while writing: text -> number, by address since equal texts are one */
typedef struct {
  const char **key;
  int *id;
  int n, cap;
  const char **list;
  size_t uses;
} SST;
static int sst_id(SST *t, const char *p) {
  if (t->n * 2 >= t->cap) {
    int c = t->cap ? t->cap * 2 : 1024;
    t->key = xrealloc(t->key, sizeof(char *) * (size_t)c);
    t->id = xrealloc(t->id, sizeof(int) * (size_t)c);
    t->list = xrealloc(t->list, sizeof(char *) * (size_t)c);
    memset(t->key, 0, sizeof(char *) * (size_t)c);
    t->cap = c;
    for (int i = 0; i < t->n; i++) {
      size_t k = ((uintptr_t)t->list[i] >> 4) * 0x9E3779B1u & (size_t)(c - 1);
      while (t->key[k]) k = (k + 1) & (size_t)(c - 1);
      t->key[k] = t->list[i];
      t->id[k] = i;
    }
  }
  size_t k = ((uintptr_t)p >> 4) * 0x9E3779B1u & (size_t)(t->cap - 1);
  t->uses++;
  while (t->key[k] && t->key[k] != p) k = (k + 1) & (size_t)(t->cap - 1);
  if (!t->key[k]) {
    t->key[k] = p;
    t->id[k] = t->n;
    t->list[t->n++] = p;
  }
  return t->id[k];
}
static void buf_int(Buf *b, unsigned v) {
  char t[12];
  int n = 12;
  do t[--n] = (char)('0' + v % 10);
  while (v /= 10);
  buf_add(b, t + n, (size_t)(12 - n));
}
#define LIT(b, s) buf_add(b, s, sizeof(s) - 1)
static void num_out(Buf *o, double d) {
  char t[40], q[40];
  if (d == floor(d) && fabs(d) < 1e9) {
    if (d < 0) LIT(o, "-");
    buf_int(o, (unsigned)fabs(d));
    return;
  }
  if (fabs(d) >= 1e-3) {                                     /* few decimals: k / 10^n is rounded right, so its digits are the shortest when it gives d again */
    double p = 10;
    for (int n = 1; n <= 6; n++, p *= 10) if (rint(d * p) / p == d) {
        if (buf_fixed(o, d, n)) return;
        break;
      }
  }
  snprintf(t, sizeof t, "%.15g", d);
  if (strtod(t, NULL) != d) {
    snprintf(q, sizeof q, "%.17g", d);
    buf_str(o, q);
  }
  else buf_str(o, t);
}
static void filter_write(Buf *o, const Sheet *s) {
  char t[64];
  Range g = s->filter;
  range_attr(t, sizeof t, g);
  buf_fmt(o, "<autoFilter ref=\"%s\">", t);
  for (int i = 0; i < s->nfcol; i++) {
    const FilterCol *fc = &s->fcols[i];
    char q[1024], **seen = NULL;
    int ns = 0, blank = 0;
    if (!fc->n) continue;
    for (int r = s->filter.r0 + 1; r <= s->filter.r1 && r <= s->maxr; r++) {
      cell_display(s, r, fc->col, q, sizeof q, NULL);
      int skip = 0;
      for (int j = 0; j < fc->n && !skip; j++) skip = !strcmp(fc->hide[j], q);
      for (int j = 0; j < ns && !skip; j++) skip = !strcmp(seen[j], q);
      if (skip) continue;
      if (!*q) {
        blank = 1;
        continue;
      }
      seen = xrealloc(seen, sizeof(char *) * (size_t)(ns + 1));
      seen[ns++] = xstrdup(q);
    }
    buf_fmt(o, "<filterColumn colId=\"%d\"><filters%s>", fc->col - s->filter.c0, blank ? " blank=\"1\"" : "");
    for (int j = 0; j < ns; j++) {
      buf_str(o, "<filter val=\"");
      esc(o, seen[j]);
      buf_str(o, "\"/>");
      free(seen[j]);
    }
    free(seen);
    buf_str(o, "</filters></filterColumn>");
  }
  buf_str(o, "</autoFilter>");
}
static const Table *filter_table(const Sheet *s) {       /* the table the filter belongs to */
  for (int i = 0; i < s->ntable && s->has_filter; i++) {
    Range g = s->tables[i].g;
    if (s->filter.r0 == g.r0 && s->filter.c0 == g.c0 && s->filter.c1 == g.c1 && s->tables[i].header) return &s->tables[i];
  }
  return NULL;
}
static void attr_out(Buf *o, const char *name, const char *v) {
  if (*v) {
    buf_fmt(o, " %s=\"", name);
    esc(o, v);
    buf_str(o, "\"");
  }
}
static void valids_write(Buf *o, const Sheet *s) {
  static const char *const ty[] = { "none", "whole", "decimal", "list", "date", "time", "textLength", "custom" };
  static const char *const op[] = { "between", "notBetween", "equal", "notEqual", "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual" };
  char t[64];
  if (!s->nvalid) return;
  buf_fmt(o, "<dataValidations count=\"%d\">", s->nvalid);
  for (int i = 0; i < s->nvalid; i++) {
    const Valid *v = &s->valids[i];
    buf_fmt(o, "<dataValidation type=\"%s\"%s operator=\"%s\" allowBlank=\"%d\"%s showInputMessage=\"1\" showErrorMessage=\"1\"", ty[v->type], v->level == 1 ? " errorStyle=\"warning\"" : v->level == 2 ? " errorStyle=\"information\"" : "", op[v->op], v->blank, v->nodrop ? " showDropDown=\"1\"" : "");
    attr_out(o, "errorTitle", v->title);
    attr_out(o, "error", v->error);
    attr_out(o, "promptTitle", v->ptitle);
    attr_out(o, "prompt", v->prompt);
    range_attr(t, sizeof t, v->g);
    buf_fmt(o, " sqref=\"%s\">", t);
    for (int k = 0; k < 2; k++) {
      const char *f = k ? v->f2 : v->f1;
      Val d;
      char fm[64];
      if (!*f) continue;
      buf_fmt(o, "<formula%d>", k + 1);
      if (*f != '"' && parse_input(f, &d, fm) && d.t == T_NUM) num_out(o, d.u.n);
      else {
        char *q = formula_out(f, NULL);
        esc(o, q);
        free(q);
      }
      buf_fmt(o, "</formula%d>", k + 1);
    }
    buf_str(o, "</dataValidation>");
  }
  buf_str(o, "</dataValidations>");
}
static void runs_write(Buf *o, const Rich *k) {
  int len = (int)strlen(k->text);
  buf_str(o, "<is>");
  for (int i = k->n && k->run[0].at > 0 ? -1 : 0; i < k->n; i++) {
    const Run *r = i < 0 ? NULL : &k->run[i];
    int a = r ? r->at : 0, e = i + 1 < k->n ? k->run[i + 1].at : len;
    if (e <= a) continue;
    buf_str(o, "<r>");
    if (r && r->size > 0) {
      buf_fmt(o, "<rPr>%s%s%s%s%s<sz val=\"%g\"/>", r->bold ? "<b/>" : "", r->italic ? "<i/>" : "", r->strike ? "<strike/>" : "", r->underline ? "<u/>" : "", r->raise ? r->raise == 1 ? "<vertAlign val=\"superscript\"/>" : "<vertAlign val=\"subscript\"/>" : "", r->size);
      if (r->color != NO_COLOR) dxf_color(o, "color", r->color);
      buf_str(o, "<rFont val=\"");
      esc(o, r->font ? font_name(r->font) : "Calibri");
      buf_str(o, "\"/></rPr>");
    }
    buf_str(o, "<t xml:space=\"preserve\">");
    char *q = xmalloc((size_t)(e - a) + 1);
    memcpy(q, k->text + a, (size_t)(e - a));
    q[e - a] = 0;
    esc(o, q);
    free(q);
    buf_str(o, "</t></r>");
  }
  buf_str(o, "</is>");
}
static void page_write(Buf *o, const Sheet *s) {
  const PageSetup *p = &s->page;
  if (p->grid || p->heads || p->center || p->middle) buf_fmt(o, "<printOptions%s%s%s%s/>", p->center ? " horizontalCentered=\"1\"" : "", p->middle ? " verticalCentered=\"1\"" : "", p->heads ? " headings=\"1\"" : "", p->grid ? " gridLines=\"1\"" : "");
  buf_fmt(o, "<pageMargins left=\"%g\" right=\"%g\" top=\"%g\" bottom=\"%g\" header=\"%g\" footer=\"%g\"/>", p->margin[0], p->margin[1], p->margin[2], p->margin[3], p->edge[0], p->edge[1]);
  buf_fmt(o, "<pageSetup paperSize=\"%d\"", p->paper);
  if (p->fit) buf_fmt(o, " fitToWidth=\"%d\" fitToHeight=\"%d\"", p->fit_w, p->fit_h);
  else if (p->scale != 100) buf_fmt(o, " scale=\"%d\"", p->scale);
  buf_fmt(o, " orientation=\"%s\"/>", p->landscape ? "landscape" : "portrait");
  if (p->hf[0] || p->hf[1]) {
    buf_str(o, "<headerFooter>");
    for (int k = 0; k < 2; k++) if (p->hf[k]) {
        buf_str(o, k ? "<oddFooter>" : "<oddHeader>");
        esc(o, p->hf[k]);
        buf_str(o, k ? "</oddFooter>" : "</oddHeader>");
      }
    buf_str(o, "</headerFooter>");
  }
  for (int k = 0; k < 2; k++) {                                  /* manual page breaks */
    int n = 0, m = k ? s->ncols : s->nrows;
    for (int i = 1; i < m; i++) n += k ? s->cols[i].brk : s->rows[i].brk;
    if (!n) continue;
    buf_fmt(o, "<%s count=\"%d\" manualBreakCount=\"%d\">", k ? "colBreaks" : "rowBreaks", n, n);
    for (int i = 1; i < m; i++) if (k ? s->cols[i].brk : s->rows[i].brk) buf_fmt(o, "<brk id=\"%d\" max=\"%d\" man=\"1\"/>", i, k ? MAX_ROWS - 1 : MAX_COLS - 1);
    buf_fmt(o, "</%s>", k ? "colBreaks" : "rowBreaks");
  }
}
static void notes_write(ZOut *z, const Sheet *s, int idx) {
  Buf o = { 0 }, v = { 0 };
  char t[64];
  const char **au = xmalloc(sizeof(char *) * (size_t)s->nnote);
  int na = 0, *id = xmalloc(sizeof(int) * (size_t)s->nnote);
  for (int i = 0; i < s->nnote; i++) {
    int k = 0;
    while (k < na && au[k] != s->notes[i].author) k++;
    if (k == na) au[na++] = s->notes[i].author;
    id[i] = k;
  }
  buf_str(&o, HEAD "<comments xmlns=\"" NS_M "\"><authors>");
  for (int i = 0; i < na; i++) {
    buf_str(&o, "<author>");
    esc(&o, au[i]);
    buf_str(&o, "</author>");
  }
  buf_str(&o, "</authors><commentList>");
  buf_fmt(&v, "<xml xmlns:v=\"urn:schemas-microsoft-com:vml\" xmlns:o=\"urn:schemas-microsoft-com:office:office\" xmlns:x=\"urn:schemas-microsoft-com:office:excel\"><o:shapelayout v:ext=\"edit\"><o:idmap v:ext=\"edit\" data=\"%d\"/></o:shapelayout><v:shapetype id=\"_x0000_t202\" coordsize=\"21600,21600\" o:spt=\"202\" path=\"m,l,21600r21600,l21600,xe\"><v:stroke joinstyle=\"miter\"/><v:path gradientshapeok=\"t\" o:connecttype=\"rect\"/></v:shapetype>", idx);
  for (int i = 0; i < s->nnote; i++) {
    const Note *n = &s->notes[i];
    range_attr(t, sizeof t, mk_range(n->r, n->c, n->r, n->c));
    buf_fmt(&o, "<comment ref=\"%s\" authorId=\"%d\"><text><r><t xml:space=\"preserve\">", t, id[i]);
    esc(&o, n->text);
    buf_str(&o, "</t></r></text></comment>");
    buf_fmt(&v, "<v:shape id=\"_x0000_s%d\" type=\"#_x0000_t202\" style=\"position:absolute;margin-left:60pt;margin-top:2pt;width:120pt;height:60pt;z-index:%d;visibility:hidden\" fillcolor=\"#ffffe1\" o:insetmode=\"auto\"><v:fill color2=\"#ffffe1\"/><v:shadow on=\"t\" color=\"black\" obscured=\"t\"/><v:path o:connecttype=\"none\"/><v:textbox style=\"mso-direction-alt:auto\"><div style=\"text-align:left\"></div></v:textbox><x:ClientData ObjectType=\"Note\"><x:MoveWithCells/><x:SizeWithCells/><x:Anchor>%d, 15, %d, 2, %d, 15, %d, 4</x:Anchor><x:AutoFill>False</x:AutoFill><x:Row>%d</x:Row><x:Column>%d</x:Column></x:ClientData></v:shape>",
            idx * 1024 + 1 + i, i + 1, n->c + 1, n->r ? n->r - 1 : 0, n->c + 3, n->r + 3, n->r, n->c);
  }
  buf_str(&o, "</commentList></comments>");
  buf_str(&v, "</xml>");
  snprintf(t, sizeof t, "xl/comments%d.xml", idx);
  zip_add(z, t, &o);
  snprintf(t, sizeof t, "xl/drawings/vmlDrawing%d.vml", idx);
  zip_add(z, t, &v);
  free(au);
  free(id);
}
static void table_write(ZOut *z, const Sheet *s, const Table *t, int id) {
  Buf o = { 0 };
  char q[256], a[64];
  range_attr(a, sizeof a, t->g);
  buf_fmt(&o, HEAD "<table xmlns=\"" NS_M "\" id=\"%d\" name=\"%s\" displayName=\"%s\" ref=\"%s\"%s totalsRow%s=\"%d\">", id, t->name, t->name, a, t->header ? "" : " headerRowCount=\"0\"", t->totals ? "Count" : "Shown", t->totals);
  if (filter_table(s) == t) filter_write(&o, s);
  buf_fmt(&o, "<tableColumns count=\"%d\">", t->g.c1 - t->g.c0 + 1);
  for (int c = t->g.c0; c <= t->g.c1; c++) {
    table_col_name(s, t, c, q, sizeof q);
    buf_fmt(&o, "<tableColumn id=\"%d\" name=\"", c - t->g.c0 + 1);
    for (char *p = q, *e; ; p = e + 1) {
      e = strchr(p, '\n');
      if (e) *e = 0;
      esc(&o, p);
      if (!e) break;
      buf_str(&o, "_x000a_");
    }
    buf_str(&o, "\"/>");
  }
  buf_fmt(&o, "</tableColumns><tableStyleInfo name=\"%s\" showFirstColumn=\"0\" showLastColumn=\"0\" showRowStripes=\"%d\" showColumnStripes=\"0\"/></table>", *t->style ? t->style : "TableStyleMedium2", t->banded);
  snprintf(a, sizeof a, "xl/tables/table%d.xml", id);
  zip_add(z, a, &o);
}
typedef struct {
  int dxf, chart, meta, table, image;
  SST sst;
  const Blob **img;
} Wr;
static int image_id(ZOut *z, Wr *w, const Blob *b) {      /* the same picture is stored once */
  char t[64];
  for (int i = 0; i < w->image; i++) if (w->img[i] == b) return i + 1;
  w->img = xrealloc(w->img, sizeof(Blob *) * (size_t)(w->image + 1));
  w->img[w->image++] = b;
  Buf o = { 0 };
  buf_add(&o, b->p, b->n);
  snprintf(t, sizeof t, "xl/media/image%d.%s", w->image, b->ext);
  zip_add(z, t, &o);
  return w->image;
}
static void sheet_write(ZOut *z, const Sheet *s, int idx, Wr *w) {
  Buf o = { 0 };
  char t[256];
  buf_str(&o, HEAD "<worksheet xmlns=\"" NS_M "\" xmlns:r=\"" NS_R "\">");
  if (s->tab != NO_COLOR || s->page.fit || s->code) {
    buf_str(&o, "<sheetPr");
    if (s->code) attr_out(&o, "codeName", s->code);
    buf_str(&o, ">");
    if (s->tab != NO_COLOR) dxf_color(&o, "tabColor", s->tab & 0xFFFFFF);
    if (s->page.fit) buf_str(&o, "<pageSetUpPr fitToPage=\"1\"/>");
    buf_str(&o, "</sheetPr>");
  }
  buf_fmt(&o, "<sheetViews><sheetView%s%s workbookViewId=\"0\">", s->gridlines ? "" : " showGridLines=\"0\"", s->b->sheets[s->b->active] == s ? " tabSelected=\"1\"" : "");
  if (s->frozen_r || s->frozen_c) {
    range_attr(t, sizeof t, mk_range(s->frozen_r, s->frozen_c, s->frozen_r, s->frozen_c));
    buf_str(&o, "<pane");
    if (s->frozen_c) buf_fmt(&o, " xSplit=\"%d\"", s->frozen_c);
    if (s->frozen_r) buf_fmt(&o, " ySplit=\"%d\"", s->frozen_r);
    buf_fmt(&o, " topLeftCell=\"%s\" activePane=\"%s\" state=\"frozen\"/>", t, s->frozen_r && s->frozen_c ? "bottomRight" : s->frozen_r ? "bottomLeft" : "topRight");
  } else {
    range_attr(t, sizeof t, mk_range(s->cur_r, s->cur_c, s->cur_r, s->cur_c));
    buf_fmt(&o, "<selection activeCell=\"%s\" sqref=\"%s\"/>", t, t);
  }
  BaseFont base = base_font(s->b->font0 ? font_name(s->b->font0) : "Calibri", s->b->font0 ? s->b->size0 : 11);
  buf_fmt(&o, "</sheetView></sheetViews><sheetFormatPr defaultColWidth=\"%.7g\" defaultRowHeight=\"%g\"%s/>", def_width(s) / (double)base_digit(s->b), def_height(s) * 0.75,
          base.known && base.n != def_height(s) ? " customHeight=\"1\"" : "");
  int any = 0;
  for (int i = 0; i < s->ncols;) {
    ColInfo q = s->cols[i];
    int j = i + 1;
    while (j < s->ncols && s->cols[j].w == q.w && s->cols[j].exact == q.exact && s->cols[j].st == q.st && s->cols[j].hidden == q.hidden) j++;
    if (q.w || q.st || q.hidden) {
      if (!any++) buf_str(&o, "<cols>");
      buf_fmt(&o, "<col min=\"%d\" max=\"%d\" width=\"%.7g\"%s%s", i + 1, j, (q.w ? exact_size(q.w, q.exact) : (float)def_width(s)) / (double)base_digit(s->b), q.w ? " customWidth=\"1\"" : "", q.hidden ? " hidden=\"1\"" : "");
      if (q.st) buf_fmt(&o, " style=\"%d\"", q.st);
      buf_str(&o, "/>");
    }
    i = j;
  }
  if (any) buf_str(&o, "</cols>");
  buf_str(&o, "<sheetData>");
  int *cols = xmalloc(sizeof(int) * (size_t)(s->ncc + 1)), nc = 0, last = s->nrows > s->maxr + 1 ? s->nrows : s->maxr + 1;
  char cn[8];
  for (int r = 0; r < last; r++) {
    if (!(r & 15) || !r) nc = row_band(s, r, cols);
    RowInfo q = { 0 };
    if (r < s->nrows) q = s->rows[r];
    int fmt = q.h || q.fixed || q.st || q.hidden || q.filtered, open = 0;
    for (int k = -1; k < nc; k++) {
      const Cell *c = k < 0 ? NULL : cell_get(s, r, cols[k]);
      if (k < 0 ? !fmt : !c) continue;
      const Fml *fm = c ? cell_fml(c) : NULL;
      if (c && c->v.t == T_EMPTY && !fm && !c->st && !q.st && !((int)c->c < s->ncols && s->cols[c->c].st)) continue;
      if (!open++) {
        LIT(&o, "<row r=\"");
        buf_int(&o, (unsigned)r + 1);
        LIT(&o, "\"");
        if (q.h || q.fixed) buf_fmt(&o, " ht=\"%g\"%s", exact_size(q.h ? q.h : def_height(s), q.h ? q.exact : 0) * 0.75, q.fixed ? " customHeight=\"1\"" : "");
        if (q.st) buf_fmt(&o, " s=\"%d\" customFormat=\"1\"", q.st);
        if (q.hidden || q.filtered) LIT(&o, " hidden=\"1\"");
        LIT(&o, ">");
      }
      if (!c) continue;
      col_name(c->c, cn);
      LIT(&o, "<c r=\"");
      buf_str(&o, cn);
      buf_int(&o, (unsigned)r + 1);
      LIT(&o, "\"");
      if (c->st) {
        LIT(&o, " s=\"");
        buf_int(&o, c->st);
        LIT(&o, "\"");
      }
      int dyn = 0;
      char *f = NULL;
      if (fm) {
        char *a = cell_formula(c);
        g_out_s = s;
        g_out_r = r;
        g_out_c = c->c;
        f = formula_out(a, &dyn);
        g_out_r = -1;
        free(a);
        if (fm->sr) dyn = 1;
      }
      const Rich *rich = c->v.t == T_STR && !f && c->st ? rich_text(&s->b->styles[c->st], c->v.u.s) : NULL;
      const char *ty = rich ? "inlineStr" : c->v.t == T_STR ? (f ? "str" : "s") : c->v.t == T_BOOL ? "b" : c->v.t == T_ERR ? "e" : NULL;
      if (ty) {
        LIT(&o, " t=\"");
        buf_str(&o, ty);
        LIT(&o, "\"");
      }
      if (dyn) {
        LIT(&o, " cm=\"1\"");
        w->meta = 1;
      }
      LIT(&o, ">");
      if (f) {
        if (dyn) {
          range_attr(t, sizeof t, mk_range(r, c->c, r + (fm->sr ? fm->sr - 1 : 0), (int)c->c + (fm->sr ? fm->sc - 1 : 0)));
          buf_fmt(&o, "<f t=\"array\" ref=\"%s\">", t);
        }
        else LIT(&o, "<f>");
        esc(&o, f);
        LIT(&o, "</f>");
        free(f);
      }
      if (rich) runs_write(&o, rich);
      else if (c->v.t != T_EMPTY) {
        LIT(&o, "<v>");
        if (c->v.t == T_STR) {
          if (fm) esc(&o, c->v.u.s);
          else buf_int(&o, (unsigned)sst_id(&w->sst, c->v.u.s));
        }
        else if (c->v.t == T_ERR) buf_str(&o, c->v.u.e == E_CIRC ? "#REF!" : err_name(c->v.u.e));
        else num_out(&o, c->v.u.n);
        LIT(&o, "</v>");
      }
      LIT(&o, "</c>");
    }
    if (open) LIT(&o, "</row>");
    else if (!nc && r >= s->nrows) r |= 15;
  }
  free(cols);
  buf_str(&o, "</sheetData>");
  if (s->prot.on) {
    const Protect *p = &s->prot;
    buf_str(&o, "<sheetProtection sheet=\"1\"");
    if (*p->alg) {
      buf_str(&o, " algorithmName=\"");
      esc(&o, p->alg);
      buf_str(&o, "\" hashValue=\"");
      esc(&o, p->hash);
      buf_str(&o, "\" saltValue=\"");
      esc(&o, p->salt);
      buf_fmt(&o, "\" spinCount=\"%d\"", p->spin);
    }
    else if (*p->hash) {
      buf_str(&o, " password=\"");
      esc(&o, p->hash);
      buf_str(&o, "\"");
    }
    for (int i = 0; i < PR_COUNT; i++) if ((p->deny >> i & 1) != (i < PR_OBJECTS)) buf_fmt(&o, " %s=\"%d\"", g_prot_names[i], p->deny >> i & 1);
    buf_str(&o, "/>");
  }
  if (s->has_filter && !filter_table(s)) filter_write(&o, s);
  if (s->nmerge) {
    buf_fmt(&o, "<mergeCells count=\"%d\">", s->nmerge);
    for (int i = 0; i < s->nmerge; i++) {
      range_attr(t, sizeof t, s->merges[i]);
      buf_fmt(&o, "<mergeCell ref=\"%s\"/>", t);
    }
    buf_str(&o, "</mergeCells>");
  }
  for (int i = 0; i < s->ncond; i++) {
    static const char *const op[] = { "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual", "equal", "notEqual", "between" };
    const CondRule *c = &s->conds[i];
    range_attr(t, sizeof t, c->g);
    buf_fmt(&o, "<conditionalFormatting sqref=\"%s\"><cfRule priority=\"%d\" ", t, i + 1);
    if (c->type < CR_BAR) buf_fmt(&o, "dxfId=\"%d\" ", w->dxf);
    w->dxf++;
    char a[16];
    range_attr(a, sizeof a, mk_range(c->g.r0, c->g.c0, c->g.r0, c->g.c0));
#define FORM(x) do { char *q_ = formula_out(x, NULL); buf_str(&o, "<formula>"); esc(&o, q_); buf_str(&o, "</formula>"); free(q_); } while (0)
    if (c->type <= CR_BETWEEN) {
      buf_fmt(&o, "type=\"cellIs\" operator=\"%s\">", op[c->type]);
      FORM(c->f1);
      if (c->type == CR_BETWEEN) FORM(c->f2);
    }
    else if (c->type == CR_CONTAINS) {
      buf_str(&o, "type=\"containsText\" operator=\"containsText\" text=\"");
      esc(&o, c->f1);
      buf_str(&o, "\"><formula>NOT(ISERROR(SEARCH(&quot;");
      for (const char *p = c->f1; *p; p++) {
        char u[3] = { *p, *p == '"' ? '"' : 0, 0 };
        esc(&o, u);
      }
      buf_fmt(&o, "&quot;,%s)))</formula>", a);
    }
    else if (c->type == CR_DUPLICATE || c->type == CR_UNIQUE) buf_fmt(&o, "type=\"%s\">", c->type == CR_UNIQUE ? "uniqueValues" : "duplicateValues");
    else if (c->type == CR_TOP || c->type == CR_BOTTOM) buf_fmt(&o, "type=\"top10\"%s%s rank=\"%d\">", c->type == CR_BOTTOM ? " bottom=\"1\"" : "", c->rank < 0 ? " percent=\"1\"" : "", abs(c->rank));
    else if (c->type == CR_ABOVE || c->type == CR_BELOW) buf_fmt(&o, "type=\"aboveAverage\"%s>", c->type == CR_BELOW ? " aboveAverage=\"0\"" : "");
    else if (c->type == CR_FORMULA) {
      buf_str(&o, "type=\"expression\">");
      FORM(c->f1);
    }
    else if (c->type == CR_BAR) {
      buf_str(&o, "type=\"dataBar\"><dataBar><cfvo type=\"min\"/><cfvo type=\"max\"/>");
      dxf_color(&o, "color", c->fill & 0xFFFFFF);
      buf_str(&o, "</dataBar>");
    }
    else if (c->type == CR_SCALE) {
      buf_fmt(&o, "type=\"colorScale\"><colorScale><cfvo type=\"min\"/>%s<cfvo type=\"max\"/>", c->nscale == 3 ? "<cfvo type=\"percentile\" val=\"50\"/>" : "");
      for (int k2 = 0; k2 < c->nscale; k2++) dxf_color(&o, "color", c->scale[k2] & 0xFFFFFF);
      buf_str(&o, "</colorScale>");
    } else buf_str(&o, "type=\"iconSet\"><iconSet iconSet=\"3Arrows\"><cfvo type=\"percent\" val=\"0\"/><cfvo type=\"percent\" val=\"33\"/><cfvo type=\"percent\" val=\"67\"/></iconSet>");
    buf_str(&o, "</cfRule></conditionalFormatting>");
  }
  valids_write(&o, s);
  Buf rs = { 0 };                     /* relationships of the sheet */
  int nr = 0, draws = s->nchart + s->npic;
#define REL(type, ...) do { buf_fmt(&rs, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/" type "\" Target=\"", ++nr); buf_fmt(&rs, __VA_ARGS__); buf_str(&rs, "\"/>"); } while (0)
  if (s->nlink) buf_str(&o, "<hyperlinks>");
  for (int i = 0; i < s->nlink; i++) {
    const char *u = s->links[i].url;
    range_attr(t, sizeof t, s->links[i].g);
    buf_fmt(&o, "<hyperlink ref=\"%s\"", t);
    if (*u == '#') attr_out(&o, "location", u + 1);
    else {
      buf_fmt(&rs, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/hyperlink\" TargetMode=\"External\"", ++nr);
      attr_out(&rs, "Target", u);
      buf_str(&rs, "/>");
      buf_fmt(&o, " r:id=\"rId%d\"", nr);
    }
    buf_str(&o, "/>");
  }
  if (s->nlink) buf_str(&o, "</hyperlinks>");
  page_write(&o, s);
  if (draws) {
    REL("drawing", "../drawings/drawing%d.xml", idx);
    buf_fmt(&o, "<drawing r:id=\"rId%d\"/>", nr);
  }
  if (s->nnote) {
    REL("comments", "../comments%d.xml", idx);
    REL("vmlDrawing", "../drawings/vmlDrawing%d.vml", idx);
    buf_fmt(&o, "<legacyDrawing r:id=\"rId%d\"/>", nr);
  }
  if (s->ntable) buf_fmt(&o, "<tableParts count=\"%d\">", s->ntable);
  for (int i = 0; i < s->ntable; i++) {
    REL("table", "../tables/table%d.xml", w->table + 1);
    buf_fmt(&o, "<tablePart r:id=\"rId%d\"/>", nr);
    table_write(z, s, &s->tables[i], ++w->table);
  }
  if (s->ntable) buf_str(&o, "</tableParts>");
  buf_str(&o, "</worksheet>");
  snprintf(t, sizeof t, "xl/worksheets/sheet%d.xml", idx);
  zip_add(z, t, &o);
  if (s->nnote) notes_write(z, s, idx);
  if (nr) {
    buf_str(&o, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
    buf_add(&o, rs.p, rs.n);
    buf_str(&o, "</Relationships>");
    snprintf(t, sizeof t, "xl/worksheets/_rels/sheet%d.xml.rels", idx);
    zip_add(z, t, &o);
  }
  free(rs.p);
  if (!draws) return;
  Buf d = { 0 }, rl = { 0 };
  buf_str(&d, HEAD "<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">");
  buf_str(&rl, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  for (int i = 0; i < draws; i++) {
    const Chart *c = i < s->nchart ? &s->charts[i] : NULL;
    const Pic *pc = c ? NULL : &s->pics[i - s->nchart];
    int col = 0, row = 0;
    double x = c ? c->x : pc->x, y = c ? c->y : pc->y, cw = c ? c->w : pc->w, ch = c ? c->h : pc->h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    while (col < MAX_COLS - 1 && x >= col_width(s, col)) x -= col_width(s, col++);
    while (row < MAX_ROWS - 1 && y >= row_height(s, row)) y -= row_height(s, row++);
    buf_fmt(&d, "<xdr:oneCellAnchor><xdr:from><xdr:col>%d</xdr:col><xdr:colOff>%.0f</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%.0f</xdr:rowOff></xdr:from><xdr:ext cx=\"%.0f\" cy=\"%.0f\"/>", col, x * EMU, row, y * EMU, cw * EMU, ch * EMU);
    if (pc) {
      int id = image_id(z, w, pc->b);
      buf_fmt(&d, "<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%d\" name=\"Picture %d\"/><xdr:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></xdr:cNvPicPr></xdr:nvPicPr><xdr:blipFill><a:blip xmlns:r=\"" NS_R "\" r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></xdr:blipFill><xdr:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%.0f\" cy=\"%.0f\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic><xdr:clientData/></xdr:oneCellAnchor>", i + 2, i + 1, i + 1, cw * EMU, ch * EMU);
      buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/image\" Target=\"../media/image%d.%s\"/>", i + 1, id, pc->b->ext);
      continue;
    }
    buf_fmt(&d, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"Chart %d\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/chart\"><c:chart xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:r=\"" NS_R "\" r:id=\"rId%d\"/></a:graphicData></a:graphic></xdr:graphicFrame><xdr:clientData/></xdr:oneCellAnchor>", i + 2, i + 1, i + 1);
    ++w->chart;
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/chart\" Target=\"../charts/chart%d.xml\"/>", i + 1, w->chart);
    chart_write(z, c, w->chart);
  }
  buf_str(&d, "</xdr:wsDr>");
  buf_str(&rl, "</Relationships>");
  snprintf(t, sizeof t, "xl/drawings/drawing%d.xml", idx);
  zip_add(z, t, &d);
  snprintf(t, sizeof t, "xl/drawings/_rels/drawing%d.xml.rels", idx);
  zip_add(z, t, &rl);
}
static int g_macro;                    /* write an .xlsm */
unsigned char *xlsx_write(Book *b, size_t *n) {
  ZOut z = { 0 };
  Buf o = { 0 }, wb = { 0 }, rl = { 0 };
  Wr w = { 0 };
  int macro = g_macro;
  book_recalc(b);
  for (int i = 0; i < b->nsheet; i++) sheet_write(&z, b->sheets[i], i + 1, &w);
  styles_write(&z, b);
  buf_fmt(&wb, HEAD "<workbook xmlns=\"" NS_M "\" xmlns:r=\"" NS_R "\">");
  if (b->code && macro) {
    buf_str(&wb, "<workbookPr");
    attr_out(&wb, "codeName", b->code);
    buf_str(&wb, "/>");
  }
  buf_fmt(&wb, "<bookViews><workbookView activeTab=\"%d\"/></bookViews><sheets>", b->active);
  buf_str(&rl, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  buf_str(&o, HEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"vml\" ContentType=\"" CT "vmlDrawing\"/><Default Extension=\"bin\" ContentType=\"application/vnd.ms-office.vbaProject\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/><Default Extension=\"gif\" ContentType=\"image/gif\"/><Default Extension=\"bmp\" ContentType=\"image/bmp\"/>");
  buf_fmt(&o, "<Override PartName=\"/xl/workbook.xml\" ContentType=\"%s\"/>", macro ? "application/vnd.ms-excel.sheet.macroEnabled.main+xml" : CT "spreadsheetml.sheet.main+xml");
  buf_str(&o, "<Override PartName=\"/xl/styles.xml\" ContentType=\"" CT "spreadsheetml.styles+xml\"/>");
  for (int i = 0; i < b->nsheet; i++) {
    buf_str(&wb, "<sheet name=\"");
    esc(&wb, b->sheets[i]->name);
    buf_fmt(&wb, "\" sheetId=\"%d\"%s r:id=\"rId%d\"/>", i + 1, b->sheets[i]->hidden ? " state=\"hidden\"" : "", i + 1);
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/worksheet\" Target=\"worksheets/sheet%d.xml\"/>", i + 1, i + 1);
    buf_fmt(&o, "<Override PartName=\"/xl/worksheets/sheet%d.xml\" ContentType=\"" CT "spreadsheetml.worksheet+xml\"/>", i + 1);
    if (b->sheets[i]->nnote) buf_fmt(&o, "<Override PartName=\"/xl/comments%d.xml\" ContentType=\"" CT "spreadsheetml.comments+xml\"/>", i + 1);
    if (b->sheets[i]->nchart + b->sheets[i]->npic) buf_fmt(&o, "<Override PartName=\"/xl/drawings/drawing%d.xml\" ContentType=\"" CT "drawing+xml\"/>", i + 1);
  }
  for (int i = 1; i <= w.chart; i++) buf_fmt(&o, "<Override PartName=\"/xl/charts/chart%d.xml\" ContentType=\"" CT "drawingml.chart+xml\"/>", i);
  buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/styles\" Target=\"styles.xml\"/>", b->nsheet + 1);
  if (w.sst.n) {
    Buf m = { 0 };
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/sharedStrings\" Target=\"sharedStrings.xml\"/>", b->nsheet + 3);
    buf_str(&o, "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" CT "spreadsheetml.sharedStrings+xml\"/>");
    buf_fmt(&m, HEAD "<sst xmlns=\"" NS_M "\" count=\"%zu\" uniqueCount=\"%d\">", w.sst.uses, w.sst.n);
    for (int i = 0; i < w.sst.n; i++) {
      LIT(&m, "<si><t xml:space=\"preserve\">");
      esc(&m, w.sst.list[i]);
      LIT(&m, "</t></si>");
    }
    LIT(&m, "</sst>");
    zip_add(&z, "xl/sharedStrings.xml", &m);
  }
  free(w.sst.key);
  free(w.sst.id);
  free(w.sst.list);
  free(w.img);
  for (int i = 1; i <= w.table; i++) buf_fmt(&o, "<Override PartName=\"/xl/tables/table%d.xml\" ContentType=\"" CT "spreadsheetml.table+xml\"/>", i);
  if (macro && b->vba) {
    Buf m = { 0 };
    buf_add(&m, b->vba->p, b->vba->n);
    zip_add(&z, "xl/vbaProject.bin", &m);
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"http://schemas.microsoft.com/office/2006/relationships/vbaProject\" Target=\"vbaProject.bin\"/>", b->nsheet + 4);
  }
  Buf pv = { 0 };
  for (int i = 0; i < b->nsheet; i++) for (int k = 0; k < b->sheets[i]->npivot; k++) {
      const Pivot *p = &b->sheets[i]->pivots[k];
      char t[64];
      if (!pv.n) buf_str(&pv, HEAD "<bsheet xmlns=\"urn:bsheet:1\">");
      range_attr(t, sizeof t, p->out);
      buf_str(&pv, "<pivot");
      attr_out(&pv, "sheet", b->sheets[i]->name);
      attr_out(&pv, "src", p->src);
      buf_fmt(&pv, " out=\"%s\" totals=\"%d\" coltotals=\"%d\" subtotals=\"%d\">", t, p->grand_r, p->grand_c, p->subtotal);
      for (int j = 0; j < PV_MAX; j++) if (p->f[j].where) {
          buf_str(&pv, "<field");
          attr_out(&pv, "name", p->f[j].name);
          buf_fmt(&pv, " where=\"%d\" fn=\"%d\">", p->f[j].where, p->f[j].fn);
          for (int m = 0; m < p->f[j].nhide; m++) {
            buf_str(&pv, "<hide v=\"");
            esc(&pv, p->f[j].hide[m]);
            buf_str(&pv, "\"/>");
          }
          buf_str(&pv, "</field>");
        }
      buf_str(&pv, "</pivot>");
    }
  if (pv.n) {
    buf_str(&pv, "</bsheet>");
    zip_add(&z, "customXml/item1.xml", &pv);
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/customXml\" Target=\"../customXml/item1.xml\"/>", b->nsheet + 5);
  }
  if (w.meta) {
    buf_fmt(&rl, "<Relationship Id=\"rId%d\" Type=\"" NS_R "/sheetMetadata\" Target=\"metadata.xml\"/>", b->nsheet + 2);
    buf_str(&o, "<Override PartName=\"/xl/metadata.xml\" ContentType=\"" CT "spreadsheetml.sheetMetadata+xml\"/>");
    Buf m = { 0 };
    buf_str(&m, HEAD "<metadata xmlns=\"" NS_M "\" xmlns:xda=\"http://schemas.microsoft.com/office/spreadsheetml/2017/dynamicarray\"><metadataTypes count=\"1\"><metadataType name=\"XLDAPR\" minSupportedVersion=\"120000\" copy=\"1\" pasteAll=\"1\" pasteValues=\"1\" merge=\"1\" splitFirst=\"1\" rowColShift=\"1\" clearFormats=\"1\" clearComments=\"1\" assign=\"1\" coerce=\"1\" cellMeta=\"1\"/></metadataTypes><futureMetadata name=\"XLDAPR\" count=\"1\"><bk><extLst><ext uri=\"{bdbb8cdc-fa1e-496e-a857-3c3f30c029c3}\"><xda:dynamicArrayProperties fDynamic=\"1\" fCollapsed=\"0\"/></ext></extLst></bk></futureMetadata><cellMetadata count=\"1\"><bk><rc t=\"1\" v=\"0\"/></bk></cellMetadata></metadata>");
    zip_add(&z, "xl/metadata.xml", &m);
  }
  buf_str(&wb, "</sheets>");
  Buf dn = { 0 };
  for (int i = 0; i < b->nsheet; i++) {
    const PageSetup *p = &b->sheets[i]->page;
    const uint8_t ab[4] = { 1, 1, 1, 1 };
    char q[160], t[64];
    sheet_quote(b->sheets[i]->name, q, sizeof q);
    if (p->has_area) {
      ref_text(t, sizeof t, p->area, ab, 2);
      buf_fmt(&dn, "<definedName name=\"_xlnm.Print_Area\" localSheetId=\"%d\">", i);
      esc(&dn, q);
      buf_fmt(&dn, "!%s</definedName>", t);
    }
    if (p->rep1 >= p->rep0) {
      ref_text(t, sizeof t, mk_range(p->rep0, 0, p->rep1, 0), ab, 4);
      buf_fmt(&dn, "<definedName name=\"_xlnm.Print_Titles\" localSheetId=\"%d\">", i);
      esc(&dn, q);
      buf_fmt(&dn, "!%s</definedName>", t);
    }
  }
  for (int i = 0; i < b->nname; i++) {
    char *f = formula_out(b->names[i].f, NULL);
    buf_fmt(&dn, "<definedName name=\"%s\">", b->names[i].name);
    esc(&dn, f);
    buf_str(&dn, "</definedName>");
    free(f);
  }
  if (dn.n) {
    buf_str(&wb, "<definedNames>");
    buf_add(&wb, dn.p, dn.n);
    buf_str(&wb, "</definedNames>");
  }
  free(dn.p);
  buf_str(&wb, "<calcPr calcId=\"191029\" fullCalcOnLoad=\"1\"/></workbook>");
  buf_str(&rl, "</Relationships>");
  buf_str(&o, "</Types>");
  zip_add(&z, "xl/workbook.xml", &wb);
  zip_add(&z, "xl/_rels/workbook.xml.rels", &rl);
  zip_add(&z, "[Content_Types].xml", &o);
  buf_str(&o, HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" NS_R "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
  zip_add(&z, "_rels/.rels", &o);
  zip_end(&z);
  *n = z.o.n;
  return (unsigned char *)z.o.p;
}

/* ==== files: CSV, loading, saving =================================== */
static int utf8_ok(const char *p, size_t n) {
  for (size_t i = 0; i < n;) {
    unsigned char c = (unsigned char)p[i];
    int k = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
    if (k < 0 || i + (size_t)k >= n + (k == 0)) return 0;
    for (i++; k--; i++) if (((unsigned char)p[i] & 0xC0) != 0x80) return 0;
  }
  return 1;
}
static char *utf16_text(const uint8_t *p, size_t n, int be) {
  Buf o = { 0 };
  char u[8];
  buf_str(&o, "");
  for (size_t i = 0; i + 1 < n; i += 2) {
    int c = be ? p[i] << 8 | p[i + 1] : p[i + 1] << 8 | p[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
      int d = be ? p[i + 2] << 8 | p[i + 3] : p[i + 3] << 8 | p[i + 2];
      c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
      i += 2;
    }
    if (c > 0) buf_add(&o, u, (size_t)utf8_put(c, u));
  }
  return o.p;
}
static char *sjis_text(const char *p, size_t n) {            /* NULL when the system cannot convert */
#ifdef _WIN32
  int k = MultiByteToWideChar(932, 0, p, (int)n, NULL, 0);
  if (k <= 0) return NULL;
  wchar_t *w = xmalloc(sizeof(wchar_t) * (size_t)k);
  MultiByteToWideChar(932, 0, p, (int)n, w, k);
  char *o = utf16_text((const uint8_t *)w, (size_t)k * 2, 0);
  free(w);
  return o;
#elif defined(HAVE_ICONV)
  iconv_t cd = iconv_open("UTF-8", "CP932");
  if (cd == (iconv_t)-1) return NULL;
  size_t cap = n * 3 + 1, left = cap - 1, in = n;
  char *o = xmalloc(cap), *q = o, *s = (char *)p;
  size_t r = iconv(cd, &s, &in, &q, &left);
  iconv_close(cd);
  if (r == (size_t)-1) {
    free(o);
    return NULL;
  }
  *q = 0;
  return o;
#else
  (void)p;
  (void)n;
  return NULL;
#endif
}
static char *text_own(const char *text, size_t n) {                 /* UTF-8, UTF-16 or Shift_JIS to UTF-8 */
  char *own = NULL;
  const uint8_t *u = (const uint8_t *)text;
  if (n >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) {
    text += 3;
    n -= 3;
  }
  if (n >= 2 && ((u[0] == 0xFF && u[1] == 0xFE) || (u[0] == 0xFE && u[1] == 0xFF))) own = utf16_text(u + 2, n - 2, u[0] == 0xFE);
  else if (!utf8_ok(text, n)) own = sjis_text(text, n);
  return own ? own : xstrndup(text, n);
}
Book *csv_read(const char *text, size_t n, char sep) {
  char *own = text_own(text, n);
  if (!sep) {
    size_t c = 0, t = 0, s = 0;
    for (const char *p = own; *p && *p != '\n'; p++) {
      c += *p == ',';
      t += *p == '\t';
      s += *p == ';';
    }
    sep = t > c && t >= s ? '\t' : s > c ? ';' : ',';
  }
  Book *b = book_new(1);
  tsv_paste(b->sheets[0], 0, 0, own, sep, NULL);
  free(own);
  return b;
}
char *csv_write(const Sheet *s, char sep, size_t *n) {
  Buf o = { 0 };
  char *t = xmalloc(32768);
  char bad[5] = { sep, '\n', '"', '\r', 0 };
  buf_str(&o, "");
  Range g = used_range(s);
  if (s->maxr >= 0) for (int r = 0; r <= g.r1; r++) {
      for (int c = 0; c <= g.c1; c++) {
        const Cell *x = cell_get(s, r, c);
        const char *p = t;
        if (c) buf_add(&o, &sep, 1);
        if (!x) continue;
        if (x->v.t == T_STR && !*cell_style(s, r, c)->fmt) p = x->v.u.s;
        else cell_display(s, r, c, t, 32768, NULL);
        if (!strpbrk(p, bad)) {
          buf_str(&o, p);
          continue;
        }
        buf_str(&o, "\"");
        for (; *p; p++) {
          if (*p == '"') buf_str(&o, "\"");
          buf_add(&o, p, 1);
        }
        buf_str(&o, "\"");
      }
      buf_str(&o, "\r\n");
    }
  free(t);
  if (n) *n = o.n;
  return o.p;
}
/* ── Markdown and Marp slide decks ───────────────────────────────────── */
static int md_punct(int c) {
  return c > 32 && c < 127 && !isalnum(c);
}
static size_t md_run(const char *p, const char *e) {
  const char *q = p;
  while (q < e && *q == *p) q++;
  return (size_t)(q - p);
}
/* Text without its marks. `look`: 1 bold, 2 italic, 4 struck, 8 code, when that goes for all of it. The first address goes to `url`. */
static void md_inline(const char *p, const char *e, Buf *o, int *look, char *url, size_t cap, int depth) {
  const char *start = p;
  while (p < e) {
    if (*p == '\\' && p + 1 < e && md_punct((uint8_t)p[1])) {
      buf_add(o, p + 1, 1);
      p += 2;
      continue;
    }
    if (*p == '`') {
      size_t k = md_run(p, e), m;
      const char *a = p + k, *q = a;
      for (; q < e; q += m) {
        m = *q == '`' ? md_run(q, e) : 1;
        if (*q == '`' && m == k) break;
      }
      if (q < e) {
        if (p == start && q + k == e && look) *look |= 8;
        const char *z = q;
        if (z - a > 2 && *a == ' ' && z[-1] == ' ') {
          a++;
          z--;
        }
        buf_add(o, a, (size_t)(z - a));
        p = q + k;
        continue;
      }
      buf_add(o, p, k);
      p += k;
      continue;
    }
    if ((*p == '[' || (*p == '!' && p + 1 < e && p[1] == '[')) && depth < 8) {
      const char *a = p + (*p == '!') + 1, *q = a;
      int n = 1;
      for (; q < e; q++) {
        if (*q == '\\' && q + 1 < e) q++;
        else if (*q == '[') n++;
        else if (*q == ']' && !--n) break;
      }
      if (q + 1 < e && q[1] == '(') {
        const char *u = q + 2, *z;
        int in = 1, angle = u < e && *u == '<';
        for (z = u; z < e; z++) {
          if (angle ? *z == '>' : *z == ')' && !--in) break;
          if (!angle && *z == '(') in++;
        }
        const char *uz = z;
        if (angle && z < e) {
          u++;  /* a title follows */
          while (z < e && *z != ')') z++;
        }
        else for (const char *t = u; t < z; t++) if (*t == ' ') {
              uz = t;
              break;
            }
        if (z < e) {
          if (url && !*url && uz > u) snprintf(url, cap, "%.*s", (int)(uz - u < 2000 ? uz - u : 2000), u);
          md_inline(a, q, o, NULL, url, cap, depth + 1);
          p = z + 1;
          continue;
        }
      }
      buf_add(o, p, 1);
      p++;
      continue;
    }
    if (*p == '<') {
      const char *z = memchr(p, '>', (size_t)(e - p < 2000 ? e - p : 2000));
      if (z && !strncasecmp(p, "<br", 3) && !isalnum((uint8_t)p[3])) {
        buf_str(o, "\n");
        p = z + 1;
        continue;
      }
      if (z && (!strncmp(p, "<http://", 8) || !strncmp(p, "<https://", 9) || !strncmp(p, "<mailto:", 8))) {
        if (url && !*url) snprintf(url, cap, "%.*s", (int)(z - p - 1), p + 1);
        buf_add(o, p + 1, (size_t)(z - p - 1));
        p = z + 1;
        continue;
      }
      if (z && p + 1 < e && (isalpha((uint8_t)p[1]) || p[1] == '/')) {
        p = z + 1;
        continue;
      }
    }
    if (*p == '&') {
      static const char *const ent[][2] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&nbsp;", " " }, { "&#39;", "'" } };
      int i = 0;
      for (; i < 6; i++) {
        size_t k = strlen(ent[i][0]);
        if ((size_t)(e - p) >= k && !strncmp(p, ent[i][0], k)) {
          buf_str(o, ent[i][1]);
          p += k;
          break;
        }
      }
      if (i < 6) continue;
    }
    if (*p == '*' || *p == '_' || (*p == '~' && p + 1 < e && p[1] == '~')) {
      size_t k = md_run(p, e), m;
      const char *a = p + k, *q = a, *lim = e - a > 4000 ? a + 4000 : e;
      int word = *p == '_' && p > start && isalnum((uint8_t)p[-1]);
      if (k <= 3 && a < e && *a != ' ' && !word && depth < 8) {
        for (; q < lim; q += m) {
          m = 1;
          if (*q == '\\') {
            m = 2;
            continue;
          }
          if (*q != *p) continue;
          m = md_run(q, e);
          if (m == k && q[-1] != ' ' && !(*p == '_' && q + m < e && isalnum((uint8_t)q[m]))) break;
        }
        if (q < lim) {
          if (p == start && q + k == e && look) *look |= *p == '~' ? 4 : k == 1 ? 2 : k == 2 ? 1 : 3;
          md_inline(a, q, o, NULL, url, cap, depth + 1);
          p = q + k;
          continue;
        }
      }
      buf_add(o, p, k);
      p += k;
      continue;
    }
    buf_add(o, p, 1);
    p++;
  }
}
static const char *md_line(const char *p, const char **e) {        /* the end of this line, and the next one */
  *e = p + strcspn(p, "\r\n");
  p = *e;
  if (*p == '\r') p++;
  if (*p == '\n') p++;
  return p;
}
static int md_cell_next(const char **p, const char *e, Buf *o) {   /* the next cell of a table row */
  const char *q = *p;
  o->n = 0;
  buf_str(o, "");
  while (q < e && (*q == ' ' || *q == '\t')) q++;
  if (q >= e) return 0;
  for (; q < e && *q != '|'; q++) {
    if (*q == '\\' && q + 1 < e) {
      if (q[1] == '|') {
        buf_str(o, "|");
        q++;
        continue;
      }
      buf_add(o, q, 2);
      q++;
      continue;
    }
    buf_add(o, q, 1);
  }
  *p = q < e ? q + 1 : q;
  while (o->n && (o->p[o->n - 1] == ' ' || o->p[o->n - 1] == '\t')) o->p[--o->n] = 0;
  return 1;
}
static const char *md_row(const char *p, const char *e) {
  while (p < e && (*p == ' ' || *p == '\t')) p++;
  return p < e && *p == '|' ? p + 1 : p;
}
/* The line under the titles: number of columns, or 0 when it is something else. */
static int md_rule(const char *p, const char *e, uint8_t *al, int cap) {
  Buf c = { 0 };
  int n = 0;
  if (!memchr(p, '|', (size_t)(e - p))) return 0;
  for (p = md_row(p, e); md_cell_next(&p, e, &c); n++) {
    const char *q = c.p;
    int l = *q == ':', d = 0;
    for (q += l; *q == '-'; q++) d++;
    int r = *q == ':';
    if (!d || q[r]) {
      n = 0;
      break;
    }
    if (n < cap) al[n] = r ? l ? HA_CENTER : HA_RIGHT : l ? HA_LEFT : HA_GENERAL;
  }
  free(c.p);
  return n;
}
static int md_wide(const char *t) {
  int w = 0, m = 0;
  while (*t) {
    int c = utf8_next(&t);
    if (c == '\n') w = 0;
    else w += c >= 0x1100 ? 2 : 1;
    if (w > m) m = w;
  }
  return m;
}
/* One cell. Text that only looks like a formula, or is marked as code, stays text. */
static int md_put(Sheet *s, int r, int c, const char *p, size_t n, Style st, int data) {
  Buf o = { 0 };
  char url[2100] = "";
  int look = 0, lines = 1;
  buf_str(&o, "");
  md_inline(p, p + n, &o, &look, url, sizeof url, 0);
  if (look & 1) st.bold = 1;
  if (look & 2) st.italic = 1;
  if (look & 4) st.strike = 1;
  if (strchr(o.p, '\n')) {
    st.wrap = 1;
    for (const char *q = o.p; *q; q++) lines += *q == '\n';
  }
  int w = md_wide(o.p);
  if (memcmp(&st, cell_style(s, r, c), sizeof st)) cell_set_style(s, r, c, &st);
  if (!data || look & 8 || *o.p == '\'' || (*o.p == '=' && (!o.p[1] || formula_check(o.p + 1)))) {
    if (*o.p) cell_set_val(s, r, c, v_str(o.p));
  }
  else if (*o.p) cell_set_input(s, r, c, o.p);
  if (*url && (*url == '#' || !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8) || !strncasecmp(url, "mailto:", 7))) link_set(s, mk_range(r, c, r, c), url);
  if (lines > 1) {
    RowInfo *q = row_info(s, r, 1);
    int h = lines * def_height(s);
    if (q->h < h) q->h = h > 400 ? 400 : h;
  }
  free(o.p);
  return w;
}
/* Is there a table at p? Then it goes to (r, c), and the result is what follows it. */
static const char *md_table_in(Sheet *s, int r, int c, const char *p, int looks, Range *out) {
  const char *e, *e2, *q = md_line(p, &e);
  uint8_t al[1024] = { 0 };
  if (!memchr(p, '|', (size_t)(e - p)) || !*q) return NULL;
  const char *next = md_line(q, &e2);
  int n = md_rule(q, e2, al, 1024), k = 0, r0 = r, blank = 1;
  if (!n || n > 1024 || c + n > MAX_COLS) return NULL;
  Buf t = { 0 };
  for (const char *a = md_row(p, e); md_cell_next(&a, e, &t); k++) if (t.n) blank = 0;
  if (k != n) {
    free(t.p);
    return NULL;
  }
  int *w = xcalloc((size_t)n, sizeof *w);
  for (int row = blank; r < MAX_ROWS; row++) {                    /* row 0: titles; nothing in them, no row */
    if (row) {
      p = next;
      if (!*p) break;
      next = md_line(p, &e);
      if (!memchr(p, '|', (size_t)(e - p))) {
        next = p;
        break;
      }
    }
    const char *a = md_row(p, e);
    for (int i = 0; i < n && md_cell_next(&a, e, &t); i++) {
      Style st = *cell_style(s, r, c + i);
      if (looks) {
        st.halign = al[i];
        if (!row) {
          st.bold = 1;
          st.border[SIDE_B] = BS_THIN;
          st.bcolor[SIDE_B] = 0x808080;
        }
      }
      int v = md_put(s, r, c + i, t.p, t.n, st, row > 0);
      if (v > w[i]) w[i] = v;
    }
    r++;
    if (!row) {
      const char *z;
      next = md_line(md_line(p, &z), &z);
    }
  }
  if (looks) for (int i = 0; i < n; i++) {
      ColInfo *q2 = col_info(s, c + i, 1);
      int v = w[i] * 7 + 18;
      v = v < 48 ? 48 : v > 360 ? 360 : v;
      if (v > q2->w) q2->w = v;
    }
  if (out) *out = mk_range(r0, c, r > r0 ? r - 1 : r0, c + n - 1);
  free(w);
  free(t.p);
  return next;
}
int md_paste(Sheet *s, int r, int c, const char *text, Range *out) {
  while (*text == '\n' || *text == '\r') text++;
  return md_table_in(s, r, c, text, 0, out) != NULL;
}
static void md_sheet_name(Book *b, int i, const char *t) {
  char n[64], q[80];
  int k = 0, cp = 0;
  for (const char *p = t; *p && cp < 26 && k < 50; cp++) {
    char u[8];
    int c = utf8_next(&p), m;
    if (c < 32 || strchr("[]:*?/\\", c < 128 ? c : 'a')) c = ' ';
    m = utf8_put(c, u);
    if (c == ' ' && !k) continue;
    memcpy(n + k, u, (size_t)m);
    k += m;
  }
  while (k && (n[k - 1] == ' ' || n[k - 1] == '\'')) k--;
  n[k] = 0;
  if (!k || *n == '\'') return;
  for (int m = 1; m < 1000; m++) {
    if (m > 1) snprintf(q, sizeof q, "%s %d", n, m);
    else snprintf(q, sizeof q, "%s", n);
    Sheet *o = book_sheet_named(b, q, strlen(q));
    if (o == b->sheets[i]) return;
    if (!o) {
      book_rename_sheet(b, i, q);
      return;
    }
  }
}
static uint8_t *base64_in(const char *p, const char *e, size_t *n) {
  uint8_t *o = xmalloc((size_t)(e - p) / 4 * 3 + 4);
  uint32_t v = 0;
  int k = 0;
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (*n = 0; p < e; p++) {
    const char *q = *p ? strchr(t, *p) : NULL;
    if (!q) continue;
    v = v << 6 | (uint32_t)(q - t);
    if (++k % 4 == 0) {
      o[(*n)++] = (uint8_t)(v >> 16);
      o[(*n)++] = (uint8_t)(v >> 8);
      o[(*n)++] = (uint8_t)v;
    }
  }
  if (k % 4 == 3) {
    o[(*n)++] = (uint8_t)(v >> 10);
    o[(*n)++] = (uint8_t)(v >> 2);
  }
  else if (k % 4 == 2) o[(*n)++] = (uint8_t)(v >> 4);
  return o;
}
void base64_out(Buf *o, const uint8_t *p, size_t n) {
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    char q[4] = { t[v >> 18], t[v >> 12 & 63], i + 1 < n ? t[v >> 6 & 63] : '=', i + 2 < n ? t[v & 63] : '=' };
    buf_add(o, q, 4);
  }
}
static const float md_size[6] = { 24, 18, 14, 12, 11, 11 };
/* A document fills one sheet from top to bottom; of a Marp deck every slide becomes a sheet. */
Book *md_read(const char *text, size_t n) {
  char *own = text_own(text, n);
  const char *p = own, *e, *next;
  Book *b = book_new(1);
  Sheet *s = b->sheets[0];
  int r = 0, marp = 0, divide = 0, gap = 0, titled = 0, para = -1;
  next = md_line(p, &e);
  if (e - p == 3 && !memcmp(p, "---", 3)) {                      /* front matter */
    for (const char *q = next, *z; *q;) {
      const char *l = q;
      q = md_line(q, &z);
      if (z - l == 3 && !memcmp(l, "---", 3)) {
        p = q;
        break;
      }
      if (!strncmp(l, "marp:", 5)) {
        for (l += 5; *l == ' '; l++) {} marp = !strncmp(l, "true", 4);
      }
      else if (!strncmp(l, "headingDivider:", 15)) {
        int list = memchr(l, '[', (size_t)(z - l)) != NULL;
        for (l += 15; l < z; l++) if (*l >= '1' && *l <= '6') divide |= list ? 1 << (*l - '0') : (2 << (*l - '0')) - 2;
      }
    }
    if (!marp) divide = 0;
  }
  for (; *p && r < MAX_ROWS - 1; p = next) {
    next = md_line(p, &e);
    const char *a = p, *z = e;
    while (a < z && (*a == ' ' || *a == '\t')) a++;
    while (z > a && (z[-1] == ' ' || z[-1] == '\t')) z--;
    int in = 0;
    for (const char *q = p; q < a; q++) in += *q == '\t' ? 4 : 1;
    size_t k = a < z ? md_run(a, z) : 0;
    if (a == z) {
      gap = 1;
      para = -1;
      continue;
    }
    if (!strncmp(a, "<!--", 4)) {                              /* directives are for Marp, the rest are the speaker's notes */
      const char *q = strstr(a + 4, "-->");
      if (!q) break;
      const char *t = a + 4, *f = q;
      while (t < f && isspace((uint8_t)*t)) t++;
      while (f > t && isspace((uint8_t)f[-1])) f--;
      const char *c = memchr(t, ':', (size_t)(f - t)), *l = memchr(t, '\n', (size_t)(f - t));
      if (marp && f > t && (!c || (l && c > l))) {
        const Note *was = note_at(s, 0, 0);
        Buf o = { 0 };
        if (was) {
          buf_str(&o, was->text);
          buf_str(&o, "\n");
        }
        buf_add(&o, t, (size_t)(f - t));
        note_set(s, 0, 0, "", o.p);
        free(o.p);
      }
      next = q + 3;
      continue;
    }
    if (!strncasecmp(a, "<style", 6) || !strncasecmp(a, "<script", 7)) {
      const char *q = strstr(a, a[2] == 't' || a[2] == 'T' ? "</style>" : "</script>");
      if (!q) break;
      next = md_line(q, &e);
      continue;
    }
    if (k >= 3 && (*a == '`' || *a == '~')) {                  /* code, as it is */
      char f = *a;
      if (gap && r) r++;
      gap = 0;
      para = -1;
      for (p = next; *p; p = next) {
        next = md_line(p, &e);
        const char *q = p;
        while (q < e && *q == ' ') q++;
        if (q < e && *q == f && md_run(q, e) >= k) break;
        if (e > p && r < MAX_ROWS - 1) {
          char *t = xstrndup(p, (size_t)(e - p));
          cell_set_val(s, r, 0, v_str(t));
          free(t);
        }
        r++;
      }
      continue;
    }
    if (k == (size_t)(z - a) && ((*a == '=' && para >= 0) || (*a == '-' && para >= 0))) {     /* the line under a title */
      Style st = *cell_style(s, para, 0);
      const Cell *x = cell_get(s, para, 0);
      st.bold = 1;
      st.size = md_size[*a == '-'];
      cell_set_style(s, para, 0, &st);
      row_info(s, para, 1)->h = (int)(st.size * 1.8f);
      if (!titled && marp && x && x->v.t == T_STR) {
        md_sheet_name(b, b->nsheet - 1, x->v.u.s);
        titled = 1;
      }
      para = -1;
      continue;
    }
    int rule = 0;
    if (*a == '-' || *a == '*' || *a == '_') {
      for (const char *q = a; q < z; q++) {
        if (*q == *a) rule++;
        else if (*q != ' ') {
          rule = -999;
          break;
        }
      }
    }
    int h = *a == '#' && k <= 6 && (a + k == z || a[k] == ' ') ? (int)k : 0;
    if (rule >= 3 || (h && divide >> h & 1 && r)) {
      if (marp && r && b->nsheet < 1000) {
        char t[24];
        snprintf(t, sizeof t, "Slide %d", b->nsheet + 1);
        s = book_add_sheet(b, t, b->nsheet);
        r = 0;
        titled = 0;
      }
      gap = 1;
      para = -1;
      if (rule >= 3) continue;
    }
    if (gap && r) r++;
    gap = 0;
    Range g;
    const char *q = md_table_in(s, r, 0, p, 1, &g);
    if (q) {
      r = g.r1 + 1;
      next = q;
      para = -1;
      continue;
    }
    Style st = *cell_style(s, r, 0);
    if (h) {
      for (a += k; a < z && *a == ' '; a++) {}
      const char *t = z;
      while (t > a && t[-1] == '#') t--;
      if (t == a || t[-1] == ' ') for (z = t; z > a && z[-1] == ' '; z--) {}
      st.bold = 1;
      st.size = md_size[h - 1];
      md_put(s, r, 0, a, (size_t)(z - a), st, 0);
      if (h <= 3) row_info(s, r, 1)->h = (int)(st.size * 1.8f);
      const Cell *x = cell_get(s, r, 0);
      if (!titled && marp && x && x->v.t == T_STR) {
        md_sheet_name(b, b->nsheet - 1, x->v.u.s);
        titled = 1;
      }
      r++;
      para = -1;
      continue;
    }
    if (!strncmp(a, "![", 2)) {                                /* a picture that came with the text */
      const char *u = strstr(a, "](data:image/"), *c = u && u < z ? strstr(u, ";base64,") : NULL;
      const char *f = c && c < z ? memchr(c, ')', (size_t)(z - c)) : NULL;
      if (f) {
        size_t m;
        int w = 0, ht = 0;
        uint8_t *d = base64_in(c + 8, f, &m);
        const char *kind = image_kind(d, m, &w, &ht);
        if (kind && w > 0 && ht > 0) {
          double f2 = w > 640 ? 640.0 / w : 1;
          pic_add(s, blob_new(d, m, kind), 0, row_top(s, r), w * f2, ht * f2);
          r = row_at_y(s, row_top(s, r) + ht * f2) + 1;
        }
        free(d);
        a = f + 1;
        if (a >= z) {
          para = -1;
          continue;
        }
      }
    }
    const char *mark = NULL;
    if ((*a == '-' || *a == '*' || *a == '+') && a + 1 < z && a[1] == ' ') {
      for (a += 2; a < z && *a == ' '; a++) {}
      mark = "\xE2\x80\xA2 ";
      if (z - a > 3 && a[0] == '[' && a[2] == ']' && a[3] == ' ') {
        mark = a[1] == ' ' ? "\xE2\x98\x90 " : "\xE2\x98\x91 ";
        a += 4;
      }
      else if (!strncmp(a, "\xE2\x98\x90 ", 4) || !strncmp(a, "\xE2\x98\x91 ", 4)) mark = "";      /* Marp knows no check boxes */
      st.indent = (uint8_t)(in / 2 > 15 ? 15 : in / 2);
    } else if (*a == '>') {
      while (a < z && (*a == '>' || *a == ' ')) a++;
      st.italic = 1;
      st.indent = 1;
    }
    else if (isdigit((uint8_t)*a)) st.indent = (uint8_t)(in / 2 > 15 ? 15 : in / 2);
    if (st.indent) st.halign = HA_LEFT;
    Buf o = { 0 };
    if (mark) buf_str(&o, mark);
    buf_add(&o, a, (size_t)(z - a));
    md_put(s, r, 0, o.p, o.n, st, 0);
    free(o.p);
    para = mark || st.italic ? -1 : r;
    r++;
  }
  free(own);
  b->active = 0;
  return b;
}

/* writing */
typedef struct {
  Buf o;
  const Sheet *s;
  int marp, open, left, font, any;
  char title[512];
  char *t;
} Md;
static void md_text(Buf *o, const char *p, int table, int marp, int first) {
  if (first && !table) {
    const char *q = p;
    while (isdigit((uint8_t)*q)) q++;
    if (*p && strchr("#->+=", *p)) buf_str(o, "\\");
    else if (q > p && (*q == '.' || *q == ')') && q[1] == ' ') {
      buf_add(o, p, (size_t)(q - p));
      buf_str(o, "\\");
      p = q;
    }
  }
  for (const char *s = p; *p; p++) {
    int prev = p > s ? (uint8_t)p[-1] : ' ', nx = (uint8_t)p[1];
    if (*p == '\r') continue;
    if (*p == '\n') {
      buf_str(o, "<br>");
      continue;
    }
    if (*p == '<') {
      buf_str(o, "&lt;");
      continue;
    }
    if (*p == '&' && (isalpha(nx) || nx == '#')) {
      buf_str(o, "&amp;");
      continue;
    }
    if (*p == '*' || *p == '`' || *p == '[' || (*p == '\\' && (!nx || md_punct(nx))) || (*p == '|' && table) || (*p == '~' && (nx == '~' || prev == '~')) || (*p == '$' && marp) ||
        (*p == '_' && !((isalnum(prev) || prev > 127) && (isalnum(nx) || nx > 127)))) buf_str(o, "\\");
    buf_add(o, p, 1);
  }
}
static int md_filled(const Sheet *s, int r, int c) {
  const Cell *x = cell_get(s, r, c);
  return x && x->v.t != T_EMPTY && !(x->v.t == T_STR && !*x->v.u.s);
}
static const char *md_show(const Sheet *s, int r, int c, char *t) {       /* t: 32 KB */
  const Cell *x = cell_get(s, r, c);
  *t = 0;
  if (!x) return t;
  if (x->v.t == T_STR && !*cell_style(s, r, c)->fmt) return x->v.u.s;
  cell_display(s, r, c, t, 32768, NULL);
  return t;
}
static void md_cell_out(Buf *o, const Sheet *s, int r, int c, int table, int marp, int plain, char *t) {
  const char *p = md_show(s, r, c, t);
  if (!*p) return;
  const Style *st = cell_style(s, r, c);
  const Link *l = link_at(s, r, c);
  int trim = *p == ' ' || p[strlen(p) - 1] == ' ';
  const char *m = plain || trim ? "" : st->bold && st->italic ? "***" : st->bold ? "**" : st->italic ? "*" : "", *d = st->strike && !trim ? "~~" : "";
  buf_fmt(o, "%s%s%s", l ? "[" : "", d, m);
  md_text(o, p, table, marp, !l && !*m && !*d);
  buf_fmt(o, "%s%s", m, d);
  if (l) {
    buf_str(o, "](<");
    for (const char *u = l->url; *u; u++) if (*u == '<' || *u == '>' || *u == '|' || (uint8_t)*u <= ' ') buf_fmt(o, "%%%02X", (uint8_t)*u);
      else buf_add(o, u, 1);
    buf_str(o, ">)");
  }
}
static void md_rows(Buf *o, const Sheet *s, const int *rows, int nr, const int *cols, int nc, int head, int marp, char *t) {
  buf_str(o, "|");
  for (int i = 0; i < nc; i++) {
    buf_str(o, " ");
    if (head >= 0) md_cell_out(o, s, head, cols[i], 1, marp, 1, t);
    buf_str(o, " |");
  }
  buf_str(o, "\n|");
  for (int i = 0; i < nc; i++) {
    int a = HA_GENERAL;
    for (int k = 0; k < nr && k < 50 && a == HA_GENERAL; k++) {
      const Cell *x = cell_get(s, rows[k], cols[i]);
      if (!x || x->v.t == T_EMPTY) continue;
      a = cell_style(s, rows[k], cols[i])->halign;
      if (a == HA_GENERAL) a = x->v.t == T_NUM ? HA_RIGHT : HA_LEFT;
      if (a == HA_LEFT && !cell_style(s, rows[k], cols[i])->halign) a = -1;
    }
    buf_str(o, a == HA_RIGHT ? " ---: |" : a == HA_CENTER ? " :---: |" : a == HA_LEFT ? " :--- |" : " --- |");
  }
  buf_str(o, "\n");
  for (int k = 0; k < nr; k++) {
    buf_str(o, "|");
    for (int i = 0; i < nc; i++) {
      buf_str(o, " ");
      md_cell_out(o, s, rows[k], cols[i], 1, marp, 0, t);
      buf_str(o, " |");
    }
    buf_str(o, "\n");
  }
}
char *md_range(const Sheet *s, Range g) {                          /* one table, for the clipboard */
  Buf o = { 0 };
  char *t = xmalloc(32768);
  int nr = 0, nc = 0, *rows = xmalloc(sizeof(int) * (size_t)(g.r1 - g.r0 + 2)), *cols = xmalloc(sizeof(int) * (size_t)(g.c1 - g.c0 + 2)), head = 1;
  for (int r = g.r0; r <= g.r1; r++) if (!(r < s->nrows && (s->rows[r].hidden || s->rows[r].filtered))) rows[nr++] = r;
  for (int c = g.c0; c <= g.c1; c++) if (!(c < s->ncols && s->cols[c].hidden)) cols[nc++] = c;
  buf_str(&o, "");
  for (int i = 0; i < nc && nr; i++) {
    const Cell *x = cell_get(s, rows[0], cols[i]);
    if (x && x->v.t != T_EMPTY && x->v.t != T_STR) head = 0;
  }
  if (nr && nc) md_rows(&o, s, rows + head, nr - head, cols, nc, head ? rows[0] : -1, 0, t);
  free(t);
  free(rows);
  free(cols);
  return o.p;
}
#define SLIDE_LINES 10
static void md_slide(Md *m, int need) {                            /* room for that many lines, on a new slide if it takes one */
  if (!m->marp || (m->open && m->left >= need)) return;
  buf_fmt(&m->o, "%s# ", m->any ? "\n---\n\n" : "");
  md_text(&m->o, m->title, 0, 1, 0);
  buf_str(&m->o, "\n\n");
  m->open = m->any = 1;
  m->left = SLIDE_LINES;
  m->font = 24;
}
static void md_table_out(Md *m, const int *rows, int nr, const int *cols, int nc, int head) {
  if (!m->marp) {
    md_rows(&m->o, m->s, rows, nr, cols, nc, head, 0, m->t);
    buf_str(&m->o, "\n");
    return;
  }
  /* as many columns as can be read; the first one comes again with the rest */
  int more = 0, w = 0, fit = 0, shown = nr > 120 ? 120 : nr;
  for (int i = 0; i < nc; i++) {
    int k = head >= 0 ? md_wide(md_show(m->s, head, cols[i], m->t)) : 1;
    for (int r = 0; r < shown; r++) {
      int v = md_wide(md_show(m->s, rows[r], cols[i], m->t));
      if (v > k) k = v;
    }
    k = (k > 40 ? 40 : k) + 4;
    if (fit > 1 && w + k > 160) {
      more = 1;
      break;
    }
    w += k;
    fit++;
  }
  int font = (int)(1130 / (w * 0.56)), per = SLIDE_LINES - 1;
  font = font < 12 ? 12 : font > 24 ? 24 : font;
  for (int at = 0; at < shown || !at;) {
    md_slide(m, shown + 1 <= SLIDE_LINES ? shown + 1 : at || m->left < 5 ? SLIDE_LINES : 5);
    int k = m->left - 1;
    if (k > shown - at) k = shown - at;
    if (k > per) k = per;
    if (font < m->font) {
      buf_fmt(&m->o, "<style scoped>\ntable { font-size: %dpx; }\n</style>\n\n", font);
      m->font = font;
    }
    md_rows(&m->o, m->s, rows + at, k, cols, fit, head, 1, m->t);
    buf_str(&m->o, "\n");
    at += k;
    m->left -= k + 2;
    if (at < shown || nr > shown) {
      if (at >= shown) buf_fmt(&m->o, sheet_ja ? "ほか %d 行\n\n" : "%d more rows\n\n", nr - shown);
      else m->left = 0;
    }
    if (!shown) break;
  }
  if (more) {
    int *c2 = xmalloc(sizeof(int) * (size_t)nc), k = 0;
    c2[k++] = cols[0];
    for (int i = fit; i < nc; i++) c2[k++] = cols[i];
    m->left = 0;
    md_table_out(m, rows, nr, c2, k, head);
    free(c2);
  }
}
static void md_line_out(Md *m, int r, int c) {                     /* a cell on its own: a heading, a list item or a line of text */
  const Style *st = cell_style(m->s, r, c);
  const char *p = md_show(m->s, r, c, m->t);
  int h = st->size >= 22 ? 1 : st->size >= 16 ? 2 : st->size >= 13 && st->bold ? 3 : 0;
  if (h && m->marp) {
    snprintf(m->title, sizeof m->title, "%.500s", p);
    m->open = 0;
    return;
  }
  if (h) {
    buf_fmt(&m->o, "%.*s ", h, "###");
    md_text(&m->o, p, 0, 0, 0);
    buf_str(&m->o, "\n\n");
    return;
  }
  md_slide(m, 1);
  static const char *const li[][2] = { { "\xE2\x80\xA2 ", "- " }, { "\xE2\x98\x90 ", "- [ ] " }, { "\xE2\x98\x91 ", "- [x] " } };
  for (int i = 0; i < 3; i++) if (!strncmp(p, li[i][0], strlen(li[i][0]))) {
      buf_fmt(&m->o, "%*s%s", st->indent * 2, "", i && m->marp ? "- " : li[i][1]);
      md_text(&m->o, p + (i && m->marp ? 0 : strlen(li[i][0])), 0, m->marp, 1);
      buf_str(&m->o, "\n");
      m->left--;
      return;
    }
  md_cell_out(&m->o, m->s, r, c, 0, m->marp, 0, m->t);
  buf_str(&m->o, "\n\n");
  m->left--;
}
static int md_in_table(const Sheet *s, int r) {
  for (int i = 0; i < s->ntable; i++) if (r > s->tables[i].g.r0 && r <= s->tables[i].g.r1) return 1;
  return 0;
}
static int md_count(const Sheet *s, int r, int *cols, int *first) {   /* cells with something in them */
  int k = 0, n = row_band(s, r, cols);
  for (int i = 0; i < n; i++) if (md_filled(s, r, cols[i]) && !(cols[i] < s->ncols && s->cols[cols[i]].hidden)) {
      if (!k++) *first = cols[i];
      else if (cols[i] < *first) *first = cols[i];
    }
  return k;
}
static void md_group(Md *m, const int *rows, int nr, const int *cols, int nc) {
  const Sheet *s = m->s;
  int a = 0, head = 1, any;
  for (; a < nr; a++) {
    any = 0;
    for (int i = 0; i < nc && !any; i++) any = md_filled(s, rows[a], cols[i]);
    if (any) break;
  }
  for (; nr > a; nr--) {
    any = 0;
    for (int i = 0; i < nc && !any; i++) any = md_filled(s, rows[nr - 1], cols[i]);
    if (any) break;
  }
  if (a >= nr) return;
  for (int i = 0; i < nc; i++) {
    const Cell *x = cell_get(s, rows[a], cols[i]);
    if (x && x->v.t != T_EMPTY && x->v.t != T_STR) head = 0;
  }
  if (nr - a < 2) head = 0;
  md_table_out(m, rows + a + head, nr - a - head, cols, nc, head ? rows[a] : -1);
}
static void md_band(Md *m, const int *rows, int nr, int *cb) {      /* rows without an empty one between them */
  const Sheet *s = m->s;
  int f = 0, f2 = 0, a = 0, num = 0, same = 1;
  if (!md_in_table(s, rows[0]) && !table_at(s, rows[0], 0)) {
    for (int i = 0; i < nr; i++) {
      if (md_count(s, rows[i], cb, &f2) != 1) {
        same = 0;
        break;
      }
      if (!i) f = f2;
      if (f2 != f) same = 0;
      const Cell *x = cell_get(s, rows[i], f2);
      num |= i && x->v.t == T_NUM;
    }
    if (!(same && num)) for (; a < nr; a++) {
        if (md_count(s, rows[a], cb, &f) != 1 || cell_get(s, rows[a], f)->v.t != T_STR) break;
        if (table_at(s, rows[a], f)) break;
        md_line_out(m, rows[a], f);
      }
  }
  if (a && !m->marp && m->o.n > 1 && m->o.p[m->o.n - 2] != '\n') buf_str(&m->o, "\n");       /* after a list */
  if (a && m->marp && m->o.n > 1 && m->open && m->o.p[m->o.n - 2] != '\n') buf_str(&m->o, "\n");
  if (a >= nr) return;
  uint8_t *used = xcalloc((size_t)s->maxc + 2, 1);
  for (int i = a; i < nr; i++) {
    int n = row_band(s, rows[i], cb);
    for (int k = 0; k < n; k++) if (!used[cb[k]] && md_filled(s, rows[i], cb[k])) used[cb[k]] = 1;
  }
  int *cols = xmalloc(sizeof(int) * ((size_t)s->maxc + 2)), n = 0, at = 0;
  for (int c = 0; c <= s->maxc; c++) if (used[c] && !(c < s->ncols && s->cols[c].hidden)) cols[n++] = c;
  for (int i = 1; i <= n; i++) {                                 /* tables side by side */
    if (i < n && !(cols[i] > cols[i - 1] + 1 && i - at > 1 && i + 1 < n && cols[i + 1] == cols[i] + 1)) continue;
    md_group(m, rows + a, nr - a, cols + at, i - at);
    at = i;
  }
  free(used);
  free(cols);
}
static void md_chart_table(Md *m, Sheet *s, const Chart *c) {       /* the numbers of a chart, where it cannot be drawn */
  Ref cat, v[24];
  int nc = 0, n = 0, has = c->nser && *c->ser[0].cat && resolve_ref(s->b, s, c->ser[0].cat, &cat);
  for (int i = 0; i < c->nser && i < 8; i++) if (*c->ser[i].val && resolve_ref(s->b, s, c->ser[i].val, &v[nc])) {
      int k = (v[nc].g.r1 - v[nc].g.r0 + 1) * (v[nc].g.c1 - v[nc].g.c0 + 1);
      if (k > n) n = k;
      nc++;
    }
  if (!nc) return;
  if (n > 9) n = 9;
  snprintf(m->title, sizeof m->title, "%s", *c->title ? c->title : s->name);
  m->open = 0;
  md_slide(m, 1);
  for (int r = -2; r < n; r++) {
    buf_str(&m->o, "|");
    for (int i = has ? -1 : 0; i < nc; i++) {
      const Ref *q = i < 0 ? &cat : &v[i];
      int w = q->g.c1 - q->g.c0 + 1, h = q->g.r1 - q->g.r0 + 1;
      buf_str(&m->o, r == -2 && i < 0 ? " |" : r == -1 ? i < 0 ? " --- |" : " ---: |" : " ");
      if (r == -1 || (r == -2 && i < 0)) continue;
      if (r == -2) {
        Ref nm;
        const char *t = c->ser[i].name;
        if (*t == '=' && resolve_ref(s->b, s, t + 1, &nm)) t = md_show(nm.s, nm.g.r0, nm.g.c0, m->t);
        md_text(&m->o, t, 1, 1, 0);
      }
      else if (r < w * h) md_text(&m->o, md_show(q->s, q->g.r0 + r / w, q->g.c0 + r % w, m->t), 1, 1, 0);
      buf_str(&m->o, " |");
    }
    buf_str(&m->o, "\n");
  }
  buf_str(&m->o, "\n");
  m->left = 0;
}
/* The whole workbook. `draw` makes a "data:image/..." address of a chart (malloc'd), or NULL. */
char *md_write(Book *b, int marp, char *(*draw)(Sheet *s, int chart), size_t *n) {
  Md m = { .marp = marp };
  int vis = 0;
  m.t = xmalloc(32768);
  for (int i = 0; i < b->nsheet; i++) vis += !b->sheets[i]->hidden;
  buf_str(&m.o, marp ? "---\nmarp: true\ntheme: default\npaginate: true\nsize: 16:9\nstyle: |\n  section { justify-content: flex-start; align-content: start; }\n  section h1 { font-size: 40px; }\n  section table { font-size: 24px; }\n  section th, section td { padding: 4px 12px; }\n---\n\n" : "");
  for (int i = 0; i < b->nsheet; i++) {
    Sheet *s = b->sheets[i];
    if (s->hidden || (s->maxr < 0 && !(marp && (s->nchart || s->npic)))) continue;
    m.s = s;
    m.open = 0;
    snprintf(m.title, sizeof m.title, "%s", s->name);
    if (!marp && vis > 1) {
      buf_str(&m.o, "# ");
      md_text(&m.o, s->name, 0, 0, 0);
      buf_str(&m.o, "\n\n");
    }
    int *cb = xmalloc(sizeof(int) * ((size_t)s->ncc + 1)), *rows = xmalloc(sizeof(int) * ((size_t)s->maxr + 2)), k = 0, f;
    for (int r = 0; r <= s->maxr + 1; r++) {
      if (r <= s->maxr && r < s->nrows && (s->rows[r].hidden || s->rows[r].filtered)) continue;
      if (r <= s->maxr && (md_count(s, r, cb, &f) || (k && md_in_table(s, r)))) {
        rows[k++] = r;
        continue;
      }
      if (k) md_band(&m, rows, k, cb);
      k = 0;
    }
    free(cb);
    free(rows);
    if (marp) for (int c = 0; c < s->nchart + s->npic; c++) {
        const double *q = c < s->nchart ? &s->charts[c].x : &s->pics[c - s->nchart].x;
        char *u = NULL;
        if (c < s->nchart) u = draw ? draw(s, c) : NULL;
        else {
          const Blob *p = s->pics[c - s->nchart].b;
          int w, h;
          const char *kind = image_kind(p->p, p->n, &w, &h);
          if (kind && strcmp(kind, "bmp")) {
            Buf o = { 0 };
            buf_fmt(&o, "data:image/%s;base64,", !strcmp(kind, "jpg") ? "jpeg" : kind);
            base64_out(&o, p->p, p->n);
            u = o.p;
          }
        }
        if (!u) {
          if (c < s->nchart) md_chart_table(&m, s, &s->charts[c]);
          continue;
        }
        double z = q[2] > 0 && q[3] > 0 ? fmin(1100 / q[2], 500 / q[3]) : 1;
        m.open = 0;
        md_slide(&m, 1);
        buf_fmt(&m.o, "![w:%d h:%d](%s)\n\n", (int)(q[2] * z), (int)(q[3] * z), u);
        m.left = 0;
        free(u);
      }
  }
  free(m.t);
  while (m.o.n > 1 && m.o.p[m.o.n - 1] == '\n' && m.o.p[m.o.n - 2] == '\n') m.o.p[--m.o.n] = 0;
  if (n) *n = m.o.n;
  return m.o.p;
}

#ifdef _WIN32
static wchar_t *wide(const char *s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t *w = xcalloc((size_t)n + 1, sizeof *w);
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
#endif
FILE *fopen_utf8(const char *path, const char *mode) {
#ifdef _WIN32
  wchar_t *w = wide(path), *m = wide(mode);
  FILE *f = _wfopen(w, m);
  free(w);
  free(m);
  return f;
#else
  return fopen(path, mode);
#endif
}
static int ext_is(const char *path, const char *ext) {
  size_t n = strlen(path), m = strlen(ext);
  return n >= m && str_ieq(path + n - m, ext);
}
Book *book_load(const char *path, char *err, size_t errcap) {
  FILE *f = fopen_utf8(path, "rb");
  if (!f) {
    snprintf(err, errcap, "Cannot open %s", path);
    return NULL;
  }
  Buf b = { 0 };
  char *t = xmalloc(65536);
  for (size_t n; (n = fread(t, 1, 65536, f)) > 0;) buf_add(&b, t, n);
  int bad = ferror(f);
  fclose(f);
  free(t);
  Book *o = NULL;
  if (bad) snprintf(err, errcap, "Cannot read %s", path);
  else if (ext_is(path, ".xlsx") || ext_is(path, ".xlsm") || ext_is(path, ".xls") || (b.n > 4 && (!memcmp(b.p, "PK\3\4", 4) || !memcmp(b.p, "\xD0\xCF\x11\xE0", 4)))) o = xlsx_read(b.p, b.n, err, errcap);
  else {
    int md = ext_is(path, ".md") || ext_is(path, ".markdown");
    o = md ? md_read(b.p ? b.p : "", b.n) : csv_read(b.p ? b.p : "", b.n, ext_is(path, ".tsv") ? '\t' : 0);
    const char *q = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') q = p + 1;
    char nm[64];
    snprintf(nm, 32, "%s", q);
    char *dot = strrchr(nm, '.');
    if (dot) *dot = 0;
    if (utf8_ok(nm, strlen(nm)) && (!md || o->nsheet == 1)) book_rename_sheet(o, 0, nm);
  }
  free(b.p);
  if (o) book_recalc(o);
  return o;
}
/* Written next to the target first, so a failure never destroys the old file. */
int file_write(const char *path, const char *head, const void *p, size_t n, char *err, size_t errcap) {
  char tmp[2100];
  int ok;
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen_utf8(tmp, "wb");
  if (!f) {
    snprintf(err, errcap, "Cannot write %s", path);
    return 0;
  }
  ok = fwrite(head, 1, strlen(head), f) == strlen(head);
  ok = fwrite(p, 1, n, f) == n && ok;
  ok = fclose(f) == 0 && ok;
#ifdef _WIN32
  wchar_t *a = wide(tmp), *z = wide(path);
  ok = ok && MoveFileExW(a, z, MOVEFILE_REPLACE_EXISTING);
  if (!ok) DeleteFileW(a);
  free(a);
  free(z);
#else
  ok = ok && rename(tmp, path) == 0;
  if (!ok) remove(tmp);
#endif
  if (!ok) snprintf(err, errcap, "Cannot write %s", path);
  return ok;
}
int book_save(Book *b, int sheet, const char *path, char *err, size_t errcap) {
  if (ext_is(path, ".xls")) {
    snprintf(err, errcap, "Old .xls files can be opened, but not written. Save as .xlsx.");
    return 0;
  }
  size_t n = 0;
  char *p;
  int csv = ext_is(path, ".csv"), tsv = ext_is(path, ".tsv") || ext_is(path, ".txt"), md = ext_is(path, ".md") || ext_is(path, ".markdown");
  if (csv || tsv || md) {
    book_recalc(b);
    p = md ? md_write(b, ext_is(path, ".marp.md"), NULL, &n) : csv_write(b->sheets[sheet], tsv ? '\t' : ',', &n);
  }
  else {
    g_macro = ext_is(path, ".xlsm");
    p = (char *)xlsx_write(b, &n);
    g_macro = 0;
  }
  int ok = file_write(path, csv || tsv ? "\xEF\xBB\xBF" : "", p, n, err, errcap);
  free(p);
  return ok;
}

/* ==== sample workbooks ============================================== */
static void put_row(Sheet *s, int r, int c, const char *cells) {   /* separated by | */
  char t[512];
  for (;; c++) {
    size_t n = strcspn(cells, "|");
    snprintf(t, sizeof t, "%.*s", (int)n, cells);
    if (*t) cell_set_input(s, r, c, t);
    if (!cells[n]) return;
    cells += n + 1;
  }
}
typedef struct {
  uint32_t color, fill, line;
  int bold, center;
  float size;
  const char *fmt;
} Look;
static void look_fn(Style *st, void *ud) {
  const Look *k = ud;
  if (k->color) st->color = k->color;
  if (k->fill) st->fill = k->fill;
  if (k->bold) st->bold = 1;
  if (k->center) st->halign = HA_CENTER;
  if (k->size) st->size = k->size;
  if (k->fmt) snprintf(st->fmt, sizeof st->fmt, "%s", k->fmt);
  if (k->line) {
    st->border[SIDE_B] = BS_THIN;
    st->bcolor[SIDE_B] = k->line;
  }
}
static void look(Sheet *s, const char *ref, Look k) {
  Range g;
  if (parse_ref(ref, &g)) range_style(s, g, look_fn, &k);
}
static CondRule *add_cond(Sheet *s, const char *ref, int type) {
  s->conds = xrealloc(s->conds, sizeof(CondRule) * (size_t)(s->ncond + 1));
  CondRule *c = &s->conds[s->ncond++];
  memset(c, 0, sizeof *c);
  parse_ref(ref, &c->g);
  c->type = type;
  c->rank = 10;
  c->color = c->fill = NO_COLOR;
  return c;
}
static Chart *add_chart(Sheet *s, int type, const char *title, double x, double y, double w, double h) {
  s->charts = xrealloc(s->charts, sizeof(Chart) * (size_t)(s->nchart + 1));
  Chart *c = &s->charts[s->nchart++];
  memset(c, 0, sizeof *c);
  c->type = type;
  c->x = x;
  c->y = y;
  c->w = w;
  c->h = h;
  c->legend = 1;
  snprintf(c->title, sizeof c->title, "%s", title);
  return c;
}
static void add_series(Chart *c, const char *name, const char *cat, const char *val) {
  Series *e = &c->ser[c->nser++];
  snprintf(e->name, 128, "%s", name);
  snprintf(e->cat, 128, "%s", cat);
  snprintf(e->val, 128, "%s", val);
}
Book *sample_book(const char *which) {
  Book *b = book_new(1);
  Sheet *s = b->sheets[0];
  char f[256], a[32];
  s->gridlines = 0;
  if (str_ieq(which, "budget")) {
    static const char *const inc[] = { "Salary|4200|4200", "Side work|600|745", "Interest|15|18" };
    static const char *const ex[] = { "Rent|1350|1350", "Food|620|688", "Utilities|210|194", "Transport|180|166", "Insurance|240|240", "Phone & internet|95|95", "Fun|300|412", "Savings|900|900" };
    book_rename_sheet(b, 0, "Budget");
    put_row(s, 0, 0, "Monthly budget");
    put_row(s, 2, 0, "Income|Planned|Actual|Difference");
    for (int i = 0; i < 3; i++) {
      put_row(s, 3 + i, 0, inc[i]);
      snprintf(f, sizeof f, "=C%d-B%d", 4 + i, 4 + i);
      cell_set_input(s, 3 + i, 3, f);
    }
    put_row(s, 6, 0, "Total income|=SUM(B4:B6)|=SUM(C4:C6)|=C7-B7");
    put_row(s, 8, 0, "Expenses|Planned|Actual|Difference|Used");
    for (int i = 0; i < 8; i++) {
      int r = 10 + i;
      put_row(s, 9 + i, 0, ex[i]);
      snprintf(f, sizeof f, "=B%d-C%d|=C%d/B%d", r, r, r, r);
      put_row(s, 9 + i, 3, f);
    }
    put_row(s, 17, 0, "Total expenses|=SUM(B10:B17)|=SUM(C10:C17)|=B18-C18|=C18/B18");
    put_row(s, 19, 0, "Left over|=B7-B18|=C7-C18");
    put_row(s, 20, 0, "Largest expense|=XLOOKUP(MAX(C10:C17),C10:C17,A10:A17)");
    look(s, "A1", (Look) {
      .bold = 1, .size = 20, .color = 0x1F7A43
    });
    look(s, "A3:D3", (Look) {
      .bold = 1, .fill = 0x1F7A43, .color = 0xFFFFFF
    });
    look(s, "A9:E9", (Look) {
      .bold = 1, .fill = 0x1F7A43, .color = 0xFFFFFF
    });
    look(s, "B4:D20", (Look) {
      .fmt = "#,##0;[Red]-#,##0"
    });
    look(s, "E10:E18", (Look) {
      .fmt = "0%"
    });
    look(s, "A7:D7", (Look) {
      .bold = 1, .fill = 0xE3F1E8
    });
    look(s, "A18:E18", (Look) {
      .bold = 1, .fill = 0xE3F1E8
    });
    look(s, "A20:C20", (Look) {
      .bold = 1, .size = 13
    });
    col_info(s, 0, 1)->w = 150;
    col_info(s, 3, 1)->w = 82;
    row_info(s, 0, 1)->h = 34;
    s->rows[0].fixed = 1;
    add_cond(s, "E10:E17", CR_BAR)->fill = 0x8CC7A1;
    CondRule *k = add_cond(s, "D10:D17", CR_LT);
    strcpy(k->f1, "0");
    k->fill = 0xFFC7CE;
    k->color = 0x9C0006;
    Chart *c = add_chart(s, CH_DOUGHNUT, "Where the money goes", 500, 40, 420, 250);
    add_series(c, "=Budget!$C$9", "Budget!$A$10:$A$17", "Budget!$C$10:$C$17");
    c = add_chart(s, CH_BAR, "Planned and actual", 500, 306, 420, 270);
    add_series(c, "=Budget!$B$9", "Budget!$A$10:$A$17", "Budget!$B$10:$B$17");
    add_series(c, "=Budget!$C$9", "Budget!$A$10:$A$17", "Budget!$C$10:$C$17");
    book_recalc(b);
    return b;
  }
  static const char *const reg[] = { "North", "South", "East", "West" }, *const prod[] = { "Laptop", "Monitor", "Keyboard", "Headset" }, *const who[] = { "Aoki", "Baker", "Chen", "Diaz", "Evans" };
  static const int price[] = { 1180, 340, 85, 120 };
  book_rename_sheet(b, 0, "Dashboard");
  Sheet *d = book_add_sheet(b, "Orders", 1);
  put_row(d, 0, 0, "Date|Region|Product|Sales rep|Units|Unit price|Revenue");
  uint32_t seed = 7;
  for (int i = 0; i < 120; i++) {
    int q[4], r = i + 2;
    for (int k = 0; k < 4; k++) q[k] = (int)((seed = seed * 1103515245u + 12345u) >> 16) & 0xFFFF;
    int p = q[0] % 4;
    snprintf(f, sizeof f, "%.0f|%s|%s|%s|%d|%d|=E%d*F%d", date_serial(2026, 1, 3) + i * 3, reg[q[1] % 4], prod[p], who[q[2] % 5], 2 + q[3] % (p == 0 ? 9 : 30), price[p], r, r);
    put_row(d, i + 1, 0, f);
  }
  look(d, "A1:G1", (Look) {
    .bold = 1, .fill = 0x1F7A43, .color = 0xFFFFFF
  });
  look(d, "A2:A121", (Look) {
    .fmt = "yyyy/m/d"
  });
  look(d, "F2:G121", (Look) {
    .fmt = "#,##0"
  });
  d->frozen_r = 1;
  col_info(d, 0, 1)->w = 88;
  col_info(d, 3, 1)->w = 84;
  add_cond(d, "G2:G121", CR_BAR)->fill = 0x8CC7A1;
  filter_set(d, mk_range(0, 0, 120, 6));
  put_row(s, 0, 0, "Sales dashboard");
  put_row(s, 1, 0, "=\"Orders from \"&TEXT(MIN(Orders!A:A),\"yyyy/m/d\")&\" to \"&TEXT(MAX(Orders!A:A),\"yyyy/m/d\")");
  put_row(s, 3, 0, "Revenue||Orders||Average||Best region");
  put_row(s, 4, 0, "=SUM(Orders!G:G)||=COUNT(Orders!G:G)||=A5/C5||=XLOOKUP(MAX(F9:F12),F9:F12,A9:A12)");
  put_row(s, 7, 0, "Region|Laptop|Monitor|Keyboard|Headset|Total|Share|Trend");
  for (int i = 0; i < 4; i++) {
    int r = 9 + i;
    cell_set_input(s, r - 1, 0, reg[i]);
    for (int c = 1; c < 5; c++) {
      char cn[8];
      col_name(c, cn);
      snprintf(f, sizeof f, "=SUMIFS(Orders!$G:$G,Orders!$B:$B,$A%d,Orders!$C:$C,%s$8)", r, cn);
      cell_set_input(s, r - 1, c, f);
    }
    snprintf(f, sizeof f, "=SUM(B%d:E%d)|=F%d/F$13|=F%d", r, r, r, r);
    put_row(s, r - 1, 5, f);
  }
  put_row(s, 12, 0, "Total|=SUM(B9:B12)|=SUM(C9:C12)|=SUM(D9:D12)|=SUM(E9:E12)|=SUM(F9:F12)|=F13/F$13");
  put_row(s, 14, 0, "Month|Revenue|Running total");
  for (int i = 0; i < 12; i++) {
    int r = 16 + i;
    snprintf(f, sizeof f, "=DATE(2026,%d,1)|=SUMIFS(Orders!$G:$G,Orders!$A:$A,\">=\"&A%d,Orders!$A:$A,\"<\"&EDATE(A%d,1))|=SUM(B$16:B%d)", i + 1, r, r, r);
    put_row(s, r - 1, 0, f);
  }
  look(s, "A1", (Look) {
    .bold = 1, .size = 20, .color = 0x1F7A43
  });
  look(s, "A2", (Look) {
    .color = 0x6B7280
  });
  look(s, "A4:H4", (Look) {
    .color = 0x6B7280
  });
  look(s, "A5:H5", (Look) {
    .bold = 1, .size = 16
  });
  look(s, "A5", (Look) {
    .fmt = "$#,##0"
  });
  look(s, "E5", (Look) {
    .fmt = "$#,##0"
  });
  look(s, "A8:H8", (Look) {
    .bold = 1, .fill = 0x1F7A43, .color = 0xFFFFFF
  });
  look(s, "B9:F13", (Look) {
    .fmt = "#,##0"
  });
  look(s, "G9:G13", (Look) {
    .fmt = "0.0%"
  });
  look(s, "H9:H12", (Look) {
    .fmt = "#,##0"
  });
  look(s, "A9:H12", (Look) {
    .line = 0xD5DAD7
  });
  look(s, "A13:H13", (Look) {
    .bold = 1, .fill = 0xE3F1E8
  });
  look(s, "A15:C15", (Look) {
    .bold = 1, .fill = 0x1F7A43, .color = 0xFFFFFF
  });
  look(s, "A16:A27", (Look) {
    .fmt = "mmm yyyy"
  });
  look(s, "B16:C27", (Look) {
    .fmt = "#,##0", .line = 0xD5DAD7
  });
  look(s, "A16:A27", (Look) {
    .line = 0xD5DAD7
  });
  for (int r = 9; r <= 12; r += 2) {
    snprintf(a, sizeof a, "A%d:H%d", r + 1, r + 1);
    look(s, a, (Look) {
      .fill = 0xF3F8F5
    });
  }
  row_info(s, 0, 1)->h = 34;
  row_info(s, 4, 1)->h = 28;
  s->rows[0].fixed = s->rows[4].fixed = 1;
  col_info(s, 0, 1)->w = 100;
  col_info(s, 2, 1)->w = 104;
  CondRule *k = add_cond(s, "B9:E12", CR_SCALE);
  k->nscale = 3;
  k->scale[0] = 0xFBE9E7;
  k->scale[1] = 0xFFFFFF;
  k->scale[2] = 0x9BD3AE;
  add_cond(s, "H9:H12", CR_ICONS);
  add_cond(s, "B16:B27", CR_BAR)->fill = 0x8CC7A1;
  Chart *c = add_chart(s, CH_COLUMN, "Revenue by region and product", 640, 20, 460, 270);
  for (int i = 1; i < 5; i++) {
    char cn[8], n[32], v[64];
    col_name(i, cn);
    snprintf(n, sizeof n, "=Dashboard!$%s$8", cn);
    snprintf(v, sizeof v, "Dashboard!$%s$9:$%s$12", cn, cn);
    add_series(c, n, "Dashboard!$A$9:$A$12", v);
  }
  c = add_chart(s, CH_PIE, "Share", 330, 302, 290, 250);
  add_series(c, "=Dashboard!$F$8", "Dashboard!$A$9:$A$12", "Dashboard!$F$9:$F$12");
  c = add_chart(s, CH_LINE, "Running total", 640, 302, 460, 250);
  c->legend = 0;
  add_series(c, "=Dashboard!$C$15", "Dashboard!$A$16:$A$27", "Dashboard!$C$16:$C$27");
  book_recalc(b);
  return b;
}
