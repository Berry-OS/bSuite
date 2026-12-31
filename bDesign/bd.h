/*
 * bDesign
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bd.h - bDesign core: document model, text engine, renderer, exporters, editor.
 *
 * Everything declared here is plain C11 without any UI or OpenGL dependency, so the
 * same engine runs in the luna-ui application, in the headless command line tool and
 * in the tests.  Lengths are points (1/72 inch), y grows downwards.
 */
#ifndef BD_H
#define BD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define BD_VERSION "0.1.0"
#define BD_PI 3.14159265358979323846
#define BD_MIN(a, b) ((a) < (b) ? (a) : (b))
#define BD_MAX(a, b) ((a) > (b) ? (a) : (b))
#define BD_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))

/* Growable arrays: T *v; int n, cap; */
void *bd_grow_(void *p, int *cap, int need, size_t elem);
#define BD_NEED(v, cap, need) ((v) = bd_grow_((v), &(cap), (need), sizeof *(v)))

/* ── strings, buffers, JSON ───────────────────────────────── */
void *bd_alloc(size_t n);              /* zeroed; aborts when out of memory */
char *bd_strdup(const char *s);
void bd_copy(char *dst, size_t cap, const char *src);   /* never cuts a UTF-8 sequence */
int bd_utf8_decode(const char **p);    /* next code point, 0 at the end */
int bd_utf8_encode(uint32_t cp, char *out);             /* bytes written (no NUL) */

typedef struct {
  char *s;
  int n, cap;
} BdBuf;
void bd_buf_put(BdBuf *b, const void *data, size_t n);
void bd_buf_str(BdBuf *b, const char *s);
void bd_buf_fmt(BdBuf *b, const char *fmt, ...);
void bd_buf_num(BdBuf *b, double v);   /* shortest form, locale independent */
void bd_buf_free(BdBuf *b);

typedef enum { BD_J_NULL, BD_J_BOOL, BD_J_NUM, BD_J_STR, BD_J_ARR, BD_J_OBJ } BdJType;
typedef struct BdJson {
  BdJType type;
  double num;
  char *str;
  size_t len;
  char *key;
  struct BdJson *child, *next;
} BdJson;
BdJson *bd_json_parse(const char *s, size_t n);         /* NULL when malformed */
void bd_json_free(BdJson *j);
const BdJson *bd_json_get(const BdJson *j, const char *key);
double bd_json_num(const BdJson *j, const char *key, double def);
const char *bd_json_str(const BdJson *j, const char *key, const char *def);
void bd_json_escape(BdBuf *b, const char *s, size_t n);
void bd_base64_put(BdBuf *b, const uint8_t *d, size_t n);
uint8_t *bd_base64_get(const char *s, size_t n, size_t *out);

double bd_strtod(const char *s, const char **end);      /* always '.' */
enum { BD_U_MM, BD_U_PT, BD_U_IN, BD_U_PICA, BD_U_Q, BD_U_COUNT };
extern const char *const bd_unit_names[BD_U_COUNT];
int bd_unit_parse(const char *s, int unit, double *pt); /* "12", "12mm", "1p6", "3in+2pt" */
void bd_unit_format(double pt, int unit, char *out, size_t cap);

/* Files with UTF-8 names on every OS. */
FILE *bd_fopen(const char *path, const char *mode);
uint8_t *bd_read_file(const char *path, size_t *n);
int bd_write_file(const char *path, const void *data, size_t n);   /* temp file + rename */
/* The host may supply bundled resources (APK assets ...). malloc'd result. */
extern uint8_t *(*bd_resource_hook)(const char *path, size_t *n);
uint8_t *bd_read_resource(const char *path, size_t *n);
/* Read-only and kept: mapped from a resource directory where possible.  Give it back with bd_unmap_resource. */
uint8_t *bd_map_resource(const char *path, size_t *n, int *mapped);
void bd_unmap_resource(uint8_t *p, size_t n, int mapped);
void bd_add_resource_dir(const char *dir);

