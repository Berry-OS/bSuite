/*
 * bIllust
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * app.c - the application.  Menus, panels and dialogs are luna-ui HTML/CSS; the canvas is painted by
 * draw.c into a texture, and handles, guides and the text caret are drawn over it here with OpenGL.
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
#undef O_PATH                            /* <fcntl.h> has one, too */
#define add il_add                       /* names the system headers or luna-ui have, too */
#define sub il_sub
#define mul il_mul
#define lerp il_lerp
#define dot il_dot
#define cross il_cross
#define Path IlPath
#define Text IlText
#define Image IlImage
#include "il.h"
#include <math.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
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
#define GL_STREAM_DRAW 0x88E0             /* not in the Windows headers */
#endif
#define ACCENT 0xFF6A3Du
#define SELCOL 0x2F8CFFu
#define GUIDE  0xFF2FA0u

/* ── state ─────────────────────────────────────────────────────────── */
typedef struct {
  float x, y, w, h;
} Box;
enum { T_SEL, T_DIRECT, T_PEN, T_ADD, T_DEL, T_CONV, T_TYPE, T_LINE, T_RECT, T_OVAL, T_POLY, T_STAR, T_PENCIL, T_BLOB, T_ERASE, T_CUT, T_ROT, T_SCALE, T_GRAD, T_DROP, T_BUILD, T_BOARD, T_HAND, T_ZOOM, T_COUNT };
static const struct {
  const char *name, *key;
  int icon;
  const char *cur, *hint;
} tools[T_COUNT] = {
  { "Select", "V", 0xf245, "default", "Click to select, drag to move. Alt duplicates, Shift adds to the selection. Double-click to go into a group" }, { "Direct select", "A", 0xf124, "default", "Edits anchors and handles. Drag a line to bend it" },
  { "Pen", "P", 0xf5ad, "crosshair", "Click for corners, drag for curves. Click the first point to close, Enter to finish" }, { "Add anchor", "+", 0xf055, "crosshair", "Click a path to add an anchor" }, { "Delete anchor", "-", 0xf056, "crosshair", "Click an anchor to delete it" }, { "Convert anchor", "Shift+C", 0xf55b, "crosshair", "Click for a corner, drag for a smooth curve" },
  { "Text", "T", 0xf031, "text", "Click for text, drag for a text frame, click an open path for text on the path" }, { "Line", "\\", 0xf715, "crosshair", "Drag for a line. Shift: steps of 45°" }, { "Rectangle", "M", 0xf0c8, "crosshair", "Drag for a rectangle. Shift: square, Alt: from the centre. Click to enter numbers" }, { "Ellipse", "L", 0xf111, "crosshair", "Drag for an ellipse. Shift: circle, Alt: from the centre" },
  { "Polygon", "", 0xf312, "crosshair", "Drag from the centre. ↑↓ change the number of sides" }, { "Star", "", 0xf005, "crosshair", "Drag from the centre. ↑↓ change the number of points" }, { "Pencil", "N", 0xf303, "crosshair", "Draws freely. Release near the start to close" }, { "Blob brush", "Shift+B", 0xf1fc, "crosshair", "Paints filled shapes. [ ] change the thickness. Works with pen pressure" }, { "Eraser", "Shift+E", 0xf12d, "crosshair", "Rubs out shapes; with a selection only those. [ ] change the thickness" }, { "Scissors", "C", 0xf0c4, "crosshair", "Click a path to cut it" },
  { "Rotate", "R", 0xf2f1, "crosshair", "Drag to rotate. Click to set the centre. Shift: steps of 45°" }, { "Scale", "S", 0xf424, "crosshair", "Drag to scale. Click to set the fixed point. Shift keeps the proportions" }, { "Gradient", "G", 0xf042, "crosshair", "Drag for the direction and length of the gradient" }, { "Eyedropper", "I", 0xf1fb, "crosshair", "Takes the fill and stroke of what you click" }, { "Shape builder", "Shift+M", 0xf61f, "crosshair", "Drag over overlapping shapes to join them. Alt deletes" },
  { "Artboards", "Shift+O", 0xf125, "crosshair", "Drag for a new artboard. Corners change the size, the inside moves it" }, { "Hand", "H", 0xf256, "pointer", "Drag to move the view. The space bar does the same" }, { "Zoom", "Z", 0xf002, "crosshair", "Click to zoom in, Alt to zoom out, drag to zoom into an area" }
};
static const uint8_t tool_order[] = { T_SEL, T_DIRECT, T_PEN, T_CONV, T_ADD, T_DEL, T_TYPE, T_LINE, T_RECT, T_OVAL, T_POLY, T_STAR, T_PENCIL, T_BLOB, T_ERASE, T_CUT, T_ROT, T_SCALE, T_GRAD, T_DROP, T_BUILD, T_BOARD, T_HAND, T_ZOOM };
static Doc *D;
static char g_arg[1024], g_shot[1024];
static const char *g_script = "";
static double g_z = 1, g_ox, g_oy, g_now;
static float g_px = 1;
static Box g_view;
static int g_tool, g_frames, g_script_end, g_quit, g_mods, g_vmods, g_ui = 2, g_dirty = 1, g_fit = 1, g_space;
static int g_outline, g_grid, g_snapgrid, g_smart = 1, g_strokes = 1, g_edges = 1, g_panel = 1, g_tab, g_act, g_stop, g_board;
static double g_gridstep = 20;
static unsigned g_iso;                                       /* the group being edited from within */
static Paint g_fill = { PT_SOLID, 0, 0xFFFFFF, {{0,0,0}}, {1,0,0,1,0,0} };
static Stroke g_stroke = { { PT_SOLID, 0, 0x000000, {{0,0,0}}, {1,0,0,1,0,0} }, 1, 10, {0}, 0, 0, 0, 0, 0, 0 };
static IlText g_type = { NULL, "sans-serif", 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, {1,0,0,1,0,0}, 0 };
static double g_brush = 14, g_sides = 6, g_points = 5, g_round;
static Pt g_pivot;
static int g_haspivot;
static Clip g_clip;
static char *g_clip_text;
enum { E_VIEW, E_TOP, E_TOOLS, E_PANEL, E_PBODY, E_TITLE, E_STAT, E_ZOOM, E_BNAME, E_MENU, E_BACK, E_DLG, E_TOAST, E_COUNT };
static const char *const el_id[E_COUNT] = { "view", "top", "tools", "panel", "pbody", "title", "stat", "zoomv", "bname", "menu", "back", "dlg", "toast" };
static int g_el[E_COUNT];

#include "../common/app.h"
static void touch(void) {
  g_ui |= 1;  /* document, selection or view changed */
  g_dirty = 1;
  redraw();
}
static void html(int e, const char *h) {
  luna_dom_set_inner_html(g_el[e], h);
  luna_wire_onclick_handlers();
}

static char g_cmds[24][1100];
static int g_ncmd;                                /* clicks act after luna finished with the event */
static void post(const char *c) {
  if (g_ncmd < 24) snprintf(g_cmds[g_ncmd++], sizeof g_cmds[0], "%s", c);
  redraw();
}
static void on_cmd(LunaElement *e) {
  if (e && e->id[0]) post(e->id);
}
static double g_toast_end;
/* three fonts are choices of this app: their names are kept in the files, the menus show them in the language of the user */
static const char *font_label(const char *f) {
  return !strcmp(f, "ゴシック体") ? _("Sans serif") : !strcmp(f, "明朝体") ? _("Serif") : !strcmp(f, "丸ゴシック") ? _("Rounded sans serif") : f;
}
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
static void commit(const char *name) {
  doc_commit(D, name);
  touch();
}
static void keep(void) {
  doc_keep(D);  /* the selection changed: not a step of its own */
  touch();
}

/* ── OpenGL ────────────────────────────────────────────────────────── */
typedef struct {
  float x, y, u, v;
  unsigned char c[4];
  float m;
} Vtx;          /* m: 0 solid, 1 line (u: distance, v: half width), 2 picture */
static Vtx *g_v;
static int g_nv, g_cv;
static unsigned g_prog, g_vao, g_vbo, g_tex;
static int g_ures, g_utex, g_fw, g_fh, g_texw, g_texh;
static void gl_setup(void) {
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec2 t; layout(location=2) in vec4 c; layout(location=3) in float m; uniform vec2 uRes; out vec2 vt; out vec4 vc; out float vm;\n"
             "void main(){ vt = t; vc = c; vm = m; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec2 vt; in vec4 vc; in float vm; uniform sampler2D uTex; out vec4 o;\n"
             "void main(){ vec4 t = texture(uTex, vt); o = vm < 0.5 ? vc : vm < 1.5 ? vec4(vc.rgb, vc.a * clamp(vt.y - abs(vt.x) + 0.5, 0.0, 1.0)) : vec4(t.rgb, 1.0); }\n", "billust");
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
  luna_p_glGenTextures(1, &g_tex);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_tex);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  luna_p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  luna_invalidate_gl_state();
}
static void flush(void) {
  if (!g_nv) return;
  luna_glUseProgram(g_prog);
  luna_glUniform2f(g_ures, (float)g_fw, (float)g_fh);
  glUniform1i_(g_utex, 0);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_tex);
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
  if (g_nv + n > g_cv) {
    g_cv = g_cv * 2 + 6144;
    g_v = xrealloc(g_v, sizeof *g_v * (size_t)g_cv);
  }
  g_nv += n;
  return g_v + g_nv - n;
}
#define RGBA(c, a) { (unsigned char)((c) >> 16), (unsigned char)((c) >> 8), (unsigned char)(c), (unsigned char)((a) * 255 + .5f) }
static void quad4(const Pt q[4], uint32_t c, float a) {
  static const int k[6] = { 0, 1, 2, 0, 2, 3 };
  Vtx *v = vtx(6);
  int i;
  for (i = 0; i < 6; i++) v[i] = (Vtx) {
    (float)q[k[i]].x * g_px, (float)q[k[i]].y * g_px, 0, 0, RGBA(c, a), 0
  };
}
static void rect(double x, double y, double w, double h, uint32_t c, float a) {
  Pt q[4] = { {x, y}, {x + w, y}, {x + w, y + h}, {x, y + h} };
  quad4(q, c, a);
}
static void ln(Pt a, Pt b, double w, uint32_t c, float al) {                    /* logical coordinates; antialiased */
  double dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy), nx, ny, hw = w * g_px / 2, e = hw + 1;
  Vtx *v;
  static const int k[6] = { 0, 1, 2, 0, 2, 3 };
  int i;
  if (l < 1e-6 || (MAX(a.x, b.x) < g_view.x - 9 && MIN(a.x, b.x) < g_view.x) || MIN(a.x, b.x) > g_view.x + g_view.w + 9 || MAX(a.y, b.y) < g_view.y - 9 || MIN(a.y, b.y) > g_view.y + g_view.h + 9) return;
  if (l > 8000) {
    double t0 = 0, t1 = 1, p[2] = { a.x, a.y }, d[2] = { dx, dy }, lo[2] = { g_view.x - 20, g_view.y - 20 }, hi[2] = { g_view.x + g_view.w + 20, g_view.y + g_view.h + 20 };
    for (i = 0; i < 2; i++) if (fabs(d[i]) > 1e-9) {
        double u = (lo[i] - p[i]) / d[i], z = (hi[i] - p[i]) / d[i];
        t0 = MAX(t0, MIN(u, z));
        t1 = MIN(t1, MAX(u, z));
      }
    if (t0 >= t1) return;
    b = pt(p[0] + dx * t1, p[1] + dy * t1);
    a = pt(p[0] + dx * t0, p[1] + dy * t0);
  }
  nx = -dy / l;
  ny = dx / l;
  v = vtx(6);
  { Pt q[4] = { {a.x * g_px + nx * e, a.y * g_px + ny * e}, {b.x * g_px + nx * e, b.y * g_px + ny * e}, {b.x * g_px - nx * e, b.y * g_px - ny * e}, {a.x * g_px - nx * e, a.y * g_px - ny * e} };
    for (i = 0; i < 6; i++) v[i] = (Vtx) {
      (float)q[k[i]].x, (float)q[k[i]].y, (float)(k[i] < 2 ? e : -e), (float)hw, RGBA(c, al), 1
    };
  }
}
static void ring(Pt c, double r, double w, uint32_t col, float a) {
  int i, n = CLAMP((int)(r * 2) + 8, 12, 96);
  for (i = 0; i < n; i++) ln(pt(c.x + r * cos(2 * PI * i / n), c.y + r * sin(2 * PI * i / n)), pt(c.x + r * cos(2 * PI * (i + 1) / n), c.y + r * sin(2 * PI * (i + 1) / n)), w, col, a);
}
static void disc(Pt c, double r, uint32_t col, float a) {
  int i, n = 20;
  Vtx *v = vtx(n * 3);
  for (i = 0; i < n * 3; i++) {
    double t = 2 * PI * (i / 3 + (i % 3 == 2)) / n, k = i % 3 ? r : 0;
    v[i] = (Vtx) {
      (float)(c.x + k * cos(t)) * g_px, (float)(c.y + k * sin(t)) * g_px, 0, 0, RGBA(col, a), 0
    };
  }
}
static void knob(Pt p, double r, int full, uint32_t c) {
  p.x = floor(p.x * g_px + .5) / g_px;
  p.y = floor(p.y * g_px + .5) / g_px;
  rect(p.x - r - 1, p.y - r - 1, 2 * r + 2, 2 * r + 2, c, 1);
  if (!full) rect(p.x - r, p.y - r, 2 * r, 2 * r, 0xFFFFFF, 1);
}

/* ── the view ──────────────────────────────────────────────────────── */
static Pt to_scr(Pt p) {
  return pt(g_view.x + (p.x - g_ox) * g_z, g_view.y + (p.y - g_oy) * g_z);
}
static Pt to_doc(double x, double y) {
  return pt(g_ox + (x - g_view.x) / g_z, g_oy + (y - g_view.y) / g_z);
}
static Mat scr_mat(void) {
  return (Mat) {
    g_z, 0, 0, g_z, g_view.x - g_ox * g_z, g_view.y - g_oy * g_z
  };
}
static void set_zoom(double z, double x, double y) {
  Pt p = to_doc(x, y);
  g_z = CLAMP(z, .02, 128);
  g_ox = p.x - (x - g_view.x) / g_z;
  g_oy = p.y - (y - g_view.y) / g_z;
  touch();
}
static void fit_rc(Rc r, double pad) {
  double w = MAX(r.x1 - r.x0, 1e-3), h = MAX(r.y1 - r.y0, 1e-3);
  if (!rc_ok(r) || g_view.w < 20) return;
  pad = MIN(pad, MIN(g_view.w, g_view.h) / 6);
  g_z = CLAMP(MIN((g_view.w - 2 * pad) / w, (g_view.h - 2 * pad) / h), .02, 128);
  g_ox = (r.x0 + r.x1) / 2 - g_view.w / 2 / g_z;
  g_oy = (r.y0 + r.y1) / 2 - g_view.h / 2 / g_z;
  touch();
}
static void paint_canvas(void) {                             /* the document into the texture; coarse while painting is slow and things move */
  static double cost;
  double t = luna_platform_time(), s;
  int w, h, i, x, y, coarse;
  Surf f;
  uint32_t bg;
  uint8_t b[4] = { 0x3A, 0x3A, 0x3D, 255 };
  coarse = cost > .045 && g_dirty == 1;
  s = g_px * (coarse ? .5 : 1);
  w = MAX((int)ceil(g_view.w * s), 1);
  h = MAX((int)ceil(g_view.h * s), 1);
  f = surf_new(0, 0, w, h);
  memcpy(&bg, b, 4);
  {
    uint32_t *q = (uint32_t *)(void *)f.px;
    for (i = 0; i < w * h; i++) q[i] = bg;
  }
  for (i = 0; i < D->s.nb; i++) {
    Rc r = D->s.b[i].r;
    double z = g_z * s;
    int x0 = (int)CLAMP(floor((r.x0 - g_ox) * z + .5), 0, w), x1 = (int)CLAMP(floor((r.x1 - g_ox) * z + .5), 0, w), y0 = (int)CLAMP(floor((r.y0 - g_oy) * z + .5), 0, h), y1 = (int)CLAMP(floor((r.y1 - g_oy) * z + .5), 0, h);
    for (y = y0; y < y1; y++) memset(f.px + ((size_t)y * (size_t)w + (size_t)x0) * 4, 255, (size_t)(x1 - x0) * 4);
    if (g_grid && g_gridstep * g_z > 4) {
      double k;
      for (k = ceil(r.x0 / g_gridstep) * g_gridstep; k < r.x1; k += g_gridstep) {
        x = (int)floor((k - g_ox) * z + .5);
        if (x >= x0 && x < x1) for (y = y0; y < y1; y++) memset(f.px + ((size_t)y * (size_t)w + (size_t)x) * 4, 0xE2, 3);
      }
      for (k = ceil(r.y0 / g_gridstep) * g_gridstep; k < r.y1; k += g_gridstep) {
        y = (int)floor((k - g_oy) * z + .5);
        if (y >= y0 && y < y1) for (x = x0; x < x1; x++) memset(f.px + ((size_t)y * (size_t)w + (size_t)x) * 4, 0xE2, 3);
      }
    }
  }
  render(D, &f, (Mat) {
    g_z * s, 0, 0, g_z * s, -g_ox * g_z * s, -g_oy * g_z * s
  }, g_outline);
  if (glActiveTexture_) glActiveTexture_(GL_TEXTURE0);
  luna_p_glBindTexture(GL_TEXTURE_2D, g_tex);
  if (w != g_texw || h != g_texh) luna_p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.px);
  else luna_p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, f.px);
  g_texw = w;
  g_texh = h;
  surf_free(&f);
  t = luna_platform_time() - t;
  cost = coarse ? MAX(t * 3.5, .046) : t;
  g_dirty = 0;
  if (coarse) {
    g_dirty = 2;
    redraw();
  }
}

/* ── what the panel edits: the selection, or the defaults for new things ── */
static int first_leaf(void) {
  int i = sel_first(D), e;
  if (i < 0) return -1;
  for (e = node_end(D, i); i < e; i++) if (D->s.v[i].o->kind > O_GROUP) return i;
  return -1;
}
static int first_kind(int kind) {
  int i, j, e;
  for (i = sel_first(D); i >= 0; i = sel_next(D, i)) for (e = node_end(D, i), j = i; j < e; j++) if (D->s.v[j].o->kind == kind) return j;
  return -1;
}
static int paintable(void) {
  int i = first_kind(O_PATH);
  return i >= 0 ? i : first_kind(O_TEXT);
}
static const Paint *cur_paint(int stroke) {
  int i = paintable();
  if (i >= 0) return stroke ? &D->s.v[i].o->st.p : &D->s.v[i].o->fill;
  return stroke ? &g_stroke.p : &g_fill;
}
static const Stroke *cur_stroke(void) {
  int i = paintable();
  return i >= 0 ? &D->s.v[i].o->st : &g_stroke;
}
typedef struct {
  int what;
  double v;
  const void *p;
} Set;
enum { S_PAINT, S_WIDTH, S_CAP, S_JOIN, S_ALIGN, S_DASH, S_A0, S_A1, S_FONT, S_SIZE, S_LEAD, S_TRACK, S_BOLD, S_ITALIC, S_VERT, S_TALIGN, S_LP0, S_LP1, S_LP2, S_LP3, S_COLOR, S_STOPA, S_MITER, S_EO };
static void set_color(Paint *p, uint32_t c, Rc r) {
  (void)r;
  if (p->kind > PT_SOLID && p->n) p->s[CLAMP(g_stop, 0, p->n - 1)].c = c;
  else paint_solid(p, c);
}
static void set_one(Doc *d, int i, void *ud) {
  const Set *s = ud;
  Obj *o = d->s.v[i].o;
  IlText *t;
  if (o->kind == O_IMAGE || (s->what >= S_FONT && s->what <= S_TALIGN && o->kind != O_TEXT) || (s->what >= S_LP0 && s->what <= S_LP3 && !o->live)) return;
  o = obj_mut(d, i);
  t = &o->t;
  switch (s->what) {
  case S_PAINT: {
    Paint *p = g_act ? &o->st.p : &o->fill;
    const Paint *q = s->p;
    int had = p->kind;
    Paint old = *p;
    *p = *q;
    if (q->kind > PT_SOLID) {
      Rc r = node_bounds(d, i, 0);
      if (had > PT_SOLID && s->v) p->m = old.m;
      else paint_grad(p, q->kind, r);
    }
    if (g_act && q->kind && !had && o->st.w <= 0) o->st.w = 1;
    break;
  }
  case S_COLOR:
    set_color(g_act ? &o->st.p : &o->fill, (uint32_t)s->v, node_bounds(d, i, 0));
    break;
  case S_STOPA: {
    Paint *p = g_act ? &o->st.p : &o->fill;
    if (p->n) p->s[CLAMP(g_stop, 0, p->n - 1)].a = (float)s->v;
    break;
  }
  case S_WIDTH:
    o->st.w = s->v;
    if (s->v <= 0) o->st.p.kind = PT_NONE;
    else if (!o->st.p.kind) paint_solid(&o->st.p, 0);
    break;
  case S_CAP:
    o->st.cap = (int)s->v;
    break;
  case S_JOIN:
    o->st.join = (int)s->v;
    break;
  case S_ALIGN:
    o->st.align = (int)s->v;
    break;
  case S_MITER:
    o->st.miter = s->v;
    break;
  case S_DASH: {
    const Stroke *q = s->p;
    memcpy(o->st.dash, q->dash, sizeof q->dash);
    o->st.ndash = q->ndash;
    break;
  }
  case S_A0:
    o->st.a0 = (int)s->v;
    break;
  case S_A1:
    o->st.a1 = (int)s->v;
    break;
  case S_FONT:
    snprintf(t->font, sizeof t->font, "%s", (const char *)s->p);
    break;
  case S_SIZE:
    t->size = s->v;
    break;
  case S_LEAD:
    t->lead = s->v;
    break;
  case S_TRACK:
    t->track = s->v;
    break;
  case S_BOLD:
    t->bold = (int)s->v;
    break;
  case S_ITALIC:
    t->italic = (int)s->v;
    break;
  case S_VERT:
    t->vert = (int)s->v;
    break;
  case S_TALIGN:
    t->align = (int)s->v;
    break;
  case S_EO:
    o->evenodd = (int)s->v;
    break;
  case S_LP0:
  case S_LP1:
  case S_LP2:
  case S_LP3:
    o->lp[s->what - S_LP0] = s->v;
    obj_live(o);
    break;
  }
}
static void set_default(const Set *s) {
  IlText *t = &g_type;
  Stroke *k = &g_stroke;
  switch (s->what) {
  case S_PAINT: {
    Paint *p = g_act ? &k->p : &g_fill;
    *p = *(const Paint *)s->p;
    break;
  }
  case S_COLOR:
    set_color(g_act ? &k->p : &g_fill, (uint32_t)s->v, RC_EMPTY);
    break;
  case S_STOPA: {
    Paint *p = g_act ? &k->p : &g_fill;
    if (p->n) p->s[CLAMP(g_stop, 0, p->n - 1)].a = (float)s->v;
    break;
  }
  case S_WIDTH:
    k->w = s->v;
    if (s->v <= 0) k->p.kind = PT_NONE;
    else if (!k->p.kind) paint_solid(&k->p, 0);
    break;
  case S_CAP:
    k->cap = (int)s->v;
    break;
  case S_JOIN:
    k->join = (int)s->v;
    break;
  case S_ALIGN:
    k->align = (int)s->v;
    break;
  case S_MITER:
    k->miter = s->v;
    break;
  case S_DASH:
    memcpy(k->dash, ((const Stroke *)s->p)->dash, sizeof k->dash);
    k->ndash = ((const Stroke *)s->p)->ndash;
    break;
  case S_A0:
    k->a0 = (int)s->v;
    break;
  case S_A1:
    k->a1 = (int)s->v;
    break;
  case S_FONT:
    snprintf(t->font, sizeof t->font, "%s", (const char *)s->p);
    break;
  case S_SIZE:
    t->size = s->v;
    break;
  case S_LEAD:
    t->lead = s->v;
    break;
  case S_TRACK:
    t->track = s->v;
    break;
  case S_BOLD:
    t->bold = (int)s->v;
    break;
  case S_ITALIC:
    t->italic = (int)s->v;
    break;
  case S_VERT:
    t->vert = (int)s->v;
    break;
  case S_TALIGN:
    t->align = (int)s->v;
    break;
  default:
    break;
  }
}
static void apply(int what, double v, const void *p, const char *name) {        /* name NULL: a preview, the step comes later */
  Set s = { what, v, p };
  char f[64];
  Stroke st;
  Paint pa;
  if (what == S_FONT) {
    snprintf(f, sizeof f, "%s", (const char *)p);  /* p may lie in what changes */
    s.p = f;
  }
  else if (what == S_DASH) {
    st = *(const Stroke *)p;
    s.p = &st;
  }
  else if (what == S_PAINT) {
    pa = *(const Paint *)p;
    s.p = &pa;
  }
  set_default(&s);
  if (sel_count(D)) {
    sel_leaves(D, set_one, &s);
    if (name) doc_commit(D, name);
  }
  touch();
}
static double g_hsv[3] = { 0, 0, 0 };
static uint32_t hsv_rgb(const double h[3]) {
  double q = fmod(h[0], 1) * 6, f = q - floor(q), v = h[2], a = v * (1 - h[1]), b = v * (1 - h[1] * f), c = v * (1 - h[1] * (1 - f)), r[6][3] = { {v, c, a}, {b, v, a}, {a, v, c}, {a, b, v}, {c, a, v}, {v, a, b} };
  const double *k = r[(int)q % 6];
  return (uint32_t)(k[0] * 255 + .5) << 16 | (uint32_t)(k[1] * 255 + .5) << 8 | (uint32_t)(k[2] * 255 + .5);
}
static void hsv_sync(uint32_t c) {                           /* keep the hue of grays */
  double r = (c >> 16 & 255) / 255., g = (c >> 8 & 255) / 255., b = (c & 255) / 255., v = MAX(r, MAX(g, b)), m = v - MIN(r, MIN(g, b));
  if (hsv_rgb(g_hsv) == c) return;
  if (m > 0) g_hsv[0] = fmod((v == r ? (g - b) / m : v == g ? 2 + (b - r) / m : 4 + (r - g) / m) / 6 + 1, 1);
  g_hsv[1] = v > 0 ? m / v : 0;
  g_hsv[2] = v;
}
static uint32_t paint_color(const Paint *p) {
  return p->kind > PT_SOLID && p->n ? p->s[CLAMP(g_stop, 0, p->n - 1)].c : p->kind ? p->c : 0xFFFFFF;
}

