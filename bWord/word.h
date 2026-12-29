/*
 * bWord
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * word.h - bWord word processor engine (no UI; libc + the stb headers in luna-ui).
 *
 *   word.c  document model, editing, undo, tables, find; fonts, line breaking, pagination, hit testing;
 *           DOCX / RTF / HTML / Markdown / TXT; reading Apple Pages; PDF export (every glyph is embedded, text stays selectable)
 *   main.c  the luna-ui application with autosave
 *
 * Lengths in the model are twips (1/20 pt) as in Word; the layout works in points.
 */
#ifndef BWORD_WORD_H
#define BWORD_WORD_H
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

#define WC_NAME "bWord"
#define NO_COLOR 0xFFFFFFFFu            /* automatic colour / no fill; others are 0xRRGGBB */

/* ── character and paragraph formats ───────────────────────────────── */
enum { U_NONE, U_SINGLE, U_DOUBLE, U_DOTTED };
enum { VA_BASE, VA_SUPER, VA_SUB };
enum { K_TEXT, K_IMAGE, K_NOTE, K_SHAPE };       /* others than K_TEXT: the character is U+FFFC, obj says which */
typedef struct CharFmt {
  uint32_t color, hilite;
  uint16_t font;                      /* interned name, str_id() */
  uint16_t hps;                       /* half points */
  uint16_t link;                      /* interned URL or "#bookmark"; 0 = none */
  uint16_t obj;
  uint8_t b, i, u, s, va, kind;
  uint16_t cmt;                       /* interned comment, "author\x1f" "date\x1f" "text"; 0 = none */
  uint16_t chg;                 /* tracked change, "I" or "D" "\x1f" "author\x1f" "date"; 0 = none.
                                           "B": an insertion that someone else deleted, with "\x1f" "author\x1f" "date" of the insertion behind it */
  int16_t sp;                         /* letter spacing, twips */
  uint16_t bdr, pad;                  /* border around the text, edge_get() */
  uint16_t sc, kern;                  /* width of the letters in percent, 0 = 100; pairs are kerned from this size on, half points, 0 = never */
} CharFmt;
enum { CF_B = 1, CF_I = 2, CF_U = 4, CF_S = 8, CF_VA = 16, CF_FONT = 32, CF_SIZE = 64, CF_COLOR = 128, CF_HILITE = 256, CF_LINK = 512, CF_CMT = 1024, CF_SP = 2048, CF_SC = 4096, CF_KERN = 8192, CF_BDR = 16384,
       CF_LOOK = 511 | CF_SP | CF_SC | CF_KERN | CF_BDR
     };                 /* everything a style defines */

enum { AL_LEFT, AL_CENTER, AL_RIGHT, AL_JUSTIFY };
enum { LS_NONE, LS_BULLET, LS_NUMBER };
enum { TAB_LEFT, TAB_CENTER, TAB_RIGHT };
#define MAX_TABS 12
typedef struct {
  int32_t pos;
  uint8_t kind, leader, pad[2];
} TabStop;
/* Borders of paragraphs and cells are interned like the character formats: 0 = not given, others edge_get(). */
enum { ED_NONE, ED_SINGLE, ED_DOUBLE, ED_TRIPLE, ED_DOTTED, ED_DASHED, ED_DASHGAP, ED_DOTDASH, ED_DOTDOT, ED_THINTHICK, ED_THICKTHIN, ED_KINDS };
typedef struct Edge {
  uint32_t color;
  uint8_t kind, sz, space, pad;       /* sz: 1/8 pt; space: pt between the text and the border */
} Edge;
int edge_id(const Edge *e);
const Edge *edge_get(int id);
float edge_width(const Edge *e);      /* the room it takes, points; a double line is three times as wide as each line of it */
enum { EG_TOP, EG_LEFT, EG_BOTTOM, EG_RIGHT, EG_INH, EG_INV };        /* the last two: between rows or paragraphs, between columns */
typedef struct ParaFmt {
  int32_t left, first, right, before, after;
  int32_t line;                       /* LINE_AUTO: 1/240 of single spacing, else twips */
  uint16_t num;                       /* list instance: paragraphs sharing it count together */
  uint16_t lab;                       /* interned look of the number, see label_make(); 0 = the built-in one */
  uint8_t style, align, list, lvl, pgbrk, keep, ntab, rule, ctx, nosnap, noauto, split;   /* split: one line of the paragraph may stand alone on a page; ctx: no space between paragraphs of the same style; nosnap: not on the line grid; noauto: no space between Japanese and Latin */
  uint8_t nokin, frame;               /* nokin: 1 a line may begin and end with any mark, 2 no mark stands in the margin; frame: the paragraph takes no room, what follows begins beside it */
  uint16_t edge[5];                   /* borders: EG_TOP to EG_RIGHT, then between paragraphs of the same kind */
  uint32_t shd;                       /* shading, 0xRRGGBB + 1; 0 = none */
  TabStop tab[MAX_TABS];
} ParaFmt;
enum { LINE_AUTO, LINE_LEAST, LINE_EXACT };
#define LINE_PCT(p) ((int32_t)((p) * 2.4 + .5))
enum { PF_ALIGN = 1, PF_LEFT = 2, PF_FIRST = 4, PF_RIGHT = 8, PF_BEFORE = 16, PF_AFTER = 32, PF_LINE = 64, PF_PGBRK = 128, PF_LIST = 256 };

