/*
 * b3D
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * scene.h - the scene, its meshes, animation, files and the renderer (scene.c), free of any user
 * interface.  Z points up, angles are radians, colours are linear.  The basics (vectors, solids,
 * fonts, STEP) come from bCad's engine, which scene.c includes.
 */
#ifndef SCENE_H
#define SCENE_H
#include "../bCad/cad.h"

/* ── JSON ──────────────────────────────────────────────────────────── */
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct J {
  int t, n;                                 /* members of an array or an object */
  double v;
  char *s;                                  /* text */
  char *key;                                /* in an object */
  struct J *a;
} J;
J    *j_parse(const char *s, size_t n, char *err, size_t cap);
void  j_free(J *j);
const J *j_get(const J *j, const char *key);
double j_num(const J *j, const char *key, double def);
const char *j_str(const J *j, const char *key, const char *def);
void  j_write(Buf *o, const J *j);
void  j_text(Buf *o, const char *s);        /* with its quotes */

/* ── polygon meshes ────────────────────────────────────────────────── */
#define SEL B3D_SEL                         /* Objective-C has a type of this name */
enum { SEL = 1, SMOOTH = 2, HIDE = 4, SHARP = 2, SEAM = 8, LOOSE = 16 };
typedef struct { int a, b; unsigned char f; float crease; } Ed;
typedef struct PMesh {
  int ref, nv, nf, nc, ne;
  int cv, cf, cc, cem;                      /* room */
  unsigned gen;                             /* a new number after every change */
  V3 *v;
  unsigned char *vf, *ff;                   /* flags of vertices and faces */
  int *fo, *c;                              /* the corners of face i are fo[i] .. fo[i + 1] - 1; c: the vertex of a corner */
  short *fm;                                /* material slot */
  V2 *uv;                                   /* per corner, or NULL */
  float *col;                               /* 4 per corner, or NULL */
  Ed *e;
  struct PMesh *from;                       /* whose arrays these are, all but v; NULL: its own.  Only what data_own or pm_copy gives may be changed */
} PMesh;
PMesh *pm_new(void);
PMesh *pm_copy(const PMesh *m);
PMesh *pm_ref(PMesh *m);
void   pm_free(PMesh *m);
int    pm_vert(PMesh *m, V3 p, int f);
int    pm_face(PMesh *m, int n, const int *v, int mat, int f);
void   pm_link(PMesh *m, const PMesh *old, const int *map);     /* edges from the faces; what old ones carried is kept (map: old vertex to new, NULL the same) */
int    pm_edge(const PMesh *m, int a, int b);                   /* after pm_link, or -1 */
V3     pm_normal(const PMesh *m, int f);
V3     pm_center(const PMesh *m, int f);
void   pm_vnormals(const PMesh *m, V3 *n);
float *pm_shade(const PMesh *m);                                /* 3 per corner */
void   pm_flush(PMesh *m, int mode);                            /* selection: 0 vertices, 1 edges, 2 faces lead */
int    pm_tris(const PMesh *m, int (**t)[4]);                   /* corners of triangles and the face */
int    pm_bounds(const PMesh *m, V3 *lo, V3 *hi);
Mesh  *pm_solid(const PMesh *m, const Mat *at);
PMesh *pm_from_solid(Mesh *s, int quads);

/* ── tables: what modifiers, constraints and nodes are made of ─────── */
enum { P_FLOAT, P_INT, P_BOOL, P_ENUM, P_OBJ, P_ANGLE, P_COLOR, P_VEC, P_SHADER };
typedef struct {
  const char *key, *label;
  int kind;
  double def;
  const char *items;                        /* separated by | */
} ParD;
#define NPAR 14
typedef struct { const char *id, *label; ParD p[NPAR]; } TypeD;
extern const TypeD mod_def[], con_def[];
extern const int n_mod_def, n_con_def;
typedef struct { const char *key; int kind; double def[4]; } InD;
#define NIN 24
typedef struct {
  const char *id, *type, *label, *out;      /* out: names of the outputs, separated by | */
  InD in[NIN];
  ParD p[6];
} NodeD;
extern const NodeD node_def[];
extern const int n_node_def;