/* ── menus ─────────────────────────────────────────────────────────── */
typedef struct {
  char cmd[64], label[72], key[20];
  int icon, on;
} MItem;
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
static void menu_open(float x, float y, float w) {
  Buf o = {0};
  int i;
  float h = 10, H, W = luna_window_width - 4;
  char t[96];
  buf_str(&o, "");
  for (i = 0; i < g_nmenu; i++) {
    const MItem *m = &g_menu[i];
    const char *k = m->key;
    char key[40] = "";
    if (!*m->label) {
      buf_str(&o, "<div class=\"sep\"></div>");
      h += 9;
      continue;
    }
    while (*k) {
      if (*k == '^') strcat(key, MAC ? "⌘ " : "Ctrl+");
      else if (*k == '!') strcat(key, MAC ? "Shift " : "Shift+");
      else if (*k == '~') strcat(key, MAC ? "Opt " : "Alt+");
      else {
        size_t n = strlen(key);
        key[n] = *k;
        key[n + 1] = 0;
      }
      k++;
    }
    {
      const char *q = m->label;
      float tw = 46;
      int c;
      while ((c = u8_get(&q))) tw += c < 0x2000 ? 7.f : 12.2f;
      if (luna_window_width >= 760) tw += (float)strlen(key) * 7;
      w = fmaxf(w, tw);
    }
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\"><span class=\"ic\">%s</span><span class=\"ml\">", m->on ? " on" : "", i, m->icon ? ic(m->icon) : m->on ? ic(0xf00c) : "");
    hesc(&o, m->label);
    buf_fmt(&o, "</span><span class=\"mk\">%s</span></div>", key);
    h += 26;
  }
  H = luna_window_height - 8;
  if (h > H - 8) h = H - 8;
  if (y + h > H) y = fmaxf(H - h, 4);
  if (x + w > W) x = fmaxf(W - w, 4);
  html(E_MENU, o.p);
  free(o.p);
  snprintf(t, sizeof t, "left:%.0fpx;top:%.0fpx;width:%.0fpx;height:%.0fpx", x, y, w, h);     /* the place, too: any restyle would send it back */ luna_dom_set_attr(g_el[E_MENU], "style", t);
  luna_dom_restyle(g_el[E_MENU]);
  show(E_MENU, 1);
  luna_set_position(g_el[E_MENU], x, y);
  g_menu_on = 1;
  redraw();
}
static const char *const top_menus[][2] = { { "file", "File" }, { "edit", "Edit" }, { "object", "Object" }, { "type", "Format" }, { "select", "Select" }, { "effect", "Effects" }, { "view", "View" } };
static const char *const menu_items[][4] = {                 /* ^ command, ! shift, ~ alt */
  { "file", "c-new", "New…", "^N" }, { "file", "c-open", "Open…", "^O" }, { "file", "c-place", "Place image…", "^!P" }, { "file", "", "", "" }, { "file", "c-save", "Save", "^S" }, { "file", "c-saveas", "Save as…", "^!S" }, { "file", "c-export", "Export…", "^E" }, { "file", "", "", "" }, { "file", "c-setup", "Artboard size…", "" }, { "file", "c-quit", "Quit", "^Q" },
  { "edit", "c-undo", "Undo", "^Z" }, { "edit", "c-redo", "Redo", "^!Z" }, { "edit", "", "", "" }, { "edit", "c-cut", "Cut", "^X" }, { "edit", "c-copy", "Copy", "^C" }, { "edit", "c-paste", "Paste", "^V" }, { "edit", "c-pastef", "Paste in place", "^F" }, { "edit", "c-dup", "Duplicate", "^D" }, { "edit", "c-del", "Delete", "" },
  { "object", "c-move", "Move, rotate, scale…", "^!M" }, { "object", "c-front", "Bring to front", "^!]" }, { "object", "c-forward", "Bring forward", "^]" }, { "object", "c-backward", "Send backward", "^[" }, { "object", "c-back", "Send to back", "^![" }, { "object", "", "", "" }, { "object", "c-group", "Group objects", "^G" }, { "object", "c-ungroup", "Ungroup", "^!G" }, { "object", "c-clip", "Make clipping mask", "^7" }, { "object", "c-compound", "Make compound path", "^8" }, { "object", "c-uncompound", "Release compound path", "^!8" }, { "object", "c-lock", "Lock", "^2" }, { "object", "c-unlock", "Unlock all", "^~2" }, { "object", "c-hide", "Hide", "^3" }, { "object", "c-showall", "Show all objects", "^~3" }, { "object", "", "", "" },
  { "object", "c-join", "Join paths", "^J" }, { "object", "c-outstroke", "Outline the stroke", "" }, { "object", "c-offset", "Offset path…", "" }, { "object", "c-simplify", "Simplify path…", "" }, { "object", "c-reverse", "Reverse path direction", "" }, { "object", "c-flat", "Convert shape to path", "" }, { "object", "", "", "" }, { "object", "c-blend", "Blend…", "^~B" }, { "object", "c-repeat", "Repeat…", "" }, { "object", "c-trace", "Trace image…", "" },
  { "type", "c-outtext", "Text to outlines", "^!O" }, { "type", "c-onpath", "Put text on the path", "" }, { "type", "c-vert", "Vertical text", "" }, { "type", "c-area", "Switch between text frame and point text", "" }, { "type", "", "", "" }, { "type", "c-bigger", "Larger", "^!." }, { "type", "c-smaller", "Smaller", "^!," },
  { "select", "c-all", "Select all", "^A" }, { "select", "c-none", "Deselect", "^!A" }, { "select", "c-inverse", "Invert the selection", "" }, { "select", "", "", "" }, { "select", "c-samefill", "Same fill", "" }, { "select", "c-samestroke", "Same stroke", "" }, { "select", "c-samekind", "Same kind", "" },
  { "effect", "c-shadow", "Drop shadow", "" }, { "effect", "c-glow", "Glow", "" }, { "effect", "c-blur", "Blur", "" }, { "effect", "", "", "" }, { "effect", "c-nofx", "Remove all effects", "" },
  { "view", "c-outline", "Outline view", "^Y" }, { "view", "c-zoomin", "Zoom in", "^=" }, { "view", "c-zoomout", "Zoom out", "^-" }, { "view", "c-fit", "Fit artboard", "^0" }, { "view", "c-fitall", "Fit everything", "^~0" }, { "view", "c-fitsel", "Fit selection", "" }, { "view", "c-zoom100", "100%", "^1" }, { "view", "", "", "" }, { "view", "c-grid", "Show the grid", "^'" }, { "view", "c-snapgrid", "Snap to grid", "^!'" }, { "view", "c-smart", "Smart guides", "^U" }, { "view", "c-edges", "Show the selection frame", "^H" }, { "view", "c-strokes", "Scale stroke widths and effects", "" }, { "view", "", "", "" }, { "view", "c-panel", "Show the panels", "" }
};
static int fx_on(int k) {
  int i = sel_first(D);
  return i >= 0 && D->s.v[i].o->fx[k].on;
}
static int cmd_on(const char *c) {
  return !strcmp(c, "c-outline") ? g_outline : !strcmp(c, "c-grid") ? g_grid : !strcmp(c, "c-snapgrid") ? g_snapgrid : !strcmp(c, "c-smart") ? g_smart : !strcmp(c, "c-edges") ? g_edges : !strcmp(c, "c-strokes") ? g_strokes : !strcmp(c, "c-panel") ? g_panel : !strcmp(c, "c-shadow") ? fx_on(FX_SHADOW) : !strcmp(c, "c-glow") ? fx_on(FX_GLOW) : !strcmp(c, "c-blur") ? fx_on(FX_BLUR) : !strcmp(c, "c-vert") ? first_kind(O_TEXT) >= 0 && D->s.v[first_kind(O_TEXT)].o->t.vert : 0;
}
static void menu_for(const char *id) {
  Box b = el_box(by_id(id));
  int i, j;
  char c[64];
  const char *k = id + 2;
  float w = 220;
  if (g_menu_on && !strcmp(g_from, id)) {
    menu_close();
    return;
  }
  g_nmenu = 0;
  snprintf(g_from, sizeof g_from, "%s", id);
  for (i = 0; i < COUNT(menu_items); i++) if (!strcmp(menu_items[i][0], k) && !((MOBILE || luna_platform_time() < 0) && !strcmp(menu_items[i][1], "c-quit"))) mi(menu_items[i][1], menu_items[i][2], menu_items[i][3], 0, cmd_on(menu_items[i][1]));
  if (!strcmp(k, "burger")) {
    for (i = 0; i < COUNT(top_menus); i++) {
      snprintf(c, sizeof c, "p-%s", top_menus[i][0]);
      mi(c, top_menus[i][1], "", 0xf105, 0);
    }
    w = 170;
  }
  else if (!strcmp(k, "mode")) {
    int cur = sel_first(D) >= 0 ? D->s.v[sel_first(D)].o->mode : 0;
    for (i = 0; i < BM_COUNT; i++) {
      snprintf(c, sizeof c, "x-mode-%d", i);
      mi(c, blend_info[i].label, "", 0, i == cur);
    }
    w = 180;
  }
  else if (!strcmp(k, "a0") || !strcmp(k, "a1")) {
    static const char *const n[ARR_COUNT] = { "None", "Triangle", "Open arrow", "Round", "Vertical bar" };
    int cur = k[1] == '0' ? cur_stroke()->a0 : cur_stroke()->a1;
    for (i = 0; i < ARR_COUNT; i++) {
      snprintf(c, sizeof c, "x-%s-%d", k, i);
      mi(c, n[i], "", 0, i == cur);
    }
    w = 150;
  }
  else if (!strcmp(k, "font")) {
    j = first_kind(O_TEXT);
    {
      const char *cur = j >= 0 ? D->s.v[j].o->t.font : g_type.font;
      for (i = 0; font_list[i] && g_nmenu < 78; i++) if (font_have(font_list[i])) {
          snprintf(c, sizeof c, "x-font-%d", i);
          mi(c, font_label(font_list[i]), "", 0, !strcmp(cur, font_list[i]));
        }
    }
    w = 230;
  }
  else if (!strcmp(k, "boards")) {
    for (i = 0; i < D->s.nb && i < 60; i++) {
      snprintf(c, sizeof c, "x-board-%d", i);
      mi(c, D->s.b[i].name, "", 0, i == g_board);
    }
    mi("", "", "", 0, 0);
    mi("c-boardadd", _("Add artboard"), "", 0xf067, 0);
    if (D->s.nb > 1) mi("c-boarddel", _("Delete this artboard"), "", 0xf1f8, 0);
    w = 220;
  }
  else if (!strcmp(k, "zoom")) {
    static const int z[] = { 25, 50, 75, 100, 150, 200, 400, 800, 1600, 6400 };
    for (i = 0; i < COUNT(z); i++) {
      char l[16];
      snprintf(c, sizeof c, "x-zoom-%d", z[i]);
      snprintf(l, sizeof l, "%d%%", z[i]);
      mi(c, l, "", 0, fabs(g_z * 100 - z[i]) < .5);
    }
    mi("", "", "", 0, 0);
    mi("c-fit", _("Fit artboard"), "", 0, 0);
    w = 190;
  }
  if (g_nmenu) menu_open(b.x, b.y + b.h + 2, w);
}
static void context_menu(float x, float y) {
  static const char *const with[] = { "c-cut", "c-copy", "c-paste", "c-dup", "c-del", "", "c-group", "c-ungroup", "c-clip", "", "c-front", "c-back", "", "c-lock", "c-hide" }, *const without[] = { "c-paste", "c-pastef", "c-all", "", "c-unlock", "c-showall", "", "c-fit", "c-outline" };
  const char *const *l = sel_count(D) ? with : without;
  int i, j, n = sel_count(D) ? COUNT(with) : COUNT(without);
  g_nmenu = 0;
  for (i = 0; i < n; i++) if (!*l[i]) mi("", "", "", 0, 0);
    else for (j = 0; j < COUNT(menu_items); j++) if (!strcmp(menu_items[j][1], l[i])) mi(l[i], menu_items[j][2], menu_items[j][3], 0, cmd_on(l[i]));
  if (first_kind(O_TEXT) >= 0) mi("c-outtext", _("Convert text to outlines"), "", 0, 0);
  if (first_kind(O_IMAGE) >= 0) mi("c-trace", _("Trace image…"), "", 0, 0);
  menu_open(x, y, 220);
}

/* ── panels ────────────────────────────────────────────────────────── */
static const uint32_t swatches[] = { 0xFFFFFF, 0xD9D9D9, 0xA6A6A6, 0x737373, 0x404040, 0x000000, 0xE8442E, 0xFF6A3D, 0xF2994A, 0xFFC83D, 0xFFE98A, 0xB7D968, 0x5BB974, 0x1E8E5A, 0x2BB3A8, 0x5AC8FA, 0x2F8CFF, 0x1F4FBF, 0x5B4BDB, 0x9B51E0, 0xD65DB1, 0xFF8FB1, 0x8C5A3C, 0xF3E3CF };
static const char *nf(double v) {
  static char t[6][32];
  static int k;
  char *s = t[k = (k + 1) % 6], *e;
  snprintf(s, 32, "%.2f", v);
  for (e = s + strlen(s) - 1; *e == '0'; e--) *e = 0;
  if (*e == '.') *e = 0;
  if (!strcmp(s, "-0")) strcpy(s, "0");
  return s;
}
static void p_sec(Buf *o, const char *t) {
  buf_fmt(o, "<div class=\"sec\">%s</div>", t);
}
static void p_in(Buf *o, const char *id, const char *label, const char *v) {
  buf_fmt(o, "<div class=\"f\"><span class=\"k\">%s</span><input class=\"i\" type=\"text\" id=\"%s\" value=\"", label, id);
  hesc(o, v);
  buf_str(o, "\"></div>");
}
static void p_btn(Buf *o, const char *id, const char *in, int on, const char *tip) {
  buf_fmt(o, "<div class=\"b%s\" id=\"%s\" onclick=\"cmd\" title=\"%s\">%s</div>", on ? " on" : "", id, _(tip), in);
}
static void p_ico(Buf *o, const char *id, int icon, int on, const char *tip) {
  char t[60];
  snprintf(t, sizeof t, "<span class=\"ic\">%s</span>", ic(icon));
  p_btn(o, id, t, on, tip);
}
static void p_art(Buf *o, const char *id, const char *boxes, int on, const char *tip) {          /* small pictures made of boxes: x y w h kind, in a 16 x 16 field */
  char t[900];
  int n = snprintf(t, sizeof t, "<div class=\"art\">"), x, y, w, h, k, used;
  while (sscanf(boxes, "%d %d %d %d %d%n", &x, &y, &w, &h, &k, &used) == 5) {
    n += snprintf(t + n, sizeof t - (size_t)n, "<div class=\"a%d\" style=\"left:%dpx;top:%dpx;width:%dpx;height:%dpx\"></div>", k, x, y, w, h);
    boxes += used;
  }
  snprintf(t + n, sizeof t - (size_t)n, "</div>");
  p_btn(o, id, t, on, tip);
}
static void p_seg(Buf *o, const char *pre, int cur, const char *const *l, int n) {
  int i;
  char id[32];
  buf_str(o, "<div class=\"row\">");
  for (i = 0; i < n; i++) {
    snprintf(id, sizeof id, "x-%s-%d", pre, i);
    buf_fmt(o, "<div class=\"sg%s\" id=\"%s\" onclick=\"cmd\">%s</div>", i == cur ? " on" : "", id, l[i]);
  }
  buf_str(o, "</div>");
}
static void p_dd(Buf *o, const char *id, const char *v) {
  buf_fmt(o, "<div class=\"dd\" id=\"%s\" onclick=\"cmd\"><span class=\"dv\">", id);
  hesc(o, v);
  buf_fmt(o, "</span><span class=\"ic sm\">%s</span></div>", ic(0xf0d7));
}
static void css_paint(Buf *o, const Paint *p) {
  int i;
  if (p->kind == PT_NONE) {
    buf_str(o, "background:linear-gradient(135deg,#fff 0%,#fff 45%,#e33 46%,#e33 54%,#fff 55%,#fff 100%)");
    return;
  }
  if (p->kind == PT_SOLID) {
    buf_fmt(o, "background:#%06x", p->c);
    return;
  }
  buf_str(o, "background:linear-gradient(to right");
  for (i = 0; i < p->n; i++) buf_fmt(o, ",rgba(%d,%d,%d,%.2f) %.0f%%", p->s[i].c >> 16 & 255, p->s[i].c >> 8 & 255, p->s[i].c & 255, p->s[i].a, p->s[i].t * 100);
  buf_str(o, ")");
}
#define PW 252                                               /* inner width of the panel */
#define SVH 116
static void p_paint(Buf *o) {
  static const char *const kinds[] = { "None", "Solid", "Linear", "Radial" };
  const Paint *f = cur_paint(0), *s = cur_paint(1), *p = g_act ? s : f;
  uint32_t c = paint_color(p), hue;
  double h[3];
  int i;
  char t[16];
  p_sec(o, _("Fill and stroke"));
  buf_fmt(o, "<div class=\"row\"><div class=\"pw%s\" id=\"x-act-0\" onclick=\"cmd\" title=\"%s\"><div class=\"ps\" style=\"", g_act ? "" : " on", _("Fill"));
  css_paint(o, f);
  buf_fmt(o, "\"></div><span>Fill</span></div><div class=\"pw%s\" id=\"x-act-1\" onclick=\"cmd\" title=\"%s\"><div class=\"ps\" style=\"", g_act ? " on" : "", _("Stroke"));
  css_paint(o, s);
  buf_str(o, "\"></div><span>Stroke</span></div>");
  p_ico(o, "c-swap", 0xf0ec, 0, _("Swap fill and stroke (Shift+X)"));
  p_ico(o, "c-default", 0xf021, 0, _("Back to the defaults (D)"));
  buf_str(o, "</div>");
  p_seg(o, "kind", p->kind, kinds, 4);
  if (!p->kind) return;
  if (p->kind > PT_SOLID) {
    buf_str(o, "<div id=\"gbar\" style=\"");
    css_paint(o, p);
    buf_str(o, "\">");
    for (i = 0; i < p->n; i++) buf_fmt(o, "<div class=\"gs%s\" style=\"left:%.0fpx;background:#%06x\"></div>", i == CLAMP(g_stop, 0, p->n - 1) ? " on" : "", p->s[i].t * (PW - 12), p->s[i].c);
    buf_str(o, "</div>");
    buf_str(o, "<div class=\"row\">");
    p_in(o, "i-stopa", _("Opacity"), nf(p->s[CLAMP(g_stop, 0, p->n - 1)].a * 100));
    p_ico(o, "c-stopadd", 0xf067, 0, _("Add a colour"));
    p_ico(o, "c-stopdel", 0xf068, 0, _("Delete the colour"));
    p_ico(o, "c-gradrev", 0xf0ec, 0, _("Reverse the direction"));
    buf_str(o, "</div>");
  }
  hsv_sync(c);
  h[0] = g_hsv[0];
  h[1] = h[2] = 1;
  hue = hsv_rgb(h);
  buf_fmt(o, "<div id=\"sv\" style=\"background:linear-gradient(to right,#ffffff,#%06x)\"><div id=\"svb\"></div><div class=\"dotm\" style=\"left:%.0fpx;top:%.0fpx\"></div></div><div id=\"hue\"><div class=\"huem\" style=\"left:%.0fpx\"></div></div>", hue, g_hsv[1] * PW - 6, (1 - g_hsv[2]) * SVH - 6, g_hsv[0] * PW - 3);
  snprintf(t, sizeof t, "%06X", c);
  buf_str(o, "<div class=\"row\">");
  p_in(o, "i-hex", "#", t);
  buf_str(o, "</div><div class=\"sws\">");
  for (i = 0; i < COUNT(swatches); i++) buf_fmt(o, "<div class=\"sw\" id=\"w-%06x\" onclick=\"cmd\" style=\"background:#%06x\"></div>", swatches[i], swatches[i]);
  buf_str(o, "</div>");
}
static const char *kind_name(const Obj *a) {
  static const char *const kn[] = { "Layers", "Layer group", "Path", "Text", "Picture" }, *const lv[] = { "Path", "Rectangle", "Ellipse", "Polygon", "Star" };
  return a->clip ? _("Clip group") : a->kind == O_PATH ? lv[a->live] : kn[a->kind];
}
static void p_props(Buf *o) {
  int n = sel_count(D), i = sel_first(D), lf = first_leaf(), tx = first_kind(O_TEXT), k;
  Rc r = sel_bounds(D, 0);
  char t[120];
  const Obj *a = i >= 0 ? D->s.v[i].o : NULL;
  const Stroke *s = cur_stroke();
  if (!n) snprintf(t, sizeof t, _("Nothing selected — settings for new objects"));
  else if (n > 1) snprintf(t, sizeof t, _("Objects: %d"), n);
  else snprintf(t, sizeof t, "%s", kind_name(a));
  buf_fmt(o, "<div class=\"what\">%s</div>", t);
  if (n) {
    p_sec(o, _("Transform"));
    buf_str(o, "<div class=\"row\">");
    p_in(o, "i-x", "X", nf(r.x0 - D->s.b[MIN(g_board, D->s.nb - 1)].r.x0));
    p_in(o, "i-y", "Y", nf(r.y0 - D->s.b[MIN(g_board, D->s.nb - 1)].r.y0));
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-w", _("Width"), nf(r.x1 - r.x0));
    p_in(o, "i-h", _("Height"), nf(r.y1 - r.y0));
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-rot", _("Rotate"), "0");
    p_ico(o, "c-fliph", 0xf337, 0, _("Mirror left to right"));
    p_ico(o, "c-flipv", 0xf338, 0, _("Mirror top to bottom"));
    buf_str(o, "</div>");
    p_sec(o, n > 1 ? _("Align") : _("Align to the artboard"));
    buf_str(o, "<div class=\"row\">");
    {
      static const char *const al[][3] = { { "c-al-0", "0 0 2 16 1 3 3 11 4 0 3 9 7 4 0", "Align left" }, { "c-al-1", "7 0 2 16 1 2 3 12 4 0 4 9 8 4 0", "Align centres" }, { "c-al-2", "14 0 2 16 1 2 3 11 4 0 6 9 7 4 0", "Align right" }, { "c-al-3", "0 0 16 2 1 3 3 4 11 0 9 3 4 7 0", "Align top" }, { "c-al-4", "0 7 16 2 1 3 2 4 12 0 9 4 4 8 0", "Middle" }, { "c-al-5", "0 14 16 2 1 3 2 4 11 0 9 6 4 7 0", "Align bottom" }, { "c-al-6", "0 1 2 14 1 14 1 2 14 1 6 4 4 8 0", "Space evenly across" }, { "c-al-7", "1 0 14 2 1 1 14 14 2 1 4 6 8 4 0", "Space evenly down" } };
      for (k = 0; k < 8; k++) p_art(o, al[k][0], al[k][1], 0, al[k][2]);
    }
    buf_str(o, "</div>");
    if (n > 1) {
      static const char *const pf[][3] = { { "c-pf-0", "0 0 10 10 0 6 6 10 10 0", "Unite" }, { "c-pf-1", "0 0 10 10 0 6 6 10 10 3", "Minus front" }, { "c-pf-2", "0 0 10 10 2 6 6 10 10 2 6 6 4 4 0", "Intersect" }, { "c-pf-3", "0 0 10 10 0 6 6 10 10 0 6 6 4 4 3", "Exclude overlap" }, { "c-pf-4", "0 0 5 10 0 0 0 10 5 0 6 6 4 4 1 11 6 5 10 0 6 11 10 5 0", "Divide shapes" }, { "c-pf-5", "0 0 5 10 0 0 0 10 5 0 6 6 10 10 1", "Trim shapes" }, { "c-pf-6", "0 0 10 10 2 6 6 10 10 0 6 6 4 4 3", "Minus back" } };
      p_sec(o, _("Pathfinder"));
      buf_str(o, "<div class=\"row\">");
      for (k = 0; k < 7; k++) p_art(o, pf[k][0], pf[k][1], 0, pf[k][2]);
      buf_str(o, "</div>");
    }
    if (n == 1 && a->live == LV_RECT) {
      p_sec(o, _("Rectangle"));
      buf_str(o, "<div class=\"row\">");
      p_in(o, "i-lp2", _("Rounded"), nf(a->lp[2]));
      buf_str(o, "</div>");
    }
    if (n == 1 && (a->live == LV_POLY || a->live == LV_STAR)) {
      p_sec(o, a->live == LV_STAR ? _("Star") : _("Polygon"));
      buf_str(o, "<div class=\"row\">");
      p_in(o, "i-lp0", a->live == LV_STAR ? _("Points") : _("Side count"), nf(a->lp[0]));
      p_in(o, "i-lp3", _("Rounded"), nf(a->lp[3]));
      buf_str(o, "</div><div class=\"row\">");
      p_in(o, "i-lp1", _("Radius"), nf(a->lp[1]));
      if (a->live == LV_STAR) p_in(o, "i-lp2", _("Inner side"), nf(a->lp[2]));
      buf_str(o, "</div>");
    }
  }
  if (tx >= 0 || (!n && g_tool == T_TYPE)) {
    const IlText *q = tx >= 0 ? &D->s.v[tx].o->t : &g_type;
    p_sec(o, _("Text"));
    buf_str(o, "<div class=\"row\">");
    p_dd(o, "p-font", font_label(q->font));
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-size", _("Size"), nf(q->size));
    p_in(o, "i-lead", _("Leading"), q->lead > 0 ? nf(q->lead) : _("Automatic"));
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-track", _("Tracking"), nf(q->track));
    p_ico(o, "x-bold", 0xf032, q->bold, _("Bold"));
    p_ico(o, "x-italic", 0xf033, q->italic, _("Italic"));
    p_btn(o, "c-vert", _("V"), q->vert, _("Vertical text"));
    buf_str(o, "</div><div class=\"row\">");
    p_ico(o, "x-tal-0", 0xf036, q->align == 0, _("Align left"));
    p_ico(o, "x-tal-1", 0xf037, q->align == 1, _("Align centre"));
    p_ico(o, "x-tal-2", 0xf038, q->align == 2, _("Align right"));
    if (q->mode == TX_AREA) p_ico(o, "x-tal-3", 0xf039, q->align == 3, _("Justify"));
    if (q->mode == TX_PATH) p_in(o, "i-start", _("Start %"), nf(q->start * 100));
    buf_str(o, "</div>");
  }
  if (lf < 0 || D->s.v[lf].o->kind != O_IMAGE || paintable() >= 0) {
    static const char *const caps[] = { "Butt cap", "Round", "Square cap" }, *const joins[] = { "Miter", "Round", "Bevel join" }, *const als[] = { "Centre", "Inner side", "Outer side" }, *const arr[] = { "None", "Triangle", "Arrow", "Round", "Vertical bar" };
    Buf d = {0};
    p_paint(o);
    p_sec(o, _("Stroke"));
    buf_str(&d, "");
    for (k = 0; k < s->ndash; k++) buf_fmt(&d, "%s%s", k ? " " : "", nf(s->dash[k]));
    buf_str(o, "<div class=\"row\">");
    p_in(o, "i-sw", _("Weight"), nf(s->p.kind ? s->w : 0));
    p_in(o, "i-dash", _("Dashes"), d.p);
    buf_str(o, "</div>");
    free(d.p);
    if (s->p.kind) {
      p_seg(o, "cap", s->cap, caps, 3);
      p_seg(o, "join", s->join, joins, 3);
      p_seg(o, "stal", s->align, als, 3);
      buf_str(o, "<div class=\"row\"><span class=\"k\">Start point</span>");
      p_dd(o, "p-a0", arr[s->a0]);
      buf_str(o, "<span class=\"k\">End point</span>");
      p_dd(o, "p-a1", arr[s->a1]);
      buf_str(o, "</div>");
    }
  }
  if (n) {
    static const char *const fn[] = { "Shadow", "Glow", "Blur" };
    static const char *const fc[] = { "c-shadow", "c-glow", "c-blur" };
    char id[16], v[16];
    p_sec(o, _("Appearance"));
    buf_str(o, "<div class=\"row\">");
    p_in(o, "i-op", _("Opacity"), nf(a->op * 100));
    p_dd(o, "p-mode", blend_info[a->mode].label);
    buf_str(o, "</div><div class=\"row\">");
    for (k = 0; k < 3; k++) buf_fmt(o, "<div class=\"sg%s\" id=\"%s\" onclick=\"cmd\">%s</div>", a->fx[k].on ? " on" : "", fc[k], fn[k]);
    buf_str(o, "</div>");
    for (k = 0; k < 3; k++) if (a->fx[k].on) {
        const Fx *f = &a->fx[k];
        if (k == FX_SHADOW) {
          buf_str(o, "<div class=\"row\">");
          p_in(o, "i-fx0-x", _("Shadow X"), nf(f->dx));
          p_in(o, "i-fx0-y", _("Shadow Y"), nf(f->dy));
          buf_str(o, "</div>");
        }
        buf_str(o, "<div class=\"row\">");
        snprintf(id, sizeof id, "i-fx%d-r", k);
        p_in(o, id, k == 0 ? _("Shadow blur") : k == 1 ? _("Glow size") : _("Blur"), nf(f->r));
        if (k < 2) {
          snprintf(id, sizeof id, "i-fx%d-o", k);
          p_in(o, id, _("Intensity"), nf(f->op * 100));
          snprintf(id, sizeof id, "i-fx%d-c", k);
          snprintf(v, sizeof v, "%06X", f->c);
          p_in(o, id, "#", v);
        }
        buf_str(o, "</div>");
      }
  } else {
    Rc b = D->s.b[MIN(g_board, D->s.nb - 1)].r;
    p_sec(o, _("Artboards"));
    buf_str(o, "<div class=\"row\">");
    p_in(o, "i-bname", _("Name"), D->s.b[MIN(g_board, D->s.nb - 1)].name);
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-bw", _("Width"), nf(b.x1 - b.x0));
    p_in(o, "i-bh", _("Height"), nf(b.y1 - b.y0));
    buf_str(o, "</div><div class=\"row\">");
    p_in(o, "i-grid", _("Grid"), nf(g_gridstep));
    if (g_tool == T_BLOB || g_tool == T_ERASE) p_in(o, "i-brush", _("Thickness"), nf(g_brush));
    buf_str(o, "</div>");
  }
}
static int row_open(int i) {
  for (i = node_up(D, i); i >= 0; i = node_up(D, i)) if (!D->s.v[i].open) return 0;
  return 1;
}
static int g_drop = -1;                                      /* the row things will be dropped on */
static void row_out(Buf *o, int i, int *rows) {
  const Node *v = &D->s.v[i];
  const Obj *a = v->o;
  static const int icon[] = { 0xf5fd, 0xf07b, 0xf55b, 0xf031, 0xf03e };
  int grp = a->kind <= O_GROUP;
  char nm[80];
  if (!row_open(i) || ++*rows > 400) return;
  if (*a->name) snprintf(nm, sizeof nm, "%s", a->name);
  else if (a->kind == O_TEXT && a->t.s && *a->t.s) {
    const char *s = a->t.s;
    int n = 0;
    while (*s && n < 48 && *s != '\n') {
      char c[8];
      int k = u8_put(c, u8_get(&s));
      memcpy(nm + n, c, (size_t)k);
      n += k;
    }
    nm[n] = 0;
  }
  else snprintf(nm, sizeof nm, "%s", kind_name(a));
  buf_fmt(o, "<div class=\"lr%s%s%s\"><div class=\"lb\" id=\"v-%u\" onclick=\"cmd\">%s</div><div class=\"lb\" id=\"k-%u\" onclick=\"cmd\">%s</div><div class=\"ln\" id=\"l-%u\" onclick=\"cmd\" style=\"padding-left:%dpx\">", v->sel ? " on" : "", a->kind == O_LAYER && a->id == D->s.layer ? " cur" : "", i == g_drop ? " drop" : "", a->id, v->hide ? "" : ic(0xf06e), a->id, v->lock ? ic(0xf023) : "", a->id, v->d * 12);
  buf_fmt(o, "<span class=\"tw\" id=\"o-%u\" onclick=\"cmd\">%s</span><span class=\"li\">%s</span><span class=\"lt\" translate=\"no\">", a->id, grp ? ic(v->open ? 0xf107 : 0xf105) : "", ic(a->clip ? 0xf125 : icon[a->kind]));
  hesc(o, nm);
  buf_str(o, "</span></div></div>");
}
static void rows_out(Buf *o, int from, int to, int dep, int *rows) {            /* the front is at the top */
  int *at = xalloc(sizeof(int) * (size_t)(to - from + 1)), n = 0, i;
  for (i = from; i < to; i = node_end(D, i)) at[n++] = i;
  while (n--) {
    row_out(o, at[n], rows);
    if (D->s.v[at[n]].open && *rows < 400) rows_out(o, at[n] + 1, node_end(D, at[n]), dep + 1, rows);
  }
  free(at);
}
static void p_layers(Buf *o) {
  int rows = 0;
  buf_str(o, "<div class=\"row lt0\">");
  p_ico(o, "c-layeradd", 0xf067, 0, _("Add layer"));
  p_ico(o, "c-group", 0xf247, 0, _("Group objects"));
  p_ico(o, "c-forward", 0xf062, 0, _("Bring forward"));
  p_ico(o, "c-backward", 0xf063, 0, _("Send backward"));
  p_ico(o, "c-rename", 0xf304, 0, _("Change the name"));
  p_ico(o, "c-del", 0xf1f8, 0, _("Delete the selected objects"));
  p_ico(o, "c-layerdel", 0xf056, 0, _("Delete the current layer"));
  buf_str(o, "</div>");
  rows_out(o, 0, D->s.n, 0, &rows);
  if (rows > 400) buf_str(o, "<div class=\"what\">Lines after the 400th are not shown</div>");
}
static void p_history(Buf *o) {
  int i, a = MAX(0, D->nh - 120);
  for (i = D->nh - 1; i >= a; i--) {
    buf_fmt(o, "<div class=\"hr%s\" id=\"y-%d\" onclick=\"cmd\">", i == D->ih ? " on" : i > D->ih ? " dim" : "", i);
    hesc(o, D->hist[i].name);
    buf_str(o, "</div>");
  }
}