/* ── geometry ─────────────────────────────────────────────────────────── */
typedef struct {
  double x, y;
} BdPt;
typedef struct {
  double x, y, w, h;
} BdRect;
typedef struct {
  double a, b, c, d, e, f;
} BdMat;      /* x' = a x + c y + e */
BdMat bd_mat_mul(BdMat m, BdMat n);                     /* first n, then m */
BdMat bd_mat_inv(BdMat m);
BdPt bd_mat_pt(BdMat m, double x, double y);
#define BD_IDENT ((BdMat){1, 0, 0, 1, 0, 0})

typedef struct {
  BdPt p, in, out;
} BdAnchor;           /* absolute, item-local points */

/* Flattened outline: subpaths of straight segments. */
typedef struct {
  BdPt *p;
  int n, cap;
  int *start;
  int ns, cs;
  uint8_t *closed;
  int cc;
} BdPath;
void bd_path_reset(BdPath *p);
void bd_path_free(BdPath *p);
void bd_path_move(BdPath *p, double x, double y);
void bd_path_line(BdPath *p, double x, double y);
void bd_path_cubic(BdPath *p, BdPt c1, BdPt c2, BdPt e, double tol);
void bd_path_close(BdPath *p);
void bd_path_transform(BdPath *p, BdMat m);

/* ── document model ────────────────────────────────────────── */
enum { BD_SW_RGB, BD_SW_CMYK, BD_SW_LINEAR, BD_SW_RADIAL };
typedef struct {
  float pos;
  float c[4];
  int cmyk;
} BdStop;
typedef struct {
  int id;
  char name[48];
  int mode;
  float c[4];                      /* RGB 0..1 or CMYK 0..1 */
  int nstop;
  BdStop stop[6];       /* gradients */
} BdSwatch;
enum { BD_SW_NONE = 0, BD_SW_PAPER = 1, BD_SW_BLACK = 2 };   /* always present ids */

/* Character attributes. `mask` says which fields override the styles below. */
typedef struct {
  uint32_t mask;
  int style;
  char family[32];
  int bold, italic;
  float size, leading;             /* leading 0 = automatic */
  float tracking, shift;           /* 1/1000 em, points */
  int color;
  float tint;
  int underline, strike, caps;
  char ruby[64];                   /* reading set beside the run; "a b c" = one part per character */
  int liga;
} BdCAttr;
typedef struct {
  uint32_t mask;
  int style;
  int align;
  float left, right, first, before, after;
  int hyphen, dropcap, list, grid, greedy;
  int rule;
  float rule_w;
  int rule_color;    /* 0 none, 1 above, 2 below */
  float tab;
} BdPAttr;
enum { BD_LEFT, BD_CENTER, BD_RIGHT, BD_JUSTIFY, BD_JUSTIFY_ALL };

/* Every struct that is saved, compared or set by name is described by a table. */
enum { BD_F_INT, BD_F_FLOAT, BD_F_DOUBLE, BD_F_STR, BD_F_SWATCH };
typedef struct {
  const char *name;
  int type;
  int off, size;
  double def;
  int unit;
} BdField;
extern const BdField bd_cattr_fields[], bd_pattr_fields[], bd_item_fields[];   /* name NULL ends */
int bd_field_set(const BdField *f, void *obj, double num, const char *str);
double bd_field_num(const BdField *f, const void *obj);
const BdField *bd_field_find(const BdField *table, const char *name, int *index);

typedef struct {
  int id, based;
  char name[48];
  BdPAttr pa;
  BdCAttr ca;
} BdPStyle;
typedef struct {
  int id;
  char name[48];
  BdCAttr ca;
} BdCStyle;

/* A story always ends with a newline that cannot be deleted; a paragraph's attributes
 * are those of its newline. */
typedef struct {
  uint32_t cp;
  int ca, pa;
} BdChar;     /* indices into the interned tables */
typedef struct {
  int id, vertical;
  BdChar *c;
  int n, cap;
  uint32_t rev;
} BdStory;
enum { BD_CH_PAGENUM = 0xE000, BD_CH_COLBREAK = 0xE001, BD_CH_FRAMEBREAK = 0xE002,
       BD_CH_LINE = 0x2028, BD_CH_SHY = 0xAD
     };

