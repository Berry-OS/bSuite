/*
 * bCad
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * bcad.c - the application.  Menus, panels and dialogs are luna-ui HTML/CSS; the solids are drawn with
 * OpenGL into a buffer of their own, and sketches, handles and dimensions over it.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#include "luna-ui.h"
#include "../common/lang.h"
#define _(s) lang_tr(s)
extern const char *(*text_tr)(const char *);           /* the texts of the engine, ../common/tr.h */
#include "cad.h"
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#else
#include <dirent.h>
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
#define NAME "bCad"
#define ACCENT 0xE59A2Fu
#define HOVER  0xFFD08Au
#define FREEC  0x5AAEFFu
#define DONEC  0xF2F2F5u
#define BADC   0xFF5A5Au

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct { float x, y, w, h; } Box;
static Doc *D;
static char g_arg[1024], g_shot[1024];
static const char *g_script = "";
static double g_now;
static float g_px = 1;
static Box g_view;
static int g_frames, g_script_end, g_quit, g_mods, g_ui = 3, g_fit = 1, g_gen = 1;
static int g_grid = 1, g_snap = 1, g_persp, g_mode, g_origin, g_tree = 1, g_sec = -1, g_secflip;
static double g_secat;
static Ref *g_sel, g_hov;
static int g_nsel, g_hovon, g_wait;                          /* g_wait: a plane is wanted for a new sketch */
static uint32_t g_sk, g_ed;                                  /* the sketch and the feature being edited */
static int g_ednew, g_slot, g_mark, g_sknew;                 /* g_mark: where the marker goes back to */
static double g_dirty_at;                                    /* the preview is out of date since */
static double g_play;                                        /* moving joints: since when */
static struct {                                              /* the drawing */
  int on, tool, np, view, code[2], sel, hon, hview, hcode, gen, stale, nl, nt, drag, tw, th;
  double k, x, y, rk, rx, ry, dx, dy;                        /* the paper on the screen; the same when its picture was made */
  unsigned tex;
  Ref ref[2], hov;
  Sheet s;
} W;
static int draw_move(double dx, double dy, double f, double x, double y);
static void draw_end(void);
enum { E_VIEW, E_BAR, E_TREE, E_SIDE, E_LINE_, E_TITLE, E_STAT, E_MENU, E_BACK, E_DLG, E_TOAST, E_POP, E_MODE, E_COUNT };
static const char *const el_id[E_COUNT] = { "view", "bar", "tree", "side", "line", "title", "stat", "menu", "back", "dlg", "toast", "pop", "mode" };
static int g_el[E_COUNT];

static void run(const char *c);
#include "../common/app.h"
static void touch(void) {
  g_ui |= 1;
  redraw();
}
static int typing(void) {                                    /* the text field with the cursor; a clicked button has the focus too */
  int e = luna_focused_element();
  char t[8] = "";
  return e >= 0 && luna_dom_get_attr(e, "type", t, sizeof t) && !strcmp(t, "text");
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
  snprintf(o, 40, "%.3f", fabs(v) < 5e-4 ? 0 : v);
  while (o[strlen(o) - 1] == '0') o[strlen(o) - 1] = 0;
  if (o[strlen(o) - 1] == '.') o[strlen(o) - 1] = 0;
  return o;
}
static double in_unit(double mm) {
  return D->unit ? mm / 25.4 : mm;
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
static Feat *feat(uint32_t id) {
  int i = id ? doc_find(D, id) : -1;
  return i >= 0 ? &D->f[i] : NULL;
}
static Sketch *S(void) {
  Feat *f = feat(g_sk);
  return f ? f->sk : NULL;
}
static void commit(void) {                                   /* a step for undo; editing in the middle keeps the marker of the whole */
  int m = D->marker;
  if (g_sk || g_ed) D->marker = MIN(g_mark, D->nf);
  doc_commit(D);
  D->marker = m;
  touch();
}
static void sel_clear(void) {
  g_nsel = 0;
  touch();
}
static int sel_find(const Ref *r) {
  int i;
  for (i = 0; i < g_nsel; i++) if (ref_same(&g_sel[i], r)) return i;
  return -1;
}
static void sel_toggle(Ref r) {
  int i = sel_find(&r);
  if (i >= 0) memmove(g_sel + i, g_sel + i + 1, sizeof *g_sel * (size_t)(--g_nsel - i));
  else {
    g_sel = xrealloc(g_sel, sizeof *g_sel * (size_t)(g_nsel + 1));
    g_sel[g_nsel++] = r;
  }
  touch();
}
static Ref mk_ref(int kind, uint32_t id) {
  Ref r = {0};
  r.kind = kind;
  if (kind == R_BODY) r.body = id;
  else r.f1 = id;
  return r;
}

/* ── camera ────────────────────────────────────────────────────────── */
typedef struct { V3 t, x, y, z; double h; } Cam;             /* target, right, up, towards the eye, height of the view */
static Cam C = { { 0, 0, 10 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, 100 }, C0, C1;
static double g_turn = -1;
#define PERSP_D (C.h * 1.6)
static Cam cam_look(V3 z, V3 up) {
  Cam c = C;
  c.z = vnorm(z);
  c.x = vcross(up, c.z);
  c.x = vlen(c.x) < 1e-6 ? v3(1, 0, 0) : vnorm(c.x);
  c.y = vcross(c.z, c.x);
  return c;
}
static void cam_go(Cam c) {
  C0 = C;
  C1 = c;
  g_turn = *g_shot || vdot(C.z, c.z) < -.9 ? 0 : g_now;
  if (!g_turn) {
    C = c;
    g_turn = -1;
  }
  redraw();
}
static void cam_step(void) {
  double t;
  if (g_turn < 0) return;
  t = CLAMP((g_now - g_turn) / .28, 0, 1);
  t = t * t * (3 - 2 * t);
  C.t = vmix(C0.t, C1.t, t);
  C.h = C0.h * pow(C1.h / C0.h, t);
  C.z = vnorm(vmix(C0.z, C1.z, t));
  C.x = vmix(C0.x, C1.x, t);
  C.y = vnorm(vcross(C.z, C.x));
  C.x = vcross(C.y, C.z);
  if (t >= 1) {
    C = C1;
    g_turn = -1;
  }
  redraw();
}
static double wpp(void) {                                    /* millimetres in a pixel at the target */
  return C.h / fmax(g_view.h, 1);
}
static int proj(V3 p, V2 *s, double *dep) {
  V3 q = vsub(p, C.t);
  double z = vdot(q, C.z), k = 1;
  if (g_persp) {
    if (PERSP_D - z < PERSP_D * .01) return 0;
    k = PERSP_D / (PERSP_D - z);
  }
  s->x = g_view.x + g_view.w / 2 + vdot(q, C.x) * k / wpp();
  s->y = g_view.y + g_view.h / 2 - vdot(q, C.y) * k / wpp();
  if (dep) *dep = z;
  return 1;
}
static double g_rad = 200;                                   /* everything lies this near to the target */
static void ray_at(double x, double y, V3 *o, V3 *d) {
  V3 p = vmad(vmad(C.t, C.x, (x - g_view.x - g_view.w / 2) * wpp()), C.y, -(y - g_view.y - g_view.h / 2) * wpp());
  if (g_persp) {
    *o = vmad(C.t, C.z, PERSP_D);
    *d = vnorm(vsub(p, *o));
  }
  else {
    *o = vmad(p, C.z, g_rad * 2);
    *d = vmul(C.z, -1);
  }
}
static int ray_plane(double x, double y, const Frame *f, V2 *uv, double *t) {
  V3 o, d;
  double k;
  ray_at(x, y, &o, &d);
  if (fabs(vdot(d, f->z)) < 1e-6) return 0;
  k = vdot(vsub(f->o, o), f->z) / vdot(d, f->z);
  if (k < 0) return 0;
  *uv = fr_uv(f, vmad(o, d, k));
  if (t) *t = k;
  return 1;
}
static void matrix(float m[16]) {
  double asp = g_view.w / fmax(g_view.h, 1), sx = 2 / (C.h * asp), sy = 2 / C.h, R = g_rad;
  double a[4][4] = {{0}};
  int i, k;
  V3 r[3];
  r[0] = C.x, r[1] = C.y, r[2] = C.z;
  for (i = 0; i < 2; i++) {
    double s = i ? sy : sx;
    a[i][0] = r[i].x * s, a[i][1] = r[i].y * s, a[i][2] = r[i].z * s, a[i][3] = -vdot(r[i], C.t) * s;
  }
  if (!g_persp) {
    a[2][0] = -C.z.x / R, a[2][1] = -C.z.y / R, a[2][2] = -C.z.z / R, a[2][3] = vdot(C.z, C.t) / R;
    a[3][3] = 1;
  }
  else {                                                     /* distance from the eye: E - z */
    double E = PERSP_D, n = fmax(E - R, E * .02), f = E + R, A = (f + n) / (f - n) / E, B = -2 * f * n / (f - n) / E;
    a[2][0] = -C.z.x * A, a[2][1] = -C.z.y * A, a[2][2] = -C.z.z * A, a[2][3] = (E + vdot(C.z, C.t)) * A + B;
    a[3][0] = -C.z.x / E, a[3][1] = -C.z.y / E, a[3][2] = -C.z.z / E, a[3][3] = 1 + vdot(C.z, C.t) / E;
  }
  for (i = 0; i < 4; i++) for (k = 0; k < 4; k++) m[k * 4 + i] = (float)a[i][k];
}
static const State *shown(void) {
  return doc_state(D);
}
static int hidden(uint32_t body) {
  return doc_look(D, body)->hide;
}
static int bounds(V3 *lo, V3 *hi) {
  const State *s = shown();
  int i, k, any = 0;
  *lo = v3(1e300, 1e300, 1e300), *hi = vmul(*lo, -1);
#define MORE(p) do { V3 q_ = p; lo->x = fmin(lo->x, q_.x), lo->y = fmin(lo->y, q_.y), lo->z = fmin(lo->z, q_.z), hi->x = fmax(hi->x, q_.x), hi->y = fmax(hi->y, q_.y), hi->z = fmax(hi->z, q_.z); any = 1; } while (0)
  for (i = 0; i < s->n; i++) if (s->b[i].m->nt && !hidden(s->b[i].id)) {
      MORE(s->b[i].m->lo);
      MORE(s->b[i].m->hi);
    }
  for (i = 0; i < D->marker; i++) if (D->f[i].sk && (!D->f[i].hide || D->f[i].id == g_sk)) for (k = 0; k < D->f[i].sk->ne; k++) if (!D->f[i].sk->e[k].dead) {
          V2 *p;
          int n = sk_curve(D->f[i].sk, k, &p, 0), j;
          for (j = 0; j < n; j++) MORE(fr_pt(&D->f[i].fr, p[j].x, p[j].y));
          free(p);
        }
  return any;
}
static Cam cam_fit(Cam c) {
  V3 lo, hi;
  double lx = 1e300, hx = -1e300, ly = 1e300, hy = -1e300, asp = g_view.w / fmax(g_view.h, 1);
  int i;
  if (!bounds(&lo, &hi)) {
    c.t = v3(0, 0, 0);
    c.h = 120;
    return c;
  }
  for (i = 0; i < 8; i++) {
    V3 p = v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z);
    lx = fmin(lx, vdot(p, c.x)), hx = fmax(hx, vdot(p, c.x)), ly = fmin(ly, vdot(p, c.y)), hy = fmax(hy, vdot(p, c.y));
  }
  c.t = vmix(lo, hi, .5);
  c.h = CLAMP(fmax((hy - ly), (hx - lx) / asp) * 1.35, 1, 1e5);
  return c;
}
static void cam_zoom(double k, double x, double y) {
  if (draw_move(0, 0, k, x, y)) return;
  double w = wpp(), h = CLAMP(C.h * k, .05, 1e5), dx = (x - g_view.x - g_view.w / 2) * w, dy = -(y - g_view.y - g_view.h / 2) * w;
  k = h / C.h;
  C.t = vmad(vmad(C.t, C.x, dx * (1 - k)), C.y, dy * (1 - k));
  C.h = h;
  g_turn = -1;
  redraw();
}
static void cam_pan(double dx, double dy) {
  if (draw_move(dx, dy, 1, 0, 0)) return;
  C.t = vmad(vmad(C.t, C.x, -dx * wpp()), C.y, dy * wpp());
  g_turn = -1;
  redraw();
}
static void cam_orbit(double dx, double dy) {
  Mat m = mat_rot(v3(0, 0, 0), v3(0, 0, 1), -dx * .45), t;
  Cam c = C;
  c.x = mat_dir(&m, c.x), c.y = mat_dir(&m, c.y), c.z = mat_dir(&m, c.z);
  t = mat_rot(v3(0, 0, 0), c.x, -dy * .45);
  if (mat_dir(&t, c.y).z >= -1e-9 || c.y.z < -1e-6) c.y = mat_dir(&t, c.y), c.z = mat_dir(&t, c.z);
  c.z = vnorm(c.z), c.x = vnorm(vcross(c.y, c.z)), c.y = vcross(c.z, c.x);
  C = c;
  g_turn = -1;
  redraw();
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
typedef struct { float p[3], n[3]; } Mv;                     /* a corner of a solid */
typedef struct { float p[3], q[3], k[2]; unsigned char c[4]; } Lv;      /* a line: both ends, which one, side times half the width */
static void vao_mesh(unsigned *vao, unsigned *vbo) {
  luna_glGenVertexArrays(1, vao);
  luna_glGenBuffers(1, vbo);
  luna_glBindVertexArray(*vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, *vbo);
  attr(0, 3, GL_FLOAT, sizeof(Mv), 0);
  attr(1, 3, GL_FLOAT, sizeof(Mv), 12);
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
  static const char *const um[8] = { "uM", "uX", "uY", "uZ", "uC", "uFlat", "uBias", "" }, *const ul[4] = { "uM", "uV", "uBias", "" };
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
             "void main(){ vec4 t = texture(uTex, vt); o = vm < 0.5 ? vc : vm < 1.5 ? vec4(vc.rgb, vc.a * clamp(vt.y - abs(vt.x) + 0.5, 0.0, 1.0)) : vm < 2.5 ? vec4(t.rgb, 1.0) : vec4(vc.rgb, vc.a * t.a); }\n", "bcad");
  g_mprog = create_shader_program(
              "layout(location=0) in vec3 p; layout(location=1) in vec3 n; uniform mat4 uM; uniform float uBias; out vec3 vn;\n"
              "void main(){ vn = n; gl_Position = uM * vec4(p, 1.0); gl_Position.z -= uBias * gl_Position.w; }\n",
              "in vec3 vn; uniform vec4 uC; uniform float uFlat; uniform vec4 uX, uY, uZ; out vec4 o;\n"
              "void main(){ if (uFlat > 0.5) { o = uC; return; } vec3 n = normalize(vn); if (!gl_FrontFacing) n = -n;\n"
              " float l = 0.40 + 0.42 * max(dot(n, normalize(uZ.xyz + 0.7 * uY.xyz - 0.35 * uX.xyz)), 0.0) + 0.24 * abs(dot(n, uZ.xyz));\n"
              " vec3 h = normalize(uZ.xyz + normalize(uZ.xyz + 0.9 * uY.xyz - 0.5 * uX.xyz)); o = vec4(uC.rgb * l + vec3(0.10) * pow(max(dot(n, h), 0.0), 40.0), uC.a); }\n", "bcad-solid");
  g_lprog = create_shader_program(
              "layout(location=0) in vec3 p; layout(location=1) in vec3 q; layout(location=2) in vec2 k; layout(location=3) in vec4 c; uniform mat4 uM; uniform vec2 uV; uniform float uBias; out vec4 vc;\n"
              "void main(){ vc = c; vec4 a = uM * vec4(p, 1.0), b = uM * vec4(q, 1.0); if (a.w < 0.02) a = mix(b, a, (b.w - 0.02) / (b.w - a.w)); else if (b.w < 0.02) b = mix(a, b, (a.w - 0.02) / (a.w - b.w));\n"
              " vec2 d = (b.xy / b.w - a.xy / a.w) * uV; d = length(d) > 0.0001 ? normalize(d) : vec2(1.0, 0.0); vec4 r = k.x < 0.5 ? a : b;\n"
              " r.xy += (vec2(-d.y, d.x) * k.y + d * (k.x * 2.0 - 1.0) * abs(k.y) * 0.6) / uV * r.w; r.z -= uBias * r.w; gl_Position = r; }\n",
              "in vec4 vc; out vec4 o; void main(){ o = vc; }\n", "bcad-line");
  g_ures = luna_glGetUniformLocation(g_prog, "uRes");
  g_utex = luna_glGetUniformLocation(g_prog, "uTex");
  for (i = 0; i < 7; i++) g_um[i] = luna_glGetUniformLocation(g_mprog, um[i]);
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
/* what is on the graphics card, by solid */
typedef struct { Mesh *m; unsigned vao, vbo, lvao, lvbo; int n, nl, used; } Gm;
static Gm *g_gm;
static int g_ngm;
static Lv *g_lb;
static int g_nlb, g_clb;
static void seg3(V3 a, V3 b, double w, uint32_t c, float al) {
  static const int k[6][2] = { {0,-1}, {1,-1}, {1,1}, {0,-1}, {1,1}, {0,1} };
  int i;
  if (g_nlb + 6 > g_clb) g_lb = xrealloc(g_lb, sizeof *g_lb * (size_t)(g_clb = g_clb * 2 + 600));
  for (i = 0; i < 6; i++) g_lb[g_nlb++] = (Lv) { { (float)a.x, (float)a.y, (float)a.z }, { (float)b.x, (float)b.y, (float)b.z }, { (float)k[i][0], (float)(k[i][1] * w * g_px / 2) }, RGBA(c, al) };
}
static void lines_state(double bias) {
  float m[16];
  matrix(m);
  luna_glUseProgram(g_lprog);
  G.UniformMatrix4fv(g_ul[0], 1, 0, m);
  luna_glUniform2f(g_ul[1], (float)g_rw / 2, (float)g_rh / 2);
  luna_glUniform1f(g_ul[2], (float)bias);
}
static void lines_draw(double bias) {
  if (!g_nlb) return;
  lines_state(bias);
  luna_glBindVertexArray(g_lvao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_lvbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Lv) * g_nlb, g_lb, GL_STREAM_DRAW);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nlb);
  g_nlb = 0;
}
static Mv *g_mb;
static int g_nmb, g_cmb;
static void tri3(V3 a, V3 b, V3 c) {
  V3 p[3];
  int i;
  p[0] = a, p[1] = b, p[2] = c;
  if (g_nmb + 3 > g_cmb) g_mb = xrealloc(g_mb, sizeof *g_mb * (size_t)(g_cmb = g_cmb * 2 + 600));
  for (i = 0; i < 3; i++) g_mb[g_nmb++] = (Mv) { { (float)p[i].x, (float)p[i].y, (float)p[i].z }, { 0, 0, 1 } };
}
static void solid_state(uint32_t c, float al, int flat, double bias) {
  float m[16];
  matrix(m);
  luna_glUseProgram(g_mprog);
  G.UniformMatrix4fv(g_um[0], 1, 0, m);
  luna_glUniform4f(g_um[1], (float)C.x.x, (float)C.x.y, (float)C.x.z, 0);
  luna_glUniform4f(g_um[2], (float)C.y.x, (float)C.y.y, (float)C.y.z, 0);
  luna_glUniform4f(g_um[3], (float)C.z.x, (float)C.z.y, (float)C.z.z, 0);
  luna_glUniform4f(g_um[4], (float)(c >> 16 & 255) / 255, (float)(c >> 8 & 255) / 255, (float)(c & 255) / 255, al);
  luna_glUniform1f(g_um[5], (float)flat);
  luna_glUniform1f(g_um[6], (float)bias);
}
static void tris_draw(uint32_t c, float al, double bias) {
  if (!g_nmb) return;
  solid_state(c, al, 1, bias);
  luna_glBindVertexArray(g_dvao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_dvbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Mv) * g_nmb, g_mb, GL_STREAM_DRAW);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nmb);
  g_nmb = 0;
}
static Gm *on_card(Mesh *m) {
  int i, k;
  Gm *g;
  const Topo *t;
  Mv *v;
  for (i = 0; i < g_ngm; i++) if (g_gm[i].m == m) {
      g_gm[i].used = g_frames;
      return &g_gm[i];
    }
  t = mesh_topo(m);
  g_gm = xrealloc(g_gm, sizeof *g_gm * (size_t)(g_ngm + 1));
  g = &g_gm[g_ngm++];
  memset(g, 0, sizeof *g);
  g->m = mesh_ref(m);
  g->used = g_frames;
  g->n = m->nt * 3;
  v = xalloc(sizeof *v * (size_t)(g->n + 1));
  for (i = 0; i < m->nt; i++) for (k = 0; k < 3; k++) {
      V3 p = m->v[m->t[i].v[k]];
      const float *n = t->nrm + i * 9 + k * 3;
      v[i * 3 + k] = (Mv) { { (float)p.x, (float)p.y, (float)p.z }, { n[0], n[1], n[2] } };
    }
  vao_mesh(&g->vao, &g->vbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof *v * g->n, v, GL_STATIC_DRAW);
  free(v);
  g_nlb = 0;
  for (i = 0; i < t->ne; i++) if (!t->e[i].smooth) for (k = 0; k + 1 < t->e[i].n; k++) seg3(m->v[t->e[i].v[k]], m->v[t->e[i].v[k + 1]], 1.3, 0x15181D, 1);
  g->nl = g_nlb;
  vao_line(&g->lvao, &g->lvbo);
  if (g_nlb) luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Lv) * g_nlb, g_lb, GL_STATIC_DRAW);
  g_nlb = 0;
  return g;
}
static void card_sweep(void) {
  int i;
  for (i = 0; i < g_ngm; i++) if (g_frames - g_gm[i].used > 90) {
      Gm *g = &g_gm[i];
      luna_glDeleteBuffers(1, &g->vbo);
      luna_glDeleteBuffers(1, &g->lvbo);
      if (G.DeleteVertexArrays) G.DeleteVertexArrays(1, &g->vao), G.DeleteVertexArrays(1, &g->lvao);
      mesh_free(g->m);
      g_gm[i--] = g_gm[--g_ngm];
    }
}
static Frame sec_frame(void) {                               /* the plane of the section view */
  V3 n = v3(g_sec == 0, g_sec == 1, g_sec == 2);
  return frame_of(vmul(n, g_secat), g_secflip ? vmul(n, -1) : n);
}
static int cut_off(V3 p) {                                   /* on the side that the section view takes away */
  Frame f;
  if (g_sec < 0) return 0;
  f = sec_frame();
  return vdot(vsub(p, f.o), f.z) > C.h * 1e-5;
}
static Mesh *cut_mesh(Mesh *m) {                             /* the solid as the section view shows it */
  static struct { Mesh *m, *c; int sec, flip; double at; int used; } k[48];
  Frame f;
  int i, old = 0;
  if (g_sec < 0) return m;
  for (i = 0; i < COUNT(k); i++) {
    if (k[i].m == m && k[i].sec == g_sec && k[i].flip == g_secflip && k[i].at == g_secat) {
      k[i].used = g_frames;
      return k[i].c;
    }
    if (k[i].used < k[old].used || !k[i].m) old = i;
  }
  mesh_free(k[old].m);
  mesh_free(k[old].c);
  f = sec_frame();
  k[old].m = mesh_ref(m);
  k[old].c = mesh_section(m, &f);
  k[old].sec = g_sec, k[old].flip = g_secflip, k[old].at = g_secat, k[old].used = g_frames;
  return k[old].c;
}
/* the closed areas of the sketches, found once for every change */
typedef struct { uint32_t id; int gen, n; Region *r; } Areas;
static Areas *areas(const Feat *f) {
  static Areas k[64];
  static int at;
  Areas *a;
  int i;
  for (i = 0; i < COUNT(k); i++) if (k[i].id == f->id) break;
  if (i == COUNT(k)) i = at = (at + 1) % COUNT(k);
  a = &k[i];
  if (a->id == f->id && a->gen == g_gen) return a;
  if (a->r) regions_free(a->r, a->n);
  a->r = NULL;
  a->n = sk_regions(f->sk, &a->r);
  a->id = f->id;
  a->gen = g_gen;
  return a;
}

/* ── picking ───────────────────────────────────────────────────────── */
#define BIT(k) (1 << R_##k)
#define PLANES_ (BIT(XY) | BIT(XZ) | BIT(YZ))
#define AXES_ (BIT(X) | BIT(Y) | BIT(Z))
static double seg_dist(V2 p, V2 a, V2 b, double *t) {
  double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy, k = l > 0 ? CLAMP(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0, 1) : 0;
  if (t) *t = k;
  return hypot(p.x - a.x - dx * k, p.y - a.y - dy * k);
}
static double ref_size(void) {                               /* half the side of the origin planes */
  return CLAMP(C.h * .16, 1, 1e5);
}
static Frame std_frame(int kind) {
  Frame f;
  Ref r = {0};
  r.kind = kind;
  ref_plane(D, 0, &r, &f);
  return f;
}
static V3 axis_dir(int kind) {
  return v3(kind == R_X, kind == R_Y, kind == R_Z);
}
static int planes_on(void) {                                 /* are the origin planes there to be picked? */
  const Feat *f = feat(g_ed);
  if (g_wait || g_origin) return 1;
  return f && g_slot < 3 && feat_info[f->kind].slot[g_slot].key && feat_info[f->kind].slot[g_slot].kinds & (PLANES_ | AXES_);
}
static int pick(double x, double y, int kinds, const State *s, int upto, Ref *out, V3 *at) {
  V3 o, d;
  V2 m = v2(x, y);
  double t0 = 1e300, best = 7, bt = 1e300;
  int i, j, k, bb = -1, tri = -1, got = 0;
  memset(out, 0, sizeof *out);
  ray_at(x, y, &o, &d);
  for (i = 0; i < s->n; i++) if (!hidden(s->b[i].id)) {
      int q;
      double t = mesh_ray(cut_mesh(s->b[i].m), o, d, 0, &q);
      if (t >= 0 && t < t0) t0 = t, bb = i, tri = q;
    }
#define SEE(p) (vdot(vsub(p, o), d) < t0 + C.h * .004 && !cut_off(p))
#define NEARER(A, B, set) do { V2 a_, b_; double u_, w_; V3 A_ = A, B_ = B; if (proj(A_, &a_, NULL) && proj(B_, &b_, NULL) && (w_ = seg_dist(m, a_, b_, &u_)) < best && SEE(vmix(A_, B_, u_))) { best = w_; got = 1; if (at) *at = vmix(A_, B_, u_); set; } } while (0)
  if (kinds & BIT(EDGE)) for (i = 0; i < s->n; i++) if (!hidden(s->b[i].id)) {
        Mesh *q = s->b[i].m;
        const Topo *t = mesh_topo(q);
        int hit = -1;
        for (j = 0; j < t->ne; j++) if (!t->e[j].smooth) for (k = 0; k + 1 < t->e[j].n; k++) NEARER(q->v[t->e[j].v[k]], q->v[t->e[j].v[k + 1]], hit = j);
        if (hit >= 0) *out = ref_of_edge(&s->b[i], hit);
      }
  if (kinds & (BIT(LINE) | BIT(FEAT))) for (i = 0; i < upto; i++) {
      const Feat *f = &D->f[i];
      if (!f->sk || f->hide || f->off) continue;
      for (j = 0; j < f->sk->ne; j++) {
        V2 *p;
        int n;
        if (f->sk->e[j].dead || (f->sk->e[j].kind != E_LINE && !(kinds & BIT(FEAT)))) continue;
        n = sk_curve(f->sk, j, &p, 0);
        for (k = 0; k + 1 < n; k++) NEARER(fr_pt(&f->fr, p[k].x, p[k].y), fr_pt(&f->fr, p[k + 1].x, p[k + 1].y), *out = mk_ref(kinds & BIT(LINE) && f->sk->e[j].kind == E_LINE ? R_LINE : R_FEAT, f->id); out->s1 = j);
        free(p);
        if (n == 1 && kinds & BIT(FEAT)) NEARER(fr_pt(&f->fr, f->sk->p[f->sk->e[j].p[0]].x, f->sk->p[f->sk->e[j].p[0]].y), fr_pt(&f->fr, f->sk->p[f->sk->e[j].p[0]].x, f->sk->p[f->sk->e[j].p[0]].y), *out = mk_ref(R_FEAT, f->id));
      }
    }
  if (planes_on()) for (k = R_X; k <= R_Z; k++) if (kinds & 1 << k) NEARER(vmul(axis_dir(k), -ref_size() * 1.3), vmul(axis_dir(k), ref_size() * 1.3), *out = mk_ref(k, 0));
  if (got) return 1;
  if (kinds & BIT(REGION)) for (i = 0; i < upto; i++) {
      const Feat *f = &D->f[i];
      Areas *a;
      V2 uv;
      double t;
      if (!f->sk || f->hide || f->off || !ray_plane(x, y, &f->fr, &uv, &t) || t > (kinds & BIT(FACE) ? t0 + C.h * .002 : 1e300) || t >= bt) continue;
      a = areas(f);
      for (j = 0; j < a->n; j++) if (region_hit(&a->r[j], uv)) {
          *out = ref_of_region(f->id, &a->r[j]);
          bt = t;
          got = 1;
          if (at) *at = fr_pt(&f->fr, uv.x, uv.y);
        }
    }
  if (got) return 1;
  if (planes_on() || kinds & BIT(FEAT)) for (i = -3; i < upto; i++) {
      Frame f;
      V2 uv;
      double t, r = ref_size();
      if (i < 0 ? !(kinds & PLANES_) || !planes_on() : D->f[i].kind != F_PLANE || D->f[i].hide || !(kinds & BIT(FEAT))) continue;
      f = i < 0 ? std_frame(R_XY + i + 3) : D->f[i].fr;
      if (!ray_plane(x, y, &f, &uv, &t) || fabs(uv.x) > r || fabs(uv.y) > r || t > t0 + C.h * .002 || t >= bt) continue;
      *out = mk_ref(i < 0 ? R_XY + i + 3 : R_FEAT, i < 0 ? 0 : D->f[i].id);
      bt = t;
      got = 1;
    }
  if (got) return 1;
  if (bb >= 0 && kinds & BIT(FACE)) {
    const Mesh *c = cut_mesh(s->b[bb].m);
    V3 p = vmad(o, d, t0);
    Ref r = {0};
    int f;
    if (c->s[c->t[tri].s].feat == 0xFFFFF) return 0;         /* the cut itself */
    r.kind = R_FACE, r.body = s->b[bb].id, r.f1 = c->s[c->t[tri].s].feat, r.s1 = c->s[c->t[tri].s].sub, r.p = p;
    f = ref_face(s->b[bb].m, &r);
    if (f < 0) return 0;
    *out = ref_of_face(&s->b[bb], f);
    if (at) *at = p;
    return 1;
  }
  if (bb >= 0 && kinds & BIT(BODY)) {
    *out = mk_ref(R_BODY, s->b[bb].id);
    return 1;
  }
  return 0;
}
static const State *pick_state(int *upto) {                  /* while a feature is edited: what was there before it */
  static const State none;
  int i = g_ed ? doc_find(D, g_ed) : -1;
  if (i < 0) {
    *upto = D->marker;
    return doc_state(D);
  }
  *upto = i;
  return i ? &D->f[i - 1].st : &none;
}
static int body_index(const State *s, const Ref *r) {
  int i, k;
  for (i = 0; i < s->n; i++) if (s->b[i].id == r->body) return i;
  for (i = 0; i < s->n; i++) for (k = 0; k < s->b[i].m->ns; k++) if (s->b[i].m->s[k].feat == r->f1 && s->b[i].m->s[k].sub == r->s1) return i;
  return -1;
}