enum { ST_NORMAL, ST_H1, ST_H2, ST_H3, ST_TITLE, ST_SUBTITLE, ST_QUOTE, ST_CODE, ST_CAPTION, ST_TOC1, ST_TOC2, ST_TOC3, ST_COUNT };
typedef struct {
  CharFmt cf;
  ParaFmt pf;
} Style;
extern const char *const style_label[ST_COUNT];       /* shown to the user */
extern const char *const style_docx[ST_COUNT][2];     /* id, name in styles.xml */

/* Interned strings and formats live for the whole process, so undo steps just keep the ids. */
int str_id(const char *s);
const char *str_get(int id);
uint32_t fmt_id(const CharFmt *f);
const CharFmt *fmt_get(uint32_t id);
void fmt_merge(CharFmt *dst, const CharFmt *src, int mask);

/* ── objects ───────────────────────────────────────────────────────── */
typedef struct Image {
  unsigned char *data;
  int len;       /* the original file */
  char ext[5];                        /* png, jpg, gif, bmp */
  int pw, ph;                         /* pixels */
  float w, h;                         /* shown size, points */
  int src;                            /* entry that owns data */
  int ref;                            /* interned "folder\x1f" "![...](...)" when it came from a Markdown file */
  unsigned tex;                       /* for the UI */
} Image;
int image_add(const unsigned char *data, int len, float w, float h);   /* copies; 0 = not a picture */
int image_resized(int id, float w, float h);
int image_named(int id, int ref);
Image *image_get(int id);
struct Para;
typedef struct Note {
  char *text;
  struct Para *para;
  int no;
} Note;
int note_add(const char *utf8);
Note *note_get(int id);
/* A text box, picture or line that stands at a place of the page. It belongs to the character it is anchored at. */
enum { SH_RECT, SH_ROUND, SH_OVAL, SH_LINE, SH_PLAIN };                 /* SH_PLAIN: only what is in it */
enum { REL_MARGIN, REL_PAGE, REL_TEXT };                /* to the text area, the sheet, or the column and paragraph */
typedef struct Shape {
  float x, y, w, h;                   /* points */
  uint8_t kind, hrel, vrel, hal, val, below, valign, up;                 /* hal, val: 0 at x, y; 1 2 3 at the start, middle, end */
                 /* below: behind the text; valign: 0 top 1 middle 2 bottom; up: the line rises */
  uint32_t fill, line;                /* NO_COLOR: none */
  float lw, in[4];                    /* line width; margins of the text: left top right bottom */
  int image, z;                       /* z: drawn in this order */
  struct Doc *text;                   /* NULL: none */
} Shape;
int shape_add(const Shape *s);        /* takes over s->text */
Shape *shape_get(int id);

