/*
 * bCad
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * cad.h - the modelling engine (cad.c), free of any user interface.  Lengths are millimetres,
 * angles are degrees, Z points up.
 */
#ifndef CAD_H
#define CAD_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef COUNT
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef CLAMP
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#endif
#define DEG (M_PI / 180)

/* ── basics ────────────────────────────────────────────────────────── */
typedef struct {
  char *p;
  size_t n, cap;
} Buf;
void *xalloc(size_t n);                     /* zeroed; ends the program when memory is gone */
void *xrealloc(void *p, size_t n);
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *f, ...);
int  u8_get(const char **s);                /* next code point, 0 at the end */
int  u8_put(char *o, uint32_t c);
unsigned char *file_read(const char *path, size_t *n);
unsigned char *file_map(const char *path, size_t *n);
void file_unmap(unsigned char *p, size_t n);
int  file_write(const char *path, const void *p, size_t n);
const char *path_ext(const char *p);        /* without the dot; "" when there is none */

typedef struct { double x, y; } V2;
typedef struct { double x, y, z; } V3;
typedef struct { V3 o, x, y, z; } Frame;     /* a plane: origin, axes, normal */
typedef struct { double m[3][4]; } Mat;
static inline V3 v3(double x, double y, double z) { V3 r = { x, y, z }; return r; }
static inline V2 v2(double x, double y) { V2 r = { x, y }; return r; }
static inline V3 vadd(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline V3 vsub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline V3 vmul(V3 a, double s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline V3 vmad(V3 a, V3 b, double s) { return v3(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s); }
static inline double vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 vcross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline double vlen(V3 a) { return sqrt(vdot(a, a)); }
static inline double vdist(V3 a, V3 b) { return vlen(vsub(a, b)); }
static inline V3 vnorm(V3 a) { double l = vlen(a); return l > 1e-300 ? vmul(a, 1 / l) : v3(0, 0, 0); }
static inline V3 vmix(V3 a, V3 b, double t) { return vmad(a, vsub(b, a), t); }
static inline V3 fr_pt(const Frame *f, double u, double v) { return vmad(vmad(f->o, f->x, u), f->y, v); }
static inline V2 fr_uv(const Frame *f, V3 p) { V3 d = vsub(p, f->o); return v2(vdot(d, f->x), vdot(d, f->y)); }
Frame frame_of(V3 o, V3 n);                 /* a steady choice of axes for a normal */
Mat  mat_id(void);
Mat  mat_mul(const Mat *a, const Mat *b);
Mat  mat_rot(V3 o, V3 axis, double deg);
V3   mat_pt(const Mat *m, V3 p);
V3   mat_dir(const Mat *m, V3 p);

/* ── solids: closed triangle meshes that remember their surfaces ───── */
enum { SF_PLANE, SF_CYL, SF_CONE, SF_SPHERE, SF_TORUS, SF_FREE };
enum { SUB_BOTTOM = -1, SUB_TOP = -2, SUB_COPY = 1 << 12, SUB_PIECE = 1 << 22 };
typedef struct {
  int kind;
  uint32_t feat;                            /* the feature that made it and which of its faces it is: */
  int sub;                                  /* the name survives when dimensions change */
  V3 o, ax;                                 /* plane: point and normal; round ones: axis or centre */
  double r, r2, t0, t1;                     /* a cylinder with a thread that is only named: its other radius, from where to where on the axis */
} Surf;
typedef struct {
  int v[3], s, g;                           /* corners, surface, flat piece of that surface */
} Tri;
typedef struct {                            /* an edge between two faces, in order */
  int *v, n, closed;
  int s1, s2, f1, f2;                       /* surfaces and faces on the left and on the right */
  int smooth, circle;                       /* tangent faces; circular (c, ax, r) */
  double len, r, sweep;
  V3 c, ax, mid;
} Edge;
typedef struct {
  int s;
  double area;
  V3 c, n;                                  /* centroid, mean normal */
} Face;
typedef struct Topo {
  Edge *e;
  Face *f;
  int ne, nf;
  int *face;                                /* the face of each triangle */
  float *nrm;                               /* 9 for each triangle, for shading */
} Topo;
typedef struct Mesh {
  int ref, nv, nt, ns, open;                /* open: edges without a partner (0 for a solid) */
  V3 *v;
  Tri *t;
  Surf *s;
  V3 lo, hi;
  Topo *topo;
  struct Bvh *bvh;
} Mesh;
typedef struct {
  double vol, area, solid;                  /* solid: 1 when closed */
  V3 c, lo, hi;
  int exact;                                /* only planes and cylinders: no tessellation error left */
} Mass;
enum { OP_NEW, OP_JOIN, OP_CUT, OP_AND };
Mesh *mesh_ref(Mesh *m);
void  mesh_free(Mesh *m);
Mesh *mesh_bool(const Mesh *a, const Mesh *b, int op);
Mesh *mesh_xform(const Mesh *m, const Mat *x, int copy);        /* copy: number for the surface names */
Mesh *mesh_section(Mesh *m, const Frame *f);                    /* without what lies in front of the plane */
const Topo *mesh_topo(Mesh *m);
Mass  mesh_mass(Mesh *m);
double mesh_ray(Mesh *m, V3 o, V3 d, double tmin, int *tri);    /* distance of the first hit, or -1 */
int   mesh_inside(Mesh *m, V3 p);

/* ── sketches ──────────────────────────────────────────────────────── */
enum { E_LINE, E_CIRCLE, E_ARC, E_SPLINE, E_POINT, E_TEXT };
#define SPL_MAX 24
typedef struct {
  double x, y;
  int fix, dead;
} SPt;
typedef struct {                            /* line: p0 p1; circle: centre; arc: centre p0 p1, counterclockwise */
  int kind, n, p[SPL_MAX], cons, dead;      /* cons: construction geometry */
  double r;                                 /* circle radius, text height */
  char *text;
} SEnt;
enum { C_COINC, C_HORIZ, C_VERT, C_PARA, C_PERP, C_TANG, C_EQUAL, C_CONC, C_COLL, C_MID, C_SYM, C_FIX, C_ON,
       C_DIST, C_HDIST, C_VDIST, C_LDIST, C_RADIUS, C_DIAM, C_ANGLE, C_KINDS };
#define IS_DIM(k) ((k) >= C_DIST)
typedef struct {                            /* a, b, c: points (>= 0) or curves (~index); -1000000 none */
  int kind, a, b, c, dead, bad;
  char ex[64];
  double v, tx, ty;                         /* value, place of the number */
} SCon;
#define NONE (-1000000)
#define ISE(i) ((i) < 0 && (i) != NONE)
typedef struct {
  SPt *p;
  SEnt *e;
  SCon *c;
  int np, ne, nc;
  int dof, bad;                             /* of the last solve; bad: constraints that cannot hold */
  unsigned char *free_p, *free_e;           /* what can still move */
} Sketch;
typedef struct { V2 a, b; int e; } Seg;
typedef struct {
  V2 *p;
  int *e, n, hole;                          /* e[i]: the curve between p[i] and p[i + 1] */
} Loop;
typedef struct {                            /* l[0] outside, the rest holes */
  Loop *l;
  int n;
  double area;
  V2 in;                                    /* a point inside */
} Region;
Sketch *sk_new(void);
Sketch *sk_copy(const Sketch *s);
void sk_free(Sketch *s);
int  sk_pt(Sketch *s, double x, double y);
int  sk_ent(Sketch *s, int kind, int n, const int *p, double r);
int  sk_con(Sketch *s, int kind, int a, int b, int c, const char *ex);
void sk_del_ent(Sketch *s, int e);
void sk_del_pt(Sketch *s, int p);
int  sk_solve(Sketch *s, int drag, double x, double y);          /* drag: point pulled to x, y, or -1; 1 = solved */
int  sk_con_ok(const Sketch *s, const SCon *c);                  /* do the operands suit the kind? */
double sk_measure(const Sketch *s, int kind, int a, int b);
int  sk_curve(const Sketch *s, int e, V2 **out, int fine);       /* a polyline; closed ones repeat the start */
int  sk_regions(const Sketch *s, Region **out);
void regions_free(Region *r, int n);
int  region_hit(const Region *r, V2 p);
int  sk_trim(Sketch *s, int e, V2 at);
int  sk_fillet(Sketch *s, int p, double r);
int  sk_offset(Sketch *s, int e, double d);

/* ── the document: parameters and a list of features ──────────────── */
enum { F_SKETCH, F_EXTRUDE, F_REVOLVE, F_SWEEP, F_LOFT, F_BOX, F_CYL, F_SPHERE, F_CONE, F_TORUS, F_HOLE,
       F_FILLET, F_CHAMFER, F_SHELL, F_COMBINE, F_MIRROR, F_LPAT, F_CPAT, F_MOVE, F_SPLIT, F_PLANE,
       F_THREAD, F_SHEET, F_FLANGE, F_UNFOLD, F_PART, F_JOINT, F_MESH, F_KINDS };
enum { R_NONE, R_FACE, R_EDGE, R_BODY, R_REGION, R_FEAT, R_XY, R_XZ, R_YZ, R_X, R_Y, R_Z, R_LINE };
typedef struct {
  int kind;
  uint32_t body, f1, f2;                    /* names of the faces; R_FEAT, R_REGION, R_LINE: the feature in f1 */
  int s1, s2;                               /* R_LINE: the curve in s1 */
  V3 p, n;                                  /* where it was, to tell equal names apart */
} Ref;
typedef struct {
  uint32_t id;
  Mesh *m;
  Mat at;                                   /* how a part has been turned and moved; all 0: not at all */
} Body;
typedef struct {
  Body *b;
  int n;
} State;
#define NEX 8
#define NOPT 6
typedef struct {
  uint32_t id;
  int kind, off, hide, opt[NOPT];
  char name[64], ex[NEX][64], err[160];
  double v[NEX];
  Ref *ref;                                 /* slot of each reference: opt-like roles, see feat_info */
  int nref, *slot;
  Sketch *sk;
  Frame fr;                                 /* sketches and planes, after the rebuild */
  char note[80], file[256];                 /* what a thread is called; F_PART: where it came from */
  const char *data;                         /* F_PART: the model itself, kept in Doc.data */
  Mesh *mesh, *tool;                        /* F_MESH: the data; tool: what the feature adds or takes away */
  int toolop;
  State st;                                 /* the bodies after this feature */
} Feat;
typedef struct { char name[32], ex[96], err[64]; double v; int dim; } Param;
typedef struct {
  uint32_t body;
  char name[64];
  uint32_t color;
  int hide;
} Look;                                     /* name, colour, visibility of a body */
enum { DM_H, DM_V, DM_LINE, DM_DIA, DM_RAD, DM_ANGLE, DM_NOTE, DM_KINDS };
enum { AT_LOW, AT_HIGH, AT_MID, AT_LEFT, AT_RIGHT, AT_FOOT, AT_LINE };          /* on an edge: its ends, middle or centre, the sides of a circle seen from its side, below the other point */
#define VIEWS 5                             /* front, top, right, section, picture */
typedef struct {
  int kind, view, ca, cb, bad;
  Ref a, b;                                 /* edges, or a fixed point (kind R_NONE) */
  double x, y;                              /* the number, from the middle of the view, in mm on the paper */
  char text[96];                            /* <>: the measured value; empty: only that */
} Dim;
typedef struct {                            /* all 0: a sheet that arranges itself */
  int used, manual, paper, section, no_hidden, no_iso, no_centre, no_parts, ndim;          /* manual: dim is the list; paper: 0 fits, 1 A4 ... 4 A1; section: 1 front 2 right 3 top */
  double scale;                             /* 0: fits */
  char at[64], title[64], number[40], by[40], note[96];
  V2 off[VIEWS];
  Dim *dim;
} Draw;
typedef struct { double x0, y0, x1, y1, w; int dash, dim; } DLine;      /* mm, from the lower left; dash 2: centre line; dim: number of the dimension + 1 */
typedef struct { double x, y, size, turn; int mid, dim; char s[160]; } DText;
typedef struct { Frame f; double cx, cy, k, hw, hh; int on; } DView;            /* the middle on the paper, the scale, half the size */
typedef struct {
  DLine *l;
  DText *t;
  Dim *dim;
  int nl, nt, ndim, bl, bt, cur;            /* bl, bt: without the dimensions */
  double w, h;
  DView v[VIEWS];
  struct Doc *own;                          /* the model with its threads simplified, when it has any */
} Sheet;
typedef struct Doc {
  Feat *f;
  Draw draw;
  Param *par;
  Look *look;
  int nf, npar, nlook, unit, dirty, marker; /* unit: 0 mm, 1 inch; dirty: first feature to rebuild; marker: features in use */
  uint32_t next;
  double density;                           /* g/cm3 */
  char **undo;
  int nundo, iundo, saved;
  Mesh **pool;                              /* imported meshes the undo steps refer to */
  char **data;                              /* and the models of parts */
  int npool, ndata, playing;
  double play;                              /* playing: joints that move are at this place, 0 to 1 */
  char path[1024];
} Doc;
typedef struct {                            /* what a feature needs, for the dialog, the file and the rebuild */
  const char *id, *name;
  int icon;
  struct { const char *key, *label, *def; int dim; } ex[NEX];     /* dim: 1 length, 0 number, 2 angle, 3 text */
  struct { const char *key, *label, *items, *words; } opt[NOPT];  /* separated by |, for people and for files */
  struct { const char *key, *label; int kinds, many; } slot[3];   /* kinds: bits 1 << R_... */
} FeatInfo;
extern const FeatInfo feat_info[F_KINDS];
Doc  *doc_new(void);
void  doc_free(Doc *d);
Feat *doc_add(Doc *d, int kind);            /* at the marker; pointers to features change */
void  doc_del(Doc *d, int i);
int   doc_move(Doc *d, int from, int to);
int   doc_find(const Doc *d, uint32_t id);
void  doc_touch(Doc *d, int i);             /* feature i changed */
int   doc_rebuild(Doc *d);                  /* number of features with an error */
const State *doc_state(const Doc *d);
Look *doc_look(Doc *d, uint32_t body);
int   doc_eval(const Doc *d, const char *ex, int dim, double *v, char *err, size_t cap);  /* dim: 1 length, 0 number or angle */
int   doc_set_param(Doc *d, const char *name, const char *ex);
void  feat_ref(Feat *f, int slot, Ref r);   /* adds, or takes away when it is there */
void  feat_ref_clear(Feat *f, int slot);
int   ref_same(const Ref *a, const Ref *b);
int   ref_plane(Doc *d, int upto, const Ref *r, Frame *out);
int   ref_axis(Doc *d, int upto, const Ref *r, V3 *o, V3 *dir);
int   ref_face(const Mesh *m, const Ref *r);
int   ref_edge(Mesh *m, const Ref *r);
Ref   ref_of_face(const Body *b, int face);
Ref   ref_of_edge(const Body *b, int edge);
Ref   ref_of_region(uint32_t sketch, const Region *r);
extern const char *const con_word[C_KINDS], *const op_name[4];
void  ref_text(Buf *o, const Ref *r);
char *doc_text(const Doc *d);
int   doc_parse(Doc *d, const char *s, char *err, size_t cap);
Doc  *doc_open(const char *path, char *err, size_t cap);
int   doc_save(Doc *d, const char *path, char *err, size_t cap);
int   doc_export(Doc *d, const char *path, uint32_t body, char *err, size_t cap);        /* body 0: all visible; err can hold a remark when it worked */
int   doc_import(Doc *d, const char *path, int sketch, char *err, size_t cap);           /* meshes; dxf into a sketch */
void  doc_commit(Doc *d);
int   doc_undo(Doc *d, int dir);
int   doc_part(Doc *d, int fi, const char *path, char *err, size_t cap);                 /* a model as a part, new (fi < 0) or read again; the feature, or -1 */
typedef struct { uint32_t a, b; double vol; V3 at; } Clash;
int   doc_clash(Doc *d, Clash **out);       /* visible bodies that run into each other */
typedef struct { char name[64]; int n; uint32_t body; Mass m; } PartRow;
int   doc_parts(Doc *d, PartRow **out);     /* equal bodies counted */
int   sheet_make(Doc *d, uint32_t body, Sheet *s);              /* s: all 0 */
void  sheet_free(Sheet *s);
void  sheet_dims(Doc *d, Sheet *s);         /* after a change of s->dim */
int   sheet_pick(Doc *d, const Sheet *s, double x, double y, double tol, int *view, Ref *r, int *code);
int   sheet_at(Doc *d, const Sheet *s, int view, const Ref *r, int code, V2 *o);
int   sheet_dim(Doc *d, const Sheet *s, int view, const Ref *a, int ca, const Ref *b, int cb, double x, double y, Dim *o);
unsigned char *sheet_ink(const Sheet *s, double k, double ox, double oy, int w, int h);
unsigned char *sheet_picture(const Sheet *s, int w, int *h);
void  draw_keep(Doc *d, const Sheet *s);    /* the dimensions of the sheet become those of the document */
extern int export_drawing;                  /* png and dxf show the drawing */
extern int step_fine;                       /* flat pieces from which a mesh goes into STEP as triangles */
int   doc_changed(const Doc *d);
extern unsigned char *(*font_loader)(int k, size_t *n);         /* fonts for sketch text: k = 0, 1, ... until NULL */
extern void (*font_unloader)(unsigned char *d, size_t n);       /* gives back what font_loader gave; free when unset */
unsigned char *glyph(int cp, float px, int *w, int *h, int *x, int *y, float *adv);     /* a coverage bitmap, NULL for blanks */
unsigned char *doc_picture(Doc *d, int w, int h, V3 from, uint32_t body);               /* rgb, shaded, without a graphics card */
extern V3 picture_from;                     /* where doc_export looks from for a png */
int   triangulate(const V2 *p, const int *loop_n, int loops, int (**out)[3]);
#endif
