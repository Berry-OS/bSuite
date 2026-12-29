/*
 * bSheet
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * sheet.h - the spreadsheet engine (no UI, no dependencies beyond libc).
 */
#ifndef BSHEET_SHEET_H
#define BSHEET_SHEET_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_ROWS 1048576
#define MAX_COLS 16384
#define DEF_COLW 72          /* px at 100 % */
#define DEF_ROWH 20

/* ── values ─────────────────────────────────────────────────────────── */
enum { T_EMPTY, T_NUM, T_BOOL, T_STR, T_ERR, T_ARR, T_REF, T_FN };
enum { E_NONE, E_NULL, E_DIV0, E_VALUE, E_REF, E_NAME, E_NUM, E_NA, E_SPILL, E_CALC, E_CIRC, E_COUNT };

typedef struct Sheet Sheet;
typedef struct Book Book;
typedef struct Val Val;
typedef struct Arr {
  int rows, cols;
  Val *v;
} Arr;
typedef struct Range {
  int r0, c0, r1, c1;
} Range;
typedef struct Ref {
  Sheet *s;
  Range g;
} Ref;
struct Lambda;
struct Buf;
struct Val {
  int t;
  union {
    double n;
    const char *s;
    int e;
    Arr *a;
    Ref *r;
    struct Lambda *f;
  } u;
};
const char *err_name(int e);

/* ── styles ─────────────────────────────────────────────────────────── */
enum { HA_GENERAL, HA_LEFT, HA_CENTER, HA_RIGHT, HA_SPREAD };   /* spread: "distributed" */
enum { VA_BOTTOM, VA_MIDDLE, VA_TOP };
enum { BS_NONE, BS_THIN, BS_MEDIUM, BS_THICK, BS_DASHED, BS_DOUBLE, BS_HAIR, BS_DOTTED, BS_MDASHED, BS_DASHDOT, BS_MDASHDOT, BS_DASHDOTDOT, BS_MDASHDOTDOT, BS_SLANT, BS_COUNT };
enum { SIDE_L, SIDE_R, SIDE_T, SIDE_B };
#define NO_COLOR 0xFFFFFFFFu   /* colours are 0xRRGGBB */
typedef struct Style {
  char fmt[64];              /* "" = General */
  uint32_t color, fill;
  uint32_t bcolor[4], dcolor;                /* sides, diagonals */
  uint8_t border[4];
  uint8_t bold, italic, underline, strike, halign, valign, wrap, indent;
  uint8_t unlocked, conceal; /* on a protected sheet: may be edited; the formula is not shown */
  uint8_t shrink, diag;      /* made smaller until it fits; diagonal lines: 1 = rising, 2 = falling, the line style << 2 */
  uint16_t font, rich;       /* see font_name(); 0 = the font of the app. Letters with a look of their own, see rich_text() */
  uint16_t rot, spare;       /* degrees as in the file: 1-90 to the left, 91-180 = 1-90 to the right, 255 = letters below each other */
  float size;                /* points, 11 = default */
} Style;
int font_id(const char *name);
/* Text in several looks. It belongs to a style and counts only while the cell still says the same. */
typedef struct {
  int at;                    /* the first byte */
  uint8_t bold, italic, underline, strike, raise;     /* raise: 1 = superscript, 2 = subscript */
  uint16_t font;
  uint32_t color;
  float size;                /* 0 = this part looks like the cell */
} Run;
typedef struct {
  char *text;
  Run *run;
  int n;
} Rich;
const Rich *rich_text(const Style *st, const char *text);     /* NULL when there is none, or it is for another text */
const char *font_name(int id);
int font_row(const char *name, float size);       /* height of a row with one line in this font, pixels; 0 = the font is not known */

/* ── cells ──────────────────────────────────────────────────────────── */
struct Ast;
enum { CS_CLEAN, CS_DIRTY, CS_BUSY };
enum { CF_VOLATILE = 1, CF_SPILLED = 2, CF_INDEXED = 4, CF_USED = 8 };
/* A formula. References are kept relative to the cell, so everything that was
 * filled from one cell shares one of these; the same goes for the parse tree. */