enum { BD_RECT, BD_ELLIPSE, BD_POLYGON, BD_LINE, BD_PATH };
enum { BD_C_NONE, BD_C_TEXT, BD_C_IMAGE, BD_C_TABLE };
enum { BD_V_TOP, BD_V_CENTER, BD_V_BOTTOM };
enum { BD_WRAP_NONE, BD_WRAP_BOX, BD_WRAP_JUMP };
enum { BD_CORNER_NONE, BD_CORNER_ROUND, BD_CORNER_BEVEL, BD_CORNER_INSET };
enum { BD_DASH_SOLID, BD_DASH_DASH, BD_DASH_DOT };
typedef struct BdItem {
  int id, page, layer, group, shape, content;
  double x, y, w, h, rot;          /* page coordinates; rotation about the centre, degrees */
  int fill;
  float fill_tint, fill_angle;
  int stroke;
  float stroke_tint, stroke_w;
  int dash;
  float opacity;
  int corner;
  float radius;
  int shadow;
  float sh_x, sh_y, sh_blur, sh_opacity;
  int sh_color;
  int sides;
  float star;
  int closed;
  int npt;
  BdAnchor *pt;
  int story, next, prev, cols;
  float gutter, in_t, in_l, in_b, in_r;
  int valign;
  int image;
  double img_x, img_y, img_s;     /* offset (points) and points per pixel */
  int wrap;
  float wrap_off;
  int locked, hidden;
  char name[48];
  /* A cell is a text frame that belongs to a table; its place follows from the table. */
  int table, row, col, rspan, cspan;
  float bt, bl, bb, br;            /* cell borders, -1 = as the table; their colour is `stroke` */
  /* The table: outer border = stroke, inner lines and fills by row below. */
  int nrow, ncol, head;
  int hline, vline;
  float hline_w, vline_w;
  int headfill, alt;
  float headtint, alttint;
  float *tw;                       /* ncol widths, nrow least heights, nrow heights as laid out */
  double th;                       /* height after the last layout */
  uint64_t tkey;
} BdItem;

typedef struct {
  int id, parent;
} BdPage;              /* parent: BdParent id or 0 */
typedef struct {
  int id, npage, page[2];
  char name[32];
} BdParent;   /* page[0] left */
typedef struct {
  int id, visible, locked;
  uint32_t color;
  char name[48];
} BdLayer;
typedef struct {
  int id, parent;
} BdGroup;
typedef struct {
  int page, vertical;
  double pos;
} BdGuide;

typedef struct {
  int w, h;
  uint8_t *px;
} BdMip;
typedef struct {                     /* shared by every copy of the document */
  int refs;
  uint8_t *bytes;
  size_t len;
  int w, h, alpha, failed;
  int cmyk;                        /* a CMYK JPEG: decoded for the profile in use */
  BdMip mip[12];
  int nmip;
} BdBlob;
typedef struct {
  int id;
  char name[96];
  BdBlob *blob;
} BdImage;
int bd_blob_decode(BdBlob *b);       /* 1 when pixels are available */
const BdMip *bd_blob_mip(BdBlob *b, double px_per_out);

typedef struct BdDoc {
  char title[96];
  double w, h, m_t, m_b, m_in, m_out, bleed;
  int cols;
  double gutter;
  int facing, rtl, first_page;
  double grid_start, grid_step;
  int next_id;
  BdPage *page;
  int npage, cpage;
  BdParent *parent;
  int nparent, cparent;
  BdLayer *layer;
  int nlayer, clayer;                 /* bottom first */
  BdGroup *group;
  int ngroup, cgroup;
  BdItem *item;
  int nitem, citem;                     /* back to front */
  BdStory *story;
  int nstory, cstory;
  BdSwatch *swatch;
  int nswatch, cswatch;
  BdPStyle *pstyle;
  int npstyle, cpstyle;
  BdCStyle *cstyle;
  int ncstyle, ccstyle;
  BdImage *image;
  int nimage, cimage;
  BdGuide *guide;
  int nguide, cguide;
  BdCAttr *ca;
  int nca, cca;                          /* interned */
  BdPAttr *pa;
  int npa, cpa;
  BdBlob *icc;                     /* printing profile (CMYK), or NULL */
} BdDoc;