/* ── the scene ─────────────────────────────────────────────────────── */
enum { D_NONE, D_MESH, D_CURVE, D_TEXT, D_LIGHT, D_CAMERA, D_KINDS };
enum { L_POINT, L_SUN, L_SPOT, L_AREA };
typedef struct { V3 p, l, r; double tilt, radius, w; int hl, hr; } BP;      /* handles: 0 free, 1 vector, 2 aligned, 3 auto */
typedef struct { int kind, n, cyclic, order, res; BP *p; } Spline;          /* 0 poly, 1 bezier, 2 nurbs */
typedef struct {
  int id, kind;
  char name[64];
  PMesh *m;
  int *mat, nmat;                           /* material ids */
  /* light */
  int light;
  double color[3], energy, radius, spot, blend, sizex, sizey, angle;
  int shape;                                /* area: 0 square, 1 rectangle, 2 disk */
  /* camera */
  int ortho, dof, focus_obj;
  double lens, sensor, ortho_scale, clip0, clip1, shift[2], focus, fstop;
  /* curve and text */
  Spline *sp;
  int nsp, dim3, res, bevel_res, caps, align;                               /* dim3: 0 flat and filled, 1 in space */
  double extrude, bevel, size, offset;
  char *text;
  char *extra;                              /* JSON that belongs to the bpy layer: custom properties and the like */
} Data;
typedef struct {
  int type, show, obj;
  char name[64];
  double v[NPAR];
} Mod;                                      /* modifiers and constraints */
typedef struct {
  int id, data, parent, coll;
  char name[64];
  double loc[3], rot[3], quat[4], scale[3], color[4];
  int rotmode;                              /* 0 XYZ ... 5 ZYX, 6 quaternion */
  int hide, hide_render, sel, display;      /* display: 0 textured, 1 wire, 2 bounds */
  Mat pinv;
  Mod *mod, *con;
  int nmod, ncon;
  char *extra;
  Mat world;                                /* computed: */
  PMesh *ev;
  uint64_t evkey;
} Obj;
typedef struct { float v[4]; int from, out; } Sock;             /* from: node index, or -1 */
typedef struct {
  int type, img;
  char name[64];
  double x, y;
  Sock in[NIN];
  double v[6];
  int nramp;
  float ramp[12][5];                        /* place, r, g, b, a */
} Node;
typedef struct {
  int id, blend;
  char name[64];
  Node *n;
  int nn;
  double view[4];                           /* colour in the solid view */
  char *extra;
} Mtl;
typedef struct {
  int id, w, h, hdr;
  char name[64], path[512];
  float *px;                                /* rgba, linear, top row first */
  unsigned char *file;                      /* as it was read, so that a scene carries its pictures */
  size_t nfile;
  int refs;                                 /* pictures are shared between undo steps */
} Img;
typedef struct { int id, parent, hide, hide_render; char name[64]; } Coll;
typedef struct { double t, v, hl[2], hr[2]; int ip; } Key;      /* ip: 0 constant, 1 linear, 2 bezier (handles made automatically) */
enum { O_OBJ, O_DATA, O_MAT, O_WORLD, O_SCENE };
typedef struct {
  int own, id, idx, nk, cyclic;             /* whose, which component */
  char path[96];
  Key *k;
} FCurve;
typedef struct {
  int w, h, percent, samples, bounces, denoise, transparent, engine, view;  /* engine: 0 path tracer, 1 fast (fewer rays), 2 solid; view: 0 standard, 1 AgX, 2 filmic */
  double exposure, gamma;
  int start, end, frame, fps;
  char path[512];
} Set;
typedef struct Scene {
  Obj *o;
  Data *d;
  Mtl *m;
  Img **im;
  Coll *c;
  FCurve *fc;
  int no, nd, nm, nim, nc, nfc, next;
  int active, camera, coll;                 /* ids; coll: where new objects go */
  Mtl world;
  Set set;
  double cursor[3];
  char name[64], path[1024], *extra;
  unsigned gen;                             /* a new number after every change */
} Scene;
Scene *scene_new(int start);                /* start: with a cube, a lamp and a camera */
Scene *scene_copy(const Scene *s);
void   scene_free(Scene *s);
Obj   *obj_get(const Scene *s, int id);
Obj   *obj_named(const Scene *s, const char *name);
Data  *data_get(const Scene *s, int id);
Mtl   *mat_get(const Scene *s, int id);
Img   *img_get(const Scene *s, int id);
Coll  *coll_get(const Scene *s, int id);
int    coll_shown(const Scene *s, int id, int render);
int    obj_shown(const Scene *s, const Obj *o, int render);
void   unique_name(const Scene *s, int own, int id, char *name);            /* .001 when it is taken */
Obj   *obj_add(Scene *s, const char *name, int data);
Data  *data_add(Scene *s, int kind, const char *name);
Mtl   *mat_add(Scene *s, const char *name);
int    img_load(Scene *s, const char *path, char *err, size_t cap);         /* the id, or 0 */
void   obj_del(Scene *s, int id);
void   scene_purge(Scene *s);               /* data without users */
PMesh *data_own(Data *d);                   /* a mesh that may be changed */
int    data_users(const Scene *s, int id);
Mod   *mod_add(Obj *o, int type, int con);
int    type_find(const TypeD *t, int n, const char *id);
int    node_find(const char *id);
int    node_add(Mtl *m, int type);
int    mat_shader(const Mtl *m);            /* the principled node, or -1 */
int    sock_find(int type, const char *key);
void   mat_texture(Mtl *m, int type, double scale, int img);                /* a picture or pattern as base colour; type -1 takes it away */
/* transforms */
void   mat_local(const Obj *o, Mat *m);
void   mat_split(const Mat *m, double loc[3], double q[4], double scale[3]);
void   quat_euler(const double q[4], int order, double e[3]);
void   euler_quat(const double e[3], int order, double q[4]);
void   mat_quat(const double q[4], Mat *m);
int    mat_inv(const Mat *m, Mat *o);
void   obj_set_world(Scene *s, Obj *o, const Mat *w);
void   scene_update(Scene *s);              /* worlds and evaluated meshes */
PMesh *data_mesh(Scene *s, const Data *d);  /* what a curve or a text looks like; a new reference */
void   scene_frame(Scene *s, double t);     /* animated values */
/* animation */
int    prop_get(Scene *s, int own, int id, const char *path, int idx, double *v);
int    prop_set(Scene *s, int own, int id, const char *path, int idx, double v);
FCurve *anim_curve(Scene *s, int own, int id, const char *path, int idx, int make);
void   fc_key(FCurve *f, double t, double v, int ip);
double fc_at(const FCurve *f, double t);
/* editing: op is a word of the table in scene.c, arg a JSON object or NULL; 0 with a reason in err when it did nothing */
int    mesh_op(PMesh *m, const char *op, const J *arg, char *err, size_t cap);
int    scene_ray(Scene *s, V3 o, V3 d, double far_, int only, double *t, V3 *n, int *face);      /* the object that is hit, or 0; only: just this one */
int    scene_op(Scene *s, const char *op, const J *arg, Buf *out, char *err, size_t cap);
/* files */
void   scene_text(Buf *o, const Scene *s, int whole);           /* whole: with the pictures; 2: meshes made small, as in a file */
int    scene_apply(Scene *s, const J *j, char *err, size_t cap);
Scene *scene_open(const char *path, char *err, size_t cap);
int    scene_save(Scene *s, const char *path, char *err, size_t cap);
int    scene_import(Scene *s, const char *path, char *err, size_t cap);
int    scene_import_as(Scene *s, const char *path, const J *opt, char *err, size_t cap);      /* a .vrm: opt = {pose, face, height, light, outline} */
int    scene_export(Scene *s, const char *path, int selected, char *err, size_t cap);
void   defs_text(Buf *o);

