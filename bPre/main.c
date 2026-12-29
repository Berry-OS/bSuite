/*
 * bPre
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * main.c - bPre: the application.  Ribbon, menus and dialogs are luna-ui HTML/CSS; slides, handles and the
 * caret are drawn here with OpenGL underneath them (pictures of slides come from render.c).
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
#define Rect PreRect                     /* the macOS headers have some of these names */
#define Style PreStyle
#define Cell PreCell
#define Line PreLine
#include "pre.h"
#include <math.h>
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
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#define ACCENT 0xC8501Eu
#define MARGIN 28.f

/* ── state ─────────────────────────────────────────────────────────── */
static Deck *D;
static char g_path[1024], g_arg[1024], g_shot[1024], g_script[4096];
#ifndef _WIN32
static char g_dir[1024], g_dlg_path[1024];
#endif
static float g_zoom = 1, g_sx, g_sy, g_px = 1, g_goal = -1, g_ty, g_ny, g_gx = NAN, g_gy = NAN;
static Rect g_view, g_tv, g_nv_, g_caret;
static double g_now, g_blink;
static int g_frames, g_script_end, g_quit, g_mods, g_ui = 1, g_fit = 1, g_focus = 1, g_thumbs = 1, g_notes = 1, g_side, g_sorter, g_pane, g_follow = 1, g_guides, g_snap = 1, g_asel = -1, g_narrow = -1, g_op = 1000;
static int g_tool = -1;
enum { TOOL_NONE = -1, TOOL_TEXT = -2, TOOL_PEN = -3, TOOL_MARK = -4, TOOL_ERASE = -5 };       /* >= 0: a preset shape */
static Color g_pen_c = 0xE03E2D;
static float g_pen_w = 3;
static Clip *g_clip;
static Ch *g_ctext;
static int g_nctext;
static char *g_clip_text;
static unsigned g_pres_rev;
enum { E_APP, E_VIEW, E_THUMBS, E_NOTES, E_SIDE, E_RIBBON, E_TITLE, E_STAT, E_ZOOM, E_MENU, E_BACK, E_DLG, E_FIND, E_TOAST, E_SBAR, E_SEND, E_PRES, E_COUNT };
static const char *const el_id[E_COUNT] = { "app", "view", "thumbs", "notes", "side", "ribbon", "title", "stat", "zoomv", "menu", "back", "dlg", "find", "toast", "sbar", "send", "pres" };
static int g_el[E_COUNT];

#define Box Rect
#include "../common/app.h"
static void touch(void) {
  g_ui = 1;  /* deck, selection or caret changed */
  g_blink = g_now;
  redraw();
}
static void changed(void) {
  g_follow = 1;
  g_goal = -1;
  touch();
}
static void html(int e, const char *h) {
  luna_dom_set_inner_html(g_el[e], h);
  luna_wire_onclick_handlers();
}
static void set_txt(const char *id, const char *s) {
  int e = by_id(id);
  if (e >= 0) luna_set_text(e, s);
}
static char g_cmds[16][1100];
static int g_ncmd;                                /* clicks act after luna finished with the event */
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
  g_toast_end = luna_platform_time() + 3.5;
  redraw();
}
static Slide *cur(void) {
  return slide_cur(D);
}
static Shape *one(void) {
  return D->nsel == 1 ? shape_find(cur(), D->sel[0]) : NULL;
}
static Shape *first_sel(void) {
  return D->nsel ? shape_find(cur(), D->sel[0]) : NULL;
}
static uint32_t rgb(Color c) {
  return color_rgb(&D->s.th, c);
}

/* ── drawing ───────────────────────────────────────────────────────── */
typedef struct {
  float x, y, u, v;
  unsigned char c[4];
  float m;
} Vtx;          /* m: 0 solid, 1 picture (premultiplied) */
static Vtx *g_v;
static int g_nv, g_cv, g_ures, g_utex, g_fw, g_fh;
static unsigned g_prog, g_vao, g_vbo, g_bound;
static void gl_setup(void) {
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in float m; uniform vec2 uRes; out vec2 vt; out vec4 vc; out float vm;\n"
             "void main(){ vt = t; vc = c; vm = m; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec2 vt; in vec4 vc; in float vm; uniform sampler2D uTex; out vec4 o;\n"
             "void main(){ vec4 t = texture(uTex, vt); o = vm < 0.5 ? vec4(vc.rgb * vc.a, vc.a) : t * vc.a; }\n", "bpre");
  g_ures = luna_glGetUniformLocation(g_prog, "uRes");
  g_utex = luna_glGetUniformLocation(g_prog, "uTex");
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
  luna_invalidate_gl_state();
}
static void flush(void) {
  if (!g_nv) return;
  luna_glUseProgram(g_prog);
  luna_glUniform2f(g_ures, (float)g_fw, (float)g_fh);
  glUniform1i_(g_utex, 0);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_bound);
  luna_glBindVertexArray(g_vao);
  luna_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  luna_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Vtx) * g_nv, g_v, GL_STREAM_DRAW);
  luna_p_glEnable(GL_BLEND);
  luna_p_glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  luna_p_glDrawArrays(GL_TRIANGLES, 0, g_nv);
  luna_glBindVertexArray(0);
  g_nv = 0;
}
static void clip(Rect b) {
  int x0 = CLAMP((int)floorf(b.x * g_px + .5f), 0, g_fw), y0 = CLAMP((int)floorf(b.y * g_px + .5f), 0, g_fh), x1 = CLAMP((int)floorf((b.x + b.w) * g_px + .5f), x0, g_fw), y1 = CLAMP((int)floorf((b.y + b.h) * g_px + .5f), y0, g_fh);
  flush();
  luna_p_glEnable(GL_SCISSOR_TEST);
  luna_p_glScissor(x0, g_fh - y1, x1 - x0, y1 - y0);
}
static void noclip(void) {
  flush();
  luna_p_glDisable(GL_SCISSOR_TEST);
}
static unsigned tex_new(const uint8_t *px, int w, int h) {
  unsigned t;
  flush();
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glGenTextures(1, &t);
  luna_p_glBindTexture(GL_TEXTURE_2D, t);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  luna_invalidate_gl_state();
  return t;
}
static void tex_free(unsigned t) {
  if (t) {
    flush();
    if (g_bound == t) g_bound = 0;
    luna_p_glDeleteTextures(1, &t);
    luna_invalidate_gl_state();
  }
}
static void texture(unsigned t) {
  if (g_bound != t) {
    flush();
    g_bound = t;
  }
}
static Vtx *vtx(int n) {
  if (g_nv + n > g_cv) {
    g_cv = g_cv * 2 + 6144;
    g_v = xrealloc(g_v, sizeof *g_v * (size_t)g_cv);
  }
  g_nv += n;
  return g_v + g_nv - n;
}
static void mquad(Mat m, float x, float y, float w, float h, uint32_t c, float a) {
  static const uint8_t k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  Vtx *q = vtx(6);
  int i;
  float X, Y;
  for (i = 0; i < 6; i++) {
    mat_pt(&m, x + w * k[i][0], y + h * k[i][1], &X, &Y);
    q[i] = (Vtx) {
      X, Y, 0, 0, { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, (unsigned char)(CLAMP(a, 0, 1) * 255 + .5f) }, 0
    };
  }
}
static void mtex(Mat m, unsigned t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, float a) {
  static const uint8_t k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
  Vtx *q;
  int i;
  float X, Y;
  if (!t) return;
  texture(t);
  q = vtx(6);
  for (i = 0; i < 6; i++) {
    mat_pt(&m, x + w * k[i][0], y + h * k[i][1], &X, &Y);
    q[i] = (Vtx) {
      X, Y, k[i][0] ? u1 : u0, k[i][1] ? v1 : v0, { 255, 255, 255, (unsigned char)(CLAMP(a, 0, 1) * 255 + .5f) }, 1
    };
  }
}
static void ttri(unsigned t, const float *p, const float *uv) {
  Vtx *q;
  int i;
  texture(t);
  q = vtx(3);
  for (i = 0; i < 3; i++) q[i] = (Vtx) {
    p[i * 2], p[i * 2 + 1], uv[i * 2], uv[i * 2 + 1], { 255, 255, 255, 255 }, 1
  };
}
static void rect(float x, float y, float w, float h, uint32_t c, float a) {
  float x0 = floorf(x + .5f), y0 = floorf(y + .5f), x1 = floorf(x + w + .5f), y1 = floorf(y + h + .5f);
  if (x1 <= x0) x1 = x0 + 1;
  if (y1 <= y0) y1 = y0 + 1;
  mquad(mat_id(), x0, y0, x1 - x0, y1 - y0, c, a);
}
static void frame(float x, float y, float w, float h, float t, uint32_t c, float a) {
  rect(x, y, w, t, c, a);
  rect(x, y + h - t, w, t, c, a);
  rect(x, y + t, t, h - 2 * t, c, a);
  rect(x + w - t, y + t, t, h - 2 * t, c, a);
}
static void tri(float ax, float ay, float bx, float by, float cx, float cy, uint32_t c, float a) {
  Vtx *q = vtx(3);
  float p[6] = { ax, ay, bx, by, cx, cy };
  int i;
  for (i = 0; i < 3; i++) q[i] = (Vtx) {
    p[i * 2], p[i * 2 + 1], 0, 0, { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, (unsigned char)(a * 255) }, 0
  };
}
static void seg(float x0, float y0, float x1, float y1, float w, uint32_t c, float a) {
  float l = hypotf(x1 - x0, y1 - y0);
  if (l < .01f) return;
  float dx = (x1 - x0) / l, dy = (y1 - y0) / l;
  mquad((Mat) {
    dx, dy, -dy, dx, x0, y0
  }, 0, -w / 2, l, w, c, a);
}
static void disc(float x, float y, float r, uint32_t c, float a) {
  int i, n = r > 8 ? 28 : 16;
  for (i = 0; i < n; i++) {
    float p = (float)i * 2 * PI_F / (float)n, q = (float)(i + 1) * 2 * PI_F / (float)n;
    tri(x, y, x + r * cosf(p), y + r * sinf(p), x + r * cosf(q), y + r * sinf(q), c, a);
  }
}
static float text_px(Dev *d, const char *s, float pt, float x, float y, uint32_t c, int bold) {
  int u, f = str_id("游ゴシック");
  Paint k;
  memset(&k, 0, sizeof k);
  k.type = FI_SOLID;
  k.n = 1;
  k.c[0] = c;
  k.al[0] = k.alpha = 1;
  while ((u = u8_get(&s))) {
    GRef g = font_glyph(f, bold, 0, (uint32_t)u);
    if (d && g.face && u > 32) dev_fill(d, glyph_path(&g), (Mat) {
      pt, 0, 0, pt, x, y
    }, &k);
    x += g.adv * pt;
  }
  return x;
}
/* Short texts on the canvas (slide numbers, badges): each one is a texture that is kept for a while. */
static float label_(const char *s, float x, float y, float pt, uint32_t c, int al) {        /* logical coordinates; y: the middle */
  static struct {
    char k[120];
    unsigned tex;
    int w, h, used;
  } T_[64];
  char k[120];
  int i, o = 0;
  float z = pt * g_px;
  snprintf(k, sizeof k, "%.1f %06X %.80s", z, c, s);
  for (i = 0; i < 64; i++) {
    if (T_[i].tex && !strcmp(T_[i].k, k)) break;
    if (T_[i].used < T_[o].used) o = i;
  }
  if (i == 64) {
    Dev d;
    memset(&d, 0, sizeof d);
    i = o;
    tex_free(T_[i].tex);
    d.w = (int)text_px(NULL, s, z, 0, 0, c, 0) + 4;
    d.h = (int)(z * 1.5f) + 2;
    d.m = mat_id();
    d.px = xalloc((size_t)d.w * (size_t)d.h * 4);
    text_px(&d, s, z, 2, z * 1.1f, c, 0);
    T_[i].tex = tex_new(d.px, d.w, d.h);
    T_[i].w = d.w;
    T_[i].h = d.h;
    strcpy(T_[i].k, k);
    free(d.px);
  }
  T_[i].used = g_frames;
  {
    float w = (float)T_[i].w, h = (float)T_[i].h, X = floorf(x * g_px - (al == AL_CENTER ? w / 2 : al == AL_RIGHT ? w : 0) + .5f);
    mtex(mat_id(), T_[i].tex, X, floorf(y * g_px - h / 2 + .5f), w, h, 0, 0, 1, 1, 1);
    return w / g_px;
  }
}

/* small pictures of slides */
typedef struct {
  int id, no, w, used;
  unsigned rev, tex;
} Th;
static Th *g_th;
static int g_nth, g_budget;
static unsigned thumb(int i, int w) {
  const Slide *s = D->s.s[i];
  int k, h;
  uint8_t *p;
  Th *t;
  if (w < 8) return 0;
  for (k = 0; k < g_nth && (g_th[k].id != s->id || abs(g_th[k].w - w) > 2); k++) {}
  if (k == g_nth) {
    for (k = 0; k < g_nth && g_nth > 160 && g_frames - g_th[k].used < 120; k++) {} if (g_nth <= 160 || k == g_nth) {
      g_th = xrealloc(g_th, sizeof(Th) * (size_t)(g_nth + 1));
      k = g_nth++;
      g_th[k].tex = 0;
    }
    tex_free(g_th[k].tex);
    g_th[k] = (Th) {
      s->id, -1, w, 0, 0, 0
    };
  }
  t = &g_th[k];
  t->used = g_frames;
  if (t->rev == s->rev && t->no == i && t->tex) return t->tex;
  if (g_budget <= 0) {
    redraw();
    return t->tex;
  }
  g_budget--;
  h = (int)((float)w * D->s.h / D->s.w + .5f);
  p = slide_pixels(&D->s, i, w, h, 0);
  tex_free(t->tex);
  t->tex = tex_new(p, w, h);
  free(p);
  t->rev = s->rev;
  t->no = i;
  return t->tex;
}
static void thumbs_drop(void) {
  int i;
  for (i = 0; i < g_nth; i++) tex_free(g_th[i].tex);
  g_nth = 0;
}

/* ── the slide on the screen ───────────────────────────────────────── */
static float Z(void) {
  return g_zoom * 96 / 72;  /* logical pixels per point */
}
static float slide_x(void) {
  float w = D->s.w * Z();
  return w + MARGIN * 2 <= g_view.w ? g_view.x + (g_view.w - w) / 2 : g_view.x + MARGIN - g_sx;
}
static float slide_y(void) {
  float h = D->s.h * Z();
  return h + MARGIN * 2 <= g_view.h ? g_view.y + (g_view.h - h) / 2 : g_view.y + MARGIN - g_sy;
}
static Mat view_mat(void) {
  float z = Z() * g_px;  /* slide to device pixels */
  return (Mat) {
    z, 0, 0, z, floorf(slide_x() * g_px + .5f), floorf(slide_y() * g_px + .5f)
  };
}
static void to_slide(double x, double y, float *X, float *Y) {
  *X = ((float)x - slide_x()) / Z();
  *Y = ((float)y - slide_y()) / Z();
}
static void clamp_scroll(void) {
  g_sx = CLAMP(g_sx, 0, fmaxf(D->s.w * Z() + MARGIN * 2 - g_view.w, 0));
  g_sy = CLAMP(g_sy, 0, fmaxf(D->s.h * Z() + MARGIN * 2 - g_view.h, 0));
}
static void zoom_fit(void) {
  if (g_view.w < 40 || g_view.h < 40) return;
  g_zoom = CLAMP(fminf((g_view.w - MARGIN * 1.4f) / D->s.w, (g_view.h - MARGIN * 1.4f) / D->s.h) * 72 / 96, .05f, 8);
  g_sx = g_sy = 0;
}
static void set_zoom(float z, float ax, float ay) {
  float X, Y;
  to_slide(ax, ay, &X, &Y);
  g_fit = 0;
  g_zoom = CLAMP(z, .1f, 8);
  g_sx = MARGIN + g_view.x + X * Z() - ax;
  g_sy = MARGIN + g_view.y + Y * Z() - ay;
  clamp_scroll();
  touch();
}
static void canvas_draw(void) {
  static struct {
    unsigned rev, srev;
    int w, h, cur, ed;
    Mat m;
  } was, k;
  static unsigned tex;
  static uint8_t *px;
  static size_t cap;
  Mat v = view_mat();
  Dev d;
  size_t n;
  float ox = g_view.x * g_px, oy = g_view.y * g_px;
  memset(&d, 0, sizeof d);
  d.w = (int)(g_view.w * g_px + .5f);
  d.h = (int)(g_view.h * g_px + .5f);
  d.m = v;
  d.m.e -= floorf(ox + .5f);
  d.m.f -= floorf(oy + .5f);
  if (d.w < 1 || d.h < 1) return;
  memset(&k, 0, sizeof k);
  k.rev = cur()->rev;
  k.srev = D->s.rev;
  k.w = d.w;
  k.h = d.h;
  k.cur = D->s.cur;
  k.ed = D->edit > 0 ? D->edit : 0;
  k.m = d.m;
  draw_editing = k.ed;
  if (!tex || memcmp(&k, &was, sizeof k)) {
    n = (size_t)d.w * (size_t)d.h * 4;
    if (n > cap) {
      free(px);
      px = xalloc(n);
      cap = n;
    }
    else memset(px, 0, n);
    d.px = px;
    draw_back(&d, &D->s, cur(), D->s.cur + 1);
    {
      int x0 = CLAMP((int)(d.m.e + .5f), 0, d.w), x1 = CLAMP((int)(d.m.e + D->s.w * d.m.a + .5f), x0, d.w), y0 = (int)(d.m.f + .5f), y1 = (int)(d.m.f + D->s.h * d.m.a + .5f), y;  /* the theme's ornaments end at the edge */
      for (y = 0; y < d.h; y++) {
        uint8_t *r = px + (size_t)y * (size_t)d.w * 4;
        if (y < y0 || y >= y1) memset(r, 0, (size_t)d.w * 4);
        else {
          memset(r, 0, (size_t)x0 * 4);
          memset(r + x1 * 4, 0, (size_t)(d.w - x1) * 4);
        }
      }
    }
    for (int i = 0; i < cur()->n; i++) draw_shape(&d, &D->s, cur(), &cur()->s[i], D->s.cur + 1, DR_EDIT, -1);
    if (tex && was.w == k.w && was.h == k.h) {
      flush();
      luna_p_glBindTexture(GL_TEXTURE_2D, tex);
      luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, d.w, d.h, GL_RGBA, GL_UNSIGNED_BYTE, px);
      luna_invalidate_gl_state();
    }
    else {
      tex_free(tex);
      tex = tex_new(px, d.w, d.h);
    }
    was = k;
  }
  {
    int i;
    float w = D->s.w * v.a, h = D->s.h * v.a;
    for (i = 5; i > 0; i--) rect(v.e - (float)i * g_px, v.f - (float)(i - 2) * g_px, w + 2 * (float)i * g_px, h + 2 * (float)i * g_px, 0x2A2320, .03f);
  }
  mtex(mat_id(), tex, floorf(ox + .5f), floorf(oy + .5f), (float)d.w, (float)d.h, 0, 0, 1, 1, 1);
}
/* the notes: the same text engine in a plain box below the slide */
static State notes_state(void) {
  State q = D->s;
  q.th.c[TC_DK1] = 0x2A2622;
  return q;
}
static int notes_box(TBox *t) {
  State q = notes_state();
  if (!g_notes || g_nv_.h < 10 || !D->s.n) return 0;
  memset(t, 0, sizeof *t);
  t->b = &cur()->notes;
  t->w = fmaxf(g_nv_.w * .75f - 24, 40);
  t->h = g_nv_.h * .75f;
  t->m = (Mat) {
    1, 0, 0, 1, 12, 7 - g_ny
  };
  t->lay = text_layout(&q.th, t->b, t->w, 0, D->s.cur + 1);
  return 1;
}
static Mat notes_mat(void) {
  float z = 4 / 3.f * g_px;
  return (Mat) {
    z, 0, 0, z, floorf(g_nv_.x * g_px), floorf(g_nv_.y * g_px)
  };
}
static void notes_draw(void) {
  static struct {
    unsigned rev;
    int id, w, h;
    float y;
  } was, k;
  static unsigned tex;
  TBox t;
  Dev d;
  State q;
  if (g_nv_.h < 10) return;
  rect(g_nv_.x * g_px, g_nv_.y * g_px, g_nv_.w * g_px, g_nv_.h * g_px, 0xFFFFFF, 1);
  if (!body_len(&cur()->notes) && D->edit != -1) {
    label_(_("Click to add notes"), g_nv_.x + 16, g_nv_.y + 20, 13, 0x9A938C, AL_LEFT);
    return;
  }
  memset(&k, 0, sizeof k);
  memset(&d, 0, sizeof d);
  d.w = (int)(g_nv_.w * g_px);
  d.h = (int)(g_nv_.h * g_px);
  if (d.w < 1 || d.h < 1 || !notes_box(&t)) return;
  k.rev = cur()->rev;
  k.id = cur()->id;
  k.w = d.w;
  k.h = d.h;
  k.y = g_ny;
  if (!tex || memcmp(&k, &was, sizeof k)) {
    q = notes_state();
    d.px = xalloc((size_t)d.w * (size_t)d.h * 4);
    d.m = (Mat) {
      4 / 3.f * g_px, 0, 0, 4 / 3.f * g_px, 0, 0
    };
    draw_body(&d, &q, &t, D->s.cur + 1, -1);
    tex_free(tex);
    tex = tex_new(d.px, d.w, d.h);
    free(d.px);
    was = k;
  }
  tlay_free(t.lay);
  mtex(mat_id(), tex, floorf(g_nv_.x * g_px), floorf(g_nv_.y * g_px), (float)d.w, (float)d.h, 0, 0, 1, 1, 1);
}
static int edit_box(TBox *t, Mat *v) {
  Shape *s;
  if (!edit_body(D)) return 0;
  if (D->edit == -1) {
    *v = notes_mat();
    return notes_box(t);
  }
  *v = view_mat();
  s = shape_find(cur(), D->edit);
  return s && shape_tbox(&D->s, s, D->er, D->ec, D->s.cur + 1, t);
}
static void draw_text_sel(void) {                                                /* selected text, caret, and text still being converted */
  TBox t;
  Mat v, m;
  Pos a, b;
  int i;
  const char *pre = luna_ime_preedit();
  State st = D->edit == -1 ? notes_state() : D->s;
  if (!edit_box(&t, &v)) return;
  m = mat_mul(v, t.m);
  clip(D->edit == -1 ? g_nv_ : g_view);
  if (has_tsel(D)) {
    tsel(D, &a, &b);
    for (i = 0; i < t.lay->n; i++) {
      const TLine *l = &t.lay->l[i];
      int s, e, tail;
      float *xs;
      if (l->p < a.p || l->p > b.p) continue;
      s = l->p == a.p ? MAX(a.o, l->a) : l->a;
      e = l->p == b.p ? MIN(b.o, l->b) : l->b;
      tail = l->p < b.p && l->b == t.b->p[l->p].n;
      if (s > l->b || (s >= e && !tail)) continue;
      xs = line_xs(&st.th, t.b, t.lay, l, D->s.cur + 1);
      mquad(m, l->x + xs[s - l->a], t.dy + l->y, xs[e - l->a] - xs[s - l->a] + (tail ? 5 : 0), l->h, 0x3B7DD8, .32f);
    }
  }
  { Rect r;
    float x0, y0, x1, y1;
    tbox_caret(&st, &t, D->car, D->aff, D->s.cur + 1, &r);
    if (pre && *pre && luna_focused_element() < 0) {
      Fmt f = cur_fmt(D);
      float k = hypotf(m.a, m.b) / g_px, pt = (float)f.size / 10 * t.lay->scale * k, X, Y, w;
      mat_pt(&m, r.x, r.y + r.h / 2, &X, &Y);
      w = text_px(NULL, pre, pt, 0, 0, 0, 0);
      rect(X, Y - r.h * k * g_px / 2, w * g_px, r.h * k * g_px, 0xFFF1E8, 1);
      label_(pre, X / g_px, Y / g_px, pt, 0x222222, AL_LEFT);
      rect(X, Y + r.h * k * g_px / 2 - 2 * g_px, w * g_px, 2 * g_px, ACCENT, 1);
      r.x += w / k;
    }
    else if (!has_tsel(D) && g_focus && luna_focused_element() < 0 && fmod(g_now - g_blink, 1.06) < .56) {
      float w = fmaxf(1.6f * g_px, 1) / hypotf(m.a, m.b);
      mquad(m, r.x - w / 2, r.y, w, r.h, D->edit == -1 ? 0x202020 : cur_fmt(D).color == C_NONE ? 0x202020 : rgb(cur_fmt(D).color), 1);
    }
    mat_pt(&m, r.x, r.y, &x0, &y0);
    mat_pt(&m, r.x, r.y + r.h, &x1, &y1);
    g_caret = (Rect) {
      fminf(x0, x1) / g_px, fminf(y0, y1) / g_px, fabsf(x1 - x0) / g_px + 1, fabsf(y1 - y0) / g_px + 1
    };
  }
  tlay_free(t.lay);
}

/* ── selection handles ─────────────────────────────────────────────── */
enum { H_NONE, H_ROT = 9, H_P0, H_P1, H_ADJ = 20 };                              /* 1..8: the edges and corners */
static const float hx_[9] = { 0, 0, .5f, 1, 1, 1, .5f, 0, 0 }, hy_[9] = { 0, 0, 0, 0, .5f, 1, 1, 1, .5f };
static Mat plain_mat(const Shape *s) {
  Shape q = *s;  /* without flips */
  q.fh = q.fv = 0;
  return mat_shape(&q);
}
static void line_ends(const Shape *s, float *p) {
  Mat m = mat_shape(s);
  mat_pt(&m, 0, 0, &p[0], &p[1]);
  mat_pt(&m, s->w, s->h, &p[2], &p[3]);
}
static int handle_pos(int h, float *x, float *y) {                                /* logical window coordinates; 0 = there is none */
  Shape *s = one();
  float X, Y, p[4];
  Mat m;
  Rect r;
  if (h == H_NONE || (D->nsel < 1)) return 0;
  if (s && s->kind == K_LINE) {
    if (h == H_P0 || h == H_P1) {
      line_ends(s, p);
      X = p[(h - H_P0) * 2];
      Y = p[(h - H_P0) * 2 + 1];
    }
    else if (h >= H_ADJ) {
      if (!geo_handle(s, h - H_ADJ, &X, &Y)) return 0;
      m = mat_shape(s);
      mat_pt(&m, X, Y, &X, &Y);
    }
    else return 0;
  }
  else if (s) {
    m = plain_mat(s);
    if (h <= 8) mat_pt(&m, hx_[h] * s->w, hy_[h] * s->h, &X, &Y);
    else if (h == H_ROT) {
      if (s->kind == K_TABLE) return 0;
      mat_pt(&m, s->w / 2, -24 / Z(), &X, &Y);
    }
    else if (h >= H_ADJ && s->kind == K_SHAPE && !s->path && !s->geoname) {
      if (!geo_handle(s, h - H_ADJ, &X, &Y)) return 0;
      m = mat_shape(s);
      mat_pt(&m, X, Y, &X, &Y);
    }
    else return 0;
  } else {
    if (h > 8 || !sel_box(D, &r)) return 0;
    X = r.x + r.w * hx_[h];
    Y = r.y + r.h * hy_[h];
  }
  *x = slide_x() + X * Z();
  *y = slide_y() + Y * Z();
  return 1;
}
static int handle_at(double x, double y) {
  static const int order[] = { H_ADJ, H_ADJ + 1, H_ADJ + 2, H_ADJ + 3, H_P0, H_P1, H_ROT, 1, 3, 5, 7, 2, 4, 6, 8 };
  int i, best = 0;
  float X, Y;
  double d, bd = MOBILE ? 18 : 8;
  for (i = 0; i < COUNT(order); i++) if (handle_pos(order[i], &X, &Y) && (d = hypot(x - X, y - Y)) < bd) {
      bd = d;
      best = order[i];
    }
  return best;
}
static void outline_shape(const Shape *s, uint32_t c, float w, float a) {
  Mat m = mat_mul(view_mat(), plain_mat(s));
  float p[8];
  int i;
  mat_pt(&m, 0, 0, p, p + 1);
  mat_pt(&m, s->w, 0, p + 2, p + 3);
  mat_pt(&m, s->w, s->h, p + 4, p + 5);
  mat_pt(&m, 0, s->h, p + 6, p + 7);
  for (i = 0; i < 4; i++) {
    int j = (i + 1) % 4;
    if (!s->rot) {
      float x0 = fminf(p[i * 2], p[j * 2]), y0 = fminf(p[i * 2 + 1], p[j * 2 + 1]);
      rect(x0, y0, fmaxf(fabsf(p[j * 2] - p[i * 2]), w), fmaxf(fabsf(p[j * 2 + 1] - p[i * 2 + 1]), w), c, a);
    }
    else seg(p[i * 2], p[i * 2 + 1], p[j * 2], p[j * 2 + 1], w, c, a);
  }
}
static struct {
  int kind, h, moved, op, id, sole, r, c, clicks, tcol, n, cap;
  double x, y, x0, y0;
  float dx, dy, v0;
  Rect box;
  Slide *from;
  Shape o;
  Pos a, b;
  float *pts;
} M;
enum { M_NONE, M_MOVE, M_SIZE, M_TEXT, M_BAND, M_NEW, M_DRAW, M_THUMB, M_VBAR, M_HBAR, M_TBAR, M_COL, M_ROW, M_ERASE };
static void draw_overlay(void) {
  static const int all[] = { 2, 4, 6, 8, 1, 3, 5, 7, H_ROT, H_P0, H_P1, H_ADJ, H_ADJ + 1, H_ADJ + 2, H_ADJ + 3 };
  Slide *s = cur();
  int i;
  float x, y, p = g_px, X, Y;
  Mat v = view_mat();
  Rect r;
  clip(g_view);
  if (g_guides) {
    rect(v.e + D->s.w * v.a / 2, g_view.y * p, 1, g_view.h * p, 0x9A8F86, .7f);
    rect(g_view.x * p, v.f + D->s.h * v.a / 2, g_view.w * p, 1, 0x9A8F86, .7f);
  }
  for (i = 0; i < D->nsel; i++) {
    Shape *a = shape_find(s, D->sel[i]);
    if (a && a->kind != K_LINE) outline_shape(a, ACCENT, p, D->nsel > 1 ? .55f : .9f);
  }
  if (D->nsel > 1 && sel_box(D, &r)) frame(v.e + r.x * v.a, v.f + r.y * v.a, r.w * v.a, r.h * v.a, p, ACCENT, .9f);
  if (M.kind != M_MOVE || !M.moved) {
    if (one() && handle_pos(H_ROT, &x, &y) && handle_pos(2, &X, &Y) && one()->kind != K_LINE) seg(X * p, Y * p, x * p, y * p, p, ACCENT, .8f);
    for (i = 0; i < COUNT(all); i++) if (handle_pos(all[i], &x, &y)) {
        float q = MOBILE ? 7.5f : 5;
        if (all[i] >= H_ADJ) {
          disc(x * p, y * p, q * p, 0x8A5A00, 1);
          disc(x * p, y * p, (q - 1.2f) * p, 0xFFC83D, 1);
        }
        else {
          disc(x * p, y * p, q * p, ACCENT, 1);
          disc(x * p, y * p, (q - 1.3f) * p, all[i] == H_ROT ? 0xFFD9C7 : 0xFFFFFF, 1);
        }
      }
  }
  if ((M.kind == M_SIZE && (M.h == H_P0 || M.h == H_P1)) || (g_tool >= 0 && geos[g_tool].group == 'l')) {
    float mx, my;
    double px_, py_;
    luna_get_pointer(&px_, &py_);
    if (M.kind) {
      px_ = M.x;
      py_ = M.y;
    }
    to_slide(px_, py_, &mx, &my);
    for (i = 0; i < s->n; i++) {
      const Shape *a = &s->s[i];
      int k;
      Rect b = shape_box(a);
      float t = 14 / Z();
      if (a->kind == K_LINE || mx < b.x - t || my < b.y - t || mx > b.x + b.w + t || my > b.y + b.h + t) continue;
      for (k = 0; k < 4; k++) {
        geo_site(a, k, &x, &y);
        disc(v.e + x * v.a, v.f + y * v.a, 4 * p, 0x3B7DD8, 1);
      }
    }
  }
  if (!isnan(g_gx)) rect(v.e + g_gx * v.a, g_view.y * p, fmaxf(p, 1), g_view.h * p, 0xE0379A, 1);
  if (!isnan(g_gy)) rect(g_view.x * p, v.f + g_gy * v.a, g_view.w * p, fmaxf(p, 1), 0xE0379A, 1);
  if (M.kind == M_BAND && M.moved) {
    x = (float)fmin(M.x, M.x0) * p;
    y = (float)fmin(M.y, M.y0) * p;
    rect(x, y, (float)fabs(M.x - M.x0) * p, (float)fabs(M.y - M.y0) * p, ACCENT, .1f);
    frame(x, y, (float)fabs(M.x - M.x0) * p, (float)fabs(M.y - M.y0) * p, p, ACCENT, .8f);
  }
  if (M.kind == M_DRAW) for (i = 1; i < M.n; i++) {
      float w = (g_tool == TOOL_MARK ? 16 : g_pen_w) * v.a;
      seg(v.e + M.pts[i * 2 - 2] * v.a, v.f + M.pts[i * 2 - 1] * v.a, v.e + M.pts[i * 2] * v.a, v.f + M.pts[i * 2 + 1] * v.a, w, rgb(g_pen_c), g_tool == TOOL_MARK ? .4f : 1);
      if (g_tool != TOOL_MARK) disc(v.e + M.pts[i * 2] * v.a, v.f + M.pts[i * 2 + 1] * v.a, w / 2, rgb(g_pen_c), 1);
    }
}
static int g_tab = 'h';
static void draw_badges(void) {                                                   /* the order of the animations, beside their shapes */
  Slide *s = cur();
  int i, k, n = 0;
  if (g_tab != 'a') return;
  for (i = 0; i < s->na; i++) {
    char t[12];
    Rect r = { 1e9f, 1e9f, 0, 0 };
    float x, y;
    n += s->an[i].start == ST_CLICK;
    int dup = 0;
    for (k = 0; k < i; k++) dup += s->an[k].target == s->an[i].target;
    if (dup > 8) continue;
    for (k = 0; k < s->n; k++) if (s->s[k].id == s->an[i].target || (s->s[k].grp && s->s[k].grp == s->an[i].target)) {
        Rect b = shape_box(&s->s[k]);
        r.x = fminf(r.x, b.x);
        r.y = fminf(r.y, b.y);
      }
    if (r.x > 1e8f) continue;
    x = slide_x() + r.x * Z() - 14;
    y = slide_y() + r.y * Z() + 9 + (float)dup * 19;
    snprintf(t, sizeof t, "%d", n);
    rect((x - 9) * g_px, (y - 8) * g_px, 19 * g_px, 16 * g_px, i == g_asel ? ACCENT : 0x6B625B, 1);
    label_(t, x, y, 11, 0xFFFFFF, AL_CENTER);
  }
}