/* ── dialogs ───────────────────────────────────────────────────────── */
enum { DL_NONE, DL_INFO, DL_SAVE, DL_LOST, DL_FILES, DL_NEW, DL_SETUP, DL_EXPORT, DL_OFFSET, DL_SIMPLIFY, DL_BLEND, DL_REPEAT, DL_TRACE, DL_MOVE, DL_SHAPE, DL_RENAME };
static int g_dlg, g_seg[4];
static char g_after[1100];
static Pt g_shape_at;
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
static void dlg_two(Buf *o, const char *a, const char *ia, double va, const char *b, const char *ib, double vb) {
  buf_str(o, "<div class=\"cols\">");
  dlg_in(o, a, ia, nf(va));
  if (b) dlg_in(o, b, ib, nf(vb));
  buf_str(o, "</div>");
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
  show(E_BACK, 1);
  luna_focus_element(focus ? by_id(focus) : -1);
  redraw();
}
static double measure(const char *s, double def) {           /* a number with a unit, "10mm", or a sum such as "20+5" */
  char *e;
  double v = strtod(s, &e), w;
  if (e == s || !isfinite(v)) return def;
  for (;;) {
    while (*e == ' ') e++;
    if (!strncmp(e, "mm", 2)) {
      v *= 72 / 25.4;
      e += 2;
    }
    else if (!strncmp(e, "cm", 2)) {
      v *= 72 / 2.54;
      e += 2;
    }
    else if (!strncmp(e, "in", 2)) {
      v *= 72;
      e += 2;
    }
    else if (!strncmp(e, "pt", 2) || !strncmp(e, "px", 2)) e += 2;
    else {
      char op = *e;
      const char *q = e + 1;
      if (!strchr("+-*/", op) || !op) return v;
      w = strtod(q, &e);
      if (e == q || !isfinite(w)) return v;
      if (op == '+') v += w;
      else if (op == '-') v -= w;
      else if (op == '*') v *= w;
      else if (w != 0) v /= w;
    }
  }
}
static double num(const char *id, double lo, double hi, double def) {
  double v = measure(val(id), def);
  return CLAMP(v, lo, hi);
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
static void dlg_show(int k) {
  Buf o = {0};
  static const char *const joins[] = { "Miter", "Round", "Bevel join" };
  Rc r = D->s.b[MIN(g_board, D->s.nb - 1)].r;
  if (k == DL_NEW) {
    static const char *const p[] = { "Web", "A4 portrait", "A4 landscape", "Business card", "Square" };
    dlg_head(&o, _("New document"));
    dlg_seg(&o, 0, 0, p, 5);
    dlg_two(&o, _("Width (pt; “100mm” works too)"), "d-a", 1280, _("Height"), "d-b", 800);
    dlg_open(k, &o, _("Create"), NULL, NULL);
  }
  else if (k == DL_SETUP) {
    dlg_head(&o, _("Artboard size"));
    dlg_two(&o, _("Width"), "d-a", r.x1 - r.x0, _("Height"), "d-b", r.y1 - r.y0);
    dlg_open(k, &o, "OK", _("Fit to the drawing"), NULL);
  }
  else if (k == DL_EXPORT) {
    static const char *const f[] = { "SVG", "PDF", "PNG", "JPEG" }, *const w[] = { "This artboard", "All artboards" }, *const bg[] = { "White background", "Transparent (PNG)" };
    dlg_head(&o, _("Export"));
    dlg_seg(&o, 0, 2, f, 4);
    dlg_seg(&o, 1, 0, w, 2);
    dlg_seg(&o, 2, 0, bg, 2);
    dlg_two(&o, _("Scale of the image (1: 1pt = 1px)"), "d-a", 2, NULL, NULL, 0);
    buf_str(&o, "<div class=\"dl\">SVG and PDF get text as outlines, so that it looks the same everywhere. Use Save to keep it as text.</div>");
    dlg_open(k, &o, _("Export"), NULL, NULL);
  }
  else if (k == DL_OFFSET) {
    dlg_head(&o, _("Offset path"));
    dlg_two(&o, _("Distance (negative = inwards)"), "d-a", 10, NULL, NULL, 0);
    dlg_seg(&o, 0, 0, joins, 3);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_SIMPLIFY) {
    dlg_head(&o, _("Simplify path"));
    dlg_two(&o, _("Tolerance (pt)"), "d-a", .5, NULL, NULL, 0);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_BLEND) {
    dlg_head(&o, _("Blend"));
    dlg_two(&o, _("Steps in between"), "d-a", 5, NULL, NULL, 0);
    buf_str(&o, "<div class=\"dl\">Fills the gap between the selected objects with shapes that change gradually in form and colour.</div>");
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_REPEAT) {
    static const char *const m[] = { "Lattice", "Circular", "Mirrored" };
    dlg_head(&o, _("Repeat"));
    dlg_seg(&o, 0, 0, m, 3);
    dlg_two(&o, _("Columns / number around"), "d-a", 4, _("Rows of the repeat"), "d-b", 3);
    dlg_two(&o, _("Horizontal gap / radius / distance to the axis"), "d-c", 10, _("Vertical gap"), "d-d", 10);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_TRACE) {
    dlg_head(&o, _("Trace image"));
    dlg_two(&o, _("Number of colours (2–64)"), "d-a", 8, _("Detail (0–100)"), "d-b", 70);
    dlg_open(k, &o, _("Trace"), NULL, "d-a");
  }
  else if (k == DL_MOVE) {
    static const char *const c[] = { "Move it", "Make a copy" };
    dlg_head(&o, _("Move, rotate, scale"));
    dlg_two(&o, _("To the right"), "d-a", 0, _("Downwards"), "d-b", 0);
    dlg_two(&o, _("Rotation (degrees)"), "d-c", 0, _("Scale (%)"), "d-d", 100);
    dlg_seg(&o, 0, 0, c, 2);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_SHAPE) {
    dlg_head(&o, tools[g_tool].name);
    if (g_tool == T_POLY || g_tool == T_STAR) dlg_two(&o, _("Radius"), "d-a", 50, g_tool == T_STAR ? _("Number of points") : _("Number of sides"), "d-b", g_tool == T_STAR ? g_points : g_sides);
    else dlg_two(&o, g_tool == T_LINE ? _("Length") : _("Width"), "d-a", 100, g_tool == T_LINE ? _("Angle") : _("Height"), "d-b", g_tool == T_LINE ? 0 : 100);
    if (g_tool == T_RECT) dlg_two(&o, _("Rounded"), "d-c", g_round, NULL, NULL, 0);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
  else if (k == DL_RENAME) {
    int i = sel_first(D);
    if (i < 0) i = layer_cur(D);
    dlg_head(&o, _("Change the name"));
    dlg_in(&o, _("Name"), "d-a", D->s.v[i].o->name);
    dlg_open(k, &o, "OK", NULL, "d-a");
  }
}

/* ── files ─────────────────────────────────────────────────────────── */
enum { FK_OPEN, FK_IMAGE, FK_SAVE, FK_EXPORT };
static int g_fk;
static struct {
  int all, clear;
  double scale;
} g_ex = { 0, 0, 2 };
static void run(const char *c);
static void edit_end(void);
static void tool_set(int t);
static void set_doc(Doc *d) {
  doc_free(D);
  D = d;
  g_board = 0;
  g_iso = 0;
  g_fit = 1;
  g_tool = T_SEL;
  g_haspivot = 0;
  touch();
  if (*d->lost) {
    char t[700];
    snprintf(t, sizeof t, _("This document has parts that bIllust cannot handle.\nThey are not shown correctly and are lost when you save: %s\nTo keep the original, save under another name."), d->lost);
    info(_("Some parts could not be read"), t);
  }
}
static int is_image(const char *p) {
  return same_ext(p, "png") || same_ext(p, "jpg") || same_ext(p, "jpeg") || same_ext(p, "gif") || same_ext(p, "bmp");
}
static void open_file(const char *path) {
  char err[300], p[1024];
  Doc *d;
  snprintf(p, sizeof p, "%s", path);
  d = doc_open(p, err, sizeof err);
  if (d && is_image(p)) *d->path = 0;
  if (d) set_doc(d);
  else info(_("Cannot open"), err);
}
static Pt view_mid(void) {
  return to_doc(g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
}
static int place_image(const unsigned char *b, size_t n) {
  Image *im = image_load(b, n);
  Pt c = view_mid();
  Rc r = D->s.b[MIN(g_board, D->s.nb - 1)].r;
  if (!im) return 0;
  if (c.x < r.x0 || c.x > r.x1 || c.y < r.y0 || c.y > r.y1) c = pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
  doc_add(D, obj_image(D, im, c, (r.x1 - r.x0) * .8, (r.y1 - r.y0) * .8));
  tool_set(T_SEL);
  commit(_("Place picture"));
  return 1;
}
static void insert_file(const char *path) {
  size_t n;
  unsigned char *b = file_read(path, &n);
  if (b && same_ext(path, "svg")) {
    char err[300];
    Doc *d = svg_read((char *)b, n, err, sizeof err);
    if (d) {
      Clip c;
      sel_all(d);
      c = sel_copy(d);
      clip_paste(D, &c, 0, 0, 0);
      clip_free(&c);
      doc_free(d);
      commit(_("Placed"));
    }
    else info(_("Cannot place"), err);
  }
  else if (!b || !place_image(b, n)) info(_("Cannot place the image"), _("Choose a PNG, JPEG, GIF, BMP or SVG file."));
  free(b);
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int image), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = image ? 'image/*' : '.svg,.svgz,image/*';
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.replaceAll('/', '_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), { const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000); });
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p) {
  char c[1100];
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_IMAGE ? "image" : "open", p);
  post(c);
}
#else
static void web_download(const char *p) {
  (void)p;
}
#endif
static int save_to(const char *path) {
  char err[300], p[1100];
  snprintf(p, sizeof p, *path_ext(path) ? "%s" : "%s.svg", path);
  if (!doc_save(D, p, err, sizeof err)) {
    info(_("Cannot save"), err);
    return 0;
  }
  web_download(p);
  toast(_("Saved"));
  touch();
  return 1;
}
static void export_to(const char *path) {
  char err[300], p[1200];
  const char *e = path_ext(path);
  int i, ok = 1, n = 0;
  if (!g_ex.all || same_ext(path, "pdf")) {
    ok = doc_export(D, path, g_ex.all ? -1 : g_board, g_ex.scale, g_ex.clear, err, sizeof err);
    if (ok) {
      web_download(path);
      n = 1;
    }
  }
  else for (i = 0; ok && i < D->s.nb; i++) {
      snprintf(p, sizeof p, "%.*s-%d.%s", (int)(e - path - 1), path, i + 1, e);
      ok = doc_export(D, p, i, g_ex.scale, g_ex.clear, err, sizeof err);
      if (ok) {
        web_download(p);
        n++;
      }
    }
  if (!ok) info(_("Cannot export"), err);
  else {
    snprintf(p, sizeof p, n > 1 ? _("Files exported: %d") : _("Exported"), n);
    toast(p);
  }
}
#ifndef _WIN32
static char g_dir[1024], g_files[500][256], g_fext[8];
static int g_nfiles;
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
    if (dir || is_image(p) || same_ext(p, "svg") || same_ext(p, "svgz")) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  dlg_head(&o, g_fk == FK_SAVE ? _("Save as") : g_fk == FK_EXPORT ? _("Export") : g_fk == FK_IMAGE ? _("Choose a picture") : _("Open"));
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
  snprintf(c, sizeof c, "%s:%s", g_fk == FK_SAVE ? "saveas" : g_fk == FK_EXPORT ? "export" : g_fk == FK_IMAGE ? "image" : "open", p);
  run(c);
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
  if (!getenv("BI_FILES")) {
    NSSavePanel *p = out ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    p.allowedFileTypes = out ? @[ [NSString stringWithUTF8String:ext] ] : @[ @"svg", @"svgz", @"png", @"jpg", @"jpeg", @"gif", @"bmp" ];
#pragma clang diagnostic pop
    if (out) p.nameFieldStringValue = [NSString stringWithUTF8String:name];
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
    if (out) MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
    MultiByteToWideChar(CP_UTF8, 0, ext, -1, we, 8);
    o.lStructSize = sizeof o;
    o.lpstrFile = f;
    o.nMaxFile = 1024;
    o.lpstrDefExt = out ? we : NULL;
    o.Flags = OFN_NOCHANGEDIR | (out ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    o.lpstrFilter = out ? L"All files\0*.*\0" : L"SVG, images\0*.svg;*.svgz;*.png;*.jpg;*.jpeg;*.gif;*.bmp\0All files\0*.*\0";
    ok = out ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
    if (ok && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) picked(u);
  }
#elif defined(__EMSCRIPTEN__)
  if (out) {
    char p[500];
    snprintf(p, sizeof p, "/%s", name);
    picked(p);
  }
  else web_open(kind == FK_IMAGE);
#else
  snprintf(g_fext, sizeof g_fext, "%s", ext);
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
static int save(void) {
  if (!*D->path || (!same_ext(D->path, "svg"))) {
    ask_file(FK_SAVE, "svg");
    return *D->path && !doc_changed(D);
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
  return save_to(D->path);
}

/* ── clipboard: SVG, so that other programs understand it ──────────── */
static char *g_cb;                                           /* a scripted run (--shot) leaves the user's clipboard alone */
static void cb_set(const char *t) {
  if (*g_shot) {
    free(g_cb);
    g_cb = xalloc(strlen(t) + 1);
    strcpy(g_cb, t);
  }
  else luna_clipboard_set(t);
}
static char *cb_get(void) {
  return *g_shot ? g_cb : luna_clipboard_get();
}
static void cb_free(char *t) {
  if (!*g_shot) luna_clipboard_free(t);
}
static void copy(void) {
  size_t n;
  if (!sel_count(D)) return;
  clip_free(&g_clip);
  free(g_clip_text);
  g_clip = sel_copy(D);
  g_clip_text = svg_clip(D, &n);
  cb_set(g_clip_text);
}
static Obj *new_text(Pt at, const char *s) {
  Obj *o = obj_new(D, O_TEXT);
  int bold = g_type.bold;
  o->t = g_type;
  o->t.bold = bold;
  o->t.s = xstrdup(s);
  o->t.m = mat_move(at.x, at.y);
  o->t.mode = TX_POINT;
  if (g_fill.kind == PT_SOLID && g_fill.c != 0xFFFFFF) o->fill = g_fill;
  else paint_solid(&o->fill, 0);
  return o;
}
static void paste(int place) {
  char *t = cb_get();
  const char *s = t;
  double by = place ? 0 : 12 / MIN(g_z, 1);
  if (g_clip.n && (!t || !*t || same_text(t, g_clip_text))) {
    clip_paste(D, &g_clip, by, by, 0);
    if (t) cb_free(t);
    commit(_("Paste"));
    return;
  }
#if MAC
  if ((!t || !*t) && !*g_shot) {
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    NSData *g = [pb dataForType:NSPasteboardTypePNG], *tf;
    if (!g && (tf = [pb dataForType:NSPasteboardTypeTIFF])) g = [[NSBitmapImageRep imageRepWithData:tf] representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
    if (g) place_image(g.bytes, g.length);
    if (t) cb_free(t);
    return;
  }
#endif
  while (s && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) s++;
  if (s && (!strncmp(s, "<svg", 4) || !strncmp(s, "<?xml", 5))) {
    char err[300];
    Doc *d = svg_read(s, strlen(s), err, sizeof err);
    if (d) {
      Clip c;
      Rc r;
      Pt m = view_mid();
      sel_all(d);
      r = sel_bounds(d, 0);
      c = sel_copy(d);
      if (c.n && rc_ok(r)) {
        clip_paste(D, &c, m.x - (r.x0 + r.x1) / 2, m.y - (r.y0 + r.y1) / 2, 0);
        commit(_("Paste"));
      }
      clip_free(&c);
      doc_free(d);
    }
  } else if (s && *s) {
    Pt m = view_mid();
    char *u = xstrdup(t), *w = u, *q;
    for (q = u; *q; q++) if (*q != '\r') *w++ = *q;
    *w = 0;
    doc_add(D, new_text(m, u));
    free(u);
    commit(_("Paste text"));
  }
  if (t) cb_free(t);
}

/* ── typing into a text ────────────────────────────────────────────── */
static unsigned g_edit;
static int g_car, g_anc, g_plen, g_typed;
static char g_pre[512];
static double g_blink;
static int edit_node(void) {
  return g_edit ? node_find(D, g_edit) : -1;
}
static void edit_splice(int a, int b, const char *s) {
  int i = edit_node();
  IlText *t;
  char *n;
  size_t l = strlen(s), all;
  if (i < 0) return;
  t = &obj_mut(D, i)->t;
  all = strlen(t->s);
  n = xalloc(all + l + 1);
  memcpy(n, t->s, (size_t)a);
  memcpy(n + a, s, l);
  memcpy(n + (size_t)a + l, t->s + b, all - (size_t)b + 1);
  free(t->s);
  t->s = n;
  g_blink = g_now;
  touch();
}
static void pre_set(const char *s) {
  if (!*s && !g_plen) return;
  if (g_car != g_anc && *s) {
    int a = MIN(g_car, g_anc);
    edit_splice(a, MAX(g_car, g_anc), "");
    g_car = g_anc = a;
    g_typed = 1;
  }
  edit_splice(g_car, g_car + g_plen, s);
  g_plen = (int)strlen(s);
  snprintf(g_pre, sizeof g_pre, "%s", s);
}
static void edit_type(const char *s) {
  int a, b;
  pre_set("");
  a = MIN(g_car, g_anc);
  b = MAX(g_car, g_anc);
  edit_splice(a, b, s);
  g_car = g_anc = a + (int)strlen(s);
  g_typed = 1;
}
static void edit_end(void) {
  int i = edit_node(), was = g_edit != 0;
  if (was) pre_set("");
  g_edit = 0;
  if (i < 0) return;
  if (!*D->s.v[i].o->t.s) {
    int fresh = node_find(D, 0) < 0 && D->ih >= 0, k;
    for (k = 0; k < D->hist[D->ih].n; k++) if (D->hist[D->ih].v[k].o->id == D->s.v[i].o->id) fresh = 0;
    node_remove(D, i);
    if (!fresh) commit(_("Delete text"));
  }
  else if (g_typed) commit(_("Type text"));
  g_typed = 0;
  touch();
}
static void edit_begin(int i, int at, int fresh) {
  if (g_edit) edit_end();
  sel_none(D);
  sel_node(D, i, 1);
  g_edit = D->s.v[i].o->id;
  g_car = g_anc = at;
  g_typed = 0;
  g_blink = g_now;
  if (!fresh) keep();
  touch();
}
static int step(const char *s, int at, int dir) {
  if (dir > 0) {
    if (s[at]) {
      at++;
      while ((s[at] & 0xC0) == 0x80) at++;
    }
  }
  else if (at > 0) {
    at--;
    while (at > 0 && (s[at] & 0xC0) == 0x80) at--;
  }
  return at;
}
static int wordch(int c) {
  return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80 || c < 0;
}
static void edit_word(void) {
  const char *s = D->s.v[edit_node()].o->t.s;
  int a = g_car, b = g_car;
  while (a > 0 && wordch(s[step(s, a, -1)])) a = step(s, a, -1);
  while (s[b] && wordch(s[b])) b = step(s, b, 1);
  if (a == b && s[b]) b = step(s, b, 1);
  g_anc = a;
  g_car = b;
  touch();
}
static int edit_key(int key, int mods) {                     /* 1: done with it */
  int i = edit_node(), cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = mods & LUNA_MOD_SHIFT, word = mods & (MAC ? LUNA_MOD_ALT : LUNA_MOD_CONTROL), dir = 0, line = 0, to;
  const IlText *t;
  Pt a, b;
  char *c;
  if (i < 0) {
    g_edit = 0;
    return 0;
  }
  t = &D->s.v[i].o->t;
  to = g_car;
  if (cmd && key == LUNA_KEY_A) {
    g_anc = 0;
    g_car = (int)strlen(t->s);
    touch();
    return 1;
  }
  if (cmd && (key == LUNA_KEY_C || key == LUNA_KEY_X)) {
    int p = MIN(g_car, g_anc), q = MAX(g_car, g_anc);
    if (p < q) {
      c = xalloc((size_t)(q - p) + 1);
      memcpy(c, t->s + p, (size_t)(q - p));
      cb_set(c);
      free(c);
      if (key == LUNA_KEY_X) edit_type("");
    }
    return 1;
  }
  if (cmd && key == LUNA_KEY_V) {
    if ((c = cb_get())) {
      char *w = c, *q;
      for (q = c; *q; q++) if (*q != '\r') *w++ = *q;
      *w = 0;
      edit_type(c);
      cb_free(c);
    }
    return 1;
  }
  if (key == LUNA_KEY_ESCAPE) {
    edit_end();
    tool_set(T_SEL);
    return 1;
  }
  if (key == LUNA_KEY_LEFT || key == LUNA_KEY_RIGHT) {
    if (t->vert && t->mode != TX_PATH) line = key == LUNA_KEY_LEFT ? 1 : -1;
    else dir = key == LUNA_KEY_RIGHT ? 1 : -1;
  }
  else if (key == LUNA_KEY_UP || key == LUNA_KEY_DOWN) {
    if (t->vert && t->mode != TX_PATH) dir = key == LUNA_KEY_DOWN ? 1 : -1;
    else line = key == LUNA_KEY_DOWN ? 1 : -1;
  }
  else if (key == LUNA_KEY_HOME || key == LUNA_KEY_END) {
    if (key == LUNA_KEY_HOME) while (to > 0 && t->s[to - 1] != '\n') to--;
    else while (t->s[to] && t->s[to] != '\n') to++;
  }
  else if (key == LUNA_KEY_BACKSPACE || key == LUNA_KEY_DELETE) {
    if (g_car == g_anc) g_anc = step(t->s, g_car, key == LUNA_KEY_DELETE ? 1 : -1);
    if (g_car != g_anc) edit_type("");
    return 1;
  }
  else if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
    if (cmd) {
      edit_end();
      tool_set(T_SEL);
    }
    else edit_type("\n");
    return 1;
  }
  else return cmd ? 0 : 1;                                 /* letters come through on_char */
  if (dir) {
    if (cmd && MAC) {
      while (dir < 0 ? to > 0 && t->s[to - 1] != '\n' : t->s[to] && t->s[to] != '\n') to = step(t->s, to, dir);
    }
    else if (g_car != g_anc && !sh) to = dir > 0 ? MAX(g_car, g_anc) : MIN(g_car, g_anc);
    else {
      to = step(t->s, to, dir);
      if (word) while (dir > 0 ? t->s[to] && wordch(t->s[to]) : to > 0 && wordch(t->s[step(t->s, to, -1)])) to = step(t->s, to, dir);
    }
  }
  if (line) {
    text_caret(t, &D->s.v[i].o->path, g_car, &a, &b);
    {
      double k = (t->lead > 0 ? t->lead / t->size : 1.4) / (t->vert ? 1 : 1.04);
      Pt v = mul(sub(b, a), k * line);
      if (t->mode == TX_PATH) to = line > 0 ? (int)strlen(t->s) : 0;
      else {
        to = text_hit(t, &D->s.v[i].o->path, add(lerp(a, b, .5), v));
        if (to == g_car) to = line > 0 ? (int)strlen(t->s) : 0;
      }
    }
  }
  g_car = to;
  if (!sh) g_anc = to;
  g_blink = g_now;
  touch();
  return 1;
}

/* ── snapping ──────────────────────────────────────────────────────── */
static double g_snx[1200], g_sny[1200], g_gx, g_gy;
static int g_nsx, g_nsy, g_hasgx, g_hasgy;
static Pt g_gpt;
static int g_haspt;
static char g_tip[120];
static void snap_add(Rc r) {
  if (rc_ok(r) && g_nsx < 1195) {
    g_snx[g_nsx++] = r.x0;
    g_snx[g_nsx++] = (r.x0 + r.x1) / 2;
    g_snx[g_nsx++] = r.x1;
    g_sny[g_nsy++] = r.y0;
    g_sny[g_nsy++] = (r.y0 + r.y1) / 2;
    g_sny[g_nsy++] = r.y1;
  }
}
static void snap_build(void) {
  int i, j;
  Rc v = { g_ox, g_oy, g_ox + g_view.w / g_z, g_oy + g_view.h / g_z };
  g_nsx = g_nsy = 0;
  for (i = 0; i < D->s.nb; i++) snap_add(D->s.b[i].r);
  for (i = D->s.n - 1; i > 0; i--) {
    Rc r;
    if (D->s.v[i].d < 1 || !node_shown(D, i)) continue;
    for (j = i; j >= 0 && !D->s.v[j].sel; j = node_up(D, j)) {} if (j >= 0) continue;
    r = node_bounds(D, i, 0);
    if (rc_ok(r) && rc_hit(r, v)) snap_add(r);
  }
}
static void snap_off(void) {
  g_hasgx = g_hasgy = g_haspt = 0;
}
static int snap_axis(const double *v, int nv, const double *a, int n, double tol, double *d, double *at) {
  int i, k, hit = 0;
  double best = tol;
  for (i = 0; i < nv; i++) for (k = 0; k < n; k++) if (fabs(a[k] - v[i]) < best) {
        best = fabs(a[k] - v[i]);
        *d = a[k] - v[i];
        *at = a[k];
        hit = 1;
      }
  return hit;
}
static Pt snap_box(Rc r, Pt d) {                             /* r moved by d: a better d */
  double x[3] = { r.x0 + d.x, (r.x0 + r.x1) / 2 + d.x, r.x1 + d.x }, y[3] = { r.y0 + d.y, (r.y0 + r.y1) / 2 + d.y, r.y1 + d.y }, e;
  snap_off();
  if (g_snapgrid) {
    d.x += round(x[0] / g_gridstep) * g_gridstep - x[0];
    d.y += round(y[0] / g_gridstep) * g_gridstep - y[0];
    return d;
  }
  if (!g_smart) return d;
  if (snap_axis(x, 3, g_snx, g_nsx, 5 / g_z, &e, &g_gx)) {
    d.x += e;
    g_hasgx = 1;
  }
  if (snap_axis(y, 3, g_sny, g_nsy, 5 / g_z, &e, &g_gy)) {
    d.y += e;
    g_hasgy = 1;
  }
  return d;
}
static Pt snap_pt(Pt p, int own) {                           /* own: anchors of the selection count, too */
  double e, best = 7 / g_z;
  int i, j, s, k, looked = 0;
  Pt hit = p;
  Rc at = { p.x - best, p.y - best, p.x + best, p.y + best };
  snap_off();
  if (g_snapgrid) return pt(round(p.x / g_gridstep) * g_gridstep, round(p.y / g_gridstep) * g_gridstep);
  if (!g_smart) return p;
  for (i = D->s.n - 1; i > 0 && looked < 60000; i--) {
    const Obj *o = D->s.v[i].o;
    if (o->kind != O_PATH || !node_shown(D, i) || !rc_hit(node_bounds(D, i, 0), at)) continue;
    if (!own) {
      for (j = i; j >= 0 && !D->s.v[j].sel; j = node_up(D, j)) {} if (j >= 0) continue;
    }
    for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) {
        looked++;
        if ((e = dist(o->path.s[s].a[k].p, p)) < best) {
          best = e;
          hit = o->path.s[s].a[k].p;
          g_haspt = 1;
        }
      }
  }
  if (g_haspt) {
    g_gpt = hit;
    return hit;
  }
  if (snap_axis(&p.x, 1, g_snx, g_nsx, 5 / g_z, &e, &g_gx)) {
    p.x += e;
    g_hasgx = 1;
  }
  if (snap_axis(&p.y, 1, g_sny, g_nsy, 5 / g_z, &e, &g_gy)) {
    p.y += e;
    g_hasgy = 1;
  }
  return p;
}
static Pt con45(Pt d) {
  double a = round(atan2(d.y, d.x) / (PI / 4)) * (PI / 4), l = d.x * cos(a) + d.y * sin(a);
  return pt(l * cos(a), l * sin(a));
}

/* ── the mouse ─────────────────────────────────────────────────────── */
enum { M_NONE, M_PAN, M_MARQUEE, M_MOVE, M_SCALE, M_ROT, M_SHAPE, M_PEN, M_DRAW, M_ANCHOR, M_HANDLE, M_SEG, M_CONV, M_GRAD, M_BOARD, M_TSEL, M_TBOX, M_ZOOM, M_SV, M_HUE, M_STOP, M_ROW, M_PIVOT, M_BUILD, M_RADIUS };
static struct {
  int kind, moved, h, s, k, side, closing;
  double x0, y0, x, y, t, ox, oy;
  Pt d0, d, c;
  Rc r;
  unsigned id;
} M;
static unsigned g_pen;
static float g_press = 1;
typedef struct {
  Pt p;
  double w;
} Dab;
static Dab *g_dab;
static int g_ndab, g_cdab;
static Path *g_face;
static Obj **g_fstyle;
static int g_nface;
static uint8_t *g_fpick;
static double g_lastup, g_lx, g_ly;
static int g_clicks;
static int alt_on(void) {
  return (g_mods | g_vmods) & LUNA_MOD_ALT;
}
static int shift_on(void) {
  return (g_mods | g_vmods) & LUNA_MOD_SHIFT;
}
static void faces_drop(void) {
  int i;
  for (i = 0; i < g_nface; i++) path_free(&g_face[i]);
  free(g_face);
  free(g_fstyle);
  free(g_fpick);
  g_face = NULL;
  g_fstyle = NULL;
  g_fpick = NULL;
  g_nface = 0;
}
static void faces_load(void) {
  faces_drop();
  if (g_tool != T_BUILD || !sel_count(D)) return;
  g_nface = sel_faces(D, &g_face, &g_fstyle);
  g_fpick = xalloc((size_t)g_nface + 1);
}
static void pen_end(void) {
  int i = g_pen ? node_find(D, g_pen) : -1;
  g_pen = 0;
  if (i >= 0 && D->s.v[i].o->path.n == 1 && D->s.v[i].o->path.s[0].n < 2) {
    node_remove(D, i);
    keep();
  }
  touch();
}
static void tool_set(int t) {
  char s[64];
  if (g_edit) edit_end();
  if (g_pen && t != T_PEN) pen_end();
  if (t != T_SEL && t != T_DIRECT) g_iso = 0;
  g_tool = t;
  g_haspivot = 0;
  snap_off();
  *g_tip = 0;
  faces_load();
  snprintf(s, sizeof s, "cursor:%s", tools[t].cur);
  luna_dom_set_attr(g_el[E_VIEW], "style", s);
  luna_dom_restyle(g_el[E_VIEW]);
  if (t == T_BUILD && !g_nface) toast(_("Select overlapping shapes first, then choose this tool again"));
  if (t != T_DIRECT && anchors_sel(D)) {
    anchors_none(D);
    keep();
  }
  touch();
}
static Pt box_pt(Rc r, int h) {
  static const double u[8][2] = { {0,0}, {.5,0}, {1,0}, {1,.5}, {1,1}, {.5,1}, {0,1}, {0,.5} };
  return pt(r.x0 + (r.x1 - r.x0) * u[h][0], r.y0 + (r.y1 - r.y0) * u[h][1]);
}
static Obj *new_shape(int live) {
  Obj *o = obj_new(D, O_PATH);
  o->fill = g_fill;
  o->st = g_stroke;
  o->live = live;
  return o;
}
static void put_shape(Obj *o) {
  Rc r = path_bounds(&o->path);
  if (o->fill.kind > PT_SOLID) paint_grad(&o->fill, o->fill.kind, r);
  if (o->st.p.kind > PT_SOLID) paint_grad(&o->st.p, o->st.p.kind, r);
  doc_add(D, o);
}
static Obj *shape_make(int tool, Pt a, Pt b, double turn) {  /* box corners, or center and a point on the rim */
  Obj *o = new_shape(tool == T_RECT ? LV_RECT : tool == T_OVAL ? LV_ELLIPSE : tool == T_POLY ? LV_POLY : tool == T_STAR ? LV_STAR : LV_NONE);
  if (tool == T_LINE) {
    Sub *s = path_sub(&o->path, 0);
    sub_add(s, a, a, a, 0);
    sub_add(s, b, b, b, 0);
    if (!o->st.p.kind) paint_solid(&o->st.p, g_fill.kind == PT_SOLID ? g_fill.c : 0);
    return o;
  }
  if (tool == T_RECT || tool == T_OVAL) {
    o->lp[0] = fabs(b.x - a.x);
    o->lp[1] = fabs(b.y - a.y);
    o->lp[2] = tool == T_RECT ? g_round : 0;
    o->lm = mat_move((a.x + b.x) / 2, (a.y + b.y) / 2);
  }
  else {
    double r = dist(a, b);
    o->lp[0] = tool == T_STAR ? g_points : g_sides;
    o->lp[1] = r;
    o->lp[2] = tool == T_STAR ? r * .45 : 0;
    o->lm = mat_mul(mat_move(a.x, a.y), mat_rot(turn, pt(0, 0)));
  }
  obj_live(o);
  return o;
}
static int find_anchor(Pt p, double tol, int *s0, int *k0) {  /* selected paths first, then from the front */
  int pass, i, s, k, hit = -1;
  double e, best = tol;
  Rc at = { p.x - tol, p.y - tol, p.x + tol, p.y + tol };
  for (pass = 0; pass < 2 && hit < 0; pass++) for (i = D->s.n - 1; i > 0; i--) {
      const Obj *o = D->s.v[i].o;
      if (o->kind != O_PATH || (!pass && !D->s.v[i].sel) || !node_shown(D, i) || node_locked(D, i) || !rc_hit(node_bounds(D, i, 0), at)) continue;
      for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) if ((e = dist(o->path.s[s].a[k].p, p)) < best) {
            best = e;
            hit = i;
            *s0 = s;
            *k0 = k;
          }
    }
  return hit;
}
static int find_seg(Pt p, double tol, int *s0, int *k0, double *t0) {
  int pass, i, s, k, hit = -1;
  double e, t, best = tol;
  Rc at = { p.x - tol, p.y - tol, p.x + tol, p.y + tol };
  for (pass = 0; pass < 2 && hit < 0; pass++) for (i = D->s.n - 1; i > 0; i--) {
      Obj *o = D->s.v[i].o;
      if (o->kind != O_PATH || (!pass && !D->s.v[i].sel) || !node_shown(D, i) || node_locked(D, i) || !rc_hit(node_bounds(D, i, 0), at)) continue;
      if ((e = path_near(&o->path, p, &s, &k, &t)) < best) {
        best = e;
        hit = i;
        *s0 = s;
        *k0 = k;
        *t0 = t;
      }
    }
  return hit;
}
static int handle_seen(const Sub *s, int k, int side) {
  int n = s->n, j = side ? k + 1 : k - 1;
  if (s->a[k].sel) return 1;
  if (s->closed) j = (j + n) % n;
  return j >= 0 && j < n && s->a[j].sel;
}
static int find_handle(Pt p, double tol, int *s0, int *k0, int *side) {
  int i, s, k, z, hit = -1;
  double e, best = tol;
  for (i = D->s.n - 1; i > 0; i--) {
    const Path *q = &D->s.v[i].o->path;
    if (!D->s.v[i].sel || D->s.v[i].o->kind != O_PATH) continue;
    for (s = 0; s < q->n; s++) for (k = 0; k < q->s[s].n; k++) for (z = 0; z < 2; z++) {
          const Anchor *a = &q->s[s].a[k];
          Pt h = z ? a->o : a->i;
          if (dist(h, a->p) < 1e-9 || !handle_seen(&q->s[s], k, z)) continue;
          if ((e = dist(h, p)) < best) {
            best = e;
            hit = i;
            *s0 = s;
            *k0 = k;
            *side = z;
          }
        }
  }
  return hit;
}
static Path dab_area(void) {                                 /* the area painted by a brush of changing width */
  Path h = {0}, none = {0}, u, r;
  int i, k, n = 0;
  Dab *d = g_dab;
  for (i = 0; i < g_ndab; i++) if (!n || dist(d[n - 1].p, d[i].p) > MAX(d[i].w * .12, 1 / g_z) || i == g_ndab - 1) d[n++] = d[i];
  { int same = 1;
    for (i = 1; i < n; i++) if (fabs(d[i].w - d[0].w) > .01) same = 0;
    if (same && n > 1) {
      Obj *o = obj_new(D, O_PATH);
      Pt *v = xalloc(sizeof(Pt) * (size_t)n);
      for (i = 0; i < n; i++) v[i] = d[i].p;
      fit_curve(v, n, 0, 1.2 / g_z, path_sub(&o->path, 0));
      free(v);
      paint_solid(&o->st.p, 0);
      o->st.w = d[0].w;
      o->st.cap = CAP_ROUND;
      o->st.join = JOIN_ROUND;
      r = stroke_outline(o);
      obj_drop(o);
      return r;
    }
  }
  for (i = 0; i < n; i++) {
    Sub *s = path_sub(&h, 1);
    double w = d[i].w / 2;
    for (k = 0; k < 20; k++) {
      Pt q = pt(d[i].p.x + w * cos(k * PI / 10), d[i].p.y + w * sin(k * PI / 10));
      sub_add(s, q, q, q, 0);
    }
    if (i + 1 < n) {
      Pt e = unit(sub(d[i + 1].p, d[i].p)), m = pt(-e.y, e.x), q[4] = { add(d[i].p, mul(m, -w)), add(d[i + 1].p, mul(m, -d[i + 1].w / 2)), add(d[i + 1].p, mul(m, d[i + 1].w / 2)), add(d[i].p, mul(m, w)) };
      s = path_sub(&h, 1);
      for (k = 0; k < 4; k++) sub_add(s, q[k], q[k], q[k], 0);
    }
  }
  u = path_bool(&h, 0, &none, 0, BO_UNITE);
  path_free(&h);
  r = path_refit(&u, .5 / g_z);
  path_free(&u);
  return r;
}
static void grad_one(Doc *d, int i, void *ud) {
  const Mat *m = ud;
  Obj *o;
  Paint *p;
  if (d->s.v[i].o->kind == O_IMAGE) return;
  o = obj_mut(d, i);
  p = g_act ? &o->st.p : &o->fill;
  if (p->kind < PT_LINEAR) paint_grad(p, PT_LINEAR, node_bounds(d, i, 0));
  p->m = *m;
}
static void style_one(Doc *d, int i, void *ud) {
  const Obj *q = ud;
  Obj *o;
  if (d->s.v[i].o->kind == O_IMAGE) return;
  o = obj_mut(d, i);
  o->fill = q->fill;
  o->st = q->st;
  if (o->kind == O_TEXT && q->kind == O_TEXT) {
    snprintf(o->t.font, sizeof o->t.font, "%s", q->t.font);
    o->t.size = q->t.size;
    o->t.bold = q->t.bold;
    o->t.italic = q->t.italic;
    o->t.track = q->t.track;
    o->t.lead = q->t.lead;
  }
  if (q->fill.kind > PT_SOLID) paint_grad(&o->fill, q->fill.kind, node_bounds(d, i, 0));
}
static void anchors_box(Rc r, int more) {
  int i, s, k;
  if (!more) sel_none(D);
  for (i = 1; i < D->s.n; i++) {
    const Obj *o = D->s.v[i].o;
    Rc b;
    int in = 0;
    if (o->kind <= O_GROUP || !node_shown(D, i) || node_locked(D, i)) continue;
    b = node_bounds(D, i, 0);
    if (!rc_hit(b, r)) continue;
    if (o->kind != O_PATH) {
      if (b.x0 >= r.x0 && b.x1 <= r.x1 && b.y0 >= r.y0 && b.y1 <= r.y1) sel_node(D, i, 1);
      continue;
    }
    for (s = 0; s < o->path.n && !in; s++) for (k = 0; k < o->path.s[s].n; k++) {
        Pt p = o->path.s[s].a[k].p;
        if (p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1) {
          in = 1;
          break;
        }
      }
    if (!in) continue;
    {
      Obj *w = obj_mut(D, i);
      sel_node(D, i, 1);
      for (s = 0; s < w->path.n; s++) for (k = 0; k < w->path.s[s].n; k++) {
          Pt p = w->path.s[s].a[k].p;
          if (p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1) w->path.s[s].a[k].sel = 1;
        }
    }
  }
}
static int in_iso(int i) {
  int g = g_iso ? node_find(D, g_iso) : -1, u;  /* the child of the open group that holds i */
  if (g < 0) {
    g_iso = 0;
    return i;
  }
  while (i >= 0 && (u = node_up(D, i)) != g) i = u;
  return i;
}
static int pick(Pt p, int deep) {
  double tol = 4 / g_z;
  int i;
  if (g_iso && node_find(D, g_iso) >= 0) {
    i = doc_hit(D, p, tol, 1);
    return i < 0 ? -1 : deep ? (in_iso(i) >= 0 ? i : -1) : in_iso(i);
  }
  return doc_hit(D, p, tol, deep);
}
static Box ui_box(int e) {
  return el_box(g_el[e]);
}
static int over_ui(double x, double y) {
  if (g_dlg || !inside(g_view, x, y)) return 1;
  if (g_menu_on && inside(ui_box(E_MENU), x, y)) return 1;
  return g_panel && inside(ui_box(E_PANEL), x, y);
}
static int board_hit(double x, double y, int *h) {
  Rc r;
  int i, k;
  for (i = -1; i < D->s.nb; i++) {
    int b = i < 0 ? g_board : i;
    if (b >= D->s.nb) continue;
    r = D->s.b[b].r;
    if (b == g_board) for (k = 0; k < 8; k++) if (dist(to_scr(box_pt(r, k)), pt(x, y)) < 8) {
          *h = k;
          return b;
        } {
      Pt p = to_doc(x, y);
      if (p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1) {
        *h = -1;
        return b;
      }
    }
  }
  return -1;
}
static int radius_spot(Pt *p) {                              /* the corner widget of a single rectangle */
  int i = sel_first(D);
  const Obj *o;
  double r, m;
  if (sel_count(D) != 1 || (g_tool != T_SEL && g_tool != T_DIRECT)) return 0;
  o = D->s.v[i].o;
  if (o->live != LV_RECT) return 0;
  m = MIN(o->lp[0], o->lp[1]) / 2;
  if (m * mat_size(o->lm) * g_z < 22) return 0;
  r = MAX(MIN(o->lp[2], m), MIN(14 / (g_z * mat_size(o->lm)), m));
  *p = to_scr(mat_pt(o->lm, pt(-o->lp[0] / 2 + r, -o->lp[1] / 2 + r)));
  return 1;
}
static void sv_set(double x, double y) {
  Box b = el_box(by_id(M.kind == M_SV ? "sv" : "hue"));
  if (b.w < 2) return;
  if (M.kind == M_SV) {
    g_hsv[1] = CLAMP((x - b.x) / b.w, 0, 1);
    g_hsv[2] = 1 - CLAMP((y - b.y) / b.h, 0, 1);
  }
  else g_hsv[0] = CLAMP((x - b.x) / b.w, 0, .9999);
  apply(S_COLOR, hsv_rgb(g_hsv), NULL, NULL);
}
static void stop_drag(double x) {
  Box b = el_box(by_id("gbar"));
  Paint p = *cur_paint(g_act);
  double t;
  int k = CLAMP(g_stop, 0, p.n - 1);
  if (b.w < 2 || p.kind < PT_LINEAR) return;
  t = CLAMP((x - b.x - 6) / (b.w - 12), 0, 1);
  if (k > 0) t = MAX(t, p.s[k - 1].t);
  if (k + 1 < p.n) t = MIN(t, p.s[k + 1].t);
  p.s[k].t = (float)t;
  apply(S_PAINT, 1, &p, NULL);
}
static int panel_press(double x, double y) {                 /* parts of the panel that are dragged */
  int e;
  const char *id;
  if (!g_panel || g_dlg || g_menu_on || !inside(ui_box(E_PBODY), x, y)) return 0;
  M.x0 = M.x = x;
  M.y0 = M.y = y;
  M.moved = 0;
  if ((e = by_id("sv")) >= 0 && inside(el_box(e), x, y)) {
    M.kind = M_SV;
    sv_set(x, y);
    return 1;
  }
  if ((e = by_id("hue")) >= 0 && inside(el_box(e), x, y)) {
    M.kind = M_HUE;
    sv_set(x, y);
    return 1;
  }
  if ((e = by_id("gbar")) >= 0 && inside(el_box(e), x, y)) {
    const Paint *p = cur_paint(g_act);
    Box b = el_box(e);
    double t = (x - b.x - 6) / (b.w - 12), bd = 9;
    int k;
    for (k = 0; k < p->n; k++) if (fabs(p->s[k].t - t) < bd) {
        bd = fabs(p->s[k].t - t);
        g_stop = k;
      }
    M.kind = M_STOP;
    touch();
    return 1;
  }
  if (g_tab == 1) {
    e = luna_element_at_point(x, y);
    id = e >= 0 ? luna_element_at(e)->id : "";
    while (e >= 0 && !*id) {
      e = luna_element_parent(e);
      id = e >= 0 ? luna_element_at(e)->id : "";
    }
    if (!strncmp(id, "l-", 2)) {
      M.kind = M_ROW;
      M.id = (unsigned)strtoul(id + 2, NULL, 10);
      return 1;
    }
  }
  return 0;
}
static void draw_dab(double x, double y) {
  if (g_ndab == g_cdab) {
    g_cdab = g_cdab * 2 + 256;
    g_dab = xrealloc(g_dab, sizeof(Dab) * (size_t)g_cdab);
  }
  g_dab[g_ndab++] = (Dab) {
    to_doc(x, y), g_brush * CLAMP(g_press, .08, 1)
  };
}

static void press(double x, double y, int clicks) {
  Pt p = to_doc(x, y), q;
  int i, s, k, h, side;
  double t, tol = 7 / g_z;
  Rc r = sel_bounds(D, 0);
  int sh = shift_on(), tool = g_space ? T_HAND : g_tool;
  memset(&M, 0, sizeof M);
  M.x0 = M.x = x;
  M.y0 = M.y = y;
  M.d0 = M.d = p;
  M.ox = g_ox;
  M.oy = g_oy;
  M.h = -1;
  snap_off();
  if (g_edit) {
    i = edit_node();
    if (tool == T_TYPE || (i >= 0 && obj_hit(D, i, p, 3 / g_z))) {
      if (i >= 0 && obj_hit(D, i, p, 6 / g_z)) {
        pre_set("");
        g_car = text_hit(&D->s.v[i].o->t, &D->s.v[i].o->path, p);
        if (!sh) g_anc = g_car;
        if (clicks == 2) edit_word();
        else if (clicks > 2) {
          g_anc = 0;
          g_car = (int)strlen(D->s.v[i].o->t.s);
        }
        M.kind = M_TSEL;
        g_blink = g_now;
        touch();
        return;
      }
    }
    edit_end();
    if (tool != T_TYPE && tool != T_HAND) return;
    if (tool == T_TYPE) {
      i = pick(p, 1);
      if (i < 0 || D->s.v[i].o->kind != O_TEXT) return;
    }
  }
  switch (tool) {
  case T_HAND:
    M.kind = M_PAN;
    break;
  case T_ZOOM:
    M.kind = M_ZOOM;
    break;
  case T_SEL:
    if (radius_spot(&q) && dist(q, pt(x, y)) < 7) {
      M.kind = M_RADIUS;
      M.id = D->s.v[sel_first(D)].o->id;
      break;
    }
    if (sel_count(D) && rc_ok(r) && g_edges) {
      for (h = 0; h < 8; h++) {
        double wide = (r.x1 - r.x0) * g_z, tall = (r.y1 - r.y0) * g_z;
        if ((h == 1 || h == 5) && wide < 24) continue;
        if ((h == 3 || h == 7) && tall < 24) continue;
        if (dist(to_scr(box_pt(r, h)), pt(x, y)) < 7) {
          M.kind = M_SCALE;
          M.h = h;
          M.r = r;
          snap_build();
          return;
        }
      }
      for (h = 0; h < 8; h += 2) {
        q = to_scr(box_pt(r, h));
        if (dist(q, pt(x, y)) < 24 && (p.x < r.x0 || p.x > r.x1 || p.y < r.y0 || p.y > r.y1) && pick(p, 0) < 0) {
          M.kind = M_ROT;
          M.c = pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
          return;
        }
      }
    }
    i = pick(p, g_mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL));
    if (clicks >= 2 && i >= 0) {
      if (D->s.v[i].o->kind == O_TEXT) {
        edit_begin(i, text_hit(&D->s.v[i].o->t, &D->s.v[i].o->path, p), 0);
        return;
      }
      if (D->s.v[i].o->kind == O_GROUP) {
        g_iso = D->s.v[i].o->id;
        i = pick(p, 0);
        sel_none(D);
        if (i >= 0) sel_node(D, i, 1);
        keep();
        return;
      }
    }
    if (i < 0) {
      if (clicks >= 2 && g_iso) {
        int g = node_find(D, g_iso), u = g >= 0 ? node_up(D, g) : -1;
        g_iso = u > 0 && D->s.v[u].o->kind == O_GROUP ? D->s.v[u].o->id : 0;
        touch();
      }
      if (!sh && sel_count(D)) {
        sel_none(D);
        keep();
      }
      M.kind = M_MARQUEE;
      break;
    }
    if (sh) {
      sel_node(D, i, !D->s.v[i].sel);
      keep();
      if (!D->s.v[i].sel) return;
    }
    else if (!D->s.v[i].sel) {
      sel_none(D);
      sel_node(D, i, 1);
      keep();
    }
    M.kind = M_MOVE;
    M.r = sel_bounds(D, 0);
    snap_build();
    break;
  case T_DIRECT:
    if (radius_spot(&q) && dist(q, pt(x, y)) < 7) {
      M.kind = M_RADIUS;
      M.id = D->s.v[sel_first(D)].o->id;
      break;
    }
    snap_build();
    if ((i = find_handle(p, tol, &s, &k, &side)) >= 0) {
      M.kind = M_HANDLE;
      M.id = D->s.v[i].o->id;
      M.s = s;
      M.k = k;
      M.side = side;
      break;
    }
    if ((i = find_anchor(p, tol, &s, &k)) >= 0) {
      Obj *o;
      int was = D->s.v[i].o->path.s[s].a[k].sel && D->s.v[i].sel;
      if (!sh && !was) sel_none(D);
      sel_node(D, i, 1);
      o = obj_mut(D, i);
      o->path.s[s].a[k].sel = (uint8_t)(sh ? !was : 1);
      M.c = o->path.s[s].a[k].p;
      keep();
      if (sh && was) return;
      M.kind = M_ANCHOR;
      break;
    }
    if ((i = find_seg(p, 5 / g_z, &s, &k, &t)) >= 0) {
      const Sub *u;
      int n;
      Pt z[4];
      if (!sh && !D->s.v[i].sel) sel_none(D);
      if (!sh) anchors_none(D);
      sel_node(D, i, 1);
      u = &D->s.v[i].o->path.s[s];
      n = (k + 1) % u->n;
      sub_seg(u, k, z);
      M.id = D->s.v[i].o->id;
      M.s = s;
      M.k = k;
      M.t = CLAMP(t, .12, .88);
      {
        Obj *o = obj_mut(D, i);
        o->path.s[s].a[k].sel = o->path.s[s].a[n].sel = 1;
      }
      M.c = p;
      M.kind = dist(z[0], z[1]) < 1e-9 && dist(z[2], z[3]) < 1e-9 ? M_ANCHOR : M_SEG;
      keep();
      break;
    }
    i = pick(p, 1);
    if (i >= 0) {
      if (!sh) sel_none(D);
      sel_node(D, i, 1);
      if (D->s.v[i].o->kind == O_PATH) {
        Obj *o = obj_mut(D, i);
        for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) o->path.s[s].a[k].sel = 1;
      }
      keep();
      M.r = sel_bounds(D, 0);
      M.c = p;
      M.kind = M_MOVE;
      break;
    }
    if (!sh) {
      sel_none(D);
      keep();
    }
    M.kind = M_MARQUEE;
    break;
  case T_PEN: {
    i = g_pen ? node_find(D, g_pen) : -1;
    snap_build();
    q = snap_pt(p, 1);
    if (i >= 0) {
      Obj *o = obj_mut(D, i);
      Sub *u = &o->path.s[o->path.n - 1];
      M.id = g_pen;
      M.s = o->path.n - 1;
      M.kind = M_PEN;
      if (u->n > 1 && dist(to_scr(u->a[0].p), pt(x, y)) < 9) {
        u->closed = 1;
        M.k = 0;
        M.closing = 1;
        M.c = u->a[0].p;
        touch();
        break;
      }
      if (sh) q = add(u->a[u->n - 1].p, con45(sub(q, u->a[u->n - 1].p)));
      sub_add(u, q, q, q, 0);
      M.k = u->n - 1;
      M.c = q;
      touch();
      break;
    }
    g_pen = 0;
    if ((i = find_anchor(p, tol, &s, &k)) >= 0 && D->s.v[i].sel) {
      Obj *o = obj_mut(D, i);
      Sub *u = &o->path.s[s];
      o->live = LV_NONE;
      if (!u->closed && (k == 0 || k == u->n - 1)) {
        if (!k && u->n > 1) sub_reverse(u);
        if (s != o->path.n - 1) {
          Sub v = o->path.s[s];
          o->path.s[s] = o->path.s[o->path.n - 1];
          o->path.s[o->path.n - 1] = v;
        }
        g_pen = M.id = o->id;
        M.s = o->path.n - 1;
        M.k = o->path.s[M.s].n - 1;
        M.c = o->path.s[M.s].a[M.k].p;
        M.kind = M_PEN;
        touch();
        return;
      }
      sub_del(u, k);
      if (u->n < 2) path_del_sub(&o->path, s);
      if (!o->path.n) node_remove(D, i);
      commit(_("Delete anchor"));
      return;
    }
    if ((i = find_seg(p, 5 / g_z, &s, &k, &t)) >= 0 && D->s.v[i].sel) {
      Obj *o = obj_mut(D, i);
      o->live = LV_NONE;
      sub_insert(&o->path.s[s], k, t);
      commit(_("Add anchor"));
      return;
    }
    {
      Obj *o = new_shape(LV_NONE);
      sub_add(path_sub(&o->path, 0), q, q, q, 0);
      if (!o->st.p.kind && !o->fill.kind) paint_solid(&o->st.p, 0);
      put_shape(o);
      g_pen = M.id = o->id;
      M.k = 0;
      M.c = q;
      M.kind = M_PEN;
      touch();
    }
    break;
  }
  case T_ADD:
    if ((i = find_seg(p, tol, &s, &k, &t)) >= 0) {
      Obj *o = obj_mut(D, i);
      o->live = LV_NONE;
      sub_insert(&o->path.s[s], k, t);
      if (!D->s.v[i].sel) {
        sel_none(D);
        sel_node(D, i, 1);
      }
      commit(_("Add anchor"));
    }
    break;
  case T_DEL:
    if ((i = find_anchor(p, tol, &s, &k)) >= 0) {
      Obj *o = obj_mut(D, i);
      o->live = LV_NONE;
      sub_del(&o->path.s[s], k);
      if (o->path.s[s].n < 2) path_del_sub(&o->path, s);
      if (!o->path.n) node_remove(D, i);
      commit(_("Delete anchor"));
    }
    break;
  case T_CONV:
    if ((i = find_anchor(p, tol, &s, &k)) >= 0) {
      if (!D->s.v[i].sel) {
        sel_none(D);
        sel_node(D, i, 1);
        keep();
      }
      M.kind = M_CONV;
      M.id = D->s.v[i].o->id;
      M.s = s;
      M.k = k;
      M.c = D->s.v[i].o->path.s[s].a[k].p;
    }
    break;
  case T_TYPE:
    i = pick(p, 1);
    if (i >= 0 && D->s.v[i].o->kind == O_TEXT) {
      edit_begin(i, text_hit(&D->s.v[i].o->t, &D->s.v[i].o->path, p), 0);
      M.kind = M_TSEL;
      if (clicks == 2) edit_word();
      return;
    }
    if ((i = find_seg(p, 5 / g_z, &s, &k, &t)) >= 0 && !D->s.v[i].o->path.s[s].closed) {
      Obj *o = new_text(p, "");
      o->t.mode = TX_PATH;
      o->path = path_dup(&D->s.v[i].o->path);
      o->t.m = MAT_ID;
      doc_add(D, o);
      edit_begin(sel_first(D), 0, 1);
      return;
    }
    M.kind = M_TBOX;
    snap_build();
    break;
  case T_LINE:
  case T_RECT:
  case T_OVAL:
  case T_POLY:
  case T_STAR:
    sel_none(D);
    keep();
    snap_build();
    M.d0 = snap_pt(p, 1);
    M.kind = M_SHAPE;
    break;
  case T_PENCIL:
  case T_BLOB:
  case T_ERASE:
    g_ndab = 0;
    draw_dab(x, y);
    M.kind = M_DRAW;
    touch();
    break;
  case T_CUT:
    if ((i = find_seg(p, tol, &s, &k, &t)) >= 0) {
      sel_none(D);
      sel_node(D, i, 1);
      if (path_cut(D, i, s, k, t)) commit(_("Cut path"));
      else keep();
    }
    else toast(_("Click a path where it is to be cut"));
    break;
  case T_ROT:
  case T_SCALE:
    if (!sel_count(D)) {
      i = pick(p, 0);
      if (i >= 0) {
        sel_node(D, i, 1);
        keep();
        r = sel_bounds(D, 0);
      }
    }
    if (sel_count(D)) {
      M.kind = M_PIVOT;
      M.c = g_haspivot ? g_pivot : pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
    }
    break;
  case T_GRAD:
    if (!sel_count(D)) {
      i = pick(p, 0);
      if (i >= 0) {
        sel_node(D, i, 1);
        keep();
      }
    }
    if (paintable() >= 0) M.kind = M_GRAD;
    else toast(_("Select an object for the gradient"));
    break;
  case T_DROP:
    i = pick(p, 1);
    if (i >= 0 && D->s.v[i].o->kind != O_IMAGE && !sh) {
      Obj *o = D->s.v[i].o;
      g_fill = o->fill;
      g_stroke = o->st;
      if (sel_count(D) && !D->s.v[i].sel) {
        o->ref++;
        sel_leaves(D, style_one, o);
        obj_drop(o);
        commit(_("Eyedropper"));
      }
      else touch();
    }
    else {
      Surf f = surf_new(0, 0, 1, 1);
      f.px[0] = f.px[1] = f.px[2] = f.px[3] = 255;
      render(D, &f, (Mat) {
        8, 0, 0, 8, .5 - p.x * 8, .5 - p.y * 8
      }, 0);
      apply(S_COLOR, (uint32_t)f.px[0] << 16 | (uint32_t)f.px[1] << 8 | f.px[2], NULL, _("Eyedropper"));
      surf_free(&f);
    }
    break;
  case T_BUILD:
    if (!g_nface) {
      i = pick(p, 0);
      if (i >= 0) {
        sel_node(D, i, 1);
        keep();
        faces_load();
      }
    }
    else {
      M.kind = M_BUILD;
      for (i = 0; i < g_nface; i++) g_fpick[i] = (uint8_t)(path_inside(&g_face[i], p, 1) != 0);
      redraw();
    }
    break;
  case T_BOARD:
    snap_build();
    i = board_hit(x, y, &h);
    if (i >= 0) {
      g_board = i;
      M.r = D->s.b[i].r;
      M.h = h;
      M.k = 0;
    }
    else {
      M.k = 1;
      M.d0 = snap_pt(p, 1);
    }
    M.kind = M_BOARD;
    touch();
    break;
  }
}
static void move_row(double x, double y) {
  int e = luna_element_at_point(x, y), i = -1;
  const char *id;
  while (e >= 0) {
    id = luna_element_at(e)->id;
    if (!strncmp(id, "l-", 2)) {
      i = node_find(D, (unsigned)strtoul(id + 2, NULL, 10));
      break;
    }
    e = luna_element_parent(e);
  }
  if (i != g_drop) {
    g_drop = i;
    g_ui |= 1;
    redraw();
  }
}