typedef struct Fml {
  struct Fml *next;
  struct Ast *ast;           /* parsed as it reads in cell (r, c) */
  uint64_t hash;
  int ref, r, c, n;
  int sr, sc;                /* size of the spill; only in private copies */
  uint8_t priv, sheets, bad; /* not in the table; names other sheets; does not parse */
  char t[];
} Fml;
typedef struct Cell {          /* 32 bytes */
  uint32_t r : 20, state : 2, flags : 10;
  uint32_t c : 14, st : 16, unused : 2;
  union {
    Fml *f;
    struct {
      int r, c;
    } from;
  } x;   /* the formula; spilled cells: where from */
  Val v;                     /* T_STR is shared text, see str_ref() */
} Cell;
/* 16 cells of one column. `snap` is the copy the undo list holds of the same contents. */
typedef struct Blk {
  struct Blk *snap;
  int ref;
  Cell c[16];
} Blk;
typedef struct {
  Blk ***pg;
  int npg;
  uint32_t edits;
} CellCol;      /* pages of 64 blocks; counts changes of values */
static inline Fml *cell_fml(const Cell *c) {
  return c->flags & CF_SPILLED ? NULL : c->x.f;
}

typedef struct {
  int w;
  float exact;               /* the size in the file, where w is its whole pixels; else 0 */
  uint16_t st;
  uint8_t hidden, brk;       /* brk: a page starts here */
} ColInfo;
typedef struct {
  int h;
  float exact;
  uint16_t st;
  uint8_t hidden, filtered, brk;
  uint8_t fixed;             /* the height was set by hand; the others follow what is in the row, see open_rows() */
  uint8_t used;              /* it has a height of its own and cells, if only empty ones: printed */
} RowInfo;
static inline float exact_size(int px, float exact) {
  return exact > 0 && (int)(exact + .5f) == px ? exact : (float)px;
}

/* ── conditional formats, charts ────────────────────────────────────── */
enum { CR_GT, CR_LT, CR_GE, CR_LE, CR_EQ, CR_NE, CR_BETWEEN, CR_CONTAINS, CR_DUPLICATE, CR_UNIQUE,
       CR_TOP, CR_BOTTOM, CR_ABOVE, CR_BELOW, CR_FORMULA, CR_BAR, CR_SCALE, CR_ICONS
     };
typedef struct CondRule {
  Range g;
  int type, rank;
  char f1[128], f2[128];
  uint32_t color, fill;      /* highlight rules; fill is also the bar colour */
  uint32_t scale[3];
  int nscale;
} CondRule;

enum { CH_COLUMN, CH_BAR, CH_LINE, CH_AREA, CH_PIE, CH_DOUGHNUT, CH_SCATTER, CH_STACKED, CH_COUNT };
typedef struct {
  char name[128], cat[128], val[128];
} Series;   /* references as formula text */
typedef struct Chart {
  int type, legend;
  char title[128];
  double x, y, w, h;         /* px at 100 %, from the top-left of A1 */
  int nser;
  Series ser[24];
} Chart;

typedef struct {
  int col;
  int n;
  char **hide;
} FilterCol;

/* ── more that belongs to a sheet; const char * is shared text ───────── */
typedef struct Table {
  char name[64], style[32];
  Range g;
  uint32_t color;
  uint8_t header, totals, banded;
} Table;
typedef struct Note {
  int r, c;
  const char *text, *author;
} Note;
typedef struct Link {
  Range g;
  const char *url;
} Link;          /* "#Sheet1!A1" leads inside the workbook */
typedef struct Blob {
  int ref;
  char ext[8];
  size_t n;
  uint8_t *p;
} Blob;
typedef struct Pic {
  Blob *b;
  double x, y, w, h;
} Pic;           /* px at 100 %, like charts */
enum { DV_ANY, DV_WHOLE, DV_DECIMAL, DV_LIST, DV_DATE, DV_TIME, DV_LENGTH, DV_CUSTOM };
enum { DO_BETWEEN, DO_OUTSIDE, DO_EQ, DO_NE, DO_GT, DO_LT, DO_GE, DO_LE };
typedef struct Valid {
  Range g;
  uint8_t type, op, blank, nodrop, level;        /* level: 0 stop, 1 warning, 2 information */
  const char *f1, *f2, *title, *error, *ptitle, *prompt;      /* formulas as seen from the first cell */
} Valid;
enum { PW_ROW = 1, PW_COL, PW_VALUE, PW_FILTER };
enum { PA_SUM, PA_COUNT, PA_AVERAGE, PA_MAX, PA_MIN, PA_PRODUCT, PA_COUNTNUM, PA_COUNT_ };
#define PV_MAX 16
typedef struct {
  const char *name;
  int where, fn, nhide;
  const char **hide;
} PField;
typedef struct Pivot {
  const char *src;           /* a range or the name of a table; its first row holds the field names */
  int r, c;                  /* top left corner */
  Range out;                 /* the cells it filled */
  uint8_t grand_r, grand_c, subtotal;
  PField f[PV_MAX];          /* used where `where` is set, in order */
} Pivot;
enum { PAPER_A4 = 9, PAPER_A3 = 8, PAPER_A5 = 11, PAPER_B4 = 12, PAPER_B5 = 13, PAPER_LETTER = 1, PAPER_LEGAL = 5 };
typedef struct PageSetup {
  int paper, scale, fit_w, fit_h;        /* scale in %, or fit to pages when fit; 0 = as many as it takes */
  uint8_t landscape, fit, grid, heads, center, middle, has_area;
  Range area;
  int rep0, rep1;                        /* rows repeated on every page, 0-based; rep1 < rep0: none */
  double margin[4], edge[2];             /* inches: left, right, top, bottom; header and footer from the edge of the paper */
  const char *hf[2];                     /* header and footer with the codes of the file (&L &C &R &P ...), or NULL; see str_ref() */
} PageSetup;