/* ── thumbnails and the slide sorter ───────────────────────────────── */
#define TH_L 30.f
static float th_w(void) {
  return g_tv.w - TH_L - 16;
}
static float th_h(void) {
  return th_w() * D->s.h / D->s.w;
}
static float th_row(void) {
  return th_h() + 14;
}
static Rect sort_cell(int i) {
  float w = CLAMP(g_view.w / 4 - 30, 120, 260), h = w * D->s.h / D->s.w;
  int n = MAX(1, (int)((g_view.w - 24) / (w + 28)));
  float x0 = (g_view.w - (float)n * (w + 28)) / 2 + 14;
  return (Rect) {
    g_view.x + x0 + (float)(i % n) * (w + 28), g_view.y + 18 + (float)(i / n) * (h + 40) - g_sy, w, h
  };
}
static int drop_at(double x, double y) {
  int i;
  if (!g_sorter) return CLAMP((int)floorf(((float)y - g_tv.y + g_ty - 8) / th_row() + .5f), 0, D->s.n);
  for (i = 0; i < D->s.n; i++) {
    Rect r = sort_cell(i);
    if (y < r.y - 10) return i;
    if (y < r.y + r.h + 30 && x < r.x + r.w / 2) return i;
  }
  return D->s.n;
}
static void slide_card(int i, Rect r, int on) {
  float p = g_px;
  unsigned t = thumb(i, (int)(r.w * p));
  const Slide *s = D->s.s[i];
  if (on) frame((r.x - 4) * p, (r.y - 4) * p, (r.w + 8) * p, (r.h + 8) * p, 2.5f * p, ACCENT, 1);
  else frame(r.x * p - 1, r.y * p - 1, r.w * p + 2, r.h * p + 2, 1, 0xCFC8C2, 1);
  if (t) mtex(mat_id(), t, floorf(r.x * p + .5f), floorf(r.y * p + .5f), floorf(r.w * p), floorf(r.h * p), 0, 0, 1, 1, s->hidden ? .35f : 1);
  else rect(r.x * p, r.y * p, r.w * p, r.h * p, 0xFFFFFF, 1);
}
static void draw_thumbs(void) {
  int i;
  float h = th_h(), row = th_row(), max;
  if (!g_thumbs || g_sorter || g_tv.w < 30) return;
  clip(g_tv);
  rect(g_tv.x * g_px, g_tv.y * g_px, g_tv.w * g_px, g_tv.h * g_px, 0xF5F2EF, 1);
  max = fmaxf((float)D->s.n * row + 16 - g_tv.h, 0);
  g_ty = CLAMP(g_ty, 0, max);
  for (i = 0; i < D->s.n; i++) {
    Rect r = { g_tv.x + TH_L, g_tv.y + 10 + (float)i * row - g_ty, th_w(), h };
    char t[16];
    const Slide *s = D->s.s[i];
    if (r.y > g_tv.y + g_tv.h || r.y + h < g_tv.y - 20) continue;
    snprintf(t, sizeof t, "%d", i + 1);
    label_(t, g_tv.x + 21, r.y + 9, 12, i == D->s.cur ? ACCENT : 0x6B625B, AL_RIGHT);
    if (s->na || s->tr.type) label_("★", g_tv.x + 21, r.y + 25, 9, 0xB08D57, AL_RIGHT);
    if (s->hidden) label_(_("Hide"), g_tv.x + 27, r.y + 40, 7.5f, 0x8A8079, AL_RIGHT);
    slide_card(i, r, i == D->s.cur);
  }
  if (M.kind == M_THUMB && M.moved) rect((g_tv.x + TH_L) * g_px, (g_tv.y + 2 + (float)drop_at(M.x, M.y) * row - g_ty) * g_px, th_w() * g_px, 3 * g_px, ACCENT, 1);
  if (max > 0) {
    float b = fmaxf(g_tv.h * g_tv.h / ((float)D->s.n * row + 16), 30);
    rect((g_tv.x + g_tv.w - 7) * g_px, (g_tv.y + (g_tv.h - b) * g_ty / max) * g_px, 5 * g_px, b * g_px, 0x6B625B, .4f);
  }
}
static void draw_sorter(void) {
  int i;
  float max;
  clip(g_view);
  {
    Rect r = sort_cell(D->s.n - 1);
    max = fmaxf(r.y + g_sy + r.h + 40 - g_view.y - g_view.h, 0);
    g_sy = CLAMP(g_sy, 0, max);
  }
  for (i = 0; i < D->s.n; i++) {
    Rect r = sort_cell(i);
    char t[40];
    const Slide *s = D->s.s[i];
    if (r.y > g_view.y + g_view.h || r.y + r.h + 24 < g_view.y) continue;
    slide_card(i, r, i == D->s.cur);
    snprintf(t, sizeof t, "%d%s%s", i + 1, s->na || s->tr.type ? " ★" : "", s->hidden ? _(" (hidden)") : "");
    label_(t, r.x + 2, r.y + r.h + 13, 12, i == D->s.cur ? ACCENT : 0x5D554F, AL_LEFT);
  }
  if (M.kind == M_THUMB && M.moved) {
    int k = drop_at(M.x, M.y);
    Rect r = sort_cell(k < D->s.n ? k : D->s.n - 1);
    float x = k < D->s.n ? r.x - 15 : r.x + r.w + 13;
    rect(x * g_px, r.y * g_px, 3 * g_px, r.h * g_px, ACCENT, 1);
  }
}
static void follow(void) {                                                        /* bring the current slide and the caret into view */
  if (g_sorter) {
    Rect r = sort_cell(D->s.cur);
    if (r.y < g_view.y + 6) g_sy -= g_view.y + 6 - r.y;
    else if (r.y + r.h + 26 > g_view.y + g_view.h) g_sy += r.y + r.h + 26 - g_view.y - g_view.h;
  }
  else if (g_thumbs && g_tv.h > 20) {
    float y = (float)D->s.cur * th_row();
    if (y < g_ty) g_ty = y;
    else if (y + th_row() + 10 > g_ty + g_tv.h) g_ty = y + th_row() + 10 - g_tv.h;
  }
  if (D->edit == -1) {
    TBox t;
    Rect r;
    State q = notes_state();
    if (notes_box(&t)) {
      float h = g_nv_.h * .75f, max = fmaxf(t.lay->h + 16 - h, 0);
      tbox_caret(&q, &t, D->car, D->aff, 1, &r);
      if (r.y - 4 < g_ny) g_ny = fmaxf(r.y - 4, 0);
      if (r.y + r.h + 14 > g_ny + h) g_ny = r.y + r.h + 14 - h;
      g_ny = CLAMP(g_ny, 0, max);
      tlay_free(t.lay);
    }
  }
}

/* ── ribbon ────────────────────────────────────────────────────────── */
/* kind: 'g' group, 'r' rows, 'n' second row, 'b' small button, 'B' large button, 'd' drop-down, 't' small button with text, 'T' themes */
typedef struct {
  char tab, kind;
  const char *id;
  int icon;
  const char *label;
} Item;
static const Item items[] = {
  {'h','g',0,0,"Clipboard"}, {'h','B',"c-paste",0xf0ea,"Paste"}, {'h','r',0,0,0}, {'h','t',"c-cut",0xf0c4,"Cut"}, {'h','n',0,0,0}, {'h','t',"c-copy",0xf0c5,"Copy"},
  {'h','g',0,0,"Slides"}, {'h','B',"p-new",0xf055,"New slide"}, {'h','r',0,0,0}, {'h','t',"p-layout",0xf0db,"Layout"}, {'h','n',0,0,0}, {'h','t',"c-dupslide",0xf24d,"Duplicate"}, {'h','t',"c-reset",0xf2f9,"Reset"},
  {'h','g',0,0,"Font"}, {'h','r',0,0,0}, {'h','d',"p-font",0,"font"}, {'h','d',"p-size",0,"size"}, {'h','b',"c-bigger",'+',0}, {'h','b',"c-smaller",'-',0}, {'h','n',0,0,0}, {'h','b',"c-bold",0xf032,0}, {'h','b',"c-italic",0xf033,0}, {'h','b',"c-under",0xf0cd,0}, {'h','b',"c-strike",0xf0cc,0}, {'h','b',"c-sub",0xf12c,0}, {'h','b',"c-super",0xf12b,0}, {'h','b',"p-color",0xf031,0}, {'h','b',"p-hilite",0xf591,0}, {'h','b',"c-clear",0xf12d,0},
  {'h','g',0,0,"Paragraph"}, {'h','r',0,0,0}, {'h','b',"c-bullet",0xf0ca,0}, {'h','b',"p-number",0xf0cb,0}, {'h','b',"c-outdent",0xf03b,0}, {'h','b',"c-indent",0xf03c,0}, {'h','t',"p-line",0xf034,"Line spacing"}, {'h','n',0,0,0}, {'h','b',"c-left",0xf036,0}, {'h','b',"c-center",0xf037,0}, {'h','b',"c-right",0xf038,0}, {'h','b',"c-justify",0xf039,0}, {'h','t',"p-tbox",0xf0c9,"Text position"},
  {'h','g',0,0,"Shapes"}, {'h','B',"p-shapes",0xf61f,"Shapes"}, {'h','B',"p-arrange",0xf5fd,"Arrangement"}, {'h','g',0,0,"Editing"}, {'h','B',"c-find",0xf002,"Find and replace"},
  {'i','g',0,0,"Slides"}, {'i','B',"p-new",0xf055,"New slide"}, {'i','g',0,0,"Tables and charts"}, {'i','B',"c-table",0xf0ce,"Table"}, {'i','B',"p-chart",0xf080,"Charts"}, {'i','g',0,0,"Illustrations"}, {'i','B',"c-image",0xf03e,"Picture"}, {'i','B',"p-shapes",0xf61f,"Shapes"}, {'i','B',"p-lines",0xf337,"Lines and arrows"},
  {'i','g',0,0,"Text"}, {'i','B',"c-textbox",0xf246,"Text box"}, {'i','B',"p-symbol",0xf534,"Symbol"}, {'i','B',"c-date",0xf133,"Date"}, {'i','B',"c-footer",0xf15c,"Footer and number"}, {'i','g',0,0,"Link"}, {'i','B',"c-link",0xf0c1,"Link"},
  {'w','g',0,0,"Tools"}, {'w','B',"c-select",0xf245,"Select"}, {'w','B',"c-pen",0xf304,"Pen"}, {'w','B',"c-marker",0xf591,"Highlighter"}, {'w','B',"c-eraser",0xf12d,"Eraser"}, {'w','g',0,0,"Pen settings"}, {'w','B',"p-pencol",0xf53f,"Colour"}, {'w','B',"p-penw",0xf5ac,"Thickness"},
  {'d','g',0,0,"Theme"}, {'d','T',0,0,0}, {'d','g',0,0,"Variants"}, {'d','B',"p-size2",0xf065,"Slide size"}, {'d','B',"p-bg",0xf575,"Background"}, {'d','B',"p-tfont",0xf031,"Theme fonts"},
  {'t','g',0,0,"Transitions"}, {'t','B',"tr:0",0xf05e,"None"}, {'t','B',"tr:1",0xf042,"Fade"}, {'t','B',"tr:2",0xf061,"Push"}, {'t','B',"tr:3",0xf08b,"Wipe"}, {'t','B',"tr:4",0xf2d2,"Cover"}, {'t','B',"tr:5",0xf2d0,"Uncover"}, {'t','B',"tr:6",0xf0db,"Split effect"}, {'t','B',"tr:7",0xf00e,"Zoom effect"}, {'t','B',"tr:8",0xf00a,"Dissolve"}, {'t','B',"tr:9",0xf0c9,"Blinds"}, {'t','B',"tr:10",0xf017,"Clock"}, {'t','B',"tr:11",0xf0d0,"Transform"},
  {'t','g',0,0,"Timing"}, {'t','r',0,0,0}, {'t','t',"p-trdir",0xf0b2,"Direction"}, {'t','t',"p-trdur",0xf254,"Duration"}, {'t','n',0,0,0}, {'t','t',"c-trclick",0xf245,"On click"}, {'t','t',"p-trauto",0xf2f2,"After a time"}, {'t','g',0,0,"Apply"}, {'t','B',"c-trall",0xf24d,"Apply to all"}, {'t','B',"c-preview",0xf04b,"Preview"},
  {'a','g',0,0,"Add"}, {'a','B',"p-entr",0xf005,"Entrance"}, {'a','B',"p-emph",0xf0eb,"Emphasis"}, {'a','B',"p-exit",0xf2f5,"Exit"}, {'a','B',"c-bypara",0xf0ca,"By paragraph"}, {'a','g',0,0,"Timing"}, {'a','r',0,0,0}, {'a','t',"p-anstart",0xf04b,"Start when"}, {'a','t',"p-andir",0xf0b2,"Direction"}, {'a','n',0,0,0}, {'a','t',"p-andur",0xf254,"Duration"}, {'a','t',"p-andel",0xf2f2,"Delay"},
  {'a','g',0,0,"Sequence"}, {'a','r',0,0,0}, {'a','t',"c-anup",0xf062,"Move earlier"}, {'a','n',0,0,0}, {'a','t',"c-andown",0xf063,"Move later"}, {'a','g',0,0,"Check"}, {'a','B',"c-andel",0xf2ed,"Delete"}, {'a','B',"c-side",0xf03a,"Effect list"}, {'a','B',"c-anplay",0xf04b,"Preview"},
  {'s','g',0,0,"Entrance"}, {'s','B',"c-show0",0xf04b,"From the beginning"}, {'s','B',"c-show",0xf144,"From this slide"}, {'s','B',"c-pres",0xf51c,"Presenter view"}, {'s','g',0,0,"Options"}, {'s','B',"c-hide",0xf070,"Hidden slide"},
  {'v','g',0,0,"View"}, {'v','B',"c-normal",0xf2d0,"Normal"}, {'v','B',"c-sorter",0xf00a,"All slides"}, {'v','g',0,0,"Panes"}, {'v','B',"c-thumbs",0xf0db,"Thumbnails"}, {'v','B',"c-notes",0xf249,"Notes"}, {'v','B',"c-side",0xf03a,"Animations"}, {'v','g',0,0,"Aids"}, {'v','B',"c-guides",0xf05b,"Centre guides"}, {'v','B',"c-snap",0xf076,"Snap to objects"}, {'v','g',0,0,"Zoom"}, {'v','B',"c-zoomin",0xf00e,"Zoom in"}, {'v','B',"c-zoomout",0xf010,"Zoom out"}, {'v','B',"c-zoom100",0xf002,"100%"}, {'v','B',"c-fit",0xf0b2,"Fit window"},
  {'g','g',0,0,"Styles"}, {'g','B',"p-fill",0xf575,"Fill"}, {'g','B',"p-stroke",0xf304,"Outline"}, {'g','r',0,0,0}, {'g','t',"p-lw",0xf5ac,"Thickness"}, {'g','t',"p-dash",0xf141,"Line type"}, {'g','n',0,0,0}, {'g','t',"p-ends",0xf337,"Arrow"}, {'g','t',"p-shadow",0xf0c2,"Shadow"},
  {'g','g',0,0,"Shapes"}, {'g','B',"p-chgeo",0xf61f,"Change shape"}, {'g','B',"c-crop",0xf125,"Adjust picture"}, {'g','g',0,0,"Arrangement"}, {'g','B',"p-order",0xf5fd,"Stacking"}, {'g','B',"p-align",0xf037,"Align"}, {'g','B',"p-rotate",0xf2f9,"Rotate"}, {'g','B',"c-group",0xf247,"Group"}, {'g','B',"c-ungroup",0xf248,"Undo grouping"}, {'g','g',0,0,"Size"}, {'g','B',"c-geom",0xf545,"Position and size"},
  {'b','g',0,0,"Insert"}, {'b','r',0,0,0}, {'b','t',"t-0",0xf062,"Row above"}, {'b','t',"t-2",0xf060,"Column left"}, {'b','n',0,0,0}, {'b','t',"t-1",0xf063,"Row below"}, {'b','t',"t-3",0xf061,"Column right"}, {'b','g',0,0,"Delete"}, {'b','r',0,0,0}, {'b','t',"t-4",0xf00d,"Rows"}, {'b','n',0,0,0}, {'b','t',"t-5",0xf00d,"Columns"}, {'b','g',0,0,"Merge"}, {'b','r',0,0,0}, {'b','t',"t-6",0xf061,"Merge right"}, {'b','t',"t-8",0xf065,"Undo grouping"}, {'b','n',0,0,0}, {'b','t',"t-7",0xf063,"Merge down"},
  {'b','g',0,0,"Design"}, {'b','B',"p-cell",0xf575,"Cell colour"}, {'b','B',"p-tstyle",0xf0ce,"Table styles"}, {'b','B',"c-thead",0xf0c9,"Header row"}, {'b','B',"c-tband",0xf00a,"Banded rows"},
  {'c','g',0,0,"Data"}, {'c','B',"c-chdata",0xf0ce,"Edit data"}, {'c','B',"p-chtype",0xf200,"Change type"}, {'c','g',0,0,"Elements"}, {'c','B',"c-chtitle",0xf1dc,"Title"}, {'c','B',"c-chleg",0xf03a,"Legend"}, {'c','B',"c-chlab",0xf02b,"Data labels"}, {'c','B',"c-chgrid",0xf0c9,"Gridlines"},
};
static const char *const tabs[][2] = { {"h", "Home"}, {"i", "Insert"}, {"w", "Draw"}, {"d", "Design"}, {"t", "Transitions"}, {"a", "Animations"}, {"s", "Slide show"}, {"v", "View"}, {"g", "Shape format"}, {"b", "Table"}, {"c", "Charts"} };
static void ribbon(Buf *o) {
  int i, k, grp = 0, rows = 0;
  const char *cap = "";
#define ENDROWS() do { if (rows) buf_str(o, "</div></div>"); rows = 0; } while (0)
#define ENDGRP() do { ENDROWS(); if (grp) buf_fmt(o, "</div><div class=\"cap\">%s</div></div>", cap); grp = 0; } while (0)
  buf_str(o, "<div class=\"pane\">");
  for (i = 0; i < COUNT(items); i++) {
    const Item *t = &items[i];
    if (t->tab != g_tab) continue;
    if (t->kind == 'g') {
      ENDGRP();
      grp = 1;
      cap = t->label;
      buf_str(o, "<div class=\"grp\"><div class=\"gb\">");
    }
    else if (t->kind == 'r') {
      ENDROWS();
      rows = 1;
      buf_str(o, "<div class=\"rows\"><div class=\"row\">");
    }
    else if (t->kind == 'n') buf_str(o, "</div><div class=\"row\">");
    else if (t->kind == 'T') for (k = 0; k < ntheme; k++) {
        const uint32_t *c = themes[k].c;
        buf_fmt(o, "<div class=\"th\" id=\"theme:%d\" onclick=\"cmd\"><div class=\"tp\" style=\"background:#%06X\"><span class=\"ta\" style=\"color:#%06X\">Aa</span><div class=\"tc\">", k, c[TC_LT1], c[TC_DK2]);
        for (int j = 0; j < 4; j++) buf_fmt(o, "<div class=\"td\" style=\"background:#%06X\"></div>", c[TC_A1 + j]);
        buf_fmt(o, "</div></div><span class=\"tn\">%s</span></div>", themes[k].name);
      }
    else if (t->kind == 'B') {
      ENDROWS();
      buf_fmt(o, "<div class=\"bb\" id=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"bl\">%s</span></div>", t->id, ic(t->icon), t->label);
    }
    else if (t->kind == 'b') buf_fmt(o, "<div class=\"b\" id=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", t->id, ic(t->icon));
    else if (t->kind == 't') buf_fmt(o, "<div class=\"b lb\" id=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"bl\">%s</span></div>", t->id, ic(t->icon), t->label);
    else buf_fmt(o, "<div class=\"dd %s\" id=\"%s\" onclick=\"cmd\"><span class=\"dv\" id=\"v-%s\"></span><span class=\"sm\">%s</span></div>", t->label, t->id, t->label, ic(0xf078));
  }
  ENDGRP();
  buf_str(o, "</div>");
}
static void set_tab(int t) {
  Buf o = {0};
  char id[8];
  int i;
  g_tab = t;
  ribbon(&o);
  html(E_RIBBON, o.p);
  free(o.p);
  for (i = 0; i < COUNT(tabs); i++) {
    snprintf(id, sizeof id, "r-%s", tabs[i][0]);
    set_cls(id, tabs[i][0][0] == t);
  }
  if (t != 'w') g_tool = g_tool <= TOOL_PEN ? TOOL_NONE : g_tool;
  g_ui = 2;
  redraw();
}