static void drag(double x, double y) {
  Pt p, d;
  Obj *o;
  int i, sh = shift_on(), al = alt_on();
  double sx, sy;
  if (M.kind == M_NONE) return;
  if (hypot(x - M.x0, y - M.y0) > 3) M.moved = 1;
  M.x = x;
  M.y = y;
  p = to_doc(x, y);
  redraw();
  if (!M.moved && M.kind != M_DRAW && M.kind != M_SV && M.kind != M_HUE) return;
  d = sub(p, M.d0);
  *g_tip = 0;
  switch (M.kind) {
  case M_PAN:
    g_ox = M.ox - (x - M.x0) / g_z;
    g_oy = M.oy - (y - M.y0) / g_z;
    touch();
    break;
  case M_SV:
  case M_HUE:
    sv_set(x, y);
    break;
  case M_STOP:
    stop_drag(x);
    break;
  case M_ROW:
    move_row(x, y);
    break;
  case M_MOVE: {
    doc_revert(D);
    if (sh) d = con45(d);
    else d = snap_box(M.r, d);
    if (al && g_tool == T_SEL) {
      Clip c = sel_copy(D);
      clip_paste(D, &c, 0, 0, 0);
      clip_free(&c);
    }
    sel_xform(D, mat_move(d.x, d.y), 1);
    snprintf(g_tip, sizeof g_tip, _("Move %s, %s"), nf(d.x), nf(d.y));
    touch();
    break;
  }
  case M_SCALE: {
    Pt h = box_pt(M.r, M.h), a = box_pt(M.r, (M.h + 4) % 8), c = pt((M.r.x0 + M.r.x1) / 2, (M.r.y0 + M.r.y1) / 2);
    int one;
    doc_revert(D);
    if (al) a = c;
    p = snap_pt(add(h, d), 0);
    sx = fabs(h.x - a.x) > 1e-9 && M.h != 1 && M.h != 5 ? (p.x - a.x) / (h.x - a.x) : 1;
    sy = fabs(h.y - a.y) > 1e-9 && M.h != 3 && M.h != 7 ? (p.y - a.y) / (h.y - a.y) : 1;
    if (sh) {
      if (M.h & 1) {
        if (M.h == 1 || M.h == 5) sx = fabs(sy);
        else sy = fabs(sx);
      }
      else {
        double k = MAX(fabs(sx), fabs(sy));
        sx = sx < 0 ? -k : k;
        sy = sy < 0 ? -k : k;
      }
    }
    if (fabs(sx) < 1e-4) sx = 1e-4;
    if (fabs(sy) < 1e-4) sy = 1e-4;
    i = sel_first(D);
    one = sel_count(D) == 1 && D->s.v[i].o->kind == O_TEXT && D->s.v[i].o->t.mode == TX_AREA && sx > 0 && sy > 0;
    if (one) {
      o = obj_mut(D, i);
      if (fabs(o->t.m.b) < 1e-9 && fabs(o->t.m.c) < 1e-9) {
        Pt org = mat_pt(mat_scale(sx, sy, a), pt(o->t.m.e, o->t.m.f));
        o->t.w = MAX(o->t.w * sx, 4);
        o->t.h = MAX(o->t.h * sy, 4);
        o->t.m.e = org.x;
        o->t.m.f = org.y;
      }
      else one = 0;
    }
    if (!one) sel_xform(D, mat_scale(sx, sy, a), g_strokes);
    snprintf(g_tip, sizeof g_tip, "%s × %s  (%.0f%%, %.0f%%)", nf(fabs((M.r.x1 - M.r.x0) * sx)), nf(fabs((M.r.y1 - M.r.y0) * sy)), sx * 100, sy * 100);
    touch();
    break;
  }
  case M_ROT:
  case M_PIVOT: {
    doc_revert(D);
    if (M.kind == M_ROT || g_tool == T_ROT) {
      double a = (atan2(p.y - M.c.y, p.x - M.c.x) - atan2(M.d0.y - M.c.y, M.d0.x - M.c.x)) * 180 / PI;
      if (sh) a = round(a / 45) * 45;
      a = fmod(a + 540, 360) - 180;
      if (al && M.kind == M_PIVOT) {
        Clip c = sel_copy(D);
        clip_paste(D, &c, 0, 0, 0);
        clip_free(&c);
      }
      sel_xform(D, mat_rot(a, M.c), 1);
      snprintf(g_tip, sizeof g_tip, _("Rotate %.1f°"), a);
    }
    else {
      double ax = M.d0.x - M.c.x, ay = M.d0.y - M.c.y;
      sx = fabs(ax) * g_z > 6 ? (p.x - M.c.x) / ax : 1;
      sy = fabs(ay) * g_z > 6 ? (p.y - M.c.y) / ay : 1;
      if (sh) sx = sy = MAX(dist(p, M.c) / MAX(dist(M.d0, M.c), 1e-6), 1e-3);
      if (fabs(sx) < 1e-4) sx = 1e-4;
      if (fabs(sy) < 1e-4) sy = 1e-4;
      sel_xform(D, mat_scale(sx, sy, M.c), g_strokes);
      snprintf(g_tip, sizeof g_tip, _("Scale %.0f%%, %.0f%%"), sx * 100, sy * 100);
    }
    touch();
    break;
  }
  case M_SHAPE: {
    Pt a = M.d0, b = snap_pt(p, 1);
    doc_revert(D);
    if (g_tool == T_LINE) {
      if (sh) b = add(a, con45(sub(b, a)));
      if (al) a = sub(mul(a, 2), b);
      put_shape(shape_make(T_LINE, a, b, 0));
      snprintf(g_tip, sizeof g_tip, _("Length %s"), nf(dist(a, b)));
    }
    else if (g_tool == T_RECT || g_tool == T_OVAL) {
      Pt e = sub(b, a);
      if (sh) {
        double k = MAX(fabs(e.x), fabs(e.y));
        e = pt(e.x < 0 ? -k : k, e.y < 0 ? -k : k);
      }
      b = add(a, e);
      if (al) a = sub(a, e);
      if (fabs(b.x - a.x) < 1e-6 || fabs(b.y - a.y) < 1e-6) break;
      put_shape(shape_make(g_tool, a, b, 0));
      snprintf(g_tip, sizeof g_tip, "%s × %s", nf(fabs(b.x - a.x)), nf(fabs(b.y - a.y)));
    }
    else {
      double turn = sh ? 0 : atan2(b.y - a.y, b.x - a.x) * 180 / PI + 90;
      put_shape(shape_make(g_tool, a, b, turn));
      snprintf(g_tip, sizeof g_tip, _("Radius %s"), nf(dist(a, b)));
    }
    touch();
    break;
  }
  case M_PEN: {
    Anchor *a;
    i = node_find(D, M.id);
    if (i < 0) break;
    o = obj_mut(D, i);
    a = &o->path.s[M.s].a[M.k];
    d = sub(snap_pt(p, 1), a->p);
    if (sh) d = con45(d);
    if (!M.closing) a->o = add(a->p, d);
    if (!al || M.closing) {
      a->i = sub(a->p, d);
      a->smooth = 1;
      if (M.closing && o->path.s[M.s].n > 1 && dist(a->o, a->p) > 1e-9 && !al) a->o = add(a->p, mul(unit(d), dist(a->o, a->p)));
    }
    touch();
    break;
  }
  case M_ANCHOR: {
    Pt c = M.c;
    doc_revert(D);
    if (sh) d = con45(d);
    else d = sub(snap_pt(add(c, d), 0), c);
    anchors_xform(D, mat_move(d.x, d.y));
    snprintf(g_tip, sizeof g_tip, _("Move %s, %s"), nf(d.x), nf(d.y));
    touch();
    break;
  }
  case M_HANDLE: {
    Anchor *a;
    double l;
    doc_revert(D);
    i = node_find(D, M.id);
    if (i < 0) break;
    o = obj_mut(D, i);
    o->live = LV_NONE;
    a = &o->path.s[M.s].a[M.k];
    p = snap_pt(p, 0);
    if (sh) p = add(a->p, con45(sub(p, a->p)));
    if (M.side) a->o = p;
    else a->i = p;
    if (al) a->smooth = 0;
    else if (a->smooth) {
      Pt u = unit(sub(a->p, p));
      if (M.side) {
        l = dist(a->i, a->p);
        a->i = add(a->p, mul(u, l));
      }
      else {
        l = dist(a->o, a->p);
        a->o = add(a->p, mul(u, l));
      }
    }
    touch();
    break;
  }
  case M_SEG: {
    Sub *s;
    double t = M.t, w1 = 1 - t, w2 = t, k = 3 * (1 - t) * (1 - t) * t * w1 + 3 * (1 - t) * t * t * w2;
    Anchor *a, *b;
    doc_revert(D);
    i = node_find(D, M.id);
    if (i < 0) break;
    o = obj_mut(D, i);
    o->live = LV_NONE;
    s = &o->path.s[M.s];
    a = &s->a[M.k];
    b = &s->a[(M.k + 1) % s->n];
    a->o = add(a->o, mul(d, w1 / k));
    b->i = add(b->i, mul(d, w2 / k));
    if (a->smooth && dist(a->i, a->p) > 1e-9) a->i = add(a->p, mul(unit(sub(a->p, a->o)), dist(a->i, a->p)));
    if (b->smooth && dist(b->o, b->p) > 1e-9) b->o = add(b->p, mul(unit(sub(b->p, b->i)), dist(b->o, b->p)));
    touch();
    break;
  }
  case M_CONV: {
    Anchor *a;
    doc_revert(D);
    i = node_find(D, M.id);
    if (i < 0) break;
    o = obj_mut(D, i);
    o->live = LV_NONE;
    a = &o->path.s[M.s].a[M.k];
    a->o = p;
    a->i = sub(mul(a->p, 2), p);
    a->smooth = 1;
    touch();
    break;
  }
  case M_DRAW: {
    Pt q = to_scr(g_dab[g_ndab - 1].p);
    if (dist(q, pt(x, y)) > 1.5) draw_dab(x, y);
    break;
  }
  case M_GRAD: {
    Mat m;
    const Paint *q;
    double l;
    doc_revert(D);
    q = cur_paint(g_act);
    if (sh) d = con45(d);
    l = MAX(hypot(d.x, d.y), 1e-3);
    m = q->kind == PT_RADIAL ? (Mat) {
      l, 0, 0, l, M.d0.x, M.d0.y
} : (Mat) {
      d.x, d.y, -d.y, d.x, M.d0.x, M.d0.y
    };
    sel_leaves(D, grad_one, &m);
    touch();
    break;
  }
  case M_BOARD: {
    Rc r;
    doc_revert(D);
    if (M.k) {
      Pt b = snap_pt(p, 1);
      int n = D->s.nb;
      r = (Rc) {
        MIN(M.d0.x, b.x), MIN(M.d0.y, b.y), MAX(M.d0.x, b.x), MAX(M.d0.y, b.y)
      };
      if (r.x1 - r.x0 < 1 || r.y1 - r.y0 < 1) break;
      D->s.b = xrealloc(D->s.b, sizeof(Board) * (size_t)(n + 1));
      D->s.b[n].r = r;
      snprintf(D->s.b[n].name, sizeof D->s.b[n].name, _("Artboard %d"), n + 1);
      D->s.nb = n + 1;
      g_board = n;
    }
    else {
      r = M.r;
      if (M.h < 0) {
        d = snap_box(r, d);
        r.x0 += d.x;
        r.x1 += d.x;
        r.y0 += d.y;
        r.y1 += d.y;
        if (!al) for (i = 1; i < D->s.n; i++) if (D->s.v[i].d == 1) {
              Rc b = node_bounds(D, i, 0);
              if (rc_ok(b) && b.x0 >= M.r.x0 - .5 && b.x1 <= M.r.x1 + .5 && b.y0 >= M.r.y0 - .5 && b.y1 <= M.r.y1 + .5) node_xform(D, i, mat_move(d.x, d.y), 1);
            }
      }
      else {
        Pt q = snap_pt(add(box_pt(r, M.h), d), 1);
        int h = M.h;
        if (h == 0 || h == 6 || h == 7) r.x0 = MIN(q.x, r.x1 - 1);
        if (h == 2 || h == 3 || h == 4) r.x1 = MAX(q.x, r.x0 + 1);
        if (h <= 2) r.y0 = MIN(q.y, r.y1 - 1);
        if (h >= 4 && h <= 6) r.y1 = MAX(q.y, r.y0 + 1);
      }
      D->s.b[g_board].r = r;
    }
    snprintf(g_tip, sizeof g_tip, "%s × %s", nf(r.x1 - r.x0), nf(r.y1 - r.y0));
    touch();
    break;
  }
  case M_TSEL:
    i = edit_node();
    if (i >= 0) {
      g_car = text_hit(&D->s.v[i].o->t, &D->s.v[i].o->path, p);
      touch();
    }
    break;
  case M_BUILD:
    for (i = 0; i < g_nface; i++) if (path_inside(&g_face[i], p, 1)) g_fpick[i] = 1;
    break;
  case M_RADIUS: {
    doc_revert(D);
    i = node_find(D, M.id);
    if (i < 0) break;
    o = obj_mut(D, i);
    {
      Pt q = mat_pt(mat_inv(o->lm), p);
      double r = ((q.x + o->lp[0] / 2) + (q.y + o->lp[1] / 2)) / 2;
      o->lp[2] = CLAMP(r, 0, MIN(o->lp[0], o->lp[1]) / 2);
      g_round = 0;
      obj_live(o);
      snprintf(g_tip, sizeof g_tip, _("Rounding %s"), nf(o->lp[2]));
    }
    touch();
    break;
  }
  }
}
static Rc drag_rc(void) {
  Pt a = M.d0, b = to_doc(M.x, M.y);
  return (Rc) {
    MIN(a.x, b.x), MIN(a.y, b.y), MAX(a.x, b.x), MAX(a.y, b.y)
  };
}
static void release(double x, double y) {
  int kind = M.kind, i, n;
  Obj *o;
  Pt p = to_doc(x, y);
  M.x = x;
  M.y = y;
  snap_off();
  *g_tip = 0;
  switch (kind) {
  case M_MARQUEE:
    if (M.moved) {
      if (g_tool == T_DIRECT) anchors_box(drag_rc(), shift_on());
      else if (g_iso && node_find(D, g_iso) >= 0) {
        int g = node_find(D, g_iso), e = node_end(D, g);
        Rc r = drag_rc();
        for (i = g + 1; i < e; i = node_end(D, i)) if (rc_hit(node_bounds(D, i, 0), r) && node_shown(D, i) && !node_locked(D, i)) sel_node(D, i, 1);
      }
      else sel_rect(D, drag_rc(), shift_on());
      keep();
    }
    break;
  case M_MOVE:
    if (M.moved) commit(alt_on() && g_tool == T_SEL ? _("Duplicate") : _("Move"));
    break;
  case M_SCALE:
    if (M.moved) commit(_("Scale"));
    break;
  case M_ROT:
    if (M.moved) commit(_("Rotate"));
    break;
  case M_ANCHOR:
  case M_SEG:
  case M_HANDLE:
    if (M.moved) commit(_("Edit path"));
    break;
  case M_GRAD:
    if (M.moved) {
      g_stop = 0;
      commit(_("Gradient"));
    }
    break;
  case M_RADIUS:
    if (M.moved) commit(_("Rounded"));
    break;
  case M_SV:
  case M_HUE:
    if (sel_count(D)) commit(g_act ? _("Stroke colour") : _("Fill colour"));
    break;
  case M_STOP:
    if (M.moved && sel_count(D)) commit(_("Gradient"));
    break;
  case M_BOARD:
    if (M.moved) commit(_("Artboards"));
    break;
  case M_PIVOT:
    if (M.moved) commit(g_tool == T_ROT ? _("Rotate") : _("Scale"));
    else {
      g_haspivot = 1;
      g_pivot = p;
    }
    break;
  case M_SHAPE:
    if (M.moved && sel_count(D)) commit(tools[g_tool].name);
    else if (!M.moved) {
      g_shape_at = M.d0;
      dlg_show(DL_SHAPE);
    }
    break;
  case M_PEN:
    commit(_("Pen"));
    if (M.closing) g_pen = 0;
    break;
  case M_CONV:
    if (!M.moved && (i = node_find(D, M.id)) >= 0) {
      Anchor *a;
      o = obj_mut(D, i);
      o->live = LV_NONE;
      a = &o->path.s[M.s].a[M.k];
      a->i = a->o = a->p;
      a->smooth = 0;
    }
    commit(_("Convert anchor"));
    break;
  case M_ZOOM:
    if (M.moved) fit_rc(drag_rc(), 0);
    else set_zoom(g_z * (alt_on() ? 1 / 1.6 : 1.6), x, y);
    break;
  case M_TBOX: {
    if (M.moved) {
      Rc r = drag_rc();
      o = new_text(pt(r.x0, r.y0), "");
      o->t.mode = TX_AREA;
      o->t.w = MAX(r.x1 - r.x0, 8);
      o->t.h = MAX(r.y1 - r.y0, 8);
    }
    else o = new_text(M.d0, "");
    i = doc_add(D, o);
    edit_begin(i, 0, 1);
    break;
  }
  case M_DRAW: {
    if (g_tool == T_PENCIL) {
      if (g_ndab > 2) {
        Pt *v = xalloc(sizeof(Pt) * (size_t)g_ndab);
        int cl = dist(g_dab[0].p, g_dab[g_ndab - 1].p) * g_z < 9 && g_ndab > 12;
        for (i = 0; i < g_ndab; i++) v[i] = g_dab[i].p;
        o = new_shape(LV_NONE);
        if (!cl) o->fill.kind = PT_NONE;
        if (!o->st.p.kind) {
          paint_solid(&o->st.p, g_fill.kind == PT_SOLID && g_fill.c != 0xFFFFFF ? g_fill.c : 0);
          o->st.w = MAX(o->st.w, 1);
        }
        fit_curve(v, g_ndab - cl, cl, 2.2 / g_z, path_sub(&o->path, cl));
        free(v);
        put_shape(o);
        commit(_("Pencil"));
      }
    } else {
      Path a;
      if (g_ndab == 1) {
        a = (Path) {
          0
        };
        path_ellipse(&a, g_dab[0].p.x, g_dab[0].p.y, g_dab[0].w / 2, g_dab[0].w / 2);
      }
      else a = dab_area();
      if (g_tool == T_ERASE) {
        if (sel_erase(D, &a)) commit(_("Eraser"));
        path_free(&a);
      }
      else {
        i = sel_first(D);
        n = sel_count(D) == 1 && D->s.v[i].o->kind == O_PATH && !D->s.v[i].o->st.p.kind && D->s.v[i].o->fill.kind == PT_SOLID && !strcmp(D->s.v[i].o->name, _("Brush"));
        o = obj_new(D, O_PATH);
        o->fill = g_fill;
        if (!o->fill.kind || (o->fill.kind == PT_SOLID && o->fill.c == 0xFFFFFF)) paint_solid(&o->fill, 0);
        strcpy(o->name, _("Brush"));
        if (n && D->s.v[i].o->fill.c == o->fill.c) {
          Path u = path_bool(&D->s.v[i].o->path, D->s.v[i].o->evenodd, &a, 0, BO_UNITE);
          if (rc_hit(path_bounds(&a), path_bounds(&D->s.v[i].o->path))) {
            obj_path_set(obj_mut(D, i), u);
            path_free(&a);
            obj_drop(o);
            commit(_("Blob brush"));
            break;
          }
          path_free(&u);
        }
        o->path = a;
        put_shape(o);
        commit(_("Blob brush"));
      }
    }
    g_ndab = 0;
    break;
  }
  case M_BUILD: {
    Path u = {0};
    Obj **out;
    int m = 0, first = -1, del = alt_on();
    for (n = 0, i = 0; i < g_nface; i++) if (g_fpick[i]) {
        n++;
        if (first < 0) first = i;
      }
    if (!n) break;
    out = xalloc(sizeof *out * (size_t)(g_nface + 1));
    for (i = 0; i < g_nface; i++) {
      Path none = {0}, w;
      if (g_fpick[i]) {
        if (!u.n) u = path_dup(&g_face[i]);
        else {
          w = path_bool(&u, 1, &g_face[i], 1, BO_UNITE);
          path_free(&u);
          u = w;
        }
        if (i != first || del) continue;
      }
      (void)none;
      o = obj_new(D, O_PATH);
      o->fill = g_fstyle[i]->fill;
      o->st = g_fstyle[i]->st;
      o->op = g_fstyle[i]->op;
      if (!g_fpick[i]) o->path = path_dup(&g_face[i]);
      else first = m;
      out[m++] = o;
    }
    if (!del) out[first]->path = u;
    else path_free(&u);
    if (m) sel_replace(D, out, m, NULL);
    else {
      free(out);
      sel_delete(D);
      commit(_("Shape builder"));
      faces_load();
      break;
    }
    free(out);
    commit(_("Shape builder"));
    faces_load();
    break;
  }
  case M_ROW: {
    i = node_find(D, M.id);
    if (i < 0) break;
    if (M.moved && g_drop >= 0 && g_drop != i) {
      int to = g_drop, lay = D->s.v[to].o->kind == O_LAYER, me = D->s.v[i].o->kind == O_LAYER;
      if (to > i && to < node_end(D, i)) {
        g_drop = -1;
        touch();
        break;
      }
      if (me) node_move(D, i, node_end(D, to), 0);
      else node_move(D, i, node_end(D, to), lay ? 1 : D->s.v[to].d);
      g_drop = -1;
      commit(_("Stacking"));
    }
    else {
      char c[32];
      g_drop = -1;
      snprintf(c, sizeof c, "l-%u", M.id);
      if (!M.moved) post(c);
    }
    break;
  }
  }
  M.kind = M_NONE;
  touch();
}
static void cancel_drag(void) {
  if (M.kind && M.kind != M_PAN && M.kind != M_TSEL) doc_revert(D);
  if (M.kind == M_PEN) {
    if (node_find(D, g_pen) < 0) g_pen = 0;
  }
  g_ndab = 0;
  M.kind = M_NONE;
  snap_off();
  *g_tip = 0;
  if (g_fpick) memset(g_fpick, 0, (size_t)g_nface);
  touch();
}

