/*
 * b3D
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * b3d.c - the application: the window, its tools and the Python child.  Menus and panels are luna-ui
 * HTML/CSS; the scene is drawn with OpenGL into a buffer of its own, and "rendered" pictures come
 * from the path tracer in scene.c.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef LUNA_UI_TEXT_CAP
#define LUNA_UI_TEXT_CAP 4096                                /* scripts are written in a text area */
#endif
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#include "luna-ui.h"
#include "../common/lang.h"
#define _(s) lang_tr(s)
extern const char *(*text_tr)(const char *);           /* the texts of the engine, ../common/tr.h */
#include "scene.h"
#include <stdarg.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#define MOBILE 1
#else
#define MOBILE 0
#endif
#if defined(__APPLE__) && !MOBILE
#define MAC 1
#else
#define MAC 0
#endif
#define NAME "b3D"
#define ORANGE 0xFF9A3Cu
#define FOR(i, n) for (int i = 0; i < (n); i++)

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct { float x, y, w, h; } Box;
static Scene *sc;
static char g_arg[1024], g_shot[1024];
static const char *g_script = "";
static double g_now, g_mx, g_my;
static float g_px = 1;
static Box g_view;
static int g_frames, g_script_end, g_scripted, g_quit, g_mods, g_ui = 3, g_fit = 1, g_touched;
enum { MD_OBJECT, MD_EDIT, MD_SCULPT };
static int g_mode, g_sm, g_shade = ST_SOLID, g_tool, g_tab, g_prop, g_autokey, g_overlay = 1, g_xray, g_auto;      /* g_sm: 0 vertices, 1 edges, 2 faces; g_prop: proportional */
static double g_radius = 1, g_play;                          /* g_play: since when it runs */
static int g_playf, g_brush, g_bmirror = 1;
static double g_brad = 60, g_bstr = .5;
enum { E_VIEW, E_BAR, E_TREE, E_SIDE, E_LINE_, E_TITLE, E_STAT, E_MENU, E_BACK, E_DLG, E_TOAST, E_POP, E_HEAD, E_PANEL, E_TIME, E_RIGHT, E_COUNT };
static const char *const el_id[E_COUNT] = { "view", "bar", "tree", "side", "line", "title", "stat", "menu", "back", "dlg", "toast", "pop", "head", "panel", "time", "right" };
static int g_el[E_COUNT];
static struct {                                              /* a picture that is being made: the view, F12, a sequence or a request from Python */
  Render *r;
  int kind, w, h, show, f, f0, f1, was;                        /* kind: 1 the view, 2 a still, 3 a sequence, 4 for the child */
  double upto;
  unsigned tex;
  int tw, th;
  char path[1100];
  unsigned char *last;                                       /* the finished picture */
  int lw, lh;
} R;
static J *g_job_arg;
static int g_dlg, g_menu_on, g_popon;
static void run(const char *c);
static void script(void);
static void commit(const char *label);
#include "../common/app.h"
static void touch(void) {
  g_ui |= 1;
  redraw();
}
#ifdef __EMSCRIPTEN__
void web_download(const char *p);                             /* EM_JS: not static */
#else
static void web_download(const char *p);
#endif
#define V3A(a) v3((a)[0], (a)[1], (a)[2])
static void more(V3 *lo, V3 *hi, V3 q) {
  *lo = v3(fmin(lo->x, q.x), fmin(lo->y, q.y), fmin(lo->z, q.z)), *hi = v3(fmax(hi->x, q.x), fmax(hi->y, q.y), fmax(hi->z, q.z));
}
#define MORE(p) (more(lo, hi, p), any = 1)
static uint64_t mix(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = p;
  while (n--) h = (h ^ *b++) * 1099511628211u;
  return h;
}
#define MIX(p, n) (h = mix(h, p, n))
static int typing(void) {                                    /* the text field with the cursor; a clicked button has the focus too */
  int e = luna_focused_element();
  char t[8] = "";
  return e >= 0 && ((luna_dom_get_attr(e, "type", t, sizeof t) && !strcmp(t, "text")) || (luna_dom_get_attr(e, "id", t, sizeof t) && !strcmp(t, "d-code")));
}
static void html(int e, const char *h) {
  int i, n;
  unsigned char *old;
  luna_dom_set_inner_html(g_el[e], h);
  n = luna_element_count();                                  /* what was there before still carries its ids: away with it */
  old = xalloc((size_t)n + 1);
  for (i = 0; i < n; i++) old[i] = !luna_dom_is_connected(i);
  luna_dom_compact(old);
  free(old);
  luna_wire_onclick_handlers();
}
static const char *nf(double v) {                            /* short, without -0 */
  static char t[8][40];
  static int k;
  char *o = t[k = (k + 1) & 7];
  snprintf(o, 40, "%.4f", fabs(v) < 5e-5 ? 0 : v);
  while (o[strlen(o) - 1] == '0') o[strlen(o) - 1] = 0;
  if (o[strlen(o) - 1] == '.') o[strlen(o) - 1] = 0;
  return o;
}
static char g_cmds[24][1100];
static int g_ncmd;                                           /* clicks act after luna finished with the event */
static void post(const char *c) {
  if (g_ncmd < 24) snprintf(g_cmds[g_ncmd++], sizeof g_cmds[0], "%s", c);
  redraw();
}
static void on_cmd(LunaElement *e) {
  if (e && e->id[0]) post(e->id);
}
static double g_toast_end;
static void toast(const char *s) {
  Buf o = {0};
  buf_str(&o, "<div class=\"tt\">");
  hesc(&o, s);
  buf_str(&o, "</div>");
  html(E_TOAST, o.p);
  free(o.p);
  show(E_TOAST, 1);
  g_toast_end = luna_platform_time() + 3.6;
  redraw();
}
static Obj *active(void) {
  return obj_get(sc, sc->active);
}
static Data *edited(void) {                                  /* the mesh in edit or sculpt mode */
  Obj *o = g_mode ? active() : NULL;
  Data *d = o ? data_get(sc, o->data) : NULL;
  return d && d->kind == D_MESH ? d : NULL;
}
static int comp_get(V3 v, int k, double *o) {
  *o = k == 0 ? v.x : k == 1 ? v.y : v.z;
  return 1;
}
static double cmp(V3 v, int k) {
  double r;
  comp_get(v, k, &r);
  return r;
}
static V3 col3(const Mat *m, int k) {
  return v3(m->m[0][k], m->m[1][k], m->m[2][k]);
}
static unsigned g_gen;
static void mesh_new_gen(PMesh *m) {
  m->gen = 0x80000000u | ++g_gen;
}
static void update(void) {
  sc->gen = 0x80000000u | ++g_gen;
  scene_update(sc);
  redraw();
}

/* ── the view ──────────────────────────────────────────────────────── */
typedef struct { V3 t, x, y, z; double h; } Cam;             /* target, right, up, towards the eye, height of the view at the target */
static Cam C = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, 7 }, C0, C1;
static double g_turn = -1;
static int g_persp = 1, g_cam;                               /* g_cam: through the camera of the scene */
#define PERSP_D (C.h * 1.35)
static struct { V3 e, x, y, z; double tx, ty, ox, oy, n, f; int ortho; Box fr; } W;      /* what is seen, whichever way; fr: the frame of the camera */
static Cam cam_look(V3 z, V3 up) {
  Cam c = C;
  c.z = vnorm(z);
  c.x = vcross(up, c.z);
  c.x = vlen(c.x) < 1e-6 ? v3(1, 0, 0) : vnorm(c.x);
  c.y = vcross(c.z, c.x);
  return c;
}
static void cam_go(Cam c) {
  C0 = C, C1 = c;
  g_cam = 0;
  g_turn = *g_shot || vdot(C.z, c.z) < -.9 ? 0 : g_now;
  if (!g_turn) C = c, g_turn = -1;
  redraw();
}
static void cam_step(void) {
  double t;
  if (g_turn < 0) return;
  t = CLAMP((g_now - g_turn) / .22, 0, 1);
  t = t * t * (3 - 2 * t);
  C.t = vmix(C0.t, C1.t, t), C.h = C0.h * pow(C1.h / C0.h, t);
  C.z = vnorm(vmix(C0.z, C1.z, t)), C.x = vmix(C0.x, C1.x, t);
  C.y = vnorm(vcross(C.z, C.x)), C.x = vcross(C.y, C.z);
  if (t >= 1) C = C1, g_turn = -1;
  redraw();
}
static void view_set(void) {
  double a = g_view.w / fmax(g_view.h, 1);
  const Obj *o = obj_get(sc, sc->camera);
  const Data *d = o ? data_get(sc, o->data) : NULL;
  if (g_cam && (!d || d->kind != D_CAMERA)) g_cam = 0;
  if (g_cam) {
    View v;
    double ra = (double)sc->set.w / sc->set.h, k = .9, w, h;
    view_camera(sc, o, sc->set.w, sc->set.h, &v);
    W.e = col3(&v.eye, 3), W.x = col3(&v.eye, 0), W.y = col3(&v.eye, 1), W.z = col3(&v.eye, 2);
    if (a > ra) W.ty = v.ty / k, W.tx = W.ty * a;
    else W.tx = v.tx / k, W.ty = W.tx / a;
    W.ox = v.ox, W.oy = v.oy, W.ortho = v.ortho, W.n = fmax(v.near_, 1e-4), W.f = fmin(v.far_, W.n * 1e5);
    w = g_view.w * v.tx / W.tx, h = g_view.h * v.ty / W.ty;
    W.fr = (Box) { (float)(g_view.x + (g_view.w - w) / 2), (float)(g_view.y + (g_view.h - h) / 2), (float)w, (float)h };
    return;
  }
  W.x = C.x, W.y = C.y, W.z = C.z, W.ox = W.oy = 0;
  W.ortho = !g_persp;
  W.ty = g_persp ? C.h / 2 / PERSP_D : C.h / 2, W.tx = W.ty * a;
  W.e = vmad(C.t, C.z, g_persp ? PERSP_D : C.h * 50);
  W.n = g_persp ? C.h * .004 : 0, W.f = C.h * (g_persp ? 400 : 100);
}
static int proj(V3 p, V2 *s, double *dep) {
  V3 q = vsub(p, W.e);
  double a = vdot(q, W.x), b = vdot(q, W.y), d = -vdot(q, W.z);
  if (!W.ortho) {
    if (d < W.n) return 0;
    a /= d, b /= d;
  }
  s->x = g_view.x + g_view.w * (.5 + (a - W.ox) / W.tx / 2);
  s->y = g_view.y + g_view.h * (.5 - (b - W.oy) / W.ty / 2);
  if (dep) *dep = d;
  return 1;
}
static double wpp(V3 p) {                                    /* the length of a pixel at p */
  return W.ty * 2 / fmax(g_view.h, 1) * (W.ortho ? 1 : fmax(-vdot(vsub(p, W.e), W.z), W.n));
}
static void ray_at(double x, double y, V3 *o, V3 *d) {
  double u = ((x - g_view.x) / fmax(g_view.w, 1) * 2 - 1) * W.tx + W.ox, v = (1 - (y - g_view.y) / fmax(g_view.h, 1) * 2) * W.ty + W.oy;
  if (W.ortho) *o = vmad(vmad(W.e, W.x, u), W.y, v), *d = vmul(W.z, -1);
  else *o = W.e, *d = vnorm(vsub(vadd(vmul(W.x, u), vmul(W.y, v)), W.z));
}
static int ray_plane(double x, double y, V3 at, V3 n, V3 *out) {
  V3 o, d;
  double k;
  ray_at(x, y, &o, &d);
  if (fabs(vdot(d, n)) < 1e-6) return 0;
  k = vdot(vsub(at, o), n) / vdot(d, n);
  if (k < 0) return 0;
  *out = vmad(o, d, k);
  return 1;
}
static double axis_param(double x, double y, V3 at, V3 ax) {  /* the place on a line that is nearest to the pointer */
  V3 o, d, w;
  double b, k;
  ray_at(x, y, &o, &d);
  w = vsub(at, o), b = vdot(ax, d), k = 1 - b * b;
  return k < 1e-6 ? 0 : (b * vdot(d, w) - vdot(ax, w)) / k;
}
static void matrix(float m[16]) {
  V3 r[3];
  double a[4][4] = {{0}};
  r[0] = W.x, r[1] = W.y, r[2] = W.z;
  FOR(i, 3) {                                                /* clip x, y: (r.q - o d) / t; z: A d + B */
    V3 v = r[i];
    double s = 1, c = 0;
    if (i < 2) {
      s = 1 / (i ? W.ty : W.tx);
      if (!W.ortho) v = vmad(v, W.z, i ? W.oy : W.ox);
      else c = -(i ? W.oy : W.ox) * s;
    }
    else if (W.ortho) s = -2 / (W.f - W.n), c = -(W.f + W.n) / (W.f - W.n);
    else s = -(W.f + W.n) / (W.f - W.n), c = -2 * W.f * W.n / (W.f - W.n);
    a[i][0] = v.x * s, a[i][1] = v.y * s, a[i][2] = v.z * s, a[i][3] = c - vdot(v, W.e) * s;
  }
  if (W.ortho) a[3][3] = 1;
  else a[3][0] = -W.z.x, a[3][1] = -W.z.y, a[3][2] = -W.z.z, a[3][3] = vdot(W.z, W.e);
  FOR(i, 4) FOR(k, 4) m[k * 4 + i] = (float)a[i][k];
}
static int sel_under(const Obj *o) {                         /* selected itself, or with what it hangs on */
  for (int k = 0; o && k < 100; k++, o = obj_get(sc, o->parent)) if (o->sel) return 1;
  return 0;
}
static int bounds(V3 *lo, V3 *hi, int sel) {
  int any = 0;
  *lo = v3(1e300, 1e300, 1e300), *hi = vmul(*lo, -1);
  if (sel && g_mode && edited()) {
    const PMesh *m = edited()->m;
    const Obj *o = active();
    FOR(i, m->nv) if (m->vf[i] & SEL) MORE(mat_pt(&o->world, m->v[i]));
    if (any) return 1;
  }
  FOR(i, sc->no) {
    const Obj *o = &sc->o[i];
    V3 a, b;
    if (!obj_shown(sc, o, 0) || (sel && !sel_under(o))) continue;
    if (!o->ev || !o->ev->nv || !pm_bounds(o->ev, &a, &b)) {
      if (sel && o->data) MORE(vadd(col3(&o->world, 3), v3(.5, .5, .5))), MORE(vadd(col3(&o->world, 3), v3(-.5, -.5, -.5)));
      continue;
    }
    FOR(k, 8) MORE(mat_pt(&o->world, v3(k & 1 ? b.x : a.x, k & 2 ? b.y : a.y, k & 4 ? b.z : a.z)));
  }
  return any;
}
static Cam cam_fit(Cam c, int sel) {
  V3 lo, hi;
  double lx = 1e300, hx = -1e300, ly = 1e300, hy = -1e300, asp = g_view.w / fmax(g_view.h, 1);
  if (!bounds(&lo, &hi, sel)) {
    const Obj *o = active();
    if (sel && o && o->sel) {
      c.t = col3(&o->world, 3), c.h = 3;
      return c;
    }
    c.t = v3(0, 0, 0), c.h = 7;
    return c;
  }
  if (vdist(lo, hi) < 1e-9) lo = vadd(lo, v3(-.5, -.5, -.5)), hi = vadd(hi, v3(.5, .5, .5));
  FOR(i, 8) {
    V3 p = v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z);
    lx = fmin(lx, vdot(p, c.x)), hx = fmax(hx, vdot(p, c.x)), ly = fmin(ly, vdot(p, c.y)), hy = fmax(hy, vdot(p, c.y));
  }
  c.t = vmix(lo, hi, .5);
  c.h = CLAMP(fmax(hy - ly, (hx - lx) / asp) * 1.45, .01, 1e5);
  return c;
}
static void cam_free(void) {                                 /* leave the camera, but stay where it is */
  if (!g_cam) return;
  g_cam = 0, g_persp = !W.ortho;
  C.x = W.x, C.y = W.y, C.z = W.z;
  C.h = W.ortho ? W.ty * 2 : fmax(vlen(vsub(W.e, C.t)), .1) / 1.35;
  C.t = vmad(W.e, W.z, -PERSP_D);
  touch();
}
static void cam_zoom(double k, double x, double y) {
  double w, h = CLAMP(C.h * k, .002, 1e5), dx, dy;
  cam_free();
  w = C.h / fmax(g_view.h, 1), dx = (x - g_view.x - g_view.w / 2) * w, dy = -(y - g_view.y - g_view.h / 2) * w;
  h = CLAMP(C.h * k, .002, 1e5), k = h / C.h;
  C.t = vmad(vmad(C.t, C.x, dx * (1 - k)), C.y, dy * (1 - k));
  C.h = h, g_turn = -1;
  redraw();
}
static void cam_pan(double dx, double dy) {
  double w;
  cam_free();
  w = C.h / fmax(g_view.h, 1);
  C.t = vmad(vmad(C.t, C.x, -dx * w), C.y, dy * w);
  g_turn = -1;
  redraw();
}
static void cam_orbit(double dx, double dy) {
  Mat m = mat_rot(v3(0, 0, 0), v3(0, 0, 1), -dx * .45), t;
  Cam c;
  cam_free();
  c = C;
  c.x = mat_dir(&m, c.x), c.y = mat_dir(&m, c.y), c.z = mat_dir(&m, c.z);
  t = mat_rot(v3(0, 0, 0), c.x, -dy * .45);
  c.y = mat_dir(&t, c.y), c.z = mat_dir(&t, c.z);
  c.z = vnorm(c.z), c.x = vnorm(vcross(c.y, c.z)), c.y = vcross(c.z, c.x);
  C = c, g_turn = -1;
  redraw();
}
static View view_now(void) {                                 /* for the renderer */
  View v;
  memset(&v, 0, sizeof v);
  if (g_cam) view_camera(sc, obj_get(sc, sc->camera), sc->set.w, sc->set.h, &v);
  FOR(r, 3) v.eye.m[r][0] = cmp(W.x, r), v.eye.m[r][1] = cmp(W.y, r), v.eye.m[r][2] = cmp(W.z, r), v.eye.m[r][3] = cmp(W.e, r);
  v.tx = W.tx, v.ty = W.ty, v.ox = W.ox, v.oy = W.oy, v.ortho = W.ortho, v.near_ = fmax(W.n, 1e-4), v.far_ = 1e6;
  return v;
}

/* ── OpenGL: flat things in the window ─────────────────────────────── */
typedef struct {
  float x, y, u, v;
  unsigned char c[4];
  float m;                                                   /* 0 solid, 1 line (u: distance, v: half width), 2 picture, 3 letters */
} Vtx;
static Vtx *g_v;
static int g_nv, g_cv, g_fw, g_fh, g_ures, g_utex;
static unsigned g_prog, g_vao, g_vbo, g_ttex, g_curtex;
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_DEPTH_TEST
#define GL_DEPTH_TEST 0x0B71
#endif
static struct {
  void (*GenRenderbuffers)(int, unsigned *);
  void (*BindRenderbuffer)(unsigned, unsigned);
  void (*RenderbufferStorageMultisample)(unsigned, int, unsigned, int, int);
  void (*FramebufferRenderbuffer)(unsigned, unsigned, unsigned, unsigned);
  void (*BlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned);
  void (*DepthFunc)(unsigned);
  void (*DepthMask)(unsigned char);
  void (*UniformMatrix4fv)(int, int, unsigned char, const float *);
  void (*GetIntegerv)(unsigned, int *);
  void (*DeleteVertexArrays)(int, const unsigned *);
  int ok;
} G;
static unsigned g_mprog, g_lprog, g_ms, g_rs, g_rbc, g_rbd, g_rtex, g_dvao, g_dvbo, g_lvao, g_lvbo;
static int g_rw, g_rh, g_um[8], g_ul[4];
static void flush(void) {
  if (!g_nv) return;
  luna_glUseProgram(g_prog);
  luna_glUniform2f(g_ures, (float)g_fw, (float)g_fh);
  glUniform1i_(g_utex, 0);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_curtex ? g_curtex : g_ttex);
  luna_glBindVertexArray(g_vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Vtx) * g_nv, g_v, GL_STREAM_DRAW);
  luna_p_glEnable(GL_BLEND);
  luna_p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nv);
  luna_glBindVertexArray(0);
  g_nv = 0;
}
static Vtx *vtx(int n) {
  if (g_nv + n > g_cv) g_v = xrealloc(g_v, sizeof *g_v * (size_t)(g_cv = (g_nv + n) * 2));
  g_nv += n;
  return g_v + g_nv - n;
}
#define RGBA(c, a) { (unsigned char)((c) >> 16), (unsigned char)((c) >> 8), (unsigned char)(c), (unsigned char)((a) * 255 + .5f) }
static void tri2(V2 a, V2 b, V2 c, uint32_t col, float al) {
  Vtx *v = vtx(3);
  V2 p[3];
  int i;
  p[0] = a, p[1] = b, p[2] = c;
  for (i = 0; i < 3; i++) v[i] = (Vtx) { (float)p[i].x * g_px, (float)p[i].y * g_px, 0, 0, RGBA(col, al), 0 };
}
static void rect(double x, double y, double w, double h, uint32_t c, float a) {
  tri2(v2(x, y), v2(x + w, y), v2(x + w, y + h), c, a);
  tri2(v2(x, y), v2(x + w, y + h), v2(x, y + h), c, a);
}
static void ln(V2 a, V2 b, double w, uint32_t c, float al) { /* logical coordinates; antialiased */
  static const int k[6][2] = { {0,-1}, {1,-1}, {1,1}, {0,-1}, {1,1}, {0,1} };
  double dx = (b.x - a.x) * g_px, dy = (b.y - a.y) * g_px, l = hypot(dx, dy), r = w * g_px / 2 + 1;
  Vtx *v;
  int i;
  if (l < 1e-6) return;
  dx /= l, dy /= l;
  v = vtx(6);
  for (i = 0; i < 6; i++) {
    V2 p = k[i][0] ? b : a;
    v[i] = (Vtx) { (float)(p.x * g_px - dy * r * k[i][1]), (float)(p.y * g_px + dx * r * k[i][1]), (float)(r * k[i][1]), (float)(w * g_px / 2), RGBA(c, al), 1 };
  }
}
static void dash(V2 a, V2 b, double w, uint32_t c, float al) {
  double l = hypot(b.x - a.x, b.y - a.y), t;
  if (l > 6000) return;
  for (t = 0; t < l; t += 9) {
    double u = fmin(t + 5, l);
    ln(v2(a.x + (b.x - a.x) * t / l, a.y + (b.y - a.y) * t / l), v2(a.x + (b.x - a.x) * u / l, a.y + (b.y - a.y) * u / l), w, c, al);
  }
}
static void disc(V2 c, double r, uint32_t col, float a) {
  int i, n = 20;
  for (i = 0; i < n; i++) {
    double u = 2 * M_PI * i / n, v = 2 * M_PI * (i + 1) / n;
    V2 p = v2(c.x + r * cos(u), c.y + r * sin(u)), q = v2(c.x + r * cos(v), c.y + r * sin(v));
    tri2(c, p, q, col, a);
    ln(p, q, 1, col, a);
  }
}
static void ring2(V2 c, double r, double w, uint32_t col, float a) {
  int i, n = 28;
  for (i = 0; i < n; i++) ln(v2(c.x + r * cos(2 * M_PI * i / n), c.y + r * sin(2 * M_PI * i / n)), v2(c.x + r * cos(2 * M_PI * (i + 1) / n), c.y + r * sin(2 * M_PI * (i + 1) / n)), w, col, a);
}
#define ATLAS 512
static struct { int cp, x, y, w, h, ox, oy; float adv; } g_gl[220];
static int g_ngl, g_ax, g_ay, g_ah, g_apx;
static int glyph_at(int cp) {
  int i, w, h, ox, oy, x, y;
  float adv;
  unsigned char *b, *q;
  if (g_apx != (int)(12.5f * g_px + .5f)) {
    g_apx = (int)(12.5f * g_px + .5f);
    g_ngl = 0;
  }
  for (i = 0; i < g_ngl; i++) if (g_gl[i].cp == cp) return i;
  b = glyph(cp, (float)g_apx, &w, &h, &ox, &oy, &adv);
  if (g_ax + w + 1 > ATLAS) g_ax = 0, g_ay += g_ah + 1, g_ah = 0;
  if (!g_ngl || g_ngl == COUNT(g_gl) || g_ay + h + 1 > ATLAS) {
    flush();
    g_ngl = g_ax = g_ay = g_ah = 0;
  }
  q = xalloc((size_t)((w + 1) * (h + 1) * 4));
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) q[(y * (w + 1) + x) * 4 + 3] = b[y * w + x];
  luna_p_glBindTexture(GL_TEXTURE_2D, g_ttex);
  if (w < ATLAS && h < ATLAS) luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, g_ax, g_ay, w + 1, h + 1, GL_RGBA, GL_UNSIGNED_BYTE, q);
  free(q);
  free(b);
  i = g_ngl++;
  g_gl[i].cp = cp, g_gl[i].x = g_ax, g_gl[i].y = g_ay, g_gl[i].w = w, g_gl[i].h = h, g_gl[i].ox = ox, g_gl[i].oy = oy, g_gl[i].adv = adv;
  g_ax += w + 1;
  g_ah = MAX(g_ah, h);
  return i;
}
static double text_w(const char *s) {
  double w = 0;
  int c;
  while ((c = u8_get(&s))) w += g_gl[glyph_at(c)].adv;
  return w / g_px;
}
static void text2(double x, double y, const char *s, uint32_t col, int mid) {      /* y: the middle of the line */
  static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  int c, i;
  if (mid) x -= text_w(s) / 2;
  x = floor(x * g_px), y = floor(y * g_px + g_apx * .36);
  while ((c = u8_get(&s))) {
    int g = glyph_at(c);
    Vtx *v = vtx(6);
    for (i = 0; i < 6; i++) v[i] = (Vtx) { (float)(x + g_gl[g].ox + g_gl[g].w * k[i][0]), (float)(y + g_gl[g].oy + g_gl[g].h * k[i][1]), (float)(g_gl[g].x + g_gl[g].w * k[i][0]) / ATLAS, (float)(g_gl[g].y + g_gl[g].h * k[i][1]) / ATLAS, RGBA(col, 1), 3 };
    x += g_gl[g].adv;
  }
}

/* ── OpenGL: solids ────────────────────────────────────────────────── */
static unsigned tex_new(int w, int h, int fmt) {
  unsigned t;
  luna_p_glGenTextures(1, &t);
  luna_p_glBindTexture(GL_TEXTURE_2D, t);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  return t;
}
static void attr(int i, int n, int type, int stride, size_t at) {
  luna_glEnableVertexAttribArray((unsigned)i);
  luna_glVertexAttribPointer((unsigned)i, n, (unsigned)type, type == GL_UNSIGNED_BYTE, stride, (void *)at);
}
typedef struct { float p[3], n[3]; unsigned char c[4], m[4]; } Mv;      /* a corner of a surface; m: metallic, rough, glow */
typedef struct { float p[3], q[3], k[2]; unsigned char c[4]; } Lv;      /* a line: both ends, which one, side times half the width */
static void vao_mesh(unsigned *vao, unsigned *vbo) {
  luna_glGenVertexArrays(1, vao);
  luna_glGenBuffers(1, vbo);
  luna_glBindVertexArray(*vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, *vbo);
  attr(0, 3, GL_FLOAT, sizeof(Mv), 0);
  attr(1, 3, GL_FLOAT, sizeof(Mv), 12);
  attr(2, 4, GL_UNSIGNED_BYTE, sizeof(Mv), 24);
  attr(3, 4, GL_UNSIGNED_BYTE, sizeof(Mv), 28);
}
static void vao_line(unsigned *vao, unsigned *vbo) {
  luna_glGenVertexArrays(1, vao);
  luna_glGenBuffers(1, vbo);
  luna_glBindVertexArray(*vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, *vbo);
  attr(0, 3, GL_FLOAT, sizeof(Lv), 0);
  attr(1, 3, GL_FLOAT, sizeof(Lv), 12);
  attr(2, 2, GL_FLOAT, sizeof(Lv), 24);
  attr(3, 4, GL_UNSIGNED_BYTE, sizeof(Lv), 32);
}
static void gl_setup(void) {
  LunaGetProcFn get = luna_platform_get_proc();
  static const char *const um[8] = { "uM", "uX", "uY", "uZ", "uU", "uBias", "", "" }, *const ul[4] = { "uM", "uV", "uBias", "" };
  int i;
#define GET(n) *(void **)(void *)&G.n = (void *)get("gl" #n)
  GET(GenRenderbuffers), GET(BindRenderbuffer), GET(RenderbufferStorageMultisample), GET(FramebufferRenderbuffer), GET(BlitFramebuffer);
  GET(DepthFunc), GET(DepthMask), GET(UniformMatrix4fv), GET(GetIntegerv), GET(DeleteVertexArrays);
#ifdef _WIN32
  if (!G.DepthFunc || !G.DepthMask || !G.GetIntegerv) {      /* old ones may live in the library only */
    HMODULE m = GetModuleHandleA("opengl32.dll");
    *(void **)(void *)&G.DepthFunc = (void *)GetProcAddress(m, "glDepthFunc");
    *(void **)(void *)&G.DepthMask = (void *)GetProcAddress(m, "glDepthMask");
    *(void **)(void *)&G.GetIntegerv = (void *)GetProcAddress(m, "glGetIntegerv");
  }
#endif
  G.ok = G.GenRenderbuffers && G.BindRenderbuffer && G.RenderbufferStorageMultisample && G.FramebufferRenderbuffer && G.BlitFramebuffer && G.DepthFunc && G.DepthMask && G.UniformMatrix4fv && G.GetIntegerv && glGenFramebuffers_ && glBindFramebuffer_;
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in float m; uniform vec2 uRes; out vec2 vt; out vec4 vc; out float vm;\n"
             "void main(){ vt = t; vc = c; vm = m; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec2 vt; in vec4 vc; in float vm; uniform sampler2D uTex; out vec4 o;\n"
             "void main(){ vec4 t = texture(uTex, vt); o = vm < 0.5 ? vc : vm < 1.5 ? vec4(vc.rgb, vc.a * clamp(vt.y - abs(vt.x) + 0.5, 0.0, 1.0)) : vm < 2.5 ? vec4(t.rgb, 1.0) : vec4(vc.rgb, vc.a * t.a); }\n", "b3d");
  g_mprog = create_shader_program(
              "layout(location=0) in vec3 p; layout(location=1) in vec3 n; layout(location=2) in vec4 c; layout(location=3) in vec4 m; uniform mat4 uM; uniform float uBias; out vec3 vn; out vec4 vc, vm;\n"
              "void main(){ vn = n; vc = c; vm = m; gl_Position = uM * vec4(p, 1.0); gl_Position.z -= uBias * gl_Position.w; }\n",
              "in vec3 vn; in vec4 vc, vm; uniform vec4 uX, uY, uZ, uU; out vec4 o;\n"
              "void main(){ if (uX.w > 0.5 && uX.w < 1.5) { o = vc; return; } vec3 n = normalize(vec3(dot(vn, uX.xyz), dot(vn, uY.xyz), dot(vn, uZ.xyz))); if (n.z < -0.15) n = -n; float a = vc.a * uY.w;\n"
              " if (uX.w < 0.5) { float l = 0.40 + 0.46 * max(dot(n, normalize(vec3(-0.35, 0.7, 1.0))), 0.0) + 0.20 * max(n.z, 0.0); o = vec4(vc.rgb * l + vec3(0.10) * pow(max(dot(n, normalize(vec3(-0.25, 0.42, 1.0))), 0.0), 40.0), a); return; }\n"
              " if (vm.z > 0.5) { o = vec4(vc.rgb, a); return; } vec3 b = pow(vc.rgb, vec3(2.2)); float me = vm.x, r = vm.y, up = dot(n, uU.xyz);\n"
              " vec3 k = normalize(uU.xyz * 0.75 + vec3(-0.55, 0.1, 0.65)); float d = max(dot(n, k), 0.0) * 0.62 + 0.30 + 0.14 * up + 0.10 * max(n.z, 0.0);\n"
              " vec3 e = reflect(vec3(0.0, 0.0, -1.0), n); float eu = dot(e, uU.xyz), w = 0.06 + r * 0.9, sky = mix(0.16, 0.95, smoothstep(-w, w, eu)) + pow(max(dot(e, k), 0.0), mix(260.0, 5.0, sqrt(r))) * mix(5.0, 0.25, sqrt(r));\n"
              " vec3 f0 = mix(vec3(0.04), b, me); vec3 f = f0 + (max(vec3(1.0 - r), f0) - f0) * pow(1.0 - max(n.z, 0.0), 5.0);\n"
              " o = vec4(pow(b * (1.0 - me) * d + f * sky, vec3(1.0 / 2.2)), a); }\n", "b3d-solid");
  g_lprog = create_shader_program(
              "layout(location=0) in vec3 p; layout(location=1) in vec3 q; layout(location=2) in vec2 k; layout(location=3) in vec4 c; uniform mat4 uM; uniform vec2 uV; uniform float uBias; out vec4 vc;\n"
              "void main(){ vc = c; vec4 a = uM * vec4(p, 1.0), b = uM * vec4(q, 1.0); if (a.w < 0.02) a = mix(b, a, (b.w - 0.02) / (b.w - a.w)); else if (b.w < 0.02) b = mix(a, b, (a.w - 0.02) / (a.w - b.w));\n"
              " vec2 d = (b.xy / b.w - a.xy / a.w) * uV; d = length(d) > 0.0001 ? normalize(d) : vec2(1.0, 0.0); vec4 r = k.x < 0.5 ? a : b;\n"
              " r.xy += (vec2(-d.y, d.x) * k.y + d * (k.x * 2.0 - 1.0) * abs(k.y) * 0.6) / uV * r.w; r.z -= uBias * r.w; gl_Position = r; }\n",
              "in vec4 vc; out vec4 o; void main(){ o = vc; }\n", "b3d-line");
  g_ures = luna_glGetUniformLocation(g_prog, "uRes");
  g_utex = luna_glGetUniformLocation(g_prog, "uTex");
  for (i = 0; i < 6; i++) g_um[i] = luna_glGetUniformLocation(g_mprog, um[i]);
  for (i = 0; i < 3; i++) g_ul[i] = luna_glGetUniformLocation(g_lprog, ul[i]);
  luna_glGenVertexArrays(1, &g_vao);
  luna_glGenBuffers(1, &g_vbo);
  luna_glBindVertexArray(g_vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  attr(0, 2, GL_FLOAT, sizeof(Vtx), 0);
  attr(1, 2, GL_FLOAT, sizeof(Vtx), 8);
  attr(2, 4, GL_UNSIGNED_BYTE, sizeof(Vtx), 16);
  attr(3, 1, GL_FLOAT, sizeof(Vtx), 20);
  vao_mesh(&g_dvao, &g_dvbo);
  vao_line(&g_lvao, &g_lvbo);
  luna_glBindVertexArray(0);
  g_ttex = tex_new(ATLAS, ATLAS, GL_RGBA);
  luna_invalidate_gl_state();
}
static void target_size(int w, int h) {                      /* the picture of the solids: four samples and a depth buffer */
  int n = 4, most = 0;
  if (w == g_rw && h == g_rh) return;
  g_rw = w, g_rh = h;
  if (!g_ms) {
    glGenFramebuffers_(1, &g_ms);
    glGenFramebuffers_(1, &g_rs);
    G.GenRenderbuffers(1, &g_rbc);
    G.GenRenderbuffers(1, &g_rbd);
  }
  if (g_rtex) luna_p_glDeleteTextures(1, &g_rtex);
  g_rtex = tex_new(w, h, 0x8058);
  glBindFramebuffer_(0x8D40, g_rs);
  glFramebufferTexture2D_(0x8D40, 0x8CE0, GL_TEXTURE_2D, g_rtex, 0);
  G.GetIntegerv(0x8D57, &most);
  n = MIN(n, most);
  for (;;) {
    G.BindRenderbuffer(0x8D41, g_rbc);
    G.RenderbufferStorageMultisample(0x8D41, n, 0x8058, w, h);
    G.BindRenderbuffer(0x8D41, g_rbd);
    G.RenderbufferStorageMultisample(0x8D41, n, 0x81A6, w, h);
    glBindFramebuffer_(0x8D40, g_ms);
    G.FramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, g_rbc);
    G.FramebufferRenderbuffer(0x8D40, 0x8D00, 0x8D41, g_rbd);
    if (!n || !glCheckFramebufferStatus_ || glCheckFramebufferStatus_(0x8D40) == 0x8CD5) break;
    n = 0;
  }
}
static Lv *g_lb;
static int g_nlb, g_clb;
static void seg3(V3 a, V3 b, double w, uint32_t c, float al) {
  static const int k[6][2] = { {0,-1}, {1,-1}, {1,1}, {0,-1}, {1,1}, {0,1} };
  int i;
  if (g_nlb + 6 > g_clb) g_lb = xrealloc(g_lb, sizeof *g_lb * (size_t)(g_clb = g_clb * 2 + 600));
  for (i = 0; i < 6; i++) g_lb[g_nlb++] = (Lv) { { (float)a.x, (float)a.y, (float)a.z }, { (float)b.x, (float)b.y, (float)b.z }, { (float)k[i][0], (float)(k[i][1] * w * g_px / 2) }, RGBA(c, al) };
}
static void mvp(float m[16], const Mat *w) {
  float v[16];
  matrix(v);
  if (!w) memcpy(m, v, sizeof v);
  else FOR(i, 4) FOR(k, 4) m[k * 4 + i] = (float)(v[i] * w->m[0][k] + v[4 + i] * w->m[1][k] + v[8 + i] * w->m[2][k] + (k == 3 ? v[12 + i] : 0));
}
static void lines_state(double bias, const Mat *w) {
  float m[16];
  mvp(m, w);
  luna_glUseProgram(g_lprog);
  G.UniformMatrix4fv(g_ul[0], 1, 0, m);
  luna_glUniform2f(g_ul[1], (float)g_rw / 2, (float)g_rh / 2);
  luna_glUniform1f(g_ul[2], (float)bias);
}
static void lines_draw(double bias) {
  if (!g_nlb) return;
  lines_state(bias, NULL);
  luna_glBindVertexArray(g_lvao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_lvbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Lv) * g_nlb, g_lb, GL_STREAM_DRAW);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nlb);
  g_nlb = 0;
}
static void dot3(V3 p, double r, uint32_t c) {               /* a square of 2 r pixels */
  static const int k[6][2] = { {0,-1}, {1,-1}, {1,1}, {0,-1}, {1,1}, {0,1} };
  if (g_nlb + 6 > g_clb) g_lb = xrealloc(g_lb, sizeof *g_lb * (size_t)(g_clb = g_clb * 2 + 600));
  FOR(i, 6) g_lb[g_nlb++] = (Lv) { { (float)p.x, (float)p.y, (float)p.z }, { (float)p.x, (float)p.y, (float)p.z }, { (float)(k[i][0] * 2), (float)(k[i][1] * r * g_px) }, RGBA(c, 1) };
}
static Mv *g_mb;
static int g_nmb, g_cmb;
static void tri3(V3 a, V3 b, V3 c, V3 n, uint32_t col, double al) {
  V3 p[3];
  p[0] = a, p[1] = b, p[2] = c;
  if (g_nmb + 3 > g_cmb) g_mb = xrealloc(g_mb, sizeof *g_mb * (size_t)(g_cmb = g_cmb * 2 + 600));
  FOR(i, 3) g_mb[g_nmb++] = (Mv) { { (float)p[i].x, (float)p[i].y, (float)p[i].z }, { (float)n.x, (float)n.y, (float)n.z }, RGBA(col, al), { 0, 128, 0, 0 } };
}
static void solid_state(const Mat *w, int style, double bias) {      /* style: 0 shaded, 1 flat, 2 with the material */
  float m[16];
  V3 n[3];
  mvp(m, w);
  luna_glUseProgram(g_mprog);
  G.UniformMatrix4fv(g_um[0], 1, 0, m);
  n[0] = w ? vcross(col3(w, 1), col3(w, 2)) : v3(1, 0, 0), n[1] = w ? vcross(col3(w, 2), col3(w, 0)) : v3(0, 1, 0), n[2] = w ? vcross(col3(w, 0), col3(w, 1)) : v3(0, 0, 1);
  if (w && vdot(n[0], col3(w, 0)) < 0) FOR(i, 3) n[i] = vmul(n[i], -1);
  luna_glUniform4f(g_um[1], (float)vdot(n[0], W.x), (float)vdot(n[1], W.x), (float)vdot(n[2], W.x), (float)style);
  luna_glUniform4f(g_um[2], (float)vdot(n[0], W.y), (float)vdot(n[1], W.y), (float)vdot(n[2], W.y), g_xray ? .45f : 1);
  luna_glUniform4f(g_um[3], (float)vdot(n[0], W.z), (float)vdot(n[1], W.z), (float)vdot(n[2], W.z), 0);
  luna_glUniform4f(g_um[4], (float)W.x.z, (float)W.y.z, (float)W.z.z, 0);
  luna_glUniform1f(g_um[5], (float)bias);
}
static void tris_draw(double bias) {
  if (!g_nmb) return;
  solid_state(NULL, 1, bias);
  luna_glBindVertexArray(g_dvao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_dvbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Mv) * g_nmb, g_mb, GL_STREAM_DRAW);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nmb);
  g_nmb = 0;
}
/* what is on the graphics card, by mesh */
typedef struct {
  PMesh *m;
  uint64_t key;
  unsigned vao, vbo, lvao, lvbo;
  int n, no, used, (*ef)[2];                                 /* no: so many are opaque, the others come after them */
  V3 *fn;
} Gm;
static Gm *g_gm;
static int g_ngm;
static uint64_t mats_key(const Data *d, int look) {
  uint64_t h = 1469598103934665603u + (unsigned)look;
  if (d) FOR(i, d->nmat) {
      const Mtl *m = mat_get(sc, d->mat[i]);
      if (!m) continue;
      MIX(&m->id, 4), MIX(m->view, sizeof m->view);
      if (look == ST_MATERIAL) FOR(k, m->nn) {
          MIX(&m->n[k].type, 8), MIX(m->n[k].in, sizeof m->n[k].in), MIX(m->n[k].v, sizeof m->n[k].v), MIX(&m->n[k].nramp, 4), MIX(m->n[k].ramp, sizeof m->n[k].ramp);
        }
    }
  return h;
}
static int srgb8(double c) {
  c = c <= .0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - .055;
  return (int)(CLAMP(c, 0, 1) * 255 + .5);
}
static uint32_t rgb_of(double r, double g, double b);
typedef struct { const PMesh *m; const Obj *o; const Mtl **mt; int (*t)[4]; const float *nr; Mv *v; unsigned char *glass; int nmat, n, look; } Fill;
enum { FILL = 2048 };                                        /* triangles at a time */
static void card_fill(void *p, int part) {
  const Fill *w = p;
  const PMesh *m = w->m;
  for (int i = part * FILL; i < MIN(w->n, (part + 1) * FILL); i++) {
    int f = w->t[i][3], clear = 0;
    const Mtl *mt = w->nmat ? w->mt[CLAMP(m->fm[f], 0, w->nmat - 1)] : NULL;
    if (m->ff[f] & HIDE) {
      w->glass[i] = 2;
      continue;
    }
    FOR(k, 3) {
      int c = w->t[i][k], glow;
      const float *nr = w->nr + c * 3;
      V3 p = m->v[m->c[c]];
      Mv *q = &w->v[i * 3 + k];
      float col[4] = { .8f, .8f, .8f, 1 }, em[3] = {0}, met = 0, ro = .5f;
      *q = (Mv) { { (float)p.x, (float)p.y, (float)p.z }, { nr[0], nr[1], nr[2] }, { 0 }, { 0, 128, 0, 0 } };
      if (mt && w->look == ST_MATERIAL) mat_preview(sc, mt, p, v3(nr[0], nr[1], nr[2]), m->uv ? m->uv[c] : v2(0, 0), col, &met, &ro, em);
      else if (mt) FOR(z, 4) col[z] = (float)mt->view[z];
      else if (w->look != ST_MATERIAL) FOR(z, 3) col[z] = (float)(.8 * w->o->color[z]);
      glow = em[0] + em[1] + em[2] > .05f + .6f * (col[0] + col[1] + col[2]);
      if (glow) FOR(z, 3) col[z] = fminf(em[z], 1);
      FOR(z, 3) q->c[z] = (unsigned char)srgb8(col[z]);
      q->c[3] = (unsigned char)(CLAMP(col[3], 0, 1) * 255);
      clear |= q->c[3] < 250;
      q->m[0] = (unsigned char)(CLAMP(met, 0, 1) * 255), q->m[1] = (unsigned char)(CLAMP(ro, 0, 1) * 255), q->m[2] = glow ? 255 : 0;
    }
    w->glass[i] = (unsigned char)clear;
  }
}
static Gm *on_card(PMesh *m, const Data *d, const Obj *o, int look) {
  Gm *g = NULL;
  uint64_t key = mats_key(d, look) ^ m->gen;
  int (*t)[4], n;
  float *nr;
  Mv *v, *w;
  const Mtl **mt;
  unsigned char *glass;
  if (!d || !d->nmat) key ^= (uint64_t)rgb_of(o->color[0], o->color[1], o->color[2]) << 32;
  FOR(i, g_ngm) if (g_gm[i].m == m) g = &g_gm[i];
  if (!g) {
    g_gm = xrealloc(g_gm, sizeof *g_gm * (size_t)(g_ngm + 1));
    g = &g_gm[g_ngm++];
    memset(g, 0, sizeof *g);
    g->m = pm_ref(m);
    luna_glGenVertexArrays(1, &g->vao), luna_glGenBuffers(1, &g->vbo);
    luna_glBindVertexArray(g->vao), luna_glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    attr(0, 3, GL_FLOAT, sizeof(Mv), 0), attr(1, 3, GL_FLOAT, sizeof(Mv), 12), attr(2, 4, GL_UNSIGNED_BYTE, sizeof(Mv), 24), attr(3, 4, GL_UNSIGNED_BYTE, sizeof(Mv), 28);
    g->key = ~key;
  }
  g->used = g_frames;
  if (g->key == key) return g;
  g->key = key;
  n = pm_tris(m, &t);
  nr = pm_shade(m);
  v = xalloc(sizeof *v * (size_t)(n * 3 + 1));
  g->n = g->no = 0;
  glass = xalloc((size_t)n + 1);
  mt = xalloc(sizeof *mt * (size_t)(d ? d->nmat + 1 : 1));
  if (d) FOR(i, d->nmat) mt[i] = mat_get(sc, d->mat[i]);
  side_by_side(card_fill, &(Fill) { m, o, mt, t, nr, v, glass, d ? d->nmat : 0, n, look }, (n + FILL - 1) / FILL);
  w = xalloc(sizeof *w * (size_t)(n * 3 + 1));
  FOR(pass, 2) {                                             /* what can be seen through comes last */
    FOR(i, n) if (glass[i] == pass) memcpy(w + g->n, v + i * 3, 3 * sizeof *w), g->n += 3;
    if (!pass) g->no = g->n;
  }
  free(v), free(mt), v = w;
  luna_glBindBuffer(GL_ARRAY_BUFFER, g->vbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Mv) * MAX(g->n, 1), v, GL_STATIC_DRAW);
  free(v), free(nr), free(t), free(glass);
  free(g->ef), free(g->fn), g->ef = NULL, g->fn = NULL;
  return g;
}
static void card_edges(Gm *g) {                              /* for outlines: which faces meet in an edge */
  const PMesh *m = g->m;
  if (g->ef) return;
  g->ef = xalloc(sizeof *g->ef * (size_t)(m->ne + 1)), g->fn = xalloc(sizeof(V3) * (size_t)(m->nf + 1));
  FOR(i, m->ne) g->ef[i][0] = g->ef[i][1] = -1;
  if (m->ne <= 200000) {
    int *head = xalloc(sizeof(int) * (size_t)(m->nv + 1)), *next = xalloc(sizeof(int) * (size_t)(m->ne + 1));      /* the edges by their lower end */
    FOR(i, m->nv) head[i] = -1;
    FOR(i, m->ne) {
      int q = MIN(m->e[i].a, m->e[i].b);
      next[i] = head[q], head[q] = i;
    }
    FOR(f, m->nf) {
      int a = m->fo[f], k = m->fo[f + 1] - a;
      g->fn[f] = pm_normal(m, f);
      FOR(i, k) {
        int p = m->c[a + i], q = m->c[a + (i + 1) % k], e = head[MIN(p, q)];
        while (e >= 0 && MAX(m->e[e].a, m->e[e].b) != MAX(p, q)) e = next[e];
        if (e >= 0) g->ef[e][g->ef[e][0] >= 0] = f;
      }
    }
    free(head), free(next);
  }
}
static void card_sweep(void) {
  FOR(i, g_ngm) if (g_gm[i].used < g_frames - 3) {
      luna_glDeleteBuffers(1, &g_gm[i].vbo);
      if (G.DeleteVertexArrays) G.DeleteVertexArrays(1, &g_gm[i].vao);
      pm_free(g_gm[i].m), free(g_gm[i].ef), free(g_gm[i].fn);
      g_gm[i--] = g_gm[--g_ngm];
    }
}
static void draw_outline(Gm *g, const Obj *o, uint32_t c) {      /* the edges between what looks here and what looks away */
  const PMesh *m = g->m;
  Mat inv;
  V3 e, z;
  if (!mat_inv(&o->world, &inv) || m->ne > 200000) return;
  card_edges(g);
  e = mat_pt(&inv, W.e), z = mat_dir(&inv, W.z);
  FOR(i, m->ne) {
    const Ed *q = &m->e[i];
    int a = g->ef[i][0], b = g->ef[i][1];
    V3 d = W.ortho ? z : vsub(e, m->v[q->a]);
    if (a >= 0 && b >= 0 && (vdot(d, g->fn[a]) > 0) == (vdot(d, g->fn[b]) > 0)) continue;
    seg3(mat_pt(&o->world, m->v[q->a]), mat_pt(&o->world, m->v[q->b]), 3, c, 1);
  }
}
static double grid_step(void) {
  double s = pow(10, floor(log10(C.h / 6)));
  return s;
}
static void draw_grid(void) {
  double s = grid_step(), n = 60;
  V3 at = v3(floor(C.t.x / s / 10) * s * 10, floor(C.t.y / s / 10) * s * 10, 0);
  int up = fabs(C.z.z) > .02 || g_persp, ax = !up && fabs(C.z.x) > .98 ? 0 : 1;
  if (!up && fabs(C.z.x) < .98 && fabs(C.z.y) < .98) return;
  for (int i = (int)-n; i <= n; i++) {
    double k = 1 - abs(i) / n, al = (i % 10 ? .16 : .34) * k + .02;
    FOR(a, 2) {
      V3 p = up ? (a ? v3(at.x - n * s, at.y + i * s, 0) : v3(at.x + i * s, at.y - n * s, 0)) : v3(0, 0, 0), q = p;
      if (up) {
        if (a) q.x += 2 * n * s;
        else q.y += 2 * n * s;
      }
      else {                                                 /* from the front or the side: the plane that is seen */
        double u = floor((ax ? C.t.x : C.t.y) / s / 10) * s * 10, z = floor(C.t.z / s / 10) * s * 10;
        double *pu = ax ? &p.x : &p.y, *qu = ax ? &q.x : &q.y;
        if (a) *pu = u - n * s, *qu = u + n * s, p.z = q.z = z + i * s;
        else *pu = *qu = u + i * s, p.z = z - n * s, q.z = z + n * s;
      }
      seg3(p, q, 1, 0x9AA3B0, al);
    }
  }
  {
    double l = C.h * 60;
    FOR(i, 60) {                                             /* in pieces: a single long one loses its depth on some drivers */
      double u = l * pow((i - 30) / 30., 3), v = l * pow((i - 29) / 30., 3);
      seg3(v3(u, 0, 0), v3(v, 0, 0), 1.4, 0xC2454C, .8), seg3(v3(0, u, 0), v3(0, v, 0), 1.4, 0x5F9A2E, .8);
      if (!up) seg3(v3(0, 0, u), v3(0, 0, v), 1.4, 0x3F6FC4, .8);
    }
  }
  lines_draw(-2e-5);
}
static void circle3(V3 c, V3 x, V3 y, double r, double w, uint32_t col, double al) {
  FOR(i, 32) {
    double a = 2 * M_PI * i / 32, b = 2 * M_PI * (i + 1) / 32;
    seg3(vmad(vmad(c, x, r * cos(a)), y, r * sin(a)), vmad(vmad(c, x, r * cos(b)), y, r * sin(b)), w, col, al);
  }
}
static void draw_symbol(const Obj *o, const Data *d, uint32_t c) {      /* lights, cameras and empties */
  V3 p = col3(&o->world, 3), x = vnorm(col3(&o->world, 0)), y = vnorm(col3(&o->world, 1)), z = vnorm(col3(&o->world, 2));
  double u = wpp(p);
  if (!d) {
    FOR(k, 3) seg3(vmad(p, col3(&o->world, k), -.5), vmad(p, col3(&o->world, k), .5), 1.4, c, 1);
    return;
  }
  if (d->kind == D_LIGHT) {
    circle3(p, W.x, W.y, 7 * u, 1.4, c, 1), circle3(p, W.x, W.y, 11 * u, 1, c, .6);
    dot3(p, 2, c);
    if (d->light == L_SUN) FOR(i, 8) {
        V3 q = vadd(vmul(W.x, cos(i * M_PI / 4)), vmul(W.y, sin(i * M_PI / 4)));
        seg3(vmad(p, q, 13 * u), vmad(p, q, 18 * u), 1.4, c, 1);
      }
    if (d->light != L_POINT) seg3(p, vmad(p, z, d->light == L_SPOT ? -2 : -1.5), 1, c, .7);
    if (d->light == L_AREA) {
      double a = d->sizex / 2, b = (d->shape & 1 ? d->sizey : d->sizex) / 2;
      if (d->shape >= 2) FOR(i, 32) seg3(vmad(vmad(p, x, a * cos(i * M_PI / 16)), y, b * sin(i * M_PI / 16)), vmad(vmad(p, x, a * cos((i + 1) * M_PI / 16)), y, b * sin((i + 1) * M_PI / 16)), 1.4, c, 1);
      else FOR(i, 4) {
          static const int k[5][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1}, {-1,-1} };
          seg3(vmad(vmad(p, x, a * k[i][0]), y, b * k[i][1]), vmad(vmad(p, x, a * k[i + 1][0]), y, b * k[i + 1][1]), 1.4, c, 1);
        }
    }
    if (d->light == L_SPOT) {
      double r = 2 * tan(fmin(d->spot, 3) / 2);
      V3 q = vmad(p, z, -2);
      circle3(q, x, y, r, 1.2, c, .8);
      FOR(i, 4) seg3(p, vmad(vmad(q, x, r * cos(i * M_PI / 2)), y, r * sin(i * M_PI / 2)), 1, c, .6);
    }
  }
  if (d->kind == D_CAMERA) {
    View v;
    V3 q[4], up;
    double k = d->ortho ? 1 : .8;
    view_camera(sc, o, sc->set.w, sc->set.h, &v);
    if (d->ortho) k = .8, v.tx /= k, v.ty /= k, v.ox /= k, v.oy /= k;
    else k = .5 / v.tx;
    FOR(i, 4) {
      double a = (i == 0 || i == 3 ? -v.tx : v.tx) + v.ox, b = (i < 2 ? -v.ty : v.ty) + v.oy;
      q[i] = vmad(vmad(vmad(p, x, a * k), y, b * k), z, -k);
    }
    FOR(i, 4) seg3(q[i], q[(i + 1) & 3], 1.4, c, 1), seg3(d->ortho ? vmad(q[i], z, k) : p, q[i], 1.2, c, .9);
    up = vmad(vmix(q[2], q[3], .5), y, .22);
    seg3(vmix(q[3], q[2], .25), up, 1.4, c, 1), seg3(up, vmix(q[3], q[2], .75), 1.4, c, 1);
    if (o->id == sc->camera) tri3(vmix(q[3], q[2], .25), vmix(q[3], q[2], .75), up, z, c, .8);
  }
}
static void draw_cage(const Obj *o, const PMesh *m) {        /* edit mode */
  const Mat *w = &o->world;
  if (g_mode == MD_EDIT) {
    FOR(f, m->nf) if ((m->ff[f] & SEL) && !(m->ff[f] & HIDE)) {
        int a = m->fo[f], n = m->fo[f + 1] - a;
        V3 p0 = mat_pt(w, m->v[m->c[a]]);
        if (n > 4) p0 = mat_pt(w, pm_center(m, f));
        if (n > 4) FOR(k, n) tri3(p0, mat_pt(w, m->v[m->c[a + k]]), mat_pt(w, m->v[m->c[a + (k + 1) % n]]), v3(0, 0, 1), ORANGE, .28);
        else FOR(k, n - 2) tri3(p0, mat_pt(w, m->v[m->c[a + k + 1]]), mat_pt(w, m->v[m->c[a + k + 2]]), v3(0, 0, 1), ORANGE, .28);
      }
    tris_draw(3e-5);
  }
  if (m->ne < 400000) FOR(i, m->ne) {
      const Ed *e = &m->e[i];
      int s = g_mode == MD_EDIT && (e->f & SEL);
      if ((m->vf[e->a] | m->vf[e->b]) & HIDE) continue;
      seg3(mat_pt(w, m->v[e->a]), mat_pt(w, m->v[e->b]), s && g_sm ? 2 : 1.2, s ? ORANGE : e->f & SEAM ? 0xE04848 : e->f & SHARP ? 0x35C5E8 : 0x14171C, g_mode == MD_SCULPT ? .25 : 1);
    }
  lines_draw(6e-5);
  if (g_mode == MD_EDIT && !g_sm) FOR(i, m->nv) if (!(m->vf[i] & HIDE)) dot3(mat_pt(w, m->v[i]), m->vf[i] & SEL ? 2.6 : 2.1, m->vf[i] & SEL ? 0xFFB061 : 0x14171C);
  if (g_mode == MD_EDIT && g_sm == 2 && m->nf < 100000) FOR(f, m->nf) if (!(m->ff[f] & HIDE)) dot3(mat_pt(w, pm_center(m, f)), 1.8, m->ff[f] & SEL ? 0xFFB061 : 0x14171C);
  lines_draw(1e-4);
}
static void scene(void) {
  int w = MAX((int)(g_view.w * g_px + .5f), 1), h = MAX((int)(g_view.h * g_px + .5f), 1), look = g_shade == ST_RENDER ? ST_MATERIAL : g_shade == ST_WIRE ? ST_SOLID : g_shade;
  const Data *ed = edited();
  target_size(w, h);
  glBindFramebuffer_(0x8D40, g_ms);
  luna_p_glViewport(0, 0, w, h);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glEnable(GL_DEPTH_TEST);
  G.DepthFunc(0x0203), G.DepthMask(1);
  luna_p_glClearColor(.225f, .235f, .255f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT | 0x100);
  luna_p_glEnable(GL_BLEND);
  luna_p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  FOR(pass, 2) {
    FOR(i, sc->no) {
      const Obj *o = &sc->o[i];
      const Data *d = data_get(sc, o->data);
      Gm *g;
      int a, b;
      if (!o->ev || !o->ev->nf || !obj_shown(sc, o, 0) || o->display) continue;
      if (g_shade == ST_WIRE && !(ed && o->id == sc->active)) continue;
      g = on_card(o->ev, d, o, look);
      a = pass && !g_xray ? g->no : 0, b = pass ? g->n : g_xray ? 0 : g->no;
      if (a >= b) continue;
      G.DepthMask(!pass);
      solid_state(&o->world, look == ST_MATERIAL ? 2 : 0, 0);
      luna_glBindVertexArray(g->vao);
      luna_p_glDrawArrays(GL_TRIANGLES, a, b - a);
    }
  }
  G.DepthMask(1);
  if (g_overlay && !g_cam) draw_grid();
  FOR(i, sc->no) {
    const Obj *o = &sc->o[i];
    const Data *d = data_get(sc, o->data);
    uint32_t c = o->sel ? o->id == sc->active ? 0xFFB061 : 0xE07B28 : 0x0C0E11;
    if (!obj_shown(sc, o, 0) || (ed && o->id == sc->active)) continue;
    if (!g_overlay && !(o->ev && o->ev->nv)) continue;
    if (!d || d->kind == D_LIGHT || d->kind == D_CAMERA) {
      if (!(g_cam && o->id == sc->camera)) draw_symbol(o, d, o->sel ? c : 0x0C0E11);
      continue;
    }
    if (!o->ev) continue;
    if (o->display == 2) {
      V3 a, b;
      if (pm_bounds(o->ev, &a, &b)) FOR(k, 12) {
          static const char e[12][2] = { {0,1}, {2,3}, {4,5}, {6,7}, {0,2}, {1,3}, {4,6}, {5,7}, {0,4}, {1,5}, {2,6}, {3,7} };
          V3 p[2];
          FOR(z, 2) p[z] = mat_pt(&o->world, v3(e[k][z] & 1 ? b.x : a.x, e[k][z] & 2 ? b.y : a.y, e[k][z] & 4 ? b.z : a.z));
          seg3(p[0], p[1], 1.4, c, 1);
        }
    }
    else if (g_shade == ST_WIRE || o->display == 1) FOR(k, o->ev->ne) seg3(mat_pt(&o->world, o->ev->v[o->ev->e[k].a]), mat_pt(&o->world, o->ev->v[o->ev->e[k].b]), 1.1, c, 1);
    else {
      if (o->ev->nf < o->ev->ne) FOR(k, o->ev->ne) if (o->ev->e[k].f & LOOSE) seg3(mat_pt(&o->world, o->ev->v[o->ev->e[k].a]), mat_pt(&o->world, o->ev->v[o->ev->e[k].b]), 1.6, c, 1);
      if (o->sel && g_overlay && o->ev->nf) draw_outline(on_card(o->ev, d, o, look), o, c);
    }
    if (o->sel && g_overlay) dot3(col3(&o->world, 3), 2.6, c);
  }
  tris_draw(0), lines_draw(3e-5);
  if (ed && (g_mode == MD_EDIT || g_overlay)) draw_cage(active(), ed->m);
  if (g_overlay) {                                           /* the 3D cursor */
    V3 p = V3A(sc->cursor);
    double u = wpp(p);
    circle3(p, W.x, W.y, 8 * u, 1.3, 0xE8E8E8, .8);
    FOR(k, 4) seg3(vmad(p, k & 1 ? W.x : W.y, (k & 2 ? -1 : 1) * 5 * u), vmad(p, k & 1 ? W.x : W.y, (k & 2 ? -1 : 1) * 13 * u), 1.3, 0xD0464C, .9);
    lines_draw(1e-4);
  }
  card_sweep();
  luna_p_glDisable(GL_DEPTH_TEST);
  if (g_rs) {
    glBindFramebuffer_(0x8CA8, g_ms), glBindFramebuffer_(0x8CA9, g_rs);
    G.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  glBindFramebuffer_(0x8D40, 0);
  luna_glBindVertexArray(0);
}
/* ── undo and operations ───────────────────────────────────────────── */
static struct { Scene *s; char label[80]; } U[64];
static int g_nu, g_iu;
static Scene *g_saved;
static void commit(const char *label) {                      /* what is there now becomes a step */
  while (g_nu > g_iu + 1) scene_free(U[--g_nu].s);
  if (g_nu == COUNT(U)) {
    if (g_saved == U[0].s) g_saved = NULL;
    scene_free(U[0].s);
    memmove(U, U + 1, sizeof U[0] * (size_t)--g_nu);
  }
  U[g_nu].s = scene_copy(sc);
  snprintf(U[g_nu].label, sizeof U[0].label, "%s", label);
  g_iu = g_nu++;
  touch();
}
static int changed(void) {
  return g_nu && g_saved != U[g_iu].s;
}
static void render_stop(void);
static void mode_check(void) {
  Data *d;
  if (!g_mode) return;
  d = edited();
  if (!d || !obj_shown(sc, active(), 0)) g_mode = MD_OBJECT;
}
static void scene_to(Scene *s) {
  scene_free(sc);
  sc = s;
  render_stop();
  mode_check();
  update();
  touch();
}
static void undo(int dir) {
  char path[1024];
  if (g_iu + dir < 0 || g_iu + dir >= g_nu) return;
  toast(dir < 0 ? U[g_iu].label : U[g_iu + 1].label);
  g_iu += dir;
  snprintf(path, sizeof path, "%s", sc->path);
  scene_to(scene_copy(U[g_iu].s));
  snprintf(sc->path, sizeof sc->path, "%s", path);
}
static void undo_clear(void) {
  while (g_nu) scene_free(U[--g_nu].s);
  g_iu = 0, g_saved = NULL;
  commit("");
  g_saved = U[0].s;
}
static int op_run(const char *op, char *err, size_t cap, const char *f, va_list ap) {      /* arguments as JSON */
  char t[2000] = "{}";
  J *j;
  int ok;
  if (f) vsnprintf(t, sizeof t, f, ap);
  j = j_parse(t, strlen(t), err, cap);
  if (!j) return 0;
  ok = scene_op(sc, op, j, NULL, err, cap);
  j_free(j);
  return ok;
}
static int act(const char *label, const char *op, const char *f, ...) {      /* one step: do it, note it, or say why not */
  char err[300] = "";
  va_list ap;
  int ok;
  va_start(ap, f);
  ok = op_run(op, err, sizeof err, f, ap);
  va_end(ap);
  mode_check();
  update();
  if (ok) commit(label);
  else toast(*err ? err : _("Could not do that"));
  return ok;
}
static int mesh_do(const char *op, char *err, size_t cap, const char *f, ...) {      /* on the mesh in edit mode */
  Data *d = edited();
  char t[1200], a[1000] = "";
  va_list ap;
  J *j;
  int ok;
  if (!d) return snprintf(err, cap, _("Not in edit mode")), 0;
  va_start(ap, f);
  if (f) vsnprintf(a, sizeof a, f, ap);
  va_end(ap);
  snprintf(t, sizeof t, "{\"mode\":%d%s%s}", g_sm, *a ? "," : "", a);
  if (!(j = j_parse(t, strlen(t), err, cap))) return 0;
  ok = mesh_op(data_own(d), op, j, err, cap);
  j_free(j);
  mesh_new_gen(d->m);
  return ok;
}
#define MESH(label, op, ...) do { char e_[300] = ""; int ok_ = mesh_do(op, e_, sizeof e_, __VA_ARGS__); update(); if (ok_) commit(label); else toast(*e_ ? e_ : "Could not do that"); } while (0)
static int sel_count(void) {
  int n = 0;
  if (edited()) {
    const PMesh *m = edited()->m;
    FOR(i, m->nv) n += m->vf[i] & SEL;
  }
  else FOR(i, sc->no) n += sc->o[i].sel && obj_shown(sc, &sc->o[i], 0);
  return n;
}
static void set_mode(int m) {
  Obj *o = active();
  Data *d = o ? data_get(sc, o->data) : NULL;
  if (m && (!d || d->kind != D_MESH || !obj_shown(sc, o, 0))) {
    toast(d && (d->kind == D_CURVE || d->kind == D_TEXT) ? _("Use “Convert to mesh” first") : _("Select a mesh object"));
    return;
  }
  if (g_mode == MD_SCULPT) commit(_("Sculpt"));
  g_mode = m;
  if (m) FOR(i, sc->no) sc->o[i].sel = sc->o[i].id == sc->active;
  g_tool = 0;
  touch();
}

/* ── tools that follow the pointer until they are confirmed ────────── */
enum { Q_NONE, Q_MOVE, Q_ROT, Q_SCALE, Q_INSET, Q_BEVEL, Q_FATTEN, Q_LOOP, Q_SLIDE, Q_NORMAL, Q_RADIUS, Q_STRENGTH };
static struct {
  int kind, axis, plane, wait, n, made, seg, edge, drag;     /* axis: -1 free, plane: everything but the axis; wait: starts where the pointer comes in; made: something new that is dropped when given up */
  int *id;
  Mat *w0;
  PMesh *m0;
  float *wt;
  V3 pivot, normal;
  double x0, y0, x, y, v, was;
  char num[24], label[60];
} Q;
static void q_free(void) {
  free(Q.id), free(Q.w0), free(Q.wt);
  if (Q.m0) pm_free(Q.m0);
  memset(&Q, 0, sizeof Q);
}
static void q_weights(const PMesh *m, const Mat *w) {        /* proportional editing: how much each vertex follows */
  int n = 0, *s = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  V3 *p = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
  if (!Q.wt) Q.wt = xalloc(sizeof(float) * (size_t)(m->nv + 1));
  FOR(i, m->nv) {
    p[i] = mat_pt(w, m->v[i]);
    if ((m->vf[i] & SEL) && !(m->vf[i] & HIDE)) s[n++] = i;
  }
  FOR(i, m->nv) {
    double b = 1e300;
    Q.wt[i] = 0;
    if (m->vf[i] & HIDE) continue;
    if (m->vf[i] & SEL) {
      Q.wt[i] = 1;
      continue;
    }
    if (g_prop) {
      int st = MAX(1, n / 2000);
      for (int k = 0; k < n; k += st) b = fmin(b, vdist(p[i], p[s[k]]));
      b = 1 - b / g_radius;
      if (b > 0) Q.wt[i] = (float)(b * b * (3 - 2 * b));
    }
  }
  free(s), free(p);
}
static int q_begin(int kind, const char *label) {
  Data *d = edited();
  int n = 0;
  if (Q.kind) return 0;
  if (kind != Q_LOOP && kind < Q_RADIUS && !sel_count()) return toast(_("Nothing is selected")), 0;
  q_free();
  Q.kind = kind, Q.axis = -1, Q.wait = 1, Q.seg = 1, Q.edge = -1;
  snprintf(Q.label, sizeof Q.label, "%s", label);
  if (d) {
    Q.m0 = pm_copy(d->m);
    if (kind <= Q_SCALE) q_weights(d->m, &active()->world);
    FOR(i, d->m->nv) if (d->m->vf[i] & SEL) Q.pivot = vadd(Q.pivot, mat_pt(&active()->world, d->m->v[i])), n++;
  }
  else FOR(i, sc->no) {
      Obj *o = &sc->o[i];
      const Obj *p = obj_get(sc, o->parent);
      int under = 0;
      if (!o->sel || !obj_shown(sc, o, 0)) continue;
      for (int k = 0; p && k < 100; k++, p = obj_get(sc, p->parent)) under |= p->sel;
      if (under) continue;                                   /* its parent takes it along */
      Q.id = xrealloc(Q.id, sizeof(int) * (size_t)(Q.n + 1)), Q.w0 = xrealloc(Q.w0, sizeof(Mat) * (size_t)(Q.n + 1));
      Q.id[Q.n] = o->id, Q.w0[Q.n++] = o->world;
      Q.pivot = vadd(Q.pivot, col3(&o->world, 3)), n++;
    }
  if (n) Q.pivot = vmul(Q.pivot, 1. / n);
  Q.x0 = Q.x = g_mx, Q.y0 = Q.y = g_my;
  if (inside(g_view, g_mx, g_my)) Q.wait = 0;
  touch();
  return 1;
}
static double q_num(double v) {
  char *e;
  double r;
  if (!*Q.num) return v;
  r = strtod(Q.num, &e);
  return r;
}
static void q_apply(void) {                                  /* the state for the pointer as it is now, always from the start */
  char err[300] = "";
  Data *d = edited();
  Mat m = mat_id(), a = mat_id();
  double dx = Q.x - Q.x0, dy = Q.y - Q.y0, u = wpp(Q.pivot);
  int snap = g_mods & LUNA_MOD_CONTROL;
  V3 ax = Q.axis >= 0 ? v3(Q.axis == 0, Q.axis == 1, Q.axis == 2) : W.z;
  V2 c;
  if (Q.kind == Q_RADIUS || Q.kind == Q_STRENGTH) {
    if (Q.kind == Q_RADIUS) g_brad = CLAMP(Q.was + dx, 4, 500);
    else g_bstr = CLAMP(Q.was + dx / 200, .02, 1);
    redraw();
    return;
  }
  if (Q.kind <= Q_SCALE) {
    if (Q.kind == Q_MOVE) {
      V3 t = v3(0, 0, 0), p, q;
      if (Q.axis >= 0 && !Q.plane) t = vmul(ax, q_num(axis_param(Q.x, Q.y, Q.pivot, ax) - axis_param(Q.x0, Q.y0, Q.pivot, ax)));
      else if (ray_plane(Q.x0, Q.y0, Q.pivot, ax, &p) && ray_plane(Q.x, Q.y, Q.pivot, ax, &q)) t = vsub(q, p);
      if (*Q.num && (Q.axis < 0 || Q.plane)) t = vmul(vnorm(t), q_num(0));
      if (snap && !*Q.num) {
        double s = grid_step();
        t = v3(round(t.x / s) * s, round(t.y / s) * s, round(t.z / s) * s);
      }
      m.m[0][3] = t.x, m.m[1][3] = t.y, m.m[2][3] = t.z;
      Q.v = vlen(t);
      Q.normal = t;
    }
    if (Q.kind == Q_ROT) {
      double an = 0;
      if (proj(Q.pivot, &c, NULL)) an = -(atan2(Q.y - c.y, Q.x - c.x) - atan2(Q.y0 - c.y, Q.x0 - c.x)) / DEG;
      while (an - Q.was > 180) an -= 360;
      while (an - Q.was < -180) an += 360;
      Q.was = an;
      if (Q.axis >= 0 && vdot(ax, W.z) < 0) an = -an;
      if (snap) an = round(an / 5) * 5;
      Q.v = an = q_num(an);
      m = mat_rot(Q.pivot, ax, an);
    }
    if (Q.kind == Q_SCALE) {
      double k = 1;
      if (proj(Q.pivot, &c, NULL)) k = hypot(Q.x - c.x, Q.y - c.y) / fmax(hypot(Q.x0 - c.x, Q.y0 - c.y), 8);
      if (snap) k = round(k * 10) / 10;
      Q.v = k = q_num(k);
      FOR(i, 3) if (Q.axis < 0 || (i == Q.axis) != Q.plane) m.m[i][i] = k;
      FOR(i, 3) m.m[i][3] = cmp(Q.pivot, i) * (1 - m.m[i][i]);
    }
    if (d) {
      const Obj *o = active();
      Mat inv, t;
      PMesh *q;
      if (!mat_inv(&o->world, &inv)) return;
      t = mat_mul(&m, &o->world), a = mat_mul(&inv, &t);
      q = data_own(d);
      FOR(i, q->nv) if (Q.wt[i] > 0) q->v[i] = vmix(Q.m0->v[i], mat_pt(&a, Q.m0->v[i]), Q.wt[i]);
      mesh_new_gen(q);
    }
    else FOR(i, Q.n) {
        Obj *o = obj_get(sc, Q.id[i]);
        Mat w = mat_mul(&m, &Q.w0[i]);
        if (!o) continue;
        if (Q.kind == Q_SCALE && Q.axis >= 0) {              /* along its own axes, so that it does not shear */
          V3 p = mat_pt(&m, col3(&Q.w0[i], 3));
          w = Q.w0[i];
          FOR(k, 3) FOR(r, 3) w.m[r][k] *= m.m[k][k];
          FOR(r, 3) w.m[r][3] = cmp(p, r);
        }
        obj_set_world(sc, o, &w);
        scene_update(sc);                                    /* children of what has moved */
      }
  }
  else if (d) {
    int ok = 1;
    pm_free(d->m);
    d->m = pm_copy(Q.m0);
    if (Q.kind == Q_INSET) Q.v = q_num(fmax((hypot(Q.x0 - Q.x, Q.y0 - Q.y)) * u * (dx + dy > 0 || 1 ? 1 : 1), 0)), ok = Q.v <= 0 || mesh_do("inset", err, sizeof err, "\"thickness\":%.9g,\"use_individual\":%d", Q.v, Q.plane);
    if (Q.kind == Q_BEVEL) Q.v = q_num(hypot(dx, dy) * u), ok = Q.v <= 0 || mesh_do("bevel", err, sizeof err, "\"offset\":%.9g,\"segments\":%d,\"affect\":\"%s\"", Q.v, Q.seg, g_sm == 0 && Q.plane ? "VERTICES" : "EDGES");
    if (Q.kind == Q_FATTEN) Q.v = q_num(-dy * u), ok = mesh_do("shrink_fatten", err, sizeof err, "\"value\":%.9g", Q.v);
    if (Q.kind == Q_NORMAL) {
      V2 p0, p1;
      double k = 0;
      if (proj(Q.pivot, &p0, NULL) && proj(vmad(Q.pivot, Q.normal, 1e-3 + u * 50), &p1, NULL)) {
        double lx = p1.x - p0.x, ly = p1.y - p0.y, l = hypot(lx, ly);
        k = l < 6 ? -dy * u : (dx * lx + dy * ly) / l / l * (1e-3 + u * 50);
      }
      if (snap) k = round(k / grid_step()) * grid_step();
      Q.v = q_num(k);
      {
        Mat inv;
        V3 t;
        PMesh *q = data_own(d);
        if (mat_inv(&active()->world, &inv)) {
          t = mat_dir(&inv, vmul(Q.normal, Q.v));
          FOR(i, q->nv) if (q->vf[i] & SEL) q->v[i] = vadd(q->v[i], t);
        }
      }
    }
    if (Q.kind == Q_LOOP && Q.edge >= 0) ok = mesh_do("loopcut", err, sizeof err, "\"edge\":%d,\"cuts\":%d", Q.edge, Q.seg);
    if (Q.kind == Q_SLIDE) Q.v = q_num(CLAMP(dx / 100, -1, 1)), ok = mesh_do("loopcut", err, sizeof err, "\"edge\":%d,\"cuts\":%d,\"slide\":%.6g", Q.edge, Q.seg, Q.v);
    if (!ok && *err) {
      pm_free(d->m);
      d->m = pm_copy(Q.m0);
      toast(err);
    }
    mesh_new_gen(d->m);
  }
  update();
  g_ui |= 2;
}
static void q_cancel(void) {
  Data *d = edited();
  int k = Q.kind, made = Q.made;
  if (!k) return;
  if (k >= Q_RADIUS) {
    if (k == Q_RADIUS) g_brad = Q.was;
    else g_bstr = Q.was;
  }
  else if (d && Q.m0) pm_free(d->m), d->m = pm_ref(Q.m0), mesh_new_gen(d->m = data_own(d));
  else FOR(i, Q.n) if (obj_get(sc, Q.id[i])) obj_set_world(sc, obj_get(sc, Q.id[i]), &Q.w0[i]), scene_update(sc);
  q_free();
  update();
  if (made) commit(_("Add"));                                    /* the new part stays, in its place */
  touch();
}
static void key_objects(int which) {                         /* 1 place, 2 rotation, 4 scale */
  static const char *const p[] = { "location", "rotation_euler", "scale" };
  FOR(i, sc->no) if (sc->o[i].sel) FOR(k, 3) if (which & (1 << k)) FOR(c, 3) {
          double v;
          if (prop_get(sc, O_OBJ, sc->o[i].id, p[k], c, &v)) fc_key(anim_curve(sc, O_OBJ, sc->o[i].id, p[k], c, 1), sc->set.frame, v, -1);
        }
}
static void last_note(const char *cmd, const char *label);
static void q_done(void) {
  int k = Q.kind;
  char label[60], last[160] = "";
  if (!k) return;
  if (k == Q_LOOP) {
    PMesh *m0;
    if (Q.edge < 0) {
      q_cancel();
      return;
    }
    m0 = Q.m0;                                               /* now they can slide */
    Q.kind = Q_SLIDE, Q.x0 = Q.x, Q.y0 = Q.y, *Q.num = 0;
    (void)m0;
    touch();
    return;
  }
  snprintf(label, sizeof label, "%s", Q.label);
  if (k == Q_INSET && Q.v > 0) snprintf(last, sizeof last, "m:inset:{\"thickness\":%.9g,\"depth\":0}", Q.v);
  if (k == Q_BEVEL && Q.v > 0) snprintf(last, sizeof last, "m:bevel:{\"affect\":\"%s\",\"offset\":%.9g,\"segments\":%d}", g_sm == 0 && Q.plane ? "VERTICES" : "EDGES", Q.v, Q.seg);
  if (k <= Q_SCALE && !g_mode && g_autokey) key_objects(1 << (k - Q_MOVE));
  q_free();
  if (k < Q_RADIUS) commit(label);
  if (*last) last_note(last, label);
  touch();
}
static void q_axis(int a, int plane) {
  if (Q.kind > Q_SCALE) return;
  if (Q.axis == a && Q.plane == plane) Q.axis = -1, Q.plane = 0;
  else Q.axis = a, Q.plane = plane;
  q_apply();
}
static void extrude(int each) {                              /* then along the normal, or freely when there is none */
  char err[300] = "";
  Data *d = edited();
  V3 n = v3(0, 0, 0), a;
  const Mat *w = &active()->world;
  int faces = 0;
  if (!d) return;
  FOR(f, d->m->nf) if (d->m->ff[f] & SEL) {
      a = pm_normal(d->m, f);
      n = vadd(n, v3(vdot(a, v3(w->m[0][0], w->m[0][1], w->m[0][2])), vdot(a, v3(w->m[1][0], w->m[1][1], w->m[1][2])), vdot(a, v3(w->m[2][0], w->m[2][1], w->m[2][2]))));
      faces++;
    }
  if (!mesh_do(each ? "extrude_faces" : "extrude", err, sizeof err, "\"value\":[0,0,0]")) {
    toast(*err ? err : _("Cannot extrude"));
    return;
  }
  update();
  if (!q_begin(each ? Q_FATTEN : faces && vlen(n) > 1e-9 ? Q_NORMAL : Q_MOVE, _("Extrude"))) return;
  Q.made = 1, Q.normal = vnorm(n);
}

/* ── picking ───────────────────────────────────────────────────────── */
static double seg_dist(V2 p, V2 a, V2 b, double *t) {
  double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy, k = l > 0 ? CLAMP(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0, 1) : 0;
  if (t) *t = k;
  return hypot(p.x - a.x - dx * k, p.y - a.y - dy * k);
}
static int pick_object(double x, double y) {
  V3 o, d, n;
  double t = 1e300, best = 14;
  int face = 0, id, near_ = 0;
  FOR(i, sc->no) {                                           /* what has no surface: near its symbol */
    const Obj *q = &sc->o[i];
    const Data *k = data_get(sc, q->data);
    V2 s, s2;
    double r = 1e9;
    if (!obj_shown(sc, q, 0) || (g_cam && q->id == sc->camera)) continue;
    if (!k || k->kind == D_LIGHT || k->kind == D_CAMERA) {
      if (proj(col3(&q->world, 3), &s, NULL)) r = hypot(s.x - x, s.y - y);
      if (k && k->kind == D_CAMERA && proj(vmad(col3(&q->world, 3), vnorm(col3(&q->world, 2)), -.5), &s2, NULL)) r = fmin(r, seg_dist(v2(x, y), s, s2, NULL));
    }
    else if (q->ev && !q->ev->nf) FOR(e, MIN(q->ev->ne, 4000)) if (proj(mat_pt(&q->world, q->ev->v[q->ev->e[e].a]), &s, NULL) && proj(mat_pt(&q->world, q->ev->v[q->ev->e[e].b]), &s2, NULL)) r = fmin(r, seg_dist(v2(x, y), s, s2, NULL));
    if (r < best) best = r, near_ = q->id;
  }
  if (near_) return near_;
  ray_at(x, y, &o, &d);
  id = scene_ray(sc, o, d, 1e300, 0, &t, &n, &face);
  return id;
}
static int seen(const Obj *o, const PMesh *m, V3 p, const V3 *v) {      /* is a point of the cage in front? */
  V3 a, d = vsub(p, W.e);
  double l;
  if (g_xray || g_shade == ST_WIRE || m->nf > 60000) return 1;
  (void)v, (void)o;
  if (W.ortho) a = vmad(p, W.z, W.f), d = vmul(W.z, -1), l = W.f;
  else a = W.e, l = vlen(d), d = vmul(d, 1 / fmax(l, 1e-12));
  {
    V3 n;
    double t = 1e300;
    int f = 0, id = scene_ray(sc, a, d, 1e300, o->id, &t, &n, &f);
    return !id || t > l - l * 1e-4 - wpp(p) * 2.5;
  }
}
static int pick_elem(double x, double y, int kind) {         /* the nearest vertex, edge or face of the cage */
  const Obj *o = active();
  const Data *d = edited();
  const PMesh *m = d ? d->m : NULL;
  int best = -1;
  double bd = kind ? 14 : 22;
  V2 *s;
  char *ok;
  struct { int i; double d; } c[24];
  int nc = 0;
  if (!m) return -1;
  s = xalloc(sizeof *s * (size_t)(m->nv + 1)), ok = xalloc((size_t)m->nv + 1);
  FOR(i, m->nv) ok[i] = !(m->vf[i] & HIDE) && proj(mat_pt(&o->world, m->v[i]), &s[i], NULL);
  if (kind == 2) {                                           /* the first one that the pointer meets */
    double bz = 1e300;
    FOR(f, m->nf) {
      int a = m->fo[f], n = m->fo[f + 1] - a, in = 0, all = 1;
      if (m->ff[f] & HIDE) continue;
      FOR(k, n) {
        int i = m->c[a + k], j = m->c[a + (k + 1) % n];
        all &= ok[i];
        if ((s[i].y > y) != (s[j].y > y) && x < (s[j].x - s[i].x) * (y - s[i].y) / (s[j].y - s[i].y) + s[i].x) in = !in;
      }
      if (in && all) {
        V3 ro, rd, c0 = mat_pt(&o->world, pm_center(m, f)), nn = pm_normal(m, f), p1 = mat_pt(&o->world, m->v[m->c[a]]);
        double z, k;
        Mat inv;
        ray_at(x, y, &ro, &rd);
        if (mat_inv(&o->world, &inv)) nn = v3(inv.m[0][0] * nn.x + inv.m[1][0] * nn.y + inv.m[2][0] * nn.z, inv.m[0][1] * nn.x + inv.m[1][1] * nn.y + inv.m[2][1] * nn.z, inv.m[0][2] * nn.x + inv.m[1][2] * nn.y + inv.m[2][2] * nn.z);
        k = vdot(rd, nn);
        (void)p1;
        z = fabs(k) < 1e-12 ? vdist(ro, c0) : vdot(vsub(c0, ro), nn) / k;
        if (z < bz) bz = z, best = f;
      }
    }
  }
  else FOR(i, kind ? m->ne : m->nv) {
      double r;
      int k;
      if (kind ? !ok[m->e[i].a] || !ok[m->e[i].b] : !ok[i]) continue;
      r = kind ? seg_dist(v2(x, y), s[m->e[i].a], s[m->e[i].b], NULL) : hypot(s[i].x - x, s[i].y - y);
      if (r >= bd) continue;
      for (k = nc < 24 ? nc++ : 23; k > 0 && c[k - 1].d > r; k--) c[k] = c[k - 1];
      if (k < 24 && (k < nc)) c[k].i = i, c[k].d = r;
    }
  FOR(k, nc) if (best < 0) {
      V3 p = kind ? vmix(m->v[m->e[c[k].i].a], m->v[m->e[c[k].i].b], .5) : m->v[c[k].i];
      if (kind) {
        double t;
        seg_dist(v2(x, y), s[m->e[c[k].i].a], s[m->e[c[k].i].b], &t);
        p = vmix(m->v[m->e[c[k].i].a], m->v[m->e[c[k].i].b], t);
      }
      if (seen(o, m, mat_pt(&o->world, p), NULL)) best = c[k].i;
    }
  free(s), free(ok);
  return best;
}
static void sel_none(PMesh *m) {
  FOR(i, m->nv) m->vf[i] &= (unsigned char)~SEL;
  FOR(i, m->ne) m->e[i].f &= (unsigned char)~SEL;
  FOR(i, m->nf) m->ff[i] &= (unsigned char)~SEL;
}
static void click_elem(double x, double y, int mods) {
  Data *d = edited();
  PMesh *m;
  int i = pick_elem(x, y, g_sm), add = mods & LUNA_MOD_SHIFT;
  if (i >= 0 && (mods & LUNA_MOD_ALT) && g_sm != 2) {        /* a whole loop */
    int e = pick_elem(x, y, 1);
    char err[200] = "";
    if (e >= 0) {
      if (!add) sel_none(data_own(d)), pm_flush(d->m, 1);
      mesh_do(mods & LUNA_MOD_CONTROL ? "select_ring" : "select_loop", err, sizeof err, "\"edge\":%d", e);
      update(), commit(_("Select"));
      return;
    }
  }
  if (i < 0 && add) return;
  m = data_own(d);
  if (!add) sel_none(m);
  if (i >= 0) {
    if (g_sm == 0) m->vf[i] ^= SEL;
    if (g_sm == 1) m->e[i].f ^= SEL;
    if (g_sm == 2) m->ff[i] ^= SEL;
  }
  pm_flush(m, g_sm);
  mesh_new_gen(m);
  update();
  commit(_("Select"));
}
static void click_object(double x, double y, int mods) {
  int id = pick_object(x, y);
  Obj *o = obj_get(sc, id);
  if (o) {                                                   /* a person is taken as a whole; the second click takes the part */
    const Obj *r = o;
    for (int k = 0; r->parent && obj_get(sc, r->parent) && k < 50; k++) r = obj_get(sc, r->parent);
    if (!r->data && !strncmp(r->name, "Human", 5) && !sel_under(o)) o = obj_get(sc, id = r->id);
  }
  if (!(mods & LUNA_MOD_SHIFT)) FOR(i, sc->no) sc->o[i].sel = 0;
  if (o) {
    if ((mods & LUNA_MOD_SHIFT) && o->sel && sc->active == id) o->sel = 0;
    else o->sel = 1, sc->active = id;
  }
  update();
  commit(_("Select"));
}
static void select_box(Box b, int mods) {
  if (edited()) {
    PMesh *m = data_own(edited());
    const Obj *o = active();
    char *in = xalloc((size_t)m->nv + 1);
    if (!(mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL))) sel_none(m);
#define ON(f) do { if (mods & LUNA_MOD_CONTROL) (f) &= (unsigned char)~SEL; else (f) |= SEL; } while (0)
    FOR(i, m->nv) {
      V2 s;
      V3 p = mat_pt(&o->world, m->v[i]);
      in[i] = !(m->vf[i] & HIDE) && proj(p, &s, NULL) && inside(b, s.x, s.y) && (g_sm == 2 || seen(o, m, p, NULL));
      if (in[i] && !g_sm) ON(m->vf[i]);
    }
    if (g_sm == 1) FOR(i, m->ne) if (in[m->e[i].a] && in[m->e[i].b]) ON(m->e[i].f);
    if (g_sm == 2) FOR(f, m->nf) {
        V3 p = mat_pt(&o->world, pm_center(m, f));
        V2 s;
        if (!(m->ff[f] & HIDE) && proj(p, &s, NULL) && inside(b, s.x, s.y) && seen(o, m, p, NULL)) ON(m->ff[f]);
      }
    pm_flush(m, g_sm);
    mesh_new_gen(m);
    free(in);
  }
  else FOR(i, sc->no) {
      Obj *o = &sc->o[i];
      V2 s;
      int in = 0;
      if (!obj_shown(sc, o, 0)) continue;
      if (o->ev && o->ev->nv) for (int k = 0; k < o->ev->nv && !in; k += 1 + o->ev->nv / 3000) in = proj(mat_pt(&o->world, o->ev->v[k]), &s, NULL) && inside(b, s.x, s.y);
      else in = proj(col3(&o->world, 3), &s, NULL) && inside(b, s.x, s.y);
      if (!(mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL))) o->sel = 0;
      if (in) {
        o->sel = !(mods & LUNA_MOD_CONTROL);
        if (o->sel) sc->active = o->id;
      }
    }
  update();
  commit(_("Box select"));
}

/* ── sculpting ─────────────────────────────────────────────────────── */
static const struct { const char *name; int icon; } brush_def[] = { { "Draw brush", 0xf55b }, { "Clay", 0xf5fd }, { "Inflate", 0xf111 }, { "Smooth", 0xf043 }, { "Grab", 0xf256 }, { "Pinch", 0xf422 }, { "Flatten brush", 0xf068 }, { "Crease", 0xf0e7 } };
enum { B_DRAW, B_CLAY, B_INFLATE, B_SMOOTH, B_GRAB, B_PINCH, B_FLAT, B_CREASE };
static struct { int on, n, *id; float *w; V3 c, last, o0, *p0; double r; int *no, *nl; unsigned nbgen; int nbv; } Sc;
static void sculpt_near(const PMesh *m) {                    /* neighbours of each vertex */
  if (Sc.no && Sc.nbv == m->nv && Sc.nbgen == (unsigned)m->ne) return;
  free(Sc.no), free(Sc.nl);
  Sc.no = xalloc(sizeof(int) * (size_t)(m->nv + 2)), Sc.nl = xalloc(sizeof(int) * (size_t)(2 * m->ne + 1));
  FOR(i, m->ne) Sc.no[m->e[i].a + 1]++, Sc.no[m->e[i].b + 1]++;
  FOR(i, m->nv) Sc.no[i + 1] += Sc.no[i];
  {
    int *p = xalloc(sizeof(int) * (size_t)(m->nv + 1));
    memcpy(p, Sc.no, sizeof(int) * (size_t)m->nv);
    FOR(i, m->ne) Sc.nl[p[m->e[i].a]++] = m->e[i].b, Sc.nl[p[m->e[i].b]++] = m->e[i].a;
    free(p);
  }
  Sc.nbv = m->nv, Sc.nbgen = (unsigned)m->ne;
}
static void sculpt_dab(PMesh *m, V3 c, V3 n, double r, double sgn, V3 pull) {      /* in the space of the mesh */
  double k = g_bstr * sgn;
  V3 *vn = NULL, mid = v3(0, 0, 0), avg = v3(0, 0, 0), *np;
  double sw = 0;
  int cnt = 0, *id = xalloc(sizeof(int) * (size_t)(m->nv + 1));
  FOR(i, m->nv) if (!(m->vf[i] & HIDE) && vdist(m->v[i], c) < r) id[cnt++] = i;
  if (g_brush == B_INFLATE || g_brush == B_FLAT || g_brush == B_CLAY) {
    vn = xalloc(sizeof(V3) * (size_t)(m->nv + 1));
    pm_vnormals(m, vn);
    FOR(j, cnt) {
      double d = 1 - vdist(m->v[id[j]], c) / r;
      mid = vmad(mid, m->v[id[j]], d), avg = vmad(avg, vn[id[j]], d), sw += d;
    }
    if (sw > 0) mid = vmul(mid, 1 / sw), avg = vnorm(avg);
  }
  np = xalloc(sizeof(V3) * (size_t)(cnt + 1));
  FOR(j, cnt) {
    int i = id[j];
    V3 p = m->v[i];
    double d = vdist(p, c) / r, w = (1 - d * d) * (1 - d * d);
    np[j] = p;
    if (g_brush == B_DRAW) np[j] = vmad(p, n, w * k * r * .09);
    if (g_brush == B_INFLATE) np[j] = vmad(p, vn[i], w * k * r * .07);
    if (g_brush == B_CLAY) {
      double h = r * .16 * k - vdot(vsub(p, mid), avg);
      if (h * k > 0) np[j] = vmad(p, avg, h * w * .35);
    }
    if (g_brush == B_FLAT) np[j] = vmad(p, avg, -vdot(vsub(p, mid), avg) * w * g_bstr * .6);
    if (g_brush == B_PINCH || g_brush == B_CREASE) {
      V3 q = vsub(c, p);
      q = vmad(q, n, -vdot(q, n));
      np[j] = vmad(p, q, w * k * .18);
      if (g_brush == B_CREASE) np[j] = vmad(np[j], n, -w * w * k * r * .1);
    }
    if (g_brush == B_SMOOTH) {
      V3 q = v3(0, 0, 0);
      int a = Sc.no[i], b = Sc.no[i + 1];
      for (int z = a; z < b; z++) q = vadd(q, m->v[Sc.nl[z]]);
      if (b > a) np[j] = vmix(p, vmul(q, 1. / (b - a)), w * g_bstr);
    }
    (void)pull;
  }
  FOR(j, cnt) m->v[id[j]] = np[j];
  free(np), free(id), free(vn);
}
static void sculpt_at(double x, double y, int first, int mods) {
  Data *d = edited();
  Obj *o = active();
  Mat inv;
  V3 ro, rd, n, p, q;
  double t = 1e300, r;
  int f = 0, was = g_brush;
  PMesh *m;
  if (!d || !mat_inv(&o->world, &inv)) return;
  if (mods & LUNA_MOD_SHIFT) g_brush = B_SMOOTH;
  m = data_own(d);
  if (g_brush == B_GRAB && !first) {                         /* what was caught moves with the pointer */
    if (Sc.on && ray_plane(x, y, Sc.o0, W.z, &p)) {
      q = mat_dir(&inv, vsub(p, Sc.o0));
      FOR(i, Sc.n) {
        double sx = Sc.w[i] < 0 ? -1 : 1;
        m->v[Sc.id[i]] = vmad(Sc.p0[i], v3(q.x * sx, q.y, q.z), fabs(Sc.w[i]) * fmin(g_bstr * 2, 1));
      }
    }
    mesh_new_gen(m), update();
    g_brush = was;
    return;
  }
  ray_at(x, y, &ro, &rd);
  if (!scene_ray(sc, ro, rd, 1e300, o->id, &t, &n, &f)) {
    g_brush = was;
    if (first) Sc.on = 0;
    return;
  }
  p = vmad(ro, rd, t), r = g_brad * wpp(p) / fmax(cbrt(fabs(vdot(col3(&o->world, 0), vcross(col3(&o->world, 1), col3(&o->world, 2))))), 1e-9);
  q = mat_pt(&inv, p), n = vnorm(mat_dir(&inv, n));
  if (g_brush == B_GRAB) {
    free(Sc.id), free(Sc.w), free(Sc.p0);
    Sc.id = xalloc(sizeof(int) * (size_t)(2 * m->nv + 1)), Sc.w = xalloc(sizeof(float) * (size_t)(2 * m->nv + 1)), Sc.p0 = xalloc(sizeof(V3) * (size_t)(2 * m->nv + 1));
    Sc.n = 0, Sc.o0 = p, Sc.on = 1;
    FOR(i, m->nv) {
      double a = vdist(m->v[i], q) / r, b = g_bmirror ? vdist(v3(-m->v[i].x, m->v[i].y, m->v[i].z), q) / r : 2;
      double e = fmin(a, b);
      if (e < 1) Sc.id[Sc.n] = i, Sc.p0[Sc.n] = m->v[i], Sc.w[Sc.n++] = (float)((1 - e * e) * (1 - e * e) * (b < a ? -1 : 1));
    }
    g_brush = was;
    return;
  }
  if (!first && Sc.on && vdist(p, Sc.last) < g_brad * wpp(p) * .15) {
    g_brush = was;
    return;
  }
  sculpt_near(m);
  sculpt_dab(m, q, n, r, mods & LUNA_MOD_CONTROL ? -1 : 1, q);
  if (g_bmirror && fabs(q.x) > r * .02) sculpt_dab(m, v3(-q.x, q.y, q.z), v3(-n.x, n.y, n.z), r, mods & LUNA_MOD_CONTROL ? -1 : 1, q);
  Sc.on = 1, Sc.last = p;
  mesh_new_gen(m), update();
  g_brush = was;
}
/* ── the Python child: bpy.py over two pipes ───────────────────────── */
#if !defined(__EMSCRIPTEN__) && !MOBILE
#define HAS_PY 1
#ifdef __has_embed
#if __has_embed("bpy.py")
static const unsigned char py_src[] = {
#embed "bpy.py"
};
#define PY_EMBED 1
#endif
#endif
typedef struct Line { struct Line *next; int from; char s[]; } Line;        /* from: 0 the child, 1 our own stdin, 2 the child is gone, 3 stdin is closed */
static struct {
  pthread_mutex_t mu;
  pthread_cond_t cv;
  Line *head, **tail;
  int on, ready, port;                      /* port: where it listens for MCP clients, or 0 */
#ifdef _WIN32
  HANDLE proc, wr, rd;
#else
  pid_t pid;
  int wr, rd;
#endif
} py = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .tail = &py.head };
static void line_put(int from, const char *s, size_t n) {
  Line *l = malloc(sizeof *l + n + 1);
  if (!l) return;
  l->next = NULL, l->from = from;
  memcpy(l->s, s, n), l->s[n] = 0;
  pthread_mutex_lock(&py.mu);
  *py.tail = l, py.tail = &l->next;
  pthread_cond_signal(&py.cv);
  pthread_mutex_unlock(&py.mu);
#ifdef __APPLE__
  dispatch_async(dispatch_get_main_queue(), ^{ luna_platform_request_redraw(); });
#else
  luna_platform_request_redraw();                            /* the window may be asleep */
#endif
}
static Line *line_get(int ms) {                              /* waits so long at most; -1: until there is one */
  Line *l;
  struct timespec t;
  if (ms > 0) {
    clock_gettime(CLOCK_REALTIME, &t);
    if ((t.tv_nsec += ms * 1000000L) >= 1000000000L) t.tv_sec++, t.tv_nsec -= 1000000000L;
  }
  pthread_mutex_lock(&py.mu);
  while (ms && !py.head) if (ms < 0) pthread_cond_wait(&py.cv, &py.mu);
    else if (pthread_cond_timedwait(&py.cv, &py.mu, &t)) break;
  if ((l = py.head) && !(py.head = l->next)) py.tail = &py.head;
  pthread_mutex_unlock(&py.mu);
  return l;
}
static long pipe_read(int from, void *h, char *b, size_t n) {
#ifdef _WIN32
  DWORD k = 0;
  return ReadFile(from ? GetStdHandle(STD_INPUT_HANDLE) : (HANDLE)h, b, (DWORD)n, &k, NULL) ? (long)k : 0;
#else
  long k;
  do k = read(from ? 0 : (int)(intptr_t)h, b, n);
  while (k < 0 && errno == EINTR);
  return k;
#endif
}
typedef struct { int from; void *h; } Src;
static void *reader(void *a) {                               /* lines of one pipe go into the queue */
  Src r = *(Src *)a;
  size_t n = 0, cap = 1 << 16, s, i;
  char *b = malloc(cap);
  long k;
  free(a);
  while (b && (k = pipe_read(r.from, r.h, b + n, cap - n)) > 0) {
    for (s = 0, i = n, n += (size_t)k; i < n; i++) if (b[i] == '\n') line_put(r.from, b + s, i - s), s = i + 1;
    memmove(b, b + s, n -= s);
    if (n == cap) {
      char *q = realloc(b, cap *= 2);
      if (!q) break;
      b = q;
    }
  }
  free(b);
  line_put(r.from + 2, "", 0);
  return NULL;
}
static void reader_new(int from, void *h) {
  pthread_t t;
  Src *a = malloc(sizeof *a);
  *a = (Src) { from, h };
  if (pthread_create(&t, NULL, reader, a)) free(a), line_put(from + 2, "", 0);
  else pthread_detach(t);
}
static int py_write(const char *s, size_t n) {
  while (n) {
#ifdef _WIN32
    DWORD k = 0;
    if (!WriteFile(py.wr, s, (DWORD)MIN(n, 1u << 20), &k, NULL) || !k) return 0;
#else
    ssize_t k = write(py.wr, s, n);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return 0;
#endif
    s += k, n -= (size_t)k;
  }
  return 1;
}
static void py_stop(void) {
  if (!py.on) return;
#ifdef _WIN32
  CloseHandle(py.wr);
  if (WaitForSingleObject(py.proc, 500) != WAIT_OBJECT_0) TerminateProcess(py.proc, 0);
  CloseHandle(py.proc);
#else
  close(py.wr);
  FOR(i, 50) {
    if (waitpid(py.pid, NULL, WNOHANG)) break;
    if (i == 48) kill(py.pid, SIGKILL);
    usleep(10000);
  }
#endif
  py.on = py.ready = py.port = 0;
}
static char *py_text(size_t *n) {                            /* the source: inside the program, or beside it */
#ifdef PY_EMBED
  char *b = malloc(*n = sizeof py_src);
  return memcpy(b, py_src, *n);
#else
  char p[1100];
  FILE *f = NULL;
  char *b;
  FOR(i, 3) if (!f) {
      snprintf(p, sizeof p, "%s", i == 0 ? "bpy.py" : i == 1 ? "../../bpy.py" : "b3D/bpy.py");
      f = fopen(p, "rb");
    }
  if (!f) return NULL;
  fseek(f, 0, SEEK_END), *n = (size_t)ftell(f), rewind(f);
  b = malloc(*n + 1);
  *n = fread(b, 1, *n, f);
  fclose(f);
  return b;
#endif
}
static int py_start(char *err, size_t cap) {
  static const char boot[] = "import sys,os;sys.path=[p for p in sys.path if p];f=os.fdopen(0,'rb',0,closefd=False);n=int(f.readline());r=lambda b:b if len(b)>=n else r(b+f.read(n-len(b)));exec(compile(r(b''),'bpy.py','exec'))";
  const char *exe = getenv("B3D_PYTHON");
  size_t n = 0;
  char *src, h[32];
  int ok;
  if (py.on) return 1;
  if (!(src = py_text(&n))) return snprintf(err, cap, _("bpy.py was not found")), 0;
#ifdef _WIN32
  {
    static const char *const names[] = { "python.exe", "py.exe", "python3.exe" };
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE a, b, nul;
    char cmd[1600];
    ok = 0;
    if (!CreatePipe(&a, &py.wr, &sa, 0) || !CreatePipe(&py.rd, &b, &sa, 0)) return free(src), snprintf(err, cap, _("Cannot start Python")), 0;
    SetHandleInformation(py.wr, HANDLE_FLAG_INHERIT, 0), SetHandleInformation(py.rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    FOR(i, exe ? 1 : 3) if (!ok) {
        STARTUPINFOA si = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = a, .hStdOutput = b, .hStdError = GetStdHandle(STD_ERROR_HANDLE) };
        PROCESS_INFORMATION pi;
        if (!si.hStdError || si.hStdError == INVALID_HANDLE_VALUE) si.hStdError = nul;
        else SetHandleInformation(si.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        snprintf(cmd, sizeof cmd, "\"%s\" -X utf8 -u -c \"%s\"", exe ? exe : names[i], boot);
        if (CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) ok = 1, py.proc = pi.hProcess, CloseHandle(pi.hThread);
      }
    CloseHandle(a), CloseHandle(b), CloseHandle(nul);
    if (!ok) CloseHandle(py.wr), CloseHandle(py.rd);
    else reader_new(0, py.rd);
  }
#else
  {
    int a[2], b[2];
    signal(SIGPIPE, SIG_IGN);
    if (pipe(a) || pipe(b)) return free(src), snprintf(err, cap, _("Cannot start Python")), 0;
    fcntl(a[1], F_SETFD, FD_CLOEXEC), fcntl(b[0], F_SETFD, FD_CLOEXEC);
    ok = (py.pid = fork()) >= 0;
    if (!py.pid) {
      dup2(a[0], 0), dup2(b[1], 1);
      if (a[0] > 2) close(a[0]);
      if (b[1] > 2) close(b[1]);
      signal(SIGPIPE, SIG_DFL);
      execlp(exe ? exe : "python3", "python3", "-X", "utf8", "-u", "-c", boot, (char *)NULL);
      _exit(127);
    }
    close(a[0]), close(b[1]);
    py.wr = a[1], py.rd = b[0];
    if (ok) reader_new(0, (void *)(intptr_t)py.rd);
  }
#endif
  if (ok) {
    py.on = 1;
    snprintf(h, sizeof h, "%zu\n", n);
    py_write(h, strlen(h)), py_write(src, n);
  }
  else snprintf(err, cap, _("Python was not found (set it with the environment variable B3D_PYTHON)"));
  free(src);
  return ok;
}
static void py_event(const char *ev, const char *key, const char *val, const char *key2, const char *val2, int port) {
  Buf o = {0};
  buf_fmt(&o, "{\"ev\":\"%s\"", ev);
  if (key) buf_fmt(&o, ",\"%s\":", key), j_text(&o, val);
  if (key2) buf_fmt(&o, ",\"%s\":", key2), j_text(&o, val2);
  if (port) buf_fmt(&o, ",\"port\":%d", port);
  buf_str(&o, "}\n");
  py_write(o.p, o.n);
  free(o.p);
}
static void py_reply(int ok, const Buf *r, const char *err) {
  Buf o = {0};
  buf_str(&o, ok ? "{\"ok\":1,\"r\":" : "{\"ok\":0,\"err\":");
  if (!ok) j_text(&o, *err ? err : _("Could not do that"));
  else buf_str(&o, r && r->n ? r->p : "null");
  FOR(i, (int)o.n) if (o.p[i] == '\n') o.p[i] = ' ';          /* inside of texts they are written as \\n */
  buf_str(&o, "}\n");
  py_write(o.p, o.n);
  free(o.p);
}
#else
#define HAS_PY 0
static void py_reply(int ok, const Buf *r, const char *err) {
  (void)ok, (void)r, (void)err;
}
#endif
/* ── over the scene: handles, frames, the small axes ───────────────── */
static const uint32_t ax_col[3] = { 0xE5484F, 0x86BE2B, 0x3F86E8 };
static const char *const ax_name[3] = { "X", "Y", "Z" };
static V3 unit(int k) {
  return v3(k == 0, k == 1, k == 2);
}
static int pivot(V3 *p) {                                    /* the middle of what is selected */
  int n = 0;
  *p = v3(0, 0, 0);
  if (edited()) {
    const PMesh *m = edited()->m;
    FOR(i, m->nv) if (m->vf[i] & SEL) *p = vadd(*p, m->v[i]), n++;
    if (n) *p = mat_pt(&active()->world, vmul(*p, 1. / n));
    return n;
  }
  FOR(i, sc->no) if (sc->o[i].sel && obj_shown(sc, &sc->o[i], 0)) *p = vadd(*p, col3(&sc->o[i].world, 3)), n++;
  if (n) *p = vmul(*p, 1. / n);
  return n;
}
#define GZ 74.
static int handles(V3 *p) {                                  /* 1 arrows, 2 rings, 3 boxes, or none */
  if (Q.kind || g_mode == MD_SCULPT || g_tool < 1 || g_tool > 3 || !g_overlay || R.show) return 0;
  return pivot(p) ? g_tool : 0;
}
static int handle_at(double x, double y) {                   /* the axis under the pointer, 3 the middle, or -1 */
  V3 p;
  V2 c, q, l;
  int k = handles(&p), best = -1;
  double bd = 9;
  if (!k || !proj(p, &c, NULL)) return -1;
  if (k != 2 && hypot(x - c.x, y - c.y) < 9) return 3;
  FOR(a, 3) {
    double r = GZ * wpp(p), d = 1e9;
    if (k != 2) {
      if (proj(vmad(p, unit(a), r), &q, NULL) && hypot(q.x - c.x, q.y - c.y) > 14) d = seg_dist(v2(x, y), v2(c.x + (q.x - c.x) * .2, c.y + (q.y - c.y) * .2), q, NULL);
    }
    else {
      int had = 0;
      FOR(i, 49) {
        double u = i * M_PI / 24;
        V3 w = vadd(vmul(unit((a + 1) % 3), cos(u)), vmul(unit((a + 2) % 3), sin(u)));
        int ok = vdot(w, W.z) > -.12 && proj(vmad(p, w, r), &q, NULL);
        if (ok && had) d = fmin(d, seg_dist(v2(x, y), l, q, NULL));
        had = ok, l = q;
      }
    }
    if (d < bd) bd = d, best = a;
  }
  return best;
}
static void draw_handles(void) {
  V3 p;
  V2 c, q, l;
  int k = handles(&p), hot;
  if (!k || !proj(p, &c, NULL)) return;
  hot = handle_at(g_mx, g_my);
  FOR(a, 3) {
    uint32_t col = hot == a ? 0xFFE08A : ax_col[a];
    double r = GZ * wpp(p), w = hot == a ? 3.6 : 2.6;
    if (k != 2) {
      double dx, dy, len;
      if (!proj(vmad(p, unit(a), r), &q, NULL)) continue;
      dx = q.x - c.x, dy = q.y - c.y, len = hypot(dx, dy);
      if (len < 14) continue;
      dx /= len, dy /= len;
      ln(v2(c.x + dx * 10, c.y + dy * 10), q, w, col, 1);
      if (k == 1) tri2(v2(q.x + dx * 14, q.y + dy * 14), v2(q.x - dy * 6, q.y + dx * 6), v2(q.x + dy * 6, q.y - dx * 6), col, 1);
      else tri2(v2(q.x - dy * 5, q.y + dx * 5), v2(q.x + dy * 5, q.y - dx * 5), v2(q.x + dx * 10 + dy * 5, q.y + dy * 10 - dx * 5), col, 1), tri2(v2(q.x - dy * 5, q.y + dx * 5), v2(q.x + dx * 10 + dy * 5, q.y + dy * 10 - dx * 5), v2(q.x + dx * 10 - dy * 5, q.y + dy * 10 + dx * 5), col, 1);
    }
    else {
      int had = 0;
      FOR(i, 49) {
        double u = i * M_PI / 24;
        V3 v = vadd(vmul(unit((a + 1) % 3), cos(u)), vmul(unit((a + 2) % 3), sin(u)));
        int ok = vdot(v, W.z) > -.12 && proj(vmad(p, v, r), &q, NULL);
        if (ok && had) ln(l, q, w, col, 1);
        had = ok, l = q;
      }
    }
  }
  if (k != 2) ring2(c, 7, 1.8, hot == 3 ? 0xFFE08A : 0xF2F4F7, 1);
}
static V2 nav_c(void) {
  return v2(g_view.x + g_view.w - 50, g_view.y + 52);
}
static int nav_at(double x, double y) {                      /* the end of an axis: 0..2 plus, 3..5 minus, 6 inside, -1 */
  V2 c = nav_c();
  int best = -1;
  double bz = -9;
  if (hypot(x - c.x, y - c.y) > 44) return -1;
  FOR(i, 6) {
    V3 a = vmul(unit(i % 3), i < 3 ? 30 : -30);
    if (hypot(x - c.x - vdot(a, W.x), y - c.y + vdot(a, W.y)) < 10 && vdot(a, W.z) > bz) bz = vdot(a, W.z), best = i;
  }
  return best < 0 ? 6 : best;
}
static void draw_nav(void) {
  V2 c = nav_c();
  int hot = nav_at(g_mx, g_my), ord[6] = { 0, 1, 2, 3, 4, 5 };
  if (g_view.w < 260) return;
  if (hot >= 0) disc(c, 42, 0xFFFFFF, .08f);
  FOR(i, 6) FOR(k, 5) {
    double a = vdot(unit(ord[k] % 3), W.z) * (ord[k] < 3 ? 1 : -1), b = vdot(unit(ord[k + 1] % 3), W.z) * (ord[k + 1] < 3 ? 1 : -1);
    if (a > b) {
      int t = ord[k];
      ord[k] = ord[k + 1], ord[k + 1] = t;
    }
  }
  FOR(j, 6) {
    int i = ord[j];
    V3 a = vmul(unit(i % 3), i < 3 ? 30 : -30);
    V2 p = v2(c.x + vdot(a, W.x), c.y - vdot(a, W.y));
    if (i < 3) ln(c, p, 2.4, ax_col[i], 1), disc(p, 9, hot == i ? 0xFFFFFF : ax_col[i], 1), text2(p.x, p.y, ax_name[i], 0x14161A, 1);
    else disc(p, 7, ax_col[i % 3], .35f), ring2(p, 7, 1.4, hot == i ? 0xFFFFFF : ax_col[i % 3], 1);
  }
}
static struct { int kind, moved, btn; double x0, y0, x, y; V3 at; int row; double v0; } M;      /* what the pressed pointer does */
enum { M_NONE, M_ORBIT, M_PAN, M_ZOOM, M_BOX, M_TOOL, M_SCULPT, M_TIME, M_SCRUB, M_NAV, M_RIGHT };
static void dash_box(Box b, uint32_t c) {
  dash(v2(b.x, b.y), v2(b.x + b.w, b.y), 1.4, c, 1), dash(v2(b.x + b.w, b.y), v2(b.x + b.w, b.y + b.h), 1.4, c, 1);
  dash(v2(b.x + b.w, b.y + b.h), v2(b.x, b.y + b.h), 1.4, c, 1), dash(v2(b.x, b.y + b.h), v2(b.x, b.y), 1.4, c, 1);
}
static void picture(unsigned tex, double x, double y, double w, double h, int flip) {
  static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  Vtx *v;
  flush();
  v = vtx(6);
  FOR(i, 6) v[i] = (Vtx) { (float)((x + w * k[i][0]) * g_px), (float)((y + h * k[i][1]) * g_px), (float)k[i][0], (float)(flip ? 1 - k[i][1] : k[i][1]), { 255, 255, 255, 255 }, 2 };
  g_curtex = tex;
  flush();
  g_curtex = 0;
}
static Box shot_box(void) {                                  /* where a finished picture is shown */
  double k = fmin((g_view.w - 24) / R.w, (g_view.h - 24) / R.h);
  if (k > 1) k = 1;
  return (Box) { (float)(g_view.x + (g_view.w - R.w * k) / 2), (float)(g_view.y + (g_view.h - R.h * k) / 2), (float)(R.w * k), (float)(R.h * k) };
}
static void overlay(void) {
  if (R.show) {
    Box b = shot_box();
    rect(g_view.x, g_view.y, g_view.w, g_view.h, 0x1B1D21, 1);
    if (R.tex) picture(R.tex, b.x, b.y, b.w, b.h, 0);
    if (R.r) rect(g_view.x, g_view.y + g_view.h - 4, g_view.w * render_part(R.r), 4, ORANGE, 1);
    return;
  }
  if (g_cam) {
    Box b = W.fr;
    rect(g_view.x, g_view.y, g_view.w, b.y - g_view.y, 0x0A0B0D, .45f), rect(g_view.x, b.y + b.h, g_view.w, g_view.y + g_view.h - b.y - b.h, 0x0A0B0D, .45f);
    rect(g_view.x, b.y, b.x - g_view.x, b.h, 0x0A0B0D, .45f), rect(b.x + b.w, b.y, g_view.x + g_view.w - b.x - b.w, b.h, 0x0A0B0D, .45f);
    dash_box(b, ORANGE);
  }
  draw_handles();
  if (M.kind == M_BOX && M.moved) {
    Box b = { (float)fmin(M.x0, M.x), (float)fmin(M.y0, M.y), (float)fabs(M.x - M.x0), (float)fabs(M.y - M.y0) };
    rect(b.x, b.y, b.w, b.h, 0xFFFFFF, .08f), dash_box(b, 0xE8EBF0);
  }
  if (Q.kind && Q.kind <= Q_SCALE) {
    V2 c, a, b;
    if (Q.axis >= 0) FOR(k, 3) if ((k == Q.axis) != Q.plane) {
          double l = C.h * 30;
          V3 u = unit(k), p = Q.pivot;
          for (int i = -1; i < 2; i += 2) {
            double t = l;
            while (t > 1e-3 && !proj(vmad(p, u, i * t), &a, NULL)) t *= .6;
            if (proj(p, &b, NULL)) ln(b, a, 1.4, ax_col[k], .9f);
          }
        }
    if (Q.kind != Q_MOVE && proj(Q.pivot, &c, NULL)) dash(c, v2(Q.x, Q.y), 1.2, 0xE8EBF0, .8f);
    if (g_prop && Q.m0 && proj(Q.pivot, &c, NULL)) ring2(c, g_radius / wpp(Q.pivot), 1.2, 0xE8EBF0, .6f);
  }
  if (g_mode == MD_SCULPT && (inside(g_view, g_mx, g_my) || Q.kind)) {
    V2 c = Q.kind ? v2(Q.x0, Q.y0) : v2(g_mx, g_my);
    ring2(c, g_brad, 1.6, g_mods & LUNA_MOD_CONTROL ? 0x6FA8FF : ORANGE, .95f);
    ring2(c, g_brad * g_bstr, 1, ORANGE, .5f);
  }
  draw_nav();
  if (R.kind == 1 && R.r) rect(g_view.x, g_view.y + g_view.h - 3, g_view.w * render_part(R.r), 3, ORANGE, .9f);
}

/* ── pictures that are being made ──────────────────────────────────── */
static void info(const char *title, const char *msg);
static uint64_t g_rkey;
static void render_stop(void) {                              /* the one in the view starts again by itself */
  if (R.r && R.kind == 1) render_free(R.r), R.r = NULL, R.kind = 0;
  g_rkey = 0;
}
typedef struct { Render *r; int f, ok; char path[1200]; unsigned char *px; } Fr;        /* a picture of a film */
static void *fr_write(void *p) {                             /* finish it and write it, while the card is at the next one */
  Fr *q = p;
  int w, h;
  render_size(q->r, &w, &h);
  q->px = render_rgba(q->r, 1);
  q->ok = png_save(q->path, q->px, w, h);
  return NULL;
}
static struct { Fr f; pthread_t t; int on; Past *past; } Seq;        /* the one that is being written; the light of the one before */
static void render_put(const unsigned char *px);
static int seq_wait(void) {                                  /* until it is written; then it is what the window shows */
  if (!Seq.f.r) return 1;
  if (Seq.on) pthread_join(Seq.t, NULL);
  render_free(Seq.f.r), Seq.f.r = NULL;
  render_put(Seq.f.px);
  free(R.last), R.last = Seq.f.px, R.lw = R.w, R.lh = R.h;
  if (Seq.f.ok) web_download(Seq.f.path);
  else info(_("Cannot save"), Seq.f.path);
  return Seq.f.ok;
}
static void render_kill(void) {
  if (R.r) render_free(R.r);
  R.r = NULL;
  seq_wait(), render_forget(&Seq.past);
  if (R.kind == 4) {
    Buf b = {0};
    py_reply(0, &b, _("Cancelled"));
    j_free(g_job_arg), g_job_arg = NULL;
  }
  R.kind = 0;
  touch();
}
static void render_put(const unsigned char *px) {
  if (!R.tex || R.tw != R.w || R.th != R.h) {
    if (R.tex) luna_p_glDeleteTextures(1, &R.tex);
    R.tex = tex_new(R.w, R.h, GL_RGBA), R.tw = R.w, R.th = R.h;
  }
  luna_p_glBindTexture(GL_TEXTURE_2D, R.tex);
  luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, R.w, R.h, GL_RGBA, GL_UNSIGNED_BYTE, px);
  luna_invalidate_gl_state();
}
static void render_tex(int final) {
  unsigned char *px = render_rgba(R.r, final);
  render_put(px);
  if (final && R.kind > 1) free(R.last), R.last = px, R.lw = R.w, R.lh = R.h;
  else free(px);
}
static void render_go(int kind, int show) {
  char err[300] = "";
  if (R.r) render_free(R.r), R.r = NULL;
  if (kind == 3) scene_frame(sc, R.f), update();
  R.r = render_open(sc, kind == 4 ? j_get(g_job_arg, "a") : NULL, err, sizeof err);
  if (!R.r) {
    if (kind == 4) {
      Buf b = {0};
      py_reply(0, &b, err);
      j_free(g_job_arg), g_job_arg = NULL;
    }
    else info(_("Cannot render"), err);
    R.kind = 0;
    return;
  }
  render_size(R.r, &R.w, &R.h);
  R.kind = kind, R.show = show, R.upto = g_now;
  if (kind == 3) render_follow(R.r, &Seq.past, R.f - R.f0);
  if (kind != 3 || R.f == R.f0) render_tex(0);
  touch();
}
static void seq_name(char *o, size_t cap, int f) {           /* 0001 before the ending */
  const char *e = path_ext(R.path);
  snprintf(o, cap, "%.*s%04d.png", (int)(*e ? e - R.path - 1 : (ptrdiff_t)strlen(R.path)), R.path, f);
}
static void render_tick(void) {                              /* a part of the work, once in every frame */
  int done;
  if (!R.kind && g_shade == ST_RENDER && !R.show && g_view.w > 20) {      /* the view itself */
    View v = view_now();
    uint64_t h = 7;
    MIX(&sc->gen, 4), MIX(&v, sizeof v);
    if (h != g_rkey) {
      int busy = Q.kind || M.kind == M_ORBIT || M.kind == M_PAN || M.kind == M_SCULPT || g_play > 0 || g_turn >= 0;
      double k = busy ? .35 : fmin(g_px, 1);
      g_rkey = h;
      R.w = MAX((int)(g_view.w * k), 8), R.h = MAX((int)(g_view.h * k), 8);
      R.r = render_new(sc, &v, R.w, R.h, ST_RENDER, busy ? 4 : sc->set.engine ? 32 : MAX(sc->set.samples, 32), 0);
      R.kind = 1, R.upto = 0;
      R.f = busy;
    }
  }
  else if (R.kind == 1) {
    View v = view_now();
    uint64_t h = 7;
    MIX(&sc->gen, 4), MIX(&v, sizeof v);
    if (h != g_rkey || g_shade != ST_RENDER || R.show) {
      render_free(R.r), R.r = NULL, R.kind = 0;
      if (g_shade == ST_RENDER && !R.show) render_tick();
      return;
    }
  }
  if (!R.r) {
    if (g_shade == ST_RENDER && R.f && !Q.kind && !M.kind && g_play <= 0 && !R.show) g_rkey = 0, R.f = 0, redraw();
    return;
  }
  done = render_step(R.r, R.kind == 1 ? .03 : .09);
  if (R.kind == 3 ? !done && R.f == R.f0 && g_now - R.upto > 1 : done || g_now - R.upto > (R.kind == 1 ? .12 : 1)) {      /* to show it may not take the time to make it */
    double t = clock_s();
    render_tex(done);
    R.upto = g_now + 4 * (clock_s() - t);
  }
  redraw();
  if (!done) return;
  if (R.kind == 1) {
    render_free(R.r), R.r = NULL, R.kind = 0;
    return;
  }
  if (R.kind == 2) {
    render_free(R.r), R.r = NULL, R.kind = 0;
    toast(_("Rendering is finished"));
  }
  else if (R.kind == 4) {
    Buf b = {0};
    char err[300] = "";
    int ok = render_close(R.r, j_get(g_job_arg, "a"), &b, err, sizeof err);
    py_reply(ok, &b, err);
    free(b.p);
    render_free(R.r), R.r = NULL, R.kind = 0;
    R.show = 0;
    j_free(g_job_arg), g_job_arg = NULL;
  }
  else {                                                     /* a frame of a sequence */
    int ok = seq_wait();
    if (ok) {
      Seq.f = (Fr) { .r = R.r }, R.r = NULL;
      seq_name(Seq.f.path, sizeof Seq.f.path, R.f);
      Seq.on = !pthread_create(&Seq.t, NULL, fr_write, &Seq.f);
      if (!Seq.on) fr_write(&Seq.f);
      if (++R.f > R.f1) ok = seq_wait();
    }
    if (ok && R.f <= R.f1) render_go(3, 1);
    if (!ok || R.f > R.f1 || !R.r) {
      render_kill();
      scene_frame(sc, R.was), update();
      if (ok && R.f > R.f1) toast(_("The numbered images were written"));
    }
  }
  touch();
}

/* ── the time line ─────────────────────────────────────────────────── */
static Box line_box(void) {
  Box b = el_box(g_el[E_LINE_]);
  b.x += 14, b.w -= 28;
  return b;
}
static double frame_x(Box b, double f) {
  return b.x + b.w * (f - sc->set.start) / fmax(sc->set.end - sc->set.start, 1);
}
static int key_mine(const FCurve *c) {                       /* does the curve belong to what is selected? */
  const Obj *o = active();
  const Data *d = o ? data_get(sc, o->data) : NULL;
  if (c->own == O_WORLD || c->own == O_SCENE) return g_tab >= 4;
  if (c->own == O_OBJ) {
    const Obj *q = obj_get(sc, c->id);
    return q && sel_under(q);
  }
  if (!o) return 0;
  if (c->own == O_DATA) return c->id == o->data;
  if (d) FOR(i, d->nmat) if (d->mat[i] == c->id) return 1;
  return 0;
}
static void frame_to(double f) {
  scene_frame(sc, f);
  update();
  g_ui |= 1;
}
static void draw_line(void) {
  Box b = line_box();
  int n = sc->set.end - sc->set.start, st = 1;
  double x;
  static const int k[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 5000, 20000 };
  char t[16];
  if (b.w < 40) return;
  FOR(i, COUNT(k)) {
    st = k[i];
    if (b.w / fmax(n, 1) * st > 44) break;
  }
  rect(b.x - 14, b.y, b.w + 28, b.h, 0x1D2025, 1);
  for (int f = (sc->set.start + st - 1) / st * st; f <= sc->set.end; f += st) {
    x = frame_x(b, f);
    ln(v2(x, b.y + 18), v2(x, b.y + b.h), 1, 0x3A404A, 1);
    snprintf(t, sizeof t, "%d", f);
    text2(x, b.y + 9, t, 0x98A1AE, 1);
  }
  FOR(i, sc->nfc) if (key_mine(&sc->fc[i])) FOR(j, sc->fc[i].nk) {
        x = frame_x(b, sc->fc[i].k[j].t);
        if (x < b.x - 8 || x > b.x + b.w + 8) continue;
        V2 a = v2(x, b.y + 24), c = v2(x + 5, b.y + 30), d = v2(x, b.y + 36), e = v2(x - 5, b.y + 30);
        tri2(a, c, d, 0xFFC45A, 1), tri2(a, d, e, 0xFFC45A, 1);
      }
  x = frame_x(b, sc->set.frame);
  ln(v2(x, b.y + 16), v2(x, b.y + b.h), 2, 0x5AA2FF, 1);
  snprintf(t, sizeof t, "%d", sc->set.frame);
  {
    double w = fmax(text_w(t) + 12, 26);
    rect(x - w / 2, b.y + 1, w, 16, 0x3B82E0, 1);
    text2(x, b.y + 9, t, 0xFFFFFF, 1);
  }
}
static void key_jump(int dir) {
  double best = dir > 0 ? 1e300 : -1e300;
  FOR(i, sc->nfc) if (key_mine(&sc->fc[i])) FOR(j, sc->fc[i].nk) {
        double t = sc->fc[i].k[j].t;
        if (dir > 0 ? t > sc->set.frame + .01 && t < best : t < sc->set.frame - .01 && t > best) best = t;
      }
  if (fabs(best) < 1e299) frame_to(best);
}
static void play(int on) {
  if (on == (g_play > 0)) return;
  g_play = on ? g_now : 0;
  g_playf = sc->set.frame;
  touch();
}
static void play_step(void) {
  int n = MAX(sc->set.end - sc->set.start + 1, 1), f = g_playf - sc->set.start + (int)((g_now - g_play) * sc->set.fps);
  f = sc->set.start + ((f % n) + n) % n;
  if (f != sc->set.frame) scene_frame(sc, f), update();
  redraw();
}
/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct { char cmd[200], label[120], key[24]; int icon, on; } MItem;
static MItem g_menu[400];
static int g_nmenu;
static char g_from[32];
static void menu_close(void) {
  if (g_menu_on) {
    g_menu_on = 0;
    *g_from = 0;
    show(E_MENU, 0);
    redraw();
  }
}
static void mi(const char *cmd, const char *label, const char *key, int icon, int on) {
  if (g_nmenu < 400) {
    MItem *m = &g_menu[g_nmenu++];
    snprintf(m->cmd, sizeof m->cmd, "%s", cmd);
    snprintf(m->label, sizeof m->label, "%s", label);
    snprintf(m->key, sizeof m->key, "%s", key);
    m->icon = icon;
    m->on = on;
  }
}
static void key_text(const char *k, char *o) {               /* ^ command, ! shift */
  *o = 0;
  for (; *k; k++) {
    if (*k == '^') strcat(o, MAC ? "⌘ " : "Ctrl+");
    else if (*k == '!') strcat(o, "Shift+");
    else {
      size_t n = strlen(o);
      o[n] = *k;
      o[n + 1] = 0;
    }
  }
}
static void menu_open(float x, float y, float w) {
  Buf o = {0};
  int i;
  float h = 10, H, W = luna_window_width - 4;
  char t[96];
  buf_str(&o, "");
  for (i = 0; i < g_nmenu; i++) {
    const MItem *m = &g_menu[i];
    const char *q = m->label;
    char key[60];
    float tw = 66;
    int c;
    if (!*m->label) {
      buf_str(&o, "<div class=\"sep\"></div>");
      h += 9;
      continue;
    }
    key_text(m->key, key);
    while ((c = u8_get(&q))) tw += c < 0x2000 ? 7.f : 12.2f;
    if (luna_window_width >= 760) tw += (float)strlen(key) * 7;
    w = fmaxf(w, tw);
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">", m->on ? " on" : "", i, m->on ? ic(0xf00c) : m->icon ? ic(m->icon) : "");
    hesc(&o, m->label);
    buf_fmt(&o, "</span><span class=\"mk\">%s</span></div>", key);
    h += 26;
  }
  H = luna_window_height - 8;
  h = fminf(h, H - 8);
  if (y + h > H) y = fmaxf(H - h, 4);
  if (x + w > W) x = fmaxf(W - w, 4);
  html(E_MENU, o.p);
  free(o.p);
  snprintf(t, sizeof t, "left:%.0fpx;top:%.0fpx;width:%.0fpx;height:%.0fpx", x, y, w, h);
  luna_dom_set_attr(g_el[E_MENU], "style", t);
  luna_dom_restyle(g_el[E_MENU]);
  show(E_MENU, 1);
  luna_set_position(g_el[E_MENU], x, y);
  g_menu_on = 1;
  redraw();
}
/* ── the panel: one row for every value ────────────────────────────── */
typedef struct { int own, id, idx, kind; char path[110], was[40]; const char *items; } Row;
static Row rw[400];
static int nrw, g_nodes, g_slotm;                            /* g_slotm: the material slot that is shown */
enum { T_OBJ, T_MOD, T_MAT, T_DATA, T_WORLD, T_RENDER, T_COUNT };
enum { P_TEXT = 20 };
static double row_get(const Row *r) {
  double v = 0;
  prop_get(sc, r->own, r->id, r->path, r->idx, &v);
  return v;
}
static void row_num(const Row *r, char *o, size_t cap) {
  double v = row_get(r);
  if (r->kind == P_ANGLE) v /= DEG;
  snprintf(o, cap, "%.4f", fabs(v) < 5e-5 ? 0 : v);
  if (fabs(v) >= 1e6) snprintf(o, cap, "%.6g", v);
  while (strchr(o, '.') && !strchr(o, 'e') && (o[strlen(o) - 1] == '0' || o[strlen(o) - 1] == '.')) {
    int dot = o[strlen(o) - 1] == '.';
    o[strlen(o) - 1] = 0;
    if (dot) break;
  }
}
static Row *row_add(int own, int id, const char *path, int idx, int kind, const char *items) {
  Row *r = &rw[MIN(nrw, COUNT(rw) - 1)];
  if (nrw < COUNT(rw)) nrw++;
  *r = (Row) { .own = own, .id = id, .idx = idx, .kind = kind, .items = items };
  snprintf(r->path, sizeof r->path, "%s", path);
  return r;
}
static void item_get(const char *items, int k, char *o, size_t cap) {
  while (k-- > 0 && *items) items += strcspn(items, "|"), items += *items == '|';
  snprintf(o, cap, "%.*s", (int)strcspn(items, "|"), items);
  {
    static const char *const ja[][2] = { { "CATMULL_CLARK", "Smoothed" }, { "SIMPLE", "As they are" }, { "NONE", "None" }, { "ANGLE", "Angle" }, { "WEIGHT", "Vertex weight" }, { "VGROUP", "Vertex group" }, { "VERTICES", "Vertices" }, { "EDGES", "Edges" }, { "INTERSECT", "Intersect" }, { "UNION", "Union" }, { "DIFFERENCE", "Cut away" }, { "COLLAPSE", "Bundle" }, { "DISSOLVE", "Dissolve flat faces" }, { "NORMAL", "Regular" }, { "RGB_TO_XYZ", "RGB → XYZ" }, { "CLOUDS", "Cloud" }, { "VORONOI", "Voronoi" }, { "WOOD", "Wood" }, { "MARBLE", "Marble" }, { "MUSGRAVE", "Musgrave" }, { "STUCCI", "Stucci" }, { "TWIST", "Twist" }, { "BEND", "Bend" }, { "TAPER", "Taper" }, { "STRETCH", "Stretch" }, { "BLOCKS", "Blocks" }, { "SMOOTH", "Smooth" }, { "SHARP", "Sharp" }, { "VOXEL", "Voxel" }, { "SPHERE", "Sphere" }, { "CYLINDER", "Cylinder" }, { "CUBOID", "Box" }, { "TUBE", "Tube" }, { "BOX", "Box mapping" }, { "FLAT", "Flat mapping" }, { "REPEAT", "Repeating" }, { "EXTEND", "Extended" }, { "CLIP", "Clip" }, { "MIRROR", "Mirrored repeat" }, { "LOCAL", "Local" }, { "GLOBAL", "Global" }, { "OBJECT", "Object" }, { "Linear", "Linear" }, { "Closest", "Closest" }, { "Cubic", "Cubic" }, { "Smart", "Smart" }, { "BANDS", "Bands" }, { "RINGS", "Rings" }, { "SINE", "Sine" }, { "SAW", "Saw" }, { "TRI", "Triangle" }, { "NISHITA", "Nishita (physical)" }, { "LINEAR", "Linear" }, { "CONSTANT", "Constant" }, { "RADIAL", "Radial" }, { "SPHERICAL", "Spherical" }, { "DIAGONAL", "Diagonal" } };
    FOR(i, COUNT(ja)) if (!strcmp(ja[i][0], o)) {
        snprintf(o, cap, "%s", ja[i][1]);
        return;
      }
  }
  if (strchr(o, '_')) for (char *p = o; *p; p++) *p = *p == '_' ? ' ' : p == o || p[-1] == ' ' ? *p : (char)tolower((unsigned char)*p);
}
static int keyed(const Row *r) {                             /* 0 not animated, 1 yes, 2 with a key here */
  const FCurve *c = anim_curve(sc, r->own, r->id, r->path, r->idx, 0);
  if (!c || !c->nk) return 0;
  FOR(i, c->nk) if (fabs(c->k[i].t - sc->set.frame) < .01) return 2;
  return 1;
}
static uint32_t rgb_of(double r, double g, double b) {
  return (uint32_t)(srgb8(r) << 16 | srgb8(g) << 8 | srgb8(b));
}
static void one(Buf *o, Row *r) {                            /* the control of a row */
  int n = (int)(r - rw);
  char t[80];
  if (r->kind == P_BOOL) buf_fmt(o, "<div class=\"ck%s\" id=\"r-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"fill\"></div>", row_get(r) != 0 ? " on" : "", n, row_get(r) != 0 ? ic(0xf00c) : "");
  else if (r->kind == P_ENUM) {
    item_get(r->items, (int)row_get(r), t, sizeof t);
    buf_fmt(o, "<div class=\"en\" id=\"r-%d\" onclick=\"cmd\"><span class=\"ml\">", n), hesc(o, t), buf_fmt(o, "</span><span class=\"ic\">%s</span></div>", ic(0xf0d7));
  }
  else if (r->kind == P_OBJ) {
    const Obj *q = obj_get(sc, (int)row_get(r));
    buf_fmt(o, "<div class=\"en\" id=\"r-%d\" onclick=\"cmd\"><span class=\"ml\" translate=\"no\">", n), hesc(o, q ? q->name : _("(none)")), buf_fmt(o, "</span><span class=\"ic\">%s</span></div>", ic(0xf0d7));
  }
  else if (r->kind == P_COLOR) {
    double c[3] = {0};
    FOR(k, 3) prop_get(sc, r->own, r->id, r->path, k, &c[k]);
    buf_fmt(o, "<div class=\"co\" id=\"r-%d\" onclick=\"cmd\" style=\"background:#%06x\"></div>", n, rgb_of(c[0], c[1], c[2]));
  }
  else {
    row_num(r, r->was, sizeof r->was);
    buf_fmt(o, "<input class=\"fi\" type=\"text\" id=\"i-%d\" value=\"%s\">", n, r->was);
  }
}
static void dot(Buf *o, const Row *r, int first, int cnt) {
  int k = 0;
  FOR(i, cnt) k = MAX(k, keyed(r + i));
  buf_fmt(o, "<div class=\"kd k%d\" id=\"k-%d-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", k, first, cnt, _("Keyframe"), ic(k ? 0xf3a5 : 0xf192));
}
static void row(Buf *o, const char *label, int own, int id, const char *path, int idx, int kind, const char *items) {
  int n = nrw;
  Row *r = row_add(own, id, path, idx, kind, items);
  buf_fmt(o, "<div class=\"fr\"><div class=\"fk\" id=\"l-%d\">", n), hesc(o, label), buf_str(o, "</div>");
  one(o, r);
  dot(o, r, n, 1);
  buf_str(o, "</div>");
}
static void row3(Buf *o, const char *label, int own, int id, const char *path, int cnt, int kind) {
  int n = nrw;
  FOR(k, cnt) row_add(own, id, path, k, kind, NULL);
  buf_fmt(o, "<div class=\"fh\"><div class=\"fk\">%s</div><div class=\"fill\"></div>", label);
  dot(o, &rw[n], n, cnt);
  buf_str(o, "</div><div class=\"f3\">");
  FOR(k, cnt) {
    buf_fmt(o, "<div class=\"ax a%d\" id=\"l-%d\">%s</div>", k, n + k, cnt == 4 ? k ? ax_name[k - 1] : "W" : ax_name[k]);
    one(o, &rw[n + k]);
  }
  buf_str(o, "</div>");
}
static void head(Buf *o, const char *t) {
  buf_str(o, "<div class=\"ph\">"), hesc(o, t), buf_str(o, "</div>");
}
static void btn(Buf *o, const char *cmd, const char *label, int icon, int on) {
  buf_fmt(o, "<div class=\"sg%s\" id=\"%s\" onclick=\"cmd\">", on ? " on" : "", cmd);
  if (icon) buf_fmt(o, "<span class=\"ic\">%s</span>", ic(icon));
  hesc(o, label), buf_str(o, "</div>");
}
static void name_row(Buf *o, int icon, const char *id, const char *name) {
  buf_fmt(o, "<div class=\"nm\"><span class=\"ic\">%s</span><input class=\"fi\" type=\"text\" id=\"%s\" value=\"", ic(icon), id), hesc(o, name), buf_str(o, "\"></div>");
}
static int data_icon(const Data *d) {
  return !d ? 0xf05b : d->kind == D_LIGHT ? 0xf0eb : d->kind == D_CAMERA ? 0xf03d : d->kind == D_TEXT ? 0xf031 : d->kind == D_CURVE ? 0xf55b : 0xf1b2;
}
static void params(Buf *o, const char *what, int own, int id, const char *name, const TypeD *t, const double *v) {
  FOR(k, NPAR) if (t->p[k].key) {
    char p[110];
    int kind = t->p[k].kind;
    (void)v;
    snprintf(p, sizeof p, "%s[\"%.60s\"].%s", what, name, t->p[k].key);
    row(o, t->p[k].label, own, id, p, 0, kind, t->p[k].items);
  }
}
static void stack(Buf *o, const Obj *q, int con) {
  FOR(i, con ? q->ncon : q->nmod) {
    const Mod *m = con ? &q->con[i] : &q->mod[i];
    const TypeD *t = con ? &con_def[m->type] : &mod_def[m->type];
    const char *c = con ? "c" : "m";
    buf_fmt(o, "<div class=\"bx\"><div class=\"bh\"><span class=\"bt\">"), hesc(o, t->label);
    buf_fmt(o, "</span><div class=\"tb\" id=\"%ss-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic%s\">%s</span></div>", c, i, _("View"), m->show ? "" : " dim", ic(m->show ? 0xf06e : 0xf070));
    if (!con) buf_fmt(o, "<div class=\"tb\" id=\"mu-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"ma-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", i, _("Up"), ic(0xf062), i, _("Apply"), ic(0xf00c));
    buf_fmt(o, "<div class=\"tb\" id=\"%sx-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div></div>", c, i, _("Delete"), ic(0xf00d));
    params(o, con ? "constraints" : "modifiers", O_OBJ, q->id, m->name, t, m->v);
    buf_str(o, "</div>");
  }
}
static Mtl *cur_mat(void) {
  const Obj *o = active();
  const Data *d = o ? data_get(sc, o->data) : NULL;
  if (!d || !d->nmat) return NULL;
  g_slotm = CLAMP(g_slotm, 0, d->nmat - 1);
  return mat_get(sc, d->mat[g_slotm]);
}
static void node_rows(Buf *o, int own, const Mtl *m, int k, unsigned mask) {      /* what is not connected, and the settings */
  const Node *n = &m->n[k];
  const NodeD *d = &node_def[n->type];
  char p[110];
  static const char *const ja[][2] = { { "Base Color", "Base colour" }, { "Metallic", "Metallic" }, { "Roughness", "Roughness" }, { "IOR", "IOR" }, { "Alpha", "Alpha" }, { "Transmission Weight", "Transmission" }, { "Coat Weight", "Coat" }, { "Coat Roughness", "Coat roughness" }, { "Sheen Weight", "Scene" }, { "Emission Color", "Emission colour" }, { "Emission Strength", "Emission strength" }, { "Color", "Colour" }, { "Strength", "Strength" }, { "Scale", "Size" }, { "Detail", "Fineness" }, { "Distortion", "Distortion" }, { "Color1", "Colour 1" }, { "Color2", "Colour 2" }, { "Mortar", "Mortar" }, { "Fac", "Factor" }, { "Specular IOR Level", "Specular" } };
  FOR(j, 6) if (d->p[j].key && d->p[j].label && (mask & 1u << 31)) {
      snprintf(p, sizeof p, "nodes[\"%.60s\"].%s", n->name, d->p[j].key);
      row(o, d->p[j].label, own, m->id, p, 0, d->p[j].kind, d->p[j].items);
    }
  FOR(j, NIN) if (d->in[j].key && (mask & 1u << j) && d->in[j].kind != P_SHADER) {
      const char *l = d->in[j].key;
      FOR(z, COUNT(ja)) if (!strcmp(ja[z][0], l)) l = ja[z][1];
      snprintf(p, sizeof p, "nodes[\"%.60s\"].inputs[%d]", n->name, j);
      if (n->in[j].from >= 0) {
        buf_str(o, "<div class=\"fr\"><div class=\"fk\">"), hesc(o, l), buf_str(o, "</div><div class=\"ln\">← "), hesc(o, node_def[m->n[n->in[j].from].type].label), buf_str(o, "</div></div>");
      }
      else if (d->in[j].kind == P_VEC) {
        if (strcmp(l, "Normal") && strcmp(l, "Vector")) row3(o, l, own, m->id, p, 3, P_FLOAT);
      }
      else row(o, l, own, m->id, p, 0, d->in[j].kind, d->p[0].items);
    }
}
static int world_node(const char *id) {
  int t = node_find(id);
  FOR(i, sc->world.nn) if (sc->world.n[i].type == t) return i;
  return -1;
}
static void panel_html(Buf *o) {
  const Obj *q = active();
  const Data *d = q ? data_get(sc, q->data) : NULL;
  int t = g_tab;
  nrw = 0;
  if (t < T_WORLD && !q) {
    buf_str(o, "<div class=\"no\">Nothing is selected</div>");
    return;
  }
  if (t == T_OBJ) {
    V3 a, b;
    name_row(o, data_icon(d), "n-obj", q->name);
    row3(o, _("Location"), O_OBJ, q->id, "location", 3, P_FLOAT);
    if (q->rotmode == 6) row3(o, _("Rotation (quaternion)"), O_OBJ, q->id, "rotation_quaternion", 4, P_FLOAT);
    else row3(o, _("Rotation"), O_OBJ, q->id, "rotation_euler", 3, P_ANGLE);
    row3(o, _("Scale factors"), O_OBJ, q->id, "scale", 3, P_FLOAT);
    if (q->ev && q->ev->nv && pm_bounds(q->ev, &a, &b)) (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("Size %s × %s × %s m"), nf((b.x - a.x) * vlen(col3(&q->world, 0))), nf((b.y - a.y) * vlen(col3(&q->world, 1))), nf((b.z - a.z) * vlen(col3(&q->world, 2)))), buf_fmt(o, "</div>"));
    head(o, _("Relations and display"));
    {
      const Obj *p = obj_get(sc, q->parent);
      buf_str(o, "<div class=\"fr\"><div class=\"fk\">Parent</div><div class=\"ln\" translate=\"no\">"), hesc(o, p ? p->name : _("(none)")), buf_str(o, "</div></div>");
    }
    row(o, _("Display as"), O_OBJ, q->id, "display", 0, P_ENUM, "Textured|Wire|Bounds");
    row(o, _("Rotation order"), O_OBJ, q->id, "rotation_mode", 0, P_ENUM, "XYZ|XZY|YXZ|YZX|ZXY|ZYX|Quaternion");
    row(o, _("Hide in renders"), O_OBJ, q->id, "hide_render", 0, P_BOOL, NULL);
    head(o, _("Constraints"));
    stack(o, q, 1);
    btn(o, "u-con", _("Add"), 0xf055, 0);
  }
  if (t == T_MOD) {
    if (!d || (d->kind != D_MESH && d->kind != D_CURVE && d->kind != D_TEXT)) buf_str(o, "<div class=\"no\">Select an object with a shape</div>");
    else btn(o, "u-mod", _("Add modifier"), 0xf055, 0), stack(o, q, 0);
  }
  if (t == T_MAT) {
    Mtl *m = cur_mat();
    if (!d || d->kind == D_LIGHT || d->kind == D_CAMERA) buf_str(o, "<div class=\"no\">Select an object with a shape</div>");
    else {
      buf_str(o, "<div class=\"sl\">");
      FOR(i, d->nmat) {
        const Mtl *k = mat_get(sc, d->mat[i]);
        buf_fmt(o, "<div class=\"rw%s\" id=\"s-%d\" onclick=\"cmd\"><span class=\"sw\" style=\"background:#%06x\"></span><span class=\"ml\" translate=\"no\">", i == g_slotm ? " on" : "", i, k ? rgb_of(k->view[0], k->view[1], k->view[2]) : 0x888888), hesc(o, k ? k->name : _("(none)")), buf_str(o, "</span></div>");
      }
      buf_str(o, "</div><div class=\"bs\">");
      btn(o, "mt-new", _("New"), 0xf055, 0), btn(o, "mt-pick", _("Choose"), 0xf0d7, 0);
      if (d->nmat) btn(o, "mt-del", _("Take off"), 0xf056, 0);
      if (d->nmat && g_mode == MD_EDIT) btn(o, "mt-set", _("Assign to the selected faces"), 0xf00c, 0);
      buf_str(o, "</div>");
      if (m) {
        int p = mat_shader(m);
        name_row(o, 0xf53f, "n-mat", m->name);
        if (p >= 0) {
          node_rows(o, O_MAT, m, p, 1);
          buf_str(o, "<div class=\"bs\">"), btn(o, "u-tex", _("Texture"), 0xf03e, 0);
          if (m->n[p].in[0].from >= 0) btn(o, "tx-off", _("Take off"), 0xf00d, 0);
          buf_str(o, "</div>");
          if (m->n[p].in[0].from >= 0) node_rows(o, O_MAT, m, m->n[p].in[0].from, ~0u);
          node_rows(o, O_MAT, m, p, 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 14 | 1u << 15 | 1u << 16 | 1u << 19 | 1u << 22 | 1u << 23);
        }
        buf_str(o, "<div class=\"bs\">"), btn(o, "nodes", g_nodes ? _("Hide nodes") : _("All nodes"), 0xe4e2, g_nodes), buf_str(o, "</div>");
        if (g_nodes || p < 0) FOR(i, m->nn) {
            buf_str(o, "<div class=\"bx\"><div class=\"bh\"><span class=\"bt\">"), hesc(o, node_def[m->n[i].type].label), buf_str(o, "</span></div>");
            node_rows(o, O_MAT, m, i, ~0u);
            buf_str(o, "</div>");
          }
      }
    }
  }
  if (t == T_DATA) {
    if (!d) buf_str(o, "<div class=\"no\">Empties have no data</div>");
    else if (d->kind == D_LIGHT) {
      row(o, _("Kind"), O_DATA, d->id, "type", 0, P_ENUM, "Point lamp|Sun lamp|Spot lamp|Area lamp");
      row(o, _("Colour"), O_DATA, d->id, "color", 0, P_COLOR, NULL);
      row(o, d->light == L_SUN ? _("Strength") : _("Power (W)"), O_DATA, d->id, "energy", 0, P_FLOAT, NULL);
      if (d->light == L_SUN) row(o, _("Angle"), O_DATA, d->id, "angle", 0, P_ANGLE, NULL);
      else if (d->light != L_AREA) row(o, _("Radius"), O_DATA, d->id, "shadow_soft_size", 0, P_FLOAT, NULL);
      if (d->light == L_SPOT) row(o, _("Angular size"), O_DATA, d->id, "spot_size", 0, P_ANGLE, NULL), row(o, _("Blur"), O_DATA, d->id, "spot_blend", 0, P_FLOAT, NULL);
      if (d->light == L_AREA) row(o, _("Form"), O_DATA, d->id, "shape", 0, P_ENUM, "Square|Rectangle|Circle|Ellipse"), row(o, _("Extent"), O_DATA, d->id, "size", 0, P_FLOAT, NULL);
      if (d->light == L_AREA && (d->shape & 1)) row(o, _("Size Y"), O_DATA, d->id, "size_y", 0, P_FLOAT, NULL);
    }
    else if (d->kind == D_CAMERA) {
      row(o, _("Orthographic"), O_DATA, d->id, "ortho", 0, P_BOOL, NULL);
      if (d->ortho) row(o, _("Orthographic width"), O_DATA, d->id, "ortho_scale", 0, P_FLOAT, NULL);
      else row(o, _("Focal length (mm)"), O_DATA, d->id, "lens", 0, P_FLOAT, NULL), row(o, _("Sensor (mm)"), O_DATA, d->id, "sensor_width", 0, P_FLOAT, NULL);
      row(o, _("Shift X"), O_DATA, d->id, "shift", 0, P_FLOAT, NULL), row(o, _("Shift Y"), O_DATA, d->id, "shift", 1, P_FLOAT, NULL);
      row(o, _("Clip start"), O_DATA, d->id, "clip_start", 0, P_FLOAT, NULL), row(o, _("Clip end"), O_DATA, d->id, "clip_end", 0, P_FLOAT, NULL);
      row(o, _("Depth of field"), O_DATA, d->id, "use_dof", 0, P_BOOL, NULL);
      if (d->dof) row(o, _("Focus object"), O_DATA, d->id, "focus_object", 0, P_OBJ, NULL), row(o, _("Focus distance"), O_DATA, d->id, "focus_distance", 0, P_FLOAT, NULL), row(o, _("F-stop"), O_DATA, d->id, "aperture_fstop", 0, P_FLOAT, NULL);
      buf_str(o, "<div class=\"bs\">"), btn(o, "v-camhere", _("Match the current view"), 0xf332, 0), buf_str(o, "</div>");
    }
    else if (d->kind == D_MESH) {
      static const struct { const char *c, *l; } b[] = { { "o:shade_smooth", "Smooth" }, { "o:shade_auto", "Auto smooth" }, { "o:shade_flat", "Flat" } }, u[] = { { "o:uv_smart_project", "Smart unwrap" }, { "o:uv_cube", "Cube" }, { "o:uv_cylinder", "Tube" }, { "o:uv_sphere", "Sphere" } };
      (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("Vertices %d, edges %d, faces %d"), d->m->nv, d->m->ne, d->m->nf), buf_fmt(o, "</div>"));
      if (data_users(sc, d->id) > 1) (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("Objects sharing it: %d"), data_users(sc, d->id)), buf_fmt(o, "</div>"));
      head(o, _("Shading type")), buf_str(o, "<div class=\"bs\">");
      FOR(i, COUNT(b)) btn(o, b[i].c, b[i].l, 0, 0);
      buf_str(o, "</div>"), head(o, "UV"), (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("UV map: %s"), d->m->uv ? _("there is one") : _("there is none")), buf_fmt(o, "</div><div class=\"bs\">"));
      FOR(i, COUNT(u)) btn(o, u[i].c, u[i].l, 0, 0);
      buf_str(o, "</div>");
    }
    else {
      if (d->kind == D_TEXT) {
        buf_str(o, "<div class=\"no\" translate=\"no\">"), hesc(o, d->text ? d->text : ""), buf_str(o, "</div><div class=\"bs\">");
        btn(o, "c-text", _("Edit the text"), 0xf044, 0), buf_str(o, "</div>");
        row(o, _("Extent"), O_DATA, d->id, "size", 0, P_FLOAT, NULL), row(o, _("Justification"), O_DATA, d->id, "align", 0, P_ENUM, "Left|Centre|Right");
      }
      else row(o, _("3D curve"), O_DATA, d->id, "dim3", 0, P_BOOL, NULL);
      row(o, _("Resolution"), O_DATA, d->id, "resolution_u", 0, P_INT, NULL), row(o, _("Extrude"), O_DATA, d->id, "extrude", 0, P_FLOAT, NULL);
      row(o, _("Bevel depth"), O_DATA, d->id, "bevel_depth", 0, P_FLOAT, NULL), row(o, _("Bevel segments"), O_DATA, d->id, "bevel_resolution", 0, P_INT, NULL), row(o, _("Close the ends"), O_DATA, d->id, "use_fill_caps", 0, P_BOOL, NULL);
      buf_str(o, "<div class=\"bs\">"), btn(o, "o:convert", _("Convert to mesh"), 0xf1b2, 0), buf_str(o, "</div>");
    }
  }
  if (t == T_WORLD) {
    int b = world_node("ShaderNodeBackground"), k = b >= 0 ? sc->world.n[b].in[0].from : -1;
    head(o, _("World (light all around)"));
    if (b >= 0) node_rows(o, O_WORLD, &sc->world, b, 3);
    buf_str(o, "<div class=\"bs\">"), btn(o, "w-plain", _("Single colour"), 0, k < 0), btn(o, "w-sky", _("Sky"), 0xf185, k >= 0 && !strcmp(node_def[sc->world.n[k].type].id, "ShaderNodeTexSky")), btn(o, "w-env", _("Image (HDRI)…"), 0xf03e, k >= 0 && !strcmp(node_def[sc->world.n[k].type].id, "ShaderNodeTexEnvironment")), buf_str(o, "</div>");
    if (k >= 0) node_rows(o, O_WORLD, &sc->world, k, 1u << 31);
  }
  if (t == T_RENDER) {
    buf_str(o, "<div class=\"bs\">"), btn(o, "c-render", _("Render"), 0xf03e, 0), btn(o, "c-seq", _("Animation…"), 0xf008, 0), buf_str(o, "</div>");
    row(o, _("Method"), O_SCENE, 0, "engine", 0, P_ENUM, "Fine (like Cycles)|Fast|Solid shading"), row(o, _("Samples"), O_SCENE, 0, "samples", 0, P_INT, NULL), row(o, _("Bounces"), O_SCENE, 0, "bounces", 0, P_INT, NULL);
    row(o, _("Denoise"), O_SCENE, 0, "denoise", 0, P_BOOL, NULL), row(o, _("Transparent background"), O_SCENE, 0, "film_transparent", 0, P_BOOL, NULL);
    head(o, _("Output")), row(o, _("Width"), O_SCENE, 0, "resolution_x", 0, P_INT, NULL), row(o, _("Height"), O_SCENE, 0, "resolution_y", 0, P_INT, NULL), row(o, "%", O_SCENE, 0, "resolution_percentage", 0, P_INT, NULL);
    row(o, _("First frame"), O_SCENE, 0, "frame_start", 0, P_INT, NULL), row(o, _("Last frame"), O_SCENE, 0, "frame_end", 0, P_INT, NULL), row(o, _("Per second"), O_SCENE, 0, "fps", 0, P_INT, NULL);
    head(o, _("Colour")), row(o, _("View transform"), O_SCENE, 0, "view_transform", 0, P_ENUM, "Standard|AgX|Filmic"), row(o, _("Exposure"), O_SCENE, 0, "exposure", 0, P_FLOAT, NULL), row(o, _("Gamma"), O_SCENE, 0, "gamma", 0, P_FLOAT, NULL);
  }
}
static void row_put(Row *r, int idx, double v) {
  if (r->kind == P_INT) v = floor(v + .5);
  if (r->own == O_SCENE) {                                   /* what would make no sense */
    if (strstr(r->path, "resolution_") == r->path) v = CLAMP(v, 1, 16384);
    if (!strcmp(r->path, "samples") || !strcmp(r->path, "fps")) v = CLAMP(v, 1, 100000);
    if (!strcmp(r->path, "bounces")) v = CLAMP(v, 0, 64);
    if (!strcmp(r->path, "gamma")) v = CLAMP(v, .05, 10);
  }
  prop_set(sc, r->own, r->id, r->path, idx, v);
  if (r->own == O_MAT) {                                     /* the solid view shows the same colour */
    Mtl *m = mat_get(sc, r->id);
    int p = m ? mat_shader(m) : -1;
    if (p >= 0) FOR(k, 3) m->view[k] = m->n[p].in[0].v[k];
  }
  if (g_autokey && keyed(r)) fc_key(anim_curve(sc, r->own, r->id, r->path, idx, 1), sc->set.frame, v, -1);
  if (r->own == O_SCENE && sc->set.end < sc->set.start) sc->set.end = sc->set.start;
}
static double calc(const char *s, char **e);
static double calc_a(const char *s, char **e) {              /* numbers may be sums: 1/3, 2*(4+1) */
  double v;
  while (*s == ' ') s++;
  if (*s == '-') return -calc_a(s + 1, e);
  if (*s == '(') {
    v = calc(s + 1, e);
    if (**e == ')') ++*e;
  }
  else if (!strncmp(s, "pi", 2)) v = M_PI, *e = (char *)s + 2;
  else v = strtod(s, e);
  while (**e == ' ') ++*e;
  return v;
}
static double calc_m(const char *s, char **e) {
  double v = calc_a(s, e);
  while (**e == '*' || **e == '/') {
    int c = **e;
    double w = calc_a(*e + 1, e);
    v = c == '*' ? v * w : v / w;
  }
  return v;
}
static double calc(const char *s, char **e) {
  double v = calc_m(s, e);
  while (**e == '+' || **e == '-') {
    int c = **e;
    double w = calc_m(*e + 1, e);
    v = c == '+' ? v + w : v - w;
  }
  return v;
}
static int calc_ok(const char *s, double *v) {
  char *e;
  *v = calc(s, &e);
  return e != s && !*e && isfinite(*v);
}
static void rename_to(int own, int id, char *name, const char *v) {
  if (!*v || !strcmp(v, name)) return;
  snprintf(name, 64, "%s", v);
  unique_name(sc, own, id, name);
  commit(_("Rename"));
}
static void panel_poll(void) {                               /* takes over what was typed as soon as the field is left */
  static unsigned at;
  int f = luna_focused_element(), n = nrw;
  char id[16];
  if (Q.kind || M.kind == M_SCRUB || (++at & 3)) return;
  FOR(i, n) {
    Row *r = &rw[i];
    int e;
    double v;
    if (r->kind == P_BOOL || r->kind == P_ENUM || r->kind == P_OBJ || r->kind == P_COLOR) continue;
    snprintf(id, sizeof id, "i-%d", i);
    e = by_id(id);
    if (e < 0 || e == f || !strcmp(luna_get_value(e), r->was)) continue;
    if (calc_ok(luna_get_value(e), &v)) {
      row_put(r, r->idx, r->kind == P_ANGLE ? v * DEG : v);
      update(), commit(_("Change value"));
    }
    else {
      luna_set_value(e, r->was);
      toast(_("Enter a number"));
    }
    return;
  }
  if (g_tab == T_OBJ && active()) {
    int e = by_id("n-obj");
    if (e >= 0 && e != f) rename_to(O_OBJ, active()->id, active()->name, luna_get_value(e));
  }
  if (g_tab == T_MAT && cur_mat()) {
    int e = by_id("n-mat");
    if (e >= 0 && e != f) rename_to(O_MAT, cur_mat()->id, cur_mat()->name, luna_get_value(e));
  }
}

/* ── the list of objects ───────────────────────────────────────────── */
static void tree_obj(Buf *o, const Obj *q, int deep, int *n) {
  const Data *d = data_get(sc, q->data);
  if (++*n > 400 || deep > 40) return;
  buf_fmt(o, "<div class=\"rw%s%s%s\"><div class=\"rl\" id=\"o-%d\" onclick=\"cmd\" style=\"padding-left:%dpx\"><span class=\"ic\">%s</span><span class=\"ml\" translate=\"no\">", q->sel ? " on" : "", q->id == sc->active && q->sel ? " act" : "", obj_shown(sc, q, 0) ? "" : " hid", q->id, 6 + deep * 12, ic(data_icon(d)));
  hesc(o, q->name);
  buf_fmt(o, "</span></div><div class=\"ey\" id=\"oe-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"ey\" id=\"or-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div></div>", q->id, _("View"), ic(q->hide ? 0xf070 : 0xf06e), q->id, _("Render"), ic(q->hide_render ? 0xf05e : 0xf030));
  FOR(i, sc->no) if (sc->o[i].parent == q->id) tree_obj(o, &sc->o[i], deep + 1, n);
}
static void tree_coll(Buf *o, int id, int deep, int *n) {
  FOR(i, sc->nc) {
    const Coll *c = &sc->c[i];
    if (c->parent != id || deep > 20) continue;
    buf_fmt(o, "<div class=\"rw%s\"><div class=\"rl cl\" id=\"cl-%d\" onclick=\"cmd\" style=\"padding-left:%dpx\"><span class=\"ic\">%s</span><span class=\"ml\" translate=\"no\">", coll_shown(sc, c->id, 0) ? "" : " hid", c->id, 6 + deep * 12, ic(c->id == sc->coll ? 0xf07c : 0xf07b));
    hesc(o, c->name);
    buf_fmt(o, "</span></div><div class=\"ey\" id=\"ce-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"ey\" id=\"cr-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div></div>", c->id, _("View"), ic(c->hide ? 0xf070 : 0xf06e), c->id, _("Render"), ic(c->hide_render ? 0xf05e : 0xf030));
    FOR(k, sc->no) if (sc->o[k].coll == c->id && !obj_get(sc, sc->o[k].parent)) tree_obj(o, &sc->o[k], deep + 1, n);
    tree_coll(o, c->id, deep + 1, n);
  }
}
static void tree_html(Buf *o) {
  int n = 0;
  buf_str(o, "");
  tree_coll(o, 0, 0, &n);
  if (n > 400) (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("and %d more"), sc->no - 400), buf_fmt(o, "</div>"));
}
/* ── every command: for menus, the bar and keys ────────────────────── */
/* "o:op:{json}" is done to the objects, "e:op:{json}" to the mesh in edit mode, "a:type:{json}" adds something */
static const struct { const char *id, *label, *key; int icon; const char *menu; } cmds[] = {
  { "c-new", "New", "^N", 0xf15b, "file" }, { "c-open", "Open…", "^O", 0xf07c, "file" }, { "c-save", "Save", "^S", 0xf0c7, "file" }, { "c-saveas", "Save as…", "^!S", 0, "file" }, { "", "", "", 0, "file" }, { "c-import", "Import (glTF, OBJ, STL, PLY, STEP, FreeCAD)…", "", 0xf56f, "file" }, { "c-export", "Export…", "^E", 0xf56e, "file" }, { "", "", "", 0, "file" }, { "c-quit", "Quit", "^Q", 0, "file" },
  { "c-undo", "Undo", "^Z", 0xf0e2, "edit" }, { "c-redo", "Redo", "^!Z", 0xf01e, "edit" }, { "c-last", "Adjust the last operation…", "F9", 0xf1de, "edit" }, { "", "", "", 0, "edit" }, { "c-dup", "Duplicate", "!D", 0xf24d, "edit" }, { "c-del", "Delete", "X", 0xf1f8, "edit" }, { "c-all", "Select / deselect all", "A", 0, "edit" }, { "c-inv", "Invert selection", "^I", 0, "edit" }, { "", "", "", 0, "edit" }, { "c-script", "Python script…", "", 0xf121, "edit" }, { "c-mcp", "MCP server (connects Claude)…", "", 0xf1e6, "edit" },
  { "c-human", "Human (cute)…", "", 0xf1ae, "add" }, { "", "", "", 0, "add" }, { "a:cube", "Cube", "", 0xf1b2, "add" }, { "a:uv_sphere", "UV sphere", "", 0xf111, "add" }, { "a:ico_sphere", "Ico sphere", "", 0xf3a5, "add" }, { "a:cylinder", "Cylinder", "", 0xf1c0, "add" }, { "a:cone", "Cone", "", 0xf0d8, "add" }, { "a:torus", "Torus", "", 0xf1ce, "add" }, { "a:plane", "Plane", "", 0xf0c8, "add" }, { "a:grid", "Grid", "", 0xf00a, "add" }, { "a:circle", "Circle", "", 0xf10c, "add" }, { "a:monkey", "Monkey", "", 0xf118, "add" }, { "", "", "", 0, "add" }, { "a:bezier_curve", "Bézier curve", "", 0xf55b, "add" }, { "a:bezier_circle", "Bézier circle", "", 0xf10c, "add" }, { "a:nurbs_path", "Path", "", 0xf55b, "add" }, { "a:text", "Text", "", 0xf031, "add" }, { "", "", "", 0, "add" }, { "a:light:{\"kind\":\"POINT\",\"energy\":1000}", "Point light", "", 0xf0eb, "add" }, { "a:light:{\"kind\":\"SUN\",\"energy\":3}", "Sun light", "", 0xf185, "add" }, { "a:light:{\"kind\":\"SPOT\",\"energy\":1000}", "Spot light", "", 0xf0eb, "add" }, { "a:light:{\"kind\":\"AREA\",\"energy\":500,\"radius\":2}", "Area light", "", 0xf0eb, "add" }, { "a:camera", "Camera", "", 0xf03d, "add" }, { "a:empty", "Empty", "", 0xf05b, "add" },
  { "q-1", "Move", "G", 0xf0b2, "obj" }, { "q-2", "Rotation", "R", 0xf2f1, "obj" }, { "q-3", "Scale", "S", 0xf424, "obj" }, { "", "", "", 0, "obj" }, { "o:shade_smooth", "Shade smooth", "", 0xf111, "obj" }, { "o:shade_auto", "Auto smooth", "", 0, "obj" }, { "o:shade_flat", "Shade flat", "", 0xf0c8, "obj" }, { "", "", "", 0, "obj" }, { "o:join", "Join objects", "^J", 0xf247, "obj" }, { "o:separate", "Separate loose parts", "", 0xf248, "obj" }, { "o:duplicate:{\"linked\":1}", "Linked duplicate", "", 0, "obj" }, { "o:convert", "Convert to mesh", "", 0xf1b2, "obj" }, { "", "", "", 0, "obj" }, { "o:parent_set", "Set parent (the last selected)", "^P", 0xf0c1, "obj" }, { "o:parent_clear", "Clear parent", "", 0xf127, "obj" }, { "c-coll", "Move to a new collection", "M", 0xf07b, "obj" }, { "", "", "", 0, "obj" }, { "u-boo", "Boolean…", "", 0xf5fd, "obj" }, { "o:transform_apply", "Apply all transforms", "^A", 0, "obj" }, { "o:transform_apply:{\"location\":0,\"rotation\":0}", "Apply scale", "", 0, "obj" }, { "o:transform_clear", "Reset the transform", "", 0, "obj" }, { "o:origin_set", "Origin to the centre of the shape", "", 0, "obj" }, { "o:origin_set:{\"type\":\"GEOMETRY_ORIGIN\"}", "Shape to the origin", "", 0, "obj" }, { "", "", "", 0, "obj" }, { "c-key", "Insert keyframe", "I", 0xf3a5, "obj" }, { "c-unkey", "Delete keyframe", "", 0, "obj" }, { "c-unanim", "Delete the whole animation", "", 0, "obj" }, { "", "", "", 0, "obj" }, { "c-hide", "Hide", "H", 0xf070, "obj" }, { "c-reveal", "Show all", "", 0xf06e, "obj" }, { "c-tocur", "Selection to the 3D cursor", "", 0, "obj" },
  { "x-1", "Extrude", "E", 0xf062, "mesh" }, { "x-6", "Extrude one by one", "", 0, "mesh" }, { "x-2", "Inset faces", "I", 0xf49e, "mesh" }, { "x-3", "Bevel", "^B", 0xf5ee, "mesh" }, { "x-4", "Loop cut", "^R", 0xf0db, "mesh" }, { "x-5", "Shrink / fatten", "", 0xf424, "mesh" }, { "", "", "", 0, "mesh" }, { "e:subdivide", "Subdivide", "", 0xf84c, "mesh" }, { "e:edge_face_add", "Make edge / face", "F", 0xf0fe, "mesh" }, { "e:bridge_edge_loops", "Bridge edge loops", "", 0, "mesh" }, { "u-merge", "Merge…", "M", 0xf066, "mesh" }, { "e:split", "Split off", "", 0, "mesh" }, { "c-sep", "Separate into another object", "P", 0xf248, "mesh" }, { "e:spin:{\"steps\":24,\"angle\":6.2831853}", "Spin (about Z)", "", 0xf2f1, "mesh" }, { "e:poke", "Poke faces", "", 0, "mesh" }, { "", "", "", 0, "mesh" }, { "e:quads_convert_to_tris", "Triangulate", "", 0, "mesh" }, { "e:tris_convert_to_quads", "Triangles to quads", "", 0, "mesh" }, { "e:normals_make_consistent", "Make the normals consistent", "!N", 0, "mesh" }, { "e:flip_normals", "Flip the normals", "", 0, "mesh" }, { "e:vertices_smooth", "Smooth vertices", "", 0, "mesh" }, { "e:shade_smooth", "Smooth", "", 0, "mesh" }, { "e:shade_flat", "Flat", "", 0, "mesh" }, { "e:solidify:{\"thickness\":0.1}", "Give thickness", "", 0, "mesh" }, { "e:wireframe:{\"thickness\":0.05}", "Wireframe", "", 0, "mesh" }, { "e:symmetrize", "Symmetrise (+X → -X)", "", 0, "mesh" }, { "e:convex_hull", "Convex hull", "", 0, "mesh" }, { "", "", "", 0, "mesh" }, { "e:select_linked", "Select linked", "L", 0, "mesh" }, { "e:select_more", "Grow the selection", "", 0, "mesh" }, { "e:select_less", "Shrink the selection", "", 0, "mesh" }, { "e:select_random:{\"ratio\":0.5}", "Select at random", "", 0, "mesh" }, { "e:select_non_manifold", "Select the rims of holes", "", 0, "mesh" }, { "e:uv_smart_project:{\"selected\":1}", "UV: smart unwrap", "", 0, "mesh" }, { "e:remove_doubles:{\"threshold\":0.001}", "Merge close vertices", "", 0, "mesh" },
  { "v-cam", "View through the camera", "0", 0xf03d, "view" }, { "v-front", "Front view", "1", 0, "view" }, { "v-right", "Right", "3", 0, "view" }, { "v-top", "Top", "7", 0, "view" }, { "v-back", "Back view", "", 0, "view" }, { "v-left", "Left", "", 0, "view" }, { "v-bottom", "Bottom", "", 0, "view" }, { "v-persp", "Perspective", "5", 0, "view" }, { "", "", "", 0, "view" }, { "v-sel", "Zoom to the selection", ".", 0xf065, "view" }, { "v-all", "Show everything", "Home", 0xf065, "view" }, { "v-camhere", "Camera to the current view", "", 0xf332, "view" }, { "", "", "", 0, "view" }, { "sh-1", "Solid view", "", 0, "view" }, { "sh-2", "Material view", "", 0, "view" }, { "sh-0", "Rendered view", "", 0, "view" }, { "sh-3", "Wireframe", "", 0, "view" }, { "v-xray", "X-ray", "", 0, "view" }, { "v-over", "Show the grid and outlines", "", 0, "view" }, { "v-side", "Side panel", "N", 0, "view" }, { "c-cur0", "3D cursor to the origin", "", 0, "view" },
  { "c-render", "Render image", "F12", 0xf03e, "render" }, { "c-seq", "Render animation (numbered PNG)…", "", 0xf008, "render" }, { "c-show", "Show the result", "F11", 0xf06e, "render" }, { "c-saveimg", "Save the result…", "", 0xf0c7, "render" }, { "c-stop", "Stop", "", 0xf28d, "render" }
};
static const char *const top_menus[][2] = { { "file", "File" }, { "edit", "Edit" }, { "add", "Add" }, { "obj", "Object" }, { "mesh", "Mesh" }, { "view", "View" }, { "render", "Render" } };
static int g_panel = 1;
static int cmd_on(const char *c) {
  if (!strncmp(c, "sh-", 3)) return g_shade == atoi(c + 3);
  return !strcmp(c, "v-persp") ? g_persp && !g_cam : !strcmp(c, "v-cam") ? g_cam : !strcmp(c, "v-xray") ? g_xray : !strcmp(c, "v-over") ? g_overlay : !strcmp(c, "v-side") ? g_panel : !strcmp(c, "c-show") ? R.show : 0;
}
static void menu_fill(const char *k) {
  FOR(i, COUNT(cmds)) if (!strcmp(cmds[i].menu, k) && !(MOBILE && !strcmp(cmds[i].id, "c-quit")) && !(!HAS_PY && (!strcmp(cmds[i].id, "c-mcp") || !strcmp(cmds[i].id, "c-script")))) mi(cmds[i].id, cmds[i].label, cmds[i].key, cmds[i].icon, cmd_on(cmds[i].id));
}
static void menu_for(const char *id) {
  Box b = el_box(by_id(id));
  char c[64];
  const char *k = id + 2;
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  g_nmenu = 0;
  menu_fill(k);
  if (!strcmp(k, "burger")) FOR(i, COUNT(top_menus)) {
      snprintf(c, sizeof c, "p-%s", top_menus[i][0]);
      mi(c, top_menus[i][1], "", 0xf105, 0);
    }
  if (!g_nmenu) return;
  menu_open(b.x, b.y + b.h + 2, 180);
  snprintf(g_from, sizeof g_from, "%s", id);
}
static const char *cmd_label(const char *c) {
  FOR(i, COUNT(cmds)) if (!strcmp(cmds[i].id, c)) return cmds[i].label;
  return _("Operations");
}

/* ── dialogs ───────────────────────────────────────────────────────── */
enum { DL_NONE, DL_INFO, DL_SAVE, DL_FILES, DL_EXPORT, DL_TEXT, DL_COLOR, DL_SCRIPT, DL_MCP, DL_HUMAN, DL_LAST, DL_NAME };
static char g_after[1100];
static void dlg_close(void) {
  if (g_dlg) {
    g_dlg = DL_NONE;
    show(E_BACK, 0);
    luna_remove_class(g_el[E_BACK], "clear");
    luna_focus_element(-1);
    touch();
  }
}
static void dlg_head(Buf *o, const char *t) {
  menu_close();
  buf_str(o, "<div class=\"dt\">"), hesc(o, t), buf_str(o, "</div>");
}
static void dlg_in(Buf *o, const char *label, const char *id, const char *val) {
  buf_str(o, "<div class=\"fd\"><div class=\"dl\">"), hesc(o, label);
  buf_fmt(o, "</div><input class=\"di\" type=\"text\" id=\"%s\" value=\"", id);
  hesc(o, val);
  buf_str(o, "\"></div>");
}
static const char *g_area;                                   /* what the large field starts with */
static void dlg_open(int kind, Buf *o, const char *ok, const char *mid, const char *focus) {
  int e;
  buf_str(o, "<div class=\"dr\">");
  if (mid) buf_fmt(o, "<div class=\"btn\" id=\"d-mid\" onclick=\"cmd\">%s</div>", mid);
  if (kind != DL_INFO && kind != DL_MCP && kind != DL_COLOR) buf_fmt(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">%s</div>", kind == DL_SCRIPT ? _("Close") : _("Cancel"));
  if (ok) buf_fmt(o, "<div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div>", ok);
  buf_str(o, "</div>");
  g_dlg = kind;
  html(E_DLG, o->p);
  free(o->p);
  if (kind == DL_HUMAN || kind == DL_COLOR || kind == DL_LAST) luna_add_class(g_el[E_BACK], "clear");
  else luna_remove_class(g_el[E_BACK], "clear");
  if (kind == DL_SCRIPT) luna_add_class(g_el[E_DLG], "wide_");
  else luna_remove_class(g_el[E_DLG], "wide_");
  show(E_BACK, 1);
  e = focus ? by_id(focus) : -1;
  luna_focus_element(e);
  if ((kind == DL_SCRIPT || kind == DL_TEXT) && e >= 0) luna_set_value(e, g_area ? g_area : "");
  else if (e >= 0) luna_input_select_all(e);
  redraw();
}
static void lines_html(Buf *o, const char *msg) {
  const char *s, *e;
  for (s = msg; *s; s = *e ? e + 1 : e) {
    char t[700];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(o, "<div class=\"dm\">"), hesc(o, t), buf_str(o, "</div>");
  }
}
static void info(const char *title, const char *msg) {
  Buf o = {0};
  dlg_head(&o, title);
  lines_html(&o, msg);
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
static void segs(Buf *o, const char *id, const char *const *w, const char *const *l, int n, const char *cur) {
  buf_str(o, "<div class=\"segs\">");
  FOR(i, n) buf_fmt(o, "<div class=\"seg%s\" id=\"%s-%s\" onclick=\"cmd\">%s</div>", !strcmp(w[i], cur) ? " on" : "", id, w[i], l[i]);
  buf_str(o, "</div>");
}

/* a little person: every choice is shown at once */
static struct { char v[5][12]; int col[4]; char size[16]; int mai; } H = { { "bob", "tee", "wave", "smile", "none" }, { 0, 0, 0, 0 }, "1.6", 0 };
static const struct { const char *label, *key, *w[8], *l[8]; } hum_ch[9] = {
  { "Hairstyle", "hair", { "short", "bob", "long", "twin", "pony" }, { "Short hair", "Bob", "Long hair", "Twin tails", "Ponytail" } }, { "Clothes", "outfit", { "tee", "dress", "hoodie" }, { "T-shirt", "Dress", "Hoodie" } },
  { "Pose", "pose", { "stand", "wave", "banzai", "walk", "sit" }, { "Stand", "Wave hello", "Hands up", "Walk", "Sit" } }, { "Expression", "face", { "smile", "open", "wink", "calm" }, { "Smile", "Open mouth", "Wink", "Gentle" } }, { "Motion", "motion", { "none", "walk", "wave", "bounce" }, { "None", "Walk", "Wave hello", "Bounce" } },
  /* the last four for Mai */
  { "Pose", "pose", { "chest", "stand", "hands", "wave", "banzai", "walk", "sit" }, { "Hand on the chest", "Stand", "Both hands on the chest", "Wave hello", "Hands up", "Walk", "Sit" } }, { "Expression", "face", { "open", "happy", "shy", "surprise", "puru", "smile", "wink", "calm" }, { "Laugh", "Beaming", "Shy", "Surprised", "Trembling", "Soft smile", "Wink", "Gentle" } }, { "Motion", "motion", { "none", "walk", "wave", "bounce", "puru" }, { "None", "Walk", "Wave hello", "Bounce", "Trembling" } },
  { "Clothes", "outfit", { "casual", "sailor" }, { "Casual clothes", "Sailor uniform" } } };
static const struct { const char *label, *key; double c[7][3]; } hum_col[4] = {
  { "Hair", "hair_color", { { .16, .065, .03 }, { .02, .015, .02 }, { .5, .22, .07 }, { .85, .55, .2 }, { .75, .2, .32 }, { .16, .3, .75 }, { .7, .7, .76 } } }, { "Skin", "skin_color", { { .93, .62, .47 }, { .97, .74, .62 }, { .8, .47, .3 }, { .5, .25, .14 }, { .24, .11, .06 }, { .13, .06, .035 }, { .9, .66, .52 } } },
  { "Top", "top_color", { { .95, .42, .2 }, { .9, .16, .2 }, { .15, .45, .85 }, { .2, .62, .35 }, { .95, .5, .62 }, { .92, .9, .86 }, { .1, .1, .14 } } }, { "Bottom", "bottom_color", { { .07, .15, .36 }, { .1, .1, .12 }, { .55, .4, .24 }, { .7, .7, .7 }, { .55, .12, .2 }, { .2, .4, .3 }, { .9, .75, .3 } } } };
static void human_make(void) {                               /* what was there before the dialog, and the person */
  char err[300] = "";
  Buf a = {0};
  J *j;
  double h, x = 0;
  V3 at;
  if (!calc_ok(H.size, &h) || h <= 0) h = 1.6;
  scene_to(scene_copy(U[g_iu].s));
  at = V3A(sc->cursor);
  FOR(k, 20) FOR(i, sc->no) {                                /* beside what stands there already */
    const Obj *q = &sc->o[i];
    V3 lo = v3(1e300, 1e300, 1e300), hi = vmul(lo, -1);
    int any = 0;
    if (!q->ev || !q->ev->nv || !obj_shown(sc, q, 0) || q->ev->nv > 200000) continue;
    FOR(z, q->ev->nv) more(&lo, &hi, mat_pt(&q->world, q->ev->v[z])), any = 1;
    if (any && hi.z - lo.z > h * .05 && lo.x < at.x + x + h * .3 && hi.x > at.x + x - h * .3 && lo.y < at.y + h * .2 && hi.y > at.y - h * .2 && lo.z < at.z + h && hi.z > at.z + .02) x = hi.x - at.x + h * .32;
  }
  buf_fmt(&a, "{\"type\":\"human\",\"height\":%.6g,\"location\":[%.6g,%.6g,%.6g]", h, at.x + x, at.y, at.z);
  if (H.mai) buf_str(&a, ",\"character\":\"mai\"");
  for (int i = H.mai ? 1 : 0; i < 5; i++) buf_fmt(&a, ",\"%s\":\"%s\"", hum_ch[i].key, H.v[i]);
  FOR(i, H.mai ? 0 : 4) if (H.col[i]) buf_fmt(&a, ",\"%s\":[%g,%g,%g]", hum_col[i].key, hum_col[i].c[H.col[i]][0], hum_col[i].c[H.col[i]][1], hum_col[i].c[H.col[i]][2]);
  buf_str(&a, "}");
  j = j_parse(a.p, a.n, err, sizeof err);
  if (!j || !scene_op(sc, "add", j, NULL, err, sizeof err)) toast(err);
  j_free(j), free(a.p);
  update();
}
static void human_dialog(int first) {
  Buf o = {0};
  if (first) {
    if (g_shade == ST_SOLID) g_shade = ST_MATERIAL;
    set_mode(MD_OBJECT);
    human_make();
    cam_go(cam_fit(cam_look(v3(-.35, -1, .16), v3(0, 0, 1)), 1));
  }
  dlg_head(&o, _("Add a cute human"));
  {
    static const char *const w[] = { "chibi", "mai" }, *const l[] = { "Original", "Mai" };
    buf_str(&o, "<div class=\"dl\">Figure</div>"), segs(&o, "h5", w, l, 2, w[H.mai]);
  }
  for (int i = H.mai ? 1 : 0; i < 5; i++) {
    char id[8];
    int n = 0, t = !H.mai ? i : i == 1 ? 8 : i + 3;
    while (n < 8 && hum_ch[t].w[n]) n++;
    snprintf(id, sizeof id, "h%d", i);
    buf_fmt(&o, "<div class=\"dl\">%s</div>", hum_ch[t].label);
    segs(&o, id, hum_ch[t].w, hum_ch[t].l, n, H.v[i]);
  }
  if (!H.mai) buf_str(&o, "<div class=\"dl\">Colour</div>");
  FOR(i, H.mai ? 0 : 4) {
    buf_fmt(&o, "<div class=\"cr\"><div class=\"cl_\">%s</div>", hum_col[i].label);
    FOR(k, 7) buf_fmt(&o, "<div class=\"cw%s\" id=\"hc-%d-%d\" onclick=\"cmd\" style=\"background:#%06x\"></div>", H.col[i] == k ? " on" : "", i, k, rgb_of(hum_col[i].c[k][0], hum_col[i].c[k][1], hum_col[i].c[k][2]));
    buf_str(&o, "</div>");
  }
  dlg_in(&o, _("Body height (m)"), "d-a", H.size);
  dlg_open(DL_HUMAN, &o, _("Add"), NULL, NULL);
}

/* colours */
static int g_colrow;
static void hsv(double h, double s, double v, double c[3]) {
  FOR(k, 3) {
    double a = fmod(h * 6 + (k == 0 ? 5 : k == 1 ? 3 : 1), 6);
    c[k] = v - v * s * CLAMP(fmin(a, 4 - a), 0, 1);
  }
}
static double lin(double c) {
  return c <= .04045 ? c / 12.92 : pow((c + .055) / 1.055, 2.4);
}
static void color_dialog(void) {
  Buf o = {0};
  char t[16];
  double c[3] = {0};
  const Row *r = &rw[g_colrow];
  FOR(k, 3) prop_get(sc, r->own, r->id, r->path, k, &c[k]);
  snprintf(t, sizeof t, "%06X", rgb_of(c[0], c[1], c[2]));
  dlg_head(&o, _("Colour"));
  FOR(y, 7) {
    buf_str(&o, "<div class=\"cg\">");
    FOR(x, 13) {
      double q[3];
      if (x == 12) hsv(0, 0, 1 - y / 6., q);
      else hsv(x / 12., y < 3 ? .25 + y * .28 : 1, y < 3 ? 1 : 1 - (y - 3) * .22, q);
      {
        unsigned h = (unsigned)(q[0] * 255 + .5) << 16 | (unsigned)(q[1] * 255 + .5) << 8 | (unsigned)(q[2] * 255 + .5);
        buf_fmt(&o, "<div class=\"cc\" id=\"hx-%06x\" onclick=\"cmd\" style=\"background:#%06x\"></div>", h, h);
      }
    }
    buf_str(&o, "</div>");
  }
  buf_fmt(&o, "<div class=\"cols\"><div class=\"cp\" style=\"background:#%s\"></div>", t);
  dlg_in(&o, _("Hex (RRGGBB)"), "d-a", t);
  buf_str(&o, "</div>");
  dlg_open(DL_COLOR, &o, "OK", NULL, NULL);
}
static void color_put(unsigned h) {
  Row *r = &rw[g_colrow];
  FOR(k, 3) row_put(r, k, lin((h >> (16 - 8 * k) & 255) / 255.));
  update(), commit(_("Change colour"));
}

/* the last operation once more, with other values */
static struct { char cmd[200], label[80], op[40]; int step; } L;
static const struct { const char *op, *key; } last_def[] = {
  { "cube", "size=2" }, { "plane", "size=2" }, { "monkey", "size=2" }, { "grid", "size=2|x_subdivisions=10|y_subdivisions=10" }, { "circle", "vertices=32|radius=1" }, { "uv_sphere", "segments=32|ring_count=16|radius=1" }, { "ico_sphere", "subdivisions=2|radius=1" }, { "cylinder", "vertices=32|radius=1|depth=2" }, { "cone", "vertices=32|radius1=1|radius2=0|depth=2" }, { "torus", "major_radius=1|minor_radius=0.25|major_segments=48|minor_segments=12" }, { "bezier_curve", "radius=1" }, { "bezier_circle", "radius=1" }, { "nurbs_path", "radius=1" }, { "light", "energy=1000|radius=0.1" },
  { "bevel", "offset=0.1|segments=1" }, { "inset", "thickness=0.1|depth=0" }, { "subdivide", "number_cuts=1|smoothness=0" }, { "spin", "steps=24|angle=6.2831853" }, { "vertices_smooth", "factor=0.5|repeat=1" }, { "solidify", "thickness=0.1" }, { "wireframe", "thickness=0.05" }, { "remove_doubles", "threshold=0.001" }, { "select_random", "ratio=0.5|seed=0" }, { "uv_smart_project", "angle=1.1519|margin=0.01" }, { "uv_cube", "size=1" }, { "shade_auto", "angle=0.5236" }, { "poke", "offset=0" }, { "tris_convert_to_quads", "face_threshold=0.698" }, { "symmetrize", "axis=0|negative=0" }, { "dissolve_limited", "angle_limit=0.0873" } };
static const char *last_ja(const char *k) {
  static const char *const t[][2] = { { "size", "Size (m)" }, { "x_subdivisions", "Divisions in X" }, { "y_subdivisions", "Divisions in Y" }, { "vertices", "Vertex count" }, { "segments", "Segments" }, { "ring_count", "Ring count" }, { "radius", "Radius (m)" }, { "subdivisions", "Fineness" }, { "depth", "Depth (m)" }, { "radius1", "Lower radius (m)" }, { "radius2", "Upper radius (m)" }, { "major_radius", "Major radius (m)" }, { "minor_radius", "Minor radius (m)" }, { "major_segments", "Major segments" }, { "minor_segments", "Minor segments" }, { "energy", "Brightness" }, { "number_cuts", "Divisions" }, { "smoothness", "Round-off" }, { "steps", "Step count" }, { "angle", "Angle (radians)" }, { "factor", "Strength" }, { "repeat", "Times to repeat" }, { "thickness", "Width (m)" }, { "threshold", "Distance (m)" }, { "ratio", "Ratio" }, { "seed", "Random seed" }, { "margin", "Gap" }, { "offset", "Width (m)" }, { "face_threshold", "Angle (radians)" }, { "axis", "Axis (0=X 1=Y 2=Z)" }, { "negative", "Reverse (0/1)" }, { "angle_limit", "Angle (radians)" } };
  FOR(i, COUNT(t)) if (!strcmp(t[i][0], k)) return t[i][1];
  return k;
}
static void last_note(const char *cmd, const char *label) {
  const char *p = cmd + 2;
  snprintf(L.cmd, sizeof L.cmd, "%s", cmd), snprintf(L.label, sizeof L.label, "%s", label);
  snprintf(L.op, sizeof L.op, "%.*s", (int)strcspn(p, ":"), p);
  L.step = g_iu;
}
static void do_op(const char *c, const char *label) {        /* "o:op:{json}" and its kind */
  const char *p = c + 2, *a = strchr(p, ':');
  char op[60];
  int ok = 0, was = g_iu;
  snprintf(op, sizeof op, "%.*s", (int)strcspn(p, ":"), p);
  a = a ? a + 1 : "{}";
  if (*c == 'a') {
    char t[700];
    if (g_mode) set_mode(MD_OBJECT);
    snprintf(t, sizeof t, "{\"type\":\"%s\"%s%s", op, a[1] == '}' ? "" : ",", a + 1);
    ok = act(label, "add", "%s", t);
    if (ok && !strcmp(op, "text")) post("c-text");
  }
  else if (*c == 'o') ok = act(label, op, "%s", a);
  else {
    char err[300] = "";
    size_t n = strlen(a);
    if (!edited()) toast(_("Use this in edit mode (Tab)"));
    else if (!(ok = mesh_do(op, err, sizeof err, "%.*s", (int)(n - 2), a + 1))) toast(*err ? err : _("Could not do that"));
    update();
    if (ok) commit(label);
  }
  if (ok && g_iu != was) last_note(c, label);
  else if (ok) L.step = -1;
  if (g_nu == COUNT(U) && ok) last_note(c, label);
}
static void last_dialog(void) {
  Buf o = {0};
  const char *d = NULL;
  int i = 0;
  FOR(k, COUNT(last_def)) if (!strcmp(last_def[k].op, L.op)) d = last_def[k].key;
  if (!d || L.step != g_iu || !g_iu) {
    toast(_("There is no operation to adjust"));
    return;
  }
  dlg_head(&o, L.label);
  while (*d) {
    char k[40], v[40], id[8], find[48];
    const char *q;
    sscanf(d, "%39[^=]=%39[^|]", k, v);
    snprintf(find, sizeof find, "\"%s\":", k);
    if ((q = strstr(L.cmd, find))) snprintf(v, sizeof v, "%.*s", (int)strcspn(q + strlen(find), ",}"), q + strlen(find));
    snprintf(id, sizeof id, "la-%d", i++);
    dlg_in(&o, last_ja(k), id, v);
    d += strcspn(d, "|"), d += *d == '|';
  }
  dlg_open(DL_LAST, &o, "OK", NULL, "la-0");
}
static void last_apply(void) {
  char c[400], label[80];
  const char *d = "", *js = strchr(L.cmd + 2, ':');
  int i = 0, n;
  FOR(k, COUNT(last_def)) if (!strcmp(last_def[k].op, L.op)) d = last_def[k].key;
  n = snprintf(c, sizeof c, "%c:%s:{", L.cmd[0], L.op);
  if (js && ((js = strstr(L.cmd, "\"kind\":")) || (js = strstr(L.cmd, "\"affect\":")))) n += snprintf(c + n, sizeof c - (size_t)n, "%.*s,", (int)strcspn(js, ",}"), js);
  while (*d) {
    char k[40], id[8];
    double v;
    sscanf(d, "%39[^=]", k);
    snprintf(id, sizeof id, "la-%d", i++);
    if (!calc_ok(val(id), &v)) {
      toast(_("Enter a number"));
      return;
    }
    n += snprintf(c + n, sizeof c - (size_t)n, "%s\"%s\":%.9g", i > 1 ? "," : "", k, v);
    d += strcspn(d, "|"), d += *d == '|';
  }
  snprintf(c + n, sizeof c - (size_t)n, "}");
  snprintf(label, sizeof label, "%s", L.label);
  dlg_close();
  undo(-1);
  do_op(c, label);
}

/* scripts and the MCP server */
static char *g_code, g_out[6000];
#define TA_HTML "<textarea class=\"ta\" id=\"d-code\"></textarea>"
static int code_long(void) {                                 /* more than a text area holds */
  return g_code && strlen(g_code) >= LUNA_UI_TEXT_CAP - 1;
}
static size_t u8cut(const char *s, size_t n) {
  if (strlen(s) <= n) return strlen(s);
  while (n && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
  return n;
}
static void script_dialog(void) {
  Buf o = {0};
  dlg_head(&o, _("Python script (bpy)"));
  g_area = g_code ? g_code : "import bpy\n\nfor i in range(5):\n    bpy.ops.mesh.primitive_cube_add(size=1, location=(i * 1.5, 0, 0.5))\n";
  if (code_long()) {
    char h[700];
    snprintf(h, sizeof h, "%.*s", (int)u8cut(g_code, 600), g_code);
    (buf_fmt(&o, "<div class=\"dm\">"), buf_fmt(&o, _("The script is long (%d bytes) and cannot be edited here. Run executes all of it."), (int)strlen(g_code)), buf_fmt(&o, "</div>"));
    buf_str(&o, "<div class=\"out\">"), lines_html(&o, h), buf_str(&o, "</div>");
  }
  else buf_str(&o, TA_HTML);
  buf_str(&o, "<div class=\"out\" id=\"d-out\">");
  lines_html(&o, *g_out ? g_out : _("Results appear here. Scripts use the bpy, bmesh and mathutils of Blender."));
  buf_str(&o, "</div>");
  dlg_open(DL_SCRIPT, &o, _("Run"), _("Open file…"), "d-code");
}
static void mcp_dialog(void) {
  Buf o = {0};
#if HAS_PY
  dlg_head(&o, _("MCP server"));
  buf_str(&o, "<div class=\"dm\">Lets an AI such as Claude build and change the scene on this screen. The MCP server for Blender (blender-mcp) connects as it is.</div><div class=\"cols\">");
  if (py.port) (buf_fmt(&o, "<div class=\"seg on\" id=\"mcp-off\" onclick=\"cmd\">"), buf_fmt(&o, _("Running (127.0.0.1:%d) — stop"), py.port), buf_fmt(&o, "</div>"));
  else buf_str(&o, "<div class=\"seg\" id=\"mcp-on\" onclick=\"cmd\">Start it</div>");
  buf_str(&o, "</div><div class=\"dl\">Whoever connects can run Python. Connections come only from this computer and end when b3D is closed.</div><div class=\"dl\">Settings of the AI (example)</div>");
  buf_str(&o, "<div class=\"out\"><div class=\"dm\">claude mcp add blender -- uvx blender-mcp</div></div><div class=\"dl\">Without opening the window</div><div class=\"out\"><div class=\"dm\">claude mcp add b3d -- b3d --mcp WORK.b3d</div></div>");
#endif
  dlg_open(DL_MCP, &o, _("Close"), NULL, NULL);
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_IMPORT, FK_TEX, FK_ENV, FK_SCRIPT, FK_SAVE, FK_EXPORT, FK_IMG, FK_SEQ };
__attribute__((unused)) static const char *const fk_name[] = { "Open", "Import", "Choose a picture", "Choose an environment image", "Open script", "Save", "Export", "Save image", "Name of the numbered images" };
static const char *const fk_cmd[] = { "open", "import", "tex", "env", "script", "saveto", "exportto", "imgto", "seqto" };
static const char *const fk_ext[] = { "b3d blend glb gltf vrm vroid fbx obj stl ply 3mf dae 3ds off step stp fcstd brep brp bcad", "blend glb gltf vrm vroid fbx obj stl ply 3mf dae 3ds off step stp fcstd brep brp bcad b3d", "png jpg jpeg bmp tga hdr", "hdr png jpg jpeg", "py txt", "b3d", "glb gltf blend fbx obj stl ply 3mf dae off b3d", "png", "png" };
static int g_fk, g_exsel;
static char g_exext[8] = "glb";
static int ext_in(const char *p, const char *list) {
  char w[8];
  while (*list) {
    snprintf(w, sizeof w, "%.*s", (int)strcspn(list, " "), list);
    if (same_ext(p, w)) return 1;
    list += strcspn(list, " "), list += *list == ' ';
  }
  return 0;
}
static void picked(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", fk_cmd[g_fk], p);
  post(c);
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (const char *ext), {
  const i = document.createElement('input'); i.type = 'file'; i.multiple = false; i.accept = UTF8ToString(ext).split(' ').map(e => '.' + e).join(',');
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p) {
  picked(p);
}
#else
static void web_download(const char *p) {
  (void)p;
}
#endif
#ifndef _WIN32
static char g_dir[1024], g_files[500][256];
static int g_nfiles;
static void files_dialog(const char *name) {                 /* our own file browser, where the system has none for us */
  Buf o = {0};
  struct stat st;
  DIR *d;
  struct dirent *e;
  if (!*g_dir) {
    const char *h = getenv("HOME");
#ifdef __ANDROID__
    h = luna_android_activity() ? luna_android_activity()->externalDataPath : NULL;
    if (h) mkdir(h, 0770);
#endif
    if (h && *h) snprintf(g_dir, sizeof g_dir, MOBILE && !getenv("ANDROID_ROOT") ? "%s/Documents" : "%s", h);
    else if (!getcwd(g_dir, sizeof g_dir)) strcpy(g_dir, "/");
  }
  g_nfiles = 0;
  d = opendir(g_dir);
  while (d && (e = readdir(d)) && g_nfiles < 500) {
    char p[1400];
    int dir;
    if (e->d_name[0] == '.') continue;
    snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
    dir = !stat(p, &st) && S_ISDIR(st.st_mode);
    if (dir || ext_in(p, fk_ext[g_fk])) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  dlg_head(&o, fk_name[g_fk]);
  buf_str(&o, "<div class=\"dl\" translate=\"no\">");
  hesc(&o, g_dir);
  buf_fmt(&o, "</div><div class=\"list\"><div class=\"mi\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">Up one folder</span></div>", ic(0xf062));
  FOR(i, g_nfiles) {
    buf_fmt(&o, "<div class=\"mi\" id=\"f-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\" translate=\"no\">", i, ic(g_files[i][strlen(g_files[i]) - 1] == '/' ? 0xf07b : 0xf15b));
    hesc(&o, g_files[i]);
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  if (g_fk >= FK_SAVE) dlg_in(&o, _("File name"), "d-a", name);
  dlg_open(DL_FILES, &o, g_fk >= FK_SAVE ? _("Save") : NULL, NULL, g_fk >= FK_SAVE ? "d-a" : NULL);
}
#endif
static void ask_file(int kind, const char *ext) {
  char name[400];
  char *dot;
  int out = kind >= FK_SAVE;
  g_fk = kind;
  snprintf(name, sizeof name, "%.300s", *sc->path ? base_name(sc->path) : _("Untitled"));
  if ((dot = strrchr(name, '.')) && dot != name) *dot = 0;
  if (kind == FK_SEQ) strcat(name, "_");
  if (out) strcat(name, "."), strcat(name, ext);
#if MAC
  if (!getenv("B3_FILES")) {
    NSSavePanel *p = out ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = out ? @[ [NSString stringWithUTF8String:ext] ] : [[NSString stringWithUTF8String:fk_ext[kind]] componentsSeparatedByString:@" "];
#pragma clang diagnostic pop
    if (out) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
    if ([p runModal] == NSModalResponseOK && p.URL) picked(p.URL.fileSystemRepresentation);
    return;
  }
#endif
#ifdef _WIN32
  {
    wchar_t f[1024], we[8], fl[400] = L"Files";
    char u[3100];
    const char *q = fk_ext[kind];
    int n = 6, ok;
    OPENFILENAMEW o;
    memset(&o, 0, sizeof o);
    f[0] = 0;
    while (*q) {                                             /* "*.a;*.b" */
      if (n > 6) fl[n++] = L';';
      fl[n++] = L'*', fl[n++] = L'.';
      while (*q && *q != ' ') fl[n++] = (wchar_t)*q++;
      q += *q == ' ';
    }
    fl[n++] = 0;
    memcpy(fl + n, L"All files\0*.*\0", 15 * sizeof(wchar_t));
    if (out) MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
    MultiByteToWideChar(CP_UTF8, 0, ext, -1, we, 8);
    o.lStructSize = sizeof o;
    o.lpstrFile = f;
    o.nMaxFile = 1024;
    o.lpstrDefExt = out ? we : NULL;
    o.Flags = OFN_NOCHANGEDIR | (out ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    o.lpstrFilter = fl;
    ok = out ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
    if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
  }
#elif defined(__EMSCRIPTEN__)
  if (out) {
    char p[500];
    snprintf(p, sizeof p, "/%s", name);
    picked(p);
  }
  else web_open(fk_ext[kind]);
#else
  files_dialog(name);
#endif
}
static int guard(const char *then) {                         /* 1 = go ahead, 0 = asked first */
  Buf o = {0};
  if (!changed()) return 1;
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_head(&o, _("Save changes?"));
  buf_fmt(&o, "<div class=\"dm\">%s", _("If you do not save, your changes to “"));
  hesc(&o, *sc->path ? base_name(sc->path) : _("Untitled"));
  buf_fmt(&o, "%s</div>", _("” are lost."));
  dlg_open(DL_SAVE, &o, _("Save"), _("Don't save"), NULL);
  return 0;
}
static void scene_new_shown(Scene *s) {
  g_mode = MD_OBJECT, g_cam = 0, R.show = 0;
  if (R.r) render_kill();
  scene_to(s);
  undo_clear();
  play(0);
  g_fit = 1, g_ui = 3;
}
static int import_file(const char *p) {
  char err[400] = "", label[80];
  int ok = scene_import(sc, p, err, sizeof err);
  update();
  if (!ok) {
    info(_("Cannot import"), *err ? err : p);
    return 0;
  }
  snprintf(label, sizeof label, _("Imported %.60s"), base_name(p));
  commit(label);
  cam_go(cam_fit(C, 1));
  if (g_shade == ST_SOLID) g_shade = ST_MATERIAL;
  if (*err) toast(err);
  return 1;
}
static int open_file(const char *p) {
  char err[400] = "";
  Scene *s;
  if (!same_ext(p, "b3d")) {                                 /* something else: into an empty scene */
    J *a = j_parse("{\"empty\":1}", 11, err, sizeof err);
    Scene *q = scene_new(0);
    j_free(a);
    scene_new_shown(q);
    return import_file(p);
  }
  if (!(s = scene_open(p, err, sizeof err))) {
    info(_("Cannot open"), err);
    return 0;
  }
  scene_new_shown(s);
  if (*err) toast(err);
  return 1;
}
static int save_to(const char *path) {
  char err[300] = "", p[1100];
  snprintf(p, sizeof p, same_ext(path, "b3d") ? "%s" : "%s.b3d", path);
  if (!scene_save(sc, p, err, sizeof err)) {
    info(_("Cannot save"), err);
    return 0;
  }
  snprintf(sc->path, sizeof sc->path, "%.1000s", p);
  g_saved = U[g_iu].s;
  web_download(p);
  toast(_("Saved"));
  g_ui |= 3;
  return 1;
}
static void export_to(const char *path) {
  char err[300] = "";
  if (!scene_export(sc, path, g_exsel, err, sizeof err)) info(_("Cannot export"), err);
  else web_download(path), toast(_("Exported"));
}
static void export_dialog(void) {
  static const char *const w[] = { "glb", "gltf", "blend", "fbx", "obj", "stl", "3mf", "dae", "ply", "off" }, *const l[] = { "glTF binary (GLB)", "glTF", "Blender (shapes and materials)", "FBX", "OBJ", "STL (3D printing)", "3MF (3D printing, with colours)", "COLLADA (DAE)", "PLY", "OFF" };
  Buf o = {0};
  dlg_head(&o, _("Export"));
  segs(&o, "ex", w, l, COUNT(w), g_exext);
  buf_fmt(&o, "<div class=\"segs\"><div class=\"seg%s\" id=\"exsel\" onclick=\"cmd\">Selection only</div></div>", g_exsel ? " on" : "");
  dlg_open(DL_EXPORT, &o, _("Export now"), NULL, NULL);
}
/* ── what is on the screen ─────────────────────────────────────────── */
static void bar_html(Buf *o) {
  static const struct { const char *c, *l; int icon; } ob[] = { { "t-0", "Select", 0xf245 }, { "t-1", "Move (G)", 0xf0b2 }, { "t-2", "Rotate (R)", 0xf2f1 }, { "t-3", "Scale (S)", 0xf424 }, { "t-4", "3D cursor", 0xf05b } }, ed[] = { { "x-1", "Extrude (E)", 0xf062 }, { "x-2", "Inset (I)", 0xf49e }, { "x-3", "Bevel (Ctrl+B)", 0xf5ee }, { "x-4", "Loop cut (Ctrl+R)", 0xf0db }, { "x-5", "Fatten", 0xf065 }, { "e:subdivide", "Subdivide", 0xf84c }, { "e:edge_face_add", "Make face (F)", 0xf0fe } };
  buf_str(o, "");
  if (g_mode == MD_SCULPT) FOR(i, COUNT(brush_def)) buf_fmt(o, "<div class=\"tl%s\" id=\"b-%d\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", g_brush == i ? " on" : "", i, _(brush_def[i].name), ic(brush_def[i].icon));
  else FOR(i, COUNT(ob)) buf_fmt(o, "<div class=\"tl%s\" id=\"%s\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", g_tool == i ? " on" : "", ob[i].c, _(ob[i].l), ic(ob[i].icon));
  if (g_mode == MD_EDIT) {
    buf_str(o, "<div class=\"hs\"></div>");
    FOR(i, COUNT(ed)) buf_fmt(o, "<div class=\"tl\" id=\"%s\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", ed[i].c, _(ed[i].l), ic(ed[i].icon));
  }
}
static void hb(Buf *o, const char *id, int icon, const char *title, int on) {
  buf_fmt(o, "<div class=\"hb%s\" id=\"%s\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", on ? " on" : "", id, _(title), ic(icon));
}
static void head_html(Buf *o) {
  static const char *const w[] = { "Object mode", "Edit mode", "Sculpt mode" };
  if (R.show) {
    (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("Render %d × %d %s"), R.w, R.h, R.kind == 3 ? _("(animation)") : ""), buf_fmt(o, "</div><div class=\"fill\"></div>"));
    if (R.r) btn(o, "c-stop", _("Stop"), 0xf28d, 0);
    btn(o, "c-saveimg", _("Save"), 0xf0c7, 0), btn(o, "c-show", _("Close"), 0xf00d, 0);
    return;
  }
  buf_fmt(o, "<div class=\"en md\" id=\"u-mode\" onclick=\"cmd\"><span class=\"ml\">%s</span><span class=\"ic\">%s</span></div>", w[g_mode], ic(0xf0d7));
  if (g_mode == MD_EDIT) hb(o, "sm-0", 0xf192, _("Vertices (1)"), g_sm == 0), hb(o, "sm-1", 0xf715, _("Edges (2)"), g_sm == 1), hb(o, "sm-2", 0xf0c8, _("Faces (3)"), g_sm == 2);
  if (g_mode == MD_SCULPT) {
    (buf_fmt(o, "<div class=\"no\">"), buf_fmt(o, _("Size %.0f (F)   Strength %.2f (Shift+F)"), g_brad, g_bstr), buf_fmt(o, "</div>"));
    hb(o, "b-mir", 0xf07e, _("Mirrored left to right"), g_bmirror);
  }
  if (g_mode == MD_EDIT) hb(o, "c-prop", 0xf140, _("Proportional editing (O)"), g_prop);
  buf_str(o, "<div class=\"fill\"></div>");
  hb(o, "v-cam", 0xf03d, _("Camera (0)"), g_cam), hb(o, "v-persp", 0xf1b2, _("Perspective (5)"), g_persp), hb(o, "v-xray", 0xf5fd, _("X-ray"), g_xray), hb(o, "v-over", 0xf00a, _("Grid and outlines"), g_overlay);
  buf_str(o, "<div class=\"vs\"></div>");
  hb(o, "sh-3", 0xf0ac, _("Wireframe"), g_shade == ST_WIRE), hb(o, "sh-1", 0xf111, _("Solid shading"), g_shade == ST_SOLID), hb(o, "sh-2", 0xf042, _("Material"), g_shade == ST_MATERIAL), hb(o, "sh-0", 0xf0eb, _("Render"), g_shade == ST_RENDER);
  hb(o, "v-side", 0xf1de, _("Side panel (N)"), g_panel);
}
static void side_html(Buf *o) {                              /* the tabs */
  static const struct { const char *l; int icon; } t[T_COUNT] = { { "Object", 0xf0c8 }, { "Modifiers", 0xf0ad }, { "Material", 0xf53f }, { "Data", 0xf5ee }, { "World", 0xf0ac }, { "Render", 0xf03e } };
  FOR(i, T_COUNT) hb(o, i == 0 ? "tab-0" : i == 1 ? "tab-1" : i == 2 ? "tab-2" : i == 3 ? "tab-3" : i == 4 ? "tab-4" : "tab-5", t[i].icon, t[i].l, g_tab == i);
}
static void time_html(Buf *o) {
  hb(o, "p-", 0, "", 0);
  o->n = 0;
  hb(o, "tm-first", 0xf049, _("To the start"), 0), hb(o, "tm-prev", 0xf048, _("Previous key"), 0), hb(o, "tm-play", g_play > 0 ? 0xf04c : 0xf04b, _("Play (Space)"), g_play > 0), hb(o, "tm-next", 0xf051, _("Next key"), 0), hb(o, "tm-last", 0xf050, _("To the end"), 0), hb(o, "tm-auto", 0xf111, _("Automatic keys"), g_autokey), hb(o, "c-key", 0xf3a5, _("Insert keyframe (I)"), 0);
}
static void status(char *o, size_t cap) {
  static const char *const w[] = { "", "Move", "Rotation", "Scale", "Inset tool", "Bevel", "Fatten", "Loop cut", "Slide", "Extrude", "Brush size", "Brush strength" };
  const Data *d = edited();
  *o = 0;
  if (R.r && R.kind == 3) snprintf(o, cap, _("Rendering %d / %d %.0f%%"), R.f - R.f0 + 1, R.f1 - R.f0 + 1, render_part(R.r) * 100);
  else if (R.r && R.kind != 1) snprintf(o, cap, _("Rendering %.0f%%   Esc closes the result"), render_part(R.r) * 100);
  else if (Q.kind) {
    char v[80] = "";
    if (Q.kind == Q_MOVE) snprintf(v, sizeof v, "%s, %s, %s", nf(Q.normal.x), nf(Q.normal.y), nf(Q.normal.z));
    else if (Q.kind != Q_LOOP && Q.kind < Q_RADIUS) snprintf(v, sizeof v, Q.kind == Q_ROT ? "%s°" : "%s", nf(Q.v));
    snprintf(o, cap, "%s%s%s %s%s%s　%s", _(w[Q.kind]), Q.axis >= 0 ? Q.plane ? _(" Plane ") : _(" axis") : "", Q.axis >= 0 ? ax_name[Q.axis] : "", v, *Q.num ? _("   typed: ") : "", Q.num,
             Q.kind <= Q_SCALE ? _("X / Y / Z for the axis, digits for the value, Ctrl for steps, click to confirm, right-click to cancel") : Q.kind == Q_LOOP || Q.kind == Q_BEVEL ? _("Wheel for the number of cuts, click to confirm, right-click to cancel") : _("Click to confirm, right-click to cancel"));
  }
  else if (d) snprintf(o, cap, _("%s   vertices %d / %d   edges %d   faces %d"), active()->name, sel_count(), d->m->nv, d->m->ne, d->m->nf);
  else {
    int nv = 0, nf_ = 0;
    FOR(i, sc->no) if (sc->o[i].ev && obj_shown(sc, &sc->o[i], 0)) nv += sc->o[i].ev->nv, nf_ += sc->o[i].ev->nf;
    snprintf(o, cap, _("%s%sobjects %d / %d   vertices %d   faces %d"), active() && active()->sel ? active()->name : "", active() && active()->sel ? "　" : "", sel_count(), sc->no, nv, nf_);
  }
#if HAS_PY
  if (py.port && strlen(o) + 40 < cap) snprintf(o + strlen(o), cap - strlen(o), _("   ● MCP waiting :%d"), py.port);
#endif
}
static void ui_sync(void) {
  static const int el[] = { E_BAR, E_HEAD, E_TREE, E_SIDE, E_PANEL, E_TIME };
  static void (*const f[])(Buf *) = { bar_html, head_html, tree_html, side_html, panel_html, time_html };
  static char *last[COUNT(el)], ts[2][500];
  char t[2][500];
  int all = g_ui & 2 && g_ui & 1;
  snprintf(t[0], 500, "%s%.300s", changed() ? "● " : "", *sc->path ? base_name(sc->path) : _("Untitled"));
  status(t[1], 500);
  FOR(i, 2) if (strcmp(t[i], ts[i])) {
      luna_set_text(g_el[i ? E_STAT : E_TITLE], t[i]);
      if (!i) {
        char w[600];
        snprintf(w, sizeof w, "%s - " NAME, t[0]);
        luna_platform_set_title(w);
      }
      strcpy(ts[i], t[i]);
    }
  if (!(g_ui & 1)) return;
  FOR(i, COUNT(el)) {
    Buf o = {0};
    buf_str(&o, "");
    if ((el[i] == E_TREE || el[i] == E_SIDE || el[i] == E_PANEL) && !g_panel) {
      free(o.p);
      continue;
    }
    f[i](&o);
    if (all || !last[i] || strcmp(last[i], o.p)) {
      free(last[i]);
      last[i] = o.p;
      html(el[i], o.p);
    }
    else free(o.p);
  }
}

/* ── doing what was asked for ──────────────────────────────────────── */
static void axis_view(const char *n) {
  static const struct { const char *n; double z[3], up[3]; } a[] = { { "FRONT", { 0, -1, 0 }, { 0, 0, 1 } }, { "BACK", { 0, 1, 0 }, { 0, 0, 1 } }, { "RIGHT", { 1, 0, 0 }, { 0, 0, 1 } }, { "LEFT", { -1, 0, 0 }, { 0, 0, 1 } }, { "TOP", { 0, 0, 1 }, { 0, 1, 0 } }, { "BOTTOM", { 0, 0, -1 }, { 0, -1, 0 } } };
  if (!strcmp(n, "CAMERA")) {
    g_cam = 1;
    return;
  }
  cam_free();
  FOR(i, 6) if (!strcmp(a[i].n, n)) g_persp = 0, cam_go(cam_look(V3A(a[i].z), V3A(a[i].up)));
  touch();
}
static void sel_all(int how) {                               /* 0 none, 1 all, 2 the others, 3 all or none */
  if (edited()) {
    static const char *const w[] = { "DESELECT", "SELECT", "INVERT", "TOGGLE" };
    char err[200];
    if (mesh_do("select_all", err, sizeof err, "\"action\":\"%s\"", w[how])) update(), commit(_("Select"));
    return;
  }
  if (how == 3) how = sel_count() ? 0 : 1;
  FOR(i, sc->no) if (obj_shown(sc, &sc->o[i], 0)) sc->o[i].sel = how == 2 ? !sc->o[i].sel : how;
  update(), commit(_("Select"));
}
static void key_insert(int off) {
  int n = 0;
  if (!off) key_objects(7);
  FOR(i, sc->nfc) {
    FCurve *f = &sc->fc[i];
    const Obj *o = f->own == O_OBJ ? obj_get(sc, f->id) : NULL;
    if (!off || !o || !o->sel) continue;
    FOR(k, f->nk) if (off == 2 || fabs(f->k[k].t - sc->set.frame) < .01) {
      memmove(f->k + k, f->k + k + 1, sizeof *f->k * (size_t)(f->nk - k - 1));
      f->nk--, k--, n++;
    }
    if (!f->nk) {
      free(f->k);
      memmove(f, f + 1, sizeof *f * (size_t)(sc->nfc - i - 1));
      sc->nfc--, i--;
    }
  }
  if (off ? !n : !sel_count()) toast(off ? _("There is no keyframe here") : _("Select an object"));
  else update(), commit(off ? _("Delete keyframe") : _("Insert keyframe")), toast(off ? _("Deleted") : _("Set keys for location, rotation and scale"));
}
static void row_key(int n, int cnt) {
  int have = 0;
  FOR(i, cnt) have |= keyed(&rw[n + i]) == 2;
  FOR(i, cnt) FOR(c, rw[n + i].kind == P_COLOR ? 3 : 1) {
    Row *r = &rw[n + i];
    double v = 0;
    FCurve *f = anim_curve(sc, r->own, r->id, r->path, r->idx + c, 1);
    prop_get(sc, r->own, r->id, r->path, r->idx + c, &v);
    if (!have) fc_key(f, sc->set.frame, v, r->kind == P_BOOL || r->kind == P_ENUM || r->kind == P_OBJ ? 0 : -1);
    else FOR(k, f->nk) if (fabs(f->k[k].t - sc->set.frame) < .01) {
        memmove(f->k + k, f->k + k + 1, sizeof *f->k * (size_t)(f->nk - k - 1));
        f->nk--;
        break;
      }
  }
  FOR(i, sc->nfc) if (!sc->fc[i].nk) {
    free(sc->fc[i].k);
    memmove(&sc->fc[i], &sc->fc[i + 1], sizeof *sc->fc * (size_t)(sc->nfc - i - 1));
    sc->nfc--, i--;
  }
  update(), commit(have ? _("Delete keyframe") : _("Insert keyframe"));
}
static void context(double x, double y) {
  g_nmenu = 0;
  FOR(i, sc->no) if (g_panel) {
    char id[24];
    snprintf(id, sizeof id, "o-%d", sc->o[i].id);
    if (by_id(id) < 0 || !inside(el_box(g_el[E_TREE]), x, y) || !inside(el_box(by_id(id)), x, y)) continue;
    if (!sc->o[i].sel) run(id);
    snprintf(id, sizeof id, "rn-%d", sc->o[i].id);
    mi(id, _("Rename…"), "", 0xf044, 0), mi("v-sel", _("Zoom to it"), "", 0xf065, 0), mi("c-dup", _("Duplicate"), "", 0xf24d, 0), mi("c-coll", _("Move to a new collection"), "", 0xf07b, 0), mi("c-del", _("Delete"), "", 0xf1f8, 0);
    menu_open((float)x, (float)y, 170);
    return;
  }
  if (!inside(g_view, x, y) || R.show) return;
  if (g_mode == MD_EDIT) menu_fill("mesh");
  else {
    int id = pick_object(x, y);
    if (id && !obj_get(sc, id)->sel) click_object(x, y, 0);
    if (!id) menu_fill("add");
    else menu_fill("obj");
  }
  if (g_mode != MD_SCULPT) menu_open((float)x, (float)y, 190);
}
static void mat_new(void) {
  Obj *o = active();
  Data *d = o ? data_get(sc, o->data) : NULL;
  int id;
  if (!d) return;
  id = mat_add(sc, "Material")->id;
  d = data_get(sc, o->data);
  d->mat = xrealloc(d->mat, sizeof(int) * (size_t)(d->nmat + 1));
  g_slotm = d->nmat, d->mat[d->nmat++] = id;
  if (d->kind == D_MESH && g_mode == MD_EDIT) run("mt-set");
  else update(), commit(_("New material"));
}
static void world_link(const char *id) {                     /* something in front of the background colour, or nothing */
  int b = world_node("ShaderNodeBackground"), k;
  if (b < 0) return;
  if (!id) sc->world.n[b].in[0].from = -1;
  else {
    if ((k = world_node(id)) < 0) k = node_add(&sc->world, node_find(id));
    b = world_node("ShaderNodeBackground");
    sc->world.n[b].in[0].from = k, sc->world.n[b].in[0].out = 0;
  }
  update();
}
static void bool_menu(void) {
  static const char *const w[][2] = { { "2", "Difference (subtract the selection)" }, { "1", "Union" }, { "0", "Intersect" } };
  g_nmenu = 0;
  FOR(i, 3) {
    char c[20];
    snprintf(c, sizeof c, "boo-%s", w[i][0]);
    mi(c, w[i][1], "", 0xf5fd, 0);
  }
  menu_open((float)g_mx, (float)g_my, 190);
}
static void bool_do(int op) {                                /* the other selected ones against the active one */
  Obj *o = active();
  Data *d = o ? data_get(sc, o->data) : NULL;
  int n = 0, id = sc->active;
  if (!d || d->kind != D_MESH) {
    toast(_("First select the other mesh, then the one to keep (Shift+click)"));
    return;
  }
  FOR(i, sc->no) if (sc->o[i].sel && sc->o[i].id != id && sc->o[i].ev && sc->o[i].ev->nf) {
      Mod *m = mod_add(obj_get(sc, id), type_find(mod_def, n_mod_def, "BOOLEAN"), 0);
      m->v[0] = op, m->v[1] = sc->o[i].id;
      sc->o[i].display = 1, sc->o[i].hide_render = 1;
      n++;
    }
  if (!n) toast(_("First select the other mesh, then the one to keep (Shift+click)"));
  else update(), commit(_("Boolean"));
}
static void pop_close(void) {
  if (!g_popon) return;
  g_popon = 0;
  show(E_POP, 0);
  luna_focus_element(-1);
  redraw();
}
static void mod_menu(int con) {
  char c[20];
  g_nmenu = 0;
  FOR(i, con ? n_con_def : n_mod_def) snprintf(c, sizeof c, "%s-%d", con ? "ca" : "mn", i), mi(c, (con ? con_def : mod_def)[i].label, "", 0, 0);
  menu_open((float)g_mx, (float)g_my, 180);
}
#define NO_PY _("Python 3 is needed. Get it from https://www.python.org/ or elsewhere. Its place can also be set with the environment variable B3D_PYTHON.")
static int g_pyok;                                           /* it has answered before */
static void py_run(const char *name, const char *code) {
#if HAS_PY
  char err[300];
  if (!py_start(err, sizeof err)) {
    snprintf(g_out, sizeof g_out, _("Error\n%s\n%s"), err, NO_PY);
    if (g_dlg != DL_SCRIPT) info(_("Python cannot be used"), NO_PY);
    return;
  }
  snprintf(g_out, sizeof g_out, _("Running…"));
  py_event("run", "name", name, "code", code, 0);
#else
  (void)name, (void)code;
#endif
}
static int g_target;
static void name_dialog(int id) {
  Buf o = {0};
  const Obj *q = obj_get(sc, id);
  if (!q) return;
  g_target = id;
  dlg_head(&o, _("Rename"));
  dlg_in(&o, _("Name"), "d-a", q->name);
  dlg_open(DL_NAME, &o, "OK", NULL, "d-a");
}
static void dlg_ok(void) {
  if (g_dlg == DL_SAVE) {
    char t[1100];
    snprintf(t, sizeof t, "%s", g_after);
    dlg_close();
    if (*sc->path) {
      if (save_to(sc->path)) post(t);
    }
    else post("c-saveas");
  }
  else if (g_dlg == DL_EXPORT) dlg_close(), ask_file(FK_EXPORT, g_exext);
  else if (g_dlg == DL_LAST) last_apply();
  else if (g_dlg == DL_MCP || g_dlg == DL_INFO) dlg_close();
  else if (g_dlg == DL_COLOR) {
    unsigned h;
    const char *v = val("d-a");
    double c[3] = {0};
    const Row *r = &rw[g_colrow];
    if (sscanf(v + (*v == '#'), "%6x", &h) == 1) {
      FOR(k, 3) prop_get(sc, r->own, r->id, r->path, k, &c[k]);
      if (h != rgb_of(c[0], c[1], c[2])) color_put(h);
    }
    dlg_close();
  }
  else if (g_dlg == DL_HUMAN) {
    if (strcmp(val("d-a"), H.size)) snprintf(H.size, sizeof H.size, "%.15s", val("d-a")), human_make();
    dlg_close();
    commit(_("Human added"));
    cam_go(cam_fit(C, 1));
    if (strcmp(H.v[4], "none")) toast(_("Press Space or ▶ to play"));
  }
  else if (g_dlg == DL_NAME) {
    Obj *q = obj_get(sc, g_target);
    if (q) rename_to(O_OBJ, q->id, q->name, val("d-a"));
    dlg_close();
  }
  else if (g_dlg == DL_TEXT) {
    Obj *o = active();
    Data *d = o ? data_get(sc, o->data) : NULL;
    if (d && d->kind == D_TEXT) {
      const char *v = val("d-code");
      free(d->text);
      d->text = strcpy(xalloc(strlen(v) + 1), v);
      update(), commit(_("Change text"));
    }
    dlg_close();
  }
  else if (g_dlg == DL_SCRIPT) {
    if (!code_long()) {
      const char *v = val("d-code");
      char *t = strcpy(xalloc(strlen(v) + 1), v);
      free(g_code);
      g_code = t;
    }
    py_run("script.py", g_code);
    script_dialog();
  }
#ifndef _WIN32
  else if (g_dlg == DL_FILES && g_fk >= FK_SAVE) {
    char p[1400];
    struct stat st;
    if (!*val("d-a")) return;
    snprintf(p, sizeof p, "%s/%s", g_dir, val("d-a"));
    if (!stat(p, &st) && strcmp(g_after, p) && g_fk != FK_SEQ) {      /* the second time it is meant */
      snprintf(g_after, sizeof g_after, "%.1090s", p);
      toast(_("A file with this name exists. Press Save once more to overwrite it"));
      return;
    }
    *g_after = 0;
    dlg_close();
    picked(p);
  }
#endif
}
#define PRE(p) (!strncmp(c, p, strlen(p)) && (a = c + strlen(p)))
#define IS(x) (!strcmp(c, x))
static void run(const char *c) {
  const char *a = NULL;
  Obj *o = active();
  Data *d = o ? data_get(sc, o->data) : NULL;
  if (PRE("m-")) {
    char t[200], l[120];
    int i = atoi(a);
    if (!g_menu_on || i < 0 || i >= g_nmenu) return;
    snprintf(t, sizeof t, "%s", g_menu[i].cmd), snprintf(l, sizeof l, "%s", g_menu[i].label);
    menu_close();
    run(t);
    return;
  }
  if (PRE("p-") && *a) {
    menu_for(c);
    return;
  }
  menu_close();
  if (c[1] == ':' && strchr("oea", c[0])) {
    do_op(c, cmd_label(c));
    return;
  }
  /* dialogs */
  if (IS("d-no")) {
    int k = g_dlg;
    dlg_close();
    if (k == DL_HUMAN) scene_to(scene_copy(U[g_iu].s));
  }
  else if (IS("d-ok")) dlg_ok();
  else if (IS("d-mid")) {
    if (g_dlg == DL_SAVE) dlg_close(), g_saved = U[g_iu].s, post(g_after);
    else if (g_dlg == DL_SCRIPT) dlg_close(), ask_file(FK_SCRIPT, "py");
  }
#ifndef _WIN32
  else if (PRE("f-")) {
    char p[1400], *s;
    if (*a == 'u') {
      if ((s = strrchr(g_dir, '/'))) s[s == g_dir] = 0;
      files_dialog(val("d-a"));
    }
    else if (atoi(a) < g_nfiles) {
      const char *n = g_files[atoi(a)];
      size_t l = strlen(n);
      snprintf(p, sizeof p, "%s/%s", strcmp(g_dir, "/") ? g_dir : "", n);
      if (n[l - 1] == '/') p[strlen(p) - 1] = 0, snprintf(g_dir, sizeof g_dir, "%.1000s", p), files_dialog(val("d-a"));
      else if (g_fk >= FK_SAVE) luna_set_value(by_id("d-a"), n);
      else dlg_close(), picked(p);
    }
  }
#endif
  else if (IS("exsel")) g_exsel = !g_exsel, export_dialog();
  else if (PRE("ex-")) snprintf(g_exext, sizeof g_exext, "%s", a), export_dialog();
  else if (PRE("hc-")) {
    int i = 0, k = 0;
    sscanf(a, "%d-%d", &i, &k);
    H.col[i & 3] = CLAMP(k, 0, 6);
    snprintf(H.size, sizeof H.size, "%.15s", val("d-a"));
    human_make(), human_dialog(0);
  }
  else if (g_dlg == DL_HUMAN && c[0] == 'h' && c[1] >= '0' && c[1] < '5' && c[2] == '-') {
    snprintf(H.v[c[1] - '0'], sizeof H.v[0], "%s", c + 3);
    snprintf(H.size, sizeof H.size, "%.15s", val("d-a"));
    human_make(), human_dialog(0);
  }
  else if (g_dlg == DL_HUMAN && PRE("h5-")) {
    H.mai = !strcmp(a, "mai");
    strcpy(H.v[1], H.mai ? "casual" : "tee"), strcpy(H.v[2], H.mai ? "chest" : "wave"), strcpy(H.v[3], H.mai ? "open" : "smile"), strcpy(H.v[4], "none"), strcpy(H.size, H.mai ? "1.58" : "1.6");
    human_make(), human_dialog(0);
  }
  else if (PRE("hx-")) color_put((unsigned)strtoul(a, NULL, 16)), color_dialog();
  else if (IS("c-human")) human_dialog(1);
  /* files */
  else if (IS("c-new")) {
    if (guard(c)) scene_new_shown(scene_new(1));
  }
  else if (IS("c-open")) {
    if (guard(c)) ask_file(FK_OPEN, "b3d");
  }
  else if (PRE("open:")) {
    if (guard(c)) open_file(a);
  }
  else if (PRE("import:")) import_file(a);
  else if (PRE("saveto:")) save_to(a);
  else if (PRE("exportto:")) export_to(a);
  else if (IS("c-save")) {
    if (*sc->path) save_to(sc->path);
    else ask_file(FK_SAVE, "b3d");
  }
  else if (IS("c-saveas")) ask_file(FK_SAVE, "b3d");
  else if (IS("c-import")) ask_file(FK_IMPORT, "");
  else if (IS("c-export")) export_dialog();
  else if (IS("c-quit")) {
    if (guard(c)) g_quit = 1, luna_app_quit();
  }
  /* editing */
  else if (IS("c-undo") || IS("c-redo")) {
    if (Q.kind) q_cancel();
    else undo(IS("c-undo") ? -1 : 1);
  }
  else if (IS("c-last")) last_dialog();
  else if (IS("c-dup")) {
    if (edited()) {
      char err[200] = "";
      if (mesh_do("duplicate", err, sizeof err, NULL)) update(), q_begin(Q_MOVE, _("Duplicate")), Q.made = 1;
      else toast(err);
    }
    else if (sel_count()) {
      char err[200] = "";
      J *j = j_parse("{}", 2, err, sizeof err);
      if (scene_op(sc, "duplicate", j, NULL, err, sizeof err)) update(), q_begin(Q_MOVE, _("Duplicate")), Q.made = 1;
      else toast(err);
      j_free(j);
    }
  }
  else if (IS("c-del")) {
    if (edited()) {
      if (sel_count()) MESH(_("Delete"), "delete", "\"type\":\"%s\"", g_sm == 0 ? "VERT" : g_sm == 1 ? "EDGE" : "FACE");
    }
    else if (sel_count()) act(_("Delete"), "delete", NULL);
  }
  else if (IS("u-del")) {
    static const char *const w[][2] = { { "VERT", "Vertices" }, { "EDGE", "Edges" }, { "FACE", "Faces" }, { "ONLY_FACE", "Only faces" } };
    g_nmenu = 0;
    FOR(i, 4) {
      char t[60];
      snprintf(t, sizeof t, "e:delete:{\"type\":\"%s\"}", w[i][0]);
      mi(t, w[i][1], "", 0xf1f8, 0);
    }
    mi("e:dissolve_verts", _("Dissolve vertices"), "", 0, 0), mi("e:dissolve_edges", _("Dissolve edges"), "", 0, 0), mi("e:dissolve_faces", _("Dissolve faces"), "", 0, 0), mi("e:dissolve_limited", _("Merge flat areas"), "", 0, 0);
    menu_open((float)g_mx, (float)g_my, 150);
  }
  else if (IS("u-merge")) {
    static const char *const w[][2] = { { "CENTER", "At the centre" }, { "CURSOR", "At the 3D cursor" }, { "COLLAPSE", "By connected parts" } };
    g_nmenu = 0;
    FOR(i, 3) {
      char t[120];
      V3 q = V3A(sc->cursor);
      Mat inv;
      if (i == 1 && o && mat_inv(&o->world, &inv)) q = mat_pt(&inv, q);
      if (i == 1) snprintf(t, sizeof t, "e:merge:{\"type\":\"CURSOR\",\"co\":[%.6g,%.6g,%.6g]}", q.x, q.y, q.z);
      else snprintf(t, sizeof t, "e:merge:{\"type\":\"%s\"}", w[i][0]);
      mi(t, w[i][1], "", 0xf066, 0);
    }
    mi("e:remove_doubles:{\"threshold\":0.001}", _("Merge close vertices"), "", 0, 0);
    menu_open((float)g_mx, (float)g_my, 150);
  }
  else if (IS("c-sep")) act(_("Separate"), "separate", "{\"type\":\"SELECTED\"}");
  else if (IS("c-all")) sel_all(3);
  else if (IS("c-none")) sel_all(0);
  else if (IS("c-inv")) sel_all(2);
  else if (IS("c-prop")) g_prop = !g_prop;
  else if (IS("c-hide")) {
    if (edited()) {
      PMesh *m = data_own(edited());
      FOR(i, m->nv) if (m->vf[i] & SEL) m->vf[i] = (unsigned char)((m->vf[i] & ~SEL) | HIDE);
      FOR(i, m->nf) for (int k = m->fo[i]; k < m->fo[i + 1]; k++) if (m->vf[m->c[k]] & HIDE) m->ff[i] = (unsigned char)((m->ff[i] & ~SEL) | HIDE);
      FOR(i, m->ne) m->e[i].f &= (unsigned char)~SEL;
      mesh_new_gen(m);
    }
    else FOR(i, sc->no) if (sc->o[i].sel) sc->o[i].hide = 1, sc->o[i].sel = 0;
    update(), commit(_("Hide"));
  }
  else if (IS("c-reveal")) {
    if (edited()) MESH(_("View"), "reveal", NULL);
    else {
      FOR(i, sc->no) if (sc->o[i].hide) sc->o[i].hide = 0, sc->o[i].sel = 1;
      update(), commit(_("View"));
    }
  }
  else if (IS("c-cur0")) memset(sc->cursor, 0, sizeof sc->cursor), update(), commit(_("3D cursor"));
  else if (IS("c-tocur")) {
    FOR(i, sc->no) if (sc->o[i].sel) {
      Mat w = sc->o[i].world;
      FOR(k, 3) w.m[k][3] = sc->cursor[k];
      obj_set_world(sc, &sc->o[i], &w);
    }
    update(), commit(_("Move to the cursor"));
  }
  else if (IS("c-coll")) {
    Coll k = { .id = ++sc->next, .parent = 0 };
    if (!sel_count()) return;
    snprintf(k.name, sizeof k.name, "Collection %d", sc->nc + 1);
    sc->c = xrealloc(sc->c, sizeof *sc->c * (size_t)(sc->nc + 1));
    sc->c[sc->nc++] = k;
    FOR(i, sc->no) if (sc->o[i].sel) sc->o[i].coll = k.id;
    update(), commit(_("To collection"));
  }
  else if (IS("c-key")) key_insert(0);
  else if (IS("c-unkey")) key_insert(1);
  else if (IS("c-unanim")) key_insert(2);
  else if (IS("c-text")) {
    Buf b = {0};
    if (!d || d->kind != D_TEXT) return;
    dlg_head(&b, _("Edit the text"));
    g_area = d->text;
    buf_str(&b, TA_HTML);
    dlg_open(DL_TEXT, &b, "OK", NULL, "d-code");
  }
  else if (IS("c-script")) *g_out = 0, script_dialog();
  else if (IS("c-mcp")) mcp_dialog();
#if HAS_PY
  else if (IS("mcp-on")) {
    char err[300];
    const char *p = getenv("BLENDER_PORT");
    if (!py_start(err, sizeof err)) info(_("Python cannot be used"), err);
    else py_event("serve", NULL, NULL, NULL, NULL, p && atoi(p) ? atoi(p) : 9876), toast(_("Starting the MCP server…"));
  }
  else if (IS("mcp-off")) py_event("stop", NULL, NULL, NULL, NULL, 0);
#endif
  else if (PRE("script:")) {
    size_t n = 0;
    unsigned char *f = file_read(a, &n);
    if (!f) info(_("Cannot open"), a);
    else {
      free(g_code);
      g_code = xalloc(n + 1);
      memcpy(g_code, f, n), free(f);
      *g_out = 0;
      script_dialog();
    }
  }
  /* tools */
  else if (PRE("t-")) g_tool = atoi(a);
  else if (PRE("q-")) q_begin(atoi(a), cmd_label(c));
  else if (PRE("b-m")) g_bmirror = !g_bmirror;
  else if (PRE("b-")) g_brush = CLAMP(atoi(a), 0, COUNT(brush_def) - 1);
  else if (PRE("x-")) {
    int k = atoi(a);
    if (!edited()) toast(_("Use this in edit mode (Tab)"));
    else if (k == 1 || k == 6) extrude(k == 6);
    else q_begin(k == 2 ? Q_INSET : k == 3 ? Q_BEVEL : k == 4 ? Q_LOOP : Q_FATTEN, cmd_label(c));
  }
  else if (IS("u-mode")) {
    g_nmenu = 0;
    mi("md-0", _("Object mode"), "", 0xf1b2, g_mode == 0), mi("md-1", _("Edit mode"), "Tab", 0xf5ee, g_mode == 1), mi("md-2", _("Sculpt mode"), "", 0xf55d, g_mode == 2);
    {
      Box b = el_box(by_id("u-mode"));
      menu_open(b.x, b.y + b.h + 2, 180);
    }
  }
  else if (PRE("md-")) set_mode(atoi(a));
  else if (PRE("sm-")) {
    g_sm = atoi(a);
    if (edited()) pm_flush(data_own(edited()), g_sm), mesh_new_gen(edited()->m), update();
  }
  /* objects in the list */
  else if (PRE("o-") && obj_get(sc, atoi(a))) {
    int id = atoi(a);
    static double at;
    static int was;
    if (g_mode) set_mode(MD_OBJECT);
    if (was == id && g_now - at < .4) name_dialog(id);
    was = id, at = g_now;
    o = obj_get(sc, id);
    if (!(g_mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL))) FOR(i, sc->no) sc->o[i].sel = 0;
    o->sel = (g_mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL)) ? !o->sel : 1;
    sc->active = id;
    update(), commit(_("Select"));
  }
  else if (PRE("rn-")) name_dialog(atoi(a));
  else if ((PRE("oe-") || PRE("or-")) && obj_get(sc, atoi(a))) {
    o = obj_get(sc, atoi(a));
    if (c[1] == 'e') o->hide = !o->hide;
    else o->hide_render = !o->hide_render;
    mode_check(), update(), commit(_("Display mode"));
  }
  else if (PRE("cl-")) sc->coll = atoi(a);
  else if ((PRE("ce-") || PRE("cr-")) && coll_get(sc, atoi(a))) {
    Coll *k = coll_get(sc, atoi(a));
    if (c[1] == 'e') k->hide = !k->hide;
    else k->hide_render = !k->hide_render;
    mode_check(), update(), commit(_("Display mode"));
  }
  /* the panel */
  else if (PRE("tab-")) g_tab = atoi(a);
  else if (IS("nodes")) g_nodes = !g_nodes;
  else if (PRE("r-") && atoi(a) < nrw) {
    Row *r = &rw[atoi(a)];
    char t[24], w[80];
    if (r->kind == P_BOOL) row_put(r, r->idx, row_get(r) == 0), update(), commit(_("Change value"));
    else if (r->kind == P_COLOR) g_colrow = atoi(a), color_dialog();
    else {
      int n = 1;
      const char *q = r->items ? r->items : "";
      g_nmenu = 0;
      g_target = atoi(a);
      if (r->kind == P_OBJ) {
        mi("w-v-0", _("(none)"), "", 0, row_get(r) == 0);
        FOR(i, sc->no) if (sc->o[i].id != sc->active) snprintf(t, sizeof t, "w-v-%d", sc->o[i].id), mi(t, sc->o[i].name, "", data_icon(data_get(sc, sc->o[i].data)), (int)row_get(r) == sc->o[i].id);
      }
      else {
        for (; *q; q++) n += *q == '|';
        FOR(i, n) item_get(r->items, i, w, sizeof w), snprintf(t, sizeof t, "w-v-%d", i), mi(t, w, "", 0, (int)row_get(r) == i);
      }
      menu_open((float)g_mx, (float)g_my, 130);
    }
  }
  else if (PRE("w-v-") && g_target < nrw) row_put(&rw[g_target], rw[g_target].idx, atoi(a)), update(), commit(_("Change value"));
  else if (PRE("k-")) {
    int n = 0, k = 1;
    sscanf(a, "%d-%d", &n, &k);
    if (n + k <= nrw) row_key(n, k);
  }
  else if (IS("u-mod")) mod_menu(0);
  else if (IS("u-con")) mod_menu(1);
  else if ((PRE("mn-") || PRE("ca-")) && o) {
    int con = c[0] == 'c';
    if (g_mode == MD_SCULPT) commit(_("Sculpt"));
    mod_add(o, atoi(a), con);
    if (con) {                                               /* the other selected one is what is meant */
      Mod *m = &o->con[o->ncon - 1];
      FOR(i, sc->no) if (sc->o[i].sel && sc->o[i].id != o->id && con_def[m->type].p[0].kind == P_OBJ) m->v[0] = sc->o[i].id;
    }
    update(), commit(con ? _("Add constraint") : _("Add modifier"));
    if (!con) g_tab = T_MOD;
  }
  else if (o && (PRE("ms-") || PRE("cs-") || PRE("mx-") || PRE("cx") || PRE("mu-") || PRE("ma-"))) {
    int con = c[0] == 'c', i = atoi(c + 3), *n = con ? &o->ncon : &o->nmod;
    Mod *m = con ? o->con : o->mod;
    if (i < 0 || i >= *n) return;
    if (c[1] == 's') m[i].show = !m[i].show;
    if (c[1] == 'x') memmove(m + i, m + i + 1, sizeof *m * (size_t)(*n - i - 1)), --*n;
    if (c[1] == 'u' && i) {
      Mod t = m[i];
      m[i] = m[i - 1], m[i - 1] = t;
    }
    if (c[1] == 'a') {
      char t[90];
      snprintf(t, sizeof t, "{\"id\":%d,\"modifier\":\"%s\"}", o->id, m[i].name);
      act(_("Apply modifier"), "modifier_apply", "%s", t);
      return;
    }
    update(), commit(_("Modifiers"));
  }
  else if (IS("mt-new")) mat_new();
  else if (IS("mt-pick")) {
    char t[24];
    g_nmenu = 0;
    FOR(i, sc->nm) snprintf(t, sizeof t, "mp-%d", sc->m[i].id), mi(t, sc->m[i].name, "", 0xf53f, 0);
    if (g_nmenu) menu_open((float)g_mx, (float)g_my, 150);
  }
  else if (PRE("mp-") && d && mat_get(sc, atoi(a))) {
    if (!d->nmat) d->mat = xrealloc(d->mat, sizeof(int)), d->nmat = 1, g_slotm = 0;
    d->mat[CLAMP(g_slotm, 0, d->nmat - 1)] = atoi(a);
    update(), commit(_("Choose material"));
  }
  else if (PRE("s-")) g_slotm = atoi(a);
  else if (IS("mt-del") && d && d->nmat) {
    int k = CLAMP(g_slotm, 0, d->nmat - 1);
    memmove(d->mat + k, d->mat + k + 1, sizeof(int) * (size_t)(d->nmat - k - 1));
    d->nmat--;
    if (d->kind == D_MESH) {
      PMesh *m = data_own(d);
      FOR(i, m->nf) if (m->fm[i] >= k && m->fm[i] > 0) m->fm[i]--;
      mesh_new_gen(m);
    }
    update(), commit(_("Remove material"));
  }
  else if (IS("mt-set") && edited()) {
    PMesh *m = data_own(edited());
    FOR(i, m->nf) if (m->ff[i] & SEL) m->fm[i] = (short)g_slotm;
    mesh_new_gen(m), update(), commit(_("Assign material"));
  }
  else if (IS("u-tex")) {
    static const char *const w[] = { "ShaderNodeTexChecker", "ShaderNodeTexNoise", "ShaderNodeTexVoronoi", "ShaderNodeTexWave", "ShaderNodeTexBrick", "ShaderNodeTexGradient", "ShaderNodeTexMagic" };
    g_nmenu = 0;
    mi("tx-img", _("Image…"), "", 0xf03e, 0);
    FOR(i, COUNT(w)) {
      char t[24];
      int k = node_find(w[i]);
      snprintf(t, sizeof t, "tx-%d", k), mi(t, node_def[k].label, "", 0, 0);
    }
    menu_open((float)g_mx, (float)g_my, 150);
  }
  else if (IS("tx-img")) ask_file(FK_TEX, "");
  else if (PRE("tx-") && cur_mat()) mat_texture(cur_mat(), IS("tx-off") ? -1 : atoi(a), 5, 0), update(), commit(_("Texture"));
  else if (PRE("tex:") && cur_mat()) {
    char err[300] = "";
    int id = img_load(sc, a, err, sizeof err);
    if (!id) info(_("Cannot open the image"), err);
    else {
      mat_texture(cur_mat(), node_find("ShaderNodeTexImage"), 1, id), update(), commit(_("Image texture"));
      if (d && d->kind == D_MESH && !d->m->uv) toast(_("There is no UV map. Unwrap on the Data tab"));
      if (g_shade == ST_SOLID) g_shade = ST_MATERIAL;
    }
  }
  else if (IS("w-plain")) world_link(NULL), commit(_("World"));
  else if (IS("w-sky")) {
    int k = world_node("ShaderNodeBackground");
    if (k >= 0 && sc->world.n[k].in[1].v[0] == 1) sc->world.n[k].in[1].v[0] = .15f;      /* the sun is bright */
    world_link("ShaderNodeTexSky"), commit(_("World: sky"));
  }
  else if (IS("w-env")) ask_file(FK_ENV, "");
  else if (PRE("env:")) {
    char err[300] = "";
    int id = img_load(sc, a, err, sizeof err), k;
    if (!id) info(_("Cannot open the image"), err);
    else {
      world_link("ShaderNodeTexEnvironment");
      if ((k = world_node("ShaderNodeTexEnvironment")) >= 0) sc->world.n[k].img = id;
      update(), commit(_("World: image"));
    }
  }
  /* seeing */
  else if (PRE("sh-")) g_shade = atoi(a), R.show = 0;
  else if (IS("v-cam")) {
    if (g_cam) cam_free();
    else if (!obj_get(sc, sc->camera)) toast(_("There is no camera (Add → Camera)"));
    else g_cam = 1;
  }
  else if (IS("v-persp")) cam_free(), g_persp = !g_persp;
  else if (IS("v-xray")) g_xray = !g_xray;
  else if (IS("v-over")) g_overlay = !g_overlay;
  else if (IS("v-side")) g_panel = !g_panel, show(E_RIGHT, g_panel);
  else if (IS("v-all") || IS("v-sel")) cam_free(), cam_go(cam_fit(C, IS("v-sel")));
  else if (IS("v-camhere")) {
    Obj *k = obj_get(sc, sc->camera);
    Data *e = k ? data_get(sc, k->data) : NULL;
    Mat w = mat_id();
    if (!e) return;
    cam_free(), view_set();
    FOR(r, 3) w.m[r][0] = cmp(W.x, r), w.m[r][1] = cmp(W.y, r), w.m[r][2] = cmp(W.z, r), w.m[r][3] = cmp(W.e, r);
    if (W.ortho) FOR(r, 3) w.m[r][3] -= cmp(W.z, r) * C.h * 47;
    obj_set_world(sc, k, &w);
    e->ortho = W.ortho;
    if (W.ortho) e->ortho_scale = 2 * MAX(W.tx, W.ty);
    update(), commit(_("Match the camera to the view"));
    g_cam = 1;
  }
  else if (PRE("v-")) {
    char t[12];
    snprintf(t, sizeof t, "%s", a);
    for (char *p = t; *p; p++) *p &= ~32;
    axis_view(t);
  }
  else if (IS("c-render")) {
    if (R.kind >= 2) toast(_("Already rendering"));
    else render_go(2, 1);
  }
  else if (IS("c-show")) {
    if (!R.show && (!R.tex || g_shade == ST_RENDER)) toast(_("There is no result yet (F12)"));
    else R.show = !R.show;
  }
  else if (IS("c-stop")) {
    if (R.kind == 3) scene_frame(sc, R.was), update();
    if (R.kind >= 2) render_kill();
  }
  else if (IS("c-saveimg")) {
    if (!R.show || !R.last) toast(_("There is no result yet (F12)"));
    else ask_file(FK_IMG, "png");
  }
  else if (PRE("imgto:")) {
    if (R.last && png_save(a, R.last, R.lw, R.lh)) web_download(a), toast(_("Image saved"));
    else info(_("Cannot save"), a);
  }
  else if (IS("c-seq")) ask_file(FK_SEQ, "png");
  else if (PRE("seqto:")) {
    if (R.kind >= 2) return;
    snprintf(R.path, sizeof R.path, "%s", a);
    R.f = R.f0 = sc->set.start, R.f1 = sc->set.end, R.was = sc->set.frame;
    render_go(3, 1);
  }
  /* time */
  else if (IS("tm-play")) play(g_play <= 0);
  else if (IS("tm-first")) frame_to(sc->set.start);
  else if (IS("tm-last")) frame_to(sc->set.end);
  else if (IS("tm-prev")) key_jump(-1);
  else if (IS("tm-next")) key_jump(1);
  else if (IS("tm-auto")) g_autokey = !g_autokey;
  else if (IS("u-boo")) bool_menu();
  else if (IS("u-add")) g_nmenu = 0, menu_fill("add"), menu_open((float)g_mx, (float)g_my, 190);
  else if (IS("u-shade")) {
    g_nmenu = 0;
    mi("sh-3", _("Wireframe"), "", 0, g_shade == ST_WIRE), mi("sh-1", _("Solid shading"), "", 0, g_shade == ST_SOLID), mi("sh-2", _("Material"), "", 0, g_shade == ST_MATERIAL), mi("sh-0", _("Render"), "", 0, g_shade == ST_RENDER);
    menu_open((float)g_mx, (float)g_my, 160);
  }
  else if (PRE("boo-")) bool_do(atoi(a));
  touch();
}
#undef IS
/* ── the pointer ───────────────────────────────────────────────────── */
#define ONLY_SCRIPT() do { if (*g_shot && !g_scripted) return 0; } while (0)

static int over_ui(double x, double y) {
  if (g_dlg || !inside(g_view, x, y)) return 1;
  if (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) return 1;
  return g_panel && inside(el_box(g_el[E_RIGHT]), x, y);
}
static int scrub_row(double x, double y) {                   /* the label of a number: dragging changes it */
  char id[16];
  if (g_dlg || g_menu_on || !g_panel || !inside(el_box(g_el[E_PANEL]), x, y)) return -1;
  FOR(i, nrw) {
    int e;
    if (rw[i].kind != P_FLOAT && rw[i].kind != P_INT && rw[i].kind != P_ANGLE) continue;
    snprintf(id, sizeof id, "l-%d", i);
    if ((e = by_id(id)) >= 0 && inside(el_box(e), x, y)) return i;
  }
  return -1;
}
static void cursor_to(double x, double y) {
  V3 o, d, n, p;
  double t = 1e300;
  int f = 0;
  ray_at(x, y, &o, &d);
  if (scene_ray(sc, o, d, 1e300, 0, &t, &n, &f)) p = vmad(o, d, t);
  else if (!ray_plane(x, y, V3A(sc->cursor), W.z, &p)) return;
  sc->cursor[0] = p.x, sc->cursor[1] = p.y, sc->cursor[2] = p.z;
  update(), touch();
}
static void q_move(double x, double y) {
  Q.x = x, Q.y = y;
  if (Q.wait) {
    Q.x0 = x, Q.y0 = y, Q.wait = 0;
    return;
  }
  if (Q.kind == Q_LOOP && edited()) {
    Data *d = edited();
    pm_free(d->m);
    d->m = pm_copy(Q.m0);
    Q.edge = pick_elem(x, y, 1);
  }
  q_apply();
}
static void press(double x, double y, int mods) {
  int h, n = nav_at(x, y);
  M.x0 = M.x = x, M.y0 = M.y = y, M.moved = 0;
  if (Q.kind) {
    q_move(x, y), q_done();
    return;
  }
  if (R.show) return;
  if (n >= 0 && g_view.w >= 260) {
    M.kind = M_NAV, M.row = n;
    return;
  }
  if (mods & LUNA_MOD_ALT && !(g_mode == MD_EDIT)) {
    M.kind = mods & LUNA_MOD_SHIFT ? M_PAN : M_ORBIT;
    return;
  }
  if (g_mode == MD_SCULPT) {
    Sc.on = 0;
    sculpt_at(x, y, 1, mods);
    M.kind = Sc.on || !g_touched ? M_SCULPT : M_ORBIT;
    if (!Sc.on && !g_touched) M.kind = M_ORBIT;
    return;
  }
  if ((h = handle_at(x, y)) >= 0) {
    if (q_begin(g_tool, cmd_label(g_tool == 1 ? "q-1" : g_tool == 2 ? "q-2" : "q-3"))) Q.axis = h < 3 ? h : -1, Q.drag = 1, M.kind = M_TOOL;
    return;
  }
  if (g_tool == 4) {
    cursor_to(x, y);
    M.kind = M_NONE;
    return;
  }
  M.kind = M_BOX;
}
static void drag(double x, double y) {
  double dx = x - M.x, dy = y - M.y;
  if (!M.moved && hypot(x - M.x0, y - M.y0) < 4) return;
  if (!M.moved && M.kind == M_BOX && g_touched) M.kind = M_ORBIT;
  M.moved = 1;
  M.x = x, M.y = y;
  if (M.kind == M_ORBIT || M.kind == M_NAV) {
    if (g_auto && !g_cam) g_persp = 1, g_auto = 0;
    cam_orbit(dx, dy);
  }
  if (M.kind == M_PAN) cam_pan(dx, dy);
  if (M.kind == M_ZOOM) cam_zoom(pow(1.008, dy), g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  if (M.kind == M_TOOL) q_move(x, y);
  if (M.kind == M_SCULPT) {
    double n = fmax(ceil(hypot(dx, dy) / fmax(g_brad * .18, 2)), 1);
    if (g_brush == B_GRAB) n = 1;
    n = fmin(n, 24);
    for (int i = 1; i <= n; i++) sculpt_at(x - dx * (n - i) / n, y - dy * (n - i) / n, 0, g_mods);
  }
  if (M.kind == M_TIME) {
    Box b = line_box();
    frame_to(CLAMP(floor(sc->set.start + (x - b.x) / b.w * (sc->set.end - sc->set.start) + .5), sc->set.start, sc->set.end));
  }
  if (M.kind == M_SCRUB && M.row < nrw) {
    Row *r = &rw[M.row];
    double k = r->kind == P_ANGLE ? DEG * .5 : r->kind == P_INT ? .1 : fmax(fabs(M.v0) * .01, .01), v = M.v0 + (x - M.x0) * k * (g_mods & LUNA_MOD_SHIFT ? .1 : 1);
    char id[16];
    row_put(r, r->idx, v);
    update();
    snprintf(id, sizeof id, "i-%d", M.row);
    row_num(r, r->was, sizeof r->was);
    if (by_id(id) >= 0) luna_set_value(by_id(id), r->was);
  }
  redraw();
}
static void release(double x, double y) {
  int k = M.kind;
  M.kind = M_NONE;
  if (k == M_TOOL) q_done();
  if (k == M_NAV && !M.moved && M.row < 6) {
    static const char *const w[] = { "RIGHT", "BACK", "TOP", "LEFT", "FRONT", "BOTTOM" };
    axis_view(w[M.row]), g_auto = 1;
  }
  if (k == M_SCULPT) {
    if (edited()) commit(brush_def[g_brush].name);
    Sc.on = 0;
  }
  if (k == M_SCRUB && M.moved) commit(_("Change value"));
  if ((k == M_BOX || (k == M_ORBIT && g_touched)) && !M.moved && g_mode != MD_SCULPT) {
    if (edited()) click_elem(x, y, g_mods);
    else click_object(x, y, g_mods);
  }
  else if (k == M_BOX && M.moved) select_box((Box) { (float)fmin(M.x0, x), (float)fmin(M.y0, y), (float)fabs(x - M.x0), (float)fabs(y - M.y0) }, g_mods);
  if (k == M_RIGHT && !M.moved) context(x, y);
  redraw();
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  int n;
  ONLY_SCRIPT();
  (void)ud;
  g_mods = mods;
  if (action == LUNA_RELEASE) {
    if (M.kind == M_NONE || (M.btn != button)) return 0;
    release(x, y);
    return 1;
  }
  if (action != LUNA_PRESS) return 0;
  g_mx = x, g_my = y;
  g_now = luna_platform_time();
  if (M.kind) return 1;
  M.btn = button;
  M.x0 = M.x = x, M.y0 = M.y = y, M.moved = 0;
  if (!g_dlg && !g_menu_on && inside(el_box(g_el[E_LINE_]), x, y)) {
    M.kind = M_TIME, M.moved = 1;
    play(0);
    drag(x, y);
    return 1;
  }
  if (Q.kind && button != LUNA_MOUSE_BUTTON_MIDDLE) {
    if (button == LUNA_MOUSE_BUTTON_RIGHT) q_cancel();
    else q_done();
    return 1;
  }
  if (over_ui(x, y)) {
    if (button == LUNA_MOUSE_BUTTON_RIGHT && !g_dlg) {
      menu_close();
      context(x, y);
      return 1;
    }
    if (g_menu_on && !g_dlg && !inside(el_box(g_el[E_MENU]), x, y) && !inside(el_box(by_id("top")), x, y)) menu_close();
    if (button == LUNA_MOUSE_BUTTON_LEFT && (n = scrub_row(x, y)) >= 0) {
      if (luna_focused_element() >= 0) luna_focus_element(-1);
      M.kind = M_SCRUB, M.row = n, M.v0 = row_get(&rw[n]);
      return 1;
    }
    return 0;
  }
  if (g_menu_on) {
    menu_close();
    return 1;
  }
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  if (button == LUNA_MOUSE_BUTTON_MIDDLE) {
    M.kind = mods & LUNA_MOD_SHIFT ? M_PAN : mods & LUNA_MOD_CONTROL ? M_ZOOM : M_ORBIT;
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    if (mods & LUNA_MOD_SHIFT) cursor_to(x, y);
    else M.kind = M_RIGHT;
    return 1;
  }
  press(x, y, mods);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  ONLY_SCRIPT();
  (void)ud;
  g_mx = x, g_my = y;
  if (M.kind == M_RIGHT && hypot(x - M.x0, y - M.y0) > 5) M.kind = M_ORBIT;
  if (M.kind != M_NONE) {
    drag(x, y);
    return 1;
  }
  if (Q.kind) {
    q_move(x, y);
    return 1;
  }
  if (!over_ui(x, y) && (g_mode == MD_SCULPT || handles(&(V3) { 0, 0, 0 }) || nav_at(x, y) >= 0)) redraw();
  return 0;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  ONLY_SCRIPT();
  (void)ud;
  luna_get_pointer(&x, &y);
  if (Q.kind && (Q.kind == Q_LOOP || Q.kind == Q_BEVEL || Q.kind == Q_SLIDE)) {
    Q.seg = CLAMP(Q.seg + (dy > 0 ? 1 : -1), 1, 50);
    q_apply();
    return 1;
  }
  if (Q.kind && g_prop && Q.m0 && Q.kind <= Q_SCALE) {
    PMesh *was = edited()->m;
    g_radius = CLAMP(g_radius * pow(1.1, dy > 0 ? 1 : -1), .001, 1e5);
    edited()->m = Q.m0;
    q_weights(Q.m0, &active()->world);
    edited()->m = was;
    if (edited()->m != Q.m0) {
      PMesh *m = data_own(edited());
      memcpy(m->v, Q.m0->v, sizeof(V3) * (size_t)m->nv);
    }
    q_apply();
    return 1;
  }
  if (over_ui(x, y) || R.show) return 0;
  menu_close();
  if (g_mods & LUNA_MOD_SHIFT) cam_pan((dx ? dx : dy) * 40, 0);
  else cam_zoom(pow(1.13, -dy), x, y);
  return 1;
}
/* one finger uses the tool or turns the view, two fingers move and zoom, a long press opens the menu */
static struct { int on, n, dead; int64_t id, id2; double x, y, x2, y2, t; } T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  (void)ud;
  g_touched = 1;
  if (down && !T.on) {
    M.kind = M_NONE;
    if (over_ui(e->x, e->y) && !(!g_dlg && !g_menu_on && inside(el_box(g_el[E_LINE_]), e->x, e->y)) && scrub_row(e->x, e->y) < 0) return 0;
    T.on = T.n = 1, T.id = e->id, T.x = e->x, T.y = e->y, T.dead = 0;
    T.t = luna_platform_time();
    on_move(e->x, e->y, NULL);
    on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL);
    return 1;
  }
  if (!T.on) return 0;
  if (down) {
    if (T.n == 1) {
      if (M.kind == M_TOOL) q_cancel();
      M.kind = M_NONE;
      T.id2 = e->id, T.x2 = e->x, T.y2 = e->y, T.n = 2;
    }
    return 1;
  }
  if (T.n == 2) {
    double mx = (T.x + T.x2) / 2, my = (T.y + T.y2) / 2, d = hypot(T.x - T.x2, T.y - T.y2), nd;
    if (e->id == T.id) T.x = e->x, T.y = e->y;
    else if (e->id == T.id2) T.x2 = e->x, T.y2 = e->y;
    else return 1;
    if (up) {
      T.n = T.on = 0;
      return 1;
    }
    cam_pan((T.x + T.x2) / 2 - mx, (T.y + T.y2) / 2 - my);
    nd = hypot(T.x - T.x2, T.y - T.y2);
    if (d > 20 && nd > 20) cam_zoom(d / nd, (T.x + T.x2) / 2, (T.y + T.y2) / 2);
    return 1;
  }
  if (e->id != T.id) return 1;
  T.x = e->x, T.y = e->y;
  if (up) {
    T.on = 0;
    if (M.kind && !T.dead) release(e->x, e->y);
    M.kind = M_NONE;
  }
  else if (M.kind) drag(e->x, e->y);
  return 1;
}

/* ── keys ──────────────────────────────────────────────────────────── */
static int on_key(int key, int scan, int action, int mods, void *ud) {
  int ctl = mods & (MAC ? LUNA_MOD_SUPER | LUNA_MOD_CONTROL : LUNA_MOD_CONTROL), sh = !!(mods & LUNA_MOD_SHIFT), alt = !!(mods & LUNA_MOD_ALT), foc = typing(), enter = key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER;
  ONLY_SCRIPT();
  (void)scan;
  (void)ud;
  if (key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER) {
    int bit = key == LUNA_KEY_LEFT_SHIFT || key == LUNA_KEY_LEFT_SHIFT + 4 ? LUNA_MOD_SHIFT : key == LUNA_KEY_LEFT_SHIFT + 1 || key == LUNA_KEY_LEFT_SHIFT + 5 ? LUNA_MOD_CONTROL : key == LUNA_KEY_LEFT_SHIFT + 2 || key == LUNA_KEY_LEFT_SHIFT + 6 ? LUNA_MOD_ALT : LUNA_MOD_SUPER;
    g_mods = action == LUNA_RELEASE ? mods & ~bit : mods | bit;
    if (Q.kind) q_apply();
    return 0;
  }
  g_mods = mods;
  if (action == LUNA_RELEASE) return 0;
#ifdef __EMSCRIPTEN__
  if (mods & LUNA_MOD_SUPER) ctl = 1;
#endif
  if (luna_ime_composing()) return foc ? 0 : 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_menu_on) menu_close();
    else if (g_dlg) post("d-no");
    else if (foc) luna_focus_element(-1);
    else if (Q.kind) q_cancel();
    else if (R.show) R.show = 0, touch();
    else if (g_play > 0) play(0);
    return 1;
  }
  if (g_dlg) {
    if (enter && (!foc || by_id("d-code") < 0 || ctl)) {
      post("d-ok");
      return 1;
    }
    return foc ? 0 : 1;
  }
  if (foc) {
    if (enter) {
      luna_focus_element(-1);
      return 1;
    }
    if (!(ctl && (key == LUNA_KEY_S || key == LUNA_KEY_O || key == LUNA_KEY_N || key == LUNA_KEY_Q))) return 0;
  }
  if (Q.kind) {
    size_t n = strlen(Q.num);
    int c = key >= '0' && key <= '9' ? key : key >= LUNA_KEY_KP_0 && key < LUNA_KEY_KP_0 + 10 ? '0' + key - LUNA_KEY_KP_0 : key == '.' || key == LUNA_KEY_KP_DECIMAL ? '.' : 0;
    if (enter || key == LUNA_KEY_SPACE) q_done();
    else if (key == LUNA_KEY_X || key == LUNA_KEY_Y || key == LUNA_KEY_Z) q_axis(key - LUNA_KEY_X, sh);
    else if (c && n < sizeof Q.num - 1) Q.num[n] = (char)c, Q.num[n + 1] = 0, q_apply();
    else if (key == '-' || key == LUNA_KEY_KP_SUBTRACT) {
      if (*Q.num == '-') memmove(Q.num, Q.num + 1, n);
      else if (n < sizeof Q.num - 1) memmove(Q.num + 1, Q.num, n + 1), *Q.num = '-';
      q_apply();
    }
    else if (key == LUNA_KEY_BACKSPACE && n) Q.num[n - 1] = 0, q_apply();
    else if (key == LUNA_KEY_I && Q.kind == Q_INSET) Q.plane = !Q.plane, q_apply();
    else if (key == LUNA_KEY_V && Q.kind == Q_BEVEL) Q.plane = !Q.plane, q_apply();
    else if (key == LUNA_KEY_G && Q.kind <= Q_SCALE) q_cancel(), post("q-1");
    else if (key == LUNA_KEY_R && Q.kind <= Q_SCALE) q_cancel(), post("q-2");
    else if (key == LUNA_KEY_S && Q.kind <= Q_SCALE) q_cancel(), post("q-3");
    redraw();
    return 1;
  }
  {
    enum { ANY = 1, OBJ = 2, EDT = 4, SCU = 8 };
    static const struct { int key, ctl, sh, alt, where; const char *c; } cut[] = {
      { LUNA_KEY_N, 1, 0, 0, ANY, "c-new" }, { LUNA_KEY_O, 1, 0, 0, ANY, "c-open" }, { LUNA_KEY_S, 1, 0, 0, ANY, "c-save" }, { LUNA_KEY_S, 1, 1, 0, ANY, "c-saveas" }, { LUNA_KEY_E, 1, 0, 0, ANY, "c-export" }, { LUNA_KEY_Q, 1, 0, 0, ANY, "c-quit" },
      { LUNA_KEY_Z, 1, 0, 0, ANY, "c-undo" }, { LUNA_KEY_Z, 1, 1, 0, ANY, "c-redo" }, { LUNA_KEY_Y, 1, 0, 0, ANY, "c-redo" }, { LUNA_KEY_I, 1, 0, 0, OBJ | EDT, "c-inv" }, { LUNA_KEY_J, 1, 0, 0, OBJ, "o:join" }, { LUNA_KEY_P, 1, 0, 0, OBJ, "o:parent_set" }, { LUNA_KEY_P, 0, 0, 1, OBJ, "o:parent_clear" }, { LUNA_KEY_A, 1, 0, 0, OBJ, "o:transform_apply" },
      { LUNA_KEY_G, 0, 0, 0, OBJ | EDT, "q-1" }, { LUNA_KEY_R, 0, 0, 0, OBJ | EDT, "q-2" }, { LUNA_KEY_S, 0, 0, 0, OBJ | EDT, "q-3" }, { LUNA_KEY_D, 0, 1, 0, OBJ | EDT, "c-dup" }, { LUNA_KEY_D, 0, 0, 1, OBJ, "o:duplicate:{\"linked\":1}" }, { LUNA_KEY_X, 0, 0, 0, OBJ, "c-del" }, { LUNA_KEY_DELETE, 0, 0, 0, OBJ, "c-del" }, { LUNA_KEY_BACKSPACE, 0, 0, 0, OBJ, "c-del" }, { LUNA_KEY_X, 0, 0, 0, EDT, "u-del" }, { LUNA_KEY_DELETE, 0, 0, 0, EDT, "u-del" },
      { LUNA_KEY_A, 0, 0, 0, OBJ | EDT, "c-all" }, { LUNA_KEY_A, 0, 0, 1, OBJ | EDT, "c-none" }, { LUNA_KEY_A, 0, 1, 0, OBJ, "u-add" }, { LUNA_KEY_H, 0, 0, 0, OBJ | EDT, "c-hide" }, { LUNA_KEY_H, 0, 0, 1, OBJ | EDT, "c-reveal" }, { LUNA_KEY_I, 0, 0, 0, OBJ, "c-key" }, { LUNA_KEY_M, 0, 0, 0, OBJ, "c-coll" }, { LUNA_KEY_M, 0, 0, 0, EDT, "u-merge" },
      { LUNA_KEY_E, 0, 0, 0, EDT, "x-1" }, { LUNA_KEY_I, 0, 0, 0, EDT, "x-2" }, { LUNA_KEY_B, 1, 0, 0, EDT, "x-3" }, { LUNA_KEY_R, 1, 0, 0, EDT, "x-4" }, { LUNA_KEY_S, 0, 0, 1, EDT, "x-5" }, { LUNA_KEY_F, 0, 0, 0, EDT, "e:edge_face_add" }, { LUNA_KEY_N, 0, 1, 0, EDT, "e:normals_make_consistent" }, { LUNA_KEY_L, 0, 0, 0, EDT, "e:select_linked" }, { LUNA_KEY_P, 0, 0, 0, EDT, "c-sep" }, { LUNA_KEY_O, 0, 0, 0, EDT, "c-prop" }, { LUNA_KEY_1, 0, 0, 0, EDT, "sm-0" }, { LUNA_KEY_2, 0, 0, 0, EDT, "sm-1" }, { LUNA_KEY_3, 0, 0, 0, EDT, "sm-2" },
      { LUNA_KEY_KP_1, 0, 0, 0, ANY, "v-front" }, { LUNA_KEY_KP_3, 0, 0, 0, ANY, "v-right" }, { LUNA_KEY_KP_7, 0, 0, 0, ANY, "v-top" }, { LUNA_KEY_KP_1, 1, 0, 0, ANY, "v-back" }, { LUNA_KEY_KP_3, 1, 0, 0, ANY, "v-left" }, { LUNA_KEY_KP_7, 1, 0, 0, ANY, "v-bottom" }, { LUNA_KEY_KP_5, 0, 0, 0, ANY, "v-persp" }, { LUNA_KEY_KP_0, 0, 0, 0, ANY, "v-cam" }, { LUNA_KEY_KP_DECIMAL, 0, 0, 0, ANY, "v-sel" }, { LUNA_KEY_KP_0, 1, 0, 1, ANY, "v-camhere" },
      { LUNA_KEY_1, 0, 0, 0, OBJ | SCU, "v-front" }, { LUNA_KEY_3, 0, 0, 0, OBJ | SCU, "v-right" }, { LUNA_KEY_7, 0, 0, 0, ANY, "v-top" }, { LUNA_KEY_5, 0, 0, 0, ANY, "v-persp" }, { LUNA_KEY_0, 0, 0, 0, ANY, "v-cam" }, { '.', 0, 0, 0, ANY, "v-sel" }, { LUNA_KEY_HOME, 0, 0, 0, ANY, "v-all" }, { LUNA_KEY_N, 0, 0, 0, ANY, "v-side" }, { LUNA_KEY_Z, 0, 0, 1, ANY, "v-xray" }, { LUNA_KEY_Z, 0, 0, 0, ANY, "u-shade" }, { LUNA_KEY_C, 0, 1, 0, ANY, "c-cur0" },
      { LUNA_KEY_SPACE, 0, 0, 0, ANY, "tm-play" }, { LUNA_KEY_F12, 0, 0, 0, ANY, "c-render" }, { LUNA_KEY_F12, 1, 0, 0, ANY, "c-seq" }, { LUNA_KEY_F11, 0, 0, 0, ANY, "c-show" }, { LUNA_KEY_F9, 0, 0, 0, ANY, "c-last" } };
    int here = g_mode == MD_OBJECT ? OBJ : g_mode == MD_EDIT ? EDT : SCU;
    FOR(i, COUNT(cut)) if (cut[i].key == key && cut[i].ctl == !!ctl && cut[i].sh == sh && cut[i].alt == alt && (cut[i].where & (here | ANY))) {
        post(cut[i].c);
        return 1;
      }
  }
  if (key == LUNA_KEY_TAB) set_mode(ctl ? g_mode == MD_SCULPT ? MD_OBJECT : MD_SCULPT : g_mode ? MD_OBJECT : MD_EDIT);
  else if (key == LUNA_KEY_LEFT || key == LUNA_KEY_RIGHT) frame_to(sc->set.frame + (key == LUNA_KEY_LEFT ? -1 : 1));
  else if (key == LUNA_KEY_UP || key == LUNA_KEY_DOWN) key_jump(key == LUNA_KEY_UP ? 1 : -1);
  else if (g_mode == MD_SCULPT && key == LUNA_KEY_F && !ctl) {
    q_begin(sh ? Q_STRENGTH : Q_RADIUS, _("Brush"));
    Q.was = sh ? g_bstr : g_brad;
  }
  else if (g_mode == MD_SCULPT && (key == '[' || key == ']')) g_brad = CLAMP(g_brad * (key == '[' ? .85 : 1.18), 4, 500), touch();
  return 1;
}
static int on_char(unsigned int c, void *ud) {
  ONLY_SCRIPT();
  (void)ud, (void)c;
  return !typing();
}

/* ── requests from Python ──────────────────────────────────────────── */
static int g_head, g_in, g_inview;                           /* g_head: without a window; g_in: a script is at work */
static unsigned g_ingen;
static char g_inlabel[80];
static int ui_op(const J *a, Buf *o) {
  const J *e = j_get(a, "eye"), *t = j_get(a, "target");
  const char *s;
  static const char *const sh[] = { "RENDERED", "SOLID", "MATERIAL", "WIREFRAME" };
  view_set();
  if (j_num(a, "get", 0)) {
    buf_str(o, "{\"eye\":[");
    FOR(r, 3) buf_fmt(o, "%s%.9g,%.9g,%.9g,%.9g", r ? "," : "", cmp(W.x, r), cmp(W.y, r), cmp(W.z, r), cmp(W.e, r));
    buf_fmt(o, "],\"half\":[%.9g,%.9g,%.9g,%.9g],\"ortho\":%d,\"target\":[%.9g,%.9g,%.9g],\"dist\":%.9g,\"cam\":%d,\"size\":[%d,%d],\"shading\":\"%s\"}", W.tx, W.ty, W.ox, W.oy, W.ortho, C.t.x, C.t.y, C.t.z, PERSP_D, g_cam, MAX((int)g_view.w, 64), MAX((int)g_view.h, 64), sh[g_shade]);
    return 1;
  }
  if ((s = j_str(a, "shading", NULL))) FOR(i, 4) if (!strcmp(s, sh[i])) g_shade = i;
  if (e && e->t == J_ARR && e->n == 12) {
    cam_free();
    C.x = vnorm(v3(e->a[0].v, e->a[4].v, e->a[8].v)), C.z = vnorm(v3(e->a[2].v, e->a[6].v, e->a[10].v)), C.y = vcross(C.z, C.x);
    C.t = vmad(v3(e->a[3].v, e->a[7].v, e->a[11].v), C.z, -PERSP_D);
    g_turn = -1;
  }
  if (j_get(a, "dist")) cam_free(), C.h = CLAMP(j_num(a, "dist", 10) / 1.35, .002, 1e5);
  if (t && t->t == J_ARR && t->n == 3) cam_free(), C.t = v3(t->a[0].v, t->a[1].v, t->a[2].v), g_turn = -1;
  if ((s = j_str(a, "persp", NULL))) {
    if (!strcmp(s, "CAMERA")) g_cam = 1;
    else cam_free(), g_persp = *s == 'T' ? !g_persp : *s == 'P';
  }
  if ((s = j_str(a, "axis", NULL))) axis_view(s);
  if (j_num(a, "frame", 0)) scene_update(sc), cam_free(), cam_go(cam_fit(C, j_num(a, "frame", 0) == 1));
  if (g_turn >= 0) C = C1, g_turn = -1;                      /* at once: the next request may ask for a picture */
  if (j_num(a, "play", 0)) play(g_play <= 0);
  view_set();
  g_inview = 1;
  touch();
  return 1;
}
static int host_op(const char *op, const J *a, Buf *o, char *err, size_t cap, int *later) {
  int ok;
  if (g_head) return !strcmp(op, "begin") || !strcmp(op, "end") || !strcmp(op, "ui") || scene_op(sc, op, a, o, err, cap);
  if (!strcmp(op, "begin")) {
    q_cancel();
    if (g_dlg == DL_HUMAN) run("d-no");
    if (g_mode) set_mode(MD_OBJECT);
    g_in = 1, g_ingen = sc->gen;
    snprintf(g_inlabel, sizeof g_inlabel, "%s", j_str(a, "label", _("Script")));
    return 1;
  }
  if (!strcmp(op, "end")) {
    g_in = 0;
    if (sc->gen != g_ingen) scene_update(sc), commit(g_inlabel);
    mode_check(), touch();
    return 1;
  }
  if (!strcmp(op, "ui")) return ui_op(a, o);
  if (!strcmp(op, "render")) {
    if (R.kind >= 2) return snprintf(err, cap, _("Another rendering is running")), 0;
    *later = 1;
    return 1;
  }
  ok = scene_op(sc, op, a, o, err, cap);
  if (!strcmp(op, "new") || !strcmp(op, "open")) mode_check(), g_fit = !g_inview;
  redraw();
  return ok;
}
/* one line from the child: a request for the engine, or something to tell.  0: it is finished */
static int host_line(const char *s, void (*tell)(const J *)) {
  char err[400] = "";
  J *j = j_parse(s, strlen(s), err, sizeof err);
  const char *op = j_str(j, "op", NULL);
  Buf o = {0};
  int ok, later = 0;
  if (!op) {
    if (j) tell(j);
    j_free(j);
    return 0;
  }
  ok = host_op(op, j_get(j, "a"), &o, err, sizeof err, &later);
  if (later) g_job_arg = j, j = NULL;
  else py_reply(ok, &o, err);
  free(o.p);
  j_free(j);
  return 1;
}
/* many frames: while one is traced, the next is prepared and the last one is finished and written */
static void *fr_trace(void *p) {
  while (!render_step(((Fr *)p)->r, 0)) {}
  return NULL;
}
static int g_alone;                                          /* each picture by itself */
static int frames_out(const char *out, int f0, int f1) {
  static Past *past;
  static Fr a[3];
  char err[300] = "";
  J none = {0};
  const char *no = strchr(out, '#');
  int digits = no ? (int)strspn(no, "#") : 0;
  if (!no || !same_ext(out, "png")) return fputs(_("Put #### into the name for numbered images (e.g. cut_####.png)\n"), stderr), 2;
  for (int f = f0; f <= f1 + 2; f++) {
    Fr *open = &a[(f - f0) % 3], *trace = &a[(f - f0 + 2) % 3], *write = &a[(f - f0 + 1) % 3];
    pthread_t t, w;
    int nt = trace->r && !pthread_create(&t, NULL, fr_trace, trace), nw = write->r && !pthread_create(&w, NULL, fr_write, write);
    Render *made = NULL;
    if (f <= f1) scene_frame(sc, f), made = render_open(sc, &none, err, sizeof err);
    if (made && !g_alone) render_follow(made, &past, f - f0);
    if (nt) pthread_join(t, NULL);
    else if (trace->r) fr_trace(trace);
    if (nw) pthread_join(w, NULL);
    else if (write->r) fr_write(write);
    if (write->r) {
      render_free(write->r), free(write->px), write->r = NULL;
      if (!write->ok) return fprintf(stderr, _("Cannot write the image: %s\n"), write->path), 1;
      printf("%d\n", write->f), fflush(stdout);
    }
    if (f <= f1 && !made) return fprintf(stderr, "%s\n", err), 1;
    *open = (Fr) { .r = made, .f = f };
    snprintf(open->path, sizeof open->path, "%.*s%0*d%s", (int)(no - out), out, MIN(digits, 9), f, no + digits);
  }
  render_forget(&past);
  return 0;
}
#if HAS_PY
static void py_told(const J *j) {
  const char *t = j_str(j, "text", NULL), *l = j_str(j, "log", NULL);
  if (l && !strcmp(l, "ready")) py.ready = 1;
  else if (l) toast(l), fprintf(stderr, "%s\n", l);
  if (j_get(j, "port")) {
    py.port = (int)j_num(j, "port", 0);
    if (g_dlg == DL_MCP) mcp_dialog();
    touch();
  }
  if (j_get(j, "done")) {
    int ok = (int)j_num(j, "done", 0);
    snprintf(g_out, sizeof g_out, "%s%s", ok ? "" : _("Error\n"), t && *t ? t : ok ? _("Finished") : "");
    if (g_dlg == DL_SCRIPT) {
      if (!code_long()) {
        const char *v = val("d-code");
        char *c = strcpy(xalloc(strlen(v) + 1), v);
        free(g_code), g_code = c;
      }
      script_dialog();
    }
    else toast(ok ? _("The script has finished") : _("An error occurred in the script"));
  }
}
static void pump(void) {                                     /* a script asks for many things: they are answered without waiting for the next frame */
  double t = clock_s();
  Line *l;
  while (R.kind != 4 && (l = line_get(g_in ? 10 : 0))) {
    if (l->from == 2) {
      py_stop();
      g_in = 0;
      toast(_("Python has ended"));
      if (!strcmp(g_out, _("Running…"))) {
        snprintf(g_out, sizeof g_out, _("Error\n%s"), g_pyok ? _("Python ended early") : NO_PY);
        if (g_dlg == DL_SCRIPT) script_dialog();
      }
      else if (!g_pyok) info(_("Python cannot be used"), NO_PY);
      touch();
    }
    else if (l->from == 0) {
      g_pyok = 1;
      host_line(l->s, py_told);
      if (g_job_arg && R.kind != 4) render_stop(), render_go(4, !strcmp(j_str(j_get(g_job_arg, "a"), "style", "RENDER"), "RENDER"));
    }
    free(l);
    if (clock_s() - t > .05) break;
  }
  if (g_in) redraw();
}
static void tell_head(const J *j) {
  const char *t = j_str(j, "text", NULL), *o = j_str(j, "out", NULL), *l = j_str(j, "log", NULL);
  if (t) fputs(t, stdout), fflush(stdout), g_quit = 1 + !j_num(j, "done", 0);
  if (o) puts(o), fflush(stdout);
  if (l && strcmp(l, "ready")) fprintf(stderr, "%s\n", l);
}
static int headless(int mcp, const char *script, int port, int argc, char **argv) {
  char err[400] = "";
  Line *l;
  g_head = 1;
  if (!py_start(err, sizeof err)) return fprintf(stderr, "%s\n", err), 1;
  if (script) {
    size_t n = 0;
    unsigned char *f = file_read(script, &n);
    char *t = xalloc(n + 1);
    Buf o = {0};
    if (!f) return fprintf(stderr, _("Cannot open: %s\n"), script), py_stop(), 1;
    memcpy(t, f, n);
    buf_str(&o, "{\"ev\":\"run\",\"name\":"), j_text(&o, script), buf_str(&o, ",\"code\":"), j_text(&o, t), buf_str(&o, ",\"argv\":[");
    FOR(i, argc) buf_str(&o, i ? "," : ""), j_text(&o, argv[i]);
    buf_str(&o, "]}\n");
    py_write(o.p, o.n);
    free(o.p), free(t), free(f);
  }
  else if (mcp) reader_new(1, NULL);
  else py_event("serve", NULL, NULL, NULL, NULL, port);
  while (!g_quit) {
    l = line_get(-1);
    if (l->from == 0) host_line(l->s, tell_head);
    else if (l->from == 1) py_event("mcp", "line", l->s, NULL, NULL, 0);
    else if (l->from == 3) py_event("quit", NULL, NULL, NULL, NULL, 0);      /* what was asked before is answered first */
    else {
      free(l);
      break;
    }
    free(l);
  }
  py_stop();
  return g_quit > 1;
}
#endif

/* ── the frame ─────────────────────────────────────────────────────── */
static void on_frame(double dt, void *ud) {
  int n;
  (void)dt;
  (void)ud;
  g_now = luna_platform_time();
  if (*g_shot && !g_in && R.kind < 2) {
    g_scripted = 1;
    script();
    g_scripted = 0;
  }
  if ((n = g_ncmd)) {
    FOR(i, n) {
      char c[1100];
      strcpy(c, g_cmds[i]);
      run(c);
    }
    memmove(g_cmds, g_cmds + n, sizeof g_cmds[0] * (size_t)(g_ncmd - n));
    g_ncmd -= n;
  }
#if HAS_PY
  if (py.on) pump();
#endif
  if (!g_dlg && g_panel && !(g_ui & 1)) panel_poll();
  if (g_play > 0) play_step();
  cam_step();
  if (T.on && T.n == 1 && !T.dead && !M.moved && M.kind && M.kind != M_SCULPT && M.kind != M_TIME && g_now - T.t > .6) {
    T.dead = 1;
    if (M.kind == M_TOOL) q_cancel();
    M.kind = M_NONE;
    context(T.x, T.y);
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  if (g_ui || R.kind >= 2) {
    if (M.kind == M_SCRUB) g_ui &= ~1;
    ui_sync();
    g_ui = 0;
  }
  if ((T.on && !T.dead) || g_toast_end || g_turn >= 0 || g_play > 0 || g_frames < 6 || *g_shot) redraw();
}
static void on_render(int fw, int fh, void *ud) {
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw, g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  g_view = el_box(g_el[E_VIEW]);
  if (g_fit && g_view.w > 50) {
    g_fit = 0;
    C = cam_fit(cam_look(v3(.75, -.85, .55), v3(0, 0, 1)), 1);
    if (C.h < 4) C.h = 4;
    g_turn = -1;
  }
  view_set();
  luna_invalidate_gl_state();
  g_nv = 0;
  render_tick();
  if (g_view.w > 10 && g_view.h > 10 && G.ok && !R.show) scene();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glClearColor(.14f, .15f, .17f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  if (g_view.w > 10 && g_view.h > 10) {
    int x0 = (int)(g_view.x * g_px + .5f), y0 = (int)(g_view.y * g_px + .5f), w = (int)(g_view.w * g_px + .5f), h = (int)(g_view.h * g_px + .5f);
    if (G.ok && !R.show) picture(g_rtex, x0 / g_px, y0 / g_px, g_rw / g_px, g_rh / g_px, 1);
    luna_p_glEnable(GL_SCISSOR_TEST);
    luna_p_glScissor(x0, fh - y0 - h, w, h);
    if (g_shade == ST_RENDER && !R.show && R.tex && g_rkey) picture(R.tex, g_view.x, g_view.y, g_view.w, g_view.h, 0);
    overlay();
    flush();
    luna_p_glDisable(GL_SCISSOR_TEST);
  }
  draw_line();
  flush();
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  g_frames++;
  if (*g_shot && g_script_end && g_frames == g_script_end + 20) luna_request_screenshot(g_shot);
  luna_flush_pending_screenshot();
  if (*g_shot && g_script_end && g_frames > g_script_end + 24) {
#if HAS_PY
    py_stop();
#endif
    exit(0);
  }
}
static int on_close(void *ud) {
  (void)ud;
  if (g_quit || !changed()) return 1;
  post("c-quit");
  return 0;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  (void)ud;
  FOR(i, n) {
    snprintf(c, sizeof c, "%s:%s", same_ext(p[i], "b3d") ? "open" : same_ext(p[i], "py") ? "script" : same_ext(p[i], "hdr") ? "env" : ext_in(p[i], "png jpg jpeg bmp tga") ? "tex" : "import", p[i]);
    post(c);
  }
}
static void on_focus(int f, void *ud) {
  (void)ud;
  (void)f;
  g_mods = 0;
  redraw();
}
static unsigned char *disk_font(int k, size_t *n) {          /* fonts of the system, where the host has none to lend: Latin first, then Japanese */
  static const char *const p[] = {
#ifdef _WIN32
    "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/msgothic.ttc"
#elif defined(__APPLE__)
    "/System/Library/Fonts/Supplemental/Arial.ttf", "/System/Library/Fonts/Helvetica.ttc", "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc"
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"
#endif
  };
  static int at;
#if defined(__linux__) && !defined(__ANDROID__)
  if (k < 2) {
    char t[1024] = "";
    FILE *f = popen(k ? "fc-match -f '%{file}' sans:lang=ja 2>/dev/null" : "fc-match -f '%{file}' sans 2>/dev/null", "r");
    unsigned char *d = NULL;
    if (f) {
      if (!fgets(t, sizeof t, f)) *t = 0;
      pclose(f);
    }
    if (*t && (d = file_read(t, n))) return d;
  }
#endif
  if (k <= 0) at = 0;
  while (at < COUNT(p)) {
    unsigned char *d = file_read(p[at++], n);
    if (d) return d;
  }
  return NULL;
}
static unsigned char *ui_font(int k, size_t *n) {
  static const int r[] = { LUNA_FONT_REGULAR, LUNA_FONT_CJK, LUNA_FONT_SYMBOLS };
  if (!g_luna_platform.load_font) return disk_font(k, n);
  if (k >= COUNT(r)) return NULL;
  return g_luna_platform.load_font(r[k], n);
}
static void on_init(void *ud) {
  (void)ud;
  luna_register_js_handler("cmd", on_cmd);
  luna_wire_onclick_handlers();
  FOR(i, E_COUNT) {
    g_el[i] = by_id(el_id[i]);
    luna_dom_track(&g_el[i]);
  }
  if (luna_window_width < 760) g_panel = 0, show(E_RIGHT, 0);
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(360, 360, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_arg) open_file(g_arg);
  g_ui = 3;
}
/* B3_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,button[,mods]]] click or drag | %%x,y double click | @x,y hover | =id,text | text>file: the scene */
static void ptr_move(double x, double y) {                   /* as the window system sends it */
  if (!on_move(x, y, NULL)) luna_mouse_move(x, y);
}
static void script(void) {
  static const char *s;
  char t[600];
  int n;
  float a[6] = { 0, 0, -1, -1, 0, 0 };
  if (!s) s = g_script;
  if (g_frames < 6 || g_frames % 4) return;
  if (!*s) {
    if (!g_script_end) g_script_end = g_frames;
    return;
  }
  n = (int)strcspn(s, ";");
  snprintf(t, sizeof t, "%.*s", n, s);
  s += n + (s[n] == ';');
  if (*t == '~') {
    const char *q = t + 1;
    int c;
    g_mods = 0;
    while ((c = u8_get(&q))) if (typing()) luna_char((unsigned)c);
      else on_char((unsigned)c, NULL);
  }
  else if (*t == '#') {
    int k = 0, m = 0;
    sscanf(t + 1, "%d,%d", &k, &m);
    if (!on_key(k, 0, LUNA_PRESS, m, NULL)) luna_key(k, 0, LUNA_PRESS, m);
    g_mods = 0;
  }
  else if (*t == '=') {
    char *q = strchr(t, ',');
    if (q) {
      int e;
      *q = 0;
      if ((e = by_id(t + 1)) >= 0) luna_set_value(e, q + 1);
      else fprintf(stderr, "no element %s\n", t + 1);
    }
  }
  else if (*t == '!') {                                      /* the wheel */
    sscanf(t + 1, "%f,%f,%f", &a[0], &a[1], &a[2]);
    ptr_move(a[0], a[1]);
    if (!on_scroll(0, a[2], NULL)) luna_scroll(0, a[2]);
  }
  else if (*t == '@') {
    sscanf(t + 1, "%f,%f", &a[0], &a[1]);
    ptr_move(a[0], a[1]);
  }
  else if (*t == '%') {
    int k, two = t[1] == '%';
    sscanf(t + 1 + two, "%f,%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]);
    for (k = 0; k <= two; k++) {
      ptr_move(a[0], a[1]);
      if (!on_button((int)a[4], LUNA_PRESS, (int)a[5], a[0], a[1], NULL)) luna_mouse_button((int)a[4], LUNA_PRESS, (int)a[5], a[0], a[1]);
      if (a[2] >= 0) {
        ptr_move((a[0] + a[2]) / 2, (a[1] + a[3]) / 2);
        ptr_move(a[2], a[3]);
        a[0] = a[2], a[1] = a[3];
      }
      if (!on_button((int)a[4], LUNA_RELEASE, (int)a[5], a[0], a[1], NULL)) luna_mouse_button((int)a[4], LUNA_RELEASE, (int)a[5], a[0], a[1]);
    }
  }
  else if (!strncmp(t, "text>", 5)) {
    Buf q = {0};
    scene_text(&q, sc, 0);
    file_write(t + 5, q.p, q.n);
    free(q.p);
  }
  else post(t);
}
static const char css[] =
  ":root{--bg:#24272d;--bg2:#2d3138;--bg3:#3c424c;--line:#16181c;--fg:#e6e9ee;--dim:#98a1ae;--accent:#ff9a3c;--in:#191b1f}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:12px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}.ic{font-size:13px}.fill{flex:1;min-width:0}"
  "#top{height:36px;flex-shrink:0;background:var(--bg);display:flex;align-items:center;padding:0 8px;gap:1px;overflow:hidden}"
  ".logo{width:26px;height:24px;border-radius:6px;background:var(--accent);color:#1b1d21;font-weight:700;display:flex;align-items:center;justify-content:center;margin-right:6px;font-size:11px;flex-shrink:0}"
  ".tab{height:26px;padding:0 9px;border-radius:5px;display:flex;align-items:center;cursor:pointer;white-space:nowrap;flex-shrink:0;font-size:13px}.tab:hover,.tb:hover,.hb:hover,.tl:hover{background:var(--bg3)}"
  ".tb{width:28px;height:24px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}#title{flex:1;min-width:0;text-align:center;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
  ".exp{height:26px;padding:0 13px;border-radius:13px;background:var(--accent);color:#1b1d21;display:flex;align-items:center;gap:6px;cursor:pointer;flex-shrink:0;margin-left:6px;font-weight:700}.exp:hover{background:#ffb067}"
  "#mid{flex:1;min-height:0;display:flex;position:relative;border-top:1px solid var(--line)}#bar{width:42px;flex-shrink:0;background:var(--bg);border-right:1px solid var(--line);display:flex;flex-direction:column;align-items:center;gap:2px;padding:5px 0;overflow-y:auto;overflow-x:hidden}"
  ".tl{width:34px;height:32px;border-radius:6px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}.tl .ic{font-size:15px}.tl.on,.hb.on{background:var(--accent);color:#1b1d21}.hs{width:26px;height:1px;background:#464c57;margin:4px 0;flex-shrink:0}"
  "#cen{flex:1;min-width:0;display:flex;flex-direction:column}#head{height:34px;flex-shrink:0;background:var(--bg2);border-bottom:1px solid var(--line);display:flex;align-items:center;gap:2px;padding:0 6px;overflow:hidden}#view{flex:1;min-height:0;position:relative}"
  ".hb{width:28px;height:25px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}.vs{width:1px;height:20px;background:#464c57;margin:0 5px;flex-shrink:0}"
  "#right{width:286px;flex-shrink:0;background:var(--bg);border-left:1px solid var(--line);display:flex;flex-direction:column}#tree{height:34%;flex-shrink:0;padding:5px;overflow-y:auto;overflow-x:hidden;border-bottom:1px solid var(--line)}#side{height:34px;flex-shrink:0;display:flex;align-items:center;gap:4px;padding:0 8px;background:var(--bg2)}#panel{flex:1;min-height:0;padding:8px 10px 20px 10px;overflow-y:auto;overflow-x:hidden}"
  ".rw{height:24px;display:flex;align-items:center;border-radius:5px;cursor:pointer;flex-shrink:0}.rw:hover{background:var(--bg3)}.rw.on{background:#5a4024}.rw.act{background:#8a5a22}.rw.hid .ml{color:#6f7784}.rl{flex:1;min-width:0;height:24px;display:flex;align-items:center;gap:7px;overflow:hidden}.rl .ic{width:15px;font-size:11px;color:var(--accent);text-align:center;flex-shrink:0}.cl .ic{color:#d8dce3}.ey{width:22px;height:24px;display:flex;align-items:center;justify-content:center;color:var(--dim);flex-shrink:0}.ey .ic{font-size:10px}.ey:hover{color:#fff}.sw{width:14px;height:14px;border-radius:7px;margin:0 7px;flex-shrink:0}.sl{background:var(--in);border-radius:6px;padding:3px;min-height:30px;max-height:120px;overflow-y:auto}"
  ".nm{display:flex;align-items:center;gap:8px;margin:2px 0 8px 0}.nm .ic{color:var(--accent);width:16px;text-align:center}.ph{color:#c4cbd5;font-weight:700;padding:12px 0 2px 0}.no{color:var(--dim);line-height:18px;padding:3px 0}"
  ".fr{display:flex;align-items:center;gap:6px;margin-top:4px;height:25px}.fk{width:96px;color:#b7bfca;font-size:11px;flex-shrink:0;white-space:nowrap;overflow:hidden;cursor:ew-resize}.fh{display:flex;align-items:center;margin-top:8px;height:17px}.f3{display:flex;align-items:center;gap:3px;margin-top:2px;height:25px}.ax{width:13px;text-align:center;font-size:10px;flex-shrink:0;cursor:ew-resize}.a0{color:#ff7b80}.a1{color:#a5d94f}.a2{color:#74aaff}"
  ".fi{flex:1;min-width:0;width:40px;height:25px;background:var(--in);border:1px solid var(--in);border-radius:5px;color:var(--fg);font-size:12px;padding:0 6px}.fi:focus{border:1px solid var(--accent)}.kd{width:17px;height:20px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:#5a626e;flex-shrink:0}.kd .ic{font-size:8px}.k1{color:#a5d94f}.k2{color:#ffd24a}"
  ".en{flex:1;min-width:0;height:25px;border-radius:5px;background:var(--in);display:flex;align-items:center;gap:5px;padding:0 8px;cursor:pointer;overflow:hidden}.en:hover{background:#101215}.en .ic{font-size:10px;color:var(--dim)}.en.md{width:158px;flex:none;margin-right:6px}.ln{flex:1;color:var(--dim);white-space:nowrap;overflow:hidden}.ck{width:22px;height:20px;border-radius:5px;background:var(--in);display:flex;align-items:center;justify-content:center;cursor:pointer}.ck.on{background:var(--accent);color:#1b1d21}.co{flex:1;height:22px;border-radius:5px;border:1px solid #4a515d;cursor:pointer}"
  ".bx{background:var(--bg2);border-radius:7px;padding:4px 7px 8px 7px;margin-top:8px}.bh{height:26px;display:flex;align-items:center;gap:1px}.bt{flex:1;font-weight:700;white-space:nowrap;overflow:hidden}.dim{opacity:.4}.bs{display:flex;flex-wrap:wrap;gap:5px;margin-top:7px}.sg{height:26px;padding:0 10px;border-radius:5px;background:var(--bg3);display:flex;align-items:center;justify-content:center;gap:6px;cursor:pointer;white-space:nowrap;font-size:11px}.sg .ic{font-size:11px}.sg:hover{background:#4c5461}.sg.on{background:var(--accent);color:#1b1d21;font-weight:700}"
  "#low{height:44px;flex-shrink:0;border-top:1px solid var(--line);display:flex;align-items:center}#time{display:flex;align-items:center;gap:1px;padding:0 6px;flex-shrink:0;height:43px;background:var(--bg)}#line{flex:1;min-width:0;height:44px}"
  "#bottom{height:24px;flex-shrink:0;background:var(--bg);border-top:1px solid var(--line);display:flex;align-items:center;padding:0 6px;color:#c4cbd5}#stat{flex:1;min-width:0;white-space:nowrap;overflow:hidden;padding-left:4px;font-size:11px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#2d3138;border:1px solid #4a515d;border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.5);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:26px;display:flex;align-items:center;gap:7px;padding:0 9px 0 6px;border-radius:5px;cursor:pointer;white-space:nowrap}.mi:hover{background:var(--accent);color:#1b1d21}.mi .ic{width:15px;text-align:center;font-size:11px;flex-shrink:0}.ml{flex:1;min-width:0;overflow:hidden;white-space:nowrap}.mk{color:#8d96a4;font-size:11px}.sep{height:1px;background:#4a515d;margin:4px 6px}#pop{position:absolute}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(0,0,0,.45);display:flex;align-items:center;justify-content:center;z-index:60}#back.clear{background:transparent;justify-content:flex-end;padding-right:12px}#dlg{width:460px;max-width:96%;max-height:96%;background:#2d3138;border-radius:12px;box-shadow:0 14px 44px rgba(0,0,0,.5);padding:18px;display:flex;flex-direction:column;gap:9px;overflow-y:auto}#dlg.wide_{width:760px}.clear #dlg{width:372px}"
  ".dt{font-size:16px;font-weight:700;padding-bottom:2px}.dm{line-height:19px;font-size:13px}.dl{color:#a9b2bf;line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:10px;align-items:flex-end}.di{width:100%;height:32px;border:1px solid #4f5764;border-radius:6px;padding:0 9px;background:var(--in);color:var(--fg);font-size:14px}.di:focus{border:1px solid var(--accent)}"
  ".ta{width:100%;height:270px;background:var(--in);border:1px solid #4f5764;border-radius:6px;color:var(--fg);font-size:13px;line-height:19px;padding:8px}.out{background:var(--in);border-radius:6px;padding:8px 10px;max-height:150px;overflow-y:auto;color:#cfd6df}.out .dm{font-size:12px}"
  ".segs{display:flex;gap:5px;flex-wrap:wrap}.seg{height:27px;padding:0 11px;border-radius:14px;border:1px solid #4f5764;display:flex;align-items:center;cursor:pointer;white-space:nowrap}.seg:hover{background:var(--bg3)}.seg.on{background:var(--accent);border-color:var(--accent);color:#1b1d21;font-weight:700}.cr{display:flex;gap:6px;align-items:center}.cl_{width:26px;color:#a9b2bf}.cw{width:28px;height:28px;border-radius:14px;cursor:pointer;border:2px solid #2d3138}.cw:hover,.cw.on{border:2px solid #fff}"
  ".cg{display:flex;gap:2px}.cc{flex:1;height:24px;border-radius:4px;cursor:pointer;border:1px solid #2d3138}.cc:hover{border:1px solid #fff}.cp{width:60px;height:32px;border-radius:6px;flex-shrink:0}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;padding-top:6px}.btn{height:30px;padding:0 15px;border-radius:7px;border:1px solid #4f5764;display:flex;align-items:center;cursor:pointer;white-space:nowrap}.btn:hover{background:var(--bg3)}.pri{background:var(--accent);color:#1b1d21;border-color:var(--accent);font-weight:700}.pri:hover{background:#ffb067}"
  ".list{height:260px;overflow-y:auto;overflow-x:hidden;border:1px solid #4f5764;border-radius:6px;padding:4px;flex-shrink:0}"
  "#toast{position:absolute;left:0;bottom:92px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#101215;color:#fff;display:flex;align-items:center;white-space:nowrap;border:1px solid #4f5764}"
  ".nar{display:none}@media (max-width:900px){.mk,.tab,.logo{display:none}.nar{display:flex}}@media (max-width:760px){#right{position:absolute;right:0;top:34px;bottom:0;width:272px}.vs,.wide{display:none}#time{padding:0 2px}}";
static char *page(void) {
  Buf o = {0};
  buf_fmt(&o, "<!DOCTYPE html><html><head><title>" NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div class=\"logo\">b3D</div><div class=\"tb nar\" id=\"p-burger\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", ic(0xf0c9));
  FOR(i, COUNT(top_menus)) buf_fmt(&o, "<div class=\"tab\" id=\"p-%s\" onclick=\"cmd\">%s</div>", top_menus[i][0], top_menus[i][1]);
  buf_fmt(&o, "<div id=\"title\" translate=\"no\"></div>");
  if (HAS_PY) buf_fmt(&o, "<div class=\"tb wide\" id=\"c-script\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb wide\" id=\"c-mcp\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div>", _("Python script"), ic(0xf121), _("MCP server"), ic(0xf1e6));
  buf_fmt(&o, "<div class=\"tb\" id=\"c-human\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-save\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"exp\" id=\"c-render\" onclick=\"cmd\">Render</div></div>", _("Human added"), ic(0xf1ae), _("Undo"), ic(0xf0e2), _("Redo"), ic(0xf01e), _("Save"), ic(0xf0c7));
  buf_str(&o, "<div id=\"mid\"><div id=\"bar\"></div><div id=\"cen\"><div id=\"head\"></div><div id=\"view\"></div></div><div id=\"right\"><div id=\"tree\"></div><div id=\"side\"></div><div id=\"panel\"></div></div></div>");
  buf_str(&o, "<div id=\"low\"><div id=\"time\"></div><div id=\"line\"></div></div><div id=\"bottom\"><div id=\"stat\" translate=\"no\"></div></div></div>");
  buf_str(&o, "<div id=\"menu\" class=\"off\"></div><div id=\"pop\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  lang_start(NULL);
  text_tr = lang_tr;
  static char *h;
  LunaAppConfig c;
  font_loader = ui_font;
  if (!sc) {
    sc = scene_new(1);
    scene_update(sc);
    undo_clear();
  }
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = NAME;
  c.width = 1360;
  c.height = 860;
  if (*g_shot && getenv("B3_SIZE")) sscanf(getenv("B3_SIZE"), "%dx%d", &c.width, &c.height);
  c.resizable = 1;
  c.vsync = 1;
  c.html = h;
  c.css = css;
  c.custom_render = 1;
  c.frame_interval = 1. / 60;
  c.on_init = on_init;
  c.on_frame = on_frame;
  c.on_render = on_render;
  c.on_mouse_button = on_button;
  c.on_mouse_move = on_move;
  c.on_scroll = on_scroll;
  c.on_key = on_key;
  c.on_char = on_char;
  c.on_touch = on_touch;
  return c;
}

/* ── the command line ──────────────────────────────────────────────── */
#ifndef __ANDROID__
static void scene_info(void) {
  static const char *const kind[] = { "EMPTY", "MESH", "CURVE", "TEXT", "LIGHT", "CAMERA" };
  Buf o = {0};
  buf_fmt(&o, "{\n\"frame_start\": %d, \"frame_end\": %d, \"fps\": %d, \"resolution\": [%d, %d], \"materials\": %d,\n\"objects\": [", sc->set.start, sc->set.end, sc->set.fps, sc->set.w, sc->set.h, sc->nm);
  FOR(i, sc->no) {
    const Obj *q = &sc->o[i];
    const Data *d = data_get(sc, q->data);
    V3 p = col3(&q->world, 3), a, b;
    buf_fmt(&o, "%s\n  {\"name\": ", i ? "," : ""), j_text(&o, q->name);
    buf_fmt(&o, ", \"type\": \"%s\", \"location\": [%.6g, %.6g, %.6g]", kind[d ? d->kind : 0], p.x, p.y, p.z);
    if (obj_get(sc, q->parent)) buf_str(&o, ", \"parent\": "), j_text(&o, obj_get(sc, q->parent)->name);
    if (q->ev && q->ev->nv && pm_bounds(q->ev, &a, &b)) buf_fmt(&o, ", \"vertices\": %d, \"faces\": %d, \"size\": [%.6g, %.6g, %.6g]", q->ev->nv, q->ev->nf, (b.x - a.x) * vlen(col3(&q->world, 0)), (b.y - a.y) * vlen(col3(&q->world, 1)), (b.z - a.z) * vlen(col3(&q->world, 2)));
    if (!obj_shown(sc, q, 1)) buf_str(&o, ", \"hidden\": true");
    buf_str(&o, "}");
  }
  buf_str(&o, "]\n}\n");
  fputs(o.p, stdout);
  free(o.p);
}
static int save_as(const char *p, char *err, size_t cap) {
  if (same_ext(p, "b3d")) return scene_save(sc, p, err, cap);
  if (same_ext(p, "png")) {                                  /* a picture: from the camera, or from where all can be seen */
    J *j = xalloc(sizeof *j);
    Buf t = {0};
    int ok;
    j_free(j);
    buf_str(&t, "{\"path\":"), j_text(&t, p);
    if (!obj_get(sc, sc->camera)) {
      double a = (double)sc->set.w / sc->set.h;
      g_view = (Box) { 0, 0, (float)sc->set.w, (float)sc->set.h };
      C = cam_fit(cam_look(v3(.75, -.85, .55), v3(0, 0, 1)), 0);
      view_set();
      buf_str(&t, ",\"eye\":[");
      FOR(r, 3) buf_fmt(&t, "%s%.9g,%.9g,%.9g,%.9g", r ? "," : "", cmp(W.x, r), cmp(W.y, r), cmp(W.z, r), cmp(W.e, r));
      buf_fmt(&t, "],\"half\":[%.9g,%.9g,0,0]", W.ty * a, W.ty);
    }
    buf_str(&t, "}");
    j = j_parse(t.p, t.n, err, cap);
    ok = j && scene_op(sc, "render", j, NULL, err, cap);
    j_free(j), free(t.p);
    return ok;
  }
  return scene_export(sc, p, 0, err, cap);
}
static int app_main(int argc, char **argv) {
  lang_start(NULL);
  text_tr = lang_tr;
  char err[400] = "";
  int inf = 0, nout = 0, mcp = 0, port = 0, frame = INT_MIN, f0 = 1, f1 = 0, samples = 0, w = 0, h = 0, rc = 0;
  const char *in = NULL, *s, *out[16], *script_ = NULL, *save = NULL;
  font_loader = disk_font;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help")) {
      puts(_("b3d [WORK.b3d]               (also opens blend glb gltf vrm vroid fbx obj stl ply 3mf dae 3ds off step fcstd bcad)\nb3d --convert IN OUT...     (b3d glb gltf blend fbx obj stl ply 3mf dae off; png is rendered)\n  --frame N  --samples N  --size WxH      settings for png\n  --frames FIRST-LAST       numbered png (#### in the name becomes the number); faster than one by one\n  --alone                   compute every frame from scratch, without reusing light of the previous one\n  --device cpu|gpu|auto     what renders (normally auto: also the GPU if OpenGL 4.3 is there)\n  --threads N               CPU threads (normally the real cores for numbered images, all for a single one)\nb3d --info WORK.b3d         contents as JSON\nb3d --python SCRIPT.py [WORK.b3d] [--save OUT] [-- ARGUMENTS...]    run a bpy script without a window\nb3d --mcp [WORK.b3d]        MCP server on standard input and output (no window)\nb3d --serve [PORT] [WORK.b3d]   server for blender-mcp (no window, only 127.0.0.1, normally 9876)\nb3d --shot OUT.png [WORK.b3d]"));
      return 0;
    }
    if (!strcmp(argv[i], "--")) break;                       /* the rest is for the script, which finds it in sys.argv as in Blender */
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if ((!strcmp(argv[i], "--python") || !strcmp(argv[i], "-P")) && i + 1 < argc) script_ = argv[++i];
    else if (!strcmp(argv[i], "--save") && i + 1 < argc) save = argv[++i];
    else if (!strcmp(argv[i], "--frame") && i + 1 < argc) frame = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--alone")) g_alone = 1;
    else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d-%d", &f0, &f1) != 2) return fputs(_("Write --frames as in 1-96\n"), stderr), 2;
    }
    else if (!strcmp(argv[i], "--device") && i + 1 < argc) render_device(argv[++i]);
    else if (!strcmp(argv[i], "--threads") && i + 1 < argc) render_threads(atoi(argv[++i]));
    else if (!strcmp(argv[i], "--samples") && i + 1 < argc) samples = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
    else if (!strcmp(argv[i], "--mcp")) mcp = 1;
    else if (!strcmp(argv[i], "--serve")) port = i + 1 < argc && atoi(argv[i + 1]) > 0 ? atoi(argv[++i]) : 9876;
    else if (!strcmp(argv[i], "--background")) continue;     /* always so with a script */
    else if (!strcmp(argv[i], "--info")) inf |= 1;
    else if (!strcmp(argv[i], "--convert")) inf |= 2;
    else if (argv[i][0] == '-' && argv[i][1] == '-') {
      fprintf(stderr, _("Unknown option: %s\n"), argv[i]);
      return 2;
    }
    else if (argv[i][0] == '-' && argv[i][1]) continue;      /* what the system adds */
    else if (!in) in = argv[i];
    else if (nout < 16) out[nout++] = argv[i];
  }
  if (inf || mcp || port || script_) {
    int lit = 0;
    if (inf && (!in || (inf & 2 && !nout))) {
      fputs(_("No file given (--help)\n"), stderr);
      return 2;
    }
    if (in && !(same_ext(in, "b3d") && !inf && access(in, 0))) {
      if (same_ext(in, "b3d")) sc = scene_open(in, err, sizeof err);
      else {
        sc = scene_new(0);
        if (!scene_import(sc, in, err, sizeof err)) scene_free(sc), sc = NULL;
      }
      if (!sc) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*err) fprintf(stderr, "%s\n", err), *err = 0;      /* read, with a remark */
    }
    else sc = scene_new(1);                                  /* a name that is still free is where the work goes */
    if (in && same_ext(in, "b3d")) snprintf(sc->path, sizeof sc->path, "%s", in);
    if (frame != INT_MIN) scene_frame(sc, frame);
    if (samples > 0) sc->set.samples = samples;
    if (w > 0 && h > 0) sc->set.w = CLAMP(w, 4, 16384), sc->set.h = CLAMP(h, 4, 16384), sc->set.percent = 100;
    scene_update(sc);
    if (inf & 2 && f0 <= f1) return frames_out(out[0], f0, f1);
    if (inf) {
      if (!obj_get(sc, sc->camera) && !sc->no) return fputs(_("There is nothing in it\n"), stderr), 1;
      FOR(i, sc->no) {
        const Data *d = data_get(sc, sc->o[i].data);
        lit |= d && d->kind == D_LIGHT;
      }
      FOR(i, nout) {
        int id = 0, ok;
        if (!lit && same_ext(out[i], "png")) {               /* a file without lamps: one for the picture only */
          Data *d = data_add(sc, D_LIGHT, "Sun");
          Obj *o;
          d->light = L_SUN, d->energy = 4;
          o = obj_add(sc, "Sun", d->id);
          o->rotmode = 0, o->rot[0] = .75, o->rot[1] = .15, o->rot[2] = .6;
          id = o->id;
          scene_update(sc);
        }
        ok = save_as(out[i], err, sizeof err);
        if (id) obj_del(sc, id), scene_purge(sc), scene_update(sc);
        if (!ok) return fprintf(stderr, "%s\n", err), 1;
      }
      if (inf & 1) scene_info();
      return 0;
    }
#if HAS_PY
    full_path(argv[0], g_arg, sizeof g_arg);
    rc = headless(mcp, script_, port, argc, argv);
    if (save && !save_as(save, err, sizeof err)) fprintf(stderr, "%s\n", err), rc = 1;
    return rc;
#else
    (void)save, (void)rc;
    fputs(_("Python cannot be used here\n"), stderr);
    return 1;
#endif
  }
  if (in) full_path(in, g_arg, sizeof g_arg);
  if ((s = getenv("B3_UI"))) g_script = s;
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  rc = luna_app_run(&c);
#if HAS_PY
  py_stop();
#endif
  return rc;
}
#endif
