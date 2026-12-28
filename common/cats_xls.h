/*
 * Copyright © 2026 Yuichiro Nakada / Project cats-codec
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * SPDX-License-Identifier: MPL-2.0
 *
 * cats_xls.h - Excel 97-2003 (.xls, BIFF8) reader in one header.  C99, needs nothing but libc.
 *
 * Basic usage:
 *	cats_xls x;
 *	if (cats_xls_decode(data, size, &x) == CATS_XLS_OK) {
 *		for (int i = 0; i < x.nsheet; i++) {
 *			const cats_xls_sheet *s = &x.sheet[i];
 *			for (int k = 0; k < s->ncell; k++) {
 *				const cats_xls_cell *c = &s->cell[k];    // c->r, c->c, c->type, c->n or c->s, c->f = formula without "="
 *				const cats_xls_xf *f = &x.xf[c->xf];     // look; x.font[f->font]
 *			}
 *		}
 *		cats_xls_free(&x);
 *	}
 *
 * Texts are UTF-8, colours 0xRRGGBB or CATS_XLS_AUTO, rows and columns count from 0, lengths are as in the file.
 * Formulas come as English text (SUM(A1:B2), 'My sheet'!C3); one that cannot be written so has c->nof set and c->f NULL.
 * Not read: encrypted files, Excel 5/95 and older, charts, shapes other than pictures and comments, macros.
 * Damaged input gives an error or a part of the workbook, never an access outside of a buffer.
 */
#ifndef CATS_XLS_H
#define CATS_XLS_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CATS_XLS_OK = 0, CATS_XLS_ERR_FORMAT = -2, CATS_XLS_ERR_DAMAGED = -3, CATS_XLS_ERR_ENCRYPTED = -6, CATS_XLS_ERR_OLD = -7 };
enum { CATS_XLS_BLANK, CATS_XLS_NUM, CATS_XLS_STR, CATS_XLS_BOOL, CATS_XLS_ERR };       /* type of a value */
enum { CATS_XLS_HAS_CHARTS = 1, CATS_XLS_HAS_SHAPES = 2, CATS_XLS_HAS_MACROS = 4, CATS_XLS_HAS_LINKS = 8, CATS_XLS_HAS_PIVOTS = 16, CATS_XLS_HAS_CONDS = 32 };
#define CATS_XLS_AUTO 0xFFFFFFFFu

typedef struct {
  char name[100];
  int size;                            /* 1/20 pt */
  uint8_t bold, italic, strike, under;
  uint32_t color;
} cats_xls_font;
typedef struct {
  int font, fmt;                       /* fmt: number of the format, see cats_xls_format() */
  uint8_t halign, valign;              /* 0 general 1 left 2 centre 3 right 4 fill 5 justify 6 across 7 distributed; 0 top 1 centre 2 bottom */
  uint8_t wrap, shrink, indent, locked, hidden, pattern;       /* pattern 0 none, 1 solid */
  uint8_t border[4];                   /* left right top bottom: 0 none 1 thin 2 medium 3 dashed 4 dotted 5 thick 6 double 7 hair 8- */
  uint32_t bcolor[4], fg, bg;
} cats_xls_xf;
typedef struct {
  int id;
  char *s;
} cats_xls_fmt;
typedef struct {
  int r0, c0, r1, c1;
} cats_xls_range;
typedef struct {
  int r, c, xf;
  uint8_t type, nof;                   /* nof: there is a formula, but no text for it */
  double n;                            /* number, 0/1, or code of the error */
  char *s, *f;
  int arr;                             /* array formula: 1 + index in sheet->arr */
} cats_xls_cell;
typedef struct {
  int c0, c1, width, xf, hidden;       /* width: 1/256 of a digit */
} cats_xls_col;
typedef struct {
  int r, height, xf;                   /* 1/20 pt; xf -1 = none */
  uint8_t hidden, custom;
} cats_xls_row;
typedef struct {
  cats_xls_range g;
  char *url;                           /* "#Sheet!A1" leads inside the workbook */
} cats_xls_link;
typedef struct {
  int r, c, id;
  char *text, *author;
} cats_xls_note;
typedef struct {
  cats_xls_range g;                    /* formulas as seen from the first cell of the first range (r, c) */
  int r, c, type, op;                  /* type 1 value, 2 formula; op 1 between 2 outside 3 = 4 <> 5 > 6 < 7 >= 8 <= */
  char *f1, *f2;
  uint32_t color, fill;
} cats_xls_cond;
typedef struct {
  cats_xls_range g;
  int r, c, type, op, level;           /* type and op count as in .xlsx: 0 any 1 whole ... 7 custom; 0 between ... 7 <= ; level 3 = no message */
  uint8_t blank, nodrop;
  char *f1, *f2, *t[4];                /* error title, error, prompt title, prompt */
} cats_xls_valid;
typedef struct {
  double c0, r0, c1, r1;               /* corners in cells and parts of them */
  const uint8_t *p;
  size_t n;
  char ext[5];                         /* png jpg bmp emf wmf */
} cats_xls_pic;
typedef struct {
  char name[200];
  uint8_t state, chart;                /* 1 hidden, 2 very hidden; a chart sheet */
  cats_xls_cell *cell;
  int ncell;
  cats_xls_range *merge, *arr;
  int nmerge, narr;
  cats_xls_col *col;
  int ncol;
  cats_xls_row *row;
  int nrow;
  cats_xls_link *link;
  int nlink;
  cats_xls_note *note;
  int nnote;
  cats_xls_cond *cond;
  int ncond;
  cats_xls_valid *valid;
  int nvalid;
  cats_xls_pic *pic;
  int npic;
  int defw, stdw, defh;                /* columns: digits, or 1/256 of a digit when stdw; rows: 1/20 pt */
  uint8_t nogrid, frozen, filter, protect, landscape, fit, pgrid, pheads, center, middle;
  int frow, fcol, crow, ccol;          /* frozen rows and columns; the cursor */
  int password, paper, scale, fitw, fith;
  double margin[4];                    /* inches: left right top bottom */
  int *brk, nbrk;                      /* pages start at these rows, or columns when negative */
  uint32_t tab;
  uint32_t pos;
} cats_xls_sheet;
typedef struct {
  char name[260];
  int sheet, builtin;                  /* 0 = the workbook, else 1 + index; code of a built-in name: 6 print area, 7 titles, 13 filter, 0 = none */
  uint8_t hidden;
  char *f;                             /* NULL = none */
} cats_xls_name;
typedef struct {
  cats_xls_font *font;
  int nfont;
  cats_xls_xf *xf;
  int nxf;
  cats_xls_fmt *fmt;
  int nfmt;
  cats_xls_sheet *sheet;
  int nsheet, active, d1904;
  cats_xls_name *name;
  int nname;
  unsigned has;                        /* CATS_XLS_HAS_...: parts that were left out */
  /* inside */
  char **sst;
  int nsst, capsst;
  uint32_t pal[56];
  struct cx_ext *ext;
  int next;
  struct cx_sup *sup;
  int nsup;
  uint8_t *wb, *art, **own;
  size_t nwb, nart;
  int nown;
} cats_xls;

#ifdef __cplusplus
extern "C" {
#endif
static int cats_xls_decode(const uint8_t *p, size_t n, cats_xls *x);
static void cats_xls_free(cats_xls *x);
static const char *cats_xls_format(const cats_xls *x, int id);       /* NULL = built in */
static const char *cats_xls_error(int code);                          /* "#N/A" */
#ifdef __cplusplus
}
#endif


struct cx_ext {
  int sup, a, b;
};
struct cx_sup {
  int kind;                            /* 0 another file, 1 this workbook, 2 add-in functions */
  char **name;
  int nname;
};
static uint32_t cx_u16(const uint8_t *p) {
  return p[0] | (uint32_t)p[1] << 8;
}
static uint32_t cx_u32(const uint8_t *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static double cx_f64(const uint8_t *p) {
  uint64_t u = cx_u32(p) | (uint64_t)cx_u32(p + 4) << 32;
  double d;
  memcpy(&d, &u, 8);
  return d;
}
static int cx_put8(uint32_t c, char *o) {
  if (c < 0x80) return o[0] = (char)c, 1;
  if (c < 0x800) return o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 63)), 2;
  if (c < 0x10000) return o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 63)), o[2] = (char)(0x80 | (c & 63)), 3;
  return o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 63)), o[2] = (char)(0x80 | (c >> 6 & 63)), o[3] = (char)(0x80 | (c & 63)), 4;
}
/* n characters of 1 or 2 bytes as UTF-8, malloc'd. */
static char *cx_text(const uint8_t *p, size_t n, int wide) {
  char *o = (char *)malloc(n * 3 + 1), *q = o;
  size_t i;
  if (!o) return NULL;
  for (i = 0; i < n; i++) {
    uint32_t c = wide ? cx_u16(p + 2 * i) : p[i];
    if (c >= 0xD800 && c < 0xDC00 && wide && i + 1 < n && (cx_u16(p + 2 * i + 2) & 0xFC00) == 0xDC00) c = 0x10000 + ((c - 0xD800) << 10) + (cx_u16(p + 2 * ++i) - 0xDC00);
    else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
    if (c) q += cx_put8(c, q);
  }
  *q = 0;
  return o;
}
static char *cx_dup(const char *s) {
  size_t n = strlen(s) + 1;
  char *o = (char *)malloc(n);
  if (o) memcpy(o, s, n);
  return o;
}
/* Room for one more element at v[n]; it is cleared. */
static void *cx_more(void **v, int n, size_t size) {
  if (!(n & (n - 1))) {
    void *q = realloc(*v, size * (n ? (size_t)n * 2 : 1));
    if (!q) return NULL;
    *v = q;
  }
  return memset((char *)*v + size * (size_t)n, 0, size);
}
#define CX_ADD(T, v, n) ((T *)cx_more((void **)&(v), (n), sizeof(T)))

