/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_doc.h - Word 97-2003 (.doc) reader and the OLE2 container below it, in one header.  C99, needs nothing else.
 *
 * Basic usage:
 *	cats_doc d;
 *	if (cats_doc_decode(data, size, &d) == CATS_DOC_OK) {
 *		for (int i = 0; i < d.npar; i++) {
 *			const cats_doc_par *p = &d.par[i];       // paragraph format: p->f, or &p->row->... at the end of a table row
 *			for (int k = p->a; k < p->b; k++) {      // the last character is the mark: 13, 7 (cell) or 12 (section)
 *				uint32_t c = d.text[k];          // code point; 0 = nothing (second half of a pair)
 *				const cats_doc_chr *f = &d.chr[d.cf[k]];
 *			}
 *		}
 *		cats_doc_free(&d);
 *	}
 *	cats_ole o;                                               // any other OLE2 file: .xls, .ppt, .msg ...
 *	if (cats_ole_open(&o, data, size)) { uint8_t *s = cats_ole_get(&o, "Workbook", &n); ... free(s); cats_ole_close(&o); }
 *
 * Lengths are twips (1/20 pt) as in the file.  Positions ("cp") count the UTF-16 units of the file, so text[] and cf[]
 * have one entry for each.  data must stay until cats_doc_free(), pictures point into it.
 * Not read: encrypted files, Word 6/95 and older, revision marks other than "deleted" and "inserted".
 * Damaged input gives an error or a part of the document, never an access outside of a buffer.
 */
#ifndef CATS_DOC_H
#define CATS_DOC_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { CATS_DOC_OK = 0, CATS_DOC_ERR_FORMAT = -2, CATS_DOC_ERR_DAMAGED = -3, CATS_DOC_ERR_ENCRYPTED = -6, CATS_DOC_ERR_OLD = -7 };

/* ---- OLE2 compound file ---- */
typedef struct {
  char name[96];                       /* UTF-8 */
  int type;                            /* 1 storage, 2 stream, 5 root */
  uint32_t start;
  size_t size;
} cats_ole_entry;
typedef struct {
  const uint8_t *p;
  size_t n;
  int shift;                           /* log2 of the sector size */
  uint32_t *fat, *mini, nfat, nmini;
  cats_ole_entry *e;
  int ne;
  uint8_t *ms;                         /* the stream with the small sectors */
  size_t msn;
} cats_ole;

/* ---- the document ---- */
#define CATS_DOC_AUTO 0xFFFFFFFFu        /* automatic colour, no fill; others are 0xRRGGBB */
typedef struct {
  uint16_t font[3];                    /* index into fonts: Latin, East Asian, other */
  uint16_t hps;                        /* half points */
  int16_t space, raise;                /* letter spacing in twips, half points above the line */
  uint16_t scale;                      /* width in percent */
  uint16_t kern;                       /* kerning from this size on, half points; 0 = never */
  uint32_t color, shade, hilite;
  uint8_t b, i, strike, dstrike, u;    /* u: Word's kul - 0 none, 1 single, 2 words, 3 double, 4 dotted, 6 thick, 7 dash ... */
  uint8_t outline, shadow, caps, smallcaps, hidden, va, emph;    /* va: 1 superscript, 2 subscript */
  uint8_t spec, ole, data, del, ins, hint;                /* spec: the character stands for an object; hint 1: East Asian font for shared characters */
  uint8_t sym, brk, pad[2];            /* sym: a character of a symbol font, symc in symf */
  uint16_t symf, symc;
  uint32_t pic;                        /* place in the data stream, for cats_doc_picture() */
} cats_doc_chr;
typedef struct {
  uint32_t color;
  uint8_t width, type, space, none;    /* 1/8 pt; 0 none 1 single 3 double 5 hairline 6 dotted 7 dashed ... ; pt; none: nothing said */
} cats_doc_brc;
typedef struct {
  int32_t pos;
  uint8_t kind, leader;                /* 0 left 1 centre 2 right 3 decimal 4 bar; 0 none 1 dots 2 hyphens 3 line */
} cats_doc_tab;
#define CATS_DOC_TABS 32
typedef struct {
  int istd;                            /* style */
  int32_t left, right, first, before, after, line;       /* line: 1/240 of single if multi, else twips; < 0 exactly */
  int16_t cleft, cright, cfirst, cbefore, cafter;         /* the same in 1/100 of a character or line; 0 = not used */
  uint8_t multi, align;                /* align: 0 left 1 centre 2 right 3 justify 4 distribute */
  uint8_t keep, keepnext, pagebreak, widow, ctx, autobefore, autoafter;
  uint8_t kinsoku, wordwrap, hang, autode, autodn, snap, valign;
  uint8_t in_table, row_end, depth, inner_cell, inner_end, lvl, outline;
  uint16_t list;                       /* 1.. index into lfo, 0 = none */
  int ntab;
  cats_doc_tab tab[CATS_DOC_TABS];
  cats_doc_brc brc[5];                 /* top left bottom right between */
  uint32_t shade;
  int32_t fx, fy, fw, fh, fdx, fdy;    /* frame: place, size, distance of the text */
  uint8_t frame, fpc, fwr;
} cats_doc_pap;
#define CATS_DOC_CELLS 64
typedef struct {
  cats_doc_brc brc[4];                 /* top left bottom right */
  uint32_t shade;
  int16_t pad[4];                      /* margins, -1 = those of the row */
  uint8_t merged, first, vmerge, vfirst, valign;
} cats_doc_cell;
typedef struct {
  int n;
  int32_t x[CATS_DOC_CELLS + 1];       /* edges of the cells from the margin */
  cats_doc_cell c[CATS_DOC_CELLS];
  cats_doc_brc brc[6];                 /* defaults: top left bottom right, inside horizontal, inside vertical */
  int32_t height, gap, indent;         /* height < 0: exactly */
  int16_t pad[4];
  uint8_t align, header, nosplit, fixed, floating;
  int32_t fx, fy;
  uint8_t fpc;
} cats_doc_row;
typedef struct {
  int a, b;
  cats_doc_pap f;
  uint32_t mark;                       /* index into chr: format of the mark */
  cats_doc_row *row;                   /* at the end of a row */
} cats_doc_par;
typedef struct {
  int a, b;
  int32_t w, h, left, right, top, bottom, header, footer, gutter, cols, gap, pitch, cspace;    /* cspace: 1/4096 pt added to a character */
  int32_t cw[16], cg[16];
  uint8_t brk, landscape, title, sep, grid, vertical, valign, uneven, restart, nfc;       /* brk 0 continuous 1 column 2 page 3 even 4 odd; grid 0 none 1 lines+chars 2 lines 3 exact */
  int page0;
} cats_doc_sec;
typedef struct {
  char name[96];
  int sti, kind, based;                /* sti: number of the built-in style; kind 1 paragraph 2 character 3 table */
  cats_doc_pap pap;
  cats_doc_chr chr;
  uint8_t ready;
  const uint8_t *upx[2];
  int nupx[2];
} cats_doc_style;
typedef struct {
  int start, nfc, align, follow;       /* nfc 0 1,2,3 ... 23 bullet 255 none; follow 0 tab 1 space 2 nothing */
  uint16_t text[64];                   /* 0..8 stand for the number of that level */
  int ntext;
  const uint8_t *papx, *chpx;
  int npapx, nchpx, legal;
} cats_doc_lvl;
typedef struct {
  int id, simple;
  cats_doc_lvl l[9];
} cats_doc_list;
typedef struct {
  int id, list;                        /* list: index into lists or -1 */
  struct {
    int on, start;
    cats_doc_lvl *l;
  } over[9];
} cats_doc_lfo;
typedef struct {
  int cp, hdr;                         /* where it is anchored; hdr: cp counts in the headers */
  int32_t spid, x0, y0, x1, y1;
  uint8_t hrel, vrel, wrap, side, below;                 /* relative to 0 margin 1 page 2 column/paragraph; wrap 0 around 1 top+bottom 2 square 3 none 4 tight 5 through */
} cats_doc_anchor;
typedef struct {
  int32_t spid, type, parent, flags;             /* parent: index of the group or -1 */
  int32_t x0, y0, x1, y1;              /* in a group: in its coordinates */
  int32_t gx0, gy0, gx1, gy1;          /* a group: the coordinates of its children */
  int32_t rot;                         /* 1/65536 degree */
  int blip, text;                      /* 1.. picture; 1.. text box, see txbx */
  uint32_t fill, line, fillop;
  int32_t lw;                          /* EMU */
  uint8_t filled, lined, group, dash, a0, a1, flipx, flipy, anchor, hdr;
  int32_t ins[4];                      /* margins of the text, EMU */
  int32_t adj[4];
  int32_t crop[4];                     /* top bottom left right, 1/65536 */
  char *wordart;                       /* UTF-8 */
  char wafont[64];
  int wasize;
  const uint8_t *vert, *segs;          /* free form: IMsoArray data */
  int nvert, nsegs;
  int32_t geo[4];
} cats_doc_shape;
typedef struct {
  const uint8_t *data;                 /* the file itself: png, jpg, dib, wmf, emf, pict, tif */
  size_t size;
  char type[5];
  int packed;                          /* wmf, emf, pict: data is a zlib stream; raw is the size unpacked */
  size_t raw;
  int32_t w, h;                        /* shown size, twips */
  int32_t crop[4];                     /* left top right bottom, twips of the original */
  int32_t bounds[4];
} cats_doc_pic;
enum { CATS_DOC_MAIN, CATS_DOC_FOOTNOTES, CATS_DOC_HEADERS, CATS_DOC_COMMENTS, CATS_DOC_ENDNOTES, CATS_DOC_TEXTBOXES, CATS_DOC_HDRBOXES, CATS_DOC_STORIES };
typedef struct {
  uint32_t *text;
  uint16_t *cf;
  int n;
  int story[CATS_DOC_STORIES + 1];     /* where each part of the text starts */
  cats_doc_chr *chr;
  int nchr;
  cats_doc_par *par;
  int npar;
  cats_doc_sec *sec;
  int nsec;
  cats_doc_style *sty;
  int nsty;
  char (*font)[96];
  uint8_t *fontkind;                   /* bits 0-1 pitch, 4-6 family: 1 roman 2 swiss 3 modern */
  int nfont;
  cats_doc_list *list;
  int nlist;
  cats_doc_lfo *lfo;
  int nlfo;
  int *hdr, nhdr;                      /* starts of the header texts, 6 for notes, then 6 per section: even odd header, even odd footer, first header, first footer */
  int *fnref, *fntxt, nfn, *enref, *entxt, nen;
  int *txbx, ntxbx, *hdrtxbx, nhdrtxbx;                   /* starts of the texts of the boxes */
  cats_doc_anchor *anc;
  int nanc;
  cats_doc_shape *shp;
  int nshp;
  int deftab;                          /* twips */
  int press;                           /* 1 punctuation may be squeezed to fit a line, 2 kana too */
  uint16_t compat;                     /* bits of the document properties */
  int facing, gridh, gridv;
  uint8_t *main_, *table, *data;       /* streams */
  size_t nmain, ntable, ndata;
  const uint8_t *bse[2048];
  int nbse;
} cats_doc;