static int g_scripted;                                        /* a scripted run takes no other input */
#define ONLY_SCRIPT() if (*g_shot && !g_scripted) return 1
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  ONLY_SCRIPT();
  (void)ud;
  g_mods = mods;
  if (action == LUNA_RELEASE) {
    if (M.kind == M_NONE) return 0;
    release(x, y);
    return 1;
  }
  if (action != LUNA_PRESS) return 0;
  if (button == LUNA_MOUSE_BUTTON_LEFT && panel_press(x, y)) {
    if (luna_focused_element() >= 0) luna_focus_element(-1);
    return 1;
  }
  if (over_ui(x, y)) return 0;
  if (g_menu_on) {
    menu_close();
    return 1;
  }
  if (luna_focused_element() >= 0) luna_focus_element(-1);
  if (button == LUNA_MOUSE_BUTTON_RIGHT) {
    Pt p = to_doc(x, y);
    int i;
    if (g_edit) edit_end();
    i = pick(p, 0);
    if (i >= 0 && !D->s.v[i].sel) {
      sel_none(D);
      sel_node(D, i, 1);
      keep();
    }
    context_menu((float)x, (float)y);
    return 1;
  }
  if (button == LUNA_MOUSE_BUTTON_MIDDLE) {
    memset(&M, 0, sizeof M);
    M.kind = M_PAN;
    M.x0 = x;
    M.y0 = y;
    M.ox = g_ox;
    M.oy = g_oy;
    return 1;
  }
  g_now = luna_platform_time();
  g_clicks = g_now - g_lastup < .4 && hypot(x - g_lx, y - g_ly) < 5 ? g_clicks + 1 : 1;
  g_lastup = g_now;
  g_lx = x;
  g_ly = y;
  press(x, y, g_clicks);
  return 1;
}
static double g_hx, g_hy;
static int on_move(double x, double y, void *ud) {
  ONLY_SCRIPT();
  (void)ud;
  g_hx = x;
  g_hy = y;
  if (M.kind == M_NONE) {
    if (g_pen || g_tool == T_BLOB || g_tool == T_ERASE || g_tool == T_BUILD) redraw();
    return 0;
  }
  drag(x, y);
  return 1;
}
static int on_scroll(double dx, double dy, void *ud) {
  double x, y;
  ONLY_SCRIPT();
  (void)ud;
  luna_get_pointer(&x, &y);
  if (over_ui(x, y)) return 0;
  menu_close();
  if (g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER | LUNA_MOD_ALT)) {
    set_zoom(g_z * pow(1.12, dy), x, y);
    return 1;
  }
  if (g_mods & LUNA_MOD_SHIFT && dx == 0) {
    dx = dy;
    dy = 0;
  }
  g_ox -= dx * 40 / g_z;
  g_oy -= dy * 40 / g_z;
  touch();
  return 1;
}
/* One finger or the pen uses the tool, two fingers move and zoom, a long press opens the menu. */
static struct {
  int on, n, dead;
  int64_t id, id2;
  double x, y, x2, y2, t, d, z, mx, my;
} T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  (void)ud;
  g_press = e->tool == LUNA_TOUCH_TOOL_STYLUS ? e->pressure : 1;
  if (down && !T.on) {
    if (panel_press(e->x, e->y) && M.kind != M_ROW) {
      T.on = 1;
      T.n = 1;
      T.id = e->id;
      T.dead = 1;
      T.t = g_now;
      T.x = e->x;
      T.y = e->y;
      return 1;
    }
    M.kind = M_NONE;
    if (over_ui(e->x, e->y)) return 0;
    if (g_menu_on) {
      menu_close();
      return 1;
    }
    T.on = 1;
    T.n = 1;
    T.id = e->id;
    T.x = e->x;
    T.y = e->y;
    T.t = luna_platform_time();
    T.dead = 0;
    on_button(LUNA_MOUSE_BUTTON_LEFT, LUNA_PRESS, 0, e->x, e->y, NULL);
    return 1;
  }
  if (!T.on) return 0;
  if (down) {
    if (T.n == 1) {
      cancel_drag();
      T.id2 = e->id;
      T.x2 = e->x;
      T.y2 = e->y;
      T.n = 2;
      T.z = g_z;
      T.d = hypot(T.x - T.x2, T.y - T.y2);
      T.mx = (T.x + T.x2) / 2;
      T.my = (T.y + T.y2) / 2;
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
    else return 1;
    if (up) {
      T.n = 0;
      T.on = 0;
      return 1;
    }
    {
      double mx = (T.x + T.x2) / 2, my = (T.y + T.y2) / 2;
      g_ox -= (mx - T.mx) / g_z;
      g_oy -= (my - T.my) / g_z;
      T.mx = mx;
      T.my = my;
      if (T.d > 20) set_zoom(T.z * hypot(T.x - T.x2, T.y - T.y2) / T.d, mx, my);
      touch();
    }
    return 1;
  }
  if (e->id != T.id) return 1;
  T.x = e->x;
  T.y = e->y;
  if (up) {
    T.on = 0;
    if (M.kind) release(e->x, e->y);
  }
  else if (M.kind) drag(e->x, e->y);
  return 1;
}