/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct {
  char cmd[64], label[96];
  int icon, on;
} MItem;
static MItem g_menu[80];
static int g_nmenu, g_menu_on, g_pal;
static char g_from[32];
static void menu_close(void) {
  if (g_menu_on) {
    g_menu_on = 0;
    show(E_MENU, 0);
  }
}
static void mi(const char *cmd, const char *label, int icon, int on) {
  if (g_nmenu < COUNT(g_menu)) {
    MItem *m = &g_menu[g_nmenu++];
    snprintf(m->cmd, sizeof m->cmd, "%s", cmd);
    snprintf(m->label, sizeof m->label, "%s", label);
    m->icon = icon;
    m->on = on;
  }
}
static void menu_place(Buf *o, float x, float y, float w, float h) {
  char t[64];
  float H = luna_window_height - 8, W = luna_window_width - 4;
  if (h > H - 40) h = H - 40;
  if (y + h > H) y = fmaxf(H - h, 4);
  if (x + w > W) x = fmaxf(W - w, 4);
  html(E_MENU, o->p);
  free(o->p);
  snprintf(t, sizeof t, "width:%.0fpx;height:%.0fpx", w, h);
  luna_dom_set_attr(g_el[E_MENU], "style", t);
  luna_dom_restyle(g_el[E_MENU]);
  show(E_MENU, 1);
  luna_set_position(g_el[E_MENU], x, y);
  g_menu_on = 1;
  redraw();
}
static void menu_open(float x, float y, float w) {
  Buf o = {0};
  int i;
  float h = 10;
  for (i = 0; i < g_nmenu; i++) {
    const MItem *m = &g_menu[i];
    if (!*m->label) {
      buf_str(&o, "<div class=\"sep\"></div>");
      h += 9;
      continue;
    }
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>", m->on ? " on" : "", i, m->icon ? ic(m->icon) : m->on ? ic(0xf00c) : "");
    hesc(&o, m->label);
    buf_str(&o, "</span></div>");
    h += 28;
  }
  menu_place(&o, x, y, w, h);
}
static void palette_open(int kind, float x, float y) {                           /* c text, h highlight, f fill, l line, b background, p pen, s table cell */
  static const int mod[5][2] = { {100, 0}, {20, 80}, {40, 60}, {60, 40}, {50, 0} };
  static const uint32_t std[] = { 0xC00000, 0xFF0000, 0xFFC000, 0xFFFF00, 0x92D050, 0x00B050, 0x00B0F0, 0x0070C0, 0x002060, 0x7030A0 };
  Buf o = {0};
  int i, k;
  float h = 214;
  g_pal = kind;
  g_nmenu = 0;
  buf_fmt(&o, "<div class=\"mi\" id=\"k-none\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>%s</span></div><div class=\"sws\">", ic(0xf05e), kind == 'c' ? _("Automatic (the original colours)") : kind == 'b' ? _("Back to the theme background") : _("None"));
  for (k = 0; k < 5; k++) for (i = 0; i < 10; i++) {
      Color c = TCOL(i, mod[k][0], mod[k][1]);
      if (k && i < 4) c = (i & 1) ? TCOL(i, 100 - k * 12, 0) : TCOL(i, 100 - k * 16, k * 16);
      buf_fmt(&o, "<div class=\"sw\" id=\"k-%08X\" style=\"background:#%06X\" onclick=\"cmd\"></div>", c, rgb(c));
    }
  buf_str(&o, "</div><div class=\"sws\">");
  for (i = 0; i < COUNT(std); i++) buf_fmt(&o, "<div class=\"sw\" id=\"k-%08X\" style=\"background:#%06X\" onclick=\"cmd\"></div>", std[i], std[i]);
  buf_str(&o, "</div>");
#define ROW(id, icon, text) do { buf_fmt(&o, "<div class=\"mi\" id=\"%s\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>%s</span></div>", id, ic(icon), text); h += 28; } while (0)
  ROW("c-hex", 0xf53f, _("More colours…"));
  if (kind == 'f' || kind == 'b') {
    ROW(kind == 'f' ? "c-grad" : "c-bggrad", 0xf5aa, _("Gradient and opacity…"));
    ROW(kind == 'f' ? "c-fillimg" : "c-bgimg", 0xf03e, _("Fill with a picture…"));
  }
  if (kind == 'b') ROW("c-bgall", 0xf24d, _("Apply to all slides"));
  menu_place(&o, x, y, 262, h);
}
static void geo_icon(int g) {
  char k[32];
  Shape s;
  Dev d;
  uint8_t *f;
  int i, x, y, n = 44;
  snprintf(k, sizeof k, "bpre-geo-%d", g);
  if (luna_has_texture(k)) return;
  memset(&d, 0, sizeof d);
  d.w = d.h = n;
  d.m = (Mat) {
    2, 0, 0, 2, 0, 0
  };
  d.px = xalloc((size_t)(n * n * 4));
  s = shape_make(geos[g].group == 'l' ? K_LINE : K_SHAPE, g, 3, 4, 16, 14);
  s.fill.type = FI_NONE;
  s.line.on = 1;
  s.line.w = 1.1f;
  s.line.c = 0x4A403A;
  if (geos[g].group == 'l' && strcmp(geos[g].prst, "line")) s.line.tail = EN_ARROW;
  draw_shape(&d, &D->s, cur(), &s, 1, 0, -1);
  shape_free(&s);
  f = xalloc((size_t)(n * n * 4));
  for (y = 0; y < n; y++) for (x = 0; x < n; x++) {
      const uint8_t *q = d.px + (y * n + x) * 4;
      uint8_t *t = f + ((n - 1 - y) * n + x) * 4;
      t[3] = q[3];
      for (i = 0; i < 3; i++) t[i] = q[3] ? (uint8_t)MIN(255, q[i] * 255 / q[3]) : 0x4A;
    }
  luna_update_texture_rgba(k, n, n, f);
  luna_invalidate_gl_state();
  free(f);
  free(d.px);
}
static int g_chgeo;
static void geo_menu(float x, float y, int lines) {
  static const struct {
    char g;
    const char *n;
  } grp[] = { {'b', "Basic shapes"}, {'a', "Arrow"}, {'s', "Stars and ribbons"}, {'c', "Callouts"}, {'f', "Flowchart"}, {'m', "Brackets and maths"}, {'l', "Line"} };
  Buf o = {0};
  int i, k, n;
  float h = 12;
  char id[16], key[32];
  g_nmenu = 0;
  for (k = 0; k < COUNT(grp); k++) {
    if ((grp[k].g == 'l') != lines) continue;
    buf_fmt(&o, "<div class=\"gh\">%s</div><div class=\"gg\">", grp[k].n);
    for (i = n = 0; i < ngeo; i++) if (geos[i].group == grp[k].g) {
        buf_fmt(&o, "<div class=\"gi\" id=\"n-%d\" onclick=\"cmd\"></div>", i);
        n++;
      }
    buf_str(&o, "</div>");
    h += 24 + (float)((n + 9) / 10) * 30;
  }
  menu_place(&o, x, y, 326, fminf(h, 520));
  for (i = 0; i < ngeo; i++) if ((geos[i].group == 'l') == lines) {
      geo_icon(i);
      snprintf(id, sizeof id, "n-%d", i);
      snprintf(key, sizeof key, "bpre-geo-%d", i);
      luna_set_background_image(by_id(id), key);
    }
}
static void layout_menu(float x, float y, int add) {                             /* with small pictures of the layouts */
  Buf o = {0};
  int i, k;
  char id[16], key[40];
  float h = 144 * 72.f / 128;
  h = 128 * D->s.h / D->s.w;
  g_nmenu = 0;
  buf_str(&o, "<div class=\"lays\">");
  for (i = 0; i < D->s.nlay && i < 60; i++) {
    snprintf(id, sizeof id, "%s%d", add ? "addlay:" : "lay:", i);
    buf_fmt(&o, "<div class=\"ly\" id=\"%s\" onclick=\"cmd\"><div class=\"lo\" style=\"height:%.0fpx\"><div class=\"lp\" id=\"lp-%d\"></div></div><span class=\"ln\" translate=\"no\">", id, h, i);
    hesc(&o, str_get(D->s.lay[i]->name));
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  i = (MIN(D->s.nlay, 60) + 2) / 3;
  menu_place(&o, x, y, 452, (float)i * (h + 30) + 18);
  for (i = 0; i < D->s.nlay && i < 60; i++) {
    Dev d;
    Slide t = *D->s.lay[i];
    uint8_t *f;
    int W = 256, H = (int)(h * 2), r;
    memset(&d, 0, sizeof d);
    d.w = W;
    d.h = H;
    d.m = (Mat) {
      (float)W / D->s.w, 0, 0, (float)W / D->s.w, 0, 0
    };
    d.px = xalloc((size_t)(W * H * 4));
    t.lay = i;
    t.has_bg = 0;
    draw_back(&d, &D->s, &t, 1);
    for (k = 0; k < t.n; k++) if (t.s[k].ph && t.s[k].ph < PH_DATE) draw_shape(&d, &D->s, &t, &t.s[k], 1, DR_EDIT, -1);
    f = xalloc((size_t)(W * H * 4));
    for (r = 0; r < H; r++) memcpy(f + r * W * 4, d.px + (H - 1 - r) * W * 4, (size_t)W * 4);
    snprintf(key, sizeof key, "bpre-lay-%d", i);
    snprintf(id, sizeof id, "lp-%d", i);
    luna_update_texture_rgba(key, W, H, f);
    luna_set_background_image(by_id(id), key);
    free(f);
    free(d.px);
  }
  luna_invalidate_gl_state();
}
static const float sizes[] = { 8, 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 44, 48, 54, 60, 72, 96, 120 };
static const char *const fx_name[FX_COUNT] = { "Appear", "Fade", "Fly in", "Zoom effect", "Wipe", "Float in", "Spin", "Pulse", "Zoom in" }, *const dir_name[4] = { "To the left", "Upwards", "To the right", "Downwards" }, *const ch_name[CH_COUNT] = { "Clustered column", "Stacked column", "Bar", "Line chart", "Area", "Pie", "Doughnut" };
static Anim *an_cur(void) {
  Slide *s = cur();
  int i;
  if (g_asel >= 0 && g_asel < s->na) return &s->an[g_asel];
  for (i = 0; i < s->na; i++) {
    Shape *a = first_sel();
    if (a && (s->an[i].target == a->id || (a->grp && s->an[i].target == a->grp))) return &s->an[i];
  }
  return NULL;
}
static void menu_for(const char *id) {
  Rect b = el_box(by_id(id));
  char c[64], t[96];
  int i;
  float w = 190, y = b.y + b.h + 3;
  Fmt f = cur_fmt(D);
  PFmt p = cur_pfmt(D);
  Shape *s = first_sel();
  Slide *sl = cur();
  Anim *an = an_cur();
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  snprintf(g_from, sizeof g_from, "%s", id);
  g_nmenu = 0;
  g_chgeo = 0;
#define IS(x) !strcmp(id, x)
  {
    static const struct {
      const char *id;
      char k;
    } pal[] = { {"p-color", 'c'}, {"p-hilite", 'h'}, {"p-fill", 'f'}, {"p-stroke", 'l'}, {"p-bg", 'b'}, {"p-pencol", 'p'}, {"p-cell", 's'} };
    for (i = 0; i < COUNT(pal); i++) if (IS(pal[i].id)) {
        palette_open(pal[i].k, b.x, y);
        return;
      }
  }
  if (IS("p-shapes")) {
    geo_menu(b.x, y, 0);
    return;
  }
  if (IS("p-lines")) {
    geo_menu(b.x, y, 1);
    return;
  }
  if (IS("p-chgeo")) {
    g_chgeo = 1;
    geo_menu(b.x, y, 0);
    return;
  }
  if (IS("p-new")) {
    layout_menu(b.x, y, 1);
    return;
  }
  if (IS("p-layout")) {
    layout_menu(b.x, y, 0);
    return;
  }
  if (IS("p-font")) {
    w = 240;
    mi("font:+mj", _("Heading font (theme)"), 0, !strcmp(str_get(f.font), "+mj"));
    mi("font:+mn", _("Body font (theme)"), 0, !strcmp(str_get(f.font), "+mn"));
    mi("", "", 0, 0);
    for (i = 0; font_list[i]; i++) {
      snprintf(c, sizeof c, "font:%s", font_list[i]);
      mi(c, font_list[i], 0, !strcmp(font_list[i], str_get(f.font)));
    }
  }
  else if (IS("p-size")) {
    w = 90;
    for (i = 0; i < COUNT(sizes); i++) {
      snprintf(c, sizeof c, "size:%g", sizes[i]);
      snprintf(t, sizeof t, "%g", sizes[i]);
      mi(c, t, 0, f.size == (int)(sizes[i] * 10));
    }
  }
  else if (IS("p-number")) {
    static const char *const n[] = { "1. 2. 3.", "1) 2) 3)", "A. B. C.", "a. b. c.", "i. ii. iii.", "① ② ③" };
    mi("num:-1", _("None"), 0, p.bullet != BU_NUM);
    for (i = 0; i < 6; i++) {
      snprintf(c, sizeof c, "num:%d", i);
      mi(c, n[i], 0, p.bullet == BU_NUM && p.numty == i);
    }
  }
  else if (IS("p-line")) {
    static const int l[] = { 80, 90, 100, 120, 150, 200, 250 };
    w = 170;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "line:%d", l[i]);
      snprintf(t, sizeof t, _("%g lines"), l[i] / 100.);
      mi(c, t, 0, fabsf(p.line - (float)l[i]) < .5f);
    }
    mi("", "", 0, 0);
    mi("before:0", _("No space before paragraphs"), 0, p.before == 0);
    mi("before:6", _("6 pt before paragraphs"), 0, p.before == 6);
    mi("before:12", _("12 pt before paragraphs"), 0, p.before == 12);
    mi("before:24", _("24 pt before paragraphs"), 0, p.before == 24);
  }
  else if (IS("p-tbox")) {
    const Body *q = s && s->kind == K_SHAPE ? &s->b : s && s->tb && D->edit ? &CELL(s->tb, D->er, D->ec).b : NULL;
    static const char *const n[] = { "Align top", "Middle", "Align bottom", "Horizontal text", "Turned 90° right", "Turned 90° left", "Vertical Japanese text", "No automatic fitting", "Shrink on overflow", "Fit shape to text", "1 column", "2 columns", "3 columns" };
    w = 200;
    for (i = 0; i < 13; i++) {
      int g = i < 3 ? 0 : i < 7 ? 1 : i < 10 ? 2 : 3, k = i - (g == 0 ? 0 : g == 1 ? 3 : g == 2 ? 7 : 9);
      if (i == 3 || i == 7 || i == 10) mi("", "", 0, 0);
      snprintf(c, sizeof c, "tb:%d:%d", g, k);
      mi(c, n[i], 0, q && (g == 0 ? q->anchor : g == 1 ? q->vert : g == 2 ? q->fit : MAX(q->cols, 1)) == k);
    }
  }
  else if (IS("p-arrange")) {
    mi("z:0", _("Bring to Front"), 0xf0d8, 0);
    mi("z:2", _("Bring Forward"), 0, 0);
    mi("z:3", _("Send Backward"), 0, 0);
    mi("z:1", _("Send to Back"), 0xf0d7, 0);
    mi("", "", 0, 0);
    mi("c-group", _("Group"), 0xf247, 0);
    mi("c-ungroup", _("Ungroup"), 0xf248, 0);
    mi("", "", 0, 0);
    mi("al:0", _("Align left"), 0xf036, 0);
    mi("al:1", _("Align centres"), 0xf037, 0);
    mi("al:2", _("Align right"), 0xf038, 0);
    mi("al:3", _("Align top"), 0, 0);
    mi("al:4", _("Middle"), 0, 0);
    mi("al:5", _("Align bottom"), 0, 0);
    mi("al:6", _("Space evenly across"), 0, 0);
    mi("al:7", _("Space evenly down"), 0, 0);
  }
  else if (IS("p-order")) {
    mi("z:0", _("Bring to Front"), 0xf0d8, 0);
    mi("z:2", _("Bring Forward"), 0, 0);
    mi("z:3", _("Send Backward"), 0, 0);
    mi("z:1", _("Send to Back"), 0xf0d7, 0);
    w = 150;
  }
  else if (IS("p-align")) {
    static const char *const n[] = { "Align left", "Align centres", "Align right", "Align top", "Middle", "Align bottom", "Space evenly across", "Space evenly down" };
    for (i = 0; i < 8; i++) {
      snprintf(c, sizeof c, "al:%d", i);
      mi(c, n[i], 0, 0);
    }
    w = 160;
  }
  else if (IS("p-rotate")) {
    mi("rot:90", _("90° right"), 0xf2f9, 0);
    mi("rot:-90", _("90° left"), 0xf2ea, 0);
    mi("flip:0", _("Mirror left to right"), 0xf337, 0);
    mi("flip:1", _("Mirror top to bottom"), 0xf338, 0);
  }
  else if (IS("p-lw")) {
    static const float l[] = { .5f, .75f, 1, 1.5f, 2.25f, 3, 4.5f, 6, 10 };
    w = 110;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "lw:%g", l[i]);
      snprintf(t, sizeof t, "%g pt", l[i]);
      mi(c, t, 0, s && s->line.w == l[i]);
    }
  }
  else if (IS("p-dash")) {
    static const char *const n[] = { "Solid line", "Dashes", "Dots", "Dash and dot", "Long dashes" };
    w = 140;
    for (i = 0; i < 5; i++) {
      snprintf(c, sizeof c, "dash:%d", i);
      mi(c, n[i], 0, s && s->line.dash == i);
    }
  }
  else if (IS("p-ends")) {
    static const char *const n[] = { "None", "Arrow", "Open arrow", "Sharp arrow", "Disc", "Diamond" };
    w = 170;
    for (i = 0; i < 12; i++) {
      if (i == 6) mi("", "", 0, 0);
      snprintf(c, sizeof c, "end:%d:%d", i / 6, i % 6);
      snprintf(t, sizeof t, "%s: %s", i < 6 ? _("Start point") : _("End point"), n[i % 6]);
      mi(c, t, 0, s && (i < 6 ? s->line.head : s->line.tail) == i % 6);
    }
  }
  else if (IS("p-shadow")) {
    mi("sh:0", _("None"), 0, s && !s->sh.on);
    mi("sh:1", _("Small shadow"), 0, 0);
    mi("sh:2", _("Medium shadow"), 0, 0);
    mi("sh:3", _("Large shadow"), 0, 0);
    mi("sh:4", _("Shadow at the lower right"), 0, 0);
    w = 150;
  }
  else if (IS("p-chart")) {
    for (i = 0; i < CH_COUNT; i++) {
      snprintf(c, sizeof c, "chart:%d", i);
      mi(c, ch_name[i], i == CH_LINE ? 0xf201 : i == CH_AREA ? 0xf1fe : i >= CH_PIE ? 0xf200 : 0xf080, 0);
    }
  }
  else if (IS("p-chtype")) {
    for (i = 0; i < CH_COUNT; i++) {
      snprintf(c, sizeof c, "chtype:%d", i);
      mi(c, ch_name[i], 0, s && s->ch && s->ch->type == i);
    }
  }
  else if (IS("p-tstyle")) {
    static const char *const n[] = { "Borders only", "Accent 1", "Accent 2", "Accent 3", "Accent 4", "Accent 5", "Accent 6" };
    for (i = 0; i < 7; i++) {
      snprintf(c, sizeof c, "tstyle:%d", i);
      mi(c, n[i], 0, 0);
    }
  }
  else if (IS("p-size2")) {
    float r = D->s.w / D->s.h;
    mi("ssize:960x540", _("Wide (16:9)"), 0, fabsf(r - 16 / 9.f) < .01f);
    mi("ssize:720x540", _("Standard (4:3)"), 0, fabsf(r - 4 / 3.f) < .01f);
    mi("ssize:960x600", _("Wide (16:10)"), 0, fabsf(r - 1.6f) < .01f);
    mi("ssize:842x595", _("A4 Landscape"), 0, 0);
    mi("ssize:595x842", _("A4 portrait"), 0, 0);
    mi("ssize:540x540", _("Square"), 0, r == 1);
    mi("c-ssize", _("Custom…"), 0xf013, 0);
  }
  else if (IS("p-tfont")) {
    static const char *const n[] = { "Arial / 游ゴシック", "Georgia / 游明朝", "Times New Roman / ＭＳ 明朝", "Verdana / メイリオ", "游明朝 / 游明朝", "游ゴシック / 游ゴシック" };
    w = 250;
    for (i = 0; i < 6; i++) {
      snprintf(c, sizeof c, "tfont:%s", n[i]);
      mi(c, n[i], 0, 0);
    }
  }
  else if (IS("p-trdir")) for (i = 0; i < 4; i++) {
      snprintf(c, sizeof c, "trdir:%d", i);
      mi(c, dir_name[i], 0, sl->tr.dir == i);
    }
  else if (IS("p-trdur")) {
    static const float l[] = { .3f, .5f, .7f, 1, 1.5f, 2, 3, 5 };
    w = 110;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "trdur:%g", l[i]);
      snprintf(t, sizeof t, _("%g s"), l[i]);
      mi(c, t, 0, fabsf(sl->tr.dur - l[i]) < .01f);
    }
  }
  else if (IS("p-trauto")) {
    static const int l[] = { -1, 0, 3, 5, 10, 15, 30, 60, 120 };
    w = 150;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "trauto:%d", l[i]);
      if (l[i] < 0) strcpy(t, _("Do not advance by time"));
      else if (!l[i]) strcpy(t, _("Advance at once"));
      else snprintf(t, sizeof t, _("After %d s"), l[i]);
      mi(c, t, 0, l[i] < 0 ? sl->tr.after < 0 : sl->tr.after == (float)l[i]);
    }
  }
  else if (IS("p-entr") || IS("p-exit")) {
    static const int l[] = { FX_APPEAR, FX_FADE, FX_FLY, FX_FLOAT, FX_WIPE, FX_ZOOM, FX_SPIN };
    int k = IS("p-exit") ? AN_EXIT : AN_ENTR;
    w = 160;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "anim:%d:%d", k, l[i]);
      mi(c, k == AN_EXIT && l[i] == FX_FLY ? _("Fly out") : fx_name[l[i]], 0xf005, 0);
    }
  }
  else if (IS("p-emph")) {
    static const int l[] = { FX_PULSE, FX_SPIN, FX_GROW, FX_FADE };
    static const char *const n[] = { "Pulse", "Rotate", "Zoom in", "Transparency" };
    w = 150;
    for (i = 0; i < 4; i++) {
      snprintf(c, sizeof c, "anim:%d:%d", AN_EMPH, l[i]);
      mi(c, n[i], 0xf0eb, 0);
    }
  }
  else if (IS("p-anstart")) {
    mi("anst:0", _("On a click"), 0xf245, an && an->start == 0);
    mi("anst:1", _("With the previous one"), 0, an && an->start == 1);
    mi("anst:2", _("After the previous one"), 0, an && an->start == 2);
  }
  else if (IS("p-andir")) for (i = 0; i < 4; i++) {
      snprintf(c, sizeof c, "andir:%d", i);
      mi(c, dir_name[i], 0, an && an->dir == i);
    }
  else if (IS("p-andur") || IS("p-andel")) {
    static const float l[] = { 0, .25f, .5f, .75f, 1, 1.5f, 2, 3, 5 };
    int d = IS("p-andel");
    w = 110;
    for (i = d ? 0 : 1; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "%s:%g", d ? "andel" : "andur", l[i]);
      snprintf(t, sizeof t, _("%g s"), l[i]);
      mi(c, t, 0, an && fabsf((d ? an->delay : an->dur) - l[i]) < .01f);
    }
  }
  else if (IS("p-penw")) {
    static const float l[] = { 1, 2, 3, 5, 8, 12 };
    w = 100;
    for (i = 0; i < COUNT(l); i++) {
      snprintf(c, sizeof c, "penw:%g", l[i]);
      snprintf(t, sizeof t, "%g pt", l[i]);
      mi(c, t, 0, g_pen_w == l[i]);
    }
  }
  else if (IS("p-symbol")) {
    static const char *const q[] = { "…", "—", "・", "※", "→", "←", "↑", "↓", "●", "○", "■", "□", "◆", "★", "☆", "✓", "①", "②", "③", "④", "⑤", "℃", "％", "±", "×", "÷", "≠", "≦", "≧", "∞", "√", "∑", "α", "β", "π", "Ω", "©", "®", "™", "€", "£", "¥", "〒", "々", "〆", "「」", "『』", "【】" };
    Buf o = {0};
    buf_str(&o, "<div class=\"sws sy\">");
    for (i = 0; i < COUNT(q); i++) {
      snprintf(c, sizeof c, "text:%s", q[i]);
      mi(c, q[i], 0, 0);
      buf_fmt(&o, "<div class=\"sl\" id=\"m-%d\" onclick=\"cmd\">%s</div>", i, q[i]);
    }
    buf_str(&o, "</div>");
    menu_place(&o, b.x, y, 282, 208);
    return;
  }
  else if (IS("p-file")) {
    const char *k = MAC ? "⌘" : "Ctrl+";
    char q[4][64];
    snprintf(q[0], 64, _("New  %sN"), k);
    snprintf(q[1], 64, _("Open…  %sO"), k);
    snprintf(q[2], 64, _("Save  %sS"), k);
    snprintf(q[3], 64, _("Export as PDF…  %sP"), k);
    w = 275;
    mi("c-new", q[0], 0xf15b, 0);
    mi("c-open", q[1], 0xf07c, 0);
    mi("c-sample", _("Open the sample"), 0xf0eb, 0);
    mi("", "", 0, 0);
    mi("c-save", q[2], 0xf0c7, 0);
    mi("save:pptx", _("Save as (.pptx)…"), 0xf56d, 0);
    mi("", "", 0, 0);
    mi("save:pdf", q[3], 0xf1c1, 0);
    mi("c-pdfnotes", _("Export as PDF with notes…"), 0xf1c1, 0);
    mi("save:png", _("Save this slide as a picture (.png)…"), 0xf1c5, 0);
    mi("save:txt", _("Save the outline (.txt)…"), 0xf15c, 0);
    mi("", "", 0, 0);
    mi("c-title", _("Title…"), 0xf02b, 0);
    mi("c-about", _("About bPre"), 0xf05a, 0);
    if (!MOBILE) mi("c-quit", _("Exit"), 0xf011, 0);
  }
  else return;
#undef IS
  menu_open(b.x, y, w);
}
static void context_menu(float x, float y, int thumbs) {
  Shape *s = first_sel();
  g_nmenu = 0;
  g_from[0] = 0;
  if (thumbs) {
    mi("c-addslide", _("New slide"), 0xf055, 0);
    mi("c-dupslide", _("Duplicate slide"), 0xf24d, 0);
    mi("c-delslide", _("Delete slide"), 0xf2ed, 0);
    mi("", "", 0, 0);
    mi("c-cut", _("Cut"), 0xf0c4, 0);
    mi("c-copy", _("Copy"), 0xf0c5, 0);
    mi("c-paste", _("Paste"), 0xf0ea, 0);
    mi("", "", 0, 0);
    mi("c-hide", _("Hidden slide"), 0xf070, cur()->hidden);
    mi("c-show", _("Present from this slide"), 0xf04b, 0);
    menu_open(x, y, 200);
    return;
  }
  if (D->edit ? has_tsel(D) : D->nsel) {
    mi("c-cut", _("Cut"), 0xf0c4, 0);
    mi("c-copy", _("Copy"), 0xf0c5, 0);
  }
  mi("c-paste", _("Paste"), 0xf0ea, 0);
  if (s) {
    if (!D->edit && s->kind == K_SHAPE) mi("c-edittext", _("Edit text"), 0xf246, 0);
    mi("", "", 0, 0);
    if (s->tb && D->edit) {
      mi("t-0", _("Insert rows above"), 0xf062, 0);
      mi("t-1", _("Insert Row Below"), 0xf063, 0);
      mi("t-2", _("Insert columns left"), 0xf060, 0);
      mi("t-3", _("Insert Column Right"), 0xf061, 0);
      mi("t-4", _("Delete rows"), 0, 0);
      mi("t-5", _("Delete columns"), 0, 0);
      mi("", "", 0, 0);
    }
    if (s->ch) mi("c-chdata", _("Edit data…"), 0xf0ce, 0);
    if (s->kind == K_PIC) mi("c-crop", _("Adjust picture…"), 0xf125, 0);
    mi("z:0", _("Bring to Front"), 0xf0d8, 0);
    mi("z:1", _("Send to Back"), 0xf0d7, 0);
    if (D->nsel > 1) mi("c-group", _("Group"), 0xf247, 0);
    if (s->grp) mi("c-ungroup", _("Ungroup"), 0xf248, 0);
    mi("c-link", _("Link…"), 0xf0c1, 0);
    mi("c-geom", _("Position and size…"), 0xf545, 0);
    mi("c-alt", _("Alt text…"), 0xf29a, 0);
    mi("c-del", _("Delete"), 0xf2ed, 0);
  } else {
    mi("", "", 0, 0);
    mi("c-all", _("Select all"), 0xf247, 0);
    mi("p-bg2", _("Background colour…"), 0xf575, 0);
    mi("c-addslide", _("New slide"), 0xf055, 0);
    mi("c-show", _("Present from this slide"), 0xf04b, 0);
  }
  menu_open(x, y, 200);
}

/* ── dialogs ───────────────────────────────────────────────────────── */
enum { DL_NONE, DL_INFO, DL_SAVE, DL_LOST, DL_TABLE, DL_LINK, DL_FOOTER, DL_SIZE, DL_TITLE, DL_GEOM, DL_FILL, DL_HEX, DL_CROP, DL_ALT, DL_CHART, DL_CHTITLE, DL_FILES };
static int g_dlg, g_seg[4], g_fillbg, g_pdfnotes;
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
static void dlg_num(Buf *o, const char *label, const char *id, double v) {
  char t[32];
  snprintf(t, sizeof t, "%.4g", v);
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
  buf_str(o, "<div class=\"dr\">");
  if (mid) buf_fmt(o, "<div class=\"btn\" id=\"d-mid\" onclick=\"cmd\">%s</div>", mid);
  if (kind != DL_INFO) buf_str(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">Cancel</div>");
  if (ok) buf_fmt(o, "<div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div>", ok);
  buf_str(o, "</div>");
  g_dlg = kind;
  html(E_DLG, o->p);
  free(o->p);
  if (kind == DL_CHART) luna_add_class(g_el[E_DLG], "wide");
  else luna_remove_class(g_el[E_DLG], "wide");
  show(E_BACK, 1);
  luna_focus_element(focus ? by_id(focus) : -1);
  redraw();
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
    char t[900];
    e = s + strcspn(s, "\n");
    snprintf(t, sizeof t, "%.*s", (int)(e - s), s);
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, t);
    buf_str(&o, "</div>");
  }
  dlg_open(DL_INFO, &o, "OK", NULL, NULL);
}
#define CM 28.3465
#define GR 24
#define GC 8
static int cur_link(void) {
  Shape *s = first_sel();
  if (D->edit) return cur_fmt(D).link;
  return s ? s->link : 0;
}
static void chart_grid(const Chart *c) {                                         /* the numbers behind a chart, as input fields */
  Buf o = {0};
  int r, k, R = MIN(c->nc + 1, GR), C = MIN(c->ns + 1, GC);
  char t[40];
  dlg_head(&o, _("Chart data"));
  buf_str(&o, "<div class=\"dl\">The first row holds the names of the series, the first column those of the items. You can also paste a range copied from a spreadsheet.</div><div class=\"list grid\">");
  for (r = 0; r < R; r++) {
    buf_str(&o, "<div class=\"gr\">");
    for (k = 0; k < C; k++) {
      double v = r && k ? c->v[(k - 1) * c->nc + r - 1] : 0;
      if (r && k) {
        if (isnan(v)) *t = 0;
        else snprintf(t, sizeof t, "%.10g", v);
      }
      buf_fmt(&o, "<input class=\"ci%s\" type=\"text\" id=\"g-%d-%d\" value=\"", r && k ? "" : " hd", r, k);
      hesc(&o, r && k ? t : r ? str_get(c->cname[r - 1]) : k ? str_get(c->sname[k - 1]) : "");
      buf_str(&o, "\">");
    }
    buf_str(&o, "</div>");
  }
  buf_str(&o, "</div><div class=\"segs\"><div class=\"seg\" id=\"gd-r1\" onclick=\"cmd\">Add row</div><div class=\"seg\" id=\"gd-r0\" onclick=\"cmd\">Delete rows</div><div class=\"seg\" id=\"gd-c1\" onclick=\"cmd\">Add column</div><div class=\"seg\" id=\"gd-c0\" onclick=\"cmd\">Delete columns</div><div class=\"seg\" id=\"gd-p\" onclick=\"cmd\">Paste</div></div>");
  dlg_open(DL_CHART, &o, "OK", NULL, "g-1-1");
}
static Chart *g_chart;                                                            /* the copy in the dialog */
static void chart_take(void) {
  Chart *c = g_chart;
  int r, k;
  char id[24];
  if (!c) return;
  for (r = 0; r < MIN(c->nc + 1, GR); r++) for (k = 0; k < MIN(c->ns + 1, GC); k++) {
      snprintf(id, sizeof id, "g-%d-%d", r, k);
      if (by_id(id) < 0) continue;
      const char *v = val(id);
      if (!r && k) c->sname[k - 1] = str_id(v);
      else if (r && !k) c->cname[r - 1] = str_id(v);
      else if (r && k) {
        char t[80], *q = t, *e;
        for (; *v && q < t + 70; v++) if (*v != ',') *q++ = *v;
        *q = 0;
        double x = strtod(t, &e);
        c->v[(k - 1) * c->nc + r - 1] = e == t || !isfinite(x) ? NAN : x;
      }
    }
}
static void chart_shape(int ns, int nc) {
  Chart *c = g_chart, *q;
  int i, k;
  ns = CLAMP(ns, 1, MAX(GC - 1, c->ns));
  nc = CLAMP(nc, 1, MAX(GR - 1, c->nc));
  q = chart_new(c->type, ns, nc);
  q->title = c->title;
  q->legend = c->legend;
  q->labels = c->labels;
  q->grid = c->grid;
  q->ink = c->ink;
  for (i = 0; i < ns; i++) {
    char t[40];
    snprintf(t, sizeof t, _("Series %d"), i + 1);
    q->sname[i] = i < c->ns ? c->sname[i] : str_id(t);
  }
  for (i = 0; i < nc; i++) {
    char t[40];
    snprintf(t, sizeof t, _("Item %d"), i + 1);
    q->cname[i] = i < c->nc ? c->cname[i] : str_id(t);
  }
  for (i = 0; i < ns; i++) for (k = 0; k < nc; k++) q->v[i * nc + k] = i < c->ns && k < c->nc ? c->v[i * c->nc + k] : NAN;
  chart_free(c);
  g_chart = q;
  chart_grid(q);
}
static void hex_of(char *o, Color c) {
  snprintf(o, 10, "#%06X", c == C_NONE ? 0xFFFFFFu : rgb(c));
}
static int hex_in(const char *id, Color old, Color *c) {
  char t[12];
  const char *v = val(id);
  char *e;
  unsigned long u;
  hex_of(t, old);
  if (!strcmp(t, v)) {
    *c = old;
    return 1;
  }
  if (*v == '#') v++;
  u = strtoul(v, &e, 16);
  if (e - v != 6 || *e) return 0;
  *c = (Color)u;
  return 1;
}
static void dlg_show(int k) {
  Buf o = {0};
  Shape *s = first_sel();
  char t[600], u[16];
  static const char *const no_yes[2] = { "None", "On" };
  if (k == DL_TABLE) {
    dlg_head(&o, _("Insert table"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Row count"), "d-a", 4);
    dlg_num(&o, _("Column count"), "d-b", 3);
    buf_str(&o, "</div>");
    dlg_open(k, &o, _("Insert"), NULL, "d-a");
  }
  else if (k == DL_LINK) {
    int l = cur_link(), i;
    if (!D->nsel) {
      toast(_("Select a shape or text"));
      return;
    }
    snprintf(t, sizeof t, "%.500s", l ? str_get(l) : "https://");
    if (*t == '#') for (i = 0; i < D->s.n; i++) if (D->s.s[i]->id == atoi(t + 1)) {
          snprintf(t, sizeof t, "#%d", i + 1);
          break;
        }
    dlg_head(&o, _("Link"));
    dlg_in(&o, _("Address (URL) or slide number (e.g. #3)"), "d-a", t);
    dlg_open(k, &o, "OK", l ? _("Remove link") : NULL, "d-a");
  }
  else if (k == DL_FOOTER) {
    Slide *q = D->s.s[D->s.n - 1];
    int i, n = 0, d = 0;
    char *f = NULL;
    for (i = 0; i < q->n; i++) {
      if (q->s[i].ph == PH_NUM) n = 1;
      if (q->s[i].ph == PH_DATE) d = 1;
      if (q->s[i].ph == PH_FTR && !f) f = body_text(&q->s[i].b, (Pos) {
        0, 0
      }, body_end(&q->s[i].b));
    }
    dlg_head(&o, _("Footer and slide number"));
    buf_str(&o, "<div class=\"dl\">Slide number</div>");
    dlg_seg(&o, 0, n, no_yes, 2);
    buf_str(&o, "<div class=\"dl\">Today's date</div>");
    dlg_seg(&o, 1, d, no_yes, 2);
    dlg_in(&o, _("Footer text (empty = not shown)"), "d-a", f ? f : "");
    buf_str(&o, "<div class=\"dl\">Show on title slides</div>");
    dlg_seg(&o, 2, 0, no_yes, 2);
    free(f);
    dlg_open(k, &o, _("Apply to all"), NULL, NULL);
  }
  else if (k == DL_SIZE) {
    dlg_head(&o, _("Slide size (cm)"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Width"), "d-a", D->s.w / CM);
    dlg_num(&o, _("Height"), "d-b", D->s.h / CM);
    buf_str(&o, "</div>");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_TITLE) {
    dlg_head(&o, _("Title of the presentation"));
    dlg_in(&o, _("Used in the information of the file and of PDFs"), "d-a", str_get(D->s.title));
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_GEOM) {
    if (!s) {
      toast(_("Select a shape"));
      return;
    }
    dlg_head(&o, _("Position and size (cm)"));
    buf_str(&o, "<div class=\"cols\">");
    dlg_num(&o, _("Left"), "d-a", s->x / CM);
    dlg_num(&o, _("Top"), "d-b", s->y / CM);
    buf_str(&o, "</div><div class=\"cols\">");
    dlg_num(&o, _("Width"), "d-c", s->w / CM);
    dlg_num(&o, _("Height"), "d-d", s->h / CM);
    dlg_num(&o, _("Rotation (degrees)"), "d-e", s->rot);
    buf_str(&o, "</div>");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_FILL) {
    static const char *const ty[3] = { "Solid", "Linear", "Radial" };
    const Fill *f = g_fillbg ? &cur()->bg : s ? &s->fill : NULL;
    Fill d;
    memset(&d, 0, sizeof d);
    d.type = FI_LINEAR;
    d.n = 2;
    d.c[0] = TC(TC_A1);
    d.c[1] = TC(TC_A2);
    d.al[0] = d.al[1] = 1;
    d.ang = 45;
    if (!f) {
      toast(_("Select a shape"));
      return;
    }
    if (f->type == FI_NONE || f->type == FI_IMAGE || (g_fillbg && !cur()->has_bg)) f = &d;
    dlg_head(&o, g_fillbg ? _("Background fill") : _("Shape fill"));
    dlg_seg(&o, 0, f->type == FI_LINEAR ? 1 : f->type == FI_RADIAL ? 2 : 0, ty, 3);
    buf_str(&o, "<div class=\"cols\">");
    hex_of(u, f->c[0]);
    dlg_in(&o, _("Colour 1 (#RRGGBB)"), "d-a", u);
    hex_of(u, f->n > 1 ? f->c[f->n - 1] : TC(TC_A2));
    dlg_in(&o, _("Colour 2 (gradient)"), "d-b", u);
    buf_str(&o, "</div><div class=\"cols\">");
    dlg_num(&o, _("Angle (0 = right, 90 = down)"), "d-c", f->ang);
    dlg_num(&o, _("Opacity (%)"), "d-d", f->al[0] * 100);
    buf_str(&o, "</div>");
    dlg_open(k, &o, "OK", NULL, NULL);
  }
  else if (k == DL_HEX) {
    dlg_head(&o, _("More colours"));
    dlg_in(&o, _("Colour (#RRGGBB)"), "d-a", "#");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_CROP) {
    if (!s || s->kind != K_PIC) {
      toast(_("Select a picture"));
      return;
    }
    dlg_head(&o, _("Adjust picture"));
    buf_fmt(&o, "<div class=\"dl\">%s</div><div class=\"cols\">", _("Part to cut off (%)"));
    dlg_num(&o, _("Left"), "d-a", s->crop[0] * 100);
    dlg_num(&o, _("Top"), "d-b", s->crop[1] * 100);
    dlg_num(&o, _("Right"), "d-c", s->crop[2] * 100);
    dlg_num(&o, _("Bottom"), "d-d", s->crop[3] * 100);
    buf_str(&o, "</div>");
    dlg_num(&o, _("Opacity (%)"), "d-e", s->al * 100);
    dlg_open(k, &o, "OK", _("Replace picture"), NULL);
  }
  else if (k == DL_ALT) {
    if (!s) return;
    dlg_head(&o, _("Alt text"));
    dlg_in(&o, _("What the picture or shape shows (for screen readers)"), "d-a", str_get(s->alt));
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_CHTITLE) {
    if (!s || !s->ch) return;
    dlg_head(&o, _("Chart title"));
    dlg_in(&o, _("Empty = not shown"), "d-a", str_get(s->ch->title));
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_IMAGE, FK_SAVE };
static int g_fk, g_imgto;
static char g_fext[8];  /* g_imgto: 0 insert, 1 fill, 2 background, 3 replace */
static void run(const char *c);
static void sorter_set(int on) {
  g_sorter = on;
  g_sy = g_sx = 0;
  g_fit = 1;
  show(E_THUMBS, g_thumbs && !on);
  show(E_NOTES, g_notes && !on);
  g_follow = 1;
  ed_edit(D, 0, 0, 0, 0);
  touch();
}
static void set_deck(Deck *d, const char *path) {
  deck_free(D);
  D = d;
  thumbs_drop();
  snprintf(g_path, sizeof g_path, "%s", path);
  g_sx = g_sy = g_ty = g_ny = 0;
  g_fit = 1;
  g_asel = -1;
  changed();
  if (*d->lost) {
    char t[900];
    snprintf(t, sizeof t, _("This file has parts that bPre cannot handle.\nThey are lost or change their look when you save: %s\nTo keep the original, save under another name."), d->lost);
    info(_("Some parts could not be read"), t);
  }
}
static void use_image(const char *path) {
  size_t n;
  unsigned char *b = file_read(path, &n);
  int id = b ? image_add(b, n) : 0, i;
  Image *im = id ? image_get(id) : NULL;
  Slide *s;
  free(b);
  if (!im) {
    info(_("The picture cannot be used"), _("Choose a PNG, JPEG, GIF or BMP picture."));
    return;
  }
  if (!g_imgto) {
    float w = (float)im->w * .75f, h = (float)im->h * .75f, k = fminf(1, fminf(D->s.w * .75f / w, D->s.h * .75f / h));
    Shape a;
    w *= k;
    h *= k;
    a = shape_make(K_PIC, G_RECT, (D->s.w - w) / 2, (D->s.h - h) / 2, w, h);
    a.img = id;
    ed_insert(D, a);
    changed();
    return;
  }
  Fill f;
  memset(&f, 0, sizeof f);
  f.type = FI_IMAGE;
  f.n = 1;
  f.img = id;
  f.al[0] = 1;
  deck_begin(D, 0);
  s = slide_w(D, D->s.cur);
  if (g_imgto == 2) {
    s->bg = f;
    s->has_bg = 1;
  }
  else for (i = 0; i < s->n; i++) if (sel_has(D, s->s[i].id)) {
        if (g_imgto == 1 && s->s[i].kind == K_SHAPE) s->s[i].fill = f;
        if (g_imgto == 3 && s->s[i].kind == K_PIC) {
          Shape *a = &s->s[i];
          float h = a->w * (float)im->h / (float)im->w;
          a->img = id;
          memset(a->crop, 0, sizeof a->crop);
          a->y += (a->h - h) / 2;
          a->h = h;
        }
      }
  changed();
}
static int ext_in(const char *p, const char *list) {
  char x[12];
  int i;
  const char *q = path_ext(p), *f;
  for (i = 0; q[i] && i < 10; i++) x[i] = (char)(q[i] | 32);
  x[i] = 0;
  if (!i) return 0;
  f = strstr(list, x);
  return f && (f == list || f[-1] == ' ') && (f[i] == ' ' || !f[i]);
}
static int is_image(const char *p) {
  return ext_in(p, "png jpg jpeg gif bmp");
}
static int is_deck(const char *p) {
  return ext_in(p, "pptx ppsx potx txt md");
}
static void open_file(const char *path) {
  char err[300], p[1024];
  snprintf(p, sizeof p, "%s", path);
  Deck *d = deck_open(p, err, sizeof err);
  if (d) set_deck(d, ext_in(p, "pptx") ? p : "");
  else info(_("Cannot open"), err);
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int image), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = image ? 'image/*' : '.pptx,.ppsx,.potx,.txt,.md';
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_IMAGE ? "image" : "open", p);
  post(c);
}
EMSCRIPTEN_KEEPALIVE void web_unfull(void);
#endif
static int save_to(const char *path) {
  char err[300], p[1100];
  int pptx, ok;
  snprintf(p, sizeof p, *path_ext(path) ? "%s" : "%s.pptx", path);
  pptx = ext_in(p, "pptx");
  if (g_pdfnotes && ext_in(p, "pdf")) {
    Buf b = {0};
    pdf_write(D, 1, &b);
    ok = file_write(p, b.p, b.n);
    free(b.p);
    if (!ok) snprintf(err, sizeof err, _("The file cannot be written."));
  }
  else ok = deck_save(D, p, err, sizeof err);
  g_pdfnotes = 0;
  if (!ok) {
    info(_("Cannot save"), err);
    return 0;
  }
#ifdef __EMSCRIPTEN__
  web_download(p);
#endif
  if (pptx) {
    snprintf(g_path, sizeof g_path, "%.1000s", p);
    deck_saved(D);
    D->lost[0] = 0;
  }
  toast(ext_in(p, "pdf") ? _("Exported as PDF") : _("Saved"));
  touch();
  return 1;
}
#ifndef _WIN32
static char g_files[500][256];
static int g_nfiles;
static void files_dialog(const char *name) {                                    /* our own file browser, where the system has none for us */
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
    if (dir || (g_fk == FK_IMAGE ? is_image(p) : is_deck(p))) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  dlg_head(&o, g_fk == FK_SAVE ? _("Save as") : g_fk == FK_IMAGE ? _("Choose a picture") : _("Open"));
  buf_str(&o, "<div class=\"dl\" translate=\"no\">");
  hesc(&o, g_dir);
  buf_fmt(&o, "</div><div class=\"list\"><div class=\"mi\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>Up one folder</span></div>", ic(0xf062));
  for (i = 0; i < g_nfiles; i++) {
    buf_fmt(&o, "<div class=\"mi\" id=\"f-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span translate=\"no\">", i, ic(g_files[i][strlen(g_files[i]) - 1] == '/' ? 0xf07b : 0xf15b));
    hesc(&o, g_files[i]);
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  if (g_fk == FK_SAVE) dlg_in(&o, _("File name"), "d-a", name);
  dlg_open(DL_FILES, &o, g_fk == FK_SAVE ? _("Save") : NULL, NULL, g_fk == FK_SAVE ? "d-a" : NULL);
}
#endif
static void picked(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_SAVE ? "saveas" : g_fk == FK_IMAGE ? "image" : "open", p);
  run(c);
}
static void ask_file(int kind, const char *ext) {
  char name[400];
  char *dot;
  g_fk = kind;
  snprintf(g_fext, sizeof g_fext, "%s", ext);
  snprintf(name, sizeof name, "%.300s", *g_path ? base_name(g_path) : *str_get(D->s.title) ? str_get(D->s.title) : _("Presentation"));
  if ((dot = strrchr(name, '.')) && dot != name) *dot = 0;
  for (dot = name; *dot; dot++) if (strchr("/\\:*?\"<>|", *dot)) *dot = '_';
  if (kind == FK_SAVE) {
    strcat(name, ".");
    strcat(name, ext);
  }
#if MAC
  if (!getenv("BPRE_FILES")) {
    NSSavePanel *p = kind == FK_SAVE ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = kind == FK_SAVE ? @[ [NSString stringWithUTF8String:ext] ] : kind == FK_IMAGE ? @[ @"png", @"jpg", @"jpeg", @"gif", @"bmp" ] : @[ @"pptx", @"ppsx", @"potx", @"txt", @"md" ];
#pragma clang diagnostic pop
    if (kind == FK_SAVE) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
    if ([p runModal] == NSModalResponseOK && p.URL) picked(p.URL.fileSystemRepresentation);
    else g_pdfnotes = 0;
    return;
  }
#endif
#ifdef _WIN32
  wchar_t f[1024], we[8];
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
  o.lpstrFilter = kind == FK_IMAGE ? L"Images\0*.png;*.jpg;*.jpeg;*.gif;*.bmp\0" : kind == FK_SAVE ? L"All files\0*.*\0" : L"Presentations\0*.pptx;*.ppsx;*.potx;*.txt;*.md\0All files\0*.*\0";
  ok = kind == FK_SAVE ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
  if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
  else g_pdfnotes = 0;
#elif defined(__EMSCRIPTEN__)
  if (kind == FK_SAVE) {
    char p[500];
    snprintf(p, sizeof p, "/%s", name);
    picked(p);
  }
  else web_open(kind == FK_IMAGE);
#else
  files_dialog(name);
#endif
}
static int guard(const char *then) {                                            /* 1 = go ahead, 0 = asked first */
  Buf o = {0};
  if (!deck_dirty(D)) return 1;
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_head(&o, _("Save changes?"));
  buf_fmt(&o, "<div class=\"dm\">%s", _("If you do not save, your changes to “"));
  hesc(&o, *g_path ? base_name(g_path) : _("Untitled presentation"));
  buf_fmt(&o, "%s</div>", _("” are lost."));
  dlg_open(DL_SAVE, &o, _("Save"), _("Don't save"), NULL);
  return 0;
}
static int save(void) {
  if (!*g_path) {
    ask_file(FK_SAVE, "pptx");
    return *g_path && !deck_dirty(D);
  }
  if (*D->lost) {
    Buf o = {0};
    dlg_head(&o, _("Overwriting would lose some parts"));
    buf_str(&o, "<div class=\"dm\">");
    hesc(&o, D->lost);
    buf_str(&o, "</div>");
    dlg_open(DL_LOST, &o, _("Save under another name"), _("Overwrite"), NULL);
    return 0;
  }
  return save_to(g_path);
}
static void show_to(int i, int with, int last);
static int show_on(void);
static void open_url(const char *u) {
  if (*u == '#') {
    int i, id = atoi(u + 1);
    for (i = 0; i < D->s.n; i++) if (D->s.s[i]->id == id) {
        if (show_on()) show_to(i, 1, 0);
        else {
          D->s.cur = i;
          sel_clear(D);
          changed();
        }
        return;
      }
    toast(_("The target of the link was not found"));
    return;
  }
  if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8) && strncmp(u, "mailto:", 7)) {
    toast(_("Links of this kind cannot be opened"));  /* a deck must not start programs */
    return;
  }
#if MAC
  [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:[NSString stringWithUTF8String:u]]];
#elif defined(__APPLE__)
  [[UIApplication sharedApplication] openURL:[NSURL URLWithString:[NSString stringWithUTF8String:u]] options:@ {} completionHandler:nil];
#elif defined(_WIN32)
  wchar_t w[2048];
  if (MultiByteToWideChar(CP_UTF8, 0, u, -1, w, 2048)) ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__EMSCRIPTEN__)
  EM_ASM({ window.open(UTF8ToString($0), '_blank', 'noopener'); }, u);
