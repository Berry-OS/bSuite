/*
 * bPhoto
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * ph.h - bPhoto: the engine shared by the application and the tests.
 */
#ifndef PH_H
#define PH_H
#include <stddef.h>
#include <stdint.h>

#define PH_NAME "bPhoto"
#define PH_MAX 16384                       /* longest side of a picture */
#define PH_MAXPIX 134217728.0              /* and its largest area */
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))
#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

void *xalloc(size_t n);                    /* zeroed; ends the program when memory is gone */
void *xrealloc(void *p, size_t n);
typedef struct {
  char *p;
  size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
int u8_get(const char **s);                /* next code point, 0 at the end */
int u8_put(char *o, uint32_t c);

typedef struct {
  int x, y, w, h;
} Rect;
Rect rect_and(Rect a, Rect b);
Rect rect_or(Rect a, Rect b);
#define EMPTY(r) ((r).w <= 0 || (r).h <= 0)

/* A picture somewhere on the canvas: RGBA (ch 4, not premultiplied) or a mask (ch 1).  Outside of
 * it every channel is `def`.  `t` is the state the history holds; `mod` says that `d` moved on. */
typedef struct Tiles Tiles;
typedef struct {
  int x, y, w, h, ch, mod;
  uint8_t def;
  uint8_t *d;
  Tiles *t;
  uint8_t *ex;
  int deep;
} Img;   /* ex, deep: more than 8 bits, or inks; see photo.c */
typedef struct Ink Ink;                    /* the CMYK profile of a document */
Img img_new(int x, int y, int w, int h, int ch, int def);
Img img_dup(const Img *a);                 /* pixels only */
void img_free(Img *a);
void img_cover(Img *a, Rect r);            /* grow so that r lies inside */
void img_trim(Img *a);                     /* drop the empty border */
Rect img_rect(const Img *a);
static inline int img_at(const Img *a, int x, int y) {
  x -= a->x;
  y -= a->y;
  return x < 0 || y < 0 || x >= a->w || y >= a->h ? a->def : a->d[((size_t)y * (size_t)a->w + (size_t)x) * (size_t)a->ch];
}

/* ── blend modes, in menu order ─────────────────────────────────────── */
enum { BM_PASS, BM_NORMAL, BM_DISSOLVE, BM_DARKEN, BM_MULTIPLY, BM_COLORBURN, BM_LINEARBURN, BM_DARKERCOLOR, BM_LIGHTEN, BM_SCREEN, BM_COLORDODGE, BM_LINEARDODGE, BM_LIGHTERCOLOR,
       BM_OVERLAY, BM_SOFTLIGHT, BM_HARDLIGHT, BM_VIVIDLIGHT, BM_LINEARLIGHT, BM_PINLIGHT, BM_HARDMIX, BM_DIFFERENCE, BM_EXCLUSION, BM_SUBTRACT, BM_DIVIDE, BM_HUE, BM_SATURATION, BM_COLOR, BM_LUMINOSITY, BM_COUNT
     };
typedef struct {
  const char *label, *key;
} BlendInfo;
extern const BlendInfo blend_info[BM_COUNT];
void blend_rgb(int mode, const float b[3], const float s[3], float o[3]);
void blend_row(uint8_t *b, const uint8_t *s, int n, int mode, const uint8_t *cov, int op, int lock, int x, int y);   /* n pixels of s over b; op 0..255; lock: b keeps its alpha */
void grow_mask(uint8_t *m, int w, int h, float r, int inv);                    /* by a true distance; inv shrinks */

/* ── color adjustments and filters: one table drives menus and dialogs ─ */
typedef struct {
  const char *label;
  float lo, hi, def, step;
} Param;           /* step 0: a switch */
enum { OP_BRIGHT, OP_LEVELS, OP_CURVES, OP_EXPOSURE, OP_VIBRANCE, OP_HUESAT, OP_BALANCE, OP_BW, OP_PHOTO, OP_MIXER, OP_TEMP, OP_INVERT, OP_POSTERIZE, OP_THRESHOLD, OP_GRADMAP, OP_SHADOWS, OP_ADJ_COUNT,
       OP_GAUSS = OP_ADJ_COUNT, OP_BOX, OP_MOTION, OP_ZOOMBLUR, OP_SPINBLUR, OP_SURFACE, OP_MEDIAN, OP_SHARPEN, OP_UNSHARP, OP_HIGHPASS, OP_NOISE, OP_CLARITY, OP_EMBOSS, OP_EDGES, OP_OIL, OP_MOSAIC, OP_CRYSTAL, OP_HALFTONE,
       OP_TWIRL, OP_PINCH, OP_RIPPLE, OP_POLAR, OP_MAXIMUM, OP_MINIMUM, OP_CLOUDS, OP_VIGNETTE, OP_OFFSET, OP_COUNT
     };
typedef struct {
  const char *label;
  char group;
  int n;
  Param p[15];
} OpInfo;   /* group: a adjust, b blur, s sharpen, n noise, y stylize, x pixelate, d distort, r render, o other */
extern const OpInfo op_info[OP_COUNT];
typedef struct {
  int n;
  uint8_t x[16], y[16];
} Curve;
typedef struct {
  int op;
  float p[24];
  Curve cv[4];
  uint32_t c0, c1;
} Adj;      /* levels: 4 x (black, gamma, white, out black, out white); cv: RGB, R, G, B */
void adj_init(Adj *a, int op);
int adj_can_layer(int op);
void curve_eval(const Curve *c, uint8_t out[256]);
void op_run(const Adj *a, uint8_t *px, int w, int h);                           /* any operation on a whole RGBA picture */
void blur_gauss(uint8_t *px, int w, int h, int ch, float sigma);                /* channels taken as they are */
void img_blur(Img *m, float sigma);
void morph(uint8_t *m, int w, int h, int ch, int step, int r, int grow);        /* round-ish max / min; every step bytes, first ch of them */
void rgb_hsl(const float c[3], float o[3]);
void hsl_rgb(const float c[3], float o[3]);
void rgb_hsv(const float c[3], float o[3]);
void hsv_rgb(const float c[3], float o[3]);
uint8_t *resample(const uint8_t *s, int w, int h, int ch, int W, int H, int mode);   /* 0 nearest, 1 bilinear, 2 bicubic; shrinking averages */

/* ── layers ─────────────────────────────────────────────────────────── */
enum { L_PIXEL, L_GROUP, L_ADJ, L_TEXT, L_SMART, L_SHAPE };
#define HAS_PX(l) ((l)->kind != L_GROUP && (l)->kind != L_ADJ)
enum { FX_SHADOW, FX_GLOW, FX_INNER, FX_OVERLAY, FX_STROKE, FX_COUNT };
typedef struct {
  int on;
  uint32_t color;
  float op, size, dist, angle, spread;
} Fx;
typedef struct {
  char s[1024], font[64];
  float size, lead, track, x, y;
  uint32_t color;
  int align, bold, italic;
} Text;   /* x, y: first baseline */
typedef struct {
  float x, y, ix, iy, ox, oy;
  int start, closed;
} Node;         /* a point with its two handles; start: a new part begins, which is closed or open */
typedef struct {
  int ref, n;
  Node v[];
} Path;                                  /* shared with the history: change only what path_own returns */
typedef struct {
  int on, nonzero;
  uint32_t fill, line;
  float width;
} Shape;    /* on: filled; width 0: no line; nonzero: parts that overlap stay full */
typedef struct {
  int ref;
  Img im;
  uint8_t *b;
  size_t n;
} Smart;                /* contents that never change: a picture and, with layers, its .bph */
typedef struct {
  unsigned rev;
  int x, y, plain;
  Img im[3];
} FxCache;           /* shadow, glow, contents (plain: they are those of the layer) */
typedef struct {
  unsigned id;
  int kind, depth, mode, vis, clip, open;
  int lock;              /* lock: 1 transparency, 2 everything */
  float op;
  char name[96];
  Img px, mask;
  int has_mask, mask_on;
  Adj adj;
  Fx fx[FX_COUNT];
  Text text;
  Path *path;
  Shape sh;                                                       /* L_SHAPE */
  Smart *smart;
  float sq[8];                                                  /* L_SMART: where its corners lie, clockwise from the top left */
  unsigned rev;
  FxCache *cache;                                               /* rev: contents changed; positions do not count */
} Layer;

typedef struct {
  Layer *l;
  int n, cur, w, h, has_sel;
  Img sel;
  Path *work;
  char name[64];
  unsigned serial;
  double res;
  int deep;
  const Ink *ink;
} State;
typedef struct {
  Layer *l;
  int n, cur, w, h;
  double res;                                     /* bottom to top; a group follows its members, which lie one level deeper */
  int has_sel;
  Img sel;
  Rect selb;
  unsigned selrev;
  Path *work;                                                                 /* the path that belongs to no layer */
  int deep;
  const Ink *ink;                                                   /* 0: 8 bits, 1: 16 bits, 2: CMYK with 8 bits and its profile */
  int on_mask;                                                                /* paint on the mask of the current layer */
  State *hist;
  int nh, ih;
  unsigned serial, saved, ids;
  uint8_t *comp;
  Rect dirty;                                                  /* the composite, and what of it is out of date */
  char path[1024], lost[400], note[160];                                      /* note: something worth telling, nothing lost */
  float zoom, sx, sy;
  int fit;                                                /* the view */
  char title[100];
  void *host;
  unsigned host_id, rec_id, rec_serial;          /* of the application: contents of a smart object in host; the automatic copy */
} Doc;

Doc *doc_new(int w, int h, uint32_t bg, int transparent);
Doc *doc_blank(int w, int h);                                                   /* no layers yet */
void doc_free(Doc *d);
void doc_dirty(Doc *d, Rect r);
void doc_dirty_all(Doc *d);
Rect doc_update(Doc *d);                                                        /* bring comp up to date; returns the changed part */
void doc_render(Doc *d, Rect r, uint8_t *out);
void doc_commit(Doc *d, const char *name);                                      /* a step of the history */
void doc_revert(Doc *d);                                                        /* back to the last step, for previews */
int doc_go(Doc *d, int i);
int doc_undo(Doc *d);
int doc_redo(Doc *d);
int doc_changed(const Doc *d);
void doc_saved(Doc *d);
extern size_t hist_limit;
size_t hist_bytes(void);
int par_count(void);           /* threads that share the work */

Layer *doc_cur(Doc *d);
void layer_touch(Doc *d, Layer *l);                                             /* contents changed: mark and repaint */
void layer_damage(Doc *d, const Layer *l);                                      /* repaint only */
Rect layer_rect(const Layer *l);                                                /* with its effects */
int layer_first(const Doc *d, int i);                                           /* first member of the group at i, or i */
int layer_shown(const Doc *d, int i);
int layer_fx(const Layer *l);
Layer *layer_add(Doc *d, int kind, const char *name);                           /* above the current one, which it becomes */
void layer_del(Doc *d, int i);
void layer_dup(Doc *d, int i);
int layer_shift(Doc *d, int i, int dir);
void layer_drop(Doc *d, int from, int to, int depth);                           /* move right above `to` (-1: the bottom), at a depth or -1 for that of `to` */
void layer_group(Doc *d);
void layer_ungroup(Doc *d);
int layer_merge(Doc *d);
void doc_flatten(Doc *d);
void doc_stamp(Doc *d);
void layer_raster(Doc *d, Layer *l);
void layer_move(Doc *d, int i, int dx, int dy);
void layer_mask_add(Doc *d, Layer *l, int hide);
void layer_mask_drop(Doc *d, Layer *l, int apply);
void layer_op(Doc *d, Layer *l, const Adj *a);                                  /* adjustment or filter through the selection */
Img *paint_target(Doc *d, int *mask);                                           /* pixels or mask of the current layer, NULL if it cannot be painted */

/* ── selection ──────────────────────────────────────────────────────── */
enum { SEL_NEW, SEL_ADD, SEL_SUB, SEL_AND };
void sel_changed(Doc *d);
void sel_none(Doc *d);
void sel_all(Doc *d);
void sel_invert(Doc *d);
void sel_combine(Doc *d, Img *m, int how);                                      /* takes m */
void sel_rect(Doc *d, float x0, float y0, float x1, float y1, int ellipse, int how, float feather);
void sel_poly(Doc *d, const float *xy, int n, int how, float feather);
void sel_wand(Doc *d, int x, int y, int tol, int contig, int merged, int how);
void sel_color(Doc *d, uint32_t c, int tol, int how);
void sel_alpha(Doc *d, const Layer *l, int mask, int how);
enum { SM_FEATHER, SM_GROW, SM_SHRINK, SM_BORDER, SM_SMOOTH };
void sel_modify(Doc *d, int what, float r);
Img flood(const uint8_t *px, int w, int h, int x, int y, int tol, int contig);
Img poly_mask(const float *xy, int n, int w, int h, int aa);
Img ellipse_mask(float x0, float y0, float x1, float y1, int w, int h);
static inline int sel_at(const Doc *d, int x, int y) {
  return d->has_sel ? img_at(&d->sel, x, y) : 255;
}

/* ── painting ───────────────────────────────────────────────────────── */
enum { PT_BRUSH, PT_PENCIL, PT_ERASER, PT_CLONE, PT_HEAL, PT_SPOT, PT_BLUR, PT_SHARPEN, PT_SMUDGE, PT_DODGE, PT_BURN, PT_SPONGE };
typedef struct {
  float size, hard, op, flow, space, scatter, jitter, round, angle, smooth;
  int mode, pressure;
} Brush;   /* percentages, size in pixels */
typedef struct {
  int tool, on, mask;
  Brush b;
  uint32_t color;
  float x, y, p, left, sx, sy;
  int dx, dy, merged;
  unsigned seed;
  Img cov, orig;
  Rect box;
  uint8_t *pick;
  float *carry;
  char *kept;
  int np;
} Stroke;
int stroke_begin(Doc *d, Stroke *s, int tool, const Brush *b, uint32_t color, float x, float y, float p);
void stroke_to(Doc *d, Stroke *s, float x, float y, float p);
int stroke_end(Doc *d, Stroke *s);                                              /* 0: nothing was painted */
int heal_fill(Doc *d);                                                          /* repair the selected part from its surroundings */
void fill_mask(Doc *d, const Img *m, uint32_t c, float op, int mode);           /* m NULL: the selection */
void clear_sel(Doc *d);
void bucket(Doc *d, int x, int y, uint32_t c, int tol, int contig, int merged, float op);
enum { GR_LINEAR, GR_RADIAL, GR_ANGLE, GR_REFLECT, GR_DIAMOND };
void gradient(Doc *d, int kind, float x0, float y0, float x1, float y1, uint32_t a, uint32_t b, int clear, float op, int rev);
void stroke_sel(Doc *d, uint32_t c, float width, int where);                    /* 0 inside, 1 center, 2 outside */
enum { SH_RECT, SH_ROUND, SH_ELLIPSE, SH_LINE, SH_POLYGON, SH_STAR, SH_ARROW };

/* ── paths, shape layers, smart objects ─────────────────────────────── */
Path *path_own(Path **p, int n);                                                /* writable, with n nodes */
void path_drop(Path **p);
Node *path_add(Path **p, float x, float y, int start, int closed);
void path_del(Path **p, int i, int whole);                                      /* a node, or the part it belongs to */
void path_map(Path **p, const float m[6]);
void path_range(const Path *p, int i, int *s, int *e);                          /* the part around node i: s .. e - 1 */
int path_next(const Path *p, int i);                                            /* -1 at an open end */
int path_split(Path **p, int i, float t);
int path_hit(const Path *p, float x, float y, float tol, int sel, int *part);
int path_near(const Path *p, float x, float y, float tol, float *t);
int path_lines(const Path *p, float **xy, int **end);                           /* flattened; returns the number of parts */
Img path_mask(const Path *p, Rect clip, float width, int nonzero);
Path *path_shape(int kind, float x0, float y0, float x1, float y1, float width, float r, int sides);
Path *path_text(const Text *t);                                                 /* the outlines of the letters */
Path *path_trace(const Doc *d);                                                 /* the edge of the selection */
void path_brush(Doc *d, const Path *p, int tool, const Brush *b, uint32_t c);
Path **path_target(Doc *d);                                                     /* of the current shape layer, or the free one */
Layer *shape_add(Doc *d, Path *p, uint32_t fill, const char *name);             /* takes p */
void shape_draw(Doc *d, Layer *l);
int smart_make(Doc *d);
Layer *smart_add(Doc *d, Doc *src, const char *name);
Doc *smart_open(const Layer *l, char *err, size_t cap);
void smart_set(Doc *d, Layer *l, Doc *src);
void smart_draw(Doc *d, Layer *l, int fine);
void smart_drop(Smart **s);

/* Free transform: src is drawn into the four corners q (clockwise from the top left). */
typedef struct {
  int on, part;
  unsigned id;
  Img src, rest, msk;
  Path *path;
  float q[8], q0[8];
} Xform;   /* part: only what is selected */
int xform_begin(Doc *d, Xform *x);
void xform_apply(Doc *d, Xform *x, int fine);
void xform_end(Doc *d, Xform *x);
Img img_warp(const Img *s, const float q[8], Rect clip, int fine);

Img copy_pixels(Doc *d, int merged);
Layer *paste_pixels(Doc *d, const Img *m, const char *name);
void doc_crop(Doc *d, Rect r);
void doc_resize(Doc *d, int w, int h, int mode);
void doc_rotate(Doc *d, int quarter);
void doc_flip(Doc *d, int vert);
void doc_straighten(Doc *d, float deg);
int doc_trim(Doc *d);
void layer_flip(Doc *d, Layer *l, int vert);
void doc_auto(Doc *d, Layer *l, int kind);                                      /* 0 tone, 1 contrast, 2 equalize */
void doc_histogram(Doc *d, int hist[4][256]);

/* ── type ───────────────────────────────────────────────────────────── */
extern unsigned char *(*font_resource)(const char *, size_t *);
extern unsigned char *(*font_role)(int, size_t *);
extern const char *const font_list[];
void text_init(Text *t);
void text_draw(Layer *l);                                                       /* sets px from text */
void text_caret(const Text *t, int byte, float *x, float *y0, float *y1);
int text_hit(const Text *t, float x, float y);                                  /* byte offset */

/* ── files ──────────────────────────────────────────────────────────── */
unsigned char *file_read(const char *path, size_t *n);
unsigned char *file_map(const char *path, size_t *n);
void file_unmap(unsigned char *p, size_t n);
int file_write(const char *path, const void *p, size_t n);
void file_remove(const char *path);
const char *path_ext(const char *p);
Doc *doc_open(const char *path, char *err, size_t cap);
Doc *doc_load(const uint8_t *b, size_t n, char *err, size_t cap);
void doc_pack(Doc *d, Buf *b);                                                  /* .bph in memory, quick rather than small */
int doc_save(Doc *d, const char *path, int quality, char *err, size_t cap);     /* bph psd png jpg tif bmp tga, by the ending; the depth is that of the document */
enum { PF_SRGB, PF_P3, PF_ADOBE, PF_PROPHOTO, PF_COUNT };
int doc_export(Doc *d, const char *path, int quality, int bits, int profile, char *err, size_t cap);      /* bits: 8, 16 or 0; the profile counts for png, jpg and tif */
const char *profile_name(int p);
const char *doc_profile(const Doc *d);
void doc_mode(Doc *d, int deep);                                                /* 0: RGB 8 bits, 1: RGB 16 bits, 2: CMYK */
const char *save_loses(const Doc *d, const char *ext);                          /* what the format cannot keep, "" if all is well */
#endif