/* what a protected sheet does not allow; the order of g_prot_names */
enum { PR_CELLS, PR_COLS, PR_ROWS, PR_INSCOL, PR_INSROW, PR_LINK, PR_DELCOL, PR_DELROW, PR_SORT, PR_FILTER, PR_PIVOT, PR_OBJECTS, PR_SCENARIOS, PR_SELLOCKED, PR_SELFREE, PR_COUNT };
#define PR_DEFAULT ((1u << PR_SELLOCKED) - 1)
typedef struct Protect {
  uint8_t on;
  uint16_t deny;
  int spin;
  char alg[16], hash[100], salt[48];
} Protect;

struct Sheet {
  Book *b;
  int id;
  char name[100];            /* 31 characters in Excel */
  int hidden;
  uint32_t tab;
  CellCol *cc;
  int ncc, count;
  int maxr, maxc;            /* used range, inclusive; -1 when empty */
  ColInfo *cols;
  int ncols;
  RowInfo *rows;
  int nrows;
  double *ry;
  int nry;       /* top of every 64th row; NULL after a change */
  Range *merges;
  int nmerge;
  CondRule *conds;
  int ncond;
  Chart *charts;
  int nchart;
  Range filter;
  int has_filter;
  FilterCol *fcols;
  int nfcol;
  Table *tables;
  int ntable;
  Note *notes;
  int nnote;
  Link *links;
  int nlink;
  Pic *pics;
  int npic;
  Valid *valids;
  int nvalid;
  Pivot *pivots;
  int npivot;
  PageSetup page;
  Protect prot;
  const char *code;          /* name of its VBA module */
  int frozen_r, frozen_c, gridlines;
  int defw;                    /* px of a column nobody has resized; 0 = DEF_COLW */
  int defh;                    /* the same for rows; 0 = DEF_ROWH */
  float prx, pry;              /* on paper, columns and rows are this much of their size on the screen; 0 = the same */
  /* view state, kept with the sheet */
  int cur_r, cur_c, anc_r, anc_c;
  double top, left;
};

typedef struct {
  char name[64];
  char *f;
  struct Ast *ast;
} Name;
struct Journal;
struct DepIndex;
struct Book {
  Sheet **sheets;
  int nsheet, active, next_id;
  Style *styles;
  int nstyle, cap_style;
  uint16_t font0;            /* the first font of the file, its size and the pixels of its digits: the unit of column widths; 0 = Calibri, 11 pt */
  float size0;
  uint8_t digit;
  int normal;                /* the style of the first format of the file: headers and footers look like it */
  int *shash, cshash;
  Name *names;
  int nname;
  struct Journal *jr;        /* the open undo step, if any */
  struct DepIndex *dep;
  Cell **dirty;
  int ndirty, cap_dirty;
  Cell **vol;
  int nvol, cap_vol;
  int all_dirty;
  Blob *vba;
  const char *code;   /* macros: kept, not run */
  char lost[160];            /* parts of the opened file that saving would drop */
};