/* ── the scene ─────────────────────────────────────────────────────── */
static void face_tris(const Body *b, int face) {
  Mesh *m = b->m;
  const Topo *t = mesh_topo(m);
  int i;
  for (i = 0; i < m->nt; i++) if (t->face[i] == face) tri3(m->v[m->t[i].v[0]], m->v[m->t[i].v[1]], m->v[m->t[i].v[2]]);
}
static void region_tris(const Region *r, const Frame *f) {
  int n = 0, i, k, (*t)[3], *ln = xalloc(sizeof(int) * (size_t)r->n);
  V2 *p;
  for (i = 0; i < r->n; i++) n += ln[i] = r->l[i].n;
  p = xalloc(sizeof *p * (size_t)(n + 1));
  for (i = k = 0; i < r->n; i++) {
    memcpy(p + k, r->l[i].p, sizeof *p * (size_t)ln[i]);
    k += ln[i];
  }
  n = triangulate(p, ln, r->n, &t);
  for (i = 0; i < n; i++) tri3(fr_pt(f, p[t[i][0]].x, p[t[i][0]].y), fr_pt(f, p[t[i][1]].x, p[t[i][1]].y), fr_pt(f, p[t[i][2]].x, p[t[i][2]].y));
  free(t);
  free(p);
  free(ln);
}
static void curve3(const Feat *f, int e, double w, uint32_t c) {
  V2 *p;
  int n = sk_curve(f->sk, e, &p, 0), k;
  for (k = 0; k + 1 < n; k++) seg3(fr_pt(&f->fr, p[k].x, p[k].y), fr_pt(&f->fr, p[k + 1].x, p[k + 1].y), w, c, 1);
  free(p);
}
static void mark_ref(const State *s, const Ref *r, uint32_t c, double al) {      /* light up what a reference means */
  int i, k;
  const Feat *f = r->kind == R_FEAT || r->kind == R_REGION || r->kind == R_LINE ? feat(r->f1) : NULL;
  if (r->kind == R_FACE || r->kind == R_EDGE || r->kind == R_BODY) {
    if ((i = body_index(s, r)) < 0) return;
    if (r->kind == R_BODY) {
      Mesh *m = s->b[i].m;
      for (k = 0; k < m->nt; k++) tri3(m->v[m->t[k].v[0]], m->v[m->t[k].v[1]], m->v[m->t[k].v[2]]);
      tris_draw(c, (float)al * .55f, 3e-4);
    }
    else if (r->kind == R_FACE) {
      if ((k = ref_face(s->b[i].m, r)) >= 0) face_tris(&s->b[i], k);
      tris_draw(c, (float)al, 3e-4);
    }
    else if ((k = ref_edge(s->b[i].m, r)) >= 0) {
      const Edge *e = &mesh_topo(s->b[i].m)->e[k];
      for (k = 0; k + 1 < e->n; k++) seg3(s->b[i].m->v[e->v[k]], s->b[i].m->v[e->v[k + 1]], 4, c, 1);
      lines_draw(2e-3);
    }
  }
  else if (r->kind == R_REGION && f && f->sk) {
    Areas *a = areas(f);
    for (i = 0; i < a->n; i++) {
      Ref q = ref_of_region(f->id, &a->r[i]);
      if (q.s1 == r->s1 || region_hit(&a->r[i], v2(r->p.x, r->p.y))) region_tris(&a->r[i], &f->fr);
    }
    tris_draw(c, (float)al, 5e-4);
  }
  else if (r->kind == R_FEAT && f && f->sk) {
    for (i = 0; i < f->sk->ne; i++) if (!f->sk->e[i].dead) curve3(f, i, 3, c);
    lines_draw(2e-3);
  }
  else if (r->kind == R_LINE && f && f->sk && r->s1 < f->sk->ne) {
    curve3(f, r->s1, 4, c);
    lines_draw(2e-3);
  }
  else if ((r->kind >= R_XY && r->kind <= R_YZ) || (f && f->kind == F_PLANE)) {
    Frame q = f ? f->fr : std_frame(r->kind);
    double z = ref_size();
    tri3(fr_pt(&q, -z, -z), fr_pt(&q, z, -z), fr_pt(&q, z, z)), tri3(fr_pt(&q, -z, -z), fr_pt(&q, z, z), fr_pt(&q, -z, z));
    tris_draw(c, (float)al * .6f, 1e-4);
  }
  else if (r->kind >= R_X && r->kind <= R_Z) {
    seg3(vmul(axis_dir(r->kind), -ref_size() * 1.3), vmul(axis_dir(r->kind), ref_size() * 1.3), 4, c, 1);
    lines_draw(2e-3);
  }
}
static double grid_step(void) {
  double w = wpp() * 14, k = pow(10, floor(log10(w)));
  return k * (w / k > 5 ? 10 : w / k > 2 ? 5 : w / k > 1 ? 2 : 1);
}
static void draw_grid(const Frame *f) {
  double s = grid_step(), r;
  V2 c = fr_uv(f, C.t);
  int i, n = (int)CLAMP(C.h * 1.1 / s * fmax(g_view.w / fmax(g_view.h, 1), 1), 10, 140);
  double x0 = floor(c.x / s) * s, y0 = floor(c.y / s) * s;
  r = n * s;
  for (i = -n; i <= n; i++) {
    double x = x0 + i * s, y = y0 + i * s;
    int hx = fabs(fmod(fabs(x / s) + .5, 5) - .5) < .01, hy = fabs(fmod(fabs(y / s) + .5, 5) - .5) < .01;
    if (fabs(x) > s * .01) seg3(fr_pt(f, x, y0 - r), fr_pt(f, x, y0 + r), 1, 0x9AA3B2, hx ? .24f : .1f);
    if (fabs(y) > s * .01) seg3(fr_pt(f, x0 - r, y), fr_pt(f, x0 + r, y), 1, 0x9AA3B2, hy ? .24f : .1f);
  }
  if (!g_sk) {
    seg3(v3(x0 - r, 0, 0), v3(x0 + r, 0, 0), 1.4, 0xE0555C, .7f);
    seg3(v3(0, y0 - r, 0), v3(0, y0 + r, 0), 1.4, 0x57B368, .7f);
  }
  else {
    seg3(fr_pt(f, x0 - r, 0), fr_pt(f, x0 + r, 0), 1.4, 0xE0555C, .7f);
    seg3(fr_pt(f, 0, y0 - r), fr_pt(f, 0, y0 + r), 1.4, 0x57B368, .7f);
  }
}
static void scene(void) {
  const State *s = shown(), *ps;
  const Feat *ed = feat(g_ed), *sk = feat(g_sk);
  Frame gf = std_frame(R_XY);
  V3 lo, hi;
  int i, k, was = 0, upto;
  float a = g_mode == 2 ? .3f : 1;
  g_rad = C.h * 2;
  if (bounds(&lo, &hi)) for (i = 0; i < 8; i++) g_rad = fmax(g_rad, vdist(C.t, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z)) * 1.05);
  G.GetIntegerv(0x8CA6, &was);
  target_size(MAX((int)(g_view.w * g_px + .5f), 8), MAX((int)(g_view.h * g_px + .5f), 8));
  glBindFramebuffer_(0x8D40, g_ms);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glViewport(0, 0, g_rw, g_rh);
  luna_p_glClearColor(.185f, .2f, .225f, 1);
  G.DepthMask(1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT | 0x100);
  luna_p_glEnable(GL_DEPTH_TEST);
  G.DepthFunc(0x203);
  luna_p_glDisable(0x0B44);
  luna_p_glEnable(GL_BLEND);
  luna_p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  g_nmb = g_nlb = 0;
  if (g_mode == 2) G.DepthMask(0);
  for (i = 0; i < s->n; i++) if (!hidden(s->b[i].id) && s->b[i].m->nt) {
      Mesh *m = cut_mesh(s->b[i].m);
      Gm *g;
      if (!m->nt) continue;
      g = on_card(m);
      if (g_mode != 3) {
        solid_state(doc_look(D, s->b[i].id)->color, sk ? fminf(a, .55f) : a, 0, 0);
        luna_glBindVertexArray(g->vao);
        luna_p_glDrawArrays(GL_TRIANGLES, 0, g->n);
      }
      if (g_mode != 1 && g->nl) {
        lines_state(6e-4);
        luna_glBindVertexArray(g->lvao);
        luna_p_glDrawArrays(GL_TRIANGLES, 0, g->nl);
      }
    }
  G.DepthMask(0);                                            /* from here on nothing hides anything else */
  if (g_grid) {
    draw_grid(sk ? &sk->fr : &gf);
    lines_draw(0);
  }
  ps = pick_state(&upto);
  if (planes_on()) for (k = R_XY; k <= R_YZ; k++) {
      Ref r = mk_ref(k, 0);
      Frame f = std_frame(k);
      double z = ref_size();
      mark_ref(ps, &r, k == R_XY ? 0x6C8CFF : k == R_XZ ? 0x57B368 : 0xE0555C, .3);
      for (i = 0; i < 4; i++) seg3(fr_pt(&f, i == 0 || i == 3 ? -z : z, i < 2 ? -z : z), fr_pt(&f, i < 2 ? z : -z, i == 0 || i == 3 ? -z : z), 1.2, 0xC9CEDA, .7f);
      seg3(vmul(axis_dir(k + 3), -z * 1.3), vmul(axis_dir(k + 3), z * 1.3), 2, k + 3 == R_X ? 0xE0555C : k + 3 == R_Y ? 0x57B368 : 0x6C8CFF, 1);
      lines_draw(1e-4);
    }
  for (i = 0; i < D->marker; i++) {
    const Feat *f = &D->f[i];
    if (f->off || f->id == g_sk || *f->err) continue;
    if (f->kind == F_PLANE && !f->hide) {
      double z = ref_size();
      tri3(fr_pt(&f->fr, -z, -z), fr_pt(&f->fr, z, -z), fr_pt(&f->fr, z, z)), tri3(fr_pt(&f->fr, -z, -z), fr_pt(&f->fr, z, z), fr_pt(&f->fr, -z, z));
      tris_draw(0xE5B36A, .2f, 0);
      for (k = 0; k < 4; k++) seg3(fr_pt(&f->fr, k == 0 || k == 3 ? -z : z, k < 2 ? -z : z), fr_pt(&f->fr, k < 2 ? z : -z, k == 0 || k == 3 ? -z : z), 1.2, 0xE5B36A, .8f);
      lines_draw(1e-4);
    }
    if (f->sk && !f->hide) {
      Areas *q = areas(f);
      if (!sk) for (k = 0; k < q->n; k++) region_tris(&q->r[k], &f->fr);
      tris_draw(FREEC, .16f, 3e-4);
      for (k = 0; k < f->sk->ne; k++) if (!f->sk->e[k].dead) curve3(f, k, f->sk->e[k].cons ? 1 : 1.8, f->sk->e[k].cons ? 0xB08A50 : 0xA9CBFF);
      lines_draw(1e-3);
    }
  }
  if (ed) for (i = 0; i < ed->nref; i++) mark_ref(ps, &ed->ref[i], ed->slot[i] == g_slot ? ACCENT : 0x5AAEFF, .45);
  else if (!sk) for (i = 0; i < g_nsel; i++) mark_ref(ps, &g_sel[i], ACCENT, .5);
  if (g_hovon && g_hov.kind) mark_ref(ps, &g_hov, HOVER, .38);
  G.DepthMask(1);
  luna_p_glDisable(GL_DEPTH_TEST);
  luna_glBindVertexArray(0);
  glBindFramebuffer_(0x8CA8, g_ms);
  glBindFramebuffer_(0x8CA9, g_rs);
  G.BlitFramebuffer(0, 0, g_rw, g_rh, 0, 0, g_rw, g_rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer_(0x8D40, (unsigned)was);
  card_sweep();
}

/* ── handles: arrows that change a value ───────────────────────────── */
typedef struct { V3 o, d; int ex; double k; } GizmoHandle;        /* at o + d * value * k; ex -1: the section plane */
static int handles(GizmoHandle *h) {
  Feat *f = feat(g_ed);
  int n = 0, i, up, e;
  Frame q;
  const State *s;
#define H(O, DIR, EX, K) (h[n++] = (GizmoHandle) { O, DIR, EX, K })
  if (g_sec >= 0 && !g_ed) {
    H(vsub(C.t, vmul(axis_dir(R_X + g_sec), (g_sec == 0 ? C.t.x : g_sec == 1 ? C.t.y : C.t.z))), axis_dir(R_X + g_sec), -1, 1);
    return n;
  }
  if (!f) return 0;
  s = pick_state(&up);
  if (f->kind == F_EXTRUDE && f->opt[1] != 3) for (i = 0; i < f->nref && !n; i++) if (!f->slot[i]) {
        const Ref *r = &f->ref[i];
        const Feat *k = feat(r->f1);
        V3 dir;
        if (r->kind == R_FACE) {
          if ((e = body_index(s, r)) < 0 || !ref_plane(D, up, r, &q)) continue;
          dir = q.z;
          H(r->p, vmul(dir, f->opt[2] ? -1 : 1), 0, f->opt[1] == 1 ? .5 : 1);
        }
        else if (k && k->sk) {
          Areas *a = areas(k);
          V2 p = r->kind == R_REGION ? v2(r->p.x, r->p.y) : a->n ? a->r[0].in : v2(0, 0);
          H(fr_pt(&k->fr, p.x, p.y), vmul(k->fr.z, f->opt[2] ? -1 : 1), 0, f->opt[1] == 1 ? .5 : 1);
        }
      }
#define V3MM(f, a, b) v3(f(a.x, b.x), f(a.y, b.y), f(a.z, b.z))
  if (f->kind == F_PART) {
    V3 lo = v3(1e300, 1e300, 1e300), hi = vmul(lo, -1), c;
    for (i = 0; i < f->st.n; i++) if ((f->st.b[i].id & 0xFFFFF) == f->id) lo = V3MM(fmin, lo, f->st.b[i].m->lo), hi = V3MM(fmax, hi, f->st.b[i].m->hi);
    c = vmix(lo, hi, .5);
    if (lo.x <= hi.x) for (i = 0; i < 3; i++) H(vmad(c, axis_dir(R_X + i), -f->v[1 + i]), axis_dir(R_X + i), 1 + i, 1);
  }
  if (f->kind == F_PLANE) H(vmad(f->fr.o, f->fr.z, -f->v[0]), f->fr.z, 0, 1);
  if ((f->kind == F_FILLET || f->kind == F_CHAMFER) && f->nref && f->ref[0].kind == R_EDGE && (i = body_index(s, &f->ref[0])) >= 0 && (e = ref_edge(s->b[i].m, &f->ref[0])) >= 0) {
    const Topo *t = mesh_topo(s->b[i].m);
    const Edge *g = &t->e[e];
    H(g->mid, vnorm(vadd(t->f[g->f1].n, t->f[g->f2].n)), 0, 1);
  }
  if (f->kind >= F_BOX && f->kind <= F_TORUS) {
    int p = f->kind == F_BOX || f->kind == F_CONE ? 3 : f->kind == F_SPHERE ? 1 : 2;
    V3 o;
    q = std_frame(R_XY);
    for (i = 0; i < f->nref; i++) if (!f->slot[i]) ref_plane(D, up, &f->ref[i], &q);
    o = vmad(fr_pt(&q, f->v[p], f->v[p + 1]), q.z, f->v[p + 2]);
    if (f->kind == F_BOX) {
      double c = f->opt[1] ? 1 : .5;
      V3 m = vmad(o, q.z, f->v[2] / 2);
      if (f->opt[1]) m = vmad(vmad(m, q.x, f->v[0] / 2), q.y, f->v[1] / 2);
      H(vmad(m, q.x, f->opt[1] ? -f->v[0] / 2 : 0), q.x, 0, c);
      H(vmad(m, q.y, f->opt[1] ? -f->v[1] / 2 : 0), q.y, 1, c);
      H(vmad(m, q.z, -f->v[2] / 2), q.z, 2, 1);
    }
    else {
      H(o, q.x, 0, .5);
      if (f->kind == F_CYL) H(o, q.z, 1, 1);
      if (f->kind == F_CONE) H(o, q.z, 2, 1);
    }
  }
  return n;
}
static double handle_val(const GizmoHandle *h) {
  return h->ex < 0 ? g_secat : feat(g_ed)->v[h->ex];
}
static int handle_ends(const GizmoHandle *h, V2 *a, V2 *b) {      /* on the screen: the point and the tip of the arrow */
  V3 p = vmad(h->o, h->d, handle_val(h) * h->k);
  double l;
  if (!proj(p, a, NULL) || !proj(vmad(p, h->d, wpp() * 46), b, NULL)) return 0;
  l = hypot(b->x - a->x, b->y - a->y);
  if (l < 10) return 0;                                      /* pointing at the eye */
  return 1;
}
static double handle_drag(const GizmoHandle *h, double x, double y) {       /* the value for a pointer at x, y */
  V3 o, d, w;
  double b, den, t;
  ray_at(x, y, &o, &d);
  w = vsub(h->o, o);
  b = vdot(h->d, d);
  den = 1 - b * b;
  if (den < 1e-6) return handle_val(h);
  t = (b * vdot(w, d) - vdot(w, h->d)) / den;
  return t / h->k;
}

