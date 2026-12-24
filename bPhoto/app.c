/*
 * bPhoto
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * app.c - bPhoto: the application.  Menus, panels and dialogs are luna-ui HTML/CSS; the canvas and what the
 * tools show on it are drawn here with OpenGL.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef LUNA_UI_SHARED_CLIENT
#define LUNA_UI_IMPLEMENTATION
#endif
#define LUNA_UI_NANOSVG                   /* four of the tool icons are SVG */
#include "luna-ui.h"
#define Rect PhRect                      /* the macOS headers have names of their own */
#include "ph.h"
#include <math.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <direct.h>
#include <shellapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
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
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0            /* not in the Windows headers */
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif
#define ACCENT 0x4C9BFFu
#define PIf 3.14159265f

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct {
  float x, y, w, h;
} Box;
enum { T_MOVE, T_MARQ, T_ELL, T_LASSO, T_POLY, T_WAND, T_CROP, T_PICK, T_SPOT, T_HEAL, T_BRUSH, T_PENCIL, T_CLONE, T_ERASER, T_BUCKET, T_GRAD, T_BLUR, T_SHARP, T_SMUDGE, T_DODGE, T_BURN, T_SPONGE, T_PEN, T_PSEL, T_TEXT, T_SHAPE, T_HAND, T_ZOOM, T_COUNT };
static Doc *D, *g_docs[16];
static int g_export_profile = PF_SRGB;
static const char *const color_modes[] = { "RGB 8 ビット", "RGB 16 ビット", "CMYK 8 ビット" };
static int g_nd;
static char g_arg[1024], g_shot[1024], g_script[4096], g_dir[1024];
static float g_px = 1;
static Box g_view;
static double g_now, g_tick;
static int g_frames, g_script_end, g_quit, g_mods, g_space, g_tool = T_BRUSH, g_focus = 1, g_narrow = -1, g_panel = 1, g_grid, g_hide_ants;
static uint32_t g_fg = 0x000000, g_bg = 0xFFFFFF;
static float g_hsv[3];
static Img g_clip;
static int g_clip_n;
enum { UI_STAT = 1, UI_LAYERS = 2, UI_OPTS = 4, UI_COLOR = 8, UI_TABS = 16, UI_TOOLS = 32, UI_ALL = 63 };
static int g_ui = UI_ALL;
enum { E_VIEW, E_OPTS, E_DOCS, E_STAT, E_ZOOM, E_MENU, E_BACK, E_DLG, E_TOAST, E_PANEL, E_PBODY, E_COLOR, E_COUNT };
static const char *const el_id[E_COUNT] = { "view", "opts", "docs", "stat", "zoomv", "menu", "back", "dlg", "toast", "panel", "pbody", "color" };
static int g_el[E_COUNT];
static char g_ptab = 'l';              /* l layers, a adjustments, h history */

static void redraw(void) {
  luna_platform_request_redraw();
}
static void ui(int what) {
  g_ui |= what;
  redraw();
}
static int inside(Box b, double x, double y) {
  return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
}
static Box el_box(int i) {
  Box b = {0};
  if (i >= 0) luna_element_bounds(i, &b.x, &b.y, &b.w, &b.h);
  return b;
}
static void show(int e, int on) {
  if (on) luna_remove_class(g_el[e], "off");
  else luna_add_class(g_el[e], "off");
}
static int by_id(const char *id) {
  return luna_get_element_by_id(id);
}
static void html(int e, const char *h) {
  luna_dom_set_inner_html(g_el[e], h);
  luna_wire_onclick_handlers();
}
static void style(int i, const char *s) {
  if (i >= 0) {
    luna_dom_set_attr(i, "style", s);
    luna_dom_restyle(i);
  }
}
static void hesc(Buf *o, const char *s) {
  for (; *s; s++) if (*s == '<') buf_str(o, "&lt;");
    else if (*s == '&') buf_str(o, "&amp;");
    else if (*s == '"') buf_str(o, "&quot;");
    else buf_add(o, s, 1);
}
static const char *ic(int cp) {
  static char t[8][8];
  static int k;
  char *p = t[k = (k + 1) & 7];
  p[u8_put(p, (uint32_t)cp)] = 0;
  return p;
}
static const char *base_name(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
static const char *doc_name(const Doc *d) {
  return *d->path ? base_name(d->path) : *d->title ? d->title : "名称未設定";
}

static char g_cmds[16][1100];
static int g_ncmd;                 /* clicks act after luna finished with the event */
static void post(const char *c) {
  if (g_ncmd < 16) snprintf(g_cmds[g_ncmd++], sizeof g_cmds[0], "%s", c);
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
  g_toast_end = luna_platform_time() + 3.2;
  redraw();
}
static void run(const char *c);
static void rec_named(const char *name);
static void commit(const char *name) {
  doc_commit(D, name);
  rec_named(name);
  ui(UI_ALL & ~UI_TOOLS);
}

/* ── drawing ───────────────────────────────────────────────────────── */
typedef struct {
  float x, y, u, v;
  unsigned char c[4];
  float m;
} Vtx;   /* m: 0 plain, 1 picture over a checkerboard, 2 outline of the selection */
static Vtx *g_v;
static int g_nv, g_cv, g_fw, g_fh, g_ures, g_utex, g_ut;
static unsigned g_prog, g_vao, g_vbo, g_white, g_bound;
static void (*gen_mips)(unsigned);
static void gl_setup(void) {
  static const unsigned char w[4] = { 255, 255, 255, 255 };
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in float m; uniform vec2 uRes; out vec2 vt; out vec4 vc; out float vm;\n"
             "void main(){ vt = t; vc = c; vm = m; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec2 vt; in vec4 vc; in float vm; uniform sampler2D uTex; uniform vec2 uT; out vec4 o;\n"
             "float s(vec2 p){ return p.x < 0.0 || p.y < 0.0 || p.x >= vc.x || p.y >= vc.y ? 0.0 : step(0.5, texture(uTex, p).r); }\n"
             "void main(){ vec2 dx = dFdx(vt), dy = dFdy(vt); vec4 t = texture(uTex, vt); if (vm < 0.5) o = vc;\n"
             " else if (vm < 1.5) { vec2 q = floor(gl_FragCoord.xy / (8.0 * uT.y)); float k = mod(q.x + q.y, 2.0) < 0.5 ? 1.0 : 0.8; o = vec4(mix(vec3(k), t.rgb, t.a), 1.0); }\n"
             " else { float a = s(vt); if (a == s(vt + dx) && a == s(vt + dy)) discard; o = vec4(vec3(step(4.0, mod((gl_FragCoord.x + gl_FragCoord.y) / uT.y + uT.x, 8.0))), 1.0); } }\n", "bphoto");
  g_ures = luna_glGetUniformLocation(g_prog, "uRes");
  g_utex = luna_glGetUniformLocation(g_prog, "uTex");
  g_ut = luna_glGetUniformLocation(g_prog, "uT");
  luna_glGenVertexArrays(1, &g_vao);
  luna_glGenBuffers(1, &g_vbo);
  luna_glBindVertexArray(g_vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  luna_glEnableVertexAttribArray(0);
  luna_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)0);
  luna_glEnableVertexAttribArray(1);
  luna_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)8);
  luna_glEnableVertexAttribArray(2);
  luna_glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vtx), (void *)16);
  luna_glEnableVertexAttribArray(3);
  luna_glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)20);
  luna_glBindVertexArray(0);
  luna_p_glGenTextures(1, &g_white);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_white);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, w);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  g_bound = g_white;
#if defined(__EMSCRIPTEN__) || MOBILE
  gen_mips = glGenerateMipmap;
#else
  {
    LunaGetProcFn f = luna_platform_get_proc();
    if (f) gen_mips = (void (*)(unsigned))f("glGenerateMipmap");
  }
#endif
}
static void flush(void) {
  if (!g_nv) return;
  luna_glUseProgram(g_prog);
  luna_glUniform2f(g_ures, (float)g_fw, (float)g_fh);
  luna_glUniform2f(g_ut, (float)fmod(g_now * 12, 8), fmaxf(g_px, 1));
  glUniform1i_(g_utex, 0);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_bound);
  luna_glBindVertexArray(g_vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Vtx) * g_nv, g_v, GL_STREAM_DRAW);
  luna_p_glEnable(GL_BLEND);
  luna_p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nv);
  luna_glBindVertexArray(0);
  g_nv = 0;
}
static void clip(Box b) {
  int x0 = (int)(b.x * g_px + .5f), y0 = (int)(b.y * g_px + .5f), x1 = (int)((b.x + b.w) * g_px + .5f), y1 = (int)((b.y + b.h) * g_px + .5f);
  flush();
  luna_p_glEnable(GL_SCISSOR_TEST);
  luna_p_glScissor(x0, g_fh - y1, MAX(x1 - x0, 0), MAX(y1 - y0, 0));
}
static Vtx *vtx(int n) {
  if (g_nv + n > g_cv) {
    g_cv = g_cv * 2 + 6144;
    g_v = xrealloc(g_v, sizeof *g_v * (size_t)g_cv);
  }
  g_nv += n;
  return g_v + g_nv - n;
}
static void texture_(unsigned t) {
  if (g_bound != t) {
    flush();
    g_bound = t;
  }
}
static void quad4(const float p[8], uint32_t c, float a) {
  static const int k[6] = { 0, 1, 2, 0, 2, 3 };
  Vtx *q = vtx(6);
  int i;
  for (i = 0; i < 6; i++) q[i] = (Vtx) {
    p[k[i] * 2], p[k[i] * 2 + 1], 0, 0, { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, (unsigned char)(a * 255 + .5f) }, 0
  };
}
static void rect(float x, float y, float w, float h, uint32_t c, float a) {
  float p[8] = { x, y, x + w, y, x + w, y + h, x, y + h };
  quad4(p, c, a);
}
static void tquad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, float m, unsigned char cx, unsigned char cy) {
  static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  Vtx *q = vtx(6);
  int i;
  for (i = 0; i < 6; i++) q[i] = (Vtx) {
    x + w * (float)k[i][0], y + h * (float)k[i][1], k[i][0] ? u1 : u0, k[i][1] ? v1 : v0, { cx, cy, 255, 255 }, m
  };
}
/* Lines and marks take logical coordinates of the window. */
static void seg(float x0, float y0, float x1, float y1, float w, uint32_t c, float a) {
  float dx = x1 - x0, dy = y1 - y0, l = hypotf(dx, dy), nx, ny;
  if (l < 1e-4f) return;
  nx = -dy / l * w / 2;
  ny = dx / l * w / 2;
  {
    float p[8] = { (x0 + nx) * g_px, (y0 + ny) * g_px, (x1 + nx) * g_px, (y1 + ny) * g_px, (x1 - nx) * g_px, (y1 - ny) * g_px, (x0 - nx) * g_px, (y0 - ny) * g_px };
    quad4(p, c, a);
  }
}
static void seg2(float x0, float y0, float x1, float y1) {
  seg(x0, y0, x1, y1, 2.6f, 0x000000, .45f);
  seg(x0, y0, x1, y1, 1.2f, 0xFFFFFF, 1);
}
static void dashed(const float *p, int n, int closed) {
  int i, k = 0;
  float at = 0;
  for (i = 0; i < n - !closed; i++) {
    const float *a = p + i * 2, *b = p + (i + 1) % n * 2;
    float l = hypotf(b[0] - a[0], b[1] - a[1]), t = 0;
    seg(a[0], a[1], b[0], b[1], 1, 0x000000, 1);
    while (t < l) {
      float e = fminf(l, t + 4 - at);
      if (!(k & 1)) seg(a[0] + (b[0] - a[0]) * t / l, a[1] + (b[1] - a[1]) * t / l, a[0] + (b[0] - a[0]) * e / l, a[1] + (b[1] - a[1]) * e / l, 1, 0xFFFFFF, 1);
      at += e - t;
      if (at >= 3.99f) {
        at = 0;
        k++;
      }
      t = e + 1e-4f;
    }
  }
}
static void knob(float x, float y) {
  rect((x - 5) * g_px, (y - 5) * g_px, 10 * g_px, 10 * g_px, 0x1B1D22, .8f);
  rect((x - 4) * g_px, (y - 4) * g_px, 8 * g_px, 8 * g_px, 0xFFFFFF, 1);
}

/* ── the view ──────────────────────────────────────────────────────── */
static float vx(float x) {
  return g_view.x + g_view.w / 2 + (x - D->sx) * D->zoom / g_px;  /* canvas -> window */
}
static float vy(float y) {
  return g_view.y + g_view.h / 2 + (y - D->sy) * D->zoom / g_px;
}
static float cx_(double x) {
  return D->sx + ((float)x - g_view.x - g_view.w / 2) * g_px / D->zoom;
}
static float cy_(double y) {
  return D->sy + ((float)y - g_view.y - g_view.h / 2) * g_px / D->zoom;
}
static void clamp_view(void) {
  D->sx = CLAMP(D->sx, 0, (float)D->w);
  D->sy = CLAMP(D->sy, 0, (float)D->h);
}
static void fit_view(void) {
  D->zoom = CLAMP(fminf((g_view.w - 36) / (float)D->w, (g_view.h - 36) / (float)D->h) * g_px, .01f, 32);
  D->sx = (float)D->w / 2;
  D->sy = (float)D->h / 2;
  ui(UI_STAT);
}
static void set_zoom(float z, double x, double y) {
  float a = cx_(x), b = cy_(y);
  D->zoom = CLAMP(z, .01f, 64);
  D->sx += a - cx_(x);
  D->sy += b - cy_(y);
  D->fit = 0;
  clamp_view();
  ui(UI_STAT);
}
static void zoom_step(int dir, double x, double y) {
  static const float s[] = { .01f, .02f, .03f, .05f, .0667f, .1f, .125f, .1667f, .25f, .3333f, .5f, .6667f, 1, 1.5f, 2, 3, 4, 5, 6, 8, 12, 16, 24, 32, 64 };
  int i;
  if (dir > 0) {
    for (i = 0; i < COUNT(s) - 1 && s[i] <= D->zoom * 1.001f; i++) {}
  } else for (i = COUNT(s) - 1; i > 0 && s[i] >= D->zoom * .999f; i--) {} set_zoom(s[i], x, y);
}
#define TILE 1024
static unsigned *g_tex;
static int g_tnx, g_tny;
static Doc *g_tdoc;
static int g_tw, g_th;
static unsigned g_seltex, g_selrev;
static Doc *g_seldoc;
static int g_selw, g_selh, g_selk;
static void params(int mag, int min) {
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
static void upload(PhRect r) {
  int i, j, y, all = g_tdoc != D || g_tw != D->w || g_th != D->h;
  uint8_t *t;
  if (all) {
    if (g_tex) luna_p_glDeleteTextures(g_tnx * g_tny, g_tex);
    free(g_tex);
    g_tnx = (D->w + TILE - 1) / TILE;
    g_tny = (D->h + TILE - 1) / TILE;
    g_tex = xalloc(sizeof *g_tex * (size_t)(g_tnx * g_tny));
    luna_p_glGenTextures(g_tnx * g_tny, g_tex);
    g_tdoc = D;
    g_tw = D->w;
    g_th = D->h;
    r = (PhRect) {
      0, 0, D->w, D->h
    };
  }
  if (EMPTY(r)) return;
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  for (j = r.y / TILE; j <= (r.y + r.h - 1) / TILE; j++) for (i = r.x / TILE; i <= (r.x + r.w - 1) / TILE; i++) {
      PhRect q = { i * TILE, j * TILE, MIN(TILE, D->w - i * TILE), MIN(TILE, D->h - j * TILE) }, p = all ? q : rect_and(q, r);
      if (EMPTY(p)) continue;
      t = xrealloc(NULL, (size_t)p.w * (size_t)p.h * 4);
      for (y = 0; y < p.h; y++) memcpy(t + (size_t)y * (size_t)p.w * 4, D->comp + ((size_t)(p.y + y) * (size_t)D->w + (size_t)p.x) * 4, (size_t)p.w * 4);
      luna_p_glBindTexture(GL_TEXTURE_2D, g_tex[j * g_tnx + i]);
      if (all) {
        luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.w, p.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, t);
        params(GL_LINEAR, gen_mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
      }
      else luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, p.x - q.x, p.y - q.y, p.w, p.h, GL_RGBA, GL_UNSIGNED_BYTE, t);
      if (gen_mips) gen_mips(GL_TEXTURE_2D);
      free(t);
    }
}
static void upload_sel(void) {
  int k = 1, w, h, W, x, y;
  uint8_t *t;
  if (!D->has_sel || (g_seldoc == D && g_selrev == D->selrev)) return;
  while (MAX(D->w, D->h) / k > 4096) k *= 2;
  w = (D->w + k - 1) / k;
  h = (D->h + k - 1) / k;
  W = (w + 3) & ~3;
  t = xalloc((size_t)W * (size_t)h);
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) t[(size_t)y * (size_t)W + (size_t)x] = D->sel.d[(size_t)(y * k) * (size_t)D->w + (size_t)(x * k)];
  if (!g_seltex) luna_p_glGenTextures(1, &g_seltex);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_seltex);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, W, h, 0, GL_RED, GL_UNSIGNED_BYTE, t);
  params(GL_NEAREST, GL_NEAREST);
  free(t);
  g_seldoc = D;
  g_selrev = D->selrev;
  g_selw = W;
  g_selh = h;
  g_selk = k;
}
static void draw_canvas(void) {
  float z = D->zoom, ox = floorf(vx(0) * g_px + .5f), oy = floorf(vy(0) * g_px + .5f), W = (float)D->w * z, H = (float)D->h * z;
  int i, j, mag = z >= 2 ? GL_NEAREST : GL_LINEAR;
  for (i = 5; i > 0; i--) rect(ox - (float)i * g_px, oy - (float)i * g_px + 2 * g_px, W + 2 * (float)i * g_px, H + 2 * (float)i * g_px, 0, .06f);
  for (j = 0; j < g_tny; j++) for (i = 0; i < g_tnx; i++) {
      float w = (float)MIN(TILE, D->w - i * TILE), h = (float)MIN(TILE, D->h - j * TILE), x = ox + (float)(i * TILE) * z, y = oy + (float)(j * TILE) * z;
      if (x > (g_view.x + g_view.w) * g_px || y > (g_view.y + g_view.h) * g_px || x + w * z < g_view.x * g_px || y + h * z < g_view.y * g_px) continue;
      texture_(g_tex[j * g_tnx + i]);
      luna_p_glBindTexture(GL_TEXTURE_2D, g_bound);
      luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
      tquad(x, y, w * z, h * z, 0, 0, 1, 1, 1, 0, 0);
      flush();
    }
  texture_(g_white);
  if (g_grid) {
    float st = 50;
    while (st * z / g_px < 12) st *= 2;
    for (float x = st; x < (float)D->w; x += st) rect(floorf(ox + x * z), oy, 1, H, 0x7FB2FF, .55f);
    for (float y = st; y < (float)D->h; y += st) rect(ox, floorf(oy + y * z), W, 1, 0x7FB2FF, .55f);
  }
  if (g_grid && z >= 10) {
    int x0 = MAX((int)cx_(g_view.x), 0), x1 = MIN((int)cx_(g_view.x + g_view.w) + 1, D->w), y0 = MAX((int)cy_(g_view.y), 0), y1 = MIN((int)cy_(g_view.y + g_view.h) + 1, D->h);
    for (i = x0; i < x1; i++) rect(ox + (float)i * z, oy, 1, H, 0x888888, .4f);
    for (i = y0; i < y1; i++) rect(ox, oy + (float)i * z, W, 1, 0x888888, .4f);
  }
}
static void draw_ants(float dx, float dy) {
  float z = D->zoom, ox = floorf(vx(dx) * g_px + .5f), oy = floorf(vy(dy) * g_px + .5f), k = (float)g_selk, W = (float)D->w, H = (float)D->h, e = 1.5f / z;
  if (!D->has_sel || !g_seltex || g_seldoc != D) return;
  texture_(g_seltex);
  tquad(ox - 1.5f, oy - 1.5f, W * z + 3, H * z + 3, -e / k / (float)g_selw, -e / k / (float)g_selh, (W + e) / k / (float)g_selw, (H + e) / k / (float)g_selh, 2, (unsigned char)(W / k / (float)g_selw * 255 + .5f), (unsigned char)(H / k / (float)g_selh * 255 + .5f));
  flush();
  texture_(g_white);
}

/* ── sliders ───────────────────────────────────────────────────────── */
/* luna has no range input: a track, its filled part, and a text field that takes numbers. key: owner letter + number. */
typedef struct {
  char key[8];
  float lo, hi, step, v;
} Sl;
static Sl g_sl[80];
static int g_nsl, g_drag_sl = -1;
static void slid(const char *key, float v, int done);
static Sl *sl_find(const char *k) {
  int i;
  for (i = 0; i < g_nsl; i++) if (!strcmp(g_sl[i].key, k)) return &g_sl[i];
  return NULL;
}
static void sl_drop(char owner) {
  int i, k = 0;
  for (i = 0; i < g_nsl; i++) if (g_sl[i].key[0] != owner) g_sl[k++] = g_sl[i];
  g_nsl = k;
  g_drag_sl = -1;
}
static int curved(const Sl *s) {
  return s->lo > 0 && s->hi / s->lo >= 90;
}
static float sl_pos(const Sl *s) {
  float t = (s->v - s->lo) / (s->hi - s->lo);
  return curved(s) ? powf(CLAMP(t, 0, 1), .4f) : CLAMP(t, 0, 1);
}
static void sl_text(const Sl *s, char *o, size_t n) {
  snprintf(o, n, s->step >= 1 ? "%.0f" : s->step >= .1f ? "%.1f" : s->step >= .01f ? "%.2f" : "%.3f", s->v);
}
static void sl_html(Buf *o, const char *key, const Param *p, float v, const char *cls) {
  Sl *s;
  char t[24];
  if (g_nsl == COUNT(g_sl)) return;
  s = &g_sl[g_nsl++];
  snprintf(s->key, sizeof s->key, "%s", key);
  s->lo = p->lo;
  s->hi = p->hi;
  s->step = p->step;
  s->v = v;
  if (p->step == 0) {
    buf_fmt(o, "<div class=\"tg%s\" id=\"kg-%s\" onclick=\"cmd\">%s</div>", v ? " on" : "", key, p->label);
    return;
  }
  sl_text(s, t, sizeof t);
  buf_fmt(o, "<div class=\"sl %s\"><div class=\"sh\"><span class=\"sn\">%s</span><input class=\"sv\" type=\"text\" id=\"kv-%s\" value=\"%s\"></div><div class=\"tk\" id=\"kt-%s\"><div class=\"tf\" id=\"kf-%s\" style=\"width:%.1f%%\"></div></div></div>", cls, p->label, key, t, key, key, sl_pos(s) * 100);
}
static void sl_show(Sl *s, int text) {
  char id[24], t[32];
  int e;
  snprintf(id, sizeof id, "kf-%s", s->key);
  snprintf(t, sizeof t, "width:%.1f%%", sl_pos(s) * 100);
  style(by_id(id), t);
  snprintf(id, sizeof id, "kv-%s", s->key);
  if (text && (e = by_id(id)) >= 0) {
    sl_text(s, t, sizeof t);
    luna_set_value(e, t);
  }
}
static void sl_set(Sl *s, float v, int done, int text) {
  char k[8];
  v = CLAMP(roundf(v / (s->step ? s->step : 1)) * (s->step ? s->step : 1), s->lo, s->hi);
  strcpy(k, s->key);
  if (v == s->v && !done) return;
  s->v = v;
  if (s->step) sl_show(s, text);
  slid(k, v, done);
  redraw();
}
static void sl_put(const char *key, float v) {
  Sl *s = sl_find(key);
  if (s) {
    s->v = CLAMP(v, s->lo, s->hi);
    sl_show(s, 1);
  }
}
static int visible(int e) {
  return e >= 0 && luna_element_visible(e);
}
static int sl_press(double x, double y) {
  int i;
  char id[24];
  for (i = 0; i < g_nsl; i++) {
    Box b;
    int e;
    if (!g_sl[i].step) continue;
    snprintf(id, sizeof id, "kt-%s", g_sl[i].key);
    e = by_id(id);
    if (!visible(e)) continue;
    b = el_box(e);
    b.x -= 4;
    b.w += 8;
    b.y -= 5;
    b.h += 10;
    if (inside(b, x, y)) {
      g_drag_sl = i;
      return 1;
    }
  }
  return 0;
}
static void sl_move(double x, int done) {
  Sl *s;
  Box b;
  char id[24];
  float t;
  if (g_drag_sl < 0 || g_drag_sl >= g_nsl) return;
  s = &g_sl[g_drag_sl];
  snprintf(id, sizeof id, "kt-%s", s->key);
  b = el_box(by_id(id));
  if (b.w < 1) return;
  t = CLAMP(((float)x - b.x) / b.w, 0, 1);
  if (curved(s)) t = powf(t, 2.5f);
  sl_set(s, s->lo + t * (s->hi - s->lo), done, 1);
}
static void sl_poll(void) {                                      /* numbers typed into the fields */
  int f = luna_focused_element(), i;
  static char last[24], key[8];
  const char *v;
  char id[24], *e;
  double d;
  for (i = 0; i < g_nsl && f >= 0; i++) {
    snprintf(id, sizeof id, "kv-%s", g_sl[i].key);
    if (by_id(id) == f) break;
  }
  if (f < 0 || i == g_nsl) {
    if (*key) {
      Sl *s = sl_find(key);
      *key = 0;
      if (s) {
        sl_show(s, 1);
        slid(s->key, s->v, 1);
      }
    }
    return;
  }
  v = luna_get_value(f);
  if (!v) return;
  if (strcmp(key, g_sl[i].key)) {
    snprintf(key, sizeof key, "%s", g_sl[i].key);
    snprintf(last, sizeof last, "%s", v);
    return;
  }
  if (!strcmp(last, v)) return;
  snprintf(last, sizeof last, "%s", v);
  d = strtod(v, &e);
  if (e != v && isfinite(d) && d >= g_sl[i].lo && d <= g_sl[i].hi) sl_set(&g_sl[i], (float)d, 0, 0);
}

/* ── tools and their options ───────────────────────────────────────── */
static const struct {
  const char *name;
  int icon;
  char key;
} tools[T_COUNT] = {
  [T_MOVE] = {"移動", 0xf0b2, 'V'}, [T_MARQ] = {"長方形選択", 0, 'M'}, [T_ELL] = {"楕円形選択", 0, 0}, [T_LASSO] = {"なげなわ", 0, 'L'}, [T_POLY] = {"多角形選択", 0xf5ee, 0}, [T_WAND] = {"自動選択", 0xf0d0, 'W'}, [T_CROP] = {"切り抜き", 0xf125, 'C'}, [T_PICK] = {"スポイト", 0xf1fb, 'I'},
  [T_SPOT] = {"スポット修復", 0xf462, 'J'}, [T_HEAL] = {"修復ブラシ", 0xf481, 0}, [T_BRUSH] = {"ブラシ", 0xf1fc, 'B'}, [T_PENCIL] = {"鉛筆", 0xf303, 0}, [T_CLONE] = {"コピースタンプ", 0xf5bf, 'S'}, [T_ERASER] = {"消しゴム", 0xf12d, 'E'}, [T_BUCKET] = {"塗りつぶし", 0xf576, 'K'}, [T_GRAD] = {"グラデーション", 0, 'G'},
  [T_BLUR] = {"ぼかし", 0xf043, 'R'}, [T_SHARP] = {"シャープ", 0xf219, 0}, [T_SMUDGE] = {"指先", 0xf0a6, 0}, [T_DODGE] = {"覆い焼き", 0xf185, 'O'}, [T_BURN] = {"焼き込み", 0xf186, 0}, [T_SPONGE] = {"スポンジ", 0xe06e, 0}, [T_PEN] = {"ペン", 0xf5ad, 'P'}, [T_PSEL] = {"パス選択", 0xf245, 'A'}, [T_TEXT] = {"文字", 0xf031, 'T'}, [T_SHAPE] = {"図形", 0xf61f, 'U'}, [T_HAND] = {"手のひら", 0xf256, 'H'}, [T_ZOOM] = {"ズーム", 0xf002, 'Z'}
};
enum { O_SIZE, O_HARD, O_OP, O_FLOW, O_SPACE, O_SCATTER, O_JITTER, O_ROUND, O_ANGLE, O_SMOOTH, O_PRESS, O_TOL, O_CONTIG, O_ALL, O_FEATHER, O_LINE, O_RADIUS, O_SIDES, O_TSIZE, O_LEAD, O_TRACK, O_REV, O_CLEAR, O_AUTO, O_LAYERSHAPE, O_STROKE, O_COUNT };
static const Param opt_info[O_COUNT] = { {"直径", 1, 1000, 40, 1}, {"硬さ", 0, 100, 80, 1}, {"不透明度", 1, 100, 100, 1}, {"流量", 1, 100, 100, 1}, {"間隔", 1, 300, 12, 1}, {"散布", 0, 400, 0, 1}, {"サイズのゆらぎ", 0, 100, 0, 1}, {"真円率", 5, 100, 100, 1}, {"角度", -180, 180, 0, 1}, {"滑らかさ", 0, 95, 0, 1}, {"筆圧でサイズ", 0, 1, 1, 0},
  {"許容値", 0, 255, 32, 1}, {"隣接", 0, 1, 1, 0}, {"全レイヤー", 0, 1, 0, 0}, {"ぼかし", 0, 250, 0, 1}, {"太さ", 1, 300, 8, 1}, {"角丸", 0, 500, 24, 1}, {"角の数", 3, 24, 5, 1}, {"サイズ", 4, 1000, 72, 1}, {"行送り", 50, 300, 125, 1}, {"字間", -200, 1000, 0, 1}, {"逆方向", 0, 1, 0, 0}, {"透明へ", 0, 1, 0, 0}, {"自動選択", 0, 1, 0, 0}, {"シェイプレイヤー", 0, 1, 1, 0}, {"線の太さ", 0, 200, 0, 1}
};
static float g_opt[O_COUNT];
static Brush g_br[T_COUNT];
static const signed char tool_opts[T_COUNT][8] = {                /* ends with -1 */
  [T_MOVE] = {O_AUTO, -1}, [T_MARQ] = {O_FEATHER, -1}, [T_ELL] = {O_FEATHER, -1}, [T_LASSO] = {O_FEATHER, -1}, [T_POLY] = {O_FEATHER, -1}, [T_WAND] = {O_TOL, O_CONTIG, O_ALL, -1}, [T_CROP] = {-1}, [T_PICK] = {-1},
  [T_SPOT] = {O_SIZE, O_HARD, -1}, [T_HEAL] = {O_SIZE, O_HARD, O_ALL, -1}, [T_BRUSH] = {O_SIZE, O_HARD, O_OP, O_FLOW, -1}, [T_PENCIL] = {O_SIZE, O_OP, -1}, [T_CLONE] = {O_SIZE, O_HARD, O_OP, O_FLOW, O_ALL, -1}, [T_ERASER] = {O_SIZE, O_HARD, O_OP, O_FLOW, -1}, [T_BUCKET] = {O_OP, O_TOL, O_CONTIG, O_ALL, -1}, [T_GRAD] = {O_OP, O_REV, O_CLEAR, -1},
  [T_BLUR] = {O_SIZE, O_HARD, O_OP, -1}, [T_SHARP] = {O_SIZE, O_HARD, O_OP, -1}, [T_SMUDGE] = {O_SIZE, O_HARD, O_OP, -1}, [T_DODGE] = {O_SIZE, O_HARD, O_OP, -1}, [T_BURN] = {O_SIZE, O_HARD, O_OP, -1}, [T_SPONGE] = {O_SIZE, O_HARD, O_OP, -1}, [T_TEXT] = {O_TSIZE, O_LEAD, O_TRACK, -1}, [T_PEN] = {O_STROKE, -1}, [T_PSEL] = {O_STROKE, -1}, [T_SHAPE] = {O_LINE, O_RADIUS, O_SIDES, O_LAYERSHAPE, O_STROKE, -1}, [T_HAND] = {-1}, [T_ZOOM] = {-1}
};
static int g_how, g_grad_kind, g_shape, g_bold, g_italic, g_align;
static char g_font[64] = "ゴシック";
static const char *const how_name[] = { "新規選択", "追加", "一部削除", "共通範囲" }, *const grad_name[] = { "線形", "円形", "円錐形", "反射形", "菱形" }, *const shape_name[] = { "長方形", "角丸長方形", "楕円形", "直線", "多角形", "星", "矢印" };
static int is_brush(int t) {
  return (t >= T_SPOT && t <= T_ERASER) || (t >= T_BLUR && t <= T_SPONGE);
}
static float *brush_field(Brush *b, int o) {
  float *const f[] = { &b->size, &b->hard, &b->op, &b->flow, &b->space, &b->scatter, &b->jitter, &b->round, &b->angle, &b->smooth };
  return o <= O_SMOOTH ? f[o] : NULL;
}
static void tools_init(void) {
  int t, o;
  for (o = 0; o < O_COUNT; o++) g_opt[o] = opt_info[o].def;
  for (t = 0; t < T_COUNT; t++) {
    Brush *b = &g_br[t];
    for (o = 0; o <= O_SMOOTH; o++) *brush_field(b, o) = opt_info[o].def;
    b->mode = BM_NORMAL;
    b->pressure = 1;
  }
  g_br[T_PENCIL].size = 4;
  g_br[T_PENCIL].hard = 100;
  g_br[T_CLONE].hard = g_br[T_SMUDGE].hard = 50;
  g_br[T_BLUR].op = g_br[T_SHARP].op = 50;
  g_br[T_SMUDGE].op = 70;
  g_br[T_DODGE].hard = g_br[T_BURN].hard = g_br[T_SPONGE].hard = 0;
  g_br[T_DODGE].op = g_br[T_BURN].op = g_br[T_SPONGE].op = 30;
  g_br[T_DODGE].size = g_br[T_BURN].size = g_br[T_SPONGE].size = 80;
  g_br[T_SPONGE].mode = 0;
  g_br[T_SPOT].size = 30;
  g_br[T_BLUR].space = g_br[T_SMUDGE].space = 8;
}
static float opt_get(int o) {
  if (is_brush(g_tool) && o <= O_PRESS) return o == O_PRESS ? (float)g_br[g_tool].pressure : *brush_field(&g_br[g_tool], o);
  return g_opt[o];
}
static struct {
  int on, caret, fresh;
  unsigned id;
} TE;         /* text being typed */
static Xform X;
static struct {
  int on;
  float r[4];
} CR;         /* free transform; crop frame x0 y0 x1 y1 */
static float g_poly[8192];
static int g_npoly;
static void drop(Buf *o, const char *id, const char *label, const char *v, int w) {
  buf_fmt(o, "<div class=\"dd\" id=\"%s\" style=\"width:%dpx\" onclick=\"cmd\"><span class=\"dv\">%s%s", id, w, label, *label ? " " : "");
  hesc(o, v);
  buf_fmt(o, "</span><span class=\"ic sm\">%s</span></div>", ic(0xf078));
}
static void btn(Buf *o, const char *id, int icon, const char *label, int on) {
  buf_fmt(o, "<div class=\"b%s\" id=\"%s\" onclick=\"cmd\">", on ? " on" : "", id);
  if (icon) buf_fmt(o, "<span class=\"ic\">%s</span>", ic(icon));
  if (label) buf_fmt(o, "<span>%s</span>", label);
  buf_str(o, "</div>");
}
static int shape_opts(void);
static void opts_html(void) {
  Buf o = {0};
  char k[24];
  int i, so = shape_opts();
  const Layer *l = doc_cur(D);
  const signed char *t = tool_opts[g_tool];
  sl_drop('o');
  buf_fmt(&o, "<div class=\"on1\">%s</div>", X.on ? "自由変形" : tools[g_tool].name);
  if (X.on) {
    btn(&o, "x-ok", 0xf00c, "確定", 1);
    btn(&o, "x-no", 0xf00d, "取り消し", 0);
    btn(&o, "x-90", 0xf2f9, "90°", 0);
    btn(&o, "x-fh", 0xf337, "左右", 0);
    btn(&o, "x-fv", 0xf338, "上下", 0);
    buf_fmt(&o, "<div class=\"hint\">角で拡大縮小、外側で回転、%s+角で自由な形</div>", MAC ? "⌘" : "Ctrl");
    html(E_OPTS, o.p);
    free(o.p);
    return;
  }
  if (g_tool >= T_MARQ && g_tool <= T_WAND) for (i = 0; i < 4; i++) {
      snprintf(k, sizeof k, "h-%d", i);
      btn(&o, k, 0, how_name[i], g_how == i);
    }
  if (g_tool == T_BRUSH || g_tool == T_PENCIL) drop(&o, "p-bmode", "", blend_info[g_br[g_tool].mode].label, 118);
  if (g_tool == T_SPONGE) drop(&o, "p-sponge", "", g_br[T_SPONGE].mode ? "彩度を上げる" : "彩度を下げる", 118);
  if (g_tool == T_GRAD) drop(&o, "p-grad", "", grad_name[g_grad_kind], 92);
  if (g_tool == T_SHAPE) drop(&o, "p-shape", "", shape_name[g_shape], 112);
  if (g_tool == T_TEXT) {
    drop(&o, "p-font", "", g_font, 138);
    btn(&o, "t-b", 0xf032, NULL, g_bold);
    btn(&o, "t-i", 0xf033, NULL, g_italic);
    for (i = 0; i < 3; i++) {
      snprintf(k, sizeof k, "ta-%d", i);
      btn(&o, k, 0xf036 + (i == 1 ? 1 : i == 2 ? 2 : 0), NULL, g_align == i);
    }
  }
  if (g_tool == T_PEN) {
    btn(&o, "pm-0", 0, "パス", !(so & 2));
    btn(&o, "pm-1", 0, "シェイプ", so & 2);
  }
  for (; *t >= 0; t++) {
    if (*t == O_STROKE && !(so & 1)) continue;
    if (g_tool == T_SHAPE && ((*t == O_LINE && g_shape != SH_LINE && g_shape != SH_ARROW) || (*t == O_RADIUS && g_shape != SH_ROUND) || (*t == O_SIDES && g_shape != SH_POLYGON && g_shape != SH_STAR))) continue;
    snprintf(k, sizeof k, "o%d", *t);
    sl_html(&o, k, &opt_info[(int)*t], opt_get(*t), "so");
  }
  if (is_brush(g_tool)) btn(&o, "c-brush", 0xf1de, "詳細", 0);
  if (g_tool == T_TEXT && TE.on) {
    btn(&o, "te-ok", 0xf00c, "確定", 1);
    btn(&o, "te-no", 0xf00d, NULL, 0);
  }
  if (g_tool == T_CROP) {
    btn(&o, "cr-ok", 0xf00c, "切り抜く", CR.on);
    btn(&o, "cr-no", 0xf00d, "やめる", 0);
    buf_str(&o, "<div class=\"hint\">ドラッグで範囲を決め、Enter で切り抜きます</div>");
  }
  if (g_tool == T_CLONE || g_tool == T_HEAL) buf_str(&o, "<div class=\"hint\">Alt+クリックで写す元を決めます</div>");
  if (g_tool >= T_PEN && g_tool <= T_SHAPE && g_tool != T_TEXT && l && l->kind == L_SHAPE) {
    btn(&o, "sh-on", 0, "塗り", l->sh.on);
    buf_fmt(&o, "<div class=\"cw\" style=\"background:#%06X\"></div>", l->sh.fill);
    btn(&o, "sh-fill", 0, "描画色を塗りに", 0);
    if (l->sh.width > 0) {
      buf_fmt(&o, "<div class=\"cw\" style=\"background:#%06X\"></div>", l->sh.line);
      btn(&o, "sh-line", 0, "描画色を線に", 0);
    }
  }
  if ((g_tool == T_PEN || g_tool == T_PSEL) && *path_target(D)) {
    btn(&o, "pa-sel", 0, "選択範囲に", 0);
    btn(&o, "pa-fill", 0, "塗る", 0);
    btn(&o, "pa-stroke", 0, "ブラシでなぞる", 0);
    btn(&o, "pa-del", 0xf2ed, NULL, 0);
  }
  else if (g_tool == T_PEN) buf_str(&o, "<div class=\"hint\">クリックで角、ドラッグで曲線。始点を押すと閉じ、Enter で終わります</div>");
  if (g_tool == T_HAND || g_tool == T_ZOOM) {
    btn(&o, "c-fit", 0xf066, "全体表示", 0);
    btn(&o, "c-z100", 0, "100%", 0);
  }
  if (g_tool == T_WAND) btn(&o, "c-colorrange", 0xf53f, "描画色の範囲", 0);
  if (g_tool == T_POLY) buf_str(&o, "<div class=\"hint\">クリックで頂点、ダブルクリックで閉じます</div>");
  html(E_OPTS, o.p);
  free(o.p);
}