Book *book_new(int nsheets);
Book *book_clone(const Book *b);
void book_free(Book *b);
Sheet *book_add_sheet(Book *b, const char *name, int at);
void book_delete_sheet(Book *b, int at);
int  book_rename_sheet(Book *b, int at, const char *name);    /* 0 = name not allowed */
void book_move_sheet(Book *b, int from, int to);
Sheet *book_copy_sheet(Book *b, int at);
Sheet *book_sheet_named(const Book *b, const char *name, size_t n);
Sheet *book_sheet_id(const Book *b, int id);
const char *book_name_get(const Book *b, const char *name);
int  book_name_set(Book *b, const char *name, const char *formula);  /* NULL formula deletes */

static inline Cell *cell_get(const Sheet *s, int r, int c) {
  if ((unsigned)c >= (unsigned)s->ncc) return NULL;
  const CellCol *k = &s->cc[c];
  unsigned p = (unsigned)r >> 10;
  if (p >= (unsigned)k->npg || !k->pg[p]) return NULL;
  Blk *b = k->pg[p][(r >> 4) & 63];
  return b && (b->c[r & 15].flags & CF_USED) ? &b->c[r & 15] : NULL;
}
typedef struct {
  int c, b, k;
} CellIt;                       /* start with { 0 } */
Cell *cell_each(const Sheet *s, CellIt *it);                  /* column by column; NULL at the end */
int  row_band(const Sheet *s, int r, int *cols);              /* columns with cells in the 16 rows around r (room for ncc) */
char *cell_formula(const Cell *c);                            /* malloc'd text without '=', NULL if none */
Cell *cell_make(Sheet *s, int r, int c);
void cell_set_val(Sheet *s, int r, int c, Val v);             /* copies strings */
void cell_set_formula(Sheet *s, int r, int c, const char *f);
void cell_set_fml(Sheet *s, int r, int c, Fml *f);            /* the same formula, moved here */
void cell_set_input(Sheet *s, int r, int c, const char *text);/* what the user typed */
void cell_clear(Sheet *s, int r, int c);
char *cell_edit_text(const Sheet *s, int r, int c);           /* malloc'd */
void cell_display(const Sheet *s, int r, int c, char *out, size_t cap, uint32_t *color);
const Style *cell_style(const Sheet *s, int r, int c);
int  cell_style_id(const Sheet *s, int r, int c);
void cell_set_style(Sheet *s, int r, int c, const Style *st);
int  style_intern(Book *b, const Style *st);
Style style_default(void);

ColInfo *col_info(Sheet *s, int c, int make);
RowInfo *row_info(Sheet *s, int r, int make);
int  col_width(const Sheet *s, int c);
static inline int def_height(const Sheet *s) {
  return s->defh ? s->defh : DEF_ROWH;
}
static inline int def_width(const Sheet *s) {
  return s->defw ? s->defw : DEF_COLW;
}
int  row_height(const Sheet *s, int r);
double row_top(const Sheet *s, int r);                        /* px at 100 % */
int  row_at_y(const Sheet *s, double y);
void rows_changed(Sheet *s);                                  /* after writing to s->rows directly */

/* style edits over a range; whole columns/rows are stored on the column/row */
typedef void (*StyleFn)(Style *st, void *ud);
void range_style(Sheet *s, Range g, StyleFn fn, void *ud);
enum { CLR_ALL, CLR_CONTENT, CLR_FORMAT };
void range_clear(Sheet *s, Range g, int what);
void insert_cells(Book *b, Sheet *s, int is_row, int at, int n);
void delete_cells(Book *b, Sheet *s, int is_row, int at, int n);
void range_fill(Sheet *s, Range src, Range dst);              /* dst contains src */
void range_copy(Sheet *from, Range src, Sheet *to, int r, int c, int mode, int transpose, int cut);
enum { PASTE_ALL, PASTE_VALUES, PASTE_FORMULAS, PASTE_FORMATS };
void range_sort(Sheet *s, Range g, int col, int desc);
int  val_cmp(Val a, Val b);
void range_merge(Sheet *s, Range g);
int  range_unmerge(Sheet *s, Range g);
Range *merge_at(const Sheet *s, int r, int c);
char *range_to_tsv(const Sheet *s, Range g, char sep, int formulas);
void tsv_paste(Sheet *s, int r, int c, const char *text, char sep, Range *out);
Range used_range(const Sheet *s);
Range print_range(const Sheet *s);                            /* with borders, fills and merged cells */
Range data_region(const Sheet *s, int r, int c);

void filter_set(Sheet *s, Range g);
void filter_clear(Sheet *s);
FilterCol *filter_col(Sheet *s, int col, int make);
void filter_apply(Sheet *s);