/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct { char cmd[64], label[120], key[24]; int icon, on; } MItem;
static MItem g_menu[80];
static int g_nmenu, g_menu_on;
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
  if (g_nmenu < 80) {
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
/* every command: for the menus, the tool bars and the search */
enum { K_SEL, K_LINE, K_RECT, K_CRECT, K_CIRCLE, K_ARC3, K_ARCC, K_SPLINE, K_POLY, K_SLOT, K_POINT, K_TEXT, K_TRIM, K_OFFSET, K_FILLET, K_PROJECT, K_DIM, K_CON };
static const struct { const char *id, *label, *key; int icon; const char *menu; char bar; } cmds[] = {
  { "c-new", "New", "^N", 0xf15b, "file", 0 }, { "c-open", "Open…", "^O", 0xf07c, "file", 0 }, { "c-save", "Save", "^S", 0xf0c7, "file", 0 }, { "c-saveas", "Save as…", "^!S", 0, "file", 0 }, { "", "", "", 0, "file", 0 }, { "c-import", "Import (STEP, FreeCAD, STL, OBJ, DXF)…", "", 0xf56f, "file", 0 }, { "c-export", "Export…", "^E", 0xf56e, "file", 0 }, { "c-draw", "Drawing", "", 0xf568, "file", 0 }, { "", "", "", 0, "file", 0 }, { "c-quit", "Quit", "^Q", 0, "file", 0 },
  { "c-undo", "Undo", "^Z", 0xf0e2, "edit", 0 }, { "c-redo", "Redo", "^!Z", 0xf01e, "edit", 0 }, { "", "", "", 0, "edit", 0 }, { "c-del", "Delete", "", 0xf1f8, "edit", 0 }, { "c-params", "Parameters…", "", 0xf698, "edit", 0 }, { "c-unit", "Use inches", "", 0, "edit", 0 }, { "c-density", "Density…", "", 0, "edit", 0 }, { "c-mass", "Mass and size…", "", 0xf24e, "edit", 0 }, { "c-search", "Search commands…", "S", 0xf002, "edit", 0 },
  { "c-sketch", "Sketch", "K", 0xf5ad, "create", 'm' }, { "n-1", "Extrude", "E", 0xf062, "create", 'm' }, { "n-2", "Revolve", "", 0xf2f1, "create", 'm' }, { "n-3", "Sweep", "", 0xf55b, "create", 'm' }, { "n-4", "Loft", "", 0xf0b0, "create", 'm' }, { "", "", "", 0, "create", 'm' }, { "n-5", "Box", "", 0xf1b2, "create", 'm' }, { "n-6", "Cylinder", "", 0xf1c0, "create", 'm' }, { "n-7", "Sphere", "", 0xf111, "create", 'm' }, { "n-8", "Cone", "", 0xf0d8, "create", 'm' }, { "n-9", "Torus", "", 0xf1ce, "create", 'm' }, { "", "", "", 0, "create", 'm' },
  { "n-10", "Hole", "H", 0xf192, "modify", 'm' }, { "n-21", "Thread", "", 0xf0ad, "modify", 'm' }, { "n-11", "Fillet", "F", 0xf0c8, "modify", 'm' }, { "n-12", "Chamfer", "", 0xf5ee, "modify", 'm' }, { "n-13", "Shell", "", 0xf49e, "modify", 'm' }, { "n-14", "Combine", "", 0xf5fd, "modify", 'm' }, { "n-19", "Split body", "", 0xf0c4, "modify", 'm' }, { "n-18", "Move", "M", 0xf0b2, "modify", 'm' }, { "", "", "", 0, "modify", 'm' }, { "n-15", "Mirror", "", 0xf07e, "modify", 'm' }, { "n-16", "Linear pattern", "", 0xf00a, "modify", 'm' }, { "n-17", "Circular pattern", "", 0xf110, "modify", 'm' }, { "n-20", "Work plane", "", 0xf279, "create", 'm' }, { "", "", "", 0, "", 'm' }, { "u-sheet", "Sheet metal", "", 0xf24d, "", 'm' }, { "u-asm", "Assembly", "", 0xf12e, "", 'm' }, { "c-draw", "Drawing", "", 0xf568, "", 'm' },
  { "n-22", "Sheet", "", 0xf24d, "sheet", 0 }, { "n-23", "Flange (bend)", "", 0xf3be, "sheet", 0 }, { "n-24", "Flat pattern", "", 0xf5a0, "sheet", 0 },
  { "c-part", "Insert part…", "", 0xf12e, "asm", 0 }, { "n-26", "Mate", "J", 0xf0c1, "asm", 0 }, { "", "", "", 0, "asm", 0 }, { "c-play", "Play the motion", "", 0xf04b, "asm", 0 }, { "c-clash", "Check for clashes", "", 0xf071, "asm", 0 }, { "c-parts", "Parts list…", "", 0xf03a, "asm", 0 },
  { "g-0", "Select", "", 0xf245, "", 'd' }, { "g-1", "Dimension", "D", 0xf545, "", 'd' }, { "g-2", "Annotation", "N", 0xf27a, "", 'd' }, { "", "", "", 0, "", 'd' }, { "g-set", "Paper and views…", "", 0xf1de, "", 'd' }, { "g-auto", "Dimensions back to automatic", "", 0xf0d0, "", 'd' }, { "g-exp", "Export drawing…", "", 0xf56e, "", 'd' },
  { "v-home", "Home", "", 0xf015, "view", 0 }, { "v-fit", "Show everything", "F6", 0xf065, "view", 0 }, { "v-top", "Top", "", 0, "view", 0 }, { "v-front", "Front view", "", 0, "view", 0 }, { "v-right", "Right", "", 0, "view", 0 }, { "v-persp", "Perspective", "", 0, "view", 0 }, { "", "", "", 0, "view", 0 }, { "v-mode-0", "Faces and edges", "", 0, "view", 0 }, { "v-mode-1", "Faces only", "", 0, "view", 0 }, { "v-mode-2", "See-through", "", 0, "view", 0 }, { "v-mode-3", "Wireframe", "", 0, "view", 0 }, { "", "", "", 0, "view", 0 }, { "v-sec-0", "Section X", "", 0, "view", 0 }, { "v-sec-1", "Section Y", "", 0, "view", 0 }, { "v-sec-2", "Section Z", "", 0, "view", 0 }, { "v-secflip", "Reverse the section", "", 0, "view", 0 }, { "", "", "", 0, "view", 0 }, { "v-grid", "Grid", "", 0, "view", 0 }, { "v-snap", "Snap to grid", "", 0, "view", 0 }, { "v-origin", "Origin planes", "", 0, "view", 0 }, { "v-tree", "Browser", "", 0, "view", 0 },
  { "k-0", "Select", "", 0xf245, "", 's' }, { "k-1", "Line", "L", 0xf715, "", 's' }, { "k-2", "Rectangle", "R", 0xf0c8, "", 's' }, { "k-3", "Rectangle from centre", "", 0xf0fe, "", 's' }, { "k-4", "Circle", "C", 0xf111, "", 's' }, { "k-5", "Arc through 3 points", "A", 0xf2f9, "", 's' }, { "k-6", "Arc from centre", "", 0xf1da, "", 's' }, { "k-7", "Spline", "", 0xf55b, "", 's' }, { "k-8", "Polygon", "", 0xf312, "", 's' }, { "k-9", "Slot", "", 0xf205, "", 's' }, { "k-10", "Sketch point", "", 0xf192, "", 's' }, { "k-11", "Text", "", 0xf031, "", 's' }, { "", "", "", 0, "", 's' }, { "k-12", "Trim", "T", 0xf0c4, "", 's' }, { "k-13", "Offset", "O", 0xf24d, "", 's' }, { "k-14", "Round corner", "", 0xf0c8, "", 's' }, { "k-15", "Project", "P", 0xf5fd, "", 's' }, { "c-cons", "Construction line", "X", 0xf141, "", 's' }, { "k-16", "Dimension", "D", 0xf545, "", 's' }, { "", "", "", 0, "", 's' },
  { "q-0", "Coincident", "", 'C', "", 'q' }, { "q-1", "Make horizontal", "", 'H', "", 'q' }, { "q-2", "Make vertical", "", 'V', "", 'q' }, { "q-3", "Parallel", "", 0x2225, "", 'q' }, { "q-4", "Perpendicular", "", 0x22A5, "", 'q' }, { "q-5", "Tangent", "", 'T', "", 'q' }, { "q-6", "Equal", "", '=', "", 'q' }, { "q-7", "Concentric", "", 0x25CE, "", 'q' }, { "q-8", "Collinear", "", 0x2261, "", 'q' }, { "q-9", "Midpoint", "", 'M', "", 'q' }, { "q-10", "Symmetric", "", 0x2194, "", 'q' }, { "q-11", "Fix", "", 0x25A0, "", 'q' }, { "q-12", "On the line", "", 0x25CB, "", 'q' }, { "c-sketchend", "Finish sketch", "", 0xf00c, "", 0 }
};
static const char *const top_menus[][2] = { { "file", "File" }, { "edit", "Edit" }, { "create", "Create" }, { "modify", "Modify" }, { "sheet", "Sheet metal" }, { "asm", "Assembly" }, { "view", "View" } };
static int cmd_on(const char *c) {
  if (!strncmp(c, "v-mode-", 7)) return g_mode == atoi(c + 7);
  if (!strncmp(c, "v-sec-", 6)) return g_sec == atoi(c + 6);
  return !strcmp(c, "c-play") ? g_play > 0 : !strcmp(c, "c-draw") ? W.on : !strcmp(c, "v-persp") ? g_persp : !strcmp(c, "v-grid") ? g_grid : !strcmp(c, "v-snap") ? g_snap : !strcmp(c, "v-origin") ? g_origin : !strcmp(c, "v-tree") ? g_tree : !strcmp(c, "c-unit") ? D->unit : !strcmp(c, "v-secflip") ? g_secflip : 0;
}
static void menu_for(const char *id) {
  Box b = el_box(by_id(id));
  int i;
  char c[64];
  const char *k = id + 2;
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  g_nmenu = 0;
  snprintf(g_from, sizeof g_from, "%s", id);
  for (i = 0; i < COUNT(cmds); i++) if (!strcmp(cmds[i].menu, k) && !(MOBILE && !strcmp(cmds[i].id, "c-quit"))) mi(cmds[i].id, cmds[i].label, cmds[i].key, cmds[i].icon, cmd_on(cmds[i].id));
  if (!strcmp(k, "burger")) for (i = 0; i < COUNT(top_menus); i++) {
      snprintf(c, sizeof c, "p-%s", top_menus[i][0]);
      mi(c, top_menus[i][1], "", 0xf105, 0);
    }
  if (g_nmenu) menu_open(b.x, b.y + b.h + 2, 180);
}

/* ── dialogs ───────────────────────────────────────────────────────── */
enum { DL_NONE, DL_INFO, DL_SAVE, DL_FILES, DL_EXPORT, DL_PARAMS, DL_SEARCH, DL_TEXT, DL_COLOR, DL_DRAW };
static int g_dlg, g_seg, g_popon;
static uint32_t g_target;                                    /* what a dialog is about */
static char g_after[1100];
static void dlg_close(void) {
  if (g_dlg) {
    g_dlg = DL_NONE;
    show(E_BACK, 0);
    luna_focus_element(-1);
    touch();
  }
}
static void dlg_head(Buf *o, const char *t) {
  menu_close();
  buf_fmt(o, "<div class=\"dt\">%s</div>", t);
}
static void dlg_in(Buf *o, const char *label, const char *id, const char *val) {
  buf_fmt(o, "<div class=\"fd\"><div class=\"dl\">%s</div><input class=\"di\" type=\"text\" id=\"%s\" value=\"", label, id);
  hesc(o, val);
  buf_str(o, "\"></div>");
}
static void dlg_open(int kind, Buf *o, const char *ok, const char *mid, const char *focus) {
  int e;
  buf_str(o, "<div class=\"dr\">");
  if (mid) buf_fmt(o, "<div class=\"btn\" id=\"d-mid\" onclick=\"cmd\">%s</div>", mid);
  if (kind != DL_INFO) buf_str(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">Cancel</div>");
  if (ok) buf_fmt(o, "<div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div>", ok);
  buf_str(o, "</div>");
  g_dlg = kind;
  html(E_DLG, o->p);
  free(o->p);
  show(E_BACK, 1);
  e = focus ? by_id(focus) : -1;
  luna_focus_element(e);
  if (e >= 0) luna_input_select_all(e);
  redraw();
}
static void info(const char *title, const char *msg) {
  Buf o = {0};
  const char *s, *e;
  dlg_head(&o, title);
  for (s = msg; *s; s = *e ? e + 1 : e) {
    char t[700];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div>");
  }
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
/* a small box for one value, in its place on the screen */
enum { A_DIM, A_OFFSET, A_CORNER, A_FNAME, A_BNAME, A_DENSITY, A_SIDES, A_DTEXT };
static int g_act, g_acti;
static void pop_close(void) {
  if (!g_popon) return;
  g_popon = 0;
  show(E_POP, 0);
  luna_focus_element(-1);
  redraw();
}
static void pop_open(double x, double y, int act, const char *label, const char *v) {
  Buf o = {0};
  char t[96];
  int e;
  x = CLAMP(x, g_view.x + 4, g_view.x + g_view.w - 190), y = CLAMP(y, g_view.y + 4, g_view.y + g_view.h - 40);
  buf_fmt(&o, "<div class=\"pl\">%s</div><input class=\"pi\" type=\"text\" id=\"pv\" value=\"", label);
  hesc(&o, v);
  buf_str(&o, "\">");
  html(E_POP, o.p);
  free(o.p);
  snprintf(t, sizeof t, "left:%.0fpx;top:%.0fpx", x, y);
  luna_dom_set_attr(g_el[E_POP], "style", t);
  luna_dom_restyle(g_el[E_POP]);
  show(E_POP, 1);
  luna_set_position(g_el[E_POP], (float)x, (float)y);
  g_popon = 1;
  g_act = act;
  e = by_id("pv");
  luna_focus_element(e);
  luna_input_select_all(e);
  redraw();
}

/* ── features ──────────────────────────────────────────────────────── */
static void rebuild(void) {
  doc_rebuild(D);
  g_gen++;
  touch();
}
static int ex_on(const Feat *f, int i) {                     /* does this field matter with these options? */
  if (f->kind == F_EXTRUDE) return i == 0 ? f->opt[1] != 3 : i == 1 ? f->opt[1] == 2 : 1;
  if (f->kind == F_THREAD) return f->opt[i] == 1;
  if (f->kind == F_JOINT) return i < 4 || f->opt[1];
  if (f->kind == F_HOLE) return i == 1 ? f->opt[1] == 1 : i == 2 ? f->opt[0] > 0 : i == 3 ? f->opt[0] == 1 : i == 4 ? f->opt[0] == 2 : 1;
  return 1;
}
static int opt_on(const Feat *f, int i) {
  return !(f->kind == F_HOLE && i == 2) || f->opt[1] == 1;
}
static int slot_count(const Feat *f, int s) {
  int i, n = 0;
  for (i = 0; i < f->nref; i++) n += f->slot[i] == s;
  return n;
}
static int slot_must(const Feat *f, int s) {                 /* has to be filled in */
  int k = f->kind;
  if (k >= F_BOX && k <= F_TORUS) return 0;
  if (k == F_SHELL || k == F_MESH) return 0;
  if (k == F_MOVE || k == F_PLANE) return s == 0;
  if (k == F_LPAT) return s < 2;
  return feat_info[k].slot[s].key && strcmp(feat_info[k].slot[s].key, "bodies") && (s == 0 || k == F_JOINT || k == F_REVOLVE || k == F_SWEEP || k == F_COMBINE || k == F_MIRROR || k == F_CPAT || k == F_SPLIT) && !(s == 2) && !(k == F_EXTRUDE && s);
}
static void next_slot(const Feat *f) {
  int s;
  for (s = 0; s < 3; s++) if (feat_info[f->kind].slot[s].key && slot_must(f, s) && !slot_count(f, s)) {
      g_slot = s;
      return;
    }
}
static void side_html(void);
static void feat_begin(uint32_t id, int fresh) {
  Feat *f = feat(id);
  int i = doc_find(D, id);
  g_ed = id;
  g_ednew = fresh;
  g_slot = 0;
  if (!fresh) {
    g_mark = D->marker;
    D->marker = i + 1;
  }
  else g_mark = D->marker;
  g_nsel = 0;
  g_hovon = 0;
  g_wait = 0;
  next_slot(f);
  rebuild();
  side_html();
  show(E_SIDE, 1);
}
static void sketch_end(void);
static void feat_new(int kind) {
  Feat *f;
  int i, k, had;
  uint32_t only;
  if (g_ed) run("e-no");
  if (g_sk) sketch_end();
  had = doc_state(D)->n > 0;
  only = doc_state(D)->n == 1 ? doc_state(D)->b[0].id : 0;
  f = doc_add(D, kind);
  if (feat_info[kind].opt[0].key && !strcmp(feat_info[kind].opt[0].key, "op") && strstr(feat_info[kind].opt[0].words, "new|join") && had && kind != F_SHEET) f->opt[0] = OP_JOIN;
  if (kind == F_EXTRUDE && had) f->opt[0] = OP_JOIN;
  if (D->unit) for (i = 0; i < NEX; i++) if (feat_info[kind].ex[i].key && feat_info[kind].ex[i].dim == 1) snprintf(f->ex[i], sizeof f->ex[i], "%s mm", feat_info[kind].ex[i].def);
  for (k = 0; k < 3; k++) for (i = 0; i < g_nsel; i++) {     /* what is selected already */
      const Ref *r = &g_sel[i];
      if (r->kind == R_NONE || !feat_info[kind].slot[k].key || !(feat_info[kind].slot[k].kinds & 1 << r->kind)) continue;
      if (r->kind == R_FEAT && r->f1 == f->id) continue;
      if (slot_count(f, k) && !feat_info[kind].slot[k].many) continue;
      if (kind == F_COMBINE && (k ? !i : i)) continue;
      feat_ref(f, k, *r);
      g_sel[i].kind = R_NONE;
    }
  if (feat_info[kind].slot[0].kinds & BIT(REGION) && !slot_count(f, 0)) {      /* or the sketch that was made last */
    i = (int)(f - D->f) - 1;
    if (i >= 0 && D->f[i].sk && !D->f[i].hide) feat_ref(f, 0, mk_ref(R_FEAT, D->f[i].id));
  }
  if (feat_info[kind].slot[0].kinds & BIT(BODY) && !(feat_info[kind].slot[0].kinds & ~(BIT(BODY) | BIT(FEAT))) && !slot_count(f, 0) && only && kind != F_COMBINE) feat_ref(f, 0, mk_ref(R_BODY, only));
  feat_begin(f->id, 1);
}
static void feat_end(void) {
  g_ed = 0;
  g_dirty_at = 0;
  g_hovon = 0;
  show(E_SIDE, 0);
  luna_focus_element(-1);
  g_gen++;
  touch();
}
static void feat_ok(void) {
  Feat *f = feat(g_ed);
  int i, later;
  if (!f) return;
  rebuild();
  f = feat(g_ed);
  if (*f->err) {
    toast(f->err);
    side_html();
    return;
  }
  if (g_ednew) for (i = 0; i < f->nref; i++) {               /* a sketch has done its work */
      Feat *k = f->ref[i].kind == R_REGION || f->ref[i].kind == R_FEAT ? feat(f->ref[i].f1) : NULL;
      if (k && (k->kind == F_SKETCH || k->kind == F_PLANE)) k->hide = 1;
    }
  D->marker = MIN(g_mark, D->nf);
  later = doc_find(D, g_ed);
  feat_end();
  rebuild();
  commit();
  for (i = later + 1; i < D->marker; i++) if (*D->f[i].err) {
      toast(_("Some later steps could not be rebuilt. See the red marks on the timeline"));
      break;
    }
}
static void feat_cancel(void) {
  feat_end();
  doc_undo(D, 0);
  rebuild();
}
static void feat_edit(uint32_t id);
static void changed(double wait) {                           /* the preview follows a moment later */
  if (!g_dirty_at) g_dirty_at = g_now + wait;
  redraw();
}
static void set_ex(int k, const char *v) {
  Feat *f = feat(g_ed);
  char id[16];
  int e;
  if (!f) return;
  snprintf(f->ex[k], sizeof f->ex[k], "%s", v);
  doc_touch(D, doc_find(D, g_ed));
  snprintf(id, sizeof id, "i-%d", k);
  if ((e = by_id(id)) >= 0) luna_set_value(e, v);
  changed(0);
}
static void ref_name(const Ref *r, char *o, size_t cap) {
  const Feat *f = feat(r->f1);
  const char *n = r->kind == R_XY ? _("XY plane") : r->kind == R_XZ ? _("XZ plane") : r->kind == R_YZ ? _("YZ plane") : r->kind == R_X ? _("X axis") : r->kind == R_Y ? _("Y axis") : r->kind == R_Z ? _("Z axis") : r->kind == R_BODY ? doc_look(D, r->body)->name : r->kind == R_FACE ? _("Face") : r->kind == R_EDGE ? _("Edge") : r->kind == R_LINE ? _("Line") : f ? f->name : "?";
  snprintf(o, cap, r->kind == R_REGION ? _("Region of %s") : "%s", n);
}
static void side_html(void) {                                /* the dialog of a feature */
  Feat *f = feat(g_ed);
  const FeatInfo *I;
  Buf o = {0};
  int i, k, first = -1;
  if (!f) return;
  I = &feat_info[f->kind];
  buf_fmt(&o, "<div class=\"st\"><span class=\"ic\">%s</span><span class=\"ml\">", ic(I->icon));
  hesc(&o, I->name);
  buf_fmt(&o, "</span><div class=\"tb\" id=\"e-no\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div><div id=\"sbody\" style=\"max-height:%.0fpx\">", ic(0xf00d), fmax(luna_window_width < 760 ? g_view.h * .5 - 90 : g_view.h - 120, 90));
  for (i = 0; i < 3; i++) if (I->slot[i].key) {
      int n = slot_count(f, i);
      char t[200] = "", u[120];
      for (k = 0; k < f->nref; k++) if (f->slot[k] == i && n == 1) ref_name(&f->ref[k], t, sizeof t);
      if (n > 1) {
        int same = 1, first_ = -1;
        for (k = 0; k < f->nref; k++) if (f->slot[k] == i) {
            if (first_ < 0) first_ = k;
            else if (f->ref[k].kind != f->ref[first_].kind) same = 0;
          }
        ref_name(&f->ref[first_], u, sizeof u);
        snprintf(t, sizeof t, _("%s%s%d items"), same && (f->ref[first_].kind == R_EDGE || f->ref[first_].kind == R_FACE) ? u : "", same && (f->ref[first_].kind == R_EDGE || f->ref[first_].kind == R_FACE) ? " " : "", n);
      }
      if (!n) snprintf(t, sizeof t, "%s", i == g_slot ? _("Choose on the screen") : strstr(I->slot[i].key, "target") || !strcmp(I->slot[i].key, "bodies") ? _("All") : I->slot[i].kinds & BIT(XY) && !slot_must(f, i) ? _("XY plane") : _("None"));
      buf_fmt(&o, "<div class=\"fl\">%s</div><div class=\"slot%s\" id=\"sl-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">", I->slot[i].label, i == g_slot ? " on" : "", i, ic(0xf245));
      hesc(&o, t);
      buf_str(&o, "</span>");
      if (n) buf_fmt(&o, "<div class=\"tb x\" id=\"sc-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", i, ic(0xf00d));
      buf_str(&o, "</div>");
    }
  for (i = 0; i < NEX; i++) if (I->ex[i].key && ex_on(f, i)) {
      if (first < 0) first = i;
      if (I->ex[i].dim == 3) buf_fmt(&o, "<div class=\"fl\">%s</div><div class=\"fr\" style=\"margin-top:0\"><input class=\"fi\" type=\"text\" id=\"i-%d\" value=\"", I->ex[i].label, i);
      else buf_fmt(&o, "<div class=\"fr\"><div class=\"fk\">%s</div><input class=\"fi\" type=\"text\" id=\"i-%d\" value=\"", I->ex[i].label, i);
      hesc(&o, f->ex[i]);
      if (I->ex[i].dim == 3) buf_str(&o, "\"></div>");
      else buf_fmt(&o, "\"><div class=\"fv\" id=\"x-%d\"></div></div>", i);
    }
  for (i = 0; i < NOPT; i++) if (I->opt[i].key && opt_on(f, i)) {
      const char *p = I->opt[i].items;
      buf_fmt(&o, "<div class=\"fl\">%s</div><div class=\"segs\">", I->opt[i].label);
      for (k = 0; *p; k++) {
        size_t n = strcspn(p, "|");
        buf_fmt(&o, "<div class=\"sg%s\" id=\"o-%d-%d\" onclick=\"cmd\">%.*s</div>", f->opt[i] == k ? " on" : "", i, k, (int)n, p);
        p += n + (p[n] == '|');
      }
      buf_str(&o, "</div>");
    }
  buf_str(&o, "<div id=\"serr\"></div></div><div class=\"sr\"><div class=\"btn\" id=\"e-no2\" onclick=\"cmd\">Cancel</div><div class=\"btn pri\" id=\"e-ok\" onclick=\"cmd\">OK</div></div>");
  html(E_SIDE, o.p);
  free(o.p);
  if (first >= 0 && !MOBILE && I->ex[first].dim != 3 && f->kind != F_JOINT) {                               /* typing starts in the first value */
    char id[16];
    int e;
    snprintf(id, sizeof id, "i-%d", first);
    e = by_id(id);
    luna_focus_element(e);
    luna_input_select_all(e);
  }
  touch();
}
static void side_sync(void) {                                /* values and errors next to the fields; what was typed goes into the feature */
  Feat *f = feat(g_ed);
  int i, e;
  char id[16], t[200];
  static char lerr[200];
  if (!f) return;
  for (i = 0; i < NEX; i++) {
    const char *v;
    snprintf(id, sizeof id, "i-%d", i);
    if ((e = by_id(id)) < 0) continue;
    v = luna_get_value(e);
    if (v && strcmp(v, f->ex[i])) {
      snprintf(f->ex[i], sizeof f->ex[i], "%.63s", v);
      doc_touch(D, doc_find(D, g_ed));
      changed(.12);
    }
  }
  if (!(g_ui & 1)) return;
  for (i = 0; i < NEX; i++) if (feat_info[f->kind].ex[i].key && ex_on(f, i)) {
      double v;
      char err[100];
      int dim = f->kind == F_JOINT && i >= 4 ? f->opt[1] == 2 ? 1 : 2 : feat_info[f->kind].ex[i].dim;
      if (dim == 3) continue;
      snprintf(id, sizeof id, "x-%d", i);
      if ((e = by_id(id)) < 0) continue;
      if (!doc_eval(D, f->ex[i], dim == 1, &v, err, sizeof err)) snprintf(t, sizeof t, "?");
      else if (dim == 1) snprintf(t, sizeof t, "%s %s", nf(in_unit(v)), D->unit ? "in" : "mm");
      else snprintf(t, sizeof t, "%s%s", nf(v), dim == 2 ? "°" : "");
      luna_set_text(e, t);
    }
  if ((e = by_id("serr")) >= 0) luna_set_text(e, f->err);
  snprintf(lerr, sizeof lerr, "%s", f->err);
}

/* ── the sketch ────────────────────────────────────────────────────── */
typedef struct { V2 p; int pt, on, mid, org, hor, ver; } Snap;   /* what the pointer catches: a point, a curve, its middle, the origin, a level or upright line */
static struct { int tool, con, n, ti, cur; V2 p[SPL_MAX]; Snap s[SPL_MAX]; char t[2][48]; int first; } K;
static int *g_pk, g_npk;                                     /* picked: points >= 0, curves ~i, constraints from CONS on */
#define CONS 1000000
static Snap g_sn;
static double g_mx, g_my;
static int g_sides = 6, g_hot = NONE;
static struct { int c; Box b; } g_lbl[400];                  /* numbers and marks on the screen */
static int g_nlbl;
static V2 sp(const Sketch *s, int i) {
  return v2(s->p[i].x, s->p[i].y);
}
static V2 to_scr(V2 u) {
  V2 s = { -1e4, -1e4 };
  Feat *f = feat(g_sk);
  if (f) proj(fr_pt(&f->fr, u.x, u.y), &s, NULL);
  return s;
}
static V2 to_sk(double x, double y) {
  V2 u = { 0, 0 };
  Feat *f = feat(g_sk);
  if (f) ray_plane(x, y, &f->fr, &u, NULL);
  return u;
}
static int solve(int drag, double x, double y) {
  Sketch *s = S();
  char err[100];
  int i, ok;
  for (i = 0; i < s->nc; i++) if (!s->c[i].dead && IS_DIM(s->c[i].kind)) doc_eval(D, s->c[i].ex, s->c[i].kind != C_ANGLE, &s->c[i].v, err, sizeof err);
  ok = sk_solve(s, drag, x, y);
  g_gen++;
  doc_touch(D, doc_find(D, g_sk));
  return ok;
}
static void sk_done(void) {                                  /* a change is complete */
  solve(-1, 0, 0);
  commit();
}
static int con_try(int kind, int a, int b, int c, const char *ex, int guess) {     /* a constraint that cannot hold (or a guess that adds nothing) goes away again */
  Feat *f = feat(g_sk);
  Sketch *s = f->sk, *was;
  SCon t = {0};
  int dof, i;
  t.kind = kind, t.a = a, t.b = b, t.c = c;
  if (!sk_con_ok(s, &t)) return -1;
  solve(-1, 0, 0);
  dof = s->dof;
  was = sk_copy(s);
  i = sk_con(s, kind, a, b, c, ex);
  if (!solve(-1, 0, 0) || s->bad || (guess && s->dof == dof)) {
    sk_free(f->sk);
    f->sk = was;
    solve(-1, 0, 0);
    return -1;
  }
  sk_free(was);
  return i;
}
static double ent_dist(const Sketch *s, int e, V2 p, V2 *foot) {
  V2 *q;
  int n = sk_curve(s, e, &q, 0), k;
  double best = 1e300, t;
  for (k = 0; k + (n > 1) < n; k++) {
    V2 a = q[k], b = q[MIN(k + 1, n - 1)];
    double d = seg_dist(p, a, b, &t);
    if (d < best) {
      best = d;
      if (foot) *foot = v2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
    }
  }
  free(q);
  return best;
}
static int near_pt(V2 u, double tol, int skip) {
  const Sketch *s = S();
  int i, best = -1;
  for (i = 0; i < s->np; i++) if (!s->p[i].dead && i != skip) {
      double d = hypot(s->p[i].x - u.x, s->p[i].y - u.y);
      if (d < tol) tol = d, best = i;
    }
  return best;
}
static int near_ent(V2 u, double tol) {
  const Sketch *s = S();
  int i, best = -1;
  for (i = 0; i < s->ne; i++) if (!s->e[i].dead) {
      double d;
      if (s->e[i].kind == E_TEXT) {                          /* anywhere on the letters */
        V2 p = sp(s, s->e[i].p[0]);
        double w = s->e[i].r * .62 * (double)strlen(s->e[i].text ? s->e[i].text : "");
        d = u.x > p.x && u.x < p.x + w && u.y > p.y - s->e[i].r * .2 && u.y < p.y + s->e[i].r ? 0 : 1e9;
      }
      else d = ent_dist(s, i, u, NULL);
      if (d < tol) tol = d, best = i;
    }
  return best;
}
static Snap snap_at(double x, double y) {
  Snap n = { to_sk(x, y), -1, -1, -1, 0, 0, 0 };
  const Sketch *s = S();
  double tol = wpp() * (MOBILE ? 14 : 8), g = grid_step();
  int e;
  if ((n.pt = near_pt(n.p, tol, -1)) >= 0) {
    n.p = sp(s, n.pt);
    return n;
  }
  if (hypot(n.p.x, n.p.y) < tol) {
    n.p = v2(0, 0);
    n.org = 1;
    return n;
  }
  if ((e = near_ent(n.p, tol)) >= 0 && s->e[e].kind <= E_ARC) {
    if (s->e[e].kind == E_LINE) {
      V2 a = sp(s, s->e[e].p[0]), b = sp(s, s->e[e].p[1]), m = v2((a.x + b.x) / 2, (a.y + b.y) / 2);
      if (hypot(m.x - n.p.x, m.y - n.p.y) < tol) {
        n.mid = e;
        n.p = m;
        return n;
      }
    }
    n.on = e;
    ent_dist(s, e, n.p, &n.p);
    return n;
  }
  if (g_snap && !(g_mods & LUNA_MOD_CONTROL)) n.p = v2(round(n.p.x / g) * g, round(n.p.y / g) * g);
  if (K.n && (K.tool == K_LINE || K.tool == K_SLOT)) {       /* level or upright to the last point */
    V2 q = K.p[K.n - 1];
    if (fabs(n.p.y - q.y) < tol * .8 && fabs(n.p.x - q.x) > tol) n.p.y = q.y, n.hor = 1;
    else if (fabs(n.p.x - q.x) < tol * .8 && fabs(n.p.y - q.y) > tol) n.p.x = q.x, n.ver = 1;
  }
  return n;
}
static int put_pt(const Snap *n) {                           /* the point for a click, tied to what it caught */
  Sketch *s = S();
  int p;
  if (n->pt >= 0 && !s->p[n->pt].dead) return n->pt;
  p = sk_pt(s, n->p.x, n->p.y);
  if (n->org) s->p[p].fix = 1;
  if (n->mid >= 0) con_try(C_MID, p, ~n->mid, NONE, NULL, 1);
  else if (n->on >= 0) con_try(C_ON, p, ~n->on, NONE, NULL, 1);
  return p;
}
static int fields(const char **a, const char **b) {          /* values that can be typed while drawing */
  *a = *b = "";
  if (!K.n) return 0;
  switch (K.tool) {
  case K_LINE: *a = _("Length"), *b = _("Angle"); return 2;
  case K_RECT:
  case K_CRECT: *a = _("Width"), *b = _("Height"); return 2;
  case K_CIRCLE:
  case K_POLY: *a = _("Diameter"); return 1;
  case K_SLOT: *a = K.n == 1 ? _("Length") : _("Width"); return 1;
  }
  return 0;
}
static int typed(int i, double *v) {
  char err[100];
  return *K.t[i] && doc_eval(D, K.t[i], !(K.tool == K_LINE && i), v, err, sizeof err);
}
static V2 tool_pos(V2 u) {                                   /* the pointer, bent to what was typed */
  V2 a = K.p[MAX(K.n - 1, 0)], b = K.p[0];
  double dx = u.x - a.x, dy = u.y - a.y, l = hypot(dx, dy), v;
  if (!K.n) return u;
  if (K.tool == K_RECT || K.tool == K_CRECT) {
    double k = K.tool == K_CRECT ? 2 : 1;
    if (typed(0, &v)) u.x = b.x + (u.x < b.x ? -1 : 1) * v / k;
    if (typed(1, &v)) u.y = b.y + (u.y < b.y ? -1 : 1) * v / k;
    return u;
  }
  if (l < 1e-9) dx = 1, dy = 0, l = 1;
  dx /= l, dy /= l;
  if (K.tool == K_LINE && typed(1, &v)) {
    dx = cos(v * DEG), dy = sin(v * DEG);
    if (fabs(dx) < 1e-9) dx = 0;
    if (fabs(dy) < 1e-9) dy = 0;
    if (!*K.t[0]) l = fmax((u.x - a.x) * dx + (u.y - a.y) * dy, 0);
    u = v2(a.x + dx * l, a.y + dy * l);
  }
  if ((K.tool == K_LINE || (K.tool == K_SLOT && K.n == 1)) && typed(0, &v)) u = v2(a.x + dx * v, a.y + dy * v);
  if ((K.tool == K_CIRCLE || K.tool == K_POLY) && typed(0, &v)) u = v2(a.x + dx * v / 2, a.y + dy * v / 2);
  return u;
}
static void tool_reset(void) {
  Sketch *s = S();
  int i, j, used = 0;
  if (s && K.tool == K_LINE && K.n == 1 && K.cur >= 0 && K.cur < s->np && !s->p[K.cur].dead) {      /* a first click that led to nothing */
    for (i = 0; i < s->ne; i++) for (j = 0; !s->e[i].dead && j < s->e[i].n; j++) used |= s->e[i].p[j] == K.cur;
    if (!used) sk_del_pt(s, K.cur);
  }
  K.n = K.ti = 0;
  *K.t[0] = *K.t[1] = 0;
  redraw();
}
static void pk_clear(void) {
  g_npk = 0;
  touch();
}
static int pk_find(int r) {
  int i;
  for (i = 0; i < g_npk; i++) if (g_pk[i] == r) return i;
  return -1;
}
static void pk_toggle(int r) {
  int i = pk_find(r);
  if (i >= 0) memmove(g_pk + i, g_pk + i + 1, sizeof(int) * (size_t)(--g_npk - i));
  else {
    g_pk = xrealloc(g_pk, sizeof(int) * (size_t)(g_npk + 1));
    g_pk[g_npk++] = r;
  }
  touch();
}
static void bar_html(void);
static void tool_set(int t) {
  tool_reset();
  K.tool = t;
  g_ui |= 2;
  if (t != K_SEL && t != K_CON) pk_clear();
  touch();
}
static int new_ent(int kind, int n, const int *p, double r) {
  return ~sk_ent(S(), kind, n, p, r);
}
static void dim_add(int kind, int a, int b, const char *ex, double tx, double ty) {
  int i = con_try(kind, a, b, NONE, ex, 0);
  if (i >= 0) S()->c[i].tx = tx, S()->c[i].ty = ty;
}
static double off_px(double n) {
  return wpp() * n;
}
static int same_pt(V2 a, V2 b) {
  return hypot(a.x - b.x, a.y - b.y) < 1e-6;
}
static void arc_put(int c, int a, int b, V2 through) {       /* an arc from a to b, on the side of a point */
  const Sketch *s = S();
  V2 o = sp(s, c), p = sp(s, a), q = sp(s, b);
  double t0 = atan2(p.y - o.y, p.x - o.x), t1 = atan2(q.y - o.y, q.x - o.x), t = atan2(through.y - o.y, through.x - o.x);
  int k[3];
  while (t1 <= t0) t1 += 2 * M_PI;
  while (t <= t0) t += 2 * M_PI;
  k[0] = c, k[1] = t < t1 ? a : b, k[2] = t < t1 ? b : a;
  new_ent(E_ARC, 3, k, 0);
}
static int centre3(V2 a, V2 b, V2 c, V2 *o) {
  double d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y)), A = a.x * a.x + a.y * a.y, B = b.x * b.x + b.y * b.y, E = c.x * c.x + c.y * c.y;
  if (fabs(d) < 1e-9) return 0;
  *o = v2((A * (b.y - c.y) + B * (c.y - a.y) + E * (a.y - b.y)) / d, (A * (c.x - b.x) + B * (a.x - c.x) + E * (b.x - a.x)) / d);
  return 1;
}
static void spline_end(void) {
  int q[SPL_MAX], i, n = 0;
  if (K.n >= 2) {
    for (i = 0; i < K.n; i++) {
      int p = put_pt(&K.s[i]);
      if (!n || q[n - 1] != p) q[n++] = p;
    }
    if (n >= 2) {
      new_ent(E_SPLINE, n, q, 0);
      sk_done();
    }
  }
  tool_reset();
}
static void project_edge(double x, double y) {               /* an edge of a solid becomes fixed geometry here */
  Feat *f = feat(g_sk);
  Ref r;
  int i, k, q[SPL_MAX], n = 0;
  const State *s = doc_state(D);
  const Edge *e;
  Mesh *m;
  if (!pick(x, y, BIT(EDGE), s, D->marker, &r, NULL) || (i = body_index(s, &r)) < 0) {
    toast(_("Click the edges to project"));
    return;
  }
  m = s->b[i].m;
  if ((k = ref_edge(m, &r)) < 0) return;
  e = &mesh_topo(m)->e[k];
#define FP(P) (q[n++] = sk_pt(f->sk, fr_uv(&f->fr, P).x, fr_uv(&f->fr, P).y), f->sk->p[q[n - 1]].fix = 1)
  if (e->circle && fabs(vdot(e->ax, f->fr.z)) > 1 - 1e-6) {
    FP(e->c);
    if (e->closed || e->v[0] == e->v[e->n - 1]) {
      char t[40];
      int c = new_ent(E_CIRCLE, 1, q, e->r);
      snprintf(t, sizeof t, "%.9g mm", e->r * 2);
      dim_add(C_DIAM, c, NONE, t, fr_uv(&f->fr, e->c).x + e->r, fr_uv(&f->fr, e->c).y + e->r);
    }
    else {
      FP(m->v[e->v[0]]);
      FP(m->v[e->v[e->n - 1]]);
      arc_put(q[0], q[1], q[2], fr_uv(&f->fr, m->v[e->v[e->n / 2]]));
    }
  }
  else if (e->n == 2) {
    FP(m->v[e->v[0]]);
    FP(m->v[e->v[1]]);
    if (same_pt(sp(f->sk, q[0]), sp(f->sk, q[1]))) sk_del_pt(f->sk, q[1]);
    else new_ent(E_LINE, 2, q, 0);
  }
  else {
    int c = MIN(e->n, 16), j;
    for (j = 0; j < c; j++) FP(m->v[e->v[j * (e->n - 1) / (c - 1)]]);
    new_ent(E_SPLINE, n, q, 0);
  }
  sk_done();
}
static int dim_kind(const Sketch *s, int *a, int *b, V2 at) {/* the dimension that fits what was picked and where the number goes */
  int la = ISE(*a) && s->e[~*a].kind == E_LINE, lb = ISE(*b) && s->e[~*b].kind == E_LINE;
  if (*b == NONE) {
    V2 p, q;
    if (!ISE(*a)) return -1;
    if (s->e[~*a].kind == E_CIRCLE) return C_DIAM;
    if (s->e[~*a].kind == E_ARC) return C_RADIUS;
    if (!la) return -1;
    p = sp(s, s->e[~*a].p[0]), q = sp(s, s->e[~*a].p[1]);
    if (fabs(p.x - q.x) < 1e-6 || fabs(p.y - q.y) < 1e-6) return C_DIST;
    if (at.x > fmin(p.x, q.x) && at.x < fmax(p.x, q.x) && (at.y > fmax(p.y, q.y) || at.y < fmin(p.y, q.y))) return C_HDIST;
    if (at.y > fmin(p.y, q.y) && at.y < fmax(p.y, q.y) && (at.x > fmax(p.x, q.x) || at.x < fmin(p.x, q.x))) return C_VDIST;
    return C_DIST;
  }
  if (ISE(*a) && !la) *a = s->e[~*a].p[0];                   /* a round one stands for its centre */
  if (ISE(*b) && !lb) *b = s->e[~*b].p[0];
  if (la && lb) {
    V2 p = sp(s, s->e[~*a].p[0]), q = sp(s, s->e[~*a].p[1]), u = sp(s, s->e[~*b].p[0]), w = sp(s, s->e[~*b].p[1]);
    double c = (q.x - p.x) * (w.y - u.y) - (q.y - p.y) * (w.x - u.x);
    return fabs(c) < 1e-4 * hypot(q.x - p.x, q.y - p.y) * hypot(w.x - u.x, w.y - u.y) ? C_LDIST : C_ANGLE;
  }
  if (la) {
    int t = *a;
    *a = *b, *b = t;
    return C_LDIST;
  }
  if (lb) return C_LDIST;
  {
    V2 p = sp(s, *a), q = sp(s, *b);
    if (fabs(p.x - q.x) < 1e-6 || fabs(p.y - q.y) < 1e-6) return C_DIST;
    if (at.x > fmin(p.x, q.x) && at.x < fmax(p.x, q.x)) return C_HDIST;
    if (at.y > fmin(p.y, q.y) && at.y < fmax(p.y, q.y)) return C_VDIST;
  }
  return C_DIST;
}
static void dim_edit(int c) {
  SCon *q = &S()->c[c];
  V2 p = to_scr(v2(q->tx, q->ty));
  g_acti = c;
  pop_open(p.x - 60, p.y - 16, A_DIM, q->kind == C_ANGLE ? _("Angle") : q->kind == C_DIAM ? _("Diameter") : q->kind == C_RADIUS ? _("Radius") : _("Dimension"), q->ex);
}
static void dim_place(V2 at) {
  Sketch *s = S();
  int a = g_npk ? g_pk[0] : NONE, b = g_npk > 1 ? g_pk[1] : NONE, k, c;
  char t[60];
  double v;
  if (a == NONE || (k = dim_kind(s, &a, &b, at)) < 0) return;
  v = sk_measure(s, k, a, b);
  snprintf(t, sizeof t, "%.10g", k == C_ANGLE ? round(v * 1e4) / 1e4 : round(in_unit(v) * 1e4) / 1e4);
  c = con_try(k, a, b, NONE, t, 1);
  pk_clear();
  if (c < 0) {
    toast(_("Other constraints already determine this dimension"));
    return;
  }
  s = S();
  s->c[c].tx = at.x, s->c[c].ty = at.y;
  sk_done();
  dim_edit(c);
}
static const signed char con_need[C_DIST] = { 2, 1, 1, 2, 2, 2, 2, 2, 2, 2, 3, 1, 2 };
static int con_apply(void) {                                 /* with what is picked, in any order that fits */
  static const int o[6][3] = { {0,1,2}, {1,0,2}, {0,2,1}, {2,0,1}, {1,2,0}, {2,1,0} };
  int i, k = K.con, need = con_need[k], fit = 0;
  SCon t = {0};
  if ((k == C_HORIZ || k == C_VERT) && g_npk == 2 && g_pk[0] >= 0) need = 2;
  if ((k == C_HORIZ || k == C_VERT) && g_npk == 1 && g_pk[0] >= 0) return 0;
  if (g_npk < need) return 0;
  for (i = 0; i < 6; i++) {
    int q[3] = { NONE, NONE, NONE }, j;
    for (j = 0; j < need; j++) if (o[i][j] < need) q[j] = g_pk[o[i][j]];
      else break;
    if (j < need) continue;
    t.kind = k, t.a = q[0], t.b = q[1], t.c = q[2];
    if (!sk_con_ok(S(), &t)) continue;
    fit = 1;
    if (con_try(k, q[0], q[1], q[2], NULL, 1) >= 0) {
      pk_clear();
      sk_done();
      return 1;
    }
  }
  toast(fit ? _("Already determined, or it contradicts other constraints") : _("These cannot be combined with this constraint"));
  pk_clear();
  return 0;
}
static void sketch_begin(uint32_t id, int fresh) {
  Feat *f = feat(id);
  g_sk = id;
  g_sknew = fresh;
  if (!fresh) {
    g_mark = D->marker;
    D->marker = doc_find(D, id) + 1;
  }
  else g_mark = D->marker;
  f->hide = 0;
  g_wait = 0;
  g_nsel = g_npk = 0;
  g_hovon = 0;
  rebuild();
  f = feat(id);
  {
    Cam c = cam_look(f->fr.z, f->fr.y);
    c.t = vadd(f->fr.o, vsub(C.t, vmad(f->fr.o, f->fr.z, vdot(vsub(C.t, f->fr.o), f->fr.z))));
    if (f->sk->ne || doc_state(D)->n) c = cam_fit(c);
    cam_go(c);
  }
  K.n = 0;
  K.tool = fresh ? K_LINE : K_SEL;
  tool_reset();
  g_sn = snap_at(-1e4, -1e4);
  g_hot = NONE;
  bar_html();
}
static void sketch_new(Ref plane) {
  Feat *f;
  Frame q;
  char e[160];
  uint32_t id;
  if (!ref_plane(D, D->marker, &plane, &q)) {
    toast(_("Choose a flat face"));
    return;
  }
  f = doc_add(D, F_SKETCH);
  id = f->id;
  feat_ref(f, 0, plane);
  doc_rebuild(D);
  f = feat(id);
  if (*f->err) {
    snprintf(e, sizeof e, "%s", f->err);
    doc_undo(D, 0);
    rebuild();
    toast(e);
    return;
  }
  sketch_begin(id, 1);
  commit();
}
static void sketch_end(void) {
  Feat *f = feat(g_sk);
  uint32_t id = g_sk;
  int i, n = 0;
  pop_close();
  if (K.tool == K_SPLINE) spline_end();
  tool_reset();
  g_sk = 0;
  if (f) {
    for (i = 0; i < f->sk->ne; i++) n += !f->sk->e[i].dead;
    D->marker = MIN(g_mark, D->nf);
    doc_touch(D, doc_find(D, id));
    if (!n && g_sknew) doc_del(D, doc_find(D, id));
    rebuild();
    commit();
    g_nsel = 0;
    if (n && g_sknew) sel_toggle(mk_ref(R_FEAT, id));
  }
  if (*g_shot || g_sknew) {
    Cam c = cam_fit(cam_look(v3(1, -1.35, .95), v3(0, 0, 1)));
    c.h *= 1.6;                                              /* room for what comes next */
    cam_go(c);
  }
  bar_html();
  touch();
}
static void tool_click(double x, double y, int dbl) {
  Sketch *s = S();
  Snap n = snap_at(x, y);
  V2 u = tool_pos(n.p), a;
  int q[8], e[8], i, pt, id;
  double v;
  if (!same_pt(u, n.p)) n = (Snap) { u, -1, -1, -1, 0, n.hor && !*K.t[1], n.ver && !*K.t[1] };
  if (K.tool == K_LINE && *K.t[1]) n.hor = fabs(u.y - K.p[MAX(K.n - 1, 0)].y) < 1e-9, n.ver = fabs(u.x - K.p[MAX(K.n - 1, 0)].x) < 1e-9;
  if (K.n && K.tool != K_ARC3 && K.tool != K_SLOT && same_pt(u, K.p[K.n - 1])) {
    if (dbl && K.tool == K_SPLINE) spline_end();
    else if (dbl) tool_reset();
    return;
  }
  switch (K.tool) {
  case K_TRIM:
    if ((i = near_ent(to_sk(x, y), off_px(10))) >= 0 && sk_trim(s, i, to_sk(x, y))) sk_done();
    return;
  case K_FILLET:
    if ((i = near_pt(to_sk(x, y), off_px(12), -1)) >= 0) {
      g_acti = i;
      pop_open(x + 12, y - 16, A_CORNER, _("Radius"), D->unit ? "0.2" : "5");
    }
    return;
  case K_OFFSET:
    if ((i = near_ent(to_sk(x, y), off_px(10))) >= 0) {
      V2 f;
      ent_dist(s, i, to_sk(x, y), &f);
      g_acti = i;
      pop_open(x + 12, y - 16, A_OFFSET, _("Distance (negative = other side)"), D->unit ? "0.2" : "5");
    }
    return;
  case K_PROJECT: project_edge(x, y); return;
  case K_POINT:
    if (n.pt < 0) {
      pt = put_pt(&n);
      new_ent(E_POINT, 1, &pt, 0);
      sk_done();
    }
    return;
  case K_TEXT: {
    Buf o = {0};
    K.p[0] = u;
    dlg_head(&o, _("Text"));
    dlg_in(&o, _("Text"), "d-a", "bCad");
    dlg_in(&o, _("Height"), "d-b", D->unit ? "0.4" : "10");
    g_target = 0;
    dlg_open(DL_TEXT, &o, "OK", NULL, "d-a");
    return;
  }
  }
  K.p[K.n] = u;
  K.s[K.n] = n;
  if (++K.n == 1) {
    if (K.tool == K_LINE) K.first = -1, K.cur = put_pt(&n), K.first = K.cur;
    redraw();
    return;
  }
  a = K.p[0];
  switch (K.tool) {
  case K_LINE:
    pt = put_pt(&n);
    if (pt == K.cur) {
      K.n = 1;
      return;
    }
    q[0] = K.cur, q[1] = pt;
    id = new_ent(E_LINE, 2, q, 0);
    if (n.hor) con_try(C_HORIZ, id, NONE, NONE, NULL, 1);
    if (n.ver) con_try(C_VERT, id, NONE, NONE, NULL, 1);
    if (*K.t[0]) {
      double dx = u.x - K.p[0].x, dy = u.y - K.p[0].y, l = fmax(hypot(dx, dy), 1e-9);
      dim_add(C_DIST, id, NONE, K.t[0], (u.x + K.p[0].x) / 2 - dy / l * off_px(24), (u.y + K.p[0].y) / 2 + dx / l * off_px(24));
    }
    sk_done();
    i = pt == K.first || (n.pt >= 0 && K.first != K.cur) || dbl;
    tool_reset();
    if (!i) {                                                /* go on from here */
      K.n = 1;
      K.cur = pt;
      K.p[0] = sp(S(), pt);
    }
    return;
  case K_RECT:
  case K_CRECT: {
    V2 b = u, lo;
    int c = -1;
    if (fabs(a.x - b.x) < 1e-6 || fabs(a.y - b.y) < 1e-6) {
      K.n = 1;
      return;
    }
    if (K.tool == K_CRECT) {
      c = put_pt(&K.s[0]);
      a = v2(2 * a.x - b.x, 2 * a.y - b.y);
      q[0] = sk_pt(s, a.x, a.y);
    }
    else q[0] = put_pt(&K.s[0]);
    s = S();
    q[1] = sk_pt(s, b.x, a.y), q[2] = put_pt(&n), s = S(), q[3] = sk_pt(s, a.x, b.y);
    for (i = 0; i < 4; i++) {
      int w[2];
      w[0] = q[i], w[1] = q[(i + 1) % 4];
      e[i] = new_ent(E_LINE, 2, w, 0);
    }
    for (i = 0; i < 4; i++) con_try(i & 1 ? C_VERT : C_HORIZ, e[i], NONE, NONE, NULL, 1);
    if (c >= 0) {
      int w[2];
      w[0] = q[0], w[1] = q[2];
      i = new_ent(E_LINE, 2, w, 0);
      S()->e[~i].cons = 1;
      con_try(C_MID, c, i, NONE, NULL, 1);
    }
    lo = v2(fmin(a.x, b.x), fmin(a.y, b.y));
    if (*K.t[0]) dim_add(C_DIST, e[0], NONE, K.t[0], (a.x + b.x) / 2, lo.y - off_px(24));
    if (*K.t[1]) dim_add(C_DIST, e[3], NONE, K.t[1], lo.x - off_px(30), (a.y + b.y) / 2);
    break;
  }
  case K_CIRCLE:
    q[0] = put_pt(&K.s[0]);
    v = hypot(u.x - a.x, u.y - a.y);
    id = new_ent(E_CIRCLE, 1, q, v);
    if (*K.t[0]) dim_add(C_DIAM, id, NONE, K.t[0], a.x + v * .9 + off_px(20), a.y + v * .9 + off_px(14));
    else if (n.pt >= 0) con_try(C_ON, n.pt, id, NONE, NULL, 1);
    break;
  case K_POLY: {
    int w[24], c = MIN(g_sides, 24), g;
    q[0] = put_pt(&K.s[0]);
    v = hypot(u.x - a.x, u.y - a.y);
    id = new_ent(E_CIRCLE, 1, q, v);
    S()->e[~id].cons = 1;
    for (i = 0; i < c; i++) {
      double t = atan2(u.y - a.y, u.x - a.x) + 2 * M_PI * i / c;
      w[i] = sk_pt(S(), a.x + v * cos(t), a.y + v * sin(t));
    }
    for (i = 0, g = 0; i < c; i++) {
      int m = 0;
      q[1] = w[i], q[2] = w[(i + 1) % c];
      m = new_ent(E_LINE, 2, q + 1, 0);
      sk_con(S(), C_ON, w[i], id, NONE, NULL);
      if (i) sk_con(S(), C_EQUAL, g, m, NONE, NULL);
      else g = m;
    }
    if (*K.t[0]) dim_add(C_DIAM, id, NONE, K.t[0], a.x + v * .9 + off_px(20), a.y + v * .9 + off_px(14));
    break;
  }
  case K_ARCC:
    if (K.n < 3) return;
    q[0] = put_pt(&K.s[0]), q[1] = put_pt(&K.s[1]);
    v = hypot(K.p[1].x - a.x, K.p[1].y - a.y) / fmax(hypot(u.x - a.x, u.y - a.y), 1e-9);
    q[2] = sk_pt(S(), a.x + (u.x - a.x) * v, a.y + (u.y - a.y) * v);
    new_ent(E_ARC, 3, q, 0);
    break;
  case K_ARC3: {
    V2 c;
    if (K.n < 3) return;
    if (!centre3(K.p[0], K.p[1], K.p[2], &c)) {
      K.n = 2;
      return;
    }
    q[1] = put_pt(&K.s[0]), q[2] = put_pt(&K.s[1]), q[0] = sk_pt(S(), c.x, c.y);
    arc_put(q[0], q[1], q[2], K.p[2]);
    break;
  }
  case K_SPLINE:
    if (dbl || K.n == SPL_MAX || (n.pt >= 0 && n.pt == K.s[0].pt)) spline_end();
    return;
  case K_SLOT: {
    double w, dx, dy, l;
    V2 b = K.p[1];
    if (K.n < 3) {
      *K.t[0] = 0;
      return;
    }
    dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy);
    if (l < 1e-6) {
      tool_reset();
      return;
    }
    dx /= l, dy /= l;
    w = fabs((to_sk(x, y).x - a.x) * -dy + (to_sk(x, y).y - a.y) * dx);
    if (typed(0, &v)) w = v / 2;
    if (w < 1e-6) {
      K.n = 2;
      return;
    }
    q[0] = put_pt(&K.s[0]), q[1] = put_pt(&K.s[1]);
    i = new_ent(E_LINE, 2, q, 0);
    S()->e[~i].cons = 1;
    for (i = 0; i < 4; i++) q[2 + i] = sk_pt(S(), (i & 1 ? b.x : a.x) + (i < 2 ? -dy : dy) * w, (i & 1 ? b.y : a.y) + (i < 2 ? dx : -dx) * w);
    e[4] = q[2], e[5] = q[3], e[0] = new_ent(E_LINE, 2, e + 4, 0);
    e[4] = q[4], e[5] = q[5], e[1] = new_ent(E_LINE, 2, e + 4, 0);
    e[4] = q[0], e[5] = q[2], e[6] = q[4], e[2] = new_ent(E_ARC, 3, e + 4, 0);
    e[4] = q[1], e[5] = q[5], e[6] = q[3], e[3] = new_ent(E_ARC, 3, e + 4, 0);
    for (i = 0; i < 4; i++) con_try(C_TANG, e[i & 1], e[2 + i / 2], NONE, NULL, 1);
    con_try(C_EQUAL, e[2], e[3], NONE, NULL, 1);
    if (*K.t[0]) {
      char t[60];
      snprintf(t, sizeof t, "(%.40s) / 2", K.t[0]);
      dim_add(C_RADIUS, e[3], NONE, t, b.x + dx * w + off_px(26), b.y + dy * w + off_px(16));
    }
    break;
  }
  default: return;
  }
  sk_done();
  tool_reset();
}
static int label_at(double x, double y) {
  int i;
  for (i = g_nlbl - 1; i >= 0; i--) if (inside(g_lbl[i].b, x, y)) return g_lbl[i].c;
  return -1;
}
static int sk_hit(double x, double y) {                      /* point, curve or mark under the pointer */
  int c = label_at(x, y), i;
  V2 u = to_sk(x, y);
  if (c >= 0 && IS_DIM(S()->c[c].kind)) return CONS + c;
  if ((i = near_pt(u, off_px(MOBILE ? 14 : 8), -1)) >= 0) return i;
  if ((i = near_ent(u, off_px(MOBILE ? 14 : 8))) >= 0 && (c < 0 || K.tool != K_SEL)) return ~i;
  return c >= 0 && K.tool == K_SEL ? CONS + c : NONE;
}
static void sk_delete(void) {
  Sketch *s = S();
  int i;
  for (i = 0; i < g_npk; i++) if (g_pk[i] >= CONS) s->c[g_pk[i] - CONS].dead = 1;
    else if (ISE(g_pk[i])) {
      if (!s->e[~g_pk[i]].dead) sk_del_ent(s, ~g_pk[i]);
    }
    else if (!s->p[g_pk[i]].dead) sk_del_pt(s, g_pk[i]);
  if (g_npk) sk_done();
  pk_clear();
}