/* ── paragraphs and tables ─────────────────────────────────────────── */
typedef struct {
  uint32_t c, f;
} Ch;                  /* code point, fmt_id() */
typedef struct PLay PLay;
typedef struct Para {
  int ref, n, cap;
  Ch *t;
  uint32_t ef;                        /* format of the paragraph mark */
  uint32_t bm;                        /* bookmark number, "#_wc<n>"; 0 = none */
  ParaFmt pf;
  uint16_t md;                        /* interned, for Markdown: "`language", "####", "-" for front matter */
  uint16_t mark;                      /* tracked change of the paragraph mark, as chg */
  int tbl, row, col;                  /* tbl 0 = body text */
  PLay *lay;                          /* cached line breaks */
} Para;
typedef struct {
  uint8_t cs, rs;
  uint32_t shade;
  uint16_t edge[4];                   /* borders of its own, 0 = those of the table */
  int16_t rh;                         /* height the row is given, twips, the same in each cell of it: at least so much, negative = exactly */
  uint8_t whole;                      /* the row is not divided between pages, the same in each cell of it */
  uint8_t valign, pads;               /* valign: 0 top 1 middle 2 bottom; pads: which of pad[] count, a bit for each */
  int16_t pad[4];
} Cell;   /* cs 0: covered by a merged cell */
#define MAX_TCOLS 63
#define MAX_TROWS 4000
typedef struct Table {
  int ref, id, rows, cols;
  int colw[MAX_TCOLS];
  uint8_t borders, header;
  int16_t pad[4], ind;                /* space inside the cells: top, left, bottom, right; shift of the whole table */
  uint8_t align;                      /* AL_CENTER, AL_RIGHT: place of the whole table */
  uint16_t edge[6];                   /* with borders set: EG_TOP...; all 0 = thin black lines everywhere */
  Cell *c;
} Table;
#define CELL(t, r, k) ((t)->c[(r) * (t)->cols + (k)])

typedef struct {
  int p, o;
} Pos;       /* paragraph, offset */
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
typedef struct {
  int w, h, l, r, t, b, cols, gap, sep, grid, outdent, cspace, tab, hd, fd, press, bal, addsp, hh, first, brkmark;
  uint8_t noea;                  /* no font is given for Japanese text: such letters do not make lines higher */
} PageSetup;   /* twips; columns, space and line between them; pitch of the line grid (0 = none); tables stick out by the cell margin (before Word 2013); cspace: 1/4096 pt added to each letter by the character grid; tab: distance of the default tab stops, 0 = 720; hd, fd: header and footer from the edge, 0 = 720; press: punctuation may be squeezed to fill a line; bal: a space next to Japanese text is half an em wide; addsp: the space after a paragraph and before the next are added up, otherwise the larger one counts; hh: height of the header, it pushes the text down where the margin is too small; brkmark: the end of a paragraph goes to the next page with the page break before it; first: the first page has neither header nor footer */
int page_colw(const PageSetup *g);                    /* width of the text or of one column */
typedef struct State {
  Para **p;
  int n;
  Table **tb;
  int ntb;
  Style st[ST_COUNT];
  PageSetup pg;
  int title, hdr, ftr;                /* interned; {page} {pages} {title} {date} in hdr / ftr */
  uint8_t hal, fal;
  int hbox[2][2];                     /* header, footer; for all pages, for the first with pg.first: shape_get() ids of documents that replace hdr, ftr; 0 = none */
  uint32_t hfmt, ffmt;                /* fmt_id() + 1 of header and footer as the file has them, 0 = the usual small grey */
  Pos car, anc;
  unsigned rev;
} State;
typedef struct Layout Layout;
typedef struct Doc {
  State s;
  State *undo, *redo;
  int nundo, nredo;
  int op;
  Pos op_at;                  /* coalesces typing into one step */
  unsigned rev_next, saved_rev;
  int has_pend;
  CharFmt pend;         /* format for the next typed character */
  int aff;                            /* caret at a soft line end: stay on the upper line */
  int track;                          /* record changes instead of just making them */
  char lost[256];                     /* parts of the opened file that saving would drop */
  Layout *L;
  unsigned lrev;
} Doc;

Doc *doc_new(void);
void doc_free(Doc *d);
int  doc_dirty(const Doc *d);
void doc_saved(Doc *d);
/* Every change starts with doc_begin(); a non-zero op joins consecutive steps of the same kind. */
void doc_begin(Doc *d, int op);
int  doc_undo(Doc *d);
int  doc_redo(Doc *d);