/* ── color ─────────────────────────────────────────────────────────── */
#define SVW 200
#define SVH 120
static void put_px(uint8_t *t, int w, int h, int x, int y, uint32_t c) {
  uint8_t *p;  /* luna's rows run upwards */
  if (x < 0 || y < 0 || x >= w || y >= h) return;
  p = t + ((size_t)(h - 1 - y) * (size_t)w + (size_t)x) * 4;
  p[0] = (uint8_t)(c >> 16);
  p[1] = (uint8_t)(c >> 8);
  p[2] = (uint8_t)c;
  p[3] = 255;
}
static uint32_t hsv(float h, float s, float v) {
  float c[3] = { h, s, v }, o[3];
  hsv_rgb(c, o);
  return (uint32_t)(o[0] * 255 + .5f) << 16 | (uint32_t)(o[1] * 255 + .5f) << 8 | (uint32_t)(o[2] * 255 + .5f);
}
static void color_tex(void) {
  static uint8_t t[SVW * SVH * 4];
  int x, y;
  for (y = 0; y < SVH; y++) for (x = 0; x < SVW; x++) put_px(t, SVW, SVH, x, y, hsv(g_hsv[0], (float)x / (SVW - 1), 1 - (float)y / (SVH - 1)));
  {
    float cx = g_hsv[1] * (SVW - 1), cy = (1 - g_hsv[2]) * (SVH - 1);
    int a;
    for (a = 0; a < 90; a++) {
      float q = (float)a / 90 * 2 * PIf;
      put_px(t, SVW, SVH, (int)(cx + cosf(q) * 5 + .5f), (int)(cy + sinf(q) * 5 + .5f), 0x000000);
      put_px(t, SVW, SVH, (int)(cx + cosf(q) * 4 + .5f), (int)(cy + sinf(q) * 4 + .5f), 0xFFFFFF);
    }
  }
  luna_update_texture_rgba("ph:sv", SVW, SVH, t);
  for (y = 0; y < 12; y++) for (x = 0; x < SVW; x++) put_px(t, SVW, 12, x, y, abs(x - (int)(g_hsv[0] * (SVW - 1))) < 2 ? 0xFFFFFF : hsv((float)x / SVW, 1, 1));
  luna_update_texture_rgba("ph:hue", SVW, 12, t);
}
static void color_ui(void) {
  char t[64], id[2][8] = { "c-fg", "c-bg" };
  uint32_t c[2] = { g_fg, g_bg };
  int i;
  for (i = 0; i < 2; i++) {
    snprintf(t, sizeof t, "background:#%06X", c[i]);
    style(by_id(id[i]), t);
  }
  i = by_id("hex");
  if (i >= 0 && luna_focused_element() != i) {
    snprintf(t, sizeof t, "%06X", g_fg);
    luna_set_value(i, t);
  }
  color_tex();
}
static void text_refresh(void);
static void set_fg(uint32_t c) {
  float r[3] = { (float)(c >> 16 & 255) / 255, (float)(c >> 8 & 255) / 255, (float)(c & 255) / 255 }, h[3];
  g_fg = c & 0xFFFFFF;
  rgb_hsv(r, h);
  if (h[1] > 0 && h[2] > 0) g_hsv[0] = h[0];
  if (h[2] > 0) g_hsv[1] = h[1];
  g_hsv[2] = h[2];
  ui(UI_COLOR);
  if (TE.on) text_refresh();
}
static int color_press(double x, double y, int what) {           /* what: 0 find out, 1 field, 2 hue strip */
  int s = by_id("svbox"), u = by_id("huebar");
  Box a = el_box(s), b = el_box(u);
  if (!what) {
    if (!visible(s)) return 0;
    what = inside(a, x, y) ? 1 : inside(b, x, y) ? 2 : 0;
  }
  if (!what) return 0;
  if (what == 1) {
    g_hsv[1] = CLAMP(((float)x - a.x) / a.w, 0, 1);
    g_hsv[2] = 1 - CLAMP(((float)y - a.y) / a.h, 0, 1);
  }
  else g_hsv[0] = CLAMP(((float)x - b.x) / b.w, 0, .9999f);
  g_fg = hsv(g_hsv[0], g_hsv[1], g_hsv[2]);
  ui(UI_COLOR);
  if (TE.on) text_refresh();
  return what;
}

/* ── curves and levels: the picture inside of the adjustment panel ───── */
static Adj *g_ce;
static int g_ce_ch, g_ce_pt = -1, g_hist[4][256];
static char g_ce_owner;       /* what is edited; owner p dialog, a panel */
#define CW 256
#define CH 180
static void curve_tex(void) {
  static uint8_t t[CW * CH * 4];
  int x, y, i, mx = 1, c = g_ce_ch;
  static const uint32_t col[4] = { 0xFFFFFF, 0xFF6A6A, 0x66E07A, 0x6AA8FF };
  if (!g_ce) return;
  for (y = 0; y < CH; y++) for (x = 0; x < CW; x++) put_px(t, CW, CH, x, y, (x % 64 == 0 || y % 45 == 0) ? 0x34373F : 0x1B1D22);
  for (i = 2; i < 254; i++) mx = MAX(mx, g_hist[c][i]);
  for (x = 0; x < CW; x++) {
    int h = MIN((int)(powf((float)g_hist[c][x] / (float)mx, .6f) * (CH - 6)), CH);
    for (y = 0; y < h; y++) put_px(t, CW, CH, x, CH - 1 - y, g_ce->op == OP_LEVELS ? 0x8A92A0 : 0x3E434D);
  }
  if (g_ce->op == OP_CURVES) {
    uint8_t e[256];
    const Curve *v = &g_ce->cv[c];
    int last = -1;
    curve_eval(v, e);
    for (x = 0; x < 256; x++) {
      int q = CH - 1 - e[x] * (CH - 1) / 255, a = last < 0 ? q : MIN(q, last), b = last < 0 ? q : MAX(q, last);
      for (y = a; y <= b; y++) {
        put_px(t, CW, CH, x, y, col[c]);
        put_px(t, CW, CH, x, y + 1, col[c]);
      }
      last = q;
    }
    for (i = 0; i < v->n; i++) {
      int px = v->x[i], py = CH - 1 - v->y[i] * (CH - 1) / 255;
      for (y = -4; y <= 4; y++) for (x = -4; x <= 4; x++) put_px(t, CW, CH, px + x, py + y, abs(x) == 4 || abs(y) == 4 ? 0x000000 : i == g_ce_pt ? ACCENT : 0xFFFFFF);
    }
  }
  else for (i = 0; i < 3; i++) {
      float p = g_ce->p[c * 5 + (i == 0 ? 0 : i == 1 ? 1 : 2)], lo = g_ce->p[c * 5], hi = g_ce->p[c * 5 + 2];
      int q = (int)(i == 1 ? lo + (hi - lo) * powf(.5f, p) : p);
      for (y = 0; y < CH; y++) if (i != 1 || y & 2) put_px(t, CW, CH, CLAMP(q, 0, 255), y, i == 0 ? 0x000000 : i == 1 ? 0x9AA0AA : 0xFFFFFF);
    }
  luna_update_texture_rgba("ph:curve", CW, CH, t);
}
static void adj_controls(Buf *o, const Adj *a, char owner) {       /* sliders and extras for any operation */
  char k[8];
  int i, op = a->op;
  const OpInfo *n = &op_info[op];
  static const char *const ch[4] = { "RGB", "レッド", "グリーン", "ブルー" };
  sl_drop(owner);
  if (op == OP_CURVES || op == OP_LEVELS) {
    buf_str(o, "<div class=\"segs\">");
    for (i = 0; i < 4; i++) buf_fmt(o, "<div class=\"seg%s\" id=\"ch-%d\" onclick=\"cmd\">%s</div>", g_ce_ch == i ? " on" : "", i, ch[i]);
    buf_str(o, "</div><div id=\"curve\"></div>");
  }
  if (op == OP_CURVES) buf_str(o, "<div class=\"hint2\">クリックで点を追加、枠の外へドラッグで削除</div>");
  for (i = 0; i < n->n; i++) {
    snprintf(k, sizeof k, "%c%d", owner, i);
    sl_html(o, k, &n->p[i], a->p[(op == OP_LEVELS ? g_ce_ch * 5 : 0) + i], "sp");
  }
  if (op == OP_PHOTO || op == OP_GRADMAP || op == OP_CLOUDS) {
    buf_fmt(o, "<div class=\"segs\"><div class=\"cw\" style=\"background:#%06X\"></div><div class=\"seg\" id=\"%c-c0\" onclick=\"cmd\">%s</div>", a->c0, owner, op == OP_PHOTO ? "描画色をフィルターに" : "描画色を暗部に");
    if (op != OP_PHOTO) buf_fmt(o, "<div class=\"cw\" style=\"background:#%06X\"></div><div class=\"seg\" id=\"%c-c1\" onclick=\"cmd\">描画色を明部に</div>", a->c1, owner);
    buf_str(o, "</div>");
  }
  if (!n->n && op != OP_CURVES) buf_str(o, "<div class=\"hint2\">設定する項目はありません</div>");
}
static void adj_changed(char owner);
static int curve_press(double x, double y, int phase) {            /* 0 press, 1 drag, 2 release */
  int e = by_id("curve"), i, best = -1;
  Box b;
  Curve *v;
  float cx, cy, d = 12;
  if (!g_ce || g_ce->op != OP_CURVES || !visible(e)) return 0;
  b = el_box(e);
  if (phase == 0 && !inside((Box) {
  b.x - 6, b.y - 6, b.w + 12, b.h + 12
}, x, y)) return 0;
  v = &g_ce->cv[g_ce_ch];
  cx = ((float)x - b.x) / b.w * 255;
  cy = 255 - ((float)y - b.y) / b.h * 255;
  if (phase == 0) {
    for (i = 0; i < v->n; i++) {
      float q = hypotf((float)v->x[i] - cx, (float)v->y[i] - cy);
      if (q < d) {
        d = q;
        best = i;
      }
    }
    if (best < 0 && v->n < 16) {
      int X = CLAMP((int)cx, 0, 255);
      for (i = 0; i < v->n && v->x[i] < X; i++) {} if ((i < v->n && v->x[i] == X) || (i && v->x[i - 1] == X)) return 1;
      memmove(v->x + i + 1, v->x + i, (size_t)(v->n - i));
      memmove(v->y + i + 1, v->y + i, (size_t)(v->n - i));
      v->n++;
      best = i;
      v->x[i] = (uint8_t)X;
      v->y[i] = (uint8_t)CLAMP((int)cy, 0, 255);
    }
    g_ce_pt = best;
    adj_changed(g_ce_owner);
    return 1;
  }
  if (g_ce_pt < 0 || g_ce_pt >= v->n) return 1;
  i = g_ce_pt;
  if (phase == 1) {
    if ((cy < -45 || cy > 300 || cx < -40 || cx > 295) && v->n > 2 && i && i < v->n - 1) {
      memmove(v->x + i, v->x + i + 1, (size_t)(v->n - i - 1));
      memmove(v->y + i, v->y + i + 1, (size_t)(v->n - i - 1));
      v->n--;
      g_ce_pt = -1;
    }
    else {
      v->x[i] = (uint8_t)CLAMP((int)cx, i ? v->x[i - 1] + 1 : 0, i < v->n - 1 ? v->x[i + 1] - 1 : 255);
      v->y[i] = (uint8_t)CLAMP((int)(cy + .5f), 0, 255);
    }
    adj_changed(g_ce_owner);
  }
  return 1;
}

/* ── our own folder ────────────────────────────────────────────────── */
#ifdef __EMSCRIPTEN__
EM_JS(char *, local_get, (void), { let s = null; try {
  s = localStorage.getItem('bphoto-actions');
} catch (e) {} if (!s) return 0; const n = lengthBytesUTF8(s) + 1, p = _malloc(n); stringToUTF8(s, p, n); return p; });
EM_JS(int, local_put, (const char *p), { try {
  localStorage.setItem('bphoto-actions', UTF8ToString(p));
  return 1;
} catch (e) {
  return 0;
}
                                       });
#else
static int app_dir(char *o, size_t cap, const char *sub, int mk) {
  char p[1100];
  int n = 0;
  const char *t = getenv("PH_HOME");  /* for tests */
#ifdef _WIN32
  const wchar_t *h = _wgetenv(L"APPDATA");
  char u[1000];
  if (!h || !WideCharToMultiByte(CP_UTF8, 0, h, -1, u, sizeof u, NULL, NULL)) return 0;
  n = snprintf(p, sizeof p, "%s/" PH_NAME, u);
#elif defined(__ANDROID__)
  const char *h = luna_android_activity() ? luna_android_activity()->internalDataPath : NULL;
  if (!h) return 0;
  n = snprintf(p, sizeof p, "%s", h);
#elif defined(__APPLE__)
  const char *h = getenv("HOME");
  if (!h || !*h) return 0;
  n = snprintf(p, sizeof p, "%s/Library/Application Support/" PH_NAME, h);
#else
  const char *h = getenv("HOME"), *x = getenv("XDG_CONFIG_HOME");
  if (x && *x == '/') n = snprintf(p, sizeof p, "%s/bphoto", x);
  else if (h && *h) n = snprintf(p, sizeof p, "%s/.config/bphoto", h);
  else return 0;
#endif
  if (t && *t) n = snprintf(p, sizeof p, "%s", t);
  if (n >= (int)sizeof p || snprintf(o, cap, "%s%s%s", p, *sub ? "/" : "", sub) >= (int)cap) return 0;
#ifdef _WIN32
  if (mk) {
    wchar_t w[1200];
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
    _wmkdir(w);
    MultiByteToWideChar(CP_UTF8, 0, o, -1, w, 1200);
    _wmkdir(w);
  }
#else
  if (mk) {
    char *s;
    for (s = o + 1; (s = strchr(s, '/')); s++) {
      *s = 0;
      mkdir(o, 0700);
      *s = '/';
    }
    mkdir(o, 0700);
  }
#endif
  return 1;
}
#endif

/* ── actions ───────────────────────────────────────────────────────── */
/* An action is a list of commands as run() takes them, a line each: the name of the step, a tab, the command. */
typedef struct {
  unsigned ser;
  char label[64], c[1000];
} Step;
static struct {
  char name[64];
  Step *s;
  int n;
} g_act[40];
static int g_nact, g_acur = -1, g_recording, g_replay;
static uint32_t g_rec_fg, g_rec_bg;
static void acts_save(void) {
  Buf b = {0};
  int i, k, ok;
  buf_str(&b, "");
  for (i = 0; i < g_nact; i++) {
    buf_fmt(&b, "@%s\n", g_act[i].name);
    for (k = 0; k < g_act[i].n; k++) buf_fmt(&b, "%s\t%s\n", g_act[i].s[k].label, g_act[i].s[k].c);
  }
#ifdef __EMSCRIPTEN__
  ok = local_put(b.p);
#else
  {
    char d[1100], p[1200];
    ok = app_dir(d, sizeof d, "", 1) && snprintf(p, sizeof p, "%s/actions.txt", d) < (int)sizeof p && file_write(p, b.p, b.n);
  }
#endif
  free(b.p);
  if (!ok) toast("アクションを保存できませんでした");
}
static Step *act_step(int a) {
  Step *s;
  g_act[a].s = xrealloc(g_act[a].s, sizeof(Step) * (size_t)(g_act[a].n + 1));
  s = &g_act[a].s[g_act[a].n++];
  memset(s, 0, sizeof *s);
  return s;
}
static void acts_load(void) {
  char *t = NULL, *s, *e;
#ifdef __EMSCRIPTEN__
  t = local_get();
#else
  {
    char d[1100], p[1200];
    size_t n;
    if (app_dir(d, sizeof d, "", 0) && snprintf(p, sizeof p, "%s/actions.txt", d) < (int)sizeof p) t = (char *)file_read(p, &n);
  }
#endif
  for (s = t; s && *s; s = e) {
    char *tab;
    e = s + strcspn(s, "\n");
    if (*e) *e++ = 0;
    if (*s == '@') {
      if (g_nact == COUNT(g_act)) break;
      snprintf(g_act[g_nact++].name, 64, "%s", s + 1);
    }
    else if (g_nact && (tab = strchr(s, '\t'))) {
      Step *q = act_step(g_nact - 1);
      *tab = 0;
      snprintf(q->label, sizeof q->label, "%s", s);
      snprintf(q->c, sizeof q->c, "%s", tab + 1);
    }
  }
  free(t);
  g_acur = g_nact ? 0 : -1;
}
static void rec(const char *f, ...) {                            /* the next commit() gives the step its name */
  va_list a;
  Step *s;
  if (!g_recording || g_replay || g_acur < 0) return;
  if (g_rec_fg != g_fg || g_rec_bg != g_bg) {
    g_rec_fg = g_fg;
    g_rec_bg = g_bg;
    s = act_step(g_acur);
    strcpy(s->label, "色");
    snprintf(s->c, sizeof s->c, "do-col:%06X,%06X", g_fg, g_bg);
  }
  s = act_step(g_acur);
  va_start(a, f);
  vsnprintf(s->c, sizeof s->c, f, a);
  va_end(a);
  for (char *q = s->c; *q; q++) if (*q == '\n' || *q == '\t') *q = ' ';
}
static void rec_named(const char *name) {
  int k;
  if (!g_recording || g_replay || g_acur < 0) return;
  for (k = g_act[g_acur].n - 1; k >= 0 && !g_act[g_acur].s[k].ser; k--) {
    Step *s = &g_act[g_acur].s[k];
    s->ser = D->hist[D->ih].serial;
    if (!*s->label) snprintf(s->label, sizeof s->label, "%s", name);
  }
}
static void rec_undone(unsigned ser) {
  if (g_recording && g_acur >= 0) while (g_act[g_acur].n && g_act[g_acur].s[g_act[g_acur].n - 1].ser == ser) g_act[g_acur].n--;
  g_rec_fg = 0xFF000000;
}
static void rec_label(const char *t) {
  if (g_recording && !g_replay && g_acur >= 0 && g_act[g_acur].n) snprintf(g_act[g_acur].s[g_act[g_acur].n - 1].label, 64, "%s", t);
}
static void rec_cmd(const char *c) {                             /* commands that need no more than their name */
  static const char *const ok[] = { "c-newlayer", "c-dup", "c-del", "c-group", "c-ungroup", "c-clip", "c-mask", "c-maskon", "c-maskapply", "c-maskdel", "c-up", "c-down", "c-raster", "c-merge", "c-stamp", "c-flatten", "c-lock1", "c-lock2", "c-auto0", "c-auto1", "c-auto2", "c-desat", "c-cropsel", "c-trim", "c-lfh", "c-lfv", "c-all", "c-none", "c-inv", "c-selalpha", "c-selmask", "c-copy", "c-copym", "c-cut", "c-paste", "c-clear", "c-fillfg", "c-fillbg", "c-healfill", "c-smart", "c-textshape", "pa-sel", "pa-fill", "pa-del", "pa-trace" }, *const pre[] = { "mode:", "rot:", "flip:", "angle:", "strokesel:", "na-" };
  int i;
  if (!g_recording || g_replay) return;
  for (i = 0; i < COUNT(ok); i++) if (!strcmp(ok[i], c)) {
      rec("%s", c);
      return;
    }
  for (i = 0; i < COUNT(pre); i++) if (!strncmp(c, pre[i], strlen(pre[i]))) {
      rec("%s", c);
      return;
    }
  if (!strncmp(c, "selm:", 5) && strchr(c + 5, ':')) rec("%s", c);
}
static void adj_text(const Adj *a, char *o, size_t cap) {
  Buf b = {0};
  int k, j, n = a->op == OP_LEVELS ? 20 : op_info[a->op].n;
  buf_fmt(&b, "%d %u %u", a->op, a->c0, a->c1);
  for (k = 0; k < n; k++) buf_fmt(&b, " %.5g", a->p[k]);
  if (a->op == OP_CURVES) for (k = 0; k < 4; k++) {
      buf_fmt(&b, " %d", a->cv[k].n);
      for (j = 0; j < a->cv[k].n; j++) buf_fmt(&b, " %d %d", a->cv[k].x[j], a->cv[k].y[j]);
    }
  snprintf(o, cap, "%s", b.p);
  free(b.p);
}
static int adj_parse(const char *s, Adj *a) {
  char *e;
  int op = (int)strtol(s, &e, 10), k, j, n;
  if (e == s || op < 0 || op >= OP_COUNT) return 0;
  adj_init(a, op);
  a->c0 = (uint32_t)strtoul(e, &e, 10) & 0xFFFFFF;
  a->c1 = (uint32_t)strtoul(e, &e, 10) & 0xFFFFFF;
  n = op == OP_LEVELS ? 20 : op_info[op].n;
  for (k = 0; k < n; k++) {
    const Param *p = &op_info[op].p[op == OP_LEVELS ? k % 5 : k];
    char *q;
    float v = strtof(e, &q);
    if (q == e) return 0;
    e = q;
    if (v == v) a->p[k] = CLAMP(v, p->lo, p->hi);
  }
  if (op == OP_CURVES) for (k = 0; k < 4; k++) {
      Curve c;
      memset(&c, 0, sizeof c);
      c.n = (int)strtol(e, &e, 10);
      if (c.n < 2 || c.n > 16) return 0;
      for (j = 0; j < c.n; j++) {
        long x = strtol(e, &e, 10), y = strtol(e, &e, 10);
        if (x < 0 || x > 255 || y < 0 || y > 255 || (j && x <= c.x[j - 1])) return 0;
        c.x[j] = (uint8_t)x;
        c.y[j] = (uint8_t)y;
      }
      a->cv[k] = c;
    }
  return 1;
}
static void rec_adj(const char *what, const Adj *a) {
  char t[960];
  if (!g_recording || g_replay) return;
  adj_text(a, t, sizeof t);
  rec("%s:%s", what, t);
}
static void act_stop(void) {
  if (!g_recording) return;
  g_recording = 0;
  acts_save();
  toast(g_act[g_acur].n ? "記録を終わりました" : "何も記録されませんでした");
  ui(UI_LAYERS);
}

/* ── automatic copies ──────────────────────────────────────────────── */
/* A picture with unsaved changes is copied into our own folder (web: IndexedDB) from time to time, and the copy
 * goes when the picture is saved or given up.  Every running program holds a lock; copies whose lock is free were left
 * behind by one that ended badly, and are offered at the next start.  The file of the user is never touched. */