/* drawing of the sketch being edited */
static void label(double x, double y, const char *t, uint32_t c, int con, int on) {
  double w = text_w(t) + 12;
  rect(x - w / 2, y - 10, w, 20, on ? ACCENT : 0x20242B, on ? 1 : .92f);
  text2(x, y, t, on ? 0x15181D : c, 1);
  if (con >= 0 && g_nlbl < COUNT(g_lbl)) {
    g_lbl[g_nlbl].c = con;
    g_lbl[g_nlbl++].b = (Box) { (float)(x - w / 2), (float)y - 10, (float)w, 20 };
  }
}
static void arrow(V2 a, V2 b, uint32_t c) {                  /* with the tip at b */
  double dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy);
  if (l < 1e-6) return;
  dx /= l, dy /= l;
  tri2(b, v2(b.x - dx * 9 - dy * 3, b.y - dy * 9 + dx * 3), v2(b.x - dx * 9 + dy * 3, b.y - dy * 9 - dx * 3), c, 1);
}
static void draw_dim(const Sketch *s, int i) {
  const SCon *c = &s->c[i];
  V2 p, q, a, b, d, m = v2(c->tx, c->ty), P, Q, A, B, T;
  char t[90];
  int on = pk_find(CONS + i) >= 0 || g_hot == CONS + i;
  uint32_t col = c->bad ? BADC : on ? ACCENT : 0x9FB4CF;
  double l, k;
  if (c->kind == C_ANGLE) snprintf(t, sizeof t, "%s°", nf(c->v));
  else snprintf(t, sizeof t, "%s%s", c->kind == C_DIAM ? "φ" : c->kind == C_RADIUS ? "R" : "", nf(in_unit(c->v)));
  if (!isdigit((unsigned char)*c->ex) || c->ex[strspn(c->ex, "0123456789. mcin")]) snprintf(t + strlen(t), sizeof t - strlen(t), " (fx)");
  T = to_scr(m);
  if (c->kind == C_RADIUS || c->kind == C_DIAM) {
    const SEnt *e = &s->e[~c->a];
    double r = e->kind == E_CIRCLE ? e->r : hypot(s->p[e->p[1]].x - s->p[e->p[0]].x, s->p[e->p[1]].y - s->p[e->p[0]].y);
    p = sp(s, e->p[0]);
    l = fmax(hypot(m.x - p.x, m.y - p.y), 1e-9);
    d = v2((m.x - p.x) / l, (m.y - p.y) / l);
    a = v2(p.x + d.x * r, p.y + d.y * r);
    A = to_scr(a);
    P = to_scr(c->kind == C_DIAM ? v2(p.x - d.x * r, p.y - d.y * r) : p);
    ln(P, l > r ? T : A, 1, col, 1);
    arrow(l > r ? T : P, A, col);
    if (c->kind == C_DIAM) arrow(A, P, col);
    label(T.x, T.y, t, 0xE8EDF5, i, on);
    return;
  }
  if (c->kind == C_ANGLE) {
    const SEnt *x = &s->e[~c->a], *y = &s->e[~c->b];
    double c0, r, a0, a1;
    int n = 24, j;
    p = sp(s, x->p[0]), q = sp(s, x->p[1]), a = sp(s, y->p[0]), b = sp(s, y->p[1]);
    c0 = (q.x - p.x) * (b.y - a.y) - (q.y - p.y) * (b.x - a.x);
    if (fabs(c0) < 1e-9) return;
    k = ((a.x - p.x) * (b.y - a.y) - (a.y - p.y) * (b.x - a.x)) / c0;
    d = v2(p.x + (q.x - p.x) * k, p.y + (q.y - p.y) * k);
    r = hypot(m.x - d.x, m.y - d.y);
    a0 = atan2((p.y + q.y) / 2 - d.y, (p.x + q.x) / 2 - d.x), a1 = atan2((a.y + b.y) / 2 - d.y, (a.x + b.x) / 2 - d.x);
    while (a1 - a0 > M_PI) a1 -= 2 * M_PI;
    while (a1 - a0 < -M_PI) a1 += 2 * M_PI;
    for (j = 0; j < n; j++) ln(to_scr(v2(d.x + r * cos(a0 + (a1 - a0) * j / n), d.y + r * sin(a0 + (a1 - a0) * j / n))), to_scr(v2(d.x + r * cos(a0 + (a1 - a0) * (j + 1) / n), d.y + r * sin(a0 + (a1 - a0) * (j + 1) / n))), 1, col, 1);
    label(T.x, T.y, t, 0xE8EDF5, i, on);
    return;
  }
  if (c->kind == C_LDIST) {
    p = ISE(c->a) ? sp(s, s->e[~c->a].p[0]) : sp(s, c->a);
    a = sp(s, s->e[~c->b].p[0]), b = sp(s, s->e[~c->b].p[1]);
    l = fmax(hypot(b.x - a.x, b.y - a.y), 1e-9);
    d = v2((b.x - a.x) / l, (b.y - a.y) / l);
    k = (p.x - a.x) * d.x + (p.y - a.y) * d.y;
    q = v2(a.x + d.x * k, a.y + d.y * k);
  }
  else {
    p = sp(s, ISE(c->a) ? s->e[~c->a].p[0] : c->a), q = sp(s, ISE(c->a) ? s->e[~c->a].p[1] : c->b);
    if (c->kind == C_HDIST) d = v2(0, 1);
    else if (c->kind == C_VDIST) d = v2(1, 0);
    else {
      l = fmax(hypot(q.x - p.x, q.y - p.y), 1e-9);
      d = v2(-(q.y - p.y) / l, (q.x - p.x) / l);
    }
  }
  k = (m.x - p.x) * d.x + (m.y - p.y) * d.y, a = v2(p.x + d.x * k, p.y + d.y * k);
  k = (m.x - q.x) * d.x + (m.y - q.y) * d.y, b = v2(q.x + d.x * k, q.y + d.y * k);
  P = to_scr(p), Q = to_scr(q), A = to_scr(a), B = to_scr(b);
  ln(P, A, 1, col, .55f), ln(Q, B, 1, col, .55f), ln(A, B, 1, col, 1);
  l = hypot(B.x - A.x, B.y - A.y);
  if (l > 0 && ((T.x - A.x) * (B.x - A.x) + (T.y - A.y) * (B.y - A.y)) / l / l > 1) ln(B, T, 1, col, 1);
  else if (l > 0 && (T.x - A.x) * (B.x - A.x) + (T.y - A.y) * (B.y - A.y) < 0) ln(A, T, 1, col, 1);
  if (l > 24) arrow(A, B, col), arrow(B, A, col);
  label(T.x, T.y, t, 0xE8EDF5, i, on);
}
static void draw_ent(const Sketch *s, int i, double w, uint32_t c) {
  V2 *p;
  int n = sk_curve(s, i, &p, 0), k;
  if (s->e[i].kind == E_TEXT) {
    Region *r;
    Sketch *one = sk_new();
    int q = sk_pt(one, s->p[s->e[i].p[0]].x, s->p[s->e[i].p[0]].y), m, a, b;
    sk_ent(one, E_TEXT, 1, &q, s->e[i].r);
    one->e[0].text = xalloc(strlen(s->e[i].text ? s->e[i].text : "") + 1);
    strcpy(one->e[0].text, s->e[i].text ? s->e[i].text : "");
    m = sk_regions(one, &r);
    for (k = 0; k < m; k++) for (a = 0; a < r[k].n; a++) for (b = 0; b < r[k].l[a].n; b++) ln(to_scr(r[k].l[a].p[b]), to_scr(r[k].l[a].p[(b + 1) % r[k].l[a].n]), w, c, 1);
    regions_free(r, m);
    sk_free(one);
  }
  for (k = 0; k + 1 < n; k++) (s->e[i].cons && s->e[i].kind == E_LINE ? dash : ln)(to_scr(p[k]), to_scr(p[k + 1]), w, c, s->e[i].cons ? .8f : 1);
  free(p);
}
static void draw_tool(const Sketch *s) {                     /* what the next click would make */
  V2 u, a = K.p[0], q[5];
  int i, n;
  const char *la, *lb;
  uint32_t c = ACCENT;
  if (K.tool == K_SEL || K.tool == K_CON) return;
  if (K.tool >= K_TRIM) {
    if (g_hot != NONE && ISE(g_hot) && K.tool != K_DIM && K.tool != K_PROJECT) draw_ent(s, ~g_hot, 3, K.tool == K_TRIM ? BADC : c);
    return;
  }
  u = tool_pos(g_sn.p);
  if (g_sn.pt >= 0 || g_sn.org || g_sn.mid >= 0 || g_sn.on >= 0) ring2(to_scr(g_sn.p), 6, 1.5, 0x7CE38B, 1);
  if (g_sn.mid >= 0) text2(to_scr(g_sn.p).x + 16, to_scr(g_sn.p).y - 12, _("Midpoint"), 0x7CE38B, 0);
  if (K.n) {
    if (K.tool == K_LINE || (K.tool == K_SLOT && K.n == 1) || (K.tool >= K_ARC3 && K.tool <= K_ARCC && K.n == 1)) {
      ln(to_scr(a), to_scr(u), 2, c, 1);
      if (g_sn.hor || g_sn.ver) text2((to_scr(a).x + to_scr(u).x) / 2, (to_scr(a).y + to_scr(u).y) / 2 - 14, g_sn.hor ? _("Make horizontal") : _("Make vertical"), 0x7CE38B, 1);
    }
    else if (K.tool == K_RECT || K.tool == K_CRECT) {
      V2 b = K.tool == K_CRECT ? v2(2 * a.x - u.x, 2 * a.y - u.y) : a;
      q[0] = q[4] = b, q[1] = v2(u.x, b.y), q[2] = u, q[3] = v2(b.x, u.y);
      for (i = 0; i < 4; i++) ln(to_scr(q[i]), to_scr(q[i + 1]), 2, c, 1);
    }
    else if (K.tool == K_CIRCLE || K.tool == K_POLY) {
      double r = hypot(u.x - a.x, u.y - a.y), t0 = K.tool == K_POLY ? atan2(u.y - a.y, u.x - a.x) : 0;
      n = K.tool == K_POLY ? g_sides : 64;
      for (i = 0; i < n; i++) ln(to_scr(v2(a.x + r * cos(t0 + 2 * M_PI * i / n), a.y + r * sin(t0 + 2 * M_PI * i / n))), to_scr(v2(a.x + r * cos(t0 + 2 * M_PI * (i + 1) / n), a.y + r * sin(t0 + 2 * M_PI * (i + 1) / n))), 2, c, 1);
    }
    else {                                                   /* the real thing, on a copy */
      Sketch *t = sk_new();
      int k[SPL_MAX + 1];
      V2 o;
      for (i = 0; i < K.n; i++) k[i] = sk_pt(t, K.p[i].x, K.p[i].y);
      if (K.tool == K_SPLINE) {
        if (K.n < SPL_MAX) k[i++] = sk_pt(t, u.x, u.y + 1e-7);
        sk_ent(t, E_SPLINE, i, k, 0);
      }
      else if (K.tool == K_ARCC) {
        double r = hypot(K.p[1].x - a.x, K.p[1].y - a.y) / fmax(hypot(u.x - a.x, u.y - a.y), 1e-9);
        k[2] = sk_pt(t, a.x + (u.x - a.x) * r, a.y + (u.y - a.y) * r);
        sk_ent(t, E_ARC, 3, k, 0);
      }
      else if (K.tool == K_ARC3 && centre3(K.p[0], K.p[1], u, &o)) {
        double t0 = atan2(K.p[0].y - o.y, K.p[0].x - o.x), t1 = atan2(K.p[1].y - o.y, K.p[1].x - o.x), m = atan2(u.y - o.y, u.x - o.x);
        while (t1 <= t0) t1 += 2 * M_PI;
        while (m <= t0) m += 2 * M_PI;
        k[2] = sk_pt(t, o.x, o.y);
        i = k[0], k[3] = k[1], k[0] = k[2], k[1] = m < t1 ? i : k[3], k[2] = m < t1 ? k[3] : i;
        sk_ent(t, E_ARC, 3, k, 0);
      }
      else if (K.tool == K_SLOT) {
        V2 b = K.p[1];
        double dx = b.x - a.x, dy = b.y - a.y, l = fmax(hypot(dx, dy), 1e-9), w, v;
        dx /= l, dy /= l;
        w = fabs((g_sn.p.x - a.x) * -dy + (g_sn.p.y - a.y) * dx);
        if (typed(0, &v)) w = v / 2;
        for (i = 0; i < 32; i++) {
          double t0 = atan2(dy, dx) - M_PI / 2 + M_PI * i / 16., t1 = t0 + M_PI / 16;
          V2 e = i < 16 ? b : a;
          ln(to_scr(v2(e.x + w * cos(t0), e.y + w * sin(t0))), to_scr(v2(e.x + w * cos(t1), e.y + w * sin(t1))), 2, c, 1);
        }
        for (i = -1; i < 2; i += 2) ln(to_scr(v2(a.x - dy * w * i, a.y + dx * w * i)), to_scr(v2(b.x - dy * w * i, b.y + dx * w * i)), 2, c, 1);
      }
      for (i = 0; i < t->ne; i++) draw_ent(t, i, 2, c);
      sk_free(t);
    }
    for (i = 0; i < K.n; i++) disc(to_scr(K.p[i]), 3.5, c, 1);
  }
  n = fields(&la, &lb);
  for (i = 0; i < n; i++) {                                  /* values next to the pointer */
    char t[120];
    double v = hypot(u.x - K.p[K.n - 1].x, u.y - K.p[K.n - 1].y), x = g_mx + 74 + i * 104, y = g_my + 30;
    if (K.tool == K_RECT || K.tool == K_CRECT) v = fabs(i ? u.y - a.y : u.x - a.x) * (K.tool == K_CRECT ? 2 : 1);
    if (K.tool == K_CIRCLE || K.tool == K_POLY) v *= 2;
    if (K.tool == K_SLOT && K.n == 2) {
      double dx = K.p[1].x - a.x, dy = K.p[1].y - a.y;
      v = 2 * fabs((g_sn.p.x - a.x) * -dy + (g_sn.p.y - a.y) * dx) / fmax(hypot(dx, dy), 1e-9);
    }
    if (K.tool == K_LINE && i) v = atan2(u.y - a.y, u.x - a.x) / DEG;
    snprintf(t, sizeof t, "%s %s%s", i ? lb : la, *K.t[i] ? K.t[i] : nf(K.tool == K_LINE && i ? v : in_unit(v)), *K.t[i] && i == K.ti ? "|" : "");
    rect(x - 50, y - 12, 100, 24, i == K.ti ? ACCENT : 0x4B5361, 1);
    rect(x - 49, y - 11, 98, 22, 0x20242B, 1);
    text2(x, y, t, *K.t[i] ? ACCENT : 0xE8EDF5, 1);
  }
}
static void draw_sketch(void) {
  const Sketch *s = S();
  static const char *const mark[C_DIST] = { "", "H", "V", "∥", "⊥", "T", "=", "◎", "≡", "M", "↔", "■", "○" };
  int i, k, *cnt = xalloc(sizeof(int) * (size_t)(s->ne + s->np + 1));
  Areas *a = areas(feat(g_sk));
  g_nlbl = 0;
  for (i = 0; i < a->n; i++) {
    int n = 0, (*t)[3], *l = xalloc(sizeof(int) * (size_t)a->r[i].n);
    V2 *p;
    for (k = 0; k < a->r[i].n; k++) n += l[k] = a->r[i].l[k].n;
    p = xalloc(sizeof *p * (size_t)(n + 1));
    for (k = n = 0; k < a->r[i].n; k++) {
      memcpy(p + n, a->r[i].l[k].p, sizeof *p * (size_t)l[k]);
      n += l[k];
    }
    n = triangulate(p, l, a->r[i].n, &t);
    for (k = 0; k < n; k++) tri2(to_scr(p[t[k][0]]), to_scr(p[t[k][1]]), to_scr(p[t[k][2]]), FREEC, .13f);
    free(t);
    free(p);
    free(l);
  }
  for (i = 0; i < s->ne; i++) if (!s->e[i].dead) {
      int on = pk_find(~i) >= 0, hot = g_hot == ~i, bad = 0;
      for (k = 0; k < s->nc; k++) if (!s->c[k].dead && s->c[k].bad && (s->c[k].a == ~i || s->c[k].b == ~i)) bad = 1;
      draw_ent(s, i, on || hot ? 3 : 2, bad ? BADC : on ? ACCENT : hot ? HOVER : s->e[i].cons ? 0xC79A55 : s->free_e && s->free_e[i] ? FREEC : DONEC);
    }
  for (i = 0; i < s->np; i++) if (!s->p[i].dead) {
      int on = pk_find(i) >= 0, hot = g_hot == i;
      disc(to_scr(sp(s, i)), on || hot ? 5 : 3, on ? ACCENT : hot ? HOVER : s->free_p && s->free_p[i] ? FREEC : DONEC, 1);
    }
  disc(to_scr(v2(0, 0)), 3, 0xFFFFFF, .8f);
  for (i = 0; i < s->nc; i++) if (!s->c[i].dead) {
      const SCon *c = &s->c[i];
      if (IS_DIM(c->kind)) draw_dim(s, i);
      else for (k = 0; k < 2; k++) {                         /* small marks beside the curves */
          int r = k ? c->b : c->a, on = pk_find(CONS + i) >= 0 || g_hot == CONS + i, at;
          V2 p, d = { 0, 0 };
          if (r == NONE || !*mark[c->kind] || (k && (c->kind == C_ON || c->kind == C_MID))) continue;
          if (ISE(r)) {
            const SEnt *e = &s->e[~r];
            V2 x = sp(s, e->p[0]), y = e->kind == E_LINE ? sp(s, e->p[1]) : x;
            if (e->kind == E_CIRCLE) x = y = v2(x.x, x.y + e->r);
            if (e->kind == E_ARC) x = y = sp(s, e->p[1]);
            x = to_scr(x), y = to_scr(y);
            p = v2((x.x + y.x) / 2, (x.y + y.y) / 2);
            if (e->kind == E_LINE) {
              double l = fmax(hypot(y.x - x.x, y.y - x.y), 1);
              d = v2((y.x - x.x) / l, (y.y - x.y) / l);
              p.x += -d.y * 14, p.y += d.x * 14;
            }
            else d = v2(1, 0), p.y -= 14;
            at = cnt[~r]++;
          }
          else {
            p = to_scr(sp(s, r)), d = v2(1, 0), p.x += 12, p.y -= 12;
            at = cnt[s->ne + r]++;
          }
          label(p.x + d.x * at * 24, p.y + d.y * at * 24, mark[c->kind], c->bad ? BADC : 0x8FE3A0, i, on);
        }
    }
  free(cnt);
  draw_tool(s);
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_IMPORT, FK_PART, FK_PARTUP, FK_SAVE, FK_EXPORT, FK_PSAVE };
static const char *const fk_cmd[] = { "open", "import", "part", "partup", "saveas", "export", "psave" }, *const fk_name[] = { "Open", "Import", "Insert part", "Update part", "Save as", "Export", "Save part to a file" };
static int g_fk;
static uint32_t g_exbody;
static void set_doc(Doc *d) {
  if (g_sk || g_ed) {
    g_sk = g_ed = 0;
    show(E_SIDE, 0);
  }
  if (W.on) draw_end();
  doc_free(D);
  D = d;
  g_play = 0;
  g_nsel = g_npk = g_hovon = g_wait = 0;
  g_sec = -1;
  g_fit = 1;
  g_ui = 3;
  g_gen++;
  bar_html();
  redraw();
}
static void open_file(const char *path) {
  char err[300] = "";
  Doc *d = doc_open(path, err, sizeof err);
  if (!d) {
    info(_("Cannot open"), err);
    return;
  }
  set_doc(d);
  if (*err) toast(err);
}
static void import_file(const char *path) {
  char err[300] = "";
  uint32_t id = 0;
  if (same_ext(path, "bcad")) {
    open_file(path);
    return;
  }
  if (g_ed) feat_cancel();
  if (!doc_import(D, path, g_sk ? doc_find(D, g_sk) : -1, err, sizeof err)) {
    if (!g_sk) doc_undo(D, 0);
    info(_("Cannot import"), err);
  }
  else if (*err) {                                           /* read, with a remark */
    toast(err);
    *err = 0;
  }
  if (*err) id = 0;
  else if (!g_sk && D->f[D->marker - 1].sk) id = D->f[D->marker - 1].id;
  rebuild();
  if (!*err) commit();
  if (id) sel_toggle(mk_ref(R_FEAT, id));
  cam_go(cam_fit(C));
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int kind), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = (kind == 1 ? "" : ".bcad,") + '.step,.stp,.fcstd,.FCStd,.brep,.brp,.stl,.3mf,.obj,.glb,.gltf,.fbx,.dae,.3ds,.blend,.ply,.off,.dxf';
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", fk_cmd[g_fk], p);
  post(c);
}
#else
static void web_download(const char *p) {
  (void)p;
}
#endif
static int g_exdraw;
static int save_to(const char *path) {
  char err[300], p[1100];
  int m = D->marker, ok;
  if (g_sk) sketch_end(), m = D->marker;
  snprintf(p, sizeof p, *path_ext(path) ? "%s" : "%s.bcad", path);
  ok = doc_save(D, p, err, sizeof err);
  D->marker = m;
  if (!ok) {
    info(_("Cannot save"), err);
    return 0;
  }
  web_download(p);
  toast(_("Saved"));
  touch();
  return 1;
}
static void export_to(const char *path) {
  char err[300];
  int ok;
  export_drawing = g_exdraw;
  ok = doc_export(D, path, g_exbody, err, sizeof err);
  export_drawing = 0;
  if (!ok) info(_("Cannot export"), err);
  else {
    web_download(path);
    toast(*err ? err : _("Exported"));
  }
}
#ifndef _WIN32
static char g_dir[1024], g_files[500][256];
static int g_nfiles;
static int openable(const char *p) {
  static const char *const x[] = { "bcad", "step", "stp", "fcstd", "brep", "brp", "stl", "3mf", "obj", "glb", "gltf", "fbx", "dae", "3ds", "blend", "ply", "off", "dxf" };
  int i;
  for (i = 0; i < COUNT(x); i++) if (same_ext(p, x[i])) return 1;
  return 0;
}
static void files_dialog(const char *name) {                 /* our own file browser, where the system has none for us */
  Buf o = {0};
  struct stat st;
  DIR *d;
  struct dirent *e;
  int i;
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
    if (dir || openable(p)) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  dlg_head(&o, fk_name[g_fk]);
  buf_str(&o, "<div class=\"dl\" translate=\"no\">");
  hesc(&o, g_dir);
  buf_fmt(&o, "</div><div class=\"list\"><div class=\"mi\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">Up one folder</span></div>", ic(0xf062));
  for (i = 0; i < g_nfiles; i++) {
    buf_fmt(&o, "<div class=\"mi\" id=\"f-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\" translate=\"no\">", i, ic(g_files[i][strlen(g_files[i]) - 1] == '/' ? 0xf07b : 0xf15b));
    hesc(&o, g_files[i]);
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  if (g_fk >= FK_SAVE) dlg_in(&o, _("File name"), "d-a", name);
  dlg_open(DL_FILES, &o, g_fk >= FK_SAVE ? _("Save") : NULL, NULL, g_fk >= FK_SAVE ? "d-a" : NULL);
}
#endif
static void picked(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", fk_cmd[g_fk], p);
  post(c);
}
static void ask_file(int kind, const char *ext) {
  char name[400];
  char *dot;
  int out = kind >= FK_SAVE;
  g_fk = kind;
  snprintf(name, sizeof name, "%.300s", *D->path ? base_name(D->path) : _("Untitled"));
  if ((dot = strrchr(name, '.')) && dot != name) *dot = 0;
  if (out) {
    strcat(name, ".");
    strcat(name, ext);
  }
#if MAC
  if (!getenv("BC_FILES")) {
    NSSavePanel *p = out ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = out ? @[ [NSString stringWithUTF8String:ext] ] : @[ @"bcad", @"step", @"stp", @"fcstd", @"brep", @"brp", @"stl", @"3mf", @"obj", @"glb", @"gltf", @"fbx", @"dae", @"3ds", @"blend", @"ply", @"off", @"dxf" ];
#pragma clang diagnostic pop
    if (out) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
    if ([p runModal] == NSModalResponseOK && p.URL) picked(p.URL.fileSystemRepresentation);
    return;
  }
#endif
#ifdef _WIN32
  {
    wchar_t f[1024], we[8];
    char u[3100];
    OPENFILENAMEW o;
    int ok;
    memset(&o, 0, sizeof o);
    f[0] = 0;
    if (out) MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
    MultiByteToWideChar(CP_UTF8, 0, ext, -1, we, 8);
    o.lStructSize = sizeof o;
    o.lpstrFile = f;
    o.nMaxFile = 1024;
    o.lpstrDefExt = out ? we : NULL;
    o.Flags = OFN_NOCHANGEDIR | (out ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    o.lpstrFilter = out ? L"All files\0*.*\0" : L"bCad, STEP, FreeCAD, 3D, DXF\0*.bcad;*.step;*.stp;*.fcstd;*.brep;*.brp;*.stl;*.3mf;*.obj;*.glb;*.gltf;*.fbx;*.dae;*.3ds;*.blend;*.ply;*.off;*.dxf\0All files\0*.*\0";
    ok = out ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
    if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
  }
#elif defined(__EMSCRIPTEN__)
  if (out) {
    char p[500];
    snprintf(p, sizeof p, "/%s", name);
    picked(p);
  }
  else web_open(kind);
#else
  files_dialog(name);
#endif
}
static int guard(const char *then) {                         /* 1 = go ahead, 0 = asked first */
  Buf o = {0};
  if (!doc_changed(D)) return 1;
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_head(&o, _("Save changes?"));
  buf_fmt(&o, "<div class=\"dm\">%s", _("If you do not save, your changes to “"));
  hesc(&o, *D->path ? base_name(D->path) : _("Untitled"));
  buf_fmt(&o, "%s</div>", _("” are lost."));
  dlg_open(DL_SAVE, &o, _("Save"), _("Don't save"), NULL);
  return 0;
}

/* ── larger dialogs ────────────────────────────────────────────────── */
static const struct { const char *ext, *label; int draw; } ex_fmt[] = { { "step", "STEP (other CAD)", 0 }, { "stl", "STL (3D printing)", 0 }, { "3mf", "3MF (3D printing, with colours)", 0 }, { "obj", "OBJ", 0 }, { "glb", "GLB (3D viewing)", 0 }, { "gltf", "glTF", 0 }, { "fbx", "FBX", 0 }, { "dae", "COLLADA (DAE)", 0 }, { "blend", "Blender", 0 }, { "ply", "PLY", 0 }, { "off", "OFF", 0 }, { "png", "PNG image", 0 }, { "dxf", "DXF (sketch)", 0 }, { "pdf", "PDF drawing", 1 }, { "svg", "SVG drawing", 1 }, { "dxf", "DXF drawing", 1 }, { "png", "PNG drawing", 1 } };
#define EX_DRAW 13
static void export_dialog(void) {
  Buf o = {0};
  int i;
  dlg_head(&o, _("Export"));
  buf_str(&o, "<div class=\"segs\">");
  if (W.on && g_seg < EX_DRAW) g_seg = EX_DRAW;
  for (i = W.on ? EX_DRAW : 0; i < COUNT(ex_fmt); i++) buf_fmt(&o, "<div class=\"seg%s\" id=\"s-%d\" onclick=\"cmd\">%s</div>", i == g_seg ? " on" : "", i, ex_fmt[i].label);
  buf_str(&o, "</div><div class=\"dl\">");
  if (g_exbody) {
    buf_str(&o, _("Of: "));
    hesc(&o, doc_look(D, g_exbody)->name);
  }
  else buf_str(&o, _("Of: all visible bodies"));
  buf_str(&o, "</div>");
  dlg_open(DL_EXPORT, &o, _("Export now"), NULL, NULL);
}
static void params_dialog(int more) {
  Buf o = {0};
  int i;
  dlg_head(&o, _("Parameters"));
  buf_str(&o, "<div class=\"dl\">Names can be used in dimension fields, e.g. Width * 2 + 5 mm. Empty the name to delete a parameter</div><div class=\"list pr\" id=\"plist\">");
  for (i = 0; i < D->npar + more; i++) {
    int old = i < D->npar;
    buf_fmt(&o, "<div class=\"cols\"><input class=\"di pn\" type=\"text\" id=\"pn-%d\" value=\"", i);
    if (old) hesc(&o, D->par[i].name);
    buf_fmt(&o, "\"><input class=\"di\" type=\"text\" id=\"pe-%d\" value=\"", i);
    if (old) hesc(&o, D->par[i].ex);
    buf_fmt(&o, "\"><div class=\"pv\">%s</div></div>", !old ? "" : *D->par[i].err ? "?" : nf(D->par[i].dim == 1 ? in_unit(D->par[i].v) : D->par[i].v));
  }
  buf_str(&o, "</div>");
  g_seg = D->npar + more;
  {
    char id[16];
    snprintf(id, sizeof id, "pn-%d", D->npar);
    dlg_open(DL_PARAMS, &o, "OK", NULL, more ? id : NULL);
  }
}
static void params_ok(void) {
  int i, n = g_seg, bad = 0;
  struct { char n[32], e[96]; } *p = xalloc(sizeof *p * (size_t)(n + 1));
  char t[200], err[100];
  double v;
  for (i = 0; i < n; i++) {
    snprintf(t, sizeof t, "pn-%d", i);
    snprintf(p[i].n, sizeof p[i].n, "%.31s", val(t));
    snprintf(t, sizeof t, "pe-%d", i);
    snprintf(p[i].e, sizeof p[i].e, "%.95s", val(t));
  }
  D->npar = 0;
  for (i = 0; i < n; i++) if (*p[i].n && !doc_set_param(D, p[i].n, *p[i].e ? p[i].e : "0")) {
      snprintf(t, sizeof t, _("“%s” cannot be used as a name"), p[i].n);
      bad = 1;
    }
  for (i = 0; i < D->npar && !bad; i++) if (!doc_eval(D, D->par[i].ex, 0, &v, err, sizeof err)) {
      snprintf(t, sizeof t, "%s: %s", D->par[i].name, err);
      bad = 1;
    }
  free(p);
  dlg_close();
  doc_touch(D, 0);
  rebuild();
  if (bad) toast(t);
  if (g_ed) return;
  if (g_sk) solve(-1, 0, 0);
  commit();
  for (i = 0; i < D->marker && !bad; i++) if (*D->f[i].err) {
      snprintf(t, sizeof t, "%.60s: %.120s", D->f[i].name, D->f[i].err);
      toast(t);
      break;
    }
}
static void mass_dialog(void) {
  const State *s = doc_state(D);
  Buf o = {0};
  char t[400];
  int i;
  double sum = 0;
  buf_str(&o, "");
  for (i = 0; i < s->n; i++) {
    Mass m;
    const char *u = D->unit ? "in" : "mm";
    double k = D->unit ? 1 / 25.4 : 1;
    Ref r = mk_ref(R_BODY, s->b[i].id);
    if (hidden(s->b[i].id) || (g_nsel && g_sel[0].kind == R_BODY && sel_find(&r) < 0)) continue;
    m = mesh_mass(s->b[i].m);
    sum += m.vol / 1000 * D->density;
    snprintf(t, sizeof t, _("%s\n   volume %s %s³   surface %s %s²\n"), doc_look(D, s->b[i].id)->name, nf(m.vol * k * k * k), u, nf(m.area * k * k), u);
    buf_str(&o, t);
    snprintf(t, sizeof t, _("   mass %s g (density %s g/cm³)\n   size %s × %s × %s %s\n   centre of mass %s, %s, %s%s\n"), nf(m.vol / 1000 * D->density), nf(D->density), nf((m.hi.x - m.lo.x) * k), nf((m.hi.y - m.lo.y) * k), nf((m.hi.z - m.lo.z) * k), u, nf(m.c.x * k), nf(m.c.y * k), nf(m.c.z * k), m.exact ? "" : _(" (curved faces are approximated)"));
    buf_str(&o, t);
  }
  if (!sum) buf_str(&o, _("There is no body"));
  else buf_fmt(&o, _("Total mass %s g"), nf(sum));
  info(_("Mass and size"), o.p);
  free(o.p);
}
static int found(const char *label, const char *id, const char *q) {
  return !*q || strstr(label, q) || strstr(_(label), q) || strstr(id, q) || (!strncmp(id, "n-", 2) && strstr(feat_info[atoi(id + 2)].id, q));
}
static void search_list(void) {
  static char was[64];
  Buf o = {0};
  int i, n = 0, e = by_id("slist");
  const char *q = val("d-a");
  if (e < 0 || (!(g_ui & 4) && !strcmp(was, q))) return;
  g_ui &= ~4;
  snprintf(was, sizeof was, "%.63s", q);
  buf_str(&o, "");
  for (i = 0; i < COUNT(cmds) && n < 40; i++) if (*cmds[i].id && found(cmds[i].label, cmds[i].id, q)) {
      char k[60];
      if (cmds[i].bar == 'd' ? !W.on : *cmds[i].id == 'u' || (!strcmp(cmds[i].id, "c-draw") && cmds[i].bar)) continue;
      if (cmds[i].bar != 'd' && (cmds[i].bar == 's' || cmds[i].bar == 'q' || !strcmp(cmds[i].id, "c-sketchend")) != (g_sk != 0) && (cmds[i].bar || !strcmp(cmds[i].id, "c-sketchend"))) continue;
      key_text(cmds[i].key, k);
      buf_fmt(&o, "<div class=\"mi%s\" id=\"z-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">%s</span><span class=\"mk\">%s</span></div>", n ? "" : " cur", i, cmds[i].icon > 0xf000 ? ic(cmds[i].icon) : "", cmds[i].label, k);
      if (!n) g_seg = i;
      n++;
    }
  if (!n) {
    buf_str(&o, "<div class=\"dl\">Not found</div>");
    g_seg = -1;
  }
  luna_dom_set_inner_html(e, o.p);
  luna_wire_onclick_handlers();
  free(o.p);
}

/* ── browser and timeline ──────────────────────────────────────────── */
static void row(Buf *o, const char *id, int icon, const char *name, const char *eye, int hid, int on, int err, uint32_t sw) {
  buf_fmt(o, "<div class=\"rw%s%s%s\"><div class=\"rl\" id=\"%s\" onclick=\"cmd\">", on ? " on" : "", hid ? " hid" : "", err ? " err" : "", id);
  if (sw) buf_fmt(o, "<div class=\"sw\" style=\"background:#%06X\"></div>", sw & 0xFFFFFF);
  else buf_fmt(o, "<span class=\"ic\">%s</span>", ic(icon));
  buf_str(o, "<span class=\"ml\" translate=\"no\">");
  hesc(o, name);
  buf_str(o, "</span></div>");
  if (eye) buf_fmt(o, "<div class=\"ey\" id=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", eye, ic(hid ? 0xf070 : 0xf06e));
  buf_str(o, "</div>");
}
static void tree_html(Buf *o) {
  const State *s = doc_state(D);
  char a[32], b[32], t[80];
  int i, k;
  snprintf(t, sizeof t, _("Parameters (%d)"), D->npar);
  row(o, "c-params", 0xf698, t, NULL, 0, 0, 0, 0);
  row(o, "v-origin", 0xf05b, _("Origin planes"), "v-origin2", !g_origin, 0, 0, 0);
  for (k = 0; k < 2; k++) {
    int n = 0;
    for (i = 0; i < D->nf; i++) if (D->f[i].kind == (k ? F_PLANE : F_SKETCH)) {
        Ref r = mk_ref(R_FEAT, D->f[i].id);
        if (!n++) buf_fmt(o, "<div class=\"rh\">%s</div>", k ? _("Work plane") : _("Sketch"));
        snprintf(a, sizeof a, "f-%u", D->f[i].id), snprintf(b, sizeof b, "e-%u", D->f[i].id);
        row(o, a, feat_info[D->f[i].kind].icon, D->f[i].name, b, D->f[i].hide, sel_find(&r) >= 0 || g_sk == D->f[i].id, *D->f[i].err && i < D->marker, 0);
      }
  }
  if (s->n) (buf_fmt(o, "<div class=\"rh\">"), buf_fmt(o, _("Bodies (%d)"), s->n), buf_fmt(o, "</div>"));
  for (i = 0; i < s->n; i++) {
    Ref r = mk_ref(R_BODY, s->b[i].id);
    const Look *l = doc_look(D, s->b[i].id);
    snprintf(a, sizeof a, "b-%u", s->b[i].id), snprintf(b, sizeof b, "h-%u", s->b[i].id);
    row(o, a, 0, l->name, b, l->hide, sel_find(&r) >= 0, 0, l->color | 0x1000000);
  }
}
static void line_html(Buf *o) {
  int i;
  for (i = 0; i <= D->nf; i++) {
    if (i == D->marker) buf_fmt(o, "<div class=\"mkr\" title=\"%s\"></div>", _("Calculated up to here"));
    if (i < D->nf) {
      const Feat *f = &D->f[i];
      Ref r = mk_ref(R_FEAT, f->id);
      buf_fmt(o, "<div class=\"h%s%s%s\" id=\"t-%u\" onclick=\"cmd\" title=\"", f->off || i >= D->marker ? " dim" : "", *f->err && i < D->marker && !f->off ? " err" : "", sel_find(&r) >= 0 || f->id == g_ed || f->id == g_sk ? " on" : "", f->id);
      hesc(o, f->name);
      if (*f->err && i < D->marker) {
        buf_str(o, ": ");
        hesc(o, f->err);
      }
      buf_fmt(o, "\"><span class=\"ic\">%s</span></div>", ic(feat_info[f->kind].icon));
    }
  }
  if (!D->nf) buf_str(o, "<div class=\"tip\">The history of your work appears here. Double-click to edit, right-click for the menu</div>");
}
static void bar_html(void) {
  Buf o = {0};
  int i, k;
  buf_str(&o, "");
  for (k = 0; k < (g_sk ? 2 : 1); k++) for (i = 0; i < COUNT(cmds); i++) {
      char key[60];
      if (cmds[i].bar != (g_sk ? "sq"[k] : W.on ? 'd' : 'm')) continue;
      if (!*cmds[i].id) {
        buf_str(&o, "<div class=\"vs\"></div>");
        continue;
      }
      if (!strcmp(cmds[i].id, "q-0")) buf_str(&o, "<div class=\"qs\">");
      key_text(cmds[i].key, key);
      if (cmds[i].bar == 'q') buf_fmt(&o, "<div class=\"q%s\" id=\"%s\" onclick=\"cmd\" title=\"%s\">%s</div>", K.tool == K_CON && K.con == atoi(cmds[i].id + 2) ? " on" : "", cmds[i].id, _(cmds[i].label), cmds[i].label);
      else {
        int on = (g_sk && !strncmp(cmds[i].id, "k-", 2) && K.tool == atoi(cmds[i].id + 2)) || (W.on && isdigit((unsigned char)cmds[i].id[2]) && W.tool == atoi(cmds[i].id + 2));
        buf_fmt(&o, "<div class=\"bb%s\" id=\"%s\" onclick=\"cmd\" title=\"%s%s%s%s\"><span class=\"ic\">%s</span><span class=\"bl\">%s</span></div>", on ? " on" : "", cmds[i].id, _(cmds[i].label), *key ? " (" : "", key, *key ? ")" : "", ic(cmds[i].icon), cmds[i].label);
      }
    }
  if (g_sk) buf_str(&o, "</div>");
  html(E_BAR, o.p);
  free(o.p);
  if (g_sk || W.on) luna_remove_class(g_el[E_MODE], "off");
  else luna_add_class(g_el[E_MODE], "off");
}
static void sel_info(char *o, size_t cap) {                  /* what is selected, measured */
  const State *s = doc_state(D);
  const char *u = D->unit ? "in" : "mm";
  double len = 0, ar = 0;
  int i, k, b, ne = 0, nf_ = 0;
  *o = 0;
  for (i = 0; i < g_nsel; i++) {
    const Ref *r = &g_sel[i];
    if ((r->kind != R_EDGE && r->kind != R_FACE && r->kind != R_BODY) || (b = body_index(s, r)) < 0) continue;
    if (r->kind == R_EDGE && (k = ref_edge(s->b[b].m, r)) >= 0) {
      const Edge *e = &mesh_topo(s->b[b].m)->e[k];
      double l = e->circle ? e->r * (e->sweep > 0 ? e->sweep : 2 * M_PI * e->closed) : e->len;
      len += l > 0 ? l : e->len;
      ne++;
      if (g_nsel == 1) snprintf(o, cap, e->circle ? _("Edge   length %s %s   diameter %s") : _("Edge   length %s %s"), nf(in_unit(l > 0 ? l : e->len)), u, nf(in_unit(e->r * 2)));
    }
    else if (r->kind == R_FACE && (k = ref_face(s->b[b].m, r)) >= 0) {
      const Face *f = &mesh_topo(s->b[b].m)->f[k];
      const Surf *q = &s->b[b].m->s[f->s];
      ar += f->area;
      nf_++;
      if (g_nsel == 1) snprintf(o, cap, q->kind == SF_CYL ? _("Cylinder   area %s %s²   diameter %s") : q->kind == SF_PLANE ? _("Flat face   area %s %s²") : _("Curved face   area %s %s²"), nf(in_unit(in_unit(f->area))), u, nf(in_unit(q->r * 2)));
    }
    else if (r->kind == R_BODY && g_nsel == 1) {
      Mass m = mesh_mass(s->b[b].m);
      snprintf(o, cap, _("%s   volume %s %s³   mass %s g"), doc_look(D, s->b[b].id)->name, nf(in_unit(in_unit(in_unit(m.vol)))), u, nf(m.vol / 1000 * D->density));
    }
  }
  if (g_nsel == 2 && nf_ == 2) {
    const Surf *a, *c;
    int b0 = body_index(s, &g_sel[0]), b1 = body_index(s, &g_sel[1]), f0 = ref_face(s->b[b0].m, &g_sel[0]), f1 = ref_face(s->b[b1].m, &g_sel[1]);
    a = &s->b[b0].m->s[s->b[b0].m->topo->f[f0].s], c = &s->b[b1].m->s[s->b[b1].m->topo->f[f1].s];
    if (a->kind == SF_PLANE && c->kind == SF_PLANE) {
      V3 n0 = s->b[b0].m->topo->f[f0].n, n1 = s->b[b1].m->topo->f[f1].n;
      if (fabs(vdot(n0, n1)) > 1 - 1e-9) snprintf(o, cap, _("2 faces   distance %s %s"), nf(in_unit(fabs(vdot(vsub(s->b[b0].m->topo->f[f0].c, s->b[b1].m->topo->f[f1].c), n0)))), u);
      else snprintf(o, cap, _("2 faces   angle %s°"), nf(180 - acos(CLAMP(vdot(n0, n1), -1, 1)) / DEG));
    }
    else if (a->kind == SF_CYL && c->kind == SF_CYL && vlen(vcross(a->ax, c->ax)) < 1e-6) snprintf(o, cap, _("2 cylinders   distance of the axes %s %s"), nf(in_unit(vlen(vcross(vsub(c->o, a->o), a->ax)))), u);
  }
  if (!*o && ne + nf_ > 1) snprintf(o, cap, "%s%s%s%s%s", ne ? _("Total length ") : "", ne ? nf(in_unit(len)) : "", ne && nf_ ? "　" : "", nf_ ? _("Total area ") : "", nf_ ? nf(in_unit(in_unit(ar))) : "");
  if (!*o && g_nsel) {
    ref_name(&g_sel[0], o, cap);
    if (g_nsel > 1) snprintf(o, cap, _("%d selected"), g_nsel);
  }
}

/* ── the pointer ───────────────────────────────────────────────────── */
enum { M_NONE, M_PRESS, M_ORBIT, M_PAN, M_HANDLE, M_SKPT, M_SKENT, M_LABEL, M_BOX, M_RIGHT, M_DDIM, M_DVIEW };
static struct { int kind, moved, i, dbl, mods; double x0, y0, x, y, ox, oy; V2 u; GizmoHandle h; } M;
static double g_lastup, g_lx, g_ly;
static int g_touched;                                        /* fingers instead of a mouse: no keyboard unless asked for */
static int g_skmoved;
static void draw_cmd(const char *c);
/* ── the drawing ───────────────────────────────────────────────────── */
#define PX(v) (W.x + (v) * W.k)
#define PY(v) (W.y + (W.s.h - (v)) * W.k)
static V2 on_paper(double x, double y) {
  return v2((x - W.x) / W.k, W.s.h - (y - W.y) / W.k);
}
static int draw_move(double dx, double dy, double f, double x, double y) {
  double k;
  if (!W.on) return 0;
  k = CLAMP(W.k / f, .2, 60);
  W.x = x + (W.x - x) * k / W.k + dx, W.y = y + (W.y - y) * k / W.k + dy;
  W.k = k;
  redraw();
  return 1;
}
static void draw_fit(void) {
  if (W.s.w <= 0) return;
  W.k = fmax(fmin((g_view.w - 28) / W.s.w, (g_view.h - 28) / W.s.h), .2);
  W.x = g_view.x + (g_view.w - W.s.w * W.k) / 2, W.y = g_view.y + (g_view.h - W.s.h * W.k) / 2;
  redraw();
}
static void draw_lay(const Dim *more) {                      /* the dimensions again; one more that follows the pointer */
  sheet_dims(D, &W.s);
  W.nl = W.s.nl, W.nt = W.s.nt;
  if (more) {
    W.s.dim = xrealloc(W.s.dim, sizeof *W.s.dim * (size_t)(W.s.ndim + 1));
    W.s.dim[W.s.ndim++] = *more;
    sheet_dims(D, &W.s);
    W.s.ndim--;
  }
}
static void draw_keep_(void) {
  draw_keep(D, &W.s);
  commit();
}
static void draw_make(void) {
  sheet_free(&W.s);
  W.gen = g_gen, W.stale = 0, W.np = W.hon = 0, W.sel = -1;
  W.rk = 0;
  if (sheet_make(D, 0, &W.s)) W.nl = W.s.nl, W.nt = W.s.nt;
  touch();
}
static void draw_begin(void) {
  const State *s;
  int i, n = 0;
  if (g_ed) feat_ok();
  if (g_ed) return;
  if (g_sk) sketch_end();
  s = doc_state(D);
  for (i = 0; i < s->n; i++) n += !hidden(s->b[i].id) && s->b[i].m->nt;
  if (!n) {
    toast(_("There is no body to draw"));
    return;
  }
  g_wait = g_nsel = g_hovon = 0;
  W.on = 1, W.tool = 0;
  show(E_TREE, 0);
  draw_make();
  draw_fit();
  bar_html();
}
static void draw_end(void) {
  if (!W.on) return;
  pop_close();
  W.on = 0;
  sheet_free(&W.s);
  M.kind = 0;
  show(E_TREE, g_tree);
  bar_html();
  touch();
}
static void draw_sync(void) {
  if (W.stale || W.gen != g_gen) {
    double w = W.s.w;
    draw_make();
    if (W.s.w <= 0) {
      draw_end();
      toast(_("There is no body to draw"));
    }
    else if (w != W.s.w) draw_fit();
  }
}
static int draw_hit(double x, double y) {                    /* a dimension under the pointer, or -1 */
  V2 p = on_paper(x, y);
  double best = 5 / W.k;
  int i, at = -1;
  for (i = W.s.bt; i < W.nt; i++) if (W.s.t[i].dim) {
      const DText *t = &W.s.t[i];
      double c = cos(t->turn * DEG), n = sin(t->turn * DEG), dx = p.x - t->x, dy = p.y - t->y, u = dx * c + dy * n, v = dy * c - dx * n, w = text_w(t->s) / 12.5 * t->size;
      if (t->mid) u += w / 2;
      if (u > -1 && u < w + 1 && v > -1.2 && v < t->size + .6) return t->dim - 1;
    }
  for (i = W.s.bl; i < W.nl; i++) if (W.s.l[i].dim) {
      const DLine *l = &W.s.l[i];
      double d = seg_dist(p, v2(l->x0, l->y0), v2(l->x1, l->y1), NULL);
      if (d < best) best = d, at = l->dim - 1;
    }
  return at;
}
static int draw_view_at(double x, double y) {
  V2 p = on_paper(x, y);
  int i;
  for (i = 0; i < VIEWS; i++) if (W.s.v[i].on && fabs(p.x - W.s.v[i].cx) < W.s.v[i].hw + 1 && fabs(p.y - W.s.v[i].cy) < W.s.v[i].hh + 1) return i;
  return -1;
}
static void draw_reset(void) {
  W.np = W.hon = 0;
  draw_lay(NULL);
  touch();
}
static void draw_esc(void) {
  if (W.np) draw_reset();
  else {
    W.tool = 0, W.sel = -1;
    draw_reset();
    bar_html();
  }
}
static int draw_new(double x, double y, Dim *o) {            /* what the picks and the pointer make */
  V2 p = on_paper(x, y);
  if (W.tool == 2) {
    const DView *w = &W.s.v[W.view];
    V2 t;
    memset(o, 0, sizeof *o);
    o->kind = DM_NOTE, o->view = W.view, o->a = W.ref[0], o->ca = W.code[0], o->x = p.x - w->cx, o->y = p.y - w->cy;
    if (o->ca == AT_LINE) {                                  /* on the rim of a circle, in the middle of a line */
      o->ca = AT_RIGHT;
      if (!sheet_at(D, &W.s, W.view, &o->a, o->ca, &t)) o->ca = AT_MID;
    }
    return sheet_at(D, &W.s, W.view, &o->a, o->ca, &t);
  }
  return sheet_dim(D, &W.s, W.view, &W.ref[0], W.code[0], W.np > 1 ? &W.ref[1] : NULL, W.code[1], p.x, p.y, o);
}
static void draw_hover(double x, double y) {
  V2 p = on_paper(x, y);
  Dim q;
  int v = 0;
  W.hon = 0;
  if (W.tool && W.np < (W.tool == 1 ? 2 : 1)) W.hon = sheet_pick(D, &W.s, p.x, p.y, (g_touched ? 16 : 8) / W.k, &v, &W.hov, &W.hcode) && (!W.np || (v == W.view && !(ref_same(&W.hov, &W.ref[0]) && W.hcode == W.code[0])));
  W.hview = v;
  if (W.np && !W.hon && draw_new(x, y, &q)) {
    if (W.tool == 2) strcpy(q.text, "…");
    draw_lay(&q);
  }
  else if (W.tool) draw_lay(NULL);
  redraw();
}
static void draw_pop(int i) {
  const Dim *q = &W.s.dim[i];
  const DView *w = &W.s.v[q->view];
  W.sel = i;
  pop_open(PX(w->cx + q->x) - 90, PY(w->cy + q->y) + 12, A_DTEXT, q->kind == DM_NOTE ? _("Annotation") : "文字 (<> は寸法値)", q->kind == DM_NOTE || *q->text ? q->text : "<>");
}
static void draw_delete(void) {
  if (W.sel < 0 || W.sel >= W.s.ndim) {
    toast(_("Choose the dimension to delete"));
    return;
  }
  memmove(W.s.dim + W.sel, W.s.dim + W.sel + 1, sizeof *W.s.dim * (size_t)(W.s.ndim - W.sel - 1));
  W.s.ndim--;
  W.sel = -1, W.rk = 0;
  draw_lay(NULL);
  draw_keep_();
}
static void draw_words(const char *v) {                      /* the text of a dimension; NULL: given up */
  Dim *q;
  if (W.sel < 0 || W.sel >= W.s.ndim) return;
  q = &W.s.dim[W.sel];
  if (v) snprintf(q->text, sizeof q->text, "%.95s", q->kind != DM_NOTE && !strcmp(v, "<>") ? "" : v);
  if (q->kind == DM_NOTE && !*q->text) {
    draw_delete();
    return;
  }
  if (!v) return;
  W.rk = 0;
  draw_lay(NULL);
  draw_keep_();
}
static void draw_press(double x, double y) {
  if (W.tool) return;
  W.sel = draw_hit(x, y);
  W.dx = W.dy = 0;
  if (W.sel >= 0) M.kind = M_DDIM;
  else if ((W.drag = draw_view_at(x, y)) >= 0) M.kind = M_DVIEW;
  touch();
}
static void draw_drag(double dx, double dy) {
  Dim *q;
  int i;
  W.dx += dx / W.k, W.dy -= dy / W.k;
  if (M.kind == M_DDIM && W.sel >= 0 && W.sel < W.s.ndim) {
    static Dim was;
    static int of;
    q = &W.s.dim[W.sel];
    if (M.i != 1) was = *q, of = W.sel, M.i = 1;
    if (of != W.sel) return;
    q->x = was.x + W.dx, q->y = was.y + W.dy;
    for (i = 0; i < W.s.ndim; i++) if (i != W.sel && W.s.dim[i].view == q->view && W.s.dim[i].kind == q->kind && !(g_mods & LUNA_MOD_CONTROL)) {       /* in one line with another */
        if (q->kind == DM_H && fabs(W.s.dim[i].y - q->y) < 1.2) q->y = W.s.dim[i].y;
        if (q->kind == DM_V && fabs(W.s.dim[i].x - q->x) < 1.2) q->x = W.s.dim[i].x;
      }
    W.rk = 0;
    draw_lay(NULL);
  }
  redraw();
}
static void draw_release(int k, double x, double y) {
  if (M.moved) {
    if (k == M_DDIM) draw_keep_();
    if (k == M_DVIEW) {
      V2 *o = D->draw.off;
      int v = W.drag;
      D->draw.used = 1;
      if (v == 0) o[0].x += W.dx, o[1].x += W.dx, o[0].y += W.dy, o[2].y += W.dy;      /* the three stay in line */
      else if (v == 1) o[1].y += W.dy;
      else if (v == 2) o[2].x += W.dx;
      else o[v].x += W.dx, o[v].y += W.dy;
      W.stale = 1;
      commit();
    }
    return;
  }
  if (k != M_PRESS && k != M_DDIM && k != M_DVIEW) return;
  if (!W.tool) {
    if (M.dbl && W.sel >= 0) draw_pop(W.sel);
    else if (M.dbl) draw_cmd("set");
    return;
  }
  draw_hover(x, y);
  if (W.hon) {
    W.view = W.hview, W.ref[W.np] = W.hov, W.code[W.np++] = W.hcode, W.hon = 0;
    draw_hover(x, y);
  }
  else if (W.np) {
    Dim q;
    if (!draw_new(x, y, &q)) {
      toast(_("No dimension can be made from this. Choose a point or another edge"));
      return;
    }
    W.np = 0;
    W.s.dim = xrealloc(W.s.dim, sizeof *W.s.dim * (size_t)(W.s.ndim + 1));
    W.s.dim[W.s.ndim++] = q;
    W.rk = 0;
    draw_lay(NULL);
    if (q.kind == DM_NOTE) draw_pop(W.s.ndim - 1);           /* kept when it has its words */
    else W.sel = W.s.ndim - 1, draw_keep_();
  }
  touch();
}
static void draw_context(double x, double y) {
  W.sel = draw_hit(x, y);
  if (W.sel >= 0) mi("g-text", _("Change text…"), "", 0xf303, 0), mi("c-del", _("Delete"), "Del", 0xf1f8, 0), mi("", "", "", 0, 0);
  mi("g-1", _("Add dimension"), "D", 0xf545, 0);
  mi("g-2", _("Add annotation"), "N", 0xf27a, 0);
  mi("g-set", _("Paper and views…"), "", 0xf1de, 0);
  mi("v-fit", _("Show everything"), "F6", 0xf065, 0);
  touch();
}
static Draw g_dset;
static void draw_set_read(void) {
  double a, b = 1;
  char *e;
  const char *v;
  if (by_id("ds-scale") < 0) return;
  v = val("ds-scale");
  a = strtod(v, &e);
  while (*e == ' ') e++;
  if (*e == ':' || *e == '/') b = strtod(e + 1, NULL);
  g_dset.scale = a > 0 && b > 0 ? CLAMP(a / b, 1e-4, 1e3) : 0;
  snprintf(g_dset.at, sizeof g_dset.at, "%.63s", val("ds-at"));
  snprintf(g_dset.title, sizeof g_dset.title, "%.63s", val("ds-title"));
  snprintf(g_dset.number, sizeof g_dset.number, "%.39s", val("ds-number"));
  snprintf(g_dset.by, sizeof g_dset.by, "%.39s", val("ds-by"));
  snprintf(g_dset.note, sizeof g_dset.note, "%.95s", val("ds-note"));
}
static void draw_set_dialog(void) {
  static const char *const paper[] = { "Automatic", "A4", "A3", "A2", "A1" }, *const sec[] = { "None", "From the front", "From the right", "From above" }, *const what[] = { "Hidden lines", "3D view", "Centre lines", "Parts list" };
  const int off[] = { g_dset.no_hidden, g_dset.no_iso, g_dset.no_centre, g_dset.no_parts };
  Buf o = {0};
  char t[40] = "";
  int i;
  if (g_dset.scale >= 1) snprintf(t, sizeof t, "%.5g:1", g_dset.scale);
  else if (g_dset.scale > 0) snprintf(t, sizeof t, "1:%.5g", 1 / g_dset.scale);
  dlg_head(&o, _("Paper and views"));
#define SEGS(name, id, list, cond) do { buf_fmt(&o, "<div class=\"segs\"><div class=\"dl\" style=\"width:64px;padding-top:5px\">%s</div>", name); for (i = 0; i < COUNT(list); i++) buf_fmt(&o, "<div class=\"seg%s\" id=\"g-" id "%d\" onclick=\"cmd\">%s</div>", (cond) ? " on" : "", i, list[i]); buf_str(&o, "</div>"); } while (0)
  SEGS(_("Paper"), "p", paper, i == g_dset.paper);
  SEGS(_("Section view"), "c", sec, i == g_dset.section);
  SEGS(_("View"), "w", what, !off[i]);
  buf_str(&o, "<div class=\"cols\" style=\"margin:0\">");
  dlg_in(&o, _("Scale (e.g. 1:2, empty = automatic)"), "ds-scale", t);
  dlg_in(&o, _("Position of the cut (empty = middle)"), "ds-at", g_dset.at);
  buf_str(&o, "</div><div class=\"cols\" style=\"margin:0\">");
  dlg_in(&o, _("Drawing title"), "ds-title", g_dset.title);
  dlg_in(&o, _("Drawing number"), "ds-number", g_dset.number);
  dlg_in(&o, _("Author"), "ds-by", g_dset.by);
  buf_str(&o, "</div>");
  dlg_in(&o, _("Annotation"), "ds-note", g_dset.note);
  dlg_open(DL_DRAW, &o, "OK", NULL, NULL);
}
static void draw_set_ok(void) {
  Draw *g = &D->draw;
  draw_set_read();
  if (*g_dset.at) {
    double v;
    char e[100];
    if (!doc_eval(D, g_dset.at, 1, &v, e, sizeof e)) {
      toast(e);
      return;
    }
  }
  g_dset.dim = g->dim, g_dset.ndim = g->ndim;
  if (g_dset.paper != g->paper || g_dset.scale != g->scale || g_dset.section != g->section) memset(g_dset.off, 0, sizeof g_dset.off);      /* arranged anew */
  *g = g_dset;
  g->used = 1;
  dlg_close();
  W.stale = 1;
  commit();
}
static void draw_cmd(const char *c) {
  if (isdigit((unsigned char)*c)) {
    W.tool = CLAMP(atoi(c), 0, 2), W.sel = -1;
    draw_reset();
    bar_html();
  }
  else if (!strcmp(c, "text")) {
    if (W.sel >= 0 && W.sel < W.s.ndim) draw_pop(W.sel);
  }
  else if (!strcmp(c, "exp")) g_exbody = 0, g_seg = EX_DRAW, export_dialog();
  else if (!strcmp(c, "auto")) {
    free(D->draw.dim);
    D->draw.dim = NULL, D->draw.ndim = D->draw.manual = 0;
    W.stale = 1;
    commit();
  }
  else if (!strcmp(c, "set")) g_dset = D->draw, draw_set_dialog();
  else if (g_dlg == DL_DRAW && strchr("pcw", *c)) {
    int i = CLAMP(atoi(c + 1), 0, 4);
    int *const w[] = { &g_dset.no_hidden, &g_dset.no_iso, &g_dset.no_centre, &g_dset.no_parts };
    draw_set_read();
    if (*c == 'p') g_dset.paper = i;
    if (*c == 'c') g_dset.section = MIN(i, 3);
    if (*c == 'w') *w[MIN(i, 3)] ^= 1;
    draw_set_dialog();
  }
}
static void draw_mark(int view, const Ref *r, int code, uint32_t col) {
  const State *s = doc_state(W.s.own ? W.s.own : D);
  const DView *w = &W.s.v[view];
  int b = body_index(s, r), e, i;
  V2 p;
  if (code == AT_LINE && b >= 0 && (e = ref_edge(s->b[b].m, r)) >= 0) {
    const Mesh *m = s->b[b].m;
    const Edge *q = &m->topo->e[e];
    for (i = 0; i + 1 < q->n; i++) {
      V2 u = fr_uv(&w->f, m->v[q->v[i]]), v = fr_uv(&w->f, m->v[q->v[i + 1]]);
      ln(v2(PX(w->cx + u.x * w->k), PY(w->cy + u.y * w->k)), v2(PX(w->cx + v.x * w->k), PY(w->cy + v.y * w->k)), 3, col, 1);
    }
  }
  else if (code != AT_LINE && sheet_at(D, &W.s, view, r, code, &p)) disc(v2(PX(p.x), PY(p.y)), 5, col, 1);
}
static void draw_paper(void) {
  int i, w = MAX((int)(g_view.w * g_px + .5f), 8), h = MAX((int)(g_view.h * g_px + .5f), 8);
  double z;
  if (W.s.w <= 0) return;
  rect(PX(0) + 4, PY(W.s.h) + 4, W.s.w * W.k, W.s.h * W.k, 0, .35f);
  rect(PX(0), PY(W.s.h), W.s.w * W.k, W.s.h * W.k, 0xFFFFFF, 1);
  if (!W.tex || w != W.tw || h != W.th || W.rk != W.k || (!M.kind && (W.rx != W.x || W.ry != W.y))) {   /* the ink of what is in view; while it is moved the old one moves along */
    Sheet q = W.s;
    unsigned char *a, *b = xalloc((size_t)w * (size_t)h * 4);
    q.nl = W.nl, q.nt = W.nt;
    a = sheet_ink(&q, W.k * g_px, (W.x - g_view.x) * g_px, (W.y - g_view.y) * g_px, w, h);
    for (i = 0; i < w * h; i++) b[i * 4 + 3] = a[i];
    if (!W.tex) W.tex = tex_new(8, 8, GL_RGBA);
    luna_p_glBindTexture(GL_TEXTURE_2D, W.tex);
    luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, b);
    free(a), free(b);
    W.tw = w, W.th = h, W.rk = W.k, W.rx = W.x, W.ry = W.y;
  }
  flush();
  {
    static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
    float x0 = floorf(g_view.x * g_px + .5f) + (float)((W.x - W.rx) * g_px), y0 = floorf(g_view.y * g_px + .5f) + (float)((W.y - W.ry) * g_px);
    Vtx *v = vtx(6);
    for (i = 0; i < 6; i++) v[i] = (Vtx) { x0 + (float)(w * k[i][0]), y0 + (float)(h * k[i][1]), (float)k[i][0], (float)k[i][1], RGBA(0x14171C, 1), 3 };
    g_curtex = W.tex;
    flush();
    g_curtex = 0;
  }
  z = fmax(W.k * .18, 1.3);
  for (i = W.s.bl; i < W.s.nl; i++) if (i >= W.nl || (W.sel >= 0 && W.s.l[i].dim == W.sel + 1)) ln(v2(PX(W.s.l[i].x0), PY(W.s.l[i].y0)), v2(PX(W.s.l[i].x1), PY(W.s.l[i].y1)), z, i >= W.nl ? 0x2F7FE0 : 0xD9730B, 1);
  for (i = W.s.bt; i < W.s.nt; i++) {
    const DText *t = &W.s.t[i];
    double c = cos(t->turn * DEG), n = sin(t->turn * DEG), l = text_w(t->s) / 12.5 * t->size, u = t->mid ? -l / 2 : 0;
    if (i >= W.nt) label(PX(t->x + (u + l / 2) * c - t->size * .4 * n), PY(t->y + (u + l / 2) * n + t->size * .4 * c), t->s, 0xFFFFFF, -1, 0);
    else if (W.sel >= 0 && t->dim == W.sel + 1) ln(v2(PX(t->x + u * c - t->size * .36 * n), PY(t->y + u * n + t->size * .36 * c)), v2(PX(t->x + (u + l) * c - t->size * .36 * n), PY(t->y + (u + l) * n + t->size * .36 * c)), t->size * W.k * 1.15, 0xE59A2F, .35f);
  }
  for (i = 0; i < W.np; i++) draw_mark(W.view, &W.ref[i], W.code[i], ACCENT);
  if (W.hon) draw_mark(W.hview, &W.hov, W.hcode, 0x2F7FE0);
  if (M.kind == M_DVIEW && M.moved) {
    const DView *q = &W.s.v[W.drag];
    double dx = W.drag == 1 ? 0 : W.dx, dy = W.drag == 2 ? 0 : W.dy, x0 = PX(q->cx - q->hw + dx), x1 = PX(q->cx + q->hw + dx), y0 = PY(q->cy + q->hh + dy), y1 = PY(q->cy - q->hh + dy);
    rect(x0, y0, x1 - x0, y1 - y0, FREEC, .2f);
    ln(v2(x0, y0), v2(x1, y0), 1.3, FREEC, 1), ln(v2(x1, y0), v2(x1, y1), 1.3, FREEC, 1), ln(v2(x1, y1), v2(x0, y1), 1.3, FREEC, 1), ln(v2(x0, y1), v2(x0, y0), 1.3, FREEC, 1);
  }
}
static void draw_status(char *o, size_t cap) {
  int i, bad = 0;
  for (i = 0; i < W.s.ndim; i++) bad += W.s.dim[i].bad;
  if (W.tool == 1) snprintf(o, cap, W.np == 0 ? _("Dimension: click an edge or a point") : W.np == 1 ? _("Click where the number goes, or another edge or point") : _("Click where the number goes"));
  else if (W.tool == 2) snprintf(o, cap, W.np ? _("Click where the annotation goes") : _("Annotation: click the edge or point it belongs to"));
  else if (W.sel >= 0) snprintf(o, cap, _("Drag to move, double-click to change the text, Del to delete"));
  else snprintf(o, cap, _("Drawing   %s"), D->draw.manual ? _("The dimensions were changed by hand") : _("The dimensions are automatic. Once you change them they stay as you arrange them"));
  if (bad) snprintf(o + strlen(o), cap - strlen(o), _("   ● Dimensions that have lost their edge: %d"), bad);
}

/* ── what the pointer does ─────────────────────────────────────────── */
static int over_ui(double x, double y) {
  if (g_dlg || !inside(g_view, x, y)) return 1;
  if (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) return 1;
  if (g_popon && inside(el_box(g_el[E_POP]), x, y)) return 1;
  if (g_tree && !W.on && inside(el_box(g_el[E_TREE]), x, y)) return 1;
  return g_ed && inside(el_box(g_el[E_SIDE]), x, y);
}
#define AX_R 38.
static V2 ax_mid(void) {
  return v2(g_view.x + g_view.w - (g_ed ? el_box(g_el[E_SIDE]).w + 8 : 0) - 58, g_view.y + 58);
}
static int axis_at(double x, double y) {                     /* the tips of the axis picture: 0..5 = X Y Z -X -Y -Z */
  V2 c = ax_mid();
  int i, best = -1;
  double bz = -2;
  for (i = 0; i < 6; i++) {
    V3 d = vmul(axis_dir(R_X + i % 3), i < 3 ? 1 : -1);
    double z = vdot(d, C.z);
    if (hypot(x - c.x - vdot(d, C.x) * AX_R, y - c.y + vdot(d, C.y) * AX_R) < 11 && z > bz) bz = z, best = i;
  }
  return best;
}
static void look_from(int i) {
  V3 d = vmul(axis_dir(R_X + i % 3), i < 3 ? 1 : -1);
  if (vdot(d, C.z) > 1 - 1e-6) d = vmul(d, -1);
  cam_go(cam_look(d, fabs(d.z) > .5 ? v3(0, 1, 0) : v3(0, 0, 1)));
}
/* ── parts put together ────────────────────────────────────────────── */
static void part_file(const char *path, int again) {
  char err[300] = "";
  int i = again ? doc_find(D, g_target & 0xFFFFF) : -1;
  if (g_ed) feat_cancel();
  if (g_sk) sketch_end();
  if (again && i < 0) return;
  i = doc_part(D, i, path, err, sizeof err);
  if (i < 0) {
    doc_undo(D, 0);
    rebuild();
    info(_("Cannot be made a part"), err);
    return;
  }
  if (again) {
    rebuild();
    commit();
    toast(*D->f[i].err ? D->f[i].err : _("Updated the part"));
    return;
  }
  feat_begin(D->f[i].id, 1);
  cam_go(cam_fit(C));
}
static void part_twin(int k) {
  Feat was = D->f[k], *f;
  int i;
  f = doc_add(D, F_PART);
  f->data = was.data;
  snprintf(f->name, sizeof f->name, "%s", was.name);
  snprintf(f->file, sizeof f->file, "%s", was.file);
  for (i = 0; i < NEX; i++) snprintf(f->ex[i], sizeof f->ex[i], "%s", was.ex[i]);
  {                                                          /* beside the first */
    const State *s = doc_state(D);
    double lo = 1e300, hi = -1e300, v = 0;
    char err[100];
    for (i = 0; i < s->n; i++) if ((s->b[i].id & 0xFFFFF) == was.id) lo = fmin(lo, s->b[i].m->lo.x), hi = fmax(hi, s->b[i].m->hi.x);
    if (hi > lo && doc_eval(D, was.ex[1], 1, &v, err, sizeof err)) snprintf(f->ex[1], sizeof f->ex[1], "%.6g", in_unit(v + ceil(hi - lo + 5)));
  }
  feat_begin(f->id, 1);
}
static void play(int on) {
  int i, n = 0;
  if (on) {
    if (g_ed || g_sk) return;
    for (i = 0; i < D->marker; i++) n += D->f[i].kind == F_JOINT && !D->f[i].off && D->f[i].opt[1];
    if (!n) {
      toast(_("No mate can move. Set its Motion to Turn or Slide"));
      return;
    }
    if (W.on) draw_end();
    g_play = luna_platform_time();
  }
  else {
    g_play = 0;
    D->playing = 0;
    for (i = 0; i < D->nf && D->f[i].kind != F_JOINT; i++) continue;
    doc_touch(D, i);
    rebuild();
  }
  touch();
}
static void play_step(void) {                                /* there and back; round and round when something turns all the way */
  double t = (g_now - g_play) / 4;
  int i, first = -1, round_ = 0;
  for (i = 0; i < D->marker; i++) if (D->f[i].kind == F_JOINT && !D->f[i].off && D->f[i].opt[1]) {
      if (first < 0) first = i;
      round_ |= D->f[i].opt[1] == 1 && fabs(D->f[i].v[5] - D->f[i].v[4]) > 359.9;
    }
  if (first < 0) {
    play(0);
    return;
  }
  D->playing = 1;
  D->play = round_ ? t - floor(t) : .5 - .5 * cos(t * M_PI);
  doc_touch(D, first);
  rebuild();
}
static void clash_dialog(void) {
  Clash *c;
  Buf o = {0};
  int i, n;
  if (g_ed || g_sk) return;
  if (doc_state(D)->n < 2) {
    toast(_("Available with two or more bodies"));
    return;
  }
  n = doc_clash(D, &c);
  g_nsel = 0;
  buf_str(&o, "");
  for (i = 0; i < n; i++) {
    Ref a = mk_ref(R_BODY, c[i].a), b = mk_ref(R_BODY, c[i].b);
    char t[200];
    double k = D->unit ? 1 / 25.4 : 1;
    if (i < 12) {
      snprintf(t, sizeof t, _("%s and "), doc_look(D, c[i].a)->name);
      buf_str(&o, t);
      snprintf(t, sizeof t, "%s: %s %s³\n", doc_look(D, c[i].b)->name, nf(c[i].vol * k * k * k), D->unit ? "in" : "mm");
      buf_str(&o, t);
    }
    if (sel_find(&a) < 0) sel_toggle(a);
    if (sel_find(&b) < 0) sel_toggle(b);
  }
  if (n > 12) buf_fmt(&o, _("and %d more pairs\n"), n - 12);
  info(n ? _("Parts overlap") : _("No clashes"), n ? o.p : _("The visible bodies do not overlap (merely touching does not count)"));
  free(o.p);
  free(c);
}
static void parts_dialog(void) {
  PartRow *r;
  Buf o = {0};
  int i, n = doc_parts(D, &r);
  double sum = 0;
  dlg_head(&o, _("Parts list"));
  buf_str(&o, "<div class=\"list pr\"><div class=\"cols\"><div class=\"ml dl\">Part name</div><div class=\"pv\">Quantity</div><div class=\"pv\">Each g</div><div class=\"pv\">Total g</div></div>");
  for (i = 0; i < n; i++) {
    double m = r[i].m.vol / 1000 * D->density;
    sum += m * r[i].n;
    buf_str(&o, "<div class=\"cols\"><div class=\"ml\" translate=\"no\">");
    hesc(&o, r[i].name);
    buf_fmt(&o, "</div><div class=\"pv\">%d</div><div class=\"pv\">%s</div><div class=\"pv\">%s</div></div>", r[i].n, nf(m), nf(m * r[i].n));
  }
  buf_fmt(&o, "</div><div class=\"dm\">%s%s%s</div>", n ? _("Total ") : _("There is no visible body"), n ? nf(sum) : "", n ? _(" g   Equal shapes share one line. The list also appears on the drawing") : "");
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
  free(r);
}
static void part_items(void) {
  mi("w-dup", _("One more of this part"), "", 0xf24d, 0);
  mi("w-part", _("Update part from file…"), "", 0xf021, 0);
  mi("w-psave", _("Save part to a file…"), "", 0xf0c7, 0);
}
static void ctx_body(uint32_t id) {
  char c[40];
  g_target = id;
  g_nmenu = 0;
  mi("y-name", _("Rename it…"), "", 0xf303, 0);
  mi("y-color", _("Colour…"), "", 0xf53f, 0);
  mi("y-hide", doc_look(D, id)->hide ? _("View") : _("Hide"), "", 0xf06e, 0);
  mi("y-only", _("Show only this"), "", 0, 0);
  mi("", "", "", 0, 0);
  mi("c-mass", _("Mass and size…"), "", 0xf24e, 0);
  mi("y-export", _("Export this body…"), "", 0xf56e, 0);
  snprintf(c, sizeof c, "t2-%u", id & 0xFFFFF);
  mi(c, _("Edit the step that made it"), "", 0, 0);
  if (feat(id & 0xFFFFF) && feat(id & 0xFFFFF)->kind == F_PART) part_items();
}
static void ctx_feat(uint32_t id) {
  const Feat *f = feat(id);
  int i = doc_find(D, id);
  g_target = id;
  g_nmenu = 0;
  mi("w-edit", _("Edit…"), "", 0xf044, 0);
  if (f->sk) mi("w-plane", _("Change plane…"), "", 0xf0c8, 0);
  mi("w-name", _("Rename it…"), "", 0xf303, 0);
  if (f->kind == F_PART) part_items();
  mi("w-off", _("Suppress (do not calculate)"), "", 0, f->off);
  if (f->sk || f->kind == F_PLANE) mi("w-hide", _("Hide"), "", 0, f->hide);
  mi("", "", "", 0, 0);
  if (i > 0) mi("w-left", _("Move one step earlier"), "", 0xf060, 0);
  if (i < D->nf - 1) mi("w-right", _("Move one step later"), "", 0xf061, 0);
  mi("w-roll", _("Roll back to here"), "", 0xf04a, 0);
  if (D->marker < D->nf) mi("w-rollend", _("Go to the end"), "", 0xf04e, 0);
  mi("", "", "", 0, 0);
  mi("w-del", _("Delete"), "", 0xf1f8, 0);
}
static void context(double x, double y) {
  int i, e;
  char id[32];
  const State *s = doc_state(D);
  for (i = 0; i < D->nf; i++) for (e = 0; e < 2; e++) {
      snprintf(id, sizeof id, e ? "t-%u" : "f-%u", D->f[i].id);
      if (by_id(id) >= 0 && (e || g_tree) && inside(el_box(by_id(id)), x, y)) {
        if (g_ed || g_sk) return;
        ctx_feat(D->f[i].id);
        menu_open((float)x, (float)y, 170);
        return;
      }
    }
  for (i = 0; i < s->n; i++) {
    snprintf(id, sizeof id, "b-%u", s->b[i].id);
    if (g_tree && by_id(id) >= 0 && inside(el_box(by_id(id)), x, y)) {
      ctx_body(s->b[i].id);
      menu_open((float)x, (float)y, 190);
      return;
    }
  }
  if (over_ui(x, y)) return;
  g_nmenu = 0;
  if (W.on) draw_context(x, y);
  else if (g_sk) {
    int h = sk_hit(x, y);
    if (h != NONE && pk_find(h) < 0) {
      pk_clear();
      pk_toggle(h);
    }
    if (K.n) mi("k-end", _("Finish here"), "Enter", 0, 0);
    if (g_npk) mi("c-del", _("Delete"), "Del", 0xf1f8, 0);
    if (g_npk) mi("c-cons", _("Construction line on / off"), "X", 0xf141, 0);
    mi("k-16", _("Dimension"), "D", 0xf545, 0);
    mi("k-0", _("Select"), "Esc", 0xf245, 0);
    mi("c-sketchend", _("Finish sketch"), "", 0xf00c, 0);
  }
  else if (g_ed) {
    mi("e-ok", "OK", "Enter", 0xf00c, 0);
    mi("e-no", _("Cancel"), "Esc", 0xf00d, 0);
  }
  else {
    Ref r;
    if (pick(x, y, BIT(BODY), s, D->marker, &r, NULL)) {
      Ref f;
      ctx_body(r.body);
      if (pick(x, y, BIT(FACE), s, D->marker, &f, NULL)) {
        g_nsel = 0;
        sel_toggle(f);
        mi("", "", "", 0, 0);
        mi("c-sketch", _("Sketch on this face"), "", 0xf5ad, 0);
        mi("n-1", _("Extrude this face"), "", 0xf062, 0);
      }
    }
    else {
      mi("c-sketch", _("New sketch"), "K", 0xf5ad, 0);
      mi("v-home", _("Home"), "", 0xf015, 0);
      mi("v-fit", _("Show everything"), "F6", 0xf065, 0);
      mi("c-search", _("Search commands…"), "S", 0xf002, 0);
    }
  }
  menu_open((float)x, (float)y, 190);
}
static void click_model(double x, double y, int mods, int dbl) {
  Ref r;
  V3 at;
  int up, k;
  const State *s = pick_state(&up);
  Feat *f = feat(g_ed);
  if (g_wait) {
    if (pick(x, y, PLANES_ | BIT(FACE) | BIT(FEAT), s, up, &r, &at)) {
      if (r.kind == R_FEAT && feat(r.f1)->kind != F_PLANE) return;
      sketch_new(r);
    }
    return;
  }
  if (f) {
    const FeatInfo *I = &feat_info[f->kind];
    int kinds;
    if (!I->slot[g_slot].key) return;
    kinds = I->slot[g_slot].kinds;
    if (!pick(x, y, kinds, s, up, &r, &at)) return;
    if (f->kind == F_HOLE && r.kind == R_FACE) r.p = at;
    if (r.kind == R_FEAT && r.f1 == f->id) return;
    if (r.kind == R_REGION) for (k = 0; k < f->nref; k++) if (f->slot[k] == g_slot && f->ref[k].kind == R_FEAT && f->ref[k].f1 == r.f1) {      /* one area instead of the whole sketch */
          feat_ref_clear(f, g_slot);
          break;
        }
    feat_ref(f, g_slot, r);
    doc_touch(D, doc_find(D, g_ed));
    if (!I->slot[g_slot].many) next_slot(f);
    changed(0);
    side_html();
    return;
  }
  k = pick(x, y, BIT(FACE) | BIT(EDGE) | BIT(REGION) | BIT(FEAT) | (g_origin ? PLANES_ | AXES_ : 0), s, up, &r, &at);
  if (dbl && k) {
    if (r.kind == R_REGION || r.kind == R_FEAT) {
      feat_edit(r.f1);
      return;
    }
    if (r.kind == R_FACE && feat(r.f1)) {
      feat_edit(r.f1);
      return;
    }
  }
  if (!(mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) && !(MOBILE && k)) {
    int was = k && g_nsel == 1 && sel_find(&r) >= 0;
    g_nsel = 0;
    if (was) k = 0;
  }
  if (k) sel_toggle(r);
  touch();
}
static void press(double x, double y, int mods, int dbl) {
  GizmoHandle h[4];
  int n, i;
  memset(&M, 0, sizeof M);
  M.kind = M_PRESS, M.x0 = M.x = x, M.y0 = M.y = y, M.mods = mods, M.dbl = dbl;
  if (W.on) {
    draw_press(x, y);
    return;
  }
  n = handles(h);
  for (i = 0; i < n; i++) {
    V2 a, b;
    if (handle_ends(&h[i], &a, &b) && seg_dist(v2(x, y), a, b, NULL) < (MOBILE ? 18 : 9)) {
      M.kind = M_HANDLE;
      M.h = h[i];
      M.ox = handle_val(&h[i]) - handle_drag(&h[i], x, y);
      return;
    }
  }
  if (g_sk && (K.tool == K_SEL || K.tool == K_DIM || K.tool == K_CON)) {
    int c = sk_hit(x, y);
    if (K.tool == K_SEL && c != NONE) {
      M.i = c;
      M.u = to_sk(x, y);
      M.kind = c >= CONS ? M_LABEL : ISE(c) ? M_SKENT : M_SKPT;
      if (c >= CONS) M.ox = S()->c[c - CONS].tx - M.u.x, M.oy = S()->c[c - CONS].ty - M.u.y;
    }
    else if (K.tool == K_SEL) M.kind = M_BOX;
  }
}
static void drag(double x, double y) {
  double dx = x - M.x, dy = y - M.y;
  if (!M.moved && hypot(x - M.x0, y - M.y0) < (MOBILE ? 9 : 4)) return;
  if (!M.moved) {
    M.moved = 1;
    g_hovon = 0;
    if (M.kind == M_PRESS) M.kind = g_sk || W.on ? M_PAN : M_ORBIT;
    if (M.kind == M_RIGHT) M.kind = W.on || g_mods & LUNA_MOD_SHIFT ? M_PAN : M_ORBIT;
  }
  M.x = x, M.y = y;
  if (M.kind == M_ORBIT) cam_orbit(dx, dy);
  else if (M.kind == M_PAN) cam_pan(dx, dy);
  else if (M.kind == M_DDIM || M.kind == M_DVIEW) draw_drag(dx, dy);
  else if (M.kind == M_HANDLE) {
    double v = handle_drag(&M.h, x, y) + M.ox, st = grid_step() / (D->unit ? 1 : 2);
    char t[40];
    if (!(g_mods & LUNA_MOD_CONTROL)) v = round(v / st) * st;
    if (M.h.ex < 0) {
      g_secat = v;
      redraw();
    }
    else {
      Feat *f = feat(g_ed);
      if (f->kind != F_EXTRUDE && f->kind != F_PLANE && f->kind != F_PART) v = fmax(v, st);
      if (f->kind == F_EXTRUDE && g_ednew && f->opt[0] != OP_NEW && f->opt[0] != OP_AND && f->ref[0].kind != R_NONE && !f->opt[1]) {      /* into the solid: cut */
        int op = v < 0 ? OP_CUT : OP_JOIN;
        if (op != f->opt[0] && doc_find(D, g_ed) > 0 && D->f[doc_find(D, g_ed) - 1].st.n) {
          f->opt[0] = op;
          side_html();
        }
      }
      if (fabs(v) < 1e-9 && f->kind != F_PART) return;
      snprintf(t, sizeof t, "%.6g", in_unit(v));
      set_ex(M.h.ex, t);
    }
  }
  else if (g_sk) {
    Sketch *s = S();
    V2 u = to_sk(x, y);
    if (M.kind == M_LABEL) {
      s->c[M.i - CONS].tx = u.x + M.ox, s->c[M.i - CONS].ty = u.y + M.oy;
      g_skmoved = 1;
    }
    else if (M.kind == M_SKPT) {
      Snap n = snap_at(x, y);
      solve(M.i, n.pt == M.i || n.pt >= 0 || n.on >= 0 ? u.x : n.p.x, n.pt == M.i || n.pt >= 0 || n.on >= 0 ? u.y : n.p.y);
      g_skmoved = 1;
    }
    else if (M.kind == M_SKENT) {
      SEnt *e = &s->e[~M.i];
      if (e->kind == E_CIRCLE) {
        double was = e->r;
        e->r = fmax(hypot(u.x - s->p[e->p[0]].x, u.y - s->p[e->p[0]].y), 1e-3);
        if (!solve(-1, 0, 0)) s->e[~M.i].r = was, solve(-1, 0, 0);
      }
      else {
        int k, n = e->n, q[SPL_MAX];
        double ex = u.x - M.u.x, ey = u.y - M.u.y, px[SPL_MAX], py[SPL_MAX];
        for (k = 0; k < n; k++) q[k] = e->p[k], px[k] = s->p[q[k]].x + ex, py[k] = s->p[q[k]].y + ey;
        for (k = 0; k < n; k++) if (!s->p[q[k]].fix) s->p[q[k]].x = px[k], s->p[q[k]].y = py[k];
        solve(q[0], px[0], py[0]);
      }
      M.u = u;
      g_skmoved = 1;
    }
    redraw();
  }
  touch();
}
static void release(double x, double y) {
  int k = M.kind;
  M.kind = M_NONE;
  redraw();
  if (k == M_RIGHT && !M.moved) {
    context(x, y);
    return;
  }
  if (W.on) {
    draw_release(k, x, y);
    return;
  }
  if (M.moved && g_sk && k == M_SKPT) {                      /* dropped on another point: they become one place */
    int p = near_pt(sp(S(), M.i), off_px(7), M.i);
    if (p >= 0) con_try(C_COINC, M.i, p, NONE, NULL, 1);
    else if (hypot(S()->p[M.i].x, S()->p[M.i].y) < off_px(7) && !S()->p[M.i].fix) {
      solve(M.i, 0, 0);
      if (hypot(S()->p[M.i].x, S()->p[M.i].y) < 1e-4) S()->p[M.i].x = S()->p[M.i].y = 0, S()->p[M.i].fix = 1;
    }
  }
  if (g_skmoved) {
    g_skmoved = 0;
    if (g_sk) sk_done();
    return;
  }
  if (k == M_BOX && M.moved) {
    Sketch *s = S();
    double x0 = fmin(M.x0, x), x1 = fmax(M.x0, x), y0 = fmin(M.y0, y), y1 = fmax(M.y0, y);
    int i, j;
    if (!(M.mods & LUNA_MOD_SHIFT)) pk_clear();
    for (i = 0; i < s->ne; i++) if (!s->e[i].dead) {
        V2 *p;
        int n = sk_curve(s, i, &p, 0), in = n > 0;
        for (j = 0; j < n; j++) {
          V2 q = to_scr(p[j]);
          if (q.x < x0 || q.x > x1 || q.y < y0 || q.y > y1) in = 0;
        }
        free(p);
        if (in && pk_find(~i) < 0) pk_toggle(~i);
      }
    return;
  }
  if (M.moved) {
    if (k == M_HANDLE) touch();
    return;
  }
  if (k == M_HANDLE) return;
  {
    int a = axis_at(x, y);
    if (a >= 0 && (!g_sk || K.tool == K_SEL)) {
      look_from(a);
      return;
    }
  }
  if (!g_sk) {
    click_model(x, y, M.mods, M.dbl);
    return;
  }
  if (K.tool == K_SEL) {
    if (k == M_BOX) {
      pk_clear();
      return;
    }
    if (M.dbl && M.i >= CONS && IS_DIM(S()->c[M.i - CONS].kind)) {
      dim_edit(M.i - CONS);
      return;
    }
    if (!(M.mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) && !(g_npk == 1 && g_pk[0] == M.i)) pk_clear();
    pk_toggle(M.i);
  }
  else if (K.tool == K_DIM) {
    int h = sk_hit(x, y), a, b = NONE;
    if (h >= CONS) {
      if (IS_DIM(S()->c[h - CONS].kind)) dim_edit(h - CONS);
      return;
    }
    if (h != NONE && pk_find(h) < 0 && g_npk < 2) {
      a = g_npk ? g_pk[0] : h;
      (void)a, (void)b;
      if (!(ISE(h) && S()->e[~h].kind >= E_SPLINE)) pk_toggle(h);
    }
    else if (g_npk) dim_place(to_sk(x, y));
  }
  else if (K.tool == K_CON) {
    int h = sk_hit(x, y);
    if (h != NONE && h < CONS) {
      if (pk_find(h) < 0) pk_toggle(h);
      con_apply();
    }
  }
  else tool_click(x, y, M.dbl);
}
#define ONLY_SCRIPT() if (*g_shot && !g_scripted) return 1
static int g_scripted;
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  int dbl;
  ONLY_SCRIPT();
  (void)ud;
  g_mods = mods;
  if (action == LUNA_RELEASE) {
    if (M.kind == M_NONE) return 0;
    release(x, y);
    return 1;
  }
  if (action != LUNA_PRESS) return 0;
  g_mx = x, g_my = y;
  if (over_ui(x, y)) {
    if (button == LUNA_MOUSE_BUTTON_RIGHT && !g_dlg) {
      menu_close();
      context(x, y);
      return 1;
    }
    return 0;
  }
  if (g_menu_on) {
    menu_close();
    return 1;
  }
  if (g_popon) {
    post("pop-ok");
    return 1;
  }
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  if (button != LUNA_MOUSE_BUTTON_LEFT) {
    memset(&M, 0, sizeof M);
    M.kind = button == LUNA_MOUSE_BUTTON_RIGHT ? M_RIGHT : M_PAN;
    M.x0 = M.x = x, M.y0 = M.y = y;
    return 1;
  }
  g_now = luna_platform_time();
  dbl = g_now - g_lastup < .4 && hypot(x - g_lx, y - g_ly) < 5;
  g_lastup = dbl ? 0 : g_now;
  g_lx = x, g_ly = y;
  press(x, y, mods, dbl);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  ONLY_SCRIPT();
  (void)ud;
  g_mx = x, g_my = y;
  if (M.kind != M_NONE) {
    drag(x, y);
    return 1;
  }
  if (over_ui(x, y)) {
    if (g_hovon) g_hovon = 0, redraw();
    return 0;
  }
  if (W.on) {
    draw_hover(x, y);
    return 0;
  }
  if (g_sk) {
    g_sn = snap_at(x, y);
    g_hot = K.tool == K_SEL || K.tool >= K_TRIM ? sk_hit(x, y) : NONE;
  }
  else {
    int up, kinds = BIT(FACE) | BIT(EDGE) | BIT(REGION) | BIT(FEAT) | (g_origin ? PLANES_ | AXES_ : 0);
    const State *s = pick_state(&up);
    const Feat *f = feat(g_ed);
    if (g_wait) kinds = PLANES_ | BIT(FACE) | BIT(FEAT);
    if (f) kinds = feat_info[f->kind].slot[g_slot].key ? feat_info[f->kind].slot[g_slot].kinds : 0;
    g_hovon = kinds && pick(x, y, kinds, s, up, &g_hov, NULL);
  }
  redraw();
  return 0;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  ONLY_SCRIPT();
  (void)ud;
  luna_get_pointer(&x, &y);
  if (over_ui(x, y)) return 0;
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
    if (over_ui(e->x, e->y)) return 0;
    if (g_menu_on) {
      menu_close();
      return 1;
    }
    T.on = T.n = 1, T.id = e->id, T.x = e->x, T.y = e->y, T.dead = 0;
    T.t = luna_platform_time();
    on_move(e->x, e->y, NULL);
    on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL);
    return 1;
  }
  if (!T.on) return 0;
  if (down) {
    if (T.n == 1) {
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
    g_hovon = 0;
  }
  else if (M.kind) drag(e->x, e->y);
  return 1;
}

