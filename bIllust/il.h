/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * il.h - the engine shared by the application and the tests.
 *   doc.c    matrices, Bezier paths, strokes, boolean operations; objects, selection, history, commands
 *   draw.c   font files, text layout; antialiased painting, gradients, blending, effects
 *   file.c   SVG in and out (also the native format), PDF, PNG, JPEG, image tracing
 */
#ifndef IL_H
#define IL_H
#include <stddef.h>
#include <stdint.h>

#define IL_NAME "bIllust"
#undef MIN
#undef MAX
#define unit il_unit                     /* luna-ui and the system have names like these, too */
#define parse_color il_parse_color
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define PI 3.14159265358979323846

void *xalloc(size_t n);                     /* zeroed; ends the program when memory is gone */
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
typedef struct {
  char *p;
  size_t n, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
int  u8_get(const char **s);                /* next code point, 0 at the end */
int  u8_put(char *o, uint32_t c);

/* ── geometry (y points down, the unit is the point) ─────────────────── */
typedef struct {
  double x, y;
} Pt;
typedef struct {
  double a, b, c, d, e, f;
} Mat;        /* x' = a x + c y + e,  y' = b x + d y + f */
typedef struct {
  double x0, y0, x1, y1;
} Rc;           /* empty while x1 < x0 */
#define RC_EMPTY ((Rc){ 1e30, 1e30, -1e30, -1e30 })
#define MAT_ID ((Mat){ 1, 0, 0, 1, 0, 0 })
static inline Pt  pt(double x, double y) {
  return (Pt) {
    x, y
  };
}
static inline Pt  add(Pt a, Pt b) {
  return pt(a.x + b.x, a.y + b.y);
}
static inline Pt  sub(Pt a, Pt b) {
  return pt(a.x - b.x, a.y - b.y);
}
static inline Pt  mul(Pt a, double k) {
  return pt(a.x * k, a.y * k);
}
static inline Pt  lerp(Pt a, Pt b, double t) {
  return pt(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
}
static inline double dot(Pt a, Pt b) {
  return a.x * b.x + a.y * b.y;
}
static inline double cross(Pt a, Pt b) {
  return a.x * b.y - a.y * b.x;
}
double dist(Pt a, Pt b);
Pt  unit(Pt a);
Mat mat_mul(Mat a, Mat b);                  /* b first, then a */
Mat mat_inv(Mat m);
Pt  mat_pt(Mat m, Pt p);
Mat mat_move(double x, double y);
Mat mat_scale(double sx, double sy, Pt c);
Mat mat_rot(double deg, Pt c);              /* positive turns clockwise on the screen */
Mat mat_shear(double kx, double ky, Pt c);
double mat_size(Mat m);                     /* sqrt |det| */
void rc_pt(Rc *r, Pt p);
void rc_add(Rc *r, Rc a);
Rc  rc_grow(Rc r, double d);
Rc  rc_xform(Mat m, Rc r);
static inline int rc_ok(Rc r) {
  return r.x1 >= r.x0 && r.y1 >= r.y0;
}
static inline int rc_hit(Rc a, Rc b) {
  return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

typedef struct {
  Pt p, i, o;
  uint8_t smooth, sel;
} Anchor;     /* handles are absolute; a retracted one equals p */
typedef struct {
  Anchor *a;
  int n, cap, closed;
} Sub;
typedef struct {
  Sub *s;
  int n;
} Path;
Sub *path_sub(Path *p, int closed);                     /* append an empty subpath */
Anchor *sub_add(Sub *s, Pt p, Pt i, Pt o, int smooth);
void path_free(Path *p);
Path path_dup(const Path *p);
void path_join(Path *a, const Path *b);                 /* append copies of b's subpaths */
void path_del_sub(Path *p, int s);
void sub_del(Sub *s, int i);
void sub_reverse(Sub *s);
void path_xform(Path *p, Mat m);
Rc   path_bounds(const Path *p);
int  sub_segs(const Sub *s);
void sub_seg(const Sub *s, int k, Pt q[4]);
Pt   bez_at(const Pt q[4], double t);
Pt   bez_tan(const Pt q[4], double t);
void bez_split(const Pt q[4], double t, Pt a[4], Pt b[4]);
int  sub_insert(Sub *s, int k, double t);               /* new anchor on segment k; returns its index */
double path_near(const Path *p, Pt q, int *s, int *k, double *t);
double path_length(const Path *p);
int  path_point(const Path *p, double len, Pt *at, Pt *dir);
int  path_inside(const Path *p, Pt q, int evenodd);
double path_area(const Path *p);
void path_rect(Path *p, double x, double y, double w, double h, double r);
void path_ellipse(Path *p, double cx, double cy, double rx, double ry);
void path_star(Path *p, double cx, double cy, double r, double r2, int n, double round);    /* r2 0: a polygon */

typedef struct {
  Pt *p;
  int n, cap;
  int *end;
  uint8_t *closed;
  int ns, cs;
} Poly;          /* flattened; end[i] is one past the last point of i */
void poly_pt(Poly *o, Pt p);
void poly_end(Poly *o, int closed);
void poly_free(Poly *o);
void path_flatten(const Path *p, Mat m, double tol, Poly *o);
Path poly_path(const Poly *o);
enum { CAP_BUTT, CAP_ROUND, CAP_SQUARE };
enum { JOIN_MITER, JOIN_ROUND, JOIN_BEVEL };
enum { AL_CENTER, AL_INSIDE, AL_OUTSIDE };
enum { ARR_NONE, ARR_TRIANGLE, ARR_OPEN, ARR_CIRCLE, ARR_BAR, ARR_COUNT };
typedef struct {
  double w, miter, dash[6];
  int ndash, cap, join, a0, a1;
} Pen;
void stroke_poly(const Poly *in, const Pen *s, double tol, Poly *out);                      /* fill the result non-zero */
void fit_curve(const Pt *p, int n, int closed, double tol, Sub *out);                       /* smooth Bezier through points, corners kept */
Path path_refit(const Path *p, double tol);
enum { BO_UNITE, BO_MINUS, BO_AND, BO_XOR };
Path path_bool(const Path *a, int eo_a, const Path *b, int eo_b, int op);                   /* exact on curves */

/* ── paint ─────────────────────────────────────────────────────────── */
enum { PT_NONE, PT_SOLID, PT_LINEAR, PT_RADIAL };
#define STOPS 12
typedef struct {
  float t, a;
  uint32_t c;
} Stop;
typedef struct {
  int kind, n;
  uint32_t c;
  Stop s[STOPS];
  Mat m;
} Paint;        /* m: x 0..1 along the gradient, or the unit circle, to the document */
typedef struct {
  Paint p;
  double w, miter, dash[6];
  int ndash, cap, join, align, a0, a1;
} Stroke;
enum { BM_NORMAL, BM_MULTIPLY, BM_SCREEN, BM_OVERLAY, BM_DARKEN, BM_LIGHTEN, BM_DODGE, BM_BURN, BM_HARD, BM_SOFT, BM_DIFF, BM_EXCL, BM_HUE, BM_SAT, BM_COLOR, BM_LUM, BM_COUNT };
extern const struct Blend {
  const char *label, *css, *pdf;
} blend_info[BM_COUNT];
enum { FX_SHADOW, FX_GLOW, FX_BLUR, FX_COUNT };
typedef struct {
  int on;
  uint32_t c;
  float op, dx, dy, r;
} Fx;

/* ── text ──────────────────────────────────────────────────────────── */
enum { TX_POINT, TX_AREA, TX_PATH };
typedef struct {
  char *s;
  char font[64];
  double size, lead, track, w, h;
  int mode, align, bold, italic, vert;
  Mat m;
  double start;
} Text;   /* lead 0: automatic; m: text space to the document */
typedef struct {
  int at;
  uint32_t cp;
  double x, y, adv, ang;
  int line;
} TGlyph;            /* at: byte offset; x, y: baseline origin */
typedef struct {
  TGlyph *g;
  int n, lines;
  int over;
} TLay;                                 /* the last glyph is the end of the text */
extern unsigned char *(*font_resource)(const char *path, size_t *n);
extern unsigned char *(*font_role)(int role, size_t *n);
extern const char *const font_list[];
int  font_have(const char *name);
TLay text_layout(const Text *t, const Path *on);
Path text_outline(const Text *t, const Path *on);
double text_ascent(const Text *t);
int  text_hit(const Text *t, const Path *on, Pt p);                                         /* document point to byte offset */
int  text_caret(const Text *t, const Path *on, int at, Pt *top, Pt *bottom);                /* in the document */
double text_run(const Text *t, const char *s);

/* ── objects ───────────────────────────────────────────────────────── */
typedef struct Image {
  int ref, w, h;
  uint8_t *px;
  unsigned char *file;
  size_t len;
  uint8_t *mip[12];
} Image;     /* file: the original PNG or JPEG */
Image *image_load(const unsigned char *b, size_t n);
Image *image_from(uint8_t *px, int w, int h);           /* takes RGBA pixels */
void image_drop(Image *im);
enum { O_LAYER, O_GROUP, O_PATH, O_TEXT, O_IMAGE };
enum { LV_NONE, LV_RECT, LV_ELLIPSE, LV_POLY, LV_STAR };
typedef struct {
  int ref;
  unsigned id;
  int kind;
  char name[64];
  Path path;
  int live;
  double lp[4];
  Mat lm;          /* rect: w h radius; ellipse: w h; poly, star: sides, radius, inner, corner */
  Paint fill;
  Stroke st;
  int evenodd;
  int clip;                                           /* a group whose topmost child masks the rest */
  int mode;
  double op;
  Fx fx[FX_COUNT];
  Text t;
  Image *im;
  Mat m;                           /* image: pixels to the document */
  Path out;
  int has_out;
  Rc bb, vb;
  int has_bb;       /* caches */
} Obj;
typedef struct {
  Obj *o;
  int d;
  uint8_t sel, hide, lock, open;
} Node;                      /* a group comes before its members, which lie one level deeper; later is higher */
typedef struct {
  Rc r;
  char name[48];
} Board;
typedef struct {
  Node *v;
  int n;
  Board *b;
  int nb;
  unsigned layer;
  char name[48];
  unsigned serial;
} State;
typedef struct {
  State s, *hist;
  int nh, ih;
  unsigned serial, saved, ids;
  char path[1024], lost[400];
} Doc;

Doc *doc_new(double w, double h);
void doc_free(Doc *d);
void doc_commit(Doc *d, const char *name);
void doc_revert(Doc *d);                                /* back to the last step, for previews */
void doc_keep(Doc *d);                                  /* the step takes over how things are now: a new selection */
int  doc_undo(Doc *d);
int doc_redo(Doc *d);
int doc_go(Doc *d, int i);
int  doc_changed(const Doc *d);
void doc_saved(Doc *d);
Obj *obj_new(Doc *d, int kind);
void obj_drop(Obj *o);
Obj *obj_mut(Doc *d, int i);                            /* make node i safe to write to, caches cleared */
void obj_live(Obj *o);                                  /* path from the live shape */
const Path *obj_outline(Obj *o);                        /* what gets filled */
Rc   node_bounds(Doc *d, int i, int visual);            /* with strokes and effects if visual */
int  node_end(const Doc *d, int i);                     /* one past the subtree */
int  node_up(const Doc *d, int i);                      /* parent or -1 */
int  node_shown(const Doc *d, int i);
int node_locked(const Doc *d, int i);
int  node_find(const Doc *d, unsigned id);
int  node_insert(Doc *d, int at, int depth, Obj *o);    /* takes the reference */
void node_remove(Doc *d, int i);
int  node_move(Doc *d, int from, int to, int depth);    /* the subtree ends up in front of what was at `to` */
int  node_clip(const Doc *d, int i);                    /* the masking child of a clip group or -1 */
int  layer_cur(Doc *d);
int layer_add(Doc *d, const char *name);
int  doc_add(Doc *d, Obj *o);                           /* on top of the current layer, selected alone */
int  doc_hit(Doc *d, Pt p, double tol, int deep);       /* topmost object, or its outermost group unless deep */
int  obj_hit(Doc *d, int i, Pt p, double tol);

void sel_none(Doc *d);
void sel_all(Doc *d);
void sel_node(Doc *d, int i, int on);
int sel_count(const Doc *d);
int sel_first(const Doc *d);
int  sel_next(const Doc *d, int i);                     /* next selected root after i, -1 at the end */
Rc   sel_bounds(Doc *d, int visual);
void sel_leaves(Doc *d, void (*fn)(Doc *, int, void *), void *ud);
void sel_rect(Doc *d, Rc r, int add_to);
void anchors_none(Doc *d);
int anchors_sel(const Doc *d);
void sel_xform(Doc *d, Mat m, int strokes);
void node_xform(Doc *d, int i, Mat m, int strokes);
void anchors_xform(Doc *d, Mat m);
void sel_delete(Doc *d);
int sel_group(Doc *d, int clip);
int sel_ungroup(Doc *d);
enum { OR_FRONT, OR_FORWARD, OR_BACKWARD, OR_BACK };
void sel_order(Doc *d, int how);
enum { AN_LEFT, AN_HCENTER, AN_RIGHT, AN_TOP, AN_VCENTER, AN_BOTTOM, AN_HSPACE, AN_VSPACE };
void sel_align(Doc *d, int how, int board);
enum { PF_UNITE, PF_MINUS, PF_AND, PF_XOR, PF_DIVIDE, PF_TRIM, PF_MINUSBACK };
int sel_pathfinder(Doc *d, int op);
int  sel_replace(Doc *d, Obj **o, int n, const char *group);
int  sel_faces(Doc *d, Path **face, Obj ***style);      /* the disjoint areas of the selection */
int  sel_outline_stroke(Doc *d);
int sel_outline_text(Doc *d);
int sel_offset(Doc *d, double by, int join);
int sel_simplify(Doc *d, double tol);
int  sel_join(Doc *d);
int sel_compound(Doc *d);
int sel_uncompound(Doc *d);
void sel_reverse(Doc *d);
int  sel_blend(Doc *d, int steps);
int sel_repeat(Doc *d, int kind, int n, int m, double a, double b);     /* 0 grid, 1 radial, 2 mirror */
int  anchors_delete(Doc *d);
void anchors_smooth(Doc *d, int smooth);
int anchors_cut(Doc *d);
int  path_cut(Doc *d, int i, int s, int k, double t);
int  sel_erase(Doc *d, const Path *area);
Path stroke_outline(Obj *o);
void obj_path_set(Obj *o, Path p);                             /* takes p */
typedef struct {
  Node *v;
  int n;
} Clip;
Clip sel_copy(Doc *d);
void clip_free(Clip *c);
void clip_paste(Doc *d, const Clip *c, double dx, double dy, int at_layer);
void paint_solid(Paint *p, uint32_t c);
void paint_grad(Paint *p, int kind, Rc r);
Board *board_at(Doc *d, Pt p);

/* ── painting ──────────────────────────────────────────────────────── */
typedef struct {
  int x, y, w, h;
  uint8_t *px;
} Surf;   /* premultiplied RGBA */
Surf surf_new(int x, int y, int w, int h);
void surf_free(Surf *s);
void render(Doc *d, Surf *s, Mat view, int outline);    /* over what is there */
void render_node(Doc *d, int i, Surf *s, Mat view);
void render_path(Surf *s, const Path *p, Mat view, uint32_t c, double a, int evenodd);
uint8_t *render_board(Doc *d, Rc r, double scale, int transparent, int *w, int *h);         /* straight RGBA */

/* ── files ─────────────────────────────────────────────────────────── */
unsigned char *file_read(const char *path, size_t *n);
int  file_write(const char *path, const void *p, size_t n);
const char *path_ext(const char *p);
enum { SVG_NATIVE, SVG_PLAIN };
char *svg_write(Doc *d, int how, int board, size_t *n);                                     /* board -1: all */
Doc *svg_read(const char *s, size_t n, char *err, size_t cap);
char *svg_clip(Doc *d, size_t *n);                                                          /* the selection, for the clipboard */
void png_put(Buf *b, const uint8_t *px, int w, int h);
void path_parse(Path *p, const char *s);
void path_write(Buf *b, const Path *p);
int  parse_color(const char *s, uint32_t *c, float *a);
Doc *doc_open(const char *path, char *err, size_t cap);
int  doc_save(Doc *d, const char *path, char *err, size_t cap);                             /* native */
int  doc_export(Doc *d, const char *path, int board, double scale, int transparent, char *err, size_t cap);      /* svg pdf png jpg by the ending */
int  pdf_write(Doc *d, int board, Buf *b);
Obj *obj_image(Doc *d, Image *im, Pt at, double maxw, double maxh);
int  image_trace(Doc *d, int i, int colors, double detail);
void b64_put(Buf *b, const unsigned char *p, size_t n);
unsigned char *b64_get(const char *s, size_t *n);
#endif