/* ── pictures ──────────────────────────────────────────────────────── */
typedef struct {
  Mat eye;                                  /* camera to world: looks down its -Z */
  double tx, ty, ox, oy;                    /* tangents of half the angles (persp) or half sizes; shift in units of these */
  int ortho;
  double near_, far_, lensr, focus;
} View;
enum { ST_RENDER, ST_SOLID, ST_MATERIAL, ST_WIRE };
typedef struct Render Render;
void   view_camera(Scene *s, const Obj *cam, int w, int h, View *v);
Render *render_new(Scene *s, const View *v, int w, int h, int style, int samples, int overlay);
int    render_step(Render *r, double seconds);                  /* 1 when all samples are in */
void   render_size(const Render *r, int *w, int *h);
double render_part(const Render *r);                            /* 0 to 1 */
unsigned char *render_rgba(Render *r, int final);               /* top row first; final: denoised */
void   render_free(Render *r);
void   render_device(const char *name);                     /* cpu, gpu or auto */
void   render_threads(int n);                               /* 0: as it thinks best */
typedef struct Past Past;                                       /* pictures of a film, in their order: each uses light found for the one before, and needs a third of the work */
void   render_follow(Render *r, Past **past, int turn);
void   render_forget(Past **past);
Render *render_open(Scene *s, const J *arg, char *err, size_t cap);        /* the two halves of the op "render" */
int    render_close(Render *r, const J *arg, Buf *out, char *err, size_t cap);
int    png_save(const char *path, const unsigned char *rgba, int w, int h);
double clock_s(void);
void   side_by_side(void (*f)(void *, int), void *p, int n);    /* f for 0 to n - 1, in all threads */
void   mat_preview(Scene *s, const Mtl *m, V3 p, V3 n, V2 uv, float col[4], float *metal, float *rough, float emit[3]);
#endif