/* ── keys ──────────────────────────────────────────────────────────── */
static int on_key(int key, int sc, int action, int mods, void *ud) {
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = !!(mods & LUNA_MOD_SHIFT), foc = typing(), i, enter = key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER;
  ONLY_SCRIPT();
  (void)sc;
  (void)ud;
  if (key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER) {
    int bit = key == LUNA_KEY_LEFT_SHIFT || key == LUNA_KEY_LEFT_SHIFT + 4 ? LUNA_MOD_SHIFT : key == LUNA_KEY_LEFT_SHIFT + 1 || key == LUNA_KEY_LEFT_SHIFT + 5 ? LUNA_MOD_CONTROL : key == LUNA_KEY_LEFT_SHIFT + 2 || key == LUNA_KEY_LEFT_SHIFT + 6 ? LUNA_MOD_ALT : LUNA_MOD_SUPER;
    g_mods = action == LUNA_RELEASE ? mods & ~bit : mods | bit;
    return 0;
  }
  g_mods = mods;
  if (action == LUNA_RELEASE) return 0;
#ifdef __EMSCRIPTEN__
  if (mods & LUNA_MOD_SUPER) cmd = 1;
#endif
  if (luna_ime_composing()) return foc ? 0 : 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_menu_on) menu_close();
    else if (g_dlg) dlg_close();
    else if (g_popon) {
      pop_close();
      if (W.on) draw_words(NULL);
    }
    else if (g_ed) post("e-no");
    else if (g_sk) {
      if (K.n && K.tool == K_SPLINE) spline_end();
      else if (K.n) tool_reset();
      else if (K.tool != K_SEL) tool_set(K_SEL);
      else pk_clear();
    }
    else if (g_wait) g_wait = 0, touch();
    else if (g_play) play(0);
    else if (W.on) draw_esc();
    else sel_clear();
    return 1;
  }
  if (g_dlg) {
    if (enter) {
      post(g_dlg == DL_SEARCH ? "z-go" : "d-ok");
      return 1;
    }
    return foc ? 0 : 1;
  }
  if (g_popon && enter) {
    post("pop-ok");
    return 1;
  }
  if (g_ed && enter) {
    post("e-ok");
    return 1;
  }
  if (cmd) {
    static const struct { int key, sh; const char *c; } cut[] = { {LUNA_KEY_N, 0, "c-new"}, {LUNA_KEY_O, 0, "c-open"}, {LUNA_KEY_S, 0, "c-save"}, {LUNA_KEY_S, 1, "c-saveas"}, {LUNA_KEY_E, 0, "c-export"}, {LUNA_KEY_Q, 0, "c-quit"}, {LUNA_KEY_W, 0, "c-quit"}, {LUNA_KEY_Z, 0, "c-undo"}, {LUNA_KEY_Z, 1, "c-redo"}, {LUNA_KEY_Y, 0, "c-redo"} };
    if (foc && (key == LUNA_KEY_Z || key == LUNA_KEY_Y)) return 0;
    for (i = 0; i < COUNT(cut); i++) if (cut[i].key == key && cut[i].sh == sh) {
        post(cut[i].c);
        return 1;
      }
    return foc ? 0 : 1;
  }
  if (foc) return 0;
  if (key == LUNA_KEY_DELETE || key == LUNA_KEY_BACKSPACE) {
    if (g_sk && K.n && *K.t[K.ti]) {
      char *t = K.t[K.ti];
      size_t n = strlen(t);
      while (n && ((unsigned char)t[--n] & 0xC0) == 0x80) continue;
      t[n] = 0;
      redraw();
    }
    else post("c-del");
    return 1;
  }
  if (key == LUNA_KEY_F6) {
    post("v-fit");
    return 1;
  }
  if (g_sk) {
    const char *a, *b;
    int n = fields(&a, &b);
    if (key == LUNA_KEY_TAB) {
      if (n > 1) K.ti = !K.ti;
      redraw();
      return 1;
    }
    if (enter) {
      if (K.tool == K_SPLINE && K.n) spline_end();
      else if (n && (*K.t[0] || *K.t[1])) tool_click(g_mx, g_my, 0);
      else if (K.n) tool_reset();
      else if (g_npk && K.tool == K_DIM) dim_place(to_sk(g_mx, g_my));
      return 1;
    }
    if (K.tool == K_POLY && (key == LUNA_KEY_UP || key == LUNA_KEY_DOWN)) {
      g_sides = CLAMP(g_sides + (key == LUNA_KEY_UP ? 1 : -1), 3, 24);
      touch();
      return 1;
    }
    if (n && *K.t[K.ti]) return 0;                           /* belongs to the value (a browser sends no letter for a key that was taken) */
  }
  if (mods & (LUNA_MOD_CONTROL | LUNA_MOD_ALT | LUNA_MOD_SUPER) || g_ed) return 1;
  if (key >= LUNA_KEY_A && key <= LUNA_KEY_Z) for (i = 0; i < COUNT(cmds); i++) if (cmds[i].key[0] == 'A' + key - LUNA_KEY_A && !cmds[i].key[1]) {
        int sk = cmds[i].bar == 's';
        if ((cmds[i].bar == 'd') != W.on && strcmp(cmds[i].id, "c-search")) continue;
        if (strcmp(cmds[i].id, "c-search") && sk != (g_sk != 0)) continue;
        post(cmds[i].id);
        return 1;
      }
  {
    const char *a, *b;
    return !(g_sk && fields(&a, &b));
  }
}
static int on_char(unsigned int c, void *ud) {
  ONLY_SCRIPT();
  (void)ud;
  if (g_dlg || typing()) return 0;
  if (c < 32 || c == 127 || (c >= 0xF700 && c < 0xF900)) return 1;
  if (g_ed) {                                                /* a number without a field: into the first one */
    const Feat *f = feat(g_ed);
    int i;
    if ((c >= '0' && c <= '9') || c == '.' || c == '-') for (i = 0; i < NEX; i++) if (feat_info[f->kind].ex[i].key && feat_info[f->kind].ex[i].dim != 3 && ex_on(f, i)) {
          char id[16], t[8];
          int e;
          snprintf(id, sizeof id, "i-%d", i);
          if ((e = by_id(id)) < 0) break;
          t[u8_put(t, c)] = 0;
          luna_focus_element(e);
          luna_input_select_all(e);
          luna_char(c);
          break;
        }
    return 1;
  }
  if (g_sk) {                                                /* a value while drawing */
    const char *a, *b;
    char *t = K.t[K.ti];
    size_t n = strlen(t);
    if (!fields(&a, &b) || (!n && !((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '(' || c >= 128)) || n > 40) return 1;
    t[n + (size_t)u8_put(t + n, c)] = 0;
    redraw();
  }
  return 1;
}

/* ── commands ──────────────────────────────────────────────────────── */
static void feat_edit(uint32_t id) {
  Feat *f = feat(id);
  if (!f || g_ed || g_sk) return;
  if (doc_find(D, id) >= D->marker || f->off) {
    toast(_("This step is after the roll-back or suppressed"));
    return;
  }
  if (f->sk) sketch_begin(id, 0);
  else feat_begin(id, 0);
}
static void pop_ok(void) {
  char v[300], t[300];
  Sketch *s = S();
  double x;
  snprintf(v, sizeof v, "%.299s", val("pv"));
  pop_close();
  if (g_act == A_FNAME) {
    Feat *f = feat(g_target);
    if (f && *v) snprintf(f->name, sizeof f->name, "%.63s", v);
    commit();
    return;
  }
  if (g_act == A_BNAME) {
    if (*v) snprintf(doc_look(D, g_target)->name, 64, "%.63s", v);
    commit();
    return;
  }
  if (g_act == A_DTEXT) {
    draw_words(v);
    return;
  }
  if (!doc_eval(D, v, g_act == A_DENSITY ? 0 : g_act == A_DIM && s ? s->c[g_acti].kind != C_ANGLE : 1, &x, t, sizeof t)) {
    toast(t);
    return;
  }
  if (g_act == A_DENSITY) {
    if (x > 0) D->density = x;
    W.stale = 1;
    commit();
  }
  else if (s && g_act == A_DIM) {
    char was[64];
    snprintf(was, sizeof was, "%s", s->c[g_acti].ex);
    if (!strcmp(was, v)) return;
    snprintf(s->c[g_acti].ex, sizeof s->c[g_acti].ex, "%.63s", v);
    {
      Sketch *old = sk_copy(s);
      if (!solve(-1, 0, 0)) {
        sk_free(feat(g_sk)->sk);
        feat(g_sk)->sk = old;
        snprintf(old->c[g_acti].ex, sizeof old->c[g_acti].ex, "%s", was);
        solve(-1, 0, 0);
        toast(_("These values give no valid shape"));
      }
      else {
        sk_free(old);
        sk_done();
      }
    }
  }
  else if (s && g_act == A_CORNER) {
    if (!sk_fillet(s, g_acti, x)) toast(_("Only a corner of 2 lines can be rounded (the radius may also be too large)"));
    else sk_done();
  }
  else if (s && g_act == A_OFFSET) {
    if (!sk_offset(s, g_acti, x)) toast(_("Cannot offset"));
    else sk_done();
  }
}
static void dlg_ok(void) {
  int k = g_dlg;
  if (k == DL_SAVE) {
    char a[1100];
    snprintf(a, sizeof a, "%s", g_after);
    dlg_close();
    if (*D->path) {
      if (save_to(D->path)) run(a);
    }
    else ask_file(FK_SAVE, "bcad");
  }
  else if (k == DL_EXPORT) {
    const char *e = ex_fmt[g_seg].ext;
    g_exdraw = ex_fmt[g_seg].draw;
    dlg_close();
    ask_file(FK_EXPORT, e);
  }
  else if (k == DL_PARAMS) params_ok();
  else if (k == DL_DRAW) draw_set_ok();
  else if (k == DL_TEXT) {
    char t[300], err[100];
    double h;
    int p;
    snprintf(t, sizeof t, "%.299s", val("d-a"));
    if (!doc_eval(D, val("d-b"), 1, &h, err, sizeof err) || h <= 0) {
      toast(_("Check the height"));
      return;
    }
    dlg_close();
    if (*t && S()) {
      Sketch *s = S();
      p = sk_pt(s, K.p[0].x, K.p[0].y);
      p = sk_ent(s, E_TEXT, 1, &p, h);
      s->e[p].text = xalloc(strlen(t) + 1);
      strcpy(s->e[p].text, t);
      sk_done();
    }
  }
#ifndef _WIN32
  else if (k == DL_FILES) {
    char p[1400];
    snprintf(p, sizeof p, "%.1000s/%.255s", g_dir, val("d-a"));
    dlg_close();
    if (g_fk >= FK_SAVE) picked(p);
  }
#endif
  else dlg_close();
}
static void undo(int dir) {
  uint32_t sk = g_sk;
  if (g_ed) {
    feat_cancel();
    return;
  }
  if (g_sk) tool_reset();
  if (!doc_undo(D, dir)) return;
  g_nsel = g_npk = 0;
  if (sk && doc_find(D, sk) >= 0) {
    g_mark = D->marker;
    D->marker = doc_find(D, sk) + 1;
  }
  else if (sk) {
    g_sk = 0;
    bar_html();
  }
  rebuild();
}
static void keep_ex(char *ex, size_t cap, int was) {         /* the same length after the unit of the document has changed */
  double a, b;
  char t[160], err[100], *end;
  int now = D->unit;
  D->unit = was;
  if (!doc_eval(D, ex, 1, &a, err, sizeof err)) a = NAN;
  D->unit = now;
  if (isnan(a) || !doc_eval(D, ex, 1, &b, err, sizeof err) || fabs(a - b) < 1e-9) return;
  (void)!strtod(ex, &end);
  snprintf(t, sizeof t, end[strspn(end, " ")] ? "(%s) * 1 %s" : "%s %s", ex, was ? "in" : "mm");
  if (strlen(t) >= cap || !doc_eval(D, t, 1, &b, err, sizeof err) || fabs(a - b) > 1e-9) snprintf(t, sizeof t, "%.9g mm", a);
  snprintf(ex, cap, "%s", t);
}
static void set_unit(int u) {
  int i, k, was = D->unit;
  D->unit = u;
  for (i = 0; i < D->nf; i++) {
    Feat *f = &D->f[i];
    for (k = 0; k < NEX; k++) if (feat_info[f->kind].ex[k].key && (f->kind == F_JOINT && k >= 4 ? f->opt[1] == 2 : feat_info[f->kind].ex[k].dim == 1)) keep_ex(f->ex[k], sizeof f->ex[k], was);
    for (k = 0; f->sk && k < f->sk->nc; k++) if (!f->sk->c[k].dead && IS_DIM(f->sk->c[k].kind) && f->sk->c[k].kind != C_ANGLE) keep_ex(f->sk->c[k].ex, sizeof f->sk->c[k].ex, was);
  }
  doc_touch(D, 0);
  rebuild();
  commit();
}
static void run(const char *c0) {
  char c[1100];
  int i;
  uint32_t id;
  static uint32_t last;
  static double lastt;
#define IS(s) (!strcmp(c, s))
#define PRE(s) (!strncmp(c, s, strlen(s)))
  snprintf(c, sizeof c, "%s", c0);
  if (PRE("m-")) {
    i = atoi(c + 2);
    if (i < 0 || i >= g_nmenu) return;
    snprintf(c, sizeof c, "%s", g_menu[i].cmd);
    menu_close();
  }
  else if (PRE("z-")) {
    i = IS("z-go") ? g_seg : atoi(c + 2);
    dlg_close();
    if (i < 0) return;
    snprintf(c, sizeof c, "%s", cmds[i].id);
  }
  if (g_play > 0 && !IS("c-play")) play(0);
  if (PRE("p-") || PRE("u-")) {
    menu_for(c);
    return;
  }
  menu_close();
  if (g_popon && !PRE("pop-")) pop_ok();
  if (g_hovon) g_hovon = 0;
  if (W.on) {                                                /* what is not for the drawing goes back to the model */
    static const char *const ok[] = { "g-", "d-", "s-", "pop-", "mode", "c-draw", "c-undo", "c-redo", "c-save", "c-open", "c-new", "c-quit", "c-search", "c-params", "c-unit", "c-density", "c-mass", "c-parts", "c-export", "c-del", "v-fit", "v-home", "open:", "saveas:", "export:" };
    for (i = 0; i < COUNT(ok) && !PRE(ok[i]); i++) continue;
    if (i == COUNT(ok) && !(g_dlg == DL_FILES && PRE("f-"))) draw_end();
    else if (PRE("v-")) {
      draw_fit();
      return;
    }
  }
  if (IS("pop-ok")) pop_ok();
  else if (PRE("open:")) {
    if (guard(c)) open_file(c + 5);
  }
  else if (PRE("import:")) import_file(c + 7);
  else if (PRE("part:") || PRE("partup:")) part_file(strchr(c, ':') + 1, PRE("partup:"));
  else if (PRE("psave:")) {
    const Feat *f = feat(g_target);
    if (f && f->data && file_write(c + 6, f->data, strlen(f->data))) web_download(c + 6), toast(_("Saved"));
    else info(_("Cannot save"), c + 6);
  }
  else if (PRE("saveas:")) {
    if (save_to(c + 7) && *g_after) {
      char a[1100];
      snprintf(a, sizeof a, "%s", g_after);
      *g_after = 0;
      run(a);
    }
  }
  else if (PRE("export:")) export_to(c + 7);
  else if (IS("c-new")) {
    if (guard(c)) {
      Doc *d = doc_new();
      d->unit = D->unit;
      doc_commit(d);
      d->saved = d->iundo;
      set_doc(d);
      cam_go(cam_look(v3(1, -1.35, .95), v3(0, 0, 1)));
    }
  }
  else if (IS("c-open")) {
    if (guard(c)) ask_file(FK_OPEN, "");
  }
  else if (IS("c-import")) ask_file(FK_IMPORT, "");
  else if (IS("c-save")) {
    *g_after = 0;
    if (*D->path) save_to(D->path);
    else ask_file(FK_SAVE, "bcad");
  }
  else if (IS("c-saveas")) *g_after = 0, ask_file(FK_SAVE, "bcad");
  else if (IS("c-export")) {
    if (g_ed) feat_ok();
    if (g_sk) sketch_end();
    g_exbody = 0, g_seg = W.on ? EX_DRAW : 0, export_dialog();
  }
  else if (IS("c-quit")) {
    if (guard(c)) {
      g_quit = 1;
      luna_platform_request_close();
    }
  }
  else if (IS("c-undo")) undo(-1);
  else if (IS("c-redo")) undo(1);
  else if (IS("c-params")) params_dialog(1);
  else if (IS("c-unit")) set_unit(!D->unit), toast(D->unit ? _("Numbers without a unit are now inches") : _("Numbers without a unit are now mm"));
  else if (IS("c-density")) pop_open(g_view.x + g_view.w / 2 - 90, g_view.y + 60, A_DENSITY, _("Density g/cm³"), nf(D->density));
  else if (IS("c-mass")) mass_dialog();
  else if (IS("c-search")) {
    Buf o = {0};
    dlg_head(&o, _("Search commands"));
    dlg_in(&o, "", "d-a", "");
    buf_str(&o, "<div class=\"list\" id=\"slist\"></div>");
    g_ui |= 4;
    dlg_open(DL_SEARCH, &o, NULL, NULL, "d-a");
  }
  else if (IS("c-del")) {
    if (g_sk) sk_delete();
    else if (W.on) draw_delete();
    else if (!g_ed) {
      for (i = 0; i < g_nsel; i++) if (g_sel[i].kind == R_FEAT || g_sel[i].kind == R_REGION) {
          int k = doc_find(D, g_sel[i].f1);
          if (k >= 0) doc_del(D, k);
        }
        else if (g_sel[i].kind == R_FACE || g_sel[i].kind == R_BODY) {
          toast(_("Delete the step on the timeline to remove a body"));
          return;
        }
      g_nsel = 0;
      rebuild();
      commit();
    }
  }
  else if (IS("c-sketch")) {
    if (g_ed) feat_cancel();
    if (g_sk) return;
    for (i = 0; i < g_nsel; i++) if ((g_sel[i].kind >= R_XY && g_sel[i].kind <= R_YZ) || g_sel[i].kind == R_FACE || (g_sel[i].kind == R_FEAT && feat(g_sel[i].f1) && feat(g_sel[i].f1)->kind == F_PLANE)) {
        Frame q;
        if (!ref_plane(D, D->marker, &g_sel[i], &q)) continue;
        sketch_new(g_sel[i]);
        return;
      }
    g_nsel = 0;
    g_wait = 1;
    touch();
  }
  else if (IS("mode") && W.on) draw_end();
  else if (IS("c-sketchend") || IS("mode")) {
    if (g_sk) sketch_end();
  }
  else if (IS("c-cons")) {
    Sketch *s = S();
    if (!s) return;
    for (i = 0; i < g_npk; i++) if (ISE(g_pk[i])) s->e[~g_pk[i]].cons ^= 1;
    if (g_npk) sk_done();
    else toast(_("Choose the lines to make construction lines"));
  }
  else if (IS("c-draw")) {
    if (W.on) draw_end();
    else draw_begin();
  }
  else if (PRE("g-") && W.on) draw_cmd(c + 2);
  else if (IS("c-part")) ask_file(FK_PART, "");
  else if (IS("c-play")) play(!g_play);
  else if (IS("c-clash")) clash_dialog();
  else if (IS("c-parts")) parts_dialog();
  else if (IS("k-end")) K.tool == K_SPLINE ? spline_end() : tool_reset();
  else if (PRE("k-")) {
    if (g_sk) tool_set(atoi(c + 2));
  }
  else if (PRE("q-")) {
    if (!g_sk) return;
    K.con = atoi(c + 2);
    if (g_npk && K.con < C_DIST && g_npk >= con_need[K.con]) con_apply();
    else tool_set(K_CON);
  }
  else if (IS("n-25")) ask_file(FK_PART, "");
  else if (PRE("n-")) feat_new(CLAMP(atoi(c + 2), 1, F_KINDS - 2));
  else if (IS("e-ok")) feat_ok();
  else if (IS("e-no") || IS("e-no2")) {
    if (g_ed) feat_cancel();
  }
  else if (PRE("sl-") && g_ed) g_slot = atoi(c + 3), side_html();
  else if (PRE("sc-") && g_ed) {
    feat_ref_clear(feat(g_ed), g_slot = atoi(c + 3));
    doc_touch(D, doc_find(D, g_ed));
    changed(0);
    side_html();
  }
  else if (PRE("o-") && g_ed) {
    int a = 0, b = 0;
    if (sscanf(c, "o-%d-%d", &a, &b) == 2 && a < NOPT) {
      feat(g_ed)->opt[a] = b;
      doc_touch(D, doc_find(D, g_ed));
      changed(0);
      side_html();
    }
  }
  else if (PRE("t2-")) feat_edit((uint32_t)atoi(c + 3));
  else if (PRE("t-") || PRE("f-")) {
    if (g_dlg == DL_FILES) {
#ifndef _WIN32
      if (IS("f-up")) {
        char *s = strrchr(g_dir, '/');
        if (s) *(s == g_dir ? s + 1 : s) = 0;
        files_dialog(val("d-a"));
      }
      else if ((i = atoi(c + 2)) >= 0 && i < g_nfiles) {
        char p[1400];
        snprintf(p, sizeof p, "%.1000s%s%.255s", g_dir, g_dir[1] ? "/" : "", g_files[i]);
        if (p[strlen(p) - 1] == '/') {
          p[strlen(p) - 1] = 0;
          snprintf(g_dir, sizeof g_dir, "%.1023s", p);
          files_dialog(val("d-a"));
        }
        else if (g_fk >= FK_SAVE) luna_set_value(by_id("d-a"), g_files[i]);
        else {
          dlg_close();
          picked(p);
        }
      }
#endif
      return;
    }
    id = (uint32_t)strtoul(c + 2, NULL, 10);
    if (!feat(id)) return;
    if (id == last && g_now - lastt < .45) {
      last = 0;
      feat_edit(id);
      return;
    }
    last = id;
    lastt = g_now;
    if (g_ed) {                                              /* as an answer to the dialog */
      Feat *f = feat(g_ed);
      const FeatInfo *I = &feat_info[f->kind];
      if (id != g_ed && doc_find(D, id) < doc_find(D, g_ed) && I->slot[g_slot].key && I->slot[g_slot].kinds & BIT(FEAT)) {
        feat_ref(f, g_slot, mk_ref(R_FEAT, id));
        doc_touch(D, doc_find(D, g_ed));
        changed(0);
        side_html();
      }
      return;
    }
    if (g_wait && feat(id)->kind == F_PLANE) {
      sketch_new(mk_ref(R_FEAT, id));
      return;
    }
    if (g_sk) return;
    if (!(g_mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL | LUNA_MOD_SUPER))) g_nsel = 0;
    sel_toggle(mk_ref(R_FEAT, id));
    if (*feat(id)->err) toast(feat(id)->err);
  }
  else if (PRE("b-")) {
    id = (uint32_t)strtoul(c + 2, NULL, 10);
    if (g_ed) {
      Feat *f = feat(g_ed);
      const FeatInfo *I = &feat_info[f->kind];
      if (I->slot[g_slot].key && I->slot[g_slot].kinds & BIT(BODY)) {
        feat_ref(f, g_slot, mk_ref(R_BODY, id));
        doc_touch(D, doc_find(D, g_ed));
        if (!I->slot[g_slot].many) next_slot(f);
        changed(0);
        side_html();
      }
      return;
    }
    if (!(g_mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL | LUNA_MOD_SUPER))) g_nsel = 0;
    sel_toggle(mk_ref(R_BODY, id));
  }
  else if (PRE("e-") && isdigit((unsigned char)c[2])) {
    Feat *f = feat((uint32_t)strtoul(c + 2, NULL, 10));
    if (f) f->hide = !f->hide;
    if (!g_ed) commit();
    touch();
  }
  else if (PRE("h-")) {
    Look *l = doc_look(D, (uint32_t)strtoul(c + 2, NULL, 10));
    l->hide = !l->hide;
    if (!g_ed) commit();
    touch();
  }
  else if (PRE("y-")) {
    Look *l = doc_look(D, g_target);
    if (IS("y-name")) pop_open(g_mx, g_my, A_BNAME, _("Name"), l->name);
    else if (IS("y-hide")) l->hide = !l->hide, commit();
    else if (IS("y-only")) {
      const State *s = doc_state(D);
      for (i = 0; i < s->n; i++) doc_look(D, s->b[i].id)->hide = s->b[i].id != g_target;
      commit();
    }
    else if (IS("y-export")) g_exbody = g_target, g_seg = 0, export_dialog();
    else if (IS("y-color")) {
      static const uint32_t pal[] = { 0x8FA8C4, 0xC9A77C, 0x86B39B, 0xB79AC0, 0xC48A86, 0x8DB4BE, 0xB5B27F, 0xD9DCE1, 0x8A8F98, 0x3D4350, 0xD0453E, 0xE58A2B, 0xEBC43A, 0x55A860, 0x2F8F9D, 0x3A6FD0, 0x7A52C7, 0xD35D9C };
      Buf o = {0};
      dlg_head(&o, _("Body colour"));
      buf_str(&o, "<div class=\"segs\">");
      for (i = 0; i < COUNT(pal); i++) buf_fmt(&o, "<div class=\"cw%s\" id=\"cw-%06X\" onclick=\"cmd\" style=\"background:#%06X\"></div>", pal[i] == l->color ? " on" : "", pal[i], pal[i]);
      buf_str(&o, "</div>");
      dlg_open(DL_COLOR, &o, NULL, NULL, NULL);
    }
  }
  else if (PRE("cw-")) {
    doc_look(D, g_target)->color = (uint32_t)strtoul(c + 3, NULL, 16);
    dlg_close();
    commit();
  }
  else if (PRE("w-")) {
    int k = doc_find(D, g_target &= 0xFFFFF);
    Feat *f = feat(g_target);
    if (!f || g_ed || g_sk) return;
    if (IS("w-part")) ask_file(FK_PARTUP, "");
    else if (IS("w-psave")) ask_file(FK_PSAVE, "bcad");
    else if (IS("w-dup")) part_twin(k);
    else
    if (IS("w-edit")) feat_edit(g_target);
    else if (IS("w-plane")) feat_begin(g_target, 0);
    else if (IS("w-name")) pop_open(g_mx, g_my - 40, A_FNAME, _("Name"), f->name);
    else {
      if (IS("w-off")) f->off = !f->off, doc_touch(D, k);
      else if (IS("w-hide")) f->hide = !f->hide;
      else if (IS("w-roll")) D->marker = k + 1;
      else if (IS("w-rollend")) D->marker = D->nf;
      else if (IS("w-del")) doc_del(D, k), g_nsel = 0;
      else if (!doc_move(D, k, IS("w-left") ? k - 1 : k + 1)) toast(_("It cannot move, because steps next to it use it"));
      rebuild();
      commit();
    }
  }
  else if (IS("v-home")) cam_go(cam_fit(cam_look(v3(1, -1.35, .95), v3(0, 0, 1))));
  else if (IS("v-fit")) cam_go(cam_fit(C));
  else if (IS("v-top")) cam_go(cam_fit(cam_look(v3(0, 0, 1), v3(0, 1, 0))));
  else if (IS("v-front")) cam_go(cam_fit(cam_look(v3(0, -1, 0), v3(0, 0, 1))));
  else if (IS("v-right")) cam_go(cam_fit(cam_look(v3(1, 0, 0), v3(0, 0, 1))));
  else if (IS("v-persp")) g_persp = !g_persp, touch();
  else if (IS("v-mode")) g_mode = (g_mode + 1) % 4, touch();
  else if (PRE("v-mode-")) g_mode = atoi(c + 7), touch();
  else if (PRE("v-sec-")) {
    V3 lo, hi;
    i = atoi(c + 6);
    g_sec = g_sec == i ? -1 : i;
    if (g_sec >= 0 && bounds(&lo, &hi)) g_secat = g_sec == 0 ? (lo.x + hi.x) / 2 : g_sec == 1 ? (lo.y + hi.y) / 2 : (lo.z + hi.z) / 2;
    g_secflip = g_sec == 1;                                  /* open towards the usual view */
    touch();
  }
  else if (IS("v-sec")) run(g_sec < 0 ? "v-sec-1" : g_sec == 1 ? "v-sec-0" : g_sec == 0 ? "v-sec-2" : "v-sec-2");
  else if (IS("v-secflip")) g_secflip = !g_secflip, touch();
  else if (IS("v-grid")) g_grid = !g_grid, touch();
  else if (IS("v-snap")) g_snap = !g_snap, touch(), toast(g_snap ? _("Snapping to the grid") : _("Not snapping to the grid"));
  else if (IS("v-origin") || IS("v-origin2")) g_origin = !g_origin, touch();
  else if (IS("v-tree")) g_tree = !g_tree, show(E_TREE, g_tree), touch();
  else if (PRE("s-")) g_seg = atoi(c + 2), export_dialog();
  else if (IS("d-ok")) dlg_ok();
  else if (IS("d-no")) *g_after = 0, dlg_close();
  else if (IS("d-mid")) {
    dlg_close();
    D->saved = D->iundo;
    snprintf(c, sizeof c, "%s", g_after);
    *g_after = 0;
    run(c);
  }
}