/* ── keys ──────────────────────────────────────────────────────────── */
static char g_in[24], g_inval[300], g_next[24];              /* the panel field being typed in */
static void run_in(const char *id, const char *v);
static void in_check(void) {
  int f = luna_focused_element();
  const char *id = f >= 0 ? luna_element_at(f)->id : "";
  if (*g_in && strcmp(id, g_in)) {
    char was[24], v[300];
    snprintf(was, sizeof was, "%s", g_in);
    snprintf(v, sizeof v, "%.299s", val(was));
    *g_in = 0;
    if (strcmp(v, g_inval)) run_in(was, v);
    g_ui |= 1;
  }
  if (!*g_in && !strncmp(id, "i-", 2)) {
    snprintf(g_in, sizeof g_in, "%.23s", id);
    snprintf(g_inval, sizeof g_inval, "%.299s", val(id));
  }
}
static int on_key(int key, int sc, int action, int mods, void *ud) {
  static const struct {
    int key, mods;
    const char *c;
  } cut[] = { {LUNA_KEY_N, 0, "c-new"}, {LUNA_KEY_O, 0, "c-open"}, {LUNA_KEY_O, 1, "c-outtext"}, {LUNA_KEY_P, 1, "c-place"}, {LUNA_KEY_S, 0, "c-save"}, {LUNA_KEY_S, 1, "c-saveas"}, {LUNA_KEY_E, 0, "c-export"}, {LUNA_KEY_Q, 0, "c-quit"}, {LUNA_KEY_W, 0, "c-quit"}, {LUNA_KEY_Z, 0, "c-undo"}, {LUNA_KEY_Z, 1, "c-redo"}, {LUNA_KEY_X, 0, "c-cut"}, {LUNA_KEY_C, 0, "c-copy"}, {LUNA_KEY_V, 0, "c-paste"}, {LUNA_KEY_F, 0, "c-pastef"}, {LUNA_KEY_D, 0, "c-dup"}, {LUNA_KEY_A, 0, "c-all"}, {LUNA_KEY_A, 1, "c-none"}, {LUNA_KEY_M, 1, "c-move"},
    {LUNA_KEY_RIGHT_BRACKET, 1, "c-front"}, {LUNA_KEY_RIGHT_BRACKET, 0, "c-forward"}, {LUNA_KEY_LEFT_BRACKET, 0, "c-backward"}, {LUNA_KEY_LEFT_BRACKET, 1, "c-back"}, {LUNA_KEY_G, 0, "c-group"}, {LUNA_KEY_G, 1, "c-ungroup"}, {LUNA_KEY_7, 0, "c-clip"}, {LUNA_KEY_8, 0, "c-compound"}, {LUNA_KEY_8, 1, "c-uncompound"}, {LUNA_KEY_2, 0, "c-lock"}, {LUNA_KEY_2, 2, "c-unlock"}, {LUNA_KEY_3, 0, "c-hide"}, {LUNA_KEY_3, 2, "c-showall"}, {LUNA_KEY_J, 0, "c-join"}, {LUNA_KEY_B, 2, "c-blend"}, {LUNA_KEY_Y, 0, "c-outline"}, {LUNA_KEY_EQUAL, 0, "c-zoomin"}, {LUNA_KEY_EQUAL, 1, "c-zoomin"}, {LUNA_KEY_MINUS, 0, "c-zoomout"}, {LUNA_KEY_0, 0, "c-fit"}, {LUNA_KEY_0, 2, "c-fitall"}, {LUNA_KEY_1, 0, "c-zoom100"}, {LUNA_KEY_APOSTROPHE, 0, "c-grid"}, {LUNA_KEY_APOSTROPHE, 1, "c-snapgrid"}, {LUNA_KEY_U, 0, "c-smart"}, {LUNA_KEY_H, 0, "c-edges"}, {LUNA_KEY_PERIOD, 1, "c-bigger"}, {LUNA_KEY_COMMA, 1, "c-smaller"}
  };
  static const struct {
    int key, sh, tool;
  } tk[] = { {LUNA_KEY_V, 0, T_SEL}, {LUNA_KEY_A, 0, T_DIRECT}, {LUNA_KEY_P, 0, T_PEN}, {LUNA_KEY_EQUAL, 1, T_ADD}, {LUNA_KEY_EQUAL, 0, T_ADD}, {LUNA_KEY_MINUS, 0, T_DEL}, {LUNA_KEY_C, 1, T_CONV}, {LUNA_KEY_T, 0, T_TYPE}, {LUNA_KEY_BACKSLASH, 0, T_LINE}, {LUNA_KEY_M, 0, T_RECT}, {LUNA_KEY_L, 0, T_OVAL}, {LUNA_KEY_N, 0, T_PENCIL}, {LUNA_KEY_B, 1, T_BLOB}, {LUNA_KEY_E, 1, T_ERASE}, {LUNA_KEY_C, 0, T_CUT}, {LUNA_KEY_R, 0, T_ROT}, {LUNA_KEY_S, 0, T_SCALE}, {LUNA_KEY_G, 0, T_GRAD}, {LUNA_KEY_I, 0, T_DROP}, {LUNA_KEY_M, 1, T_BUILD}, {LUNA_KEY_O, 1, T_BOARD}, {LUNA_KEY_H, 0, T_HAND}, {LUNA_KEY_Z, 0, T_ZOOM} };
  int cmd = mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL), sh = !!(mods & LUNA_MOD_SHIFT), alt = !!(mods & LUNA_MOD_ALT), foc = luna_focused_element() >= 0, i;
  ONLY_SCRIPT();
  (void)sc;
  (void)ud;
  if (key >= LUNA_KEY_LEFT_SHIFT && key <= LUNA_KEY_RIGHT_SUPER) {
    int bit = key == LUNA_KEY_LEFT_SHIFT || key == LUNA_KEY_LEFT_SHIFT + 4 ? LUNA_MOD_SHIFT : key == LUNA_KEY_LEFT_SHIFT + 1 || key == LUNA_KEY_LEFT_SHIFT + 5 ? LUNA_MOD_CONTROL : key == LUNA_KEY_LEFT_SHIFT + 2 || key == LUNA_KEY_LEFT_SHIFT + 6 ? LUNA_MOD_ALT : LUNA_MOD_SUPER;
    g_mods = action == LUNA_RELEASE ? mods & ~bit : mods | bit;
    if (M.kind) drag(M.x, M.y);
    return 0;
  }
  g_mods = mods;
  if (key == LUNA_KEY_SPACE && !g_edit && !foc && !g_dlg) {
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
    else if (g_dlg) dlg_close();
    else if (foc) luna_focus_element(-1);
    else if (g_edit) return edit_key(key, mods);
    else if (M.kind) cancel_drag();
    else if (g_pen) pen_end();
    else if (g_iso) {
      g_iso = 0;
      touch();
    }
    else {
      sel_none(D);
      keep();
      faces_load();
    }
    return 1;
  }
  if (g_dlg) {
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      post("d-ok");
      return 1;
    }
    return foc ? 0 : 1;
  }
  if (foc && *g_in) {
    if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
      luna_focus_element(-1);
      return 1;
    }
    if (key == LUNA_KEY_TAB) {
      int n = luna_element_count(), a = luna_focused_element(), k;
      for (k = 1; k < n; k++) {
        int e = ((a + (sh ? -k : k)) % n + n) % n;
        const char *id = luna_element_at(e)->id;
        if (!strncmp(id, "i-", 2) && luna_element_visible(e)) {
          snprintf(g_next, sizeof g_next, "%.23s", id);
          break;
        }
      }
      luna_focus_element(-1);
      return 1;
    }
    if ((key == LUNA_KEY_UP || key == LUNA_KEY_DOWN) && strcmp(g_in, "i-hex") && strcmp(g_in, "i-dash") && strcmp(g_in, "i-bname")) {
      char id[24], v[300];
      snprintf(id, sizeof id, "%s", g_in);
      snprintf(v, sizeof v, "%s", nf(measure(val(id), 0) + (key == LUNA_KEY_UP ? 1 : -1) * (sh ? 10 : 1)));
      luna_set_value(luna_focused_element(), v);
      snprintf(g_inval, sizeof g_inval, "%s", v);
      run_in(id, v);
      return 1;
    }
    return 0;
  }
  if (foc) return 0;
  if (g_edit && edit_key(key, mods)) return 1;
  if (cmd) {
    for (i = 0; i < COUNT(cut); i++) if (cut[i].key == key && cut[i].mods == (sh | alt << 1)) {
        post(cut[i].c);
        return 1;
      }
    return 1;
  }
  menu_close();
  if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
    if (g_pen) pen_end();
    else if (sel_count(D) && g_tool == T_SEL) dlg_show(DL_MOVE);
    return 1;
  }
  if (key == LUNA_KEY_TAB) {
    post("c-panel");
    return 1;
  }
  if (key == LUNA_KEY_BACKSPACE || key == LUNA_KEY_DELETE) {
    if (g_pen && (i = node_find(D, g_pen)) >= 0) {
      Obj *o = obj_mut(D, i);
      Sub *s = &o->path.s[o->path.n - 1];
      if (s->n > 1) {
        sub_del(s, s->n - 1);
        commit(_("Delete anchor"));
      }
      else {
        node_remove(D, i);
        g_pen = 0;
        commit(_("Pen"));
      }
    }
    else post(g_tool == T_BOARD ? "c-boarddel" : "c-del");
    return 1;
  }
  if (key >= LUNA_KEY_RIGHT && key <= LUNA_KEY_UP) {
    double by = sh ? 10 : 1, dx = key == LUNA_KEY_RIGHT ? by : key == LUNA_KEY_LEFT ? -by : 0, dy = key == LUNA_KEY_DOWN ? by : key == LUNA_KEY_UP ? -by : 0;
    double *n = g_tool == T_STAR ? &g_points : g_tool == T_POLY ? &g_sides : NULL;
    if (n && dy != 0 && !dx) {
      *n = CLAMP(*n - (dy > 0 ? 1 : -1), 3, 60);
      if (M.kind) {
        M.moved = 1;
        drag(M.x, M.y);
      }
      char t[40];
      snprintf(t, sizeof t, "%s %d", g_tool == T_STAR ? _("Points") : _("Side count"), (int)*n);
      toast(t);
      return 1;
    }
    if (sel_count(D)) {
      if (g_tool == T_DIRECT && anchors_sel(D)) anchors_xform(D, mat_move(dx, dy));
      else {
        if (alt) {
          Clip c = sel_copy(D);
          clip_paste(D, &c, 0, 0, 0);
          clip_free(&c);
        }
        sel_xform(D, mat_move(dx, dy), 1);
      }
      commit(_("Move"));
      faces_load();
    }
    return 1;
  }
  if (key == LUNA_KEY_LEFT_BRACKET || key == LUNA_KEY_RIGHT_BRACKET) {
    char t[40];
    g_brush = CLAMP(g_brush * (key == LUNA_KEY_LEFT_BRACKET ? 1 / 1.2 : 1.2), .5, 1000);
    snprintf(t, sizeof t, _("Thickness %s"), nf(g_brush));
    toast(t);
    touch();
    return 1;
  }
  if (key == LUNA_KEY_X) {
    post(sh ? "c-swap" : g_act ? "x-act-0" : "x-act-1");
    return 1;
  }
  if (key == LUNA_KEY_D && !sh) {
    post("c-default");
    return 1;
  }
  if (key == LUNA_KEY_SLASH) {
    post("x-kind-0");
    return 1;
  }
  for (i = 0; i < COUNT(tk); i++) if (tk[i].key == key && tk[i].sh == sh && !alt) {
      tool_set(tk[i].tool);
      return 1;
    }
  return 1;
}
static int on_char(unsigned int c, void *ud) {
  char t[8];
  ONLY_SCRIPT();
  (void)ud;
  if (g_dlg || luna_focused_element() >= 0) return 0;
  if (!g_edit || c < 32 || c == 127 || (c >= 0xF700 && c < 0xF900) || (c < 128 && ((g_mods & (LUNA_MOD_SUPER | (MAC ? LUNA_MOD_CONTROL : 0))) || ((g_mods & LUNA_MOD_CONTROL) && !(g_mods & LUNA_MOD_ALT))))) return 1;
  t[u8_put(t, c)] = 0;
  edit_type(t);
  return 1;
}

/* ── commands ──────────────────────────────────────────────────────── */
static void fx_toggle(int k) {
  int i, on = !fx_on(k);
  static const Fx def[FX_COUNT] = { { 1, 0x000000, .45f, 4, 4, 8 }, { 1, 0xFFC83D, .8f, 0, 0, 12 }, { 1, 0, 1, 0, 0, 6 } };
  if (!sel_count(D)) {
    toast(_("Select an object for the effect"));
    return;
  }
  for (i = sel_first(D); i >= 0; i = sel_next(D, i)) {
    Obj *o = obj_mut(D, i);
    if (on && o->fx[k].r <= 0 && !o->fx[k].dx) o->fx[k] = def[k];
    o->fx[k].on = on;
  }
  commit(on ? _("Add effect") : _("Remove effect"));
}
static void run_in(const char *id, const char *v) {
  double x = CLAMP(measure(v, 0), -1e6, 1e6);
  int i, k;
  char *e;
  Rc r = sel_bounds(D, 0);
  Pt o = { D->s.b[MIN(g_board, D->s.nb - 1)].r.x0, D->s.b[MIN(g_board, D->s.nb - 1)].r.y0 };
  Board *b = &D->s.b[MIN(g_board, D->s.nb - 1)];
  id += 2;
#define IS(s) (!strcmp(id, s))
  if (IS("x")) {
    sel_xform(D, mat_move(x + o.x - r.x0, 0), 1);
    commit(_("Move"));
  }
  else if (IS("y")) {
    sel_xform(D, mat_move(0, x + o.y - r.y0), 1);
    commit(_("Move"));
  }
  else if (IS("w") || IS("h")) {
    double was = *id == 'w' ? r.x1 - r.x0 : r.y1 - r.y0;
    if (x > 1e-3 && was > 1e-9) {
      double s = x / was;
      sel_xform(D, *id == 'w' ? mat_scale(s, shift_on() ? s : 1, pt(r.x0, r.y0)) : mat_scale(shift_on() ? s : 1, s, pt(r.x0, r.y0)), g_strokes);
      commit(_("Size"));
    }
  }
  else if (IS("rot")) {
    if (x != 0) {
      sel_xform(D, mat_rot(x, pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2)), 1);
      commit(_("Rotate"));
    }
  }
  else if (IS("lp0")) apply(S_LP0, CLAMP(floor(x + .5), 3, 200), NULL, _("Shapes"));
  else if (IS("lp1")) apply(S_LP1, MAX(x, .01), NULL, _("Shapes"));
  else if (IS("lp2")) apply(S_LP2, MAX(x, 0), NULL, _("Shapes"));
  else if (IS("lp3")) apply(S_LP3, MAX(x, 0), NULL, _("Shapes"));
  else if (IS("size")) {
    if (x > 0) apply(S_SIZE, CLAMP(x, .1, 5000), NULL, _("Text size"));
  }
  else if (IS("lead")) apply(S_LEAD, MAX(x, 0), NULL, _("Leading"));
  else if (IS("track")) apply(S_TRACK, CLAMP(x, -900, 5000), NULL, _("Tracking"));
  else if (IS("start")) {
    if ((i = first_kind(O_TEXT)) >= 0) {
      obj_mut(D, i)->t.start = CLAMP(x / 100, 0, 1);
      commit(_("Text position"));
    }
  }
  else if (IS("sw")) apply(S_WIDTH, CLAMP(x, 0, 10000), NULL, _("Weight"));
  else if (IS("dash")) {
    Stroke s;
    memset(&s, 0, sizeof s);
    while (s.ndash < 6) {
      double q = strtod(v, &e);
      if (e == v) break;
      s.dash[s.ndash++] = CLAMP(q, 0, 10000);
      v = e + strspn(e, " ,");
    }
    if (s.ndash & 1 && s.ndash < 4) {
      for (k = 0; k < s.ndash; k++) s.dash[s.ndash + k] = s.dash[k];
      s.ndash *= 2;
    }
    apply(S_DASH, 0, &s, _("Dashes"));
  }
  else if (IS("hex")) {
    uint32_t c;
    char t[40];
    snprintf(t, sizeof t, "%s%.30s", strspn(v, "0123456789abcdefABCDEF") == strlen(v) && (strlen(v) == 3 || strlen(v) == 6) ? "#" : "", v);
    if (parse_color(t, &c, NULL)) apply(S_COLOR, c, NULL, g_act ? _("Stroke colour") : _("Fill colour"));
    else toast(_("This is not a colour"));
  }
  else if (IS("stopa")) apply(S_STOPA, CLAMP(x / 100, 0, 1), NULL, _("Gradient"));
  else if (IS("op")) {
    for (i = sel_first(D); i >= 0; i = sel_next(D, i)) obj_mut(D, i)->op = CLAMP(x / 100, 0, 1);
    commit(_("Opacity"));
  }
  else if (!strncmp(id, "fx", 2)) {
    k = id[2] - '0';
    for (i = sel_first(D); i >= 0 && k >= 0 && k < FX_COUNT; i = sel_next(D, i)) {
      Fx *f = &obj_mut(D, i)->fx[k];
      uint32_t c;
      char t[40];
      if (id[4] == 'x') f->dx = (float)x;
      else if (id[4] == 'y') f->dy = (float)x;
      else if (id[4] == 'r') f->r = (float)CLAMP(x, 0, 500);
      else if (id[4] == 'o') f->op = (float)CLAMP(x / 100, 0, 1);
      else {
        snprintf(t, sizeof t, "#%.30s", v + (*v == '#'));
        if (parse_color(t, &c, NULL)) f->c = c;
      }
    }
    commit(_("Effects"));
  }
  else if (IS("bname")) {
    snprintf(b->name, sizeof b->name, "%.47s", v);
    commit(_("Artboards"));
  }
  else if (IS("bw")) {
    if (x >= 1) {
      b->r.x1 = b->r.x0 + MIN(x, 20000);
      commit(_("Artboards"));
    }
  }
  else if (IS("bh")) {
    if (x >= 1) {
      b->r.y1 = b->r.y0 + MIN(x, 20000);
      commit(_("Artboards"));
    }
  }
  else if (IS("grid")) {
    if (x > 0) {
      g_gridstep = CLAMP(x, .1, 10000);
      g_grid = 1;
    }
    touch();
  }
  else if (IS("brush")) {
    g_brush = CLAMP(x, .5, 1000);
    touch();
  }