Para *para_new(const Doc *d, int style);
Para *para_ref(Para *p);
void  para_free(Para *p);
Para *para_w(Doc *d, int i);                           /* writable copy of paragraph i */
void  para_put(Para *p, int at, const Ch *t, int n);
void  para_del(Para *p, int at, int n);
void  doc_insert_para(Doc *d, int at, Para *p);        /* takes the reference */
void  doc_normalize(Doc *d);

int  pos_cmp(Pos a, Pos b);
int  has_sel(const Doc *d);
void sel_range(const Doc *d, Pos *a, Pos *b);
void set_caret(Doc *d, Pos p, int extend);
CharFmt cur_fmt(const Doc *d);

/* user level edits (each is one undo step) */
void ed_type(Doc *d, uint32_t c);
void ed_text(Doc *d, const char *utf8);
void ed_enter(Doc *d);
void ed_backspace(Doc *d);
void ed_delete(Doc *d);
void ed_char_fmt(Doc *d, const CharFmt *f, int mask);
void ed_clear_fmt(Doc *d);
void ed_para_fmt(Doc *d, const ParaFmt *f, int mask);
void ed_style(Doc *d, int style);
void ed_style_from_sel(Doc *d, int style);
void ed_list(Doc *d, int kind);
void ed_indent(Doc *d, int dir);
void ed_object(Doc *d, int kind, int obj);
void ed_link(Doc *d, const char *url, const char *text);
int  comment_at(const Doc *d, Pos p, Pos *a, Pos *b);  /* the comment around p and the text it covers */
int  comment_next(const Doc *d, Pos p, Pos *at);       /* first one starting after p, going round */
void comment_parts(int id, char *who, size_t cap, char *when, size_t wcap, const char **text);
void ed_comment(Doc *d, Pos a, Pos b, const char *who, const char *when, const char *text);  /* text "" removes it */
/* tracked changes: inserted text is marked, deleted text stays and is marked */
int  chg_kind(int id);                                 /* 'I', 'D' or 0; 'D' also for a deleted insertion */
int  chg_origin(int id);                               /* the insertion under a deletion, or 0 */
int  chg_join(int a, int b);                           /* an insertion and a deletion of the same thing */
void chg_parts(int id, char *who, size_t cap, char *when, size_t wcap);
int  chg_id(int kind, const char *who, const char *when);
const char *author(void);                              /* whose name new changes and comments get */
void author_set(const char *name);                     /* empty: back to the default */
int  change_at(const Doc *d, Pos p, Pos *a, Pos *b);   /* the change at p, neighbours by the same author included */
int  change_next(const Doc *d, Pos p, Pos *at);        /* as comment_next() */
int  change_prev(const Doc *d, Pos p, Pos *at);
int  ed_change(Doc *d, int accept);                    /* those in the selection or at the caret */
int  ed_change_all(Doc *d, int accept);
int  ed_autofmt(Doc *d);                               /* after typing: "# ", "- ", "1. ", "> ", **bold**, `code` */
Doc *doc_final(const Doc *d);                          /* a copy with every change accepted */
const CharFmt *chg_look(const CharFmt *f, CharFmt *tmp);   /* how a changed run is shown */
void ed_page(Doc *d, const PageSetup *pg);
void ed_header(Doc *d, const char *hdr, int hal, const char *ftr, int fal);
void ed_toc(Doc *d);                                   /* insert or refresh the table of contents */
void word_at(const Doc *d, Pos p, Pos *a, Pos *b);

/* clipboard fragments */
typedef struct Frag {
  Para **p;
  int n;
  Table **tb;
  int ntb;
} Frag;
Frag *frag_copy(const Doc *d);
void  frag_free(Frag *f);
void  ed_paste(Doc *d, const Frag *f);
char *sel_text(const Doc *d);
char *doc_text(const Doc *d);