static struct {
  double every, next;
  int failed, off, ids;
} g_rec = { 15, 0, 0, 0, 0 };
static struct {
  Buf b[16];
  int n, ready;
} g_orph;
#define REC_MARK "bPhoto recovery 1"
#ifdef __EMSCRIPTEN__
EM_JS(void, rec_start, (void), {
  const M = Module.rec = {}; M.id = Date.now().toString(36) + Math.random().toString(36).slice(2, 8); M.old = [];
M.db = new Promise((ok, no) => { const r = indexedDB.open('bphoto', 1); r.onupgradeneeded = () => r.result.createObjectStore('rec', { keyPath: 'id' }); r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error); });
  M.run = async (mode, f) => { const db = await M.db; return new Promise((ok, no) => { const t = db.transaction('rec', mode), r = f(t.objectStore('rec')); t.oncomplete = () => ok(r.result); t.onerror = t.onabort = () => no(t.error); }); };
  M.q = M.db.catch(() => {}); M.add = (f) => { M.q = M.q.then(f).catch(() => _web_rec_failed()); };
  const locks = navigator.locks; if (locks) locks.request('bphoto-' + M.id, () => new Promise(() => {}));
  M.scan = async () => {
    if (!locks) return;                                      /* without locks nobody can tell a crashed tab from an open one */
    const all = (await M.run('readonly', (s) => s.getAll())).filter((e) => e.s !== M.id).sort((a, b) => b.t - a.t), mine = {};
    for (const e of all) {
    if (!(e.s in mine)) mine[e.s] = await new Promise((ok) => locks.request('bphoto-' + e.s, {
ifAvailable: true
      }, (l) => {
        ok(!!l);
        return l ? new Promise(() => {}) : null;
        }));
      if (!mine[e.s] || M.old.length >= 14) continue;
      M.old.push(e.id);
      const p = _malloc(e.data.length);
      HEAPU8.set(e.data, p);
      _web_orphan(p, e.data.length);
      _free(p);
    }
    if (M.old.length) _web_orphans();
  };
const look = async (n) => { try {
      await M.scan();
    } catch (e) {
      console.warn(e);
    } if (!M.old.length && n < 5) setTimeout(() => look(n + 1), 1000 * (n + 1));
  }; look(0);   /* the lock of a crashed tab lives on for some seconds */
  document.addEventListener('visibilitychange', () => { if (document.hidden) _web_hidden(); }); window.addEventListener('pagehide', () => _web_hidden());
});
EM_JS(int, rec_write, (int k, const char *p, int n), { const M = Module.rec, data = HEAPU8.slice(p, p + n); M.add(() => M.run('readwrite', (s) => s.put({ id: M.id + '-' + k, s: M.id, t: Date.now(), data }))); return 1; });
EM_JS(void, rec_erase, (int k), { const M = Module.rec; M.add(() => M.run('readwrite', (s) => s.delete(M.id + '-' + k))); });
EM_JS(void, orphans_erase, (void), { const M = Module.rec; for (const id of M.old) M.add(() => M.run('readwrite', (s) => s.delete(id))); M.old = []; });
#else
static char g_rec_id[40], g_old[16][64], g_old_lock[16][64];
static int g_nold, g_nold_lock;
#ifdef _WIN32
typedef HANDLE Lock;
#define NOLOCK INVALID_HANDLE_VALUE
static Lock lock_take(const char *p) {
  wchar_t w[1300];
  MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1300);
  return CreateFileW(w, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
}
static void lock_free(Lock l, const char *p) {
  (void)p;
  CloseHandle(l);
}
#else
typedef int Lock;
#define NOLOCK (-1)
static Lock lock_take(const char *p) {
  int f = open(p, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (f >= 0 && flock(f, LOCK_EX | LOCK_NB)) {
    close(f);
    f = -1;
  }
  return f;
}
static void lock_free(Lock l, const char *p) {
  file_remove(p);
  close(l);
}
#endif
static Lock g_lock = NOLOCK, g_olock[16];
static int rec_path(char *o, size_t cap, const char *id, const char *ext, int mk) {
  char d[1100];
  return app_dir(d, sizeof d, "recovery", mk) && snprintf(o, cap, "%s/%s%s", d, id, ext) < (int)cap;
}
static int rec_write(int k, const char *b, int n) {
  char p[1300], e[40];
  if (g_lock == NOLOCK) {
#ifdef _WIN32
    unsigned long pid = GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    snprintf(g_rec_id, sizeof g_rec_id, "%llx_%lx", (long long)time(NULL), pid);
    if (!rec_path(p, sizeof p, g_rec_id, ".lock", 1) || (g_lock = lock_take(p)) == NOLOCK) return 0;
  }
  snprintf(e, sizeof e, "-%d.rec", k);
  return rec_path(p, sizeof p, g_rec_id, e, 1) && file_write(p, b, (size_t)n);
}
static void rec_erase(int k) {
  char p[1300], e[40];
  snprintf(e, sizeof e, "-%d.rec", k);
  if (g_lock != NOLOCK && rec_path(p, sizeof p, g_rec_id, e, 0)) file_remove(p);
}
static void rec_end(void) {
  char p[1300];
  if (g_lock != NOLOCK && rec_path(p, sizeof p, g_rec_id, ".lock", 0)) lock_free(g_lock, p);
  g_lock = NOLOCK;
}
static void rec_found(const char *name) {                        /* time_pid-number.rec */
  char id[64], p[1300];
  size_t l = strlen(name), n;
  const char *z = strrchr(name, '-');
  int i;
  Lock k;
  unsigned char *f;
  if (l < 6 || l > 60 || strcmp(name + l - 4, ".rec") || !z || g_nold == 14) return;
  snprintf(id, sizeof id, "%.*s", (int)(z - name), name);
  for (i = 0; i < g_nold_lock && strcmp(g_old_lock[i], id); i++) {}
  if (i == g_nold_lock) {
    if (!rec_path(p, sizeof p, id, ".lock", 0) || g_nold_lock == 16 || (k = lock_take(p)) == NOLOCK) return;
    strcpy(g_old_lock[i], id);
    g_olock[g_nold_lock++] = k;
  }
  if (!rec_path(p, sizeof p, name, "", 0) || !(f = file_read(p, &n))) return;
  snprintf(g_old[g_nold++], 64, "%s", name);
  buf_add(&g_orph.b[g_orph.n++], f, n);
  free(f);
}
static void rec_start(void) {
  char d[1100];
  if (!app_dir(d, sizeof d, "recovery", 0)) return;
#ifdef _WIN32
  {
    char p[1200], u[600];
    wchar_t w[1200];
    WIN32_FIND_DATAW e;
    HANDLE h;
    snprintf(p, sizeof p, "%s/*.rec", d);
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
    if ((h = FindFirstFileW(w, &e)) != INVALID_HANDLE_VALUE) {
      do {
        WideCharToMultiByte(CP_UTF8, 0, e.cFileName, -1, u, sizeof u, NULL, NULL);
        rec_found(u);
      }
      while (FindNextFileW(h, &e));
      FindClose(h);
    }
  }
#else
  {
    DIR *h = opendir(d);
    struct dirent *e;
    while (h && (e = readdir(h))) rec_found(e->d_name);
    if (h) closedir(h);
  }
#endif
  g_orph.ready = g_orph.n > 0;
}
static void orphans_erase(void) {
  char p[1300];
  int i;
  for (i = 0; i < g_nold; i++) if (rec_path(p, sizeof p, g_old[i], "", 0)) file_remove(p);
  for (i = 0; i < g_nold_lock; i++) if (rec_path(p, sizeof p, g_old_lock[i], ".lock", 0)) lock_free(g_olock[i], p);
  g_nold = g_nold_lock = 0;
}
#endif
static int rec_save(Doc *d) {                                    /* in the copy: a line each for the mark, path, title and time, then the .bph */
  Buf b = {0};
  int ok;
  unsigned ser = d->nh ? d->hist[d->ih].serial : 0;
  if (!doc_changed(d) || (d->rec_id && d->rec_serial == ser)) return 0;
  if (!d->rec_id) d->rec_id = ++g_rec.ids;
  buf_fmt(&b, REC_MARK "\n%s\n%s\n%lld\n", strchr(d->path, '\n') ? "" : d->path, d->title, (long long)time(NULL));
  doc_pack(d, &b);
  ok = b.n < 0x7FFFFFFF && rec_write((int)d->rec_id, b.p, (int)b.n);
  free(b.p);
  if (ok) d->rec_serial = ser;
  else if (!g_rec.failed) {
    g_rec.failed = 1;
    toast("自動保存できません。こまめに保存してください");
  }
  return 1;
}
static void rec_clean(Doc *d) {
  if (d->rec_id && !g_rec.off) {
    rec_erase((int)d->rec_id);
    d->rec_id = 0;
  }
}

/* ── panels ────────────────────────────────────────────────────────── */
static unsigned g_adj_id;
static struct {
  unsigned id, rev, mrev;
} g_thumb[400];
static int g_nthumb;
static void thumb(const Img *m, const char *key) {
  static uint8_t t[44 * 34 * 4];
  float s = fminf(44.f / (float)D->w, 34.f / (float)D->h), ox = (44 - (float)D->w * s) / 2, oy = (34 - (float)D->h * s) / 2;
  int x, y, i, j;
  for (y = 0; y < 34; y++) for (x = 0; x < 44; x++) {
      float X0 = ((float)x - ox) / s, Y0 = ((float)y - oy) / s;
      int r = 0, g = 0, b = 0, a = 0, k = (x / 5 + y / 5) & 1 ? 200 : 255, in = X0 >= -.01f && Y0 >= -.01f && X0 < (float)D->w && Y0 < (float)D->h;
      if (!in) {
        put_px(t, 44, 34, x, y, 0x2A2D34);
        continue;
      }
      for (j = 0; j < 3; j++) for (i = 0; i < 3; i++) {
          int X = (int)(X0 + ((float)i + .5f) / 3 / s) - m->x, Y = (int)(Y0 + ((float)j + .5f) / 3 / s) - m->y;
          const uint8_t *p;
          if (X < 0 || Y < 0 || X >= m->w || Y >= m->h) {
            if (m->ch == 1) {
              r += m->def;
              g += m->def;
              b += m->def;
              a += 255;
            }
            continue;
          }
          p = m->d + ((size_t)Y * (size_t)m->w + (size_t)X) * (size_t)m->ch;
          if (m->ch == 1) {
            r += p[0];
            g += p[0];
            b += p[0];
            a += 255;
          }
          else {
            r += p[0] * p[3] / 255;
            g += p[1] * p[3] / 255;
            b += p[2] * p[3] / 255;
            a += p[3];
          }
        }
      a /= 9;
      r = MIN(r / 9 + k * (255 - a) / 255, 255);
      g = MIN(g / 9 + k * (255 - a) / 255, 255);
      b = MIN(b / 9 + k * (255 - a) / 255, 255);
      put_px(t, 44, 34, x, y, (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b);
    }
  luna_update_texture_rgba(key, 44, 34, t);
}
static void thumbs(void) {
  int i, k;
  char key[24];
  for (i = 0; i < D->n; i++) {
    Layer *l = &D->l[i];
    for (k = 0; k < g_nthumb && g_thumb[k].id != l->id + ((unsigned)(uintptr_t)D << 8); k++) {} if (k == g_nthumb) {
      if (k == COUNT(g_thumb)) {
        g_nthumb = 0;
        k = 0;
      }
      g_nthumb++;
      g_thumb[k].id = l->id + ((unsigned)(uintptr_t)D << 8);
      g_thumb[k].rev = 0;
    }
    if (g_thumb[k].rev == l->rev) continue;
    g_thumb[k].rev = l->rev;
    if (HAS_PX(l)) {
      snprintf(key, sizeof key, "ph:t%u", l->id);
      thumb(&l->px, key);
    }
    if (l->has_mask) {
      snprintf(key, sizeof key, "ph:m%u", l->id);
      thumb(&l->mask, key);
    }
  }
}
static void adj_hist(void) {
  Layer *l = doc_cur(D);
  int v;
  if (l && l->kind == L_ADJ && (l->adj.op == OP_CURVES || l->adj.op == OP_LEVELS)) {
    v = l->vis;
    l->vis = 0;
    doc_dirty_all(D);
    doc_histogram(D, g_hist);
    l->vis = v;
    doc_dirty_all(D);
  }
}
static int adj_icon(int op) {
  static const int t[OP_ADJ_COUNT] = { 0xf185, 0xf080, 0xf201, 0xf0eb, 0xf06d, 0xf53f, 0xf24e, 0xf042, 0xf030, 0xf1de, 0xf2c9, 0xf2f1, 0xf5fd, 0xf042, 0xf043, 0xf186 };
  return t[op];
}
static void layers_html(Buf *o) {
  int i, k;
  const Layer *c = doc_cur(D);
  static const Param op = { "不透明度", 0, 100, 100, 1 };
  int hide = 0;
  sl_drop('l');
  buf_str(o, "<div class=\"pr\">");
  drop(o, "p-lmode", "", c ? blend_info[c->mode].label : "通常", 132);
  btn(o, "c-lock1", 0xf5fd, NULL, c && c->lock == 1);
  btn(o, "c-lock2", 0xf023, NULL, c && c->lock == 2);
  buf_str(o, "</div>");
  if (c) sl_html(o, "l0", &op, roundf(c->op * 100), "sp");
  buf_str(o, "<div id=\"rows\">");
  for (i = D->n - 1; i >= 0; i--) {
    const Layer *l = &D->l[i];
    if (hide && l->depth >= hide) continue;
    hide = l->kind == L_GROUP && !l->open ? l->depth + 1 : 0;
    buf_fmt(o, "<div class=\"lr%s\" id=\"row-%d\"><div class=\"ey\" id=\"le-%d\" onclick=\"cmd\"><span class=\"ic%s\">%s</span></div><div style=\"width:%dpx;height:4px;flex-shrink:0\"></div>", i == D->cur ? " on" : "", i, i, l->vis ? "" : " dim", ic(l->vis ? 0xf06e : 0xf070), l->depth * 13 + (l->clip ? 12 : 0));
    if (l->clip) buf_fmt(o, "<span class=\"ic sm\">%s</span>", ic(0xf149));
    if (l->kind == L_GROUP) buf_fmt(o, "<div class=\"gi\" id=\"lo-%d\" onclick=\"cmd\"><span class=\"ic sm\">%s</span><span class=\"ic\">%s</span></div>", i, ic(l->open ? 0xf078 : 0xf054), ic(l->open ? 0xf07c : 0xf07b));
    else if (l->kind == L_ADJ) buf_fmt(o, "<div class=\"ti%s\" id=\"lt-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", i == D->cur && !D->on_mask ? " cur" : "", i, ic(adj_icon(l->adj.op)));
    else buf_fmt(o, "<div class=\"th%s\" id=\"lt-%d\" onclick=\"cmd\" style=\"background-image:url('ph:t%u')\"></div>", i == D->cur && !D->on_mask ? " cur" : "", i, l->id);
    if (l->has_mask) buf_fmt(o, "<div class=\"th%s%s\" id=\"lm-%d\" onclick=\"cmd\" style=\"background-image:url('ph:m%u')\"></div>", i == D->cur && D->on_mask ? " cur" : "", l->mask_on ? "" : " dim", i, l->id);
    if (l->kind >= L_TEXT) buf_fmt(o, "<span class=\"ic sm\">%s</span>", ic(l->kind == L_TEXT ? 0xf031 : l->kind == L_SMART ? 0xf1b2 : 0xf61f));
    buf_fmt(o, "<div class=\"nm\" id=\"ln-%d\" onclick=\"cmd\">", i);
    hesc(o, l->name);
    buf_str(o, "</div>");
    if (layer_fx(l)) buf_fmt(o, "<div class=\"fx\" id=\"lf-%d\" onclick=\"cmd\">fx</div>", i);
    if (l->lock) buf_fmt(o, "<span class=\"ic sm\">%s</span>", ic(0xf023));
    buf_str(o, "</div>");
  }
  buf_str(o, "</div><div class=\"pb\">");
  {
    static const struct {
      const char *id;
      int i;
    } b[] = { {"c-fx", 0xf72b}, {"c-mask", 0xf6fa}, {"p-newadj", 0xf042}, {"c-group", 0xf07b}, {"c-newlayer", 0xf067}, {"c-dup", 0xf0c5}, {"c-del", 0xf2ed} };
    for (k = 0; k < COUNT(b); k++) btn(o, b[k].id, b[k].i, NULL, 0);
  }
  buf_str(o, "</div>");
}
static void panel_html(void) {
  Buf o = {0};
  int i;
  Layer *l = doc_cur(D);
  static const char *const tab[4][2] = { {"l", "レイヤー"}, {"a", "補正"}, {"h", "履歴"}, {"x", "アクション"} };
  Box old = el_box(by_id("rows"));
  (void)old;
  if (g_ce_owner == 'a') g_ce = NULL;
  buf_str(&o, "<div class=\"ptabs\">");
  for (i = 0; i < 4; i++) buf_fmt(&o, "<div class=\"pt%s\" id=\"pt-%s\" onclick=\"cmd\">%s</div>", tab[i][0][0] == g_ptab ? " on" : "", tab[i][0], tab[i][1]);
  buf_str(&o, "</div>");
  sl_drop('a');
  sl_drop('l');
  if (g_ptab == 'l') {
    thumbs();
    layers_html(&o);
  }
  else if (g_ptab == 'a') {
    buf_str(&o, "<div class=\"psc\">");
    if (l && l->kind == L_ADJ) {
      if (g_adj_id != l->id) {
        g_adj_id = l->id;
        g_ce_ch = 0;
        g_ce_pt = -1;
        adj_hist();
      }
      if (!g_ce) {
        g_ce = &l->adj;
        g_ce_owner = 'a';
      }
      buf_fmt(&o, "<div class=\"ph\">%s</div>", op_info[l->adj.op].label);
      adj_controls(&o, &l->adj, 'a');
      buf_str(&o, "<div class=\"segs\">");
      btn(&o, "a-reset", 0xf2ea, "初期値", 0);
      btn(&o, "c-del", 0xf2ed, "削除", 0);
      buf_str(&o, "</div>");
    }
    buf_str(&o, "<div class=\"ph\">調整レイヤーを追加</div><div class=\"ag\">");
    for (i = 0; i < OP_ADJ_COUNT; i++) if (adj_can_layer(i)) buf_fmt(&o, "<div class=\"ab\" id=\"na-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"al\">%s</span></div>", i, ic(adj_icon(i)), op_info[i].label);
    buf_str(&o, "</div></div>");
  } else if (g_ptab == 'x') {
    int k;
    buf_str(&o, "<div class=\"psc\">");
    if (!g_nact) buf_str(&o, "<div class=\"dl\">操作の流れを記録して、ほかの画像でも繰り返せます。補正、フィルター、レイヤー、選択範囲、変形などが対象で、ブラシで描いた線と文字は記録されません。</div>");
    for (i = 0; i < g_nact; i++) {
      buf_fmt(&o, "<div class=\"hi%s\" id=\"ai-%d\" onclick=\"cmd\">", i == g_acur ? " on" : "", i);
      hesc(&o, g_act[i].name);
      buf_str(&o, "</div>");
      if (i == g_acur) for (k = 0; k < g_act[i].n && k < 200; k++) {
          buf_str(&o, "<div class=\"st\">");
          hesc(&o, *g_act[i].s[k].label ? g_act[i].s[k].label : g_act[i].s[k].c);
          buf_str(&o, "</div>");
        }
    }
    buf_str(&o, "</div><div class=\"pb\">");
    if (g_recording) btn(&o, "ac-stop", 0xf04d, "記録を終わる", 1);
    else {
      btn(&o, "ac-rec", 0xf111, "記録", 0);
      if (g_acur >= 0) {
        btn(&o, "ac-play", 0xf04b, "再生", 0);
        btn(&o, "ac-all", 0, "全画像に", 0);
        btn(&o, "ac-name", 0xf303, NULL, 0);
        btn(&o, "ac-del", 0xf2ed, NULL, 0);
      }
    }
    buf_str(&o, "</div>");
  } else {
    buf_str(&o, "<div class=\"psc\">");
    for (i = D->nh - 1; i >= 0; i--) {
      buf_fmt(&o, "<div class=\"hi%s\" id=\"hi-%d\" onclick=\"cmd\">", i == D->ih ? " on" : i > D->ih ? " dim" : "", i);
      hesc(&o, D->hist[i].name);
      buf_str(&o, "</div>");
    }
    buf_str(&o, "</div>");
  }
  html(E_PBODY, o.p);
  free(o.p);
  if (g_ptab == 'a' && g_ce && g_ce_owner == 'a' && by_id("curve") >= 0) {
    curve_tex();
    luna_set_background_image(by_id("curve"), "ph:curve");
  }
}
static void docs_html(void) {
  Buf o = {0};
  int i;
  char w[400];
  for (i = 0; i < g_nd; i++) {
    buf_fmt(&o, "<div class=\"dt0%s\"><div class=\"dn\" id=\"dc-%d\" onclick=\"cmd\">", g_docs[i] == D ? " on" : "", i);
    hesc(&o, doc_name(g_docs[i]));
    if (doc_changed(g_docs[i])) buf_str(&o, " •");
    buf_fmt(&o, "</div><div class=\"dx\" id=\"dx-%d\" onclick=\"cmd\"><span class=\"ic sm\">%s</span></div></div>", i, ic(0xf00d));
  }
  html(E_DOCS, o.p);
  free(o.p);
  snprintf(w, sizeof w, "%.300s%s - " PH_NAME, doc_name(D), doc_changed(D) ? " •" : "");
  luna_platform_set_title(w);
}

/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct {
  char cmd[64], label[96], key[24];
  int on;
} MItem;
static MItem g_menu[90];
static int g_nmenu, g_menu_on;
static char g_from[32];
static float g_mx, g_my;
static void menu_close(void) {
  if (g_menu_on) {
    g_menu_on = 0;
    show(E_MENU, 0);
    redraw();
  }
}
static void mi(const char *cmd, const char *label, const char *key, int on) {
  if (g_nmenu < COUNT(g_menu)) {
    MItem *m = &g_menu[g_nmenu++];
    snprintf(m->cmd, sizeof m->cmd, "%s", cmd);
    snprintf(m->label, sizeof m->label, "%s", label);
    snprintf(m->key, sizeof m->key, "%s", key);
    m->on = on;
  }
}
static const char *kk(const char *s) {
  static char t[8][24];
  static int n;
  char *p = t[n = (n + 1) & 7];
  const char *q = s;
  int sh = *q == '^';
  if (sh) q++;
  snprintf(p, 24, "%s%s%s", sh ? MAC ? "⇧" : "Shift+" : "", MAC ? "⌘" : "Ctrl+", q);
  return p;
}
static void menu_open(float x, float y, float w) {
  Buf o = {0};
  int i;
  float h = 10, H = luna_window_height - 6, W = luna_window_width - 4;
  char t[64];
  g_mx = x;
  g_my = y;
  for (i = 0; i < g_nmenu; i++) {
    const MItem *m = &g_menu[i];
    if (!*m->label) {
      buf_str(&o, "<div class=\"sep\"></div>");
      h += 9;
      continue;
    }
    if (!*m->cmd) {
      buf_fmt(&o, "<div class=\"mh\">%s</div>", m->label);
      h += 22;
      continue;
    }
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\"><span class=\"mk ic sm\">%s</span><span class=\"ml\">", m->on ? " on" : "", i, m->on ? ic(0xf00c) : "");
    hesc(&o, m->label);
    buf_fmt(&o, "</span><span class=\"mq%s\">%s</span></div>", *m->key == '>' ? " ic sm" : "", *m->key == '>' ? ic(0xf054) : m->key);
    h += 27;
  }
  if (h > H - 40) h = H - 40;
  if (y + h > H) y = fmaxf(H - h, 4);
  if (x + w > W) x = fmaxf(W - w, 4);
  html(E_MENU, o.p);
  free(o.p);
  snprintf(t, sizeof t, "width:%.0fpx;height:%.0fpx", w, h);
  style(g_el[E_MENU], t);
  show(E_MENU, 1);
  luna_set_position(g_el[E_MENU], x, y);
  g_menu_on = 1;
  redraw();
}
static void op_menu(char group) {
  int i;
  char c[24];
  for (i = 0; i < OP_COUNT; i++) if (op_info[i].group == group) {
      char t[96];
      snprintf(c, sizeof c, "op:%d", i);
      snprintf(t, sizeof t, "%s%s", op_info[i].label, op_info[i].n || i == OP_CURVES ? "…" : "");
      mi(c, t, i == OP_LEVELS ? kk("L") : i == OP_CURVES ? kk("M") : i == OP_HUESAT ? kk("U") : i == OP_BALANCE ? kk("B") : i == OP_INVERT ? kk("I") : "", 0);
    }
}
static void mode_menu(int pass, int cur) {
  int i;
  char c[24];
  for (i = pass ? 0 : 1; i < BM_COUNT; i++) {
    snprintf(c, sizeof c, "mode:%d", i);
    mi(c, blend_info[i].label, "", i == cur);
    if (i == BM_DISSOLVE || i == BM_DARKERCOLOR || i == BM_LIGHTERCOLOR || i == BM_HARDMIX || i == BM_DIVIDE) mi("", "", "", 0);
  }
}
static void menu_for(const char *id) {
  Box b = el_box(by_id(id));
  Layer *l = doc_cur(D);
  float w = 250, y = b.y + b.h + 2;
  int i;
  char c[96];
  static const char fg[] = "bsnyxdro";
  static const char *const fn[] = { "ぼかし", "シャープ", "ノイズ", "表現手法", "ピクセレート", "変形", "描画", "その他" };
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  snprintf(g_from, sizeof g_from, "%s", id);
  g_nmenu = 0;
  if (!strcmp(id, "p-file")) {
    mi("c-new", "新規…", kk("N"), 0);
    mi("c-open", "開く…", kk("O"), 0);
    mi("c-place", "画像をレイヤーとして配置…", "", 0);
    mi("", "", "", 0);
    mi("c-save", "保存", kk("S"), 0);
    mi("saveas:bph", "別名で保存 (.bph)…", kk("^S"), 0);
    mi("saveas:psd", "Photoshop 形式で保存 (.psd)…", "", 0);
    mi("", "", "", 0);
    mi("sm:P", "RGB 書き出しプロファイル", ">", 0);
    mi("saveas:tif", "TIFF に書き出し…", "", 0);
    mi("saveas:png", "PNG に書き出し…", "", 0);
    mi("c-jpeg", "JPEG に書き出し…", "", 0);
    mi("saveas:bmp", "BMP に書き出し…", "", 0);
    mi("saveas:tga", "TGA に書き出し…", "", 0);
    mi("", "", "", 0);
    mi("c-close", "閉じる", kk("W"), 0);
    mi("c-about", PH_NAME " について", "", 0);
    if (!MOBILE && sizeof(void *) > 4) mi("c-quit", "終了", kk("Q"), 0);
  } else if (!strcmp(id, "p-edit")) {
    mi("c-undo", "元に戻す", kk("Z"), 0);
    mi("c-redo", "やり直す", kk("^Z"), 0);
    mi("", "", "", 0);
    mi("c-cut", "切り取り", kk("X"), 0);
    mi("c-copy", "コピー", kk("C"), 0);
    mi("c-copym", "結合部分をコピー", kk("^C"), 0);
    mi("c-paste", "貼り付け", kk("V"), 0);
    mi("c-clear", "消去", "Delete", 0);
    mi("", "", "", 0);
    mi("c-fillfg", "描画色で塗りつぶし", MAC ? "⌥Delete" : "Alt+Backspace", 0);
    mi("c-fillbg", "背景色で塗りつぶし", kk("Delete"), 0);
    mi("c-healfill", "周囲から修復して塗りつぶし", "", 0);
    mi("c-strokesel", "境界線を描く…", "", 0);
    mi("", "", "", 0);
    mi("c-xform", "自由変形", kk("T"), 0);
    mi("c-lfh", "レイヤーを左右に反転", "", 0);
    mi("c-lfv", "レイヤーを上下に反転", "", 0);
  } else if (!strcmp(id, "p-image")) {
    mi("sm:M", "カラーモード", ">", 0);
    mi("sm:a", "色調補正", ">", 0);
    mi("c-auto0", "自動トーン補正", kk("^L"), 0);
    mi("c-auto1", "自動コントラスト", "", 0);
    mi("c-auto2", "平均化 (イコライズ)", "", 0);
    mi("c-desat", "彩度を下げる", kk("^U"), 0);
    mi("", "", "", 0);
    mi("c-size", "画像解像度…", "", 0);
    mi("c-canvas", "カンバスサイズ…", "", 0);
    mi("c-cropsel", "選択範囲で切り抜き", "", 0);
    mi("c-trim", "余白を切り詰める", "", 0);
    mi("", "", "", 0);
    mi("rot:1", "右に 90° 回転", "", 0);
    mi("rot:3", "左に 90° 回転", "", 0);
    mi("rot:2", "180° 回転", "", 0);
    mi("c-angle", "角度を指定して回転…", "", 0);
    mi("flip:0", "カンバスを左右に反転", "", 0);
    mi("flip:1", "カンバスを上下に反転", "", 0);
  } else if (!strcmp(id, "p-layer")) {
    mi("c-newlayer", "新規レイヤー", kk("^N"), 0);
    mi("sm:j", "新規調整レイヤー", ">", 0);
    mi("c-dup", "レイヤーを複製 / 選択範囲を複製", kk("J"), 0);
    mi("c-del", "レイヤーを削除", "", 0);
    mi("c-rename", "名前を変更…", "", 0);
    mi("c-fx", "レイヤー効果…", "", 0);
    mi("", "", "", 0);
    mi("c-group", "グループ化", kk("G"), 0);
    mi("c-ungroup", "グループ解除", kk("^G"), 0);
    mi("c-clip", "下のレイヤーでクリッピング", "", l && l->clip);
    mi("", "", "", 0);
    mi("c-mask", "マスクを追加", "", 0);
    mi("c-maskon", "マスクを使用", "", l && l->has_mask && l->mask_on);
    mi("c-maskapply", "マスクを適用", "", 0);
    mi("c-maskdel", "マスクを削除", "", 0);
    mi("", "", "", 0);
    mi("c-up", "前面へ", kk("]"), 0);
    mi("c-down", "背面へ", kk("["), 0);
    mi("", "", "", 0);
    if (l && l->kind == L_SMART) {
      mi("c-smopen", "スマートオブジェクトの中身を編集", "", 0);
      mi("c-smrep", "中身を別の画像に置き換え…", "", 0);
    }
    else mi("c-smart", "スマートオブジェクトに変換", "", 0);
    if (l && l->kind == L_TEXT) mi("c-textshape", "文字をシェイプに変換", "", 0);
    mi("c-raster", "ラスタライズ", "", 0);
    mi("", "", "", 0);
    mi("c-merge", "下のレイヤーと結合 / グループを結合", kk("E"), 0);
    mi("c-stamp", "表示レイヤーを複製して結合", "", 0);
    mi("c-flatten", "画像を統合", "", 0);
    w = 300;
  } else if (!strcmp(id, "p-select")) {
    mi("c-all", "すべてを選択", kk("A"), 0);
    mi("c-none", "選択を解除", kk("D"), 0);
    mi("c-inv", "選択範囲を反転", kk("^I"), 0);
    mi("", "", "", 0);
    mi("c-colorrange", "描画色の範囲を選択", "", 0);
    mi("c-selalpha", "レイヤーの不透明部分を選択", "", 0);
    mi("c-selmask", "マスクを選択範囲に", "", 0);
    mi("pa-sel", "パスを選択範囲に", "", 0);
    mi("pa-trace", "選択範囲からパスを作る", "", 0);
    mi("", "", "", 0);
    for (i = 0; i < 5; i++) {
      static const char *const n[] = { "境界をぼかす…", "拡張…", "縮小…", "境界線…", "滑らかに…" };
      snprintf(c, sizeof c, "selm:%d", i);
      mi(c, n[i], "", 0);
    }
    mi("", "", "", 0);
    mi("c-ants", "境界線を隠す", kk("H"), g_hide_ants);
  } else if (!strcmp(id, "p-filter")) {
    mi("c-lastop", "前回のフィルターを再実行", kk("F"), 0);
    mi("", "", "", 0);
    for (i = 0; fg[i]; i++) {
      snprintf(c, sizeof c, "sm:%c", fg[i]);
      mi(c, fn[i], ">", 0);
    }
  }
  else if (!strcmp(id, "p-view")) {
    mi("c-zin", "ズームイン", kk("+"), 0);
    mi("c-zout", "ズームアウト", kk("-"), 0);
    mi("c-fit", "画面サイズに合わせる", kk("0"), 0);
    mi("c-z100", "100%", kk("1"), 0);
    mi("", "", "", 0);
    mi("c-grid", "グリッド", kk("'"), g_grid);
    mi("c-panel", "パネル", "Tab", g_panel);
  }
  else if (!strcmp(id, "p-lmode")) {
    mode_menu(l && l->kind == L_GROUP, l ? l->mode : 1);
    w = 200;
  }
  else if (!strcmp(id, "p-bmode")) {
    mode_menu(0, g_br[g_tool].mode);
    for (i = 0; i < g_nmenu; i++) if (*g_menu[i].cmd) {
        snprintf(c, sizeof c, "b%s", g_menu[i].cmd);
        snprintf(g_menu[i].cmd, sizeof g_menu[i].cmd, "%.60s", c);
      }
    w = 200;
  }
  else if (!strcmp(id, "p-newadj")) {
    for (i = 0; i < OP_ADJ_COUNT; i++) if (adj_can_layer(i)) {
        snprintf(c, sizeof c, "na-%d", i);
        mi(c, op_info[i].label, "", 0);
      }
    w = 210;
  }
  else if (!strcmp(id, "p-grad")) {
    for (i = 0; i < 5; i++) {
      snprintf(c, sizeof c, "grad:%d", i);
      mi(c, grad_name[i], "", i == g_grad_kind);
    }
    w = 130;
  }
  else if (!strcmp(id, "p-shape")) {
    for (i = 0; i < 7; i++) {
      snprintf(c, sizeof c, "shape:%d", i);
      mi(c, shape_name[i], "", i == g_shape);
    }
    w = 150;
  }
  else if (!strcmp(id, "p-sponge")) {
    mi("sponge:0", "彩度を下げる", "", !g_br[T_SPONGE].mode);
    mi("sponge:1", "彩度を上げる", "", g_br[T_SPONGE].mode);
    w = 160;
  }
  else if (!strcmp(id, "p-font")) {
    for (i = 0; font_list[i]; i++) {
      snprintf(c, sizeof c, "font:%s", font_list[i]);
      mi(c, font_list[i], "", !strcmp(font_list[i], g_font));
    }
    w = 190;
  }
  menu_open(b.x, y, w);
}
static void submenu(char g) {
  int i;
  char c[24];
  float x = g_mx, y = g_my;
  g_nmenu = 0;
  mi(g == 'P' ? "back:p-file" : g == 'M' || g == 'a' ? "back:p-image" : g == 'j' ? "back:p-layer" : "back:p-filter", "‹ 戻る", "", 0);
  mi("", "", "", 0);
  if (g == 'M' || g == 'P') {
    int mode = g == 'M';
    for (i = 0; i < (mode ? COUNT(color_modes) : PF_COUNT); i++) {
      snprintf(c, sizeof c, mode ? "depth:%d" : "profile:%d", i);
      mi(c, mode ? color_modes[i] : profile_name(i), "", i == (mode ? D->deep : g_export_profile));
    }
  }
  else if (g == 'j') {
    for (i = 0; i < OP_ADJ_COUNT; i++) if (adj_can_layer(i)) {
        snprintf(c, sizeof c, "na-%d", i);
        mi(c, op_info[i].label, "", 0);
      }
  }
  else op_menu(g);
  menu_open(x, y, 250);
}

/* ── dialogs ───────────────────────────────────────────────────────── */
enum { DL_NONE, DL_INFO, DL_SAVE, DL_NEW, DL_SIZE, DL_CANVAS, DL_OP, DL_FX, DL_NUM, DL_NAME, DL_JPEG, DL_BRUSH, DL_FILES, DL_LOSE, DL_REC, DL_ACT, DL_ACTNAME };
static int g_dlg, g_seg[4], g_fxi, g_dirty_op;
static char g_after[1100], g_dlg_cmd[1100];
static Adj g_adj, g_last;
static int g_has_last;
static float g_num;
static void dlg_done(void) {
  g_dlg = DL_NONE;
  if (g_ce_owner == 'p') g_ce = NULL;
  sl_drop('p');
  show(E_BACK, 0);
  luna_focus_element(-1);
  ui(UI_ALL);
}
static void dlg_cancel(void) {
  if (g_dlg == DL_OP || g_dlg == DL_FX) doc_revert(D);
  dlg_done();
}
static void dlg_head(Buf *o, const char *t) {
  menu_close();
  sl_drop('p');
  buf_fmt(o, "<div class=\"dt\">%s</div>", t);
}
static void dlg_in(Buf *o, const char *label, const char *id, const char *v) {
  buf_fmt(o, "<div class=\"fd\"><div class=\"dl\">%s</div><input class=\"di\" type=\"text\" id=\"%s\" value=\"", label, id);
  hesc(o, v);
  buf_str(o, "\"></div>");
}
static void dlg_num(Buf *o, const char *label, const char *id, double v) {
  char t[32];
  snprintf(t, sizeof t, "%.6g", v);
  dlg_in(o, label, id, t);
}
static void dlg_seg(Buf *o, int g, int on, const char *const *l, int n) {
  int i;
  g_seg[g] = on;
  buf_str(o, "<div class=\"segs\">");
  for (i = 0; i < n; i++) buf_fmt(o, "<div class=\"seg%s\" id=\"s-%d-%d\" onclick=\"cmd\">%s</div>", i == on ? " on" : "", g, i, l[i]);
  buf_str(o, "</div>");
}
static void dlg_open(int kind, Buf *o, const char *ok, const char *mid, const char *focus) {
  int side = kind == DL_OP || kind == DL_FX || kind == DL_BRUSH;
  buf_str(o, "<div class=\"dr\">");
  if (mid) buf_fmt(o, "<div class=\"btn\" id=\"d-mid\" onclick=\"cmd\">%s</div>", mid);
  if (kind != DL_INFO && kind != DL_BRUSH) buf_fmt(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">%s</div>", kind == DL_REC ? "あとで" : "キャンセル");
  if (ok) buf_fmt(o, "<div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div>", ok);
  buf_str(o, "</div>");
  g_dlg = kind;
  html(E_DLG, o->p);
  free(o->p);
  if (side) luna_add_class(g_el[E_BACK], "side");
  else luna_remove_class(g_el[E_BACK], "side");
  show(E_BACK, 1);
  luna_focus_element(focus ? by_id(focus) : -1);
  if (focus && by_id(focus) >= 0) luna_input_select_all(by_id(focus));
  redraw();
}
static const char *val(const char *id) {
  int i = by_id(id);
  const char *v = i >= 0 ? luna_get_value(i) : "";
  return v ? v : "";
}
static double num(const char *id, double lo, double hi, double def) {
  char *e;
  const char *s = val(id);
  double v = strtod(s, &e);
  return e == s || !(v == v) ? def : CLAMP(v, lo, hi);
}
static void info(const char *title, const char *msg) {
  Buf o = {0};
  const char *s, *e;
  dlg_head(&o, title);
  for (s = msg; *s; s = *e ? e + 1 : e) {
    char t[600];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div>");
  }
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
static int paintable(void) {
  Layer *l = doc_cur(D);
  if (l && !layer_shown(D, D->cur)) toast("レイヤーが非表示です");
  else if (l && l->lock == 2) toast("レイヤーがロックされています");
  else if (l && D->on_mask && l->has_mask) return 1;
  else if (!l || l->kind == L_GROUP || l->kind == L_ADJ) toast("画素のあるレイヤーを選んでください");
  else if (l->kind != L_PIXEL) toast(l->kind == L_TEXT ? "文字レイヤーです。レイヤー > ラスタライズ で画像にすると描けます" : l->kind == L_SMART ? "スマートオブジェクトです。中身を編集するか、ラスタライズすると描けます" : "シェイプです。レイヤー > ラスタライズ で画像にすると描けます");
  else return 1;
  return 0;
}
static void op_dialog(void) {
  Buf o = {0};
  dlg_head(&o, op_info[g_adj.op].label);
  if (g_adj.op == OP_CURVES || g_adj.op == OP_LEVELS) {
    g_ce = &g_adj;
    g_ce_owner = 'p';
  }
  adj_controls(&o, &g_adj, 'p');
  dlg_open(DL_OP, &o, "OK", "初期値", NULL);
  if (by_id("curve") >= 0) {
    curve_tex();
    luna_set_background_image(by_id("curve"), "ph:curve");
  }
}
static void op_start(int op) {
  if (!paintable()) return;
  g_ce_ch = 0;
  g_ce_pt = -1;
  if (g_has_last && g_last.op == op && op >= OP_ADJ_COUNT) g_adj = g_last;
  else {
    adj_init(&g_adj, op);
    if (op == OP_CLOUDS || op == OP_GRADMAP) {
      g_adj.c0 = g_fg;
      g_adj.c1 = g_bg;
    }
  }
  if (!op_info[op].n && op != OP_CURVES) {
    layer_op(D, doc_cur(D), &g_adj);
    rec_adj("do-op", &g_adj);
    commit(op_info[op].label);
    return;
  }
  if (op == OP_CURVES || op == OP_LEVELS) doc_histogram(D, g_hist);
  op_dialog();
  g_dirty_op = 1;
}
static void fx_dialog(void) {
  static const char *const n[FX_COUNT] = { "ドロップシャドウ", "光彩 (外側)", "シャドウ (内側)", "カラーオーバーレイ", "境界線" };
  static const Param p[5] = { {"不透明度", 0, 100, 60, 1}, {"サイズ", 0, 250, 10, 1}, {"距離", 0, 300, 10, 1}, {"角度", -180, 180, 120, 1}, {"スプレッド", 0, 100, 0, 1} };
  static const char use[FX_COUNT][6] = { "01234", "014", "0123", "0", "01" };
  Buf o = {0};
  int i;
  char k[24];
  Layer *l = doc_cur(D);
  Fx *f = &l->fx[g_fxi];
  const char *u;
  float v[5];
  v[0] = f->op * 100;
  v[1] = f->size;
  v[2] = f->dist;
  v[3] = f->angle;
  v[4] = f->spread;
  dlg_head(&o, "レイヤー効果");
  buf_str(&o, "<div class=\"fxl\">");
  for (i = 0; i < FX_COUNT; i++) buf_fmt(&o, "<div class=\"fr0%s\"><div class=\"ck\" id=\"fo-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"fn\" id=\"fi-%d\" onclick=\"cmd\">%s</div></div>", i == g_fxi ? " on" : "", i, l->fx[i].on ? ic(0xf14a) : ic(0xf0c8), i, n[i]);
  buf_str(&o, "</div>");
  for (u = use[g_fxi]; *u; u++) {
    snprintf(k, sizeof k, "p%c", *u);
    sl_html(&o, k, &p[*u - '0'], v[*u - '0'], "sp");
  }
  buf_fmt(&o, "<div class=\"segs\"><div class=\"cw\" style=\"background:#%06X\"></div><div class=\"seg\" id=\"f-col\" onclick=\"cmd\">描画色を使う</div></div>", f->color);
  dlg_open(DL_FX, &o, "OK", NULL, NULL);
}
static void brush_dialog(void) {
  static const signed char k[] = { O_SIZE, O_HARD, O_OP, O_FLOW, O_SPACE, O_SCATTER, O_JITTER, O_ROUND, O_ANGLE, O_SMOOTH, O_PRESS };
  Buf o = {0};
  int i;
  char t[8];
  dlg_head(&o, "ブラシの詳細");
  for (i = 0; i < COUNT(k); i++) {
    snprintf(t, sizeof t, "p%d", k[i]);
    sl_html(&o, t, &opt_info[(int)k[i]], opt_get(k[i]), "sp");
  }
  dlg_open(DL_BRUSH, &o, "閉じる", NULL, NULL);
}
static void num_dialog(const char *title, const char *label, double v, const char *cmd) {
  Buf o = {0};
  snprintf(g_dlg_cmd, sizeof g_dlg_cmd, "%s", cmd);
  dlg_head(&o, title);
  dlg_num(&o, label, "d-a", v);
  dlg_open(DL_NUM, &o, "OK", NULL, "d-a");
}
static void dlg_show(int k) {
  Buf o = {0};
  static const char *const bg[3] = { "白", "背景色", "透明" }, *const rs[3] = { "ニアレスト", "バイリニア", "バイキュービック" }, *const an[9] = { "左上", "上", "右上", "左", "中央", "右", "左下", "下", "右下" };
  int i;
  if (k == DL_NEW) {
    dlg_head(&o, "新規");
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, "幅 (px)", "d-a", g_clip.w ? g_clip.w : 1280);
    dlg_num(&o, "高さ (px)", "d-b", g_clip.w ? g_clip.h : 800);
    buf_str(&o, "</div><div class=\"dl\">背景</div>");
    dlg_seg(&o, 0, 0, bg, 3);
    buf_str(&o, "<div class=\"segs\">");
    {
      static const char *const p[][2] = { {"1920x1080", "フル HD"}, {"3840x2160", "4K"}, {"1080x1080", "正方形"}, {"1080x1920", "スマホ縦"}, {"2480x3508", "A4 300dpi"} };
      for (i = 0; i < COUNT(p); i++) buf_fmt(&o, "<div class=\"seg\" id=\"nz-%s\" onclick=\"cmd\">%s</div>", p[i][0], p[i][1]);
    }
    buf_str(&o, "</div>");
    dlg_open(k, &o, "作成", NULL, "d-a");
  }
  else if (k == DL_SIZE) {
    static const char *const lk[2] = { "縦横比を固定", "固定しない" };
    dlg_head(&o, "画像解像度");
    buf_fmt(&o, "<div class=\"dl\">現在 %d × %d px</div><div class=\"cols\">", D->w, D->h);
    dlg_num(&o, "幅 (px)", "d-a", D->w);
    dlg_num(&o, "高さ (px)", "d-b", D->h);
    buf_str(&o, "</div>");
    dlg_seg(&o, 1, 0, lk, 2);
    buf_str(&o, "<div class=\"dl\">補間</div>");
    dlg_seg(&o, 0, 2, rs, 3);
    dlg_num(&o, "解像度 (ppi)", "d-c", D->res);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_CANVAS) {
    dlg_head(&o, "カンバスサイズ");
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, "幅 (px)", "d-a", D->w);
    dlg_num(&o, "高さ (px)", "d-b", D->h);
    buf_str(&o, "</div><div class=\"dl\">元の画像の位置</div><div class=\"an\">");
    g_seg[0] = 4;
    for (i = 0; i < 9; i++) buf_fmt(&o, "<div class=\"seg%s\" id=\"s-0-%d\" onclick=\"cmd\">%s</div>", i == 4 ? " on" : "", i, an[i]);
    buf_str(&o, "</div>");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_NAME) {
    dlg_head(&o, "レイヤーの名前");
    dlg_in(&o, "名前", "d-a", doc_cur(D)->name);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_ACT || k == DL_ACTNAME) {
    char t[64];
    dlg_head(&o, k == DL_ACT ? "アクションを記録" : "アクションの名前");
    snprintf(t, sizeof t, "アクション %d", g_nact + 1);
    dlg_in(&o, "名前", "d-a", k == DL_ACT ? t : g_act[g_acur].name);
    if (k == DL_ACT) buf_str(&o, "<div class=\"dl\">これからの操作を、記録を終わるまで覚えます。</div>");
    dlg_open(k, &o, k == DL_ACT ? "記録を始める" : "OK", NULL, "d-a");
  }
  else if (k == DL_JPEG) {
    static const Param q = { "画質", 1, 100, 90, 1 };
    dlg_head(&o, "JPEG に書き出し");
    sl_html(&o, "p0", &q, g_num = 90, "sp");
    buf_str(&o, "<div class=\"dl\">透明な部分は白になります。</div>");
    dlg_open(k, &o, "書き出し…", NULL, NULL);
  }
}
static void adj_changed(char owner) {
  if (owner == 'p') g_dirty_op = 1;
  else {
    Layer *l = doc_cur(D);
    if (l && l->kind == L_ADJ) doc_dirty_all(D);
  }
  if (g_ce && (g_ce->op == OP_CURVES || g_ce->op == OP_LEVELS)) curve_tex();
  redraw();
}
static Layer *text_layer(void);
static void text_opts(Text *t) {
  snprintf(t->font, sizeof t->font, "%s", g_font);
  t->size = g_opt[O_TSIZE];
  t->lead = g_opt[O_LEAD];
  t->track = g_opt[O_TRACK];
  t->bold = g_bold;
  t->italic = g_italic;
  t->align = g_align;
  t->color = g_fg;
}
static void text_changed(int done) {
  Layer *l = text_layer();
  if (TE.on) {
    text_refresh();
    return;
  }
  if (l && g_tool == T_TEXT) {
    text_opts(&l->text);
    layer_damage(D, l);
    text_draw(l);
    layer_touch(D, l);
    if (done) commit("文字の書式");
  }
}
static void adj_commit(const char *name) {
  rec_adj("do-adj", &doc_cur(D)->adj);
  doc_commit(D, name);
  rec_named(name);
  ui(UI_STAT | UI_TABS);
}
static void slid(const char *key, float v, int done) {
  int n = atoi(key + 1);
  char w = key[0];
  Layer *l = doc_cur(D);
  if (w == 'o' || (w == 'p' && g_dlg == DL_BRUSH)) {
    if (is_brush(g_tool) && n <= O_PRESS) {
      if (n == O_PRESS) g_br[g_tool].pressure = v != 0;
      else *brush_field(&g_br[g_tool], n) = v;
    }
    else g_opt[n] = v;
    if (w == 'p' && done) g_ui |= UI_OPTS;
    if (n >= O_TSIZE && n <= O_TRACK) text_changed(done);
    if (n == O_STROKE && l && l->kind == L_SHAPE) {
      if (l->sh.width <= 0 && v > 0) {
        l->sh.line = g_fg == l->sh.fill ? g_bg : g_fg;
        g_ui |= done ? UI_OPTS : 0;
      }
      layer_damage(D, l);
      l->sh.width = v;
      shape_draw(D, l);
      layer_touch(D, l);
      if (done) commit("線の太さ");
    }
    if (n == O_LAYERSHAPE) g_ui |= UI_OPTS;
  }
  else if (w == 'l' && l) {
    l->op = v / 100;
    layer_damage(D, l);
    if (done && fabsf(D->hist[D->ih].l[D->cur < D->hist[D->ih].n ? D->cur : 0].op - l->op) > 1e-4f) {
      rec("do-opac:%g", v);
      commit("不透明度");
    }
  }
  else if (w == 'a' && l && l->kind == L_ADJ) {
    l->adj.p[(l->adj.op == OP_LEVELS ? g_ce_ch * 5 : 0) + n] = v;
    adj_changed('a');
    if (done) adj_commit(op_info[l->adj.op].label);
  }
  else if (w == 'p' && g_dlg == DL_OP) {
    g_adj.p[(g_adj.op == OP_LEVELS ? g_ce_ch * 5 : 0) + n] = v;
    adj_changed('p');
  }
  else if (w == 'p' && g_dlg == DL_FX && l) {
    Fx *f = &l->fx[g_fxi];
    layer_damage(D, l);
    if (n == 0) f->op = v / 100;
    else if (n == 1) f->size = v;
    else if (n == 2) f->dist = v;
    else if (n == 3) f->angle = v;
    else f->spread = v;
    if (!f->on) {
      f->on = 1;
      g_dirty_op = 2;
    }
    layer_touch(D, l);
  }
  else if (w == 'p' && g_dlg == DL_JPEG) g_num = v;
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_PLACE, FK_REPLACE, FK_SAVE };
static int g_fk;
static void pen_reset(void);
static void doc_show(Doc *d) {
  D = d;
  pen_reset();
  g_npoly = 0;
  CR.on = 0;
  g_adj_id = 0;
  if (g_ce_owner == 'a') g_ce = NULL;
  g_nthumb = 0;
  ui(UI_ALL);
}
static int doc_add(Doc *d) {
  if (g_nd == COUNT(g_docs)) {
    doc_free(d);
    info("これ以上開けません", "開いている画像を閉じてから、もう一度開いてください。");
    return 0;
  }
  g_docs[g_nd++] = d;
  d->fit = 1;
  doc_show(d);
  return 1;
}
static int blank_doc(const Doc *d) {
  return !*d->path && !doc_changed(d) && d->nh == 1;
}
static void doc_drop(Doc *d) {
  int i;
  for (i = 0; i < g_nd && g_docs[i] != d; i++) {} if (i == g_nd) return;
  memmove(g_docs + i, g_docs + i + 1, sizeof *g_docs * (size_t)(--g_nd - i));
  if (g_tdoc == d) g_tdoc = NULL;
  if (g_seldoc == d) g_seldoc = NULL;
  rec_clean(d);
  {
    int k;
    for (k = 0; k < g_nd; k++) if (g_docs[k]->host == d) g_docs[k]->host = NULL;
  }
  if (D == d) {
    if (!g_nd) g_docs[g_nd++] = doc_new(1280, 800, 0xFFFFFF, 0);
    doc_show(g_docs[MIN(i, g_nd - 1)]);
  }
  doc_free(d);
  ui(UI_ALL);
}
static void open_file(const char *path) {
  char err[300], p[1024];
  Doc *d, *old = g_nd == 1 && blank_doc(D) ? D : NULL;
  int i;
  snprintf(p, sizeof p, "%s", path);
  for (i = 0; i < g_nd; i++) if (!strcmp(g_docs[i]->path, p) && sizeof(void *) > 4) {
      doc_show(g_docs[i]);
      return;
    }
  if (!(d = doc_open(p, err, sizeof err))) {
    info("開けません", err);
    return;
  }
  if (!doc_add(d)) return;
  if (old) {
    doc_drop(old);
    doc_show(d);
  }
  if (*d->note) toast(d->note);
  if (*d->lost) {
    char t[700];
    snprintf(t, sizeof t, "この画像には " PH_NAME " でそのまま扱えない要素があります。\n%s\n元のファイルを残すには、別の名前で保存してください。", d->lost);
    info("一部の要素が変わりました", t);
  }
}
static void place_file(const char *path, int replace) {
  char err[300], n[96];
  Doc *d = doc_open(path, err, sizeof err);
  Layer *l = doc_cur(D);
  if (!d) {
    info(replace ? "置き換えられません" : "配置できません", err);
    return;
  }
  if (replace) {
    if (l && l->kind == L_SMART) {
      smart_set(D, l, d);
      commit("中身を置き換え");
    }
  }
  else {
    size_t k;
    snprintf(n, sizeof n, "%.90s", base_name(path));
    for (k = strlen(n); k > 84 && (n[k] & 0xC0) == 0x80; k--) n[k] = 0;
    smart_add(D, d, n);
    commit("配置");
  }
  if (*d->note) toast(d->note);
  doc_free(d);
}
static void smart_edit(Layer *l) {
  char err[300];
  Doc *d;
  int i;
  for (i = 0; i < g_nd; i++) if (g_docs[i]->host == D && g_docs[i]->host_id == l->id) {
      doc_show(g_docs[i]);
      return;
    }
  if (!(d = smart_open(l, err, sizeof err))) {
    info("中身を開けません", err);
    return;
  }
  snprintf(d->title, sizeof d->title, "%.60s", l->name);
  for (i = (int)strlen(d->title); i > 54 && (d->title[i] & 0xC0) == 0x80; i--) d->title[i] = 0;
  strcat(d->title, " の中身");
  d->host = D;
  d->host_id = l->id;
  if (doc_add(d)) toast("保存すると、元の画像のスマートオブジェクトに反映します");
}
static int smart_save(void) {                                    /* the contents go back into the picture they came from */
  Doc *h = D->host;
  int i, k;
  for (i = 0; i < g_nd; i++) if (g_docs[i] == h) for (k = 0; k < h->n; k++) if (h->l[k].id == D->host_id && h->l[k].kind == L_SMART) {
          char t[200];
          smart_set(h, &h->l[k], D);
          doc_commit(h, "中身を更新");
          doc_saved(D);
          snprintf(t, sizeof t, "「%.120s」に反映しました", doc_name(h));
          toast(t);
          ui(UI_ALL);
          return 1;
        }
  D->host = NULL;
  return 0;
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int image), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = 'image/*,.psd,.psb,.bph,.tga,.tif,.tiff,.dng,.cr2,.nef,.arw,.pef'; i.multiple = !image;
  i.onchange = async () => { for (const f of i.files) {
    const p = '/' + f.name.replaceAll('/', '_');
      FS.writeFile(p, new Uint8Array(await f.arrayBuffer()));
      const n = lengthBytesUTF8(p) + 1, q = _malloc(n);
      stringToUTF8(p, q, n);
      _web_opened(q, image);
      _free(q);
    }
  }; i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EM_JS(void, web_setup, (void), {
  const put = async (f, image) => { const p = '/' + (f.name || 'image.png').replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await f.arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q, image); _free(q); };
  addEventListener('dragover', e => e.preventDefault()); addEventListener('drop', async e => { e.preventDefault(); for (const f of e.dataTransfer.files) await put(f, 0); });
  addEventListener('paste', async e => { for (const f of (e.clipboardData ? e.clipboardData.files : [])) if (f.type.startsWith('image/')) await put(f, 1); });
  addEventListener('beforeunload', e => { if (_web_dirty()) e.preventDefault(); });
  addEventListener('contextmenu', e => e.preventDefault());
});
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p, int image) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", image == 2 ? "smrep" : image ? "place" : "open", p);
  post(c);
}
EMSCRIPTEN_KEEPALIVE int web_dirty(void) {
  int i;
  for (i = 0; i < g_nd; i++) if (doc_changed(g_docs[i])) return 1;
  return 0;
}
#endif
static int is_native(const char *e) {
  return !strcmp(e, "bph") || !strcmp(e, "psd");
}
static int flat(const Doc *d) {
  return d->n == 1 && d->l[0].kind == L_PIXEL && !d->l[0].has_mask && !layer_fx(&d->l[0]) && d->l[0].vis && d->l[0].op >= 1;
}
static int save_to(const char *path) {
  char err[300], low[8];
  const char *e = path_ext(path);
  int i;
  for (i = 0; e[i] && i < 7; i++) low[i] = (char)(e[i] >= 'A' && e[i] <= 'Z' ? e[i] + 32 : e[i]);
  low[i] = 0;
  if (!doc_export(D, path, (int)(g_num > 0 ? g_num : 92), 0, g_export_profile, err, sizeof err)) {
    info("保存できません", err);
    return 0;
  }
#ifdef __EMSCRIPTEN__
  web_download(path);
#endif
  if (is_native(low) || (!D->deep && flat(D) && !strcmp(D->path, path))) {
    snprintf(D->path, sizeof D->path, "%s", path);
    doc_saved(D);
    D->lost[0] = 0;
    toast("保存しました");
  }
  else toast("書き出しました");
  ui(UI_TABS | UI_STAT);
  return 1;
}
#ifndef _WIN32
static char g_files[600][256];
static int g_nfiles;
static int file_cmp(const void *a, const void *b) {
  const char *x = a, *y = b;
  int d = (y[strlen(y) - 1] == '/') - (x[strlen(x) - 1] == '/');
  return d ? d : strcmp(x, y);
}
static int is_image(const char *p) {
  static const char *const e[] = { "png", "jpg", "jpeg", "gif", "bmp", "tga", "psd", "psb", "bph", "ppm", "pgm", "tif", "tiff", "dng", "cr2", "nef", "arw", "pef" };
  char x[8];
  int i;
  const char *q = path_ext(p);
  for (i = 0; q[i] && i < 7; i++) x[i] = (char)(q[i] | 32);
  x[i] = 0;
  for (i = 0; i < COUNT(e); i++) if (!strcmp(e[i], x)) return 1;
  return 0;
}
static void files_dialog(const char *name) {                      /* our own file browser, where the system has none for us */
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
  while (d && (e = readdir(d)) && g_nfiles < 600) {
    char p[1400];
    int dir;
    if (e->d_name[0] == '.') continue;
    snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
    dir = !stat(p, &st) && S_ISDIR(st.st_mode);
    if (dir || is_image(p)) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  dlg_head(&o, g_fk == FK_SAVE ? "名前を付けて保存" : "開く");
  buf_str(&o, "<div class=\"dl\">");
  hesc(&o, g_dir);
  buf_fmt(&o, "</div><div class=\"list\"><div class=\"mi\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic mk\">%s</span><span>上のフォルダー</span></div>", ic(0xf062));
  for (i = 0; i < g_nfiles; i++) {
    buf_fmt(&o, "<div class=\"mi\" id=\"f-%d\" onclick=\"cmd\"><span class=\"ic mk\">%s</span><span>", i, ic(g_files[i][strlen(g_files[i]) - 1] == '/' ? 0xf07b : 0xf03e));
    hesc(&o, g_files[i]);
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  if (g_fk == FK_SAVE) dlg_in(&o, "ファイル名", "d-a", name);
  dlg_open(DL_FILES, &o, g_fk == FK_SAVE ? "保存" : NULL, NULL, g_fk == FK_SAVE ? "d-a" : NULL);
}
#endif
static void picked(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_SAVE ? "saveto" : g_fk == FK_PLACE ? "place" : g_fk == FK_REPLACE ? "smrep" : "open", p);
  run(c);
}
static void ask_file(int kind, const char *ext) {
  char name[400];
  char *dot;
  g_fk = kind;
  snprintf(name, sizeof name, "%.300s", doc_name(D));
  if ((dot = strrchr(name, '.')) && dot != name) *dot = 0;
  if (kind == FK_SAVE) {
    strcat(name, ".");
    strcat(name, ext);
  }
#if MAC
  if (!getenv("PH_FILES")) {
    NSSavePanel *p = kind == FK_SAVE ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = kind == FK_SAVE ? @[ [NSString stringWithUTF8String:ext] ] : @[ @"png", @"jpg", @"jpeg", @"gif", @"bmp", @"tga", @"psd", @"psb", @"bph", @"ppm", @"pgm", "tif", "tiff", "dng", "cr2", "nef", "arw", "pef" ];
#pragma clang diagnostic pop
    if (kind == FK_SAVE) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
    if ([p runModal] == NSModalResponseOK && p.URL) picked(p.URL.fileSystemRepresentation);
    return;
  }
#endif
#ifdef _WIN32
  { wchar_t f[1024], we[8];
    char u[3100];
    OPENFILENAMEW o;
    int ok;
    memset(&o, 0, sizeof o);
    f[0] = 0;
    if (kind == FK_SAVE) MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
    MultiByteToWideChar(CP_UTF8, 0, ext, -1, we, 8);
    o.lStructSize = sizeof o;
    o.lpstrFile = f;
    o.nMaxFile = 1024;
    o.lpstrDefExt = kind == FK_SAVE ? we : NULL;
    o.Flags = OFN_NOCHANGEDIR | (kind == FK_SAVE ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    o.lpstrFilter = kind == FK_SAVE ? L"All files\0*.*\0" : L"Images\0*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.tga;*.psd;*.psb;*.bph;*.ppm;*.pgm;*.tif;*.tiff;*.dng;*.cr2;*.nef;*.arw;*.pef\0All files\0*.*\0";
    ok = kind == FK_SAVE ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
    if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
  }
#elif defined(__EMSCRIPTEN__)
  if (kind == FK_SAVE) {
    char p[500];
    snprintf(p, sizeof p, "/%s", name);
    picked(p);
  }
  else web_open(kind == FK_PLACE ? 1 : kind == FK_REPLACE ? 2 : 0);
#else
  files_dialog(name);
#endif
}
static int guard(Doc *d, const char *then) {
  Buf o = {0};
  if (!doc_changed(d)) return 1;
  if (D != d) doc_show(d);
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_head(&o, "変更を保存しますか？");
  buf_str(&o, "<div class=\"dm\">保存しないと、「");
  hesc(&o, doc_name(d));
  buf_str(&o, "」への変更は失われます。</div>");
  dlg_open(DL_SAVE, &o, "保存", "保存しない", NULL);
  return 0;
}
static void save_as(const char *ext) {
  const char *x = save_loses(D, ext);
  if (*x) {
    Buf o = {0};
    char t[400];
    snprintf(g_dlg_cmd, sizeof g_dlg_cmd, "%s", ext);
    snprintf(t, sizeof t, "%s", x);
    dlg_head(&o, "PSD では残せない要素があります");
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div><div class=\"dl\">すべてを残すには .bph 形式で保存してください。</div>");
    dlg_open(DL_LOSE, &o, "PSD で保存", ".bph で保存", NULL);
    return;
  }
  ask_file(FK_SAVE, ext);
}
static int save(void) {
  char e[8];
  int i;
  if (D->host && smart_save()) return 1;
  if (1) {
    const char *p = path_ext(D->path);
    for (i = 0; p[i] && i < 7; i++) e[i] = (char)(p[i] | 32);
    e[i] = 0;
    g_num = 0;
    if (*D->path && ((is_native(e) && !*save_loses(D, e) && !*D->lost) || (!D->deep && flat(D) && (!strcmp(e, "png") || !strcmp(e, "bmp") || !strcmp(e, "tga") || !strcmp(e, "jpg") || !strcmp(e, "jpeg"))))) return save_to(D->path);
    if (!strcmp(e, "psd")) save_as("psd");
    else ask_file(FK_SAVE, "bph");
    return *D->path && !doc_changed(D);
  }
}
/* The clipboard of the system, where it takes pictures. */
#if MAC
static NSInteger g_pbn = -1;
static void clip_out(void) {
  Doc *t = doc_blank(MAX(g_clip.w, 1), MAX(g_clip.h, 1));
  NSBitmapImageRep *r = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:t->w pixelsHigh:t->h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:t->w * 4 bitsPerPixel:32];
  NSPasteboard *b = [NSPasteboard generalPasteboard];
  memcpy(r.bitmapData, g_clip.d, (size_t)t->w * (size_t)t->h * 4);
  [b clearContents];
  [b setData:[r representationUsingType:NSBitmapImageFileTypePNG properties:@ {}] forType:NSPasteboardTypePNG];
  g_pbn = b.changeCount;
  doc_free(t);
}
static void clip_in(void) {
  NSPasteboard *b = [NSPasteboard generalPasteboard];
  NSData *d;
  char e[200];
  Doc *t;
  if (b.changeCount == g_pbn) return;
  d = [b dataForType:NSPasteboardTypePNG];
  if (!d) {
    NSData *f = [b dataForType:NSPasteboardTypeTIFF];
    NSBitmapImageRep *r = f ? [NSBitmapImageRep imageRepWithData:f] : nil;
    d = [r representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
  }
  if (!d || !(t = doc_load(d.bytes, d.length, e, sizeof e))) return;
  img_free(&g_clip);
  g_clip = img_dup(&t->l[0].px);
  g_clip.x = (D->w - g_clip.w) / 2;
  g_clip.y = (D->h - g_clip.h) / 2;
  doc_free(t);
  g_pbn = b.changeCount;
}
#else
static void clip_out(void) {}
static void clip_in(void) {}
#endif

/* ── type on the canvas ────────────────────────────────────────────── */
static Layer *text_layer(void) {
  int i;
  if (TE.on) {
    for (i = 0; i < D->n; i++) if (D->l[i].id == TE.id) return &D->l[i];
    return NULL;
  } {
    Layer *l = doc_cur(D);
    return l && l->kind == L_TEXT ? l : NULL;
  }
}
static char g_te_s[1024];
static void text_refresh(void) {                                  /* the text plus what the input method is still converting */
  Layer *l = text_layer();
  const char *p = luna_ime_preedit();
  char t[1024];
  if (!l) return;
  text_opts(&l->text);
  layer_damage(D, l);
  if (p && *p && luna_focused_element() < 0) {
    snprintf(t, sizeof t, "%.*s%s%s", TE.caret, g_te_s, p, g_te_s + TE.caret);
    strcpy(l->text.s, t);
  }
  else strcpy(l->text.s, g_te_s);
  text_draw(l);
  layer_touch(D, l);
  redraw();
}
static void text_end(int keep) {
  Layer *l = text_layer();
  if (!TE.on) return;
  if (l) strcpy(l->text.s, g_te_s);
  TE.on = 0;
  luna_ime_clear();
  luna_text_input(0, 0, 0, 0, 0);
  if (!keep || !l) doc_revert(D);
  else if (!*g_te_s) {
    if (TE.fresh) doc_revert(D);
    else {
      layer_del(D, (int)(l - D->l));
      commit("文字を削除");
    }
  }
  else {
    char n[96];
    const char *s = g_te_s;
    size_t k = 0;
    while (*s && *s != '\n' && k < 60) {
      const char *q = s;
      u8_get(&s);
      memcpy(n + k, q, (size_t)(s - q));
      k += (size_t)(s - q);
    }
    n[k] = 0;
    snprintf(l->name, sizeof l->name, "%s", n);
    text_opts(&l->text);
    text_draw(l);
    layer_touch(D, l);
    commit(TE.fresh ? "文字" : "文字の編集");
  }
  ui(UI_ALL);
}
static void text_begin(float x, float y) {
  int i, hit = -1;
  Layer *l;
  for (i = D->n - 1; i >= 0 && hit < 0; i--) if (D->l[i].kind == L_TEXT && layer_shown(D, i)) {
      PhRect r = img_rect(&D->l[i].px);
      if (x >= (float)r.x - 6 && y >= (float)r.y - 6 && x < (float)(r.x + r.w + 6) && y < (float)(r.y + r.h + 6)) hit = i;
    }
  if (hit >= 0) {
    Text *t;
    D->cur = hit;
    l = &D->l[hit];
    t = &l->text;
    snprintf(g_font, sizeof g_font, "%s", t->font);
    g_opt[O_TSIZE] = t->size;
    g_opt[O_LEAD] = t->lead;
    g_opt[O_TRACK] = t->track;
    g_bold = t->bold;
    g_italic = t->italic;
    g_align = t->align;
    TE.fresh = 0;
    strcpy(g_te_s, t->s);
    TE.caret = text_hit(t, x, y);
    TE.id = l->id;
    TE.on = 1;
    set_fg(t->color);
  }
  else {
    l = layer_add(D, L_TEXT, "文字");
    TE.fresh = 1;
    TE.id = l->id;
    TE.caret = 0;
    g_te_s[0] = 0;
    l->text.x = x;
    l->text.y = y + g_opt[O_TSIZE] * .35f;
    TE.on = 1;
    text_refresh();
  }
  ui(UI_ALL);
}
static void text_put(const char *s, int n) {
  int len = (int)strlen(g_te_s);
  if (len + n > 1000) return;
  memmove(g_te_s + TE.caret + n, g_te_s + TE.caret, (size_t)(len - TE.caret + 1));
  memcpy(g_te_s + TE.caret, s, (size_t)n);
  TE.caret += n;
  text_refresh();
}
static int back(int i) {
  if (i > 0) do i--;
    while (i > 0 && (g_te_s[i] & 0xC0) == 0x80);
  return i;
}
static int fwd(int i) {
  if (g_te_s[i]) do i++;
    while ((g_te_s[i] & 0xC0) == 0x80);
  return i;
}
static void text_del(int a, int b) {
  if (b > a) {
    memmove(g_te_s + a, g_te_s + b, strlen(g_te_s + b) + 1);
    TE.caret = a;
    text_refresh();
  }
}

/* ── the mouse ─────────────────────────────────────────────────────── */
enum { M_NONE, M_PAN, M_STROKE, M_SEL, M_SELMOVE, M_LASSO, M_MOVE, M_MOVESEL, M_CROP, M_GRAD, M_SHAPE, M_XFORM, M_SLIDER, M_COLOR, M_CURVE, M_ROW, M_PICK, M_ZOOM, M_TEXT, M_PATH };
static struct {
  int kind, moved, part, how, mods;
  double x0, y0, x, y;
  float cx0, cy0, cx, cy, sx, sy, q[8], r[4];
  int ix, iy;
} M;
static Stroke S;
static int g_src, g_src_set, g_off_set;
static float g_srcx, g_srcy;
static int g_dx, g_dy;
static double g_hx, g_hy;
static int g_touched;

/* ── the pen ───────────────────────────────────────────────────────── */
static struct {
  int sel, act, whole, mode, smooth, flip;
  const char *what;
} P = { -1, -1, 0, 0, 0, 0, NULL };      /* sel: the chosen node; act: the end that grows; mode: 0 path, 1 shape layer */
static int pen_tool(void) {
  return g_tool == T_PEN || g_tool == T_PSEL;
}
static void pen_reset(void) {
  P.sel = P.act = -1;
  P.whole = 0;
  P.what = NULL;
}
static void path_changed(void) {
  Layer *l = doc_cur(D);
  if (l && l->kind == L_SHAPE) {
    layer_damage(D, l);
    shape_draw(D, l);
    layer_touch(D, l);
  }
  redraw();
}
static void pen_reopen(void) {
  Path *p = *path_target(D);
  int s, e;
  pen_reset();
  if (g_tool == T_PEN && p) {
    path_range(p, p->n - 1, &s, &e);
    if (!p->v[s].closed) P.sel = P.act = p->n - 1;
  }
}
static void node_flip(Node *v) {
  float x = v->ix, y = v->iy;
  v->ix = v->ox;
  v->iy = v->oy;
  v->ox = x;
  v->oy = y;
}
static void node_corner(Path **pp, int i) {                      /* corner <-> curve */
  Path *p = path_own(pp, (*pp)->n);
  Node *v = &p->v[i];
  int s, e, a, b;
  path_range(p, i, &s, &e);
  if (v->ix != v->x || v->iy != v->y || v->ox != v->x || v->oy != v->y) {
    v->ix = v->ox = v->x;
    v->iy = v->oy = v->y;
    return;
  }
  a = i > s ? i - 1 : p->v[s].closed ? e - 1 : i;
  b = i + 1 < e ? i + 1 : p->v[s].closed ? s : i;
  {
    float dx = (p->v[b].x - p->v[a].x) / 6, dy = (p->v[b].y - p->v[a].y) / 6;
    v->ix = v->x - dx;
    v->iy = v->y - dy;
    v->ox = v->x + dx;
    v->oy = v->y + dy;
  }
}
static int pen_press(float x, float y, int mods, int clicks) {   /* returns what the pointer now drags: 1 node, 2 handle in, 3 handle out, 4 the whole part, 5 new handles; 0 nothing */
  Path **pp = path_target(D), *p = *pp;
  Layer *l = doc_cur(D);
  float tol = (g_touched ? 16 : 8) * g_px / D->zoom, t = 0;
  int i, s, e, part = 0, alt = mods & LUNA_MOD_ALT;
  if (l && l->kind == L_SHAPE && l->lock == 2) {
    toast("レイヤーがロックされています");
    return 0;
  }
  if (P.sel >= (p ? p->n : 0)) pen_reset();
  i = path_hit(p, x, y, tol, P.sel, &part);
  P.what = NULL;
  if (g_tool == T_PEN && P.act >= 0) {
    path_range(p, P.act, &s, &e);
    if (i == s && !part && e - s > 1) {
      p = path_own(pp, p->n);
      p->v[s].closed = 1;
      P.sel = s;
      P.act = -1;
      P.what = "パスを閉じる";
      path_changed();
      return 2;
    }
    if (i == e - 1 && !part) {
      Node *v = &path_own(pp, p->n)->v[i];
      v->ox = v->x;
      v->oy = v->y;
      P.what = "ポイントを編集";
      path_changed();
      return 3;
    }
    if (mods & LUNA_MOD_SHIFT) {
      const Node *v = &p->v[e - 1];
      float a = roundf(atan2f(y - v->y, x - v->x) / (PIf / 4)) * PIf / 4, d = hypotf(x - v->x, y - v->y);
      x = v->x + cosf(a) * d;
      y = v->y + sinf(a) * d;
    }
    {
      int n = p->n;
      Node *v;
      p = path_own(pp, n + 1);
      memmove(p->v + e + 1, p->v + e, sizeof(Node) * (size_t)(n - e));
      v = &p->v[e];
      memset(v, 0, sizeof *v);
      v->x = v->ix = v->ox = x;
      v->y = v->iy = v->oy = y;
    }
    P.sel = P.act = e;
    P.what = "ポイントを追加";
    path_changed();
    return 5;
  }
  if (i >= 0) {
    Node *v;
    P.sel = i;
    P.whole = 0;
    path_range(p, i, &s, &e);
    if (!part && ((g_tool == T_PSEL && clicks == 2) || (g_tool == T_PEN && alt))) {
      node_corner(pp, i);
      P.what = "ポイントの種類";
      path_changed();
      return 0;
    }
    if (g_tool == T_PEN && !part && !p->v[s].closed && (i == s || i == e - 1)) {       /* go on from here */
      if (i == s && e - s > 1) {
        Path *q = path_own(pp, p->n);
        int a, b;
        for (a = s, b = e - 1; a < b; a++, b--) {
          Node k = q->v[a];
          q->v[a] = q->v[b];
          q->v[b] = k;
        }
        for (a = s; a < e; a++) {
          node_flip(&q->v[a]);
          q->v[a].start = a == s;
          q->v[a].closed = 0;
        }
        i = e - 1;
        P.what = "パスを続ける";
      }
      P.sel = P.act = i;
      redraw();
      return P.what ? 5 + 1 : 0;
    }
    v = &p->v[i];
    {
      float ax = v->x - v->ix, ay = v->y - v->iy, bx = v->ox - v->x, by = v->oy - v->y, la = hypotf(ax, ay), lb = hypotf(bx, by);
      P.smooth = la > 0 && lb > 0 && fabsf(ax * by - ay * bx) < .02f * la * lb && ax * bx + ay * by > 0 && !alt;
    }
    redraw();
    return 1 + part;
  }
  if ((i = path_near(p, x, y, tol * .75f, &t)) >= 0) {
    if (g_tool == T_PEN) {
      P.sel = path_split(pp, i, t);
      P.whole = 0;
      P.smooth = 1;
      P.what = "ポイントを追加";
      path_changed();
      return 1;
    }
    P.sel = i;
    P.whole = 1;
    redraw();
    return 4;
  }
  if (g_tool == T_PSEL) {
    int k;
    pen_reset();
    for (k = D->n - 1; k >= 0; k--) {
      const Layer *q = &D->l[k];
      if (q->kind == L_SHAPE && layer_shown(D, k) && x >= (float)q->px.x && y >= (float)q->px.y && x < (float)(q->px.x + q->px.w) && y < (float)(q->px.y + q->px.h) && q->px.d[((size_t)((int)y - q->px.y) * (size_t)q->px.w + (size_t)((int)x - q->px.x)) * 4 + 3] > 20) {
        int was = D->cur == k;
        D->cur = k;
        D->on_mask = 0;
        g_opt[O_STROKE] = q->sh.width;
        ui(UI_LAYERS | UI_OPTS);
        if (was && q->path) {
          P.sel = 0;
          P.whole = 1;
          return 4;
        }
        return 0;
      }
    }
    redraw();
    return 0;
  }
  if (P.mode) {
    Path *q = NULL;
    path_add(&q, x, y, 1, 0);
    l = shape_add(D, q, g_fg, "シェイプ");
    l->sh.width = g_opt[O_STROKE];
    l->sh.line = g_bg;
    P.sel = P.act = 0;
    ui(UI_LAYERS);
  }
  else {
    path_add(pp, x, y, 1, 0);
    P.sel = P.act = (*pp)->n - 1;
  }
  P.whole = 0;
  P.what = "パス";
  path_changed();
  return 5;
}
static void pen_drag(int part, float dx, float dy, float x, float y) {
  Path **pp = path_target(D), *p;
  Node *v;
  int s, e, i;
  if (!*pp || P.sel < 0 || P.sel >= (*pp)->n) return;
  p = path_own(pp, (*pp)->n);
  v = &p->v[P.sel];
#define MV(q) (q)->x += dx, (q)->y += dy, (q)->ix += dx, (q)->iy += dy, (q)->ox += dx, (q)->oy += dy
  if (part == 1) MV(v);
  else if (part == 4) {
    path_range(p, P.sel, &s, &e);
    for (i = s; i < e; i++) MV(&p->v[i]);
  }
#undef MV
  else if (part == 5) {
    v->ox = x;
    v->oy = y;
    v->ix = 2 * v->x - x;
    v->iy = 2 * v->y - y;
  }
  else if (part == 2 || part == 3) {
    float *a = part == 2 ? &v->ix : &v->ox, *b = part == 2 ? &v->ox : &v->ix;
    a[0] = x;
    a[1] = y;
    if (P.what && !strcmp(P.what, "パスを閉じる")) {
      v->ix = 2 * v->x - x;
      v->iy = 2 * v->y - y;
      if (hypotf(v->ox - v->x, v->oy - v->y) < 1e-3f) {
        v->ox = x;
        v->oy = y;
      }
    }
    else if (P.smooth && !(g_mods & LUNA_MOD_ALT)) {
      float l = hypotf(b[0] - v->x, b[1] - v->y), d = hypotf(x - v->x, y - v->y);
      if (d > 1e-3f) {
        b[0] = v->x - (x - v->x) / d * l;
        b[1] = v->y - (y - v->y) / d * l;
      }
    }
  }
  if (!P.what) P.what = part == 4 ? "パスを移動" : "ポイントを編集";
  path_changed();
}
static void pen_delete(void) {
  Path **pp = path_target(D);
  int s = 0, e = 0, act = P.act >= 0, i = P.sel;
  if (!*pp || i < 0 || i >= (*pp)->n) return;
  path_range(*pp, i, &s, &e);
  path_del(pp, i, P.whole);
  if (act && *pp && e - s > 1) P.sel = P.act = i > s ? i - 1 : s;
  else if (*pp && !P.whole && e - s > 1) {
    P.sel = i > s ? i - 1 : s;
    P.act = -1;
  }
  else pen_reset();
  path_changed();
  commit("ポイントを削除");
}
static void path_draw(const Path *p) {
  float *xy;
  int *end, k, i, a = 0, n = path_lines(p, &xy, &end), s = 0;
  for (k = 0; k < n; a = end[k++]) {
    int e = s + 1;
    while (p && e < p->n && !p->v[e].start) e++;
    for (i = a; i + 1 < end[k]; i++) seg2(vx(xy[i * 2]), vy(xy[i * 2 + 1]), vx(xy[i * 2 + 2]), vy(xy[i * 2 + 3]));
    if (p->v[s].closed) seg2(vx(xy[i * 2]), vy(xy[i * 2 + 1]), vx(xy[a * 2]), vy(xy[a * 2 + 1]));
    s = e;
  }
  free(xy);
  free(end);
}
static void dot(float x, float y, float r, uint32_t c) {
  rect((x - r - 1) * g_px, (y - r - 1) * g_px, (2 * r + 2) * g_px, (2 * r + 2) * g_px, 0x1B1D22, .9f);
  rect((x - r) * g_px, (y - r) * g_px, 2 * r * g_px, 2 * r * g_px, c, 1);
}
static void pen_draw(void) {
  const Path *p = *path_target(D);
  int i, k, s = 0, e = 0;
  if (!p) return;
  path_draw(p);
  if (P.sel >= p->n) return;
  if (P.sel >= 0) path_range(p, P.sel, &s, &e);
  if (P.act >= 0 && !M.kind && !g_touched && inside(g_view, g_hx, g_hy)) {
    const Node *v = &p->v[P.act];
    float x = v->x, y = v->y, hx = cx_(g_hx), hy = cy_(g_hy);
    for (i = 1; i <= 16; i++) {
      float t = (float)i / 16, u = 1 - t, X = u * u * u * v->x + 3 * u * u * t * v->ox + 3 * u * t * t * hx + t * t * t * hx, Y = u * u * u * v->y + 3 * u * u * t * v->oy + 3 * u * t * t * hy + t * t * t * hy;
      seg(vx(x), vy(y), vx(X), vy(Y), 1.2f, ACCENT, .9f);
      x = X;
      y = Y;
    }
  }
  for (i = s; i < e; i++) {
    const Node *v = &p->v[i];
    if (P.whole || (abs(i - P.sel) > 1 && !(abs(i - P.sel) == e - s - 1 && p->v[s].closed))) continue;
    for (k = 0; k < 2; k++) {
      float hx = k ? v->ox : v->ix, hy = k ? v->oy : v->iy;
      if (hx == v->x && hy == v->y) continue;
      seg(vx(v->x), vy(v->y), vx(hx), vy(hy), 1, ACCENT, .9f);
      dot(vx(hx), vy(hy), 2.5f, ACCENT);
    }
  }
  for (i = 0; i < p->n; i++) if (p->n <= 60 || (P.sel >= 0 && i >= s && i < e)) dot(vx(p->v[i].x), vy(p->v[i].y), 3, i == P.sel || (P.whole && i >= s && i < e) ? ACCENT : 0xFFFFFF);
}

static void rec_xform(void) {                                    /* the corners, measured by the frame they started from */
  const float *o = X.q0;
  float ux = o[2] - o[0], uy = o[3] - o[1], wx = o[6] - o[0], wy = o[7] - o[1], det = ux * wy - uy * wx, r[8];
  int i;
  if (!g_recording || g_replay || fabsf(det) < 1e-3f) return;
  for (i = 0; i < 4; i++) {
    float x = X.q[i * 2] - o[0], y = X.q[i * 2 + 1] - o[1];
    r[i * 2] = (x * wy - y * wx) / det;
    r[i * 2 + 1] = (ux * y - uy * x) / det;
  }
  rec("do-xform:%g,%g,%g,%g,%g,%g,%g,%g", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
}
static int shape_opts(void) {
  const Layer *l = doc_cur(D);
  int s = l && l->kind == L_SHAPE;
  return (s || (g_tool == T_SHAPE && g_opt[O_LAYERSHAPE]) || (g_tool == T_PEN && P.mode) ? 1 : 0) | (P.mode ? 2 : 0);
}
static void shape_make(int kind, float x0, float y0, float x1, float y1, float line, float r, int sides, int layer, float width) {
  Path *p = path_shape(kind, x0, y0, x1, y1, line, r, sides);
  rec("do-shape:%d,%g,%g,%g,%g,%g,%g,%d,%d,%g", kind, x0, y0, x1, y1, line, r, sides, layer, width);
  if (layer) {
    Layer *l = shape_add(D, p, g_fg, shape_name[kind]);
    if (width > 0) {
      l->sh.width = width;
      l->sh.line = g_bg;
      shape_draw(D, l);
      layer_touch(D, l);
    }
  }
  else {
    Img m = path_mask(p, (PhRect) {
      0, 0, D->w, D->h
    }, 0, 0);
    fill_mask(D, &m, g_fg, 1, BM_NORMAL);
    img_free(&m);
    path_drop(&p);
    if (doc_cur(D)->kind == L_PIXEL) img_trim(&doc_cur(D)->px);
    layer_touch(D, doc_cur(D));
  }
  commit(shape_name[kind]);
}
static void end_modes(int keep) {
  if (TE.on) text_end(keep);
  if (X.on) {
    if (keep) {
      xform_apply(D, &X, 1);
      rec_xform();
      xform_end(D, &X);
      commit("変形");
    }
    else {
      xform_end(D, &X);
      doc_revert(D);
    }
    ui(UI_ALL);
  }
  if (S.on) {
    stroke_end(D, &S);
    doc_revert(D);
  }
  CR.on = 0;
  g_npoly = 0;
  if (P.act >= 0) {
    P.act = -1;
    ui(UI_OPTS);
  }
  M.kind = M_NONE;
}
static void set_tool(int t) {
  if (t == g_tool) return;
  end_modes(1);
  g_tool = t;
  pen_reset();
  {
    const Layer *l = doc_cur(D);
    if (l && l->kind == L_SHAPE) g_opt[O_STROKE] = l->sh.width;
  }
  ui(UI_TOOLS | UI_OPTS | UI_LAYERS);
  if (t == T_CROP) {
    CR.on = 1;
    CR.r[0] = CR.r[1] = 0;
    CR.r[2] = (float)D->w;
    CR.r[3] = (float)D->h;
  }
}
static int over_ui(double x, double y) {
  Box b;
  if (g_dlg) {
    b = el_box(g_el[E_DLG]);
    return g_dlg == DL_OP || g_dlg == DL_FX || g_dlg == DL_BRUSH ? inside(b, x, y) : 1;
  }
  if (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) return 1;
  return g_panel && inside(el_box(g_el[E_PANEL]), x, y);
}
static int cur_how(int mods) {
  int sh = mods & LUNA_MOD_SHIFT, al = mods & LUNA_MOD_ALT;
  return sh && al ? SEL_AND : sh ? SEL_ADD : al ? SEL_SUB : g_how;
}
static void pick(float x, float y, int bg) {
  const uint8_t *p;
  uint32_t c;
  if (x < 0 || y < 0 || x >= (float)D->w || y >= (float)D->h) return;
  doc_update(D);
  p = D->comp + ((size_t)y * (size_t)D->w + (size_t)x) * 4;
  if (!p[3]) return;
  c = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
  if (bg) {
    g_bg = c;
    ui(UI_COLOR);
  }
  else set_fg(c);
}
static int pt_of(int t) {
  static const int m[T_COUNT] = { [T_SPOT] = PT_SPOT, [T_HEAL] = PT_HEAL, [T_BRUSH] = PT_BRUSH, [T_PENCIL] = PT_PENCIL, [T_CLONE] = PT_CLONE, [T_ERASER] = PT_ERASER, [T_BLUR] = PT_BLUR, [T_SHARP] = PT_SHARPEN, [T_SMUDGE] = PT_SMUDGE, [T_DODGE] = PT_DODGE, [T_BURN] = PT_BURN, [T_SPONGE] = PT_SPONGE };
  return m[t];
}
static void xf_scale(float x, float y) {                         /* M.part: corner 0..3, side 4..7 (top right bottom left) */
  float *q = X.q;
  const float *o = M.q;
  int k = M.part, i;
  float ux = o[2] - o[0], uy = o[3] - o[1], wx = o[6] - o[0], wy = o[7] - o[1], det = ux * wy - uy * wx, a, b, sa = 1, sb = 1, ax, ay;
  static const float cu[4][2] = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
  if (k < 4 && (M.mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER))) {
    memcpy(q, o, sizeof X.q);
    q[k * 2] = o[k * 2] + x - M.cx0;
    q[k * 2 + 1] = o[k * 2 + 1] + y - M.cy0;
    return;
  }
  if (fabsf(det) < 1e-3f) return;
  {
    float dx = x - M.cx0, dy = y - M.cy0;
    a = (dx * wy - dy * wx) / det;
    b = (ux * dy - uy * dx) / det;
  }
  if (k == 0 || k == 3 || k == 7) sa = 1 - a;
  else if (k == 1 || k == 2 || k == 5) sa = 1 + a;
  if (k == 0 || k == 1 || k == 4) sb = 1 - b;
  else if (k == 2 || k == 3 || k == 6) sb = 1 + b;
  if (k < 4 && !(M.mods & LUNA_MOD_SHIFT)) {
    float s = fabsf(sa - 1) > fabsf(sb - 1) ? sa : sb;
    sa = sb = s;
  }
  if (fabsf(sa) < .002f) sa = .002f;
  if (fabsf(sb) < .002f) sb = .002f;
  ax = k == 0 || k == 3 || k == 7 ? 1 : 0;
  ay = k == 0 || k == 1 || k == 4 ? 1 : 0;
  if (M.mods & LUNA_MOD_ALT) ax = ay = .5f;
  for (i = 0; i < 4; i++) {
    float u = ax + (cu[i][0] - ax) * sa, v = ay + (cu[i][1] - ay) * sb;
    q[i * 2] = o[i * 2] + ux * (u - cu[i][0]) + wx * (v - cu[i][1]);
    q[i * 2 + 1] = o[i * 2 + 1] + uy * (u - cu[i][0]) + wy * (v - cu[i][1]);
  }
}
static int xf_hit(double x, double y) {
  int i, in = 1, sg = 0;
  const float *q = X.q;
  for (i = 0; i < 4; i++) if (hypot(x - vx(q[i * 2]), y - vy(q[i * 2 + 1])) < (MOBILE ? 18 : 10)) return i;
  for (i = 0; i < 4; i++) {
    int j = (i + 1) % 4;
    if (hypot(x - vx((q[i * 2] + q[j * 2]) / 2), y - vy((q[i * 2 + 1] + q[j * 2 + 1]) / 2)) < (MOBILE ? 16 : 9)) return 4 + i;
  }
  for (i = 0; i < 4; i++) {
    int j = (i + 1) % 4;
    float c = (vx(q[j * 2]) - vx(q[i * 2])) * ((float)y - vy(q[i * 2 + 1])) - (vy(q[j * 2 + 1]) - vy(q[i * 2 + 1])) * ((float)x - vx(q[i * 2]));
    int s = c >= 0 ? 1 : -1;
    if (sg && s != sg) in = 0;
    sg = s;
  }
  return in ? 8 : 9;
}
static int crop_hit(double x, double y) {
  float X0 = vx(CR.r[0]), Y0 = vy(CR.r[1]), X1 = vx(CR.r[2]), Y1 = vy(CR.r[3]), t = MOBILE ? 18 : 9;
  int l = fabs(x - X0) < t, r = fabs(x - X1) < t, u = fabs(y - Y0) < t, d = fabs(y - Y1) < t, ix = x > X0 - t && x < X1 + t, iy = y > Y0 - t && y < Y1 + t;
  if (!ix || !iy) return 0;
  if (l || r || u || d) return (l && !r) | (r ? 2 : 0) | (u && !d ? 4 : 0) | (d ? 8 : 0);
  return 16;
}
static void press(double x, double y, int mods, float pr, int clicks) {
  float cx = cx_(x), cy = cy_(y);
  Layer *l = doc_cur(D);
  int t = g_tool, k;
  memset(&M, 0, sizeof M);
  M.x0 = M.x = x;
  M.y0 = M.y = y;
  M.cx0 = M.cx = cx;
  M.cy0 = M.cy = cy;
  M.mods = mods;
  M.sx = D->sx;
  M.sy = D->sy;
  if (g_space || t == T_HAND || g_dlg) {
    M.kind = M_PAN;
    return;
  }
  if (X.on) {
    M.part = xf_hit(x, y);
    memcpy(M.q, X.q, sizeof M.q);
    if (clicks == 2 && M.part == 8) {
      end_modes(1);
      return;
    }
    M.kind = M_XFORM;
    return;
  }
  if ((mods & LUNA_MOD_ALT) && (t == T_BRUSH || t == T_PENCIL || t == T_BUCKET || t == T_GRAD || t == T_SHAPE)) t = T_PICK;
  if (t == T_ZOOM) {
    if (mods & LUNA_MOD_ALT) zoom_step(-1, x, y);
    else {
      M.kind = M_ZOOM;
      M.r[0] = D->zoom;
    }
  }
  else if (t == T_PICK) {
    M.kind = M_PICK;
    M.part = !!(mods & LUNA_MOD_SHIFT);
    pick(cx, cy, M.part);
  }
  else if (is_brush(t)) {
    Brush b = g_br[t];
    if ((t == T_CLONE || t == T_HEAL) && ((mods & LUNA_MOD_ALT) || g_src)) {
      g_srcx = cx;
      g_srcy = cy;
      g_src_set = 1;
      g_off_set = 0;
      g_src = 0;
      toast("写す元を決めました");
      return;
    }
    if ((t == T_CLONE || t == T_HEAL) && !g_src_set) {
      toast(MOBILE ? "先にもう一度タップして写す元を決めます" : "先に Alt+クリックで写す元を決めてください");
      g_src = MOBILE;
      return;
    }
    if (!paintable()) return;
    if (!g_off_set) {
      g_dx = (int)floorf(g_srcx) - (int)floorf(cx);
      g_dy = (int)floorf(g_srcy) - (int)floorf(cy);
      g_off_set = 1;
    }
    memset(&S, 0, sizeof S);
    S.dx = g_dx;
    S.dy = g_dy;
    S.merged = g_opt[O_ALL] != 0;
    if (stroke_begin(D, &S, pt_of(t), &b, g_fg, cx, cy, pr)) M.kind = M_STROKE;
    else toast("このレイヤーには使えません");
  } else if (t == T_MARQ || t == T_ELL || t == T_LASSO) {
    M.how = cur_how(mods);
    if (M.how == SEL_NEW && D->has_sel && sel_at(D, (int)floorf(cx), (int)floorf(cy)) > 127) {
      M.kind = M_SELMOVE;
      return;
    }
    M.kind = t == T_LASSO ? M_LASSO : M_SEL;
    g_npoly = 0;
    if (t == T_LASSO) {
      g_poly[0] = cx;
      g_poly[1] = cy;
      g_npoly = 1;
    }
  }
  else if (t == T_POLY) {
    if (!g_npoly) g_seg[3] = cur_how(mods);
    if (clicks == 2 && g_npoly > 2) {
      sel_poly(D, g_poly, g_npoly, g_seg[3], g_opt[O_FEATHER]);
      g_npoly = 0;
      commit("多角形選択");
    }
    else if (g_npoly < 4000) {
      g_poly[g_npoly * 2] = cx;
      g_poly[g_npoly * 2 + 1] = cy;
      g_npoly++;
    }
  }
  else if (t == T_WAND) {
    if (cx >= 0 && cy >= 0 && cx < (float)D->w && cy < (float)D->h) {
      sel_wand(D, (int)cx, (int)cy, (int)g_opt[O_TOL], g_opt[O_CONTIG] != 0, g_opt[O_ALL] != 0, cur_how(mods));
      commit("自動選択");
    }
  }
  else if (t == T_BUCKET) {
    if (paintable() && cx >= 0 && cy >= 0 && cx < (float)D->w && cy < (float)D->h) {
      bucket(D, (int)cx, (int)cy, g_fg, (int)g_opt[O_TOL], g_opt[O_CONTIG] != 0, g_opt[O_ALL] != 0, g_opt[O_OP] / 100);
      commit("塗りつぶし");
    }
  }
  else if (t == T_PEN || t == T_PSEL) {
    M.part = pen_press(cx, cy, mods, clicks);
    if (M.part) {
      M.kind = M_PATH;
      M.r[0] = cx;
      M.r[1] = cy;
    }
    else if (P.what) {
      commit(P.what);
      P.what = NULL;
    }
  }
  else if (t == T_GRAD) {
    if (paintable()) M.kind = M_GRAD;
  }
  else if (t == T_SHAPE) {
    if (g_opt[O_LAYERSHAPE] || paintable()) M.kind = M_SHAPE;
  }
  else if (t == T_CROP) {
    if (!CR.on) {
      CR.on = 1;
      CR.r[0] = CR.r[2] = cx;
      CR.r[1] = CR.r[3] = cy;
    }
    k = crop_hit(x, y);
    if (clicks == 2 && k == 16) {
      run("cr-ok");
      return;
    }
    if (k == 16 && CR.r[0] <= 0 && CR.r[1] <= 0 && CR.r[2] >= (float)D->w && CR.r[3] >= (float)D->h) k = 0;
    M.part = k;
    memcpy(M.r, CR.r, sizeof M.r);
    M.kind = M_CROP;
    ui(UI_OPTS);
  }
  else if (t == T_TEXT) {
    if (TE.on) {
      Layer *q = text_layer();
      PhRect r = q ? img_rect(&q->px) : (PhRect) {
        0
      };
      float g = g_opt[O_TSIZE] * .4f;
      if (q && cx > (float)r.x - g && cy > (float)r.y - g && cx < (float)(r.x + r.w) + g && cy < (float)(r.y + r.h) + g) {
        TE.caret = text_hit(&q->text, cx, cy);
        redraw();
        return;
      }
      text_end(1);
      return;
    }
    text_begin(cx, cy);
  }
  else if (t == T_MOVE) {
    if (g_opt[O_AUTO] && !D->has_sel) {
      for (k = D->n - 1; k >= 0; k--) {
        Layer *q = &D->l[k];
        if (HAS_PX(q) && layer_shown(D, k) && q->px.w && cx >= (float)q->px.x && cy >= (float)q->px.y && cx < (float)(q->px.x + q->px.w) && cy < (float)(q->px.y + q->px.h) && q->px.d[((size_t)((int)cy - q->px.y) * (size_t)q->px.w + (size_t)((int)cx - q->px.x)) * 4 + 3] > 20) {
          D->cur = k;
          D->on_mask = 0;
          ui(UI_LAYERS);
          break;
        }
      }
      l = doc_cur(D);
    }
    if (!l) return;
    if (l->lock == 2) {
      toast("レイヤーがロックされています");
      return;
    }
    if (D->has_sel && l->kind == L_PIXEL) {
      if (xform_begin(D, &X)) {
        X.on = 2;
        memcpy(M.q, X.q, sizeof M.q);
        M.kind = M_MOVESEL;
      }
      else toast("選択範囲に画素がありません");
    }
    else M.kind = M_MOVE;
  }
  redraw();
}
static void constrain(float *x, float *y) {
  if (M.mods & LUNA_MOD_SHIFT) {
    float dx = *x - M.cx0, dy = *y - M.cy0, m = fmaxf(fabsf(dx), fabsf(dy));
    int ln = M.kind == M_GRAD || (M.kind == M_SHAPE && (g_shape == SH_LINE || g_shape == SH_ARROW));
    if (ln) {
      float a = roundf(atan2f(dy, dx) / (PIf / 4)) * PIf / 4, l = hypotf(dx, dy);
      *x = M.cx0 + cosf(a) * l;
      *y = M.cy0 + sinf(a) * l;
    }
    else {
      *x = M.cx0 + (dx < 0 ? -m : m);
      *y = M.cy0 + (dy < 0 ? -m : m);
    }
  }
}
static void drag(double x, double y, float pr) {
  float cx = cx_(x), cy = cy_(y);
  int i, dx, dy;
  if (M.kind == M_NONE) return;
  if (hypot(x - M.x0, y - M.y0) > 2.5) M.moved = 1;
  M.x = x;
  M.y = y;
  M.mods = g_mods;
  switch (M.kind) {
  case M_PAN:
    D->sx = M.sx - (float)(x - M.x0) * g_px / D->zoom;
    D->sy = M.sy - (float)(y - M.y0) * g_px / D->zoom;
    D->fit = 0;
    clamp_view();
    break;
  case M_ZOOM:
    if (M.moved) {
      float z = M.r[0] * powf(2, (float)(x - M.x0) / 120);
      set_zoom(z, M.x0, M.y0);
    }
    break;
  case M_STROKE:
    stroke_to(D, &S, cx, cy, pr);
    break;
  case M_PICK:
    pick(cx, cy, M.part);
    break;
  case M_SEL:
  case M_GRAD:
  case M_SHAPE:
    M.cx = cx;
    M.cy = cy;
    constrain(&M.cx, &M.cy);
    break;
  case M_SELMOVE:
    M.ix = (int)roundf(cx - M.cx0);
    M.iy = (int)roundf(cy - M.cy0);
    break;
  case M_PATH:
    if (M.moved) {
      pen_drag(M.part, cx - M.r[0], cy - M.r[1], cx, cy);
      M.r[0] = cx;
      M.r[1] = cy;
    }
    break;
  case M_LASSO:
    if (g_npoly < 4000 && hypotf(cx - g_poly[g_npoly * 2 - 2], cy - g_poly[g_npoly * 2 - 1]) * D->zoom > 2) {
      g_poly[g_npoly * 2] = cx;
      g_poly[g_npoly * 2 + 1] = cy;
      g_npoly++;
    }
    break;
  case M_MOVE:
  case M_MOVESEL:
    dx = (int)roundf(cx - M.cx0);
    dy = (int)roundf(cy - M.cy0);
    if (g_mods & LUNA_MOD_SHIFT) {
      if (abs(dx) > abs(dy)) dy = 0;
      else dx = 0;
    }
    if (dx == M.ix && dy == M.iy) break;
    if (M.kind == M_MOVE) layer_move(D, D->cur, dx - M.ix, dy - M.iy);
    else {
      for (i = 0; i < 4; i++) {
        X.q[i * 2] = M.q[i * 2] + (float)dx;
        X.q[i * 2 + 1] = M.q[i * 2 + 1] + (float)dy;
      }
      xform_apply(D, &X, 0);
    }
    M.ix = dx;
    M.iy = dy;
    break;
  case M_CROP: {
    float *r = CR.r, ex = cx - M.cx0, ey = cy - M.cy0;
    if (!M.part) {
      r[0] = fminf(M.cx0, cx);
      r[1] = fminf(M.cy0, cy);
      r[2] = fmaxf(M.cx0, cx);
      r[3] = fmaxf(M.cy0, cy);
    }
    else if (M.part == 16) {
      r[0] = M.r[0] + ex;
      r[2] = M.r[2] + ex;
      r[1] = M.r[1] + ey;
      r[3] = M.r[3] + ey;
    }
    else {
      if (M.part & 1) r[0] = fminf(M.r[0] + ex, r[2] - 1);
      if (M.part & 2) r[2] = fmaxf(M.r[2] + ex, r[0] + 1);
      if (M.part & 4) r[1] = fminf(M.r[1] + ey, r[3] - 1);
      if (M.part & 8) r[3] = fmaxf(M.r[3] + ey, r[1] + 1);
    }
    for (i = 0; i < 4; i++) r[i] = roundf(r[i]);
    break;
  }
  case M_XFORM:
    if (M.part < 8) xf_scale(cx, cy);
    else if (M.part == 8) {
      float ex = cx - M.cx0, ey = cy - M.cy0;
      if (g_mods & LUNA_MOD_SHIFT) {
        if (fabsf(ex) > fabsf(ey)) ey = 0;
        else ex = 0;
      }
      for (i = 0; i < 4; i++) {
        X.q[i * 2] = M.q[i * 2] + roundf(ex);
        X.q[i * 2 + 1] = M.q[i * 2 + 1] + roundf(ey);
      }
    }
    else {
      float mx = 0, my = 0, a, c, s;
      for (i = 0; i < 4; i++) {
        mx += M.q[i * 2] / 4;
        my += M.q[i * 2 + 1] / 4;
      }
      a = atan2f(cy - my, cx - mx) - atan2f(M.cy0 - my, M.cx0 - mx);
      if (g_mods & LUNA_MOD_SHIFT) a = roundf(a / (PIf / 12)) * PIf / 12;
      c = cosf(a);
      s = sinf(a);
      for (i = 0; i < 4; i++) {
        float u = M.q[i * 2] - mx, v = M.q[i * 2 + 1] - my;
        X.q[i * 2] = mx + u * c - v * s;
        X.q[i * 2 + 1] = my + u * s + v * c;
      }
    }
    g_dirty_op = 4;
    break;
  }
  redraw();
}
static void release(void) {
  int k = M.kind;
  M.kind = M_NONE;
  if (k == M_STROKE) {
    if (stroke_end(D, &S)) commit(tools[g_tool].name);
  }
  else if (k == M_PATH) {
    if (P.what) commit(P.what);
    P.what = NULL;
    ui(UI_OPTS);
  }
  else if (k == M_ZOOM && !M.moved) zoom_step(1, M.x0, M.y0);
  else if (k == M_SEL) {
    if (M.moved) {
      sel_rect(D, M.cx0, M.cy0, M.cx, M.cy, g_tool == T_ELL, M.how, g_opt[O_FEATHER]);
      rec("do-sel:%g,%g,%g,%g,%d,%d,%g", M.cx0, M.cy0, M.cx, M.cy, g_tool == T_ELL, M.how, g_opt[O_FEATHER]);
      commit(tools[g_tool].name);
    }
    else if (M.how == SEL_NEW && D->has_sel) {
      sel_none(D);
      commit("選択を解除");
    }
  }
  else if (k == M_SELMOVE) {
    if (M.moved && (M.ix || M.iy)) {
      Img m = img_dup(&D->sel);
      m.x += M.ix;
      m.y += M.iy;
      sel_combine(D, &m, SEL_NEW);
      commit("選択範囲を移動");
    }
    else if (!M.moved) {
      sel_none(D);
      commit("選択を解除");
    }
  }
  else if (k == M_LASSO) {
    if (g_npoly > 2 && M.moved) {
      sel_poly(D, g_poly, g_npoly, M.how, g_opt[O_FEATHER]);
      commit("なげなわ");
    }
    else if (M.how == SEL_NEW && D->has_sel) {
      sel_none(D);
      commit("選択を解除");
    }
    g_npoly = 0;
  }
  else if (k == M_MOVE) {
    if (M.ix || M.iy) {
      rec("do-move:%d,%d", M.ix, M.iy);
      commit("移動");
    }
  }
  else if (k == M_MOVESEL) {
    if (M.ix || M.iy) {
      xform_apply(D, &X, 1);
      rec_xform();
      xform_end(D, &X);
      commit("移動");
    }
    else {
      xform_end(D, &X);
      doc_revert(D);
    }
  }
  else if (k == M_GRAD) {
    if (M.moved) {
      gradient(D, g_grad_kind, M.cx0, M.cy0, M.cx, M.cy, g_fg, g_bg, g_opt[O_CLEAR] != 0, g_opt[O_OP] / 100, g_opt[O_REV] != 0);
      rec("do-grad:%d,%g,%g,%g,%g,%d,%g,%d", g_grad_kind, M.cx0 / (float)D->w, M.cy0 / (float)D->h, M.cx / (float)D->w, M.cy / (float)D->h, g_opt[O_CLEAR] != 0, g_opt[O_OP] / 100, g_opt[O_REV] != 0);
      commit("グラデーション");
    }
  }
  else if (k == M_SHAPE && M.moved) shape_make(g_shape, M.cx0, M.cy0, M.cx, M.cy, g_opt[O_LINE], g_opt[O_RADIUS], (int)g_opt[O_SIDES], g_opt[O_LAYERSHAPE] != 0, g_opt[O_STROKE]);
  else if (k == M_CROP) {
    if (CR.r[2] - CR.r[0] < 2 || CR.r[3] - CR.r[1] < 2) CR.on = 0;
    ui(UI_OPTS);
  }
  redraw();
}
static int row_at(double x, double y) {
  int i;
  char id[24];
  for (i = 0; i < D->n; i++) {
    int e;
    snprintf(id, sizeof id, "row-%d", i);
    if ((e = by_id(id)) >= 0 && inside(el_box(e), x, y)) return i;
  }
  return -1;
}
static void row_drop(double y) {                                  /* the dragged layer lands above or below the row under the pointer */
  int r = row_at(M.x, y), from = M.part;
  Box b;
  char id[24];
  if (r < 0 || from < 0 || from >= D->n) return;
  snprintf(id, sizeof id, "row-%d", r);
  b = el_box(by_id(id));
  if (r >= layer_first(D, from) && r <= from) return;
  if (y < b.y + b.h / 2) layer_drop(D, from, r, D->l[r].depth);
  else if (D->l[r].kind == L_GROUP && D->l[r].open) {
    if (r == 0 || layer_first(D, r) == r) {
      unsigned id2 = D->l[from].id;
      int i;
      layer_drop(D, from, r, D->l[r].depth);
      for (i = 0; i < D->n && D->l[i].id != id2; i++) {} D->cur = i;
      layer_shift(D, i, -1);
    }
    else if (r - 1 < layer_first(D, from) || r - 1 > from) layer_drop(D, from, r - 1, D->l[r].depth + 1);
    else return;
  }
  else {
    int t = layer_first(D, r) - 1;
    if (t >= layer_first(D, from) && t <= from) return;
    layer_drop(D, from, t, D->l[r].depth);
  }
  D->on_mask = 0;
  commit("レイヤーの順序");
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  static double lt, lx, ly;
  static int n;
  (void)ud;
  g_mods = mods;
  if (action == LUNA_RELEASE) {
    if (M.kind == M_SLIDER) {
      M.kind = M_NONE;
      sl_move(x, 1);
      g_drag_sl = -1;
      return 1;
    }
    if (M.kind == M_COLOR) {
      M.kind = M_NONE;
      return 1;
    }
    if (M.kind == M_CURVE) {
      M.kind = M_NONE;
      if (g_ce_owner == 'a') {
        if (doc_cur(D) && doc_cur(D)->kind == L_ADJ) adj_commit("トーンカーブ");
      }
      return 1;
    }
    if (M.kind == M_ROW) {
      M.kind = M_NONE;
      if (M.moved) {
        row_drop(y);
        return 1;
      }
      return 0;
    }
    if (M.kind) {
      drag(x, y, 1);
      release();
      return 1;
    }
    return 0;
  }
  if (button == LUNA_MOUSE_BUTTON_LEFT && (over_ui(x, y) || (!g_dlg && !g_menu_on))) {
    if (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) return 0;
    if (sl_press(x, y)) {
      menu_close();
      if (luna_focused_element() >= 0) luna_focus_element(-1);
      M.kind = M_SLIDER;
      sl_move(x, 0);
      return 1;
    }
    if (curve_press(x, y, 0)) {
      M.kind = M_CURVE;
      return 1;
    }
    if (!g_dlg || g_dlg == DL_FX || g_dlg == DL_OP || g_dlg == DL_BRUSH) {
      int w = color_press(x, y, 0);
      if (w) {
        menu_close();
        M.kind = M_COLOR;
        M.part = w;
        return 1;
      }
    }
    if (!g_dlg && g_ptab == 'l' && g_panel && inside(el_box(by_id("rows")), x, y)) {
      int r = row_at(x, y);
      memset(&M, 0, sizeof M);
      if (r >= 0) {
        M.kind = M_ROW;
        M.part = r;
        M.x0 = M.x = x;
        M.y0 = M.y = y;
      }
      menu_close();
      return 0;
    }
  }
  if (button == LUNA_MOUSE_BUTTON_RIGHT && !g_dlg && g_ptab == 'l' && inside(el_box(by_id("rows")), x, y)) {
    int r = row_at(x, y);
    if (r >= 0) {
      D->cur = r;
      D->on_mask = 0;
      ui(UI_LAYERS);
      g_from[0] = 0;
      g_nmenu = 0;
      mi("c-rename", "名前を変更…", "", 0);
      mi("c-dup", "複製", "", 0);
      mi("c-del", "削除", "", 0);
      mi("c-fx", "レイヤー効果…", "", 0);
      mi("c-mask", "マスクを追加", "", 0);
      mi("c-maskapply", "マスクを適用", "", 0);
      mi("c-maskdel", "マスクを削除", "", 0);
      mi("c-clip", "下のレイヤーでクリッピング", "", D->l[r].clip);
      mi("c-selalpha", "不透明部分を選択", "", 0);
      if (D->l[r].kind == L_SMART) mi("c-smopen", "中身を編集", "", 0);
      else if (D->l[r].kind != L_ADJ) mi("c-smart", "スマートオブジェクトに変換", "", 0);
      mi("c-raster", "ラスタライズ", "", 0);
      mi("c-merge", "結合", "", 0);
      menu_open((float)x, (float)y, 230);
    }
    return 1;
  }
  if (over_ui(x, y)) return 0;
  if (g_menu_on) {
    menu_close();
    return inside(g_view, x, y);
  }
  if (!inside(g_view, x, y)) return 0;
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  if (button == LUNA_MOUSE_BUTTON_MIDDLE) {
    memset(&M, 0, sizeof M);
    M.kind = M_PAN;
    M.x0 = x;
    M.y0 = y;
    M.sx = D->sx;
    M.sy = D->sy;
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    g_from[0] = 0;
    g_nmenu = 0;
    if (is_brush(g_tool)) {
      if (g_dlg != DL_BRUSH) brush_dialog();
      return 1;
    }
    if (g_dlg) return 1;
    mi("c-all", "すべてを選択", "", 0);
    mi("c-none", "選択を解除", "", 0);
    mi("c-inv", "選択範囲を反転", "", 0);
    mi("selm:0", "境界をぼかす…", "", 0);
    mi("", "", "", 0);
    mi("c-cut", "切り取り", "", 0);
    mi("c-copy", "コピー", "", 0);
    mi("c-paste", "貼り付け", "", 0);
    mi("c-healfill", "周囲から修復して塗りつぶし", "", 0);
    mi("c-xform", "自由変形", "", 0);
    menu_open((float)x, (float)y, 230);
    return 1;
  }
  if (button != LUNA_MOUSE_BUTTON_LEFT) return 1;
  if (g_dlg == DL_BRUSH) dlg_done();
  n = g_now - lt < .4 && hypot(x - lx, y - ly) < 5 ? n + 1 : 1;
  lt = g_now;
  lx = x;
  ly = y;
  press(x, y, mods, 1, n);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  (void)ud;
  g_touched = 0;
  g_hx = x;
  g_hy = y;
  if (inside(g_view, x, y)) {
    redraw();
    g_ui |= UI_STAT;
  }
  if (M.kind == M_SLIDER) {
    sl_move(x, 0);
    return 1;
  }
  if (M.kind == M_COLOR) {
    color_press(x, y, M.part);
    return 1;
  }
  if (M.kind == M_CURVE) {
    curve_press(x, y, 1);
    return 1;
  }
  if (M.kind == M_ROW) {
    if (fabs(y - M.y0) > 6) M.moved = 1;
    M.x = x;
    M.y = y;
    redraw();
    return M.moved;
  }
  if (M.kind) {
    drag(x, y, 1);
    return 1;
  }
  return 0;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  (void)ud;
  luna_get_pointer(&x, &y);
  if (over_ui(x, y) || !inside(g_view, x, y)) return 0;
  menu_close();
  if (g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER | LUNA_MOD_ALT)) {
    set_zoom(D->zoom * (float)pow(1.12, dy), x, y);
    return 1;
  }
  if (g_mods & LUNA_MOD_SHIFT && !dx) {
    dx = dy;
    dy = 0;
  }
  D->sx -= (float)dx * 40 * g_px / D->zoom;
  D->sy -= (float)dy * 40 * g_px / D->zoom;
  D->fit = 0;
  clamp_view();
  redraw();
  return 1;
}
/* One finger or the pen uses the tool, two fingers move and zoom. */
static struct {
  int on, n;
  int64_t id, id2;
  double x, y, x2, y2, d, t, lt, lx, ly;
  float z, px, py;
  int taps;
} T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  float pr = e->tool == LUNA_TOUCH_TOOL_FINGER ? 1 : fmaxf(e->pressure, .02f);
  (void)ud;
  g_touched = 1;
  if (down && !T.on) {
    if (over_ui(e->x, e->y) || !inside(g_view, e->x, e->y)) {
      return on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL) ? (T.on = 2, T.id = e->id, 1) : 0;
    }
    if (g_menu_on) {
      menu_close();
      return 1;
    }
    if (luna_focused_element() >= 0) luna_focus_element(-1);
    T.taps = g_now - T.lt < .4 && hypot(e->x - T.lx, e->y - T.ly) < 24 ? T.taps + 1 : 1;
    T.lt = T.t = g_now;
    T.lx = e->x;
    T.ly = e->y;
    T.on = T.n = 1;
    T.id = e->id;
    T.x = e->x;
    T.y = e->y;
    g_hx = e->x;
    g_hy = e->y;
    press(e->x, e->y, e->tool == LUNA_TOUCH_TOOL_ERASER ? g_mods : g_mods, pr, T.taps);
    return 1;
  }
  if (!T.on) {
    if (M.kind == M_ROW) {
      if (up) {
        M.kind = M_NONE;
      }
    }
    return 0;
  }
  if (T.on == 2) {
    if (e->id != T.id) return 1;
    if (up) {
      T.on = 0;
      on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_RELEASE, 0, e->x, e->y, NULL);
    }
    else on_move(e->x, e->y, NULL);
    return 1;
  }
  if (down) {
    if (T.n == 1) {
      int k = M.kind;
      T.id2 = e->id;
      T.x2 = e->x;
      T.y2 = e->y;
      T.n = 2;
      if (S.on) {
        stroke_end(D, &S);
        doc_revert(D);
      }
      else if (k == M_MOVE && (M.ix || M.iy)) doc_revert(D);
      else if (k == M_MOVESEL) {
        xform_end(D, &X);
        doc_revert(D);
      }
      M.kind = M_NONE;
      g_npoly = g_tool == T_POLY ? g_npoly : 0;
      T.z = D->zoom;
      T.d = hypot(T.x - T.x2, T.y - T.y2);
      T.px = cx_((T.x + T.x2) / 2);
      T.py = cy_((T.y + T.y2) / 2);
    }
    return 1;
  }
  if (T.n == 2) {
    if (e->id == T.id) {
      T.x = e->x;
      T.y = e->y;
    }
    else if (e->id == T.id2) {
      T.x2 = e->x;
      T.y2 = e->y;
    }
    if (up) {
      T.n = 3;
      T.on = 1;
    }
    else {
      double mx = (T.x + T.x2) / 2, my = (T.y + T.y2) / 2;
      if (T.d > 20) D->zoom = CLAMP(T.z * (float)(hypot(T.x - T.x2, T.y - T.y2) / T.d), .01f, 64);
      D->sx += T.px - cx_(mx);
      D->sy += T.py - cy_(my);
      D->fit = 0;
      clamp_view();
      ui(UI_STAT);
    }
    return 1;
  }
  if (T.n == 3) {
    if (up) T.on = 0;
    return 1;
  }
  if (e->id != T.id) return 1;
  if (up) {
    T.on = 0;
    if (M.kind) release();
    return 1;
  }
  g_hx = T.x = e->x;
  g_hy = T.y = e->y;
  drag(e->x, e->y, pr);
  return 1;
}