#ifdef __cplusplus
extern "C" {
#endif
static int cats_ole_open(cats_ole *o, const uint8_t *p, size_t n);
static uint8_t *cats_ole_get(const cats_ole *o, const char *name, size_t *n);       /* malloc'd, 1 zero byte behind; NULL = not there */
static void cats_ole_close(cats_ole *o);
static int cats_doc_decode(const uint8_t *p, size_t n, cats_doc *d);
static void cats_doc_free(cats_doc *d);
static int cats_doc_picture(const cats_doc *d, uint32_t pic, cats_doc_pic *o);      /* one in the text */
static int cats_doc_blip(const cats_doc *d, int blip, cats_doc_pic *o);             /* one of a shape */
static void cats_doc_level(const cats_doc *d, const cats_doc_lvl *l, cats_doc_pap *p, cats_doc_chr *c);    /* what a list level changes */
static const cats_doc_lvl *cats_doc_list_level(const cats_doc *d, int list, int lvl);      /* list as in cats_doc_pap; NULL = none */
#ifdef __cplusplus
}
#endif

/* ---- implementation ---- */
#define CD_U16(p) ((uint32_t)((p)[0] | (p)[1] << 8))
#define CD_I16(p) ((int16_t)CD_U16(p))
#define CD_U32(p) ((uint32_t)(p)[0] | (uint32_t)(p)[1] << 8 | (uint32_t)(p)[2] << 16 | (uint32_t)(p)[3] << 24)
#define CD_I32(p) ((int32_t)CD_U32(p))

static size_t cd_u8put(char *o, uint32_t c) {
  if (c < 0x80) return o[0] = (char)c, 1;
  if (c < 0x800) return o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
  if (c < 0x10000) return o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
  return o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)), o[3] = (char)(0x80 | (c & 63)), 4;
}
/* n UTF-16 units, up to a zero, as UTF-8 */
static void cd_utf8(const uint8_t *p, size_t n, char *o, size_t cap) {
  size_t i, k = 0;
  for (i = 0; i < n && k + 5 < cap; i++) {
    uint32_t c = CD_U16(p + 2 * i);
    if (!c) break;
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
      c = 0x10000 + ((c & 0x3FF) << 10) + (CD_U16(p + 2 * i + 2) & 0x3FF);
      i++;
    }
    k += cd_u8put(o + k, c);
  }
  o[k] = 0;
}