/* tables */
Table *tbl_find(const Doc *d, int id);
Table *tbl_new(Doc *d, int rows, int cols, int width); /* appended to the document's table list */
int  tbl_first(const Doc *d, int id, int row, int col);
int  tbl_last(const Doc *d, int id);
void ed_table(Doc *d, int rows, int cols);
enum { TB_ROW_ABOVE, TB_ROW_BELOW, TB_COL_LEFT, TB_COL_RIGHT, TB_DEL_ROW, TB_DEL_COL, TB_DEL, TB_MERGE, TB_SPLIT, TB_BORDERS, TB_HEADER };
int  ed_table_op(Doc *d, int op);
void ed_cell_shade(Doc *d, uint32_t rgb);
void ed_col_width(Doc *d, int id, int col, int twips);
int  ed_tab_cell(Doc *d, int dir);                     /* Tab in a table: next / previous cell */
int  sel_cells(const Doc *d, int *r0, int *c0, int *r1, int *c1);  /* table id, 0 = not in one table */

/* search */
int  find_next(const Doc *d, const char *needle, int nocase, Pos from, int back, Pos *a, Pos *b);
int  ed_replace_all(Doc *d, const char *needle, const char *with, int nocase);
void ed_replace_sel(Doc *d, const char *with);
typedef struct {
  int chars, chars_ns, words, paras, notes;
} Stats;
void doc_stats(const Doc *d, Stats *s);

/* unicode */
int  u8_get(const char **s);                           /* next code point, 0 at the end */
int  u8_put(char *o, uint32_t c);
int  is_cjk(uint32_t c);