typedef struct {
  double w, h, m_t, m_b, m_in, m_out, bleed, gutter;
  int cols, pages, facing, rtl;
} BdDocSetup;
BdDoc *bd_doc_new(const BdDocSetup *s);
BdDoc *bd_doc_clone(const BdDoc *d);
void bd_doc_free(BdDoc *d);
size_t bd_doc_size(const BdDoc *d);
void bd_doc_save(const BdDoc *d, BdBuf *out);
BdDoc *bd_doc_load(const char *s, size_t n, char *err, size_t cap);
int bd_doc_check(BdDoc *d);          /* repairs dangling references; number of repairs */

/* InDesign Markup Language. `lost` tells what could not be taken over. */
enum { BD_L_IMAGE = 1, BD_L_NESTED = 2, BD_L_NOTES = 4, BD_L_EFFECT = 8, BD_L_TURNED = 16, BD_L_FLOW = 32, BD_L_SIZES = 64, BD_L_MASTER = 128, BD_L_GRADIENT = 256, BD_L_BROKEN = 512 };
int bd_is_idml(const uint8_t *d, size_t n);
BdDoc *bd_idml_load(const uint8_t *d, size_t n, const char *path, int *lost);      /* NULL when it cannot be read */
uint8_t *bd_idml_save(const BdDoc *d, size_t *n);

BdItem *bd_item(const BdDoc *d, int id);
int bd_item_index(const BdDoc *d, int id);
BdItem *bd_item_add(BdDoc *d, int page, int layer, int shape, double x, double y, double w, double h);
void bd_item_remove(BdDoc *d, int id);
void bd_item_unthread(BdDoc *d, BdItem *it);
BdStory *bd_story(const BdDoc *d, int id);
BdStory *bd_story_add(BdDoc *d);
int bd_story_head(const BdDoc *d, int story);           /* first frame, 0 when none */
void bd_story_insert(BdStory *s, int at, const BdChar *c, int n);
void bd_story_delete(BdStory *s, int at, int n);
void bd_story_insert_utf8(BdStory *s, int at, const char *u, int ca, int pa, int *count);
char *bd_story_utf8(const BdStory *s, int from, int to);
int bd_para_start(const BdStory *s, int at);
int bd_para_end(const BdStory *s, int at);              /* index of its newline */
int bd_ca_intern(BdDoc *d, const BdCAttr *a);
int bd_pa_intern(BdDoc *d, const BdPAttr *a);
void bd_cattr_resolve(const BdDoc *d, int ca, int pa, BdCAttr *out);
void bd_pattr_resolve(const BdDoc *d, int pa, BdPAttr *out);
BdSwatch *bd_swatch(const BdDoc *d, int id);
BdSwatch *bd_swatch_add(BdDoc *d, const char *name, int mode, const float *c);
int bd_swatch_for(BdDoc *d, int mode, const float *c);  /* finds or creates */
void bd_swatch_rgb(const BdDoc *d, int id, double tint, float rgb[3]);
void bd_cmyk_rgb(const float c[4], float rgb[3]);       /* through the profile of the last bd_proof() */
/* Colour management: ICC profiles, converted relative colorimetric with black point compensation. */
typedef struct BdIcc BdIcc;
BdIcc *bd_icc_open(const uint8_t *d, size_t n);         /* NULL when it cannot be used */
void bd_icc_free(BdIcc *p);
int bd_icc_channels(const BdIcc *p);
const char *bd_icc_name(const BdIcc *p);
void bd_icc_to_rgb(const BdIcc *p, const float *c, float rgb[3]);     /* sRGB */
void bd_icc_from_rgb(const BdIcc *p, const float rgb[3], float *c);
int bd_doc_profile(BdDoc *d, const uint8_t *data, size_t n);          /* 0: not a CMYK printing profile; NULL removes it */
const char *bd_profile_name(const BdDoc *d);            /* NULL when the document has none */
void bd_proof(const BdDoc *d);                          /* CMYK is shown as this document prints */
BdPStyle *bd_pstyle(const BdDoc *d, int id);
BdPStyle *bd_pstyle_add(BdDoc *d, const char *name, int based);
BdCStyle *bd_cstyle(const BdDoc *d, int id);
BdLayer *bd_layer(const BdDoc *d, int id);
BdParent *bd_parent(const BdDoc *d, int id);
BdParent *bd_parent_of_page(const BdDoc *d, int page, int *side);
BdImage *bd_image(const BdDoc *d, int id);
int bd_image_add(BdDoc *d, const char *name, const uint8_t *bytes, size_t n);  /* 0: not a picture */
int bd_page_index(const BdDoc *d, int page);            /* -1 for parent pages */
int bd_page_side(const BdDoc *d, int index);            /* 0 left, 1 right */
void bd_page_insert(BdDoc *d, int at, int parent);
void bd_page_remove(BdDoc *d, int at);
void bd_page_margins(const BdDoc *d, int page, BdRect *live);
int bd_group_root(const BdDoc *d, int group);
void bd_item_matrix(const BdItem *it, BdMat *m);        /* item-local to page */
void bd_item_bounds(const BdItem *it, BdRect *r);       /* rotated box, page coordinates */
void bd_item_outline(const BdItem *it, BdPath *p, double tol);        /* item-local */
void bd_item_fit_path(BdItem *it);                      /* box around the anchors */
void bd_item_resize(BdItem *it, double x, double y, double w, double h);
void bd_image_fit(const BdDoc *d, BdItem *it, int mode);              /* 0 fill, 1 fit, 2 centre, 3 frame to content */
void bd_sample(BdDoc **out, int which);                 /* 0 magazine, 1 vertical Japanese booklet */