#elif defined(__ANDROID__)
  luna_clipboard_set(u);
  toast(_("Copied the link"));
#else
  if (!fork()) {
    execlp("xdg-open", "xdg-open", u, (char *)NULL);
    _exit(1);
  }
#endif
}
/* ── the slide show ────────────────────────────────────────────────── */
/* A slide is drawn once into textures: what never moves is merged, every animated shape or paragraph has a layer. */
typedef struct {
  unsigned tex;
  float x, y, w, h, px, py;
  int id, grp, para;
  Rect box;
  float rot;
} Layer;     /* slide units; px, py: turning point */
typedef struct {
  Layer *l;
  int n, idx;
} Set;
typedef struct {
  int slide, n;
  float *p;
  uint32_t c;
  float w;
} Ink;
enum { PEN_NONE, PEN_DRAW, PEN_LASER, PEN_ERASE };
static struct {
  int on, preview, pres, idx, step, black, tool, ended, digits, morph, full, drawing;
  double t0, tr0, shown, begun, moved;
  float dur;
  Trans tr;
  Set cur, old;
  unsigned ta, tb;
  Ink *ink;
  int nink;
  Rect area;
  double mx, my;
} S;

static void set_free(Set *s) {
  int i;
  for (i = 0; i < s->n; i++) tex_free(s->l[i].tex);
  free(s->l);
  memset(s, 0, sizeof *s);
  s->idx = -1;
}
static int show_w(void) {
  float k = fminf((float)g_fw / D->s.w, (float)g_fh / D->s.h) * D->s.w;
  return (int)CLAMP(k, 320, 1920);
}
/* The picture so far becomes a layer cut to what is drawn; the canvas is clear again afterwards. */
static void layer_cut(Set *s, uint8_t *px, int W, int H, float k, Layer q, int whole) {
  int y, x0 = W, y0 = H, x1 = -1, y1 = -1, w, h;
  uint8_t *o;
  for (y = 0; y < H; y++) {
    const uint32_t *r = (const uint32_t *)(void *)(px + (size_t)y * (size_t)W * 4);
    int a = 0, b = W - 1;
    while (a < W && !r[a]) a++;
    if (a == W) continue;
    while (!r[b]) b--;
    x0 = MIN(x0, a);
    x1 = MAX(x1, b);
    y0 = MIN(y0, y);
    y1 = y;
  }
  if (x1 < 0) {
    if (!whole) return;
    x0 = y0 = 0;
    x1 = y1 = 0;
  }
  x0 = MAX(x0 - 1, 0);
  y0 = MAX(y0 - 1, 0);
  x1 = MIN(x1 + 1, W - 1);
  y1 = MIN(y1 + 1, H - 1);
  w = x1 - x0 + 1;
  h = y1 - y0 + 1;
  o = xrealloc(NULL, (size_t)w * (size_t)h * 4);
  for (y = 0; y < h; y++) {
    uint8_t *r = px + ((size_t)(y + y0) * (size_t)W + (size_t)x0) * 4;
    memcpy(o + (size_t)y * (size_t)w * 4, r, (size_t)w * 4);
    memset(r, 0, (size_t)w * 4);
  }
  q.tex = tex_new(o, w, h);
  free(o);
  q.x = (float)x0 / k;
  q.y = (float)y0 / k;
  q.w = (float)w / k;
  q.h = (float)h / k;
  s->l = xrealloc(s->l, sizeof(Layer) * (size_t)(s->n + 1));
  s->l[s->n++] = q;
}
static void set_build(Set *s, int idx, int split) {                              /* split: a layer for every shape */
  const Slide *sl = D->s.s[idx];
  int W = show_w(), H = (int)((float)W * D->s.h / D->s.w + .5f), i, k, open = 1;
  float z = (float)W / D->s.w;
  Dev d;
  Layer still, q;
  memset(s, 0, sizeof *s);
  s->idx = idx;
  memset(&d, 0, sizeof d);
  d.w = W;
  d.h = H;
  d.px = xalloc((size_t)W * (size_t)H * 4);
  d.m = (Mat) {
    z, 0, 0, z, 0, 0
  };
  memset(&still, 0, sizeof still);
  still.para = -9;
  draw_back(&d, &D->s, sl, idx + 1);
  if (split) {
    layer_cut(s, d.px, W, H, z, still, 1);
    open = 0;
  }
  for (i = 0; i < sl->n; i++) {
    const Shape *a = &sl->s[i];
    int whole = anim_targets(sl, a->id, a->grp, -1), paras = !split && a->kind == K_SHAPE && anim_targets(sl, a->id, a->grp, -2);
    Rect b = shape_box(a);
    if (!whole && !paras && !split) {
      draw_shape(&d, &D->s, sl, a, idx + 1, 0, -1);
      open = 1;
      continue;
    }
    if (open && (whole || split)) {
      layer_cut(s, d.px, W, H, z, still, 0);
      open = 0;
    }
    memset(&q, 0, sizeof q);
    q.id = a->id;
    q.grp = a->grp;
    q.para = -1;
    q.box = (Rect) {
      a->x, a->y, a->w, a->h
    };
    q.rot = a->rot;
    q.px = b.x + b.w / 2;
    q.py = b.y + b.h / 2;
    if (a->grp && anim_targets(sl, 0, a->grp, -1)) {
      float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
      for (k = 0; k < sl->n; k++) if (sl->s[k].grp == a->grp) {
          Rect g = shape_box(&sl->s[k]);
          x0 = fminf(x0, g.x);
          y0 = fminf(y0, g.y);
          x1 = fmaxf(x1, g.x + g.w);
          y1 = fmaxf(y1, g.y + g.h);
        }
      q.px = (x0 + x1) / 2;
      q.py = (y0 + y1) / 2;
    }
    draw_shape(&d, &D->s, sl, a, idx + 1, paras ? DR_NOTEXT : 0, -1);
    if (whole || split) layer_cut(s, d.px, W, H, z, q, 0);
    else open = 1;
    if (paras) {
      if (open) {
        layer_cut(s, d.px, W, H, z, still, 0);
        open = 0;
      }
      for (k = 0; k < a->b.n; k++) {
        draw_shape(&d, &D->s, sl, a, idx + 1, 0, k);
        q.para = k;
        layer_cut(s, d.px, W, H, z, q, 0);
      }
    }
  }
  if (open) layer_cut(s, d.px, W, H, z, still, 0);
  free(d.px);
}
static void layer_quad(const Layer *l, Rect A, float k, AState st) {             /* A: the slide in device pixels, k: pixels per unit */
  float u0 = 0, v0 = 0, u1 = 1, v1 = 1, c = cosf(st.rot * PI_F / 180) * st.sc, n = sinf(st.rot * PI_F / 180) * st.sc;
  Mat m;
  if (!st.vis || st.al <= .002f || st.c1 <= st.c0) return;
  if (st.c0 > 0 || st.c1 < 1) switch (st.cdir & 3) {
    case DIR_R:
      u0 = st.c0;
      u1 = st.c1;
      break;
    case DIR_L:
      u0 = 1 - st.c1;
      u1 = 1 - st.c0;
      break;
    case DIR_D:
      v0 = st.c0;
      v1 = st.c1;
      break;
    default:
      v0 = 1 - st.c1;
      v1 = 1 - st.c0;
    }
  m = (Mat) {
    c, n, -n, c, l->px + st.dx * D->s.w, l->py + st.dy * D->s.h
  };
  m = mat_mul((Mat) {
    k, 0, 0, k, A.x, A.y
  }, m);
  mtex(m, l->tex, l->x + l->w * u0 - l->px, l->y + l->h * v0 - l->py, l->w * (u1 - u0), l->h * (v1 - v0), u0, v0, u1, v1, st.al);
}
static void set_draw(const Set *s, int step, float t, Rect A) {
  const Slide *sl = s->idx >= 0 && s->idx < D->s.n ? D->s.s[s->idx] : NULL;
  int i;
  AState one = { 1, 1, 0, 0, 1, 0, 0, 1, DIR_R };
  if (!sl) return;
  for (i = 0; i < s->n; i++) layer_quad(&s->l[i], A, A.w / D->s.w, s->l[i].para == -9 ? one : anim_state(sl, s->l[i].id, s->l[i].grp, s->l[i].para, step, t));
}
static unsigned set_picture(const Set *s, int step, float t) {                   /* a whole slide as one texture; rows run bottom-up */
  unsigned tex, fbo;
  int fw = g_fw, fh = g_fh, W = show_w(), H = (int)((float)W * D->s.h / D->s.w + .5f);
  GLint old = 0;
  flush();
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &old);
  tex = tex_new(NULL, W, H);
  glGenFramebuffers_(1, &fbo);
  glBindFramebuffer_(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glViewport(0, 0, W, H);
  luna_p_glClearColor(0, 0, 0, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  g_fw = W;
  g_fh = H;
  set_draw(s, step, t, (Rect) {
    0, 0, (float)W, (float)H
  });
  flush();
  g_fw = fw;
  g_fh = fh;
  glBindFramebuffer_(GL_FRAMEBUFFER, (unsigned)old);
  glDeleteFramebuffers_(1, &fbo);
  luna_p_glViewport(0, 0, fw, fh);
  return tex;
}
static void part(unsigned t, Rect A, float x0, float y0, float x1, float y1, float ox, float oy, float al) {
  if (x1 > x0 && y1 > y0) mtex(mat_id(), t, A.x + A.w * (x0 + ox), A.y + A.h * (y0 + oy), A.w * (x1 - x0), A.h * (y1 - y0), x0, 1 - y0, x1, 1 - y1, al);
}
static float ease(float p) {
  return p < .5f ? 4 * p * p * p : 1 - powf(2 - 2 * p, 3) / 2;
}
static void morph_draw(Rect A, float p) {
  int i, k;
  float z = A.w / D->s.w;
  AState one = { 1, 1, 0, 0, 1, 0, 0, 1, DIR_R }, st;
  const Set *o = &S.old, *n = &S.cur;
  const Slide *so = D->s.s[o->idx], *sn = D->s.s[n->idx];
  if (o->n) layer_quad(&o->l[0], A, z, one);
  if (n->n) {
    st = one;
    st.al = p;
    layer_quad(&n->l[0], A, z, st);
  }
#define PAIR(x, sx, t, sy) (x->id == t->id || (shape_find(sx, x->id)->ph && shape_find(sy, t->id)->ph == shape_find(sx, x->id)->ph && shape_find(sy, t->id)->phx == shape_find(sx, x->id)->phx))
  for (i = 1; i < o->n; i++) {
    const Layer *a = &o->l[i];
    for (k = 1; k < n->n; k++) if (PAIR(a, so, (&n->l[k]), sn)) break;
    if (k == n->n) {
      st = one;
      st.al = fmaxf(1 - p * 2, 0);
      layer_quad(a, A, z, st);
    }
  }
  for (k = 1; k < n->n; k++) {
    const Layer *b = &n->l[k], *a = NULL;
    int q;
    for (i = 1; i < o->n; i++) if (PAIR(b, sn, (&o->l[i]), so)) {
        a = &o->l[i];
        break;
      }
    if (!a) {
      st = one;
      st.al = fmaxf(p * 2 - 1, 0);
      layer_quad(b, A, z, st);
      continue;
    }
    float dr = fmodf(b->rot - a->rot + 540, 360) - 180, rot = a->rot + dr * p, w = a->box.w + (b->box.w - a->box.w) * p, h = a->box.h + (b->box.h - a->box.h) * p, cx = a->box.x + a->box.w / 2, cy = a->box.y + a->box.h / 2;
    cx += (b->box.x + b->box.w / 2 - cx) * p;
    cy += (b->box.y + b->box.h / 2 - cy) * p;
    for (q = 0; q < 2; q++) {
      const Layer *l = q ? b : a;
      float al = q ? CLAMP(p * 1.6f - .3f, 0, 1) : p > .81f ? 0 : 1, r = (rot - l->rot) * PI_F / 180;
      Mat m = mat_mul((Mat) {
        z, 0, 0, z, A.x, A.y
      }, mat_mul((Mat) {
        cosf(r), sinf(r), -sinf(r), cosf(r), cx, cy
      }, (Mat) {
        l->box.w > 1 ? w / l->box.w : 1, 0, 0, l->box.h > 1 ? h / l->box.h : 1, 0, 0
      }));
      if (al > 0) mtex(m, l->tex, l->x - l->box.x - l->box.w / 2, l->y - l->box.y - l->box.h / 2, l->w, l->h, 0, 0, 1, 1, al);
    }
  }
}
static void trans_draw(Rect A, float p) {
  static const float mx[4] = { -1, 0, 1, 0 }, my[4] = { 0, -1, 0, 1 };
  int d = S.tr.dir & 3, i, j;
  float q = ease(p);
  if (S.morph) {
    morph_draw(A, q);
    return;
  }
  switch (S.tr.type) {
  case TR_PUSH:
    part(S.ta, A, 0, 0, 1, 1, mx[d] * q, my[d] * q, 1);
    part(S.tb, A, 0, 0, 1, 1, mx[d] * (q - 1), my[d] * (q - 1), 1);
    break;
  case TR_COVER:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    part(S.tb, A, 0, 0, 1, 1, mx[d] * (q - 1), my[d] * (q - 1), 1);
    break;
  case TR_UNCOVER:
    part(S.tb, A, 0, 0, 1, 1, 0, 0, 1);
    part(S.ta, A, 0, 0, 1, 1, mx[d] * q, my[d] * q, 1);
    break;
  case TR_WIPE:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    part(S.tb, A, d == DIR_L ? 1 - q : 0, d == DIR_U ? 1 - q : 0, d == DIR_R ? q : 1, d == DIR_D ? q : 1, 0, 0, 1);
    break;
  case TR_SPLIT:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    part(S.tb, A, .5f - q / 2, 0, .5f + q / 2, 1, 0, 0, 1);
    break;
  case TR_ZOOM: {
    float z = .4f + .6f * q;
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    mtex(mat_id(), S.tb, A.x + A.w * (1 - z) / 2, A.y + A.h * (1 - z) / 2, A.w * z, A.h * z, 0, 1, 1, 0, fminf(p * 2, 1));
    break;
  }
  case TR_DISSOLVE:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    for (j = 0; j < 27; j++) for (i = 0; i < 48; i++) {
        unsigned h = (unsigned)(i * 7919 + j * 104729 + 13) * 2654435761u;
        if ((float)(h >> 16) / 65536 < p) part(S.tb, A, (float)i / 48, (float)j / 27, (float)(i + 1) / 48, (float)(j + 1) / 27, 0, 0, 1);
      }
    break;
  case TR_BLINDS:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    for (i = 0; i < 10; i++) part(S.tb, A, (float)i / 10, 0, ((float)i + q) / 10, 1, 0, 0, 1);
    break;
  case TR_CLOCK: {
    int n = (int)(q * 90) + 1;
    float cx = A.x + A.w / 2, cy = A.y + A.h / 2, R = hypotf(A.w, A.h);
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    for (i = 0; i < n; i++) {
      float a0 = q * 2 * PI_F * (float)i / (float)n, a1 = q * 2 * PI_F * (float)(i + 1) / (float)n, P[6] = { cx, cy, cx + R * sinf(a0), cy - R * cosf(a0), cx + R * sinf(a1), cy - R * cosf(a1) }, uv[6];
      for (j = 0; j < 3; j++) {
        uv[j * 2] = (P[j * 2] - A.x) / A.w;
        uv[j * 2 + 1] = 1 - (P[j * 2 + 1] - A.y) / A.h;
      }
      ttri(S.tb, P, uv);
    }
    break;
  }
  default:
    part(S.ta, A, 0, 0, 1, 1, 0, 0, 1);
    part(S.tb, A, 0, 0, 1, 1, 0, 0, p);
  }
}

/* ── going through the slides ──────────────────────────────────────── */
static void full_screen(int on) {
  if (S.full == on || *g_shot) return;
  S.full = on;
#if MAC
  {
    NSWindow *w = (__bridge NSWindow *)luna_app_native_handle();
    if (w && !!(w.styleMask & NSWindowStyleMaskFullScreen) != on) [w toggleFullScreen:nil];
  }
#elif defined(_WIN32)
  {
    static WINDOWPLACEMENT wp = { sizeof wp };
    static LONG_PTR st;
    HWND w = luna_app_native_handle();
    if (on) {
      MONITORINFO mi = { sizeof mi };
      st = GetWindowLongPtrW(w, GWL_STYLE);
      GetWindowPlacement(w, &wp);
      GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
      SetWindowLongPtrW(w, GWL_STYLE, st & ~(LONG_PTR)WS_OVERLAPPEDWINDOW);
      SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    else {
      SetWindowLongPtrW(w, GWL_STYLE, st);
      SetWindowPlacement(w, &wp);
      SetWindowPos(w, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
  }
#elif defined(__EMSCRIPTEN__)
  if (on) EM_ASM({ const e = document.documentElement; if (e.requestFullscreen) e.requestFullscreen().catch(() => {}); if (!Module.fsw) {
  Module.fsw = 1;
  document.addEventListener('fullscreenchange', () => {
    if (!document.fullscreenElement) _web_unfull();
    });
  }
  });
  else EM_ASM({ if (document.fullscreenElement) document.exitFullscreen(); });
#else
  luna_platform_set_fullscreen(on);
#endif
}
static int next_slide(int i, int dir) {
  for (i += dir; i >= 0 && i < D->s.n; i += dir) if (!D->s.s[i]->hidden) return i;
  return -1;
}
static void trans_end(void) {
  set_free(&S.old);
  tex_free(S.ta);
  tex_free(S.tb);
  S.ta = S.tb = 0;
  S.tr0 = -1;
  S.morph = 0;
  S.t0 = S.shown = g_now;
}
static void show_text(void) {
  char t[80];
  if (!S.on || S.preview) return;
  snprintf(t, sizeof t, "%d / %d", S.idx + 1, D->s.n);
  set_txt("v-no", t);
  show(E_SEND, S.ended);
  g_pres_rev = 0;
}
static void show_to(int i, int with, int last) {                                /* last: with all animations done */
  const Slide *s;
  if (i < 0 || i >= D->s.n) return;
  if (S.tr0 >= 0) trans_end();
  s = D->s.s[i];
  S.ended = 0;
  S.black = 0;
  S.idx = i;
  S.step = last ? anim_steps(s) : 0;
  if (!S.preview) D->s.cur = i;
  if (with && s->tr.type && S.cur.n && s->tr.dur > .01f && glGenFramebuffers_) {
    S.tr = s->tr;
    S.dur = s->tr.dur;
    S.morph = s->tr.type == TR_MORPH;
    if (S.morph) {
      int k = S.cur.idx;
      set_free(&S.cur);
      set_build(&S.old, k, 1);
      set_build(&S.cur, i, 1);
    }
    else {
      S.old = S.cur;
      set_build(&S.cur, i, 0);
      S.ta = set_picture(&S.old, 9999, 1e6f);
      S.tb = set_picture(&S.cur, 0, 0);
    }
    S.tr0 = g_now = luna_platform_time();
  } else {
    set_free(&S.cur);
    set_build(&S.cur, i, 0);
    S.t0 = last ? -1e6 : (g_now = luna_platform_time());
    S.shown = g_now;
  }
  show_text();
  redraw();
}
static void show_next(void) {
  int n;
  if (S.ended) {
    post("v-end");
    return;
  }
  if (S.tr0 >= 0) {
    int m = S.morph;
    trans_end();
    if (m) {
      set_free(&S.cur);
      set_build(&S.cur, S.idx, 0);
    }
    redraw();
    return;
  }
  if (S.step < anim_steps(D->s.s[S.idx])) {
    S.step++;
    S.t0 = g_now;
    redraw();
    return;
  }
  if ((n = next_slide(S.idx, 1)) >= 0) show_to(n, 1, 0);
  else {
    S.ended = 1;
    show_text();
    redraw();
  }
}
static void show_prev(void) {
  int n;
  if (S.ended) {
    S.ended = 0;
    show_text();
    redraw();
    return;
  }
  if (S.tr0 >= 0) trans_end();
  if (S.step > 0) {
    S.step--;
    S.t0 = -1e6;
    redraw();
  }
  else if ((n = next_slide(S.idx, -1)) >= 0) show_to(n, 0, 1);
}
static void show_end(void) {
  int i;
  if (!S.on) return;
  if (S.tr0 >= 0) trans_end();
  set_free(&S.cur);
  set_free(&S.old);
  for (i = 0; i < S.nink; i++) free(S.ink[i].p);
  free(S.ink);
  S.ink = NULL;
  S.nink = 0;
  S.on = 0;
  if (!S.preview) {
    show(E_APP, 1);
    show(E_SBAR, 0);
    show(E_SEND, 0);
    show(E_PRES, 0);
    full_screen(0);
    sel_clear(D);
    g_fit = 1;
  }
  S.preview = 0;
  changed();
}
static void show_start(int i, int preview, int pres) {
  if (S.on) show_end();
  if (!D->s.n) return;
  ed_edit(D, 0, 0, 0, 0);
  if (!preview) {
    if (D->s.s[i]->hidden && next_slide(i, 1) >= 0) i = next_slide(i, 1);
  }
  double b = S.begun;
  memset(&S, 0, sizeof S);
  (void)b;
  S.on = 1;
  S.preview = preview;
  S.pres = pres;
  S.tr0 = -1;
  S.cur.idx = S.old.idx = -1;
  S.begun = S.moved = g_now = luna_platform_time();
  if (!preview) {
    menu_close();
    luna_focus_element(-1);
    show(E_APP, 0);
    show(E_PRES, pres);
    show(E_SBAR, 1);
    full_screen(1);
    for (int k = 0; k < 4; k++) set_cls((const char *const[]) {
      "v-pen", "v-laser", "v-erase", "v-black"
    }[k], 0);
    set_cls("v-pres", pres);
  }
  else if (D->s.s[i]->tr.type && preview == 1) {
    set_build(&S.cur, i > 0 ? i - 1 : i, 0);
  }
  show_to(i, preview == 1, 0);
  touch();
}
static void show_tool(int t) {
  S.tool = S.tool == t ? PEN_NONE : t;
  set_cls("v-pen", S.tool == PEN_DRAW);
  set_cls("v-laser", S.tool == PEN_LASER);
  set_cls("v-erase", S.tool == PEN_ERASE);
  redraw();
}
static void show_cmd(const char *c) {
  if (!strcmp(c, "next")) show_next();
  else if (!strcmp(c, "prev")) show_prev();
  else if (!strcmp(c, "end")) show_end();
  else if (!strcmp(c, "pen")) show_tool(PEN_DRAW);
  else if (!strcmp(c, "laser")) show_tool(PEN_LASER);
  else if (!strcmp(c, "erase")) show_tool(PEN_ERASE);
  else if (!strcmp(c, "black")) {
    S.black = S.black ? 0 : 1;
    set_cls("v-black", S.black);
    redraw();
  }
  else if (!strcmp(c, "pres")) {
    S.pres = !S.pres;
    show(E_PRES, S.pres);
    set_cls("v-pres", S.pres);
    g_pres_rev = 0;
    redraw();
  }
}
static int show_key(int key, int mods) {
  int n;
  (void)mods;
  if (key >= LUNA_KEY_0 && key <= LUNA_KEY_9) {
    S.digits = MIN(S.digits * 10 + key - LUNA_KEY_0, 99999);
    return 1;
  }
  n = S.digits;
  S.digits = 0;
  switch (key) {
  case LUNA_KEY_ESCAPE:
    show_end();
    break;
  case LUNA_KEY_ENTER:
  case LUNA_KEY_KP_ENTER:
    if (n) {
      show_to(CLAMP(n, 1, D->s.n) - 1, 0, 0);
      break;
    }
    show_next();
    break;
  case LUNA_KEY_RIGHT:
  case LUNA_KEY_DOWN:
  case LUNA_KEY_SPACE:
  case LUNA_KEY_PAGE_DOWN:
  case LUNA_KEY_N:
    show_next();
    break;
  case LUNA_KEY_LEFT:
  case LUNA_KEY_UP:
  case LUNA_KEY_PAGE_UP:
  case LUNA_KEY_BACKSPACE:
    show_prev();
    break;
  case LUNA_KEY_HOME:
    n = next_slide(-1, 1);
    if (n >= 0) show_to(n, 0, 0);
    break;
  case LUNA_KEY_END:
    n = next_slide(D->s.n, -1);
    if (n >= 0) show_to(n, 0, 0);
    break;
  case LUNA_KEY_B:
  case LUNA_KEY_PERIOD:
    show_cmd("black");
    break;
  case LUNA_KEY_W:
    S.black = S.black == 2 ? 0 : 2;
    redraw();
    break;
  case LUNA_KEY_P:
    show_cmd("pen");
    break;
  case LUNA_KEY_L:
    show_cmd("laser");
    break;
  case LUNA_KEY_E:
    show_cmd("erase");
    break;
  case LUNA_KEY_S:
    show_cmd("pres");
    break;
  }
  return 1;
}
static void show_pt(double x, double y, float *X, float *Y) {
  *X = ((float)x * g_px - S.area.x) * D->s.w / S.area.w;
  *Y = ((float)y * g_px - S.area.y) * D->s.h / S.area.h;
}
static int show_link(float x, float y) {
  const Slide *s = D->s.s[S.idx];
  int i, l = 0, aff, k;
  TBox t;
  for (i = s->n - 1; i >= 0 && !l; i--) {
    const Shape *a = &s->s[i];
    Mat m = mat_inv(mat_shape(a));
    float X, Y;
    mat_pt(&m, x, y, &X, &Y);
    if (X < 0 || Y < 0 || X > a->w || Y > a->h) continue;
    if (a->kind == K_SHAPE && body_len(&a->b) && shape_tbox(&D->s, a, 0, 0, S.idx + 1, &t)) {
      m = mat_inv(t.m);
      mat_pt(&m, x, y, &X, &Y);
      Pos p = tbox_hit(&D->s, &t, X, Y, S.idx + 1, &aff);
      const Para *q = &a->b.p[p.p];
      for (k = p.o - 1; k <= p.o; k++) if (k >= 0 && k < q->n && fmt_get(q->t[k].f)->link) {
          Rect r;
          tbox_caret(&D->s, &t, (Pos) {
            p.p, k
          }, 0, S.idx + 1, &r);
          if (Y >= r.y && Y <= r.y + r.h && X >= r.x - 4) l = fmt_get(q->t[k].f)->link;
        }
      tlay_free(t.lay);
    }
    if (!l) l = a->link;
  }
  if (l) open_url(str_get(l));
  return l != 0;
}
static void ink_add(float x, float y) {
  Ink *k;
  if (!S.nink) return;
  k = &S.ink[S.nink - 1];
  k->p = xrealloc(k->p, sizeof(float) * (size_t)(k->n + 1) * 2);
  k->p[k->n * 2] = x;
  k->p[k->n * 2 + 1] = y;
  k->n++;
}
static void ink_erase(float x, float y) {
  int i, k;
  for (i = 0; i < S.nink; i++) for (k = 0; k < S.ink[i].n; k++) if (S.ink[i].slide == S.idx && hypotf(S.ink[i].p[k * 2] - x, S.ink[i].p[k * 2 + 1] - y) < 14) {
        free(S.ink[i].p);
        S.ink[i] = S.ink[--S.nink];
        i--;
        break;
      }
}
static int show_button(int button, int action, double x, double y) {             /* 0 = for the buttons on the screen */
  float X, Y;
  S.moved = g_now;
  if (action == LUNA_RELEASE) {
    int d = S.drawing;
    S.drawing = 0;
    return d;
  }
  if (inside(el_box(g_el[E_SBAR]), x, y)) return 0;
  if (S.pres && !inside((Rect) {
  S.area.x / g_px, S.area.y / g_px, S.area.w / g_px, S.area.h / g_px
}, x, y)) return 0;
  show_pt(x, y, &X, &Y);
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    show_prev();
    return 1;
  }
  if (button != LUNA_MOUSE_BUTTON_LEFT) return 1;
  if (S.tool == PEN_DRAW) {
    S.ink = xrealloc(S.ink, sizeof(Ink) * (size_t)(S.nink + 1));
    S.ink[S.nink++] = (Ink) {
      S.idx, 0, NULL, g_pen_c, 3.5f
    };
    ink_add(X, Y);
    S.drawing = 1;
    redraw();
    return 1;
  }
  if (S.tool == PEN_ERASE) {
    ink_erase(X, Y);
    S.drawing = 1;
    redraw();
    return 1;
  }
  if (S.ended || !show_link(X, Y)) {
    if (D->s.s[S.idx]->tr.click || S.ended || S.step < anim_steps(D->s.s[S.idx])) show_next();
  }
  return 1;
}
static void show_move(double x, double y) {
  float X, Y;
  if (hypot(x - S.mx, y - S.my) > 1) S.moved = g_now;
  S.mx = x;
  S.my = y;
  show_pt(x, y, &X, &Y);
  if (S.drawing && S.tool == PEN_DRAW) ink_add(X, Y);
  else if (S.drawing && S.tool == PEN_ERASE) ink_erase(X, Y);
  redraw();
}
static int show_frame(void) {                                                    /* time passes; 1 = keep drawing */
  const Slide *s = D->s.s[S.idx];
  int busy = 0;
  float t;
  if (S.tr0 >= 0) {
    if (g_now - S.tr0 >= S.dur) {
      int m = S.morph;
      trans_end();
      if (m) {
        set_free(&S.cur);
        set_build(&S.cur, S.idx, 0);
        S.t0 = S.shown = luna_platform_time();
      }
    }
    return 1;
  }
  t = anim_len(s, S.step);
  busy = g_now - S.t0 < t + .05;
  if (S.ended || busy) return busy;
  if (S.preview) {
    if (g_now - S.t0 > t + .35) {
      if (S.step < anim_steps(s)) {
        S.step++;
        S.t0 = g_now;
      }
      else {
        show_end();
        return 1;
      }
    }
    return 1;
  }
  if (s->tr.after >= 0 && !S.black) {
    if (g_now - (S.step ? S.t0 : S.shown) >= fmaxf(s->tr.after, t)) show_next();
    return 1;
  }
  return 0;
}
static void show_draw(void) {
  Rect v = { 0, 0, (float)g_fw, (float)g_fh };
  float k, ratio = D->s.w / D->s.h;
  int i, j;
  if (S.preview) v = (Rect) {
    g_view.x * g_px, g_view.y * g_px, g_view.w * g_px, g_view.h * g_px
  };
  else if (S.pres) {
    v = el_box(by_id("pv-cur"));
    v = (Rect) {
      v.x * g_px, v.y * g_px, v.w * g_px, v.h * g_px
    };
  }
  if (!S.preview) rect(0, 0, (float)g_fw, (float)g_fh, S.pres ? 0x1B1F26 : 0, 1);
  if (S.preview) {
    S.area = (Rect) {
      slide_x() * g_px, slide_y() * g_px, D->s.w * Z() * g_px, D->s.h * Z() * g_px
    };
  }
  else if (v.w / v.h > ratio) {
    S.area.h = v.h;
    S.area.w = v.h * ratio;
  }
  else {
    S.area.w = v.w;
    S.area.h = v.w / ratio;
  }
  if (!S.preview) {
    S.area.x = v.x + (v.w - S.area.w) / 2;
    S.area.y = v.y + (v.h - S.area.h) / 2;
  }
  {
    Rect a = S.area;
    clip((Rect) {
      a.x / g_px, a.y / g_px, a.w / g_px, a.h / g_px
    });
    if (S.preview) {
      float x0 = fmaxf(a.x, v.x), y0 = fmaxf(a.y, v.y), x1 = fminf(a.x + a.w, v.x + v.w), y1 = fminf(a.y + a.h, v.y + v.h);
      clip((Rect) {
        x0 / g_px, y0 / g_px, (x1 - x0) / g_px, (y1 - y0) / g_px
      });
    }
  }
  if ((S.black || S.ended) && !S.pres) {
    rect(S.area.x, S.area.y, S.area.w, S.area.h, S.black == 2 ? 0xFFFFFF : 0, 1);
    noclip();
    return;
  }
  if (S.tr0 >= 0) trans_draw(S.area, CLAMP((float)(g_now - S.tr0) / S.dur, 0, 1));
  else set_draw(&S.cur, S.step, (float)(g_now - S.t0), S.area);
  k = S.area.w / D->s.w;
  for (i = 0; i < S.nink; i++) if (S.ink[i].slide == S.idx) {
      const Ink *q = &S.ink[i];
      float w = q->w * k;
      for (j = 0; j < q->n; j++) {
        float x = S.area.x + q->p[j * 2] * k, y = S.area.y + q->p[j * 2 + 1] * k;
        disc(x, y, w / 2, q->c, 1);
        if (j) seg(S.area.x + q->p[j * 2 - 2] * k, S.area.y + q->p[j * 2 - 1] * k, x, y, w, q->c, 1);
      }
    }
  if (S.tool == PEN_LASER) {
    float x = (float)S.mx * g_px, y = (float)S.my * g_px;
    disc(x, y, 13 * g_px, 0xFF2020, .22f);
    disc(x, y, 8 * g_px, 0xFF2020, .4f);
    disc(x, y, 4.5f * g_px, 0xFF4040, 1);
  }
  if (S.pres && (S.black || S.ended)) rect(S.area.x, S.area.y, S.area.w, S.area.h, 0, .6f);
  noclip();
  if (S.pres && !S.preview) {
    Rect b = el_box(by_id("pv-next"));
    int n = next_slide(S.idx, 1);
    if (n >= 0 && b.w > 20) {
      float w = fminf(b.w, b.h * ratio);
      unsigned t = thumb(n, (int)(w * g_px));
      if (t) mtex(mat_id(), t, b.x * g_px, b.y * g_px, w * g_px, w / ratio * g_px, 0, 0, 1, 1, 1);
    }
  }
}
static void show_ui(void) {                                                      /* clock, notes, and the bar that hides itself */
  static int sec = -1, bar = 1;
  int want = S.pres || S.ended || g_now - S.moved < 2.5;
  if (S.preview) return;
  if (!g_pres_rev) {
    sec = -1;
  }
  if (want != bar || !g_pres_rev) {
    bar = want;
    show(E_SBAR, want);
    redraw();
  }
  if (S.pres && sec != (int)(g_now - S.begun)) {
    char t[80];
    time_t now = time(NULL);
    struct tm *m = localtime(&now);
    sec = (int)(g_now - S.begun);
    snprintf(t, sizeof t, "%02d:%02d:%02d", sec / 3600, sec / 60 % 60, sec % 60);
    set_txt("pv-time", t);
    snprintf(t, sizeof t, "%d:%02d", m->tm_hour, m->tm_min);
    set_txt("pv-now", t);
    snprintf(t, sizeof t, _("Slide %d / %d   Clicks left: %d"), S.idx + 1, D->s.n, anim_steps(D->s.s[S.idx]) - S.step);
    set_txt("pv-no", t);
    redraw();
  }
  if (S.pres && g_pres_rev != D->s.s[S.idx]->rev) {
    Buf o = {0};
    const Body *b = &D->s.s[S.idx]->notes;
    int i;
    buf_str(&o, "");
    for (i = 0; i < b->n; i++) {
      char *q = body_text(b, (Pos) {
        i, 0
      }, (Pos) {
        i, b->p[i].n
      });
      buf_str(&o, "<div class=\"nt\" translate=\"no\">");
      hesc(&o, *q ? q : " ");
      buf_str(&o, "</div>");
      free(q);
    }
    if (!body_len(b)) buf_str(&o, "<div class=\"nt\">(no notes)</div>");
    int e = by_id("pv-notes");
    luna_dom_set_inner_html(e, o.p);
    free(o.p);
  }
  g_pres_rev = D->s.s[S.idx]->rev;
}
static int show_on(void) {
  return S.on && !S.preview;
}
#ifdef __EMSCRIPTEN__
void web_unfull(void) {
  S.full = 0;
  if (show_on()) post("v-end");
}
#endif

/* ── clipboard ─────────────────────────────────────────────────────── */
static void copy(void) {
  free(g_clip_text);
  free(g_ctext);
  g_clip_text = NULL;
  g_ctext = NULL;
  g_nctext = 0;
  clip_free(g_clip);
  g_clip = NULL;
  if (D->edit) {
    Pos a, b;
    int p, k;
    const Body *q = edit_body(D);
    if (!q || !has_tsel(D)) return;
    tsel(D, &a, &b);
    g_clip_text = body_text(q, a, b);
    for (p = a.p; p <= b.p; p++) {
      int k0 = p == a.p ? a.o : 0, k1 = p == b.p ? b.o : q->p[p].n;
      g_ctext = xrealloc(g_ctext, sizeof(Ch) * (size_t)(g_nctext + k1 - k0 + 1));
      for (k = k0; k < k1; k++) g_ctext[g_nctext++] = q->p[p].t[k];
      if (p < b.p) g_ctext[g_nctext++] = (Ch) {
        '\n', q->p[p].ef
      };
    }
  }
  else {
    Buf t = {0};
    int i;
    buf_str(&t, "");
    if (g_pane) {
      int n = D->nsel;
      D->nsel = 0;
      g_clip = clip_copy(D);
      D->nsel = n;
    }
    else if (D->nsel) g_clip = clip_copy(D);
    else {
      free(t.p);
      return;
    }
    if (g_clip->slide) buf_fmt(&t, _("[Slide %d]"), D->s.cur + 1);
    for (i = 0; i < g_clip->n; i++) if (shape_has_text(&g_clip->s[i])) {
        char *q = body_text(&g_clip->s[i].b, (Pos) {
          0, 0
        }, body_end(&g_clip->s[i].b));
        if (t.n) buf_str(&t, "\n");
        buf_str(&t, q);
        free(q);
      }
    if (!t.n) buf_str(&t, _("[Shape]"));
    g_clip_text = t.p;
  }
  if (g_clip_text) luna_clipboard_set(g_clip_text);
}
static void text_box(const char *s, float x, float y, float w) {
  Shape a = shape_make(K_SHAPE, G_RECT, x, y, w, 40);
  int i;
  a.fill.type = FI_NONE;
  a.b.anchor = AN_TOP;
  a.b.fit = FIT_SHAPE;
  for (i = 0; i < NLVL; i++) {
    a.b.lv[i].f.color = TC(TC_DK1);
    a.b.lv[i].f.size = 240;
    a.b.lv[i].p.align = AL_LEFT;
  }
  body_set(&a.b, s);
  {
    TBox t;
    if (shape_tbox(&D->s, &a, 0, 0, 1, &t)) {
      a.h = t.lay->h + a.b.ins[1] + a.b.ins[3];
      tlay_free(t.lay);
    }
  }
  ed_insert(D, a);
}
static void paste(int plain) {
  char *t = luna_clipboard_get();
  int own = g_clip_text && (!t || same_text(t, g_clip_text));
  static int n;
  static const Clip *was;
  if (own && g_clip && !(D->edit && plain)) {
    n = was == g_clip ? n + 1 : 1;
    was = g_clip;
    if (D->edit) ed_edit(D, 0, 0, 0, 0);
    ed_paste(D, g_clip, 14 * (float)n);
    if (t) luna_clipboard_free(t);
    changed();
    return;
  }
  if (own && g_ctext && D->edit && !plain) {
    ed_put(D, g_ctext, g_nctext);
    if (t) luna_clipboard_free(t);
    changed();
    return;
  }
#if MAC
  if (!t && !D->edit) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    NSData *g = [pb dataForType:NSPasteboardTypePNG], *tf = g ? nil : [pb dataForType:NSPasteboardTypeTIFF];
    if (tf) g = [[NSBitmapImageRep imageRepWithData:tf] representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
    int id = g ? image_add(g.bytes, g.length) : 0;
    if (id) {
      Image *im = image_get(id);
      float w = (float)im->w * .5f, h = (float)im->h * .5f, k = fminf(1, fminf(D->s.w * .75f / w, D->s.h * .75f / h));
      Shape a = shape_make(K_PIC, G_RECT, (D->s.w - w * k) / 2, (D->s.h - h * k) / 2, w * k, h * k);
      a.img = id;
      ed_insert(D, a);
      changed();
      return;
    }
  }
#endif
  if (t && *t) {
    if (D->edit) ed_text(D, t);
    else if (!g_pane) text_box(t, D->s.w * .2f, D->s.h * .3f, D->s.w * .6f);
    changed();
  }
  if (t) luna_clipboard_free(t);
}

/* ── find ──────────────────────────────────────────────────────────── */
static int g_find, g_case;
static void find_open(int on) {
  if (on && D->edit && has_tsel(D)) {
    Pos a, b;
    tsel(D, &a, &b);
    if (a.p == b.p) {
      char *t = body_text(edit_body(D), a, b);
      luna_set_value(by_id("q-a"), t);
      free(t);
    }
  }
  g_find = on;
  show(E_FIND, on);
  luna_focus_element(on ? by_id("q-a") : -1);
  touch();
}
static int find_go(int back) {
  char q[300];
  snprintf(q, sizeof q, "%s", val("q-a"));
  if (!*q) return 0;
  if (!deck_find(D, q, !g_case, back)) {
    toast(_("Not found"));
    return 0;
  }
  if (g_sorter) sorter_set(0);
  changed();
  return 1;
}
static void find_replace(int all) {
  char q[300], w[300], t[64];
  snprintf(q, sizeof q, "%s", val("q-a"));
  snprintf(w, sizeof w, "%s", val("q-b"));
  if (!*q) return;
  if (all) {
    snprintf(t, sizeof t, _("Replaced %d"), ed_replace_all(D, q, w, !g_case));
    toast(t);
    changed();
    return;
  }
  if (D->edit && has_tsel(D)) {
    Pos a, b;
    char *s;
    int i, same;
    tsel(D, &a, &b);
    s = body_text(edit_body(D), a, b);
    same = strlen(s) == strlen(q);
    for (i = 0; same && s[i]; i++) if (s[i] != q[i] && (g_case || (s[i] | 32) != (q[i] | 32) || !((s[i] | 32) >= 'a' && (s[i] | 32) <= 'z'))) same = 0;
    free(s);
    if (same) ed_text(D, w);
  }
  find_go(0);
}

/* ── commands ──────────────────────────────────────────────────────── */
#define EACH(a) deck_begin(D, 0); for (Slide *s_ = slide_w(D, D->s.cur); s_; s_ = NULL) for (int i_ = 0; i_ < s_->n; i_++) for (Shape *a = sel_has(D, s_->s[i_].id) ? &s_->s[i_] : NULL; a; a = NULL)
static void fmt_toggle(int mask) {
  Fmt c = cur_fmt(D), f = fmt_none();
  f.b = c.b == T_ON ? T_OFF : T_ON;
  f.i = c.i == T_ON ? T_OFF : T_ON;
  f.u = c.u == T_ON ? T_OFF : T_ON;
  f.s = c.s == T_ON ? T_OFF : T_ON;
  ed_fmt(D, &f, mask);
  changed();
}
static void set_align(int a) {
  PFmt p;
  memset(&p, 0, sizeof p);
  p.align = (int8_t)a;
  ed_pfmt(D, &p, P_ALIGN);
  changed();
}
static void set_size(float pt) {
  Fmt f = fmt_none();
  f.size = (uint16_t)(CLAMP(pt, 1, 800) * 10 + .5f);
  ed_fmt(D, &f, F_SIZE);
  changed();
}
static void size_step(int dir) {
  float s = (float)cur_fmt(D).size / 10;
  int i;
  if (dir > 0) {
    for (i = 0; i < COUNT(sizes); i++) if (sizes[i] > s + .1f) {
        set_size(sizes[i]);
        return;
      }
    set_size(s + 10);
  }
  else {
    for (i = COUNT(sizes) - 1; i >= 0; i--) if (sizes[i] < s - .1f) {
        set_size(sizes[i]);
        return;
      }
    set_size(s - 1);
  }
}
static Fill solid_fill(Color c) {
  Fill f;
  memset(&f, 0, sizeof f);
  f.type = c == C_NONE ? FI_NONE : FI_SOLID;
  f.n = 1;
  f.c[0] = c;
  f.al[0] = 1;
  return f;
}
static void set_color(Color c) {
  Fmt f = fmt_none();
  if (g_pal == 'p') {
    if (c != C_NONE) g_pen_c = c;
    touch();
    return;
  }
  if (g_pal != 'b' && !D->nsel && !D->edit) {
    toast(_("Select a shape"));
    return;
  }
  if (g_pal == 'c') {
    f.color = c;
    ed_fmt(D, &f, F_COLOR);
  }
  else if (g_pal == 'h') {
    f.hilite = c;
    ed_fmt(D, &f, F_HILITE);
  }
  else if (g_pal == 's') ed_cell_fill(D, c);
  else if (g_pal == 'b') {
    deck_begin(D, 0);
    Slide *s = slide_w(D, D->s.cur);
    s->has_bg = c != C_NONE;
    s->bg = solid_fill(c);
  }
  else if (g_pal == 'f') {
    EACH(a) if (a->kind == K_SHAPE) {
      float al = a->fill.type == FI_SOLID ? a->fill.al[0] : 1;
      a->fill = solid_fill(c);
      a->fill.al[0] = al;
    }
  }
  else {
    EACH(a) if (a->tb) {
      a->tb->border.on = c != C_NONE;
      if (c != C_NONE) a->tb->border.c = c;
    }
    else {
      a->line.on = c != C_NONE;
      if (c != C_NONE) {
        a->line.c = c;
        if (a->line.w < .1f) a->line.w = 1;
      }
    }
  }
  changed();
}
static void go_slide(int i) {
  if (i < 0 || i >= D->s.n) return;
  D->s.cur = i;
  sel_clear(D);
  g_asel = -1;
  g_ny = 0;
  if (!g_fit) g_sx = g_sy = 0;
  changed();
}
static void add_slide(int lay) {
  ed_slide_add(D, D->s.n ? D->s.cur + 1 : 0, lay);
  g_asel = -1;
  changed();
}
static void quit(void) {
  g_quit = 1;
  luna_platform_request_close();
}
static void anim_each(int what, float v) {                                       /* 0 start, 1 direction, 2 duration, 3 delay */
  Slide *s;
  int i, n = 0;
  if (!an_cur()) {
    toast(_("Select a shape with an animation"));
    return;
  }
  deck_begin(D, 0);
  s = slide_w(D, D->s.cur);
  for (i = 0; i < s->na; i++) {
    Anim *a = &s->an[i];
    int hit = g_asel >= 0 ? i == g_asel : 0, k;
    if (g_asel < 0) for (k = 0; k < D->nsel; k++) {
        Shape *q = shape_find(s, D->sel[k]);
        hit |= q && (q->id == a->target || (q->grp && q->grp == a->target));
      }
    if (!hit) continue;
    if (what == 0) {
      if (g_asel >= 0 || !n++ || a->para >= 0) a->start = (uint8_t)v;
      else a->start = ST_WITH;
    }
    else if (what == 1) a->dir = (uint8_t)v;
    else if (what == 2) a->dur = v;
    else a->delay = v;
  }
  changed();
}
static void anim_shift(int dir) {
  Slide *s;
  Anim t;
  int i = g_asel;
  if (i < 0) {
    Anim *a = an_cur();
    if (a) i = (int)(a - cur()->an);
  }
  if (i < 0 || i + dir < 0 || i + dir >= cur()->na) return;
  deck_begin(D, 0);
  s = slide_w(D, D->s.cur);
  t = s->an[i];
  s->an[i] = s->an[i + dir];
  s->an[i + dir] = t;
  g_asel = i + dir;
  changed();
}
static int g_bypara;
static void new_chart(int type) {
  static const char *const c[] = { "Jan", "Feb", "Mar", "Apr" }, *const n[] = { "Series 1", "Series 2", "Series 3" };
  static const double v[] = { 4.3, 2.5, 3.5, 4.5, 2.4, 4.4, 1.8, 2.8, 2, 2, 3, 5 };
  int ns = type >= CH_PIE ? 1 : 3, i;
  Chart *q = chart_new(type, ns, 4);
  Shape a = shape_make(K_CHART, G_RECT, D->s.w * .15f, D->s.h * .25f, D->s.w * .7f, D->s.h * .6f);
  for (i = 0; i < 4; i++) q->cname[i] = str_id(_(c[i]));
  for (i = 0; i < ns; i++) q->sname[i] = str_id(_(n[i]));
  memcpy(q->v, v, sizeof(double) * (size_t)(ns * 4));
  q->labels = type >= CH_PIE;
  a.ch = q;
  ed_insert(D, a);
  changed();
  set_tab('c');
  chart_free(g_chart);
  g_chart = chart_dup(q);
  chart_grid(g_chart);
}
static void dlg_done(const char *btn) {                                         /* "ok" or "mid" */
  int k = g_dlg, mid = !strcmp(btn, "mid"), i;
  char a[1200], b[300];
  Color c1 = 0, c2 = 0;
  double n[6];
  snprintf(a, sizeof a, "%s", val("d-a"));
  snprintf(b, sizeof b, "%s", val("d-b"));
  {
    char id[4] = "d-a";
    for (i = 0; i < 6; i++) {
      id[2] = (char)('a' + i);
      n[i] = num(id, -10000, 10000, 0);
    }
  }
  Shape *s = first_sel();
  if (k == DL_FILL) {
    const Fill *f = g_fillbg ? &cur()->bg : s ? &s->fill : NULL;
    Color o1 = f && f->type && f->type != FI_IMAGE ? f->c[0] : TC(TC_A1), o2 = f && f->n > 1 ? f->c[f->n - 1] : TC(TC_A2);
    if (!hex_in("d-a", o1, &c1) || !hex_in("d-b", o2, &c2)) {
      toast(_("Enter the colour as #RRGGBB"));
      return;
    }
  }
  if (k == DL_HEX && !hex_in("d-a", C_NONE, &c1)) {
    toast(_("Enter the colour as #RRGGBB"));
    return;
  }
  if (k == DL_CHART) chart_take();
  dlg_close();
  if (k == DL_SAVE) {
    if (!mid && !save()) return;
    deck_saved(D);
    snprintf(a, sizeof a, "%s", g_after);
    run(a);
  }
  else if (k == DL_LOST) {
    if (mid) save_to(g_path);
    else ask_file(FK_SAVE, "pptx");
  }
  else if (k == DL_TABLE) {
    int r = (int)CLAMP(n[0], 1, TBL_MAX), c = (int)CLAMP(n[1], 1, 20);
    float w = D->s.w * .8f;
    Shape q = shape_make(K_TABLE, G_RECT, (D->s.w - w) / 2, D->s.h * .28f, w, 0);
    q.tb = table_new(r, c, w, 34);
    q.h = 34 * (float)r;
    ed_insert(D, q);
    if (one()) ed_edit(D, D->sel[0], 0, 0, 0);
    set_tab('b');
    changed();
  }
  else if (k == DL_LINK) {
    char t[1210];
    if (mid || !strcmp(a, "https://")) *a = 0;
    if (*a == '#') {
      i = atoi(a + 1);
      if (i < 1 || i > D->s.n) {
        toast(_("There is no such slide"));
        return;
      }
      snprintf(t, sizeof t, "#%d", D->s.s[i - 1]->id);
    }
    else if (*a && !strchr(a, ':')) snprintf(t, sizeof t, "https://%s", a);
    else snprintf(t, sizeof t, "%s", a);
    if (D->edit) {
      Fmt f = fmt_none();
      f.link = (uint16_t)str_id(t);
      if (!has_tsel(D)) {
        Pos x, y;
        word_at(edit_body(D), D->car, &x, &y);
        D->anc = x;
        D->car = y;
      }
      f.u = *t ? T_ON : T_INH;
      f.color = *t ? TC(TC_LINK) : C_NONE;
      ed_fmt(D, &f, F_LINK | F_U | F_COLOR);
    }
    else {
      EACH(q) q->link = str_id(t);
    }
    changed();
  }
  else if (k == DL_FOOTER) {
    ed_footer(D, g_seg[0], g_seg[1], a, !g_seg[2]);
    changed();
    toast(_("Applied to all slides"));
  }
  else if (k == DL_SIZE) {
    double w = CLAMP(n[0] * CM, 72, 4000), h = CLAMP(n[1] * CM, 72, 4000);
    deck_begin(D, 0);
    deck_size(D, (float)w, (float)h);
    thumbs_drop();
    g_fit = 1;
    changed();
  }
  else if (k == DL_TITLE) {
    deck_begin(D, 0);
    D->s.title = str_id(a);
    changed();
  }
  else if (k == DL_GEOM && s) {
    deck_begin(D, 0);
    Slide *sl = slide_w(D, D->s.cur);
    s = shape_find(sl, D->sel[0]);
    float dx = (float)(n[0] * CM) - s->x, dy = (float)(n[1] * CM) - s->y;
    if (D->nsel > 1) {
      for (i = 0; i < sl->n; i++) if (sel_has(D, sl->s[i].id)) {
          sl->s[i].x += dx;
          sl->s[i].y += dy;
        }
    }
    else {
      float w = fmaxf((float)(n[2] * CM), s->kind == K_LINE ? 0 : 1), h = fmaxf((float)(n[3] * CM), s->kind == K_LINE ? 0 : 1);
      if (s->tb) {
        for (i = 0; i < s->tb->cols; i++) s->tb->cw[i] *= w / s->w;
        for (i = 0; i < s->tb->rows; i++) s->tb->rh[i] *= h / s->h;
      }
      else s->rot = fmodf((float)n[4] + 3600, 360);
      s->x += dx;
      s->y += dy;
      s->w = w;
      s->h = h;
      if (s->tb) table_fit(&D->s, s);
    }
    slide_glue(sl);
    changed();
  }
  else if (k == DL_FILL) {
    Fill f = solid_fill(c1);
    f.al[0] = (float)CLAMP(n[3] / 100, 0, 1);
    if (g_seg[0]) {
      f.type = g_seg[0] == 1 ? FI_LINEAR : FI_RADIAL;
      f.n = 2;
      f.c[1] = c2;
      f.al[1] = f.al[0];
      f.pos[1] = 1;
      f.ang = fmodf((float)n[2] + 3600, 360);
    }
    if (g_fillbg) {
      deck_begin(D, 0);
      Slide *q = slide_w(D, D->s.cur);
      q->bg = f;
      q->has_bg = 1;
    }
    else {
      EACH(q) if (q->kind == K_SHAPE) q->fill = f;
    }
    changed();
  }
  else if (k == DL_HEX) set_color(c1);
  else if (k == DL_CROP) {
    if (mid) {
      g_imgto = 3;
      ask_file(FK_IMAGE, "");
      return;
    }
    EACH(q) if (q->kind == K_PIC) {
      float o[4], w0 = q->w / fmaxf(1 - q->crop[0] - q->crop[2], .01f), h0 = q->h / fmaxf(1 - q->crop[1] - q->crop[3], .01f);
      for (i = 0; i < 4; i++) o[i] = (float)CLAMP(n[i] / 100, 0, .95);
      if (o[0] + o[2] > .98f) o[2] = .98f - o[0];
      if (o[1] + o[3] > .98f) o[3] = .98f - o[1];
      q->x += (o[0] - q->crop[0]) * w0;
      q->y += (o[1] - q->crop[1]) * h0;
      q->w = w0 * (1 - o[0] - o[2]);
      q->h = h0 * (1 - o[1] - o[3]);
      memcpy(q->crop, o, sizeof o);
      q->al = (float)CLAMP(n[4] / 100, 0, 1);
    }
    changed();
  }
  else if (k == DL_ALT) {
    EACH(q) q->alt = str_id(a);
    changed();
  }
  else if (k == DL_CHTITLE) {
    EACH(q) if (q->ch) q->ch->title = str_id(a);
    changed();
  }
  else if (k == DL_CHART) {
    EACH(q) if (q->ch && g_chart) {
      chart_free(q->ch);
      q->ch = g_chart;
      g_chart = NULL;
    }
    changed();
  }
#ifndef _WIN32
  else if (k == DL_FILES && *a) {
    char p[2300];
    struct stat st;
    if (strchr(a, '/')) {
      toast(_("A file name cannot contain /"));
      return;
    }
    snprintf(p, sizeof p, "%s/%s%s%s", g_dir, a, *path_ext(a) ? "" : ".", *path_ext(a) ? "" : g_fext);
    if (!stat(p, &st) && strcmp(p, g_path) && strcmp(p, g_dlg_path)) {
      snprintf(g_dlg_path, sizeof g_dlg_path, "%.1000s", p);
      files_dialog(a);
      toast(_("A file with this name exists. Press Save again to replace it"));
      return;
    }
    picked(p);
  }
#endif
}
static void run(const char *c0) {
  char c[1100];
  const char *a;
  int i, n;
  Fmt f = fmt_none();
  PFmt p;
  Shape *s;
  snprintf(c, sizeof c, "%s", c0);
  a = strchr(c, ':');
  a = a ? a + 1 : "";
  memset(&p, 0, sizeof p);
#define IS(x) !strcmp(c, x)
#define PRE(x) !strncmp(c, x, strlen(x))
  if (PRE("v-")) {
    show_cmd(c + 2);
    return;
  }
  if (S.on) {
    if (!S.preview) return;
    show_end();
  }
  if (PRE("m-")) {
    i = atoi(c + 2);
    if (i < g_nmenu) {
      char t[64];
      strcpy(t, g_menu[i].cmd);
      menu_close();
      run(t);
    }
    return;
  }
  if (PRE("w-")) {
    static const char *const w[][2] = { {"w-notes", "c-notes"}, {"w-sorter", "c-sorter"}, {"w-fit", "c-fit"}, {"w-out", "c-zoomout"}, {"w-in", "c-zoomin"}, {"w-show", "c-show"} };
    for (i = 0; i < COUNT(w); i++) if (IS(w[i][0])) {
        run(w[i][1]);
        return;
      }
  }
  if (IS("p-bg2")) {
    menu_close();
    palette_open('b', g_view.x + g_view.w / 2 - 130, g_view.y + 30);
    return;
  }
  if (PRE("p-")) {
    menu_for(c);
    return;
  }
  menu_close();
  s = first_sel();
  if (PRE("k-")) set_color(IS("k-none") ? C_NONE : (Color)strtoul(c + 2, NULL, 16));
  else if (PRE("s-")) {
    int g = c[2] - '0', j;
    char id[16];
    for (j = 0; j < 4; j++) {
      snprintf(id, sizeof id, "s-%d-%d", g, j);
      set_cls(id, j == c[4] - '0');
    }
    g_seg[g & 3] = c[4] - '0';
  }
  else if (IS("d-no")) dlg_close();
  else if (PRE("d-")) dlg_done(c + 2);
  else if (PRE("r-")) set_tab(c[2]);
  else if (PRE("gd-")) {
    if (!g_chart) return;
    chart_take();
    if (IS("gd-r1")) chart_shape(g_chart->ns, g_chart->nc + 1);
    else if (IS("gd-r0")) chart_shape(g_chart->ns, g_chart->nc - 1);
    else if (IS("gd-c1")) chart_shape(g_chart->ns + 1, g_chart->nc);
    else if (IS("gd-c0")) chart_shape(g_chart->ns - 1, g_chart->nc);
    else {
      char *t = luna_clipboard_get();
      Chart *q = t ? chart_from_tsv(t, g_chart) : NULL;
      if (t) luna_clipboard_free(t);
      if (!q) {
        toast(_("There is no table on the clipboard"));
        return;
      }
      chart_free(g_chart);
      g_chart = q;
      chart_grid(q);
      if (q->nc >= GR || q->ns >= GC) toast(_("This is a lot of data. What is not shown is used as well"));
    }
  }
  else if (PRE("n-")) {
    i = atoi(c + 2);
    if (g_chgeo) {
      EACH(q) if (q->kind == K_SHAPE || q->kind == K_PIC) {
        q->geo = i;
        q->path = 0;
        q->geoname = 0;
        memcpy(q->adj, geos[i].adj, sizeof geos[i].adj);
        q->nadj = geos[i].nadj;
      }
      g_chgeo = 0;
      changed();
    }
    else {
      if (g_sorter) sorter_set(0);
      g_tool = i;
      sel_clear(D);
      touch();
    }
  }
  else if (PRE("t-")) {
    if (!s || !s->tb || !D->edit) toast(_("Click a cell of the table first"));
    else if (!ed_table(D, atoi(c + 2))) toast(_("This cannot be done here"));
    changed();
  }
#ifndef _WIN32
  else if (IS("f-up")) {
    char *q = strrchr(g_dir, '/');
    if (q) {
      if (q == g_dir) q[1] = 0;
      else *q = 0;
    }
    char t[600];
    snprintf(t, sizeof t, "%s", val("d-a"));
    files_dialog(t);
  }
  else if (PRE("f-")) {
    i = atoi(c + 2);
    if (i < g_nfiles) {
      n = (int)strlen(g_files[i]);
      if (g_files[i][n - 1] == '/') {
        char t[600];
        snprintf(t, sizeof t, "%s", val("d-a"));
        if (strlen(g_dir) + (size_t)n + 2 < sizeof g_dir) {
          if (strcmp(g_dir, "/")) strcat(g_dir, "/");
          strncat(g_dir, g_files[i], (size_t)n - 1);
        }
        files_dialog(t);
      }
      else if (g_fk == FK_SAVE) luna_set_value(by_id("d-a"), g_files[i]);
      else {
        char q[1400];
        snprintf(q, sizeof q, "%s/%s", g_dir, g_files[i]);
        dlg_close();
        picked(q);
      }
    }
  }
#endif
  else if (PRE("font:")) {
    f.font = (uint16_t)str_id(a);
    f.ea = f.font;
    ed_fmt(D, &f, F_FONT);
    changed();
  }
  else if (PRE("size:")) set_size((float)atof(a));
  else if (PRE("text:")) {
    if (D->edit) ed_text(D, a);
    else text_box(a, D->s.w * .4f, D->s.h * .4f, D->s.w * .2f);
    changed();
  }
  else if (PRE("num:")) {
    i = atoi(a);
    p.bullet = i < 0 ? BU_NONE : BU_NUM;
    p.numty = (int8_t)MAX(i, 0);
    p.start = 1;
    ed_pfmt(D, &p, P_BULLET);
    changed();
  }
  else if (PRE("line:")) {
    p.line = (float)atof(a);
    ed_pfmt(D, &p, P_LINE);
    changed();
  }
  else if (PRE("before:")) {
    p.before = (float)atof(a);
    ed_pfmt(D, &p, P_BEFORE);
    changed();
  }
  else if (PRE("tb:")) {
    int g = atoi(a), v = atoi(a + 2);
    if (!s) {
      toast(_("Select a shape"));
      return;
    }
    EACH(q) {
      Body *b = q->tb && D->edit ? &CELL(q->tb, D->er, D->ec).b : &q->b;
      if (g == 0) {
        if (q->tb && !D->edit) for (i = 0; i < q->tb->rows * q->tb->cols; i++) q->tb->c[i].b.anchor = (uint8_t)v;
        else b->anchor = (uint8_t)v;
      }
      else if (g == 1) b->vert = (uint8_t)v;
      else if (g == 2) b->fit = (uint8_t)v;
      else b->cols = (uint8_t)v;
    }
    changed();
  }
  else if (PRE("z:")) {
    ed_order(D, atoi(a));
    changed();
  }
  else if (PRE("al:")) {
    ed_align(D, atoi(a));
    changed();
  }
  else if (PRE("rot:")) {
    ed_rotate(D, (float)atof(a));
    changed();
  }
  else if (PRE("flip:")) {
    ed_flip(D, atoi(a));
    changed();
  }
  else if (PRE("lw:")) {
    EACH(q) {
      if (q->tb) {
        q->tb->border.w = (float)atof(a);
        q->tb->border.on = 1;
      }
      else {
        q->line.w = (float)atof(a);
        q->line.on = 1;
      }
    }
    changed();
  }
  else if (PRE("dash:")) {
    EACH(q) {
      q->line.dash = (uint8_t)atoi(a);
      q->line.on = 1;
    }
    changed();
  }
  else if (PRE("end:")) {
    EACH(q) if (q->kind == K_LINE || q->path) {
      if (*a == '0') q->line.head = (uint8_t)atoi(a + 2);
      else q->line.tail = (uint8_t)atoi(a + 2);
    }
    changed();
  }
  else if (PRE("sh:")) {
    static const float v[5][3] = { {0, 0, 90}, {4, 2, 90}, {8, 4, 90}, {18, 8, 90}, {6, 7, 45} };
    i = CLAMP(atoi(a), 0, 4);
    EACH(q) q->sh = (Shadow) {
      i > 0, 0, .35f, v[i][0], v[i][1], v[i][2]
    };
    changed();
  }
  else if (PRE("chart:")) {
    if (g_sorter) sorter_set(0);
    new_chart(atoi(a));
  }
  else if (PRE("chtype:")) {
    EACH(q) if (q->ch) q->ch->type = atoi(a);
    changed();
  }
  else if (PRE("tstyle:")) {
    EACH(q) if (q->tb) table_style(q->tb, atoi(a));
    changed();
  }
  else if (PRE("theme:")) {
    deck_begin(D, 0);
    deck_theme(D, atoi(a));
    changed();
  }
  else if (PRE("tfont:")) {
    char l[64], *e;
    snprintf(l, sizeof l, "%s", a);
    if ((e = strstr(l, " / "))) {
      *e = 0;
      deck_begin(D, 0);
      D->s.th.major = D->s.th.minor = str_id(l);
      D->s.th.major_ea = D->s.th.minor_ea = str_id(e + 3);
      for (i = 0; i < D->s.n; i++) slide_w(D, i);
      changed();
    }
  }
  else if (PRE("ssize:")) {
    float w, h;
    if (sscanf(a, "%fx%f", &w, &h) == 2) {
      deck_begin(D, 0);
      deck_size(D, w, h);
      thumbs_drop();
      g_fit = 1;
      changed();
    }
  }
  else if (IS("c-ssize")) dlg_show(DL_SIZE);
  else if (PRE("addlay:")) add_slide(atoi(a));
  else if (PRE("lay:")) {
    deck_begin(D, 0);
    slide_layout(D, slide_w(D, D->s.cur), atoi(a), 0);
    deck_check(D);
    changed();
  }
  else if (IS("c-reset")) {
    deck_begin(D, 0);
    slide_layout(D, slide_w(D, D->s.cur), cur()->lay, 1);
    deck_check(D);
    changed();
    toast(_("Back to the position and format of the layout"));
  }
  else if (IS("c-addslide")) add_slide(D->s.cur == 0 || cur()->lay == 0 ? lay_by_type(D, "obj") : cur()->lay);
  else if (IS("c-dupslide")) {
    ed_slide_dup(D);
    changed();
  }
  else if (IS("c-delslide")) {
    if (D->s.n < 2) {
      toast(_("The last slide cannot be deleted"));
      return;
    }
    ed_slide_del(D);
    g_asel = -1;
    changed();
  }
  else if (IS("c-hide")) {
    deck_begin(D, 0);
    slide_w(D, D->s.cur)->hidden ^= 1;
    changed();
  }
  else if (PRE("tr:") || PRE("trdir:") || PRE("trdur:") || PRE("trauto:") || IS("c-trclick")) {
    deck_begin(D, 0);
    Slide *q = slide_w(D, D->s.cur);
    if (PRE("tr:")) {
      q->tr.type = (uint8_t)CLAMP(atoi(a), 0, TR_COUNT - 1);
      if (q->tr.type) {
        changed();
        show_start(D->s.cur, 1, 0);
        return;
      }
    }
    else if (PRE("trdir:")) {
      q->tr.dir = (uint8_t)(atoi(a) & 3);
      changed();
      show_start(D->s.cur, 1, 0);
      return;
    }
    else if (PRE("trdur:")) q->tr.dur = (float)atof(a);
    else if (PRE("trauto:")) q->tr.after = (float)atof(a);
    else q->tr.click ^= 1;
    changed();
  }
  else if (IS("c-trall")) {
    Trans t = cur()->tr;
    deck_begin(D, 0);
    for (i = 0; i < D->s.n; i++) slide_w(D, i)->tr = t;
    changed();
    toast(_("Applied to all slides"));
  }
  else if (IS("c-preview")) show_start(D->s.cur, 1, 0);
  else if (IS("c-anplay")) {
    if (!cur()->na) toast(_("This slide has no animations"));
    else show_start(D->s.cur, 2, 0);
  }
  else if (PRE("anim:")) {
    if (!D->nsel) {
      toast(_("Select a shape"));
      return;
    }
    i = cur()->na;
    if (D->edit) ed_edit(D, 0, 0, 0, 0);
    ed_anim(D, atoi(a), atoi(a + 2), g_bypara);
    g_asel = -1;
    changed();
    if (cur()->na > i && !g_side && !g_narrow) run("c-side");
  }
  else if (IS("c-bypara")) {
    g_bypara = !g_bypara;
    touch();
  }
  else if (PRE("anst:")) anim_each(0, (float)atof(a));
  else if (PRE("andir:")) anim_each(1, (float)atof(a));
  else if (PRE("andur:")) anim_each(2, (float)atof(a));
  else if (PRE("andel:")) anim_each(3, (float)atof(a));
  else if (IS("c-anup")) anim_shift(-1);
  else if (IS("c-andown")) anim_shift(1);
  else if (IS("c-andel")) {
    if (g_asel >= 0 && g_asel < cur()->na) {
      deck_begin(D, 0);
      Slide *q = slide_w(D, D->s.cur);
      memmove(q->an + g_asel, q->an + g_asel + 1, sizeof(Anim) * (size_t)(q->na - g_asel - 1));
      q->na--;
      g_asel = MIN(g_asel, q->na - 1);
    }
    else ed_anim(D, -1, 0, 0);
    changed();
  }
  else if (PRE("a-")) {
    i = atoi(c + 2);
    if (i < cur()->na) {
      int t = cur()->an[i].target;
      sel_clear(D);
      for (n = 0; n < cur()->n; n++) if (cur()->s[n].id == t || cur()->s[n].grp == t) {
          sel_add(D, cur()->s[n].id, 0);
          break;
        }
      g_asel = i;
      touch();
    }
  }
  else if (IS("c-side")) {
    g_side = !g_side;
    show(E_SIDE, g_side);
    g_ui = 2;
    touch();
  }
  else if (IS("c-thumbs")) {
    g_thumbs = !g_thumbs;
    show(E_THUMBS, g_thumbs && !g_sorter);
    changed();
  }
  else if (IS("c-notes")) {
    g_notes = !g_notes;
    show(E_NOTES, g_notes && !g_sorter);
    if (D->edit == -1) ed_edit(D, 0, 0, 0, 0);
    changed();
  }
  else if (IS("c-sorter")) sorter_set(!g_sorter);
  else if (IS("c-normal")) sorter_set(0);
  else if (IS("c-guides")) {
    g_guides = !g_guides;
    touch();
  }
  else if (IS("c-snap")) {
    g_snap = !g_snap;
    touch();
  }
  else if (IS("c-show0")) show_start(0, 0, 0);
  else if (IS("c-show")) show_start(D->s.cur, 0, 0);
  else if (IS("c-pres")) show_start(D->s.cur, 0, 1);
  else if (PRE("save:")) ask_file(FK_SAVE, a);
  else if (IS("c-pdfnotes")) {
    g_pdfnotes = 1;
    ask_file(FK_SAVE, "pdf");
  }
  else if (PRE("saveas:")) save_to(a);
  else if (PRE("image:")) use_image(a);
  else if (PRE("open:")) {
    if (guard(c)) open_file(a);
  }
  else if (IS("c-new")) {
    if (guard(c)) set_deck(deck_new(), "");
  }
  else if (IS("c-sample")) {
    if (guard(c)) set_deck(deck_sample(), "");
  }
  else if (IS("c-open")) {
    if (guard(c)) ask_file(FK_OPEN, "");
  }
  else if (IS("c-save")) save();
  else if (IS("c-quit")) {
    if (guard(c)) quit();
  }
  else if (IS("c-undo")) {
    if (deck_undo(D)) {
      g_asel = -1;
      changed();
    }
  }
  else if (IS("c-redo")) {
    if (deck_redo(D)) {
      g_asel = -1;
      changed();
    }
  }
  else if (IS("c-copy")) copy();
  else if (IS("c-cut")) {
    copy();
    run("c-del");
  }
  else if (IS("c-paste")) paste(0);
  else if (IS("c-pasteplain")) paste(1);
  else if (IS("c-dup")) {
    if (g_pane || !D->nsel) ed_slide_dup(D);
    else {
      Clip *q = clip_copy(D);
      ed_paste(D, q, 14);
      clip_free(q);
    }
    changed();
  }
  else if (IS("c-del")) {
    if (D->edit) {
      if (has_tsel(D)) ed_erase(D, 1);
    }
    else if (g_pane) {
      run("c-delslide");
      return;
    }
    else ed_delete_sel(D);
    changed();
  }
  else if (IS("c-all")) {
    if (D->edit) {
      D->anc = (Pos) {
        0, 0
      };
      D->car = body_end(edit_body(D));
    }
    else sel_all(D);
    touch();
  }
  else if (IS("c-bold")) fmt_toggle(F_B);
  else if (IS("c-italic")) fmt_toggle(F_I);
  else if (IS("c-under")) fmt_toggle(F_U);
  else if (IS("c-strike")) fmt_toggle(F_S);
  else if (IS("c-super") || IS("c-sub")) {
    n = IS("c-super") ? 1 : -1;
    f.va = (int8_t)(cur_fmt(D).va == n ? 0 : n);
    ed_fmt(D, &f, F_VA);
    changed();
  }
  else if (IS("c-clear")) {
    ed_fmt(D, &f, F_B | F_I | F_U | F_S | F_VA | F_FONT | F_SIZE | F_COLOR | F_HILITE);
    changed();
  }
  else if (IS("c-bigger")) size_step(1);
  else if (IS("c-smaller")) size_step(-1);
  else if (IS("c-left")) set_align(AL_LEFT);
  else if (IS("c-center")) set_align(AL_CENTER);
  else if (IS("c-right")) set_align(AL_RIGHT);
  else if (IS("c-justify")) set_align(AL_JUST);
  else if (IS("c-bullet")) {
    p.bullet = cur_pfmt(D).bullet == BU_CHAR ? BU_NONE : BU_CHAR;
    p.bch = 0x2022;
    ed_pfmt(D, &p, P_BULLET);
    changed();
  }
  else if (IS("c-indent") || IS("c-outdent")) {
    p.lvl = IS("c-indent") ? 1 : -1;
    ed_pfmt(D, &p, P_LVL);
    changed();
  }
  else if (IS("c-group")) {
    if (D->nsel < 2) toast(_("Select two or more shapes (Shift + click)"));
    else ed_group(D);
    changed();
  }
  else if (IS("c-ungroup")) {
    ed_ungroup(D);
    changed();
  }
  else if (IS("c-geom")) dlg_show(DL_GEOM);
  else if (IS("c-alt")) dlg_show(DL_ALT);
  else if (IS("c-crop")) dlg_show(DL_CROP);
  else if (IS("c-grad")) {
    g_fillbg = 0;
    dlg_show(DL_FILL);
  }
  else if (IS("c-bggrad")) {
    g_fillbg = 1;
    dlg_show(DL_FILL);
  }
  else if (IS("c-hex")) dlg_show(DL_HEX);
  else if (IS("c-fillimg") || IS("c-bgimg")) {
    g_imgto = IS("c-bgimg") ? 2 : 1;
    ask_file(FK_IMAGE, "");
  }
  else if (IS("c-bgall")) {
    Fill b = cur()->bg;
    n = cur()->has_bg;
    deck_begin(D, 0);
    for (i = 0; i < D->s.n; i++) {
      Slide *q = slide_w(D, i);
      q->bg = b;
      q->has_bg = (uint8_t)n;
    }
    changed();
    toast(_("Applied to all slides"));
  }
  else if (IS("c-edittext")) {
    if (s) {
      ed_edit(D, s->id, 0, 0, 0);
      touch();
    }
  }
  else if (IS("c-table")) {
    if (g_sorter) sorter_set(0);
    dlg_show(DL_TABLE);
  }
  else if (IS("c-image")) {
    if (g_sorter) sorter_set(0);
    g_imgto = 0;
    ask_file(FK_IMAGE, "");
  }
  else if (IS("c-link")) dlg_show(DL_LINK);
  else if (IS("c-footer")) dlg_show(DL_FOOTER);
  else if (IS("c-title")) dlg_show(DL_TITLE);
  else if (IS("c-textbox")) {
    if (g_sorter) sorter_set(0);
    g_tool = TOOL_TEXT;
    sel_clear(D);
    touch();
  }
  else if (IS("c-select")) {
    g_tool = TOOL_NONE;
    touch();
  }
  else if (IS("c-pen") || IS("c-marker") || IS("c-eraser")) {
    if (g_sorter) sorter_set(0);
    g_tool = IS("c-pen") ? TOOL_PEN : IS("c-marker") ? TOOL_MARK : TOOL_ERASE;
    sel_clear(D);
    touch();
  }
  else if (PRE("penw:")) {
    g_pen_w = (float)atof(a);
    touch();
  }
  else if (IS("c-date")) {
    time_t t = time(NULL);
    struct tm *m = localtime(&t);
    snprintf(c, sizeof c, _("%d-%02d-%02d"), m->tm_year + 1900, m->tm_mon + 1, m->tm_mday);
    if (D->edit) ed_text(D, c);
    else text_box(c, D->s.w * .35f, D->s.h * .4f, D->s.w * .3f);
    changed();
  }
  else if (IS("c-thead") || IS("c-tband")) {
    EACH(q) if (q->tb) {
      if (IS("c-thead")) q->tb->header ^= 1;
      else q->tb->band ^= 1;
      table_style(q->tb, 1);
    }
    changed();
  }
  else if (IS("c-chdata")) {
    if (s && s->ch) {
      chart_free(g_chart);
      g_chart = chart_dup(s->ch);
      chart_grid(g_chart);
    }
  }
  else if (IS("c-chtitle")) dlg_show(DL_CHTITLE);
  else if (IS("c-chleg") || IS("c-chlab") || IS("c-chgrid")) {
    EACH(q) if (q->ch) {
      if (IS("c-chleg")) q->ch->legend ^= 1;
      else if (IS("c-chlab")) q->ch->labels ^= 1;
      else q->ch->grid ^= 1;
    }
    changed();
  }
  else if (IS("c-find")) find_open(1);
  else if (IS("q-x")) find_open(0);
  else if (IS("q-next")) find_go(0);
  else if (IS("q-prev")) find_go(1);
  else if (IS("q-rep")) find_replace(0);
  else if (IS("q-all")) find_replace(1);
  else if (IS("q-case")) {
    g_case = !g_case;
    set_cls("q-case", g_case);
  }
  else if (IS("c-zoomin") || IS("c-zoomout")) {
    static const float z[] = { .1f, .25f, .33f, .5f, .67f, .75f, .9f, 1, 1.1f, 1.25f, 1.5f, 2, 3, 4, 6, 8 };
    if (IS("c-zoomin")) {
      for (i = 0; i < COUNT(z) - 1 && z[i] <= g_zoom + .01f; i++) {}
    } else for (i = COUNT(z) - 1; i > 0 && z[i] >= g_zoom - .01f; i--) {} set_zoom(z[i], g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  }
  else if (PRE("zoom:")) set_zoom((float)atof(a) / 100, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-zoom100")) set_zoom(1, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-fit")) {
    g_fit = 1;
    touch();
  }
  else if (PRE("go:")) go_slide(atoi(a) - 1);
  else if (IS("c-about")) info(PRE_NAME, _("A presentation app written in C with luna-ui.\nReads and writes PPTX and exports PDF, pictures and text."));
#undef IS
#undef PRE
}

/* ── mouse ─────────────────────────────────────────────────────────── */
static int over_ui(double x, double y) {
  return g_dlg || (g_menu_on && inside(el_box(g_el[E_MENU]), x, y)) || (g_find && inside(el_box(g_el[E_FIND]), x, y));
}
/* What is under the pointer: the shape itself is drawn on a few pixels. */
static int shape_hit(const Shape *a, float x, float y) {
  Mat m = mat_inv(plain_mat(a));
  float X, Y, t = (MOBILE ? 9 : 4) / Z();
  uint8_t px[5 * 5 * 4];
  Dev d;
  Shape q = *a;
  int i;
  mat_pt(&m, x, y, &X, &Y);
  if (X < -t - a->line.w || Y < -t - a->line.w || X > a->w + t + a->line.w || Y > a->h + t + a->line.w) return 0;
  if (a->kind == K_PIC || a->kind == K_TABLE || a->kind == K_CHART || a->ph || (a->kind == K_SHAPE && a->fill.type == FI_NONE && !a->line.on)) return X >= -t && Y >= -t && X <= a->w + t && Y <= a->h + t;
  memset(px, 0, sizeof px);
  memset(&d, 0, sizeof d);
  d.px = px;
  d.w = d.h = 5;
  {
    float k = 2.5f / t;
    d.m = (Mat) {
      k, 0, 0, k, 2.5f - x * k, 2.5f - y * k
    };
  }
  q.sh.on = 0;
  q.ph = 0;
  draw_shape(&d, &D->s, cur(), &q, 1, 0, -1);
  for (i = 3; i < 100; i += 4) if (px[i] > 8) return 1;
  return 0;
}
static int hit_at(float x, float y) {
  Slide *s = cur();
  int i;
  for (i = s->n - 1; i >= 0; i--) if (shape_hit(&s->s[i], x, y)) return s->s[i].id;
  return 0;
}
static int cell_at(const Shape *a, float x, float y, int *r, int *c) {
  const Table *t = a->tb;
  int i, k;
  float X = x - a->x, Y = y - a->y;
  for (i = 0; i < t->cols - 1 && X >= t->cw[i]; i++) X -= t->cw[i];
  for (k = 0; k < t->rows - 1 && Y >= t->rh[k]; k++) Y -= t->rh[k];
  *r = k;
  *c = i;
  if (!CELL(t, k, i).cs) for (int p = 0; p <= k; p++) for (int q = 0; q <= i; q++) {
        const Cell *m = &CELL(t, p, q);
        if (m->cs && p + m->rs > k && q + m->cs > i) {
          *r = p;
          *c = q;
        }
      }
  return 1;
}
static int table_edge(double x, double y) {                                      /* col + 1, or -(row + 1) */
  Shape *a = one();
  float X, Y, e, t = (MOBILE ? 8 : 4) / Z();
  int i;
  if (!a || !a->tb) return 0;
  to_slide(x, y, &X, &Y);
  X -= a->x;
  Y -= a->y;
  if (X < 0 || Y < 0 || X > a->w + t || Y > a->h + t) return 0;
  for (e = 0, i = 0; i < a->tb->cols - 1; i++) {
    e += a->tb->cw[i];
    if (fabsf(X - e) < t) return i + 1;
  }
  for (e = 0, i = 0; i < a->tb->rows - 1; i++) {
    e += a->tb->rh[i];
    if (fabsf(Y - e) < t) return -(i + 1);
  }
  return 0;
}
static Pos text_at(double x, double y, int *aff) {
  TBox t;
  Mat v;
  float X, Y;
  Pos p = { 0, 0 };
  State q = D->edit == -1 ? notes_state() : D->s;
  *aff = 0;
  if (!edit_box(&t, &v)) return p;
  v = mat_inv(mat_mul(v, t.m));
  mat_pt(&v, (float)x * g_px, (float)y * g_px, &X, &Y);
  p = tbox_hit(&q, &t, X, Y, D->s.cur + 1, aff);
  tlay_free(t.lay);
  return p;
}
static void text_press(double x, double y, int mods, int clicks) {
  int aff;
  Pos p = text_at(x, y, &aff), a, b;
  Body *q = edit_body(D);
  if (!q) return;
  M.kind = M_TEXT;
  M.clicks = clicks;
  D->has_pend = 0;
  D->op = 0;
  if (clicks == 2) {
    word_at(q, p, &a, &b);
    D->anc = a;
    D->car = b;
    M.a = a;
    M.b = b;
  }
  else if (clicks >= 3) {
    M.a = D->anc = (Pos) {
      p.p, 0
    };
    M.b = D->car = (Pos) {
      p.p, q->p[p.p].n
    };
  }
  else {
    D->car = p;
    if (!(mods & LUNA_MOD_SHIFT)) D->anc = p;
  }
  D->aff = aff;
  g_goal = -1;
  touch();
}
static void text_drag(double x, double y) {
  int aff;
  Pos p = text_at(x, y, &aff), a, b;
  Body *q = edit_body(D);
  if (!q) return;
  if (M.clicks >= 2) {
    if (M.clicks == 2) word_at(q, p, &a, &b);
    else {
      a = (Pos) {
        p.p, 0
      };
      b = (Pos) {
        p.p, q->p[p.p].n
      };
    }
    if (pos_cmp(p, M.a) < 0) {
      D->anc = M.b;
      D->car = a;
    }
    else {
      D->anc = M.a;
      D->car = pos_cmp(b, M.b) > 0 ? b : M.b;
    }
  }
  else D->car = p;
  D->aff = aff;
  touch();
}
static float snap(int axis, const float *mine, int n, float tol, float *guide) {  /* the shift that lines one of ours up with something */
  Slide *s = cur();
  float best = tol, r = 0, full = axis ? D->s.h : D->s.w;
  int i, j, k;
  *guide = NAN;
  if (!g_snap || (g_mods & (LUNA_MOD_ALT | LUNA_MOD_CONTROL))) return 0;
  for (i = -1; i < s->n; i++) {
    float c[3];
    if (i < 0) {
      c[0] = 0;
      c[1] = full / 2;
      c[2] = full;
    }
    else {
      Rect b;
      if (sel_has(D, s->s[i].id) || s->s[i].kind == K_LINE) continue;
      b = shape_box(&s->s[i]);
      c[0] = axis ? b.y : b.x;
      c[2] = c[0] + (axis ? b.h : b.w);
      c[1] = (c[0] + c[2]) / 2;
    }
    for (j = 0; j < 3; j++) for (k = 0; k < n; k++) if (fabsf(c[j] - mine[k]) < best) {
          best = fabsf(c[j] - mine[k]);
          r = c[j] - mine[k];
          *guide = c[j];
        }
  }
  return r;
}
static void drag_start(int kind) {
  M.kind = kind;
  M.op = ++g_op;
  M.from = cur();
  M.from->ref++;
  sel_box(D, &M.box);
  if (one()) M.o = *one();
  M.dx = M.dy = 0;
}
static void drag_end(void) {
  if (M.from) slide_unref(M.from);
  M.from = NULL;
  M.kind = M_NONE;
  g_gx = g_gy = NAN;
}
static int site_at(float x, float y, int skip, int *site) {
  Slide *s = cur();
  int i, k, best = 0;
  float bd = 13 / Z(), X, Y;
  for (i = 0; i < s->n; i++) if (s->s[i].kind != K_LINE && s->s[i].id != skip) for (k = 0; k < 4; k++) {
        geo_site(&s->s[i], k, &X, &Y);
        if (hypotf(X - x, Y - y) < bd) {
          bd = hypotf(X - x, Y - y);
          best = s->s[i].id;
          *site = k;
        }
      }
  return best;
}
static void line_set(Shape *a, const float *p) {
  a->rot = 0;
  a->x = fminf(p[0], p[2]);
  a->y = fminf(p[1], p[3]);
  a->w = fabsf(p[2] - p[0]);
  a->h = fabsf(p[3] - p[1]);
  a->fh = p[2] < p[0];
  a->fv = p[3] < p[1];
}
static void size_drag(float x, float y, int sh) {
  Slide *s;
  Shape *a = one();
  int h = M.h;
  float X, Y, p[4], q[1];
  Mat m;
  if (!M.from) return;
  if (h == H_ROT && a) {
    float cx = M.o.x + M.o.w / 2, cy = M.o.y + M.o.h / 2, r = atan2f(y - cy, x - cx) * 180 / PI_F + 90, k = roundf(r / 45) * 45;
    if (sh) r = roundf(r / 15) * 15;
    else if (fabsf(r - k) < 3) r = k;
    deck_begin(D, M.op);
    s = slide_w(D, D->s.cur);
    shape_find(s, M.o.id)->rot = fmodf(r + 720, 360);
    slide_glue(s);
  }
  else if (h >= H_ADJ && a) {
    deck_begin(D, M.op);
    s = slide_w(D, D->s.cur);
    a = shape_find(s, M.o.id);
    m = mat_inv(mat_shape(a));
    mat_pt(&m, x, y, &X, &Y);
    geo_drag(a, h - H_ADJ, X, Y);
  }
  else if ((h == H_P0 || h == H_P1) && a) {
    int e = h - H_P0, id, site = 0;
    line_ends(&M.o, p);
    if (sh) {
      float ox = p[(1 - e) * 2], oy = p[(1 - e) * 2 + 1], d = hypotf(x - ox, y - oy), t = roundf(atan2f(y - oy, x - ox) / (PI_F / 12)) * (PI_F / 12);
      x = ox + d * cosf(t);
      y = oy + d * sinf(t);
    }
    p[e * 2] = x;
    p[e * 2 + 1] = y;
    id = site_at(x, y, M.o.id, &site);
    deck_begin(D, M.op);
    s = slide_w(D, D->s.cur);
    a = shape_find(s, M.o.id);
    line_set(a, p);
    if (e) {
      a->c1 = id;
      a->s1 = site;
    }
    else {
      a->c0 = id;
      a->s0 = site;
    }
    slide_glue(s);
  }
  else if (h >= 1 && h <= 8) {
    float hx = hx_[h], hy = hy_[h];
    if (!a || (!a->rot && a->kind != K_LINE)) {
      q[0] = x;
      if (hx != .5f) x += snap(0, q, 1, 6 / Z(), &g_gx);
      q[0] = y;
      if (hy != .5f) y += snap(1, q, 1, 6 / Z(), &g_gy);
    }
    if (a && !a->tb) {
      float x0 = 0, y0 = 0, x1 = M.o.w, y1 = M.o.h, w, hh;
      int lock = (sh || a->kind == K_PIC) && hx != .5f && hy != .5f;
      m = mat_inv(plain_mat(&M.o));
      mat_pt(&m, x, y, &X, &Y);
      if (hx == 0) x0 = X;
      if (hx == 1) x1 = X;
      if (hy == 0) y0 = Y;
      if (hy == 1) y1 = Y;
      if (lock && M.o.w > .1f && M.o.h > .1f) {
        float k = fmaxf(fabsf(x1 - x0) / M.o.w, fabsf(y1 - y0) / M.o.h);
        w = M.o.w * k * (x1 < x0 ? -1 : 1);
        hh = M.o.h * k * (y1 < y0 ? -1 : 1);
        if (hx == 0) x0 = x1 - w;
        else x1 = x0 + w;
        if (hy == 0) y0 = y1 - hh;
        else y1 = y0 + hh;
      }
      deck_begin(D, M.op);
      s = slide_w(D, D->s.cur);
      a = shape_find(s, M.o.id);
      m = plain_mat(&M.o);
      mat_pt(&m, (x0 + x1) / 2, (y0 + y1) / 2, &X, &Y);
      a->w = fmaxf(fabsf(x1 - x0), 1);
      a->h = fmaxf(fabsf(y1 - y0), 1);
      a->x = X - a->w / 2;
      a->y = Y - a->h / 2;
      a->fh = (uint8_t)(M.o.fh ^ (x1 < x0));
      a->fv = (uint8_t)(M.o.fv ^ (y1 < y0));
      slide_glue(s);
    } else {
      Rect b = M.box;
      float x1 = b.x + b.w, y1 = b.y + b.h;
      if (hx == 0) {
        b.x = x;
        b.w = x1 - x;
      } else if (hx == 1) b.w = x - b.x;
      if (hy == 0) {
        b.y = y;
        b.h = y1 - y;
      } else if (hy == 1) b.h = y - b.y;
      if (a && a->tb) {
        b.w = fmaxf(b.w, 20);
        b.h = fmaxf(b.h, 10);
      }
      if (sh && hx != .5f && hy != .5f && M.box.w > 0 && M.box.h > 0) {
        float k = fmaxf(fabsf(b.w) / M.box.w, fabsf(b.h) / M.box.h);
        if (hx == 0) b.x = x1 - M.box.w * k;
        if (hy == 0) b.y = y1 - M.box.h * k;
        b.w = M.box.w * k;
        b.h = M.box.h * k;
      }
      deck_begin(D, M.op);
      ed_resize(D, M.from, M.box, b);
    }
  }
  touch();
}
static void ink_done(void) {                                                      /* the pen's points become a smooth freeform */
  Path p = {0};
  Shape a;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, w, h, *q = M.pts;
  int i, k, n = 0;
  if (M.n < 1) return;
  if (M.n == 1) {
    q = M.pts = xrealloc(M.pts, sizeof(float) * 4);
    q[2] = q[0] + .5f;
    q[3] = q[1];
    M.n = 2;
  }
  for (i = 0; i < M.n; i++) if (!i || i == M.n - 1 || hypotf(q[i * 2] - q[n * 2 - 2], q[i * 2 + 1] - q[n * 2 - 1]) > 2) {
      q[n * 2] = q[i * 2];
      q[n * 2 + 1] = q[i * 2 + 1];
      n++;
    }
  for (i = 0; i < n; i++) {
    x0 = fminf(x0, q[i * 2]);
    x1 = fmaxf(x1, q[i * 2]);
    y0 = fminf(y0, q[i * 2 + 1]);
    y1 = fmaxf(y1, q[i * 2 + 1]);
  }
  w = fmaxf(x1 - x0, .5f);
  h = fmaxf(y1 - y0, .5f);
#define PX(i) ((q[CLAMP(i, 0, n - 1) * 2] - x0) / w)
#define PY(i) ((q[CLAMP(i, 0, n - 1) * 2 + 1] - y0) / h)
  path_m(&p, PX(0), PY(0));
  for (i = 0; i + 1 < n; i++) path_c(&p, PX(i) + (PX(i + 1) - PX(i - 1)) / 6, PY(i) + (PY(i + 1) - PY(i - 1)) / 6, PX(i + 1) - (PX(i + 2) - PX(i)) / 6, PY(i + 1) - (PY(i + 2) - PY(i)) / 6, PX(i + 1), PY(i + 1));
  a = shape_make(K_SHAPE, G_RECT, x0, y0, w, h);
  a.fill.type = FI_NONE;
  a.path = path_store(&p);
  a.line.on = 1;
  a.line.c = g_pen_c;
  k = g_tool == TOOL_MARK;
  a.line.w = k ? 16 : g_pen_w;
  a.line.al = k ? .4f : 1;
  a.name = str_id(k ? _("Highlighter") : _("Pen"));
  path_free(&p);
  ed_insert(D, a);
  sel_clear(D);
  changed();
}
static void erase_at(float x, float y) {
  Slide *s = cur();
  int i;
  for (i = s->n - 1; i >= 0; i--) if (s->s[i].path && s->s[i].fill.type == FI_NONE && shape_hit(&s->s[i], x, y)) {
      deck_begin(D, M.op);
      slide_remove(slide_w(D, D->s.cur), i);
      s = cur();
      touch();
    }
}
static void press(double x, double y, int mods, int clicks) {
  float X, Y;
  int id, h, e, sh = mods & LUNA_MOD_SHIFT, add = sh || (mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER));
  Shape *a;
  to_slide(x, y, &X, &Y);
  drag_end();
  M.moved = 0;
  M.sole = 0;
  M.id = 0;
  M.clicks = clicks;
  M.x = M.x0 = x;
  M.y = M.y0 = y;
  g_pane = 0;
  if (g_tool == TOOL_PEN || g_tool == TOOL_MARK) {
    M.kind = M_DRAW;
    M.n = 0;
    M.cap = 512;
    free(M.pts);
    M.pts = xalloc(sizeof(float) * 1024);
    M.pts[0] = X;
    M.pts[1] = Y;
    M.n = 1;
    return;
  }
  if (g_tool == TOOL_ERASE) {
    M.kind = M_ERASE;
    M.op = ++g_op;
    erase_at(X, Y);
    return;
  }
  if (g_tool != TOOL_NONE) {
    M.kind = M_NEW;
    return;
  }
  if ((h = handle_at(x, y)) && !(D->edit > 0 && h >= H_ADJ)) {
    M.h = h;
    if (D->edit) ed_edit(D, 0, 0, 0, 0);
    drag_start(M_SIZE);
    return;
  }
  if ((e = table_edge(x, y))) {
    M.tcol = abs(e) - 1;
    drag_start(e > 0 ? M_COL : M_ROW);
    return;
  }
  if (D->edit > 0 && (a = shape_find(cur(), D->edit)) && !add) {
    Mat m = mat_inv(plain_mat(a));
    float lx, ly, t = 5 / Z();
    mat_pt(&m, X, Y, &lx, &ly);
    if (lx > t && ly > t && lx < a->w - t && ly < a->h - t) {
      if (a->tb) {
        int r, c;
        cell_at(a, X, Y, &r, &c);
        if (r != D->er || c != D->ec) ed_edit(D, a->id, r, c, 0);
      }
      text_press(x, y, mods, clicks);
      return;
    }
  }
  if (D->edit > 0 && sh && shape_find(cur(), D->edit) && hit_at(X, Y) == D->edit) {
    text_press(x, y, mods, clicks);
    return;
  }
  id = hit_at(X, Y);
  if (!id) {
    if (!add) sel_clear(D);
    else D->edit = 0;
    M.kind = M_BAND;
    g_asel = -1;
    touch();
    return;
  }
  a = shape_find(cur(), id);
  if (D->edit) D->edit = 0;
  if (clicks == 2) {
    sel_clear(D);
    sel_add(D, id, 0);
    if (a->ch) {
      post("c-chdata");
      return;
    }
    if (a->kind == K_SHAPE || a->tb) {
      int r = 0, c = 0;
      if (a->tb) cell_at(a, X, Y, &r, &c);
      ed_edit(D, id, r, c, 0);
      text_press(x, y, 0, a->tb || body_len(&a->b) ? 2 : 1);
    }
    touch();
    return;
  }
  M.sole = D->nsel == 1 && D->sel[0] == id;
  if (add) sel_add(D, id, 1);
  else if (!sel_has(D, id)) {
    sel_clear(D);
    sel_add(D, id, 0);
  }
  g_asel = -1;
  M.id = add ? 0 : id;
  if (sel_has(D, id)) {
    if ((mods & LUNA_MOD_ALT) && !add) {
      Clip *c = clip_copy(D);
      ed_paste(D, c, 0);
      clip_free(c);
      M.id = 0;
    }
    drag_start(M_MOVE);
  }
  touch();
}
static void release(double x, double y, int mods) {
  float X, Y, X0, Y0;
  int k = M.kind;
  to_slide(x, y, &X, &Y);
  to_slide(M.x0, M.y0, &X0, &Y0);
  if (k == M_MOVE && !M.moved && M.id && !(mods & (LUNA_MOD_SHIFT | LUNA_MOD_CONTROL | LUNA_MOD_SUPER))) {
    Shape *a = shape_find(cur(), M.id);
    if (a && !a->grp && (a->tb ? M.sole : a->kind == K_SHAPE && !a->path && (M.sole || a->ph || (a->fill.type == FI_NONE && !a->line.on)))) {
      int r = 0, c = 0;
      if (a->tb) cell_at(a, X, Y, &r, &c);
      ed_edit(D, a->id, r, c, 0);
      drag_end();
      text_press(x, y, 0, 1);
      M.kind = M_NONE;
      return;
    }
    if (a && a->grp && M.sole == 0 && D->nsel > 1) { /* a click inside a group keeps the group */ }
  }
  else if (k == M_BAND && M.moved) {
    Slide *s = cur();
    int i;
    float x0 = fminf(X, X0), y0 = fminf(Y, Y0), x1 = fmaxf(X, X0), y1 = fmaxf(Y, Y0);
    for (i = 0; i < s->n; i++) {
      Rect b = shape_box(&s->s[i]);
      if (b.x >= x0 && b.y >= y0 && b.x + b.w <= x1 && b.y + b.h <= y1) sel_add(D, s->s[i].id, 0);
    }
  }
  else if (k == M_THUMB) {
    if (M.moved) {
      int t = drop_at(x, y);
      ed_slide_move(D, D->s.cur, t);
      changed();
    }
  }
  else if (k == M_DRAW) ink_done();
  else if (k == M_NEW) {
    int g = g_tool;
    float w = fabsf(X - X0), h = fabsf(Y - Y0), nx = fminf(X, X0), ny = fminf(Y, Y0);
    g_tool = TOOL_NONE;
    if (!M.moved || w + h < 4) {
      w = h = 0;
    }
    if (g == TOOL_TEXT) {
      text_box("", nx, w > 20 ? ny : ny - 18, w > 20 ? w : 260);
      if (one()) ed_edit(D, D->sel[0], 0, 0, 0);
    }
    else if (geos[g].group == 'l') {
      Shape a = shape_make(K_LINE, g, 0, 0, 0, 0);
      float p[4] = { X0, Y0, X, Y };
      if (!(w + h > 0)) {
        p[2] = X0 + 140;
        p[3] = Y0;
      }
      else if (mods & LUNA_MOD_SHIFT) {
        if (w > h * 2) p[3] = Y0;
        else if (h > w * 2) p[2] = X0;
        else {
          p[2] = X0 + (X > X0 ? w : -w);
          p[3] = Y0 + (Y > Y0 ? w : -w);
        }
      }
      line_set(&a, p);
      if (strcmp(geos[g].prst, "line")) a.line.tail = EN_ARROW;
      a.c0 = site_at(p[0], p[1], 0, &a.s0);
      a.c1 = site_at(p[2], p[3], 0, &a.s1);
      ed_insert(D, a);
      slide_glue(slide_w(D, D->s.cur));
    }
    else {
      Shape a;
      if (!(w + h > 0)) {
        w = 150;
        h = 100;
        nx -= 75;
        ny -= 50;
      }
      else if (mods & LUNA_MOD_SHIFT) {
        w = h = fmaxf(w, h);
        if (X < X0) nx = X0 - w;
        if (Y < Y0) ny = Y0 - h;
      }
      a = shape_make(K_SHAPE, g, nx, ny, fmaxf(w, 4), fmaxf(h, 4));
      ed_insert(D, a);
    }
    changed();
  }
  drag_end();
  touch();
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  static double lt, lx, ly;
  static int n;
  (void)ud;
  g_mods = mods;
  if (S.on) {
    if (S.preview) {
      if (action == LUNA_PRESS) show_end();
      return 1;
    }
    return show_button(button, action, x, y);
  }
  if (action == LUNA_RELEASE) {
    int k = M.kind;
    if (k) release(x, y, mods);
    return k != M_NONE;
  }
  if (over_ui(x, y)) return 0;
  if (g_menu_on) {
    menu_close();
    return inside(g_view, x, y) || inside(g_tv, x, y);
  }
  n = g_now - lt < .45 && hypot(x - lx, y - ly) < 5 ? n + 1 : 1;
  lt = g_now;
  lx = x;
  ly = y;
  if (inside(g_view, x, y) || (inside(g_tv, x, y) && g_thumbs && !g_sorter) || (g_notes && inside(g_nv_, x, y))) {
    if (luna_focused_element() >= 0) luna_focus_element(-1);
  }
  else return 0;
  if (g_notes && !g_sorter && inside(g_nv_, x, y)) {
    drag_end();
    M.moved = 0;
    M.x0 = M.x = x;
    M.y0 = M.y = y;
    g_pane = 0;
    if (D->edit != -1) {
      sel_clear(D);
      ed_edit(D, -1, 0, 0, 0);
    }
    if (button == LUNA_MOUSE_BUTTON_RIGHT) {
      context_menu((float)x, (float)y, 0);
      return 1;
    }
    text_press(x, y, mods, n > 3 ? 3 : n);
    return 1;
  }
  if (g_sorter || inside(g_tv, x, y)) {
    int i = -1, k;
    if (g_sorter) {
      for (k = 0; k < D->s.n; k++) {
        Rect r = sort_cell(k);
        if (inside(r, x, y)) i = k;
      }
    }
    else {
      k = (int)floorf(((float)y - g_tv.y - 4 + g_ty) / th_row());
      if (k >= 0 && k < D->s.n) i = k;
    }
    g_pane = 1;
    drag_end();
    if (i < 0) {
      ed_edit(D, 0, 0, 0, 0);
      touch();
      return 1;
    }
    go_slide(i);
    if (button == LUNA_MOUSE_BUTTON_RIGHT) {
      context_menu((float)x, (float)y, 1);
      return 1;
    }
    if (n == 2 && g_sorter) {
      sorter_set(0);
      return 1;
    }
    M.kind = M_THUMB;
    M.moved = 0;
    M.x0 = M.x = x;
    M.y0 = M.y = y;
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    float X, Y;
    int id;
    to_slide(x, y, &X, &Y);
    g_pane = 0;
    g_tool = TOOL_NONE;
    id = hit_at(X, Y);
    if (!(D->edit > 0 && id == D->edit)) {
      if (!id) sel_clear(D);
      else if (!sel_has(D, id)) {
        sel_clear(D);
        sel_add(D, id, 0);
      }
    }
    touch();
    context_menu((float)x, (float)y, 0);
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_LEFT) press(x, y, mods, n > 3 ? 3 : n);
  return 1;
}
static int on_move(double x, double y, void *ud) {
  float X, Y, X0, Y0;
  (void)ud;
  if (S.on) {
    if (!S.preview) show_move(x, y);
    return 0;
  }
  if (M.kind == M_NONE) {
    if (g_tool >= 0 && geos[g_tool].group == 'l') redraw();
    return 0;
  }
  if (hypot(x - M.x0, y - M.y0) > (MOBILE ? 6 : 3)) M.moved = 1;
  M.x = x;
  M.y = y;
  to_slide(x, y, &X, &Y);
  to_slide(M.x0, M.y0, &X0, &Y0);
  if (M.kind == M_TEXT) {
    if (M.moved) text_drag(x, y);
  }
  else if (M.kind == M_MOVE && M.moved) {
    float dx = X - X0, dy = Y - Y0, m[3];
    if (g_mods & LUNA_MOD_SHIFT) {
      if (fabsf(dx) > fabsf(dy)) dy = 0;
      else dx = 0;
    }
    m[0] = M.box.x + dx;
    m[1] = m[0] + M.box.w / 2;
    m[2] = m[0] + M.box.w;
    dx += snap(0, m, 3, 6 / Z(), &g_gx);
    m[0] = M.box.y + dy;
    m[1] = m[0] + M.box.h / 2;
    m[2] = m[0] + M.box.h;
    dy += snap(1, m, 3, 6 / Z(), &g_gy);
    if (dx != M.dx || dy != M.dy) {
      ed_move(D, dx - M.dx, dy - M.dy, M.op);
      M.dx = dx;
      M.dy = dy;
      touch();
    }
  }
  else if (M.kind == M_SIZE && M.moved) size_drag(X, Y, g_mods & LUNA_MOD_SHIFT);
  else if ((M.kind == M_COL || M.kind == M_ROW) && M.moved && M.o.tb) {
    const Table *o = shape_find(M.from, M.o.id)->tb;
    Slide *s;
    Shape *a;
    int i = M.tcol;
    deck_begin(D, M.op);
    s = slide_w(D, D->s.cur);
    a = shape_find(s, M.o.id);
    if (M.kind == M_COL) {
      float t = o->cw[i] + o->cw[i + 1], w = CLAMP(o->cw[i] + X - X0, 12, t - 12);
      a->tb->cw[i] = w;
      a->tb->cw[i + 1] = t - w;
    }
    else a->tb->rh[i] = fmaxf(o->rh[i] + Y - Y0, 8);
    table_fit(&D->s, a);
    touch();
  }
  else if (M.kind == M_DRAW) {
    if (M.n >= M.cap) {
      M.cap *= 2;
      M.pts = xrealloc(M.pts, sizeof(float) * 2 * (size_t)M.cap);
    }
    M.pts[M.n * 2] = X;
    M.pts[M.n * 2 + 1] = Y;
    M.n++;
  }
  else if (M.kind == M_ERASE) erase_at(X, Y);
  else if (M.kind == M_NEW && M.moved && g_tool >= 0 && geos[g_tool].group != 'l') {
    g_gx = g_gy = NAN;
  }
  redraw();
  return 1;
}
static void draw_new(void) {
  if (M.kind == M_NEW && M.moved) {
    float p = g_px, x0 = (float)M.x0 * p, y0 = (float)M.y0 * p, x1 = (float)M.x * p, y1 = (float)M.y * p;
    if (g_tool >= 0 && geos[g_tool].group == 'l') seg(x0, y0, x1, y1, 2 * p, ACCENT, 1);
    else frame(fminf(x0, x1), fminf(y0, y1), fabsf(x1 - x0), fabsf(y1 - y0), 1.5f * p, ACCENT, 1);
  }
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  (void)ud;
  luna_get_pointer(&x, &y);
  if (S.on) {
    static double last;
    if (!S.preview && fabs(dy) > .2 && g_now - last > .35) {
      last = g_now;
      if (dy < 0) show_next();
      else show_prev();
    }
    return 1;
  }
  if (over_ui(x, y)) return 0;
  if (inside(g_tv, x, y) && g_thumbs && !g_sorter) {
    menu_close();
    g_ty -= (float)dy * 40;
    redraw();
    return 1;
  }
  if (g_notes && inside(g_nv_, x, y) && !g_sorter) {
    TBox t;
    if (notes_box(&t)) {
      g_ny = CLAMP(g_ny - (float)dy * 24, 0, fmaxf(t.lay->h + 16 - g_nv_.h * .75f, 0));
      tlay_free(t.lay);
      redraw();
    }
    return 1;
  }
  if (!inside(g_view, x, y)) return 0;
  menu_close();
  if (g_sorter) {
    g_sy -= (float)dy * 40;
    redraw();
    return 1;
  }
  if (g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) {
    set_zoom(g_zoom * (float)pow(1.1, dy), (float)x, (float)y);
    return 1;
  }
  if ((g_mods & LUNA_MOD_SHIFT) && !dx) {
    dx = dy;
    dy = 0;
  }
  g_sx -= (float)dx * 40;
  g_sy -= (float)dy * 40;
  {
    static double last;
    float w = g_sy;
    clamp_scroll();
    if (D->s.h * Z() + MARGIN * 2 <= g_view.h && fabs(dy) > .2 && g_now - last > .22) {
      last = g_now;
      if (dy < 0 && D->s.cur + 1 < D->s.n) go_slide(D->s.cur + 1);
      else if (dy > 0 && D->s.cur > 0) go_slide(D->s.cur - 1);
    }
    (void)w;
  }
  redraw();
  return 1;
}
/* Fingers: a tap is a click, a drag moves what it starts on or scrolls, a long press opens the menu, two fingers zoom. */
static struct {
  int on, drag, n, fired;
  int64_t id, id2;
  double x, y, x0, y0, x2, y2, t, d;
  float z;
} T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  (void)ud;
  if (S.on) {
    if (S.preview) {
      if (down) show_end();
      return 1;
    }
    if (down) {
      T.x0 = e->x;
      T.y0 = e->y;
      S.moved = g_now;
      if (S.tool) return show_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, e->x, e->y);
      return !inside(el_box(g_el[E_SBAR]), e->x, e->y) && !(S.pres && !inside((Rect) {
        S.area.x / g_px, S.area.y / g_px, S.area.w / g_px, S.area.h / g_px
      }, e->x, e->y));
    }
    if (S.drawing) {
      if (up) S.drawing = 0;
      else show_move(e->x, e->y);
      return 1;
    }
    if (up && e->phase == LUNA_TOUCH_UP && !inside(el_box(g_el[E_SBAR]), T.x0, T.y0)) {
      double d = e->x - T.x0;
      if (d < -40) show_next();
      else if (d > 40) show_prev();
      else if (e->x < luna_window_width * .25f) show_prev();
      else show_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, e->x, e->y);
      return 1;
    }
    return 0;
  }
  if (down && !T.on) {
    if (over_ui(e->x, e->y)) return 0;
    if (g_menu_on) {
      menu_close();
      return inside(g_view, e->x, e->y);
    }
    if (!inside(g_view, e->x, e->y) && !(inside(g_tv, e->x, e->y) && g_thumbs && !g_sorter) && !(g_notes && inside(g_nv_, e->x, e->y) && !g_sorter)) return 0;
    T.on = 1;
    T.n = 1;
    T.id = e->id;
    T.x = T.x0 = e->x;
    T.y = T.y0 = e->y;
    T.t = g_now;
    T.fired = 0;
    T.drag = 0;
    if (inside(g_view, e->x, e->y) && !g_sorter) {
      float X, Y;
      int h;
      to_slide(e->x, e->y, &X, &Y);
      h = hit_at(X, Y);
      if (g_tool != TOOL_NONE || handle_at(e->x, e->y) || (h && sel_has(D, h) && !D->edit) || (D->edit > 0 && h == D->edit)) {
        T.drag = 2;
        on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL);
      }
    }
    redraw();
    return 1;
  }
  if (!T.on) return 0;
  if (down) {
    if (T.drag == 2) drag_end();
    T.id2 = e->id;
    T.x2 = e->x;
    T.y2 = e->y;
    T.n = 2;
    T.z = g_zoom;
    T.d = hypot(T.x - T.x2, T.y - T.y2);
    T.fired = 1;
    T.drag = 0;
    return 1;
  }
  if (T.n == 2) {
    if (e->id == T.id) {
      T.x = e->x;
      T.y = e->y;
    }
    else {
      T.x2 = e->x;
      T.y2 = e->y;
    }
    if (up) {
      T.n = 1;
      if (e->id == T.id) T.on = 0;
    }
    else if (T.d > 20 && !g_sorter) set_zoom(T.z * (float)(hypot(T.x - T.x2, T.y - T.y2) / T.d), (float)(T.x + T.x2) / 2, (float)(T.y + T.y2) / 2);
    return 1;
  }
  if (e->id != T.id) return 1;
  if (T.drag == 2) {
    if (up) {
      T.on = 0;
      on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_RELEASE, 0, e->x, e->y, NULL);
    }
    else on_move(e->x, e->y, NULL);
    return 1;
  }
  if (up) {
    T.on = 0;
    if (T.drag == 1 && !g_sorter && inside(g_view, T.x0, T.y0) && D->s.w * Z() + MARGIN * 1.3f <= g_view.w && fabs(e->x - T.x0) > 60 && fabs(e->x - T.x0) > 2 * fabs(e->y - T.y0)) go_slide(D->s.cur + (e->x < T.x0 ? 1 : -1));
    if (!T.drag && !T.fired && e->phase == LUNA_TOUCH_UP) {
      on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL);
      on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_RELEASE, 0, e->x, e->y, NULL);
    }
    return 1;
  }
  if (!T.fired) {
    if (!T.drag && hypot(e->x - T.x0, e->y - T.y0) > 9) T.drag = 1;
    if (T.drag) {
      if (inside(g_tv, T.x0, T.y0) && g_thumbs) g_ty -= (float)(e->y - T.y);
      else if (g_notes && inside(g_nv_, T.x0, T.y0)) g_ny = fmaxf(g_ny - (float)(e->y - T.y), 0);
      else {
        g_sx -= (float)(e->x - T.x);
        g_sy -= (float)(e->y - T.y);
        if (!g_sorter) clamp_scroll();
      }
      redraw();
    }
  }
  T.x = e->x;
  T.y = e->y;
  return 1;
}