/* ── keyboard ──────────────────────────────────────────────────────── */
static int on_key(int key, int sc, int action, int mods, void *ud) {
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = mods & LUNA_MOD_SHIFT, alt = mods & LUNA_MOD_ALT, foc = luna_focused_element() >= 0, i;
  (void)sc;
  (void)ud;
  if (key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER) {
    static const int bit[8] = { LUNA_MOD_SHIFT, LUNA_MOD_CONTROL, LUNA_MOD_ALT, LUNA_MOD_SUPER, LUNA_MOD_SHIFT, LUNA_MOD_CONTROL, LUNA_MOD_ALT, LUNA_MOD_SUPER };
    if (action == LUNA_RELEASE) g_mods &= ~bit[key - LUNA_KEY_LEFT_SHIFT];
    else g_mods |= bit[key - LUNA_KEY_LEFT_SHIFT];
    redraw();
  }
  else g_mods = mods;
  if (key == LUNA_KEY_SPACE && !foc && !TE.on) {
    g_space = action != LUNA_RELEASE;
    return 1;
  }
  if (action == LUNA_RELEASE) return 0;
#ifdef __EMSCRIPTEN__
  if (mods & LUNA_MOD_SUPER) cmd = 1;
#endif
  if (luna_ime_composing()) return foc ? 0 : 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_menu_on) menu_close();
    else if (g_dlg) dlg_cancel();
    else if (foc) luna_focus_element(-1);
    else if (TE.on) text_end(1);
    else if (S.on || X.on || CR.on || g_npoly || P.act >= 0) {
      end_modes(0);
      ui(UI_ALL);
    }
    return 1;
  }
  if (foc) {
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      if (g_dlg && g_dlg != DL_OP && g_dlg != DL_FX) post("d-ok");
      else luna_focus_element(-1);
      return 1;
    }
    return 0;
  }
  if (g_dlg) {
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      post("d-ok");
      return 1;
    }
    if (cmd && (key == LUNA_KEY_EQUAL || key == LUNA_KEY_MINUS || key == LUNA_KEY_0)) post(key == LUNA_KEY_EQUAL ? "c-zin" : key == LUNA_KEY_MINUS ? "c-zout" : "c-fit");
    return 1;
  }
  if (TE.on) {
    if (cmd) {
      if (key == LUNA_KEY_V) {
        char *s = luna_clipboard_get();
        if (s) {
          size_t n = strlen(s);
          char *q;
          while ((q = strchr(s, '\r'))) memmove(q, q + 1, strlen(q));
          n = strlen(s);
          text_put(s, (int)MIN(n, 1000));
          luna_clipboard_free(s);
        }
      }
      else if (key == LUNA_KEY_C) luna_clipboard_set(g_te_s);
      else if (key == LUNA_KEY_ENTER) text_end(1);
      else if (key == LUNA_KEY_Z) text_end(0);
      else if (key == LUNA_KEY_S) {
        text_end(1);
        post("c-save");
      }
      return 1;
    }
    if (key == LUNA_KEY_LEFT) TE.caret = back(TE.caret);
    else if (key == LUNA_KEY_RIGHT) TE.caret = fwd(TE.caret);
    else if (key == LUNA_KEY_HOME) {
      while (TE.caret && g_te_s[TE.caret - 1] != '\n') TE.caret--;
    }
    else if (key == LUNA_KEY_END) {
      while (g_te_s[TE.caret] && g_te_s[TE.caret] != '\n') TE.caret++;
    }
    else if (key == LUNA_KEY_UP || key == LUNA_KEY_DOWN) {
      Layer *l = text_layer();
      float x, y0, y1;
      if (l) {
        text_caret(&l->text, TE.caret, &x, &y0, &y1);
        TE.caret = text_hit(&l->text, x, (y0 + y1) / 2 + (key == LUNA_KEY_UP ? -1 : 1) * l->text.size * l->text.lead / 100);
      }
    }
    else if (key == LUNA_KEY_BACKSPACE) text_del(back(TE.caret), TE.caret);
    else if (key == LUNA_KEY_DELETE) text_del(TE.caret, fwd(TE.caret));
    else if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      if (key == LUNA_KEY_KP_ENTER) text_end(1);
      else text_put("\n", 1);
    }
    g_tick = g_now;
    redraw();
    return 1;
  }
  if (cmd) {
    static const struct {
      int key, sh;
      const char *c;
    } k[] = { {LUNA_KEY_Z, 0, "c-undo"}, {LUNA_KEY_Z, 1, "c-redo"}, {LUNA_KEY_Y, 0, "c-redo"}, {LUNA_KEY_N, 0, "c-new"}, {LUNA_KEY_N, 1, "c-newlayer"}, {LUNA_KEY_O, 0, "c-open"}, {LUNA_KEY_S, 0, "c-save"}, {LUNA_KEY_S, 1, "saveas:bph"}, {LUNA_KEY_W, 0, "c-close"}, {LUNA_KEY_Q, 0, "c-quit"}, {LUNA_KEY_X, 0, "c-cut"}, {LUNA_KEY_C, 0, "c-copy"}, {LUNA_KEY_C, 1, "c-copym"}, {LUNA_KEY_V, 0, "c-paste"}, {LUNA_KEY_A, 0, "c-all"}, {LUNA_KEY_D, 0, "c-none"}, {LUNA_KEY_I, 1, "c-inv"}, {LUNA_KEY_J, 0, "c-dup"}, {LUNA_KEY_E, 0, "c-merge"}, {LUNA_KEY_G, 0, "c-group"}, {LUNA_KEY_G, 1, "c-ungroup"}, {LUNA_KEY_T, 0, "c-xform"},
      {LUNA_KEY_EQUAL, 0, "c-zin"}, {LUNA_KEY_EQUAL, 1, "c-zin"}, {LUNA_KEY_SEMICOLON, 1, "c-zin"}, {LUNA_KEY_MINUS, 0, "c-zout"}, {LUNA_KEY_0, 0, "c-fit"}, {LUNA_KEY_1, 0, "c-z100"}, {LUNA_KEY_RIGHT_BRACKET, 0, "c-up"}, {LUNA_KEY_LEFT_BRACKET, 0, "c-down"}, {LUNA_KEY_BACKSPACE, 0, "c-fillbg"}, {LUNA_KEY_DELETE, 0, "c-fillbg"}, {LUNA_KEY_F, 0, "c-lastop"}, {LUNA_KEY_H, 0, "c-ants"}, {LUNA_KEY_APOSTROPHE, 0, "c-grid"}, {LUNA_KEY_L, 1, "c-auto0"}, {LUNA_KEY_U, 1, "c-desat"}
    };
    static const struct {
      int key, op;
    } a[] = { {LUNA_KEY_L, OP_LEVELS}, {LUNA_KEY_M, OP_CURVES}, {LUNA_KEY_U, OP_HUESAT}, {LUNA_KEY_B, OP_BALANCE}, {LUNA_KEY_I, OP_INVERT} };
    for (i = 0; i < COUNT(k); i++) if (k[i].key == key && k[i].sh == !!sh) {
        post(k[i].c);
        return 1;
      }
    for (i = 0; i < COUNT(a); i++) if (a[i].key == key && !sh) {
        char c[16];
        snprintf(c, sizeof c, "op:%d", a[i].op);
        post(c);
        return 1;
      }
    return 1;
  }
  if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
    if (X.on || P.act >= 0) end_modes(1);
    else if (CR.on) post("cr-ok");
    else if (g_npoly > 2 && g_tool == T_POLY) {
      sel_poly(D, g_poly, g_npoly, g_seg[3], g_opt[O_FEATHER]);
      g_npoly = 0;
      commit("多角形選択");
    }
    return 1;
  }
  if (key == LUNA_KEY_BACKSPACE || key == LUNA_KEY_DELETE) {
    if (g_npoly) g_npoly--;
    else if (pen_tool() && P.sel >= 0) pen_delete();
    else post(alt ? "c-fillfg" : "c-clear");
    redraw();
    return 1;
  }
  if (key == LUNA_KEY_TAB) {
    post("c-panel");
    return 1;
  }
  if (key >= LUNA_KEY_RIGHT && key <= LUNA_KEY_UP) {
    int s = sh ? 10 : 1, dx = key == LUNA_KEY_RIGHT ? s : key == LUNA_KEY_LEFT ? -s : 0, dy = key == LUNA_KEY_DOWN ? s : key == LUNA_KEY_UP ? -s : 0;
    Layer *l = doc_cur(D);
    if (X.on) {
      for (i = 0; i < 4; i++) {
        X.q[i * 2] += (float)dx;
        X.q[i * 2 + 1] += (float)dy;
      }
      g_dirty_op = 4;
      redraw();
    }
    else if (g_tool == T_MOVE && l && l->lock < 2 && !S.on && !M.kind) {
      layer_move(D, D->cur, dx, dy);
      rec("do-move:%d,%d", dx, dy);
      commit("移動");
    }
    else if (pen_tool() && P.sel >= 0 && *path_target(D) && P.sel < (*path_target(D))->n) {
      P.what = NULL;
      pen_drag(P.whole ? 4 : 1, (float)dx, (float)dy, 0, 0);
      commit(P.what);
      P.what = NULL;
    }
    else if (D->has_sel && g_tool >= T_MARQ && g_tool <= T_WAND) {
      Img m = img_dup(&D->sel);
      m.x += dx;
      m.y += dy;
      sel_combine(D, &m, SEL_NEW);
      commit("選択範囲を移動");
    }
    return 1;
  }
  if ((key == LUNA_KEY_LEFT_BRACKET || key == LUNA_KEY_RIGHT_BRACKET) && is_brush(g_tool)) {
    Brush *b = &g_br[g_tool];
    int d = key == LUNA_KEY_RIGHT_BRACKET ? 1 : -1;
    if (sh) {
      b->hard = CLAMP(b->hard + (float)d * 10, 0, 100);
      sl_put("o1", b->hard);
    }
    else {
      float st = b->size < 10 ? 1 : b->size < 50 ? 5 : b->size < 200 ? 10 : 50;
      b->size = CLAMP(b->size + (float)d * st, 1, 1000);
      sl_put("o0", b->size);
    }
    redraw();
    return 1;
  }
  if (key >= LUNA_KEY_0 && key <= LUNA_KEY_9 && is_brush(g_tool)) {
    g_br[g_tool].op = key == LUNA_KEY_0 ? 100 : (float)(key - LUNA_KEY_0) * 10;
    sl_put("o2", g_br[g_tool].op);
    return 1;
  }
  if (key == LUNA_KEY_X) {
    post("c-swap");
    return 1;
  }
  if (key == LUNA_KEY_D) {
    post("c-defcol");
    return 1;
  }
  if (key == LUNA_KEY_Q) {
    Layer *l = doc_cur(D);
    if (l && l->has_mask) {
      D->on_mask ^= 1;
      ui(UI_LAYERS);
    }
    return 1;
  }
  if (key >= LUNA_KEY_A && key <= LUNA_KEY_Z) for (i = 0; i < T_COUNT; i++) if (tools[i].key == key) {      /* Shift steps through the tools that follow without a letter */
        if (sh && g_tool >= i) {
          int t = g_tool + 1, in = 1, j;
          for (j = i + 1; j <= g_tool; j++) if (tools[j].key) in = 0;
          if (in) {
            set_tool(t < T_COUNT && !tools[t].key ? t : i);
            return 1;
          }
        }
        set_tool(i);
        return 1;
      }
  return 0;
}
static int on_char(unsigned int c, void *ud) {
  char t[8];
  int n;
  (void)ud;
  if (g_dlg || luna_focused_element() >= 0) return 0;
  if (!TE.on) return 1;
  if (c < 32 || c == 127 || (c >= 0xF700 && c < 0xF900) || (c < 128 && (g_mods & (LUNA_MOD_SUPER | LUNA_MOD_CONTROL)))) return 1;
  n = u8_put(t, c);
  text_put(t, n);
  return 1;
}