/* ── tables ───────────────────────────────────────────────── */
enum { BD_ROWS_MAX = 400, BD_COLS_MAX = 60, BD_CELLS_MAX = 6000 };
int bd_table_add(BdDoc *d, int page, int layer, double x, double y, double w, double h, int rows, int cols);   /* item id */
BdItem *bd_cell(const BdDoc *d, int table, int row, int col);         /* the cell that covers a place */
int bd_table_insert(BdDoc *d, int table, int rows, int at, int n);    /* rows: 1 rows, 0 columns */
int bd_table_delete(BdDoc *d, int table, int rows, int at, int n);
int bd_table_merge(BdDoc *d, int table, int r0, int c0, int r1, int c1);       /* the merged cell */
int bd_table_split(BdDoc *d, int cell);
typedef struct {
  double x0, y0, x1, y1;           /* table-local */
  float w, tint;
  int color;
} BdTabLine;
int bd_table_lines(const BdDoc *d, const BdItem *t, BdTabLine **out); /* malloc'd */

/* ── fonts ────────────────────────────────────────────────── */
typedef struct BdFont BdFont;
int bd_fonts_init(void);             /* loads the bundled faces; number found */
int bd_font_add_file(const char *path, char *family, size_t cap);
int bd_font_add_memory(uint8_t *data, size_t n, char *family, size_t cap);   /* takes data */
int bd_font_family_count(void);
const char *bd_font_family(int i);
int bd_font_has(const char *family);
int bd_font_find(const char *family, int bold, int italic);           /* face index */
int bd_font_for(int face, uint32_t cp, int bold, int *gid);           /* with fallback */
double bd_font_adv(int face, int gid);                  /* em */
double bd_font_kern(int face, int g1, int g2);          /* em */
double bd_font_cap(int face);                           /* cap height, em */
int bd_font_vert(int face, int gid);                    /* vertical form, or gid */
int bd_font_liga(int face, const int *gid, int n, int *lig);          /* glyphs replaced by *lig, 0 none */
void bd_font_outline(int face, int gid, BdPath *p, BdMat m, double tol);     /* em units, y up in the font */
typedef struct {
  char name[64];
  int glyphs, cff;
  double asc, desc, bbox[4], italic;
} BdFontInfo;
void bd_font_info(int face, BdFontInfo *fi);
uint8_t *bd_font_subset(int face, const uint8_t *used, size_t *n);    /* NULL for CFF */