typedef struct Buf {
  char *p;
  size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
void buf_u8(Buf *b, uint32_t c);
void *xalloc(size_t n);
void *xrealloc(void *p, size_t n);

/* ── layout ────────────────────────────────────────────────────────── */
typedef struct PLine {
  int a, b;                           /* characters [a, b) */
  float x, w, avail;                  /* start from the text margin, natural width, room */
  float asc, h, over;                 /* baseline from the top, height; so much of it may hang below the last line of a page */
  int gaps;                           /* places that take the justification space */
  float add, gap, wide, sqz;          /* space at each of them; factors for the space between scripts and for U+3000 or Latin spaces; squeeze of a punctuation mark, 1 = all of its half */
  int half;                           /* or this many marks, from the start, lose their half */
  uint8_t brk;                        /* 1 end of paragraph or line break, 2 page break */
} PLine;
struct PLay {
  float w;
  int nl;
  PLine *l;
  float label, grid, cspace, tab;
  int press;
};
typedef struct VLine {
  int p, li, page;
  float x, y;
  int rep, col;
} VLine;   /* rep: repeated header row */
typedef struct VBox {
  int page, tbl, row, col;
  float x, y, w, h;
  uint32_t shade;
  int borders;
} VBox;
/* A border (vert: it runs down) or, with edge 0, a shaded area of a paragraph. */
typedef struct VDeco {
  int page;
  float x, y, w, h;                   /* a border: its middle in x (vert) or its upper side, the length is w or h */
  uint32_t shade;
  uint16_t edge;
  uint8_t vert;
} VDeco;
typedef struct VNote {
  int page, id, no;
  float x, y, h;
} VNote;
typedef struct VShape {
  int page, id;
  float x, y;
} VShape;
struct Layout {
  VShape *sh;
  int nsh, csh;
  VLine *v;
  int nv, cv;
  VBox *b;
  int nb, cb;
  VDeco *dc;
  int ndc, cdc;
  VNote *nt;
  int nnt, cnt;
  int npages;
  int *pv;                            /* first line of each page, npages + 1 entries */
  char (*label)[48];
  int nlabel;      /* list label of each paragraph */
  float pw, ph, ml, mt, tw, th;       /* page, margins, text area */
  float mt0;                          /* top of the text on the first page */
  int cols;
  float cw, gap;            /* columns: width and space */
  float end;                          /* where the text ends on the last page */
  struct Doc **hf;                    /* headers and footers with page numbers filled in, see hf_doc() */
  int nhf;
};
/* The header or footer (foot) of a page as a laid out document in the coordinates of the page, NULL: none, or only a line of text, see hf_place(). */
struct Doc *hf_doc(Doc *d, int foot, int page);
/* Text, format, size and place of a header or footer (foot) on a page; 0: none there. */
int hf_place(Doc *d, const Layout *L, int foot, int page, char *s, size_t cap, CharFmt *f, float *pt, float *x, float *y);
/* Hands out the rectangles a border is made of. */
void deco_rects(const VDeco *v, void (*rc)(void *u, float x, float y, float w, float h, uint32_t rgb), void *u);
CharFmt label_fmt(const Para *p);                    /* of the number or bullet in front of the paragraph */
float shape_top(const Shape *s);                       /* where the text of a box begins, from its upper edge; after doc_layout() */
Layout *doc_layout(Doc *d);                            /* up to date layout, owned by the document */
void  layout_free(Layout *L);
void  plan_free(PLay *l);
const PLine *vline(const Doc *d, const VLine *v);
float *line_xs(const Para *p, const PLine *l);         /* x of every character and the end; reused buffer */
int   find_vline(const Doc *d, Pos p, int aff);
int   caret_rect(Doc *d, Pos p, int aff, int *page, float *x, float *y, float *h);   /* returns the index in Layout.v */
Pos   hit_test(Doc *d, int page, float x, float y, int *aff);
Pos   move_vert(Doc *d, Pos p, int dir, float *goal, int *aff);
Pos   line_edge(Doc *d, Pos p, int end, int *aff);
void  expand_tokens(const Doc *d, const char *s, int page, int pages, char *out, size_t cap);

/* ── fonts ─────────────────────────────────────────────────────────── */
typedef struct Face Face;
typedef struct {
  Face *face;
  int glyph;
  float adv;
  uint8_t sb, si;
  float sx, dx;                       /* width of the glyph as a factor and its shift in em, where it stands in for a missing font */
} GRef;  /* adv in em; synthetic bold / italic */
extern unsigned char *(*font_resource)(const char *path, size_t *n);        /* set by the UI: bundled files */
extern unsigned char *(*font_role)(int role, size_t *n);                    /* system face by LUNA_FONT_* role */
GRef  font_glyph(int font, int b, int i, uint32_t cp);
float font_kern(const GRef *a, const GRef *b);         /* em */
void  font_metrics(int font, int b, int i, float *asc, float *height);      /* em */
int   font_serif(const char *name);
typedef struct {
  uint8_t op;
  float x, y, cx, cy, cx1, cy1;
} Seg;           /* 'M' 'L' 'Q' 'C', em units, y up */
int   glyph_outline(const GRef *g, Seg **out);                              /* malloc'd */
unsigned char *glyph_bitmap(const GRef *g, float px, float subx, int *w, int *h, int *xoff, int *yoff);
void  glyph_bitmap_free(unsigned char *p);
int   face_id(const Face *f);
extern const char *const font_list[];                                       /* NULL terminated */
float text_width(const char *utf8, int font, float pt);

/* ── files ─────────────────────────────────────────────────────────── */
Doc *doc_open(const char *path, char *err, size_t cap);                     /* by extension and content */
int  doc_save(Doc *d, const char *path, char *err, size_t cap);             /* docx rtf html txt pdf, by extension */
Doc *docx_read(const unsigned char *p, size_t n);
Doc *doc97_read(const unsigned char *data, size_t size, char *err, size_t ecap);      /* Word 97-2003 */
void docx_write(const Doc *d, Buf *out);
Doc *rtf_read(const unsigned char *p, size_t n);
void rtf_write(const Doc *d, Buf *out);
Doc *html_read(const unsigned char *p, size_t n);
void html_write(const Doc *d, Buf *out);
void md_write(const Doc *d, Buf *out, const char *dir);
Doc *md_read(const unsigned char *p, size_t n, const char *dir);          /* dir: where its pictures are, with the final slash */
Doc *txt_read(const unsigned char *p, size_t n);
Doc *pages_read(const unsigned char *p, size_t n, const char *dir, char *err, size_t cap);   /* Apple Pages; dir: the folder, if it is one */
void pdf_write(Doc *d, Buf *out);
unsigned char *img_rgba(const unsigned char *data, int len, int *w, int *h);
int  zlib_pack(const void *p, size_t n, Buf *out);
unsigned char *file_read(const char *path, size_t *n);
FILE *file_open(const char *path, const char *mode);                        /* these take UTF-8 on Windows, too */
int  file_replace(const char *from, const char *to);
void file_remove(const char *path);
void doc_pack(const Doc *d, const char *path, Buf *out);                    /* a copy for autosave; path tells the format that keeps most */
Doc *doc_unpack(const unsigned char *p, size_t n, const char *path);
const char *path_ext(const char *path);
#endif