/* ---- OLE2 container ---- */
typedef struct {
  const uint8_t *p;
  size_t n;
  int shift;
  uint32_t *fat, nfat;
} cx_ole;
static const uint8_t *cx_sector(const cx_ole *o, uint32_t s) {
  size_t at = ((size_t)s + 1) << o->shift;
  return s < 0xFFFFFFF0u && at < o->n && o->n - at >= (size_t)1 << o->shift ? o->p + at : NULL;
}
/* A chain of sectors; the last one may be cut off by the end of the file. */
static uint8_t *cx_chain(const cx_ole *o, uint32_t s, size_t want, size_t *got) {
  size_t cap = 0, n = 0, z = (size_t)1 << o->shift;
  uint8_t *b = NULL;
  uint32_t guard = 0;
  while (s < 0xFFFFFFF0u && n < want && guard++ <= o->nfat) {
    size_t at = ((size_t)s + 1) << o->shift, m = at < o->n ? o->n - at : 0;
    if (!m) break;
    if (m > z) m = z;
    if (n + z + 1 > cap) {
      uint8_t *q = (uint8_t *)realloc(b, cap = cap ? cap * 2 : 16 * z + 1);
      if (!q) break;
      b = q;
    }
    memcpy(b + n, o->p + at, m);
    n += m;
    if (m < z || s >= o->nfat) break;
    s = o->fat[s];
  }
  if (n > want) n = want;
  if (b) b[n] = 0;
  *got = n;
  return b;
}
/* The stream with the workbook. *old: it is one of Excel 5/95. */
static uint8_t *cx_open(const uint8_t *p, size_t n, size_t *got, int *old, int *vba) {
  cx_ole o = { p, n, 0, NULL, 0 };
  uint8_t *dir = NULL, *out = NULL, *mini = NULL, *ms = NULL;
  size_t nd = 0, nm = 0, nms = 0, i, k;
  uint32_t per, cap, nsec, left = 109, next, guard = 0, s;
  const uint8_t *dif, *q, *hit = NULL;
  *old = *vba = 0;
  if (n < 1024 || memcmp(p, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return NULL;
  o.shift = (int)cx_u16(p + 30);
  if (o.shift != 9 && o.shift != 12) return NULL;
  per = 1u << (o.shift - 2);
  cap = (uint32_t)(n >> o.shift) + 1;
  nsec = cx_u32(p + 44);
  if (nsec > cap / per + 2) nsec = cap / per + 2;
  if (!(o.fat = (uint32_t *)malloc(((size_t)nsec * per + 1) * 4))) return NULL;
  dif = p + 76;
  next = cx_u32(p + 68);
  for (i = 0; i < nsec; i++) {
    if (!left) {
      if (!(q = cx_sector(&o, next)) || ++guard > cap) break;
      dif = q;
      left = per - 1;
      next = cx_u32(q + 4 * (per - 1));
    }
    s = cx_u32(dif);
    dif += 4;
    left--;
    q = cx_sector(&o, s);
    for (k = 0; k < per; k++) o.fat[o.nfat++] = q ? cx_u32(q + 4 * k) : 0xFFFFFFFFu;
  }
  dir = cx_chain(&o, cx_u32(p + 48), n, &nd);
  for (i = 0; i + 128 <= nd; i += 128) {
    char *nm8;
    uint32_t len = cx_u16(dir + i + 64);
    if (!dir[i + 66] || len < 2 || len > 64 || !(nm8 = cx_text(dir + i, len / 2 - 1, 1))) continue;
    if (dir[i + 66] == 2 && !strcmp(nm8, "Workbook")) hit = dir + i, *old = 0;
    if (dir[i + 66] == 2 && !hit && !strcmp(nm8, "Book")) hit = dir + i, *old = 1;
    if (dir[i + 66] == 1 && !strcmp(nm8, "_VBA_PROJECT_CUR")) *vba = 1;
    if (dir[i + 66] == 5 && !ms) ms = cx_chain(&o, cx_u32(dir + i + 116), cx_u32(dir + i + 120), &nms);
    free(nm8);
  }
  if (hit) {
    size_t size = cx_u32(hit + 120);
    s = cx_u32(hit + 116);
    if (size >= cx_u32(p + 56)) out = cx_chain(&o, s, size, got);
    else {
      size_t z = (size_t)1 << (cx_u16(p + 32) < 12 ? cx_u16(p + 32) : 6);
      mini = cx_chain(&o, cx_u32(p + 60), n, &nm);
      if (size > nms) size = nms;
      if ((out = (uint8_t *)malloc(size + z + 1))) {
        for (*got = 0, guard = 0; *got < size && ((size_t)s + 1) * z <= nms && guard <= nm / 4; guard++) {
          memcpy(out + *got, ms + (size_t)s * z, z);
          *got += z;
          if (((size_t)s + 1) * 4 > nm) break;
          s = cx_u32(mini + 4 * (size_t)s);
        }
        if (*got > size) *got = size;
        out[*got] = 0;
      }
    }
  }
  free(mini);
  free(ms);
  free(dir);
  free(o.fat);
  return out;
}

/* ---- records ---- */
typedef struct {
  const uint8_t *p;
  size_t n, at;                        /* the stream; next record */
  uint32_t id;
  const uint8_t *b;                    /* body of the record */
  uint32_t len;
} cx_rec;
static int cx_next(cx_rec *r) {
  if (r->at + 4 > r->n) return 0;
  r->id = cx_u16(r->p + r->at);
  r->len = cx_u16(r->p + r->at + 2);
  if (r->len > r->n - r->at - 4) r->len = (uint32_t)(r->n - r->at - 4);
  r->b = r->p + r->at + 4;
  r->at += 4 + (size_t)r->len;
  return 1;
}
/* A record as short as this one counts as one with zeros behind. */
static uint32_t cx_w(const cx_rec *r, uint32_t at) {
  return at + 2 <= r->len ? cx_u16(r->b + at) : 0;
}
static uint32_t cx_l(const cx_rec *r, uint32_t at) {
  return at + 4 <= r->len ? cx_u32(r->b + at) : 0;
}
/* Characters that may go on in CONTINUE records, where a new byte tells their width. */
typedef struct {
  cx_rec *r;
  uint32_t at;
} cx_cur;
static int cx_cont(cx_cur *k) {
  cx_rec q = *k->r;
  if (!cx_next(&q) || q.id != 0x3C) return 0;
  *k->r = q;
  k->at = 0;
  return 1;
}
static uint32_t cx_byte(cx_cur *k) {
  while (k->at >= k->r->len) if (!cx_cont(k)) return 0;
  return k->r->b[k->at++];
}
static uint32_t cx_word(cx_cur *k) {
  uint32_t a = cx_byte(k);
  return a | cx_byte(k) << 8;
}
static void cx_skip(cx_cur *k, uint32_t n) {
  while (n) {
    uint32_t m = k->at < k->r->len ? k->r->len - k->at : 0;
    if (!m) {
      if (!cx_cont(k)) return;
      continue;
    }
    if (m > n) m = n;
    k->at += m;
    n -= m;
  }
}
static char *cx_chars(cx_cur *k, uint32_t n, int wide) {
  uint8_t *u = (uint8_t *)malloc((size_t)n * 2 + 1);
  uint32_t i = 0;
  char *o;
  if (!u) return NULL;
  while (i < n) {
    if (k->at >= k->r->len) {
      if (!cx_cont(k)) break;
      if (k->r->len) wide = k->r->b[k->at++] & 1;
      continue;
    }
    if (wide && k->at + 1 >= k->r->len) {
      k->at = k->r->len;
      continue;
    }
    u[2 * i] = k->r->b[k->at];
    u[2 * i + 1] = wide ? k->r->b[k->at + 1] : 0;
    k->at += wide ? 2 : 1;
    i++;
  }
  o = cx_text(u, i, 1);
  free(u);
  return o;
}
/* A string with its flags; lenb: bytes of the length in front. */
static char *cx_string(cx_cur *k, int lenb) {
  uint32_t n = lenb == 2 ? cx_word(k) : cx_byte(k), fl = cx_byte(k), runs = fl & 8 ? cx_word(k) : 0, ext = 0;
  if (fl & 4) {
    ext = cx_word(k);
    ext |= cx_word(k) << 16;
  }
  char *s = cx_chars(k, n, fl & 1);
  cx_skip(k, runs * 4);
  cx_skip(k, ext < 0x1000000 ? ext : 0);
  return s;
}
static char *cx_str_at(cx_rec *r, uint32_t at, int lenb, uint32_t *end) {       /* inside one record */
  cx_rec one = { r->b, r->len, r->len, r->id, r->b, r->len };
  cx_cur k = { &one, at };
  char *s = at < r->len ? cx_string(&k, lenb) : cx_dup("");
  if (end) *end = k.at;
  return s;
}

/* ---- formulas ---- */
static const struct {
  uint16_t id;
  int8_t args;                         /* -1: any number */
  const char *name;
} cx_fn[] = {
  {0, -1, "COUNT"}, {1, -1, "IF"}, {2, 1, "ISNA"}, {3, 1, "ISERROR"}, {4, -1, "SUM"}, {5, -1, "AVERAGE"}, {6, -1, "MIN"}, {7, -1, "MAX"}, {8, -1, "ROW"}, {9, -1, "COLUMN"}, {10, 0, "NA"}, {11, -1, "NPV"},
  {12, -1, "STDEV"}, {13, -1, "DOLLAR"}, {14, -1, "FIXED"}, {15, 1, "SIN"}, {16, 1, "COS"}, {17, 1, "TAN"}, {18, 1, "ATAN"}, {19, 0, "PI"}, {20, 1, "SQRT"}, {21, 1, "EXP"}, {22, 1, "LN"}, {23, 1, "LOG10"},
  {24, 1, "ABS"}, {25, 1, "INT"}, {26, 1, "SIGN"}, {27, 2, "ROUND"}, {28, -1, "LOOKUP"}, {29, -1, "INDEX"}, {30, 2, "REPT"}, {31, 3, "MID"}, {32, 1, "LEN"}, {33, 1, "VALUE"}, {34, 0, "TRUE"}, {35, 0, "FALSE"},
  {36, -1, "AND"}, {37, -1, "OR"}, {38, 1, "NOT"}, {39, 2, "MOD"}, {40, 3, "DCOUNT"}, {41, 3, "DSUM"}, {42, 3, "DAVERAGE"}, {43, 3, "DMIN"}, {44, 3, "DMAX"}, {45, 3, "DSTDEV"}, {46, -1, "VAR"}, {47, 3, "DVAR"},
  {48, 2, "TEXT"}, {49, -1, "LINEST"}, {50, -1, "TREND"}, {51, -1, "LOGEST"}, {52, -1, "GROWTH"}, {56, -1, "PV"}, {57, -1, "FV"}, {58, -1, "NPER"}, {59, -1, "PMT"}, {60, -1, "RATE"}, {61, 3, "MIRR"}, {62, -1, "IRR"},
  {63, 0, "RAND"}, {64, -1, "MATCH"}, {65, 3, "DATE"}, {66, 3, "TIME"}, {67, 1, "DAY"}, {68, 1, "MONTH"}, {69, 1, "YEAR"}, {70, -1, "WEEKDAY"}, {71, 1, "HOUR"}, {72, 1, "MINUTE"}, {73, 1, "SECOND"}, {74, 0, "NOW"},
  {75, 1, "AREAS"}, {76, 1, "ROWS"}, {77, 1, "COLUMNS"}, {78, -1, "OFFSET"}, {82, -1, "SEARCH"}, {83, 1, "TRANSPOSE"}, {86, 1, "TYPE"}, {97, 2, "ATAN2"}, {98, 1, "ASIN"}, {99, 1, "ACOS"}, {100, -1, "CHOOSE"},
  {101, -1, "HLOOKUP"}, {102, -1, "VLOOKUP"}, {105, 1, "ISREF"}, {109, -1, "LOG"}, {111, 1, "CHAR"}, {112, 1, "LOWER"}, {113, 1, "UPPER"}, {114, 1, "PROPER"}, {115, -1, "LEFT"}, {116, -1, "RIGHT"}, {117, 2, "EXACT"},
  {118, 1, "TRIM"}, {119, 4, "REPLACE"}, {120, -1, "SUBSTITUTE"}, {121, 1, "CODE"}, {124, -1, "FIND"}, {125, -1, "CELL"}, {126, 1, "ISERR"}, {127, 1, "ISTEXT"}, {128, 1, "ISNUMBER"}, {129, 1, "ISBLANK"}, {130, 1, "T"},
  {131, 1, "N"}, {140, 1, "DATEVALUE"}, {141, 1, "TIMEVALUE"}, {142, 3, "SLN"}, {143, 4, "SYD"}, {144, -1, "DDB"}, {148, -1, "INDIRECT"}, {162, 1, "CLEAN"}, {163, 1, "MDETERM"}, {164, 1, "MINVERSE"}, {165, 2, "MMULT"},
  {167, -1, "IPMT"}, {168, -1, "PPMT"}, {169, -1, "COUNTA"}, {183, -1, "PRODUCT"}, {184, 1, "FACT"}, {189, 3, "DPRODUCT"}, {190, 1, "ISNONTEXT"}, {193, -1, "STDEVP"}, {194, -1, "VARP"}, {195, 3, "DSTDEVP"},
  {196, 3, "DVARP"}, {197, -1, "TRUNC"}, {198, 1, "ISLOGICAL"}, {199, 3, "DCOUNTA"}, {204, -1, "USDOLLAR"}, {205, -1, "FINDB"}, {206, -1, "SEARCHB"}, {207, 4, "REPLACEB"}, {208, -1, "LEFTB"}, {209, -1, "RIGHTB"},
  {210, 3, "MIDB"}, {211, 1, "LENB"}, {212, 2, "ROUNDUP"}, {213, 2, "ROUNDDOWN"}, {214, 1, "ASC"}, {215, 1, "DBCS"}, {216, -1, "RANK"}, {219, -1, "ADDRESS"}, {220, -1, "DAYS360"}, {221, 0, "TODAY"}, {222, -1, "VDB"},
  {227, -1, "MEDIAN"}, {228, -1, "SUMPRODUCT"}, {229, 1, "SINH"}, {230, 1, "COSH"}, {231, 1, "TANH"}, {232, 1, "ASINH"}, {233, 1, "ACOSH"}, {234, 1, "ATANH"}, {235, 3, "DGET"}, {244, 1, "INFO"}, {247, -1, "DB"},
  {252, 2, "FREQUENCY"}, {261, 1, "ERROR.TYPE"}, {269, -1, "AVEDEV"}, {270, -1, "BETADIST"}, {271, 1, "GAMMALN"}, {272, -1, "BETAINV"}, {273, 4, "BINOMDIST"}, {274, 2, "CHIDIST"}, {275, 2, "CHIINV"}, {276, 2, "COMBIN"},
  {277, 3, "CONFIDENCE"}, {278, 3, "CRITBINOM"}, {279, 1, "EVEN"}, {280, 3, "EXPONDIST"}, {281, 3, "FDIST"}, {282, 3, "FINV"}, {283, 1, "FISHER"}, {284, 1, "FISHERINV"}, {285, 2, "FLOOR"}, {286, 4, "GAMMADIST"},
  {287, 3, "GAMMAINV"}, {288, 2, "CEILING"}, {289, 4, "HYPGEOMDIST"}, {290, 3, "LOGNORMDIST"}, {291, 3, "LOGINV"}, {292, 3, "NEGBINOMDIST"}, {293, 4, "NORMDIST"}, {294, 1, "NORMSDIST"}, {295, 3, "NORMINV"},
  {296, 1, "NORMSINV"}, {297, 3, "STANDARDIZE"}, {298, 1, "ODD"}, {299, 2, "PERMUT"}, {300, 3, "POISSON"}, {301, 3, "TDIST"}, {302, 4, "WEIBULL"}, {303, 2, "SUMXMY2"}, {304, 2, "SUMX2MY2"}, {305, 2, "SUMX2PY2"},
  {306, 2, "CHITEST"}, {307, 2, "CORREL"}, {308, 2, "COVAR"}, {309, 3, "FORECAST"}, {310, 2, "FTEST"}, {311, 2, "INTERCEPT"}, {312, 2, "PEARSON"}, {313, 2, "RSQ"}, {314, 2, "STEYX"}, {315, 2, "SLOPE"}, {316, 4, "TTEST"},
  {317, -1, "PROB"}, {318, -1, "DEVSQ"}, {319, -1, "GEOMEAN"}, {320, -1, "HARMEAN"}, {321, -1, "SUMSQ"}, {322, -1, "KURT"}, {323, -1, "SKEW"}, {324, -1, "ZTEST"}, {325, 2, "LARGE"}, {326, 2, "SMALL"}, {327, 2, "QUARTILE"},
  {328, 2, "PERCENTILE"}, {329, -1, "PERCENTRANK"}, {330, -1, "MODE"}, {331, 2, "TRIMMEAN"}, {332, 2, "TINV"}, {336, -1, "CONCATENATE"}, {337, 2, "POWER"}, {342, 1, "RADIANS"}, {343, 1, "DEGREES"}, {344, -1, "SUBTOTAL"},
  {345, -1, "SUMIF"}, {346, 2, "COUNTIF"}, {347, 1, "COUNTBLANK"}, {350, 4, "ISPMT"}, {351, 3, "DATEDIF"}, {352, 1, "DATESTRING"}, {353, 2, "NUMBERSTRING"}, {354, -1, "ROMAN"}, {358, -1, "GETPIVOTDATA"},
  {359, -1, "HYPERLINK"}, {360, 1, "PHONETIC"}, {361, -1, "AVERAGEA"}, {362, -1, "MAXA"}, {363, -1, "MINA"}, {364, -1, "STDEVPA"}, {365, -1, "VARPA"}, {366, -1, "STDEVA"}, {367, -1, "VARA"}
};
static const char *cats_xls_error(int code) {
  return code == 0x00 ? "#NULL!" : code == 0x07 ? "#DIV/0!" : code == 0x0F ? "#VALUE!" : code == 0x17 ? "#REF!" : code == 0x1D ? "#NAME?" : code == 0x24 ? "#NUM!" : "#N/A";
}
/* The stack holds pieces of text. */
#define CX_DEPTH 128
#define CX_LONG 32000
typedef struct {
  char *s[CX_DEPTH];
  int n, bad;
} cx_stk;
static void cx_push(cx_stk *k, char *s) {
  if (!s || k->n >= CX_DEPTH) {
    k->bad = 1;
    free(s);
  } else k->s[k->n++] = s;
}
static void cx_pushf(cx_stk *k, const char *a, const char *b, const char *c) {
  size_t la = strlen(a), lb = strlen(b), lc = strlen(c);
  char *o = la + lb + lc < CX_LONG ? (char *)malloc(la + lb + lc + 1) : NULL;
  if (o) {
    memcpy(o, a, la);
    memcpy(o + la, b, lb);
    memcpy(o + la + lb, c, lc + 1);
  }
  cx_push(k, o);
}
static char *cx_pop(cx_stk *k) {
  if (k->n > 0) return k->s[--k->n];
  k->bad = 1;
  return NULL;
}
static void cx_call(cx_stk *k, const char *name, int args) {
  size_t len = strlen(name) + 3;
  int i, a = k->n - args;
  char *o, *q;
  if (a < 0) {
    k->bad = 1;
    return;
  }
  for (i = a; i < k->n; i++) len += strlen(k->s[i]) + 1;
  o = len < CX_LONG ? (char *)malloc(len) : NULL;
  if (!o) {
    k->bad = 1;
    return;
  }
  q = o + sprintf(o, "%s(", name);
  for (i = a; i < k->n; i++) {
    size_t n = strlen(k->s[i]);
    if (i > a) *q++ = ',';
    memcpy(q, k->s[i], n);
    q += n;
    free(k->s[i]);
  }
  strcpy(q, ")");
  k->n = a;
  cx_push(k, o);
}
static char *cx_quoted(const char *s) {                                 /* a text as in a formula */
  size_t n = strlen(s), i;
  char *o = (char *)malloc(2 * n + 3), *q = o;
  if (!o) return NULL;
  *q++ = '"';
  for (i = 0; i < n; i++) {
    if (s[i] == '"') *q++ = '"';
    *q++ = s[i];
  }
  *q++ = '"';
  *q = 0;
  return o;
}
static int cx_ref(char *o, int r, int c, int rrel, int crel) {
  char t[4];
  int n = 0, k = 0;
  for (c++; c > 0 && n < 3; c = (c - 1) / 26) t[n++] = (char)('A' + (c - 1) % 26);
  if (!crel) o[k++] = '$';
  while (n) o[k++] = t[--n];
  return k + sprintf(o + k, "%s%d", rrel ? "" : "$", r + 1);
}
static int cx_plain(const char *s) {                                    /* may stand without quotes */
  size_t i;
  int cellish = 1;
  for (i = 0; s[i]; i++) {
    unsigned char c = (unsigned char)s[i];
    int al = (c | 32) >= 'a' && (c | 32) <= 'z', num = c >= '0' && c <= '9';
    if (!al && !num && c != '_' && c < 0x80) return 0;
    if (num && !i) return 0;
    if (!al && !num) cellish = 0;
  }
  return i > 0 && !(cellish && i < 11 && s[i - 1] >= '0' && s[i - 1] <= '9') && i > 2;
}
/* "Sheet1!" for entry i of the table of outside references. */
static char *cx_where(cats_xls *x, uint32_t i) {
  const char *a, *b, *q;
  size_t n;
  char *o, *w;
  if (i >= (uint32_t)x->next) return NULL;
  const struct cx_ext *e = &x->ext[i];
  if (e->sup < 0 || e->sup >= x->nsup) return NULL;
  if (x->sup[e->sup].kind != 1) {
    x->has |= CATS_XLS_HAS_LINKS;
    return NULL;
  }
  if (e->a == 0xFFFE) return cx_dup("");
  if (e->a >= x->nsheet || e->b >= x->nsheet) return cx_dup("#REF!");
  a = x->sheet[e->a].name;
  b = e->a == e->b ? "" : x->sheet[e->b].name;
  n = 2 * (strlen(a) + strlen(b)) + 6;
  if (!(o = w = (char *)malloc(n))) return NULL;
  int quote = !cx_plain(a) || (*b && !cx_plain(b));
  if (quote) *w++ = '\'';
  for (q = a; *q; q++) {
    if (*q == '\'') *w++ = '\'';
    *w++ = *q;
  }
  if (*b) *w++ = ':';
  for (q = b; *q; q++) {
    if (*q == '\'') *w++ = '\'';
    *w++ = *q;
  }
  if (quote) *w++ = '\'';
  *w++ = '!';
  *w = 0;
  return o;
}
/* rgce as text. The formula stands in cell (r, c); its references may be relative to it (shared formulas, conditions, names). */
static char *cx_formula(cats_xls *x, const uint8_t *p, size_t len, const uint8_t *more, size_t nmore, int r, int c) {
  static const char *const op[] = { "+", "-", "*", "/", "^", "&", "<", "<=", "=", ">=", ">", "<>", " ", ",", ":" };
  cx_stk k;
  size_t i = 0;
  char t[80], *a, *b, *w;
  memset(&k, 0, sizeof k);
#define CX_NEED(z) if (len - i < (size_t)(z)) { k.bad = 1; break; }
  while (i < len && !k.bad) {
    uint32_t id = p[i++], base = id & 0x40 ? (id | 0x20) & 0x3F : id & 0x3F;
    if (id >= 0x80) {
      k.bad = 1;
      break;
    }
    if (id >= 0x03 && id <= 0x11) {
      b = cx_pop(&k);
      a = cx_pop(&k);
      if (a && b) {
        size_t la = strlen(a);
        w = la + strlen(b) < CX_LONG ? (char *)malloc(la + strlen(b) + 4) : NULL;
        if (w) sprintf(w, "%s%s%s", a, op[id - 3], b);
        cx_push(&k, w);
      }
      free(a);
      free(b);
    }
    else if (id == 0x12 || id == 0x13 || id == 0x14 || id == 0x15) {
      if ((a = cx_pop(&k))) cx_pushf(&k, id == 0x12 ? "+" : id == 0x13 ? "-" : id == 0x15 ? "(" : "", a, id == 0x14 ? "%" : id == 0x15 ? ")" : "");
      free(a);
    }
    else if (id == 0x16) cx_push(&k, cx_dup(""));
    else if (id == 0x17) {
      CX_NEED(2);
      uint32_t n = p[i], wide = p[i + 1] & 1, j;
      i += 2;
      CX_NEED(n << wide);
      uint8_t u[512];
      for (j = 0; j < n; j++) {
        u[2 * j] = p[i + (j << wide)];
        u[2 * j + 1] = wide ? p[i + 2 * j + 1] : 0;
        if (!u[2 * j] && !u[2 * j + 1]) u[2 * j] = ',';                 /* the items of a list */
      }
      i += n << wide;
      a = cx_text(u, n, 1);
      cx_push(&k, a ? cx_quoted(a) : NULL);
      free(a);
    }
    else if (id == 0x19) {
      CX_NEED(3);
      uint32_t f = p[i], n = cx_u16(p + i + 1);
      i += 3;
      if (f & 0x04) {
        CX_NEED(2 * ((size_t)n + 1));
        i += 2 * ((size_t)n + 1);
      }
      if (f & 0x10) cx_call(&k, "SUM", 1);
    }
    else if (id == 0x1C || id == 0x1D) {
      CX_NEED(1);
      cx_push(&k, cx_dup(id == 0x1C ? cats_xls_error(p[i]) : p[i] ? "TRUE" : "FALSE"));
      i++;
    }
    else if (id == 0x1E) {
      CX_NEED(2);
      snprintf(t, sizeof t, "%u", (unsigned)cx_u16(p + i));
      cx_push(&k, cx_dup(t));
      i += 2;
    }
    else if (id == 0x1F) {
      CX_NEED(8);
      double d = cx_f64(p + i);
      i += 8;
      if (!(d > -1e308 && d < 1e308)) d = 0;
      snprintf(t, sizeof t, "%.15g", d);
      if (strtod(t, NULL) != d) snprintf(t, sizeof t, "%.17g", d);
      cx_push(&k, cx_dup(t));
    }
    else if (base == 0x20) {                                             /* {1,2;3,4}: the values stand behind the formula */
      CX_NEED(7);
      i += 7;
      if (nmore < 3) {
        k.bad = 1;
        break;
      }
      int cols = more[0] + 1, rows = (int)cx_u16(more + 1) + 1, q;
      size_t cap = 64, n = 0;
      more += 3;
      nmore -= 3;
      a = (char *)malloc(cap);
      if (a) a[n++] = '{';
      for (q = 0; a && q < rows * cols; q++) {
        char *v = NULL;
        size_t m;
        if (nmore < 9 && !(nmore >= 4 && more[0] == 2)) break;
        if (more[0] == 2) {
          uint32_t z = cx_u16(more + 1), wide = more[3] & 1;
          if (nmore - 4 < (size_t)z << wide) break;
          char *s = cx_text(more + 4, z, (int)wide);
          if (s) v = cx_quoted(s);
          free(s);
          more += 4 + ((size_t)z << wide);
          nmore -= 4 + ((size_t)z << wide);
        } else {
          if (more[0] == 1) {
            double d = cx_f64(more + 1);
            snprintf(t, sizeof t, "%.15g", d > -1e308 && d < 1e308 ? d : 0);
          }
          else snprintf(t, sizeof t, "%s", more[0] == 4 ? more[1] ? "TRUE" : "FALSE" : more[0] == 0x10 ? cats_xls_error(more[1]) : "\"\"");
          v = cx_dup(t);
          more += 9;
          nmore -= 9;
        }
        if (!v) break;
        m = strlen(v);
        if (n + m + 3 > cap) {
          char *z = n + m < CX_LONG ? (char *)realloc(a, cap = (n + m + 3) * 2) : NULL;
          if (!z) {
            free(v);
            break;
          }
          a = z;
        }
        if (q) a[n++] = q % cols ? ',' : ';';
        memcpy(a + n, v, m);
        n += m;
        free(v);
      }
      if (a && q == rows * cols) {
        a[n++] = '}';
        a[n] = 0;
        cx_push(&k, a);
      } else {
        free(a);
        k.bad = 1;
      }
    }
    else if (base == 0x21 || base == 0x22) {
      size_t j, nf = sizeof cx_fn / sizeof *cx_fn;
      int args = -1;
      uint32_t f;
      CX_NEED(base == 0x21 ? 2 : 3);
      if (base == 0x22) args = p[i++] & 0x7F;
      f = cx_u16(p + i) & 0x7FFF;
      i += 2;
      for (j = 0; j < nf && cx_fn[j].id != f; j++) {}
      if (f == 255 && args > 0 && k.n >= args) {                         /* its name is the first argument */
        a = k.s[k.n - args];
        memmove(&k.s[k.n - args], &k.s[k.n - args + 1], sizeof *k.s * (size_t)(args - 1));
        k.n--;
        cx_call(&k, !strncmp(a, "_xlfn.", 6) ? a + 6 : a, args - 1);
        free(a);
      }
      else if (j < nf && (args >= 0 || cx_fn[j].args >= 0)) cx_call(&k, cx_fn[j].name, args >= 0 ? args : cx_fn[j].args);
      else k.bad = 1;
    }
    else if (base == 0x23 || base == 0x39) {
      uint32_t n, at = 0;
      const char *s = NULL;
      CX_NEED(base == 0x23 ? 4 : 6);
      if (base == 0x39) {
        at = cx_u16(p + i);
        i += 2;
      }
      n = cx_u16(p + i);
      i += 4;
      if (base == 0x23) s = n && n <= (uint32_t)x->nname ? x->name[n - 1].name : NULL;
      else if (at < (uint32_t)x->next && x->ext[at].sup >= 0 && x->ext[at].sup < x->nsup) {
        const struct cx_sup *u = &x->sup[x->ext[at].sup];
        if (u->kind == 1) s = n && n <= (uint32_t)x->nname ? x->name[n - 1].name : NULL;
        else if (u->kind == 2) s = n && n <= (uint32_t)u->nname ? u->name[n - 1] : NULL;
        else x->has |= CATS_XLS_HAS_LINKS;
      }
      cx_push(&k, s && *s ? cx_dup(s) : NULL);
    }
    else if (base == 0x24 || base == 0x2C || base == 0x3A || base == 0x25 || base == 0x2D || base == 0x3B) {
      int d3 = base >= 0x3A, area = base & 1, rel = base == 0x2C || base == 0x2D, z = 0, j;
      char *wh = NULL;
      CX_NEED((d3 ? 2 : 0) + (area ? 8 : 4));
      if (d3) {
        wh = cx_where(x, cx_u16(p + i));
        i += 2;
        if (!wh) {
          k.bad = 1;
          break;
        }
      }
      int rr[2], cc[2], fr[2], fc[2];
      for (j = 0; j <= area; j++) {
        uint32_t cw = cx_u16(p + i + (area ? 4 : 2) + 2 * j);
        rr[j] = (int)cx_u16(p + i + 2 * j);
        cc[j] = (int)(cw & 0xFF);
        fr[j] = cw >> 15 & 1;
        fc[j] = cw >> 14 & 1;
        if (rel && fr[j]) rr[j] = (rr[j] + r) & 0xFFFF;
        if (rel && fc[j]) cc[j] = (cc[j] + c) & 0xFF;
      }
      i += area ? 8 : 4;
      if (area && rr[0] == 0 && rr[1] == 65535) {                        /* A:C */
        char u[16], v[16];
        u[cx_ref(u, 0, cc[0], 1, fc[0]) - 1] = 0;
        v[cx_ref(v, 0, cc[1], 1, fc[1]) - 1] = 0;
        snprintf(t, sizeof t, "%s:%s", u, v);
      }
      else if (area && cc[0] == 0 && cc[1] == 255) snprintf(t, sizeof t, "%s%d:%s%d", fr[0] ? "" : "$", rr[0] + 1, fr[1] ? "" : "$", rr[1] + 1);
      else {
        z = cx_ref(t, rr[0], cc[0], fr[0], fc[0]);
        if (area) {
          t[z++] = ':';
          cx_ref(t + z, rr[1], cc[1], fr[1], fc[1]);
        }
      }
      if (wh && !strcmp(wh, "#REF!")) cx_push(&k, cx_dup(wh));
      else cx_pushf(&k, wh ? wh : "", t, "");
      free(wh);
    }
    else if (base == 0x26 || base == 0x27 || base == 0x28) {
      CX_NEED(6);
      i += 6;
      if (base == 0x26 && nmore >= 2) {                                  /* its ranges stand behind, too */
        size_t z = 2 + 8 * (size_t)cx_u16(more);
        if (z > nmore) z = nmore;
        more += z;
        nmore -= z;
      }
    }
    else if (base == 0x29 || base == 0x2E || base == 0x2F) {
      CX_NEED(2);
      i += 2;
    }
    else if (base == 0x2A || base == 0x2B || base == 0x3C || base == 0x3D) {
      size_t z = base == 0x2A ? 4 : base == 0x2B ? 8 : base == 0x3C ? 6 : 10;
      CX_NEED(z);
      i += z;
      cx_push(&k, cx_dup("#REF!"));
    }
    else k.bad = 1;
  }
#undef CX_NEED
  a = !k.bad && k.n == 1 ? k.s[--k.n] : NULL;
  while (k.n > 0) free(k.s[--k.n]);
  return a;
}

/* ---- colours ---- */
static uint32_t cx_color(const cats_xls *x, uint32_t i) {
  static const uint32_t base[8] = { 0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF };
  return i < 8 ? base[i] : i < 64 ? x->pal[i - 8] : CATS_XLS_AUTO;
}
static uint32_t cx_ground(const cats_xls *x, uint32_t i) {               /* of a fill: 64 is the text, 65 the paper */
  return i == 64 ? 0x000000 : i == 65 ? 0xFFFFFF : cx_color(x, i);
}
static double cx_hue(double p, double q, double t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  return t < 1. / 6 ? p + (q - p) * 6 * t : t < .5 ? q : t < 2. / 3 ? p + (q - p) * (2. / 3 - t) * 6 : p;
}
static uint32_t cx_tint(uint32_t c, double tint) {                       /* lighter or darker, as in the theme of Excel */
  double v[3] = { (c >> 16) / 255., (c >> 8 & 255) / 255., (c & 255) / 255. }, hi = v[0], lo = v[0], h = 0, s = 0, l, d, p, q;
  int i;
  uint32_t o = 0;
  for (i = 1; i < 3; i++) {
    if (v[i] > hi) hi = v[i];
    if (v[i] < lo) lo = v[i];
  }
  l = (hi + lo) / 2;
  d = hi - lo;
  if (d > 1e-9) {
    s = l > .5 ? d / (2 - hi - lo) : d / (hi + lo);
    h = hi == v[0] ? (v[1] - v[2]) / d + (v[1] < v[2] ? 6 : 0) : hi == v[1] ? (v[2] - v[0]) / d + 2 : (v[0] - v[1]) / d + 4;
    h /= 6;
  }
  l = tint < 0 ? l * (1 + tint) : l * (1 - tint) + tint;
  q = l < .5 ? l * (1 + s) : l + s - l * s;
  p = 2 * l - q;
  for (i = 0; i < 3; i++) {
    double z = s > 0 ? cx_hue(p, q, h + (1 - i) / 3.) : l;
    o = o << 8 | (uint32_t)(z < 0 ? 0 : z > 1 ? 255 : z * 255 + .5);
  }
  return o;
}
/* The colours of Excel 2007 and later, which the old palette only comes near to. */
static uint32_t cx_full(const cats_xls *x, const uint8_t *p, uint32_t old) {
  static const uint32_t th[] = { 0xFFFFFF, 0x000000, 0xEEECE1, 0x1F497D, 0x4F81BD, 0xC0504D, 0x9BBB59, 0x8064A2, 0x4BACC6, 0xF79646, 0x0000FF, 0x800080 };
  uint32_t kind = cx_u16(p), v = cx_u32(p + 4);
  int t = (int16_t)cx_u16(p + 2);
  uint32_t c = kind == 1 ? cx_color(x, v) : kind == 2 ? (v & 255) << 16 | (v & 0xFF00) | (v >> 16 & 255) : kind == 3 && v < 12 ? th[v] : old;
  return c != CATS_XLS_AUTO && t ? cx_tint(c, t / 32767.) : c;
}

/* ---- pictures ---- */
typedef struct {
  const uint8_t *p;
  size_t n;
  char ext[5];
} cx_blip;
static void cx_blip_get(cats_xls *x, const uint8_t *p, size_t n, cx_blip *o) {       /* one picture record */
  uint32_t inst, type, len;
  size_t skip;
  if (n < 8) return;
  inst = cx_u16(p) >> 4;
  type = cx_u16(p + 2);
  len = cx_u32(p + 4);
  p += 8;
  if (len > n - 8) len = (uint32_t)(n - 8);
  if (type != 0xF01D && type != 0xF01E && type != 0xF01F && type != 0xF02A) return;
  skip = inst & 1 ? 33 : 17;
  if (type == 0xF02A || type == 0xF01D) skip = inst == 0x46B || inst == 0x6E3 ? 33 : 17;
  if (len <= skip) return;
  o->p = p + skip;
  o->n = len - skip;
  strcpy(o->ext, type == 0xF01E ? "png" : type == 0xF01F ? "bmp" : "jpg");
  if (type == 0xF01F && o->n > 40) {                                     /* without the header of a file */
    uint32_t hs = cx_u32(o->p), bits = cx_u16(o->p + 14), used = cx_u32(o->p + 32), at;
    uint8_t *q, **w;
    if (hs < 40 || hs > o->n) hs = 40;
    if (!used && bits <= 8) used = 1u << bits;
    if (used > 256) used = 0;
    at = 14 + hs + used * 4 + (hs == 40 && cx_u32(o->p + 16) == 3 ? 12 : 0);
    if (!(q = (uint8_t *)malloc(o->n + 14))) return;
    memset(q, 0, 14);
    q[0] = 'B';
    q[1] = 'M';
    len = (uint32_t)o->n + 14;
    for (type = 0; type < 4; type++) {
      q[2 + type] = (uint8_t)(len >> 8 * type);
      q[10 + type] = (uint8_t)(at >> 8 * type);
    }
    memcpy(q + 14, o->p, o->n);
    if (!(w = CX_ADD(uint8_t *, x->own, x->nown))) {
      free(q);
      return;
    }
    *w = q;
    x->nown++;
    o->p = q;
    o->n += 14;
  }
}
static int cx_blips(cats_xls *x, const uint8_t *p, size_t n, cx_blip *o, int max, int depth) {
  int k = 0;
  while (n >= 8 && k < max) {
    uint32_t type = cx_u16(p + 2), len = cx_u32(p + 4);
    if (len > n - 8) len = (uint32_t)(n - 8);
    if (type == 0xF007) {
      size_t at = 36 + (len >= 36 ? p[8 + 33] : 0);
      memset(&o[k], 0, sizeof *o);
      if (len > at) cx_blip_get(x, p + 8 + at, len - at, &o[k]);
      k++;
    }
    else if ((type == 0xF000 || type == 0xF001) && depth < 4) k += cx_blips(x, p + 8, len, o + k, max - k, depth + 1);
    p += 8 + (size_t)len;
    n -= 8 + (size_t)len;
  }
  return k;
}
static void cx_shapes(cats_xls_sheet *s, const uint8_t *p, size_t n, const cx_blip *bl, int nbl, int depth) {
  uint32_t pib = 0;
  const uint8_t *an = NULL;
  while (n >= 8) {
    uint32_t type = cx_u16(p + 2), len = cx_u32(p + 4), i;
    if (len > n - 8) len = (uint32_t)(n - 8);
    if (type >= 0xF002 && type <= 0xF004 && depth < 12) cx_shapes(s, p + 8, len, bl, nbl, depth + 1);
    else if (type == 0xF00B) {
      uint32_t c = cx_u16(p) >> 4;
      for (i = 0; i < c && 6 * i + 6 <= len; i++) if ((cx_u16(p + 8 + 6 * i) & 0x3FFF) == 0x104) pib = cx_u32(p + 10 + 6 * i);
    }
    else if (type == 0xF010 && len >= 18) an = p + 8;
    p += 8 + (size_t)len;
    n -= 8 + (size_t)len;
  }
  if (pib && pib <= (uint32_t)nbl && bl[pib - 1].p && an) {
    cats_xls_pic *q = CX_ADD(cats_xls_pic, s->pic, s->npic);
    if (!q) return;
    s->npic++;
    q->c0 = cx_u16(an + 2) + cx_u16(an + 4) / 1024.;
    q->r0 = cx_u16(an + 6) + cx_u16(an + 8) / 256.;
    q->c1 = cx_u16(an + 10) + cx_u16(an + 12) / 1024.;
    q->r1 = cx_u16(an + 14) + cx_u16(an + 16) / 256.;
    q->p = bl[pib - 1].p;
    q->n = bl[pib - 1].n;
    memcpy(q->ext, bl[pib - 1].ext, sizeof q->ext);
  }
}
/* Adds the body of a record and its continuations to *v. */
static void cx_join(cx_rec *r, uint8_t **v, size_t *n, size_t *cap) {
  cx_cur k = { r, 0 };
  do {
    if (*n + r->len + 1 > *cap) {
      uint8_t *q = (uint8_t *)realloc(*v, *cap = (*n + r->len + 1) * 2);
      if (!q) return;
      *v = q;
    }
    memcpy(*v + *n, r->b, r->len);
    *n += r->len;
  } while (cx_cont(&k));
}

/* ---- the workbook ---- */
static void cx_globals(cats_xls *x, cx_rec *r) {
  static const uint32_t pal[56] = { 0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080,
    0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF,
    0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696,
    0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333
  };
  uint32_t i, xfs = 0;
  size_t cap = 0, *at = NULL;
  int nat = 0, k;
  memcpy(x->pal, pal, sizeof pal);
  while (cx_next(r) && r->id != 0x0A) {
    size_t here = r->at - 4 - r->len;
    if (r->id == 0x3D) x->active = (int)cx_w(r, 10);
    else if (r->id == 0x22) x->d1904 = cx_w(r, 0) == 1;
    else if (r->id == 0x92) {
      for (i = 0; i < 56 && i < cx_w(r, 0) && 2 + 4 * i + 4 <= r->len; i++) x->pal[i] = (uint32_t)r->b[2 + 4 * i] << 16 | (uint32_t)r->b[3 + 4 * i] << 8 | r->b[4 + 4 * i];
    }
    else if (r->id == 0x85 && r->len > 8 && x->nsheet < 4096) {
      cats_xls_sheet *s = CX_ADD(cats_xls_sheet, x->sheet, x->nsheet);
      char *t;
      if (!s) break;
      x->nsheet++;
      s->pos = cx_l(r, 0);
      s->state = r->b[4] & 3;
      s->chart = r->b[5] != 0;
      if ((t = cx_str_at(r, 6, 1, NULL))) snprintf(s->name, sizeof s->name, "%s", t);
      free(t);
    }
    /* everything that needs the palette, the sheets or the names waits until they are known */
    else if (r->id == 0x31 || r->id == 0xE0 || r->id == 0x41E || r->id == 0x18 || r->id == 0x17 || r->id == 0x1AE || r->id == 0x23 || r->id == 0x87D || r->id == 0x87C) {
      size_t *q = CX_ADD(size_t, at, nat);
      if (!q) break;
      *q = here;
      nat++;
    }
    else if (r->id == 0xFC) {
      cx_cur c = { r, 8 };
      uint32_t n = cx_l(r, 4);
      if (x->nsst) continue;
      for (i = 0; i < n; i++) {
        cx_rec peek = *r;
        if (c.at >= r->len && (!cx_next(&peek) || peek.id != 0x3C)) break;
        char *s = cx_string(&c, 2), **q = CX_ADD(char *, x->sst, x->nsst);
        if (!q) {
          free(s);
          break;
        }
        *q = s;
        x->nsst++;
      }
    }
    else if (r->id == 0xEB) cx_join(r, &x->art, &x->nart, &cap);
  }
  for (k = 0; k < nat; k++) {
    cx_rec q = { x->wb, x->nwb, at[k], 0, NULL, 0 };
    char *t;
    if (!cx_next(&q)) continue;
    if (q.id == 0x31) {
      cats_xls_font *f;
      if (x->nfont == 4 && CX_ADD(cats_xls_font, x->font, 4)) x->nfont++;          /* number 4 does not exist */
      if (!(f = CX_ADD(cats_xls_font, x->font, x->nfont))) continue;
      x->nfont++;
      f->size = (int)cx_w(&q, 0);
      f->italic = cx_w(&q, 2) >> 1 & 1;
      f->strike = cx_w(&q, 2) >> 3 & 1;
      f->color = cx_color(x, cx_w(&q, 4));
      f->bold = cx_w(&q, 6) >= 600;
      f->under = q.len > 10 ? q.b[10] : 0;
      if ((t = cx_str_at(&q, 14, 1, NULL))) snprintf(f->name, sizeof f->name, "%.99s", t);
      free(t);
    }
    else if (q.id == 0x41E) {
      cats_xls_fmt *f = CX_ADD(cats_xls_fmt, x->fmt, x->nfmt);
      if (!f) continue;
      f->id = (int)cx_w(&q, 0);
      f->s = cx_str_at(&q, 2, 2, NULL);
      x->nfmt++;
    }
    else if (q.id == 0xE0) {
      cats_xls_xf *f = CX_ADD(cats_xls_xf, x->xf, x->nxf);
      uint32_t al = cx_w(&q, 6), b = cx_l(&q, 10), t2 = cx_l(&q, 14), pc = cx_w(&q, 18);
      if (!f) continue;
      x->nxf++;
      f->font = (int)cx_w(&q, 0);
      f->fmt = (int)cx_w(&q, 2);
      f->locked = cx_w(&q, 4) & 1;
      f->hidden = cx_w(&q, 4) >> 1 & 1;
      f->halign = al & 7;
      f->wrap = al >> 3 & 1;
      f->valign = al >> 4 & 7;
      f->indent = cx_w(&q, 8) & 15;
      f->shrink = cx_w(&q, 8) >> 4 & 1;
      for (i = 0; i < 4; i++) f->border[i] = b >> 4 * i & 15;
      f->bcolor[0] = cx_color(x, b >> 16 & 127);
      f->bcolor[1] = cx_color(x, b >> 23 & 127);
      f->bcolor[2] = cx_color(x, t2 & 127);
      f->bcolor[3] = cx_color(x, t2 >> 7 & 127);
      f->pattern = t2 >> 26 & 63;
      f->fg = cx_ground(x, pc & 127);
      f->bg = cx_ground(x, pc >> 7 & 127);
    }
    else if (q.id == 0x87C) xfs = cx_w(&q, 14);
    else if (q.id == 0x17) {
      uint32_t n = cx_w(&q, 0);
      cx_cur c = { &q, 2 };
      for (i = 0; i < n; i++) {
        struct cx_ext *e;
        if (c.at >= q.len && !cx_cont(&c)) break;
        if (!(e = CX_ADD(struct cx_ext, x->ext, x->next))) break;
        x->next++;
        e->sup = (int)cx_word(&c);
        e->a = (int)cx_word(&c);
        e->b = (int)cx_word(&c);
      }
    }
    else if (q.id == 0x1AE) {
      struct cx_sup *s = CX_ADD(struct cx_sup, x->sup, x->nsup);
      if (!s) continue;
      x->nsup++;
      s->kind = q.len == 4 ? cx_w(&q, 2) == 0x0401 ? 1 : cx_w(&q, 2) == 0x3A01 ? 2 : 0 : 0;
    }
    else if (q.id == 0x23 && x->nsup) {
      struct cx_sup *s = &x->sup[x->nsup - 1];
      char **w = CX_ADD(char *, s->name, s->nname);
      if (!w) continue;
      *w = cx_str_at(&q, 6, 1, NULL);
      s->nname++;
    }
    else if (q.id == 0x18) {
      cats_xls_name *m = CX_ADD(cats_xls_name, x->name, x->nname);
      uint32_t n = q.len > 3 ? q.b[3] : 0, wide = q.len > 14 ? q.b[14] & 1 : 0;
      if (!m) continue;
      x->nname++;
      m->hidden = cx_w(&q, 0) & 1;
      m->sheet = (int)cx_w(&q, 8);
      if (15 + ((size_t)n << wide) > q.len) continue;
      if (cx_w(&q, 0) & 0x20) m->builtin = q.b[15];
      else if ((t = cx_text(q.b + 15, n, (int)wide))) {
        snprintf(m->name, sizeof m->name, "%s", t);
        free(t);
      }
    }
  }
  for (k = 0; k < nat; k++) {                                            /* these may name each other */
    cx_rec q = { x->wb, x->nwb, at[k], 0, NULL, 0 };
    if (!cx_next(&q)) continue;
    if (q.id == 0x87D && xfs == (uint32_t)x->nxf && cx_w(&q, 14) < (uint32_t)x->nxf) {
      cats_xls_xf *f = &x->xf[cx_w(&q, 14)];
      uint32_t n = cx_w(&q, 18), o = 20;
      for (i = 0; i < n && o + 4 <= q.len; i++) {
        uint32_t type = cx_w(&q, o), z = cx_w(&q, o + 2);
        if (z < 4) break;
        if (z >= 20 && o + 12 <= q.len) {
          const uint8_t *c = q.b + o + 4;
          if (type == 4) f->fg = cx_full(x, c, f->fg);
          else if (type == 5) f->bg = cx_full(x, c, f->bg);
          else if (type >= 7 && type <= 10) f->bcolor[type < 9 ? type - 5 : type - 9] = cx_full(x, c, f->bcolor[type < 9 ? type - 5 : type - 9]);
          else if (type == 13 && f->font >= 0 && f->font < x->nfont) {    /* the font may serve other cells, too */
            uint32_t col = cx_full(x, c, x->font[f->font].color);
            if (col != x->font[f->font].color && x->nfont < 30000) {
              cats_xls_font keep = x->font[f->font], *w = CX_ADD(cats_xls_font, x->font, x->nfont);
              if (w) {
                *w = keep;
                w->color = col;
                f->font = x->nfont++;
              }
            }
          }
        }
        o += z;
      }
    }
  }
  int names = 0;
  for (k = 0; k < nat; k++) {
    cx_rec q = { x->wb, x->nwb, at[k], 0, NULL, 0 };
    if (!cx_next(&q) || q.id != 0x18 || names >= x->nname) continue;
    cats_xls_name *m = &x->name[names++];
    size_t n = q.len > 3 ? q.b[3] : 0, wide = q.len > 14 ? q.b[14] & 1 : 0, o = 15 + (n << wide), z = cx_w(&q, 4);
    if (z && o + z <= q.len) m->f = cx_formula(x, q.b + o, z, q.b + o + z, q.len - o - z, 0, 0);
  }
  free(at);
}
static char *cx_utf16(const uint8_t **p, size_t *n, size_t bytes) {       /* takes bytes off *p */
  size_t k;
  char *s;
  if (bytes > *n) bytes = *n;
  for (k = 0; k < bytes / 2 && cx_u16(*p + 2 * k); k++) {}
  s = cx_text(*p, k, 1);
  *p += bytes;
  *n -= bytes;
  return s;
}
static void cx_hlink(cats_xls_sheet *s, const cx_rec *r) {
  static const uint8_t url[] = { 0xE0, 0xC9, 0xEA, 0x79 }, file[] = { 3, 3, 0, 0 };
  const uint8_t *p = r->b + 32;
  size_t n = r->len > 32 ? r->len - 32 : 0;
  char *to = NULL, *mark = NULL, *o;
  uint32_t f = cx_l(r, 28), z;
  cats_xls_link *l;
#define CX_LEN(k) (n < 4 ? 0 : (z = cx_u32(p), p += 4, n -= 4, (size_t)(z < 0x100000 ? z : 0) * (k)))
  if (f & 0x14) free(cx_utf16(&p, &n, CX_LEN(2)));
  if (f & 0x80) free(cx_utf16(&p, &n, CX_LEN(2)));
  if (f & 1 && f & 0x100) to = cx_utf16(&p, &n, CX_LEN(2));
  else if (f & 1 && n >= 16) {
    const uint8_t *id = p;
    p += 16;
    n -= 16;
    if (!memcmp(id, url, 4)) to = cx_utf16(&p, &n, CX_LEN(1));
    else if (!memcmp(id, file, 4) && n >= 6) {
      size_t a = cx_u32(p + 2);
      const uint8_t *q = p + 6;
      if (a > n - 6) a = n - 6;
      p += 6 + a;
      n -= 6 + a;
      size_t skip = n < 24 ? n : 24;
      p += skip;
      n -= skip;
      size_t ex = CX_LEN(1);
      if (ex > 6 && n >= 6) {
        size_t b = cx_u32(p);
        p += 6;
        n -= 6;
        to = cx_utf16(&p, &n, b < ex ? b : ex - 6);
      }
      else to = cx_text(q, a, 0);
    }
  }
  if (f & 8) mark = cx_utf16(&p, &n, CX_LEN(2));
#undef CX_LEN
  z = (uint32_t)((to ? strlen(to) : 0) + (mark ? strlen(mark) : 0) + 2);
  if (((to && *to) || (mark && *mark)) && (o = (char *)malloc(z))) {
    snprintf(o, z, "%s%s%s", to ? to : "", mark && *mark ? "#" : "", mark ? mark : "");
    if ((l = CX_ADD(cats_xls_link, s->link, s->nlink))) {
      s->nlink++;
      l->g.r0 = (int)cx_w(r, 0);
      l->g.r1 = (int)cx_w(r, 2);
      l->g.c0 = (int)cx_w(r, 4);
      l->g.c1 = (int)cx_w(r, 6);
      l->url = o;
    } else free(o);
  }
  free(to);
  free(mark);
}
static cats_xls_cell *cx_cell(cats_xls_sheet *s, uint32_t r, uint32_t c, uint32_t xf) {
  cats_xls_cell *q = CX_ADD(cats_xls_cell, s->cell, s->ncell);
  if (!q) return NULL;
  s->ncell++;
  q->r = (int)r;
  q->c = (int)(c & 255);
  q->xf = (int)xf;
  return q;
}
static double cx_rk(uint32_t v) {
  double d;
  uint64_t u = (uint64_t)(v & ~3u) << 32;
  if (v & 2) d = (double)((int32_t)v >> 2);
  else memcpy(&d, &u, 8);
  return v & 1 ? d / 100 : d;
}
static void cx_sheet(cats_xls *x, cats_xls_sheet *s, const cx_blip *bl, int nbl) {
  cx_rec R = { x->wb, x->nwb, s->pos, 0, NULL, 0 }, *r = &R;
  struct sh {                                                            /* shared and array formulas */
    cats_xls_range g;
    const uint8_t *p, *more;
    uint32_t n, nmore;
    int arr;
  } *sh = NULL;
  struct wait {                                                          /* cells that use them */
    int cell, r, c;
  } *wait = NULL;
  struct txt {
    int id;
    char *s;
  } *txt = NULL;
  int nsh = 0, nwait = 0, ntxt = 0, depth = 0, last = -1, obj = -1, pics = 0, shapes = 0, i, k;
  int crow = 0, ccol = 0, pane = 3;
  uint8_t *art = NULL;
  size_t nart = 0, cap = 0;
  cats_xls_range *cr = NULL;
  int ncr = 0;
  s->defw = 8;
  s->defh = 0;
  s->paper = 0;
  s->scale = 100;
  s->fitw = s->fith = 1;
  s->margin[0] = s->margin[1] = .7;
  s->margin[2] = s->margin[3] = .75;
  s->tab = CATS_XLS_AUTO;
  if (!cx_next(r) || r->id != 0x809) return;
  while (cx_next(r)) {
    uint32_t n = r->len;
    const uint8_t *b = r->b;
    cats_xls_cell *c;
    if (r->id == 0x809) {                                                /* a chart inside */
      if (cx_w(r, 2) == 0x20) x->has |= CATS_XLS_HAS_CHARTS;
      depth++;
      continue;
    }
    if (r->id == 0x0A) {
      if (!depth--) break;
      continue;
    }
    if (depth) continue;
    switch (r->id) {
      case 0x0FD: if (n >= 10 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          uint32_t q = cx_l(r, 6);
          if (q < (uint32_t)x->nsst && x->sst[q]) {
            c->type = CATS_XLS_STR;
            c->s = cx_dup(x->sst[q]);
          }
        }
        break;
      case 0x204: case 0x0D6: if (n >= 8 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          c->type = CATS_XLS_STR;
          c->s = cx_str_at(r, 6, 2, NULL);
        }
        break;
      case 0x203: if (n >= 14 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          c->type = CATS_XLS_NUM;
          c->n = cx_f64(b + 6);
        }
        break;
      case 0x27E: if (n >= 10 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          c->type = CATS_XLS_NUM;
          c->n = cx_rk(cx_u32(b + 6));
        }
        break;
      case 0x0BD: for (i = 0; 4 + 6 * (i + 1) + 2 <= (int)n; i++) if ((c = cx_cell(s, cx_w(r, 0), cx_w(r, 2) + (uint32_t)i, cx_u16(b + 4 + 6 * i)))) {
            c->type = CATS_XLS_NUM;
            c->n = cx_rk(cx_u32(b + 6 + 6 * i));
          }
        break;
      case 0x201: if (n >= 6) cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)); break;
      case 0x0BE: for (i = 0; 4 + 2 * (i + 1) + 2 <= (int)n; i++) cx_cell(s, cx_w(r, 0), cx_w(r, 2) + (uint32_t)i, cx_u16(b + 4 + 2 * i)); break;
      case 0x205: if (n >= 8 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          c->type = b[7] ? CATS_XLS_ERR : CATS_XLS_BOOL;
          c->n = b[6];
        }
        break;
      case 0x006: if (n >= 22 && (c = cx_cell(s, cx_w(r, 0), cx_w(r, 2), cx_w(r, 4)))) {
          uint32_t z = cx_w(r, 20);
          last = s->ncell - 1;
          if (cx_u16(b + 12) != 0xFFFF) {
            c->type = CATS_XLS_NUM;
            c->n = cx_f64(b + 6);
          } else {
            c->type = b[6] == 0 ? CATS_XLS_STR : b[6] == 1 ? CATS_XLS_BOOL : b[6] == 2 ? CATS_XLS_ERR : CATS_XLS_STR;
            c->n = b[8];
          }
          if (z > n - 22) z = n - 22;
          if (z >= 5 && (b[22] == 1 || b[22] == 2)) {
            struct wait *w = CX_ADD(struct wait, wait, nwait);
            c->nof = 1;
            if (w && b[22] == 1) {
              w->cell = last;
              w->r = (int)cx_u16(b + 23);
              w->c = (int)cx_u16(b + 25);
              nwait++;
            }
          } else {
            c->f = cx_formula(x, b + 22, z, b + 22 + z, n - 22 - z, c->r, c->c);
            c->nof = !c->f;
          }
        }
        break;
      case 0x207: if (last >= 0 && s->cell[last].type == CATS_XLS_STR && !s->cell[last].s) {
          cx_cur q = { r, 0 };
          char *t = cx_string(&q, 2);
          s->cell[last].s = t;
        }
        break;
      case 0x4BC: case 0x221: {
        uint32_t o = r->id == 0x4BC ? 8 : 12, z;
        struct sh *q;
        if (n < o + 2 || !(q = CX_ADD(struct sh, sh, nsh))) break;
        z = cx_w(r, o);
        if (z > n - o - 2) z = n - o - 2;
        q->g.r0 = (int)cx_w(r, 0);
        q->g.r1 = (int)cx_w(r, 2);
        q->g.c0 = b[4];
        q->g.c1 = b[5];
        q->p = b + o + 2;
        q->n = z;
        q->more = q->p + z;
        q->nmore = n - o - 2 - z;
        q->arr = r->id == 0x221;
        nsh++;
        break;
      }
      case 0x208: {
        cats_xls_row *q;
        uint32_t f = cx_l(r, 12);
        if (n < 16 || !(q = CX_ADD(cats_xls_row, s->row, s->nrow))) break;
        s->nrow++;
        q->r = (int)cx_w(r, 0);
        q->height = cx_w(r, 6) & 0x8000 ? 0 : (int)cx_w(r, 6);
        q->hidden = f >> 5 & 1;
        q->custom = f >> 6 & 1;
        q->xf = f & 0x80 ? (int)(f >> 16 & 0xFFF) : -1;
        break;
      }
      case 0x07D: {
        cats_xls_col *q;
        if (n < 10 || cx_w(r, 0) > 255 || !(q = CX_ADD(cats_xls_col, s->col, s->ncol))) break;
        s->ncol++;
        q->c0 = (int)cx_w(r, 0);
        q->c1 = cx_w(r, 2) > 255 ? 255 : (int)cx_w(r, 2);
        q->width = (int)cx_w(r, 4);
        q->xf = (int)cx_w(r, 6);
        q->hidden = cx_w(r, 8) & 1;
        break;
      }
      case 0x055: s->defw = (int)cx_w(r, 0); break;
      case 0x099: s->stdw = (int)cx_w(r, 0); break;
      case 0x225: s->defh = (int)cx_w(r, 2); break;
      case 0x0E5: for (i = 0; i < (int)cx_w(r, 0) && 2 + 8 * i + 8 <= (int)n; i++) {
          cats_xls_range *q = CX_ADD(cats_xls_range, s->merge, s->nmerge);
          if (!q) break;
          s->nmerge++;
          q->r0 = (int)cx_u16(b + 2 + 8 * i);
          q->r1 = (int)cx_u16(b + 4 + 8 * i);
          q->c0 = (int)cx_u16(b + 6 + 8 * i);
          q->c1 = (int)cx_u16(b + 8 + 8 * i);
        }
        break;
      case 0x23E:
        s->nogrid = !(cx_w(r, 0) & 2);
        s->frozen = cx_w(r, 0) >> 3 & 1;
        break;
      case 0x041:
        s->fcol = (int)cx_w(r, 0);
        s->frow = (int)cx_w(r, 2);
        pane = n > 8 ? b[8] : 3;
        break;
      case 0x01D: if (n >= 5 && b[0] == pane) {
          s->crow = (int)cx_w(r, 1);
          s->ccol = (int)cx_w(r, 3);
        }
        break;
      case 0x012: s->protect = cx_w(r, 0) != 0; break;
      case 0x013: s->password = (int)cx_w(r, 0); break;
      case 0x026: case 0x027: case 0x028: case 0x029: if (n >= 8) s->margin[r->id - 0x26] = cx_f64(b); break;
      case 0x02A: s->pheads = cx_w(r, 0) != 0; break;
      case 0x02B: s->pgrid = cx_w(r, 0) != 0; break;
      case 0x083: s->center = cx_w(r, 0) != 0; break;
      case 0x084: s->middle = cx_w(r, 0) != 0; break;
      case 0x01A: case 0x01B: {
        uint32_t i, k = cx_w(r, 0);
        for (i = 0; i < k && 2 + i * 6 + 6 <= n; i++) {
          int at = (int)cx_w(r, 2 + i * 6), *q = CX_ADD(int, s->brk, s->nbrk);
          if (!q) break;
          *q = r->id == 0x1A ? -at : at;
          s->nbrk++;
        }
        break;
      }
      case 0x081: s->fit = cx_w(r, 0) >> 8 & 1; break;
      case 0x0A1: {
        uint32_t f = cx_w(r, 10);
        s->fitw = (int)cx_w(r, 6);
        s->fith = (int)cx_w(r, 8);
        if (!(f & 4)) {                                                  /* else these are not set */
          s->paper = (int)cx_w(r, 0);
          s->scale = (int)cx_w(r, 2);
          s->landscape = !(f & 2) && !(f & 0x40);
        }
        break;
      }
      case 0x862: if (n >= 20) {
          uint32_t q = cx_l(r, 16) & 127;
          if (q != 127) s->tab = cx_color(x, q);
        }
        break;
      case 0x09D: s->filter = 1; break;
      case 0x0B0: x->has |= CATS_XLS_HAS_PIVOTS; break;
      case 0x1B8: if (n >= 32) cx_hlink(s, r); break;
      case 0x0EC: cx_join(r, &art, &nart, &cap); break;
      case 0x05D: {
        uint32_t ot = cx_w(r, 4);
        obj = (int)cx_w(r, 6);
        if (ot == 8) pics++;
        else if (ot != 0x19 && ot != 5 && ot != 0x14) shapes++;          /* 0x14: arrow of a filter or list */
        break;
      }
      case 0x1B6: {
        uint32_t z = cx_w(r, 10);
        cx_cur q = { r, r->len };
        struct txt *t;
        if (!z || !cx_cont(&q) || !(t = CX_ADD(struct txt, txt, ntxt))) break;
        t->id = obj;
        t->s = cx_chars(&q, z, r->len ? r->b[q.at++] & 1 : 0);
        ntxt++;
        break;
      }
      case 0x01C: {
        cats_xls_note *q;
        if (n < 8 || !(q = CX_ADD(cats_xls_note, s->note, s->nnote))) break;
        s->nnote++;
        q->r = (int)cx_w(r, 0);
        q->c = (int)cx_w(r, 2);
        q->id = (int)cx_w(r, 6);
        q->author = cx_str_at(r, 8, 2, NULL);
        break;
      }
      case 0x1B0: {
        ncr = 0;
        for (i = 0; i < (int)cx_w(r, 12) && 14 + 8 * i + 8 <= (int)n; i++) {
          cats_xls_range *q = CX_ADD(cats_xls_range, cr, ncr);
          if (!q) break;
          ncr++;
          q->r0 = (int)cx_u16(b + 14 + 8 * i);
          q->r1 = (int)cx_u16(b + 16 + 8 * i);
          q->c0 = (int)cx_u16(b + 18 + 8 * i);
          q->c1 = (int)cx_u16(b + 20 + 8 * i);
        }
        crow = ncr ? cr[0].r0 : 0;
        ccol = ncr ? cr[0].c0 : 0;
        break;
      }
      case 0x1B1: if (n >= 12) {
          uint32_t z1 = cx_w(r, 2), z2 = cx_w(r, 4), f = cx_l(r, 6), o = 12, col = CATS_XLS_AUTO, fill = CATS_XLS_AUTO;
          if (f & 0x02000000) o += cx_w(r, 10) & 1 ? cx_w(r, 12) : 2;
          if (f & 0x04000000) {
            uint32_t q = cx_l(r, o + 80);
            if (q < 64) col = cx_color(x, q);
            o += 118;
          }
          if (f & 0x08000000) o += 8;
          if (f & 0x10000000) o += 8;
          if (f & 0x20000000) {
            uint32_t pt = cx_w(r, o) >> 10 & 63, q = cx_w(r, o + 2);
            fill = cx_color(x, pt > 1 ? q & 127 : q >> 7 & 127);
            o += 4;
          }
          if (f & 0x40000000) o += 2;
          if (o + z1 + z2 > n || (b[0] != 1 && b[0] != 2)) {
            x->has |= CATS_XLS_HAS_CONDS;
            break;
          }
          for (i = 0; i < ncr; i++) {
            cats_xls_cond *q = CX_ADD(cats_xls_cond, s->cond, s->ncond);
            if (!q) break;
            s->ncond++;
            q->g = cr[i];
            q->r = crow;
            q->c = ccol;
            q->type = b[0];
            q->op = b[1];
            q->f1 = z1 ? cx_formula(x, b + o, z1, b + n, 0, crow, ccol) : NULL;
            q->f2 = z2 ? cx_formula(x, b + o + z1, z2, b + n, 0, crow, ccol) : NULL;
            q->color = col;
            q->fill = fill;
          }
        }
        break;
      case 0x87A: x->has |= CATS_XLS_HAS_CONDS; break;
      case 0x1BE: {
        uint32_t f = cx_l(r, 0), o = 4, z1, z2, o1, o2, m;
        char *t[4], *f1, *f2;
        for (k = 0; k < 4; k++) {
          t[k] = cx_str_at(r, o, 2, &m);
          o = m;
        }
        z1 = cx_w(r, o);
        o1 = o + 4;
        z2 = cx_w(r, o1 + z1);
        o2 = o1 + z1 + 4;
        o = o2 + z2;
        if (o <= n) {
          m = cx_w(r, o);
          crow = (int)cx_w(r, o + 2);
          ccol = (int)cx_w(r, o + 6);
          for (i = 0; i < (int)m && o + 2 + 8 * ((uint32_t)i + 1) <= n; i++) {
            const uint8_t *q = b + o + 2 + 8 * i;
            cats_xls_valid *v = CX_ADD(cats_xls_valid, s->valid, s->nvalid);
            if (!v) break;
            s->nvalid++;
            f1 = z1 ? cx_formula(x, b + o1, z1, b + n, 0, crow, ccol) : NULL;
            f2 = z2 ? cx_formula(x, b + o2, z2, b + n, 0, crow, ccol) : NULL;
            v->g.r0 = (int)cx_u16(q);
            v->g.r1 = (int)cx_u16(q + 2);
            v->g.c0 = (int)cx_u16(q + 4);
            v->g.c1 = (int)cx_u16(q + 6);
            v->r = crow;
            v->c = ccol;
            v->type = f & 15;
            v->level = f >> 19 & 1 ? (int)(f >> 4 & 7) : 3;
            v->blank = f >> 8 & 1;
            v->nodrop = f >> 9 & 1;
            v->op = f >> 20 & 15;
            v->f1 = f1;
            v->f2 = f2;
            /* in the file: prompt title, error title, prompt, error */
            v->t[0] = cx_dup(t[1] ? t[1] : "");
            v->t[1] = cx_dup(t[3] ? t[3] : "");
            v->t[2] = cx_dup(f >> 18 & 1 && t[0] ? t[0] : "");
            v->t[3] = cx_dup(f >> 18 & 1 && t[2] ? t[2] : "");
          }
        }
        for (k = 0; k < 4; k++) free(t[k]);
        break;
      }
    }
  }
  for (i = 0; i < nwait; i++) {
    cats_xls_cell *c = &s->cell[wait[i].cell];
    int hit = -1;
    for (k = nsh - 1; k >= 0; k--) {
      const cats_xls_range *g = &sh[k].g;
      if (c->r < g->r0 || c->r > g->r1 || c->c < g->c0 || c->c > g->c1) continue;
      if (hit < 0) hit = k;
      if (g->r0 == wait[i].r && g->c0 == wait[i].c) {
        hit = k;
        break;
      }
    }
    if (hit < 0) continue;
    if (sh[hit].arr) {                                                   /* the first cell has the formula, the others are its result */
      if (!(k = -sh[hit].arr + 1)) {
        cats_xls_range *q = CX_ADD(cats_xls_range, s->arr, s->narr);
        if (!q) continue;
        *q = sh[hit].g;
        s->narr++;
        sh[hit].arr = s->narr + 1;
      }
      c->arr = sh[hit].arr - 1;
      if (c->r == sh[hit].g.r0 && c->c == sh[hit].g.c0) {
        c->f = cx_formula(x, sh[hit].p, sh[hit].n, sh[hit].more, sh[hit].nmore, c->r, c->c);
        c->nof = !c->f;
      }
      else c->nof = 0;
    } else {
      c->f = cx_formula(x, sh[hit].p, sh[hit].n, sh[hit].more, sh[hit].nmore, c->r, c->c);
      c->nof = !c->f;
    }
  }
  for (i = 0; i < s->nnote; i++) for (k = 0; k < ntxt; k++) if (txt[k].id == s->note[i].id && !s->note[i].text && txt[k].s) s->note[i].text = cx_dup(txt[k].s);
  if (nart) cx_shapes(s, art, nart, bl, nbl, 0);
  if (shapes || s->npic < pics) x->has |= CATS_XLS_HAS_SHAPES;
  for (k = 0; k < ntxt; k++) free(txt[k].s);
  free(txt);
  free(art);
  free(cr);
  free(sh);
  free(wait);
}
static const char *cats_xls_format(const cats_xls *x, int id) {
  int i;
  for (i = 0; i < x->nfmt; i++) if (x->fmt[i].id == id) return x->fmt[i].s;
  return NULL;
}
static int cats_xls_decode(const uint8_t *p, size_t n, cats_xls *x) {
  cx_rec r = { 0 };
  int old, vba, i, nb = 0;
  cx_blip *bl;
  memset(x, 0, sizeof *x);
  if (!(x->wb = cx_open(p, n, &x->nwb, &old, &vba))) return CATS_XLS_ERR_FORMAT;
  r.p = x->wb;
  r.n = x->nwb;
  if (old || !cx_next(&r) || r.id != 0x809 || cx_w(&r, 0) != 0x600) {
    int e = old || (x->nwb > 4 && (cx_u16(x->wb) & 0xFF) == 9) ? CATS_XLS_ERR_OLD : CATS_XLS_ERR_DAMAGED;
    cats_xls_free(x);
    return e;
  }
  cx_rec q = r;
  for (i = 0; i < 12 && cx_next(&q) && q.id != 0x0A; i++) if (q.id == 0x2F) {
      cats_xls_free(x);
      return CATS_XLS_ERR_ENCRYPTED;
    }
  if (vba) x->has |= CATS_XLS_HAS_MACROS;
  cx_globals(x, &r);
  if (!x->nsheet) {
    cats_xls_free(x);
    return CATS_XLS_ERR_DAMAGED;
  }
  bl = (cx_blip *)calloc(4096, sizeof *bl);
  if (bl && x->nart) nb = cx_blips(x, x->art, x->nart, bl, 4096, 0);
  for (i = 0; i < x->nsheet; i++) {
    if (x->sheet[i].chart) x->has |= CATS_XLS_HAS_CHARTS;
    else cx_sheet(x, &x->sheet[i], bl, nb);
  }
  free(bl);
  return CATS_XLS_OK;
}
static void cats_xls_free(cats_xls *x) {
  int i, k, j;
  for (i = 0; i < x->nsheet; i++) {
    cats_xls_sheet *s = &x->sheet[i];
    for (k = 0; k < s->ncell; k++) {
      free(s->cell[k].s);
      free(s->cell[k].f);
    }
    for (k = 0; k < s->nlink; k++) free(s->link[k].url);
    for (k = 0; k < s->nnote; k++) {
      free(s->note[k].text);
      free(s->note[k].author);
    }
    for (k = 0; k < s->ncond; k++) {
      free(s->cond[k].f1);
      free(s->cond[k].f2);
    }
    for (k = 0; k < s->nvalid; k++) {
      free(s->valid[k].f1);
      free(s->valid[k].f2);
      for (j = 0; j < 4; j++) free(s->valid[k].t[j]);
    }
    free(s->cell);
    free(s->merge);
    free(s->brk);
    free(s->arr);
    free(s->col);
    free(s->row);
    free(s->link);
    free(s->note);
    free(s->cond);
    free(s->valid);
    free(s->pic);
  }
  for (i = 0; i < x->nfmt; i++) free(x->fmt[i].s);
  for (i = 0; i < x->nname; i++) free(x->name[i].f);
  for (i = 0; i < x->nsst; i++) free(x->sst[i]);
  for (i = 0; i < x->nsup; i++) {
    for (k = 0; k < x->sup[i].nname; k++) free(x->sup[i].name[k]);
    free(x->sup[i].name);
  }
  for (i = 0; i < x->nown; i++) free(x->own[i]);
  free(x->own);
  free(x->sheet);
  free(x->font);
  free(x->xf);
  free(x->fmt);
  free(x->name);
  free(x->sst);
  free(x->sup);
  free(x->ext);
  free(x->wb);
  free(x->art);
  memset(x, 0, sizeof *x);
}
#endif