/* ── text engine ──────────────────────────────────────────── */
typedef struct {
  int face, gid;
  float size, x, y;
  uint8_t rot;
  int color;
  float tint;
  int ci, n;                       /* first character, number of characters (ligatures) */
  uint32_t cp;                     /* set when the glyph is not that character: ruby, bullets, hyphens */
} BdGlyph;
typedef struct {
  int frame, start, end, col;
  float base, x0, x1, asc, desc, xe;   /* logical: inline x, block position of the baseline; xe where the text ends */
  int g0, g1;
} BdLine;
typedef struct {
  int frame;
  float x, y, w, h;
  int color;
  float tint;
} BdDeco;
typedef struct BdLayout {
  int story;
  uint64_t key;
  int vertical;
  BdGlyph *g;
  int ng, cg;
  BdLine *l;
  int nl, cl;
  BdDeco *d;
  int nd, cd;
  int overset;                     /* first character that did not fit, -1 */
  float *cx;
  int *cline;
  int n, ccx, ccl;    /* per character: inline position, line */
} BdLayout;
typedef struct BdComposer BdComposer;                   /* cache of layouts */
BdComposer *bd_composer_new(void);
void bd_composer_free(BdComposer *c);
/* page: whose number a page-number character shows (for items of a parent). */
const BdLayout *bd_compose(BdComposer *c, const BdDoc *d, int story, int page);
void bd_tables_update(BdComposer *c, BdDoc *d);         /* row heights and cell places after any change */
/* Item-local caret (or its line under the pointer). */
int bd_caret_line(const BdDoc *d, const BdLayout *l, int ci, int *frame, BdPt *a, BdPt *b);
int bd_text_hit(const BdDoc *d, const BdLayout *l, int frame, double x, double y);
BdRect bd_line_box(const BdDoc *d, const BdLayout *l, const BdLine *ln, double x0, double x1);
int bd_hyphenate(const uint32_t *w, int n, uint8_t *brk);             /* brk[i]: may break before i */
int bd_is_cjk(uint32_t cp);

/* ── raster ─────────────────────────────────────────────── */
typedef struct {
  int w, h;
  uint8_t *px;
  int cx0, cy0, cx1, cy1;
} BdCanvas;     /* RGBA, top row first */
void bd_canvas_init(BdCanvas *c, int w, int h);
void bd_canvas_free(BdCanvas *c);
void bd_canvas_clip(BdCanvas *c, int x0, int y0, int x1, int y1);
typedef struct {
  int kind;                        /* 0 solid, 1 linear, 2 radial, 3 picture */
  float r, g, b, a;
  BdMat inv;                       /* device to gradient space (t = x, or |x,y|) or picture pixels */
  uint32_t lut[256];
  const BdMip *mip;
} BdInk;
BdInk bd_ink(float r, float g, float b, float a);
BdInk bd_ink_hex(uint32_t rgb, float a);
void bd_fill(BdCanvas *c, const BdPath *p, const BdInk *ink);
void bd_stroke(BdCanvas *c, const BdPath *p, double width, const BdInk *ink);
void bd_dash(const BdPath *in, BdPath *out, double on, double off);
void bd_rect(BdCanvas *c, double x, double y, double w, double h, const BdInk *ink);
void bd_line(BdCanvas *c, double x0, double y0, double x1, double y1, double width, const BdInk *ink);
/* Coverage only, for shadows. */
typedef struct {
  int x, y, w, h;
  float *v;
} BdMask;
void bd_mask_init(BdMask *m, int x, int y, int w, int h);
void bd_mask_free(BdMask *m);
void bd_mask_add(BdMask *m, const BdPath *p);
void bd_mask_blur(BdMask *m, double sigma);
void bd_mask_paint(BdCanvas *c, const BdMask *m, int dx, int dy, const BdInk *ink);
void bd_glyph(BdCanvas *c, int face, int gid, double x, double y, double px, int rot, const BdInk *ink);
double bd_label(BdCanvas *c, const char *utf8, double x, double y, double px, int bold, const BdInk *ink);
double bd_label_width(const char *utf8, double px, int bold);
void bd_svg_path(BdPath *p, const char *d, BdMat m, double tol);