#undef IS
}
static void need(int ok, const char *name, const char *why) {
  if (ok) commit(name);
  else {
    doc_revert(D);
    toast(why);
    touch();
  }
}
static void dlg_ok(void) {
  int k = g_dlg, a = g_seg[0];
  double x = num("d-a", -1e5, 1e5, 0), y = num("d-b", -1e5, 1e5, 0), u = num("d-c", -1e5, 1e5, 0), v = num("d-d", -1e5, 1e5, 100);
  char s[300];
  snprintf(s, sizeof s, "%.299s", val("d-a"));
  if (k == DL_FILES) {
#ifndef _WIN32
    char p[1400];
    struct stat st;
    if (!*s || strchr(s, '/')) {
      toast(_("Check the file name"));
      return;
    }
    snprintf(p, sizeof p, "%s/%s%s%s", g_dir, s, *path_ext(s) ? "" : ".", *path_ext(s) ? "" : g_fext);
    if (!stat(p, &st) && strcmp(p, D->path)) {
      static char last[1400];
      if (strcmp(last, p)) {
        strcpy(last, p);
        toast(_("A file with this name exists. Press again to replace it"));
        return;
      }
    }
    dlg_close();
    picked(p);
#endif
    return;
  }
  dlg_close();
  switch (k) {
  case DL_SAVE:
    if (save()) run(g_after);
    break;
  case DL_LOST:
    ask_file(FK_SAVE, "svg");
    break;
  case DL_NEW: {
    Doc *d = doc_new(CLAMP(x, 1, 20000), CLAMP(y, 1, 20000));
    d->ih = -1;
    doc_commit(d, _("New"));
    doc_saved(d);
    set_doc(d);
    break;
  }
  case DL_SETUP: {
    Rc *r = &D->s.b[MIN(g_board, D->s.nb - 1)].r;
    r->x1 = r->x0 + CLAMP(x, 1, 20000);
    r->y1 = r->y0 + CLAMP(y, 1, 20000);
    commit(_("Artboards"));
    g_fit = 1;
    break;
  }
  case DL_EXPORT: {
    static const char *const e[] = { "svg", "pdf", "png", "jpg" };
    g_ex.scale = CLAMP(x, .05, 20);
    g_ex.all = g_seg[1];
    g_ex.clear = g_seg[2];
    ask_file(FK_EXPORT, e[a]);
    break;
  }
  case DL_OFFSET:
    need(x != 0 && sel_offset(D, x, a), _("Offset"), _("There is no path to offset"));
    break;
  case DL_SIMPLIFY:
    need(sel_simplify(D, MAX(x, .001)), _("Simplify"), _("There is no path to simplify"));
    break;
  case DL_BLEND:
    need(sel_blend(D, CLAMP((int)x, 1, 200)), _("Blend"), _("Select two or more paths"));
    break;
  case DL_REPEAT:
    need(sel_repeat(D, a, CLAMP((int)x, 1, 100), CLAMP((int)y, 1, 100), u, v), _("Repeat"), _("Select an object to repeat"));
    break;
  case DL_TRACE: {
    int i = first_kind(O_IMAGE);
    need(i >= 0 && image_trace(D, i, CLAMP((int)x, 2, 64), CLAMP(y / 100, 0, 1)), _("Trace image"), _("There is no image to trace"));
    break;
  }
  case DL_MOVE: {
    Rc r = sel_bounds(D, 0);
    Pt c = { (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2 };
    if (a) {
      Clip q = sel_copy(D);
      clip_paste(D, &q, 0, 0, 0);
      clip_free(&q);
    }
    if (v <= 0) v = 100;
    sel_xform(D, mat_mul(mat_move(x, y), mat_mul(mat_rot(u, c), mat_scale(v / 100, v / 100, c))), g_strokes);
    commit(a ? _("Duplicate") : _("Move"));
    break;
  }
  case DL_SHAPE: {
    Pt p = g_shape_at;
    if (g_tool == T_LINE) put_shape(shape_make(T_LINE, p, pt(p.x + x * cos(y * PI / 180), p.y + x * sin(y * PI / 180)), 0));
    else if (x <= 0) break;
    else if (g_tool == T_RECT || g_tool == T_OVAL) {
      if (y <= 0) break;
      if (g_tool == T_RECT) g_round = MAX(u, 0);
      put_shape(shape_make(g_tool, p, pt(p.x + x, p.y + y), 0));
    }
    else {
      double *n = g_tool == T_STAR ? &g_points : &g_sides;
      *n = CLAMP(floor(y + .5), 3, 200);
      put_shape(shape_make(g_tool, p, pt(p.x, p.y - x), 0));
    }
    commit(tools[g_tool].name);
    break;
  }
  case DL_RENAME: {
    int i = sel_first(D);
    if (i < 0) i = layer_cur(D);
    snprintf(obj_mut(D, i)->name, 64, "%.63s", s);
    commit(_("Rename"));
    break;
  }
  }
}
static void flat_one(Doc *d, int i, void *ud) {
  (void)ud;
  if (d->s.v[i].o->live) obj_mut(d, i)->live = LV_NONE;
}
static int same_paint(const Paint *a, const Paint *b) {
  return a->kind == b->kind && (a->kind != PT_SOLID || a->c == b->c);
}
static void run(const char *c0) {
  char c[1100];
  int i, j, k, n;
  snprintf(c, sizeof c, "%s", c0);
#define IS(s) (!strcmp(c, s))
#define PRE(s) (!strncmp(c, s, strlen(s)))
  if (PRE("m-")) {
    i = atoi(c + 2);
    if (i < g_nmenu) {
      char t[64];
      snprintf(t, sizeof t, "%s", g_menu[i].cmd);
      if (strncmp(t, "p-", 2)) menu_close();
      else {
        *g_from = 0;
      }
      run(t);
    }
    return;
  }
  if (PRE("p-")) {
    if (IS("p-burger") || !PRE("p-x")) menu_for(c);
    return;
  }
  if (PRE("s-")) {
    int g = c[2] - '0';
    k = atoi(c + 4);
    if (g < 0 || g > 3) return;
    g_seg[g] = k;
    for (i = 0; i < 8; i++) {
      char id[16];
      snprintf(id, sizeof id, "s-%d-%d", g, i);
      j = by_id(id);
      if (j >= 0) {
        if (i == k) luna_add_class(j, "on");
        else luna_remove_class(j, "on");
      }
    }
    if (g_dlg == DL_NEW && !g) {
      static const double w[][2] = { {1280, 800}, {595.28, 841.89}, {841.89, 595.28}, {257.95, 155.91}, {1000, 1000} };
      luna_set_value(by_id("d-a"), nf(w[k][0]));
      luna_set_value(by_id("d-b"), nf(w[k][1]));
    }
    redraw();
    return;
  }
  if (IS("d-ok")) {
    if (g_dlg == DL_INFO) dlg_close();
    else dlg_ok();
    return;
  }
  if (IS("d-no")) {
    dlg_close();
    return;
  }
  if (IS("d-mid")) {
    k = g_dlg;
    dlg_close();
    if (k == DL_SAVE) {
      doc_saved(D);
      run(g_after);
    }
    else if (k == DL_LOST) save_to(D->path);
    else if (k == DL_SETUP) {
      Rc r = RC_EMPTY;
      for (i = 1; i < D->s.n; i++) if (D->s.v[i].d == 1 && node_shown(D, i)) rc_add(&r, node_bounds(D, i, 1));
      if (rc_ok(r)) {
        D->s.b[MIN(g_board, D->s.nb - 1)].r = r;
        g_fit = 1;
        commit(_("Artboards"));
      }
    }
    return;
  }
#ifndef _WIN32
  if (IS("f-up")) {
    char *q = strrchr(g_dir, '/'), t[300];
    if (q) {
      if (q == g_dir) q[1] = 0;
      else *q = 0;
    }
    snprintf(t, sizeof t, "%.299s", val("d-a"));
    files_dialog(t);
    return;
  }
  if (PRE("f-")) {
    i = atoi(c + 2);
    if (i < g_nfiles) {
      n = (int)strlen(g_files[i]);
      if (g_files[i][n - 1] == '/') {
        char t[300];
        snprintf(t, sizeof t, "%.299s", val("d-a"));
        g_files[i][n - 1] = 0;
        if (strlen(g_dir) + (size_t)n + 2 < sizeof g_dir) {
          if (strcmp(g_dir, "/")) strcat(g_dir, "/");
          strcat(g_dir, g_files[i]);
        }
        files_dialog(t);
      }
      else if (g_fk >= FK_SAVE) luna_set_value(by_id("d-a"), g_files[i]);
      else {
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", g_dir, g_files[i]);
        dlg_close();
        picked(p);
      }
    }
    return;
  }
#endif
  /* what leaves a text open */
  if (PRE("x-font-")) {
    i = atoi(c + 7);
    apply(S_FONT, 0, font_list[i], _("Font"));
    return;
  }
  if (IS("x-bold") || IS("x-italic")) {
    i = first_kind(O_TEXT);
    {
      const IlText *t = i >= 0 ? &D->s.v[i].o->t : &g_type;
      if (c[2] == 'b') apply(S_BOLD, !t->bold, NULL, _("Bold"));
      else apply(S_ITALIC, !t->italic, NULL, _("Italic"));
    }
    return;
  }
  if (PRE("x-tal-")) {
    apply(S_TALIGN, atoi(c + 6), NULL, _("Text alignment"));
    return;
  }
  if (IS("c-vert")) {
    i = first_kind(O_TEXT);
    apply(S_VERT, !(i >= 0 ? D->s.v[i].o->t.vert : g_type.vert), NULL, _("Vertical text"));
    return;
  }
  if (PRE("w-")) {
    uint32_t q = (uint32_t)strtoul(c + 2, NULL, 16);
    apply(S_COLOR, q, NULL, g_act ? _("Stroke colour") : _("Fill colour"));
    return;
  }
  if (PRE("t-") || PRE("x-tab-") || PRE("x-act-") || IS("c-panel")) {
    if (PRE("t-")) {
      tool_set(atoi(c + 2));
      return;
    }
    if (PRE("x-tab-")) {
      g_tab = atoi(c + 6);
      if (!g_panel) g_panel = 1;
    }
    else if (PRE("x-act-")) {
      g_act = atoi(c + 6);
      g_stop = 0;
    }
    else g_panel = !g_panel;
    for (i = 0; i < 3; i++) {
      char id[16];
      snprintf(id, sizeof id, "x-tab-%d", i);
      j = by_id(id);
      if (j >= 0) {
        if (i == g_tab) luna_add_class(j, "on");
        else luna_remove_class(j, "on");
      }
    }
    show(E_PANEL, g_panel);
    touch();
    return;
  }
  if (g_edit && !PRE("c-zoom") && !PRE("x-zoom") && !PRE("c-fit") && !PRE("x-kind")) edit_end();
  if (PRE("open:")) {
    if (is_image(c + 5) && D->s.n > 1) {
      insert_file(c + 5);
      return;
    }
    if (guard(c)) open_file(c + 5);
  }
  else if (PRE("image:")) insert_file(c + 6);
  else if (PRE("saveas:")) save_to(c + 7);
  else if (PRE("export:")) export_to(c + 7);
  else if (IS("c-new")) {
    if (guard(c)) dlg_show(DL_NEW);
  }
  else if (IS("c-open")) {
    if (guard(c)) ask_file(FK_OPEN, "");
  }
  else if (IS("c-place")) ask_file(FK_IMAGE, "");
  else if (IS("c-save")) save();
  else if (IS("c-saveas")) ask_file(FK_SAVE, "svg");
  else if (IS("c-export")) dlg_show(DL_EXPORT);
  else if (IS("c-setup")) dlg_show(DL_SETUP);
  else if (IS("c-quit")) {
    if (guard(c)) {
      g_quit = 1;
      luna_platform_request_close();
    }
  }
  else if (IS("c-undo") || IS("c-redo")) {
    if (IS("c-undo") ? !doc_undo(D) : !doc_redo(D)) toast(IS("c-undo") ? _("There is nothing more to undo") : _("There is nothing to redo"));
    if (g_pen && node_find(D, g_pen) < 0) g_pen = 0;
    g_board = MIN(g_board, D->s.nb - 1);
    faces_load();
    touch();
  }
  else if (IS("c-copy")) copy();
  else if (IS("c-cut")) {
    copy();
    if (sel_count(D)) {
      sel_delete(D);
      commit(_("Cut"));
    }
  }
  else if (IS("c-paste")) paste(0);
  else if (IS("c-pastef")) paste(1);
  else if (IS("c-dup")) {
    if (sel_count(D)) {
      Clip q = sel_copy(D);
      clip_paste(D, &q, 12, 12, 0);
      clip_free(&q);
      commit(_("Duplicate"));
    }
  }
  else if (IS("c-del")) {
    if (g_tool == T_DIRECT && anchors_sel(D)) {
      anchors_delete(D);
      commit(_("Delete anchor"));
    }
    else if (sel_count(D)) {
      sel_delete(D);
      commit(_("Delete"));
    }
  }
  else if (IS("c-front") || IS("c-forward") || IS("c-backward") || IS("c-back")) {
    if (sel_count(D)) {
      sel_order(D, IS("c-front") ? OR_FRONT : IS("c-forward") ? OR_FORWARD : IS("c-backward") ? OR_BACKWARD : OR_BACK);
      commit(_("Stacking"));
    }
  }
  else if (IS("c-group")) need(sel_count(D) && sel_group(D, 0) >= 0, _("Group objects"), _("Select objects to group"));
  else if (IS("c-ungroup")) need(sel_ungroup(D), _("Ungroup"), _("Select a group"));
  else if (IS("c-clip")) {
    n = sel_count(D);
    need(n > 1 && sel_group(D, 1) >= 0, _("Clipping mask"), _("Put the clipping shape on top and select two or more objects"));
  }
  else if (IS("c-compound")) need(sel_compound(D), _("Compound path"), _("Select two or more paths"));
  else if (IS("c-uncompound")) need(sel_uncompound(D), _("Release compound path"), _("Select a compound path"));
  else if (IS("c-join")) need(sel_join(D), _("Join ends"), _("Select open paths"));
  else if (IS("c-lock") || IS("c-hide")) {
    for (i = sel_first(D), n = 0; i >= 0; i = sel_next(D, i)) {
      if (IS("c-lock")) D->s.v[i].lock = 1;
      else D->s.v[i].hide = 1;
      n++;
    }
    if (n) {
      sel_none(D);
      commit(IS("c-lock") ? _("Lock") : _("Hide"));
    }
  }
  else if (IS("c-unlock") || IS("c-showall")) {
    for (i = 0; i < D->s.n; i++) if (IS("c-unlock")) D->s.v[i].lock = 0;
      else D->s.v[i].hide = 0;
    commit(IS("c-unlock") ? _("Unlock") : _("Show all objects"));
  }
  else if (IS("c-outstroke")) need(sel_outline_stroke(D), _("Outline the stroke"), _("Select a path with a stroke"));
  else if (IS("c-outtext")) need(sel_outline_text(D), _("Outline text"), _("Select text"));
  else if (IS("c-reverse")) {
    sel_reverse(D);
    commit(_("Reverse the direction"));
  }
  else if (IS("c-flat")) {
    sel_leaves(D, flat_one, NULL);
    commit(_("Convert to path"));
  }
  else if (IS("c-offset")) dlg_show(DL_OFFSET);
  else if (IS("c-simplify")) dlg_show(DL_SIMPLIFY);
  else if (IS("c-blend")) dlg_show(DL_BLEND);
  else if (IS("c-repeat")) dlg_show(DL_REPEAT);
  else if (IS("c-trace")) {
    if (first_kind(O_IMAGE) >= 0) dlg_show(DL_TRACE);
    else toast(_("Select a picture"));
  }
  else if (IS("c-move")) {
    if (sel_count(D)) dlg_show(DL_MOVE);
  }
  else if (IS("c-rename")) dlg_show(DL_RENAME);
  else if (IS("c-onpath")) {
    i = first_kind(O_TEXT);
    j = first_kind(O_PATH);
    if (i < 0 || j < 0) toast(_("Select one text and one path"));
    else {
      Obj *o = obj_mut(D, i);
      path_free(&o->path);
      o->path = path_dup(&D->s.v[j].o->path);
      o->t.mode = TX_PATH;
      o->t.vert = 0;
      o->t.m = MAT_ID;
      node_remove(D, j);
      commit(_("Text on a path"));
    }
  }
  else if (IS("c-area")) {
    i = first_kind(O_TEXT);
    if (i >= 0) {
      Obj *o = obj_mut(D, i);
      if (o->t.mode == TX_AREA) {
        o->t.mode = TX_POINT;
        o->t.m = mat_mul(o->t.m, mat_move(0, o->t.size));
      }
      else if (o->t.mode == TX_POINT) {
        o->t.mode = TX_AREA;
        o->t.w = o->t.size * 12;
        o->t.h = o->t.size * 5;
        o->t.m = mat_mul(o->t.m, mat_move(0, -o->t.size));
      }
      commit(_("Text frame"));
    }
  }
  else if (IS("c-bigger") || IS("c-smaller")) {
    i = first_kind(O_TEXT);
    if (i >= 0) apply(S_SIZE, CLAMP(D->s.v[i].o->t.size + (IS("c-bigger") ? 2 : -2), 1, 5000), NULL, _("Text size"));
  }
  else if (IS("c-all")) {
    if (g_iso && (k = node_find(D, g_iso)) >= 0) {
      sel_none(D);
      for (i = k + 1; i < node_end(D, k); i = node_end(D, i)) sel_node(D, i, 1);
    }
    else sel_all(D);
    keep();
    faces_load();
  }
  else if (IS("c-none")) {
    sel_none(D);
    keep();
    faces_load();
  }
  else if (IS("c-inverse")) {
    for (i = 1; i < D->s.n; i++) if (D->s.v[i].d == 1 && node_shown(D, i) && !node_locked(D, i)) {
        for (n = 0, j = i; j < node_end(D, i); j++) n |= D->s.v[j].sel;
        for (j = i; j < node_end(D, i); j++) D->s.v[j].sel = 0;
        D->s.v[i].sel = (uint8_t)!n;
      }
    keep();
  }
  else if (PRE("c-same")) {
    int lf = paintable();
    if (lf < 0) lf = first_leaf();
    if (lf >= 0) {
      Obj *q = D->s.v[lf].o;
      q->ref++;
      sel_none(D);
      for (i = 1; i < D->s.n; i++) {
        const Obj *o = D->s.v[i].o;
        if (o->kind <= O_GROUP || !node_shown(D, i) || node_locked(D, i)) continue;
        if (IS("c-samefill") ? o->kind != O_IMAGE && same_paint(&o->fill, &q->fill) : IS("c-samestroke") ? o->kind != O_IMAGE && same_paint(&o->st.p, &q->st.p) && fabs(o->st.w - q->st.w) < 1e-6 : o->kind == q->kind && o->live == q->live) sel_node(D, i, 1);
      }
      obj_drop(q);
      keep();
    }
  }
  else if (IS("c-shadow")) fx_toggle(FX_SHADOW);
  else if (IS("c-glow")) fx_toggle(FX_GLOW);
  else if (IS("c-blur")) fx_toggle(FX_BLUR);
  else if (IS("c-nofx")) {
    for (i = sel_first(D); i >= 0; i = sel_next(D, i)) {
      Obj *o = obj_mut(D, i);
      for (k = 0; k < FX_COUNT; k++) o->fx[k].on = 0;
    }
    commit(_("Remove effect"));
  }
  else if (PRE("x-mode-")) {
    for (i = sel_first(D); i >= 0; i = sel_next(D, i)) obj_mut(D, i)->mode = CLAMP(atoi(c + 7), 0, BM_COUNT - 1);
    commit(_("Blend mode"));
  }
  else if (PRE("c-al-")) {
    if (sel_count(D)) {
      sel_align(D, atoi(c + 5), sel_count(D) == 1);
      commit(_("Align"));
    }
  }
  else if (PRE("c-pf-")) {
    need(sel_pathfinder(D, atoi(c + 5)), _("Pathfinder"), _("Select two or more paths with a fill"));
  }
  else if (IS("c-fliph") || IS("c-flipv")) {
    Rc r = sel_bounds(D, 0);
    sel_xform(D, mat_scale(IS("c-fliph") ? -1 : 1, IS("c-flipv") ? -1 : 1, pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2)), 1);
    commit(_("Mirror it"));
  }
  else if (PRE("x-kind-")) {
    Paint p = *cur_paint(g_act);
    k = atoi(c + 7);
    if (k == p.kind) return;
    if (k == PT_NONE) p.kind = PT_NONE;
    else if (k == PT_SOLID) paint_solid(&p, p.kind ? paint_color(&p) : 0xD9D9D9);
    else {
      if (!p.kind) paint_solid(&p, 0x2F8CFF);
      paint_grad(&p, k, (Rc) {
        0, 0, 100, 100
      });
    }
    g_stop = 0;
    apply(S_PAINT, 0, &p, g_act ? _("Stroke") : _("Fill"));
  }
  else if (IS("c-stopadd") || IS("c-stopdel") || IS("c-gradrev")) {
    Paint p = *cur_paint(g_act);
    k = CLAMP(g_stop, 0, MAX(p.n - 1, 0));
    if (p.kind < PT_LINEAR) return;
    if (IS("c-stopadd") && p.n < STOPS) {
      Stop a, b;
      if (k == p.n - 1) k--;
      a = p.s[k];
      b = p.s[k + 1];
      memmove(p.s + k + 2, p.s + k + 1, sizeof(Stop) * (size_t)(p.n - k - 1));
      p.s[k + 1].t = (a.t + b.t) / 2;
      p.s[k + 1].a = (a.a + b.a) / 2;
      p.s[k + 1].c = ((a.c >> 1) & 0x7F7F7F) + ((b.c >> 1) & 0x7F7F7F);
      p.n++;
      g_stop = k + 1;
    }
    else if (IS("c-stopdel") && p.n > 2) {
      memmove(p.s + k, p.s + k + 1, sizeof(Stop) * (size_t)(p.n - k - 1));
      p.n--;
      g_stop = MIN(k, p.n - 1);
    }
    else if (IS("c-gradrev")) {
      Paint q = p;
      for (i = 0; i < p.n; i++) {
        p.s[i] = q.s[p.n - 1 - i];
        p.s[i].t = 1 - p.s[i].t;
      }
    }
    apply(S_PAINT, 1, &p, _("Gradient"));
  }
  else if (IS("c-swap")) {
    Paint f = *cur_paint(0), s = *cur_paint(1);
    int was = g_act;
    g_act = 0;
    apply(S_PAINT, 1, &s, NULL);
    g_act = 1;
    apply(S_PAINT, 1, &f, _("Swap fill and stroke"));
    g_act = was;
  }
  else if (IS("c-default")) {
    Paint p;
    int was = g_act;
    memset(&p, 0, sizeof p);
    paint_solid(&p, 0xFFFFFF);
    g_act = 0;
    apply(S_PAINT, 0, &p, NULL);
    paint_solid(&p, 0);
    g_act = 1;
    apply(S_PAINT, 0, &p, NULL);
    apply(S_WIDTH, 1, NULL, _("Default settings"));
    g_act = was;
  }
  else if (PRE("x-cap-")) apply(S_CAP, atoi(c + 6), NULL, _("Line ends"));
  else if (PRE("x-join-")) apply(S_JOIN, atoi(c + 7), NULL, _("Line joins"));
  else if (PRE("x-stal-")) apply(S_ALIGN, atoi(c + 7), NULL, _("Stroke position"));
  else if (PRE("x-a0-")) apply(S_A0, atoi(c + 5), NULL, _("Arrow"));
  else if (PRE("x-a1-")) apply(S_A1, atoi(c + 5), NULL, _("Arrow"));
  else if (IS("c-zoomin")) set_zoom(g_z * 1.25, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-zoomout")) set_zoom(g_z / 1.25, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-zoom100")) set_zoom(1, g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (PRE("x-zoom-")) set_zoom(atoi(c + 7) / 100., g_view.x + g_view.w / 2, g_view.y + g_view.h / 2);
  else if (IS("c-fit")) fit_rc(D->s.b[MIN(g_board, D->s.nb - 1)].r, 36);
  else if (IS("c-fitsel")) fit_rc(sel_bounds(D, 1), 80);
  else if (IS("c-fitall")) {
    Rc r = RC_EMPTY;
    for (i = 0; i < D->s.nb; i++) rc_add(&r, D->s.b[i].r);
    for (i = 1; i < D->s.n; i++) if (D->s.v[i].d == 1 && node_shown(D, i)) rc_add(&r, node_bounds(D, i, 1));
    fit_rc(r, 36);
  }
  else if (IS("c-outline")) {
    g_outline = !g_outline;
    touch();
  }
  else if (IS("c-grid")) {
    g_grid = !g_grid;
    touch();
  }
  else if (IS("c-snapgrid")) {
    g_snapgrid = !g_snapgrid;
    toast(g_snapgrid ? _("Snapping to the grid") : _("No longer snapping to the grid"));
  }
  else if (IS("c-smart")) {
    g_smart = !g_smart;
    toast(g_smart ? _("Smart guides on") : _("Smart guides off"));
  }
  else if (IS("c-edges")) {
    g_edges = !g_edges;
    touch();
  }
  else if (IS("c-strokes")) {
    g_strokes = !g_strokes;
    toast(g_strokes ? _("Stroke widths are scaled as well") : _("Stroke widths are kept when scaling"));
  }
  else if (IS("c-shift")) {
    g_vmods ^= LUNA_MOD_SHIFT;
    touch();
  }
  else if (IS("c-alt")) {
    g_vmods ^= LUNA_MOD_ALT;
    touch();
  }
  else if (PRE("x-board-")) {
    g_board = CLAMP(atoi(c + 8), 0, D->s.nb - 1);
    fit_rc(D->s.b[g_board].r, 36);
  }
  else if (IS("c-boardadd")) {
    Rc r = D->s.b[g_board].r, a = RC_EMPTY;
    for (i = 0; i < D->s.nb; i++) rc_add(&a, D->s.b[i].r);
    n = D->s.nb;
    D->s.b = xrealloc(D->s.b, sizeof(Board) * (size_t)(n + 1));
    D->s.b[n].r = (Rc) {
      a.x1 + 40, r.y0, a.x1 + 40 + r.x1 - r.x0, r.y1
    };
    snprintf(D->s.b[n].name, sizeof D->s.b[n].name, _("Artboard %d"), n + 1);
    D->s.nb++;
    g_board = n;
    commit(_("Add artboard"));
    fit_rc(D->s.b[n].r, 36);
  }
  else if (IS("c-boarddel")) {
    if (D->s.nb > 1) {
      memmove(D->s.b + g_board, D->s.b + g_board + 1, sizeof(Board) * (size_t)(D->s.nb - g_board - 1));
      D->s.nb--;
      g_board = MIN(g_board, D->s.nb - 1);
      commit(_("Delete artboard"));
    }
    else toast(_("The last artboard cannot be deleted"));
  }
  else if (IS("c-layeradd")) {
    layer_add(D, NULL);
    commit(_("Add layer"));
  }
  else if (IS("c-layerdel")) {
    for (n = 0, i = 0; i < D->s.n; i++) n += D->s.v[i].o->kind == O_LAYER;
    if (n < 2) toast(_("The last layer cannot be deleted"));
    else {
      node_remove(D, layer_cur(D));
      layer_cur(D);
      commit(_("Delete layer"));
    }
  }
  else if (PRE("l-") || PRE("v-") || PRE("k-") || PRE("o-")) {
    i = node_find(D, (unsigned)strtoul(c + 2, NULL, 10));
    if (i < 0) return;
    if (*c == 'o') {
      D->s.v[i].open = !D->s.v[i].open;
      keep();
    }
    else if (*c == 'v') {
      D->s.v[i].hide = !D->s.v[i].hide;
      commit(D->s.v[i].hide ? _("Hide") : _("View"));
    }
    else if (*c == 'k') {
      D->s.v[i].lock = !D->s.v[i].lock;
      if (D->s.v[i].lock) for (j = i; j < node_end(D, i); j++) D->s.v[j].sel = 0;
      commit(D->s.v[i].lock ? _("Lock") : _("Unlock"));
    }
    else {
      if (D->s.v[i].o->kind == O_LAYER) {
        D->s.layer = D->s.v[i].o->id;
        if (!shift_on()) sel_none(D);
      }
      else {
        for (j = i; D->s.v[j].d; j = node_up(D, j)) {} D->s.layer = D->s.v[j].o->id;
        k = D->s.v[i].sel;
        if (!(g_mods & (LUNA_MOD_SHIFT | LUNA_MOD_SUPER | LUNA_MOD_CONTROL))) sel_none(D), k = 0;
        if (!node_locked(D, i) && node_shown(D, i)) sel_node(D, i, !k);
      }
      keep();
      faces_load();
    }
  }
  else if (PRE("y-")) {
    doc_go(D, atoi(c + 2));
    g_pen = 0;
    g_board = MIN(g_board, D->s.nb - 1);
    touch();
  }
#undef IS
#undef PRE
}