Table *table_at(const Sheet *s, int r, int c);
Table *table_named(const Book *b, const char *name, size_t n, Sheet **on);
Table *table_add(Sheet *s, Range g, const char *name, const char *style, uint32_t color);   /* NULL: overlaps another */
int  table_rename(Sheet *s, Table *t, const char *name);
void table_header_changed(Sheet *s, const Table *t, const char *from, const char *to);
void table_col_name(const Sheet *s, const Table *t, int c, char *o, size_t cap);
int  table_would_grow(const Sheet *s, int r, int c);          /* table number + 1, or 0 */
void table_grow(Sheet *s, int i, int r, int c);
void table_remove(Sheet *s, int i);
int  table_look(const Sheet *s, int r, int c, uint32_t *fill, uint32_t *color, int *bold, int *edge);
const Note *note_at(const Sheet *s, int r, int c);
void note_set(Sheet *s, int r, int c, const char *author, const char *text);   /* empty text removes it */
const Link *link_at(const Sheet *s, int r, int c);
void link_set(Sheet *s, Range g, const char *url);
Blob *blob_new(const void *p, size_t n, const char *ext);
void blob_unref(Blob *b);
const char *image_kind(const uint8_t *p, size_t n, int *w, int *h);
void pic_add(Sheet *s, Blob *b, double x, double y, double w, double h);
const Valid *valid_at(const Sheet *s, int r, int c);
void valid_set(Sheet *s, Range g, const Valid *v);
char *valid_list(Sheet *s, const Valid *v, int r, int c);
int  valid_ok(Sheet *s, const Valid *v, int r, int c);
int  pivot_add(Sheet *s, const char *src, int r, int c);
void pivot_field_set(PField *f, const char *name, int where, int fn);
int  pivot_source(Book *b, Sheet *home, const char *src, Ref *o);
int  pivot_at(const Sheet *s, int r, int c);
void pivot_remove(Sheet *s, int i, int keep_cells);
const char *pivot_refresh(Sheet *s, int i);                   /* NULL = done, or what is wrong */
extern int sheet_ja;
PageSetup page_default(void);
void sheet_protect(Sheet *s, const char *pw, unsigned deny);  /* bits 1 << PR_... */
int  sheet_password_ok(const Sheet *s, const char *pw);       /* -1: made in a way this app does not know */
int  cells_locked(const Sheet *s, Range g);

/* undo ------------------------------------------------------------------ */
typedef struct Doc {
  Book *b;
  struct Journal **undo, **redo;
  int nundo, nredo;
  int saved;
  int serial;
} Doc;
void doc_init(Doc *d, Book *b);
void doc_free(Doc *d);
void doc_begin(Doc *d);        /* records single cells as they are written */
void doc_begin_full(Doc *d);   /* keeps a copy of the whole workbook */
void doc_end(Doc *d);
int  doc_undo(Doc *d);
int  doc_redo(Doc *d);
void doc_drop(Doc *d);         /* undoes a step that must not come back */
void journal_touch(Sheet *s, int r, int c);

/* formulas ---------------------------------------------------------------- */
typedef enum { TK_END, TK_NUM, TK_STR, TK_REF, TK_NAME, TK_FUNC, TK_OP, TK_LP, TK_RP, TK_COMMA, TK_SEMI,
               TK_LB, TK_RB, TK_ERR, TK_SPACE, TK_TABLE, TK_BAD
             } TokKind;
typedef struct Tok {
  TokKind k;
  int pos, len;
  /* TK_REF: a cell, range, column range or row range */
  int sheet_len;             /* bytes of "Sheet1!" in front, 0 = none */
  Range g;
  uint8_t abs[4];   /* absolute r0 c0 r1 c1 */
  int kind;                  /* 1 cell, 2 range, 3 columns, 4 rows */
  int hash;                  /* followed by '#': the whole spill */
} Tok;
int  lex(const char *s, int pos, Tok *t);                     /* returns the next position */
char *formula_shift(const char *f, int dr, int dc);           /* copy/fill */
char *formula_adjust(const char *f, const Sheet *home, const Sheet *target, int is_row, int at, int n); /* n<0 deletes */
char *formula_rename_sheet(const char *f, const char *from, const char *to);
int  ref_text(char *out, size_t cap, Range g, const uint8_t abs[4], int kind);
void col_name(int c, char out[8]);
int  parse_ref(const char *s, Range *g);                      /* A1, A1:B3, A:C, 1:4 */
Sheet *tok_sheet(const Book *b, const char *f, const Tok *t);
void sheet_quote(const char *name, char *out, size_t cap);
int  resolve_ref(Book *b, Sheet *home, const char *text, Ref *out);