/* ── page rendering and export ────────────────── */
typedef struct {
  int hide_hidden, clip_bleed;     /* bleed: clip to page + bleed */
  int skip_item;                   /* item left out (being edited elsewhere), 0 */
} BdRenderOpt;
/* Paints page `index`-independent: every item visible on `page`, parent items first. */
void bd_render_item(BdCanvas *c, BdComposer *cp, const BdDoc *d, const BdItem *it, BdMat page_to_dev, int for_page);
/* Items of a page back to front, parents first; returns the count, malloc'd list. */
int bd_page_items(const BdDoc *d, int page, const BdItem ***out);
void bd_render_page(BdCanvas *c, BdComposer *cp, const BdDoc *d, int index, BdMat page_to_dev);
uint8_t *bd_export_png(BdComposer *cp, const BdDoc *d, int index, double dpi, size_t *n);
typedef struct {
  int marks, bleed;
  int from, to;                    /* pages from..to, 0-based */
  int x;                           /* 0 plain, 4 PDF/X-4, 1 PDF/X-1a:2003 (refused, NULL, when a page has transparency) */
  int cmyk;                        /* RGB colours and pictures become CMYK (always with X-1a) */
} BdPdfOpt;
int bd_pdf_transparent(const BdDoc *d, int from, int to);             /* first page (1..) with transparency, 0 none */
uint8_t *bd_export_pdf(BdComposer *cp, const BdDoc *d, const BdPdfOpt *o, size_t *n);
void bd_item_shadow_mask(BdComposer *cp, const BdDoc *d, const BdItem *it, BdMat m, int for_page, BdMask *out);
void bd_swatch_ink(const BdDoc *d, int sw, double tint, double angle, double opacity, BdRect box, BdMat m, BdInk *ink);

/* ── editor session ────────────────────────────── */
enum { BD_T_SELECT, BD_T_DIRECT, BD_T_TEXT, BD_T_LINE, BD_T_PEN, BD_T_FRAME, BD_T_RECT,
       BD_T_ELLIPSE, BD_T_POLYGON, BD_T_EYEDROP, BD_T_HAND, BD_T_ZOOM, BD_T_COUNT
     };
enum { BD_MOD_SHIFT = 1, BD_MOD_CTRL = 2, BD_MOD_ALT = 4 };
enum { BD_CUR_ARROW, BD_CUR_HAND, BD_CUR_TEXT, BD_CUR_CROSS, BD_CUR_EW, BD_CUR_NS };

typedef struct {
  int page;
  double x, y, w, h;
  int spread, side;
} BdPlace;
typedef struct {
  int kind, page, item;
  char text[160];
} BdProblem;
enum { BD_P_OVERSET, BD_P_LOWRES, BD_P_MISSING, BD_P_OUTSIDE, BD_P_FONT };

typedef struct BdEd {
  BdDoc *doc;
  BdComposer *comp;
  char path[1024];
  int dirty;
  uint32_t rev;           /* rev: anything visible changed */
  /* history */
  struct {
    BdDoc *d;
    char label[48];
  } undo[200];
  int nundo, npos;
  char merge[40];
  double merge_time, now;
  /* selection */
  int *sel, nsel, csel;
  int text_item, caret, anchor;
  int cell_to;                                        /* other corner of a range of cells that starts at text_item, 0 */
  double goal;
  int typing_ca;           /* text editing */
  int point;                                          /* anchor index of the direct tool, -1 */
  /* view */
  double zoom, panx, pany;
  int vw, vh;
  double dpr;    /* device pixels = view * dpr */
  int parent_edit;                                    /* parent being edited, 0 */
  int cur_page, cur_layer;
  int show_guides, show_grid, show_edges, show_rulers, snap, preview, unit;
  BdPlace *place;
  int nplace, cplace;
  /* defaults for new objects */
  BdItem def;
  BdCAttr def_ca;
  int tool;
  /* gesture */
  int drag;
  BdPt d0, dlast;
  int dhandle, dmods, moved;
  BdDoc *dsnap;
  BdRect dbox;
  BdPt snapx, snapy;
  int has_snapx, has_snapy;
  int pen_item, thread_from, dguide;
  double dangle;
  int space_pan, hover_item;
  char preedit[256];
  /* clipboard */
  BdDoc *clip;
  char *clip_text;
  BdChar *clip_chars;
  int nclip_chars;
  BdDoc *clip_chars_doc;
  /* host services; any may be NULL */
  void *host;
  void (*set_clipboard)(const char *utf8);
  char *(*get_clipboard)(void);                       /* malloc'd */
  void (*save_bytes)(struct BdEd *ed, const char *name, const void *data, size_t n);
  void (*ui)(struct BdEd *ed, const char *action);    /* dialogs, "app.*" */
  char status[200];
  int status_bad;
  double status_time;
  int quit;
} BdEd;

