/*
 * bPre
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * pre.h - bPre presentation engine (no UI; libc + the stb headers in luna-ui).
 * pre.c implements it, main.c is the luna-ui application on top.
 * All lengths are points; a slide is usually 960 x 540.
 */
#ifndef BPRE_PRE_H
#define BPRE_PRE_H
#include <stddef.h>
#include <stdint.h>

#define PRE_NAME "bPre"
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define PI_F 3.14159265f

/* ── base ──────────────────────────────────────────────────────────── */
void *xalloc(size_t n);                                /* zeroed */
void *xrealloc(void *p, size_t n);
void *xdup(const void *p, size_t n);                   /* NULL stays NULL */
typedef struct Buf {
  char *p;
  size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
void buf_u8(Buf *b, uint32_t c);
void buf_esc(Buf *b, const char *s);                   /* XML / HTML text and attributes */
int  u8_get(const char **s);                           /* next code point, 0 at the end */
int  u8_put(char *o, uint32_t c);
int  is_cjk(uint32_t c);
int  str_id(const char *s);                            /* interned for the whole process; 0 = "" */
const char *str_get(int id);
unsigned char *file_read(const char *path, size_t *n);
int  file_write(const char *path, const void *p, size_t n);
const char *path_ext(const char *path);

/* Colours: 0xRRGGBB, or a slot of the theme with luminance changes, or C_NONE (inherited, automatic). */
typedef uint32_t Color;
#define C_NONE 0xFFFFFFFFu
enum { TC_DK1, TC_LT1, TC_DK2, TC_LT2, TC_A1, TC_A2, TC_A3, TC_A4, TC_A5, TC_A6, TC_LINK, TC_VLINK, TC_COUNT };
#define TCOL(slot, mod, off) (0x80000000u | (uint32_t)(slot) << 24 | (uint32_t)(mod) << 8 | (uint32_t)(off))   /* percent */
#define TC(slot) TCOL(slot, 100, 0)
#define IS_TC(c) ((c) != C_NONE && (c) >> 31)
typedef struct Theme {
  char name[64];
  uint32_t c[TC_COUNT];
  int major, minor, major_ea, minor_ea;
} Theme;   /* fonts are interned names */
uint32_t color_rgb(const Theme *t, Color c);

/* Character formats are interned; 0 / C_NONE take the value of the paragraph's level. */
enum { T_INH, T_ON, T_OFF };
enum { FLD_NONE, FLD_NUM, FLD_DATE };                  /* the character is U+FFFC */
typedef struct Fmt {
  Color color, hilite;
  uint16_t font, ea, size, link;                     /* names, 1/10 pt, URL or "#<slide id>" */
  uint8_t b, i, u, s;
  int8_t va;
  uint8_t fld, pad[2];/* va: 1 superscript, -1 subscript */
} Fmt;
enum { F_B = 1, F_I = 2, F_U = 4, F_S = 8, F_VA = 16, F_FONT = 32, F_SIZE = 64, F_COLOR = 128, F_HILITE = 256, F_LINK = 512 };
uint32_t fmt_id(const Fmt *f);
const Fmt *fmt_get(uint32_t id);
Fmt fmt_none(void);
void fmt_merge(Fmt *d, const Fmt *s, int mask);

int image_add(const unsigned char *data, size_t n);    /* 0 = not a picture; the same bytes get the same id */
typedef struct Mip {
  uint8_t *px;
  int w, h;
} Mip;     /* premultiplied RGBA */
typedef struct Image {
  unsigned char *data;
  size_t n;
  char ext[5];
  int w, h, nmip;
  Mip mip[16];
} Image;
Image *image_get(int id);
Image *image_ready(int id);                            /* decoded; NULL if broken */
int  png_encode(const uint8_t *rgba, int w, int h, Buf *out);
int  zlib_pack(const void *p, size_t n, Buf *out);

typedef struct {
  const unsigned char *p;
  size_t n;
} Zip;
unsigned char *zip_get(const Zip *z, const char *name, size_t *n);
typedef struct {
  Buf out, cd;
  int n;
} ZipW;
void zip_add(ZipW *z, const char *name, const void *p, size_t n, int pack);
void zip_end(ZipW *z, Buf *out);
extern int zip_store;                                  /* tests: leave the parts uncompressed */

/* XML as a tree.  Prefixes are dropped from element names, kept in attribute names. */
typedef struct Attr {
  char *k, *v;
} Attr;
typedef struct Node {
  char *name, *text;
  Attr *a;
  int na;
  struct Node *kid, *next, *last;
} Node;
typedef struct Xml {
  Node *root;
  void *mem;
} Xml;
Xml *xml_parse(const char *p, size_t n);
void xml_free(Xml *x);
const Node *xn(const Node *n, const char *path);       /* "a/b/c", NULL safe */
const char *xa(const Node *n, const char *key);        /* "" when missing */
double xf(const Node *n, const char *key, double def);
int  xb(const Node *n, const char *key, int def);

/* ── text ──────────────────────────────────────────────────────────── */
#define INH (-99999.f)
enum { AL_INH = -1, AL_LEFT, AL_CENTER, AL_RIGHT, AL_JUST };
enum { BU_INH = -1, BU_NONE, BU_CHAR, BU_NUM };
typedef struct PFmt {
  int8_t align, bullet, lvl, numty;
  uint16_t bch, start;
  Color bcol;
  float marl, indent, before, after, line;
} PFmt;   /* line: percent, or -points */
typedef struct {
  uint32_t c, f;
} Ch;                  /* code point, fmt_id() */
typedef struct Para {
  Ch *t;
  int n, cap;
  PFmt pf;
  uint32_t ef;
} Para;
#define NLVL 5
typedef struct Lvl {
  Fmt f;
  PFmt p;
} Lvl;             /* every field has a value */
enum { AN_TOP, AN_MID, AN_BOTTOM };
enum { FIT_NONE, FIT_SHRINK, FIT_SHAPE };
enum { VT_H, VT_90, VT_270, VT_EA };
typedef struct Body {
  Para *p;
  int n;
  Lvl lv[NLVL];
  uint8_t anchor, nowrap, fit, vert, cols;
  float ins[4];
} Body;   /* left, top, right, bottom */
typedef struct {
  int p, o;
} Pos;
void body_init(Body *b, float size, Color c, int align);
void body_free(Body *b);
Body body_dup(const Body *b);
int  body_len(const Body *b);                          /* characters, paragraph ends not counted */
void body_set(Body *b, const char *utf8);              /* plain text; leading tabs are levels */
char *body_text(const Body *b, Pos from, Pos to);
Pos  body_end(const Body *b);
Pos  body_put(Body *b, Pos at, const Ch *t, int n);    /* '\n' starts a paragraph */
void body_del(Body *b, Pos from, Pos to);
int  pos_cmp(Pos a, Pos b);
Fmt  fmt_full(const Body *b, const Para *p, uint32_t f);
PFmt pfmt_full(const Body *b, const Para *p);

/* ── shapes ────────────────────────────────────────────────────────── */
enum { FI_NONE, FI_SOLID, FI_LINEAR, FI_RADIAL, FI_IMAGE };
#define NSTOP 6
typedef struct Fill {
  uint8_t type, n;
  Color c[NSTOP];
  float pos[NSTOP], al[NSTOP];
  float ang;
  int img;
} Fill;   /* solid uses c[0], al[0] */
enum { DA_SOLID, DA_DASH, DA_DOT, DA_DASHDOT, DA_LONG, DA_COUNT };
enum { EN_NONE, EN_ARROW, EN_OPEN, EN_STEALTH, EN_OVAL, EN_DIAMOND, EN_COUNT };
typedef struct Line {
  uint8_t on, dash, head, tail;
  Color c;
  float w, al;
} Line;      /* head: at the start */
typedef struct Shadow {
  uint8_t on;
  Color c;
  float al, blur, dist, dir;
} Shadow;      /* dir: degrees, 90 = down */
enum { K_SHAPE, K_LINE, K_PIC, K_TABLE, K_CHART };
enum { PH_NONE, PH_TITLE, PH_CTITLE, PH_SUB, PH_BODY, PH_OBJ, PH_PIC, PH_DATE, PH_FTR, PH_NUM, PH_COUNT };
typedef struct Cell {
  Body b;
  Fill fill;
  uint8_t cs, rs;
} Cell;                       /* cs 0: covered by a merged cell */
typedef struct Table {
  int rows, cols;
  float *cw, *rh;
  Cell *c;
  Line border;
  uint8_t header, band;
} Table;
#define CELL(t, r, k) ((t)->c[(r) * (t)->cols + (k)])
#define TBL_MAX 60
enum { CH_COL, CH_STACK, CH_BAR, CH_LINE, CH_AREA, CH_PIE, CH_DONUT, CH_COUNT };
typedef struct Chart {
  int type, ns, nc;
  int title;
  int *sname, *cname;
  double *v;
  uint8_t legend, labels, grid;
  Color ink;
} Chart;   /* v[series * nc + category]; NAN = empty */
typedef struct Shape {
  int id, kind, name, grp;                           /* shapes of one group share grp, an id of its own */
  float x, y, w, h, rot;
  uint8_t fh, fv;
  int geo, geoname, adj[8], nadj, path;              /* geoname: a preset this program cannot draw */
  Fill fill;
  Line line;
  Shadow sh;
  uint8_t ph;
  int phx;
  Body b;
  int img;
  float crop[4], al;                        /* pictures: cut from left, top, right, bottom (0..1); opacity */
  Table *tb;
  Chart *ch;
  int link, alt;
  int c0, c1, s0, s1;                                /* connectors: shape ids and sites at both ends */
} Shape;

enum { TR_NONE, TR_FADE, TR_PUSH, TR_WIPE, TR_COVER, TR_UNCOVER, TR_SPLIT, TR_ZOOM, TR_DISSOLVE, TR_BLINDS, TR_CLOCK, TR_MORPH, TR_COUNT };
enum { DIR_L, DIR_U, DIR_R, DIR_D };                   /* the way things move */
typedef struct Trans {
  uint8_t type, dir, click;
  float dur, after;
} Trans;            /* after < 0: only on a click */
enum { AN_ENTR, AN_EMPH, AN_EXIT };
enum { FX_APPEAR, FX_FADE, FX_FLY, FX_ZOOM, FX_WIPE, FX_FLOAT, FX_SPIN, FX_PULSE, FX_GROW, FX_COUNT };
enum { ST_CLICK, ST_WITH, ST_AFTER };
typedef struct Anim {
  int target, para;
  uint8_t cls, fx, dir, start;
  float dur, delay;
} Anim;   /* para < 0: the whole shape or group */
typedef struct Slide {
  int ref, id, n, na, lay, name, type;               /* lay: index into the layouts; name, type: layouts only */
  unsigned rev;
  Shape *s;
  Anim *an;
  Fill bg;
  uint8_t has_bg, hidden;
  Trans tr;
  Body notes;
} Slide;

/* ── deck ──────────────────────────────────────────────────────────── */
typedef struct State {
  Slide **s, **lay;
  int n, nlay, cur, theme_no;
  float w, h;
  Theme th;
  int title;
  unsigned rev;
} State;
#define MAX_SEL 512
typedef struct Deck {
  State s, *undo, *redo;
  int nundo, nredo;
  int op;
  unsigned rev_next, saved_rev;
  int ids;
  int sel[MAX_SEL], nsel;                            /* selected shape ids */
  int edit, er, ec;                                  /* shape whose text is edited, table cell; -1 = the notes */
  Pos car, anc;
  int aff;
  int has_pend;
  Fmt pend;
  char lost[400];                                    /* parts of the opened file that saving would drop */
} Deck;
Deck *deck_new(void);                                  /* one title slide */
Deck *deck_blank(void);                                /* no slides, no layouts */
Deck *deck_sample(void);
void deck_free(Deck *d);
int  deck_dirty(const Deck *d);
void deck_saved(Deck *d);
void deck_begin(Deck *d, int op);                      /* before every change; the same non-zero op joins steps */
int  deck_undo(Deck *d);
int  deck_redo(Deck *d);
void deck_check(Deck *d);                              /* drop selections that no longer exist */
Slide *slide_new(Deck *d);
void slide_unref(Slide *s);
Slide *slide_cur(const Deck *d);
Slide *slide_w(Deck *d, int i);                        /* writable; also marks it changed */
Shape *shape_find(const Slide *s, int id);
int  shape_index(const Slide *s, int id);
Shape shape_dup(const Shape *a);
void shape_free(Shape *a);
Shape *slide_add(Deck *d, Slide *s, const Shape *a);   /* takes the contents of *a, gives it an id */
void slide_remove(Slide *s, int i);
Shape shape_make(int kind, int geo, float x, float y, float w, float h);
void shape_label(Shape *s, const char *utf8);
int  shape_has_text(const Shape *s);
const char *shape_kind_name(const Shape *s);

typedef struct {
  const char *name;
  uint32_t c[TC_COUNT];
  const char *major, *minor;
  int style;
} ThemeDef;
extern const ThemeDef themes[];
extern const int ntheme;
extern const char *const lay_type[], *const lay_label[];
enum { NLAY = 9 };
void deck_theme(Deck *d, int no);
void deck_size(Deck *d, float w, float h);
int  lay_by_type(const Deck *d, const char *type);
void slide_layout(Deck *d, Slide *s, int lay, int reset);
int  ed_slide_add(Deck *d, int at, int lay);
void ed_slide_dup(Deck *d);
void ed_slide_del(Deck *d);
void ed_slide_move(Deck *d, int from, int to);         /* to: index before the move */
int  ed_slide_paste(Deck *d, const Slide *s, int at);
void ed_footer(Deck *d, int num, int date, const char *footer, int skip_title);

/* selection and shape commands (each one undo step) */
void sel_clear(Deck *d);
int  sel_has(const Deck *d, int id);
void sel_add(Deck *d, int id, int toggle);             /* with its group */
void sel_all(Deck *d);
typedef struct {
  float x, y, w, h;
} Rect;
int  sel_box(const Deck *d, Rect *r);
Rect shape_box(const Shape *s);                        /* around the rotated shape */
Shape *ed_insert(Deck *d, Shape a);                    /* selects it */
void ed_delete_sel(Deck *d);
void ed_move(Deck *d, float dx, float dy, int op);
void ed_resize(Deck *d, const Slide *from, Rect a, Rect b);   /* map box a of the old slide to b */
enum { Z_FRONT, Z_BACK, Z_UP, Z_DOWN };
void ed_order(Deck *d, int how);
void ed_group(Deck *d);
void ed_ungroup(Deck *d);
enum { AR_LEFT, AR_CENTER, AR_RIGHT, AR_TOP, AR_MIDDLE, AR_BOTTOM, AR_HDIST, AR_VDIST };
void ed_align(Deck *d, int how);
void ed_flip(Deck *d, int vertical);
void ed_rotate(Deck *d, float deg);                    /* adds */
void slide_glue(Slide *s);                             /* connectors follow their shapes */
typedef struct Clip {
  Shape *s;
  int n;
  Slide *slide;
} Clip;
Clip *clip_copy(const Deck *d);
void clip_free(Clip *c);
void ed_paste(Deck *d, const Clip *c, float off);

/* text of the shape, table cell or notes that is being edited */
Body *edit_body(const Deck *d);
int  has_tsel(const Deck *d);
void tsel(const Deck *d, Pos *a, Pos *b);
void ed_edit(Deck *d, int id, int r, int c, int all);  /* start; id 0 ends */
void ed_text(Deck *d, const char *utf8);
void ed_type(Deck *d, uint32_t c);
void ed_put(Deck *d, const Ch *t, int n);              /* formatted characters, '\n' between paragraphs */
void ed_enter(Deck *d);
void ed_erase(Deck *d, int dir);
void ed_fmt(Deck *d, const Fmt *f, int mask);          /* selected text, or whole selected shapes */
enum { P_ALIGN = 1, P_BULLET = 2, P_LINE = 4, P_BEFORE = 8, P_AFTER = 16, P_LVL = 32 };
void ed_pfmt(Deck *d, const PFmt *f, int mask);
Fmt  cur_fmt(const Deck *d);                           /* resolved */
PFmt cur_pfmt(const Deck *d);
void word_at(const Body *b, Pos p, Pos *a, Pos *e);
int  deck_find(Deck *d, const char *s, int nocase, int back);   /* selects the next match */
int  ed_replace_all(Deck *d, const char *s, const char *w, int nocase);

/* tables, charts */
Table *table_new(int rows, int cols, float w, float rowh);
Table *table_dup(const Table *t);
void table_free(Table *t);
void table_style(Table *t, int style);                 /* 0 none, 1.. accents */
enum { TB_ROW_ABOVE, TB_ROW_BELOW, TB_COL_LEFT, TB_COL_RIGHT, TB_DEL_ROW, TB_DEL_COL, TB_MERGE_RIGHT, TB_MERGE_DOWN, TB_SPLIT };
int  ed_table(Deck *d, int op);
int  ed_tab_cell(Deck *d, int dir);
void ed_cell_fill(Deck *d, Color c);
Chart *chart_new(int type, int ns, int nc);
Chart *chart_dup(const Chart *c);
void chart_free(Chart *c);
char *chart_tsv(const Chart *c);
Chart *chart_from_tsv(const char *t, const Chart *like);

/* animation timing */
int  anim_steps(const Slide *s);                       /* clicks needed */
float anim_len(const Slide *s, int step);              /* seconds; step 0 runs by itself */
typedef struct {
  int vis;
  float al, dx, dy, sc, rot;
  float c0, c1;
  uint8_t cdir;
} AState;   /* dx, dy: slide sizes; c0..c1: the part shown along cdir */
AState anim_state(const Slide *s, int id, int grp, int para, int step, float t);
int  anim_targets(const Slide *s, int id, int grp, int para);
void ed_anim(Deck *d, int cls, int fx, int by_para);   /* for the selection; cls < 0 removes */

/* ── paths and geometry ────────────────────────────────────────────── */
typedef struct {
  float a, b, c, d, e, f;
} Mat;        /* x' = a x + c y + e, y' = b x + d y + f */
static inline Mat mat_id(void) {
  Mat m = { 1, 0, 0, 1, 0, 0 };
  return m;
}
Mat mat_mul(Mat a, Mat b);                             /* first b, then a */
Mat mat_inv(Mat m);
static inline void mat_pt(const Mat *m, float x, float y, float *X, float *Y) {
  *X = m->a * x + m->c * y + m->e;
  *Y = m->b * x + m->d * y + m->f;
}
Mat mat_shape(const Shape *s);                         /* local (0,0)-(w,h) to the slide, with rotation and flips */
typedef struct Path {
  uint8_t *op;
  float *p;
  int n, np, cop, cp;
} Path;       /* 'M' 1, 'L' 1, 'C' 3 points, 'Z' 0 */
void path_free(Path *p);
void path_m(Path *p, float x, float y);
void path_l(Path *p, float x, float y);
void path_c(Path *p, float a, float b, float c, float d, float x, float y);
void path_z(Path *p);
void path_arc(Path *p, float cx, float cy, float rx, float ry, float a0, float sweep, int move);   /* degrees, clockwise on the slide */
void path_rect(Path *p, float x, float y, float w, float h);
void path_ellipse(Path *p, float cx, float cy, float rx, float ry, int rev);
void path_add(Path *p, const Path *q, Mat m);
void path_stroke(const Path *p, float w, int dash, Path *out);
int  path_box(const Path *p, Mat m, Rect *r);
int  path_store(const Path *p);                        /* freeforms in 0..1 coordinates, interned */
const Path *path_get(int id);
typedef struct {
  const char *prst, *label;
  int nadj, adj[4];
  char group;
} GeoDef;       /* group: b basic, a arrows, f flow chart, s stars, c callouts, m brackets and maths, l lines */
extern const GeoDef geos[];
extern const int ngeo;
int  geo_find(const char *prst);                       /* -1 = unknown */
enum { G_RECT, G_ROUND, G_ELLIPSE };                   /* the first presets; G_LINE by name */
int  geo_path(const Shape *s, Path *fill, Path *line); /* local coordinates; line gets extra strokes */
Rect geo_text(const Shape *s);
int  geo_handle(const Shape *s, int k, float *x, float *y);      /* yellow handles, local; 0 = no such */
void geo_drag(Shape *s, int k, float x, float y);
void geo_site(const Shape *s, int k, float *x, float *y);        /* connection sites 0 top, 1 left, 2 bottom, 3 right; on the slide */

/* ── fonts ─────────────────────────────────────────────────────────── */
typedef struct Face Face;
typedef struct {
  Face *face;
  int glyph;
  float adv;
  uint8_t sb, si;
} GRef;     /* adv in em; synthetic bold / italic */
extern unsigned char *(*font_resource)(const char *path, size_t *n);           /* set by the UI: bundled files */
extern unsigned char *(*font_role)(int role, size_t *n);
GRef font_glyph(int font, int b, int i, uint32_t cp);
void font_metrics(int font, int b, int i, float *asc, float *height);
const Path *glyph_path(const GRef *g);                 /* em units, y down; cached */
int  face_id(const Face *f);
extern const char *const font_list[];                  /* NULL terminated */
float text_width(const char *utf8, int font, int b, float pt);

/* ── drawing ───────────────────────────────────────────────────────── */
typedef struct Pdf Pdf;
typedef struct Dev {
  uint8_t *px;
  int w, h;
  Mat m;
  Pdf *pdf;
} Dev;            /* premultiplied RGBA */
typedef struct Paint {
  int type;
  uint32_t c[NSTOP];
  float pos[NSTOP], al[NSTOP];
  int n;
  Mat g;
  int img;
  float alpha;
} Paint;
/* g maps (0..1, 0..1) into path space: gradients run along x (radial: around .5,.5), pictures fill it */
void dev_fill(Dev *d, const Path *p, Mat m, const Paint *k);
typedef struct TLine {
  int p, a, b, col;
  float x, y, w, asc, h, avail;
  uint8_t end;
} TLine;
typedef struct TLay {
  TLine *l;
  int n;
  float w, h, scale;
} TLay;
TLay *text_layout(const Theme *t, const Body *b, float w, float h, int slide_no);
void  tlay_free(TLay *l);
float *line_xs(const Theme *t, const Body *b, const TLay *L, const TLine *l, int slide_no);     /* reused buffer; b - a + 1 entries */
typedef struct TBox {
  TLay *lay;
  Mat m;
  float w, h, dy;
  Body *b;
} TBox;       /* m: text area to the slide */
int   shape_tbox(const State *st, const Shape *s, int r, int c, int no, TBox *t);
Pos   tbox_hit(const State *st, const TBox *t, float x, float y, int no, int *aff);      /* x, y in the text area */
int   tbox_caret(const State *st, const TBox *t, Pos p, int aff, int no, Rect *r);       /* returns the line */
void  table_fit(const State *st, Shape *s);            /* rows grow with their text */
extern int draw_editing;                               /* id of the placeholder that shows no prompt */
enum { DR_EDIT = 1, DR_NOTEXT = 2, DR_NOFOOT = 4 };    /* prompts in empty placeholders */
void  draw_shape(Dev *d, const State *st, const Slide *sl, const Shape *s, int no, int flags, int para);   /* para >= 0: only that paragraph */
void  draw_back(Dev *d, const State *st, const Slide *sl, int no);             /* background and layout */
void  draw_slide(Dev *d, const State *st, const Slide *sl, int no, int flags);
void  draw_body(Dev *d, const State *st, const TBox *t, int no, int para);
uint8_t *slide_pixels(const State *st, int i, int w, int h, int flags);

/* ── files ─────────────────────────────────────────────────────────── */
Deck *pptx_read(const unsigned char *p, size_t n, char *err, size_t cap);
void  pptx_write(const Deck *d, Buf *out);
void  pdf_write(const Deck *d, int notes, Buf *out);
Deck *text_read(const char *s);                        /* outline: a line is a title, indented lines are its bullets */
char *deck_outline(const Deck *d);
Deck *deck_open(const char *path, char *err, size_t cap);
int   deck_save(Deck *d, const char *path, char *err, size_t cap);             /* pptx pdf txt, or png of the current slide */
void  lose(Deck *d, const char *what);

/* the PDF side of dev_fill() */
void pdf_fill(Pdf *p, const Path *path, Mat m, const Paint *k);
void pdf_glyph(Pdf *p, const GRef *g, uint32_t cp, Mat m, uint32_t rgb, float alpha);
void pdf_rgba(Pdf *p, const uint8_t *px, int w, int h, Mat m);
void pdf_link(Pdf *p, Rect r, const char *url);
#endif