void book_dirty_cell(Sheet *s, Cell *c);
void book_dirty_all(Book *b);
void book_recalc(Book *b);
void dep_reset(Book *b);
void ast_free(struct Ast *a);
const char *formula_check(const char *f);                     /* NULL when it parses */
Val  book_eval(Book *b, Sheet *s, int r, int c, const char *f);/* valid until the next eval */
int  func_count(void);
const char *func_name(int i);
const char *func_help(int i);
int  func_find(const char *name, size_t n);

/* number formats ------------------------------------------------------------ */
void fmt_value(const char *fmt, Val v, char *out, size_t cap, uint32_t *color);
void fmt_general(double n, char *out, size_t cap);
void fmt_edit(double n, char *out, size_t cap);               /* full precision */
int  fmt_is_date(const char *fmt);
int  parse_input(const char *text, Val *v, char fmt[64]);     /* number, date, bool, error; 0 = text */
double date_serial(int y, int m, int d);
void serial_date(double n, int *y, int *m, int *d);
int  serial_weekday(double n);                                /* 0 = Sunday */
void fmt_decimals(const char *fmt, int delta, char out[64]);

/* files ---------------------------------------------------------------------- */
Book *xlsx_read(const void *data, size_t n, char *err, size_t errcap);
unsigned char *xlsx_write(Book *b, size_t *n);
Book *csv_read(const char *text, size_t n, char sep);
char *csv_write(const Sheet *s, char sep, size_t *n);
Book *md_read(const char *text, size_t n);                    /* Markdown; a Marp deck gives a sheet per slide */
char *md_write(Book *b, int marp, char *(*draw)(Sheet *s, int chart), size_t *n);
char *md_range(const Sheet *s, Range g);
int   md_paste(Sheet *s, int r, int c, const char *text, Range *out);   /* 0: the text is no Markdown table */
void  base64_out(struct Buf *o, const uint8_t *p, size_t n);
int   file_write(const char *path, const char *head, const void *p, size_t n, char *err, size_t errcap);
Book *book_load(const char *path, char *err, size_t errcap);
int   book_save(Book *b, int sheet, const char *path, char *err, size_t errcap);
FILE *fopen_utf8(const char *path, const char *mode);
Book *sample_book(const char *which);                         /* "sales", "budget" */

/* helpers shared inside the engine ------------------------------------------- */
typedef struct Buf {
  char *p;
  size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *fmt, ...);
void deflate_raw(Buf *o, const uint8_t *p, size_t n);
char *xstrdup(const char *s);
const char *str_ref(const char *s);                           /* shared text: equal strings, equal pointers */
const char *str_again(const char *shared);                    /* one more use of it */
void str_unref(const char *shared);
char *xstrndup(const char *s, size_t n);
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t m);
void *xrealloc(void *p, size_t n);
int  utf8_next(const char **p);
int  utf8_put(int cp, char *out);
int  str_ieq(const char *a, const char *b);
int  str_icmp(const char *a, const char *b);

void *ar_alloc(size_t n);                                     /* evaluation arena */
char *ar_strn(const char *s, size_t n);
size_t ar_mark(void);
void ar_reset(size_t m);

static inline Val v_num(double n)  {
  Val v;
  v.t = T_NUM;
  v.u.n = n;
  return v;
}
static inline Val v_bool(int n)    {
  Val v;
  v.t = T_BOOL;
  v.u.n = n ? 1 : 0;
  return v;
}
static inline Val v_err(int e)     {
  Val v;
  v.t = T_ERR;
  v.u.n = 0;
  v.u.e = e;
  return v;
}
static inline Val v_str(const char *s) {
  Val v;
  v.t = T_STR;
  v.u.s = s;
  return v;
}
static inline Val v_empty(void)    {
  Val v;
  v.t = T_EMPTY;
  v.u.n = 0;
  return v;
}
static inline int in_range(Range g, int r, int c) {
  return r >= g.r0 && r <= g.r1 && c >= g.c0 && c <= g.c1;
}
static inline Range mk_range(int r0, int c0, int r1, int c1) {
  Range g = { r0, c0, r1, c1 };
  return g;
}

#ifdef __cplusplus
}
#endif
#endif