BdEd *bd_ed_new(void);
void bd_ed_free(BdEd *ed);
void bd_ed_set_doc(BdEd *ed, BdDoc *d, const char *path);
int bd_ed_open(BdEd *ed, const char *path);
int bd_ed_open_memory(BdEd *ed, const void *data, size_t n, const char *name);
int bd_ed_save(BdEd *ed, const char *path);
int bd_ed_place_image(BdEd *ed, const char *name, const void *data, size_t n, const BdPt *at);
int bd_ed_drop(BdEd *ed, const char *name, uint8_t *data, size_t n, const BdPt *view);  /* by content; takes data */
void bd_ed_status(BdEd *ed, int bad, const char *fmt, ...);
void bd_ed_layout(BdEd *ed);         /* recomputes ed->place */
void bd_ed_resize(BdEd *ed, int vw, int vh, double dpr);
void bd_ed_render(BdEd *ed, BdCanvas *c);               /* the whole canvas view */
void bd_ed_fit(BdEd *ed, int spread);
void bd_ed_zoom_at(BdEd *ed, double zoom, double vx, double vy);
void bd_ed_goto(BdEd *ed, int page_index);
BdPt bd_ed_world(const BdEd *ed, double vx, double vy);
BdPt bd_ed_view(const BdEd *ed, double wx, double wy);
const BdPlace *bd_ed_place_of(const BdEd *ed, int page);
int bd_ed_selected(const BdEd *ed, int id);
void bd_ed_select(BdEd *ed, int id, int add);           /* 0 clears; whole group */
void bd_ed_end_text(BdEd *ed);
void bd_ed_begin_text(BdEd *ed, int item, int caret);
void bd_ed_touch(BdEd *ed);
void bd_ed_begin(BdEd *ed);          /* history snapshot around an edit ... */
void bd_ed_commit(BdEd *ed, const char *label, const char *merge);
void bd_ed_rollback(BdEd *ed);
void bd_ed_insert_text(BdEd *ed, const char *utf8);     /* replaces the text selection */
BdStory *bd_ed_story(const BdEd *ed);
void bd_ed_text_range(const BdEd *ed, int *a, int *b);
/* Attributes shown by the panels. */
void bd_ed_text_attrs(const BdEd *ed, BdCAttr *ca, BdPAttr *pa);
int bd_preflight(BdEd *ed, BdProblem *out, int cap);

void bd_ed_down(BdEd *ed, double x, double y, int button, int mods, int clicks);
void bd_ed_move(BdEd *ed, double x, double y, int mods);
void bd_ed_up(BdEd *ed, double x, double y, int mods);
void bd_ed_cancel(BdEd *ed);
int bd_ed_cursor(const BdEd *ed, double x, double y, int mods);
void bd_ed_wheel(BdEd *ed, double dx, double dy, double x, double y, int mods);
int bd_ed_text_key(BdEd *ed, const char *key, int mods);              /* "left", "home", "backspace" ... */
int bd_ed_caret_view(BdEd *ed, BdRect *r);
void bd_ed_draw_overlay(BdEd *ed, BdCanvas *c);

typedef struct BdArgs {
  const char *s;
} BdArgs;
int bd_arg(const BdArgs *a, const char *key, char *out, size_t cap);
double bd_arg_num(const BdArgs *a, const char *key, double def);
int bd_arg_int(const BdArgs *a, const char *key, int def);
typedef struct {
  const char *id, *en, *key;  /* key: "Ctrl+Shift+S" */
  int flags;
  int (*run)(BdEd *ed, const BdArgs *a);              /* 1: did something */
} BdCommand;
enum { BD_CF_EDIT = 1, BD_CF_SEL = 2, BD_CF_MERGE = 4, BD_CF_TEXT = 8 };
extern const BdCommand bd_commands[];                   /* id NULL ends */
const BdCommand *bd_command(const char *id);
int bd_cmd(BdEd *ed, const char *id, const char *args); /* -1: unknown command */
int bd_cmd_line(BdEd *ed, const char *line);            /* "item.set stroke_w=2" */
int bd_script(BdEd *ed, const char *text, FILE *log);   /* number of failed lines */

#endif