/* ── keyboard ──────────────────────────────────────────────────────── */
static Pos step(const Body *b, Pos p, int dir) {
  if (dir > 0) {
    if (p.o < b->p[p.p].n) p.o++;
    else if (p.p + 1 < b->n) {
      p.p++;
      p.o = 0;
    }
  }
  else if (p.o) p.o--;
  else if (p.p) {
    p.p--;
    p.o = b->p[p.p].n;
  }
  return p;
}
static int blank(const Body *b, Pos p) {
  const Para *q = &b->p[p.p];
  return p.o >= q->n || q->t[p.o].c <= 32 || q->t[p.o].c == 0x3000;
}
static Pos word_step(const Body *t, Pos p, int dir) {
  Pos a, b;
  if (dir > 0) {
    if (p.o >= t->p[p.p].n) return step(t, p, 1);
    word_at(t, p, &a, &b);
    if (pos_cmp(b, p) <= 0) b = step(t, p, 1);
    while (b.o < t->p[b.p].n && blank(t, b)) b.o++;
    return b;
  }
  if (!p.o) return step(t, p, -1);
  p.o--;
  while (p.o && blank(t, p)) p.o--;
  word_at(t, p, &a, &b);
  return pos_cmp(a, p) < 0 ? a : p;
}
static void go(Pos p, int shift, int aff) {
  D->car = p;
  if (!shift) D->anc = p;
  D->aff = aff;
  D->has_pend = 0;
  D->op = 0;
  g_follow = 1;
  touch();
}
static void text_line(int how, int shift) {                                      /* -1 up, 1 down, -2 start, 2 end of the line */
  TBox t;
  Mat v;
  Rect r;
  int l, aff = 0;
  Pos p;
  State q = D->edit == -1 ? notes_state() : D->s;
  if (!edit_box(&t, &v)) return;
  l = tbox_caret(&q, &t, D->car, D->aff, D->s.cur + 1, &r);
  if (abs(how) == 2) {
    const TLine *k = &t.lay->l[l];
    p = (Pos) {
      k->p, how < 0 ? k->a : k->b - (k->end == 2)
    };
    aff = how > 0 && !k->end;
    g_goal = -1;
  }
  else if (l + how < 0) p = (Pos) {
    0, 0
  };
  else if (l + how >= t.lay->n) p = body_end(t.b);
  else {
    const TLine *k = &t.lay->l[l + how];
    if (g_goal < 0) g_goal = r.x;
    p = tbox_hit(&q, &t, g_goal, k->y + k->h / 2 + t.dy, D->s.cur + 1, &aff);
  }
  tlay_free(t.lay);
  {
    float g = g_goal;
    go(p, shift, aff);
    g_goal = g;
  }
}
static int text_key(int key, int mods) {
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = mods & LUNA_MOD_SHIFT, word = mods & (MAC ? LUNA_MOD_ALT : LUNA_MOD_CONTROL), i;
  Body *b = edit_body(D);
  Pos p = D->car, x, y;
  if (!b) return 0;
  switch (key) {
  case LUNA_KEY_LEFT:
  case LUNA_KEY_RIGHT:
    i = key == LUNA_KEY_RIGHT ? 1 : -1;
    if (MAC && cmd) {
      text_line(i * 2, sh);
      return 1;
    }
    if (word) p = word_step(b, p, i);
    else if (has_tsel(D) && !sh) {
      tsel(D, &x, &y);
      p = i > 0 ? y : x;
    }
    else p = step(b, p, i);
    g_goal = -1;
    go(p, sh, 0);
    return 1;
  case LUNA_KEY_UP:
  case LUNA_KEY_DOWN:
    i = key == LUNA_KEY_DOWN ? 1 : -1;
    if (MAC && cmd) go(i > 0 ? body_end(b) : (Pos) {
      0, 0
    }, sh, 0);
    else text_line(i, sh);
    return 1;
  case LUNA_KEY_HOME:
  case LUNA_KEY_END:
    i = key == LUNA_KEY_END;
    if (cmd) go(i ? body_end(b) : (Pos) {
      0, 0
    }, sh, 0);
    else text_line(i ? 2 : -2, sh);
    return 1;
  case LUNA_KEY_ENTER:
  case LUNA_KEY_KP_ENTER:
    if (sh) ed_type(D, '\v');
    else ed_enter(D);
    changed();
    return 1;
  case LUNA_KEY_BACKSPACE:
  case LUNA_KEY_DELETE:
    i = key == LUNA_KEY_DELETE ? 1 : -1;
    if (word && !has_tsel(D)) D->car = word_step(b, p, i);
    ed_erase(D, i);
    changed();
    return 1;
  case LUNA_KEY_TAB: {
    Shape *s = D->edit > 0 ? shape_find(cur(), D->edit) : NULL;
    PFmt f;
    memset(&f, 0, sizeof f);
    if (s && s->tb) ed_tab_cell(D, sh ? -1 : 1);
    else if (!p.o || sh || has_tsel(D)) {
      f.lvl = sh ? -1 : 1;
      ed_pfmt(D, &f, P_LVL);
    }
    else ed_type(D, '\t');
    changed();
    return 1;
  }
  }
  return 0;
}
static int on_key(int key, int sc, int action, int mods, void *ud) {
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = mods & LUNA_MOD_SHIFT, alt = mods & LUNA_MOD_ALT, foc = luna_focused_element() >= 0, i;
  (void)sc;
  (void)ud;
  g_mods = key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER ? (action == LUNA_RELEASE ? 0 : mods) : mods;
  if (action == LUNA_RELEASE) return 0;
  if (S.on) {
    if (S.preview) {
      show_end();
      return 1;
    }
    return show_key(key, mods);
  }
#ifdef __EMSCRIPTEN__
  if (mods & LUNA_MOD_SUPER) cmd = 1;
#endif
  if (luna_ime_composing()) return foc ? 0 : 1;
  if (key == LUNA_KEY_ESCAPE) {
    if (g_menu_on) menu_close();
    else if (g_dlg) dlg_close();
    else if (g_find) find_open(0);
    else if (g_tool != TOOL_NONE) {
      g_tool = TOOL_NONE;
      drag_end();
    }
    else if (M.kind == M_MOVE || M.kind == M_SIZE) {
      int mv = M.moved;
      drag_end();
      if (mv) {
        deck_undo(D);
      }
    }
    else if (D->edit > 0) {
      int id = D->edit;
      ed_edit(D, 0, 0, 0, 0);
      sel_clear(D);
      sel_add(D, id, 0);
    }
    else sel_clear(D);
    touch();
    return 1;
  }
  if (g_dlg) {
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      if (g_dlg == DL_CHART && foc) {
        char id[24];
        int r, k, e = luna_focused_element();
        for (r = 0; r < GR; r++) for (k = 0; k < GC; k++) {
            snprintf(id, sizeof id, "g-%d-%d", r, k);
            if (by_id(id) == e) {
              snprintf(id, sizeof id, "g-%d-%d", r + 1, k);
              if (by_id(id) >= 0) {
                luna_focus_element(by_id(id));
                return 1;
              }
            }
          }
      }
      post("d-ok");
      return 1;
    }
    return foc ? 0 : 1;
  }
  if (cmd) {
    static const struct {
      int key;
      const char *c;
    } sc1[] = { {LUNA_KEY_N, "c-new"}, {LUNA_KEY_O, "c-open"}, {LUNA_KEY_S, "c-save"}, {LUNA_KEY_P, "save:pdf"}, {LUNA_KEY_F, "c-find"}, {LUNA_KEY_H, "c-find"}, {LUNA_KEY_B, "c-bold"}, {LUNA_KEY_I, "c-italic"}, {LUNA_KEY_U, "c-under"}, {LUNA_KEY_L, "c-left"}, {LUNA_KEY_E, "c-center"}, {LUNA_KEY_R, "c-right"}, {LUNA_KEY_J, "c-justify"}, {LUNA_KEY_K, "c-link"}, {LUNA_KEY_M, "c-addslide"}, {LUNA_KEY_D, "c-dup"}, {LUNA_KEY_G, "c-group"},
      {LUNA_KEY_Z, "c-undo"}, {LUNA_KEY_Y, "c-redo"}, {LUNA_KEY_X, "c-cut"}, {LUNA_KEY_C, "c-copy"}, {LUNA_KEY_V, "c-paste"}, {LUNA_KEY_A, "c-all"}, {LUNA_KEY_RIGHT_BRACKET, "c-bigger"}, {LUNA_KEY_LEFT_BRACKET, "c-smaller"}, {LUNA_KEY_0, "c-fit"}, {LUNA_KEY_EQUAL, "c-zoomin"}, {LUNA_KEY_MINUS, "c-zoomout"}, {LUNA_KEY_Q, "c-quit"}, {LUNA_KEY_W, "c-quit"}, {LUNA_KEY_ENTER, "c-show"}
    };
    if (foc && (key == LUNA_KEY_A || key == LUNA_KEY_C || key == LUNA_KEY_V || key == LUNA_KEY_X || key == LUNA_KEY_Z)) return 0;
    if (sh) {
      static const struct {
        int key;
        const char *c;
      } sc2[] = { {LUNA_KEY_Z, "c-redo"}, {LUNA_KEY_S, "save:pptx"}, {LUNA_KEY_V, "c-pasteplain"}, {LUNA_KEY_G, "c-ungroup"}, {LUNA_KEY_L, "c-bullet"}, {LUNA_KEY_ENTER, "c-show0"}, {LUNA_KEY_RIGHT_BRACKET, "z:0"}, {LUNA_KEY_LEFT_BRACKET, "z:1"}, {LUNA_KEY_H, "c-hide"} };
      for (i = 0; i < COUNT(sc2); i++) if (sc2[i].key == key) {
          post(sc2[i].c);
          return 1;
        }
    }
    for (i = 0; i < COUNT(sc1); i++) if (sc1[i].key == key) {
        post(sc1[i].c);
        return 1;
      }
  }
  if (key == LUNA_KEY_F5) {
    post(sh ? "c-show" : "c-show0");
    return 1;
  }
  if (key == LUNA_KEY_F3) {
    find_go(!!sh);
    return 1;
  }
  if (foc) {
    if ((key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) && g_find) {
      int e = luna_focused_element();
      post(e == by_id("q-b") ? "q-rep" : sh ? "q-prev" : "q-next");
      return 1;
    }
    return 0;
  }
  menu_close();
  if (D->edit && text_key(key, mods)) return 1;
  if (key == LUNA_KEY_PAGE_DOWN || key == LUNA_KEY_PAGE_UP) {
    go_slide(CLAMP(D->s.cur + (key == LUNA_KEY_PAGE_DOWN ? 1 : -1), 0, D->s.n - 1));
    return 1;
  }
  if (D->edit) return 1;
  if (g_pane || g_sorter) {
    i = D->s.cur;
    if (alt || (mods & LUNA_MOD_CONTROL)) {
      if (key == LUNA_KEY_UP) {
        ed_slide_move(D, i, i - 1);
        changed();
        return 1;
      }
      if (key == LUNA_KEY_DOWN) {
        ed_slide_move(D, i, i + 2);
        changed();
        return 1;
      }
    }
    int row = 1;
    if (g_sorter) {
      Rect a = sort_cell(0);
      while (row < D->s.n && sort_cell(row).y == a.y) row++;
    }
    switch (key) {
    case LUNA_KEY_UP:
      go_slide(MAX(i - row, 0));
      return 1;
    case LUNA_KEY_DOWN:
      go_slide(MIN(i + row, D->s.n - 1));
      return 1;
    case LUNA_KEY_LEFT:
      go_slide(i - 1);
      return 1;
    case LUNA_KEY_RIGHT:
      go_slide(i + 1);
      return 1;
    case LUNA_KEY_HOME:
      go_slide(0);
      return 1;
    case LUNA_KEY_END:
      go_slide(D->s.n - 1);
      return 1;
    case LUNA_KEY_DELETE:
    case LUNA_KEY_BACKSPACE:
      post("c-delslide");
      return 1;
    case LUNA_KEY_ENTER:
    case LUNA_KEY_KP_ENTER:
      if (g_sorter) sorter_set(0);
      else post("c-addslide");
      return 1;
    }
    return 1;
  }
  {
    float d = alt || (mods & LUNA_MOD_CONTROL) ? 1 : 6;
    static double last;
    static int op;
    if (key >= LUNA_KEY_RIGHT && key <= LUNA_KEY_UP) {
      if (!D->nsel) {
        if (key == LUNA_KEY_DOWN || key == LUNA_KEY_RIGHT) go_slide(D->s.cur + 1);
        else go_slide(D->s.cur - 1);
        return 1;
      }
      if (g_now - last > 1 || D->op != op) op = ++g_op;
      last = g_now;
      ed_move(D, key == LUNA_KEY_LEFT ? -d : key == LUNA_KEY_RIGHT ? d : 0, key == LUNA_KEY_UP ? -d : key == LUNA_KEY_DOWN ? d : 0, op);
      touch();
      return 1;
    }
  }
  switch (key) {
  case LUNA_KEY_DELETE:
  case LUNA_KEY_BACKSPACE:
    ed_delete_sel(D);
    changed();
    break;
  case LUNA_KEY_HOME:
    go_slide(0);
    break;
  case LUNA_KEY_END:
    go_slide(D->s.n - 1);
    break;
  case LUNA_KEY_TAB: {
    Slide *s = cur();
    int k = D->nsel ? shape_index(s, D->sel[0]) : sh ? 0 : -1;
    if (s->n) {
      k = (k + (sh ? -1 : 1) + s->n) % s->n;
      sel_clear(D);
      sel_add(D, s->s[k].id, 0);
      touch();
    }
    break;
  }
  case LUNA_KEY_ENTER:
  case LUNA_KEY_KP_ENTER:
  case LUNA_KEY_F2: {
    Shape *s = one();
    if (s && s->ch) post("c-chdata");
    else if (s && (s->kind == K_SHAPE || s->tb)) {
      ed_edit(D, s->id, 0, 0, 1);
      touch();
    }
    break;
  }
  }
  return 1;
}
static int on_char(unsigned int c, void *ud) {
  (void)ud;
  if (S.on) return 1;
  if (g_dlg || luna_focused_element() >= 0) return 0;
  if (c < 32 || c == 127 || (c >= 0xF700 && c < 0xF900) || (c < 128 && ((g_mods & (LUNA_MOD_SUPER | (MAC ? LUNA_MOD_CONTROL : 0))) || ((g_mods & LUNA_MOD_CONTROL) && !(g_mods & LUNA_MOD_ALT))))) return 1;
  if (!D->edit) {
    Shape *s = one();
    if (g_pane || g_sorter || !s || s->kind != K_SHAPE || s->path) return 1;
    ed_edit(D, s->id, 0, 0, 1);
  }
  ed_type(D, c);
  changed();
  return 1;
}