/* ── frames ────────────────────────────────────────────────────────── */
static void overlay(void) {
  static const char *const nm[] = { "X", "Y", "Z" };
  static const uint32_t col[] = { 0xE0555C, 0x57B368, 0x6C8CFF };
  GizmoHandle h[4];
  V2 c = ax_mid();
  int i, k, n, ord[6];
  if (g_sk) draw_sketch();
  n = handles(h);
  for (i = 0; i < n; i++) {
    V2 a, b;
    int hot;
    char t[60];
    if (!handle_ends(&h[i], &a, &b)) continue;
    hot = (M.kind == M_HANDLE && M.h.ex == h[i].ex) || (!M.kind && seg_dist(v2(g_mx, g_my), a, b, NULL) < 9);
    {
      double dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy);
      uint32_t q = hot ? HOVER : ACCENT;
      dx /= l, dy /= l;
      ln(a, v2(b.x - dx * 12, b.y - dy * 12), 4, q, 1);
      tri2(b, v2(b.x - dx * 15 - dy * 7, b.y - dy * 15 + dx * 7), v2(b.x - dx * 15 + dy * 7, b.y - dy * 15 - dx * 7), q, 1);
      disc(a, 4, q, 1);
      snprintf(t, sizeof t, "%s %s", nf(in_unit(handle_val(&h[i]))), D->unit ? "in" : "mm");
      if (hot) label(b.x + dx * 34, b.y + dy * 18, t, 0xFFFFFF, -1, 0);
    }
  }
  if (M.kind == M_BOX && M.moved) {
    rect(fmin(M.x0, M.x), fmin(M.y0, M.y), fabs(M.x - M.x0), fabs(M.y - M.y0), FREEC, .14f);
    ln(v2(M.x0, M.y0), v2(M.x, M.y0), 1, FREEC, 1), ln(v2(M.x, M.y0), v2(M.x, M.y), 1, FREEC, 1), ln(v2(M.x, M.y), v2(M.x0, M.y), 1, FREEC, 1), ln(v2(M.x0, M.y), v2(M.x0, M.y0), 1, FREEC, 1);
  }
  disc(c, 52, 0x20242B, .55f);                               /* the axes, far ones first */
  for (i = 0; i < 6; i++) ord[i] = i;
  for (i = 0; i < 6; i++) for (k = i + 1; k < 6; k++) {
      double a = vdot(axis_dir(R_X + ord[i] % 3), C.z) * (ord[i] < 3 ? 1 : -1), b = vdot(axis_dir(R_X + ord[k] % 3), C.z) * (ord[k] < 3 ? 1 : -1);
      if (a > b) n = ord[i], ord[i] = ord[k], ord[k] = n;
    }
  for (i = 0; i < 6; i++) {
    int a = ord[i] % 3, pos = ord[i] < 3, hot = axis_at(g_mx, g_my) == ord[i];
    V3 d = vmul(axis_dir(R_X + a), pos ? 1 : -1);
    V2 p = v2(c.x + vdot(d, C.x) * AX_R, c.y - vdot(d, C.y) * AX_R);
    if (pos) ln(c, p, 2, col[a], .9f);
    disc(p, pos ? 9 : 7, hot ? 0xFFFFFF : col[a], pos || hot ? 1 : .45f);
    if (pos) text2(p.x, p.y, nm[a], 0x15181D, 1);
  }
}
static void status(char *o, size_t cap) {
  static const char *const hint[] = { "Click to select, drag points and lines. Double-click a dimension to change it", "Click the start. Type the length, Tab for the angle, Enter to confirm", "Click a corner. Type the width, Tab for the height, Enter to confirm", "Click the centre. Width, Tab, height, Enter", "Click the centre. Type the diameter and press Enter", "Click the start, the end and a point in between", "Click the centre, the start and the end", "Click the points in order. Enter to finish", "Click the centre. ↑↓ change the number of sides; type the diameter and press Enter", "Click both ends of the centre line and the width. Numbers can be typed as well", "Click where the point goes", "Click where the text goes", "Click the parts to remove", "Click the line to offset and type the distance", "Click a corner point and type the radius", "Click the edge to project", "Click a line, a circle or 2 points, then click where the number goes", "" };
  const Sketch *s = S();
  const Feat *f = feat(g_ed);
  *o = 0;
  if (W.on) draw_status(o, cap);
  else if (s) {
    if (K.tool == K_CON) {
      for (int i = 0; i < COUNT(cmds); i++) if (cmds[i].bar == 'q' && atoi(cmds[i].id + 2) == K.con) snprintf(o, cap, _("Constraint “%s”: click points or lines"), _(cmds[i].label));
    }
    else if (K.tool == K_POLY) snprintf(o, cap, _("Polygon with %d sides   %s"), g_sides, _(hint[K.tool]));
    else snprintf(o, cap, "%s", _(hint[K.tool]));
    snprintf(o + strlen(o), cap - strlen(o), s->bad ? _("    ● Some constraints contradict each other") : s->dof ? _("    ● Degrees of freedom left: %d") : _("    ● Fully constrained"), s->dof);
  }
  else if (g_wait) snprintf(o, cap, _("Click a plane or a flat face to sketch on"));
  else if (f && !*f->err && *f->note) snprintf(o, cap, "%s", f->note);
  else if (f) snprintf(o, cap, "%s", *f->err ? f->err : feat_info[f->kind].slot[g_slot].key ? _(feat_info[f->kind].slot[g_slot].label) : "");
  else if (g_nsel) sel_info(o, cap);
  else if (!D->nf) snprintf(o, cap, _("Start with Sketch or Box. Press S to search commands"));
  else snprintf(o, cap, _("Left or right drag turns, middle drag moves, the wheel zooms"));
}
static void ui_sync(void) {
  static char ts[2][500];
  static char *last[2];
  char t[2][500];
  int i, all = g_ui & 2;
  snprintf(t[0], 500, "%s%.300s", doc_changed(D) ? "● " : "", *D->path ? base_name(D->path) : _("Untitled"));
  status(t[1], 500);
  for (i = 0; i < 2; i++) if (all || strcmp(t[i], ts[i])) {
      luna_set_text(g_el[i ? E_STAT : E_TITLE], t[i]);
      if (!i) {
        char w[600];
        snprintf(w, sizeof w, "%s - " NAME, t[0]);
        luna_platform_set_title(w);
      }
      strcpy(ts[i], t[i]);
    }
  if (all) bar_html();
  for (i = 0; i < 2; i++) {
    Buf o = {0};
    buf_str(&o, "");
    if (i) line_html(&o);
    else tree_html(&o);
    if (all || !last[i] || strcmp(last[i], o.p)) {
      free(last[i]);
      last[i] = o.p;
      html(i ? E_LINE_ : E_TREE, o.p);
    }
    else free(o.p);
  }
}
static void script(void);
static void on_frame(double dt, void *ud) {
  int i, n, b;
  (void)dt;
  (void)ud;
  g_now = luna_platform_time();
  for (b = *g_shot && strlen(g_script) > 4000 ? 20 : 1; b > 0; b--) {      /* a long script goes on faster than the frames */
    if (*g_shot) {
      g_scripted = 1;
      script();
      g_scripted = 0;
    }
    n = g_ncmd;
    for (i = 0; i < n; i++) {
      char c[1100];
      strcpy(c, g_cmds[i]);
      run(c);
    }
    if (n) {
      memmove(g_cmds, g_cmds + n, sizeof g_cmds[0] * (size_t)(g_ncmd - n));
      g_ncmd -= n;
    }
  }
  if (g_ed) side_sync();
  if (g_dirty_at && g_now >= g_dirty_at) {
    g_dirty_at = 0;
    rebuild();
  }
  if (g_dlg == DL_SEARCH) search_list();
  if (g_play > 0) play_step();
  if (W.on) draw_sync();
  cam_step();
  if (T.on && T.n == 1 && !T.dead && !M.moved && M.kind && g_now - T.t > .6) {
    T.dead = 1;
    M.kind = M_NONE;
    context(T.x, T.y);
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  if (g_ui & 3) {
    if (g_ed) side_sync();
    ui_sync();
    g_ui &= 4;
  }
  if ((T.on && !T.dead) || g_toast_end || g_dirty_at || g_turn >= 0 || g_play > 0 || g_frames < 6 || *g_shot) redraw();
}
static void on_render(int fw, int fh, void *ud) {
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw, g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  g_view = el_box(g_el[E_VIEW]);
  if (g_fit && g_view.w > 50) {
    g_fit = 0;
    C = cam_fit(cam_look(v3(1, -1.35, .95), v3(0, 0, 1)));
    g_turn = -1;
  }
  luna_invalidate_gl_state();
  g_nv = 0;
  if (g_view.w > 10 && g_view.h > 10 && G.ok && !W.on) scene();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glClearColor(.16f, .17f, .19f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  if (g_view.w > 10 && g_view.h > 10) {
    static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
    int i, x0 = (int)(g_view.x * g_px + .5f), y0 = (int)(g_view.y * g_px + .5f), w = (int)(g_view.w * g_px + .5f), h = (int)(g_view.h * g_px + .5f);
    if (G.ok && !W.on) {
      Vtx *v = vtx(6);
      for (i = 0; i < 6; i++) v[i] = (Vtx) { (float)(x0 + g_rw * k[i][0]), (float)(y0 + g_rh * k[i][1]), (float)k[i][0], (float)(1 - k[i][1]), { 255, 255, 255, 255 }, 2 };
      g_curtex = g_rtex;
      flush();
      g_curtex = 0;
    }
    luna_p_glEnable(GL_SCISSOR_TEST);
    luna_p_glScissor(x0, fh - y0 - h, w, h);
    if (W.on) draw_paper();
    else overlay();
    flush();
    luna_p_glDisable(GL_SCISSOR_TEST);
  }
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  {                                                          /* browsers send letters only where text is expected */
    static int was;
    const char *a, *b;
    int want = g_sk && !g_dlg && !g_popon && !g_touched && fields(&a, &b) > 0;
    if (typing()) was = 0;
    else if (want != was) luna_text_input(want, (float)g_mx, (float)g_my, 1, 16), was = want;
  }
  g_frames++;
  if (*g_shot && g_script_end && g_frames == g_script_end + 20) luna_request_screenshot(g_shot);
  luna_flush_pending_screenshot();
  if (*g_shot && g_script_end && g_frames > g_script_end + 24) exit(0);
}
static int on_close(void *ud) {
  (void)ud;
  if (g_quit || !doc_changed(D)) return 1;
  post("c-quit");
  return 0;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  int i;
  (void)ud;
  for (i = 0; i < n; i++) {
    snprintf(c, sizeof c, "import:%s", p[i]);
    if (same_ext(p[i], "bcad")) snprintf(c, sizeof c, "open:%s", p[i]);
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
  int i;
  (void)ud;
  luna_register_js_handler("cmd", on_cmd);
  luna_wire_onclick_handlers();
  for (i = 0; i < E_COUNT; i++) {
    g_el[i] = by_id(el_id[i]);
    luna_dom_track(&g_el[i]);
  }
  if (luna_window_width < 760) {
    g_tree = 0;
    show(E_TREE, 0);
  }
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(360, 360, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_arg) {
    if (same_ext(g_arg, "bcad")) open_file(g_arg);
    else import_file(g_arg);
  }
  g_ui = 3;
}
/* BC_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,button[,mods]]] click or drag | %%x,y double click | @x,y hover | =id,text | text>file: the document */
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
    on_key(k, 0, LUNA_PRESS, m, NULL);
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
  else if (*t == '@') {
    sscanf(t + 1, "%f,%f", &a[0], &a[1]);
    on_move(a[0], a[1], NULL);
  }
  else if (*t == '%') {
    int k, two = t[1] == '%';
    sscanf(t + 1 + two, "%f,%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]);
    for (k = 0; k <= two; k++) {
      on_move(a[0], a[1], NULL);
      if (!two) g_lastup = 0;
      on_button((int)a[4], LUNA_PRESS, (int)a[5], a[0], a[1], NULL);
      if (a[2] >= 0) {
        on_move((a[0] + a[2]) / 2, (a[1] + a[3]) / 2, NULL);
        on_move(a[2], a[3], NULL);
        a[0] = a[2], a[1] = a[3];
      }
      on_button((int)a[4], LUNA_RELEASE, (int)a[5], a[0], a[1], NULL);
    }
  }
  else if (!strncmp(t, "text>", 5)) {
    char *q = doc_text(D);
    file_write(t + 5, q, strlen(q));
    free(q);
  }
  else post(t);
}

static const char css[] =
  ":root{--bg:#23262c;--bg2:#2d3138;--bg3:#3c424c;--line:#16181c;--fg:#e6e9ee;--dim:#98a1ae;--accent:#e59a2f}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:12px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}.ic{font-size:13px}"
  "#top{height:36px;flex-shrink:0;background:var(--bg);display:flex;align-items:center;padding:0 8px;gap:1px;overflow:hidden}"
  ".logo{width:24px;height:24px;border-radius:6px;background:var(--accent);color:#1b1d21;font-weight:700;display:flex;align-items:center;justify-content:center;margin-right:6px;font-size:12px;flex-shrink:0}"
  ".tab{height:26px;padding:0 10px;border-radius:5px;display:flex;align-items:center;cursor:pointer;white-space:nowrap;flex-shrink:0;font-size:13px}.tab:hover,.tb:hover{background:var(--bg3)}"
  ".tb{width:30px;height:26px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}#title{flex:1;min-width:0;text-align:center;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
  ".exp{height:26px;padding:0 13px;border-radius:13px;background:var(--accent);color:#1b1d21;display:flex;align-items:center;cursor:pointer;flex-shrink:0;margin-left:6px;font-weight:700}.exp:hover{background:#f3b357}"
  "#tools{height:52px;flex-shrink:0;background:var(--bg2);border-top:1px solid var(--line);border-bottom:1px solid var(--line);display:flex;align-items:center}#bar{flex:1;min-width:0;height:50px;display:flex;align-items:center;padding:0 6px;gap:1px;overflow-x:auto;overflow-y:hidden}"
  ".bb{min-width:42px;height:44px;padding:0 4px;border-radius:6px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:3px;cursor:pointer;flex-shrink:0}.bb .ic{font-size:16px}.bl{font-size:10px;color:var(--dim);white-space:nowrap}.bb:hover,.q:hover{background:var(--bg3)}.bb.on,.q.on{background:var(--accent);color:#1b1d21}.bb.on .bl{color:#1b1d21}"
  ".qs{display:flex;flex-wrap:wrap;gap:2px;width:300px;height:46px;flex-shrink:0;align-content:center}.q{height:21px;padding:0 6px;border-radius:4px;display:flex;align-items:center;cursor:pointer;flex-shrink:0;white-space:nowrap;font-size:10.5px;background:var(--bg)}.vs{width:1px;height:30px;background:#464c57;margin:0 5px;flex-shrink:0}"
  "#mode{height:34px;margin:0 8px;padding:0 11px;border-radius:7px;background:#3f9c5a;color:#fff;font-weight:700;display:flex;align-items:center;gap:7px;cursor:pointer;flex-shrink:0;white-space:nowrap}#mode:hover{background:#4db36b}"
  "#view{flex:1;min-height:0;position:relative}#tree{position:absolute;left:8px;top:8px;width:206px;max-height:80%;background:rgba(35,38,44,.93);border:1px solid #3c424c;border-radius:8px;padding:5px;overflow-y:auto;overflow-x:hidden}"
  ".rw{height:25px;display:flex;align-items:center;border-radius:5px}.rw:hover{background:var(--bg3)}.rw.on{background:#5b4526}.rw.hid .ml{color:#6f7784}.rw.err .ml{color:#ff7b7b}.rl{flex:1;min-width:0;height:25px;display:flex;align-items:center;gap:7px;padding:0 6px;cursor:pointer;overflow:hidden}.rl .ic{width:15px;font-size:11px;color:var(--dim);text-align:center;flex-shrink:0}.ey{width:26px;height:25px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--dim)}.ey .ic{font-size:11px}.ey:hover{color:#fff}.rh{color:var(--dim);font-size:11px;padding:7px 6px 3px 6px}.sw{width:13px;height:13px;border-radius:3px;margin:0 1px;flex-shrink:0}"
  "#side{position:absolute;right:8px;top:8px;width:262px;background:var(--bg);border:1px solid #464c57;border-radius:10px;box-shadow:0 8px 26px rgba(0,0,0,.4)}.st{height:38px;flex-shrink:0;display:flex;align-items:center;gap:8px;padding:0 6px 0 12px;font-size:14px;font-weight:700;border-bottom:1px solid var(--line)}#sbody{padding:8px 12px;overflow-y:auto;overflow-x:hidden}"
  ".fl{color:var(--dim);font-size:11px;padding:7px 0 4px 0}.slot{height:30px;border-radius:6px;background:#191b1f;border:1px solid #191b1f;display:flex;align-items:center;gap:8px;padding:0 3px 0 9px;cursor:pointer;overflow:hidden}.slot.on{border:1px solid var(--accent)}.slot .ic{font-size:11px;color:var(--dim)}.slot.on .ic{color:var(--accent)}.x{width:24px}"
  ".fr{display:flex;align-items:center;gap:6px;margin-top:6px;height:28px}.fk{width:72px;color:var(--dim);font-size:11px;flex-shrink:0}.fi{flex:1;min-width:0;width:80px;height:28px;background:#191b1f;border:1px solid #191b1f;border-radius:6px;color:var(--fg);font-size:13px;padding:0 8px}.fi:focus{border:1px solid var(--accent)}.fv{width:62px;font-size:11px;color:var(--dim);white-space:nowrap;overflow:hidden;flex-shrink:0;text-align:right}"
  "#serr{color:#ff8585;line-height:17px;padding-top:8px}.sr{display:flex;gap:8px;justify-content:flex-end;padding:8px 12px 12px 12px;flex-shrink:0}.sg{height:26px;padding:0 9px;border-radius:5px;background:var(--bg2);display:flex;align-items:center;justify-content:center;cursor:pointer;white-space:nowrap;font-size:11px}.sg:hover{background:var(--bg3)}.sg.on{background:var(--accent);color:#1b1d21;font-weight:700}"
  "#time{height:42px;flex-shrink:0;background:var(--bg);border-top:1px solid var(--line);display:flex;align-items:center}#line{flex:1;min-width:0;height:42px;display:flex;align-items:center;gap:3px;padding:0 8px;overflow-x:auto;overflow-y:hidden}.h{width:32px;height:30px;border-radius:5px;background:var(--bg2);display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}.h:hover{background:var(--bg3)}.h.on{background:var(--accent);color:#1b1d21}.h.dim{opacity:.4}.h.err{background:#7a2c2c}.mkr{width:4px;height:32px;border-radius:2px;background:#5aaeff;flex-shrink:0}.tip{color:var(--dim)}"
  "#bottom{height:26px;flex-shrink:0;background:var(--bg);border-top:1px solid var(--line);display:flex;align-items:center;padding:0 6px;gap:2px;color:var(--dim)}#stat{flex:1;min-width:0;white-space:nowrap;overflow:hidden;padding-left:6px;color:#c4cbd5}.b{min-width:26px;height:20px;padding:0 6px;border-radius:4px;display:flex;align-items:center;gap:5px;justify-content:center;cursor:pointer;flex-shrink:0;white-space:nowrap;font-size:11px}.b:hover{background:var(--bg3)}.b .ic{font-size:11px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#2d3138;border:1px solid #4a515d;border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.5);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:26px;display:flex;align-items:center;gap:7px;padding:0 9px 0 6px;border-radius:5px;cursor:pointer;white-space:nowrap}.mi:hover,.mi.cur{background:var(--accent);color:#1b1d21}.mi .ic{width:15px;text-align:center;font-size:11px;flex-shrink:0}.ml{flex:1;min-width:0;overflow:hidden;white-space:nowrap}.mk{color:#8d96a4;font-size:11px}.sep{height:1px;background:#4a515d;margin:4px 6px}"
  "#pop{position:absolute;left:0;top:0;height:34px;display:flex;align-items:center;gap:7px;background:#191b1f;border:1px solid var(--accent);border-radius:7px;padding:0 5px 0 9px;z-index:40}.pl{color:var(--dim);white-space:nowrap}.pi{width:110px;height:26px;background:#2d3138;border:none;border-radius:5px;color:var(--fg);font-size:14px;padding:0 7px}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(0,0,0,.45);display:flex;align-items:center;justify-content:center;z-index:60}#dlg{width:460px;max-width:96%;background:#2d3138;border-radius:12px;box-shadow:0 14px 44px rgba(0,0,0,.5);padding:20px;display:flex;flex-direction:column;gap:12px}"
  ".dt{font-size:16px;font-weight:700}.dm{line-height:20px;font-size:13px}.dl{color:#a9b2bf;line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:8px;margin-bottom:6px;align-items:center}.di{width:100%;height:32px;border:1px solid #4f5764;border-radius:6px;padding:0 9px;background:#191b1f;color:var(--fg);font-size:14px}.di:focus{border:1px solid var(--accent)}.pn{width:130px;flex-shrink:0}.pv{width:70px;flex-shrink:0;color:var(--dim);text-align:right;overflow:hidden}"
  ".segs{display:flex;gap:5px;flex-wrap:wrap}.seg{height:28px;padding:0 13px;border-radius:14px;border:1px solid #4f5764;display:flex;align-items:center;cursor:pointer}.seg:hover{background:var(--bg3)}.seg.on{background:var(--accent);border-color:var(--accent);color:#1b1d21;font-weight:700}.cw{width:38px;height:38px;border-radius:8px;cursor:pointer;border:2px solid #2d3138}.cw:hover,.cw.on{border:2px solid #fff}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;padding-top:4px}.btn{height:30px;padding:0 15px;border-radius:7px;border:1px solid #4f5764;display:flex;align-items:center;cursor:pointer;white-space:nowrap}.btn:hover{background:var(--bg3)}.pri{background:var(--accent);color:#1b1d21;border-color:var(--accent);font-weight:700}.pri:hover{background:#f3b357}"
  ".list{height:260px;overflow-y:auto;overflow-x:hidden;border:1px solid #4f5764;border-radius:6px;padding:4px}.pr{padding:8px}"
  "#toast{position:absolute;left:0;bottom:84px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#101215;color:#fff;display:flex;align-items:center;white-space:nowrap;border:1px solid #4f5764}"
  ".nar{display:none}@media (max-width:760px){.mk,.tab,.logo{display:none}.nar{display:flex}#side{left:8px;right:8px;top:auto;bottom:8px;width:auto}.wide{display:none}}";
static char *page(void) {
  Buf o = {0};
  int i;
  buf_fmt(&o, "<!DOCTYPE html><html><head><title>" NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div class=\"logo\">bC</div><div class=\"tb nar\" id=\"p-burger\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", ic(0xf0c9));
  for (i = 0; i < COUNT(top_menus); i++) buf_fmt(&o, "<div class=\"tab\" id=\"p-%s\" onclick=\"cmd\">%s</div>", top_menus[i][0], top_menus[i][1]);
  buf_fmt(&o, "<div id=\"title\" translate=\"no\"></div><div class=\"tb\" id=\"c-search\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-save\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"exp\" id=\"c-export\" onclick=\"cmd\">Export</div></div>", _("Search commands (S)"), ic(0xf002), _("Undo"), ic(0xf0e2), _("Redo"), ic(0xf01e), _("Save"), ic(0xf0c7));
  buf_fmt(&o, "<div id=\"tools\"><div id=\"bar\"></div><div id=\"mode\" class=\"off\" onclick=\"cmd\"><span class=\"ic\">%s</span>Quit</div></div><div id=\"view\"><div id=\"tree\"></div><div id=\"side\" class=\"off\"></div></div><div id=\"time\"><div id=\"line\"></div></div>", ic(0xf00c));
  buf_fmt(&o, "<div id=\"bottom\"><div id=\"stat\" translate=\"no\"></div><div class=\"b\" id=\"v-home\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-fit\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-mode\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-sec\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-persp\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-grid\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"v-tree\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div></div></div>", _("Home"), ic(0xf015), _("Show everything (F6)"), ic(0xf065), _("Display mode"), ic(0xf1b2), _("Section"), ic(0xf042), _("Perspective"), ic(0xf06e), _("Grid"), ic(0xf00a), _("Browser"), ic(0xf03a));
  buf_str(&o, "<div id=\"menu\" class=\"off\"></div><div id=\"pop\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  lang_start(NULL);
  text_tr = lang_tr;
  static char *h;
  LunaAppConfig c;
  font_loader = ui_font;
  if (!D) {
    D = doc_new();
    doc_commit(D);
    D->saved = D->iundo;
  }
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = NAME;
  c.width = 1280;
  c.height = 820;
  if (*g_shot && getenv("BC_SIZE")) sscanf(getenv("BC_SIZE"), "%dx%d", &c.width, &c.height);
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
static void jstr(Buf *o, const char *s) {
  buf_str(o, "\"");
  for (; *s; s++) if (*s == '"' || *s == '\\') buf_fmt(o, "\\%c", *s);
    else if ((unsigned char)*s < 32) buf_str(o, " ");
    else buf_add(o, s, 1);
  buf_str(o, "\"");
}
static char *doc_info(int refs, int clash) {                            /* everything measurable, as JSON */
  static const char *const kind[] = { "plane", "cylinder", "cone", "sphere", "torus", "free" };
  const State *s = doc_state(D);
  Buf o = {0};
  double sum = 0;
  int i, k;
  buf_fmt(&o, "{\n\"unit\": \"%s\", \"density_g_cm3\": %g,\n\"parameters\": [", D->unit ? "in" : "mm", D->density);
  for (i = 0; i < D->npar; i++) {
    buf_str(&o, i ? ", {\"name\": " : "{\"name\": ");
    jstr(&o, D->par[i].name);
    buf_str(&o, ", \"expression\": ");
    jstr(&o, D->par[i].ex);
    buf_fmt(&o, ", \"value\": %.9g}", D->par[i].v);
  }
  buf_str(&o, "],\n\"features\": [");
  for (i = 0; i < D->nf; i++) {
    const Feat *f = &D->f[i];
    buf_fmt(&o, "%s\n  {\"id\": %u, \"kind\": \"%s\", \"name\": ", i ? "," : "", f->id, feat_info[f->kind].id);
    jstr(&o, f->name);
    if (f->off) buf_str(&o, ", \"suppressed\": true");
    if (*f->note) buf_str(&o, ", \"note\": "), jstr(&o, f->note);
    if (f->sk) buf_fmt(&o, ", \"degrees_of_freedom\": %d, \"closed_areas\": %d", f->sk->dof, areas(f)->n);
    if (*f->err) {
      buf_str(&o, ", \"error\": ");
      jstr(&o, f->err);
    }
    buf_str(&o, "}");
  }
  buf_str(&o, "],\n\"bodies\": [");
  for (i = 0; i < s->n; i++) {
    Mass m = mesh_mass(s->b[i].m);
    const Topo *t = mesh_topo(s->b[i].m);
    buf_fmt(&o, "%s\n  {\"id\": %u, \"name\": ", i ? "," : "", s->b[i].id);
    jstr(&o, doc_look(D, s->b[i].id)->name);
    buf_fmt(&o, ", \"closed\": %s, \"volume_mm3\": %.9g, \"area_mm2\": %.9g, \"mass_g\": %.6g", m.solid ? "true" : "false", m.vol, m.area, m.vol / 1000 * D->density);
    buf_fmt(&o, ", \"min\": [%.6g, %.6g, %.6g], \"max\": [%.6g, %.6g, %.6g], \"centre_of_mass\": [%.6g, %.6g, %.6g], \"faces\": %d, \"edges\": %d", m.lo.x, m.lo.y, m.lo.z, m.hi.x, m.hi.y, m.hi.z, m.c.x, m.c.y, m.c.z, t->nf, t->ne);
    sum += m.vol / 1000 * D->density;
    if (refs) {
      buf_str(&o, ",\n   \"face_refs\": [");
      for (k = 0; k < t->nf; k++) {
        const Surf *q = &s->b[i].m->s[t->f[k].s];
        Ref r = ref_of_face(&s->b[i], k);
        buf_fmt(&o, "%s\n    {\"ref\": \"", k ? "," : "");
        ref_text(&o, &r);
        buf_fmt(&o, "\", \"surface\": \"%s\", \"area\": %.6g, \"normal\": [%.4g, %.4g, %.4g]", kind[q->kind], t->f[k].area, r.n.x, r.n.y, r.n.z);
        if (q->kind == SF_CYL) buf_fmt(&o, ", \"radius\": %.6g", q->r);
        buf_str(&o, "}");
      }
      buf_str(&o, "],\n   \"edge_refs\": [");
      for (k = 0; k < t->ne; k++) {
        Ref r = ref_of_edge(&s->b[i], k);
        if (k) buf_str(&o, ",");
        buf_str(&o, "\n    {\"ref\": \"");
        ref_text(&o, &r);
        buf_fmt(&o, "\", \"length\": %.6g, \"middle\": [%.6g, %.6g, %.6g]", t->e[k].len, r.p.x, r.p.y, r.p.z);
        if (t->e[k].circle) buf_fmt(&o, ", \"radius\": %.6g", t->e[k].r);
        if (t->e[k].smooth) buf_str(&o, ", \"smooth\": true");
        buf_str(&o, "}");
      }
      buf_str(&o, "]");
    }
    buf_str(&o, "}");
  }
  if (clash) {
    PartRow *p;
    Clash *c;
    int n = doc_parts(D, &p);
    buf_str(&o, "],\n\"parts\": [");
    for (i = 0; i < n; i++) {
      buf_str(&o, i ? ",\n  {\"name\": " : "\n  {\"name\": ");
      jstr(&o, p[i].name);
      buf_fmt(&o, ", \"count\": %d, \"mass_g\": %.6g}", p[i].n, p[i].m.vol / 1000 * D->density);
    }
    free(p);
    n = doc_clash(D, &c);
    buf_str(&o, "],\n\"interferences\": [");
    for (i = 0; i < n; i++) {
      buf_str(&o, i ? ",\n  {\"a\": " : "\n  {\"a\": ");
      jstr(&o, doc_look(D, c[i].a)->name);
      buf_str(&o, ", \"b\": ");
      jstr(&o, doc_look(D, c[i].b)->name);
      buf_fmt(&o, ", \"bodies\": [%u, %u], \"volume_mm3\": %.6g, \"centre\": [%.6g, %.6g, %.6g]}", c[i].a, c[i].b, c[i].vol, c[i].at.x, c[i].at.y, c[i].at.z);
    }
    free(c);
  }
  buf_fmt(&o, "],\n\"mass_g\": %.6g\n}\n", sum);
  return o.p;
}
static void format_help(void) {                              /* the file format, with every step and what it takes */
  static const char *const rk[] = { "", "face", "edge", "body", "region", "feature", "xy", "xz", "yz", "x", "y", "z", "line" };
  int i, k, j;
  puts("A .bcad file is plain text (UTF-8), Z up, one statement per line. Steps run from top to bottom.\n"
       "bcad 1                      first line\n"
       "unit mm|in                  unit of numbers without one\n"
       "density 7.85                g/cm3\n"
       "param NAME EXPRESSION       e.g. param width 80 mm; use names in any value: width / 2 + 5 mm\n"
       "body ID \"name\" RRGGBB       optional name and colour of a body\n"
       "KIND ID \"name\"              a step: a unique number, then indented lines, then a line `end`. Bodies get the ID of the step that made them.\n"
       "\nReferences\n"
       "xy xz yz | x y z            planes and axes of the origin\n"
       "face BODY X Y Z             the face nearest to a point on it (mm)\n"
       "edge BODY X Y Z             the edge nearest to its middle point\n"
       "body BODY | feature STEP    a body, or a whole sketch / plane / step\n"
       "region SKETCH U V           the closed area of a sketch around the point U V\n"
       "line SKETCH N               line number N of a sketch (as an axis)\n"
       "`bcad --refs FILE` lists every face and edge with its reference.\n"
       "\nsketch: `plane REF` (xz has U = X, V = Z; a face pointing up or down has U = X, a wall has U level and V up; U V = 0 0 is the\n"
       "world origin dropped onto the plane; extrusions go along the normal of the plane: xy +Z, xz -Y, yz +X, faces outwards), then points, curves and constraints, all numbered from 0 in their order\n"
       "  p U V [fix]\n"
       "  [construction] line P P | circle P RADIUS | arc CENTRE FROM TO (counter-clockwise) | spline P P ... | point P | text P HEIGHT \"text\"\n"
       "  constrain KIND A B C [\"EXPRESSION\" LABEL_U LABEL_V]     operands p0 (point), e0 (curve) or -");
  for (i = 0; i < C_KINDS; i++) printf("%s%s", i ? " " : "  KIND: ", con_word[i]);
  puts("\n  the kinds from `distance` on take an expression, e.g. constrain diameter e0 - - \"width / 2\" 20 20\n\nSteps (value = default; words separated by |)");
  for (i = 1; i < F_MESH; i++) {
    const FeatInfo *I = &feat_info[i];
    if (i == F_PART) puts("(a part is another model inside this one: `file \"arm.bcad\"` (also step, stl, obj) next to this file, or the model itself, each of its lines after `  | `.\n"
                          " Its bodies are ID, ID + 1048576, ... A joint moves the part of `moving`, with all that is joined to it, onto `fixed`: faces, circles, axes.\n"
                          " In a joint X Y Z of a face or an edge are coordinates of the part itself, as in its own file, not of the assembly.)");
    printf("%s\n", I->id);
    for (k = 0; k < NEX; k++) if (I->ex[k].key) printf("  %s %s\n", I->ex[k].key, I->ex[k].def);
    for (k = 0; k < NOPT; k++) if (I->opt[k].key) printf("  %s %s\n", I->opt[k].key, I->opt[k].words);
    for (k = 0; k < 3; k++) if (I->slot[k].key) {
        printf("  %s REF%s:", I->slot[k].key, I->slot[k].many ? " (repeat the line for more)" : "");
        for (j = 1; j < COUNT(rk); j++) if (I->slot[k].kinds & 1 << j) printf(" %s", rk[j]);
        puts("");
      }
  }
  puts("(threads: `style model` cuts them, `style cosmetic` only names them; a drawing always shows them as thin lines with their name, e.g. M6)\n"
       "(sheet metal: a sheet, or any plate of even thickness, then flanges along edges of it, holes, and unfold last for the flat pattern)\n"
       "\ndrawing                     how the sheet of `--convert x.pdf` looks; without it all is automatic. Ends with `end`\n"
       "  paper auto|a4|a3|a2|a1\n  scale NUMBER              0.5 is 1 : 2\n  section none|front|right|top EXPRESSION     where it is cut; without one in the middle\n"
       "  hidden yes|no | picture yes|no | centre yes|no | parts yes|no\n  title \"text\" | number \"text\" | by \"text\" | note \"text\"\n"
       "  move front|top|right|section|picture X Y    mm on the paper\n"
       "  dimensions auto|own       own: only the following\n"
       "  dim horizontal|vertical|aligned|diameter|radius|angle|note VIEW X Y \"text\"      X Y: the number, from the middle of the view, mm on the paper; <> stands for the value\n"
       "    from low|high|middle|left|right|foot edge BODY X Y Z      or: from point X Y Z\n"
       "    to ...                  the other end, where there is one. left and right: ends of a line, sides of a circle; foot: square to the first");
}
static int app_main(int argc, char **argv) {
  lang_start(NULL);
  text_tr = lang_tr;
  char err[400] = "";
  int i, refs = 0, inf = 0, nout = 0, nset = 0, rc = 0, clash = 0;
  double play = -1;
  const char *in = NULL, *s, *out[16], *set[64];
  font_loader = disk_font;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help")) {
      puts(_("bcad [MODEL.bcad]\nbcad --convert IN OUT...      (bcad step fcstd brep stl 3mf obj glb gltf fbx dae 3ds blend ply off dxf → step stl 3mf obj glb gltf fbx dae blend ply off svg pdf png dxf bcad)\nbcad --info MODEL.bcad        volume, mass, size and errors as JSON\nbcad --refs MODEL.bcad        also the names of faces and edges (references for .bcad)\nbcad --clash MODEL.bcad       --info with the parts list and the clashes between parts\nbcad --format                 how .bcad files are written\n  --set NAME=EXPR             change a parameter before converting or printing\n  --drawing                   png and dxf as drawings with dimensions as well (svg and pdf always are)\n  --play 0..1                 put mates with a motion between their start (0) and end (1)\n  --view iso|top|front|right|back|left|bottom   the view for png\nbcad --shot OUT.png [MODEL.bcad]"));
      return 0;
    }
    if (!strcmp(argv[i], "--format")) {
      format_help();
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (!strcmp(argv[i], "--set") && i + 1 < argc) {
      if (nset < 64) set[nset++] = argv[++i];
    }
    else if (!strcmp(argv[i], "--view") && i + 1 < argc) {
      s = argv[++i];
      picture_from = !strcmp(s, "top") ? v3(0, 0, 1) : !strcmp(s, "bottom") ? v3(0, 0, -1) : !strcmp(s, "front") ? v3(0, -1, 0) : !strcmp(s, "back") ? v3(0, 1, 0) : !strcmp(s, "right") ? v3(1, 0, 0) : !strcmp(s, "left") ? v3(-1, 0, 0) : picture_from;
    }
    else if (!strcmp(argv[i], "--info") || !strcmp(argv[i], "--refs")) inf |= 1, refs |= argv[i][2] == 'r';
    else if (!strcmp(argv[i], "--drawing")) export_drawing = 1;
    else if (!strcmp(argv[i], "--clash")) inf |= 1, clash = 1;
    else if (!strcmp(argv[i], "--play") && i + 1 < argc) play = atof(argv[++i]);
    else if (!strcmp(argv[i], "--convert")) inf |= 2;
    else if (argv[i][0] == '-' && argv[i][1] == '-') {
      fprintf(stderr, _("Unknown option: %s\n"), argv[i]);
      return 2;
    }
    else if (argv[i][0] == '-' && argv[i][1]) continue;      /* what the system adds */
    else if (!in) in = argv[i];
    else if (nout < 16) out[nout++] = argv[i];
  }
  if (inf) {
    if (!in || (inf & 2 && !nout)) {
      fputs(_("No file given (--help)\n"), stderr);
      return 2;
    }
    if (!(D = doc_open(in, err, sizeof err))) {
      fprintf(stderr, "%s\n", err);
      return 1;
    }
    if (*err) fprintf(stderr, "%s\n", err), *err = 0;        /* read, with a remark */
    for (i = 0; i < nset; i++) {
      char n[32];
      s = strchr(set[i], '=');
      if (s) snprintf(n, sizeof n, "%.*s", (int)MIN(s - set[i], 31), set[i]);
      if (!s || !doc_set_param(D, n, s + 1)) {
        fprintf(stderr, _("Not of the form --set NAME=EXPR: %s\n"), set[i]);
        return 2;
      }
      doc_touch(D, 0);
    }
    if (play >= 0) D->playing = 1, D->play = play, doc_touch(D, 0);
    doc_rebuild(D);
    for (i = 0; i < D->npar; i++) if (*D->par[i].err) fprintf(stderr, "%s: %s\n", D->par[i].name, D->par[i].err), rc = 1;
    for (i = 0; i < D->marker; i++) if (*D->f[i].err) fprintf(stderr, "%s (%u): %s\n", D->f[i].name, D->f[i].id, D->f[i].err), rc = 1;
    for (i = 0; i < nout; i++) {
      int ok = doc_export(D, out[i], 0, err, sizeof err);
      if (*err) fprintf(stderr, "%s\n", err), *err = 0;
      if (!ok) return 1;
    }
    if (inf & 1) {
      char *t = doc_info(refs, clash);
      fputs(t, stdout);
      free(t);
    }
    return rc;
  }
  if (in) full_path(in, g_arg, sizeof g_arg);
  if ((s = getenv("BC_UI"))) g_script = s;
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