/* ── over the canvas ───────────────────────────────────────────────── */
static void draw_poly(const Path *p, uint32_t c, double w, float a) {
  Poly f = {0};
  int i, k, s = 0;
  path_flatten(p, scr_mat(), .3, &f);
  for (i = 0; i < f.ns; s = f.end[i++]) for (k = s; k < f.end[i] - !f.closed[i]; k++) ln(f.p[k], f.p[k + 1 < f.end[i] ? k + 1 : s], w, c, a);
  poly_free(&f);
}
static void draw_node(int i) {                               /* the outline of what is selected */
  Obj *o = D->s.v[i].o;
  int s, k, z;
  if (o->kind == O_PATH) {
    draw_poly(&o->path, SELCOL, 1.2, 1);
    if (g_tool != T_DIRECT && g_tool != T_PEN && g_tool != T_ADD && g_tool != T_DEL && g_tool != T_CONV) return;
    for (s = 0; s < o->path.n; s++) for (k = 0; k < o->path.s[s].n; k++) {
        const Anchor *a = &o->path.s[s].a[k];
        Pt p = to_scr(a->p);
        if (!inside((Box) {
        g_view.x - 200, g_view.y - 200, g_view.w + 400, g_view.h + 400
      }, p.x, p.y)) continue;
        for (z = 0; z < 2; z++) {
          Pt h = z ? a->o : a->i;
          if (dist(h, a->p) < 1e-9 || !(handle_seen(&o->path.s[s], k, z) || (o->id == g_pen && k == o->path.s[s].n - 1))) continue;
          h = to_scr(h);
          ln(p, h, 1, SELCOL, 1);
          disc(h, 4, SELCOL, 1);
          disc(h, 2.6, 0xFFFFFF, 1);
        }
        knob(p, 2.6, a->sel, SELCOL);
      }
  } else if (o->kind == O_TEXT) {
    if (o->t.mode == TX_PATH) draw_poly(&o->path, SELCOL, 1, .8f);
    else {
      double w = o->t.w, h = o->t.h;
      Pt q[4];
      if (o->t.mode == TX_POINT) {
        TLay l = text_layout(&o->t, NULL);
        Rc r = RC_EMPTY;
        for (k = 0; k < l.n; k++) {
          const TGlyph *g = &l.g[k];
          if (o->t.vert) {
            rc_pt(&r, pt(g->x - o->t.size / 2, g->y));
            rc_pt(&r, pt(g->x + o->t.size / 2, g->y + g->adv));
          }
          else {
            rc_pt(&r, pt(g->x, g->y - o->t.size * .88));
            rc_pt(&r, pt(g->x + g->adv, g->y + o->t.size * .16));
          }
        }
        free(l.g);
        q[0] = pt(r.x0, r.y0);
        q[1] = pt(r.x1, r.y0);
        q[2] = pt(r.x1, r.y1);
        q[3] = pt(r.x0, r.y1);
      }
      else {
        q[0] = pt(0, 0);
        q[1] = pt(w, 0);
        q[2] = pt(w, h);
        q[3] = pt(0, h);
      }
      for (k = 0; k < 4; k++) q[k] = to_scr(mat_pt(o->t.m, q[k]));
      for (k = 0; k < 4; k++) ln(q[k], q[(k + 1) & 3], 1, SELCOL, .8f);
    }
  } else if (o->kind == O_IMAGE) {
    Pt q[4] = { {0, 0}, {o->im->w, 0}, {o->im->w, o->im->h}, {0, o->im->h} };
    for (k = 0; k < 4; k++) q[k] = to_scr(mat_pt(o->m, q[k]));
    for (k = 0; k < 4; k++) ln(q[k], q[(k + 1) & 3], 1.2, SELCOL, 1);
  }
}
static Box g_caret;
static void draw_edit(void) {
  int i = edit_node(), k, a = MIN(g_car, g_anc), b = MAX(g_car, g_anc), c = g_car + g_plen;
  const IlText *t;
  const IlPath *on;
  Pt p, q;
  if (i < 0) return;
  t = &D->s.v[i].o->t;
  on = &D->s.v[i].o->path;
  if (a < b || g_plen) {
    TLay l = text_layout(t, on);
    if (g_plen) {
      a = g_car;
      b = c;
    }
    for (k = 0; k < l.n - 1; k++) {
      const TGlyph *g = &l.g[k];
      Pt e[4];
      double s = t->size, y0 = -s * .88, y1 = s * .16;
      Mat m;
      int j;
      if (g->at < a || g->at >= b) continue;
      if (g_plen) y0 = s * .12;
      if (t->vert && t->mode != TX_PATH) {
        e[0] = pt(g->x - s / 2, g->y);
        e[1] = pt(g_plen ? g->x - s * .45 : g->x + s / 2, g->y);
        e[2] = pt(e[1].x, g->y + g->adv);
        e[3] = pt(e[0].x, e[2].y);
        m = t->m;
      }
      else {
        double w = MAX(g->adv, s * .15);
        m = mat_mul(mat_move(g->x, g->y), mat_rot(g->ang * 180 / PI, pt(0, 0)));
        if (t->mode != TX_PATH) m = mat_mul(t->m, m);
        e[0] = pt(0, y0);
        e[1] = pt(w, y0);
        e[2] = pt(w, y1);
        e[3] = pt(0, y1);
      }
      for (j = 0; j < 4; j++) e[j] = to_scr(mat_pt(m, e[j]));
      quad4(e, SELCOL, g_plen ? .8f : .3f);
    }
    free(l.g);
  }
  text_caret(t, on, c, &p, &q);
  p = to_scr(p);
  q = to_scr(q);
  g_caret = (Box) {
    (float)MIN(p.x, q.x), (float)MIN(p.y, q.y), 1, (float)fabs(q.y - p.y)
  };
  if (fmod(g_now - g_blink, 1.06) < .56) ln(p, q, 1.5, 0x111111, 1);
}
static void overlay(void) {
  int i, j, e, k;
  Rc r;
  Pt a, b, h;
  double x, y;
  for (i = 0; i < D->s.nb; i++) if (D->s.nb > 1 || g_tool == T_BOARD) {
      r = D->s.b[i].r;
      for (k = 0; k < 4; k++) ln(to_scr(box_pt(r, k * 2)), to_scr(box_pt(r, (k * 2 + 2) % 8)), i == g_board ? 1.6 : 1, i == g_board ? ACCENT : 0x8A8A90, g_tool == T_BOARD ? 1 : .55f);
      if (g_tool == T_BOARD && i == g_board) for (k = 0; k < 8; k++) knob(to_scr(box_pt(r, k)), 3, 0, ACCENT);
    }
  if (g_iso && (i = node_find(D, g_iso)) >= 0) {
    r = node_bounds(D, i, 1);
    a = to_scr(pt(r.x0, r.y0));
    b = to_scr(pt(r.x1, r.y1));
    for (x = 0; x < 4; x++) {
      Rc q = { a.x - 6, a.y - 6, b.x + 6, b.y + 6 };
      ln(box_pt(q, (int)x * 2), box_pt(q, ((int)x * 2 + 2) % 8), 1.4, ACCENT, .8f);
    }
  }
  if (g_edges || g_tool != T_SEL) for (k = 0, i = sel_first(D); i >= 0 && k < 3000; i = sel_next(D, i)) for (e = node_end(D, i), j = i; j < e; j++) if (D->s.v[j].o->kind > O_GROUP && node_shown(D, j)) {
          draw_node(j);
          if (++k > 3000) break;
        }
  if (g_tool == T_SEL && sel_count(D) && !g_edit && g_edges && M.kind != M_MOVE) {
    r = sel_bounds(D, 0);
    if (rc_ok(r)) {
      for (k = 0; k < 4; k++) ln(to_scr(box_pt(r, k * 2)), to_scr(box_pt(r, (k * 2 + 2) % 8)), 1, SELCOL, .75f);
      for (k = 0; k < 8; k++) {
        if ((k == 1 || k == 5) && (r.x1 - r.x0) * g_z < 24) continue;
        if ((k == 3 || k == 7) && (r.y1 - r.y0) * g_z < 24) continue;
        knob(to_scr(box_pt(r, k)), 3.2, 0, SELCOL);
      }
    }
  }
  if (radius_spot(&a) && !g_edit) {
    disc(a, 5, SELCOL, 1);
    disc(a, 3.4, 0xFFFFFF, 1);
  }
  if ((g_tool == T_ROT || g_tool == T_SCALE) && sel_count(D)) {
    r = sel_bounds(D, 0);
    a = to_scr(M.kind == M_PIVOT ? M.c : g_haspivot ? g_pivot : pt((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2));
    ring(a, 5, 1.4, ACCENT, 1);
    ln(pt(a.x - 9, a.y), pt(a.x + 9, a.y), 1.2, ACCENT, 1);
    ln(pt(a.x, a.y - 9), pt(a.x, a.y + 9), 1.2, ACCENT, 1);
  }
  if (g_tool == T_GRAD && (i = paintable()) >= 0) {
    const Paint *p = cur_paint(g_act);
    if (p->kind > PT_SOLID) {
      a = mat_pt(p->m, pt(0, 0));
      b = mat_pt(p->m, pt(1, 0));
      a = to_scr(a);
      b = to_scr(b);
      ln(a, b, 3.4, 0x111111, .8f);
      ln(a, b, 1.6, 0xFFFFFF, 1);
      for (k = 0; k < p->n; k++) {
        h = lerp(a, b, p->s[k].t);
        disc(h, k == CLAMP(g_stop, 0, p->n - 1) ? 8 : 6.5, 0x111111, 1);
        disc(h, k == CLAMP(g_stop, 0, p->n - 1) ? 7 : 5.5, 0xFFFFFF, 1);
        disc(h, 4.4, p->s[k].c, 1);
      }
    }
  }
  if (g_tool == T_BUILD) for (i = 0; i < g_nface; i++) {
      Pt p = to_doc(g_hx, g_hy);
      int over = g_fpick[i] || (!M.kind && path_inside(&g_face[i], p, 1));
      if (over) {
        Poly f = {0};
        Path hatch = {0};
        Rc q = path_bounds(&g_face[i]);
        double st = 6 / g_z;
        path_flatten(&g_face[i], MAT_ID, .5 / g_z, &f);
        for (y = q.y0 + st / 2; y < q.y1 && (q.y1 - q.y0) / st < 400; y += st) {
          double xs[64];
          int n = 0, s = 0, u, v;
          for (u = 0; u < f.ns; s = f.end[u++]) for (v = s; v < f.end[u]; v++) {
              Pt c = f.p[v], d = f.p[v + 1 < f.end[u] ? v + 1 : s];
              if ((c.y <= y) != (d.y <= y) && n < 64) xs[n++] = c.x + (d.x - c.x) * (y - c.y) / (d.y - c.y);
            }
          for (u = 1; u < n; u++) for (v = u; v > 0 && xs[v] < xs[v - 1]; v--) {
              double z = xs[v];
              xs[v] = xs[v - 1];
              xs[v - 1] = z;
            }
          for (u = 0; u + 1 < n; u += 2) ln(to_scr(pt(xs[u], y)), to_scr(pt(xs[u + 1], y)), 2, alt_on() ? 0xE8442E : ACCENT, .75f);
        }
        path_free(&hatch);
        poly_free(&f);
        draw_poly(&g_face[i], ACCENT, 2, 1);
      }
      else draw_poly(&g_face[i], SELCOL, 1, .6f);
    }
  if (g_pen && M.kind != M_PEN && (i = node_find(D, g_pen)) >= 0 && !over_ui(g_hx, g_hy)) {
    const Path *p = &D->s.v[i].o->path;
    const Sub *s = &p->s[p->n - 1];
    Path q = {0};
    Sub *u = path_sub(&q, 0);
    Pt c = to_doc(g_hx, g_hy);
    sub_add(u, s->a[s->n - 1].p, s->a[s->n - 1].p, s->a[s->n - 1].o, 0);
    sub_add(u, c, c, c, 0);
    draw_poly(&q, SELCOL, 1, .7f);
    path_free(&q);
    if (s->n > 1 && dist(to_scr(s->a[0].p), pt(g_hx, g_hy)) < 9) ring(to_scr(s->a[0].p), 7, 1.6, ACCENT, 1);
  }
  if (M.kind == M_DRAW) {
    double w;
    for (i = 0; i + 1 < g_ndab; i++) {
      w = g_tool == T_PENCIL ? 1.4 : (g_dab[i].w + g_dab[i + 1].w) / 2 * g_z;
      a = to_scr(g_dab[i].p);
      b = to_scr(g_dab[i + 1].p);
      ln(a, b, w, g_tool == T_ERASE ? 0xFFFFFF : g_tool == T_PENCIL ? SELCOL : g_fill.kind == PT_SOLID && g_fill.c != 0xFFFFFF ? g_fill.c : 0x000000, 1);
      if (g_tool != T_PENCIL) disc(b, w / 2, g_tool == T_ERASE ? 0xFFFFFF : g_fill.kind == PT_SOLID && g_fill.c != 0xFFFFFF ? g_fill.c : 0, 1);
    }
  }
  if ((g_tool == T_BLOB || g_tool == T_ERASE) && !MOBILE && !over_ui(g_hx, g_hy)) {
    ring(pt(g_hx, g_hy), MAX(g_brush * g_z / 2, 1.5), 2.4, 0xFFFFFF, .7f);
    ring(pt(g_hx, g_hy), MAX(g_brush * g_z / 2, 1.5), 1, 0x111111, 1);
  }
  if (M.moved && (M.kind == M_MARQUEE || M.kind == M_ZOOM || M.kind == M_TBOX)) {
    a = pt(MIN(M.x0, M.x), MIN(M.y0, M.y));
    b = pt(MAX(M.x0, M.x), MAX(M.y0, M.y));
    rect(a.x, a.y, b.x - a.x, b.y - a.y, SELCOL, .1f);
    r = (Rc) {
      a.x, a.y, b.x, b.y
    };
    for (k = 0; k < 4; k++) ln(box_pt(r, k * 2), box_pt(r, (k * 2 + 2) % 8), 1, SELCOL, 1);
  }
  if (M.kind) {
    if (g_hasgx) {
      x = to_scr(pt(g_gx, 0)).x;
      ln(pt(x, g_view.y), pt(x, g_view.y + g_view.h), 1, GUIDE, .9f);
    }
    if (g_hasgy) {
      y = to_scr(pt(0, g_gy)).y;
      ln(pt(g_view.x, y), pt(g_view.x + g_view.w, y), 1, GUIDE, .9f);
    }
    if (g_haspt) ring(to_scr(g_gpt), 6, 1.6, GUIDE, 1);
  }
  if (g_edit) draw_edit();
}

/* ── the frame ─────────────────────────────────────────────────────── */
static void set_txt(const char *id, const char *s) {
  int e = by_id(id);
  if (e >= 0) luna_set_text(e, s);
}
static void ui_sync(void) {
  static char *last, ts[4][400];
  static int tool = -1, vm = -1;
  char t[4][400];
  int i, all = g_ui & 2;
  if (tool != g_tool || all) {
    char id[16];
    for (i = 0; i < T_COUNT; i++) {
      snprintf(id, sizeof id, "t-%d", i);
      set_cls(id, i == g_tool);
    }
    tool = g_tool;
  }
  if (vm != g_vmods || all) {
    set_cls("c-shift", g_vmods & LUNA_MOD_SHIFT);
    set_cls("c-alt", g_vmods & LUNA_MOD_ALT);
    vm = g_vmods;
  }
  snprintf(t[0], 400, "%s%.300s", doc_changed(D) ? "● " : "", *D->path ? base_name(D->path) : _("Untitled"));
  snprintf(t[1], 400, "%s", *g_tip ? g_tip : g_iso ? _("Editing inside a group. Double-click empty space or press Esc to leave") : _(tools[g_tool].hint));
  snprintf(t[2], 400, "%.0f%%", g_z * 100);
  snprintf(t[3], 400, "%s", D->s.b[MIN(g_board, D->s.nb - 1)].name);
  {
    static const char *const id[4] = { "title", "stat", "zoomv", "bname" };
    for (i = 0; i < 4; i++) if (all || strcmp(t[i], ts[i])) {
        set_txt(id[i], t[i]);
        if (!i) {
          char w[500];
          snprintf(w, sizeof w, "%s - " IL_NAME, t[0]);
          luna_platform_set_title(w);
        }
        strcpy(ts[i], t[i]);
      }
  }
  if (g_panel && !*g_in) {
    Buf o = {0};
    buf_str(&o, "");
    if (g_tab == 1) p_layers(&o);
    else if (g_tab == 2) p_history(&o);
    else p_props(&o);
    if (!last || strcmp(last, o.p) || all) {
      free(last);
      last = o.p;
      html(E_PBODY, o.p);
    }
    else free(o.p);
  }
  if (*g_next) {
    int e = by_id(g_next);
    *g_next = 0;
    if (e >= 0) luna_focus_element(e);
  }
}
static void script(void);
static void on_frame(double dt, void *ud) {
  static int blink = -1;
  static double held;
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
    in_check();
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
    if (b > 1 && g_ui) {
      ui_sync();
      g_ui = 0;
    }
  }
  if (g_edit) {
    const char *p = luna_ime_preedit();
    if (!p) p = "";
    if (strcmp(p, g_pre)) pre_set(p);
  }
  if (T.on && T.n == 1 && !T.dead && !M.moved && (g_tool == T_SEL || g_tool == T_DIRECT) && g_now - T.t > .55 && M.kind != M_ROW) {
    T.dead = 1;
    cancel_drag();
    context_menu((float)T.x, (float)T.y + 10);
  }
  if (g_toast_end && g_now > g_toast_end) {
    g_toast_end = 0;
    show(E_TOAST, 0);
    redraw();
  }
  if (g_ui && (!M.kind || g_now - held > .07 || g_ui & 2)) {
    held = g_now;
    ui_sync();
    g_ui = 0;
  }
  else if (g_ui) redraw();
  b = g_edit ? fmod(g_now - g_blink, 1.06) < .56 : -1;
  if (b != blink || (T.on && !T.dead) || g_toast_end) {
    blink = b;
    redraw();
  }
}
static void on_render(int fw, int fh, void *ud) {
  static Box last;
  static double fz, fx, fy;
  (void)ud;
  if (!g_prog) gl_setup();
  g_fw = fw;
  g_fh = fh;
  g_px = fmaxf((float)fw / fmaxf(luna_window_width, 1), .5f);
  g_view = el_box(g_el[E_VIEW]);
  if (memcmp(&last, &g_view, sizeof last)) {
    if (last.w > 0 && g_z == fz && g_ox == fx && g_oy == fy) {
      g_fit = 1;
      last = g_view;
      g_dirty = 2;
    }
    else if (last.w > 0) {
      g_ox += (last.w - g_view.w) / 2 / g_z;
      g_oy += (last.h - g_view.h) / 2 / g_z;
      if (last.x == g_view.x) {
        g_ox -= (last.w - g_view.w) / 2 / g_z;
        g_oy -= (last.h - g_view.h) / 2 / g_z;
      }
    }
    last = g_view;
    g_dirty = 2;
  }
  if (g_fit && g_view.w > 50) {
    g_fit = 0;
    fit_rc(D->s.b[MIN(g_board, D->s.nb - 1)].r, 36);
    fz = g_z;
    fx = g_ox;
    fy = g_oy;
  }
  luna_invalidate_gl_state();
  luna_p_glViewport(0, 0, fw, fh);
  luna_p_glDisable(GL_SCISSOR_TEST);
  luna_p_glClearColor(.137f, .137f, .15f, 1);
  luna_p_glClear(GL_COLOR_BUFFER_BIT);
  g_nv = 0;
  if (g_view.w > 10 && g_view.h > 10) {
    static const int k[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
    Vtx *v;
    int i;
    if (g_dirty) paint_canvas();
    v = vtx(6);
    for (i = 0; i < 6; i++) v[i] = (Vtx) {
      (g_view.x + g_view.w * (float)k[i][0]) * g_px, (g_view.y + g_view.h * (float)k[i][1]) * g_px, (float)k[i][0], (float)k[i][1], { 255, 255, 255, 255 }, 2
    };
    flush();
    {
      int x0 = (int)(g_view.x * g_px + .5f), y0 = (int)(g_view.y * g_px + .5f), w = (int)(g_view.w * g_px + .5f), h = (int)(g_view.h * g_px + .5f);
      luna_p_glEnable(GL_SCISSOR_TEST);
      luna_p_glScissor(x0, fh - y0 - h, w, h);
    }
    overlay();
    flush();
    luna_p_glDisable(GL_SCISSOR_TEST);
  }
  luna_invalidate_gl_state();
  luna_set_preserve_backdrop(1);
  luna_render(fw, fh);
  luna_invalidate_gl_state();
  {
    static Box at;
    static int was = -1;
    int want = g_edit != 0 && !g_dlg;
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
  if (*g_shot) redraw();
  if (*g_shot && g_script_end && g_frames > g_script_end + 24) exit(0);
}
static int on_close(void *ud) {
  (void)ud;
  if (g_edit) edit_end();
  if (g_quit || !doc_changed(D)) return 1;
  post("c-quit");
  return 0;
}
static void on_drop(int n, const char **p, void *ud) {
  char c[1100];
  int i;
  (void)ud;
  for (i = 0; i < n; i++) {
    snprintf(c, sizeof c, "%s:%s", is_image(p[i]) ? "image" : "open", p[i]);
    post(c);
  }
}
static void on_focus(int f, void *ud) {
  (void)ud;
  (void)f;
  g_mods = 0;
  g_space = 0;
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
  if (luna_window_width < 760) {
    g_panel = 0;
    show(E_PANEL, 0);
  }
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_drop_handler(on_drop, NULL);
  luna_platform_set_focus_handler(on_focus, NULL);
  luna_platform_set_size_limits(420, 360, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_arg) open_file(g_arg);
  g_ui = 3;
}
/* BI_UI with --shot, steps separated by ";":  command or element id | ~text | #key,mods | %x,y[,x2,y2[,button[,mods]]] click or drag | @x,y hover | =id,text | :points,... a drag through many points */
static void script(void) {
  static const char *s;
  char t[600];
  int n;
  float a[6] = { 0, 0, -1, -1, 0, 0 };
  if (!s) s = g_script;
  if (g_frames < 6 || (g_frames % 4 && strlen(g_script) < 4000)) return;
  if (!*s) {
    if (!g_script_end) g_script_end = g_frames;
    return;
  }
  n = (int)strcspn(s, ";");
  snprintf(t, sizeof t, "%.*s", n, s);
  s += n + (s[n] == ';');
  if (getenv("V")) fprintf(stderr, "%.1f %s\n", luna_platform_time(), t);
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
      int e;
      *q = 0;
      if ((e = by_id(t + 1)) >= 0) {
        luna_set_value(e, q + 1);
        if (!strncmp(t + 1, "i-", 2)) run_in(t + 1, q + 1);
      }
      else fprintf(stderr, "no element %s\n", t + 1);
    }
  }
  else if (*t == '@') {
    sscanf(t + 1, "%f,%f", &a[0], &a[1]);
    on_move(a[0], a[1], NULL);
  }
  else if (*t == ':') {
    const char *q = t + 1;
    int used, first = 1;
    while (sscanf(q, "%f,%f%n", &a[0], &a[1], &used) == 2) {
      if (first) on_button(0, LUNA_PRESS, 0, a[0], a[1], NULL);
      else on_move(a[0], a[1], NULL);
      first = 0;
      q += used;
      if (*q) q++;
    }
    on_button(0, LUNA_RELEASE, 0, a[0], a[1], NULL);
  }
  else if (*t == '%') {
    sscanf(t + 1, "%f,%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]);
    on_button((int)a[4], LUNA_PRESS, (int)a[5], a[0], a[1], NULL);
    if (a[2] >= 0) {
      on_move((a[0] + a[2]) / 2, (a[1] + a[3]) / 2, NULL);
      on_move(a[2], a[3], NULL);
      a[0] = a[2];
      a[1] = a[3];
    }
    on_button((int)a[4], LUNA_RELEASE, (int)a[5], a[0], a[1], NULL);
  }
  else if (!strncmp(t, "dump:", 5)) {
    char err[200];
    if (!doc_export(D, t + 5, 0, 1, 0, err, sizeof err)) fprintf(stderr, "%s\n", err);
  }
  else post(t);
}

static const char css[] =
  ":root{--bg:#2b2b2f;--bg2:#36363b;--bg3:#45454b;--line:#1d1d20;--fg:#e6e6ea;--dim:#a0a0a8;--accent:#ff6a3d}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:12px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}.ic{font-size:13px}"
  "#top{height:36px;flex-shrink:0;background:var(--bg);border-bottom:1px solid var(--line);display:flex;align-items:center;padding:0 8px;gap:1px;overflow:hidden}"
  ".logo{width:24px;height:24px;border-radius:6px;background:var(--accent);color:#fff;font-weight:700;display:flex;align-items:center;justify-content:center;margin-right:6px;font-size:12px;flex-shrink:0}"
  ".tab{height:26px;padding:0 10px;border-radius:5px;display:flex;align-items:center;cursor:pointer;white-space:nowrap;flex-shrink:0;font-size:13px}.tab:hover,.tb:hover{background:var(--bg3)}"
  ".tb{width:30px;height:26px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}#title{flex:1;min-width:0;text-align:center;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"
  ".exp{height:26px;padding:0 13px;border-radius:13px;background:var(--accent);color:#fff;display:flex;align-items:center;cursor:pointer;flex-shrink:0;margin-left:6px;font-weight:700}.exp:hover{background:#ff8259}"
  "#mid{flex:1;min-height:0;display:flex}#tools{width:72px;height:100%;flex-shrink:0;background:var(--bg);border-right:1px solid var(--line);display:flex;flex-wrap:wrap;align-content:flex-start;padding:5px 4px;gap:2px;overflow-y:auto;overflow-x:hidden}"
  ".t{width:30px;height:30px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0}.t:hover{background:var(--bg3)}.t.on{background:var(--accent);color:#fff}.t .ic{font-size:14px}"
  "#view{flex:1;min-width:0}"
  "#panel{width:272px;flex-shrink:0;background:var(--bg);border-left:1px solid var(--line);display:flex;flex-direction:column}#tabs{height:32px;flex-shrink:0;display:flex;border-bottom:1px solid var(--line)}"
  ".pt{flex:1;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--dim)}.pt:hover{color:var(--fg)}.pt.on{color:var(--fg);font-weight:700;border-bottom:2px solid var(--accent)}"
  "#pbody{flex:1;min-height:0;overflow-y:auto;overflow-x:hidden;padding:8px 10px 14px 10px}.what{color:var(--dim);padding:2px 0 4px 0;white-space:nowrap;overflow:hidden}"
  ".sec{font-weight:700;padding:11px 0 6px 0;margin-top:8px;border-top:1px solid #3b3b41}.row{display:flex;gap:5px;align-items:center;margin-bottom:5px;width:252px}"
  ".f{flex:1;min-width:0;height:26px;display:flex;align-items:center;background:#1f1f22;border:1px solid #1f1f22;border-radius:5px;padding:0 0 0 7px;gap:4px}.k{color:var(--dim);font-size:11px;white-space:nowrap;flex-shrink:0}.i{flex:1;min-width:0;height:22px;background:transparent;border:none;color:var(--fg);font-size:12px;padding:0 4px}"
  ".b{min-width:26px;height:26px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;flex-shrink:0;background:var(--bg2)}.b:hover,.sg:hover,.dd:hover{background:var(--bg3)}.b.on,.sg.on{background:var(--accent);color:#fff}"
  ".sg{flex:1;height:26px;border-radius:5px;background:var(--bg2);display:flex;align-items:center;justify-content:center;cursor:pointer;white-space:nowrap}.dd{flex:1;min-width:0;height:26px;border-radius:5px;background:var(--bg2);display:flex;align-items:center;justify-content:space-between;padding:0 8px;cursor:pointer}.dv{white-space:nowrap;overflow:hidden}.sm{font-size:10px;color:var(--dim)}"
  ".art{position:relative;width:16px;height:16px}.a0,.a1,.a2,.a3{position:absolute}.a0{background:#c9c9cf}.a1{background:#ff8a63}.a2{border:1px solid #a0a0a8}.a3{background:#36363b;border:1px solid #a0a0a8}"
  ".pw{flex:1;height:30px;border-radius:6px;background:var(--bg2);display:flex;align-items:center;gap:8px;padding:0 6px;cursor:pointer;border:1px solid transparent}.pw.on{border:1px solid var(--accent)}.ps{width:20px;height:20px;border-radius:4px;border:1px solid #77777f;flex-shrink:0}"
  "#sv{position:relative;width:252px;height:116px;border-radius:5px;margin:3px 0 7px 0;overflow:hidden;cursor:crosshair}#svb{position:absolute;left:0;top:0;width:252px;height:116px;background:linear-gradient(to bottom,rgba(0,0,0,0),#000000)}.dotm{position:absolute;width:12px;height:12px;border-radius:6px;border:2px solid #fff;box-shadow:0 0 2px #000}"
  "#hue{position:relative;width:252px;height:14px;border-radius:4px;margin-bottom:7px;cursor:ew-resize;background:linear-gradient(to right,#ff0000 0%,#ffff00 17%,#00ff00 33%,#00ffff 50%,#0000ff 67%,#ff00ff 83%,#ff0000 100%)}.huem{position:absolute;top:0;width:6px;height:14px;border-radius:3px;border:2px solid #fff}"
  "#gbar{position:relative;width:252px;height:22px;border-radius:4px;margin:3px 0 8px 0;cursor:ew-resize;border:1px solid #1f1f22}.gs{position:absolute;top:4px;width:12px;height:12px;border-radius:6px;border:2px solid #fff}.gs.on{border:3px solid var(--accent)}"
  ".sws{display:flex;flex-wrap:wrap;gap:3px;width:252px}.sw{width:18px;height:18px;border-radius:4px;cursor:pointer;border:1px solid #1f1f22}.sw:hover{border:2px solid #fff}"
  ".lr{height:26px;display:flex;align-items:center;border-radius:4px;width:252px}.lr:hover{background:var(--bg2)}.lr.on{background:#4a3a35}.lr.cur{font-weight:700}.lr.drop{border-top:2px solid var(--accent)}.lb{width:20px;height:24px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--dim);font-size:10px;flex-shrink:0}"
  ".ln{flex:1;min-width:0;height:26px;display:flex;align-items:center;gap:5px;cursor:pointer;overflow:hidden}.tw{width:13px;height:24px;display:flex;align-items:center;justify-content:center;font-size:11px;color:var(--dim);flex-shrink:0}.li{width:15px;font-size:10px;color:var(--dim);flex-shrink:0;text-align:center}.lt{white-space:nowrap}"
  ".hr{height:26px;display:flex;align-items:center;padding:0 9px;border-radius:4px;cursor:pointer}.hr:hover{background:var(--bg2)}.hr.on{background:#4a3a35;font-weight:700}.hr.dim{color:#77777f}"
  "#bottom{height:28px;flex-shrink:0;background:var(--bg);border-top:1px solid var(--line);display:flex;align-items:center;padding:0 8px;gap:4px;color:var(--dim)}#stat{flex:1;min-width:0;white-space:nowrap;overflow:hidden;padding-left:8px}#bottom .b{height:20px;background:transparent}#bottom .b:hover{background:var(--bg3)}#bottom .b.on{background:var(--accent)}.zb{height:20px;padding:0 8px;border-radius:4px;display:flex;align-items:center;gap:5px;cursor:pointer;white-space:nowrap}.zb:hover{background:var(--bg3)}#zoomv{min-width:36px}"
  "#menu{position:absolute;left:0;top:0;width:200px;height:100px;background:#323237;border:1px solid #4c4c53;border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.5);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:26px;display:flex;align-items:center;gap:7px;padding:0 9px 0 6px;border-radius:5px;cursor:pointer;white-space:nowrap}.mi:hover{background:var(--accent);color:#fff}.mi .ic{width:15px;text-align:center;font-size:11px;flex-shrink:0}.ml{flex:1;min-width:0;overflow:hidden}.mk{color:#9a9aa3;font-size:11px}.sep{height:1px;background:#4c4c53;margin:4px 6px}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:rgba(0,0,0,.45);display:flex;align-items:center;justify-content:center;z-index:60}#dlg{width:440px;max-width:96%;background:#36363b;border-radius:12px;box-shadow:0 14px 44px rgba(0,0,0,.5);padding:20px;display:flex;flex-direction:column;gap:12px}"
  ".dt{font-size:16px;font-weight:700}.dm{line-height:20px;font-size:13px}.dl{color:#b4b4bc;line-height:17px}.fd{display:flex;flex-direction:column;gap:4px;flex:1;min-width:0}.cols{display:flex;gap:12px}.di{width:100%;height:32px;border:1px solid #55555d;border-radius:6px;padding:0 9px;background:#222226;color:var(--fg);font-size:14px}.di:focus{border:1px solid var(--accent)}"
  ".segs{display:flex;gap:6px;flex-wrap:wrap}.seg{height:28px;padding:0 13px;border-radius:14px;border:1px solid #55555d;display:flex;align-items:center;cursor:pointer}.seg:hover{background:var(--bg3)}.seg.on{background:var(--accent);border-color:var(--accent);color:#fff;font-weight:700}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;padding-top:4px}.btn{height:32px;padding:0 17px;border-radius:7px;border:1px solid #55555d;display:flex;align-items:center;cursor:pointer;white-space:nowrap}.btn:hover{background:var(--bg3)}.pri{background:var(--accent);color:#fff;border-color:var(--accent);font-weight:700}.pri:hover{background:#ff8259}"
  ".list{height:260px;overflow-y:auto;border:1px solid #55555d;border-radius:6px;padding:3px}"
  "#toast{position:absolute;left:0;bottom:46px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#111114;color:#fff;display:flex;align-items:center;white-space:nowrap;border:1px solid #55555d}"
  ".nar{display:none}@media (max-width:760px){.mk,.tab,.logo{display:none}.nar{display:flex}#tools{width:40px}#panel{position:absolute;right:0;top:36px;bottom:28px;z-index:20;box-shadow:-6px 0 20px rgba(0,0,0,.4)}#stat{display:none}.sp{flex:1}}";
static char *page(void) {
  Buf o = {0};
  int i;
  buf_fmt(&o, "<!DOCTYPE html><html><head><title>" IL_NAME "</title></head><body><div id=\"app\"><div id=\"top\"><div class=\"logo\">bI</div><div class=\"tb nar\" id=\"p-burger\" onclick=\"cmd\"><span class=\"ic\">%s</span></div>", ic(0xf0c9));
  for (i = 0; i < COUNT(top_menus); i++) buf_fmt(&o, "<div class=\"tab\" id=\"p-%s\" onclick=\"cmd\">%s</div>", top_menus[i][0], top_menus[i][1]);
  buf_fmt(&o, "<div id=\"title\" translate=\"no\"></div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-save\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"tb\" id=\"c-panel\" onclick=\"cmd\" title=\"%s\"><span class=\"ic\">%s</span></div><div class=\"exp\" id=\"c-export\" onclick=\"cmd\">Export</div></div><div id=\"mid\"><div id=\"tools\">", _("Undo"), ic(0xf0e2), _("Redo"), ic(0xf01e), _("Save"), ic(0xf0c7), _("Panels"), ic(0xf1de));
  for (i = 0; i < COUNT(tool_order); i++) {
    int t = tool_order[i];
    buf_fmt(&o, "<div class=\"t%s\" id=\"t-%d\" onclick=\"cmd\" title=\"%s%s%s%s\"><span class=\"ic\">%s</span></div>", t == g_tool ? " on" : "", t, _(tools[t].name), *tools[t].key ? " (" : "", tools[t].key, *tools[t].key ? ")" : "", ic(tools[t].icon));
  }
  buf_str(&o, "</div><div id=\"view\"></div><div id=\"panel\"><div id=\"tabs\"><div class=\"pt on\" id=\"x-tab-0\" onclick=\"cmd\">Properties</div><div class=\"pt\" id=\"x-tab-1\" onclick=\"cmd\">Layers</div><div class=\"pt\" id=\"x-tab-2\" onclick=\"cmd\">History</div></div><div id=\"pbody\"></div></div></div>");
  buf_fmt(&o, "<div id=\"bottom\"><div class=\"zb\" id=\"p-boards\" onclick=\"cmd\"><span id=\"bname\" translate=\"no\"></span><span class=\"ic sm\">%s</span></div><div id=\"stat\" translate=\"no\"></div><div class=\"sp\"></div><div class=\"b nar\" id=\"c-shift\" onclick=\"cmd\">Shift</div><div class=\"b nar\" id=\"c-alt\" onclick=\"cmd\">Alt</div><div class=\"b\" id=\"c-zoomout\" onclick=\"cmd\"><span class=\"ic sm\">%s</span></div><div class=\"zb\" id=\"p-zoom\" onclick=\"cmd\"><span id=\"zoomv\"></span></div><div class=\"b\" id=\"c-zoomin\" onclick=\"cmd\"><span class=\"ic sm\">%s</span></div><div class=\"b\" id=\"c-fit\" onclick=\"cmd\" title=\"%s\"><span class=\"ic sm\">%s</span></div></div></div>", ic(0xf0d7), ic(0xf068), ic(0xf067), _("Fit view"), ic(0xf065));
  buf_str(&o, "<div id=\"menu\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div></body></html>");
  return o.p;
}
LunaAppConfig luna_app_config(void) {
  lang_start(NULL);
  text_tr = lang_tr;
  static char *h;
  LunaAppConfig c;
  if (!D) {
    D = doc_new(1280, 800);
    D->ih = -1;
    doc_commit(D, _("New"));
    doc_saved(D);
  }
  if (!h) h = page();
  memset(&c, 0, sizeof c);
  c.title = IL_NAME;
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
      Doc *d = doc_open(argv[i + 1], err, sizeof err);
      double z = i + 3 < argc ? atof(argv[i + 3]) : 1;
      if (!d || !doc_export(d, argv[i + 2], same_ext(argv[i + 2], "pdf") ? -1 : 0, z > 0 ? z : 1, 0, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*d->lost) fprintf(stderr, "変換されなかった要素: %s\n", d->lost);
      return 0;
    }
    if (!strcmp(argv[i], "--shot") && i + 1 < argc) full_path(argv[++i], g_shot, sizeof g_shot);
    else if (!strcmp(argv[i], "--help")) {
      puts(_("billust [DRAWING.svg]\nbillust --convert IN OUT [SCALE]   (svg svgz png jpg gif bmp → svg pdf png jpg)\nbillust --shot OUT.png [DRAWING.svg]"));
      return 0;
    }
    else if (argv[i][0] != '-') full_path(argv[i], g_arg, sizeof g_arg);
  }
  if ((s = getenv("BI_UI"))) g_script = s;
  to_exe_dir();
  LunaAppConfig c = luna_app_config();
  return luna_app_run(&c);
}
#endif