/* ── the frame ─────────────────────────────────────────────────────── */
static void side_panel(void) {                                                    /* the animations of this slide */
  static unsigned rev;
  static int id, sel = -2;
  Slide *s = cur();
  Buf o = {0};
  int i, n = 0;
  if (!g_side || (rev == s->rev && id == s->id && sel == g_asel)) return;
  rev = s->rev;
  id = s->id;
  sel = g_asel;
  buf_str(&o, "<div class=\"sh\">Animations</div>");
  if (!s->na) buf_str(&o, "<div class=\"se\">Select a shape and add an effect from Entrance, Emphasis or Exit on the Animations tab.</div>");
  for (i = 0; i < s->na; i++) {
    const Anim *a = &s->an[i];
    Shape *q = NULL;
    int k;
    char t[200], *txt = NULL;
    for (k = 0; k < s->n && !q; k++) if (s->s[k].id == a->target || s->s[k].grp == a->target) q = &s->s[k];
    if (a->start == ST_CLICK) n++;
    if (q && q->kind == K_SHAPE && body_len(&q->b)) {
      k = a->para >= 0 && a->para < q->b.n ? a->para : 0;
      txt = body_text(&q->b, (Pos) {
        k, 0
      }, (Pos) {
        k, q->b.p[k].n
      });
    }
    snprintf(t, sizeof t, "%d", n);
    buf_fmt(&o, "<div class=\"ai%s\" id=\"a-%d\" onclick=\"cmd\"><div class=\"an\">%s</div><div class=\"ax\"><div class=\"a1\" translate=\"no\">", i == g_asel ? " on" : "", i, a->start == ST_CLICK ? t : a->start == ST_WITH ? _("+") : "→");
    hesc(&o, txt && *txt ? txt : q ? shape_kind_name(q) : "");
    (buf_fmt(&o, "</div><div class=\"a2\">"), buf_fmt(&o, _("%s, %s, %g s"), a->cls == AN_ENTR ? _("Entrance") : a->cls == AN_EMPH ? _("Emphasis") : _("Exit"), fx_name[a->fx], a->dur), buf_fmt(&o, "</div></div></div>"));
    free(txt);
  }
  html(E_SIDE, o.p);
  free(o.p);
}
static void ui_sync(int all) {
  static char ts[5][400];
  char t[5][400];
  Fmt f = cur_fmt(D);
  PFmt p = cur_pfmt(D);
  Shape *s = first_sel();
  Slide *sl = cur();
  int i, tx = D->edit || (s && (s->kind == K_SHAPE || s->tb)), g = s && !s->tb && !s->ch;
  char id[8];
  {
    static int was = -1;
    int m = (g || (D->nsel > 1)) | (s && s->tb) << 1 | (s && s->ch) << 2;
    if (m != was || all) {
      was = m;
      for (i = 0; i < 3; i++) {
        snprintf(id, sizeof id, "r-%c", "gbc"[i]);
        luna_dom_set_attr(by_id(id), "class", (m >> i & 1) ? g_tab == "gbc"[i] ? "tab ctx on" : "tab ctx" : "tab ctx off");
        luna_dom_restyle(by_id(id));
      }
    }
    if ((g_tab == 'g' && !(m & 1)) || (g_tab == 'b' && !(m & 2)) || (g_tab == 'c' && !(m & 4))) {
      set_tab('h');
      all = 1;
    }
  }
{ const struct {
      const char *id;
      int on;
    } st[] = { {"c-bold", tx && f.b == T_ON}, {"c-italic", tx && f.i == T_ON}, {"c-under", tx && f.u == T_ON}, {"c-strike", tx && f.s == T_ON}, {"c-super", tx && f.va > 0}, {"c-sub", tx && f.va < 0}, {"c-bullet", tx && p.bullet == BU_CHAR}, {"p-number", tx && p.bullet == BU_NUM}, {"c-left", tx && p.align == AL_LEFT}, {"c-center", tx && p.align == AL_CENTER}, {"c-right", tx && p.align == AL_RIGHT}, {"c-justify", tx && p.align == AL_JUST}, {"c-textbox", g_tool == TOOL_TEXT}, {"c-select", g_tool == TOOL_NONE}, {"c-pen", g_tool == TOOL_PEN}, {"c-marker", g_tool == TOOL_MARK}, {"c-eraser", g_tool == TOOL_ERASE}, {"c-trclick", sl->tr.click}, {"p-trauto", sl->tr.after >= 0}, {"c-bypara", g_bypara}, {"c-side", g_side}, {"c-hide", sl->hidden}, {"c-normal", !g_sorter}, {"c-sorter", g_sorter}, {"c-thumbs", g_thumbs}, {"c-notes", g_notes}, {"c-guides", g_guides}, {"c-snap", g_snap}, {"c-thead", s && s->tb && s->tb->header}, {"c-tband", s && s->tb && s->tb->band}, {"c-chleg", s && s->ch && s->ch->legend}, {"c-chlab", s && s->ch && s->ch->labels}, {"c-chgrid", s && s->ch && s->ch->grid}, {"w-sorter", g_sorter}, {"w-notes", g_notes} };
    static int8_t was[COUNT(st)];
    for (i = 0; i < COUNT(st); i++) if (all || was[i] != st[i].on + 1) {
        was[i] = (int8_t)(st[i].on + 1);
        set_cls(st[i].id, st[i].on);
      }
  }
  if (g_tab == 't') for (i = 0; i < TR_COUNT; i++) {
      snprintf(id, sizeof id, "tr:%d", i);
      set_cls(id, sl->tr.type == i);
    }
  if (g_tab == 'd') for (i = 0; i < ntheme; i++) {
      snprintf(t[0], 20, "theme:%d", i);
      set_cls(t[0], D->s.theme_no == i);
    }
  snprintf(t[0], 400, "%.300s%s", *g_path ? base_name(g_path) : _("Untitled presentation"), deck_dirty(D) ? " •" : "");
  snprintf(t[1], 400, _("Slide %d / %d%s"), D->s.cur + 1, D->s.n, g_tool != TOOL_NONE && g_tool > TOOL_PEN ? _("   Drag on the slide to place it (Esc cancels)") : "");
  snprintf(t[2], 400, "%.0f%%", g_zoom * 100);
  {
    const char *n = str_get(f.font);
    snprintf(t[3], 400, "%.60s", !tx ? "" : *n == '+' ? str_get(n[2] == 'j' ? D->s.th.major : D->s.th.minor) : n);
  }
  if (tx) snprintf(t[4], 400, "%g", f.size / 10.);
  else *t[4] = 0;
  static const char *const tid[5] = { "title", "stat", "zoomv", "v-font", "v-size" };
  for (i = 0; i < 5; i++) if (strcmp(t[i], ts[i]) || (all && i > 2)) {
      set_txt(tid[i], t[i]);
      if (!i) {
        char w[500];
        snprintf(w, sizeof w, "%s - " PRE_NAME, t[0]);
        luna_platform_set_title(w);
      }
      strcpy(ts[i], t[i]);
    }
  side_panel();
}
static void script(void);
static void on_frame(double dt, void *ud) {
  static int blink = -1;
  int i, n = g_ncmd, b;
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
  if (S.on) {
    if (show_frame()) redraw();
    if (S.on) {
      show_ui();
      redraw();
    }
  }
  if (T.on && T.n == 1 && !T.drag && !T.fired && g_now - T.t > .55) {
    T.fired = 1;
    on_button(LUNA_MOUSE_BUTTON_RIGHT, LUNA_PRESS, 0, T.x, T.y, NULL);
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  if (g_ui && !S.on) {
    b = g_ui;
    g_ui = 0;
    ui_sync(b == 2 || g_frames < 3);
  }
  b = fmod(g_now - g_blink, 1.06) < .56;
  if ((D->edit && b != blink) || T.on || g_toast_end) {
    blink = b;
    redraw();
  }
}
static void on_render(int fw, int fh, void *ud) {
  static float zw;
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw;
  g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  g_budget = *g_shot ? 50 : 2;
  {
    int nar = luna_window_width < 720;
    if (nar != g_narrow) {
      g_narrow = nar;
      g_thumbs = !nar;
      g_notes = !nar;
      show(E_THUMBS, g_thumbs && !g_sorter);
      show(E_NOTES, g_notes && !g_sorter);
      g_ui = 2;
    }
  }
  g_view = el_box(g_el[E_VIEW]);
  g_tv = g_thumbs && !g_sorter ? el_box(g_el[E_THUMBS]) : (Rect) {
    0, 0, 0, 0
  };
  g_nv_ = g_notes && !g_sorter ? el_box(g_el[E_NOTES]) : (Rect) {
    0, 0, 0, 0
  };
  if (g_fit && !g_sorter) {
    zoom_fit();
    if (fabsf(zw - g_zoom) > .001f) {
      zw = g_zoom;
      g_ui = MAX(g_ui, 1);
      redraw();
    }
  }
  else if (!g_sorter) clamp_scroll();
  if (g_follow) {
    g_follow = 0;
    follow();
  }
  luna_invalidate_gl_state();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glClearColor(.918f, .902f, .89f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  g_nv = 0;
  g_bound = 0;
  if (show_on()) show_draw();
  else {
    if (g_view.w > 20 && g_view.h > 20) {
      if (g_sorter) draw_sorter();
      else {
        clip(g_view);
        if (S.on) {
          show_draw();
        }
        else {
          canvas_draw();
          draw_overlay();
          draw_badges();
          draw_new();
        }
      }
    }
    draw_thumbs();
    if (g_nv_.h > 10) {
      clip(g_nv_);
      notes_draw();
    }
    if (!S.on && !g_sorter && D->edit) draw_text_sel();
  }
  noclip();
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  {
    static Rect at;
    static int was = -1;
    int want = !S.on && !g_dlg && (D->edit || (!MOBILE && one() && one()->kind == K_SHAPE && !g_pane));
    if (luna_focused_element() >= 0) was = -1;
    else if (want != was || (want && memcmp(&at, &g_caret, sizeof at))) {
      if (want || was > 0) luna_text_input(want, g_caret.x, g_caret.y, 1, g_caret.h);
      was = want;
      at = g_caret;
    }
  }
  g_frames++;
  if (g_frames < 6) redraw();
  if (*g_shot && g_script_end && g_frames == g_script_end + 20) luna_request_screenshot(g_shot);
  luna_flush_pending_screenshot();
  if (*g_shot && g_script_end && g_frames > g_script_end + 24) exit(0);
}
static int on_close(void *ud) {
  (void)ud;
  if (g_quit || !deck_dirty(D)) return 1;
  if (S.on) show_end();
  post("c-quit");
  return 0;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  int i;
  (void)ud;
  for (i = 0; i < n; i++) {
    if (is_image(p[i])) g_imgto = 0;
    snprintf(c, sizeof c, "%s:%s", is_image(p[i]) ? "image" : "open", p[i]);
    post(c);
  }
}
static void on_focus(int f, void *ud) {
  (void)ud;
  g_focus = f;
  g_mods = 0;
  redraw();
}
static unsigned char *res(const char *p, size_t *n) {
  return g_luna_platform.read_resource ? g_luna_platform.read_resource(p, n) : NULL;
}
static unsigned char *role(int r, size_t *n) {
  return g_luna_platform.load_font ? g_luna_platform.load_font(r, n) : NULL;
}
static void on_init(void *ud) {
  int i;
  (void)ud;
  font_resource = res;
  font_role = role;
  luna_register_js_handler("cmd", on_cmd);
  luna_wire_onclick_handlers();
  for (i = 0; i < E_COUNT; i++) {
    g_el[i] = by_id(el_id[i]);
    luna_dom_track(&g_el[i]);
  }
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(360, 320, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_arg) open_file(g_arg);
  g_ui = 2;
}
/* BPRE_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,button[,mods]]] click or drag | &x,y,x2,y2 the same in slide points | =id,text | !frames */
static void script(void) {
  static const char *s;
  static int wait;
  char t[600];
  int n;
  float a[6] = { 0, 0, -1, -1, 0, 0 };
  if (!s) s = g_script;
  if (g_frames < 8 || g_frames % 4) return;
  if (wait > 0) {
    wait -= 4;
    return;
  }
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
  else if (*t == '!') wait = atoi(t + 1);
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
  else if (*t == '%' || *t == '&') {
    n = sscanf(t + 1, "%f,%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]);
    if (*t == '&') {
      a[0] = slide_x() + a[0] * Z();
      a[1] = slide_y() + a[1] * Z();
      if (n > 3) {
        a[2] = slide_x() + a[2] * Z();
        a[3] = slide_y() + a[3] * Z();
      }
    }
    on_button((int)a[4], LUNA_PRESS, (int)a[5], a[0], a[1], NULL);
    if (n > 3) {
      on_move(a[0] + (a[2] - a[0]) * .3, a[1] + (a[3] - a[1]) * .3, NULL);
      on_move((a[0] + a[2]) / 2, (a[1] + a[3]) / 2, NULL);
      on_move(a[2], a[3], NULL);
      a[0] = a[2];
      a[1] = a[3];
    }
    if (strcmp(t + strlen(t) - 1, "+")) on_button((int)a[4], LUNA_RELEASE, (int)a[5], a[0], a[1], NULL);
  }
  else post(t);
}

static const char css[] =
  ":root{--fg:#2a2320;--line:#e2dbd5;--dim:#746a63;--hover:#fbe9e0;--on:#f7d3c1;--accent:#c8501e}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:13px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}"
  "#top{height:40px;flex-shrink:0;background:var(--accent);display:flex;align-items:center;padding:0 8px;gap:2px;overflow-x:auto;overflow-y:hidden}"
  ".tb{width:32px;height:30px;border-radius:6px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:#fff;font-size:14px;flex-shrink:0}.tb:hover{background:rgba(255,255,255,.2)}"
  ".tab{height:30px;padding:0 11px;border-radius:6px;display:flex;align-items:center;cursor:pointer;color:#fff;flex-shrink:0;white-space:nowrap}.tab:hover{background:rgba(255,255,255,.16)}.tab.on{background:rgba(255,255,255,.27);font-weight:700}.ctx{color:#ffe08a}"
  "#title{flex:1;text-align:right;padding-right:10px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;color:#fff;min-width:0}.go{height:28px;padding:0 14px;border-radius:14px;background:#fff;color:var(--accent);font-weight:700;display:flex;align-items:center;gap:7px;cursor:pointer;flex-shrink:0;white-space:nowrap}.go:hover{background:#ffe9de}"
  "#ribbon{height:90px;flex-shrink:0;background:#fff;border-bottom:1px solid var(--line);overflow-x:auto;overflow-y:hidden}"
  ".pane{display:flex;height:88px;padding:5px 4px 0 4px}.grp{display:flex;flex-direction:column;flex-shrink:0;padding:0 8px;border-right:1px solid var(--line);height:80px}.gb{display:flex;height:62px;align-items:center;gap:4px}"
  ".rows{display:flex;flex-direction:column;gap:3px}.row{display:flex;gap:2px;height:28px;align-items:center}.cap{height:16px;font-size:11px;color:var(--dim);text-align:center;white-space:nowrap}"
  ".b{min-width:28px;height:28px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0;white-space:nowrap}.b:hover,.bb:hover,.dd:hover,.th:hover{background:var(--hover)}.b.on,.bb.on{background:var(--on)}"
  ".lb{justify-content:flex-start;padding:0 8px 0 6px;gap:6px}.bb{min-width:56px;height:60px;padding:0 7px;border-radius:6px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px;cursor:pointer;white-space:nowrap;flex-shrink:0}"
  ".ic{font-size:14px}.bb .ic{font-size:19px;color:var(--accent)}.lb .ic{color:var(--accent)}.bl{font-size:12px;white-space:nowrap}"
  ".dd{height:26px;border:1px solid var(--line);border-radius:5px;display:flex;align-items:center;justify-content:space-between;padding:0 7px;cursor:pointer;background:#fff;flex-shrink:0}.dd.font{width:150px}.dd.size{width:58px}.dv{white-space:nowrap;overflow:hidden;font-size:12px}.sm{font-size:9px;color:var(--dim);padding-left:4px}"
  ".th{width:78px;height:62px;border-radius:6px;padding:3px;display:flex;flex-direction:column;align-items:center;gap:2px;cursor:pointer;flex-shrink:0}.th.on{background:var(--on)}.tp{width:72px;height:41px;border:1px solid var(--line);border-radius:3px;display:flex;flex-direction:column;justify-content:space-between;padding:3px 5px 0 5px}.ta{font-size:14px;font-weight:700}.tc{display:flex;height:9px}.td{flex:1;height:6px}.tn{font-size:11px;white-space:nowrap}"
  "#mid{flex:1;min-height:0;display:flex}#thumbs{width:196px;flex-shrink:0;border-right:1px solid var(--line)}#cen{flex:1;min-width:0;display:flex;flex-direction:column}#view{flex:1;min-height:0}#notes{height:92px;flex-shrink:0;border-top:1px solid var(--line);cursor:text}"
  "#side{width:238px;flex-shrink:0;background:#fff;border-left:1px solid var(--line);overflow-y:auto;padding:8px}.sh{font-weight:700;height:26px}.se{color:var(--dim);line-height:20px;font-size:12px}.ai{display:flex;gap:8px;align-items:center;height:44px;padding:0 6px;border-radius:6px;cursor:pointer}.ai:hover{background:var(--hover)}.ai.on{background:var(--on)}.an{width:24px;text-align:center;font-weight:700;color:var(--accent)}.ax{flex:1;min-width:0}.a1{white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-size:12px}.a2{font-size:11px;color:var(--dim)}"
  "#bottom{height:28px;flex-shrink:0;background:#f7f4f1;border-top:1px solid var(--line);display:flex;align-items:center;padding:0 8px;gap:4px;font-size:12px;color:var(--dim)}#stat{flex:1;white-space:nowrap;overflow:hidden}#zoomv{width:44px;text-align:center;cursor:pointer}#bottom .b{height:22px}#bottom .ic{font-size:12px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#fff;border:1px solid var(--line);border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.22);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:28px;display:flex;align-items:center;gap:9px;padding:0 9px;border-radius:5px;cursor:pointer;white-space:nowrap}.mi:hover{background:var(--hover)}.mi .ic{width:17px;text-align:center;color:var(--accent);font-size:12px;flex-shrink:0}.mi.on{font-weight:700}.sep{height:1px;background:var(--line);margin:4px 6px}"
  ".sws{display:flex;flex-wrap:wrap;gap:3px;padding:6px 7px}.sw{width:21px;height:21px;border-radius:4px;border:1px solid #cfc6bf;cursor:pointer}.sw:hover{border:2px solid var(--accent)}.sl{width:30px;height:30px;border-radius:4px;display:flex;align-items:center;justify-content:center;font-size:15px;cursor:pointer}.sl:hover{background:var(--hover)}.sy{gap:3px}"
  ".gh{height:22px;padding:5px 6px 0 6px;font-size:11px;color:var(--dim)}.gg{display:flex;flex-wrap:wrap;gap:2px;padding:0 4px}.gi{width:28px;height:28px;border-radius:4px;cursor:pointer;background-size:22px 22px;background-position:center;background-repeat:no-repeat}.gi:hover{background-color:var(--on)}"
  ".lays{display:flex;flex-wrap:wrap;gap:4px;padding:4px}.ly{width:140px;border-radius:6px;padding:5px;display:flex;flex-direction:column;align-items:center;gap:3px;cursor:pointer}.ly:hover{background:var(--hover)}.lo{width:128px;flex-shrink:0;border:1px solid var(--line)}.lp{width:100%;height:100%;background-size:100% 100%}.ln{font-size:11px;white-space:nowrap;overflow:hidden;width:130px;text-align:center}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(40,28,20,.34);display:flex;align-items:center;justify-content:center;z-index:60}#dlg{width:430px;max-width:96%;background:#fff;border-radius:12px;box-shadow:0 14px 44px rgba(0,0,0,.3);padding:20px;display:flex;flex-direction:column;gap:12px}#dlg.wide{width:680px}"
  ".dt{font-size:16px;font-weight:700}.dm{line-height:21px}.dl{font-size:12px;color:var(--dim);line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:12px}.di{width:100%;height:32px;border:1px solid #cbbfb7;border-radius:6px;padding:0 9px;background:#fff;color:var(--fg);font-size:14px}.di:focus{border:1px solid var(--accent)}"
  ".segs{display:flex;gap:6px;flex-wrap:wrap}.seg{height:28px;padding:0 14px;border-radius:14px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;white-space:nowrap}.seg:hover{background:var(--hover)}.seg.on{background:var(--on);font-weight:700}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;padding-top:4px}.btn{height:32px;padding:0 17px;border-radius:7px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;background:#fff;white-space:nowrap}.btn:hover{background:var(--hover)}.pri{background:var(--accent);color:#fff;border-color:var(--accent)}.pri:hover{background:#dc6330}"
  ".list{height:260px;overflow-y:auto;border:1px solid var(--line);border-radius:6px;padding:3px}.grid{overflow-x:auto;padding:6px}.gr{display:flex;height:28px}.ci{width:98px;height:28px;flex-shrink:0;border:1px solid var(--line);padding:0 6px;font-size:13px;background:#fff;color:var(--fg)}.hd{background:#f7f1ec;font-weight:700}.ci:focus{border:1px solid var(--accent)}"
  "#find{position:absolute;right:22px;top:140px;width:380px;max-width:94%;background:#fff;border:1px solid var(--line);border-radius:9px;box-shadow:0 8px 26px rgba(0,0,0,.2);padding:10px;display:flex;flex-direction:column;gap:7px;z-index:30}.fr{display:flex;gap:5px;align-items:center}.fr .di{flex:1;height:28px;font-size:13px;min-width:0}.fr .btn{height:28px;padding:0 10px;font-size:12px}"
  "#toast{position:absolute;left:0;bottom:46px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#33291f;color:#fff;display:flex;align-items:center;white-space:nowrap}"
  "#sbar{position:absolute;left:0;bottom:14px;width:100%;height:42px;display:flex;justify-content:center;z-index:40}#sb{display:flex;align-items:center;gap:2px;height:42px;padding:0 8px;border-radius:21px;background:rgba(40,40,44,.86);color:#fff}.vb{width:36px;height:34px;border-radius:17px;display:flex;align-items:center;justify-content:center;cursor:pointer;font-size:14px;color:#fff}.vb:hover{background:rgba(255,255,255,.2)}.vb.on{background:var(--accent)}#v-no{min-width:64px;text-align:center;font-size:13px}"
  "#send{position:absolute;left:0;top:24px;width:100%;height:30px;text-align:center;color:#c9c9c9;font-size:14px;z-index:35}"
  "#pres{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column;padding:14px 18px 66px 18px;gap:10px;color:#e8e6e3}.ph{height:36px;display:flex;align-items:center;gap:22px}#pv-time{font-size:26px;font-weight:700;width:140px}#pv-now{font-size:16px;color:#b9b4ae}#pv-no{flex:1;text-align:right;font-size:14px}.pm{flex:1;min-height:0;display:flex;gap:18px}#pv-cur{flex:1;min-width:0}.pr{width:36%;display:flex;flex-direction:column;gap:8px}#pv-next{height:38%}.pl{font-size:12px;color:#b9b4ae}#pv-notes{flex:1;min-height:0;overflow-y:auto;font-size:18px;line-height:28px}.nt{min-height:28px}";
static char *page(void) {
  Buf o = {0};
  int i;
  static const struct {
    const char *id;
    int icon;
  } sb[] = { {"v-prev", 0xf053}, {"v-next", 0xf054}, {"v-pen", 0xf304}, {"v-laser", 0xf111}, {"v-erase", 0xf12d}, {"v-black", 0xf108}, {"v-pres", 0xf51c}, {"v-end", 0xf00d} };
  buf_fmt(&o, "<!DOCTYPE html><html><head><title>" PRE_NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div class=\"tb\" id=\"c-save\" onclick=\"cmd\">%s</div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\">%s</div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\">%s</div><div class=\"tab\" id=\"p-file\" onclick=\"cmd\">File</div>", ic(0xf0c7), ic(0xf0e2), ic(0xf01e));
  for (i = 0; i < COUNT(tabs); i++) buf_fmt(&o, "<div class=\"tab%s%s\" id=\"r-%s\" onclick=\"cmd\">%s</div>", tabs[i][0][0] == g_tab ? " on" : "", i >= 8 ? " ctx off" : "", tabs[i][0], tabs[i][1]);
  buf_fmt(&o, "<div id=\"title\" translate=\"no\"></div><div class=\"go\" id=\"c-show\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>Present</span></div></div><div id=\"ribbon\">", ic(0xf04b));
  ribbon(&o);
  buf_fmt(&o, "</div><div id=\"mid\"><div id=\"thumbs\"></div><div id=\"cen\"><div id=\"view\"></div><div id=\"notes\"></div></div><div id=\"side\" class=\"off\"></div></div><div id=\"bottom\"><div id=\"stat\" translate=\"no\"></div><div class=\"b lb\" id=\"w-notes\" onclick=\"cmd\"><span class=\"ic\">%s</span><span>Notes</span></div>", ic(0xf249));
  buf_fmt(&o, "<div class=\"b\" id=\"w-sorter\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"w-fit\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"w-out\" onclick=\"cmd\"><span class=\"ic\">-</span></div><div id=\"zoomv\"></div><div class=\"b\" id=\"w-in\" onclick=\"cmd\"><span class=\"ic\">+</span></div><div class=\"b\" id=\"w-show\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div></div>", ic(0xf00a), ic(0xf0b2), ic(0xf04b));
  buf_fmt(&o, "<div id=\"find\" class=\"off\"><div class=\"fr\"><input class=\"di\" type=\"text\" id=\"q-a\" placeholder=\"Text to find\"><div class=\"b\" id=\"q-prev\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"q-next\" onclick=\"cmd\"><span class=\"ic\">%s</span></div><div class=\"b\" id=\"q-x\" onclick=\"cmd\"><span class=\"ic\">%s</span></div></div>", ic(0xf077), ic(0xf078), ic(0xf00d));
  buf_str(&o, "<div class=\"fr\"><input class=\"di\" type=\"text\" id=\"q-b\" placeholder=\"Replace with\"><div class=\"btn\" id=\"q-rep\" onclick=\"cmd\">Replace</div><div class=\"btn\" id=\"q-all\" onclick=\"cmd\">All</div></div><div class=\"fr\"><div class=\"seg\" id=\"q-case\" onclick=\"cmd\">Match case</div></div></div><div id=\"pres\" class=\"off\"><div class=\"ph\"><div id=\"pv-time\"></div><div id=\"pv-now\"></div><div id=\"pv-no\"></div></div><div class=\"pm\"><div id=\"pv-cur\"></div><div class=\"pr\"><div class=\"pl\">Next slide</div><div id=\"pv-next\"></div><div class=\"pl\">Notes</div><div id=\"pv-notes\"></div></div></div></div><div id=\"send\" class=\"off\">End of the slide show. Click to leave.</div><div id=\"sbar\" class=\"off\"><div id=\"sb\">");
  for (i = 0; i < COUNT(sb); i++) {
    buf_fmt(&o, "<div class=\"vb\" id=\"%s\" onclick=\"cmd\">%s</div>", sb[i].id, ic(sb[i].icon));
    if (!i) buf_str(&o, "<div id=\"v-no\"></div>");
  }
  buf_str(&o, "</div></div><div id=\"menu\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  lang_start(NULL);
  text_tr = lang_tr;
  static char *h;
  LunaAppConfig c;
  if (!D) D = deck_new();
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = PRE_NAME;
  c.width = 1280;
  c.height = 820;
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
static int app_main(int argc, char **argv) {
  lang_start(NULL);
  text_tr = lang_tr;
  char err[300];
  int i;
  const char *s;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--convert") && i + 2 < argc) {
      Deck *d = strcmp(argv[i + 1], "sample") ? deck_open(argv[i + 1], err, sizeof err) : deck_sample();
      if (!d || !deck_save(d, argv[i + 2], err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*d->lost) fprintf(stderr, "変換されなかった要素: %s\n", d->lost);
      return 0;
    }
    if (!strcmp(argv[i], "--render") && i + 2 < argc) {
      Deck *d = deck_open(argv[i + 1], err, sizeof err);
      int k;
      if (!d) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      for (k = 0; k < d->s.n; k++) {
        char p[1200];
        snprintf(p, sizeof p, "%s-%02d.png", argv[i + 2], k + 1);
        d->s.cur = k;
        if (!deck_save(d, p, err, sizeof err)) {
          fprintf(stderr, "%s\n", err);
          return 1;
        }
      }
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (!strcmp(argv[i], "--sample")) {
      D = deck_sample();
    }
    else if (!strcmp(argv[i], "--help")) {
      puts(_("bpre [FILE]\nbpre --convert IN OUT    (pptx txt md → pptx pdf png txt)\nbpre --render IN NAME     (all slides to NAME-01.png …)\nbpre --sample\nbpre --shot OUT.png [FILE]"));
      return 0;
    }
    else if (argv[i][0] != '-') full_path(argv[i], g_arg, sizeof g_arg);
  }
  if ((s = getenv("BPRE_UI"))) snprintf(g_script, sizeof g_script, "%s", s);
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