static const uint8_t *cd_sector(const cats_ole *o, uint32_t s) {
  size_t at = ((size_t)s + 1) << o->shift, z = (size_t)1 << o->shift;
  return s < 0xFFFFFFF0u && at < o->n && o->n - at >= z ? o->p + at : NULL;
}
/* Follows a chain; a file cut off at its end keeps what is there. */
static uint8_t *cd_chain(const cats_ole *o, uint32_t s, size_t size, size_t *got) {
  size_t z = (size_t)1 << o->shift, n = 0, at;
  uint8_t *b;
  if (size > o->n) size = o->n;
  if (!(b = (uint8_t *)calloc(1, size + 1))) return NULL;
  while (n < size && s < 0xFFFFFFF0u) {
    size_t k = size - n < z ? size - n : z;
    at = ((size_t)s + 1) << o->shift;
    if (at >= o->n) break;
    if (k > o->n - at) k = o->n - at;
    memcpy(b + n, o->p + at, k);
    n += k;
    s = s < o->nfat ? o->fat[s] : 0xFFFFFFFEu;
  }
  *got = n;
  return b;
}
static void cats_ole_close(cats_ole *o) {
  free(o->fat);
  free(o->mini);
  free(o->e);
  free(o->ms);
  memset(o, 0, sizeof *o);
}
static int cats_ole_open(cats_ole *o, const uint8_t *p, size_t n) {
  uint32_t i, k, nsec, s, per, cap;
  size_t got;
  uint8_t *b;
  memset(o, 0, sizeof *o);
  if (n < 1024 || memcmp(p, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return 0;
  o->p = p;
  o->n = n;
  o->shift = (int)CD_U16(p + 30);
  if (o->shift != 9 && o->shift != 12) return 0;
  per = 1u << (o->shift - 2);
  cap = (uint32_t)(n >> o->shift) + 1;
  nsec = CD_U32(p + 44);
  if (nsec > cap / per + 2) nsec = cap / per + 2;
  if (!(o->fat = (uint32_t *)malloc(((size_t)nsec * per + 1) * 4))) return cats_ole_close(o), 0;
  const uint8_t *dif = p + 76, *q;
  uint32_t left = 109, next = CD_U32(p + 68), guard = 0;
  for (i = 0; i < nsec; i++) {
    if (!left) {
      if (!(q = cd_sector(o, next)) || ++guard > cap) break;
      dif = q;
      left = per - 1;
      next = CD_U32(q + 4 * (per - 1));
    }
    s = CD_U32(dif);
    dif += 4;
    left--;
    q = cd_sector(o, s);
    for (k = 0; k < per; k++) o->fat[o->nfat++] = q ? CD_U32(q + 4 * k) : 0xFFFFFFFFu;
  }
  if ((b = cd_chain(o, CD_U32(p + 48), n, &got))) {                 /* directory */
    o->e = (cats_ole_entry *)calloc(got / 128 + 1, sizeof *o->e);
    for (i = 0; o->e && i < got / 128; i++) {
      const uint8_t *d = b + 128 * i;
      cats_ole_entry *e = &o->e[o->ne];
      uint32_t len = CD_U16(d + 64);
      if (!d[66] || len > 64) continue;
      cd_utf8(d, len / 2, e->name, sizeof e->name);
      e->type = d[66];
      e->start = CD_U32(d + 116);
      e->size = CD_U32(d + 120);
      o->ne++;
      if (e->type == 5 && !o->ms) o->ms = cd_chain(o, e->start, e->size, &o->msn);
    }
    free(b);
  }
  if ((b = cd_chain(o, CD_U32(p + 60), (size_t)CD_U32(p + 64) << o->shift, &got))) {
    o->mini = (uint32_t *)malloc(got + 4);
    for (i = 0; o->mini && i < got / 4; i++) o->mini[o->nmini++] = CD_U32(b + 4 * i);
    free(b);
  }
  if (o->ne > 0) return 1;
  cats_ole_close(o);
  return 0;
}
static uint8_t *cats_ole_get(const cats_ole *o, const char *name, size_t *n) {
  int i;
  *n = 0;
  for (i = 0; i < o->ne; i++) if (o->e[i].type == 2 && !strcmp(o->e[i].name, name)) {
      const cats_ole_entry *e = &o->e[i];
      if (e->size >= CD_U32(o->p + 56)) return cd_chain(o, e->start, e->size, n);
      uint8_t *b = (uint8_t *)calloc(1, e->size + 1);
      uint32_t s = e->start;
      while (b && *n < e->size && (size_t)s * 64 < o->msn) {
        size_t k = e->size - *n < 64 ? e->size - *n : 64;
        if (k > o->msn - (size_t)s * 64) k = o->msn - (size_t)s * 64;
        memcpy(b + *n, o->ms + (size_t)s * 64, k);
        *n += k;
        s = s < o->nmini ? o->mini[s] : 0xFFFFFFFEu;
      }
      return b;
    }
  return NULL;
}

/* A range of the table stream named in the header of the document; NULL if it is empty or not inside. */
static const uint8_t *cd_fib(const cats_doc *d, int k, size_t *n) {
  size_t at = 0x9A + 8 * (size_t)k, fc, lcb;
  *n = 0;
  if (at + 8 > d->nmain || k >= (int)CD_U16(d->main_ + 0x98)) return NULL;
  fc = CD_U32(d->main_ + at);
  lcb = CD_U32(d->main_ + at + 4);
  if (!lcb || fc >= d->ntable) return NULL;
  *n = lcb < d->ntable - fc ? lcb : d->ntable - fc;
  return d->table + fc;
}
/* The positions of a PLC with entries of z bytes; *data gets the entries. Returns how many entries there are. */
static int cd_plc(const cats_doc *d, int k, size_t z, const uint8_t **pos, const uint8_t **data) {
  size_t n;
  const uint8_t *p = cd_fib(d, k, &n);
  if (!p || n < 4) return 0;
  n = (n - 4) / (4 + z);
  *pos = p;
  *data = p + 4 * (n + 1);
  return (int)n;
}

static const uint32_t cd_ico[17] = { CATS_DOC_AUTO, 0, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0 };
static uint32_t cd_color(const uint8_t *p) {
  return p[3] ? CATS_DOC_AUTO : (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}
/* A pattern of two colours as the one colour it looks like. */
static uint32_t cd_shade(uint32_t fore, uint32_t back, int pat) {
  static const uint8_t pc[] = { 0, 100, 5, 10, 20, 25, 30, 40, 50, 60, 70, 75, 80, 90 };
  static const uint8_t half[] = { 2, 7, 12, 15, 17, 22, 27, 32, 35, 37, 42, 45, 47, 52, 55, 57, 62, 65, 67, 72, 77, 82, 85, 87, 92, 95, 97 };
  int v = pat < 14 ? pc[pat] : pat >= 35 && pat < 62 ? half[pat - 35] : pat == 0xFFFF ? 0 : pat < 20 ? 50 : 25, k;
  uint32_t r = 0;
  if (pat == 0xFFFF || (!v && back == CATS_DOC_AUTO)) return CATS_DOC_AUTO;
  if (fore == CATS_DOC_AUTO) fore = 0;
  if (back == CATS_DOC_AUTO) back = 0xFFFFFF;
  for (k = 0; k < 24; k += 8) r |= (uint32_t)(((int)(fore >> k & 255) * v + (int)(back >> k & 255) * (100 - v) + 50) / 100) << k;
  return r;
}
static uint32_t cd_shd80(const uint8_t *p) {
  uint32_t v = CD_U16(p);
  if (v == 0xFFFF) return CATS_DOC_AUTO;
  return cd_shade((v & 31) < 17 ? cd_ico[v & 31] : CATS_DOC_AUTO, (v >> 5 & 31) < 17 ? cd_ico[v >> 5 & 31] : CATS_DOC_AUTO, (int)(v >> 10));
}
static uint32_t cd_shd(const uint8_t *p) {
  return cd_shade(cd_color(p), cd_color(p + 4), (int)CD_U16(p + 8));
}
static cats_doc_brc cd_brc80(const uint8_t *p) {
  cats_doc_brc b;
  memset(&b, 0, sizeof b);
  if (CD_U32(p) == 0xFFFFFFFFu) return b.none = 1, b;
  b.width = p[0];
  b.type = p[1];
  b.color = p[2] < 17 ? cd_ico[p[2]] : CATS_DOC_AUTO;
  b.space = p[3] & 31;
  return b;
}
static cats_doc_brc cd_brc(const uint8_t *p) {
  cats_doc_brc b;
  memset(&b, 0, sizeof b);
  if (CD_U32(p + 4) == 0xFFFFFFFFu) return b.none = 1, b;
  b.color = cd_color(p);
  b.width = p[4];
  b.type = p[5];
  b.space = p[6] & 31;
  return b;
}

/* Steps through a list of changes (sprm). Returns the code or 0 at the end; *a its operand, *n the size of that. */
static uint32_t cd_sprm(const uint8_t **p, const uint8_t *e, const uint8_t **a, int *n) {
  static const int8_t size[8] = { 1, 1, 2, 4, 2, 2, -1, 3 };
  uint32_t s;
  if (e - *p < 3) return 0;
  s = CD_U16(*p);
  *p += 2;
  *n = size[s >> 13];
  if (*n < 0) {
    if (s == 0xD608) {
      if (e - *p < 2) return 0;
      *n = (int)CD_U16(*p) - 1;
      *p += 2;
    } else if (s == 0xC615 && **p == 255) {
      const uint8_t *q = *p + 1;
      if (q >= e) return 0;
      q += 1 + 4 * *q;
      if (q >= e) return 0;
      *n = (int)(q + 1 + 3 * *q - (*p + 1));
      ++*p;
    } else *n = *(*p)++;
  }
  if (*n < 0 || e - *p < *n) return 0;
  *a = *p;
  *p += *n;
  return s ? s : 1;
}

static uint8_t cd_flag(uint8_t v, uint8_t base) {
  return v == 128 ? base : v == 129 ? !base : v != 0;
}
static const cats_doc_style *cd_style(cats_doc *d, int istd, int depth);
static void cd_chp(cats_doc *d, cats_doc_chr *c, const cats_doc_chr *base, const uint8_t *p, int len) {
  const uint8_t *e = p + len, *a;
  uint32_t s;
  int n;
  while ((s = cd_sprm(&p, e, &a, &n))) switch (s) {
      case 0x0800: c->del = a[0] != 0; break;
      case 0x0801: c->ins = a[0] != 0; break;
      case 0x0806: c->data = a[0]; break;
      case 0x080A: c->ole = a[0]; break;
      case 0x0855: c->spec = a[0]; break;
      case 0x0835: c->b = cd_flag(a[0], base->b); break;
      case 0x0836: c->i = cd_flag(a[0], base->i); break;
      case 0x0837: c->strike = cd_flag(a[0], base->strike); break;
      case 0x0838: c->outline = cd_flag(a[0], base->outline); break;
      case 0x0839: c->shadow = cd_flag(a[0], base->shadow); break;
      case 0x083A: c->smallcaps = cd_flag(a[0], base->smallcaps); break;
      case 0x083B: c->caps = cd_flag(a[0], base->caps); break;
      case 0x083C: c->hidden = cd_flag(a[0], base->hidden); break;
      case 0x2A53: c->dstrike = a[0]; break;
      case 0x2A0C: c->hilite = a[0] && a[0] < 17 ? cd_ico[a[0]] : CATS_DOC_AUTO; break;
      case 0x2A3E: c->u = a[0]; break;
      case 0x2A42: c->color = a[0] < 17 ? cd_ico[a[0]] : CATS_DOC_AUTO; break;
      case 0x6870: c->color = cd_color(a); break;
      case 0x2A48: c->va = a[0] < 3 ? a[0] : 0; break;
      case 0x2A34: c->emph = a[0]; break;
      case 0x4A43: c->hps = (uint16_t)CD_U16(a); break;
      case 0x4845: c->raise = CD_I16(a); break;
      case 0x484B: c->kern = (uint16_t)CD_U16(a); break;
      case 0x8840: c->space = CD_I16(a); break;
      case 0x4852: c->scale = (uint16_t)CD_U16(a); break;
      case 0x4A4F: c->font[0] = (uint16_t)CD_U16(a); break;
      case 0x4A50: c->font[1] = (uint16_t)CD_U16(a); break;
      case 0x4A51: c->font[2] = (uint16_t)CD_U16(a); break;
      case 0x286F: c->hint = a[0]; break;
      case 0x4866: c->shade = cd_shd80(a); break;
      case 0xCA71: if (n >= 10) c->shade = cd_shd(a); break;
      case 0x6A03: c->pic = CD_U32(a); c->spec = 1; break;
      case 0x6A09: c->sym = 1; c->spec = 1; c->symf = (uint16_t)CD_U16(a); c->symc = (uint16_t)CD_U16(a + 2); break;
      case 0x2A33: {                                        /* back to the paragraph style */
        uint8_t spec = c->spec;
        *c = *base;
        c->spec = spec;
        break;
      }
      case 0x4A30: {
        const cats_doc_style *t = cd_style(d, (int)CD_U16(a), 0);
        int i;
        if (t && t->kind == 2) for (i = 0; i < 2; i++) if (t->upx[0] && !i) {
              cats_doc_chr b = *c;
              if (t->based >= 0 && t->based < d->nsty && t->based != (int)CD_U16(a)) {
                const cats_doc_style *u = cd_style(d, t->based, 0);
                if (u && u->kind == 2 && u->upx[0] && u->nupx[0] < 600) {
                  const uint8_t *q = u->upx[0];
                  uint32_t z = 0;
                  const uint8_t *g, *h = q;
                  int m;
                  while ((z = cd_sprm(&h, q + u->nupx[0], &g, &m)) && z != 0x4A30) {}
                  if (!z) cd_chp(d, c, &b, q, u->nupx[0]);
                }
              }
              const uint8_t *g, *h = t->upx[0];
              uint32_t z;
              int m;
              while ((z = cd_sprm(&h, t->upx[0] + t->nupx[0], &g, &m)) && z != 0x4A30) {}
              if (!z) cd_chp(d, c, &b, t->upx[0], t->nupx[0]);       /* a style never names a style: no recursion */
            }
        break;
      }
    }
}

static void cd_tab_del(cats_doc_pap *f, int32_t pos, int tol) {
  int i, k = 0;
  for (i = 0; i < f->ntab; i++) if (abs(f->tab[i].pos - pos) > tol) f->tab[k++] = f->tab[i];
  f->ntab = k;
}
static void cd_tab_add(cats_doc_pap *f, int32_t pos, int tbd) {
  int i;
  cd_tab_del(f, pos, 0);
  if (f->ntab >= CATS_DOC_TABS) return;
  for (i = f->ntab++; i > 0 && f->tab[i - 1].pos > pos; i--) f->tab[i] = f->tab[i - 1];
  f->tab[i].pos = pos;
  f->tab[i].kind = tbd & 7;
  f->tab[i].leader = tbd >> 3 & 7;
}
static int cd_cell(const cats_doc_row *r, int i) {
  return i >= 0 && i < r->n;
}
static void cd_row_op(cats_doc_row *r, uint32_t s, const uint8_t *a, int n) {
  int i, k;
  switch (s) {
    case 0x5400: case 0x548A: r->align = (uint8_t)CD_U16(a); break;
    case 0x9601: if (r->n) {
        int32_t dx = CD_I16(a) - (r->x[0] + r->gap);
        for (i = 0; i <= r->n; i++) r->x[i] += dx;
      }
      r->indent = CD_I16(a);
      break;
    case 0x9602: if (r->n) r->x[0] += r->gap - CD_I16(a);
      r->gap = CD_I16(a);
      break;
    case 0x9407: r->height = CD_I16(a); break;
    case 0x3403: case 0x3466: r->nosplit = a[0]; break;
    case 0x3404: r->header = a[0]; break;
    case 0x3615: r->fixed = !a[0]; break;
    case 0x360D: r->floating = 1; r->fpc = a[0]; break;
    case 0x940E: r->fx = CD_I16(a); break;
    case 0x940F: r->fy = CD_I16(a); break;
    case 0xD608: {
      if (n < 1) return;
      k = a[0];
      if (k > CATS_DOC_CELLS - 1 || n < 1 + 2 * (k + 1)) return;
      r->n = k;
      for (i = 0; i <= k; i++) r->x[i] = CD_I16(a + 1 + 2 * i);
      const uint8_t *q = a + 1 + 2 * (k + 1);
      for (i = 0; i < k; i++) {
        cats_doc_cell *c = &r->c[i];
        memset(c, 0, sizeof *c);
        c->shade = CATS_DOC_AUTO;
        c->pad[0] = c->pad[1] = c->pad[2] = c->pad[3] = -1;
        int j;
        for (j = 0; j < 4; j++) c->brc[j].none = 1;
        if (q + 20 > a + n) continue;
        uint32_t g = CD_U16(q);
        c->first = g & 1;
        c->merged = g >> 1 & 1;
        c->vmerge = g >> 5 & 1;
        c->vfirst = g >> 6 & 1;
        c->valign = g >> 7 & 3;
        for (j = 0; j < 4; j++) c->brc[j] = cd_brc80(q + 4 + 4 * j);
        q += 20;
      }
      break;
    }
    case 0xD609: for (i = 0; i < r->n && 2 * i + 2 <= n; i++) r->c[i].shade = cd_shd80(a + 2 * i); break;
    case 0xD612: case 0xD616: case 0xD60C:
      k = s == 0xD616 ? 22 : s == 0xD60C ? 44 : 0;
      for (i = 0; i + k < r->n && 10 * i + 10 <= n; i++) r->c[i + k].shade = cd_shd(a + 10 * i);
      break;
    case 0xD605: for (i = 0; i < 6 && 4 * i + 4 <= n; i++) r->brc[i] = cd_brc80(a + 4 * i); break;
    case 0xD613: for (i = 0; i < 6 && 8 * i + 8 <= n; i++) r->brc[i] = cd_brc(a + 8 * i); break;
    case 0xD61A: case 0xD61B: case 0xD61C: case 0xD61D:     /* colours of the cells' borders */
      for (i = 0; i < r->n && 4 * i + 4 <= n; i++) r->c[i].brc[s - 0xD61A].color = cd_color(a + 4 * i);
      break;
    case 0xD620: case 0xD62F: {
      cats_doc_brc b;
      if (n < (s == 0xD620 ? 7 : 11)) return;
      b = s == 0xD620 ? cd_brc80(a + 3) : cd_brc(a + 3);
      for (i = a[0]; i < a[1] && cd_cell(r, i); i++) for (k = 0; k < 4; k++) if (a[2] >> k & 1) r->c[i].brc[k] = b;
      break;
    }
    case 0xD62B: if (n >= 2 && cd_cell(r, a[0])) {
        r->c[a[0]].vmerge = a[1] != 0;
        r->c[a[0]].vfirst = a[1] == 3;
      }
      break;
    case 0xD62C: if (n >= 3) for (i = a[0]; i < a[1] && cd_cell(r, i); i++) r->c[i].valign = a[2]; break;
    case 0x7623: for (i = a[0]; i < a[1] && cd_cell(r, i); i++) {
        int32_t dx = (int32_t)CD_U16(a + 2) - (r->x[i + 1] - r->x[i]);
        for (k = i + 1; k <= r->n; k++) r->x[k] += dx;
      }
      break;
    case 0x7621: {                                         /* new cells */
      int at = a[0], m = a[1], w = (int)CD_U16(a + 2);
      if (at > r->n) at = r->n;
      if (r->n + m > CATS_DOC_CELLS - 1) return;
      memmove(&r->c[at + m], &r->c[at], sizeof *r->c * (size_t)(r->n - at));
      memmove(&r->x[at + m], &r->x[at], sizeof *r->x * (size_t)(r->n - at + 1));
      for (i = 0; i < m; i++) {
        memset(&r->c[at + i], 0, sizeof *r->c);
        r->c[at + i].shade = CATS_DOC_AUTO;
        for (k = 0; k < 4; k++) r->c[at + i].pad[k] = -1, r->c[at + i].brc[k].none = 1;
        r->x[at + i] = r->x[at + m] + w * i;
      }
      for (i = at + m; i <= r->n + m; i++) r->x[i] += w * m;
      r->n += m;
      break;
    }
    case 0x5622: {
      int f = a[0], l = a[1] < r->n ? a[1] : r->n;
      if (f >= l) return;
      memmove(&r->c[f], &r->c[l], sizeof *r->c * (size_t)(r->n - l));
      memmove(&r->x[f], &r->x[l], sizeof *r->x * (size_t)(r->n - l + 1));
      r->n -= l - f;
      break;
    }
    case 0x5624: for (i = a[0]; i < a[1] && cd_cell(r, i); i++) {
        r->c[i].first = i == a[0];
        r->c[i].merged = i != a[0];
      }
      break;
    case 0x5625: for (i = a[0]; i < a[1] && cd_cell(r, i); i++) r->c[i].first = r->c[i].merged = 0; break;
    case 0xD632: case 0xD634:
      if (n >= 6 && a[3] == 3) for (k = 0; k < 4; k++) if (a[2] >> k & 1) {
            if (s == 0xD634) r->pad[k] = CD_I16(a + 4);
            else for (i = a[0]; i < a[1] && cd_cell(r, i); i++) r->c[i].pad[k] = CD_I16(a + 4);
          }
      break;
  }
}
static void cd_row_init(cats_doc_row *r) {
  int i;
  memset(r, 0, sizeof *r);
  for (i = 0; i < 6; i++) r->brc[i].none = 1;
  for (i = 0; i < 4; i++) r->pad[i] = -1;
}
static void cd_papx(const cats_doc *d, cats_doc_pap *f, cats_doc_row *r, const uint8_t *p, int len, int depth) {
  const uint8_t *e = p + len, *a;
  uint32_t s;
  int n, i;
  while ((s = cd_sprm(&p, e, &a, &n))) switch (s) {
      case 0x2403: case 0x2461: f->align = a[0] > 4 ? 3 : a[0]; break;
      case 0x2405: f->keep = a[0]; break;
      case 0x2406: f->keepnext = a[0]; break;
      case 0x2407: f->pagebreak = a[0]; break;
      case 0x260A: f->lvl = a[0] > 8 ? 8 : a[0]; break;
      case 0x460B: f->list = (uint16_t)(CD_U16(a) == 0xF801 ? 0 : CD_U16(a)); break;
      case 0x840F: case 0x845E: f->left = CD_I16(a); f->cleft = 0; break;
      case 0x840E: case 0x845D: f->right = CD_I16(a); f->cright = 0; break;
      case 0x8411: case 0x8460: f->first = CD_I16(a); f->cfirst = 0; break;
      case 0x4610: case 0x465F: f->left += CD_I16(a); if (f->left < 0) f->left = 0; break;
      case 0x4455: f->cright = CD_I16(a); break;
      case 0x4456: f->cleft = CD_I16(a); break;
      case 0x4457: f->cfirst = CD_I16(a); break;
      case 0x4458: f->cbefore = CD_I16(a); break;
      case 0x4459: f->cafter = CD_I16(a); break;
      case 0x6412: f->line = CD_I16(a); f->multi = CD_I16(a + 2) != 0; break;
      case 0xA413: f->before = (int32_t)CD_U16(a); f->cbefore = 0; break;
      case 0xA414: f->after = (int32_t)CD_U16(a); f->cafter = 0; break;
      case 0x245B: f->autobefore = a[0]; break;
      case 0x245C: f->autoafter = a[0]; break;
      case 0x246D: f->ctx = a[0]; break;
      case 0x2416: f->in_table = a[0]; if (a[0] && !f->depth) f->depth = 1; break;
      case 0x2417: f->row_end = a[0]; break;
      case 0x6649: f->depth = (uint8_t)(CD_I32(a) < 0 ? 0 : CD_I32(a) > 9 ? 9 : CD_I32(a)); break;
      case 0x244B: f->inner_cell = a[0]; break;
      case 0x244C: f->inner_end = a[0]; break;
      case 0x2431: f->widow = a[0]; break;
      case 0x2433: f->kinsoku = a[0]; break;
      case 0x2434: f->wordwrap = a[0]; break;
      case 0x2435: f->hang = a[0]; break;
      case 0x2437: f->autode = a[0]; break;
      case 0x2438: f->autodn = a[0]; break;
      case 0x4439: f->valign = (uint8_t)CD_U16(a); break;
      case 0x2447: f->snap = a[0]; break;
      case 0x2640: f->outline = a[0]; break;
      case 0x8418: f->fx = CD_I16(a); f->frame = 1; break;
      case 0x8419: f->fy = CD_I16(a); f->frame = 1; break;
      case 0x841A: f->fw = CD_I16(a); f->frame = 1; break;
      case 0x442B: f->fh = (int32_t)CD_U16(a); f->frame = 1; break;
      case 0x261B: f->fpc = a[0]; f->frame = 1; break;
      case 0x2423: f->fwr = a[0]; break;
      case 0x842F: f->fdx = CD_I16(a); break;
      case 0x842E: f->fdy = CD_I16(a); break;
      case 0x6424: case 0x6425: case 0x6426: case 0x6427: case 0x6428: f->brc[s - 0x6424] = cd_brc80(a); break;
      case 0xC64E: case 0xC64F: case 0xC650: case 0xC651: case 0xC652: if (n >= 8) f->brc[s - 0xC64E] = cd_brc(a); break;
      case 0x442D: f->shade = cd_shd80(a); break;
      case 0xC64D: if (n >= 10) f->shade = cd_shd(a); break;
      case 0xC60D: case 0xC615: {
        int del, add, tol = s == 0xC615;
        const uint8_t *q = a, *z = a + n, *t;
        if (q >= z) break;
        del = *q++;
        t = q + 2 * del * (tol ? 2 : 1);
        if (t >= z) break;
        for (i = 0; i < del; i++) cd_tab_del(f, CD_I16(q + 2 * i), tol ? CD_I16(q + 2 * del + 2 * i) : 0);
        add = *t++;
        if (z - t < 3 * add) break;
        for (i = 0; i < add; i++) cd_tab_add(f, CD_I16(t + 2 * i), t[2 * add + i]);
        break;
      }
      case 0x6645: case 0x6646: {                            /* the changes are too many and lie in the data stream */
        size_t at = CD_U32(a), m;
        if (depth || !d->data || at + 2 > d->ndata) break;
        m = CD_U16(d->data + at);
        if (m > d->ndata - at - 2) m = d->ndata - at - 2;
        cd_papx(d, f, r, d->data + at + 2, (int)m, 1);
        break;
      }
      default: if (r && (s >> 10 & 7) == 5) cd_row_op(r, s, a, n);
    }
}
static void cd_pap_init(cats_doc_pap *f) {
  memset(f, 0, sizeof *f);
  f->line = 240;
  f->multi = 1;
  f->widow = f->kinsoku = f->wordwrap = f->hang = f->autode = f->autodn = f->snap = 1;
  f->valign = 4;
  f->outline = 9;
  f->shade = CATS_DOC_AUTO;
}
static void cd_chr_init(cats_doc_chr *c) {
  memset(c, 0, sizeof *c);
  c->hps = 20;
  c->scale = 100;
  c->color = c->shade = c->hilite = CATS_DOC_AUTO;
}
static const cats_doc_style *cd_style(cats_doc *d, int istd, int depth) {
  cats_doc_style *s;
  if (istd < 0 || istd >= d->nsty) return NULL;
  s = &d->sty[istd];
  if (s->ready) return s;
  const cats_doc_style *b = depth < 12 && s->based != istd ? cd_style(d, s->based, depth + 1) : NULL;
  if (s->ready) return s;
  if (b) {
    s->pap = b->pap;
    s->chr = b->chr;
  }
  s->pap.istd = istd;
  s->ready = 1;
  if (s->kind == 1) {
    cats_doc_chr base = s->chr;
    if (s->upx[0]) cd_papx(d, &s->pap, NULL, s->upx[0], s->nupx[0], 0);
    if (s->upx[1]) cd_chp(d, &s->chr, &base, s->upx[1], s->nupx[1]);
  }
  return s;
}
static void cd_styles(cats_doc *d) {
  size_t n, at, z, k;
  const uint8_t *p = cd_fib(d, 1, &n), *q, *e;
  int i, j;
  if (!p || n < 20) return;
  at = 2 + CD_U16(p);
  d->nsty = (int)CD_U16(p + 2);
  z = CD_U16(p + 4);
  if (!(d->sty = (cats_doc_style *)calloc((size_t)d->nsty + 1, sizeof *d->sty))) {
    d->nsty = 0;
    return;
  }
  for (i = 0; i < d->nsty; i++) {
    cats_doc_style *s = &d->sty[i];
    s->based = -1;
    s->sti = 0xFFF;
    cd_pap_init(&s->pap);
    cd_chr_init(&s->chr);
    for (j = 0; j < 3; j++) s->chr.font[j] = (uint16_t)(at >= 20 ? CD_U16(p + 14 + 2 * j) : 0);
    if (at + 2 > n) continue;
    k = CD_U16(p + at);
    at += 2;
    if (!k) continue;
    if (k > n - at) k = n - at;
    q = p + at;
    e = q + k;
    at += k + (k & 1);
    if (k < z + 2 || z < 8) continue;
    s->sti = (int)CD_U16(q) & 0xFFF;
    s->kind = q[2] & 15;
    s->based = (int)(CD_U16(q + 2) >> 4);
    if (s->based == 0xFFF) s->based = -1;
    j = q[4] & 15;                                           /* parts */
    q += z;
    k = CD_U16(q);
    if ((size_t)(e - q) < 2 * k + 4) continue;
    cd_utf8(q + 2, k, s->name, sizeof s->name);
    q += 2 * k + 4;
    int m, first = s->kind == 1 ? 0 : 1;
    if (s->kind > 2) continue;
    for (m = 0; m < j && e - q >= 2; m++) {
      size_t c = CD_U16(q);
      q += 2;
      if (c > (size_t)(e - q)) c = (size_t)(e - q);
      if (!first && !m) {
        if (c >= 2) {
          s->upx[0] = q + 2;
          s->nupx[0] = (int)c - 2;
        }
      } else if (m - !first < 1) {
        int o = first ? 0 : 1;
        s->upx[o] = q;
        s->nupx[o] = (int)c;
      }
      q += c + (c & 1);
      if (q > e) break;
    }
  }
  for (i = 0; i < d->nsty; i++) cd_style(d, i, 0);
}

/* The runs of formats: a page of 512 bytes for each entry of the table, collected and sorted by place. */
typedef struct {
  uint32_t a, b;
  const uint8_t *p;
  int n;
} cd_run;
static int cd_run_cmp(const void *x, const void *y) {
  uint32_t a = ((const cd_run *)x)->a, b = ((const cd_run *)y)->a;
  return a < b ? -1 : a > b;
}
static cd_run *cd_runs(const cats_doc *d, int par, int *count) {
  const uint8_t *pos, *data;
  int i, k, n = cd_plc(d, par ? 13 : 12, 4, &pos, &data), m = 0;
  cd_run *r = (cd_run *)malloc(sizeof *r * ((size_t)n * 128 + 1));
  *count = 0;
  if (!r) return NULL;
  for (i = 0; i < n; i++) {
    size_t at = (size_t)(CD_U32(data + 4 * i) & 0x3FFFFF) * 512;
    if (at + 512 > d->nmain) continue;
    const uint8_t *g = d->main_ + at;
    int c = g[511];
    if (4 * (c + 1) + c * (par ? 13 : 1) > 511) continue;
    for (k = 0; k < c; k++) {
      cd_run *q = &r[m++];
      int o = g[4 * (c + 1) + k * (par ? 13 : 1)] * 2;
      q->a = CD_U32(g + 4 * k);
      q->b = CD_U32(g + 4 * k + 4);
      q->p = NULL;
      q->n = 0;
      if (!o) continue;
      int z = g[o++];
      if (par) {
        if (z) z = z * 2 - 1;
        else if (o < 511) z = g[o++] * 2;
      }
      if (o + z > 511) z = 511 - o;
      if (z <= 0) continue;
      q->p = g + o;
      q->n = z;
    }
  }
  qsort(r, (size_t)m, sizeof *r, cd_run_cmp);
  *count = m;
  return r;
}
static const cd_run *cd_run_at(const cd_run *r, int n, uint32_t fc) {
  int a = 0, b = n;
  while (a < b) {
    int m = (a + b) / 2;
    if (r[m].a <= fc) a = m + 1;
    else b = m;
  }
  return a && fc < r[a - 1].b ? &r[a - 1] : NULL;
}

typedef struct {
  int a, b;
  uint32_t fc;
  uint8_t wide;
  uint32_t prm;
} cd_piece;
static uint16_t cd_chr_id(cats_doc *d, const cats_doc_chr *c, int *cap) {
  int i;
  for (i = d->nchr - 1; i >= 0 && i > d->nchr - 400; i--) if (!memcmp(&d->chr[i], c, sizeof *c)) return (uint16_t)i;
  if (d->nchr >= 65535) return 0;
  if (d->nchr == *cap) {
    cats_doc_chr *q = (cats_doc_chr *)realloc(d->chr, sizeof *q * (size_t)(*cap * 2 + 64));
    if (!q) return 0;
    d->chr = q;
    *cap = *cap * 2 + 64;
  }
  d->chr[d->nchr] = *c;
  return (uint16_t)d->nchr++;
}
/* The short form of a change kept with a piece of the text: one operation or a number of a list. */
static const uint8_t *cd_prm(uint32_t prm, const uint8_t *const *grp, const int *ngrp, int n, uint8_t tmp[4], int *len) {
  static const struct { uint8_t i; uint16_t s; } T[] = { {5, 0x2403}, {7, 0x2405}, {8, 0x2406}, {9, 0x2407}, {24, 0x2416}, {25, 0x2417}, {0x41, 0x0800}, {0x42, 0x0801}, {0x48, 0x0855},
    {0x55, 0x0835}, {0x56, 0x0836}, {0x57, 0x0837}, {0x58, 0x0838}, {0x59, 0x0839}, {0x5A, 0x083A}, {0x5B, 0x083B}, {0x5C, 0x083C}, {0x5E, 0x2A3E}, {0x62, 0x2A42}, {0x68, 0x2A48} };
  size_t k;
  *len = 0;
  if (prm & 1) {
    int g = (int)(prm >> 1);
    if (g >= n) return NULL;
    *len = ngrp[g];
    return grp[g];
  }
  if (!prm) return NULL;
  for (k = 0; k < sizeof T / sizeof *T; k++) if (T[k].i == (prm >> 1 & 127)) {
      tmp[0] = (uint8_t)T[k].s;
      tmp[1] = (uint8_t)(T[k].s >> 8);
      tmp[2] = (uint8_t)(prm >> 8);
      *len = 3;
      return tmp;
    }
  return NULL;
}
static const uint16_t cd_1252[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
                                      0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178 };

static int cd_text(cats_doc *d) {
  size_t n;
  const uint8_t *p = cd_fib(d, 33, &n), *e = p + n;
  const uint8_t **grp = NULL;
  int *ngrp = NULL, ng = 0, np = 0, i, k, total = d->story[CATS_DOC_STORIES], cap = 0;
  cd_piece *pc = NULL;
  while (p && e - p >= 3 && *p == 1) {                              /* lists of changes that pieces refer to */
    int z = (int)CD_U16(p + 1);
    if (z > e - p - 3) break;
    grp = (const uint8_t **)realloc((void *)grp, sizeof *grp * (size_t)(ng + 1));
    ngrp = (int *)realloc(ngrp, sizeof *ngrp * (size_t)(ng + 1));
    grp[ng] = p + 3;
    ngrp[ng++] = z;
    p += 3 + z;
  }
  if (p && e - p >= 5 && *p == 2) {
    size_t z = CD_U32(p + 1);
    p += 5;
    if (z > (size_t)(e - p)) z = (size_t)(e - p);
    if (z >= 16) np = (int)((z - 4) / 12);
    pc = (cd_piece *)malloc(sizeof *pc * (size_t)(np + 1));
    for (i = k = 0; pc && i < np; i++) {
      const uint8_t *q = p + 4 * (np + 1) + 8 * i;
      uint32_t fc = CD_U32(q + 2);
      cd_piece c;
      c.a = CD_I32(p + 4 * i);
      c.b = CD_I32(p + 4 * i + 4);
      c.wide = !(fc >> 30 & 1);
      c.fc = c.wide ? fc & 0x3FFFFFFF : (fc & 0x3FFFFFFF) / 2;
      c.prm = CD_U16(q + 6);
      if (c.a < 0 || c.b <= c.a || (k && c.a < pc[k - 1].b)) continue;
      pc[k++] = c;
    }
    np = k;
  } else if ((pc = (cd_piece *)malloc(sizeof *pc))) {                 /* one piece */
    np = 1;
    pc->a = 0;
    pc->b = total;
    pc->fc = CD_U32(d->main_ + 0x18);
    pc->wide = CD_U16(d->main_ + 10) >> 12 & 1;
    pc->prm = 0;
  }
  if (!pc || !np) {
    free(pc);
    free((void *)grp);
    free(ngrp);
    return 0;
  }
  if (total > pc[np - 1].b) total = pc[np - 1].b;
  if (total < 0 || (size_t)total > d->nmain) total = 0;
  d->n = total;
  d->text = (uint32_t *)calloc((size_t)total + 1, 4);
  d->cf = (uint16_t *)calloc((size_t)total + 1, 2);
  uint32_t *fcs = (uint32_t *)calloc((size_t)total + 1, 4);
  uint16_t *pi = (uint16_t *)calloc((size_t)total + 1, 2);
  int nc, npx;
  cd_run *cr = cd_runs(d, 0, &nc), *pr = cd_runs(d, 1, &npx);
  if (!d->text || !d->cf || !fcs || !pi || !cr || !pr) total = 0;
  for (i = 0; i < np; i++) for (k = pc[i].a; k < pc[i].b && k < total; k++) {
      size_t at = pc[i].fc + (size_t)(k - pc[i].a) * (pc[i].wide ? 2 : 1);
      uint32_t c = 0;
      if (at + 2 <= d->nmain) c = pc[i].wide ? CD_U16(d->main_ + at) : d->main_[at];
      if (!pc[i].wide && c >= 0x80 && c < 0xA0) c = cd_1252[c - 0x80];
      d->text[k] = c;
      fcs[k] = (uint32_t)at;
      pi[k] = (uint16_t)i;
    }
  for (k = 0; k + 1 < total; k++) if (d->text[k] >= 0xD800 && d->text[k] < 0xDC00 && d->text[k + 1] >= 0xDC00 && d->text[k + 1] < 0xE000) {
      d->text[k] = 0x10000 + ((d->text[k] & 0x3FF) << 10) + (d->text[k + 1] & 0x3FF);
      d->text[k + 1] = 0;
    }
  /* paragraphs */
  int pcap = 0, a = 0, s, cached = -1, plast = -1;
  const cd_run *rlast = NULL;
  uint16_t id = 0;
  static const cats_doc_style blank;
  for (k = 0; k < total; k++) {
    uint32_t c = d->text[k];
    int end = c == 13 || c == 7 || c == 12 || k + 1 == total;
    for (s = 1; !end && s <= CATS_DOC_STORIES; s++) end = k + 1 == d->story[s];
    if (!end) continue;
    if (d->npar == pcap) {
      cats_doc_par *q = (cats_doc_par *)realloc(d->par, sizeof *q * (size_t)(pcap * 2 + 64));
      if (!q) break;
      d->par = q;
      pcap = pcap * 2 + 64;
    }
    if (c == 12 && k > a && k + 1 < total) {                       /* a page break within a paragraph, or the end of a section */
      const uint8_t *pos, *data;
      int m = cd_plc(d, 6, 12, &pos, &data), is = 0;
      for (i = 1; i <= m; i++) is |= CD_I32(pos + 4 * i) == k + 1;
      if (!is) continue;
    } else if (c == 12 && k + 1 < total) {
      const uint8_t *pos, *data;
      int m = cd_plc(d, 6, 12, &pos, &data), is = 0;
      for (i = 1; i <= m; i++) is |= CD_I32(pos + 4 * i) == k + 1;
      if (!is) continue;
    }
    cats_doc_par *q = &d->par[d->npar++];
    const cd_run *r = cd_run_at(pr, npx, fcs[k]);
    int istd = r && r->n >= 2 ? (int)CD_U16(r->p) : 0, len;
    const cats_doc_style *st = cd_style(d, istd, 0);
    uint8_t tmp[4];
    const uint8_t *g;
    cats_doc_row row;
    if (!st || st->kind != 1) st = cd_style(d, istd = 0, 0);
    memset(q, 0, sizeof *q);
    q->a = a;
    q->b = k + 1;
    if (st) q->f = st->pap;
    else cd_pap_init(&q->f);
    cd_row_init(&row);
    if (r && r->n > 2) cd_papx(d, &q->f, &row, r->p + 2, r->n - 2, 0);
    if (q->f.list && st) {                                         /* what the list says comes between the style and the paragraph */
      const cats_doc_lvl *l = cats_doc_list_level(d, q->f.list, q->f.lvl);
      if (l) {
        int in = q->f.list, lv = q->f.lvl;
        q->f = st->pap;
        cats_doc_level(d, l, &q->f, NULL);
        q->f.list = (uint16_t)in;
        q->f.lvl = (uint8_t)lv;
        cd_row_init(&row);
        if (r && r->n > 2) cd_papx(d, &q->f, &row, r->p + 2, r->n - 2, 0);
      }
    }
    if ((g = cd_prm(pc[pi[k]].prm, grp, ngrp, ng, tmp, &len))) cd_papx(d, &q->f, &row, g, len, 0);
    q->f.istd = istd;
    if ((q->f.row_end || q->f.inner_end) && (q->row = (cats_doc_row *)malloc(sizeof row))) *q->row = row;
    /* characters */
    const cats_doc_chr *base = st ? &st->chr : &blank.chr;
    int j;
    cached = -1;
    for (j = a; j <= k; j++) {
      if (cached < 0 || !rlast || fcs[j] < rlast->a || fcs[j] >= rlast->b || pi[j] != plast) {
        cats_doc_chr f = *base;
        rlast = cd_run_at(cr, nc, fcs[j]);
        plast = pi[j];
        if (rlast && rlast->n) cd_chp(d, &f, base, rlast->p, rlast->n);
        if ((g = cd_prm(pc[plast].prm, grp, ngrp, ng, tmp, &len))) cd_chp(d, &f, base, g, len);
        id = cd_chr_id(d, &f, &cap);
        cached = 1;
      }
      d->cf[j] = id;
    }
    q->mark = id;
    a = k + 1;
  }
  free(fcs);
  free(pi);
  free(cr);
  free(pr);
  free(pc);
  free((void *)grp);
  free(ngrp);
  return total > 0 && d->nchr > 0;
}

static void cd_sections(cats_doc *d) {
  const uint8_t *pos, *data, *a;
  int i, n = cd_plc(d, 6, 12, &pos, &data), z, k;
  uint32_t s;
  if (n < 0) n = 0;
  if (!(d->sec = (cats_doc_sec *)calloc((size_t)n + 1, sizeof *d->sec))) return;
  for (i = 0; i < (n ? n : 1); i++) {
    cats_doc_sec *q = &d->sec[d->nsec++];
    q->a = n ? CD_I32(pos + 4 * i) : 0;
    q->b = n ? CD_I32(pos + 4 * i + 4) : d->n;
    q->w = 12240;
    q->h = 15840;
    q->left = q->right = 1800;
    q->top = q->bottom = 1440;
    q->header = q->footer = 720;
    q->cols = 1;
    q->gap = 720;
    q->brk = 2;
    if (!n) return;
    size_t at = CD_U32(data + 12 * i + 2);
    if (at == 0xFFFFFFFFu || at + 2 > d->nmain) continue;
    size_t len = CD_U16(d->main_ + at);
    if (len > d->nmain - at - 2) len = d->nmain - at - 2;
    const uint8_t *p = d->main_ + at + 2, *e = p + len;
    while ((s = cd_sprm(&p, e, &a, &z))) switch (s) {
        case 0x3009: q->brk = a[0]; break;
        case 0x300A: q->title = a[0]; break;
        case 0x500B: q->cols = (int)CD_U16(a) + 1; break;
        case 0x900C: q->gap = CD_I16(a); break;
        case 0x3005: q->uneven = !a[0]; break;
        case 0xF203: if (a[0] < 16) q->cw[a[0]] = (int32_t)CD_U16(a + 1); break;
        case 0xF204: if (a[0] < 16) q->cg[a[0]] = (int32_t)CD_U16(a + 1); break;
        case 0x3019: q->sep = a[0]; break;
        case 0x301D: q->landscape = a[0] == 2; break;
        case 0xB01F: q->w = (int32_t)CD_U16(a); break;
        case 0xB020: q->h = (int32_t)CD_U16(a); break;
        case 0xB021: q->left = (int32_t)CD_U16(a); break;
        case 0xB022: q->right = (int32_t)CD_U16(a); break;
        case 0x9023: q->top = CD_I16(a); break;
        case 0x9024: q->bottom = CD_I16(a); break;
        case 0xB025: q->gutter = (int32_t)CD_U16(a); break;
        case 0xB017: q->header = (int32_t)CD_U16(a); break;
        case 0xB018: q->footer = (int32_t)CD_U16(a); break;
        case 0x5032: q->grid = (uint8_t)CD_U16(a); break;
        case 0x9031: q->pitch = CD_I16(a); break;
        case 0x7030: q->cspace = CD_I32(a); break;
        case 0x5033: q->vertical = (uint8_t)CD_U16(a); break;
        case 0x301A: q->valign = a[0]; break;
        case 0x300E: q->nfc = a[0]; break;
        case 0x3011: q->restart = a[0]; break;
        case 0x501C: q->page0 = (int)CD_U16(a); break;
        case 0x7044: q->page0 = CD_I32(a); break;
      }
    if (q->cols > 45) q->cols = 45;
    (void)k;
  }
}
static void cd_fonts(cats_doc *d) {
  size_t n, at = 4;
  const uint8_t *p = cd_fib(d, 15, &n);
  int i, c;
  if (!p || n < 4) return;
  c = (int)CD_U16(p);
  d->font = (char (*)[96])calloc((size_t)c + 1, 96);
  d->fontkind = (uint8_t *)calloc((size_t)c + 1, 1);
  if (!d->font || !d->fontkind) return;
  for (i = 0; i < c && at < n; i++) {
    size_t z = p[at] + 1u;
    if (z > n - at) break;
    if (z > 42) {
      d->fontkind[i] = p[at + 1];
      cd_utf8(p + at + 40, (z - 40) / 2, d->font[i], 96);
    }
    at += z;
    d->nfont = i + 1;
  }
}

static size_t cd_level(const uint8_t *p, size_t n, cats_doc_lvl *l) {
  size_t at, k;
  if (n < 30) return 0;
  l->start = CD_I32(p);
  l->nfc = p[4];
  l->align = p[5] & 3;
  l->legal = p[5] >> 2 & 1;
  l->follow = p[15];
  l->nchpx = p[24];
  l->npapx = p[25];
  at = 28;
  if (at + (size_t)l->npapx + (size_t)l->nchpx + 2 > n) {
    l->npapx = l->nchpx = 0;
    return 0;
  }
  l->papx = p + at;
  l->chpx = p + at + l->npapx;
  at += (size_t)l->npapx + (size_t)l->nchpx;
  k = CD_U16(p + at);
  at += 2;
  if (at + 2 * k > n) return 0;
  for (l->ntext = 0; l->ntext < (int)k && l->ntext < 63; l->ntext++) l->text[l->ntext] = (uint16_t)CD_U16(p + at + 2 * l->ntext);
  return at + 2 * k;
}
static void cd_lists(cats_doc *d) {
  size_t n, at, z;
  const uint8_t *p = cd_fib(d, 73, &n);
  int i, k, c;
  if (p && n >= 2) {                                              /* the levels lie behind the table, outside of its length */
    c = (int)CD_U16(p);
    n = d->ntable - (size_t)(p - d->table);
    if (2 + 28 * (size_t)c <= n && (d->list = (cats_doc_list *)calloc((size_t)c + 1, sizeof *d->list))) {
      at = 2 + 28 * (size_t)c;
      for (i = 0; i < c; i++) {
        cats_doc_list *l = &d->list[d->nlist++];
        l->id = CD_I32(p + 2 + 28 * i);
        l->simple = p[2 + 28 * i + 26] & 1;
        for (k = 0; k < (l->simple ? 1 : 9); k++) {
          if (!(z = cd_level(p + at, n - at, &l->l[k]))) goto lfo;
          at += z;
        }
      }
    }
  }
lfo:
  if ((p = cd_fib(d, 74, &n)) && n >= 4) {
    c = CD_I32(p);
    if (c < 0 || 4 + 16 * (size_t)c > n || !(d->lfo = (cats_doc_lfo *)calloc((size_t)c + 1, sizeof *d->lfo))) return;
    at = 4 + 16 * (size_t)c;
    for (i = 0; i < c; i++) {
      cats_doc_lfo *f = &d->lfo[d->nlfo++];
      f->id = CD_I32(p + 4 + 16 * i);
      f->list = -1;
      for (k = 0; k < d->nlist; k++) if (d->list[k].id == f->id) f->list = k;
    }
    for (i = 0; i < c; i++) {
      int m = p[4 + 16 * i + 12];
      if (at + 4 > n) return;
      at += 4;
      for (k = 0; k < m; k++) {
        if (at + 8 > n) return;
        uint32_t g = CD_U32(p + at + 4);
        int lv = (int)(g & 15);
        if (lv > 8) return;
        d->lfo[i].over[lv].on = (int)(g >> 4 & 3);
        d->lfo[i].over[lv].start = CD_I32(p + at);
        at += 8;
        if (g >> 5 & 1) {
          cats_doc_lvl *l = (cats_doc_lvl *)calloc(1, sizeof *l);
          if (!l) return;
          free(d->lfo[i].over[lv].l);
          d->lfo[i].over[lv].l = l;
          if (!(z = cd_level(p + at, n - at, l))) return;
          at += z;
        }
      }
    }
  }
}
static void cats_doc_level(const cats_doc *d, const cats_doc_lvl *l, cats_doc_pap *p, cats_doc_chr *c) {
  if (p && l->papx) cd_papx(d, p, NULL, l->papx, l->npapx, 0);
  if (c && l->chpx) {
    cats_doc_chr b = *c;
    cd_chp((cats_doc *)(uintptr_t)d, c, &b, l->chpx, l->nchpx);
  }
}
static const cats_doc_lvl *cats_doc_list_level(const cats_doc *d, int list, int lvl) {
  const cats_doc_lfo *f;
  if (list < 1 || list > d->nlfo || lvl < 0 || lvl > 8) return NULL;
  f = &d->lfo[list - 1];
  if (f->over[lvl].l) return f->over[lvl].l;
  if (f->list < 0) return NULL;
  return &d->list[f->list].l[d->list[f->list].simple ? 0 : lvl];
}
static int *cd_cps(const cats_doc *d, int k, size_t z, int *n) {
  const uint8_t *pos, *data;
  int i, c = cd_plc(d, k, z, &pos, &data), *r;
  *n = 0;
  if (c <= 0 || !(r = (int *)malloc(sizeof *r * (size_t)(c + 1)))) return NULL;
  for (i = 0; i <= c; i++) {
    r[i] = CD_I32(pos + 4 * i);
    if (r[i] < 0 || r[i] > d->n) r[i] = i ? r[i - 1] : 0;
  }
  *n = c;
  return r;
}

/* ---- drawings ---- */
typedef struct {
  int ver, inst, type;
  const uint8_t *p;
  size_t n;
} cd_rec;
static int cd_next(const uint8_t **p, const uint8_t *e, cd_rec *r) {
  if (e - *p < 8) return 0;
  uint32_t v = CD_U16(*p);
  r->ver = (int)(v & 15);
  r->inst = (int)(v >> 4);
  r->type = (int)CD_U16(*p + 2);
  r->n = CD_U32(*p + 4);
  r->p = *p + 8;
  if (r->n > (size_t)(e - r->p)) r->n = (size_t)(e - r->p);
  *p = r->p + r->n;
  return 1;
}
static uint32_t cd_shape_color(uint32_t v) {
  return v >> 24 & 0x18 ? (v & 0xFF) == 0x41 || (v & 0xFF) == 0x40 ? 0x000000 : 0xFFFFFF : (v & 255) << 16 | (v & 0xFF00) | (v >> 16 & 255);
}
static void cd_props(cats_doc_shape *s, const cd_rec *r) {
  int i, n = r->inst;
  const uint8_t *q = r->p, *x, *e = r->p + r->n;
  if ((size_t)n * 6 > r->n) n = (int)(r->n / 6);
  x = q + 6 * n;
  for (i = 0; i < n; i++, q += 6) {
    uint32_t id = CD_U16(q), v = CD_U32(q + 2), len = 0;
    const uint8_t *big = x;
    if (id >> 15) {
      len = v;
      if (len > (size_t)(e - x)) len = (uint32_t)(e - x);
      x += len;
    }
    switch (id & 0x3FFF) {
      case 4: s->rot = (int32_t)v; break;
      case 0x80: s->text = (int)(v >> 16); break;
      case 0x81: case 0x82: case 0x83: case 0x84: s->ins[(id & 0x3FFF) - 0x81] = (int32_t)v; break;
      case 0x87: s->anchor = (uint8_t)v; break;
      case 0xC0: if (len >= 2) {
          free(s->wordart);
          s->wordart = (char *)calloc(1, (size_t)len * 2 + 8);
          if (s->wordart) cd_utf8(big, len / 2, s->wordart, (size_t)len * 2 + 8);
        }
        break;
      case 0xC3: s->wasize = (int)(v >> 16); break;
      case 0xC5: if (len >= 2) cd_utf8(big, len / 2, s->wafont, sizeof s->wafont); break;
      case 0x100: case 0x101: case 0x102: case 0x103: s->crop[(id & 0x3FFF) - 0x100] = (int32_t)v; break;
      case 0x104: s->blip = (int)v; break;
      case 0x140: case 0x141: case 0x142: case 0x143: s->geo[(id & 0x3FFF) - 0x140] = (int32_t)v; break;
      case 0x145: s->vert = big; s->nvert = (int)len; break;
      case 0x146: s->segs = big; s->nsegs = (int)len; break;
      case 0x147: case 0x148: case 0x149: case 0x14A: s->adj[(id & 0x3FFF) - 0x147] = (int32_t)v; break;
      case 0x181: s->fill = cd_shape_color(v); break;
      case 0x182: s->fillop = v; break;
      case 0x1BF: if (v >> 20 & 1) s->filled = v >> 4 & 1; break;
      case 0x1C0: s->line = cd_shape_color(v); break;
      case 0x1CB: s->lw = (int32_t)v; break;
      case 0x1CE: s->dash = (uint8_t)v; break;
      case 0x1D0: s->a0 = (uint8_t)v; break;
      case 0x1D1: s->a1 = (uint8_t)v; break;
      case 0x1FF: if (v >> 19 & 1) s->lined = v >> 3 & 1; break;
    }
  }
}
static void cd_shape(cats_doc *d, const cd_rec *box, int parent, int hdr, int *cap) {
  const uint8_t *p = box->p, *e = p + box->n;
  cd_rec r;
  if (d->nshp == *cap) {
    cats_doc_shape *q = (cats_doc_shape *)realloc(d->shp, sizeof *q * (size_t)(*cap * 2 + 16));
    if (!q) return;
    d->shp = q;
    *cap = *cap * 2 + 16;
  }
  cats_doc_shape *s = &d->shp[d->nshp++];
  memset(s, 0, sizeof *s);
  s->parent = parent;
  s->hdr = (uint8_t)hdr;
  s->fill = 0xFFFFFF;
  s->line = 0;
  s->fillop = 65536;
  s->lw = 9525;
  s->filled = s->lined = 1;
  s->ins[0] = s->ins[2] = 91440;
  s->ins[1] = s->ins[3] = 45720;
  s->geo[2] = s->geo[3] = 21600;
  s->adj[0] = s->adj[1] = s->adj[2] = s->adj[3] = INT32_MIN;
  while (cd_next(&p, e, &r)) switch (r.type) {
      case 0xF00A: if (r.n >= 8) {
          s->type = r.inst;
          s->spid = CD_I32(r.p);
          s->flags = CD_I32(r.p + 4);
          s->group = s->flags & 1;
          s->flipx = s->flags >> 6 & 1;
          s->flipy = s->flags >> 7 & 1;
        }
        break;
      case 0xF009: if (r.n >= 16) {
          s->gx0 = CD_I32(r.p);
          s->gy0 = CD_I32(r.p + 4);
          s->gx1 = CD_I32(r.p + 8);
          s->gy1 = CD_I32(r.p + 12);
        }
        break;
      case 0xF00F: if (r.n >= 16) {
          s->x0 = CD_I32(r.p);
          s->y0 = CD_I32(r.p + 4);
          s->x1 = CD_I32(r.p + 8);
          s->y1 = CD_I32(r.p + 12);
        }
        break;
      case 0xF00B: case 0xF122: case 0xF121: cd_props(s, &r); break;
      case 0xF00D: if (r.n >= 4) s->text = (int)(CD_U32(r.p) >> 16); break;
    }
}
static void cd_group(cats_doc *d, const uint8_t *p, const uint8_t *e, int parent, int hdr, int *cap, int depth) {
  cd_rec r;
  int first = 1, me = parent;
  while (cd_next(&p, e, &r)) {
    if (r.type == 0xF004) {
      cd_shape(d, &r, first ? parent : me, hdr, cap);
      if (first && d->nshp) me = d->nshp - 1;                       /* the first one is the group itself */
      first = 0;
    } else if (r.type == 0xF003 && depth < 16) cd_group(d, r.p, r.p + r.n, me, hdr, cap, depth + 1);
  }
}
static void cd_drawings(cats_doc *d) {
  size_t n;
  const uint8_t *p = cd_fib(d, 50, &n), *e = p + n, *pos, *data;
  cd_rec r, q;
  int i, k, cap = 0;
  if (p) {
    if (cd_next(&p, e, &r) && r.type == 0xF000) {
      const uint8_t *g = r.p, *h = g + r.n;
      while (cd_next(&g, h, &q)) if (q.type == 0xF001) {
          const uint8_t *b = q.p, *c = b + q.n;
          cd_rec s;
          while (d->nbse < 2048 && cd_next(&b, c, &s)) d->bse[d->nbse++] = s.p - 8;
        }
    }
    while (e - p > 9) {
      int hdr = *p++;
      if (!cd_next(&p, e, &r)) break;
      if (r.type != 0xF002) continue;
      const uint8_t *g = r.p, *h = g + r.n;
      while (cd_next(&g, h, &q)) if (q.type == 0xF003) cd_group(d, q.p, q.p + q.n, -1, hdr, &cap, 0);
    }
  }
  for (k = 0; k < 2; k++) {
    int c = cd_plc(d, 40 + k, 26, &pos, &data);
    if (c <= 0) continue;
    cats_doc_anchor *t = (cats_doc_anchor *)realloc(d->anc, sizeof *t * (size_t)(d->nanc + c));
    if (!t) return;
    d->anc = t;
    for (i = 0; i < c; i++) {
      const uint8_t *a = data + 26 * i;
      cats_doc_anchor *o = &d->anc[d->nanc++];
      uint32_t f = CD_U16(a + 20);
      o->cp = CD_I32(pos + 4 * i);
      o->hdr = k;
      o->spid = CD_I32(a);
      o->x0 = CD_I32(a + 4);
      o->y0 = CD_I32(a + 8);
      o->x1 = CD_I32(a + 12);
      o->y1 = CD_I32(a + 16);
      o->hrel = f >> 1 & 3;
      o->vrel = f >> 3 & 3;
      o->wrap = f >> 5 & 15;
      o->side = f >> 9 & 15;
      o->below = f >> 14 & 1;
    }
  }
}
static int cd_blip(const uint8_t *p, const uint8_t *e, cats_doc_pic *o) {
  cd_rec r;
  size_t skip;
  if (!cd_next(&p, e, &r)) return 0;
  if (r.type == 0xF007) {                                          /* entry of the store, the picture behind it */
    if (r.n < 36) return 0;
    p = r.p + 36 + r.p[33];
    e = r.p + r.n;
    return p < e ? cd_blip(p, e, o) : 0;
  }
  skip = r.inst & 1 && r.type != 0xF01D ? 32 : 16;
  if (r.type == 0xF01D && (r.inst == 0x46B || r.inst == 0x6E3)) skip = 32;
  if (r.type >= 0xF01A && r.type <= 0xF01C) {
    if (r.n < skip + 34) return 0;
    o->raw = CD_U32(r.p + skip);
    int i;
    for (i = 0; i < 4; i++) o->bounds[i] = CD_I32(r.p + skip + 4 + 4 * i);
    o->packed = r.p[skip + 32] == 0;
    skip += 34;
  } else skip++;
  strcpy(o->type, r.type == 0xF01A ? "emf" : r.type == 0xF01B ? "wmf" : r.type == 0xF01C ? "pict" : r.type == 0xF01D || r.type == 0xF02A ? "jpg" : r.type == 0xF01E ? "png" : r.type == 0xF01F ? "dib" : r.type == 0xF029 ? "tif" : "");
  if (!*o->type || r.n <= skip) return 0;
  o->data = r.p + skip;
  o->size = r.n - skip;
  return 1;
}
static int cats_doc_blip(const cats_doc *d, int blip, cats_doc_pic *o) {
  const uint8_t *b;
  size_t at;
  memset(o, 0, sizeof *o);
  if (blip < 1 || blip > d->nbse) return 0;
  b = d->bse[blip - 1];
  if ((size_t)(d->table + d->ntable - b) < 44) return 0;
  if (CD_U16(b + 2) != 0xF007) return cd_blip(b, d->table + d->ntable, o);
  if (CD_U32(b + 4) > 36u + b[8 + 33] + 8) return cd_blip(b, d->table + d->ntable, o);
  at = CD_U32(b + 8 + 28);
  return at < d->nmain ? cd_blip(d->main_ + at, d->main_ + d->nmain, o) : 0;
}
static int cats_doc_picture(const cats_doc *d, uint32_t pic, cats_doc_pic *o) {
  const uint8_t *p, *e;
  size_t n, h;
  int i;
  cd_rec r;
  memset(o, 0, sizeof *o);
  if (!d->data || pic >= d->ndata || d->ndata - pic < 68) return 0;
  p = d->data + pic;
  n = CD_U32(p);
  h = CD_U16(p + 4);
  if (n > d->ndata - pic) n = d->ndata - pic;
  if (h < 44 || h >= n) return 0;
  o->w = (int32_t)((int64_t)CD_I16(p + 28) * CD_U16(p + 32) / 1000);
  o->h = (int32_t)((int64_t)CD_I16(p + 30) * CD_U16(p + 34) / 1000);
  for (i = 0; i < 4; i++) o->crop[i] = CD_I16(p + 36 + 2 * i);
  int mm = (int)CD_U16(p + 6);
  e = p + n;
  p += h;
  if (mm == 0x66) {
    if (e - p < 1 || e - p < 1 + *p) return 1;
    p += 1 + *p;
  }
  while (cd_next(&p, e, &r)) if (r.type == 0xF007 || (r.type >= 0xF01A && r.type <= 0xF02A)) if (cd_blip(r.p - 8, e, o)) break;
  return 1;
}

static void cats_doc_free(cats_doc *d) {
  int i, k;
  for (i = 0; i < d->npar; i++) free(d->par[i].row);
  for (i = 0; i < d->nshp; i++) free(d->shp[i].wordart);
  for (i = 0; i < d->nlfo; i++) for (k = 0; k < 9; k++) free(d->lfo[i].over[k].l);
  free(d->text);
  free(d->cf);
  free(d->chr);
  free(d->par);
  free(d->sec);
  free(d->sty);
  free(d->font);
  free(d->fontkind);
  free(d->list);
  free(d->lfo);
  free(d->hdr);
  free(d->fnref);
  free(d->fntxt);
  free(d->enref);
  free(d->entxt);
  free(d->txbx);
  free(d->hdrtxbx);
  free(d->anc);
  free(d->shp);
  free(d->main_);
  free(d->table);
  free(d->data);
  memset(d, 0, sizeof *d);
}
static int cats_doc_decode(const uint8_t *p, size_t n, cats_doc *d) {
  cats_ole o;
  uint32_t flags;
  int i;
  static const uint8_t at[CATS_DOC_STORIES] = { 0x4C, 0x50, 0x54, 0x5C, 0x60, 0x64, 0x68 };
  memset(d, 0, sizeof *d);
  if (!cats_ole_open(&o, p, n)) return CATS_DOC_ERR_FORMAT;
  d->main_ = cats_ole_get(&o, "WordDocument", &d->nmain);
  if (!d->main_ || d->nmain < 0x200 || CD_U16(d->main_) != 0xA5EC) {
    int old = d->main_ && d->nmain > 4 && (CD_U16(d->main_) == 0xA5DC || CD_U16(d->main_) == 0xA5DB);
    cats_ole_close(&o);
    cats_doc_free(d);
    return old ? CATS_DOC_ERR_OLD : CATS_DOC_ERR_FORMAT;
  }
  flags = CD_U16(d->main_ + 10);
  if (flags & 0x100 || CD_U16(d->main_ + 2) < 0xC0) {
    cats_ole_close(&o);
    cats_doc_free(d);
    return flags & 0x100 ? CATS_DOC_ERR_ENCRYPTED : CATS_DOC_ERR_OLD;
  }
  d->table = cats_ole_get(&o, flags & 0x200 ? "1Table" : "0Table", &d->ntable);
  if (!d->table) d->table = cats_ole_get(&o, flags & 0x200 ? "0Table" : "1Table", &d->ntable);
  d->data = cats_ole_get(&o, "Data", &d->ndata);
  cats_ole_close(&o);
  if (!d->table) {
    cats_doc_free(d);
    return CATS_DOC_ERR_DAMAGED;
  }
  for (i = 0; i < CATS_DOC_STORIES; i++) {
    int32_t c = CD_I32(d->main_ + at[i]);
    if (c < 0 || (size_t)c > d->nmain) c = 0;
    d->story[i + 1] = d->story[i] + c;
  }
  if (d->story[CATS_DOC_STORIES] > d->story[1]) d->story[CATS_DOC_STORIES]++;      /* the mark behind everything */
  cd_fonts(d);
  cd_styles(d);
  cd_lists(d);
  if (!cd_text(d)) {
    cats_doc_free(d);
    return CATS_DOC_ERR_DAMAGED;
  }
  cd_sections(d);
  cd_drawings(d);
  d->hdr = cd_cps(d, 11, 0, &d->nhdr);
  d->fnref = cd_cps(d, 2, 2, &d->nfn);
  d->fntxt = cd_cps(d, 3, 0, &i);
  if (i <= d->nfn) d->nfn = i > 1 ? i - 1 : 0;
  d->enref = cd_cps(d, 46, 2, &d->nen);
  d->entxt = cd_cps(d, 47, 0, &i);
  if (i <= d->nen) d->nen = i > 1 ? i - 1 : 0;
  d->txbx = cd_cps(d, 56, 22, &d->ntxbx);
  d->hdrtxbx = cd_cps(d, 58, 22, &d->nhdrtxbx);
  size_t z;
  const uint8_t *q = cd_fib(d, 31, &z);
  d->deftab = 720;
  if (q && z >= 12) {
    d->facing = q[0] & 1;
    d->compat = (uint16_t)CD_U16(q + 8);
    d->deftab = (int)CD_U16(q + 10);
    if (z >= 92) d->press = q[90] >> 1 & 3;
  }
  return CATS_DOC_OK;
}
#endif