/* ── commands ──────────────────────────────────────────────────────── */
#define IS(s) (!strcmp(c, s))
#define PRE(s) (!strncmp(c, s, sizeof(s) - 1))
static void rec_fx(const Layer *l) {
  char t[600];
  int i, n = 0;
  for (i = 0; i < FX_COUNT; i++) {
    const Fx *f = &l->fx[i];
    n += snprintf(t + n, sizeof t - (size_t)n, " %d %u %g %g %g %g %g", f->on, f->color, f->op, f->size, f->dist, f->angle, f->spread);
  }
  rec("do-fx:%s", t);
}
static void rec_restore(void) {
  int i, bad = 0, kept = 1, n = g_orph.n;
  Doc *old = g_nd == 1 && blank_doc(D) ? D : NULL, *got = NULL;
  for (i = 0; i < n; i++) {
    const char *s = g_orph.b[i].p, *e = s + g_orph.b[i].n, *z;
    char f[4][1024], err[300];
    int k;
    Doc *d = NULL;
    for (k = 0; k < 4 && s && (z = memchr(s, '\n', (size_t)(e - s))); k++) {
      snprintf(f[k], sizeof f[k], "%.*s", (int)MIN(z - s, 1023), s);
      s = z + 1;
    }
    if (k == 4 && !strcmp(f[0], REC_MARK)) d = doc_load((const uint8_t *)s, (size_t)(e - s), err, sizeof err);
    if (d) {
      snprintf(d->path, sizeof d->path, "%s", f[1]);
      snprintf(d->title, sizeof d->title, "%.90s", f[2]);
      d->saved = 0xFFFFFFFFu;
      if (doc_add(d)) {
        got = d;
        rec_save(d);
        kept &= d->rec_serial == d->hist[d->ih].serial;
      }
      else kept = 0;
    }
    else bad++;
    free(g_orph.b[i].p);
    g_orph.b[i] = (Buf) {
      0
    };
  }
  g_orph.n = 0;
  if (kept && got) orphans_erase();              /* the old copies go when there are new ones */
  if (got && old) {
    doc_drop(old);
    doc_show(got);
  }
  if (bad) info("一部を復元できません", "自動保存したデータが壊れています。");
  else toast("復元しました。元のファイルは、保存するまで変わりません");
}
static void rec_dialog(void) {
  Buf o = {0};
  int i;
  g_orph.ready = 0;
  dlg_head(&o, "保存されていない画像があります");
  buf_str(&o, "<div class=\"dm\">前回、保存する前に終了したようです。</div>");
  for (i = 0; i < g_orph.n && i < 6; i++) {
    const char *s = g_orph.b[i].p;
    char f[4][1024];
    int k;
    time_t w;
    struct tm *tm;
    char when[40] = "";
    for (k = 0; k < 4 && s; k++) {
      size_t l = strcspn(s, "\n");
      snprintf(f[k], sizeof f[k], "%.*s", (int)MIN(l, 1023), s);
      s += l + (s[l] == '\n');
    }
    w = (time_t)strtoll(f[3], NULL, 10);
    if ((tm = localtime(&w))) strftime(when, sizeof when, "%Y-%m-%d %H:%M", tm);
    buf_str(&o, "<div class=\"dl\">");
    hesc(&o, *f[1] ? base_name(f[1]) : *f[2] ? f[2] : "名称未設定");
    buf_fmt(&o, "　%s</div>", when);
  }
  if (g_orph.n > 6) buf_fmt(&o, "<div class=\"dl\">ほか %d 件</div>", g_orph.n - 6);
  dlg_open(DL_REC, &o, "復元", "破棄", NULL);
}
static void rec_frame(void) {
  int i;
  double t;
  if (g_rec.off) return;
  if (g_orph.ready && !g_dlg) rec_dialog();
  for (i = 0; i < g_nd; i++) if (g_docs[i]->rec_id && !doc_changed(g_docs[i])) rec_clean(g_docs[i]);
  if (!g_rec.next) g_rec.next = g_now + g_rec.every;
  if (g_now < g_rec.next || M.kind || S.on || X.on || g_dlg) return;
  for (i = 0; i < g_nd; i++) {
    t = luna_platform_time();  /* one picture at a time, and little of the time */
    if (rec_save(g_docs[i])) {
      t = luna_platform_time() - t;
      g_rec.next = g_now + fmax(g_rec.every, t * 30);
      return;
    }
  }
  g_rec.next = g_now + 2;
}
static void rec_all(void) {
  int i;
  if (!g_rec.off && !S.on && !X.on && g_dlg != DL_OP && g_dlg != DL_FX) for (i = 0; i < g_nd; i++) rec_save(g_docs[i]);
}
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void web_hidden(void) {
  rec_all();
}
EMSCRIPTEN_KEEPALIVE void web_rec_failed(void) {
  int i;
  for (i = 0; i < g_nd; i++) g_docs[i]->rec_serial = 0;
  if (!g_rec.failed) {
    g_rec.failed = 1;
    toast("自動保存できません。こまめに保存してください");
  }
}
EMSCRIPTEN_KEEPALIVE void web_orphan(const char *p, int n) {
  if (g_orph.n < 16) buf_add(&g_orph.b[g_orph.n++], p, (size_t)n);
}
EMSCRIPTEN_KEEPALIVE void web_orphans(void) {
  g_orph.ready = g_orph.n > 0;
  redraw();
}
#endif
static void act_play(int a) {                                    /* on the picture that shows */
  int i, n;
  Step *s;
  if (a < 0 || a >= g_nact || !(n = g_act[a].n)) return;
  s = xalloc(sizeof *s * (size_t)n);
  memcpy(s, g_act[a].s, sizeof *s * (size_t)n);
  g_replay = 1;
  for (i = 0; i < n; i++) {
    g_mods = 0;
    run(s[i].c);
    if (g_dlg) {
      dlg_cancel();
      break;
    }
  }
  g_replay = 0;
  free(s);
  ui(UI_ALL);
}
/* Commands that carry their values: what an action records of dialogs and of the pointer. */
static int run_do(const char *c) {
  Layer *l = doc_cur(D);
  float f[10] = { 0 };
  int i, n = 0, op;
  const char *v = strchr(c, ':');
  char *e;
  Adj a;
  if (!v) return 0;
  v++;
  n = sscanf(v, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", f, f + 1, f + 2, f + 3, f + 4, f + 5, f + 6, f + 7, f + 8, f + 9);
  for (i = 0; i < 10; i++) f[i] = f[i] > -1e6f && f[i] < 1e6f ? f[i] : 0;
  if (PRE("do-col:")) {
    unsigned x, y;
    if (sscanf(v, "%x,%x", &x, &y) == 2) {
      set_fg(x);
      g_bg = y & 0xFFFFFF;
      ui(UI_COLOR);
    }
  }
  else if (PRE("do-op:")) {
    if (adj_parse(v, &a) && paintable()) {
      layer_op(D, l, &a);
      commit(op_info[a.op].label);
    }
  }
  else if (PRE("do-adj:")) {
    if (adj_parse(v, &a) && l && l->kind == L_ADJ && adj_can_layer(a.op)) {
      l->adj = a;
      doc_dirty_all(D);
      g_adj_id = 0;
      commit(op_info[a.op].label);
    }
  }
  else if (PRE("do-size:") && n == 4) {
    int w = CLAMP((int)f[0], 1, PH_MAX), h = f[1] < 1 ? MAX((int)((double)w * D->h / D->w + .5), 1) : (int)f[1];
    h = MIN(h, PH_MAX);
    if ((double)w * h > PH_MAXPIX) {
      toast("大きすぎます");
      return 1;
    }
    D->res = f[3] >= 1 ? f[3] : D->res;
    if (w != D->w || h != D->h) doc_resize(D, w, h, CLAMP((int)f[2], 0, 2));
    D->fit = 1;
    commit("画像解像度");
  }
  else if (PRE("do-canvas:") && n == 3) {
    int w = CLAMP((int)f[0], 1, PH_MAX), h = CLAMP((int)f[1], 1, PH_MAX);
    i = CLAMP((int)f[2], 0, 8);
    if ((double)w * h > PH_MAXPIX) {
      toast("大きすぎます");
      return 1;
    }
    doc_crop(D, (PhRect) {
      (D->w - w) * (i % 3) / 2, (D->h - h) * (i / 3) / 2, w, h
    });
    D->fit = 1;
    commit("カンバスサイズ");
  }
  else if (PRE("do-crop:") && n == 4) {
    PhRect r = { (int)f[0], (int)f[1], CLAMP((int)f[2], 1, PH_MAX), CLAMP((int)f[3], 1, PH_MAX) };
    if ((double)r.w * r.h > PH_MAXPIX) {
      toast("大きすぎます");
      return 1;
    }
    doc_crop(D, r);
    D->fit = 1;
    commit("切り抜き");
  }
  else if (PRE("do-opac:") && l) {
    l->op = CLAMP(f[0], 0, 100) / 100;
    layer_damage(D, l);
    commit("不透明度");
  }
  else if (PRE("do-name:") && l) {
    snprintf(l->name, sizeof l->name, "%.90s", v);
    commit("名前を変更");
  }
  else if (PRE("do-sel:") && n == 7) {
    sel_rect(D, f[0], f[1], f[2], f[3], f[4] != 0, CLAMP((int)f[5], 0, 3), CLAMP(f[6], 0, 250));
    commit(f[4] != 0 ? tools[T_ELL].name : tools[T_MARQ].name);
  }
  else if (PRE("do-grad:") && n == 8) {
    if (paintable()) {
      gradient(D, CLAMP((int)f[0], 0, 4), f[1] * (float)D->w, f[2] * (float)D->h, f[3] * (float)D->w, f[4] * (float)D->h, g_fg, g_bg, f[5] != 0, CLAMP(f[6], 0, 1), f[7] != 0);
      commit("グラデーション");
    }
  }
  else if (PRE("do-move:") && l) {
    if (l->lock < 2) {
      layer_move(D, D->cur, (int)f[0], (int)f[1]);
      commit("移動");
    }
  }
  else if (PRE("do-xform:") && n == 8) {
    if (xform_begin(D, &X)) {
      const float *o = X.q0;
      for (i = 0; i < 4; i++) {
        X.q[i * 2] = o[0] + (o[2] - o[0]) * f[i * 2] + (o[6] - o[0]) * f[i * 2 + 1];
        X.q[i * 2 + 1] = o[1] + (o[3] - o[1]) * f[i * 2] + (o[7] - o[1]) * f[i * 2 + 1];
      }
      xform_apply(D, &X, 1);
      xform_end(D, &X);
      commit("変形");
    }
    else toast("変形できる画素がありません");
  }
  else if (PRE("do-shape:") && n == 10) {
    if (f[8] != 0 || paintable()) shape_make(CLAMP((int)f[0], 0, 6), f[1], f[2], f[3], f[4], CLAMP(f[5], 1, 300), CLAMP(f[6], 0, 500), CLAMP((int)f[7], 3, 24), f[8] != 0, CLAMP(f[9], 0, 200));
  }
  else if (PRE("do-lay:")) {
    const char *t = strchr(v, ',');
    for (i = D->n - 1; t && i >= 0; i--) if (!strcmp(D->l[i].name, t + 1)) {
        D->cur = i;
        D->on_mask = f[0] != 0 && D->l[i].has_mask;
        break;
      }
    if (!t || i < 0) toast("同じ名前のレイヤーがありません");
  }
  else if (PRE("do-fx:") && l && HAS_PX(l)) {
    layer_damage(D, l);
    e = (char *)v;
    for (i = 0; i < FX_COUNT; i++) {
      Fx *x = &l->fx[i];
      op = (int)strtol(e, &e, 10);
      x->on = op != 0;
      x->color = (uint32_t)strtoul(e, &e, 10) & 0xFFFFFF;
      x->op = strtof(e, &e);
      x->size = strtof(e, &e);
      x->dist = strtof(e, &e);
      x->angle = strtof(e, &e);
      x->spread = strtof(e, &e);
      x->op = x->op > 0 ? fminf(x->op, 1) : 0;
      x->size = x->size > 0 ? fminf(x->size, 250) : 0;
      x->dist = x->dist > 0 ? fminf(x->dist, 300) : 0;
      x->angle = x->angle > -360 && x->angle < 360 ? x->angle : 0;
      x->spread = x->spread > 0 ? fminf(x->spread, 100) : 0;
    }
    layer_touch(D, l);
    commit("レイヤー効果");
  }
  return 1;
}
static void dlg_ok(int mid) {
  int k = g_dlg, w, h, i;
  Layer *l = doc_cur(D);
  char s[1100];
  if (k == DL_SAVE) {
    dlg_done();
    snprintf(s, sizeof s, "%s", g_after);
    if (mid) {
      doc_saved(D);
      run(s);
    }
    else if (save()) run(s);
  }
  else if (k == DL_LOSE) {
    snprintf(s, sizeof s, "%s", mid ? "bph" : g_dlg_cmd);
    dlg_done();
    ask_file(FK_SAVE, s);
  }
  else if (k == DL_NEW) {
    uint32_t bg = g_seg[0] == 1 ? g_bg : 0xFFFFFF;
    Doc *old = g_nd == 1 && blank_doc(D) ? D : NULL, *d;
    w = (int)num("d-a", 1, PH_MAX, 1280);
    h = (int)num("d-b", 1, PH_MAX, 800);
    if ((double)w * h > PH_MAXPIX) {
      toast("大きすぎます");
      return;
    }
    dlg_done();
    d = doc_new(w, h, bg, g_seg[0] == 2);
    if (doc_add(d) && old) {
      doc_drop(old);
      doc_show(d);
    }
  }
  else if (k == DL_SIZE) {
    double r = num("d-c", 1, 9999, D->res);
    w = (int)num("d-a", 1, PH_MAX, D->w);
    h = (int)num("d-b", 1, PH_MAX, D->h);
    if ((double)w * h > PH_MAXPIX) {
      toast("大きすぎます");
      return;
    }
    i = g_seg[0];
    {
      int lk = !g_seg[1];
      dlg_done();
      if (w != D->w || h != D->h || r != D->res) rec("do-size:%d,%d,%d,%g", w, lk ? 0 : h, i, r);
    }
    if (w != D->w || h != D->h || r != D->res) {
      D->res = r;
      if (w != D->w || h != D->h) doc_resize(D, w, h, i);
      D->fit = 1;
      commit("画像解像度");
    }
  }
  else if (k == DL_CANVAS) {
    w = (int)num("d-a", 1, PH_MAX, D->w);
    h = (int)num("d-b", 1, PH_MAX, D->h);
    if ((double)w * h > PH_MAXPIX) {
      toast("大きすぎます");
      return;
    }
    i = g_seg[0];
    dlg_done();
    doc_crop(D, (PhRect) {
      (D->w - w) * (i % 3) / 2, (D->h - h) * (i / 3) / 2, w, h
    });
    D->fit = 1;
    rec("do-canvas:%d,%d,%d", w, h, i);
    commit("カンバスサイズ");
  }
  else if (k == DL_OP) {
    if (mid) {
      int op = g_adj.op;
      adj_init(&g_adj, op);
      g_ce_ch = 0;
      op_dialog();
      g_dirty_op = 1;
      return;
    }
    if (g_dirty_op == 1) {
      doc_revert(D);
      layer_op(D, doc_cur(D), &g_adj);
      g_dirty_op = 0;
    }
    g_last = g_adj;
    g_has_last = 1;
    rec_adj("do-op", &g_adj);
    commit(op_info[g_adj.op].label);
    dlg_done();
  }
  else if (k == DL_FX) {
    dlg_done();
    rec_fx(l);
    commit("レイヤー効果");
  }
  else if (k == DL_NAME) {
    snprintf(l->name, sizeof l->name, "%.90s", *val("d-a") ? val("d-a") : l->name);
    for (i = (int)strlen(l->name); i && (l->name[i - 1] & 0xC0) == 0x80 && i > 85; i--) {} dlg_done();
    rec("do-name:%s", l->name);
    commit("名前を変更");
  }
  else if (k == DL_REC) {
    dlg_done();
    if (mid) {
      for (i = 0; i < g_orph.n; i++) {
        free(g_orph.b[i].p);
        g_orph.b[i] = (Buf) {
          0
        };
      }
      g_orph.n = 0;
      orphans_erase();
      toast("自動保存したデータを破棄しました");
    }
    else rec_restore();
  }
  else if (k == DL_ACT) {
    snprintf(s, sizeof s, "%.60s", *val("d-a") ? val("d-a") : "アクション");
    dlg_done();
    if (g_nact == COUNT(g_act)) {
      toast("アクションが多すぎます。どれかを削除してください");
      return;
    }
    for (i = (int)strlen(s); i > 54 && (s[i] & 0xC0) == 0x80; i--) s[i] = 0;
    g_acur = g_nact++;
    memset(&g_act[g_acur], 0, sizeof g_act[0]);
    snprintf(g_act[g_acur].name, 64, "%s", s);
    g_recording = 1;
    g_rec_fg = 0xFF000000;
    ui(UI_LAYERS);
  }
  else if (k == DL_ACTNAME) {
    snprintf(s, sizeof s, "%.60s", val("d-a"));
    dlg_done();
    for (i = (int)strlen(s); i > 54 && (s[i] & 0xC0) == 0x80; i--) s[i] = 0;
    if (*s && g_acur >= 0) {
      snprintf(g_act[g_acur].name, 64, "%s", s);
      acts_save();
    }
    ui(UI_LAYERS);
  }
  else if (k == DL_NUM) {
    snprintf(s, sizeof s, "%s:%g", g_dlg_cmd, num("d-a", -10000, 10000, 0));
    dlg_done();
    run(s);
  }
  else if (k == DL_JPEG) {
    dlg_done();
    ask_file(FK_SAVE, "jpg");
  }
#ifndef _WIN32
  else if (k == DL_FILES) {
    const char *a = val("d-a");
    struct stat st;
    if (*a) {
      if (strchr(a, '/')) {
        toast("ファイル名に / は使えません");
        return;
      }
      snprintf(s, sizeof s, "%.800s/%.250s", g_dir, a);
      if (!stat(s, &st) && strcmp(g_dlg_cmd, s)) {
        snprintf(g_dlg_cmd, sizeof g_dlg_cmd, "%s", s);
        toast("同じ名前のファイルがあります。もう一度押すと上書きします");
        return;
      }
      dlg_done();
      picked(s);
    }
  }
#endif
  else dlg_done();
}
static void need_sel(void) {
  toast("先に選択範囲を作ってください");
}
static void run(const char *c) {
  Layer *l = doc_cur(D);
  int i, n = 0;
  static double lt;
  static char last[1100];
  int dbl = !strcmp(last, c) && g_now - lt < .45;
  if (dbl) last[0] = 0;
  else snprintf(last, sizeof last, "%s", c);
  lt = g_now;
  if (PRE("m-")) {
    char t[64];
    i = atoi(c + 2);
    if (i < g_nmenu) {
      snprintf(t, sizeof t, "%s", g_menu[i].cmd);
      if (strncmp(t, "sm:", 3) && strncmp(t, "back:", 5)) menu_close();
      run(t);
    }
    return;
  }
  if (PRE("sm:")) {
    submenu(c[3]);
    return;
  }
  if (PRE("back:")) {
    g_menu_on = 0;
    menu_for(c + 5);
    return;
  }
  if (PRE("p-")) {
    if (TE.on && !IS("p-font")) text_end(1);
    menu_for(c);
    return;
  }
  if (PRE("kg-")) {
    Sl *s = sl_find(c + 3);
    if (s) {
      s->v = !s->v;
      i = by_id(c);
      if (s->v) luna_add_class(i, "on");
      else luna_remove_class(i, "on");
      slid(s->key, s->v, 1);
    }
    return;
  }
  if (IS("d-ok")) {
    dlg_ok(0);
    return;
  }
  if (IS("d-mid")) {
    dlg_ok(1);
    return;
  }
  if (IS("d-no")) {
    dlg_cancel();
    return;
  }
  if (PRE("s-")) {
    char t[32];
    int g = c[2] - '0', v = atoi(c + 4), k;
    for (k = 0; k < 9; k++) {
      snprintf(t, sizeof t, "s-%d-%d", g, k);
      if ((i = by_id(t)) >= 0) {
        if (k == v) luna_add_class(i, "on");
        else luna_remove_class(i, "on");
      }
    }
    g_seg[g] = v;
    return;
  }
  if (PRE("nz-")) {
    int w, h;
    char t[16];
    if (sscanf(c + 3, "%dx%d", &w, &h) == 2) {
      snprintf(t, sizeof t, "%d", w);
      luna_set_value(by_id("d-a"), t);
      snprintf(t, sizeof t, "%d", h);
      luna_set_value(by_id("d-b"), t);
    }
    return;
  }
  if (PRE("ch-")) {
    g_ce_ch = atoi(c + 3);
    g_ce_pt = -1;
    if (g_dlg == DL_OP) op_dialog();
    else ui(UI_LAYERS);
    return;
  }
  if (IS("p-c0") || IS("p-c1")) {
    return;
  }
  if (IS("a-c0") || IS("a-c1")) {
    if (l && l->kind == L_ADJ) {
      if (c[3] == '0') l->adj.c0 = g_fg;
      else l->adj.c1 = g_fg;
      doc_dirty_all(D);
      rec_adj("do-adj", &l->adj);
      commit(op_info[l->adj.op].label);
    }
    return;
  }
  if (IS("a-reset")) {
    if (l && l->kind == L_ADJ) {
      adj_init(&l->adj, l->adj.op);
      doc_dirty_all(D);
      rec_adj("do-adj", &l->adj);
      commit("初期値");
    }
    return;
  }
  if (g_dlg == DL_FX && l) {
    if (PRE("fi-")) {
      g_fxi = atoi(c + 3);
      fx_dialog();
      return;
    }
    if (PRE("fo-")) {
      g_fxi = atoi(c + 3);
      layer_damage(D, l);
      l->fx[g_fxi].on ^= 1;
      layer_touch(D, l);
      fx_dialog();
      return;
    }
    if (IS("f-col")) {
      l->fx[g_fxi].color = g_fg;
      l->fx[g_fxi].on = 1;
      layer_touch(D, l);
      fx_dialog();
      return;
    }
  }
#ifndef _WIN32
  if (g_dlg == DL_FILES && PRE("f-")) {
    if (IS("f-up")) {
      char *s = strrchr(g_dir, '/');
      if (s) *(s == g_dir ? s + 1 : s) = 0;
    }
    else {
      i = atoi(c + 2);
      if (i >= g_nfiles) return;
      n = (int)strlen(g_files[i]);
      if (g_files[i][n - 1] != '/') {
        if (g_fk == FK_SAVE) luna_set_value(by_id("d-a"), g_files[i]);
        else {
          char p[1300];
          snprintf(p, sizeof p, "%s/%s", g_dir, g_files[i]);
          dlg_done();
          picked(p);
        }
        return;
      }
      if (strlen(g_dir) + (size_t)n + 2 < sizeof g_dir) {
        if (strcmp(g_dir, "/")) strcat(g_dir, "/");
        strncat(g_dir, g_files[i], (size_t)n - 1);
      }
    } {
      char t[300];
      snprintf(t, sizeof t, "%s", val("d-a"));
      files_dialog(t);
    }
    return;
  }
#endif
  if (g_dlg && (PRE("c-z") || IS("c-fit"))) {} else if (g_dlg && g_dlg != DL_BRUSH && !PRE("open:") && !PRE("saveto:")) return;
  /* the color fields, the view and the tools do not end what is going on */
  if (IS("c-swap")) {
    uint32_t t = g_fg;
    set_fg(g_bg);
    g_bg = t;
    return;
  }
  if (IS("c-defcol")) {
    set_fg(0);
    g_bg = 0xFFFFFF;
    return;
  }
  if (IS("c-bg")) {
    run("c-swap");
    return;
  }
  if (IS("c-fg")) return;
  if (IS("c-zin") || IS("c-zout")) {
    zoom_step(IS("c-zin") ? 1 : -1, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
    return;
  }
  if (IS("c-fit")) {
    D->fit = 1;
    redraw();
    return;
  }
  if (IS("c-z100")) {
    set_zoom(1, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
    return;
  }
  if (IS("c-grid")) {
    g_grid ^= 1;
    redraw();
    return;
  }
  if (IS("c-ants")) {
    g_hide_ants ^= 1;
    redraw();
    return;
  }
  if (IS("c-panel")) {
    g_panel ^= 1;
    show(E_PANEL, g_panel);
    redraw();
    return;
  }
  if (PRE("pt-")) {
    g_ptab = c[3];
    ui(UI_LAYERS);
    return;
  }
  if (PRE("t-") || PRE("ta-") || PRE("font:")) {
    if (IS("t-b")) g_bold ^= 1;
    else if (IS("t-i")) g_italic ^= 1;
    else if (PRE("ta-")) g_align = atoi(c + 3);
    else snprintf(g_font, sizeof g_font, "%s", c + 5);
    text_changed(1);
    ui(UI_OPTS);
    return;
  }
  if (PRE("tool-")) {
    set_tool(atoi(c + 5));
    return;
  }
  if (IS("te-ok")) {
    text_end(1);
    return;
  }
  if (IS("te-no")) {
    text_end(0);
    return;
  }
  if (PRE("h-")) {
    g_how = atoi(c + 2);
    ui(UI_OPTS);
    return;
  }
  if (PRE("grad:")) {
    g_grad_kind = atoi(c + 5);
    ui(UI_OPTS);
    return;
  }
  if (PRE("shape:")) {
    g_shape = atoi(c + 6);
    ui(UI_OPTS);
    return;
  }
  if (PRE("sponge:")) {
    g_br[T_SPONGE].mode = atoi(c + 7);
    ui(UI_OPTS);
    return;
  }
  if (PRE("bmode:")) {
    g_br[g_tool].mode = atoi(c + 6);
    ui(UI_OPTS);
    return;
  }
  if (IS("c-brush")) {
    brush_dialog();
    return;
  }
  if (X.on) {
    float mx = 0, my = 0, q[8];
    for (i = 0; i < 4; i++) {
      mx += X.q[i * 2] / 4;
      my += X.q[i * 2 + 1] / 4;
    }
    memcpy(q, X.q, sizeof q);
    if (IS("x-no") || IS("c-undo")) {
      end_modes(0);
      return;
    }
    if (IS("x-ok")) {
      end_modes(1);
      return;
    }
    if (PRE("x-")) {
      for (i = 0; i < 4; i++) {
        float u = q[i * 2] - mx, v = q[i * 2 + 1] - my;
        if (IS("x-90")) {
          X.q[i * 2] = mx - v;
          X.q[i * 2 + 1] = my + u;
        }
        else if (IS("x-fh")) X.q[i * 2] = mx - u;
        else X.q[i * 2 + 1] = my - v;
      }
      g_dirty_op = 4;
      redraw();
      return;
    }
  }
  if (IS("cr-ok")) {
    PhRect r = { (int)CR.r[0], (int)CR.r[1], (int)(CR.r[2] - CR.r[0]), (int)(CR.r[3] - CR.r[1]) };
    if (!CR.on || r.w < 1 || r.h < 1) return;
    if (r.w > PH_MAX || r.h > PH_MAX) {
      toast("大きすぎます");
      return;
    }
    CR.on = 0;
    g_tool = T_MOVE;
    if (r.x || r.y || r.w != D->w || r.h != D->h) {
      doc_crop(D, r);
      D->fit = 1;
      rec("do-crop:%d,%d,%d,%d", r.x, r.y, r.w, r.h);
      commit("切り抜き");
    }
    ui(UI_ALL);
    return;
  }
  if (IS("cr-no")) {
    CR.on = 0;
    g_tool = T_MOVE;
    ui(UI_ALL);
    return;
  }
  if (PRE("pm-")) {
    P.mode = c[3] == '1';
    ui(UI_OPTS);
    return;
  }
  if (S.on || M.kind) {
    if (M.kind != M_ROW) return;
  }
  end_modes(1);
  l = doc_cur(D);
  rec_cmd(c);
  if (PRE("do-") && run_do(c)) return;
  if (IS("c-undo")) {
    unsigned ser = D->hist[D->ih].serial;
    if (!doc_undo(D)) toast("これより前には戻せません");
    else rec_undone(ser);
    ui(UI_ALL);
    g_adj_id = 0;
    pen_reopen();
  }
  else if (IS("c-redo")) {
    if (!doc_redo(D)) toast("やり直せる操作はありません");
    ui(UI_ALL);
    g_adj_id = 0;
  }
  else if (PRE("hi-")) {
    doc_go(D, atoi(c + 3));
    g_adj_id = 0;
    ui(UI_ALL);
  }
  else if (IS("c-new")) dlg_show(DL_NEW);
  else if (IS("c-open")) ask_file(FK_OPEN, "");
  else if (IS("c-place")) ask_file(FK_PLACE, "");
  else if (PRE("open:")) open_file(c + 5);
  else if (PRE("place:")) place_file(c + 6, 0);
  else if (PRE("smrep:")) place_file(c + 6, 1);
  else if (PRE("depth:")) {
    i = atoi(c + 6);
    if (i >= 0 && i < COUNT(color_modes) && i != D->deep) {
      doc_mode(D, i);
      commit(color_modes[i]);
      toast(color_modes[i]);
    }
  }
  else if (PRE("profile:")) {
    i = atoi(c + 8);
    if (i >= 0 && i < PF_COUNT) {
      g_export_profile = i;
      toast(profile_name(i));
    }
  }
  else if (IS("c-save")) save();
  else if (PRE("saveas:")) {
    g_num = 0;
    save_as(c + 7);
  }
  else if (PRE("saveto:")) save_to(c + 7);
  else if (IS("c-jpeg")) dlg_show(DL_JPEG);
  else if (IS("c-close")) {
    if (guard(D, "c-close")) doc_drop(D);
  }
  else if (PRE("dc-")) {
    i = atoi(c + 3);
    if (i < g_nd) doc_show(g_docs[i]);
  }
  else if (PRE("dx-")) {
    i = atoi(c + 3);
    if (i < g_nd && guard(g_docs[i], "c-close")) doc_drop(g_docs[i]);
  }
  else if (IS("c-quit")) {
    for (i = 0; i < g_nd; i++) if (!guard(g_docs[i], "c-quit")) return;
    for (i = 0; i < g_nd; i++) rec_clean(g_docs[i]);
    g_quit = 1;
    luna_platform_request_close();
  }
  else if (IS("c-about")) info(PH_NAME, "C と luna-ui で書いた画像編集アプリです。\nレイヤー、マスク、調整レイヤー、ブラシ、修復、フィルター、PSD の読み書きに対応します。");
  else if (PRE("ai-")) {
    if (!g_recording) g_acur = CLAMP(atoi(c + 3), 0, g_nact - 1);
    ui(UI_LAYERS);
  }
  else if (IS("ac-rec")) {
    if (!g_recording) dlg_show(DL_ACT);
  }
  else if (IS("ac-stop")) act_stop();
  else if (IS("ac-play")) {
    if (!g_recording) act_play(g_acur);
  }
  else if (IS("ac-all")) {
    Doc *was = D;
    if (!g_recording && g_acur >= 0) {
      for (i = 0; i < g_nd; i++) {
        doc_show(g_docs[i]);
        act_play(g_acur);
      }
      doc_show(was);
    }
  }
  else if (IS("ac-name")) {
    if (g_acur >= 0) dlg_show(DL_ACTNAME);
  }
  else if (IS("ac-del")) {
    if (g_acur >= 0 && !g_recording) {
      free(g_act[g_acur].s);
      memmove(g_act + g_acur, g_act + g_acur + 1, sizeof g_act[0] * (size_t)(--g_nact - g_acur));
      g_acur = MIN(g_acur, g_nact - 1);
      acts_save();
      ui(UI_LAYERS);
    }
  }
  else if (IS("c-smart")) {
    if (l && l->kind == L_SMART) toast("もうスマートオブジェクトです");
    else if (smart_make(D)) {
      commit("スマートオブジェクトに変換");
    }
    else toast("画素のあるレイヤーかグループを選んでください");
  }
  else if (IS("c-smopen")) {
    if (l && l->kind == L_SMART) smart_edit(l);
  }
  else if (IS("c-smrep")) {
    if (l && l->kind == L_SMART) ask_file(FK_REPLACE, "");
  }
  else if (IS("c-textshape")) {
    if (l && l->kind == L_TEXT) {
      layer_damage(D, l);
      l->path = path_text(&l->text);
      l->kind = L_SHAPE;
      memset(&l->sh, 0, sizeof l->sh);
      l->sh.on = l->sh.nonzero = 1;
      l->sh.fill = l->text.color;
      shape_draw(D, l);
      layer_touch(D, l);
      commit("文字をシェイプに変換");
    }
    else toast("文字レイヤーを選んでください");
  }
  else if (PRE("sh-")) {
    if (l && l->kind == L_SHAPE) {
      layer_damage(D, l);
      if (IS("sh-on")) l->sh.on ^= 1;
      else if (IS("sh-fill")) {
        l->sh.fill = g_fg;
        l->sh.on = 1;
      }
      else l->sh.line = g_fg;
      shape_draw(D, l);
      layer_touch(D, l);
      commit("シェイプの色");
    }
  }
  else if (PRE("pa-")) {
    Path **pp = path_target(D);
    const PhRect full = { 0, 0, D->w, D->h };
    if (IS("pa-trace")) {
      if (!D->has_sel) {
        need_sel();
        return;
      } {
        Path *q = path_trace(D);
        if (!q) {
          toast("パスにできる形がありません");
          return;
        }
        path_drop(&D->work);
        D->work = q;
        sel_none(D);
        if (!pen_tool()) set_tool(T_PSEL);
        commit("選択範囲からパスを作る");
        if (l && l->kind == L_SHAPE) toast("シェイプ以外のレイヤーを選ぶと、作ったパスが見えます");
      }
      return;
    }
    if (!*pp) {
      toast("先にペンでパスを描いてください");
      return;
    }
    if (IS("pa-sel")) {
      Img m = path_mask(*pp, full, 0, l && l->kind == L_SHAPE && l->sh.nonzero);
      sel_combine(D, &m, cur_how(g_mods));
      commit("パスを選択範囲に");
      if (!D->has_sel) toast("選択できる広さがありません");
    }
    else if (IS("pa-del")) {
      path_drop(pp);
      pen_reset();
      path_changed();
      commit("パスを削除");
    }
    else {
      Path *q = *pp;
      Layer *t = l;
      q->ref++;
      if (l && l->kind == L_SHAPE) t = layer_add(D, L_PIXEL, IS("pa-fill") ? "塗り" : "線");
      if (t && paintable()) {
        if (IS("pa-fill")) {
          Img m = path_mask(q, full, 0, 0);
          fill_mask(D, &m, g_fg, 1, BM_NORMAL);
          img_free(&m);
          commit("パスを塗る");
        }
        else {
          path_brush(D, q, PT_BRUSH, &g_br[T_BRUSH], g_fg);
          commit("ブラシでなぞる");
        }
      }
      path_drop(&q);
    }
  }
  else if (PRE("le-")) {
    i = atoi(c + 3);
    if (i < D->n) {
      D->l[i].vis ^= 1;
      doc_dirty_all(D);
      commit(D->l[i].vis ? "レイヤーを表示" : "レイヤーを隠す");
    }
  }
  else if (PRE("lo-")) {
    i = atoi(c + 3);
    if (i < D->n) {
      D->l[i].open ^= 1;
      D->cur = i;
      D->on_mask = 0;
      ui(UI_LAYERS);
    }
  }
  else if (PRE("lt-") || PRE("ln-") || PRE("lm-")) {
    i = atoi(c + 3);
    if (i >= D->n) return;
    if ((g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) && !PRE("ln-")) {
      sel_alpha(D, &D->l[i], c[1] == 'm', cur_how(g_mods & ~LUNA_MOD_CONTROL));
      commit("選択範囲を読み込む");
      return;
    }
    if (D->cur != i || D->on_mask != (c[1] == 'm')) {
      rec("do-lay:%d,%s", c[1] == 'm', D->l[i].name);
      rec_label("レイヤーを選ぶ");
      pen_reset();
    }
    D->cur = i;
    if (D->l[i].kind == L_SHAPE) g_opt[O_STROKE] = D->l[i].sh.width;
    if (g_tool >= T_PEN && g_tool <= T_SHAPE) g_ui |= UI_OPTS;
    D->on_mask = c[1] == 'm';
    if (D->on_mask && (g_mods & LUNA_MOD_SHIFT)) {
      D->l[i].mask_on ^= 1;
      layer_touch(D, &D->l[i]);
      doc_dirty_all(D);
      commit("マスクの使用");
    }
    ui(UI_LAYERS | UI_STAT);
    if (dbl && PRE("ln-")) dlg_show(DL_NAME);
    else if (dbl && PRE("lt-") && D->l[i].kind == L_ADJ) {
      g_ptab = 'a';
      ui(UI_LAYERS);
    }
    else if (dbl && PRE("lt-") && D->l[i].kind == L_SMART) smart_edit(&D->l[i]);
    else if (dbl && PRE("lt-") && D->l[i].kind == L_SHAPE) set_tool(T_PSEL);
    else if (dbl && PRE("lt-") && D->l[i].kind == L_TEXT) {
      PhRect r = img_rect(&D->l[i].px);
      set_tool(T_TEXT);
      text_begin((float)(r.x + r.w), (float)(r.y + r.h / 2));
    }
  }
  else if (PRE("lf-")) {
    i = atoi(c + 3);
    if (i < D->n) {
      D->cur = i;
      run("c-fx");
    }
  }
  else if (IS("c-fx")) {
    if (!l || !HAS_PX(l)) toast("画素か文字のレイヤーを選んでください");
    else fx_dialog();
  }
  else if (IS("c-newlayer")) {
    char t[64];
    for (i = 0; i < D->n; i++) n += D->l[i].kind == L_PIXEL;
    snprintf(t, sizeof t, "レイヤー %d", n);
    layer_add(D, L_PIXEL, t);
    commit("新規レイヤー");
  }
  else if (PRE("na-")) {
    i = atoi(c + 3);
    if (i < OP_ADJ_COUNT && adj_can_layer(i)) {
      l = layer_add(D, L_ADJ, op_info[i].label);
      adj_init(&l->adj, i);
      if (i == OP_GRADMAP) {
        l->adj.c0 = g_fg;
        l->adj.c1 = g_bg;
      }
      if (D->has_sel) {
        layer_mask_add(D, l, 0);
        D->on_mask = 0;
      }
      g_ptab = 'a';
      g_adj_id = 0;
      commit(op_info[i].label);
    }
  }
  else if (IS("c-dup")) {
    if (D->has_sel && l && l->kind == L_PIXEL) {
      Img m = copy_pixels(D, 0);
      if (m.w) {
        paste_pixels(D, &m, "選択範囲のコピー");
        sel_none(D);
        commit("選択範囲を複製");
      }
      else toast("選択範囲に画素がありません");
      img_free(&m);
    }
    else if (l) {
      layer_dup(D, D->cur);
      commit("レイヤーを複製");
    }
  }
  else if (IS("c-del")) {
    if (D->on_mask && l && l->has_mask) run("c-maskdel");
    else if (l && layer_first(D, D->cur) + (D->n - D->cur - 1) > 0) {
      layer_del(D, D->cur);
      commit("レイヤーを削除");
    }
    else toast("最後のレイヤーは削除できません");
  }
  else if (IS("c-rename")) {
    if (l) dlg_show(DL_NAME);
  }
  else if (IS("c-group")) {
    layer_group(D);
    commit("グループ化");
  }
  else if (IS("c-ungroup")) {
    if (l && l->kind == L_GROUP) {
      layer_ungroup(D);
      commit("グループ解除");
    }
  }
  else if (IS("c-clip")) {
    if (l) {
      l->clip ^= 1;
      doc_dirty_all(D);
      commit("クリッピング");
    }
  }
  else if (IS("c-mask")) {
    if (l && !l->has_mask) {
      layer_mask_add(D, l, !!(g_mods & LUNA_MOD_ALT));
      if (D->has_sel) sel_none(D);
      commit("マスクを追加");
    }
    else if (l) toast("マスクはもうあります");
  }
  else if (IS("c-maskon")) {
    if (l && l->has_mask) {
      l->mask_on ^= 1;
      layer_touch(D, l);
      doc_dirty_all(D);
      commit("マスクの使用");
    }
  }
  else if (IS("c-maskapply") || IS("c-maskdel")) {
    if (l && l->has_mask) {
      layer_mask_drop(D, l, IS("c-maskapply"));
      commit(IS("c-maskapply") ? "マスクを適用" : "マスクを削除");
    }
    else toast("マスクがありません");
  }
  else if (IS("c-up") || IS("c-down")) {
    if (l && layer_shift(D, D->cur, IS("c-up") ? 1 : -1)) commit("レイヤーの順序");
  }
  else if (IS("c-raster")) {
    if (l && HAS_PX(l)) {
      layer_raster(D, l);
      commit("ラスタライズ");
    }
  }
  else if (IS("c-merge")) {
    if (layer_merge(D)) commit("レイヤーを結合");
    else toast("すぐ下に表示中の画素レイヤーが必要です");
  }
  else if (IS("c-stamp")) {
    doc_stamp(D);
    commit("表示レイヤーを複製して結合");
  }
  else if (IS("c-flatten")) {
    doc_flatten(D);
    commit("画像を統合");
  }
  else if (IS("c-lock1") || IS("c-lock2")) {
    if (l) {
      n = IS("c-lock1") ? 1 : 2;
      l->lock = l->lock == n ? 0 : n;
      commit("ロック");
      toast(l->lock == 1 ? "透明な部分を保護します" : l->lock ? "レイヤーをロックしました" : "ロックを解除しました");
    }
  }
  else if (PRE("mode:")) {
    if (l) {
      l->mode = CLAMP(atoi(c + 5), 0, BM_COUNT - 1);
      layer_damage(D, l);
      doc_dirty_all(D);
      commit("描画モード");
    }
  }
  else if (PRE("op:")) op_start(CLAMP(atoi(c + 3), 0, OP_COUNT - 1));
  else if (IS("c-lastop")) {
    if (!g_has_last) toast("まだフィルターを使っていません");
    else if (paintable()) {
      layer_op(D, l, &g_last);
      rec_adj("do-op", &g_last);
      commit(op_info[g_last.op].label);
    }
  }
  else if (PRE("c-auto")) {
    if (l && l->kind == L_PIXEL) {
      doc_auto(D, l, c[6] - '0');
      commit("自動補正");
    }
    else toast("画素のあるレイヤーを選んでください");
  }
  else if (IS("c-desat")) {
    if (paintable()) {
      Adj a;
      adj_init(&a, OP_HUESAT);
      a.p[1] = -100;
      layer_op(D, l, &a);
      commit("彩度を下げる");
    }
  }
  else if (IS("c-size")) dlg_show(DL_SIZE);
  else if (IS("c-canvas")) dlg_show(DL_CANVAS);
  else if (IS("c-cropsel")) {
    if (D->has_sel) {
      doc_crop(D, D->selb);
      D->fit = 1;
      commit("切り抜き");
    }
    else need_sel();
  }
  else if (IS("c-trim")) {
    if (doc_trim(D)) {
      D->fit = 1;
      commit("余白を切り詰める");
    }
    else toast("切り詰める余白はありません");
  }
  else if (PRE("rot:")) {
    doc_rotate(D, atoi(c + 4));
    D->fit = 1;
    commit("カンバスを回転");
  }
  else if (PRE("flip:")) {
    doc_flip(D, atoi(c + 5));
    commit("カンバスを反転");
  }
  else if (IS("c-angle")) num_dialog("角度を指定して回転", "角度 (度、時計回り)", 0, "angle");
  else if (PRE("angle:")) {
    float a = (float)fmod(atof(c + 6), 360);
    if (a) {
      doc_straighten(D, a);
      D->fit = 1;
      commit("カンバスを回転");
    }
  }
  else if (IS("c-lfh") || IS("c-lfv")) {
    if (l && HAS_PX(l) && l->px.w) {
      layer_flip(D, l, IS("c-lfv"));
      commit("レイヤーを反転");
    }
  }
  else if (IS("c-xform")) {
    if (xform_begin(D, &X)) ui(UI_OPTS);
    else toast("変形できる画素がありません");
  }
  else if (IS("c-all")) {
    sel_all(D);
    commit("すべてを選択");
  }
  else if (IS("c-none")) {
    if (D->has_sel) {
      sel_none(D);
      commit("選択を解除");
    }
  }
  else if (IS("c-inv")) {
    sel_invert(D);
    commit("選択範囲を反転");
  }
  else if (IS("c-colorrange")) {
    sel_color(D, g_fg, (int)g_opt[O_TOL], cur_how(0));
    commit("色の範囲");
    if (!D->has_sel) toast("描画色に近い画素はありません");
  }
  else if (IS("c-selalpha")) {
    if (l && HAS_PX(l)) {
      sel_alpha(D, l, 0, SEL_NEW);
      commit("不透明部分を選択");
    }
  }
  else if (IS("c-selmask")) {
    if (l && l->has_mask) {
      sel_alpha(D, l, 1, SEL_NEW);
      commit("マスクを選択範囲に");
    }
    else toast("マスクがありません");
  }
  else if (PRE("selm:")) {
    static const char *const nm[] = { "境界をぼかす", "選択範囲を拡張", "選択範囲を縮小", "境界線", "滑らかに" };
    const char *v = strchr(c + 5, ':');
    i = CLAMP(atoi(c + 5), 0, 4);
    if (!D->has_sel) need_sel();
    else if (!v) {
      char t[16];
      snprintf(t, sizeof t, "selm:%d", i);
      num_dialog(nm[i], "量 (px)", 5, t);
    }
    else {
      sel_modify(D, i, CLAMP((float)atof(v + 1), 0, 500));
      commit(nm[i]);
    }
  }
  else if (IS("c-copy") || IS("c-copym") || IS("c-cut")) {
    Img m = copy_pixels(D, IS("c-copym"));
    if (!m.w) {
      img_free(&m);
      toast("コピーする画素がありません");
      return;
    }
    img_free(&g_clip);
    g_clip = m;
    g_clip_n++;
    clip_out();
    if (IS("c-cut") && paintable()) {
      clear_sel(D);
      commit("切り取り");
    }
    else toast("コピーしました");
  }
  else if (IS("c-paste")) {
    clip_in();
    if (!g_clip.w) {
      toast(sizeof(void *) > 4 ? "貼り付ける画像がありません" : "ほかのアプリの画像は Ctrl/⌘+V で貼り付けます");
      return;
    } {
      Img m = img_dup(&g_clip);
      PhRect r = rect_and(img_rect(&m), (PhRect) {
        0, 0, D->w, D->h
      });
      if (EMPTY(r)) {
        m.x = (D->w - m.w) / 2;
        m.y = (D->h - m.h) / 2;
      }
      sel_none(D);
      paste_pixels(D, &m, "貼り付け");
      img_free(&m);
      commit("貼り付け");
    }
  }
  else if (IS("c-clear")) {
    if (D->has_sel || l) {
      if (!D->has_sel) need_sel();
      else if (paintable()) {
        clear_sel(D);
        commit("消去");
      }
    }
  }
  else if (IS("c-fillfg") || IS("c-fillbg")) {
    if (paintable()) {
      fill_mask(D, NULL, IS("c-fillfg") ? g_fg : g_bg, 1, BM_NORMAL);
      commit("塗りつぶし");
    }
  }
  else if (IS("c-healfill")) {
    if (!D->has_sel) need_sel();
    else if (paintable()) {
      if (heal_fill(D)) commit("修復して塗りつぶし");
      else toast("マスクには使えません");
    }
  }
  else if (IS("c-strokesel")) num_dialog("境界線を描く", "太さ (px)、描画色を使います", 4, "strokesel");
  else if (PRE("strokesel:")) {
    if (paintable()) {
      stroke_sel(D, g_fg, CLAMP((float)atof(c + 10), 1, 500), 1);
      commit("境界線を描く");
    }
  }
}

/* ── the frame ─────────────────────────────────────────────────────── */
static void stat_ui(void) {
  static char was[2][200];
  char t[2][200];
  Layer *l = doc_cur(D);
  int in = inside(g_view, g_hx, g_hy);
  snprintf(t[1], 200, "%.4g%%", D->zoom * 100);
  if (in) snprintf(t[0], 200, "%d × %d px　%s　X %d  Y %d　　%s%s", D->w, D->h, color_modes[D->deep], (int)floorf(cx_(g_hx)), (int)floorf(cy_(g_hy)), l ? l->name : "", D->on_mask ? " (マスク)" : "");
  else snprintf(t[0], 200, "%d × %d px　%s　%s%s", D->w, D->h, color_modes[D->deep], l ? l->name : "", D->on_mask ? " (マスク)" : "");
  if (strcmp(t[0], was[0])) luna_set_text(g_el[E_STAT], strcpy(was[0], t[0]));
  if (strcmp(t[1], was[1])) luna_set_text(g_el[E_ZOOM], strcpy(was[1], t[1]));
}
static void ui_sync(void) {
  int w = g_ui, i;
  char id[24];
  float W = luna_window_width;
  g_ui = 0;
  if ((W < 720) != g_narrow) {
    g_narrow = W < 720;
    if (g_narrow) {
      luna_add_class(g_el[E_PANEL], "over");
      g_panel = 0;
    }
    else {
      luna_remove_class(g_el[E_PANEL], "over");
      g_panel = 1;
    }
    show(E_PANEL, g_panel);
  }
  if (w & UI_TABS) docs_html();
  if (w & UI_TOOLS) for (i = 0; i < T_COUNT; i++) {
      snprintf(id, sizeof id, "tool-%d", i);
      if (i == g_tool) luna_add_class(by_id(id), "on");
      else luna_remove_class(by_id(id), "on");
    }
  if (w & UI_OPTS) opts_html();
  if (w & UI_LAYERS && M.kind != M_SLIDER && M.kind != M_CURVE) panel_html();
  if (w & UI_COLOR) color_ui();
  if (w & UI_STAT) stat_ui();
}
static void script(void);
static void hex_poll(void) {
  static char last[12];
  int e = by_id("hex");
  const char *v;
  unsigned c;
  if (e < 0 || luna_focused_element() != e) {
    last[0] = 0;
    return;
  }
  v = luna_get_value(e);
  if (!v) return;
  if (*v == '#') v++;
  if (*last && !strcmp(last, v)) return;
  if (*last && strlen(v) == 6 && sscanf(v, "%6x", &c) == 1) set_fg(c);
  snprintf(last, sizeof last, "%s", v);
}
static void size_poll(void) {
  static char a[24], b[24];
  const char *x, *y;
  char t[24];
  if (g_dlg != DL_SIZE) {
    a[0] = b[0] = 0;
    return;
  }
  x = val("d-a");
  y = val("d-b");
  if (*a && !g_seg[1]) {
    if (strcmp(a, x) && atoi(x) > 0) {
      snprintf(t, sizeof t, "%d", MAX((int)((double)atoi(x) * D->h / D->w + .5), 1));
      luna_set_value(by_id("d-b"), t);
    }
    else if (strcmp(b, y) && atoi(y) > 0) {
      snprintf(t, sizeof t, "%d", MAX((int)((double)atoi(y) * D->w / D->h + .5), 1));
      luna_set_value(by_id("d-a"), t);
    }
  }
  snprintf(a, sizeof a, "%.20s", val("d-a"));
  snprintf(b, sizeof b, "%.20s", val("d-b"));
  if (!*a) strcpy(a, " ");
}
static void on_frame(double dt, void *ud) {
  static double ant;
  static char pre[256];
  int i, n = g_ncmd;
  (void)dt;
  (void)ud;
  g_now = luna_platform_time();
  if (*g_shot) script();
  for (i = 0; i < n; i++) {
    char c[1100];
    strcpy(c, g_cmds[i]);
    run(c);
  }
  if (n) {
    memmove(g_cmds, g_cmds + n, sizeof g_cmds[0] * (size_t)(g_ncmd - n));
    g_ncmd -= n;
  }
  rec_frame();
  sl_poll();
  hex_poll();
  size_poll();
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  if (TE.on) {
    const char *p = luna_ime_preedit();
    if (!p) p = "";
    if (strcmp(p, pre)) {
      snprintf(pre, sizeof pre, "%s", p);
      text_refresh();
    }
  }
  if (g_dirty_op == 1 && g_dlg == DL_OP) {
    g_dirty_op = 0;
    doc_revert(D);
    layer_op(D, doc_cur(D), &g_adj);
    redraw();
  }
  else if (g_dirty_op == 2 && g_dlg == DL_FX && M.kind != M_SLIDER) {
    g_dirty_op = 0;
    fx_dialog();
  }
  else if (g_dirty_op == 4) {
    g_dirty_op = 0;
    if (X.on) xform_apply(D, &X, 0);
    redraw();
  }
  if ((D->has_sel && !g_hide_ants) || TE.on || g_toast_end) if (g_now - ant > .12) {
      ant = g_now;
      redraw();
    }
  if (g_ui) redraw();
}
static void ring(float x, float y, float r) {
  int i, n = CLAMP((int)(r * 2), 16, 96);
  float p[2] = { x + r, y };
  for (i = 1; i <= n; i++) {
    float a = (float)i / (float)n * 2 * PIf, q[2] = { x + cosf(a) * r, y + sinf(a) * r };
    seg(p[0], p[1], q[0], q[1], 2, 0x000000, .55f);
    seg(p[0], p[1], q[0], q[1], 1, 0xFFFFFF, .95f);
    p[0] = q[0];
    p[1] = q[1];
  }
}
static void draw_tools(void) {
  int i;
  float p[16];
  if (X.on == 1) {
    const float *q = X.q;
    for (i = 0; i < 4; i++) {
      int j = (i + 1) % 4;
      seg2(vx(q[i * 2]), vy(q[i * 2 + 1]), vx(q[j * 2]), vy(q[j * 2 + 1]));
    }
    for (i = 0; i < 4; i++) {
      int j = (i + 1) % 4;
      knob(vx(q[i * 2]), vy(q[i * 2 + 1]));
      knob(vx((q[i * 2] + q[j * 2]) / 2), vy((q[i * 2 + 1] + q[j * 2 + 1]) / 2));
    }
    return;
  }
  if (CR.on) {
    float a = vx(CR.r[0]), b = vy(CR.r[1]), c = vx(CR.r[2]), d = vy(CR.r[3]), g = g_px;
    const Box *v = &g_view;
    rect(v->x * g, v->y * g, v->w * g, (b - v->y) * g, 0, .55f);
    rect(v->x * g, d * g, v->w * g, (v->y + v->h - d) * g, 0, .55f);
    rect(v->x * g, b * g, (a - v->x) * g, (d - b) * g, 0, .55f);
    rect(c * g, b * g, (v->x + v->w - c) * g, (d - b) * g, 0, .55f);
    for (i = 1; i < 3; i++) {
      seg(a + (c - a) * (float)i / 3, b, a + (c - a) * (float)i / 3, d, 1, 0xFFFFFF, .35f);
      seg(a, b + (d - b) * (float)i / 3, c, b + (d - b) * (float)i / 3, 1, 0xFFFFFF, .35f);
    }
    seg2(a, b, c, b);
    seg2(c, b, c, d);
    seg2(c, d, a, d);
    seg2(a, d, a, b);
    knob(a, b);
    knob(c, b);
    knob(c, d);
    knob(a, d);
    knob((a + c) / 2, b);
    knob((a + c) / 2, d);
    knob(a, (b + d) / 2);
    knob(c, (b + d) / 2);
    return;
  }
  if (M.kind == M_SEL && M.moved) {
    float a = vx(M.cx0), b = vy(M.cy0), c = vx(M.cx), d = vy(M.cy);
    if (g_tool == T_ELL) {
      float e[128];
      for (i = 0; i < 64; i++) {
        float t = (float)i / 64 * 2 * PIf;
        e[i * 2] = (a + c) / 2 + cosf(t) * (c - a) / 2;
        e[i * 2 + 1] = (b + d) / 2 + sinf(t) * (d - b) / 2;
      }
      dashed(e, 64, 1);
    }
    else {
      p[0] = a;
      p[1] = b;
      p[2] = c;
      p[3] = b;
      p[4] = c;
      p[5] = d;
      p[6] = a;
      p[7] = d;
      dashed(p, 4, 1);
    }
  }
  if (g_npoly) {
    static float e[8200];
    int n = MIN(g_npoly, 4000);
    for (i = 0; i < n; i++) {
      e[i * 2] = vx(g_poly[i * 2]);
      e[i * 2 + 1] = vy(g_poly[i * 2 + 1]);
    }
    if (g_tool == T_POLY) {
      e[n * 2] = (float)g_hx;
      e[n * 2 + 1] = (float)g_hy;
      n++;
    }
    dashed(e, n, 0);
    if (g_tool == T_POLY) knob(e[0], e[1]);
  }
  if (M.kind == M_GRAD) {
    seg2(vx(M.cx0), vy(M.cy0), vx(M.cx), vy(M.cy));
    knob(vx(M.cx0), vy(M.cy0));
    knob(vx(M.cx), vy(M.cy));
  }
  if (M.kind == M_SHAPE && M.moved) {
    Path *s = path_shape(g_shape, M.cx0, M.cy0, M.cx, M.cy, g_opt[O_LINE], g_opt[O_RADIUS], (int)g_opt[O_SIDES]);
    path_draw(s);
    path_drop(&s);
  }
  if (pen_tool()) pen_draw();
  if (TE.on) {
    Layer *l = text_layer();
    if (l) {
      const char *pr = luna_ime_preedit();
      float x, y0, y1;
      PhRect r = img_rect(&l->px);
      text_caret(&l->text, TE.caret + (pr ? (int)strlen(pr) : 0), &x, &y0, &y1);
      if (r.w) {
        p[0] = p[6] = vx((float)r.x) - 4;
        p[1] = p[3] = vy((float)r.y) - 4;
        p[2] = p[4] = vx((float)(r.x + r.w)) + 4;
        p[5] = p[7] = vy((float)(r.y + r.h)) + 4;
        dashed(p, 4, 1);
      }
      if (fmod(g_now - g_tick, 1.06) < .6) {
        seg(vx(x), vy(y0), vx(x), vy(y1), 3, 0xFFFFFF, .8f);
        seg(vx(x), vy(y0), vx(x), vy(y1), 1.4f, 0x000000, 1);
      }
      {
        static Box at;
        Box b = { vx(x), vy(y0), 1, vy(y1) - vy(y0) };
        if (memcmp(&at, &b, sizeof b) || g_frames % 60 == 0) {
          at = b;
          luna_text_input(1, b.x, b.y, b.w, b.h);
        }
      }
    }
  }
  if (is_brush(g_tool) && !g_space && !over_ui(g_hx, g_hy) && inside(g_view, g_hx, g_hy) && !g_touched) {
    float r = g_br[g_tool].size / 2 * D->zoom / g_px;
    if (r > 1.5f) ring((float)g_hx, (float)g_hy, r);
    else {
      seg((float)g_hx - 6, (float)g_hy, (float)g_hx - 2, (float)g_hy, 1, 0x4C9BFF, 1);
      seg((float)g_hx + 2, (float)g_hy, (float)g_hx + 6, (float)g_hy, 1, 0x4C9BFF, 1);
    }
  }
  if ((g_tool == T_CLONE || g_tool == T_HEAL) && g_src_set) {
    float x = g_srcx, y = g_srcy;
    if (M.kind == M_STROKE) {
      x = cx_(g_hx) + (float)g_dx;
      y = cy_(g_hy) + (float)g_dy;
    }
    seg2(vx(x) - 8, vy(y), vx(x) + 8, vy(y));
    seg2(vx(x), vy(y) - 8, vx(x), vy(y) + 8);
  }
}
static void on_render(int fw, int fh, void *ud) {
  static Box last;
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw;
  g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  luna_invalidate_gl_state();
  if (g_ui) ui_sync();
  g_view = el_box(g_el[E_VIEW]);
  if (g_narrow != (luna_window_width < 720)) g_ui |= UI_STAT;
  if (memcmp(&last, &g_view, sizeof last)) {
    last = g_view;
    if (D->fit && g_view.w > 40) fit_view();
  }
  else if (D->fit && g_view.w > 40) {
    float z = D->zoom;
    fit_view();
    if (z == D->zoom) g_ui &= ~UI_STAT;
  }
  luna_p_glDisable(GL_SCISSOR_TEST);
  upload(doc_update(D));
  upload_sel();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glClearColor(.118f, .125f, .145f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  g_nv = 0;
  g_bound = g_white;
  if (g_view.w > 20 && g_view.h > 20) {
    clip(g_view);
    draw_canvas();
    if (!g_hide_ants && X.on != 2 && !(X.on && D->has_sel)) draw_ants(M.kind == M_SELMOVE ? (float)M.ix : 0, M.kind == M_SELMOVE ? (float)M.iy : 0);
    draw_tools();
  }
  flush();
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  if (M.kind == M_ROW && M.moved) {
    int r = row_at(M.x, M.y);
    char id[24];
    if (r >= 0) {
      Box b;
      float y;
      snprintf(id, sizeof id, "row-%d", r);
      b = el_box(by_id(id));
      y = M.y < b.y + b.h / 2 ? b.y : b.y + b.h;
      luna_p_glDisable(GL_SCISSOR_TEST);
      rect(b.x * g_px, (y - 1.5f) * g_px, b.w * g_px, 3 * g_px, ACCENT, 1);
      flush();
      luna_invalidate_gl_state();
    }
  }
  g_frames++;
  if (g_frames < 6 || g_ui) redraw();
  if (*g_shot && g_script_end && g_frames == g_script_end + 20) luna_request_screenshot(g_shot);
  luna_flush_pending_screenshot();
  if (*g_shot && g_script_end && g_frames > g_script_end + 24) exit(0);
}
static int on_close(void *ud) {
  int i;
  (void)ud;
  if (g_quit) return 1;
  for (i = 0; i < g_nd; i++) if (doc_changed(g_docs[i])) {
      post("c-quit");
      return 0;
    }
  return 1;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  int i;
  (void)ud;
  for (i = 0; i < n; i++) {
    snprintf(c, sizeof c, "open:%s", p[i]);
    post(c);
  }
}
static void on_focus(int f, void *ud) {
  (void)ud;
  g_focus = f;
  if (!f && MOBILE) rec_all();
  g_mods = g_space = 0;
  redraw();
}
static unsigned char *res(const char *p, size_t *n) {
  return g_luna_platform.read_resource ? g_luna_platform.read_resource(p, n) : NULL;
}
static unsigned char *role_font(int r, size_t *n) {
  return g_luna_platform.load_font ? g_luna_platform.load_font(r, n) : NULL;
}
static const char *tool_svg(int t);
static void on_init(void *ud) {
  int i;
  (void)ud;
  font_resource = res;
  font_role = role_font;
  luna_register_js_handler("cmd", on_cmd);
  luna_wire_onclick_handlers();
  for (i = 0; i < E_COUNT; i++) {
    g_el[i] = by_id(el_id[i]);
    luna_dom_track(&g_el[i]);
  }
  for (i = 0; i < T_COUNT; i++) if (!tools[i].icon) {
      char t[16];
      snprintf(t, sizeof t, "si-%d", i);
      luna_set_background_image(by_id(t), tool_svg(i));
    }
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(360, 420, LUNA_DONT_CARE, LUNA_DONT_CARE);
#ifdef __EMSCRIPTEN__
  web_setup();
#endif
  {
    const char *s = getenv("PH_REC");  /* seconds between automatic copies, for tests */
    if (s) g_rec.every = atof(s);
    else if (*g_shot) g_rec.off = 1;
  }
  acts_load();
  if (!g_rec.off) rec_start();
#ifndef __EMSCRIPTEN__
  atexit(rec_end);
#endif
  if (*g_arg) open_file(g_arg);
}
/* PH_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,mods]] click or drag on the canvas, in its pixels | @x,y[,x2,y2] the same in the window | =id,text | +key,value a slider */
static void script(void) {
  static const char *s;
  char t[600];
  int n;
  if (!s) s = g_script;
  if (g_frames < 8 || g_frames % 4) return;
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
    while ((c = u8_get(&q))) if (luna_focused_element() >= 0) luna_char((unsigned)c);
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
      *q = 0;
      luna_set_value(by_id(t + 1), q + 1);
    }
  }
  else if (*t == '+') {
    char *q = strchr(t, ',');
    Sl *k;
    if (q) {
      *q = 0;
      if ((k = sl_find(t + 1))) sl_set(k, (float)atof(q + 1), 1, 1);
    }
  }
  else if (*t == '%' || *t == '@') {
    float a[5] = { 0, 0, -1e9f, 0, 0 };
    int i, m;
    sscanf(t + 1, "%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4]);
    m = (int)a[4];
    if (*t == '%') {
      a[0] = vx(a[0]);
      a[1] = vy(a[1]);
      if (a[2] > -1e8f) {
        a[2] = vx(a[2]);
        a[3] = vy(a[3]);
      }
    }
    g_hx = a[0];
    g_hy = a[1];
    if (*t == '@' && a[2] < -1e8f) {
      if (!on_button(0, LUNA_PRESS, m, a[0], a[1], NULL)) {
        luna_mouse_move(a[0], a[1]);
        luna_mouse_button(0, LUNA_PRESS, m, a[0], a[1]);
        luna_mouse_button(0, LUNA_RELEASE, m, a[0], a[1]);
      }
      on_button(0, LUNA_RELEASE, m, a[0], a[1], NULL);
      return;
    }
    on_button(0, LUNA_PRESS, m, a[0], a[1], NULL);
    if (a[2] > -1e8f) for (i = 1; i <= 8; i++) {
        g_mods = m;
        on_move(a[0] + (a[2] - a[0]) * (float)i / 8, a[1] + (a[3] - a[1]) * (float)i / 8, NULL);
      }
    on_button(0, LUNA_RELEASE, m, g_hx, g_hy, NULL);
    g_mods = 0;
  }
  else if (!strcmp(t, "wait")) {} else post(t);
}

static const char css[] =
  ":root{--fg:#d9dce3;--line:#3a3e48;--dim:#8d94a3;--p:#2a2d34;--p2:#23262c;--hover:#3b404b;--on:#2f5f9e;--accent:#4c9bff}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:12px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}.ic{font-size:13px}.sm{font-size:9px}.dim{opacity:.4}"
  "#top{height:32px;flex-shrink:0;background:var(--p2);display:flex;align-items:center;padding:0 6px;gap:1px}#tabs{flex:1;min-width:0;height:32px;display:flex;align-items:center;gap:1px;overflow-x:auto;overflow-y:hidden}"
  ".tab{height:26px;padding:0 10px;border-radius:5px;display:flex;align-items:center;cursor:pointer;flex-shrink:0;white-space:nowrap;font-size:13px}.tab:hover,.tb:hover{background:var(--hover)}.tb{width:30px;height:26px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}.logo{color:var(--accent);font-weight:700;font-size:14px;padding:0 8px 0 4px;flex-shrink:0}"
  "#opts{height:44px;flex-shrink:0;background:var(--p);border-top:1px solid #1a1c20;border-bottom:1px solid #1a1c20;display:flex;align-items:center;padding:0 10px;gap:8px;overflow-x:auto;overflow-y:hidden}.on1{font-size:13px;font-weight:700;flex-shrink:0;white-space:nowrap;padding-right:4px}.hint{color:var(--dim);white-space:nowrap;flex-shrink:0}.hint2{color:var(--dim);font-size:11px}"
  "#docs{height:28px;flex-shrink:0;background:var(--p2);display:flex;align-items:flex-end;padding:0 6px;gap:3px;overflow-x:auto;overflow-y:hidden}.dt0{height:25px;display:flex;align-items:center;background:#2a2d34;border-radius:5px 5px 0 0;flex-shrink:0;color:var(--dim)}.dt0.on{background:#3a3f4a;color:#fff}.dn{height:25px;display:flex;align-items:center;padding:0 4px 0 11px;cursor:pointer;white-space:nowrap}.dx{width:22px;height:25px;display:flex;align-items:center;justify-content:center;cursor:pointer}.dx:hover{color:#ff8080}"
  "#mid{flex:1;min-height:0;display:flex}#tools{width:74px;flex-shrink:0;background:var(--p);padding:5px;overflow-y:auto;overflow-x:hidden;display:flex;flex-direction:column;gap:2px}.trow{display:flex;gap:2px;flex-shrink:0}.t{width:31px;height:30px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0;position:relative}.t:hover{background:var(--hover)}.t.on{background:var(--on);color:#fff}.t .ic{font-size:14px}.si{width:18px;height:18px;background-size:100% 100%}"
  "#view{flex:1;min-width:0;cursor:crosshair}#panel{width:270px;flex-shrink:0;background:var(--p);display:flex;flex-direction:column;border-left:1px solid #1a1c20}#panel.over{position:absolute;right:0;top:104px;bottom:26px;z-index:20;box-shadow:0 0 30px rgba(0,0,0,.6)}"
  "#color{padding:9px;display:flex;flex-direction:column;gap:7px;border-bottom:1px solid #1a1c20;flex-shrink:0}#svbox{height:112px;background-image:url('ph:sv');background-size:100% 100%;border-radius:4px;cursor:crosshair}#huebar{height:12px;background-image:url('ph:hue');background-size:100% 100%;border-radius:3px;cursor:crosshair}.crow{display:flex;gap:7px;align-items:center}.sw{width:30px;height:24px;border-radius:4px;border:2px solid #14161a;outline:1px solid #6a7080;cursor:pointer}#hex{width:74px}"
  "#pbody{flex:1;min-height:0;display:flex;flex-direction:column}.ptabs{display:flex;height:30px;flex-shrink:0;background:var(--p2)}.pt{flex:1;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--dim)}.pt.on{background:var(--p);color:#fff;font-weight:700}.pr{display:flex;gap:4px;padding:8px 9px 2px 9px;align-items:center;flex-shrink:0}.psc{flex:1;min-height:0;overflow-y:auto;padding:9px;display:flex;flex-direction:column;gap:8px}.ph{font-weight:700;font-size:13px;flex-shrink:0}"
  "#rows{flex:1;min-height:0;overflow-y:auto;border-top:1px solid #1a1c20;margin-top:6px}.lr{height:42px;display:flex;align-items:center;gap:5px;padding-right:6px;border-bottom:1px solid #23262c;cursor:pointer}.lr:hover{background:#31353e}.lr.on{background:#3d4a60}.ey{width:28px;height:42px;display:flex;align-items:center;justify-content:center;flex-shrink:0}.th{width:44px;height:34px;flex-shrink:0;background-size:100% 100%;border:1px solid #111}.ti{width:34px;height:34px;flex-shrink:0;display:flex;align-items:center;justify-content:center;background:#1f2228;border:1px solid #111}.th.cur,.ti.cur{border:2px solid var(--accent)}.gi{height:42px;display:flex;align-items:center;gap:6px;padding:0 4px;flex-shrink:0}.nm{flex:1;min-width:0;height:42px;line-height:42px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}.fx{font-style:italic;color:var(--accent);padding:0 3px;flex-shrink:0}"
  ".pb{height:36px;flex-shrink:0;border-top:1px solid #1a1c20;display:flex;align-items:center;justify-content:space-around;padding:0 4px}.b{min-width:28px;height:27px;border-radius:5px;display:flex;align-items:center;justify-content:center;gap:6px;padding:0 7px;cursor:pointer;flex-shrink:0;white-space:nowrap}.b:hover{background:var(--hover)}.b.on{background:var(--on);color:#fff}"
  ".ag{display:flex;flex-wrap:wrap;gap:5px}.ab{width:78px;height:54px;border-radius:6px;background:#32363f;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:5px;cursor:pointer;padding:0 2px}.ab:hover{background:var(--hover)}.ab .ic{font-size:15px;color:var(--accent)}.al{font-size:9px;white-space:nowrap;overflow:hidden;max-width:74px}.hi{height:26px;line-height:26px;padding:0 8px;border-radius:4px;cursor:pointer;flex-shrink:0}.hi:hover{background:var(--hover)}.hi.on{background:var(--on);color:#fff}.psc:has(.hi){gap:1px}.st{height:21px;line-height:21px;padding:0 8px 0 22px;color:var(--dim);font-size:11px;flex-shrink:0;white-space:nowrap;overflow:hidden}"
  ".dd{height:26px;border:1px solid var(--line);border-radius:5px;display:flex;align-items:center;justify-content:space-between;padding:0 7px;cursor:pointer;background:#1f2228;flex-shrink:0}.dd:hover{border-color:var(--accent)}.dv{white-space:nowrap;overflow:hidden}"
  ".sl{flex-shrink:0;display:flex;flex-direction:column;gap:3px}.so{width:118px}.sp{width:100%}.pr+.sp{padding:4px 9px;width:auto}.sh{display:flex;justify-content:space-between;align-items:center;height:18px}.sn{color:var(--dim);white-space:nowrap;font-size:11px}.sv{width:46px;height:18px;background:transparent;border:1px solid transparent;border-radius:3px;color:var(--fg);text-align:right;font-size:11px;padding:0 3px}.sv:hover,.sv:focus{border-color:var(--line);background:#1b1d22}.tk{height:8px;background:#17191d;border-radius:4px;overflow:hidden;cursor:pointer}.tf{height:8px;background:var(--accent);border-radius:4px}"
  ".tg{height:26px;padding:0 10px;border:1px solid var(--line);border-radius:13px;display:flex;align-items:center;cursor:pointer;flex-shrink:0;white-space:nowrap;align-self:center;color:var(--dim)}.tg.on{background:var(--on);color:#fff;border-color:var(--on)}.psc .tg,#dlg .tg{align-self:flex-start}"
  "#curve{width:100%;height:172px;background-size:100% 100%;border-radius:4px;cursor:crosshair;flex-shrink:0}.cw{width:30px;height:26px;border-radius:4px;border:1px solid #111;flex-shrink:0}"
  "#bottom{height:26px;flex-shrink:0;background:var(--p2);display:flex;align-items:center;padding:0 8px;gap:4px;color:var(--dim)}#stat{flex:1;white-space:nowrap;overflow:hidden}#zoomv{width:52px;text-align:center;color:var(--fg)}#bottom .b{height:22px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#30343d;border:1px solid #4a4f5c;border-radius:8px;box-shadow:0 10px 30px rgba(0,0,0,.55);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}.mi{height:27px;display:flex;align-items:center;gap:6px;padding:0 9px;border-radius:5px;cursor:pointer;white-space:nowrap;font-size:13px}.mi:hover{background:var(--on);color:#fff}.mk{width:13px;flex-shrink:0}.ml{flex:1}.mq{color:var(--dim);font-size:11px}.sep{height:1px;background:#4a4f5c;margin:4px 6px}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(0,0,0,.45);display:flex;align-items:center;justify-content:center;z-index:60}#back.side{background:transparent;left:auto;right:0;top:78px;width:300px;height:auto;align-items:flex-start}#dlg{width:430px;max-width:96%;max-height:94%;overflow-y:auto;background:#30343d;border:1px solid #4a4f5c;border-radius:11px;box-shadow:0 16px 50px rgba(0,0,0,.6);padding:17px;display:flex;flex-direction:column;gap:11px}#back.side #dlg{width:286px;max-height:640px;padding:13px;gap:9px}"
  ".dt{font-size:15px;font-weight:700}.dm{font-size:13px;line-height:21px}.dl{color:var(--dim);line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:12px}.di{width:100%;height:30px;border:1px solid var(--line);border-radius:5px;background:#1b1d22;color:var(--fg);padding:0 8px;font-size:13px}.di:focus{border-color:var(--accent)}.segs{display:flex;gap:5px;flex-wrap:wrap;flex-shrink:0;align-items:center}.seg{height:26px;padding:0 10px;border-radius:13px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;white-space:nowrap}.seg:hover{background:var(--hover)}.seg.on{background:var(--on);color:#fff}.an{display:flex;flex-wrap:wrap;gap:4px;width:210px}.an .seg{width:66px;justify-content:center;padding:0;border-radius:4px}"
  ".dr{display:flex;gap:7px;justify-content:flex-end;padding-top:3px;flex-shrink:0}.btn{height:30px;padding:0 14px;border-radius:6px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;white-space:nowrap}.btn:hover{background:var(--hover)}.btn.pri{background:#2f73cf;border-color:#2f73cf;color:#fff}.list{height:280px;overflow-y:auto;border:1px solid var(--line);border-radius:6px;padding:3px}"
  ".fxl{display:flex;flex-direction:column;border:1px solid var(--line);border-radius:6px;overflow:hidden;flex-shrink:0}.fr0{height:28px;display:flex;align-items:center}.fr0.on{background:#3d4a60}.ck{width:32px;height:28px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--accent)}.fn{flex:1;height:28px;line-height:28px;cursor:pointer}"
  "#toast{position:absolute;left:0;bottom:44px;width:100%;height:34px;display:flex;justify-content:center;z-index:70}.tt{height:34px;padding:0 18px;border-radius:17px;background:#e9ecf2;color:#1b1d22;display:flex;align-items:center;white-space:nowrap;font-size:13px}";
#define SI(b) "data:image/svg+xml;utf8,<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"36\" height=\"36\" viewBox=\"0 0 18 18\">" b "</svg>"
static const char *tool_svg(int t) {
  switch (t) {
  case T_MARQ:
    return SI("<path d=\"M2 3h3M7 3h4M13 3h3v3M16 8v3M16 13v2h-3M11 15h-4M5 15h-3v-2M2 11v-3M2 6v-3\" fill=\"none\" stroke=\"#d9dce3\" stroke-width=\"1.6\"/>");
  case T_ELL:
    return SI("<path d=\"M6.3 2.5A7 6.5 0 0 1 11.7 2.5M14 3.9A7 6.5 0 0 1 16 8M15.8 10.7A7 6.5 0 0 1 13.4 14M11 15.2A7 6.5 0 0 1 6.4 15.2M4 13.7A7 6.5 0 0 1 2.1 10.4M2.1 7.4A7 6.5 0 0 1 4 4\" fill=\"none\" stroke=\"#d9dce3\" stroke-width=\"1.6\"/>");
  case T_LASSO:
    return SI("<path d=\"M6 12C1 11 1 4 8 3C15 2 18 7 15 10C12 13 8 12.500 5.500 11.500C3.500 10.800 3 13.500 5 14C6.500 14.400 6 16.500 4 16.500\" fill=\"none\" stroke=\"#d9dce3\" stroke-width=\"1.500\"/>");
  case T_GRAD:
    return SI("<rect x=\"2\" y=\"3.500\" width=\"14\" height=\"11\" fill=\"none\" stroke=\"#d9dce3\" stroke-width=\"1.300\"/><rect x=\"3\" y=\"4.500\" width=\"3\" height=\"9\" fill=\"#e8eaef\"/><rect x=\"6\" y=\"4.500\" width=\"3\" height=\"9\" fill=\"#a9aeb9\"/><rect x=\"9\" y=\"4.500\" width=\"3\" height=\"9\" fill=\"#6d7380\"/>");
  }
  return "";
}
static char *page(void) {
  Buf o = {0};
  int i;
  static const char *const m[][2] = { {"p-file", "ファイル"}, {"p-edit", "編集"}, {"p-image", "イメージ"}, {"p-layer", "レイヤー"}, {"p-select", "選択範囲"}, {"p-filter", "フィルター"}, {"p-view", "表示"} };
  buf_str(&o, "<!DOCTYPE html><html><head><title>" PH_NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div id=\"tabs\"><div class=\"logo\">" PH_NAME "</div>");
  for (i = 0; i < COUNT(m); i++) buf_fmt(&o, "<div class=\"tab\" id=\"%s\" onclick=\"cmd\">%s</div>", m[i][0], m[i][1]);
  buf_fmt(&o, "</div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-save\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-panel\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div><div id=\"opts\"></div><div id=\"docs\"></div><div id=\"mid\"><div id=\"tools\">", ic(0xf2ea), ic(0xf2f9), ic(0xf0c7), ic(0xf0db));
  for (i = 0; i < T_COUNT; i++) {
    if (!(i & 1)) buf_str(&o, "<div class=\"trow\">");
    buf_fmt(&o, "<div class=\"t\" id=\"tool-%d\" title=\"%s%s%c%s\" onclick=\"cmd\">", i, tools[i].name, tools[i].key ? " (" : "", tools[i].key ? tools[i].key : ' ', tools[i].key ? ")" : "");
    if (tools[i].icon) buf_fmt(&o, "<span class=\"ic\">%s</span>", ic(tools[i].icon));
    else buf_fmt(&o, "<div class=\"si\" id=\"si-%d\"></div>", i);
    buf_str(&o, "</div>");
    if (i & 1) buf_str(&o, "</div>");
  }
  buf_fmt(&o, "</div><div id=\"view\"></div><div id=\"panel\"><div id=\"color\"><div id=\"svbox\"></div><div id=\"huebar\"></div><div class=\"crow\"><div class=\"sw\" id=\"c-fg\" onclick=\"cmd\"></div><div class=\"sw\" id=\"c-bg\" onclick=\"cmd\"></div><div class=\"b\" id=\"c-swap\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"c-defcol\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><span class=\"dl\">#</span><input class=\"di\" type=\"text\" id=\"hex\" value=\"000000\"></div></div><div id=\"pbody\"></div></div></div>", ic(0xf0ec), ic(0xf042));
  buf_fmt(&o, "<div id=\"bottom\"><div id=\"stat\"></div><div class=\"b\" id=\"c-zout\" onclick=\"cmd\"><span class=\"ic\">-</span></div><div id=\"zoomv\"></div><div class=\"b\" id=\"c-zin\" onclick=\"cmd\"><span class=\"ic\">+</span></div><div class=\"b\" id=\"c-fit\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div></div>", ic(0xf066));
  buf_str(&o, "<div id=\"menu\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  static char *h;
  LunaAppConfig c;
  if (!D) {
    tools_init();
    D = g_docs[g_nd++] = doc_new(1280, 800, 0xFFFFFF, 0);
  }
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = PH_NAME;
  c.width = 1280;
  c.height = 860;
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
#ifndef __ANDROID__
static void full_path(const char *p, char *o, size_t cap) {
#ifdef _WIN32
  wchar_t w[1024], f[1024];
  MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1024);
  if (!GetFullPathNameW(w, 1024, f, NULL) || !WideCharToMultiByte(CP_UTF8, 0, f, -1, o, (int)cap, NULL, NULL)) snprintf(o, cap, "%s", p);
#else
  char d[1024];
  if (*p == '/' || !getcwd(d, sizeof d)) snprintf(o, cap, "%s", p);
  else snprintf(o, cap, "%s/%s", d, p);
#endif
}
static void to_exe_dir(void) {                                    /* the icon font lies beside the program */
#ifdef _WIN32
  wchar_t w[1024], *q;
  if (GetModuleFileNameW(NULL, w, 1024) && (q = wcsrchr(w, L'\\'))) {
    *q = 0;
    SetCurrentDirectoryW(w);
  }
#elif defined(__linux__)
  char p[1100], *s;
  ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
  if (n > 0) {
    p[n] = 0;
    if ((s = strrchr(p, '/'))) {
      *s = 0;
      if (chdir(p)) return;
    }
  }
#endif
}
static int app_main(int argc, char **argv) {
  char err[300];
  int i;
  const char *s;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--convert") && i + 2 < argc) {
      Doc *d = doc_open(argv[i + 1], err, sizeof err);
      if (!d || !doc_save(d, argv[i + 2], 92, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*d->lost) fprintf(stderr, "そのまま残らなかった要素: %s\n", d->lost);
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (!strcmp(argv[i], "--help")) {
      puts("bphoto [画像]\nbphoto --convert 入力 出力   (bph psd psb png jpg tif bmp tga gif dng cr2 nef arw pef → bph psd png jpg tif bmp tga)\nbphoto --shot 画面.png [画像]");
      return 0;
    }
    else if (argv[i][0] != '-') full_path(argv[i], g_arg, sizeof g_arg);
  }
  if ((s = getenv("PH_UI"))) snprintf(g_script, sizeof g_script, "%s", s);
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#ifdef _WIN32
int WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) {
  int n, i;
  wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
  char **v = xalloc(sizeof *v * (size_t)(n + 1));
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  for (i = 0; i < n; i++) {
    int k = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
    v[i] = xalloc((size_t)k + 1);
    WideCharToMultiByte(CP_UTF8, 0, w[i], -1, v[i], k, NULL, NULL);
  }
  return app_main(n, v);
}
#else
int main(int argc, char **argv) {
  return app_main(argc, argv);
}
#endif
#endif
