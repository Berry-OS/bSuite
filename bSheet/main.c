/*
 * bSheet
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * main.c - the application, for macOS, Windows, Linux, iOS, Android and the web.
 * The grid, the formula bar and the charts are drawn here with OpenGL; ribbon,
 * menus and dialogs are luna-ui HTML/CSS on top of them.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define LUNA_UI_IMPLEMENTATION
#include "luna-ui.h"
#include "../common/lang.h"
#define Style SheetStyle                 /* the macOS headers have a Style of their own */
#include "sheet.h"
#include <ctype.h>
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
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <mach-o/dyld.h>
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

#define APP "bSheet"
#define VERSION "0.1.0"
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))

/* ── state ───────────────────────────────────────────────────────────── */
static Doc D;
#define BK (D.b)
static char g_path[1024], g_shot[1024], g_open_arg[1024], g_sample[32], g_ui_script[1024];
static int g_dark, g_rev = 1, g_dirty = 1, g_ui_dirty = 1, g_quit_ok, g_mods;
static float g_zoom = 1;
static double g_now;
static int g_frames, g_script_end;
static double g_event;                   /* the last time something may have changed on screen */
typedef struct {
  float x, y, w, h;
} Box;
static Box g_grid, g_bar;                /* the grid with its headers; the formula text */
static Sheet *cur(void) {
  return BK->sheets[BK->active];
}
static void mark(void) {
  g_dirty = g_ui_dirty = 1;
  g_event = luna_platform_time();
  luna_platform_request_redraw();
}

typedef struct {
  uint32_t bg, fg, line, head, head_fg, head_sel, accent, panel, dim;
} Theme;
#define MAX(a, b) ((a) > (b) ? (a) : (b))
static const Theme g_themes[2] = {
  { 0xFFFFFF, 0x1B1F1D, 0xE1E5E3, 0xF3F5F4, 0x5C6662, 0xD3E8DB, 0x1F7A43, 0xFFFFFF, 0x8A9490 },
  { 0x1B1E1D, 0xE6EAE8, 0x2F3533, 0x252A28, 0x9BA6A1, 0x2B4A37, 0x4CB377, 0x232826, 0x7D8883 }
};
#define TH (&g_themes[g_dark])

/* ── texts ───────────────────────────────────────────────────────────── */
#define tr(s) lang_tr(s)                 /* English here, the others in lang.csv */

#define RGB3(c) (float)(((c) >> 16) & 255) / 255, (float)(((c) >> 8) & 255) / 255, (float)((c) & 255) / 255
/* ── drawing: triangles with feathered edges, text, clipping ─────────── */
typedef struct {
  float x, y, r, g, b, a, u, v;
} Vtx;             /* u < 0: plain colour, else a glyph of the atlas */
static Vtx *g_v;
static int g_nv, g_cv;
static GLuint g_prog, g_tprog, g_vao, g_vbo;
static GLint g_ures, g_tres;
static int g_fbw, g_fbh, g_clip_on;
static float g_px = 1;
static Box g_clip;

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
/* These systems only link OpenGL 1.1: the rest comes from the driver. */
#ifdef _WIN32
#define GLCALL __stdcall
#else
#define GLCALL
#endif
#define GL_LIST(X) \
    X(GLint, GetUniformLocation, (GLuint, const char *)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, GenBuffers, (GLsizei, GLuint *)) \
    X(void, BindVertexArray, (GLuint)) X(void, BindBuffer, (GLenum, GLuint)) X(void, EnableVertexAttribArray, (GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(void, UseProgram, (GLuint)) X(void, Uniform2f, (GLint, float, float)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
    X(void, ActiveTexture, (GLenum)) X(void, GenerateMipmap, (GLenum)) X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) X(GLenum, CheckFramebufferStatus, (GLenum))
#define X(ret, name, args) static ret (GLCALL *x_##name) args;
GL_LIST(X)
#undef X
#define X(ret, name, args) x_##name = (ret (GLCALL *) args)luna_platform_get_proc()("gl" #name);
static void gl_load(void) {
  GL_LIST(X)
}
#undef X
#define glGetUniformLocation x_GetUniformLocation
#define glGenFramebuffers x_GenFramebuffers
#define glDeleteFramebuffers x_DeleteFramebuffers
#define glBindFramebuffer x_BindFramebuffer
#define glFramebufferTexture2D x_FramebufferTexture2D
#define glCheckFramebufferStatus x_CheckFramebufferStatus
#define glGenVertexArrays x_GenVertexArrays
#define glGenBuffers x_GenBuffers
#define glBindVertexArray x_BindVertexArray
#define glBindBuffer x_BindBuffer
#define glEnableVertexAttribArray x_EnableVertexAttribArray
#define glVertexAttribPointer x_VertexAttribPointer
#define glUseProgram x_UseProgram
#define glUniform2f x_Uniform2f
#define glBufferData x_BufferData
#define glBlendFuncSeparate x_BlendFuncSeparate
#define glActiveTexture x_ActiveTexture
#define glGenerateMipmap x_GenerateMipmap
#else
#define gl_load() ((void)0)
#endif
static void gl_setup(void) {
  gl_load();
  g_prog = create_shader_program(
             "layout(location=0) in vec2 p; layout(location=1) in vec4 c; layout(location=2) in vec2 t; uniform vec2 uRes; out vec4 v; out vec2 w;\n"
             "void main(){ v = c; w = t; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
             "in vec4 v; in vec2 w; out vec4 o; uniform sampler2D tex; void main(){ float k = texture(tex, w).r; o = vec4(v.rgb, w.x < 0.0 ? v.a : v.a * k); }\n", "sheet");
  g_ures = glGetUniformLocation(g_prog, "uRes");
  g_tprog = create_shader_program(         /* pictures: the colour carries u, v and alpha */
              "layout(location=0) in vec2 p; layout(location=1) in vec4 c; uniform vec2 uRes; out vec4 v;\n"
              "void main(){ v = c; gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0); }\n",
              "in vec4 v; out vec4 o; uniform sampler2D tex; void main(){ vec4 t = texture(tex, v.xy); o = vec4(t.rgb, t.a * v.a); }\n", "picture");
  g_tres = glGetUniformLocation(g_tprog, "uRes");
  glGenVertexArrays(1, &g_vao);
  glGenBuffers(1, &g_vbo);
  glBindVertexArray(g_vao);
  glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)8);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)24);
  glBindVertexArray(0);
}
static void scissor(void) {
  if (!g_clip_on) {
    glDisable(GL_SCISSOR_TEST);
    return;
  }
  int x0 = (int)floorf(g_clip.x * g_px + 0.5f), y0 = (int)floorf(g_clip.y * g_px + 0.5f);
  int x1 = (int)floorf((g_clip.x + g_clip.w) * g_px + 0.5f), y1 = (int)floorf((g_clip.y + g_clip.h) * g_px + 0.5f);
  x0 = CLAMP(x0, 0, g_fbw);
  x1 = CLAMP(x1, x0, g_fbw);
  y0 = CLAMP(y0, 0, g_fbh);
  y1 = CLAMP(y1, y0, g_fbh);
  glEnable(GL_SCISSOR_TEST);
  glScissor(x0, g_fbh - y1, x1 - x0, y1 - y0);
}
/* ── PDF: the same drawing calls written down as vectors ─────────────── */
typedef struct {
  int cp, bold, font, next;            /* font: 1 + index in FONT_WIDTHS, + 256 when letters come from the Japanese font */
  float adv, sx, dx;                   /* thousandths of the size; the outline is squeezed by sx and moved by dx */
} PGlyph;
static struct {
  int on, nobj, npage, cpage, ngl, cgl, nim, cat;
  Buf o, c;                            /* the file; the page being drawn */
  size_t *at;                          /* where each object starts */
  int *page;
  PGlyph *gl;
  int hash[1024];
  uint8_t alpha[101];
  struct {
    Blob *b;
    int obj;
  } im[256];
  uint32_t col;
  int gs, ink;                         /* ink: the page shows something */
  Box box;                             /* the cells being drawn, instead of the window's */
} F;
static void pdf_look(uint32_t c, float a) {
  int g = CLAMP((int)(a * 100 + 0.5f), 0, 100);
  if (c != F.col) {
    buf_fmt(&F.c, "%.3g %.3g %.3g rg %.3g %.3g %.3g RG\n", RGB3(c), RGB3(c));
    F.col = c;
  }
  if (g != F.gs) {
    buf_fmt(&F.c, "/G%d gs\n", g);
    F.gs = g;
    F.alpha[g] = 1;
  }
}
static void pdf_clip(const Box *b) {
  buf_str(&F.c, "Q q\n");
  if (b) buf_fmt(&F.c, "%.2f %.2f %.2f %.2f re W n\n", b->x, b->y, b->w, b->h);
  F.col = 0xFFFFFFFFu;
  F.gs = 100;
}
static void flush(void) {
  if (!g_nv) return;
  glActiveTexture(GL_TEXTURE0);
  dyn_pixels_ensure();
  dyn_flush_atlas();                   /* new glyphs go up in one piece */
  glBindTexture(GL_TEXTURE_2D, g_dyn_tex);
  glUseProgram(g_prog);
  glUniform2f(g_ures, luna_window_width, luna_window_height);
  glBindVertexArray(g_vao);
  glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(Vtx) * g_nv, g_v, GL_DYNAMIC_DRAW);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDrawArrays(GL_TRIANGLES, 0, g_nv);
  glBindVertexArray(0);
  g_nv = 0;
  luna_invalidate_gl_state();
  scissor();
}
static void clip(Box b) {
  if (F.on) {
    pdf_clip(&b);
    return;
  }
  flush();
  g_clip = b;
  g_clip_on = 1;
  scissor();
}
static void unclip(void) {
  if (F.on) {
    pdf_clip(NULL);
    return;
  }
  flush();
  g_clip_on = 0;
  scissor();
}
static Box box(float x, float y, float w, float h) {
  Box b = { x, y, w, h };
  return b;
}
static Box isect(Box a, Box b) {
  float x = fmaxf(a.x, b.x), y = fmaxf(a.y, b.y), r = fminf(a.x + a.w, b.x + b.w), t = fminf(a.y + a.h, b.y + b.h);
  return box(x, y, fmaxf(r - x, 0), fmaxf(t - y, 0));
}
static int inside(Box b, double x, double y) {
  return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}
static float snap(float v) {
  return floorf(v * g_px + 0.5f) / g_px;
}
static void vtx(float x, float y, uint32_t c, float a) {
  if (g_nv == g_cv) g_v = xrealloc(g_v, sizeof(Vtx) * (size_t)(g_cv = g_cv ? g_cv * 2 : 4096));
  Vtx *v = &g_v[g_nv++];
  v->x = x;
  v->y = y;
  v->r = (float)((c >> 16) & 255) / 255;
  v->g = (float)((c >> 8) & 255) / 255;
  v->b = (float)(c & 255) / 255;
  v->a = a;
  v->u = v->v = -1;
}
static void quad(float x0, float y0, float a0, float x1, float y1, float a1, float x2, float y2, float a2, float x3, float y3, float a3, uint32_t c) {
  if (F.on) {
    if (a0 <= 0 || a1 <= 0 || a2 <= 0 || a3 <= 0) return;      /* the soft edges are for pixels */
    pdf_look(c, a0);
    if (y0 == y1 && x1 == x2 && y2 == y3 && x3 == x0) buf_fmt(&F.c, "%.2f %.2f %.2f %.2f re f\n", x0, y0, x1 - x0, y2 - y1);
    else buf_fmt(&F.c, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %.2f %.2f l f\n", x0, y0, x1, y1, x2, y2, x3, y3);
    return;
  }
  vtx(x0, y0, c, a0);
  vtx(x1, y1, c, a1);
  vtx(x2, y2, c, a2);
  vtx(x0, y0, c, a0);
  vtx(x2, y2, c, a2);
  vtx(x3, y3, c, a3);
}
static void rect(float x, float y, float w, float h, uint32_t c, float a) {
  if (w > 0 && h > 0) quad(x, y, a, x + w, y, a, x + w, y + h, a, x, y + h, a, c);
}
static void rect_s(float x, float y, float w, float h, uint32_t c, float a) {
  float X = snap(x), Y = snap(y);
  rect(X, Y, snap(x + w) - X, snap(y + h) - Y, c, a);
}
static void frame(float x, float y, float w, float h, float t, uint32_t c, float a) {
  rect(x, y, w, t, c, a);
  rect(x, y + h - t, w, t, c, a);
  rect(x, y + t, t, h - 2 * t, c, a);
  rect(x + w - t, y + t, t, h - 2 * t, c, a);
}
static void line(float x0, float y0, float x1, float y1, float w, uint32_t c, float a) {
  float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy), f = 0.7f / g_px, h = w / 2;
  if (l < 1e-4f) return;
  float nx = -dy / l, ny = dx / l;
  quad(x0 + nx * h, y0 + ny * h, a, x1 + nx * h, y1 + ny * h, a, x1 - nx * h, y1 - ny * h, a, x0 - nx * h, y0 - ny * h, a, c);
  for (int s = -1; s <= 1; s += 2) quad(x0 + nx * h * s, y0 + ny * h * s, a, x1 + nx * h * s, y1 + ny * h * s, a, x1 + nx * (h + f) * s, y1 + ny * (h + f) * s, 0, x0 + nx * (h + f) * s, y0 + ny * (h + f) * s, 0, c);
}
static void arc(float cx, float cy, float r0, float r1, float a0, float a1, uint32_t c, float a) {  /* ring sector, clockwise from 12 */
  int n = (int)ceilf((a1 - a0) * fmaxf(r1, 4) / 3) + 2;
  float f = 0.7f / g_px;
  if (F.on) {                                                    /* one outline: no seams between the parts */
    pdf_look(c, a);
    for (int i = 0; i <= n; i++) {
      float t = a0 + (a1 - a0) * (float)i / (float)n;
      buf_fmt(&F.c, "%.2f %.2f %c ", cx + sinf(t) * r1, cy - cosf(t) * r1, i ? 'l' : 'm');
    }
    if (r0 <= 0) {
      if (a1 - a0 < 6.283f) buf_fmt(&F.c, "%.2f %.2f l ", cx, cy);
    }
    else for (int i = n; i >= 0; i--) {
        float t = a0 + (a1 - a0) * (float)i / (float)n;
        buf_fmt(&F.c, "%.2f %.2f l ", cx + sinf(t) * r0, cy - cosf(t) * r0);
      }
    buf_str(&F.c, "f\n");
    return;
  }
  for (int i = 0; i < n; i++) {
    float t = a0 + (a1 - a0) * (float)i / (float)n, u = a0 + (a1 - a0) * (float)(i + 1) / (float)n;
    float sx = sinf(t), sy = -cosf(t), ex = sinf(u), ey = -cosf(u);
    quad(cx + sx * r0, cy + sy * r0, a, cx + sx * r1, cy + sy * r1, a, cx + ex * r1, cy + ey * r1, a, cx + ex * r0, cy + ey * r0, a, c);
    quad(cx + sx * r1, cy + sy * r1, a, cx + sx * (r1 + f), cy + sy * (r1 + f), 0, cx + ex * (r1 + f), cy + ey * (r1 + f), 0, cx + ex * r1, cy + ey * r1, a, c);
    if (r0 > f) quad(cx + sx * r0, cy + sy * r0, a, cx + sx * (r0 - f), cy + sy * (r0 - f), 0, cx + ex * (r0 - f), cy + ey * (r0 - f), 0, cx + ex * r0, cy + ey * r0, a, c);
  }
}
static void disc(float x, float y, float r, uint32_t c, float a) {
  arc(x, y, 0, r, 0, 6.2831853f, c, a);
}
/* Letters keep the widths of the font a cell asks for, whether it is installed or not, so that text ends and wraps where
 * it does in other programs. */
#include "../common/fontwidths.h"
static int g_font;                                                 /* of the cell being measured or drawn; as PGlyph.font */
static int font_code(int id, int bold, int italic) {
  static struct {
    int id, look, code;
  } last[64];
  const char *n = font_name(id);
  int k = (id * 4 + bold * 2 + italic) & 63, look = bold * 2 + italic, code = 0;
  if (!id) return 0;
  if (last[k].id == id && last[k].look == look) return last[k].code;
  if (!strncmp(n, "HGP", 3)) n = "HGP*";
  for (int i = 0; i < COUNT(FONT_WIDTHS); i++) {
    size_t m = strlen(n);
    if (FONT_WIDTHS[i].look && !(FONT_WIDTHS[i].look == 1 ? bold : italic && !bold)) continue;
    for (const char *p = FONT_WIDTHS[i].name; p; p = strchr(p, '|') ? strchr(p, '|') + 1 : NULL) if (!strncmp(p, n, m) && (!p[m] || p[m] == '|')) code = i + 1;
  }
  if ((unsigned char)*n >= 0x80 || !strncmp(n, "HG", 2) || !strncmp(n, "MS ", 3)) code |= 256;
  else for (int i = 0; !code && i < COUNT(FONT_WIDTHS); i++) if (*FONT_WIDTHS[i].name == '*') code = i + 1;
  last[k].id = id;
  last[k].look = look;
  return last[k].code = code;
}
static int jp_letter(int cp) {                                     /* printing: letters and digits of a Japanese font */
  return F.on && g_font & 256 && g_cjk_font_info_ok && cp >= 32 && cp < 127;
}
static PGlyph letter(int cp, int bold) {
  static PGlyph seen[2048];
  int jp = jp_letter(cp), f = g_font;
  unsigned k = ((unsigned)cp * 31 + (unsigned)f * 7 + (unsigned)bold * 1024 + (unsigned)jp * 512) & 2047;
  PGlyph *q = &seen[k];
  if (q->cp == cp && q->bold == (bold | jp * 2) && q->font == f && q->sx > 0) return *q;
  char u[8];
  u[utf8_put(cp, u)] = 0;
  *q = (PGlyph) {
    cp, bold | jp * 2, f, 0, 0, 1, 0
  };
  if (jp) {
    int a = 0, l;
    stbtt_GetCodepointHMetrics(&g_cjk_font_info, cp, &a, &l);
    q->adv = 1000 * stbtt_ScaleForMappingEmToPixels(&g_cjk_font_info, 1) * (float)a;
  } else q->adv = luna_measure_text(u, 1000, bold);
  if (f & 255) {
    const short *w = FONT_WIDTHS[(f & 255) - 1].w;
    int a = 0, e = 0, fit = FONT_WIDTHS[(f & 255) - 1].fit;
    while (w[e * 3 + 1]) e++;
    while (a < e) {
      int c = (a + e) / 2;
      if ((uint16_t)w[c * 3] < cp) a = c + 1;
      else e = c;
    }
    if ((uint16_t)w[a * 3] == cp && w[a * 3 + 1]) {
      float v = (float)w[a * 3 + 1] / 2.048f, was = q->adv;
      q->dx = (float)w[a * 3 + 2] / 2.048f;
      if (fit && was > v && !w[a * 3 + 2]) q->sx = v / was;
      else if (fit == 1) q->dx = (v - was) / 2;
      q->adv = v;
    }
  }
  return *q;
}
/* How cells place the lines of a font: the pitch, the ascent and descent in em, and how far the middle is moved down, in
 * pixels. Measured, so that cells look the same as in other programs. */
typedef struct {
  const char *name;
  float pitch, asc, desc, mid;
} Lines;
static const Lines *font_lines(int id) {
  static const Lines T[] = {
    { "Meiryo UI", 1.425f, 1.0f, .25f, 1.4f }, { "メイリオ", 1.5f, 1.06f, .3f, 2 }, { "Meiryo", 1.5f, 1.06f, .3f, 2 }, { "AR P", 1.458f, 1.0f, .25f, 1.1f }, { "小塚", 1.26f, .88f, .14f, .8f },
    { "游", 1.3f, .88f, .2f, 1.2f }, { "Yu ", 1.3f, .88f, .2f, 1.2f }, { "Century", 1.25f, 1.0f, .22f, 1.1f }, { "HG", 1.115f, .859f, .145f, .8f }, { "ＤＦ", 1.115f, .859f, .26f, .8f }, { "MS ", 1.115f, .859f, .141f, .8f },
    { "", 1.2f, .93f, .28f, 1.2f }, { "", 1.115f, .859f, .141f, .8f }                /* any other font; any other Japanese one */
  };
  const char *n = font_name(id);
  for (int i = 0; i < COUNT(T) - 2; i++) if (!strncmp(n, T[i].name, strlen(T[i].name))) return &T[i];
  return &T[COUNT(T) - 2 + ((unsigned char)*n >= 0x80)];
}
static float text_w(const char *s, float px, int bold) {
  float w = 0;
  if (!g_font) return luna_measure_text(s, px, bold);
  while (*s) {
    int cp = utf8_next(&s);
    if (cp >= 32) w += letter(cp, bold).adv * px / 1000;
  }
  return w;
}
static int g_italic;
static float g_base = -1e9f;                     /* the baseline of the next text() when it is set, else it is centred */
static Box g_soft;
static int g_soft_on;                           /* clips text without a draw call of its own */
static void glyph(float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1, float base, uint32_t c) {
  float lean = g_italic ? 0.2f : 0;
  if (g_soft_on) {
    Box k = g_soft;
    if (x1 <= k.x || x0 >= k.x + k.w || y1 <= k.y || y0 >= k.y + k.h) return;
    float w = x1 - x0, h = y1 - y0, s = s1 - s0, t = t1 - t0;
    if (y0 < k.y) {
      t0 += t * (k.y - y0) / h;
      y0 = k.y;
    }
    if (y1 > k.y + k.h) {
      t1 -= t * (y1 - k.y - k.h) / h;
      y1 = k.y + k.h;
    }
    if (!g_italic && x0 < k.x) {
      s0 += s * (k.x - x0) / w;
      x0 = k.x;
    }
    if (!g_italic && x1 > k.x + k.w) {
      s1 -= s * (x1 - k.x - k.w) / w;
      x1 = k.x + k.w;
    }
  }
  float a = (base - y0) * lean, b = (base - y1) * lean;
  float q[6][4] = { { x0 + a, y0, s0, t0 }, { x1 + a, y0, s1, t0 }, { x1 + b, y1, s1, t1 }, { x0 + a, y0, s0, t0 }, { x1 + b, y1, s1, t1 }, { x0 + b, y1, s0, t1 } };
  for (int i = 0; i < 6; i++) {
    vtx(q[i][0], q[i][1], c, 1);
    g_v[g_nv - 1].u = q[i][2];
    g_v[g_nv - 1].v = q[i][3];
  }
}
static int pdf_glyph(int cp, int bold) {
  bold |= jp_letter(cp) * 2;
  unsigned k = ((unsigned)cp * 2654435761u >> 9 ^ (unsigned)bold ^ (unsigned)g_font << 2) & 1023;
  for (int i = F.hash[k] - 1; i >= 0; i = F.gl[i].next) if (F.gl[i].cp == cp && F.gl[i].bold == bold && F.gl[i].font == g_font) return i;
  if (F.ngl == F.cgl) F.gl = xrealloc(F.gl, sizeof(PGlyph) * (size_t)(F.cgl = F.cgl ? F.cgl * 2 : 256));
  F.gl[F.ngl] = letter(cp, bold & 1);
  F.gl[F.ngl].next = F.hash[k] - 1;
  return (F.hash[k] = ++F.ngl) - 1;
}
static void pdf_text(const char *s, float x, float y, float h, uint32_t c, float px, int bold) {
  LunaFontMetrics m;
  int font = -1;
  luna_get_font_metrics(px, bold, &m);
  pdf_look(c, 1);
  buf_fmt(&F.c, "BT 1 0 %s -1 %.2f %.2f Tm ", g_italic ? "0.2" : "0", x, g_base > -1e8f ? g_base : y + h / 2 - (m.ascent + m.descent) / 2);
  while (*s) {
    int g = pdf_glyph(utf8_next(&s), bold);
    if (g / 256 != font) {
      buf_fmt(&F.c, "%s/F%d %.2f Tf <", font < 0 ? "" : "> Tj ", g / 256, px);
      font = g / 256;
    }
    buf_fmt(&F.c, "%02X", g & 255);
  }
  buf_str(&F.c, font < 0 ? "ET\n" : "> Tj ET\n");
}
/* One line, vertically centred in h; x is the left edge. Nothing is shortened: clip instead. */
static void text(const char *s, float x, float y, float h, uint32_t c, float px, int bold) {
  float sp = 0;
  while (*s == ' ') {
    sp += text_w(" ", px, bold);
    s++;
  }
  if (!*s) return;
  if (F.on) {
    pdf_text(s, x + sp, y, h, c, px, bold);
    return;
  }
  float base = snap(g_base > -1e8f ? g_base : y + (h - px * 0.72f) / 2 + px * 0.72f), end = g_soft_on ? g_soft.x + g_soft.w : g_clip_on ? g_clip.x + g_clip.w : luna_window_width;
  unsigned gen = g_dyn_generation;
  x += sp;
  while (*s && x < end) {
    int cp = utf8_next(&s), thick = bold && bold_is_synthetic(cp);        /* no bold face has it: widen the strokes */
    if (cp < 32) continue;
    g_font_bold_hint = bold;
    LunaDynGlyph *d = cp == ' ' || cp == 0x3000 ? NULL : dyn_bake_glyph(cp, px);
    PGlyph q = { .sx = 1 };
    if (g_font) q = letter(cp, bold);
    if (d) {
      float x0 = snap(x + d->xoff * q.sx + q.dx * px / 1000), y0 = snap(base + d->yoff), s0 = d->x0 / LUNA_DYN_ATLAS_W, t0 = d->y0 / LUNA_DYN_ATLAS_H, s1 = d->x1 / LUNA_DYN_ATLAS_W, t1 = d->y1 / LUNA_DYN_ATLAS_H;
      for (int k = 0; k <= thick; k++) {
        float e = (float)k * fmaxf(roundf(px / 24 * g_px), 1) / g_px;
        glyph(x0 + e, y0, x0 + e + d->draw_w * q.sx, y0 + d->draw_h, s0, t0, s1, t1, base, c);
      }
    }
    x += g_font ? q.adv * px / 1000 : glyph_metric_advance(cp, px);
    g_font_bold_hint = 0;
  }
  if (gen != g_dyn_generation) {
    g_nv = 0;  /* the atlas was full and started over: draw again */
    mark();
  }
}
/* The bytes that go on one line of width w; returns where the next line starts. */
static int wrap_line(const char *t, float px, int bold, float w, int *show_) {
  float x = 0;
  int brk = 0, i = 0;
  while (t[i] && t[i] != '\n') {
    const char *q = t + i;
    char u[8];
    int cp = utf8_next(&q), e = (int)(q - t);
    snprintf(u, sizeof u, "%.*s", e - i, t + i);
    x += text_w(u, px, bold);
    if (x > w && i > 0 && cp != ' ') {
      int at = brk ? brk : i;
      *show_ = at;
      while (t[at] == ' ') at++;
      return at;
    }
    if (cp == ' ' || cp == '-' || cp >= 0x2E80) brk = e;
    i = e;
  }
  *show_ = i;
  return i + (t[i] == '\n');
}
/* ── pictures ────────────────────────────────────────────────────────── */
static struct {
  Blob *b;
  GLuint tex;
} g_tex[64];                  /* a texture per file; the cache holds one use of it */
static GLuint blob_tex(Blob *b) {
  int at = -1, w = 0, h = 0, n;
  for (int i = 0; i < COUNT(g_tex); i++) {
    if (g_tex[i].b == b) return g_tex[i].tex;
    if (g_tex[i].b && g_tex[i].b->ref == 1) {
      glDeleteTextures(1, &g_tex[i].tex);
      blob_unref(g_tex[i].b);
      g_tex[i].b = NULL;
    }
    if (!g_tex[i].b && at < 0) at = i;
  }
  if (at < 0) return 0;
  uint8_t *p = stbi_load_from_memory(b->p, (int)b->n, &w, &h, &n, 4);
  b->ref++;
  g_tex[at].b = b;
  g_tex[at].tex = 0;
  if (!p) return 0;
  while (w > 2048 || h > 2048) {                                 /* half the size is enough for a sheet */
    int W = w > 1 ? w / 2 : 1, H = h > 1 ? h / 2 : 1;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int k = 0; k < 4; k++) {
          int x1 = x * 2 + (w > 1), y1 = y * 2 + (h > 1);
          p[(y * W + x) * 4 + k] = (uint8_t)((p[(y * 2 * w + x * 2) * 4 + k] + p[(y * 2 * w + x1) * 4 + k] + p[(y1 * w + x * 2) * 4 + k] + p[(y1 * w + x1) * 4 + k]) / 4);
        }
    w = W;
    h = H;
  }
  glActiveTexture(GL_TEXTURE0);
  glGenTextures(1, &g_tex[at].tex);
  glBindTexture(GL_TEXTURE_2D, g_tex[at].tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  stbi_image_free(p);
  luna_invalidate_gl_state();
  return g_tex[at].tex;
}
static void draw_tex(GLuint tex, Box b, int up) {                  /* up: the first row of the texture is the lowest */
  static const float q[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
  Vtx v[6];
  flush();
  for (int i = 0; i < 6; i++) v[i] = (Vtx) {
    b.x + q[i][0] * b.w, b.y + q[i][1] * b.h, q[i][0], up ? 1 - q[i][1] : q[i][1], 0, 1, 0, 0
  };
  glUseProgram(g_tprog);
  glUniform2f(g_tres, luna_window_width, luna_window_height);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindVertexArray(g_vao);
  glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_DYNAMIC_DRAW);
  if (up) glDisable(GL_BLEND);
  else {
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  luna_invalidate_gl_state();
  scissor();
}
/* ── geometry ────────────────────────────────────────────────────────── */
#define SBAR 12.0f
static double colx(const Sheet *s, int c) {
  double x = 0;
  int n = c < s->ncols ? c : s->ncols;
  for (int i = 0; i < n; i++) x += col_width(s, i);
  return x + (double)(c - n) * def_width(s);
}
#define rowy row_top
static int col_at(const Sheet *s, double x) {
  int c = 0;
  if (x < 0) return 0;
  for (; c < s->ncols; c++) {
    int w = col_width(s, c);
    if (x < w) return c;
    x -= w;
  }
  c += (int)(x / def_width(s));
  return c < MAX_COLS ? c : MAX_COLS - 1;
}
#define row_at row_at_y
static float head_w(void) {
  int d = snprintf(NULL, 0, "%d", row_at(cur(), cur()->top + 40 / 1.0) + 60);
  return fmaxf(34, 10 + (float)d * 8.0f);
}
static float head_h(void) {
  return 22;
}
static Box cells_box(void) {
  if (F.on) return F.box;
  float w = head_w(), h = head_h();
  return box(g_grid.x + w, g_grid.y + h, fmaxf(g_grid.w - w - SBAR, 10), fmaxf(g_grid.h - h - SBAR, 10));
}
static float sx(const Sheet *s, int c) {
  return cells_box().x + (float)((colx(s, c) - (c >= s->frozen_c ? s->left : 0)) * g_zoom);
}
static float sy(const Sheet *s, int r) {
  return cells_box().y + (float)((rowy(s, r) - (r >= s->frozen_r ? s->top : 0)) * g_zoom);
}
static Box range_box(const Sheet *s, Range g) {
  float x = sx(s, g.c0), y = sy(s, g.r0);
  return box(x, y, (float)(colx(s, g.c1 + 1) - (g.c1 >= s->frozen_c ? s->left : 0)) * g_zoom + cells_box().x - x, (float)(rowy(s, g.r1 + 1) - (g.r1 >= s->frozen_r ? s->top : 0)) * g_zoom + cells_box().y - y);
}
static void hit_cell(double x, double y, int *r, int *c) {
  const Sheet *s = cur();
  Box b = cells_box();
  double ux = (x - b.x) / g_zoom, uy = (y - b.y) / g_zoom;
  *c = col_at(s, ux < colx(s, s->frozen_c) ? ux : ux + s->left);
  *r = row_at(s, uy < rowy(s, s->frozen_r) ? uy : uy + s->top);
}
static void clamp_scroll(Sheet *s) {
  double mx = colx(s, MAX_COLS) - 200, my = rowy(s, MAX_ROWS) - 200;
  s->left = CLAMP(s->left, 0, mx);
  s->top = CLAMP(s->top, 0, my);
}
static void ensure_visible(int r, int c) {
  Sheet *s = cur();
  Box b = cells_box();
  double vw = b.w / g_zoom, vh = b.h / g_zoom, fw = colx(s, s->frozen_c), fh = rowy(s, s->frozen_r);
  if (c >= s->frozen_c) {
    double x = colx(s, c), w = col_width(s, c);
    if (x - s->left < fw) s->left = x - fw;
    else if (x + w - s->left > vw) s->left = fmin(x + w - vw, x - fw);
  }
  if (r >= s->frozen_r) {
    double y = rowy(s, r), h = row_height(s, r);
    if (y - s->top < fh) s->top = y - fh;
    else if (y + h - s->top > vh) s->top = fmin(y + h - vh, y - fh);
  }
  clamp_scroll(s);
}

/* ── selection ───────────────────────────────────────────────────────── */
static int g_chart = -1;                 /* the selected chart, or PIC + the number of a picture */
#define PIC 1000
static Range g_more[32];
static int g_nmore;                       /* selections made before the current one, with Ctrl / Cmd */
static Range norm(int r0, int c0, int r1, int c1) {
  return mk_range(r0 < r1 ? r0 : r1, c0 < c1 ? c0 : c1, r0 > r1 ? r0 : r1, c0 > c1 ? c0 : c1);
}
static Range grow_merges(const Sheet *s, Range g) {
  for (int again = 1; again;) {
    again = 0;
    for (int i = 0; i < s->nmerge; i++) {
      Range m = s->merges[i];
      if (m.r1 < g.r0 || m.r0 > g.r1 || m.c1 < g.c0 || m.c0 > g.c1) continue;
      if (m.r0 < g.r0) {
        g.r0 = m.r0;
        again = 1;
      }
      if (m.r1 > g.r1) {
        g.r1 = m.r1;
        again = 1;
      }
      if (m.c0 < g.c0) {
        g.c0 = m.c0;
        again = 1;
      }
      if (m.c1 > g.c1) {
        g.c1 = m.c1;
        again = 1;
      }
    }
  }
  return g;
}
static Range sel(void) {
  Sheet *s = cur();
  return grow_merges(s, norm(s->cur_r, s->cur_c, s->anc_r, s->anc_c));
}
static int one_cell(Range g) {
  if (g.r0 == g.r1 && g.c0 == g.c1) return 1;
  Range *m = merge_at(cur(), g.r0, g.c0);
  return m && !memcmp(m, &g, sizeof g);
}
static Range used_part(Range g) {        /* whole columns -> their used rows */
  Range u = used_range(cur());
  if (g.r1 > u.r1 && g.r0 == 0 && g.r1 == MAX_ROWS - 1) g.r1 = u.r1 > 0 ? u.r1 : 0;
  if (g.c1 > u.c1 && g.c0 == 0 && g.c1 == MAX_COLS - 1) g.c1 = u.c1 > 0 ? u.c1 : 0;
  return g;
}
static int g_touched, g_painter;
static uint16_t *g_paint_st;
static int g_paint_r, g_paint_c;
static void select_cell(int r, int c, int extend) {
  Sheet *s = cur();
  r = CLAMP(r, 0, MAX_ROWS - 1);
  c = CLAMP(c, 0, MAX_COLS - 1);
  if (!extend) {
    Range *m = merge_at(s, r, c);
    s->cur_r = m ? m->r0 : r;
    s->cur_c = m ? m->c0 : c;
    r = s->cur_r;
    c = s->cur_c;
  }
  s->anc_r = r;
  s->anc_c = c;
  g_chart = -1;
  if (!extend) g_nmore = 0;
  ensure_visible(r, c);
  mark();
}
static void select_range(Range g) {
  Sheet *s = cur();
  s->cur_r = g.r0;
  s->cur_c = g.c0;
  s->anc_r = g.r1;
  s->anc_c = g.c1;
  g_chart = -1;
  g_nmore = 0;
  mark();
}
static Range sel_n(int i) {
  return i < g_nmore ? g_more[i] : sel();  /* 0 .. g_nmore */
}
#define EACH_SEL(g) for (int i_ = 0; i_ <= g_nmore; i_++) for (Range g = sel_n(i_), *once_ = &g; once_; once_ = NULL)
static int next_line(const Sheet *s, int i, int d, int rows) {        /* skips hidden rows / columns */
  int n = i + d, max = rows ? MAX_ROWS : MAX_COLS;
  while (n >= 0 && n < max && !(rows ? row_height(s, n) : col_width(s, n))) n += d;
  return n < 0 || n >= max ? i : n;
}
static int filled(const Sheet *s, int r, int c) {
  const Cell *x = cell_get(s, r, c);
  return x && (x->v.t != T_EMPTY || cell_fml(x));
}
static void move_sel(int dr, int dc, int extend, int jump) {
  Sheet *s = cur();
  int r = extend ? s->anc_r : s->cur_r, c = extend ? s->anc_c : s->cur_c;
  Range *m = !extend ? merge_at(s, r, c) : NULL;
  if (m) {
    if (dr > 0) r = m->r1;
    if (dc > 0) c = m->c1;
  }
  if (jump) {                          /* to the edge of the data */
    Range u = used_range(s);
    int here = filled(s, r, c), nr = r + dr, nc = c + dc;
    int next = nr >= 0 && nc >= 0 && nr < MAX_ROWS && nc < MAX_COLS && filled(s, nr, nc);
    int want = here && next;         /* inside a block: to its end; otherwise to the next block */
    for (;;) {
      nr = r + dr;
      nc = c + dc;
      if (nr < 0 || nc < 0 || nr >= MAX_ROWS || nc >= MAX_COLS) break;
      if ((dr > 0 && r > u.r1) || (dc > 0 && c > u.c1)) {
        if (dr > 0) r = MAX_ROWS - 1;
        else c = MAX_COLS - 1;
        break;
      }
      if (want && !filled(s, nr, nc)) break;
      r = nr;
      c = nc;
      if (!want && filled(s, r, c)) break;
    }
  } else {
    if (dr) r = next_line(s, r, dr, 1);
    if (dc) c = next_line(s, c, dc, 0);
  }
  select_cell(r, c, extend);
}

/* ── changes ─────────────────────────────────────────────────────────── */
static int many_cells(void);
static void change(int full) {
  if (full) doc_begin_full(&D);
  else doc_begin(&D);
}
static void changed(void) {
  doc_end(&D);
  book_recalc(BK);
  g_rev++;
  mark();
}
static int modified(void) {
  return D.serial != D.saved;
}
static double cells_in(Range g) {
  return (double)(g.r1 - g.r0 + 1) * (g.c1 - g.c0 + 1);
}
static int needs_full(Range g) {
  return cells_in(g) > 20000 || (g.r0 == 0 && g.r1 == MAX_ROWS - 1) || (g.c0 == 0 && g.c1 == MAX_COLS - 1);
}
static int many_cells(void) {
  EACH_SEL(g) if (needs_full(g)) return 1;
  return 0;
}
static char g_toast[256];
static double g_toast_until;
static void toast(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_toast, sizeof g_toast, fmt, ap);
  va_end(ap);
  g_toast_until = luna_platform_time() + 3.5;
  g_ui_dirty = 1;
}
static float g_dev = 1;            /* printing: columns and rows count dots of the printer, this many to a pixel */
#define DEV 6.25f                  /* 600 dpi */
static float cell_px(const Style *st) {
  return st->size * 4 / 3 * g_dev;
}
static void autofit_row(int r) {
  Sheet *s = cur();
  float h = (float)def_height(s);
  for (int c = 0; c <= s->maxc; c++) {
    Cell *x = cell_get(s, r, c);
    if (!x || x->v.t == T_EMPTY || merge_at(s, r, c)) continue;
    const Style *st = &BK->styles[x->st];
    float px = cell_px(st), lim = (float)col_width(s, c) - 6, lh = px * (st->font ? font_lines(st->font)->pitch * 1.08f : 1.3f);
    int lines = 1;
    g_font = font_code(st->font, st->bold, st->italic);
    if (x->v.t == T_STR && (st->wrap || strchr(x->v.u.s, '\n'))) {
      int show_;
      lines = 0;
      for (const char *p = x->v.u.s; *p; lines++) p += wrap_line(p, px, st->bold, st->wrap ? lim : 1e9f, &show_);
    }
    h = fmaxf(h, (float)lines * lh + 3);
  }
  g_font = 0;
  row_info(s, r, 1)->h = h > (float)def_height(s) + 0.5f ? (int)ceilf(fminf(h, 400)) : 0;
  s->rows[r].fixed = 0;
  rows_changed(s);
}
/* Rows of an .xlsx whose height was not set by hand are as high as their text needs. */
static void open_rows(Book *b, const char *path) {
  const char *dot = strrchr(path, '.');
  if (!b || !dot || strncasecmp(dot, ".xls", 4) || !dot[4]) return;
  for (int k = 0; k < b->nsheet; k++) {
    Sheet *s = b->sheets[k];
    int any = 0;
    for (int r = 0; r <= s->maxr; r++) {
      const RowInfo *i = r < s->nrows ? &s->rows[r] : NULL;
      if (i && (i->fixed || i->hidden)) continue;
      int h = def_height(s), was = row_height(s, r), given = i && i->h;
      for (int c = 0; c <= s->maxc; c++) {
        Cell *x = cell_get(s, r, c);
        if (!x || !x->st || merge_at(s, r, c)) continue;
        const Style *st = &b->styles[x->st];
        int one = font_row(font_name(st->font), st->size), lines = 1;
        const Rich *k_ = x->v.t == T_STR ? rich_text(st, x->v.u.s) : NULL;
        for (int q = 0; k_ && q < k_->n; q++) if (k_->run[q].size > 0) one = MAX(one, font_row(font_name(k_->run[q].font), k_->run[q].size));
        if (st->rot && x->v.t != T_EMPTY && was > h) h = was;                /* turned text: as the file says */
        if (!one) continue;
        if (st->wrap && x->v.t == T_STR) {
          int show_;
          lines = 0;
          g_font = font_code(st->font, st->bold, st->italic);
          for (const char *p = x->v.u.s; *p; lines++) p += wrap_line(p, cell_px(st), st->bold, (float)col_width(s, c) - 6, &show_);
        }
        if (one * lines > h) h = one * lines;
      }
      if (h > 546) h = 546;
      if (h == was || (given && abs(h - was) < 3)) continue;               /* the file knows better */
      row_info(s, r, 1)->h = h == def_height(s) ? 0 : h;
      s->rows[r].exact = 0;
      any = 1;
    }
    if (any) rows_changed(s);
  }
  g_font = 0;
}
static char g_loaded[1024];                                        /* the last workbook that was opened */
static Book *load_book(const char *path, char *err, size_t cap) {
  snprintf(g_loaded, sizeof g_loaded, "%s", path);
  Book *b = book_load(path, err, cap);
  open_rows(b, path);
  return b;
}
static void autofit_col(int c) {
  Sheet *s = cur();
  float w = 0;
  char t[512];
  for (int r = 0; r <= s->maxr; r++) {
    Cell *x = cell_get(s, r, c);
    if (!x || x->v.t == T_EMPTY || merge_at(s, r, c)) continue;
    const Style *st = &BK->styles[x->st];
    cell_display(s, r, c, t, sizeof t, NULL);
    for (char *p = strtok(t, "\n"); p; p = strtok(NULL, "\n")) w = fmaxf(w, text_w(p, cell_px(st), st->bold) + (float)st->indent * 12);
    if (s->has_filter && r == s->filter.r0) w += 16;
  }
  if (w > 0) col_info(s, c, 1)->w = (int)ceilf(fminf(w + 11, 600));
}

/* ── editing ─────────────────────────────────────────────────────────── */
static struct {
  int on, bar, arrows, r, c, sid;
  char t[32768];
  int n, cur, anc;
  float scroll;
} E;  /* arrows: the arrow keys move inside the text */
static struct {
  int on, at, len, r, c, r2, c2;
} P;             /* the reference being pointed at */
static int g_ac_sel, g_ac_n;
static char g_ac[10][64];
static double g_blink;

static void ed_changed(void) {
  E.t[E.n] = 0;
  g_blink = g_now;
  g_ac_sel = 0;
  mark();
}
static void ed_delete(int a, int b) {
  memmove(E.t + a, E.t + b, (size_t)(E.n - b) + 1);
  E.n -= b - a;
  E.cur = E.anc = a;
}
static void ed_insert(const char *s) {
  int n = (int)strlen(s);
  if (E.cur != E.anc) ed_delete(E.cur < E.anc ? E.cur : E.anc, E.cur > E.anc ? E.cur : E.anc);
  if (E.n + n >= (int)sizeof E.t - 1) return;
  memmove(E.t + E.cur + n, E.t + E.cur, (size_t)(E.n - E.cur) + 1);
  memcpy(E.t + E.cur, s, (size_t)n);
  E.n += n;
  E.cur += n;
  E.anc = E.cur;
  ed_changed();
}
static int ed_prev(int i) {
  if (i > 0) i--;
  while (i > 0 && (E.t[i] & 0xC0) == 0x80) i--;
  return i;
}
static int ed_next(int i) {
  if (i < E.n) i++;
  while (i < E.n && (E.t[i] & 0xC0) == 0x80) i++;
  return i;
}
static void ime_place(void);
#define PROTECTED "This sheet is protected. Data > Protect sheet removes the protection."
static int allowed(int what) {
  Sheet *s = cur();
  if (!s->prot.on || (what >= 0 && !(s->prot.deny >> what & 1))) return 1;
  toast("%s", tr(PROTECTED));
  return 0;
}
static void edit_begin(const char *text_, int arrows) {          /* text_ NULL keeps the content */
  Sheet *s = cur();
  if (E.on) return;
  if (g_chart >= 0) return;
  if (cells_locked(s, mk_range(s->cur_r, s->cur_c, s->cur_r, s->cur_c)) && !allowed(-1)) return;
  E.on = 1;
  E.bar = 0;
  E.arrows = arrows;
  E.r = s->cur_r;
  E.c = s->cur_c;
  E.sid = s->id;
  E.scroll = 0;
  Cell *x = cell_get(s, E.r, E.c);
  if (x && x->flags & CF_SPILLED && !text_) {
    E.t[0] = 0;
  }
  else if (text_) snprintf(E.t, sizeof E.t, "%s", text_);
  else {
    char *t = cell_edit_text(s, E.r, E.c);
    snprintf(E.t, sizeof E.t, "%s", t);
    free(t);
  }
  E.n = E.cur = E.anc = (int)strlen(E.t);
  P.on = 0;
  ensure_visible(E.r, E.c);
  ed_changed();
  if (g_touched) ime_place();            /* browsers open the keyboard only inside the touch event */
}
static void edit_cancel(void) {
  if (!E.on) return;
  Sheet *s = book_sheet_id(BK, E.sid);
  if (s && s != cur()) for (int i = 0; i < BK->nsheet; i++) if (BK->sheets[i] == s) BK->active = i;
  E.on = 0;
  P.on = 0;
  mark();
}
static void dlg_message(int kind, const char *title, const char *msg, const char *mid);
enum { DL_NONE, DL_INFO, DL_SAVE, DL_LOST, DL_DELSHEET, DL_COND, DL_FORMAT, DL_RENAME, DL_NAME, DL_COLW, DL_ROWH, DL_CHART, DL_FILES, DL_FILTER, DL_NOTE, DL_LINK, DL_VALID, DL_KEEP, DL_TABLE, DL_PAGE, DL_PIVOT, DL_PROTECT };
static int edit_commit(void) {           /* 0: the formula is wrong, editing goes on */
  if (!E.on) return 1;
  Sheet *s = book_sheet_id(BK, E.sid);
  if (!s) {
    E.on = 0;
    return 1;
  }
  if (E.t[0] == '=' && E.n > 1) {
    const char *err = formula_check(E.t + 1);
    for (int i = 0; err && i < 6 && E.n < (int)sizeof E.t - 2; i++) {   /* close open brackets */
      E.t[E.n++] = ')';
      E.t[E.n] = 0;
      if (!formula_check(E.t + 1)) err = NULL;
      else if (i == 5) {
        E.n -= 6;
        E.t[E.n] = 0;
      }
    }
    if (err) {
      toast("%s%s", tr("The formula has an error: "), err);
      E.arrows = 1;
      return 0;
    }
  }
  char *old = cell_edit_text(s, E.r, E.c);
  int same = !strcmp(old, E.t);
  free(old);
  edit_cancel();
  if (same) return 1;
  int grow = *E.t && !s->prot.on ? table_would_grow(s, E.r, E.c) : 0;
  Table *tb = table_at(s, E.r, E.c);
  int title = tb && tb->header && E.r == tb->g.r0;
  char from[256] = "", to[256];
  if (title) table_col_name(s, tb, E.c, from, sizeof from);
  change(grow || title);
  cell_set_input(s, E.r, E.c, E.t);
  if (grow) {
    Range was = s->tables[grow - 1].g;
    int fl = s->has_filter && !memcmp(&s->filter, &was, sizeof was);
    table_grow(s, grow, E.r, E.c);
    if (fl) s->filter = s->tables[grow - 1].g;
  }
  if (title) {
    tb = table_at(s, E.r, E.c);
    table_col_name(s, tb, E.c, to, sizeof to);
    table_header_changed(s, tb, from, to);
  }
  if (strchr(E.t, '\n') && E.t[0] != '=') {
    Style st = *cell_style(s, E.r, E.c);
    st.wrap = 1;
    cell_set_style(s, E.r, E.c, &st);
  }
  const Style *st = cell_style(s, E.r, E.c);
  int own = E.r < s->nrows && s->rows[E.r].h;
  if (st->wrap && !own) autofit_row(E.r);
  changed();
  const Valid *v = *E.t ? valid_at(s, E.r, E.c) : NULL;
  if (v && !valid_ok(s, v, E.r, E.c) && v->level < 3) {
    const char *t = v->error && *v->error ? v->error : tr("This value is not allowed in this cell.");
    if (v->level == 2) toast("%s", t);
    else if (v->level == 1) dlg_message(DL_KEEP, "Keep this value?", t, NULL);
    else {
      toast("%s", t);
      doc_drop(&D);
      g_rev++;
      E.on = E.arrows = 1;
      E.anc = 0;
      E.cur = E.n;
      mark();
      return 0;
    }
  }
  return 1;
}
/* May a reference go in at the caret? */
static int can_point(void) {
  if (!E.on || E.t[0] != '=' || E.cur != E.anc) return 0;
  if (P.on) return 1;
  int i = E.cur, q = 0;
  for (int k = 0; k < i; k++) if (E.t[k] == '"') q = !q;
  if (q) return 0;
  while (i > 0 && E.t[i - 1] == ' ') i--;
  return i > 0 && strchr("=(,+-*/^&<>:;{", E.t[i - 1]) != NULL;
}
static void point_at(int r, int c, int r2, int c2) {
  Sheet *s = cur();
  char t[256], q[160] = "";
  static const uint8_t rel[4] = { 0 };
  int kind = r == 0 && r2 == MAX_ROWS - 1 ? 3 : c == 0 && c2 == MAX_COLS - 1 ? 4 : r == r2 && c == c2 ? 1 : 2;
  if (!P.on) {
    P.on = 1;
    P.at = E.cur;
    P.len = 0;
  }
  P.r = r;
  P.c = c;
  P.r2 = r2;
  P.c2 = c2;
  ref_text(t, sizeof t, norm(r, c, r2, c2), rel, kind);
  if (s->id != E.sid) {
    sheet_quote(s->name, q, sizeof q - 1);
    strcat(q, "!");
  }
  ed_delete(P.at, P.at + P.len);
  ed_insert(q);
  ed_insert(t);
  P.len = E.cur - P.at;
  ensure_visible(r2, c2);
}
/* the word before the caret, when a function or name can stand there */
static int ed_word(char *o, int cap) {
  int i = E.cur, q = 0;
  if (!E.on || E.t[0] != '=' || E.cur != E.anc || P.on) return -1;
  for (int k = 0; k < i; k++) if (E.t[k] == '"') q = !q;
  if (q) return -1;
  while (i > 0 && (isalnum((unsigned char)E.t[i - 1]) || E.t[i - 1] == '.' || E.t[i - 1] == '_')) i--;
  if (E.cur < E.n && isalnum((unsigned char)E.t[E.cur])) return -1;
  if (i == E.cur || E.cur - i >= cap || !isalpha((unsigned char)E.t[i])) return -1;
  snprintf(o, (size_t)cap, "%.*s", E.cur - i, E.t + i);
  return i;
}
static void ac_find(void) {
  char w[64];
  g_ac_n = 0;
  if (ed_word(w, sizeof w) < 0) return;
  size_t n = strlen(w);
  for (int i = 0; i < BK->nname && g_ac_n < 3; i++) if (!strncasecmp(BK->names[i].name, w, n) && strlen(BK->names[i].name) > n) snprintf(g_ac[g_ac_n++], 64, "%s", BK->names[i].name);
  for (int i = 0; i < BK->nsheet; i++) for (int k = 0; k < BK->sheets[i]->ntable && g_ac_n < 5; k++) if (!strncasecmp(BK->sheets[i]->tables[k].name, w, n) && strlen(BK->sheets[i]->tables[k].name) > n) snprintf(g_ac[g_ac_n++], 64, "%s", BK->sheets[i]->tables[k].name);
  for (int pass = 0; pass < 2; pass++) for (int i = 0; i < func_count() && g_ac_n < 9; i++) {
      const char *f = func_name(i);
      if (!strncasecmp(f, w, n) && (strlen(f) == n) == (pass == 0)) snprintf(g_ac[g_ac_n++], 64, "%s(", f);
    }
}
static void ac_accept(void) {
  char w[64];
  int at = ed_word(w, sizeof w);
  if (at < 0 || !g_ac_n) return;
  ed_delete(at, E.cur);
  ed_insert(g_ac[g_ac_sel]);
}

/* ── conditional formats, prepared per rule ──────────────────────────── */
typedef struct {
  double min, max, mid, avg, lim, *v;
  int n;
  char **s;
  int ns;
} CStat;
static CStat *g_cs;
static int g_ncs, g_cs_rev, g_cs_sid;
static int cmp_d(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}
static int cmp_s(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}
static void cond_prepare(Sheet *s) {
  if (g_cs_rev == g_rev && g_cs_sid == s->id && g_ncs == s->ncond) return;
  for (int i = 0; i < g_ncs; i++) {
    free(g_cs[i].v);
    for (int k = 0; k < g_cs[i].ns; k++) free(g_cs[i].s[k]);
    free(g_cs[i].s);
  }
  free(g_cs);
  g_ncs = s->ncond;
  g_cs_rev = g_rev;
  g_cs_sid = s->id;
  g_cs = xcalloc((size_t)g_ncs, sizeof(CStat));
  for (int i = 0; i < g_ncs; i++) {
    CondRule *k = &s->conds[i];
    CStat *q = &g_cs[i];
    if (k->type < CR_DUPLICATE || k->type == CR_FORMULA) continue;
    int dup = k->type == CR_DUPLICATE || k->type == CR_UNIQUE, cap = 0;
    double sum = 0;
    for (int r = k->g.r0; r <= k->g.r1 && r <= s->maxr; r++) for (int c = k->g.c0; c <= k->g.c1 && c <= s->maxc; c++) {
        Cell *x = cell_get(s, r, c);
        if (!x || x->v.t == T_EMPTY) continue;
        if (dup) {
          char t[256];
          if (q->ns == cap) q->s = xrealloc(q->s, sizeof(char *) * (size_t)(cap = cap ? cap * 2 : 64));
          cell_display(s, r, c, t, sizeof t, NULL);
          for (char *p = t; *p; p++) *p = (char)tolower((unsigned char)*p);
          q->s[q->ns++] = xstrdup(t);
        } else if (x->v.t == T_NUM) {
          if (q->n == cap) q->v = xrealloc(q->v, sizeof(double) * (size_t)(cap = cap ? cap * 2 : 64));
          q->v[q->n++] = x->v.u.n;
          sum += x->v.u.n;
        }
      }
    if (dup) {
      if (q->ns) qsort(q->s, (size_t)q->ns, sizeof(char *), cmp_s);
      continue;
    }
    if (!q->n) continue;
    qsort(q->v, (size_t)q->n, sizeof(double), cmp_d);
    q->min = q->v[0];
    q->max = q->v[q->n - 1];
    q->mid = q->v[q->n / 2];
    q->avg = sum / q->n;
    int rk = k->rank < 0 ? (int)(-k->rank / 100.0 * q->n) : k->rank;
    rk = CLAMP(rk, 1, q->n);
    q->lim = k->type == CR_TOP ? q->v[q->n - rk] : q->v[rk - 1];
  }
}
static uint32_t mix(uint32_t a, uint32_t b, double t) {
  uint32_t o = 0;
  for (int i = 0; i < 24; i += 8) o |= (uint32_t)((double)((a >> i) & 255) * (1 - t) + (double)((b >> i) & 255) * t + 0.5) << i;
  return o;
}
typedef struct {
  uint32_t fill, color, bar;
  float frac;
  int icon;
} Look;
static void cond_look(Sheet *s, int r, int c, const Cell *x, Look *o) {
  for (int i = s->ncond - 1; i >= 0; i--) {                       /* the first rule wins: painted last */
    CondRule *k = &s->conds[i];
    CStat *q = &g_cs[i];
    if (!in_range(k->g, r, c)) continue;
    int hit = 0, num = x && x->v.t == T_NUM;
    double v = num ? x->v.u.n : 0;
    if (k->type <= CR_BETWEEN || k->type == CR_FORMULA) {
      char f[400];
      if (k->type != CR_FORMULA && (!x || x->v.t == T_EMPTY)) continue;
      char *a = formula_shift(k->f1, r - k->g.r0, c - k->g.c0), *b = k->type == CR_BETWEEN ? formula_shift(k->f2, r - k->g.r0, c - k->g.c0) : NULL;
      char me[32];
      static const uint8_t rel[4] = { 0 };
      static const char *const op[] = { ">", "<", ">=", "<=", "=", "<>" };
      ref_text(me, sizeof me, mk_range(r, c, r, c), rel, 1);
      if (k->type == CR_FORMULA) snprintf(f, sizeof f, "%s", a);
      else if (b) snprintf(f, sizeof f, "AND(%s>=%s,%s<=%s)", me, a, me, b);
      else snprintf(f, sizeof f, "%s%s(%s)", me, op[k->type], a);
      Val t = book_eval(BK, s, r, c, f);
      hit = (t.t == T_BOOL || t.t == T_NUM) && t.u.n != 0;
      free(a);
      free(b);
    } else if (k->type == CR_CONTAINS) {
      char t[512];
      cell_display(s, r, c, t, sizeof t, NULL);
      size_t n = strlen(k->f1);
      for (char *p = t; *p && !hit; p++) hit = !strncasecmp(p, k->f1, n);
    } else if (k->type == CR_DUPLICATE || k->type == CR_UNIQUE) {
      char t[256], *p = t;
      if (!x || x->v.t == T_EMPTY) continue;
      cell_display(s, r, c, t, sizeof t, NULL);
      for (char *z = t; *z; z++) *z = (char)tolower((unsigned char)*z);
      char **f = q->ns ? bsearch(&p, q->s, (size_t)q->ns, sizeof(char *), cmp_s) : NULL;
      int many = f && ((f > q->s && !strcmp(f[-1], t)) || (f + 1 < q->s + q->ns && !strcmp(f[1], t)));
      hit = many == (k->type == CR_DUPLICATE);
    } else if (!num) continue;
    else if (k->type == CR_TOP) hit = v >= q->lim;
    else if (k->type == CR_BOTTOM) hit = v <= q->lim;
    else if (k->type == CR_ABOVE) hit = v > q->avg;
    else if (k->type == CR_BELOW) hit = v < q->avg;
    else if (k->type == CR_BAR) {
      double lo = q->min < 0 ? q->min : 0;
      o->bar = k->fill;
      o->frac = q->max > lo ? (float)((v - lo) / (q->max - lo)) : 0;
    }
    else if (k->type == CR_SCALE) {
      double span = q->max - q->min;
      if (k->nscale == 3) o->fill = v <= q->mid ? mix(k->scale[0], k->scale[1], q->mid > q->min ? (v - q->min) / (q->mid - q->min) : 1) : mix(k->scale[1], k->scale[2], (v - q->mid) / (q->max - q->mid));
      else o->fill = mix(k->scale[0], k->scale[1], span > 0 ? (v - q->min) / span : 0);
    } else if (k->type == CR_ICONS) {
      double t = q->max > q->min ? (v - q->min) / (q->max - q->min) : 1;
      o->icon = t >= 0.67 ? 3 : t >= 0.33 ? 2 : 1;
    }
    if (hit) {
      if (k->fill != NO_COLOR) o->fill = k->fill;
      if (k->color != NO_COLOR) o->color = k->color;
    }
  }
}

/* ── the grid ────────────────────────────────────────────────────────── */
typedef struct {
  int r, c;
  float x, y, w, h, tx, tw, cx0, cx1, px;
  char *t;
  const Style *st;
  Look k;
  uint32_t color, fill, edge;
  int bold;
  uint8_t wide;                /* merged cells */
  const Rich *rich;
} Item;
static Item *g_it;
static int g_nit, g_cit;
static char *g_pool;
static size_t g_npool, g_cpool;
typedef struct {
  int i;
  float p, s;
} Span;                        /* a visible column or row */
static Span g_cols[4096], g_rows[4096];
static int g_nc, g_nr;
static int lum(uint32_t c) {
  return (int)(((c >> 16) & 255) * 30 + ((c >> 8) & 255) * 59 + (c & 255) * 11) / 100;
}

/* The part from..to of a text whose letters have several looks; returns its width. z: pixels on the screen to a pixel at 100 %. */
static float rich_line(const Rich *k, const Style *st, int from, int to, float x, float y, float lh, float z, uint32_t c, int draw) {
  float x0 = x, base = g_base;
  int len = (int)strlen(k->text);
  if (to > len) to = len;
  for (int i = -1; i < k->n; i++) {
    const Run *r = i < 0 ? NULL : &k->run[i];
    int a = r ? r->at : 0, e = i + 1 < k->n ? k->run[i + 1].at : len;
    char q[4096];
    if (a < from) a = from;
    if (e > to) e = to;
    if (e <= a) continue;
    Style p = *st;
    if (r && r->size > 0) {
      p.size = r->raise ? r->size * .67f : r->size;
      p.bold = r->bold;
      p.italic = r->italic;
      p.font = r->font;
    }
    float px = cell_px(&p) * z, w;
    snprintf(q, sizeof q, "%.*s", e - a, k->text + a);
    g_font = font_code(p.font, p.bold, p.italic);
    w = text_w(q, px, p.bold);
    if (draw) {
      uint32_t u = r && r->color != NO_COLOR ? r->color : c;
      g_italic = p.italic;
      g_base = base - (r && r->raise ? (r->raise == 1 ? .4f : -.15f) * px : 0);
      text(q, x, y, lh, u, px, p.bold);
      if (r && r->underline) rect_s(x, g_base + 2 * z * g_dev, w, fmaxf(1, px / 14), u, 1);
      if (r && r->strike) rect_s(x, g_base - px * .3f, w, fmaxf(1, px / 14), u, 1);
    }
    x += w;
  }
  g_base = base;
  g_italic = 0;
  g_font = 0;
  return x - x0;
}
static void add_item(Sheet *s, int r, int c, float x, float y, float w, float h, int merged, float lim0, float lim1) {
  const Cell *cl = cell_get(s, r, c);
  int id = cl ? cl->st : cell_style_id(s, r, c);
  uint32_t tf = NO_COLOR, tc = NO_COLOR;
  int tb = 0, te = 0, tab = s->ntable ? table_look(s, r, c, &tf, &tc, &tb, &te) : 0;
  if (!cl && !id && !s->ncond && !tab && !merged) return;
  Look k = { NO_COLOR, NO_COLOR, NO_COLOR, 0, 0 };
  if (s->ncond) cond_look(s, r, c, cl, &k);
  int has = cl && cl->v.t != T_EMPTY;
  if (!has && !id && k.fill == NO_COLOR && !tab && !merged) return;
  if (g_nit == g_cit) g_it = xrealloc(g_it, sizeof(Item) * (size_t)(g_cit = g_cit ? g_cit * 2 : 1024));
  Item *t = &g_it[g_nit++];
  memset(t, 0, sizeof *t);
  t->r = r;
  t->c = c;
  t->x = x;
  t->y = y;
  t->w = w;
  t->h = h;
  t->st = &BK->styles[id];
  t->wide = (uint8_t)merged;
  t->k = k;
  if (g_dark && tf != NO_COLOR && tc == NO_COLOR) tf = mix(tf, TH->bg, 0.82);
  t->fill = k.fill != NO_COLOR ? k.fill : t->st->fill != NO_COLOR ? t->st->fill : tf;
  t->bold = t->st->bold || tb;
  t->edge = tab ? (g_dark ? mix((uint32_t)te, TH->bg, 0.6) : (uint32_t)te) : NO_COLOR;
  if (!has) return;
  char b[4096];
  uint32_t col = NO_COLOR;
  cell_display(s, r, c, b, sizeof b, &col);
  const Style *st = t->st;
  float one = g_zoom * g_dev, px = cell_px(st) * g_zoom, pad = 3 * one, ind = (float)st->indent * 12 * one;
  int num = cl->v.t == T_NUM, wrap = st->wrap || st->halign == HA_SPREAD || (cl->v.t == T_STR && strchr(b, '\n'));
  int al = st->halign ? st->halign : num ? HA_RIGHT : cl->v.t == T_BOOL || cl->v.t == T_ERR ? HA_CENTER : HA_LEFT;
  g_font = font_code(st->font, t->bold, st->italic);
  float tw = wrap ? w : text_w(b, px, t->bold);
  t->rich = st->rich && cl->v.t == T_STR ? rich_text(st, b) : NULL;
  if (t->rich && !wrap) tw = rich_line(t->rich, st, 0, 1 << 30, 0, 0, 0, g_zoom, 0, 0);
  if (st->shrink && !wrap && tw > w - 2 * pad && w > 2 * pad) {     /* made smaller until it fits */
    px *= (w - 2 * pad) / tw;
    tw = w - 2 * pad;
  }
  t->px = px;
  if (num && !wrap && !st->rot && tw > w - pad) {                            /* does not fit: fewer digits or #### */
    if (!*st->fmt) for (int d = 9; d >= 0 && tw > w - pad; d--) {
        snprintf(b, sizeof b, "%.*g", d + 1, cl->v.u.n);
        if (fabs(cl->v.u.n) < 1e10 && strchr(b, 'e')) break;
        tw = text_w(b, px, t->bold);
      }
    if (tw > w - pad || strchr(b, 'e')) {
      int n = (int)((w - pad) / fmaxf(text_w("#", px, t->bold), 1));
      n = CLAMP(n, 0, 200);
      memset(b, '#', (size_t)n);
      b[n] = 0;
      tw = text_w(b, px, t->bold);
    }
  }
  g_font = 0;
  size_t n = strlen(b) + 1;
  if (g_npool + n > g_cpool) return;
  t->t = memcpy(g_pool + g_npool, b, n);
  g_npool += n;
  t->color = k.color != NO_COLOR ? k.color : col != NO_COLOR ? col : st->color != NO_COLOR ? st->color : tc;
  t->tw = tw;
  t->tx = al == HA_RIGHT ? x + w - pad - tw - ind : al == HA_CENTER ? x + (w - tw) / 2 : x + pad + ind;
  t->cx0 = x;
  t->cx1 = x + w;
  if (!num && !wrap && !merged && !st->rot && cl->v.t == T_STR) {            /* text runs over empty neighbours */
    for (int q = c + 1; t->cx1 < t->tx + tw && t->cx1 < lim1 && q < MAX_COLS && !filled(s, r, q) && !merge_at(s, r, q); q++) t->cx1 += (float)col_width(s, q) * g_zoom;
    for (int q = c - 1; t->cx0 > t->tx && t->cx0 > lim0 && q >= 0 && !filled(s, r, q) && !merge_at(s, r, q); q--) t->cx0 -= (float)col_width(s, q) * g_zoom;
  }
}
static void spans(Sheet *s, int rows, Box b) {
  Span *o = rows ? g_rows : g_cols;
  int n = 0, fz = rows ? s->frozen_r : s->frozen_c, max = rows ? MAX_ROWS : MAX_COLS;
  float p = rows ? b.y : b.x, end = p + (rows ? b.h : b.w);
  for (int i = 0; i < fz && p < end && n < 4096; i++) {
    float z = (float)(rows ? row_height(s, i) : col_width(s, i)) * g_zoom;
    if (z > 0) o[n++] = (Span) {
      i, p, z
    };
    p += z;
  }
  double off = rows ? s->top + rowy(s, fz) : s->left + colx(s, fz);
  int i = rows ? row_at(s, off) : col_at(s, off);
  if (i < fz) i = fz;
  float first = p;
  p += (float)((rows ? rowy(s, i) : colx(s, i)) - off) * g_zoom;
  (void)first;
  for (; i < max && p < end && n < 4096; i++) {
    float z = (float)(rows ? row_height(s, i) : col_width(s, i)) * g_zoom;
    if (z > 0) o[n++] = (Span) {
      i, p, z
    };
    p += z;
  }
  if (rows) g_nr = n;
  else g_nc = n;
}
static void build_items(Sheet *s) {
  Box b = cells_box();
  if (!g_pool) g_pool = xmalloc(g_cpool = 1 << 21);
  g_nit = 0;
  g_npool = 0;
  spans(s, 0, b);
  spans(s, 1, b);
  cond_prepare(s);
  for (int j = 0; j < g_nr; j++) {
    int r = g_rows[j].i;
    int first = 0;
    while (first < g_nc && g_cols[first].i < s->frozen_c) first++;
    if (first < g_nc) for (int c = g_cols[first].i - 1, k = 0; c >= s->frozen_c && k < 40; c--, k++) if (filled(s, r, c)) {   /* long text from the left */
          if (!merge_at(s, r, c)) add_item(s, r, c, sx(s, c), g_rows[j].p, (float)col_width(s, c) * g_zoom, g_rows[j].s, 0, b.x, b.x + b.w);
          break;
        }
    for (int i = 0; i < g_nc; i++) if (!s->nmerge || !merge_at(s, r, g_cols[i].i)) add_item(s, r, g_cols[i].i, g_cols[i].p, g_rows[j].p, g_cols[i].s, g_rows[j].s, 0, b.x, b.x + b.w);
  }
  for (int i = 0; i < s->nmerge; i++) {
    Box m = range_box(s, s->merges[i]), v = isect(m, b);
    if (v.w > 0 && v.h > 0) add_item(s, s->merges[i].r0, s->merges[i].c0, m.x, m.y, m.w, m.h, 1, m.x, m.x + m.w);
  }
}
static Box pane_box(Sheet *s, int r, int c) {                      /* the part of the grid that may show this cell */
  Box b = cells_box();
  float fw = (float)colx(s, s->frozen_c) * g_zoom, fh = (float)rowy(s, s->frozen_r) * g_zoom;
  return box(c < s->frozen_c ? b.x : b.x + fw, r < s->frozen_r ? b.y : b.y + fh, c < s->frozen_c ? fw : b.w - fw, r < s->frozen_r ? fh : b.h - fh);
}
static void paper_line(int hz, float x0, float y0, float x1, float y1, float t, uint32_t c) {
  if (hz) rect(x0, y0, x1 - x0 + t, t, c, 1);
  else rect(x0, y0, t, y1 - y0 + t, c, 1);
}
/* Broken lines: the strokes and gaps in points, as printed. */
static const float g_dash[BS_COUNT][6] = {
  [BS_DOTTED] = { .48f, .48f }, [BS_DASHED] = { 3, 1 }, [BS_MDASHED] = { 9, 3 }, [BS_DASHDOT] = { 9, 3, 3, 3 }, [BS_MDASHDOT] = { 9, 3, 3, 3 }, [BS_SLANT] = { 9, 3, 3, 3 },
  [BS_DASHDOTDOT] = { 9, 3, 3, 3, 3, 3 }, [BS_MDASHDOTDOT] = { 9, 3, 3, 3, 3, 3 }
};
static int border_eighths(int st) {                                /* the width of a line; 8 = thin */
  return st == BS_HAIR ? 2 : st == BS_THICK ? 24 : st == BS_MEDIUM || st == BS_MDASHED || st == BS_MDASHDOT || st == BS_MDASHDOTDOT || st == BS_SLANT ? 16 : 8;
}
static void border(float x0, float y0, float x1, float y1, int st, uint32_t c) {
  int hz = y0 == y1;
  const float *dash = g_dash[st % BS_COUNT];
  if (F.on) {                                                    /* whole dots, from the edge of the cell on */
    float one = g_zoom * g_dev / DEV, d = 1 / DEV;
    float thin = fmaxf(floorf(8 * one * DEV + .5f), 1) * d;
    float t = fmaxf(floorf((float)border_eighths(st) * one * DEV + .5f), 1) * d;
    if (*dash) {                                                 /* a stroke along the middle; the pattern counts from the edge of the page */
      float k = g_zoom * g_dev / .75f, all = 0, h = thin / 2, a = hz ? x0 + h : y0 + h, e = hz ? x1 + h : y1 + h, q = hz ? y0 + h : x0 + h;
      pdf_look(c, 1);
      buf_fmt(&F.c, "%.3f w [", t);
      for (int i = 0; i < 6 && dash[i] > 0; i++) {
        buf_fmt(&F.c, "%.3f ", dash[i] * k);
        all += dash[i] * k;
      }
      buf_fmt(&F.c, "] %.3f d ", fmodf(a + (hz ? .16f : -.64f) + all, all));
      if (hz) buf_fmt(&F.c, "%.2f %.2f m %.2f %.2f l S [] 0 d\n", a, q, e, q);
      else buf_fmt(&F.c, "%.2f %.2f m %.2f %.2f l S [] 0 d\n", q, a, q, e);
      return;
    }
    if (hz) y0 = y1 = y0 + (thin - t) / 2;                       /* wider lines grow to both sides */
    else x0 = x1 = x0 + (thin - t) / 2;
    if (st == BS_DOUBLE) {
      paper_line(hz, x0, y0 - t, x1, y1 - t, t, c);
      paper_line(hz, x0, y0 + t, x1, y1 + t, t, c);
    }
    else paper_line(hz, x0, y0, x1, y1, t, c);
    return;
  }
  float p = 1 / g_px, w = st == BS_HAIR ? p : (float)border_eighths(st) / 8;
  if (w < p) w = p;
  float a = hz ? snap(y0 - w / 2) : snap(x0 - w / 2);
  if (*dash) {
    int i = 0;
    for (float q = hz ? x0 : y0, e = hz ? x1 : y1; q < e; i = i < 5 && dash[i + 1] > 0 ? i + 1 : 0) {
      float l = st == BS_DOTTED ? fmaxf(p, 1) : dash[i] == 1 ? 2 : dash[i], n = fminf(l, e - q);
      if (i & 1) ;
      else if (hz) rect(q, a, n, w, c, 1);
      else rect(a, q, w, n, c, 1);
      q += l;
    }
  }
  else if (st == BS_DOUBLE) for (int k = -1; k <= 1; k += 2) {
      if (hz) rect_s(x0, y0 + (float)k * 1.2f - p / 2, x1 - x0, p, c, 1);
      else rect_s(x0 + (float)k * 1.2f - p / 2, y0, p, y1 - y0, c, 1);
    }
  else if (hz) rect(x0 - w / 2, a, x1 - x0 + w, w, c, 1);
  else rect(a, y0 - w / 2, w, y1 - y0 + w, c, 1);
}
/* Everything drawn between turn() and turned() is turned to the left around x, y. */
static struct {
  float x, y, a;
  int nv, gs, clip;
  uint32_t col;
} g_turn;
static void turn(float x, float y, float a) {
  g_turn.x = x;
  g_turn.y = y;
  g_turn.a = a;
  g_turn.nv = g_nv;
  g_turn.clip = g_clip_on;
  if (!F.on) {
    g_clip_on = 0;                                                /* text() would stop at its right edge */
    return;
  }
  float c = cosf(a), s = sinf(a);
  g_turn.col = F.col;
  g_turn.gs = F.gs;
  buf_fmt(&F.c, "q %.5f %.5f %.5f %.5f %.3f %.3f cm\n", c, -s, s, c, x - c * x - s * y, y + s * x - c * y);
}
static void turned(void) {
  float c = cosf(g_turn.a), s = sinf(g_turn.a);
  g_clip_on = g_turn.clip;
  if (F.on) {
    buf_str(&F.c, "Q\n");
    F.col = g_turn.col;
    F.gs = g_turn.gs;
    return;
  }
  for (int i = g_turn.nv; i < g_nv; i++) {
    float x = g_v[i].x - g_turn.x, y = g_v[i].y - g_turn.y;
    g_v[i].x = g_turn.x + c * x + s * y;
    g_v[i].y = g_turn.y - s * x + c * y;
  }
}
/* Cells with turned text and borders lean with it: how far the top is moved to the right. */
static float lean(const Style *st, float h) {
  if (!st->rot || st->rot % 90 == 0 || st->rot > 180 || !(st->border[0] | st->border[1] | st->border[2] | st->border[3])) return 0;
  return h / tanf((float)(st->rot < 90 ? st->rot : 90 - st->rot) * .0174533f);
}
/* Text spread over the whole width; one letter goes into the middle. */
/* Between Japanese letters Latin words and numbers stay together; bytes of the next part. */
static int spread_part(const char *s) {
  const char *p = s, *q = s;
  int c = utf8_next(&p);
  if (c >= 0x2E80 || c == ' ') return (int)(p - s);
  for (q = p; *q; p = q) if ((c = utf8_next(&q)) >= 0x2E80 || c == ' ') break;
  return (int)(p - s);
}
static void spread(const char *s, float x, float y, float w, float h, uint32_t c, float px, int bold) {
  int n = 0, wide = 0, cjk = 0;
  float tw = text_w(s, px, bold);
  for (const char *p = s; *p;) wide |= utf8_next(&p) >= 0x2E80;
  if ((cjk = wide)) for (const char *p = s; *p; n++) p += spread_part(p);
  else for (n = 1, wide = 0; s[wide]; wide++) n += s[wide] == ' ' && s[wide + 1] && s[wide + 1] != ' ';
  if (n < 2 || tw >= w) {
    text(s, tw >= w ? x : x + (w - tw) / 2, y, h, c, px, bold);
    return;
  }
  float gap = (w - tw) / (float)(n - 1);
  for (const char *p = s; *p;) {
    const char *q = p;
    char u[512];
    if (cjk) q += spread_part(p);
    else while (*q && (q == p || *q == ' ' || q[-1] != ' ')) q++;
    snprintf(u, sizeof u, "%.*s", (int)(q - p), p);
    text(u, x, y, h, c, px, bold);
    x += text_w(u, px, bold) + gap;
    p = q;
  }
}
static const uint32_t g_pal[8] = { 0x1F7A43, 0xE08A2C, 0x3B7DD8, 0xC2473F, 0x8A5FBF, 0x2AA5A0, 0xD9B32E, 0x7A8794 };
static const uint32_t g_refcol[6] = { 0x3B7DD8, 0xC2473F, 0x8A5FBF, 0x2AA5A0, 0xE08A2C, 0xB0407F };

static void turned_text(const Item *t, uint32_t c, float px, float lh) {
  const Style *st = t->st;
  float pad = 3 * g_zoom * g_dev, w = 0;
  int n = 0, show_;
  if (st->rot == 255) {                                          /* letters below each other, columns from the right */
    int cols = 1, most = 0, k = 0;
    for (const char *p = t->t; *p;) {
      if (utf8_next(&p) == '\n') {
        cols++;
        k = 0;
      } else if (++k > most) most = k;
    }
    float all = (float)most * lh, x = (st->halign == HA_LEFT ? t->x + pad : st->halign == HA_RIGHT ? t->x + t->w - pad - (float)cols * lh : t->x + (t->w - (float)cols * lh) / 2) + (float)(cols - 1) * lh;
    float top = st->valign == VA_TOP || all > t->h ? t->y : st->valign == VA_MIDDLE ? t->y + (t->h - all) / 2 : t->y + t->h - all, y = top;
    for (const char *p = t->t; *p;) {
      const char *q = p;
      char u[8];
      if (utf8_next(&q) == '\n') {
        x -= lh;
        y = top;
      } else {
        snprintf(u, sizeof u, "%.*s", (int)(q - p), p);
        text(u, x + (lh - text_w(u, px, t->bold)) / 2, y, lh, c, px, t->bold);
        y += lh;
      }
      p = q;
    }
    return;
  }
  float a = (float)(st->rot <= 90 ? st->rot : 90 - st->rot) * .0174533f, co = cosf(a), si = fabsf(sinf(a)), ln = lean(st, t->h);
  float room = st->wrap ? st->rot % 90 == 0 && st->rot != 180 ? t->h - 2 * pad : t->h / fmaxf(si, .1f) : 1e9f;
  for (int at = 0; t->t[at]; n++) {
    char q[1024];
    int e = wrap_line(t->t + at, px, t->bold, room, &show_);
    snprintf(q, sizeof q, "%.*s", show_, t->t + at);
    w = fmaxf(w, text_w(q, px, t->bold));
    at += e;
  }
  float h = (float)n * lh, bw = w * co + h * si, bh = w * si + h * co;
  float cy = st->valign == VA_TOP ? t->y + bh / 2 + pad / 2 : st->valign == VA_MIDDLE ? t->y + t->h / 2 : t->y + t->h - bh / 2 - pad / 2;
  float cx = ln != 0 ? t->x + t->w / 2 + (t->y + t->h - cy) * ln / t->h : st->halign == HA_CENTER || st->halign == HA_SPREAD ? t->x + t->w / 2 : st->halign == HA_RIGHT ? t->x + t->w - pad - bw / 2 : t->x + pad + bw / 2;
  float y = cy - h / 2;
  turn(cx, cy, a);
  for (int at = 0; t->t[at]; y += lh) {
    char q[1024];
    int e = wrap_line(t->t + at, px, t->bold, room, &show_);
    snprintf(q, sizeof q, "%.*s", show_, t->t + at);
    text(q, cx - (st->valign == VA_MIDDLE ? text_w(q, px, t->bold) / 2 : w / 2), y, lh, c, px, t->bold);
    at += e;
  }
  turned();
}
/* Merged cells show the outer borders of the cells they cover, too. */
static void merged_edges(Sheet *s, const Item *t) {
  const Range *m = merge_at(s, t->r, t->c);
  if (!m) return;
  int r1 = m->r1 < s->maxr ? m->r1 : s->maxr, c1 = m->c1 < s->maxc ? m->c1 : s->maxc;
  for (int r = m->r0; r <= r1; r++) for (int c = m->c0; c <= c1; c++) {
      if ((r == m->r0 && c == m->c0) || (r > m->r0 && r < m->r1 && c > m->c0 && c < m->c1)) continue;
      const Style *q = cell_style(s, r, c);
      if (!q->border[0] && !q->border[1] && !q->border[2] && !q->border[3]) continue;
      Box b = range_box(s, mk_range(r, c, r, c));
      float x = b.x + b.w, y = b.y + b.h;
      if (r == m->r0 && q->border[SIDE_T]) border(b.x, b.y, x, b.y, q->border[SIDE_T], q->bcolor[SIDE_T]);
      if (r == m->r1 && q->border[SIDE_B]) border(b.x, y, x, y, q->border[SIDE_B], q->bcolor[SIDE_B]);
      if (c == m->c0 && q->border[SIDE_L]) border(b.x, b.y, b.x, y, q->border[SIDE_L], q->bcolor[SIDE_L]);
      if (c == m->c1 && q->border[SIDE_R]) border(x, b.y, x, y, q->border[SIDE_R], q->bcolor[SIDE_R]);
    }
}
static void draw_cells(Sheet *s) {
  Box b = cells_box();
  float p = 1 / g_px;
  rect(b.x, b.y, b.w, b.h, TH->bg, 1);
  if (s->gridlines) {
    for (int i = 0; i < g_nc; i++) rect(snap(g_cols[i].p + g_cols[i].s) - p, b.y, p, b.h, TH->line, 1);
    for (int j = 0; j < g_nr; j++) rect(b.x, snap(g_rows[j].p + g_rows[j].s) - p, b.w, p, TH->line, 1);
  }
  for (int pass = 0; pass < 4; pass++) {
    int fr = pass & 1, fc = pass & 2;
    if ((fr && !s->frozen_r) || (fc && !s->frozen_c)) continue;
    Box pb = isect(b, pane_box(s, fr ? 0 : s->frozen_r, fc ? 0 : s->frozen_c));
    if (pb.w <= 0 || pb.h <= 0) continue;
    if (F.on) {                                                  /* the lines at the end of a page stand outside the last cell */
      pb.w += 1.5f * g_zoom * g_dev;
      pb.h += 1.5f * g_zoom * g_dev;
    }
    clip(pb);
#define EACH for (int i = 0; i < g_nit; i++) { Item *t = &g_it[i]; if ((t->r < s->frozen_r) != !!fr || (t->c < s->frozen_c) != !!fc) continue;
    EACH
    uint32_t f = t->fill;
    float ln = lean(t->st, t->h);
    if (f != NO_COLOR && ln != 0) quad(t->x + ln, t->y, 1, t->x + t->w + ln, t->y, 1, t->x + t->w, t->y + t->h, 1, t->x, t->y + t->h, 1, f);
    else if (f != NO_COLOR) rect_s(t->x - p, t->y - p, t->w + p, t->h + p, f, 1);
    else if (t->t && (t->cx1 > t->x + t->w + 1 || t->cx0 < t->x - 1) && s->gridlines) rect_s(fmaxf(t->tx - 1, t->cx0), t->y, fminf(t->tx + t->tw + 1, t->cx1 - p) - fmaxf(t->tx - 1, t->cx0), t->h - p, TH->bg, 1);
    if (t->k.bar != NO_COLOR && t->k.frac > 0) rect_s(t->x + 2, t->y + 2, (t->w - 5) * t->k.frac, t->h - 5, t->k.bar, g_dark ? 0.55f : 0.85f);
    if (t->k.icon) {
      static const uint32_t ic[] = { 0, 0xC2473F, 0xE0A82E, 0x2E9B57 };
      float one = g_zoom * g_dev, cx = t->x + 10 * one, cy = t->y + t->h / 2, q = 4.5f * one, w = 1.8f * one;
      if (t->k.icon == 3) {
        line(cx, cy + q, cx, cy - q, w, ic[3], 1);
        line(cx - q * .8f, cy - q * .2f, cx, cy - q, w, ic[3], 1);
        line(cx + q * .8f, cy - q * .2f, cx, cy - q, w, ic[3], 1);
      }
      else if (t->k.icon == 2) {
        line(cx - q, cy, cx + q, cy, w, ic[2], 1);
        line(cx + q * .2f, cy - q * .8f, cx + q, cy, w, ic[2], 1);
        line(cx + q * .2f, cy + q * .8f, cx + q, cy, w, ic[2], 1);
      }
      else {
        line(cx, cy - q, cx, cy + q, w, ic[1], 1);
        line(cx - q * .8f, cy + q * .2f, cx, cy + q, w, ic[1], 1);
        line(cx + q * .8f, cy + q * .2f, cx, cy + q, w, ic[1], 1);
      }
    }
  }
  EACH
  const Style *st = t->st;
  float x1 = t->x + t->w, y1 = t->y + t->h;
  float ln = lean(st, t->h);
  if (t->edge != NO_COLOR) border(t->x, y1, x1, y1, BS_THIN, t->edge);
  if (st->diag) {
    float w = (st->diag >> 2 == BS_HAIR ? .67f : (float)border_eighths(st->diag >> 2) / 6) * g_zoom * g_dev;
    if (st->diag & 1) line(t->x, y1, x1, t->y, w, st->dcolor, 1);
    if (st->diag & 2) line(t->x, t->y, x1, y1, w, st->dcolor, 1);
  }
  if (ln != 0) {
    if (st->border[SIDE_T]) border(t->x + ln, t->y, x1 + ln, t->y, st->border[SIDE_T], st->bcolor[SIDE_T]);
    if (st->border[SIDE_B]) border(t->x, y1, x1, y1, st->border[SIDE_B], st->bcolor[SIDE_B]);
    for (int k = SIDE_L; k <= SIDE_R; k++) if (st->border[k]) line((k == SIDE_L ? t->x : x1) + ln, t->y, k == SIDE_L ? t->x : x1, y1, (float)border_eighths(st->border[k]) / 6 * g_zoom * g_dev, st->bcolor[k], 1);
    continue;
  }
  if (st->border[SIDE_T]) border(t->x, t->y, x1, t->y, st->border[SIDE_T], st->bcolor[SIDE_T]);
  if (st->border[SIDE_B]) border(t->x, y1, x1, y1, st->border[SIDE_B], st->bcolor[SIDE_B]);
  if (st->border[SIDE_L]) border(t->x, t->y, t->x, y1, st->border[SIDE_L], st->bcolor[SIDE_L]);
  if (st->border[SIDE_R]) border(x1, t->y, x1, y1, st->border[SIDE_R], st->bcolor[SIDE_R]);
  if (t->wide) merged_edges(s, t);
}
EACH
if (!t->t || !*t->t) continue;
if (E.on && !F.on && E.r == t->r && E.c == t->c && E.sid == s->id) continue;
const Style *st = t->st;
uint32_t f = t->fill, c = t->color;
if (c == NO_COLOR) c = f == NO_COLOR ? TH->fg : lum(f) > 128 ? 0x1B1F1D : 0xFFFFFF;
else if (g_dark && f == NO_COLOR && lum(c) < 110) c = mix(c, 0xFFFFFF, 0.45);
float one = g_zoom * g_dev, px = t->px, pad = 3 * one;
const Lines *fl = st->font ? font_lines(st->font) : NULL;
float lh = px * (fl ? fl->pitch : 1.3f);
g_font = font_code(st->font, t->bold, st->italic);
if (st->rot) {
  clip(lean(st, t->h) != 0 ? pb : isect(pb, box(t->x, t->y, t->w, t->h)));
  turned_text(t, c, px, lh);
  clip(pb);
  continue;
}
int wrap = st->wrap || st->halign == HA_SPREAD || strchr(t->t, '\n');
float ty = st->valign == VA_TOP ? t->y + 1 : st->valign == VA_MIDDLE ? t->y + (t->h - lh) / 2 : t->y + t->h - lh - fmaxf(fminf(.1f * px, (t->h - lh) / 2), 0.5f * one);
/* the baseline of a line of the height q at y */
#define BASE(y, q) (st->valign == VA_TOP ? (y) + fl->asc * px + 2 * one : st->valign == VA_MIDDLE ? (y) + (q) / 2 + .36f * px + fl->mid * one : (y) + (q) - fl->desc * px)
float bl = fl ? BASE(t->y, t->h) : ty + lh / 2 + .36f * px;
int need = wrap || t->tx < t->cx0 || t->tx + t->tw > t->cx1 || lh > t->h;
if (need) {
  Box k = isect(pb, box(t->cx0, t->y, t->cx1 - t->cx0 - p, t->h));
  if (F.on) clip(k);
  else {
    g_soft = k;
    g_soft_on = 1;
  }
}
g_italic = st->italic;
if (fl || t->rich) g_base = bl;
if (wrap) {
  int n = 0, show_, at = 0;
  float w = st->wrap ? t->w - 2 * pad : 1e9f;
  for (int e; t->t[at]; at += e, n++) e = wrap_line(t->t + at, px, t->bold, w, &show_);
  float y = fl && st->valign == VA_TOP ? t->y : st->valign == VA_TOP || (!fl && (float)n * lh > t->h) ? t->y + 1 : st->valign == VA_MIDDLE ? t->y + (t->h - (float)n * lh) / 2 : t->y + t->h - (float)n * lh - (fl ? 0 : 1);
  char q[1024];
  for (at = 0; t->t[at]; y += lh) {
    int e = wrap_line(t->t + at, px, t->bold, w, &show_);
    snprintf(q, sizeof q, "%.*s", show_, t->t + at);
    float z = px / cell_px(st), tw = t->rich ? rich_line(t->rich, st, at, at + show_, 0, 0, 0, z, 0, 0) : text_w(q, px, t->bold);
    if (fl) g_base = BASE(y, lh);
    else if (t->rich) g_base = y + lh / 2 + .36f * px;
    if (t->rich) {
      rich_line(t->rich, st, at, at + show_, st->halign == HA_CENTER || st->halign == HA_SPREAD ? t->x + (t->w - tw) / 2 : st->halign == HA_RIGHT ? t->x + t->w - pad - tw : t->x + pad, y, lh, z, c, 1);
      g_italic = st->italic;
      g_font = font_code(st->font, t->bold, st->italic);
    }
    else if (st->halign == HA_SPREAD) spread(q, t->x + pad + (float)st->indent * 12 * one, y, t->w - 2 * pad - (float)st->indent * 24 * one, lh, c, px, t->bold);
    else text(q, st->halign == HA_CENTER ? t->x + (t->w - tw) / 2 : st->halign == HA_RIGHT ? t->x + t->w - pad - tw : t->x + pad, y, lh, c, px, t->bold);
    at += e;
  }
} else if (t->rich) rich_line(t->rich, st, 0, 1 << 30, t->tx, ty, lh, px / cell_px(st), c, 1);
else text(t->t, t->tx, ty, lh, c, px, t->bold);
g_italic = 0;
g_font = 0;
g_base = -1e9f;
float dw = fmaxf(1, px / 14);
if (!wrap && !t->rich && st->underline) rect_s(t->tx, bl + 2 * one, t->tw, dw, c, 1);
if (!wrap && !t->rich && st->strike) rect_s(t->tx, bl - px * 0.3f, t->tw, dw, c, 1);
if (need) {
  g_soft_on = 0;
  if (F.on) clip(pb);
}
}
if (s->nnote && !F.on && g_nr) for (int i = 0; i < s->nnote; i++) {      /* a corner for each comment */
    const Note *n = &s->notes[i];
    if (n->r < g_rows[0].i || n->r > g_rows[g_nr - 1].i || (n->r < s->frozen_r) != !!fr || (n->c < s->frozen_c) != !!fc) continue;
    Box q = range_box(s, merge_at(s, n->r, n->c) ? *merge_at(s, n->r, n->c) : mk_range(n->r, n->c, n->r, n->c));
    float z = 6 * g_zoom;
    if (q.w > 2 && q.h > 2) {
      vtx(q.x + q.w - z - p, q.y, 0xD93A2B, 1);
      vtx(q.x + q.w - p, q.y, 0xD93A2B, 1);
      vtx(q.x + q.w - p, q.y + z, 0xD93A2B, 1);
    }
  }
if (s->has_filter && !F.on) for (int i = 0; i < g_nc; i++) for (int j = 0; j < g_nr; j++) if (g_rows[j].i == s->filter.r0 && g_cols[i].i >= s->filter.c0 && g_cols[i].i <= s->filter.c1) {
        if ((g_rows[j].i < s->frozen_r) != !!fr || (g_cols[i].i < s->frozen_c) != !!fc) continue;
        int on = 0;
        for (int k = 0; k < s->nfcol; k++) if (s->fcols[k].col == g_cols[i].i && s->fcols[k].n) on = 1;
        float x = g_cols[i].p + g_cols[i].s - 17, y = g_rows[j].p + g_rows[j].s / 2 - 7.5f;
        rect_s(x, y, 15, 15, on ? TH->accent : TH->panel, 1);
        frame(snap(x), snap(y), 15, 15, p, TH->dim, 0.7f);
        uint32_t c = on ? 0xFFFFFF : TH->head_fg;
        line(x + 4.2f, y + 6, x + 7.5f, y + 9.3f, 1.4f, c, 1);
        line(x + 10.8f, y + 6, x + 7.5f, y + 9.3f, 1.4f, c, 1);
      }
}
clip(b);
if (s->frozen_c) rect_s(b.x + (float)colx(s, s->frozen_c) * g_zoom - p, b.y, p, b.h, TH->dim, 1);
if (s->frozen_r) rect_s(b.x, b.y + (float)rowy(s, s->frozen_r) * g_zoom - p, b.w, p, TH->dim, 1);
}

/* ── charts ──────────────────────────────────────────────────────────── */
static Box obj_box(const Sheet *s, const double *v) {              /* v: x, y, w, h at 100 % */
  Box b = cells_box();
  return box(b.x + (float)(v[0] - (v[0] >= colx(s, s->frozen_c) ? s->left : 0)) * g_zoom, b.y + (float)(v[1] - (v[1] >= rowy(s, s->frozen_r) ? s->top : 0)) * g_zoom, (float)v[2] * g_zoom, (float)v[3] * g_zoom);
}
static double *obj_pos(Sheet *s, int i) {
  return i >= PIC ? i - PIC < s->npic ? &s->pics[i - PIC].x : NULL : i >= 0 && i < s->nchart ? &s->charts[i].x : NULL;
}
static int pdf_image(Blob *b);
static void draw_pic(const Sheet *s, const Pic *q) {
  Box b = obj_box(s, &q->x);
  if (F.on) {
    int i = pdf_image(q->b);
    if (i >= 0) buf_fmt(&F.c, "q %.2f 0 0 %.2f %.2f %.2f cm /I%d Do Q\n", b.w, -b.h, b.x, b.y + b.h, i);
    return;
  }
  GLuint t = blob_tex(q->b);
  if (t) draw_tex(t, b, 0);
  else {
    rect(b.x, b.y, b.w, b.h, TH->head, 1);
    frame(b.x, b.y, b.w, b.h, 1, TH->dim, 1);
  }
}
static int ser_cells(Sheet *s, const char *f, Ref *o) {
  return *f && resolve_ref(BK, s, f, o) ? CLAMP((o->g.r1 - o->g.r0 + 1) * (o->g.c1 - o->g.c0 + 1), 0, 2000) : 0;
}
static Cell *ref_cell(const Ref *r, int i) {
  int w = r->g.c1 - r->g.c0 + 1;
  return cell_get(r->s, r->g.r0 + i / w, r->g.c0 + i % w);
}
static double ref_num(const Ref *r, int i, int *ok) {
  Cell *x = ref_cell(r, i);
  *ok = x && x->v.t == T_NUM;
  return *ok ? x->v.u.n : 0;
}
static void ref_label(const Ref *r, int i, char *o, size_t cap) {
  int w = r->g.c1 - r->g.c0 + 1;
  cell_display(r->s, r->g.r0 + i / w, r->g.c0 + i % w, o, cap, NULL);
}
static void ser_name(Sheet *s, const Series *e, int i, char *o, size_t cap) {
  Ref r;
  *o = 0;
  if (e->name[0] == '=') {
    if (ser_cells(s, e->name + 1, &r)) ref_label(&r, 0, o, cap);
  }
  else snprintf(o, cap, "%s", e->name);
  if (!*o) snprintf(o, cap, "%s %d", tr("Value"), i + 1);
}
static double nice_step(double span, int n) {
  double raw = span / n, m = pow(10, floor(log10(raw))), q = raw / m;
  return (q <= 1 ? 1 : q <= 2 ? 2 : q <= 5 ? 5 : 10) * m;
}
static void axis_text(double v, char *o, size_t cap) {
  double a = fabs(v);
  if (a >= 1e9) snprintf(o, cap, "%gB", v / 1e9);
  else if (a >= 1e6) snprintf(o, cap, "%gM", v / 1e6);
  else if (a >= 1e4) snprintf(o, cap, "%gK", v / 1e3);
  else {
    Val x = v_num(v);
    fmt_value(a >= 1000 ? "#,##0" : "", x, o, cap, NULL);
  }
}
static void draw_chart(Sheet *s, const Chart *c, int selected) {
  Box b = obj_box(s, &c->x);
  float z = g_zoom * g_dev, p = 1 / g_px, fs = 11 * z;
  uint32_t fg = TH->fg, dim = TH->dim;
  char t[256];
  rect_s(b.x + 2, b.y + 2, b.w, b.h, 0, 0.08f);
  rect_s(b.x, b.y, b.w, b.h, TH->panel, 1);
  frame(snap(b.x), snap(b.y), snap(b.x + b.w) - snap(b.x), snap(b.y + b.h) - snap(b.y), p, TH->line, 1);
  Box k = box(b.x + 12 * z, b.y + 10 * z, b.w - 24 * z, b.h - 20 * z);
  clip(isect(cells_box(), b));
  if (*c->title) {
    float w = text_w(c->title, 14 * z, 1);
    text(c->title, b.x + (b.w - w) / 2, k.y, 18 * z, fg, 14 * z, 1);
    k.y += 26 * z;
    k.h -= 26 * z;
  }
  int pie = c->type == CH_PIE || c->type == CH_DOUGHNUT, stacked = c->type == CH_STACKED, sc = c->type == CH_SCATTER, bars = c->type == CH_COLUMN || c->type == CH_BAR || stacked, hz = c->type == CH_BAR;
  Ref val[24], cat = { 0 };
  int n[24], nmax = 0, ncat = 0;
  for (int i = 0; i < c->nser; i++) {
    n[i] = ser_cells(s, c->ser[i].val, &val[i]);
    if (n[i] > nmax) nmax = n[i];
  }
  if (c->nser) ncat = ser_cells(s, c->ser[0].cat, &cat);
  if (!nmax) {
    text("-", b.x + b.w / 2, k.y, k.h, dim, fs, 0);
    clip(cells_box());
    return;
  }
  if (pie) {
    double sum = 0;
    int ok;
    for (int i = 0; i < n[0]; i++) sum += fmax(ref_num(&val[0], i, &ok), 0);
    float lw = 0;
    if (c->legend) {
      for (int i = 0; i < n[0]; i++) {
        ref_label(&cat, i < ncat ? i : 0, t, sizeof t);
        if (ncat) lw = fmaxf(lw, text_w(t, fs, 0));
      }
      lw = fminf(lw + 24 * z, k.w * 0.45f);
    }
    float r = fminf(k.w - lw, k.h) / 2 - 2 * z, cx = k.x + (k.w - lw) / 2, cy = k.y + k.h / 2, a = 0;
    if (r < 4 || sum <= 0) {
      clip(cells_box());
      return;
    }
    float r0 = c->type == CH_DOUGHNUT ? r * 0.58f : 0;
    for (int i = 0; i < n[0]; i++) {
      double v = fmax(ref_num(&val[0], i, &ok), 0);
      float e = a + (float)(v / sum) * 6.2831853f;
      uint32_t col = mix(g_pal[i % 8], 0xFFFFFF, i >= 8 ? 0.35 : 0);
      if (e > a) arc(cx, cy, r0, r, a, e, col, 1);
      a = e;
    }
    a = 0;
    for (int i = 0; i < n[0]; i++) {
      double v = fmax(ref_num(&val[0], i, &ok), 0);
      float e = a + (float)(v / sum) * 6.2831853f, m = (a + e) / 2, q = r0 ? (r0 + r) / 2 : r * 0.68f;
      if (v > 0 && v < sum) line(cx + sinf(a) * r0, cy - cosf(a) * r0, cx + sinf(a) * r, cy - cosf(a) * r, 1.5f * z, TH->panel, 1);
      if (v / sum > 0.05) {
        snprintf(t, sizeof t, "%.0f%%", v / sum * 100);
        text(t, cx + sinf(m) * q - text_w(t, fs, 1) / 2, cy - cosf(m) * q - 8 * z, 16 * z, 0xFFFFFF, fs, 1);
      }
      if (c->legend && ncat && i < (int)(k.h / (17 * z))) {
        float ly = k.y + k.h / 2 - fminf((float)n[0] * 17 * z, k.h) / 2 + (float)i * 17 * z, lx = k.x + k.w - lw + 10 * z;
        rect_s(lx, ly + 4 * z, 9 * z, 9 * z, mix(g_pal[i % 8], 0xFFFFFF, i >= 8 ? 0.35 : 0), 1);
        ref_label(&cat, i, t, sizeof t);
        text(t, lx + 14 * z, ly, 17 * z, fg, fs, 0);
      }
      a = e;
    }
    clip(cells_box());
    return;
  }
  if (c->legend) {
    float w = 0, x;
    for (int i = 0; i < c->nser; i++) {
      ser_name(s, &c->ser[i], i, t, sizeof t);
      w += text_w(t, fs, 0) + 28 * z;
    }
    x = k.x + fmaxf((k.w - w) / 2, 0);
    for (int i = 0; i < c->nser; i++) {
      ser_name(s, &c->ser[i], i, t, sizeof t);
      rect_s(x, k.y + k.h - 12 * z, 9 * z, 9 * z, g_pal[i % 8], 1);
      text(t, x + 13 * z, k.y + k.h - 16 * z, 17 * z, fg, fs, 0);
      x += text_w(t, fs, 0) + 28 * z;
    }
    k.h -= 24 * z;
  }
  double lo = 0, hi = 0, xlo = 1e300, xhi = -1e300;
  int ok, any = 0;
  for (int j = 0; j < nmax; j++) {
    double pos = 0, neg = 0;
    for (int i = 0; i < c->nser; i++) if (j < n[i]) {
        double v = ref_num(&val[i], j, &ok);
        if (!ok) continue;
        if (stacked) {
          if (v > 0) pos += v;
          else neg += v;
          v = pos;
          if (neg < lo) lo = neg;
        }
        if (!any && !bars && c->type != CH_AREA) lo = hi = v;
        any = 1;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
      }
    if (sc) {
      double v = j < ncat ? ref_num(&cat, j, &ok) : (ok = 1, j + 1);
      if (!ok) v = j + 1;
      if (v < xlo) xlo = v;
      if (v > xhi) xhi = v;
    }
  }
  if (!bars && lo > 0 && lo < hi * 0.6) lo = 0;
  if (hi <= lo) hi = lo + 1;
  double st = nice_step(hi - lo, 5);
  lo = floor(lo / st + 1e-9) * st;
  hi = ceil(hi / st - 1e-9) * st;
  float lab = 0;
  if (hz) for (int j = 0; j < ncat; j++) {
      ref_label(&cat, j, t, sizeof t);
      lab = fmaxf(lab, text_w(t, fs, 0));
    }
  else for (double v = lo; v <= hi + st / 2; v += st) {
      axis_text(v, t, sizeof t);
      lab = fmaxf(lab, text_w(t, fs, 0));
    }
  lab = fminf(lab, k.w * 0.35f);
  Box q = box(k.x + lab + 8 * z, k.y + 6 * z, k.w - lab - 14 * z, k.h - 26 * z);
  if (q.w < 20 || q.h < 20) {
    clip(cells_box());
    return;
  }
#define VY(v) (q.y + q.h - (float)(((v) - lo) / (hi - lo)) * q.h)
#define VX(v) (q.x + (float)(((v) - lo) / (hi - lo)) * q.w)
  for (double v = lo; v <= hi + st / 2; v += st) {
    if (fabs(v) < st * 1e-6) v = 0;
    axis_text(v, t, sizeof t);
    if (hz) {
      rect_s(VX(v), q.y, p, q.h, v == 0 ? dim : TH->line, 1);
      text(t, VX(v) - text_w(t, fs, 0) / 2, q.y + q.h + 3 * z, 16 * z, dim, fs, 0);
    }
    else {
      rect_s(q.x, VY(v), q.w, p, v == 0 ? dim : TH->line, 1);
      text(t, q.x - 6 * z - text_w(t, fs, 0), VY(v) - 8 * z, 16 * z, dim, fs, 0);
    }
  }
  float slot = (hz ? q.h : q.w) / (float)nmax;
  if (!sc) {                                                     /* category labels, as many as fit */
    float widest = 0;
    for (int j = 0; j < nmax; j++) {
      if (j < ncat) ref_label(&cat, j, t, sizeof t);
      else snprintf(t, sizeof t, "%d", j + 1);
      widest = fmaxf(widest, text_w(t, fs, 0) + 8 * z);
    }
    int every = hz ? (int)ceilf(14 * z / slot) : (int)ceilf(widest / slot);
    if (every < 1) every = 1;
    for (int j = 0; j < nmax; j += every) {
      if (j < ncat) ref_label(&cat, j, t, sizeof t);
      else snprintf(t, sizeof t, "%d", j + 1);
      float w = text_w(t, fs, 0), m = ((float)j + 0.5f) * slot;
      if (hz) {
        clip(isect(isect(cells_box(), b), box(k.x, q.y, lab + 2 * z, q.h)));
        text(t, k.x + lab - fminf(w, lab), q.y + m - 8 * z, 16 * z, dim, fs, 0);
        clip(isect(cells_box(), b));
      }
      else text(t, q.x + m - w / 2, q.y + q.h + 3 * z, 16 * z, dim, fs, 0);
    }
  } else {
    if (xhi <= xlo) xhi = xlo + 1;
    double xs = nice_step(xhi - xlo, 6);
    xlo = floor(xlo / xs + 1e-9) * xs;
    xhi = ceil(xhi / xs - 1e-9) * xs;
    for (double v = xlo; v <= xhi + xs / 2; v += xs) {
      axis_text(v, t, sizeof t);
      float x = q.x + (float)((v - xlo) / (xhi - xlo)) * q.w;
      rect_s(x, q.y, p, q.h, TH->line, 1);
      text(t, x - text_w(t, fs, 0) / 2, q.y + q.h + 3 * z, 16 * z, dim, fs, 0);
    }
  }
  double base = lo > 0 ? lo : hi < 0 ? hi : 0;
  if (bars) for (int j = 0; j < nmax; j++) {
      double pos = base, neg = base;
      float gw = slot * 0.72f, bw = stacked ? gw : gw / (float)c->nser;
      for (int i = 0; i < c->nser; i++) {
        double v = j < n[i] ? ref_num(&val[i], j, &ok) : (ok = 0, 0), from = base;
        if (!ok) continue;
        if (stacked) {
          if (v >= 0) {
            from = pos;
            pos += v;
            v = pos;
          }
          else {
            from = neg;
            neg += v;
            v = neg;
          }
        }
        float at = (float)j * slot + (slot - gw) / 2 + (stacked ? 0 : (float)i * bw), gap = stacked || bw < 4 ? 0 : 1;
        if (hz) {
          float x0 = VX(fmin(from, v)), x1 = VX(fmax(from, v));
          rect_s(x0, q.y + at, x1 - x0, bw - gap, g_pal[i % 8], 1);
        }
        else {
          float y0 = VY(fmax(from, v)), y1 = VY(fmin(from, v));
          rect_s(q.x + at, y0, bw - gap, y1 - y0, g_pal[i % 8], 1);
        }
      }
    } else for (int i = 0; i < c->nser; i++) {
      float px = 0, py = 0;
      int had = 0;
      for (int j = 0; j < n[i]; j++) {
        double v = ref_num(&val[i], j, &ok), xv = j + 1;
        if (!ok) {
          had = 0;
          continue;
        }
        if (sc && j < ncat) {
          int o2;
          double w = ref_num(&cat, j, &o2);
          if (o2) xv = w;
        }
        float x = sc ? q.x + (float)((xv - xlo) / (xhi - xlo)) * q.w : q.x + ((float)j + 0.5f) * slot, y = VY(v);
        if (sc) disc(x, y, 3.2f * z, g_pal[i % 8], 0.9f);
        else {
          if (had && c->type == CH_AREA) quad(px, py, 0.35f, x, y, 0.35f, x, VY(base), 0.35f, px, VY(base), 0.35f, g_pal[i % 8]);
          if (had) line(px, py, x, y, 2 * z, g_pal[i % 8], 1);
          if (nmax <= 40 || !had) disc(x, y, nmax <= 40 ? 2.6f * z : 1 * z, g_pal[i % 8], 1);
        }
        px = x;
        py = y;
        had = 1;
      }
    }
  (void)selected;
  clip(cells_box());
}

/* ── the text being edited: positions, drawing, hit test ─────────────── */
static const char *edit_view(char *tmp, size_t cap, int *cur_, int *pre) {  /* with the IME's text in place */
  const char *ime = luna_ime_preedit();
  *cur_ = E.cur;
  *pre = 0;
  if (!*ime || E.n + strlen(ime) + 1 > cap) return E.t;
  *pre = (int)strlen(ime);
  snprintf(tmp, cap, "%.*s%s%s", E.cur, E.t, ime, E.t + E.cur);
  *cur_ = E.cur + *pre;
  return tmp;
}
static float part_w(const char *t, int a, int b, float px) {
  char q[LUNA_UI_TEXT_CAP];
  float w = 0;
  while (a < b) {
    int n = b - a < 400 ? b - a : 400;
    while (n > 1 && a + n < b && (t[a + n] & 0xC0) == 0x80) n--;
    snprintf(q, sizeof q, "%.*s", n, t + a);
    w += text_w(q, px, 0);
    a += n;
  }
  return w;
}
static void draw_part(const char *t, int a, int b, float x, float y, float h, uint32_t c, float px) {
  char q[LUNA_UI_TEXT_CAP];
  while (a < b) {
    int n = b - a < 400 ? b - a : 400;
    while (n > 1 && a + n < b && (t[a + n] & 0xC0) == 0x80) n--;
    snprintf(q, sizeof q, "%.*s", n, t + a);
    text(q, x, y, h, c, px, 0);
    x += text_w(q, px, 0);
    a += n;
  }
}
typedef struct {
  Sheet *s;
  Range g;
  uint32_t c;
  int at, end;
} ERef;
static ERef g_eref[32];
static int g_neref;
static void edit_refs(void) {
  g_neref = 0;
  if (!E.on || E.t[0] != '=') return;
  Tok t;
  for (int at = 0; (at = lex(E.t + 1, at, &t)), t.k != TK_END && t.k != TK_BAD && g_neref < 32;) {
    if (t.k != TK_REF) continue;
    ERef *e = &g_eref[g_neref];
    e->s = t.sheet_len ? tok_sheet(BK, E.t + 1, &t) : book_sheet_id(BK, E.sid);
    e->g = t.g;
    e->at = t.pos + 1;
    e->end = t.pos + 1 + t.len;
    e->c = g_refcol[g_neref % 6];
    for (int k = 0; k < g_neref; k++) if (g_eref[k].s == e->s && !memcmp(&g_eref[k].g, &e->g, sizeof e->g)) e->c = g_eref[k].c;
    g_neref++;
  }
}
/* Draws lines of text from (x, y); returns the caret position. */
static Box draw_edit(const char *t, int cur_, int pre, float x, float y, float lh, float px, int multi) {
  int n = (int)strlen(t), a = 0, ln = 0, s0 = E.cur < E.anc ? E.cur : E.anc, s1 = E.cur > E.anc ? E.cur : E.anc;
  Box caret = box(x, y, 1.5f, lh);
  for (;;) {
    int b = a;
    while (b < n && (t[b] != '\n' || !multi)) b++;
    float ly = y + (float)ln * lh;
    if (!pre && s1 > s0 && s1 > a && s0 <= b) {
      int p0 = s0 > a ? s0 : a, p1 = s1 < b ? s1 : b;
      rect(x + part_w(t, a, p0, px), ly, part_w(t, p0, p1, px) + 1, lh, TH->accent, 0.28f);
    }
    float cx = x;
    for (int i = a; i < b;) {
      uint32_t c = TH->fg;
      int e = b;
      for (int k = 0; k < g_neref && !pre; k++) {
        if (i >= g_eref[k].at && i < g_eref[k].end) {
          c = g_dark ? mix(g_eref[k].c, 0xFFFFFF, 0.35) : g_eref[k].c;
          if (g_eref[k].end < e) e = g_eref[k].end;
        }
        else if (g_eref[k].at > i && g_eref[k].at < e) e = g_eref[k].at;
      }
      draw_part(t, i, e, cx, ly, lh, c, px);
      cx += part_w(t, i, e, px);
      i = e;
    }
    if (pre && cur_ > a && cur_ <= b) rect_s(x + part_w(t, a, cur_ - pre, px), ly + lh - 2, part_w(t, cur_ - pre, cur_, px), 1, TH->fg, 1);
    if (cur_ >= a && cur_ <= b) {
      caret.x = x + part_w(t, a, cur_, px);
      caret.y = ly;
    }
    if (b >= n) break;
    a = b + 1;
    ln++;
  }
  return caret;
}
static int edit_hit(float x, float y, float lh, float px, int multi, double mx, double my) {
  int a = 0, ln = multi ? (int)((my - y) / lh) : 0;
  while (ln-- > 0) {
    char *q = strchr(E.t + a, '\n');
    if (!q) break;
    a = (int)(q - E.t) + 1;
  }
  float cx = x;
  for (int i = a; i < E.n && !(multi && E.t[i] == '\n');) {
    int k = ed_next(i);
    float w = part_w(E.t, i, k, px);
    if (mx < cx + w / 2) return i;
    cx += w;
    i = k;
    if (i == E.n) return i;
  }
  int e = a;
  while (e < E.n && !(multi && E.t[e] == '\n')) e++;
  return e;
}
static Box edit_box(void) {                                        /* the editor over the cell */
  Sheet *s = cur();
  Range g = mk_range(E.r, E.c, E.r, E.c), *m = merge_at(s, E.r, E.c);
  if (m) g = *m;
  Box b = range_box(s, g), a = cells_box();
  float px = 11 * 4 / 3.0f * g_zoom, lh = px * 1.36f, w = 0;
  int lines = 1, st = 0, cc, pre;
  static char tmp[33000];
  const char *t = edit_view(tmp, sizeof tmp, &cc, &pre);
  for (int i = 0;; i++) if (!t[i] || t[i] == '\n') {
      w = fmaxf(w, part_w(t, st, i, px));
      if (!t[i]) break;
      lines++;
      st = i + 1;
    }
  b.w = fminf(fmaxf(b.w, w + 10 * g_zoom), fmaxf(a.x + a.w - b.x, 60));
  b.h = fmaxf(b.h, (float)lines * lh + 2);
  return b;
}
static Box g_caret;
static Box el_box(int i);
static void draw_editors(void) {
  static char tmp[33000];
  Sheet *s = cur();
  int cc = 0, pre = 0, blink = fmod(g_now - g_blink, 1.06) < 0.56;
  float bpx = 13.5f;
  edit_refs();
  if (E.on && E.sid == s->id) {
    const char *t = edit_view(tmp, sizeof tmp, &cc, &pre);
    Box b = edit_box();
    float px = 11 * 4 / 3.0f * g_zoom, lh = px * 1.36f;
    clip(cells_box());
    rect(b.x, b.y, b.w, b.h, TH->bg, 1);
    frame(snap(b.x) - 1, snap(b.y) - 1, b.w + 1, b.h + 1, 2, TH->accent, 1);
    clip(isect(cells_box(), box(b.x + 1, b.y, b.w - 2, b.h)));
    float over = 0;
    if (!strchr(t, '\n')) over = fmaxf(part_w(t, 0, cc, px) - (b.w - 10 * g_zoom), 0);
    Box c = draw_edit(t, cc, pre, b.x + 3 * g_zoom - over, b.y + (strchr(t, '\n') ? 1 : (b.h - lh) / 2), lh, px, 1);
    if (!E.bar) {
      g_caret = c;
      if (blink) rect(c.x, c.y + 1, 1.5f, c.h - 2, TH->fg, 1);
    }
  }
  /* the formula bar */
  unclip();
  {
    Box q = el_box(luna_get_element_by_id("fbar"));
    rect(q.x, q.y, q.w, q.h, TH->head, 1);
  }
  clip(g_bar);
  rect(g_bar.x, g_bar.y, g_bar.w, g_bar.h, TH->panel, 1);
  if (E.on) {
    const char *t = edit_view(tmp, sizeof tmp, &cc, &pre);
    float cx = part_w(t, 0, cc, bpx), w = g_bar.w - 14;
    if (cx - E.scroll > w) E.scroll = cx - w;
    if (cx - E.scroll < 0) E.scroll = cx;
    for (char *q = t == tmp ? tmp : strcpy(tmp, E.t); *q; q++) if (*q == '\n') *q = ' ';
    Box c = draw_edit(tmp, cc, pre, g_bar.x + 6 - E.scroll, g_bar.y + (g_bar.h - 19) / 2, 19, bpx, 0);
    if (E.bar || E.sid != s->id) {
      g_caret = c;
      if (blink) rect(c.x, c.y + 1, 1.5f, c.h - 2, TH->fg, 1);
    }
  } else if (g_chart < 0) {
    Cell *x = cell_get(s, s->cur_r, s->cur_c);
    int ghost = x && x->flags & CF_SPILLED;
    char *t = s->prot.on && cell_style(s, s->cur_r, s->cur_c)->conceal ? xstrdup("") : ghost ? cell_edit_text(s, x->x.from.r, x->x.from.c) : cell_edit_text(s, s->cur_r, s->cur_c);
    for (char *q = t; *q; q++) if (*q == '\n') *q = ' ';
    int n = (int)strlen(t);
    if (n > 2000) {
      n = 2000;
      while (n && (t[n] & 0xC0) == 0x80) n--;
    }
    draw_part(t, 0, n, g_bar.x + 6, g_bar.y, g_bar.h, ghost ? TH->dim : TH->fg, bpx);
    free(t);
  }
  unclip();
}
static void ime_place(void) {
  static Box last;
  static int on = -1;
  Box b = g_caret;
  int want = E.on || !(MOBILE || g_touched);   /* no on-screen keyboard until a cell is edited */
  if (luna_focused_element() >= 0) {
    on = -1;
    return;
  }
  if (!E.on) {
    b = range_box(cur(), mk_range(cur()->cur_r, cur()->cur_c, cur()->cur_r, cur()->cur_c));
    b.w = 1;
  }
  if (want == on && !memcmp(&b, &last, sizeof b)) return;
  if (!want && on <= 0) {
    on = 0;
    return;
  }
  luna_text_input(want, b.x, b.y, 1, b.h);
  last = b;
  on = want;
}

/* ── selection, headers, scroll bars ─────────────────────────────────── */
static struct {
  int kind, sid, cut;
  Range g;
  char *text;
} K;      /* the clipboard: kind 1 = cells */
static struct {
  int kind, r, c, i, moved, plain;
  double x, y, x0, y0, base, base2;
  Range g;
  double o[4];
} M;   /* a mouse drag */
enum { M_NONE, M_SEL, M_COLS, M_ROWS, M_FILL, M_COLW, M_ROWH, M_VBAR, M_HBAR, M_CHART, M_CHART_SIZE, M_POINT, M_EDIT, M_BAR, M_PAN, M_UI };
static void dashed(Box b, uint32_t c) {
  float off = (float)fmod(g_now * 14, 9);
  for (int k = 0; k < 2; k++) {
    for (float x = -off; x < b.w; x += 9) {
      float a = fmaxf(x, 0), e = fminf(x + 5, b.w);
      if (e > a) rect(b.x + a, b.y + (k ? b.h - 2 : 0), e - a, 2, c, 1);
    }
    for (float y = -off; y < b.h; y += 9) {
      float a = fmaxf(y, 0), e = fminf(y + 5, b.h);
      if (e > a) rect(b.x + (k ? b.w - 2 : 0), b.y + a, 2, e - a, c, 1);
    }
  }
}
static Box fill_handle(void) {
  Box b = range_box(cur(), sel());
  return box(b.x + b.w - 4, b.y + b.h - 4, 7, 7);
}
static void vbar(Box *track, Box *thumb, int vert) {
  Sheet *s = cur();
  Box b = cells_box();
  Range u = used_range(s);
  double view = (vert ? b.h : b.w) / g_zoom, pos = vert ? s->top : s->left, total = (vert ? rowy(s, u.r1 + 2) : colx(s, u.c1 + 2)) + view * 0.6;
  if (total < pos + view) total = pos + view;
  float len = vert ? b.h : b.w, t = fmaxf((float)(view / total) * len, 26), at = total > view ? (float)(pos / (total - view)) * (len - t) : 0;
  *track = vert ? box(b.x + b.w, b.y, SBAR, b.h) : box(b.x, b.y + b.h, b.w, SBAR);
  *thumb = vert ? box(b.x + b.w + 3, b.y + at, SBAR - 6, t) : box(b.x + at, b.y + b.h + 3, t, SBAR - 6);
  M.base2 = total > view ? (total - view) / fmaxf(len - t, 1) : 0;
}
/* the button of a cell that offers a list */
static int drop_box(Box *o) {
  Sheet *s = cur();
  const Valid *v = E.on || g_chart >= 0 || g_nmore ? NULL : valid_at(s, s->cur_r, s->cur_c);
  if (!v || v->type != DV_LIST || v->nodrop || !one_cell(sel())) return 0;
  Box b = range_box(s, sel()), a = cells_box();
  float z = MOBILE ? 30 : 18;
  *o = box(fminf(b.x + b.w + 1, a.x + a.w - z), b.y + b.h - fmaxf(fminf(b.h, z), 14), z, fmaxf(fminf(b.h, z), 14));
  return isect(a, b).w > 0 && isect(a, b).h > 0;
}
/* ── comments and hints next to a cell ───────────────────────────────── */
static struct {
  int r, c;
  double t;
} H = { -1, -1, 0 };           /* the cell under the pointer */
static void draw_tip(Sheet *s, int r, int c, const char *head, const char *body) {
  char t[300];
  Box b = range_box(s, merge_at(s, r, c) ? *merge_at(s, r, c) : mk_range(r, c, r, c)), a = cells_box();
  float px = 12.5f, lh = 17, w = 0, max = 260;
  int n = 0, show_, e;
  if (!body) body = "";
  if (head && *head) {
    n++;
    w = text_w(head, px, 1);
  }
  for (const char *q = body; *q && n < 24; q += e, n++) {
    e = wrap_line(q, px, 0, max, &show_);
    snprintf(t, sizeof t, "%.*s", show_, q);
    w = fmaxf(w, text_w(t, px, 0));
  }
  if (!n) return;
  w = fminf(w, max) + 18;
  float h = (float)n * lh + 12, x = b.x + b.w + 8, y = b.y + 4;
  if (x + w > a.x + a.w) x = b.x - w - 8;
  if (x < a.x) {
    x = CLAMP(b.x, a.x, fmaxf(a.x + a.w - w, a.x));
    y = b.y + b.h + 6;
  }
  if (y + h > a.y + a.h) y = fmaxf(a.y + a.h - h, a.y);
  rect(x + 2, y + 3, w, h, 0, 0.16f);
  rect(x, y, w, h, g_dark ? 0x3A3826 : 0xFFFBE0, 1);
  frame(snap(x), snap(y), w, h, 1 / g_px, g_dark ? 0x6B6740 : 0xD5CB8E, 1);
  y += 6;
  n = 0;
  if (head && *head) {
    text(head, x + 9, y, lh, TH->fg, px, 1);
    y += lh;
    n++;
  }
  for (const char *q = body; *q && n < 24; q += e, n++, y += lh) {
    e = wrap_line(q, px, 0, max, &show_);
    snprintf(t, sizeof t, "%.*s", show_, q);
    text(t, x + 9, y, lh, TH->fg, px, 0);
  }
}
static void draw_overlay(Sheet *s) {
  Box a = cells_box();
  float p = 1 / g_px;
  clip(a);
  for (int k = 0; k < s->nchart + s->npic; k++) {
    int i = k < s->nchart ? k : PIC + k - s->nchart;
    Box b = obj_box(s, obj_pos(s, i));
    if (isect(a, b).w <= 0 || isect(a, b).h <= 0) continue;
    if (i >= PIC) draw_pic(s, &s->pics[i - PIC]);
    else draw_chart(s, &s->charts[i], i == g_chart);
    if (i == g_chart) {
      frame(b.x - 1, b.y - 1, b.w + 2, b.h + 2, 2, TH->accent, 1);
      disc(b.x + b.w, b.y + b.h, 6, 0xFFFFFF, 1);
      disc(b.x + b.w, b.y + b.h, 4.5f, TH->accent, 1);
    }
  }
  Range g = sel();
  Box b = range_box(s, g);
  if (g_chart < 0) for (int i = 0; i < g_nmore; i++) {
      Box q = range_box(s, g_more[i]);
      rect(q.x, q.y, q.w, q.h, TH->accent, 0.12f);
      frame(snap(q.x) - 1, snap(q.y) - 1, snap(q.x + q.w) - snap(q.x) + 1, snap(q.y + q.h) - snap(q.y) + 1, 1, TH->accent, 1);
    }
  if (g_chart < 0 && !(E.on && E.t[0] == '=')) {
    if (!one_cell(g)) {
      Range c = mk_range(s->cur_r, s->cur_c, s->cur_r, s->cur_c), *m = merge_at(s, c.r0, c.c0);
      Box q = range_box(s, m ? *m : c);
      rect(b.x, b.y, b.w, fmaxf(q.y - b.y, 0), TH->accent, 0.12f);
      rect(b.x, q.y + q.h, b.w, b.y + b.h - q.y - q.h, TH->accent, 0.12f);
      rect(b.x, q.y, q.x - b.x, q.h, TH->accent, 0.12f);
      rect(q.x + q.w, q.y, b.x + b.w - q.x - q.w, q.h, TH->accent, 0.12f);
    }
    frame(snap(b.x) - 1, snap(b.y) - 1, snap(b.x + b.w) - snap(b.x) + 1, snap(b.y + b.h) - snap(b.y) + 1, 2, TH->accent, 1);
    if (!E.on && !g_nmore) {
      Box h = fill_handle();
      if (MOBILE) {
        disc(h.x + 3, h.y + 3, 8, TH->bg, 1);
        disc(h.x + 3, h.y + 3, 6, TH->accent, 1);
      }
      else {
        rect_s(h.x - 1, h.y - 1, 9, 9, TH->bg, 1);
        rect_s(h.x, h.y, 7, 7, TH->accent, 1);
      }
    }
  }
  if (drop_box(&b)) {
    rect_s(b.x, b.y, b.w, b.h, TH->panel, 1);
    frame(snap(b.x), snap(b.y), b.w, b.h, p, TH->dim, 1);
    float x = b.x + b.w / 2, y = b.y + b.h / 2 - 1.5f;
    line(x - 4, y, x, y + 4, 1.5f, TH->fg, 1);
    line(x + 4, y, x, y + 4, 1.5f, TH->fg, 1);
  }
  if (M.kind == M_FILL && M.moved) {
    Box f = range_box(s, M.g);
    frame(f.x, f.y, f.w, f.h, 1.5f, TH->dim, 1);
  }
  if (K.kind && K.sid == s->id) dashed(range_box(s, K.g), TH->accent);
  if (E.on) for (int i = 0; i < g_neref; i++) if (g_eref[i].s == s) {
        Box q = range_box(s, g_eref[i].g);
        rect(q.x, q.y, q.w, q.h, g_eref[i].c, 0.10f);
        frame(q.x - 1, q.y - 1, q.w + 1, q.h + 1, 2, g_eref[i].c, 1);
      }
  const Valid *hv = g_chart < 0 ? valid_at(s, s->cur_r, s->cur_c) : NULL;
  const Note *hn = M.kind == M_NONE && g_now - H.t > 0.35 && !E.on ? note_at(s, H.r, H.c) : NULL;
  if (!hn && g_touched && !E.on && g_chart < 0) hn = note_at(s, s->cur_r, s->cur_c);
  if (hn) draw_tip(s, hn->r, hn->c, hn->author, hn->text);
  else if (hv && ((hv->prompt && *hv->prompt) || (hv->ptitle && *hv->ptitle))) draw_tip(s, s->cur_r, s->cur_c, hv->ptitle, hv->prompt);
  unclip();
  /* headers */
  float hw = head_w(), hh = head_h(), fs = 12;
  char t[16];
  rect(g_grid.x, g_grid.y, g_grid.w, hh, TH->head, 1);
  rect(g_grid.x, g_grid.y, hw, g_grid.h, TH->head, 1);
  rect(a.x + a.w, a.y, SBAR, a.h + SBAR, TH->head, 1);
  rect(g_grid.x, a.y + a.h, g_grid.w, SBAR, TH->head, 1);
  clip(box(a.x, g_grid.y, a.w, hh));
  for (int fz = 0; fz < 2; fz++) {
    if (fz && !s->frozen_c) break;
    float fx = (float)colx(s, s->frozen_c) * g_zoom;
    clip(fz ? box(a.x, g_grid.y, fx, hh) : box(a.x + fx, g_grid.y, a.w - fx, hh));
    for (int i = 0; i < g_nc; i++) {
      Span *q = &g_cols[i];
      if ((q->i < s->frozen_c) != fz) continue;
      int on = 0;
      if (g_chart < 0) EACH_SEL(v) if (q->i >= v.c0 && q->i <= v.c1) on = 1;
      if (on) {
        rect_s(q->p, g_grid.y, q->s, hh, TH->head_sel, 1);
        rect_s(q->p, g_grid.y + hh - 2, q->s, 2, TH->accent, 1);
      }
      rect(snap(q->p + q->s) - p, g_grid.y, p, hh, TH->line, 1);
      col_name(q->i, t);
      if (q->s > 8) text(t, q->p + (q->s - text_w(t, fs, on)) / 2, g_grid.y, hh, on ? TH->accent : TH->head_fg, fs, on);
    }
  }
  for (int fz = 0; fz < 2; fz++) {
    if (fz && !s->frozen_r) break;
    float fy = (float)rowy(s, s->frozen_r) * g_zoom;
    clip(fz ? box(g_grid.x, a.y, hw, fy) : box(g_grid.x, a.y + fy, hw, a.h - fy));
    for (int j = 0; j < g_nr; j++) {
      Span *q = &g_rows[j];
      if ((q->i < s->frozen_r) != fz) continue;
      int on = 0;
      if (g_chart < 0) EACH_SEL(v) if (q->i >= v.r0 && q->i <= v.r1) on = 1;
      if (on) {
        rect_s(g_grid.x, q->p, hw, q->s, TH->head_sel, 1);
        rect_s(g_grid.x + hw - 2, q->p, 2, q->s, TH->accent, 1);
      }
      rect(g_grid.x, snap(q->p + q->s) - p, hw, p, TH->line, 1);
      snprintf(t, sizeof t, "%d", q->i + 1);
      if (q->s > 8) text(t, g_grid.x + (hw - text_w(t, fs, on)) / 2, q->p, q->s, on ? TH->accent : TH->head_fg, fs, on);
    }
  }
  unclip();
  rect(g_grid.x, a.y - p, g_grid.w, p, TH->dim, 0.5f);
  rect(a.x - p, g_grid.y, p, g_grid.h, TH->dim, 0.5f);
  vtx(g_grid.x + hw - 4, g_grid.y + hh - 14, TH->dim, 0.8f);
  vtx(g_grid.x + hw - 4, g_grid.y + hh - 4, TH->dim, 0.8f);
  vtx(g_grid.x + hw - 14, g_grid.y + hh - 4, TH->dim, 0.8f);
  for (int k = 0; k < 2; k++) {
    Box tr_, th;
    double keep = M.base2;
    vbar(&tr_, &th, k);
    M.base2 = keep;
    float r = 3, x1 = th.x + th.w, y1 = th.y + th.h;
    uint32_t c = TH->dim;
    float al = M.kind == (k ? M_VBAR : M_HBAR) ? 0.9f : 0.5f;
    if (k) {
      arc(th.x + r, th.y + r, 0, r, -1.5708f, 1.5708f, c, al);
      rect(th.x, th.y + r, th.w, th.h - 2 * r, c, al);
      arc(th.x + r, y1 - r, 0, r, 1.5708f, 4.7124f, c, al);
    }
    else {
      arc(th.x + r, th.y + r, 0, r, 3.14159f, 6.28318f, c, al);
      rect(th.x + r, th.y, th.w - 2 * r, th.h, c, al);
      arc(x1 - r, th.y + r, 0, r, 0, 3.14159f, c, al);
    }
  }
  flush();
}

/* ── pages for paper ─────────────────────────────────────────────────── */
static int pdf_new(void) {
  if (F.nobj + 1 >= F.cat) F.at = xrealloc(F.at, sizeof(size_t) * (size_t)(F.cat = F.cat ? F.cat * 2 : 64));
  return ++F.nobj;
}
static void pdf_obj(int id) {
  F.at[id] = F.o.n;
  buf_fmt(&F.o, "%d 0 obj\n", id);
}
static void pdf_stream(int id, const char *dict, const void *data, size_t n, int pack) {
  Buf z = { 0 };
  if (pack) {
    uint32_t a = 1, b = 0;
    buf_add(&z, "\x78\x01", 2);
    deflate_raw(&z, data, n);
    for (size_t i = 0; i < n; i++) {
      a = (a + ((const uint8_t *)data)[i]) % 65521;
      b = (b + a) % 65521;
    }
    uint8_t e[4] = { (uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a };
    buf_add(&z, e, 4);
    data = z.p;
    n = z.n;
  }
  pdf_obj(id);
  buf_fmt(&F.o, "<<%s%s/Length %lu>>\nstream\n", dict, pack ? "/Filter/FlateDecode" : "", (unsigned long)n);
  buf_add(&F.o, data, n);
  buf_str(&F.o, "\nendstream\nendobj\n");
  free(z.p);
}
static int pdf_image(Blob *b) {
  int w, h, n;
  char d[200];
  for (int i = 0; i < F.nim; i++) if (F.im[i].b == b) return i;
  if (F.nim == COUNT(F.im)) return -1;
  if (!strcmp(b->ext, "jpg") || !strcmp(b->ext, "jpeg")) if (stbi_info_from_memory(b->p, (int)b->n, &w, &h, &n) && (n == 1 || n == 3)) {
      int id = pdf_new();
      snprintf(d, sizeof d, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/%s/Filter/DCTDecode", w, h, n == 1 ? "DeviceGray" : "DeviceRGB");
      pdf_stream(id, d, b->p, b->n, 0);
      F.im[F.nim].b = b;
      F.im[F.nim].obj = id;
      return F.nim++;
    }
  uint8_t *p = stbi_load_from_memory(b->p, (int)b->n, &w, &h, &n, 4);
  if (!p) return -1;
  size_t px = (size_t)w * (size_t)h;
  uint8_t *al = xmalloc(px);
  int see = 0, mask = 0;
  for (size_t i = 0; i < px; i++) {
    al[i] = p[i * 4 + 3];
    see |= al[i] != 255;
    memmove(p + i * 3, p + i * 4, 3);
  }
  if (see) {
    mask = pdf_new();
    snprintf(d, sizeof d, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceGray", w, h);
    pdf_stream(mask, d, al, px, 1);
  }
  int id = pdf_new(), k = snprintf(d, sizeof d, "/Type/XObject/Subtype/Image/Width %d/Height %d/BitsPerComponent 8/ColorSpace/DeviceRGB", w, h);
  if (mask) snprintf(d + k, sizeof d - (size_t)k, "/SMask %d 0 R", mask);
  pdf_stream(id, d, p, px * 3, 1);
  free(al);
  stbi_image_free(p);
  F.im[F.nim].b = b;
  F.im[F.nim].obj = id;
  return F.nim++;
}
static void pdf_page_end(double w, double h) {                     /* size in points */
  if (F.npage == F.cpage) F.page = xrealloc(F.page, sizeof(int) * (size_t)(F.cpage = F.cpage ? F.cpage * 2 : 16));
  int body = pdf_new(), id = pdf_new();
  buf_str(&F.c, "Q\n");
  pdf_stream(body, "", F.c.p, F.c.n, 1);
  pdf_obj(id);
  buf_fmt(&F.o, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %.2f %.2f]/Resources 3 0 R/Contents %d 0 R>>\nendobj\n", w, h, body);
  F.page[F.npage++] = id;
}
static void pdf_fonts(Buf *res) {                                  /* the outlines used, as Type 3 fonts of 256 glyphs */
  int keep = g_font_bold_hint;
  for (int f = 0; f * 256 < F.ngl; f++) {
    int n = F.ngl - f * 256 < 256 ? F.ngl - f * 256 : 256, id = pdf_new(), um = pdf_new(), first = F.nobj + 1;
    Buf w = { 0 }, cm = { 0 }, g = { 0 };
    buf_fmt(res, "/F%d %d 0 R", f, id);
    for (int i = 0; i < n; i++) pdf_new();
    buf_str(&cm, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /U def /CMapType 2 def\n1 begincodespacerange <00> <FF> endcodespacerange\n");
    for (int i = 0; i < n; i++) {
      const PGlyph *q = &F.gl[f * 256 + i];
      stbtt_vertex *v = NULL;
      int x0 = 0, y0 = 0, x1 = 0, y1 = 0, nv = 0, fat = 0;
      g_font_bold_hint = 0;
      fat = q->bold & 1 && (q->bold & 2 || bold_is_synthetic(q->cp));
      g_font_bold_hint = q->bold & 1;
      stbtt_fontinfo *fi = q->bold & 2 ? &g_cjk_font_info : font_for_codepoint(q->cp);
      g.n = 0;
      float k = fi ? 1000 * stbtt_ScaleForMappingEmToPixels(fi, 1) : 0;
      if (fi && q->cp > 32) {
        int gi = stbtt_FindGlyphIndex(fi, q->cp);
        if (stbtt_GetGlyphBox(fi, gi, &x0, &y0, &x1, &y1)) nv = stbtt_GetGlyphShape(fi, gi, &v);
      }
      float kx = k * q->sx, dx = q->dx;
      buf_fmt(&g, "%.3f 0 %.0f %.0f %.0f %.0f d1\n", q->adv, (float)x0 * kx + dx - 20, (float)y0 * k - 20, (float)x1 * kx + dx + 20, (float)y1 * k + 20);
      float px = 0, py = 0;
      for (int j = 0; j < nv; j++) {
        float x = v[j].x * kx + dx, y = v[j].y * k, a = v[j].cx * kx + dx, b = v[j].cy * k;
        if (v[j].type == STBTT_vmove) buf_fmt(&g, "%s%.0f %.0f m\n", j ? "h " : "", x, y);
        else if (v[j].type == STBTT_vline) buf_fmt(&g, "%.0f %.0f l\n", x, y);
        else if (v[j].type == STBTT_vcurve) buf_fmt(&g, "%.0f %.0f %.0f %.0f %.0f %.0f c\n", px + (a - px) * 2 / 3, py + (b - py) * 2 / 3, x + (a - x) * 2 / 3, y + (b - y) * 2 / 3, x, y);
        else buf_fmt(&g, "%.0f %.0f %.0f %.0f %.0f %.0f c\n", a, b, v[j].cx1 * kx + dx, v[j].cy1 * k, x, y);
        px = x;
        py = y;
      }
      if (nv) buf_str(&g, fat ? "h 32 w B\n" : "h f\n");
      if (v) stbtt_FreeShape(fi, v);
      pdf_stream(first + i, "", g.p, g.n, 1);
      buf_fmt(&w, "%.3f ", q->adv);
      if (i % 100 == 0) buf_fmt(&cm, "%d beginbfchar\n", n - i < 100 ? n - i : 100);
      if (q->cp < 0x10000) buf_fmt(&cm, "<%02X> <%04X>\n", i, q->cp);
      else buf_fmt(&cm, "<%02X> <%04X%04X>\n", i, 0xD800 + ((q->cp - 0x10000) >> 10), 0xDC00 + ((q->cp - 0x10000) & 1023));
      if (i % 100 == 99 || i == n - 1) buf_str(&cm, "endbfchar\n");
    }
    buf_str(&cm, "endcmap CMapName currentdict /CMap defineresource pop end end\n");
    pdf_stream(um, "", cm.p, cm.n, 1);
    pdf_obj(id);
    buf_fmt(&F.o, "<</Type/Font/Subtype/Type3/FontBBox[-500 -500 1500 1500]/FontMatrix[.001 0 0 .001 0 0]/FirstChar 0/LastChar %d/Resources<<>>/ToUnicode %d 0 R/Widths[", n - 1, um);
    buf_add(&F.o, w.p, w.n);
    buf_str(&F.o, "]/Encoding<</Type/Encoding/Differences[0");
    for (int i = 0; i < n; i++) buf_fmt(&F.o, "/g%d", i);
    buf_str(&F.o, "]>>/CharProcs<<");
    for (int i = 0; i < n; i++) buf_fmt(&F.o, "/g%d %d 0 R", i, first + i);
    buf_str(&F.o, ">>>>\nendobj\n");
    free(w.p);
    free(cm.p);
    free(g.p);
  }
  g_font_bold_hint = keep;
}
static void pdf_finish(void) {
  Buf r = { 0 };
  buf_str(&r, "<</Font<<");
  pdf_fonts(&r);
  buf_str(&r, ">>/XObject<<");
  for (int i = 0; i < F.nim; i++) buf_fmt(&r, "/I%d %d 0 R", i, F.im[i].obj);
  buf_str(&r, ">>/ExtGState<<");
  F.alpha[100] = 1;
  for (int i = 0; i <= 100; i++) if (F.alpha[i]) buf_fmt(&r, "/G%d<</ca %.2f/CA %.2f>>", i, i / 100.0, i / 100.0);
  buf_str(&r, ">>>>\nendobj\n");
  pdf_obj(3);
  buf_add(&F.o, r.p, r.n);
  pdf_obj(2);
  buf_str(&F.o, "<</Type/Pages/Kids[");
  for (int i = 0; i < F.npage; i++) buf_fmt(&F.o, "%d 0 R ", F.page[i]);
  buf_fmt(&F.o, "]/Count %d>>\nendobj\n", F.npage);
  pdf_obj(1);
  buf_str(&F.o, "<</Type/Catalog/Pages 2 0 R>>\nendobj\n");
  size_t at = F.o.n;
  buf_fmt(&F.o, "xref\n0 %d\n0000000000 65535 f \n", F.nobj + 1);
  for (int i = 1; i <= F.nobj; i++) buf_fmt(&F.o, "%010lu 00000 n \n", (unsigned long)F.at[i]);
  buf_fmt(&F.o, "trailer\n<</Size %d/Root 1 0 R>>\nstartxref\n%lu\n%%%%EOF\n", F.nobj + 1, (unsigned long)at);
  free(r.p);
}
static const struct {
  int id;
  const char *name;
  float w, h;
} g_paper[] = { { PAPER_A4, "A4", 210, 297 }, { PAPER_A3, "A3", 297, 420 }, { PAPER_A5, "A5", 148, 210 }, { PAPER_B4, "B4", 257, 364 }, { PAPER_B5, "B5", 182, 257 }, { PAPER_LETTER, "Letter", 215.9f, 279.4f }, { PAPER_LEGAL, "Legal", 215.9f, 355.6f } };
static int page_breaks(const Sheet *s, int rows, int a, int b, double room, double rep, int rep1, int **out) {
  int n = 0, cap = 0;
  double used = 1e300, max = room;
  for (int i = a; i <= b; i++) {
    double z = rows ? row_height(s, i) : col_width(s, i);
    int brk = !s->page.fit && i > a && (rows ? i < s->nrows && s->rows[i].brk : i < s->ncols && s->cols[i].brk);
    if ((z > 0 && used + z > max + 0.01) || (brk && used > 0)) {
      if (n + 1 >= cap) *out = xrealloc(*out, sizeof(int) * (size_t)(cap = cap ? cap * 2 : 16));
      (*out)[n++] = i;
      used = 0;
      max = i > rep1 ? fmax(room - rep, 1) : room;
    }
    used += z;
  }
  if (n) (*out)[n] = b + 1;
  return n;
}
static void page_pane(Sheet *s, Box b, int r, int c) {
  if (b.w <= 0 || b.h <= 0) return;
  F.box = b;
  s->top = rowy(s, r);
  s->left = colx(s, c);
  build_items(s);
  draw_cells(s);
  for (int i = 0; i < g_nit; i++) {
    const Style *k = g_it[i].st;
    if (g_it[i].fill != NO_COLOR || k->border[0] || k->border[1] || k->border[2] || k->border[3] || k->diag || (g_it[i].t && *g_it[i].t)) F.ink = 1;
  }
  for (int i = 0; i < s->nchart; i++) {
    Box q = isect(b, obj_box(s, &s->charts[i].x));
    if (q.w > 0 && q.h > 0) {
      clip(b);
      F.ink = 1;
      draw_chart(s, &s->charts[i], 0);
    }
  }
  for (int i = 0; i < s->npic; i++) {
    Box q = isect(b, obj_box(s, &s->pics[i].x));
    if (q.w > 0 && q.h > 0) {
      F.ink = 1;
      clip(b);
      draw_pic(s, &s->pics[i]);
    }
  }
  unclip();
}
/* Columns and rows on paper: whole dots of a 600 dpi printer, each rounded for itself; a row counts in quarters of a
 * pixel and is rounded down. A new workbook has the sizes of Calibri 11. */
#define PRX(s) ((s)->prx > 0 ? (s)->prx : 47 / (7 * 6.25f))
#define PRY(s) ((s)->pry > 0 ? (s)->pry : 121 / (20 * 6.25f))
static int col_paper(float w, float k) {
  return w > 0 ? (int)fmaxf(rintf(w * k * DEV), 1) : 0;
}
static int row_paper(float h, float k) {
  return h > 0 ? (int)fmaxf(floorf(floorf(h * 4 + .5f) / 4 * k * DEV + .1251f), 1) : 0;
}
static void paper_size(Sheet *s, int r1, int c1) {
  int nr = r1 + 1 > s->nrows ? r1 + 1 : s->nrows, nc = c1 + 1 > s->ncols ? c1 + 1 : s->ncols;
  RowInfo *r = xcalloc((size_t)nr, sizeof *r);
  ColInfo *c = xcalloc((size_t)nc, sizeof *c);
  if (s->nrows) memcpy(r, s->rows, sizeof *r * (size_t)s->nrows);
  if (s->ncols) memcpy(c, s->cols, sizeof *c * (size_t)s->ncols);
  for (int i = 0; i < nr; i++) r[i].h = row_paper(row_height(s, i) ? exact_size(row_height(s, i), r[i].exact) : 0, PRY(s));
  for (int i = 0; i < nc; i++) c[i].w = col_paper((float)col_width(s, i), PRX(s));
  s->rows = r;
  s->cols = c;
  s->nrows = nr;
  s->ncols = nc;
  s->ry = NULL;
}
static void obj_scale(Sheet *s, double kx, double ky) {
  for (int i = 0; i < s->nchart + s->npic; i++) {
    double *q = i < s->nchart ? &s->charts[i].x : &s->pics[i - s->nchart].x;
    q[0] *= kx;
    q[1] *= ky;
    q[2] *= kx;
    q[3] *= ky;
  }
}
static int pdf_paper(Sheet *s, const char **err);
/* Adds the pages of a sheet to the PDF; returns their number, 0 with a message in err. */
static int pdf_pages(Sheet *s, const char **err) {
  double kx = PRX(s) * DEV, ky = PRY(s) * DEV;
  RowInfo *r = s->rows;
  ColInfo *c = s->cols;
  double *ry = s->ry;
  int nr = s->nrows, nc = s->ncols, nry = s->nry, n;
  Range u = print_range(s);
  int r1 = u.r1, c1 = u.c1;
  for (int i = 0; i < s->nchart + s->npic; i++) {
    double *q = i < s->nchart ? &s->charts[i].x : &s->pics[i - s->nchart].x;
    r1 = fmax(r1, row_at(s, q[1] + q[3]));
    c1 = fmax(c1, col_at(s, q[0] + q[2]));
  }
  ry = s->ry;
  nry = s->nry;
  paper_size(s, r1 < 0 ? 0 : r1, c1 < 0 ? 0 : c1);
  obj_scale(s, kx, ky);
  g_dev = DEV;
  n = pdf_paper(s, err);
  g_dev = 1;
  obj_scale(s, 1 / kx, 1 / ky);
  free(s->rows);
  free(s->cols);
  free(s->ry);
  s->rows = r;
  s->cols = c;
  s->ry = ry;
  s->nrows = nr;
  s->ncols = nc;
  s->nry = nry;
  return n;
}
/* Text that runs over the last column is printed too: the columns it reaches count. */
static int spill_col(Sheet *s, Range g) {
  int c1 = g.c1;
  for (int r = 0; r <= g.r1; r++) {
    int c = g.c1;
    const Cell *x = NULL;
    while (c >= 0 && (!(x = cell_get(s, r, c)) || x->v.t == T_EMPTY)) c--;
    if (c < 0 || x->v.t != T_STR || !row_height(s, r) || !col_width(s, c) || merge_at(s, r, c)) continue;
    const Style *st = &BK->styles[x->st];
    if (st->wrap || st->shrink || (st->halign != HA_GENERAL && st->halign != HA_LEFT)) continue;
    char b[4096];
    uint32_t col;
    cell_display(s, r, c, b, sizeof b, &col);
    if (strchr(b, '\n')) continue;
    g_font = font_code(st->font, st->bold, st->italic);
    float w = text_w(b, cell_px(st), st->bold) + (3 + (float)st->indent * 12) * g_dev;
    g_font = 0;
    while (w > (float)col_width(s, c) && c < MAX_COLS - 1) w -= (float)col_width(s, c++);
    if (c > c1) c1 = c;
  }
  return c1;
}
/* Header and footer of a printed page. top: 0 header, 1 footer. */
static void page_edge(const Sheet *s, int foot, double pw, double ph, int page, int pages) {
  typedef struct {
    int sec, line;
    char t[512];
    Style st;
  } Seg;
  const PageSetup *p = &s->page;
  const char *q = p->hf[foot];
  if (!q || !*q) return;
  Seg *g = xcalloc(64, sizeof *g);
  int n = 0, sec = 1, line[3] = { 0 };
  Style base = BK->styles[BK->normal < BK->nstyle ? BK->normal : 0], st;
  if (!base.font) base.font = BK->font0;
  base.bold = base.italic = base.underline = base.strike = 0;
  base.color = NO_COLOR;
  st = base;
  time_t now = time(NULL);
  struct tm *tm = localtime(&now);
  while (*q && n < 64) {
    char u[512] = "";
    if (*q == '&' && q[1]) {
      char k = q[1];
      q += 2;
      if (k == 'L' || k == 'C' || k == 'R') {
        sec = k == 'L' ? 0 : k == 'C' ? 1 : 2;
        st = base;
        continue;
      }
      if (k == 'P' || k == 'N') {
        int v = k == 'P' ? page : pages;
        if ((*q == '+' || *q == '-') && isdigit((unsigned char)q[1])) {
          v += *q == '+' ? atoi(q + 1) : -atoi(q + 1);
          for (q++; isdigit((unsigned char)*q); q++) ;
        }
        snprintf(u, sizeof u, "%d", v);
      }
      else if (k == 'D') snprintf(u, sizeof u, "%d/%02d/%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
      else if (k == 'T') snprintf(u, sizeof u, "%d:%02d", tm->tm_hour, tm->tm_min);
      else if (k == 'A') snprintf(u, sizeof u, "%s", s->name);
      else if (k == 'F') {
        const char *f = g_loaded, *e;
        for (e = f; *e; e++) if (*e == '/' || *e == '\\') f = e + 1;
        snprintf(u, sizeof u, "%.500s", f);
      }
      else if (k == '&') strcpy(u, "&");
      else if (k == '"') {                                      /* "font,style" */
        char f[128];
        size_t l = strcspn(q, "\"");
        snprintf(f, sizeof f, "%.*s", (int)l, q);
        q += l + (q[l] == '"');
        char *e = strchr(f, ',');
        if (e) *e++ = 0;
        if (*f && strcmp(f, "-")) st.font = (uint16_t)font_id(f);
        st.bold = e && (strstr(e, "Bold") || strstr(e, "太字"));
        st.italic = e && (strstr(e, "Italic") || strstr(e, "斜体"));
        continue;
      }
      else if (isdigit((unsigned char)k)) {
        int v = k - '0';
        while (isdigit((unsigned char)*q) && v < 100) v = v * 10 + *q++ - '0';
        if (v) st.size = (float)v;
        continue;
      }
      else {
        if (k == 'B') st.bold ^= 1;
        else if (k == 'I') st.italic ^= 1;
        else if (k == 'U' || k == 'E') st.underline ^= 1;
        else if (k == 'S') st.strike ^= 1;
        else if (k == 'K') {
          char hex[7] = "";
          int l = 0;
          while (l < 6 && q[l]) l++;
          memcpy(hex, q, (size_t)l);
          if (strspn(hex, "0123456789abcdefABCDEF") == 6) st.color = (uint32_t)strtoul(hex, NULL, 16);
          q += l;
        }
        continue;
      }
    }
    else if (*q == '\r') {
      q++;
      continue;
    }
    else if (*q == '\n') {
      q++;
      line[sec]++;
      continue;
    }
    else {
      size_t l = strcspn(q, "&\r\n");
      if (!l) l = 1;
      if (l > sizeof u - 1) l = sizeof u - 1;
      memcpy(u, q, l);
      u[l] = 0;
      q += l;
    }
    g[n].sec = sec;
    g[n].line = line[sec];
    g[n].st = st;
    strcpy(g[n++].t, u);
  }
  int lines = MAX(line[0], MAX(line[1], line[2])) + 1;
  double at = foot ? floor(ph * .75 - p->edge[1] * 72) + .48 : floor(p->edge[0] * 72) + 1.48, scale = g_zoom * g_dev;
  for (int i = 0; i < lines; i++) {
    double up = 0, down = 0;
    int k = foot ? lines - 1 - i : i;                             /* a footer grows from the bottom */
#define ON(j, c) (g[j].sec == (c) && g[j].line == (foot ? line[c] - i : k))
    for (int j = 0; j < n; j++) if (ON(j, g[j].sec)) {
        const char *f = font_name(g[j].st.font);
        int cjk = (unsigned char)*f >= 0x80 || !strncmp(f, "MS ", 3) || !strncmp(f, "HG", 2) || !strncmp(f, "Yu ", 3) || !strncmp(f, "Meiryo", 6) || !strncmp(f, "BIZ", 3);
        up = fmax(up, round((cjk ? 1.16 : .928) * g[j].st.size * scale));
        down = fmax(down, round((cjk ? .288 : .236) * g[j].st.size * scale));
      }
    if (up == 0) up = round(1.16 * base.size * scale), down = round(.288 * base.size * scale);
    double y = foot ? at - down : at + up;
    at = foot ? at - up - down : at + up + down;
    for (int c = 0; c < 3; c++) {
      double w = 0, l = p->margin[0] * 72, r = pw * .75 - p->margin[1] * 72;
      for (int j = 0; j < n; j++) if (ON(j, c)) {
          g_font = font_code(g[j].st.font, g[j].st.bold, g[j].st.italic);
          w += text_w(g[j].t, cell_px(&g[j].st) * g_zoom, g[j].st.bold) * .75;
        }
      double x = c == 0 ? floor(l) + 1.48 : c == 1 ? round((l + r - w) / 2) + .48 : round(r - w) + .48;
      for (int j = 0; j < n; j++) if (ON(j, c)) {
          const Style *z = &g[j].st;
          float px = cell_px(z) * g_zoom, X = (float)(x / .75), tw;
          uint32_t col = z->color == NO_COLOR ? 0 : z->color;
          g_font = font_code(z->font, z->bold, z->italic);
          g_italic = z->italic;
          g_base = (float)(y / .75);
          tw = text_w(g[j].t, px, z->bold);
          text(g[j].t, X, 0, 0, col, px, z->bold);
          if (z->underline) rect(X, g_base + px * .1f, tw, px / 14, col, 1);
          if (z->strike) rect(X, g_base - px * .3f, tw, px / 14, col, 1);
          x += tw * .75;
        }
      g_font = g_italic = 0;
      g_base = -1e9f;
    }
  }
#undef ON
  free(g);
}
static int pdf_paper(Sheet *s, const char **err) {
  PageSetup *p = &s->page;
  Range g = print_range(s);
  if (g.r1 < 0 || g.c1 < 0) g = mk_range(0, 0, -1, -1);
  for (int i = 0; i < s->nchart + s->npic; i++) {
    double *q = i < s->nchart ? &s->charts[i].x : &s->pics[i - s->nchart].x;
    int r = row_at(s, q[1] + q[3]), c = col_at(s, q[0] + q[2]);
    if (r > g.r1) g.r1 = r;
    if (c > g.c1) g.c1 = c;
  }
  int last = g.r1, lastc = g.c1;                                               /* no page only for the empty rows below, but they count for the size */
  for (int r = s->nrows - 1; r > g.r1 && g.r1 >= 0; r--) if (s->rows[r].used) g.r1 = r;
  if (!p->has_area) g.c1 = spill_col(s, g);
  if (p->has_area) {
    Range a = p->area;
    g = mk_range(a.r0, a.c0, a.r1 == MAX_ROWS - 1 ? g.r1 : a.r1, a.c1 == MAX_COLS - 1 ? g.c1 : a.c1);
    last = g.r1;
  }
  if (g.r1 < g.r0 || g.c1 < g.c0) {
    *err = "There is nothing to print.";
    return 0;
  }
  float mw = g_paper[0].w, mh = g_paper[0].h;
  for (int i = 0; i < COUNT(g_paper); i++) if (g_paper[i].id == p->paper) {
      mw = g_paper[i].w;
      mh = g_paper[i].h;
    }
  if (p->landscape) {
    float t = mw;
    mw = mh;
    mh = t;
  }
  double pw = mw / 25.4 * 96, ph = mh / 25.4 * 96, W = fmax(pw - (p->margin[0] + p->margin[1]) * 96, 40), HH = fmax(ph - (p->margin[2] + p->margin[3]) * 96, 40);
  double hw = p->heads ? 40 * DEV : 0, hh = p->heads ? 20 * DEV : 0, tw = colx(s, g.c1 + 1) - colx(s, g.c0) + hw, z = (p->scale > 0 ? p->scale / 100.0 : 1) / DEV;
  int rep = p->rep1 >= p->rep0 && p->rep1 < g.r1 && p->rep0 >= 0, *rb = NULL, *cb = NULL, nr, nc;
  double rh = rep ? rowy(s, p->rep1 + 1) - rowy(s, p->rep0) : 0;
  if (p->fit) z = p->fit_w > 0 ? fmax(floor(fmin(1, W * p->fit_w / tw * DEV) * 100), 10) / 100 / DEV : 1 / DEV;
  for (;; z -= 0.01 / DEV) {                                       /* whole percents */
    nr = page_breaks(s, 1, g.r0, g.r1, HH / z - hh, rh, rep ? p->rep1 : MAX_ROWS, &rb);
    nc = page_breaks(s, 0, g.c0, g.c1, W / z - hw, 0, MAX_COLS, &cb);
    if (!p->fit || z < 0.105 / DEV || ((p->fit_w <= 0 || nc <= p->fit_w) && (p->fit_h <= 0 || nr <= p->fit_h))) break;
  }
  while (nr > 1 && rb[nr - 1] > last) nr--;
  if (!nr || !nc || (double)nr * nc > 20000) {
    free(rb);
    free(cb);
    *err = nr && nc ? "That would be too many pages." : "There is nothing to print.";
    return 0;
  }
  /* draw with the window's code, then put everything back */
  float zoom = g_zoom, px = g_px;
  int dark = g_dark, fr = s->frozen_r, fc = s->frozen_c, gl = s->gridlines;
  double top = s->top, left = s->left;
  F.on = 1;
  g_zoom = (float)z;
  g_px = 4;
  g_dark = 0;
  s->frozen_r = s->frozen_c = 0;
  s->gridlines = p->grid;
  for (int j = 0; j < nc; j++) for (int i = 0; i < nr; i++) {
      int r0 = rb[i], c0 = cb[j], two = rep && r0 > p->rep1;
      double w = fmin((colx(s, cb[j + 1]) - colx(s, c0)) * z, W - hw * z), h = fmin((rowy(s, rb[i + 1]) - rowy(s, r0)) * z, HH - (hh + (two ? rh : 0)) * z), th = two ? rh * z : 0;
      double x = p->margin[0] * 96 + (p->center ? fmax((W - w - hw * z) / 2 - 1.25, 0) : 0), y = p->margin[2] * 96 + (p->middle ? fmax((HH - h - (hh + (two ? rh : 0)) * z) / 2 - 1.25, 0) : 0);
      F.c.n = 0;
      F.ink = 0;
      F.col = 0xFFFFFFFFu;
      F.gs = 100;
      buf_fmt(&F.c, "0.75 0 0 -0.75 0 %.2f cm q\n", ph * 0.75);
      page_pane(s, box((float)(x + hw * z), (float)(y + hh * z), (float)w, (float)th), p->rep0, c0);
      for (int k = two ? 0 : 1; k < 2; k++) {
        if (k) page_pane(s, box((float)(x + hw * z), (float)(y + hh * z + th), (float)w, (float)h), r0, c0);
        if (p->heads) for (int q = 0; q < g_nr; q++) {
            char t[16];
            float fs = 12 * g_zoom * g_dev, ww = (float)(hw * z);
            snprintf(t, sizeof t, "%d", g_rows[q].i + 1);
            rect((float)x, g_rows[q].p, ww, g_rows[q].s, 0xF3F5F4, 1);
            frame((float)x, g_rows[q].p, ww, g_rows[q].s, 0.4f, 0x9AA39F, 1);
            text(t, (float)x + (ww - text_w(t, fs, 0)) / 2, g_rows[q].p, g_rows[q].s, 0x5C6662, fs, 0);
          }
      }
      if (p->heads) for (int q = 0; q < g_nc; q++) {
          char t[8];
          float fs = 12 * g_zoom * g_dev, hq = (float)(hh * z);
          col_name(g_cols[q].i, t);
          rect(g_cols[q].p, (float)y, g_cols[q].s, hq, 0xF3F5F4, 1);
          frame(g_cols[q].p, (float)y, g_cols[q].s, hq, 0.4f, 0x9AA39F, 1);
          text(t, g_cols[q].p + (g_cols[q].s - text_w(t, fs, 0)) / 2, (float)y, hq, 0x5C6662, fs, 0);
        }
      if (!F.ink && !p->has_area && c0 > lastc) continue;       /* long text was expected here, but its cell cuts it off */
      unclip();
      page_edge(s, 0, pw, ph, j * nr + i + 1, nr * nc);
      page_edge(s, 1, pw, ph, j * nr + i + 1, nr * nc);
      pdf_page_end(pw * 0.75, ph * 0.75);
    }
  F.on = 0;
  g_zoom = zoom;
  g_px = px;
  g_dark = dark;
  s->frozen_r = fr;
  s->frozen_c = fc;
  s->gridlines = gl;
  s->top = top;
  s->left = left;
  free(rb);
  free(cb);
  mark();
  return nr * nc;
}
/* Writes a sheet, or every visible one when s is NULL, as PDF; returns the number of pages, 0 with a message in err. */
static int pdf_sheet(Sheet *s, const char *path, const char **err) {
  int pages = 0, act = BK->active;
  memset(&F, 0, sizeof F);
  for (int i = 0; i < 3; i++) pdf_new();
  buf_str(&F.o, "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n");
  if (s) pages = pdf_pages(s, err);
  else for (int i = 0; i < BK->nsheet; i++) if (!BK->sheets[i]->hidden) {
        BK->active = i;                                                  /* the drawing code looks at the active sheet */
        pages += pdf_pages(BK->sheets[i], err);
      }
  BK->active = act;
  if (pages) pdf_finish();
  FILE *f = pages ? fopen_utf8(path, "wb") : NULL;
  int ok = f && fwrite(F.o.p, 1, F.o.n, f) == F.o.n;
  if (f && fclose(f)) ok = 0;
  free(F.o.p);
  free(F.c.p);
  free(F.at);
  free(F.page);
  free(F.gl);
  memset(&F, 0, sizeof F);
  if (pages && !ok) *err = "The file could not be written.";
  return ok ? pages : 0;
}

/* ── a chart as a PNG picture, for slides ────────────────────────────── */
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
static void png_part(Buf *o, const char *name, const Buf *d) {
  static uint32_t tab[256];
  if (!tab[1]) for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
      tab[i] = c;
    }
  uint32_t n = (uint32_t)d->n, c = 0xFFFFFFFFu;
  uint8_t h[4] = { (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
  buf_add(o, h, 4);
  size_t at = o->n;
  buf_add(o, name, 4);
  if (n) buf_add(o, d->p, n);
  for (size_t i = at; i < o->n; i++) c = tab[(c ^ (uint8_t)o->p[i]) & 255] ^ c >> 8;
  c = ~c;
  uint8_t t[4] = { (uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
  buf_add(o, t, 4);
}
static char *chart_png(Sheet *s, int i) {                          /* a data: address (malloc'd), or NULL */
  double *q = obj_pos(s, i), z = 2;
  if (!q || q[2] < 1 || q[3] < 1) return NULL;
  if (q[2] * z > 2400 || q[3] * z > 2400) z = 2400 / fmax(q[2], q[3]);
  int w = (int)ceil(q[2] * z), h = (int)ceil(q[3] * z), ok;
  if (!g_prog) gl_setup();
  GLuint fb = 0, tex = 0;
  GLint was = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was);
  glGenFramebuffers(1, &fb);
  glGenTextures(1, &tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glBindFramebuffer(GL_FRAMEBUFFER, fb);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  uint8_t *px = xmalloc((size_t)w * (size_t)h * 4);
  if ((ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)) {
    /* the window's drawing code, pointed at the picture for a moment */
    float ow = luna_window_width, oh = luna_window_height, opx = g_px, oz = g_zoom;
    int fw = g_fbw, fh = g_fbh, dark = g_dark, fr = s->frozen_r, fc = s->frozen_c;
    double top = s->top, left = s->left;
    Box grid = g_grid;
    luna_window_width = (float)(w / z);
    luna_window_height = (float)(h / z);
    g_fbw = w;
    g_fbh = h;
    g_px = (float)z;
    g_zoom = 1;
    g_dark = 0;
    s->frozen_r = s->frozen_c = 0;
    s->top = q[1];
    s->left = q[0];
    g_grid = box(-head_w(), -head_h(), (float)q[2] + head_w() + 100, (float)q[3] + head_h() + 100);
    for (int pass = 0; pass < 2; pass++) {                     /* a second time if the glyphs ran out of room */
      unsigned gen = g_dyn_generation;
      g_nv = 0;
      g_clip_on = 0;
      glViewport(0, 0, w, h);
      glDisable(GL_SCISSOR_TEST);
      glClearColor(1, 1, 1, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      draw_chart(s, &s->charts[i], 0);
      flush();
      if (gen == g_dyn_generation) break;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    ok = glGetError() == GL_NO_ERROR;
    luna_window_width = ow;
    luna_window_height = oh;
    g_fbw = fw;
    g_fbh = fh;
    g_px = opx;
    g_zoom = oz;
    g_dark = dark;
    g_grid = grid;
    s->frozen_r = fr;
    s->frozen_c = fc;
    s->top = top;
    s->left = left;
    g_nv = 0;
    g_clip_on = 0;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was);
  glDeleteFramebuffers(1, &fb);
  glDeleteTextures(1, &tex);
  if (g_fbw) glViewport(0, 0, g_fbw, g_fbh);
  glDisable(GL_SCISSOR_TEST);
  luna_invalidate_gl_state();
  mark();
  if (!ok) {
    free(px);
    return NULL;
  }
  Buf raw = { 0 }, z1 = { 0 }, o = { 0 }, hd = { 0 }, none = { 0 };
  uint32_t a = 1, b = 0;
  for (int y = h - 1; y >= 0; y--) {
    buf_add(&raw, "\0", 1);
    for (int x = 0; x < w; x++) buf_add(&raw, px + ((size_t)y * (size_t)w + (size_t)x) * 4, 3);
  }
  free(px);
  for (size_t k = 0; k < raw.n; k++) {
    a = (a + (uint8_t)raw.p[k]) % 65521;
    b = (b + a) % 65521;
  }
  buf_add(&z1, "\x78\x9C", 2);
  deflate_raw(&z1, (uint8_t *)raw.p, raw.n);
  uint8_t ad[4] = { (uint8_t)(b >> 8), (uint8_t)b, (uint8_t)(a >> 8), (uint8_t)a };
  buf_add(&z1, ad, 4);
  uint8_t ih[13] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w, (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0 };
  buf_add(&hd, ih, 13);
  buf_add(&o, "\x89PNG\r\n\x1a\n", 8);
  png_part(&o, "IHDR", &hd);
  png_part(&o, "IDAT", &z1);
  png_part(&o, "IEND", &none);
  raw.n = 0;
  buf_str(&raw, "data:image/png;base64,");
  base64_out(&raw, (uint8_t *)o.p, o.n);
  free(o.p);
  free(z1.p);
  free(hd.p);
  return raw.p;
}

/* ── DOM helpers ─────────────────────────────────────────────────────── */
enum { D_RIBBON, D_NAME, D_FTEXT, D_GRID, D_TABS, D_STAT, D_MENU, D_AC, D_BACK, D_DLG, D_TOAST, D_TIP, D_TITLE, D_ZOOM, D_FIND, D_COUNT };
static const char *const g_ids[D_COUNT] = { "ribbon", "namebox", "ftext", "grid", "tabs", "stat", "menu", "ac", "back", "dlg", "toast", "tip", "title", "zoomv", "find" };
static int g_el[D_COUNT];
static char g_cmds[16][256];
static int g_ncmd;                    /* clicks run after luna-ui is done with the event */
static void post(const char *c) {
  if (g_ncmd < 16) snprintf(g_cmds[g_ncmd++], 256, "%s", c);
}
static void on_cmd(LunaElement *e) {
  if (e && e->id[0]) post(e->id);
}
static void html(int el, const char *h) {
  luna_dom_set_inner_html(g_el[el], h);
  luna_wire_onclick_handlers();
}
static void show(int el, int on) {
  if (on) luna_remove_class(g_el[el], "off");
  else luna_add_class(g_el[el], "off");
}
static int shown(int el) {
  return luna_element_visible(g_el[el]);
}
static Box el_box(int i) {
  Box b = { 0 };
  if (i >= 0) luna_element_bounds(i, &b.x, &b.y, &b.w, &b.h);
  return b;
}
static void hesc(Buf *o, const char *s) {
  for (; *s; s++) {
    if (*s == '<') buf_str(o, "&lt;");
    else if (*s == '&') buf_str(o, "&amp;");
    else if (*s == '"') buf_str(o, "&quot;");
    else buf_add(o, s, 1);
  }
}
static void icon(Buf *o, int cp) {
  char u[8];
  int n = utf8_put(cp, u);
  u[n] = 0;
  buf_fmt(o, "<span class=\"ic\">%s</span>", u);
}

/* ── menus ───────────────────────────────────────────────────────────── */
typedef struct {
  char cmd[96], label[96];
  int icon, on;
  uint32_t color;
} MItem;   /* cmd "" = separator or caption */
static MItem g_menu[80];
static int g_nmenu;
static float g_menu_x, g_menu_y;
static char g_menu_from[64];
static void menu_close(void) {
  if (g_nmenu) {
    g_nmenu = 0;
    show(D_MENU, 0);
    g_menu_from[0] = 0;
  }
}
static void menu_begin(void) {
  menu_close();
}
static void mi(const char *cmd, const char *label, int ic) {
  if (g_nmenu < COUNT(g_menu)) {
    MItem *m = &g_menu[g_nmenu++];
    memset(m, 0, sizeof *m);
    snprintf(m->cmd, sizeof m->cmd, "%s", cmd);
    snprintf(m->label, sizeof m->label, "%s", label);
    m->icon = ic;
    m->color = NO_COLOR;
  }
}
static void menu_show(float x, float y) {
  Buf o = { 0 };
  int sw = 0;
  float w = 150, h = 10;
  for (int i = 0; i < g_nmenu; i++) {
    MItem *m = &g_menu[i];
    if (m->color != NO_COLOR) {
      if (!sw) buf_str(&o, "<div class=\"sws\">");
      sw++;
      buf_fmt(&o, "<div class=\"sw\" id=\"m-%d\" onclick=\"cmd\" style=\"background:#%06X\"></div>", i, m->color);
      if (i + 1 == g_nmenu || g_menu[i + 1].color == NO_COLOR) {
        buf_str(&o, "</div>");
        h += (float)((sw + 9) / 10) * 22 + 8;
        w = fmaxf(w, 236);
        sw = 0;
      }
      continue;
    }
    if (!*m->cmd) {
      if (*m->label) {
        buf_str(&o, "<div class=\"mcap\">");
        hesc(&o, m->label);
        buf_str(&o, "</div>");
        h += 24;
      }
      else {
        buf_str(&o, "<div class=\"msep\"></div>");
        h += 9;
      }
      continue;
    }
    buf_fmt(&o, "<div class=\"mi%s\" id=\"m-%d\" onclick=\"cmd\">", m->on ? " on" : "", i);
    if (m->icon) icon(&o, m->icon);
    else if (m->on) icon(&o, 0xf00c);
    else buf_str(&o, "<span class=\"ic\"></span>");
    buf_str(&o, "<span class=\"ml\">");
    hesc(&o, m->label);
    buf_str(&o, "</span></div>");
    w = fmaxf(w, text_w(m->label, 13, 0) + 66);
    h += 28;
  }
  if (h > luna_window_height - 16) {
    h = luna_window_height - 16;
    w += 12;
  }
  x = CLAMP(x, 4, fmaxf(luna_window_width - w - 6, 4));
  y = CLAMP(y, 4, fmaxf(luna_window_height - h - 6, 4));
  g_menu_x = x;
  g_menu_y = y;
  char st[64];
  LunaCssVariable v[2] = { { "--mw", st }, { "--mh", st + 32 } };
  snprintf(st, 32, "%.0fpx", w);
  snprintf(st + 32, 32, "%.0fpx", h);
  luna_css_set_variables(v, 2);
  html(D_MENU, o.p ? o.p : "");
  show(D_MENU, 1);                       /* first: a class change restores the position from the style sheet */
  luna_set_position(g_el[D_MENU], x, y);
  free(o.p);
}
static void menu_at(const char *id) {
  Box b = el_box(luna_get_element_by_id(id));
  menu_show(b.x, b.y + b.h + 2);
  snprintf(g_menu_from, sizeof g_menu_from, "%s", id);
}
static const uint32_t g_swatch[] = { 0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x1F7A43, 0xE08A2C, 0x3B7DD8, 0xC2473F, 0x8A5FBF, 0x2AA5A0,
                                     0xF2F2F2, 0x7F7F7F, 0xD0CECE, 0xD6DCE4, 0xD3E8DB, 0xFBE5D0, 0xD8E5F7, 0xF6DAD8, 0xE8DFF2, 0xD4EEEC, 0xD9D9D9, 0x595959, 0xAEABAB, 0xADB9CA, 0xA7D1B6, 0xF7CBA1, 0xB1CBEF, 0xEDB5B2, 0xD0BFE5, 0xA9DCD9,
                                     0xBFBFBF, 0x3F3F3F, 0x757070, 0x8496B0, 0x155A30, 0xA8651C, 0x2A5AA0, 0x8F322C, 0x64428C, 0x1D7874, 0xC00000, 0xFF0000, 0xFFC000, 0xFFFF00, 0x92D050, 0x00B050, 0x00B0F0, 0x0070C0, 0x002060, 0x7030A0
                                   };
static void swatches(const char *prefix) {
  for (int i = 0; i < COUNT(g_swatch); i++) {
    char c[40];
    snprintf(c, sizeof c, "%s:%06X", prefix, g_swatch[i]);
    mi(c, "", 0);
    if (g_nmenu) g_menu[g_nmenu - 1].color = g_swatch[i];
  }
}

/* ── ribbon ──────────────────────────────────────────────────────────── */
typedef struct {
  const char *id, *label;
  int icon;
  const char *key;
} Cmd;
static const Cmd g_cmd[] = {
  { "save", "Save", 0xf0c7, "S" }, { "undo", "Undo", 0xf0e2, "Z" }, { "redo", "Redo", 0xf01e, "Y" }, { "dark", "Dark mode", 0xf186, "" },
  { "paste", "Paste", 0xf0ea, "V" }, { "cut", "Cut", 0xf0c4, "X" }, { "copy", "Copy", 0xf0c5, "C" }, { "pastesp", "Paste special", 0xf0d7, "" }, { "painter", "Format painter", 0xf1fc, "" },
  { "size", "Font size", 0, "" }, { "bigger", "Larger", 0xf062, "" }, { "smaller", "Smaller", 0xf063, "" }, { "bold", "Bold", 0xf032, "B" }, { "italic", "Italic", 0xf033, "I" }, { "underline", "Underline", 0xf0cd, "U" }, { "strike", "Strikethrough", 0xf0cc, "" }, { "color", "Text colour", 0xf031, "" }, { "fill", "Fill colour", 0xf576, "" }, { "borders", "Borders", 0xf84c, "" },
  { "top", "Align top", 0xe4c2, "" }, { "middle", "Align middle", 0xf039, "" }, { "bottom", "Align bottom", 0xe4b8, "" }, { "wrap", "Wrap text", 0xf3be, "" }, { "left", "Align left", 0xf036, "" }, { "center", "Centre", 0xf037, "" }, { "right", "Align right", 0xf038, "" }, { "merge", "Merge cells", 0xf066, "" }, { "indentp", "Indent more", 0xf03c, "" }, { "indentm", "Indent less", 0xf03b, "" },
  { "format", "Number format", 0, "1" }, { "currency", "Currency", -'$', "" }, { "percent", "Percent", 0x25, "" }, { "comma", "Thousands separator", -',', "" }, { "decinc", "More decimals", -1, "" }, { "decdec", "Fewer decimals", -2, "" },
  { "cond", "Conditional formatting", 0xf53f, "" }, { "table", "Format as table", 0xf0ce, "" }, { "insert", "Insert", 0xf067, "" }, { "delete", "Delete", 0xf068, "" }, { "layout", "Format", 0xf545, "" },
  { "sum", "AutoSum", -3, "" }, { "clear", "Clear", 0xf12d, "" }, { "sort", "Sort & filter", 0xf0dc, "" }, { "find", "Find and replace", 0xf002, "F" },
  { "picture", "Picture", 0xf03e, "" }, { "link", "Link", 0xf0c1, "K" }, { "note", "Comment", 0xf075, "" }, { "pivot", "Pivot table", 0xf1b3, "" }, { "refresh", "Refresh all", 0xf021, "" }, { "valid", "Data validation", 0xf0ae, "" }, { "protect", "Protect sheet", 0xf023, "" }, { "marp", "Marp slides", 0xf1c4, "" },
  { "pagesetup", "Page setup", 0xf15c, "" }, { "areaset", "Set print area", 0xf125, "" }, { "areaclear", "Clear print area", 0xf05e, "" }, { "print", "Print", 0xf02f, "P" }, { "pdf", "Export PDF", 0xf1c1, "" },
  { "chart:0", "Column", 0xe0e3, "" }, { "chart:7", "Stacked", 0xf5fd, "" }, { "chart:1", "Bar", 0xf080, "" }, { "chart:2", "Line chart", 0xf201, "" }, { "chart:3", "Area", 0xf1fe, "" }, { "chart:4", "Pie", 0xf200, "" }, { "chart:5", "Doughnut", 0xf1ce, "" }, { "chart:6", "Scatter", 0xf2a1, "" }, { "today", "Today's date", 0xf133, "" },
  { "fx", "Insert function", -4, "" }, { "fn:math", "Math", 0xf1ec, "" }, { "fn:logic", "Logic", 0xf126, "" }, { "fn:text", "Text", 0xf031, "" }, { "fn:lookup", "Lookup", 0xf002, "" }, { "fn:date", "Date", 0xf133, "" }, { "fn:stats", "Statistics", 0xf080, "" }, { "fn:money", "Finance", 0xf51e, "" }, { "fn:array", "Arrays", 0xf00a, "" }, { "names", "Names", 0xf02b, "" }, { "recalc", "Recalculate", 0xf021, "" },
  { "sortaz", "Sort A to Z", 0xf15d, "" }, { "sortza", "Sort Z to A", 0xf881, "" }, { "filter", "Filter", 0xf0b0, "" }, { "clearfilter", "Clear filter", 0xf05e, "" }, { "dedupe", "Remove duplicates", 0xf24d, "" },
  { "freeze", "Freeze panes", 0xf2dc, "" }, { "gridlines", "Gridlines", 0xf84c, "" }, { "zoomin", "Zoom in", 0xf00e, "" }, { "zoomout", "Zoom out", 0xf010, "" }, { "zoom100", "100%", 0xf002, "" }
};
/* id! large, id+ with its label, / next row */
static const struct {
  const char *tab, *groups;
} g_ribbon[] = {
  { "home", "Clipboard|paste! cut copy / pastesp painter;Font|size bigger smaller color fill / bold italic underline strike borders;Alignment|top middle bottom wrap indentm / left center right merge indentp;Number|format / currency percent comma decinc decdec;Styles|cond+ / table+;Cells|insert+ delete+ / layout+;Editing|sum! clear+ / sort+ find+" },
  { "ins", "Charts|chart:0! chart:7! chart:1! chart:2! chart:3! chart:4! chart:5! chart:6!;Tables|pivot! table!;Objects|picture! link! note!;Function library|fx! today!" },
  { "page", "Page setup|pagesetup! areaset! areaclear!;Print|print! pdf! marp!" },
  { "formulas", "Function library|sum! fx! fn:math! fn:logic! fn:text! fn:lookup! fn:date! fn:stats! fn:money! fn:array!;Names|names!;Calculation|recalc!" },
  { "data", "Sort & filter|sortaz! sortza! filter! clearfilter!;Tools|dedupe! valid! protect!;Pivot tables|pivot! refresh!" },
  { "view", "Window|freeze! gridlines!;Zoom|zoomin! zoom100! zoomout!;Styles|dark!" }
};
static const char *const g_tabs[][2] = { { "home", "Home" }, { "ins", "Insert" }, { "page", "Page layout" }, { "formulas", "Formulas" }, { "data", "Data" }, { "view", "View" } };
static int g_tab;
static const Cmd *cmd_of(const char *id) {
  for (int i = 0; i < COUNT(g_cmd); i++) if (!strcmp(g_cmd[i].id, id)) return &g_cmd[i];
  return NULL;
}
static void cmd_icon(Buf *o, const Cmd *c) {
  if (c->icon == -1) buf_str(o, "<span class=\"tx\">.00</span>");
  else if (c->icon == -2) buf_str(o, "<span class=\"tx\">.0</span>");
  else if (c->icon == -3) buf_str(o, "<span class=\"tx big\">Σ</span>");
  else if (c->icon == -4) buf_str(o, "<span class=\"tx big\">fx</span>");
  else if (c->icon < 0) buf_fmt(o, "<span class=\"tx big\">%s</span>", c->icon == -'$' ? lang_is_ja() ? "¥" : "$" : ",");
  else icon(o, c->icon);
}
static void ribbon_html(Buf *o) {
  for (int t = 0; t < COUNT(g_ribbon); t++) {
    buf_fmt(o, "<div class=\"pane%s\" id=\"p-%s\">", t == g_tab ? "" : " off", g_ribbon[t].tab);
    const char *g = g_ribbon[t].groups;
    while (*g) {
      char cap[48], tok[32];
      int n = (int)strcspn(g, "|"), row = 0;
      snprintf(cap, sizeof cap, "%.*s", n, g);
      g += n + 1;
      buf_str(o, "<div class=\"grp\"><div class=\"gb\">");
      while (*g && *g != ';') {
        while (*g == ' ') g++;
        n = (int)strcspn(g, " ;");
        snprintf(tok, sizeof tok, "%.*s", n, g);
        g += n;
        if (!*tok) continue;
        if (!strcmp(tok, "/")) {
          buf_str(o, "</div><div class=\"row\">");
          continue;
        }
        char m = tok[strlen(tok) - 1];
        if (m == '!' || m == '+') tok[strlen(tok) - 1] = 0;
        const Cmd *c = cmd_of(tok);
        if (!c) continue;
        if (m != '!' && !row) {
          buf_str(o, "<div class=\"rows\"><div class=\"row\">");
          row = 1;
        }
        if (!strcmp(tok, "size") || !strcmp(tok, "format")) {
          buf_fmt(o, "<div class=\"dd %s\" id=\"c-%s\" onclick=\"cmd\"><span class=\"dv\" id=\"v-%s\"></span><span class=\"ic sm\">\xEF\x83\x97</span></div>", tok, tok, tok);
          continue;
        }
        buf_fmt(o, "<div class=\"%s\" id=\"c-%s\" onclick=\"cmd\">", m == '!' ? "bb" : m == '+' ? "b lb" : "b", c->id);
        cmd_icon(o, c);
        if (m == '!' || m == '+') {
          buf_fmt(o, "<span class=\"bl\">");
          hesc(o, tr(c->label));
          buf_str(o, "</span>");
        }
        buf_str(o, "</div>");
      }
      if (row) buf_str(o, "</div></div>");
      buf_str(o, "</div><div class=\"cap\">");
      hesc(o, tr(cap));
      buf_str(o, "</div></div>");
      if (*g == ';') g++;
    }
    buf_str(o, "</div>");
  }
}
static const char g_css[] =
  ":root{--bg:#fff;--fg:#1b1f1d;--panel:#fff;--soft:#f3f5f4;--line:#dfe4e1;--dim:#66706c;--hover:#e6efe9;--on:#cfe6d8;--accent:#1f7a43;--top:#1f7a43;--shade:rgba(20,30,25,.32);--mw:160px;--mh:100px}"
  "*{box-sizing:border-box;margin:0;padding:0}html,body{width:100%;height:100%;overflow:hidden;background:transparent;font-size:13px;color:var(--fg);font-family:sans-serif}"
  "#app{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;flex-direction:column}.off{display:none!important}"
  "#top{height:38px;flex-shrink:0;background:var(--top);display:flex;align-items:center;padding:0 8px;gap:2px;color:#fff;overflow:hidden}"
  ".tb{width:32px;height:28px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:#fff;font-size:14px;flex-shrink:0}.tb:hover{background:rgba(255,255,255,.2)}"
  ".tab{height:30px;padding:0 13px;border-radius:5px;display:flex;align-items:center;cursor:pointer;color:#fff;flex-shrink:0;white-space:nowrap}.tab:hover{background:rgba(255,255,255,.16)}.tab.on{background:rgba(255,255,255,.26);font-weight:700}"
  "#title{flex:1;text-align:right;padding-right:10px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;color:#fff;min-width:0}"
  "#ribbon{height:88px;flex-shrink:0;background:var(--panel);border-bottom:1px solid var(--line);overflow-x:auto;overflow-y:hidden}"
  ".pane{display:flex;height:87px;padding:5px 4px 0 4px}.grp{display:flex;flex-direction:column;flex-shrink:0;padding:0 7px;border-right:1px solid var(--line);height:78px}"
  ".gb{display:flex;height:60px;align-items:center;gap:3px}.rows{display:flex;flex-direction:column;gap:3px}.row{display:flex;gap:2px;height:28px}.cap{height:16px;font-size:11px;color:var(--dim);text-align:center;white-space:nowrap}"
  ".b{min-width:28px;height:28px;border-radius:5px;display:flex;align-items:center;justify-content:center;cursor:pointer;color:var(--fg);flex-shrink:0;white-space:nowrap}.b:hover,.bb:hover,.dd:hover{background:var(--hover)}.b.on,.bb.on{background:var(--on)}"
  ".lb{justify-content:flex-start;padding:0 8px 0 6px;gap:6px}.bb{min-width:54px;height:58px;padding:0 6px;border-radius:6px;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:5px;cursor:pointer;color:var(--fg);white-space:nowrap}"
  ".bb .ic{font-size:20px;color:var(--accent)}.bb .tx{color:var(--accent);font-size:20px}.ic{font-size:14px}.tx{font-size:12px;font-weight:700}.big{font-size:16px}.bl{font-size:12px}.lb .ic{color:var(--accent)}"
  ".dd{height:26px;border:1px solid var(--line);border-radius:5px;display:flex;align-items:center;justify-content:space-between;padding:0 7px;cursor:pointer;background:var(--bg)}.dd.size{width:52px}.dd.format{width:148px}.sm{font-size:10px;color:var(--dim)}.dv{white-space:nowrap}"
  "#fbar{height:32px;flex-shrink:0;border-bottom:1px solid var(--line);display:flex;align-items:center;padding:0 4px;gap:3px}"
  "#namebox{width:104px;height:24px;border:1px solid var(--line);border-radius:4px;background:var(--panel);color:var(--fg);padding:0 7px;font-size:13px;flex-shrink:0}#ftext{flex:1;height:26px;cursor:text;min-width:40px}"
  "#grid{flex:1;min-height:0}#bottom{height:30px;flex-shrink:0;background:var(--soft);border-top:1px solid var(--line);display:flex;align-items:center;padding:0 6px;gap:4px;font-size:12px}"
  "#tabs{display:flex;align-items:center;height:29px;gap:2px;overflow-x:auto;overflow-y:hidden;flex-shrink:1;min-width:60px}.st{height:26px;padding:0 13px;display:flex;align-items:center;cursor:pointer;border-radius:4px;white-space:nowrap;flex-shrink:0;border-bottom:3px solid transparent;color:var(--fg)}.st:hover{background:var(--hover)}.st.on{background:var(--panel);font-weight:700;color:var(--accent);border-bottom:3px solid var(--accent)}"
  "#stat{flex:1;text-align:right;color:var(--dim);white-space:nowrap;overflow:hidden;min-width:0;padding-right:8px}#zoomv{width:42px;text-align:center;cursor:pointer}"
  "#menu{position:absolute;left:0;top:0;width:var(--mw);height:var(--mh);background:var(--panel);border:1px solid var(--line);border-radius:8px;box-shadow:0 8px 26px rgba(0,0,0,.24);padding:4px;overflow-y:auto;overflow-x:hidden;z-index:50}"
  ".mi{height:28px;display:flex;align-items:center;gap:9px;padding:0 9px;border-radius:5px;cursor:pointer;color:var(--fg);white-space:nowrap}.mi:hover{background:var(--hover)}.mi .ic{width:17px;text-align:center;color:var(--accent);font-size:13px}.mi.on{font-weight:700}.msep{height:1px;margin:4px 6px;background:var(--line)}.mcap{height:24px;padding:5px 10px 0;font-size:11px;color:var(--dim)}"
  ".sws{display:flex;flex-wrap:wrap;gap:3px;padding:4px 6px;width:226px}.sw{width:18px;height:18px;border-radius:3px;border:1px solid var(--line);cursor:pointer}.sw:hover{border:2px solid var(--accent)}"
  "#ac{position:absolute;left:0;top:0;width:330px;background:var(--panel);border:1px solid var(--line);border-radius:7px;box-shadow:0 6px 20px rgba(0,0,0,.2);padding:3px;z-index:40}.ai{height:24px;display:flex;align-items:center;padding:0 8px;gap:8px;border-radius:4px;cursor:pointer;white-space:nowrap;overflow:hidden}.ai.on{background:var(--on)}.ah{font-size:11px;color:var(--dim);white-space:nowrap}"
  "#back{position:absolute;left:0;top:0;width:100%;height:100%;background:var(--shade);display:flex;align-items:center;justify-content:center;z-index:60}#dlg{width:430px;max-width:96%;background:var(--panel);border-radius:11px;box-shadow:0 14px 44px rgba(0,0,0,.35);padding:18px;display:flex;flex-direction:column;gap:11px;color:var(--fg)}"
  ".dt{font-size:16px;font-weight:700}.dm{line-height:20px;color:var(--fg)}.dl{font-size:12px;color:var(--dim)}.di{width:100%;height:32px;border:1px solid var(--line);border-radius:5px;padding:0 9px;background:var(--bg);color:var(--fg);font-size:14px}"
  ".dr{display:flex;gap:8px;justify-content:flex-end;flex-wrap:wrap}.btn{height:32px;padding:0 17px;border-radius:6px;border:1px solid var(--line);display:flex;align-items:center;cursor:pointer;background:var(--panel);color:var(--fg);white-space:nowrap}.btn:hover{background:var(--hover)}.btn.pri{background:var(--accent);color:#fff;border-color:var(--accent)}.btn.on{background:var(--on)}"
  ".ta{height:110px;padding:7px 9px;line-height:19px}.dlgw{width:560px!important}.pf{height:32px;display:flex;align-items:center;gap:4px;padding:0 4px}.pf .btn{height:25px;padding:0 9px;font-size:12px}.pn{flex:1;white-space:nowrap;overflow:hidden;min-width:0}.two{display:flex;gap:8px}.two .di{flex:1;min-width:0}"
  ".list{height:250px;overflow-y:auto;border:1px solid var(--line);border-radius:6px;padding:3px}.chips{display:flex;flex-wrap:wrap;gap:6px}"
  "#find{position:absolute;right:26px;top:166px;width:400px;background:var(--panel);border:1px solid var(--line);border-radius:9px;box-shadow:0 8px 26px rgba(0,0,0,.24);padding:12px;display:flex;flex-direction:column;gap:8px;z-index:30}"
  "#toast{position:absolute;left:0;bottom:46px;width:100%;height:36px;display:flex;justify-content:center;z-index:70}.tt{height:36px;padding:0 18px;border-radius:18px;background:#26302b;color:#fff;display:flex;align-items:center;white-space:nowrap}"
  "#tip{position:absolute;left:0;top:0;height:24px;padding:0 9px;border-radius:5px;background:#26302b;color:#fff;font-size:12px;display:flex;align-items:center;white-space:nowrap;z-index:80}";
static void theme_apply(void) {
  static const LunaCssVariable v[2][11] = {
    { { "--bg", "#ffffff" }, { "--fg", "#1b1f1d" }, { "--panel", "#ffffff" }, { "--soft", "#f3f5f4" }, { "--line", "#dfe4e1" }, { "--dim", "#66706c" }, { "--hover", "#e6efe9" }, { "--on", "#cfe6d8" }, { "--accent", "#1f7a43" }, { "--top", "#1f7a43" }, { "--shade", "rgba(20,30,25,.32)" } },
    { { "--bg", "#1b1e1d" }, { "--fg", "#e6eae8" }, { "--panel", "#232826" }, { "--soft", "#1f2322" }, { "--line", "#38403d" }, { "--dim", "#98a39e" }, { "--hover", "#303a35" }, { "--on", "#2b4a37" }, { "--accent", "#4cb377" }, { "--top", "#17492b" }, { "--shade", "rgba(0,0,0,.55)" } }
  };
  luna_css_set_variables(v[g_dark], 11);
}
static char *page_html(void) {
  Buf o = { 0 };
  buf_str(&o, "<!DOCTYPE html><html><head><title>" APP "</title></head><body><div id=\"app\" translate=\"no\"><div id=\"top\"><div class=\"tb\" id=\"c-save\" onclick=\"cmd\">\xEF\x83\x87</div><div class=\"tb\" id=\"c-undo\" onclick=\"cmd\">\xEF\x83\xA2</div><div class=\"tb\" id=\"c-redo\" onclick=\"cmd\">\xEF\x80\x9E</div>");
  buf_fmt(&o, "<div class=\"tab\" id=\"c-file\" onclick=\"cmd\">%s</div>", tr("File"));
  for (int i = 0; i < COUNT(g_tabs); i++) buf_fmt(&o, "<div class=\"tab%s\" id=\"r-%s\" onclick=\"cmd\">%s</div>", i == g_tab ? " on" : "", g_tabs[i][0], tr(g_tabs[i][1]));
  buf_str(&o, "<div id=\"title\"></div></div><div id=\"ribbon\">");
  ribbon_html(&o);
  buf_str(&o, "</div><div id=\"fbar\"><input id=\"namebox\" type=\"text\"><div class=\"b\" id=\"c-names2\" onclick=\"cmd\"><span class=\"ic sm\">\xEF\x83\x97</span></div><div class=\"b\" id=\"c-edno\" onclick=\"cmd\"><span class=\"ic\">\xEF\x80\x8D</span></div><div class=\"b\" id=\"c-edok\" onclick=\"cmd\"><span class=\"ic\">\xEF\x80\x8C</span></div><div class=\"b\" id=\"c-fx2\" onclick=\"cmd\"><span class=\"tx\">fx</span></div><div id=\"ftext\"></div></div>"
              "<div id=\"grid\"></div><div id=\"bottom\"><div id=\"tabs\"></div><div class=\"b\" id=\"c-newsheet\" onclick=\"cmd\"><span class=\"ic\">\x2B</span></div><div id=\"stat\"></div><div class=\"b\" id=\"c-zoomout2\" onclick=\"cmd\"><span class=\"ic\">\xEF\x81\xA8</span></div><div id=\"zoomv\" onclick=\"cmd\"></div><div class=\"b\" id=\"c-zoomin2\" onclick=\"cmd\"><span class=\"ic\">\x2B</span></div></div></div>"
              "<div id=\"menu\" class=\"off\"></div><div id=\"ac\" class=\"off\"></div><div id=\"find\" class=\"off\"></div><div id=\"back\" class=\"off\"><div id=\"dlg\"></div></div><div id=\"toast\" class=\"off\"></div><div id=\"tip\" class=\"off\"></div></body></html>");
  return o.p;
}

/* ── dialogs ─────────────────────────────────────────────────────────── */
static int g_dlg, g_dlg_arg;
static char g_after[1100];            /* what to do once "save changes?" is answered */
static void dlg_close(void) {
  if (g_dlg) {
    g_dlg = DL_NONE;
    show(D_BACK, 0);
    luna_focus_element(-1);
  }
}
static void dlg_open(int kind, Buf *o, const char *focus) {
  menu_close();
  g_dlg = kind;
  luna_update_classes(g_el[D_DLG], kind == DL_PIVOT ? "" : "dlgw", kind == DL_PIVOT ? "dlgw" : "");
  html(D_DLG, o->p);
  show(D_BACK, 1);
  free(o->p);
  luna_focus_element(focus ? luna_get_element_by_id(focus) : -1);
}
static void dlg_input(Buf *o, const char *label, const char *id, const char *value) {
  if (label) buf_fmt(o, "<div class=\"dl\">%s</div>", tr(label));
  buf_fmt(o, "<input class=\"di\" type=\"text\" id=\"%s\" value=\"", id);
  hesc(o, value);
  buf_str(o, "\">");
}
static void dlg_buttons(Buf *o, const char *mid) {
  buf_str(o, "<div class=\"dr\">");
  if (mid) buf_fmt(o, "<div class=\"btn\" id=\"d-mid\" onclick=\"cmd\">%s</div>", tr(mid));
  buf_fmt(o, "<div class=\"btn\" id=\"d-no\" onclick=\"cmd\">%s</div><div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div></div>", tr("Cancel"), tr("OK"));
}
static const char *dlg_val(const char *id) {
  int i = luna_get_element_by_id(id);
  const char *v = i >= 0 ? luna_get_value(i) : "";
  return v ? v : "";
}
static void dlg_simple(int kind, const char *title, const char *label, const char *value) {
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div>", tr(title));
  dlg_input(&o, label, "d-a", value);
  dlg_buttons(&o, NULL);
  dlg_open(kind, &o, "d-a");
}
static void dlg_message(int kind, const char *title, const char *msg, const char *mid) {
  Buf o = { 0 };
  buf_str(&o, "<div class=\"dt\">");
  hesc(&o, tr(title));
  buf_str(&o, "</div><div class=\"dm\">");
  hesc(&o, msg);
  buf_str(&o, "</div>");
  if (kind == DL_INFO) buf_fmt(&o, "<div class=\"dr\"><div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">%s</div></div>", tr("OK"));
  else dlg_buttons(&o, mid);
  dlg_open(kind, &o, NULL);
}

/* ── files ───────────────────────────────────────────────────────────── */
static void run(const char *cmd);
static void doc_replace(Book *b, const char *path) {
  E.on = P.on = 0;
  K.kind = 0;
  g_chart = -1;
  g_nmore = 0;
  doc_free(&D);
  doc_init(&D, b);
  D.saved = D.serial;
  snprintf(g_path, sizeof g_path, "%s", path);
  book_recalc(BK);
  g_rev++;
  mark();
}
static void open_file(const char *path) {
  char err[400] = "";
  Book *b = load_book(path, err, sizeof err);
  if (!b) {
    dlg_message(DL_INFO, "File", err, NULL);
    return;
  }
  doc_replace(b, path);
  if (*BK->lost) {
    char t[500];
    snprintf(t, sizeof t, "%s%s. %s", tr("This file has parts this app cannot keep: "), BK->lost, tr("They will be missing from the saved file."));
    dlg_message(DL_INFO, "File", t, NULL);
  }
  else if (BK->vba) toast("%s", tr("The macros of this file are kept, but not run."));
}
static void insert_picture(const char *path) {
  FILE *f = fopen_utf8(path, "rb");
  uint8_t *p = NULL;
  size_t n = 0;
  int w = 0, h = 0;
  if (f) {
    fseek(f, 0, SEEK_END);
    long z = ftell(f);
    rewind(f);
    if (z > 0 && z < 1 << 28) {
      p = xmalloc((size_t)z);
      n = fread(p, 1, (size_t)z, f);
    }
    fclose(f);
  }
  const char *kind = p ? image_kind(p, n, &w, &h) : NULL;
  if (!kind) {
    free(p);
    toast("%s", tr("Pictures can be PNG, JPEG, GIF or BMP files."));
    return;
  }
  Sheet *s = cur();
  Range g = sel();
  double k = fmin(1, fmin(480.0 / w, 360.0 / h));
  change(1);
  pic_add(s, blob_new(p, n, kind), colx(s, g.c0) + 2, rowy(s, g.r0) + 2, w * k, h * k);
  changed();
  g_chart = PIC + s->npic - 1;
  free(p);
}
/* Opens a web address, a mail address or a file made here with the system. */
#ifdef __EMSCRIPTEN__
EM_JS(void, web_url, (const char *u), { window.open(UTF8ToString(u), '_blank', 'noopener'); });
EM_JS(void, web_print, (const char *path), {
const u = URL.createObjectURL(new Blob([FS.readFile(UTF8ToString(path))], { type: 'application/pdf' })), f = document.createElement('iframe');
  f.style.cssText = 'position:fixed;right:0;bottom:0;width:1px;height:1px;border:0;opacity:0'; f.src = u;
  f.onload = () => { try {
      f.contentWindow.focus();
      f.contentWindow.print();
    } catch (e) {
      window.open(u);
    } setTimeout(() => { f.remove(); URL.revokeObjectURL(u); }, 600000); };
  document.body.appendChild(f);
});
#endif
static int sys_open(const char *u) {
#if MAC
  NSString *q = [NSString stringWithUTF8String:u];
  NSURL *l = !q ? nil : *u == '/' ? [NSURL fileURLWithPath:q] : [NSURL URLWithString:q];
  return l && [[NSWorkspace sharedWorkspace] openURL:l];
#elif defined(__APPLE__)
  NSString *q = [NSString stringWithUTF8String:u];
  NSURL *l = q && *u != '/' ? [NSURL URLWithString:q] : nil;
  if (l) [[UIApplication sharedApplication] openURL:l options:@ {} completionHandler:nil];
  return l != nil;
#elif defined(_WIN32)
  wchar_t w[2100];
  return MultiByteToWideChar(CP_UTF8, 0, u, -1, w, 2100) && (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
#elif defined(__EMSCRIPTEN__)
  if (*u == '/') web_print(u);
  else web_url(u);
  return 1;
#elif defined(__ANDROID__)
  return 0;
#else
  pid_t p = fork();
  if (!p) {
    if (!fork()) {
      execlp("xdg-open", "xdg-open", u, (char *)NULL);
      _exit(127);
    }
    _exit(0);
  }
  if (p > 0) waitpid(p, NULL, 0);
  return p > 0;
#endif
}
static void open_link(const char *u) {
  if (*u == '#') {
    Ref r;
    if (resolve_ref(BK, cur(), u + 1, &r)) {
      char t[256];
      snprintf(t, sizeof t, "goto:%.240s", u + 1);
      run(t);
    }
    else toast("%s", tr("This reference is not valid."));
    return;
  }
  if (strncasecmp(u, "http://", 7) && strncasecmp(u, "https://", 8) && strncasecmp(u, "mailto:", 7)) {
    toast("%s", tr("Only web and mail addresses are opened."));
    return;
  }
  if (!sys_open(u)) {
    luna_clipboard_set(u);
    toast("%s: %.150s", tr("Copied"), u);
  }
}
#ifdef __EMSCRIPTEN__
EM_JS(void, web_open, (int pic), {
  const i = document.createElement('input'); i.type = 'file'; i.accept = pic ? '.png,.jpg,.jpeg,.gif,.bmp' : '.xlsx,.xlsm,.xls,.csv,.tsv,.txt,.md,.markdown';
  i.onchange = async () => { if (!i.files[0]) return; const p = '/' + i.files[0].name.split('/').join('_'); FS.writeFile(p, new Uint8Array(await i.files[0].arrayBuffer())); const n = lengthBytesUTF8(p) + 1, q = _malloc(n); stringToUTF8(p, q, n); _web_opened(q, pic); _free(q); };
  i.click();
});
EM_JS(void, web_download, (const char *path), {
  const p = UTF8ToString(path), a = document.createElement('a'); a.href = URL.createObjectURL(new Blob([FS.readFile(p)])); a.download = p.split('/').pop(); a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 5000);
});
EMSCRIPTEN_KEEPALIVE void web_opened(const char *p, int pic) {
  char c[300];
  snprintf(c, sizeof c, pic ? "c-picture:%s" : "c-open:%s", p);
  post(c);
}
#endif
static int is(const char *a, const char *b) {
  return !strcmp(a, b);
}
static const char *base_name(const char *p) {
  const char *b = p;
  for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
static int has_ext(const char *p, const char *e) {
  size_t n = strlen(p), m = strlen(e);
  return n > m && str_ieq(p + n - m, e);
}
static char g_ext[12];                                             /* the kind of file that was asked for last */
static int save_to(const char *path) {
  char err[400] = "", p[1100];
  snprintf(p, sizeof p, "%.1080s", path);
  if (*g_ext && !strrchr(base_name(p), '.')) strcat(p, g_ext);
  if (has_ext(p, ".md") || has_ext(p, ".markdown")) {
    int marp = !strcmp(g_ext, ".marp.md") || has_ext(p, ".marp.md"), charts = 0;
    size_t n;
    char *t = md_write(BK, marp, chart_png, &n);
    int ok = file_write(p, "", t, n, err, sizeof err);
    free(t);
    if (!ok) {
      dlg_message(DL_INFO, "Save", err, NULL);
      return 0;
    }
#ifdef __EMSCRIPTEN__
    web_download(p);
#endif
    for (int i = 0; i < BK->nsheet; i++) charts += BK->sheets[i]->hidden ? 0 : BK->sheets[i]->nchart + BK->sheets[i]->npic;
    toast("%s", tr(marp ? "Marp slides saved" : charts ? "Saved as Markdown, without charts and pictures" : "Saved as Markdown"));
    return 1;
  }
  if (has_ext(p, ".pdf")) {
    const char *e = NULL;
    int n = pdf_sheet(cur(), p, &e);
    if (!n) {
      dlg_message(DL_INFO, "Export PDF", tr(e), NULL);
      return 0;
    }
#ifdef __EMSCRIPTEN__
    web_download(p);
#endif
    toast(tr("PDF with %d pages saved"), n);
    return 1;
  }
  if (!has_ext(p, ".xlsx") && !has_ext(p, ".csv") && !has_ext(p, ".tsv") && !(BK->vba && has_ext(p, ".xlsm"))) snprintf(p + strlen(p), sizeof p - strlen(p), BK->vba ? ".xlsm" : ".xlsx");
  if (!book_save(BK, BK->active, p, err, sizeof err)) {
    dlg_message(DL_INFO, "Save", err, NULL);
    return 0;
  }
#ifdef __EMSCRIPTEN__
  web_download(p);
#endif
  int csv = !has_ext(p, ".xlsx") && !has_ext(p, ".xlsm");
  toast("%s", tr(csv ? "Only the values of this sheet are stored in a CSV file." : BK->vba && has_ext(p, ".xlsx") ? "Saved without the macros: an .xlsx file cannot hold them." : "Saved"));
  if (!csv || !g_path[0] || !strcmp(g_path, p)) {
    snprintf(g_path, sizeof g_path, "%.1023s", p);
    D.saved = D.serial;
    if (!csv) BK->lost[0] = 0;
  }
  mark();
  return 1;
}
static char g_dir[1024];
static int g_files_save, g_files_pic;
#if !MAC && !defined(_WIN32) && !defined(__EMSCRIPTEN__)
static char g_files[400][256];
static int g_nfiles;
static int file_cmp(const void *a, const void *b) {
  const char *x = a, *y = b;
  int d = (x[strlen(x) - 1] == '/') - (y[strlen(y) - 1] == '/');
  return d ? -d : str_icmp(x, y);
}
static void files_dialog(const char *name) {
  Buf o = { 0 };
  struct stat st;
  if (!*g_dir) {
    const char *h = getenv("HOME");
#ifdef __ANDROID__
    h = luna_android_activity() ? luna_android_activity()->externalDataPath : NULL;
    if (h && *h) {
      snprintf(g_dir, sizeof g_dir, "%s", h);
      mkdir(g_dir, 0770);
    }
#else
    if (h && *h) snprintf(g_dir, sizeof g_dir, MOBILE ? "%s/Documents" : "%s", h);
#endif
    else if (!getcwd(g_dir, sizeof g_dir)) strcpy(g_dir, "/");
  }
  DIR *d = opendir(g_dir);
  g_nfiles = 0;
  for (struct dirent *e; d && (e = readdir(d)) && g_nfiles < 400;) {
    char p[1300];
    if (e->d_name[0] == '.') continue;
    snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
    int dir = !stat(p, &st) && S_ISDIR(st.st_mode);
    int pic = has_ext(p, ".png") || has_ext(p, ".jpg") || has_ext(p, ".jpeg") || has_ext(p, ".gif") || has_ext(p, ".bmp"), doc = has_ext(p, ".xlsx") || has_ext(p, ".xlsm") || has_ext(p, ".xls") || has_ext(p, ".csv") || has_ext(p, ".tsv") || has_ext(p, ".md");
    if (dir || (g_files_pic ? pic : doc)) snprintf(g_files[g_nfiles++], 256, "%.250s%s", e->d_name, dir ? "/" : "");
  }
  if (d) closedir(d);
  qsort(g_files, (size_t)g_nfiles, 256, file_cmp);
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"dl\">", tr(g_files_save ? "Save as..." : "Open..."));
  hesc(&o, g_dir);
  buf_fmt(&o, "</div><div class=\"list\"><div class=\"mi\" id=\"f-up\" onclick=\"cmd\"><span class=\"ic\">\xEF\x81\xA2</span>%s</div>", tr("Up"));
  for (int i = 0; i < g_nfiles; i++) {
    buf_fmt(&o, "<div class=\"mi\" id=\"f-%d\" onclick=\"cmd\">", i);
    icon(&o, g_files[i][strlen(g_files[i]) - 1] == '/' ? 0xf07b : 0xf15b);
    buf_str(&o, "<span class=\"ml\">");
    hesc(&o, g_files[i]);
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  if (g_files_save) dlg_input(&o, NULL, "d-a", name);
  dlg_buttons(&o, NULL);
  dlg_open(DL_FILES, &o, g_files_save ? "d-a" : NULL);
}
#endif
static void ask_open(int pic) {
  (void)g_files_pic;
#if MAC
  NSOpenPanel *p = [NSOpenPanel openPanel];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  p.allowedFileTypes = pic ? @[ @"png", @"jpg", @"jpeg", @"gif", @"bmp" ] : @[ @"xlsx", @"xlsm", @"xls", @"csv", @"tsv", @"txt", @"md", @"markdown" ];
#pragma clang diagnostic pop
  if ([p runModal] == NSModalResponseOK && p.URL) {
    if (pic) insert_picture(p.URL.fileSystemRepresentation);
    else open_file(p.URL.fileSystemRepresentation);
  }
#elif defined(_WIN32)
  wchar_t f[1024] = L"";
  char u[3100];
  OPENFILENAMEW o;
  memset(&o, 0, sizeof o);
  o.lStructSize = sizeof o;
  o.lpstrFile = f;
  o.nMaxFile = 1024;
  o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
  o.lpstrFilter = pic ? L"Pictures\0*.png;*.jpg;*.jpeg;*.gif;*.bmp\0" : L"Workbooks\0*.xlsx;*.xlsm;*.xls;*.csv;*.tsv;*.txt;*.md;*.markdown\0All files\0*.*\0";
  if (GetOpenFileNameW(&o) && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) {
    if (pic) insert_picture(u);
    else open_file(u);
  }
#elif defined(__EMSCRIPTEN__)
  web_open(pic);
#else
  g_files_save = 0;
  g_files_pic = pic;
  files_dialog("");
#endif
}
static int ask_save(const char *ext) {                             /* 1 = saved, 0 = not (yet) */
  char name[300];
  snprintf(name, sizeof name, "%.200s", *g_path ? base_name(g_path) : tr("Untitled"));
  char *dot = strrchr(name, '.');
  if (dot) *dot = 0;
  if (has_ext(name, ".marp")) name[strlen(name) - 5] = 0;
  strcat(name, ext);
  snprintf(g_ext, sizeof g_ext, "%s", ext);
#if MAC
  NSSavePanel *p = [NSSavePanel savePanel];
  p.nameFieldStringValue = [NSString stringWithUTF8String:name];
  if ([p runModal] == NSModalResponseOK && p.URL) return save_to(p.URL.fileSystemRepresentation);
  return 0;
#elif defined(_WIN32)
  wchar_t f[1024] = L"";
  char u[3100];
  MultiByteToWideChar(CP_UTF8, 0, name, -1, f, 1024);
  OPENFILENAMEW o;
  memset(&o, 0, sizeof o);
  o.lStructSize = sizeof o;
  o.lpstrFile = f;
  o.nMaxFile = 1024;
  o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
  int k = !strcmp(ext, ".csv") ? 2 : !strcmp(ext, ".pdf") ? 3 : !strcmp(ext, ".xlsm") ? 4 : strstr(ext, ".md") ? 5 : 1;
  o.lpstrFilter = L"Excel workbook\0*.xlsx\0CSV\0*.csv\0PDF\0*.pdf\0Excel workbook with macros\0*.xlsm\0Markdown\0*.md\0";
  o.nFilterIndex = (DWORD)k;
  o.lpstrDefExt = k == 2 ? L"csv" : k == 3 ? L"pdf" : k == 4 ? L"xlsm" : k == 5 ? L"md" : L"xlsx";
  if (GetSaveFileNameW(&o) && WideCharToMultiByte(CP_UTF8, 0, f, -1, u, sizeof u, NULL, NULL)) return save_to(u);
  return 0;
#elif defined(__EMSCRIPTEN__)
  char q[310];
  snprintf(q, sizeof q, "/%s", name);
  return save_to(q);
#else
  g_files_save = 1;
  g_files_pic = 0;
  files_dialog(name);
  return 0;
#endif
}
/* Runs `then` at once, or after the question about unsaved changes. */
static void guarded(const char *then) {
  if (!edit_commit()) return;
  if (!modified()) {
    run(then);
    return;
  }
  snprintf(g_after, sizeof g_after, "%s", then);
  dlg_message(DL_SAVE, "Save changes?", tr("Your changes will be lost if you do not save them."), "Don't save");
}
static void after_save(void) {
  if (*g_after) {
    char t[1100];
    snprintf(t, sizeof t, "%s", g_after);
    *g_after = 0;
    run(t);
  }
}

/* ── commands on the selection ───────────────────────────────────────── */
enum { S_BOLD, S_ITALIC, S_UNDER, S_STRIKE, S_HA, S_VA, S_WRAP, S_COLOR, S_FILL, S_SIZE, S_GROW, S_FMT, S_DEC, S_INDENT, S_BORDER, S_LOCK, S_COPY };
typedef struct {
  int what, v, mask;
  uint32_t c;
  const char *s;
  const Style *st;
} SArg;
static void style_fn(Style *st, void *ud) {
  const SArg *a = ud;
  switch (a->what) {
  case S_BOLD:
    st->bold = (uint8_t)a->v;
    break;
  case S_ITALIC:
    st->italic = (uint8_t)a->v;
    break;
  case S_UNDER:
    st->underline = (uint8_t)a->v;
    break;
  case S_STRIKE:
    st->strike = (uint8_t)a->v;
    break;
  case S_HA:
    st->halign = (uint8_t)a->v;
    break;
  case S_VA:
    st->valign = (uint8_t)a->v;
    break;
  case S_WRAP:
    st->wrap = (uint8_t)a->v;
    break;
  case S_COLOR:
    st->color = a->c;
    break;
  case S_FILL:
    st->fill = a->c;
    break;
  case S_SIZE:
    st->size = (float)a->v;
    break;
  case S_GROW:
    st->size = CLAMP(st->size + (float)a->v, 6, 96);
    break;
  case S_FMT:
    snprintf(st->fmt, sizeof st->fmt, "%s", a->s);
    break;
  case S_DEC: {
    char f[64];
    fmt_decimals(st->fmt, a->v, f);
    strcpy(st->fmt, f);
    break;
  }
  case S_INDENT:
    st->indent = (uint8_t)CLAMP(st->indent + a->v, 0, 15);
    if (st->indent && st->halign != HA_RIGHT) st->halign = HA_LEFT;
    break;
  case S_BORDER:
    for (int i = 0; i < 4; i++) if (a->mask & (1 << i)) {
        st->border[i] = (uint8_t)a->v;
        st->bcolor[i] = 0;
      }
    break;
  case S_LOCK:
    st->unlocked = (uint8_t)a->v;
    break;
  case S_COPY:
    *st = *a->st;
    break;
  }
}
static void restyle(SArg a) {
  change(many_cells());
  EACH_SEL(g) range_style(cur(), g, style_fn, &a);
  changed();
}
static void fit_rows(Range g) {
  Sheet *s = cur();
  g = used_part(g);
  if (g.r1 - g.r0 < 2000) for (int r = g.r0; r <= g.r1; r++) autofit_row(r);
  (void)s;
}
static void resize_style(SArg a) {
  change(1);
  EACH_SEL(g) {
    range_style(cur(), g, style_fn, &a);
    fit_rows(g);
  }
  changed();
}
static void borders(const char *k) {
  Sheet *s = cur();
  change(1);
  EACH_SEL(g) {
    SArg a = { .what = S_BORDER, .v = BS_THIN, .mask = 15 };
    if (!strcmp(k, "all")) range_style(s, g, style_fn, &a);
    else if (!strcmp(k, "none")) {
      a.v = 0;
      range_style(s, g, style_fn, &a);
    }
    else {
      int out = !strcmp(k, "out") || !strcmp(k, "thick"), st = !strcmp(k, "thick") ? BS_THICK : !strcmp(k, "double") ? BS_DOUBLE : BS_THIN;
      a.v = st;
      if (out || !strcmp(k, "bottom") || !strcmp(k, "double")) {
        a.mask = 1 << SIDE_B;
        range_style(s, mk_range(g.r1, g.c0, g.r1, g.c1), style_fn, &a);
      }
      if (out || !strcmp(k, "top")) {
        a.mask = 1 << SIDE_T;
        range_style(s, mk_range(g.r0, g.c0, g.r0, g.c1), style_fn, &a);
      }
      if (out) {
        a.mask = 1 << SIDE_L;
        range_style(s, mk_range(g.r0, g.c0, g.r1, g.c0), style_fn, &a);
        a.mask = 1 << SIDE_R;
        range_style(s, mk_range(g.r0, g.c1, g.r1, g.c1), style_fn, &a);
      }
    }
  }
  changed();
}
static void clip_copy(int cut) {
  Range g = sel();
  free(K.text);
  K.kind = 1;
  K.sid = cur()->id;
  K.cut = cut;
  K.g = g;
  K.text = range_to_tsv(cur(), used_part(g), '\t', 0);
  luna_clipboard_set(K.text);
  mark();
}
static void clip_markdown(void) {
  Range g = used_part(sel());
  if (cells_in(g) > 200000) {
    toast("%s", tr("That is too much for one table."));
    return;
  }
  char *t = md_range(cur(), g);
  K.kind = 0;
  luna_clipboard_set(t);
  free(t);
  toast("%s", tr("Copied as Markdown"));
  mark();
}
static void clip_paste(int mode, int transpose) {
  Sheet *s = cur();
  Range g = sel();
  char *t = luna_clipboard_get();
  Sheet *from = K.kind ? book_sheet_id(BK, K.sid) : NULL;
  int own = from && (!t || !*t || !strcmp(t, K.text));
  if (!own && (!t || !*t)) {
    free(t);
    return;
  }
  if (s->prot.on && own && mode == PASTE_ALL) mode = PASTE_FORMULAS;
  change(1);
  if (own) {
    int h = K.g.r1 - K.g.r0 + 1, w = K.g.c1 - K.g.c0 + 1, n = 1, m = 1;
    if (transpose) {
      int q = h;
      h = w;
      w = q;
    }
    if (!K.cut && (g.r1 - g.r0 + 1) % h == 0 && (g.c1 - g.c0 + 1) % w == 0 && !needs_full(g)) {
      n = (g.r1 - g.r0 + 1) / h;  /* repeat over a larger selection */
      m = (g.c1 - g.c0 + 1) / w;
    }
    for (int i = 0; i < n; i++) for (int j = 0; j < m; j++) range_copy(from, K.g, s, g.r0 + i * h, g.c0 + j * w, mode, transpose, K.cut);
    g = mk_range(g.r0, g.c0, g.r0 + n * h - 1, g.c0 + m * w - 1);
    if (K.cut) K.kind = 0;
  } else if (!md_paste(s, g.r0, g.c0, t, &g)) tsv_paste(s, g.r0, g.c0, t, '\t', &g);
  changed();
  if (cells_locked(s, g)) {
    doc_drop(&D);
    g_rev++;
    mark();
    toast("%s", tr(PROTECTED));
    free(t);
    return;
  }
  if (g.r1 < MAX_ROWS && g.c1 < MAX_COLS) select_range(g);
  free(t);
}
static void auto_sum(const char *fn) {
  Sheet *s = cur();
  Range g = sel();
  char f[64], a[32];
  static const uint8_t rel[4] = { 0 };
#define NUMAT(r, c) ((r) >= 0 && (c) >= 0 && cell_get(s, r, c) && cell_get(s, r, c)->v.t == T_NUM)
  if (!one_cell(g) && !needs_full(g)) {
    if (cells_locked(s, mk_range(g.r1, g.c0, g.r1 + 1, g.c1)) && !allowed(-1)) return;
    change(0);
    int blank = 1;
    for (int c = g.c0; c <= g.c1; c++) if (filled(s, g.r1, c)) blank = 0;
    int last = blank && g.r1 > g.r0 ? g.r1 - 1 : g.r1, to = last + 1;
    for (int c = g.c0; c <= g.c1; c++) {
      ref_text(a, sizeof a, mk_range(g.r0, c, last, c), rel, 2);
      snprintf(f, sizeof f, "=%s(%s)", fn, a);
      if (!filled(s, to, c)) cell_set_input(s, to, c, f);
    }
    changed();
    return;
  }
  int r = g.r0, c = g.c0, r0 = r, c0 = c;
  while (NUMAT(r0 - 1, c)) r0--;
  if (r0 == r) while (NUMAT(r, c0 - 1)) c0--;
  snprintf(f, sizeof f, "=%s(", fn);
  edit_begin(f, 0);
  if (!E.on) return;
  if (r0 < r) {
    point_at(r0, c, r - 1, c);
    ed_insert(")");
  }
  else if (c0 < c) {
    point_at(r, c0, r, c - 1);
    ed_insert(")");
  }
  ensure_visible(r, c);
  P.on = 0;
}
static Range table_range(void) {
  Range g = sel();
  return one_cell(g) ? data_region(cur(), g.r0, g.c0) : used_part(g);
}
static int looks_like_header(Sheet *s, Range g) {
  int t = 0;
  if (g.r1 == g.r0) return 0;
  for (int c = g.c0; c <= g.c1; c++) {
    Cell *a = cell_get(s, g.r0, c), *b = cell_get(s, g.r0 + 1, c);
    if (!a || a->v.t != T_STR) return 0;
    if (b && b->v.t != T_STR) t = 1;
    if (cell_style(s, g.r0, c)->bold) t = 1;
  }
  return t;
}
static void do_sort(int desc) {
  Sheet *s = cur();
  int col = s->cur_c;
  Range g = s->has_filter && in_range(s->filter, s->cur_r, s->cur_c) ? s->filter : table_range();
  if (looks_like_header(s, g) || (s->has_filter && !memcmp(&g, &s->filter, sizeof g))) g.r0++;
  if (g.r1 <= g.r0) return;
  change(1);
  range_sort(s, g, CLAMP(col, g.c0, g.c1), desc);
  filter_apply(s);
  changed();
}
static void dedupe(void) {
  Sheet *s = cur();
  Range g = table_range();
  int n = 0;
  if (looks_like_header(s, g)) g.r0++;
  change(1);
  char **row = xcalloc((size_t)(g.r1 - g.r0 + 1), sizeof(char *));
  int w = g.r0;
  for (int r = g.r0; r <= g.r1; r++) {
    char *t = range_to_tsv(s, mk_range(r, g.c0, r, g.c1), '\t', 0);
    int dup = 0;
    for (int i = 0; i < w - g.r0 && !dup; i++) dup = !strcmp(row[i], t);
    if (dup) {
      free(t);
      n++;
      continue;
    }
    row[w - g.r0] = t;
    if (w != r) range_copy(s, mk_range(r, g.c0, r, g.c1), s, w, g.c0, PASTE_ALL, 0, 0);
    w++;
  }
  if (n) range_clear(s, mk_range(w, g.c0, g.r1, g.c1), CLR_ALL);
  for (int i = 0; i < w - g.r0; i++) free(row[i]);
  free(row);
  changed();
  toast(tr("%d rows removed"), n);
}
static Table *table_here(int *i) {
  Sheet *s = cur();
  Table *t = table_at(s, s->cur_r, s->cur_c);
  if (i) *i = t ? (int)(t - s->tables) : -1;
  return t;
}
static void as_table(uint32_t c) {
  Sheet *s = cur();
  Table *t = table_here(NULL);
  if (t) {
    int i = (int)(t - s->tables);
    change(1);
    s->tables[i].color = c;
    s->tables[i].style[0] = 0;
    changed();
    return;
  }
  Range g = table_range();
  int head = 1;
  if (g.r1 <= g.r0) {
    toast("%s", tr("Select cells with data first."));
    return;
  }
  for (int q = g.c0; q <= g.c1; q++) {
    Cell *x = cell_get(s, g.r0, q);
    if (!x || x->v.t != T_STR) head = 0;
  }
  for (int i = 0; i < s->ntable; i++) {
    Range q = s->tables[i].g;
    if (!(q.r1 < g.r0 || q.r0 > g.r1 || q.c1 < g.c0 || q.c0 > g.c1)) {
      toast("%s", tr("This would overlap another table."));
      return;
    }
  }
  change(1);
  if (!head) {
    insert_cells(BK, s, 1, g.r0, 1);  /* room for the titles */
    g.r1++;
  }
  if (table_add(s, g, NULL, NULL, c) && !s->has_filter) filter_set(s, g);
  changed();
  select_range(g);
}
static void table_totals(Sheet *s, int i) {
  static const uint8_t rel[4] = { 0 };
  (void)rel;
  Range g = s->tables[i].g;
  if (s->tables[i].totals) {
    range_clear(s, mk_range(g.r1, g.c0, g.r1, g.c1), CLR_CONTENT);
    s->tables[i].g.r1--;
    s->tables[i].totals = 0;
    dep_reset(BK);
    book_dirty_all(BK);
    return;
  }
  int busy = 0;
  for (int c = g.c0; c <= g.c1; c++) busy |= filled(s, g.r1 + 1, c);
  if (busy) insert_cells(BK, s, 1, g.r1 + 1, 1);
  s->tables[i].g.r1 = ++g.r1;
  s->tables[i].totals = 1;
  cell_set_val(s, g.r1, g.c0, v_str(tr("Sum")));
  for (int c = g.c0 + 1; c <= g.c1; c++) {
    Cell *x = cell_get(s, g.r1 - 1, c);
    char n[256], f[600], *o = f;
    if (!x || x->v.t != T_NUM || fmt_is_date(cell_style(s, g.r1 - 1, c)->fmt)) continue;
    table_col_name(s, &s->tables[i], c, n, sizeof n);
    o += snprintf(f, 120, "=SUBTOTAL(109,%s[", s->tables[i].name);
    for (const char *p = n; *p; p++) {
      if (strchr("[]#'", *p)) *o++ = '\'';
      *o++ = *p;
    }
    strcpy(o, "])");
    cell_set_style(s, g.r1, c, cell_style(s, g.r1 - 1, c));
    cell_set_input(s, g.r1, c, f);
  }
  dep_reset(BK);
  book_dirty_all(BK);
}
static void table_dialog(void) {
  Table *t = table_here(NULL);
  if (!t) return;
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div>", tr("Table"));
  dlg_input(&o, "Name", "d-a", t->name);
  buf_fmt(&o, "<div class=\"chips\"><div class=\"btn%s\" id=\"tb-t\" onclick=\"cmd\">%s</div><div class=\"btn%s\" id=\"tb-b\" onclick=\"cmd\">%s</div></div>", t->totals ? " on" : "", tr("Totals row"), t->banded ? " on" : "", tr("Banded rows"));
  dlg_buttons(&o, "Convert to range");
  dlg_open(DL_TABLE, &o, "d-a");
}
static void qref(const Sheet *s, Range g, char *o, size_t cap) {
  static const uint8_t ab[4] = { 1, 1, 1, 1 };
  char t[64];
  ref_text(t, sizeof t, g, ab, g.r0 == g.r1 && g.c0 == g.c1 ? 1 : 2);
  sheet_quote(s->name, o, cap - 1);
  size_t n = strlen(o);
  snprintf(o + n, cap - n, "!%s", t);
}
static int chart_series(Chart *c, Sheet *s, Range g) {              /* headers, categories and series from a block */
  int byrow = g.c1 - g.c0 > g.r1 - g.r0, head = 0, cat = 0;
#define AT2(i, j) (byrow ? cell_get(s, g.r0 + (i), g.c0 + (j)) : cell_get(s, g.r0 + (j), g.c0 + (i)))     /* i: series, j: along it */
  int ns = byrow ? g.r1 - g.r0 + 1 : g.c1 - g.c0 + 1, np = byrow ? g.c1 - g.c0 + 1 : g.r1 - g.r0 + 1;
  for (int i = 0; i < ns; i++) {
    Cell *x = AT2(i, 0);
    if (x && x->v.t == T_STR && np > 1) head = 1;
  }
  if (ns > 1) {
    Cell *x = AT2(0, head), *y = AT2(0, 0);
    const Style *st = x ? &BK->styles[x->st] : NULL;
    cat = (x && x->v.t == T_STR) || (st && fmt_is_date(st->fmt)) || (head && (!y || y->v.t == T_EMPTY)) || c->type == CH_SCATTER;
  }
  c->nser = 0;
  for (int i = cat; i < ns && c->nser < 24; i++) {
    Series *e = &c->ser[c->nser];
    memset(e, 0, sizeof *e);
#define BLOCK(i0, j0, j1) (byrow ? mk_range(g.r0 + (i0), g.c0 + (j0), g.r0 + (i0), g.c0 + (j1)) : mk_range(g.r0 + (j0), g.c0 + (i0), g.r0 + (j1), g.c0 + (i0)))
    int nums = 0;
    for (int j = head; j < np && !nums; j++) {
      Cell *x = AT2(i, j);
      nums = x && x->v.t == T_NUM;
    }
    if (!nums) continue;
    if (head) {
      e->name[0] = '=';
      qref(s, BLOCK(i, 0, 0), e->name + 1, 127);
    }
    if (cat) qref(s, BLOCK(0, head, np - 1), e->cat, 128);
    qref(s, BLOCK(i, head, np - 1), e->val, 128);
    c->nser++;
  }
  c->legend = c->nser > 1 || c->type == CH_PIE || c->type == CH_DOUGHNUT;
  return c->nser;
}
static void insert_chart(int type) {
  Sheet *s = cur();
  Range g = table_range();
  Chart c;
  memset(&c, 0, sizeof c);
  c.type = type;
  if (needs_full(g) || !chart_series(&c, s, g)) {
    toast("%s", tr("Select cells with data first."));
    return;
  }
  if (c.nser == 1 && c.ser[0].name[0] == '=') {
    Ref r;
    if (ser_cells(s, c.ser[0].name + 1, &r)) ref_label(&r, 0, c.title, sizeof c.title);
  }
  Box a = cells_box();
  c.w = 460;
  c.h = 280;
  c.x = colx(s, g.c1 + 1) + 20;
  c.y = fmax(rowy(s, g.r0), s->top + rowy(s, s->frozen_r)) + 8;
  double right = s->left + a.w / g_zoom;
  if (c.x + c.w > right) c.x = fmax(right - c.w - 20, s->left + 10);
  change(1);
  s = cur();
  s->charts = xrealloc(s->charts, sizeof(Chart) * (size_t)(s->nchart + 1));
  s->charts[s->nchart++] = c;
  changed();
  g_chart = s->nchart - 1;
}
static void chart_dialog(void) {
  Sheet *s = cur();
  if (g_chart < 0 || g_chart >= s->nchart) return;
  Chart *c = &s->charts[g_chart];
  Buf o = { 0 };
  char rg[300] = "";
  Ref a, b;
  if (c->nser && ser_cells(s, c->ser[0].val, &a) && ser_cells(s, c->ser[c->nser - 1].val, &b)) {
    Range g = norm(a.g.r0, a.g.c0, b.g.r1, b.g.c1);
    Ref k;
    if (ser_cells(s, c->ser[0].cat, &k) && k.s == a.s) {
      g.r0 = k.g.r0 < g.r0 ? k.g.r0 : g.r0;
      g.c0 = k.g.c0 < g.c0 ? k.g.c0 : g.c0;
    }
    if (c->ser[0].name[0] == '=' && ser_cells(s, c->ser[0].name + 1, &k) && k.s == a.s) {
      g.r0 = k.g.r0 < g.r0 ? k.g.r0 : g.r0;
      g.c0 = k.g.c0 < g.c0 ? k.g.c0 : g.c0;
    }
    qref(a.s, g, rg, sizeof rg);
  }
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"chips\">", tr("Chart"));
  for (int i = 0; i < CH_COUNT; i++) {
    char id[16];
    snprintf(id, sizeof id, "chart:%d", i);
    const Cmd *q = cmd_of(id);
    buf_fmt(&o, "<div class=\"btn%s\" id=\"ct-%d\" onclick=\"cmd\">%s</div>", i == c->type ? " on" : "", i, tr(q->label));
  }
  buf_fmt(&o, "<div class=\"btn%s\" id=\"ct-legend\" onclick=\"cmd\">%s</div></div>", c->legend ? " on" : "", tr("Legend"));
  dlg_input(&o, "Title", "d-a", c->title);
  dlg_input(&o, "Data range", "d-b", rg);
  dlg_buttons(&o, NULL);
  dlg_open(DL_CHART, &o, "d-a");
}
static void add_cond_rule(int type, const char *f1, const char *f2, uint32_t fill, uint32_t color, int scale) {
  Sheet *s = cur();
  Range g = sel();
  change(1);
  s->conds = xrealloc(s->conds, sizeof(CondRule) * (size_t)(s->ncond + 1));
  memmove(s->conds + 1, s->conds, sizeof(CondRule) * (size_t)s->ncond);
  s->ncond++;
  CondRule *k = &s->conds[0];
  memset(k, 0, sizeof *k);
  k->g = g;
  k->type = type;
  k->rank = 10;
  k->fill = fill;
  k->color = color;
  snprintf(k->f1, sizeof k->f1, "%s", f1);
  snprintf(k->f2, sizeof k->f2, "%s", f2);
  if (type == CR_SCALE) {
    k->nscale = scale ? 3 : 2;
    k->scale[0] = scale ? 0xF4A7A1 : 0xFFFFFF;
    k->scale[1] = scale ? 0xFCE9A9 : 0x7CC495;
    k->scale[2] = 0x8FCFA5;
  }
  changed();
}
static void freeze(int r, int c) {
  change(1);
  cur()->frozen_r = r > 200 ? 200 : r;
  cur()->frozen_c = c > 100 ? 100 : c;
  cur()->top = cur()->left = 0;
  changed();
}
static void go_to(const char *t) {
  Ref r;
  if (*t == '=') t++;
  if (resolve_ref(BK, cur(), t, &r)) {
    for (int i = 0; i < BK->nsheet; i++) if (BK->sheets[i] == r.s) BK->active = i;
    select_range(r.g);
    ensure_visible(r.g.r0, r.g.c0);
    return;
  }
  char f[300];
  qref(cur(), sel(), f, sizeof f);
  change(1);
  int ok = book_name_set(BK, t, f);
  changed();
  if (!ok) toast("%s", tr("This name cannot be used."));
}
static int find_next(const char *t, int replace_all, const char *with, int *count) {
  Sheet *s = cur();
  Range u = used_range(s);
  size_t n = strlen(t);
  if (!n || s->maxr < 0) return 0;
  long w = u.c1 + 1, total = (long)(u.r1 + 1) * w, at = replace_all ? -1 : (long)s->cur_r * w + (s->cur_c < w ? s->cur_c : w - 1);
  for (long k = 1; k <= total; k++) {
    long i = (at + k) % total;
    int r = (int)(i / w), c = (int)(i % w);
    Cell *x = cell_get(s, r, c);
    if (!x || (x->v.t == T_EMPTY && !cell_fml(x)) || x->flags & CF_SPILLED) continue;
    char *e = cell_edit_text(s, r, c), show_[512];
    cell_display(s, r, c, show_, sizeof show_, NULL);
    int hit = 0;
    for (char *p = e; *p && !hit; p++) hit = !strncasecmp(p, t, n);
    if (!replace_all) for (char *p = show_; *p && !hit; p++) hit = !strncasecmp(p, t, n);
    if (hit && !replace_all) {
      free(e);
      select_cell(r, c, 0);
      return 1;
    }
    if (hit) {
      Buf o = { 0 };
      buf_str(&o, "");
      for (char *p = e; *p;) if (!strncasecmp(p, t, n)) {
          buf_str(&o, with);
          p += n;
        }
        else buf_add(&o, p++, 1);
      cell_set_input(s, r, c, o.p);
      free(o.p);
      ++*count;
    }
    free(e);
  }
  return 0;
}
static void find_open(void) {
  Buf o = { 0 };
  if (!shown(D_FIND)) {
    buf_fmt(&o, "<div class=\"dl\">%s</div>", tr("Find and replace"));
    dlg_input(&o, NULL, "q-a", "");
    dlg_input(&o, NULL, "q-b", "");
    buf_fmt(&o, "<div class=\"dr\"><div class=\"btn\" id=\"q-close\" onclick=\"cmd\">%s</div><div class=\"btn\" id=\"q-all\" onclick=\"cmd\">%s</div><div class=\"btn\" id=\"q-one\" onclick=\"cmd\">%s</div><div class=\"btn pri\" id=\"q-next\" onclick=\"cmd\">%s</div></div>", tr("Close"), tr("Replace all"), tr("Replace"), tr("Find"));
    html(D_FIND, o.p);
    free(o.p);
    show(D_FIND, 1);
  }
  luna_focus_element(luna_get_element_by_id("q-a"));
}
static void find_cmd(const char *k) {
  char a[LUNA_UI_TEXT_CAP], b[LUNA_UI_TEXT_CAP];
  int n = 0;
  snprintf(a, sizeof a, "%s", dlg_val("q-a"));
  snprintf(b, sizeof b, "%s", dlg_val("q-b"));
  if (!strcmp(k, "close")) {
    show(D_FIND, 0);
    luna_focus_element(-1);
    return;
  }
  if ((!strcmp(k, "all") || !strcmp(k, "one")) && !allowed(-1)) return;
  if (!strcmp(k, "all")) {
    change(1);
    find_next(a, 1, b, &n);
    changed();
    toast(tr("%d replaced"), n);
    return;
  }
  if (!strcmp(k, "one")) {
    Sheet *s = cur();
    char *e = cell_edit_text(s, s->cur_r, s->cur_c);
    size_t m = strlen(a);
    for (char *p = e; m && *p; p++) if (!strncasecmp(p, a, m)) {
        Buf o = { 0 };
        buf_add(&o, e, (size_t)(p - e));
        buf_str(&o, b);
        buf_str(&o, p + m);
        change(0);
        cell_set_input(s, s->cur_r, s->cur_c, o.p);
        changed();
        free(o.p);
        break;
      }
    free(e);
  }
  if (!find_next(a, 0, NULL, NULL)) toast("%s", tr("Nothing found"));
}

/* ── the filter list ─────────────────────────────────────────────────── */
static char **g_fv;
static uint8_t *g_fon;
static int g_nfv, g_fcol;
static void filter_load(Sheet *s, int r0, int r1, int col, char **hide, int nhide) {
  char t[512];
  int cap = 0, total = 0;
  for (int i = 0; i < g_nfv; i++) free(g_fv[i]);
  g_nfv = 0;
  g_fcol = col;
  for (int r = r0; r <= r1 && r <= s->maxr; r++) {                /* all, then sorted and thinned out */
    if (total == cap) g_fv = xrealloc(g_fv, sizeof(char *) * (size_t)(cap = cap ? cap * 2 : 256));
    cell_display(s, r, col, t, sizeof t, NULL);
    g_fv[total++] = xstrdup(t);
  }
  if (total) qsort(g_fv, (size_t)total, sizeof(char *), cmp_s);
  for (int i = 0; i < total; i++) if ((g_nfv && !strcmp(g_fv[g_nfv - 1], g_fv[i])) || g_nfv == 1000) free(g_fv[i]);
    else g_fv[g_nfv++] = g_fv[i];
  g_fon = xrealloc(g_fon, (size_t)g_nfv + 1);
  for (int i = 0; i < g_nfv; i++) {
    g_fon[i] = 1;
    for (int k = 0; k < nhide; k++) if (!strcmp(hide[k], g_fv[i])) g_fon[i] = 0;
  }
}
static int g_fpivot;                     /* the list belongs to a field of a pivot table */
static void filter_dialog(int col) {
  Sheet *s = cur();
  FilterCol *f = filter_col(s, col, 0);
  g_fpivot = 0;
  filter_load(s, s->filter.r0 + 1, s->filter.r1, col, f ? f->hide : NULL, f ? f->n : 0);
}
static void filter_draw(void) {
  Buf o = { 0 };
  int all = 1;
  for (int i = 0; i < g_nfv; i++) all &= g_fon[i];
  if (g_fpivot) buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"list\"><div class=\"mi\" id=\"fv-all\" onclick=\"cmd\">", tr("Filter"));
  else buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"chips\"><div class=\"btn\" id=\"fs-az\" onclick=\"cmd\">%s</div><div class=\"btn\" id=\"fs-za\" onclick=\"cmd\">%s</div></div><div class=\"list\"><div class=\"mi\" id=\"fv-all\" onclick=\"cmd\">", tr("Filter"), tr("Sort A to Z"), tr("Sort Z to A"));
  icon(&o, all ? 0xf14a : 0xf0c8);
  buf_fmt(&o, "<span class=\"ml\">%s</span></div>", tr("Select all"));
  for (int i = 0; i < g_nfv; i++) {
    buf_fmt(&o, "<div class=\"mi\" id=\"fv-%d\" onclick=\"cmd\">", i);
    icon(&o, g_fon[i] ? 0xf14a : 0xf0c8);
    buf_str(&o, "<span class=\"ml\">");
    hesc(&o, *g_fv[i] ? g_fv[i] : tr("(blank)"));
    buf_str(&o, "</span></div>");
  }
  buf_str(&o, "</div>");
  dlg_buttons(&o, NULL);
  if (g_dlg == DL_FILTER) {                                      /* keep the scroll position */
    float top = 0;
    int l = luna_get_element_by_class("list");
    if (l >= 0) top = luna_element_at(l)->scroll_top;
    html(D_DLG, o.p);
    free(o.p);
    l = luna_get_element_by_class("list");
    if (l >= 0) luna_element_at(l)->scroll_top = top;
    luna_mark_layout_dirty();
  } else dlg_open(DL_FILTER, &o, NULL);
}
static void filter_ok(void) {
  Sheet *s = cur();
  change(1);
  FilterCol *f = filter_col(s, g_fcol, 1);
  for (int i = 0; i < f->n; i++) free(f->hide[i]);
  f->n = 0;
  for (int i = 0; i < g_nfv; i++) if (!g_fon[i]) {
      f->hide = xrealloc(f->hide, sizeof(char *) * (size_t)(f->n + 1));
      f->hide[f->n++] = xstrdup(g_fv[i]);
    }
  filter_apply(s);
  changed();
}

/* ── comments, links, data validation, page setup ────────────────────── */
static void chip(Buf *o, const char *id, int on, const char *label) {
  buf_fmt(o, "<div class=\"btn%s\" id=\"%s\" onclick=\"cmd\">%s</div>", on ? " on" : "", id, tr(label));
}
static void note_dialog(void) {
  Sheet *s = cur();
  const Note *n = note_at(s, s->cur_r, s->cur_c);
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div><textarea class=\"di ta\" id=\"d-a\">", tr("Comment"));
  hesc(&o, n ? n->text : "");
  buf_str(&o, "</textarea>");
  dlg_buttons(&o, n ? "Delete" : NULL);
  dlg_open(DL_NOTE, &o, "d-a");
}
static void link_dialog(void) {
  Sheet *s = cur();
  const Link *l = link_at(s, s->cur_r, s->cur_c);
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div>", tr("Link"));
  dlg_input(&o, "Web address, mail address or #Sheet1!A1", "d-a", l ? l->url : "");
  dlg_buttons(&o, l ? "Delete" : NULL);
  dlg_open(DL_LINK, &o, "d-a");
}
static const struct {
  const char *label;
  unsigned bits;
} g_prot[] = { { "Format cells", 1u << PR_CELLS }, { "Row and column size", 1u << PR_ROWS | 1u << PR_COLS }, { "Insert rows and columns", 1u << PR_INSROW | 1u << PR_INSCOL }, { "Delete rows and columns", 1u << PR_DELROW | 1u << PR_DELCOL }, { "Sort and filter", 1u << PR_SORT | 1u << PR_FILTER }, { "Charts, pictures, comments", 1u << PR_OBJECTS | 1u << PR_SCENARIOS } };
static unsigned g_deny;
static char g_prot_pw[2][128];
static void password_input(Buf *o, const char *label, const char *id, const char *v) {
  buf_fmt(o, "<div class=\"dl\">%s</div><input class=\"di\" type=\"password\" id=\"%s\" value=\"", tr(label), id);
  hesc(o, v);
  buf_str(o, "\">");
}
static void protect_draw(void) {
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"dl\">%s</div><div class=\"chips\">", tr("Protect sheet"), tr("Still allowed on the protected sheet"));
  for (int i = 0; i < COUNT(g_prot); i++) {
    char id[8];
    snprintf(id, sizeof id, "pt-%d", i);
    chip(&o, id, !(g_deny & g_prot[i].bits), g_prot[i].label);
  }
  buf_str(&o, "</div>");
  password_input(&o, "Password (may stay empty)", "d-a", g_prot_pw[0]);
  password_input(&o, "Password again", "d-b", g_prot_pw[1]);
  buf_fmt(&o, "<div class=\"dl\">%s</div>", tr("This guards against mistakes. It does not encrypt the file."));
  dlg_buttons(&o, NULL);
  dlg_open(DL_PROTECT, &o, "d-a");
}
static void protect_dialog(void) {
  Sheet *s = cur();
  if (!s->prot.on) {
    g_deny = PR_DEFAULT | 1u << PR_OBJECTS | 1u << PR_SCENARIOS;
    memset(g_prot_pw, 0, sizeof g_prot_pw);
    protect_draw();
    return;
  }
  if (!*s->prot.hash) {
    change(1);
    memset(&cur()->prot, 0, sizeof(Protect));
    changed();
    toast("%s", tr("The sheet is no longer protected"));
    return;
  }
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div>", tr("Unprotect sheet"));
  password_input(&o, "Password", "d-a", "");
  dlg_buttons(&o, NULL);
  dlg_open(DL_PROTECT, &o, "d-a");
}
static void protect_done(const char *a, const char *b) {
  Sheet *s = cur();
  if (s->prot.on) {
    int ok = sheet_password_ok(s, a);
    if (ok < 1) {
      toast("%s", tr(ok ? "This password was set by a program in a way bSheet cannot check." : "The password is wrong."));
      return;
    }
    dlg_close();
    change(1);
    memset(&cur()->prot, 0, sizeof(Protect));
    changed();
    toast("%s", tr("The sheet is no longer protected"));
    return;
  }
  if (strcmp(a, b)) {
    toast("%s", tr("The two passwords differ."));
    return;
  }
  char pw[LUNA_UI_TEXT_CAP];
  snprintf(pw, sizeof pw, "%s", a);
  dlg_close();
  change(1);
  sheet_protect(cur(), pw, g_deny);
  changed();
  toast("%s", tr("The sheet is protected"));
  memset(g_prot_pw, 0, sizeof g_prot_pw);
}
static struct {
  Valid v;
  char t[4][LUNA_UI_TEXT_CAP];
} VD;        /* t: value 1, value 2, error, hint */
static void valid_pull(void) {
  static const char *const id[] = { "d-a", "d-b", "d-c", "d-d" };
  for (int i = 0; i < 4; i++) if (luna_get_element_by_id(id[i]) >= 0) snprintf(VD.t[i], sizeof VD.t[i], "%s", dlg_val(id[i]));
}
static void valid_draw(void) {
  static const char *const ty[] = { "Any value", "Whole number", "Decimal", "List", "Date", "Time", "Text length", "Formula..." }, *const op[] = { "Between...", "Not between", "=", "\xE2\x89\xA0", "&gt;", "&lt;", "\xE2\x89\xA5", "\xE2\x89\xA4" }, *const lv[] = { "Stop", "Warning", "Information" };
  char id[16];
  Buf o = { 0 };
  int t = VD.v.type;
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"chips\">", tr("Data validation"));
  for (int i = 0; i < COUNT(ty); i++) {
    snprintf(id, sizeof id, "dt-%d", i);
    chip(&o, id, i == t, ty[i]);
  }
  buf_str(&o, "</div>");
  if (t == DV_LIST || t == DV_CUSTOM) dlg_input(&o, t == DV_LIST ? "Values separated by commas, or =range" : "Formulas", "d-a", VD.t[0]);
  else if (t != DV_ANY) {
    buf_str(&o, "<div class=\"chips\">");
    for (int i = 0; i < COUNT(op); i++) {
      snprintf(id, sizeof id, "dp-%d", i);
      chip(&o, id, i == VD.v.op, op[i]);
    }
    buf_str(&o, "</div><div class=\"two\">");
    dlg_input(&o, NULL, "d-a", VD.t[0]);
    if (VD.v.op <= DO_OUTSIDE) dlg_input(&o, NULL, "d-b", VD.t[1]);
    buf_str(&o, "</div>");
  }
  if (t != DV_ANY) {
    buf_fmt(&o, "<div class=\"dl\">%s</div><div class=\"chips\">", tr("When the value is not allowed"));
    for (int i = 0; i < 3; i++) {
      snprintf(id, sizeof id, "dv-%d", i);
      chip(&o, id, i == VD.v.level, lv[i]);
    }
    buf_str(&o, "</div>");
    dlg_input(&o, "Message", "d-c", VD.t[2]);
  }
  dlg_input(&o, "Hint shown at the cell", "d-d", VD.t[3]);
  dlg_buttons(&o, NULL);
  dlg_open(DL_VALID, &o, t == DV_ANY ? NULL : "d-a");
}
static void valid_shown(const char *f, int type, char *o, size_t cap) {
  char *e;
  double v = f ? strtod(f, &e) : 0;
  if (!f || !*f) *o = 0;
  else if (*f == '"' && type == DV_LIST) {
    snprintf(o, cap, "%s", f + 1);
    if (*o) o[strlen(o) - 1] = 0;
  }
  else if (!*e) fmt_value(type == DV_DATE ? "yyyy/m/d" : type == DV_TIME ? "h:mm" : "", v_num(v), o, cap, NULL);
  else snprintf(o, cap, "=%s", f);
}
static void valid_dialog(void) {
  Sheet *s = cur();
  const Valid *v = valid_at(s, s->cur_r, s->cur_c);
  memset(&VD, 0, sizeof VD);
  VD.v.type = DV_LIST;
  VD.v.blank = 1;
  if (v) {
    VD.v = *v;
    char *a = formula_shift(v->f1 ? v->f1 : "", s->cur_r - v->g.r0, s->cur_c - v->g.c0), *b = formula_shift(v->f2 ? v->f2 : "", s->cur_r - v->g.r0, s->cur_c - v->g.c0);
    valid_shown(a, v->type, VD.t[0], sizeof VD.t[0]);
    valid_shown(b, v->type, VD.t[1], sizeof VD.t[1]);
    free(a);
    free(b);
    snprintf(VD.t[2], sizeof VD.t[2], "%s", v->error ? v->error : "");
    snprintf(VD.t[3], sizeof VD.t[3], "%s", v->prompt ? v->prompt : "");
    if (VD.v.level > 2) VD.v.level = 2;
    VD.v.f1 = VD.v.f2 = VD.v.title = VD.v.error = VD.v.ptitle = VD.v.prompt = NULL;
  }
  valid_draw();
}
static int valid_take(void) {                                      /* 0: something is wrong, the dialog stays */
  char f[2][LUNA_UI_TEXT_CAP + 8] = { "", "" };
  valid_pull();
  Valid v = VD.v;
  int two = v.type != DV_ANY && v.type != DV_LIST && v.type != DV_CUSTOM && v.op <= DO_OUTSIDE;
  for (int i = 0; i < 1 + two && v.type != DV_ANY; i++) {
    const char *t = VD.t[i];
    Val x;
    char q[64];
    while (*t == ' ') t++;
    if (!*t) {
      toast("%s", tr("A value is missing."));
      return 0;
    }
    if (*t == '=' || v.type == DV_CUSTOM) snprintf(f[i], sizeof f[i], "%s", t + (*t == '='));
    else if (v.type == DV_LIST) {
      char *o = f[i];
      *o++ = '"';
      for (; *t; t++) if (*t != '"') *o++ = *t;
      *o++ = '"';
      *o = 0;
    }
    else if (parse_input(t, &x, q) && x.t == T_NUM) snprintf(f[i], sizeof f[i], "%.15g", x.u.n);
    else {
      toast("%s", tr("This is not a number or a date."));
      return 0;
    }
    if (f[i][0] != '"') {
      const char *e = formula_check(f[i]);
      if (e) {
        toast("%s%s", tr("The formula has an error: "), e);
        return 0;
      }
    }
  }
  v.f1 = f[0];
  v.f2 = f[1];
  v.title = "";
  v.error = VD.t[2];
  v.ptitle = "";
  v.prompt = VD.t[3];
  Range g = sel();
  dlg_close();
  change(1);
  valid_set(cur(), g, v.type == DV_ANY && !VD.t[3][0] ? NULL : &v);
  changed();
  return 1;
}
static PageSetup PS;
static char g_ps[2][32];                      /* scale, repeated rows */
static void page_pull(void) {
  if (luna_get_element_by_id("d-a") >= 0) snprintf(g_ps[0], 32, "%.31s", dlg_val("d-a"));
  if (luna_get_element_by_id("d-b") >= 0) snprintf(g_ps[1], 32, "%.31s", dlg_val("d-b"));
}
static void page_draw(void) {
  char id[16];
  Buf o = { 0 };
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"chips\">", tr("Page setup"));
  for (int i = 0; i < COUNT(g_paper); i++) {
    snprintf(id, sizeof id, "pp-%d", g_paper[i].id);
    chip(&o, id, g_paper[i].id == PS.paper, g_paper[i].name);
  }
  buf_str(&o, "</div><div class=\"chips\">");
  chip(&o, "pg-port", !PS.landscape, "Portrait");
  chip(&o, "pg-land", PS.landscape, "Landscape");
  chip(&o, "pg-grid", PS.grid, "Gridlines");
  chip(&o, "pg-heads", PS.heads, "Headings");
  chip(&o, "pg-center", PS.center, "Centre on page");
  buf_fmt(&o, "</div><div class=\"dl\">%s</div><div class=\"chips\">", tr("Margins"));
  chip(&o, "pg-m0", PS.margin[0] < 0.4, "Narrow");
  chip(&o, "pg-m1", PS.margin[0] >= 0.4 && PS.margin[0] < 0.9, "Normal");
  chip(&o, "pg-m2", PS.margin[0] >= 0.9, "Wide");
  buf_fmt(&o, "</div><div class=\"dl\">%s</div><div class=\"chips\">", tr("Size"));
  chip(&o, "pg-scale", !PS.fit, "Scale (%)");
  chip(&o, "pg-wide", PS.fit && !PS.fit_h, "Fit to page width");
  chip(&o, "pg-one", PS.fit && PS.fit_h, "Fit to one page");
  buf_str(&o, "</div>");
  if (!PS.fit) dlg_input(&o, NULL, "d-a", g_ps[0]);
  dlg_input(&o, "Rows repeated on every page, such as 1:2", "d-b", g_ps[1]);
  dlg_buttons(&o, NULL);
  dlg_open(DL_PAGE, &o, NULL);
}
static void page_dialog(void) {
  PS = cur()->page;
  snprintf(g_ps[0], 32, "%d", PS.scale > 0 ? PS.scale : 100);
  g_ps[1][0] = 0;
  if (PS.rep1 >= PS.rep0) snprintf(g_ps[1], 32, "%d:%d", PS.rep0 + 1, PS.rep1 + 1);
  page_draw();
}
static void page_click(const char *k) {
  static const double mg[3][2] = { { 0.25, 0.75 }, { 0.7, 0.75 }, { 1, 1 } };
  page_pull();
  if (!strcmp(k, "port")) PS.landscape = 0;
  else if (!strcmp(k, "land")) PS.landscape = 1;
  else if (!strcmp(k, "grid")) PS.grid = !PS.grid;
  else if (!strcmp(k, "heads")) PS.heads = !PS.heads;
  else if (!strcmp(k, "center")) PS.center = !PS.center;
  else if (*k == 'm') {
    const double *q = mg[CLAMP(k[1] - '0', 0, 2)];
    PS.margin[0] = PS.margin[1] = q[0];
    PS.margin[2] = PS.margin[3] = q[1];
  }
  else if (!strcmp(k, "scale")) PS.fit = 0;
  else {
    PS.fit = 1;
    PS.fit_w = 1;
    PS.fit_h = !strcmp(k, "one");
  }
  page_draw();
}
static int page_take(void) {
  Range g;
  page_pull();
  int z = atoi(g_ps[0]);
  if (!PS.fit && (z < 10 || z > 400)) {
    toast("%s", tr("The scale goes from 10 to 400 %."));
    return 0;
  }
  if (!PS.fit) PS.scale = z;
  PS.rep0 = 0;
  PS.rep1 = -1;
  if (*g_ps[1]) {
    char t[70];
    snprintf(t, sizeof t, strchr(g_ps[1], ':') ? "%s" : "%s:%s", g_ps[1], g_ps[1]);
    if (!parse_ref(t, &g) || g.c0 != 0 || g.c1 != MAX_COLS - 1) {
      toast("%s", tr("This reference is not valid."));
      return 0;
    }
    PS.rep0 = g.r0;
    PS.rep1 = g.r1;
  }
  dlg_close();
  change(1);
  cur()->page = PS;
  changed();
  return 1;
}
static void print_sheet(void) {
  char p[1100] = "/print.pdf";
  const char *e = NULL;
#ifdef _WIN32
  wchar_t w[1024], q[1060];
  if (GetTempPathW(1024, w)) {
    _snwprintf(q, 1060, L"%lsbSheet-%lu.pdf", w, (unsigned long)GetTickCount());
    WideCharToMultiByte(CP_UTF8, 0, q, -1, p, sizeof p, NULL, NULL);
  }
#elif !defined(__EMSCRIPTEN__)
  const char *d = getenv("TMPDIR");
#ifdef __ANDROID__
  d = luna_android_activity() ? luna_android_activity()->externalDataPath : NULL;
#endif
  snprintf(p, sizeof p, "%.1000s/bSheet-%ld.pdf", d && *d ? d : "/tmp", (long)time(NULL));
#endif
  int n = pdf_sheet(cur(), p, &e);
  if (!n) {
    dlg_message(DL_INFO, "Print", tr(e), NULL);
    return;
  }
  if (sys_open(p)) toast(tr("%d pages: print them from the window that opens."), n);
  else {
    char t[1300];
    snprintf(t, sizeof t, "%s\n%s", tr("The pages are in this PDF file:"), p);
    dlg_message(DL_INFO, "Print", t, NULL);
  }
}

/* ── pivot tables ────────────────────────────────────────────────────── */
static struct {
  int at, n, item, ord;                                          /* at: the report being changed, -1 = a new one */
  char src[300];
  uint8_t grand_r, grand_c, subtotal;
  struct {
    char name[128];
    int col, axis, fn, ord, nhide;
    char **hide;
  } f[64];   /* fn: 0 = no value, else PA_ + 1 */
} PV;
static const char *const g_pfn[] = { "Sum", "Count", "Average", "Max", "Min", "Product" };
static void pivot_free(void) {
  for (int i = 0; i < PV.n; i++) {
    for (int k = 0; k < PV.f[i].nhide; k++) free(PV.f[i].hide[k]);
    free(PV.f[i].hide);
  }
  memset(&PV, 0, sizeof PV);
  PV.at = PV.item = -1;
}
static int pivot_fields(void) {
  Ref r;
  if (!pivot_source(BK, cur(), PV.src, &r)) return 0;
  for (int c = r.g.c0; c <= r.g.c1 && PV.n < COUNT(PV.f); c++) {
    char t[128];
    cell_display(r.s, r.g.r0, c, t, sizeof t, NULL);
    if (!*t) continue;
    memset(&PV.f[PV.n], 0, sizeof PV.f[0]);
    PV.f[PV.n].col = c;
    strcpy(PV.f[PV.n++].name, t);
  }
  return PV.n > 0;
}
static void pivot_draw(void) {
  static const char *const ax[] = { "", "Rows", "Columns", "", "Filter" };
  static const int show_[] = { PW_ROW, PW_COL, PW_FILTER };
  char id[24];
  Buf o = { 0 };
  float top = 0;
  int l = g_dlg == DL_PIVOT ? luna_get_element_by_class("list") : -1;
  if (l >= 0) top = luna_element_at(l)->scroll_top;
  buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"dl\">%s: ", tr("Pivot table"), tr("Data range"));
  hesc(&o, PV.src);
  buf_str(&o, "</div><div class=\"list\">");
  for (int i = 0; i < PV.n; i++) {
    buf_str(&o, "<div class=\"pf\"><span class=\"pn\">");
    hesc(&o, PV.f[i].name);
    buf_str(&o, "</span>");
    if (PV.f[i].axis) {
      snprintf(id, sizeof id, "pv-i%d", i);
      buf_fmt(&o, "<div class=\"btn%s\" id=\"%s\" onclick=\"cmd\">\xE2\x80\xA6</div>", PV.f[i].nhide ? " on" : "", id);
    }
    for (int k = 0; k < 3; k++) {
      snprintf(id, sizeof id, "pv-a%d:%d", show_[k], i);
      chip(&o, id, PV.f[i].axis == show_[k], ax[show_[k]]);
    }
    snprintf(id, sizeof id, "pv-v%d", i);
    chip(&o, id, PV.f[i].fn > 0, PV.f[i].fn ? g_pfn[PV.f[i].fn - 1] : "Value");
    buf_str(&o, "</div>");
  }
  buf_str(&o, "</div><div class=\"chips\">");
  chip(&o, "pv-gr", PV.grand_r, "Totals of rows");
  chip(&o, "pv-gc", PV.grand_c, "Totals of columns");
  chip(&o, "pv-st", PV.subtotal, "Subtotals");
  buf_str(&o, "</div>");
  dlg_buttons(&o, NULL);
  dlg_open(DL_PIVOT, &o, NULL);
  l = luna_get_element_by_class("list");
  if (l >= 0 && top > 0) {
    luna_element_at(l)->scroll_top = top;
    luna_mark_layout_dirty();
  }
}
static void pivot_dialog(void) {
  Sheet *s = cur();
  int at = pivot_at(s, s->cur_r, s->cur_c);
  pivot_free();
  if (at >= 0) {
    const Pivot *p = &s->pivots[at];
    PV.at = at;
    PV.grand_r = p->grand_r;
    PV.grand_c = p->grand_c;
    PV.subtotal = p->subtotal;
    snprintf(PV.src, sizeof PV.src, "%s", p->src);
    if (!pivot_fields()) {
      toast("%s", tr("The source range of the report is not valid."));
      return;
    }
    for (int k = 0; k < PV_MAX; k++) if (p->f[k].where) for (int i = 0; i < PV.n; i++) if (!strcmp(PV.f[i].name, p->f[k].name)) {
            if (p->f[k].where == PW_VALUE) PV.f[i].fn = CLAMP(p->f[k].fn, 0, COUNT(g_pfn) - 1) + 1;
            else PV.f[i].axis = p->f[k].where;
            PV.f[i].ord = ++PV.ord;
            if (p->f[k].nhide) {
              PV.f[i].hide = xcalloc((size_t)p->f[k].nhide, sizeof(char *));
              for (int q = 0; q < p->f[k].nhide; q++) PV.f[i].hide[PV.f[i].nhide++] = xstrdup(p->f[k].hide[q]);
            }
            break;
          }
  } else {
    Table *t = table_here(NULL);
    Range g = table_range();
    if (!t && (g.r1 <= g.r0 || !filled(s, g.r0, g.c0))) {
      toast("%s", tr("Select cells with data first."));
      return;
    }
    if (t) snprintf(PV.src, sizeof PV.src, "%s", t->name);
    else qref(s, g, PV.src, sizeof PV.src);
    PV.grand_r = PV.grand_c = PV.subtotal = 1;
    if (!pivot_fields()) {
      toast("%s", tr("Select cells with data first."));
      return;
    }
  }
  pivot_draw();
}
static int pivot_take(void) {
  Sheet *s = cur();
  int nv = 0, n = 0, r = 0, c = 0;
  PField f[PV_MAX];
  memset(f, 0, sizeof f);
  for (int o = 1; o <= PV.ord; o++) for (int i = 0; i < PV.n; i++) if (PV.f[i].ord == o) for (int k = 0; k < 2; k++) {
          if (k ? !PV.f[i].fn : !PV.f[i].axis) continue;
          if (n == PV_MAX) {
            toast("%s", tr("Too many fields."));
            return 0;
          }
          pivot_field_set(&f[n], PV.f[i].name, k ? PW_VALUE : PV.f[i].axis, k ? PV.f[i].fn - 1 : 0);
          nv += k;
          if (!k && PV.f[i].nhide) {
            f[n].hide = xcalloc((size_t)PV.f[i].nhide, sizeof(char *));
            for (int q = 0; q < PV.f[i].nhide; q++) f[n].hide[f[n].nhide++] = str_ref(PV.f[i].hide[q]);
          }
          n++;
        }
  if (!nv) {
    for (int i = 0; i < n; i++) pivot_field_set(&f[i], NULL, 0, 0);
    toast("%s", tr("Choose a field for the values."));
    return 0;
  }
  change(1);
  if (PV.at >= 0) {
    r = s->pivots[PV.at].r;
    c = s->pivots[PV.at].c;
    pivot_remove(s, PV.at, 0);
  }
  else {
    char nm[40];
    for (int q = 1;; q++) {
      snprintf(nm, sizeof nm, "%s%d", tr("Pivot"), q);
      if (!book_sheet_named(BK, nm, strlen(nm))) break;
    }
    s = book_add_sheet(BK, nm, BK->active + 1);
    BK->active++;
  }
  int at = pivot_add(s, PV.src, r, c);
  Pivot *p = &s->pivots[at];
  p->grand_r = PV.grand_r;
  p->grand_c = PV.grand_c;
  p->subtotal = PV.subtotal;
  memcpy(p->f, f, sizeof f);
  const char *e = pivot_refresh(s, at);
  if (!e && PV.at < 0) for (int q = p->out.c0; q <= p->out.c1 && q < 60; q++) autofit_col(q);
  changed();
  if (e) {
    doc_drop(&D);
    g_rev++;
    if (BK->active >= BK->nsheet) BK->active = BK->nsheet - 1;
    mark();
    toast("%s", tr(e));
    return 0;
  }
  dlg_close();
  pivot_free();
  return 1;
}
static void pivot_refresh_all(void) {
  const char *e = NULL;
  int n = 0;
  book_recalc(BK);
  change(1);
  for (int i = 0; i < BK->nsheet; i++) for (int k = 0; k < BK->sheets[i]->npivot; k++, n++) {
      if (BK->sheets[i]->prot.on && BK->sheets[i]->prot.deny >> PR_PIVOT & 1) {
        e = PROTECTED;
        continue;
      }
      const char *q = pivot_refresh(BK->sheets[i], k);
      if (q) e = q;
    }
  changed();
  if (e) toast("%s", tr(e));
  else toast(tr("%d pivot tables refreshed"), n);
}
static void pivot_click(const char *k) {
  int i = atoi(k + 1);
  if (*k == 'g') {
    if (k[1] == 'r') PV.grand_r = !PV.grand_r;
    else PV.grand_c = !PV.grand_c;
  }
  else if (*k == 's') PV.subtotal = !PV.subtotal;
  else if (*k == 'a') {
    const char *q = strchr(k, ':');
    int f = q ? atoi(q + 1) : -1;
    if (f < 0 || f >= PV.n) return;
    PV.f[f].axis = PV.f[f].axis == i ? 0 : i;
    PV.f[f].ord = ++PV.ord;
  }
  else if (i < 0 || i >= PV.n) return;
  else if (*k == 'v') {
    PV.f[i].fn = (PV.f[i].fn + 1) % (COUNT(g_pfn) + 1);
    if (PV.f[i].fn == 1 || !PV.f[i].ord) PV.f[i].ord = ++PV.ord;
  }
  else if (*k == 'i') {
    Ref r;
    if (!pivot_source(BK, cur(), PV.src, &r)) return;
    PV.item = i;
    g_fpivot = 1;
    filter_load(r.s, r.g.r0 + 1, r.g.r1, PV.f[i].col, PV.f[i].hide, PV.f[i].nhide);
    filter_draw();
    return;
  }
  pivot_draw();
}

/* ── dialogs answered ────────────────────────────────────────────────── */
static const struct {
  uint32_t fill, color;
} g_looks[] = { { 0xFFC7CE, 0x9C0006 }, { 0xFFEB9C, 0x7F6000 }, { 0xC6EFCE, 0x006100 }, { 0xD8E5F7, 0x1F4E91 } };
static int g_look;
static void cond_dialog(int type) {
  static const char *const cap[] = { "Greater than...", "Less than...", "", "", "Equal to...", "", "Between...", "Text contains..." };
  Buf o = { 0 };
  g_dlg_arg = type;
  g_look = 0;
  buf_fmt(&o, "<div class=\"dt\">%s</div>", tr(type == CR_FORMULA ? "Formula..." : cap[type]));
  dlg_input(&o, type == CR_FORMULA ? "Formulas" : "Value", "d-a", type == CR_FORMULA ? "=" : "");
  if (type == CR_BETWEEN) dlg_input(&o, "and", "d-b", "");
  buf_fmt(&o, "<div class=\"dl\">%s</div><div class=\"chips\">", tr("Colour"));
  for (int i = 0; i < COUNT(g_looks); i++) buf_fmt(&o, "<div class=\"btn%s\" id=\"lk-%d\" onclick=\"cmd\" style=\"background:#%06X;color:#%06X\">Aa 123</div>", i ? "" : " on", i, g_looks[i].fill, g_looks[i].color);
  buf_str(&o, "</div>");
  dlg_buttons(&o, NULL);
  dlg_open(DL_COND, &o, "d-a");
}
static void cond_text(const char *t, char o[128]) {                /* typed value -> formula */
  Val v;
  char f[64], *p;
  if (*t == '=') {
    snprintf(o, 128, "%.127s", t + 1);
    return;
  }
  if (parse_input(t, &v, f) && v.t == T_NUM) {
    snprintf(o, 128, "%.15g", v.u.n);
    return;
  }
  p = o;
  *p++ = '"';
  for (; *t && p < o + 124; t++) {
    if (*t == '"') *p++ = '"';
    *p++ = *t;
  }
  *p++ = '"';
  *p = 0;
}
static void dlg_done(int mid) {
  char a[LUNA_UI_TEXT_CAP], b[LUNA_UI_TEXT_CAP], f1[128] = "", f2[128] = "";
  int k = g_dlg, arg = g_dlg_arg;
  Sheet *s = cur();
  snprintf(a, sizeof a, "%s", dlg_val("d-a"));
  snprintf(b, sizeof b, "%s", dlg_val("d-b"));
  if (k == DL_COND && k != DL_NONE) {
    if (arg == CR_CONTAINS) snprintf(f1, sizeof f1, "%.127s", a);
    else {
      cond_text(a, f1);
      if (arg == CR_BETWEEN) cond_text(b, f2);
    }
    const char *e = !*a ? "?" : arg == CR_CONTAINS ? NULL : formula_check(f1);
    if (!e && arg == CR_BETWEEN) e = !*b ? "?" : formula_check(f2);
    if (e) {
      toast("%s%s", tr("The formula has an error: "), e);
      return;
    }
  }
  if (k == DL_VALID) {
    valid_take();
    return;
  }
  if (k == DL_PROTECT) {
    protect_done(a, b);
    return;
  }
  if (k == DL_PAGE) {
    page_take();
    return;
  }
  if (k == DL_PIVOT) {
    pivot_take();
    return;
  }
  if (k == DL_FILTER && g_fpivot) {
    int i = PV.item;
    for (int q = 0; q < PV.f[i].nhide; q++) free(PV.f[i].hide[q]);
    PV.f[i].nhide = 0;
    for (int q = 0; q < g_nfv; q++) if (!g_fon[q]) {
        PV.f[i].hide = xrealloc(PV.f[i].hide, sizeof(char *) * (size_t)(PV.f[i].nhide + 1));
        PV.f[i].hide[PV.f[i].nhide++] = xstrdup(g_fv[q]);
      }
    g_fpivot = 0;
    pivot_draw();
    return;
  }
  if (k == DL_NOTE) {
    dlg_close();
    change(1);
    note_set(s, s->cur_r, s->cur_c, "", mid ? "" : a);
    changed();
    return;
  }
  if (k == DL_LINK) {
    char u[LUNA_UI_TEXT_CAP + 16];
    Range g = sel();
    const char *p = a;
    while (*p == ' ') p++;
    int plain = *p != '#' && !strstr(p, "://") && strncasecmp(p, "mailto:", 7);
    snprintf(u, sizeof u, "%s%s", !*p || !plain ? "" : strchr(p, '@') ? "mailto:" : "https://", p);
    dlg_close();
    if (needs_full(g)) g = mk_range(s->cur_r, s->cur_c, s->cur_r, s->cur_c);
    int had = link_at(s, s->cur_r, s->cur_c) != NULL, on = !mid && *p;
    change(1);
    if (had && one_cell(g)) g = link_at(s, s->cur_r, s->cur_c)->g;
    link_set(s, g, on ? u : NULL);
    if (on || had) {
      range_style(s, g, style_fn, &(SArg) {
        .what = S_UNDER, .v = on
      });
      range_style(s, g, style_fn, &(SArg) {
        .what = S_COLOR, .c = on ? 0x0563C1 : NO_COLOR
      });
      if (on && !filled(s, g.r0, g.c0)) cell_set_val(s, g.r0, g.c0, v_str(p));
    }
    changed();
    return;
  }
  if (k == DL_TABLE) {
    int i;
    Table *t = table_here(&i);
    dlg_close();
    if (!t) return;
    change(1);
    int ok = 1;
    if (mid) table_remove(s, i);
    else if (strcmp(t->name, a)) ok = table_rename(s, &s->tables[i], a);
    changed();
    if (!ok) toast("%s", tr("This name cannot be used."));
    return;
  }
  if (k == DL_CHART && g_chart >= 0 && g_chart < s->nchart) {
    Ref r;
    Chart c = s->charts[g_chart];
    char was[LUNA_UI_TEXT_CAP];
    snprintf(was, sizeof was, "%s", b);
    if (*b && (!resolve_ref(BK, s, *b == '=' ? b + 1 : b, &r) || needs_full(r.g) || !chart_series(&c, r.s, r.g))) {
      toast("%s", tr("This reference is not valid."));
      return;
    }
    c.legend = s->charts[g_chart].legend;
    snprintf(c.title, sizeof c.title, "%.127s", a);
    int keep = g_chart;
    change(1);
    s->charts[keep] = c;
    changed();
    g_chart = keep;
  }
  dlg_close();
  switch (k) {
  case DL_COND:
    add_cond_rule(arg, f1, f2, g_looks[g_look].fill, g_looks[g_look].color, 0);
    break;
  case DL_SAVE:
    if (mid) {
      D.saved = D.serial;
      after_save();
    }
    else {
      run("save");
      if (!modified()) after_save();
    }
    break;
  case DL_LOST:
    BK->lost[0] = 0;
    run("save");
    if (!modified()) after_save();
    break;
  case DL_DELSHEET:
    change(1);
    book_delete_sheet(BK, arg);
    if (BK->active >= BK->nsheet) BK->active = BK->nsheet - 1;
    while (cur()->hidden && BK->active > 0) BK->active--;
    while (cur()->hidden && BK->active + 1 < BK->nsheet) BK->active++;
    changed();
    break;
  case DL_FORMAT:
    restyle((SArg) {
      .what = S_FMT, .s = a
    });
    break;
  case DL_RENAME:
    change(1);
    {
      int ok = book_rename_sheet(BK, arg, a);
      changed();
      if (!ok) toast("%s", tr("This name cannot be used."));
    }
    break;
  case DL_NAME: {
    const char *f = *b == '=' ? b + 1 : b;
    if (*f && formula_check(f)) {
      toast("%s", tr("This reference is not valid."));
      break;
    }
    change(1);
    int ok = book_name_set(BK, a, *f ? f : NULL);
    changed();
    if (!ok) toast("%s", tr("This name cannot be used."));
    break;
  }
  case DL_COLW:
  case DL_ROWH: {
    double v = strtod(a, NULL);
    Range g = sel();
    if (v < 0 || v > 1000 || !*a) break;
    change(1);
    for (int i = k == DL_COLW ? g.c0 : g.r0, e = k == DL_COLW ? g.c1 : used_part(g).r1; i <= e; i++) if (k == DL_COLW) {
        ColInfo *q = col_info(s, i, 1);
        q->hidden = v == 0;
        if (v > 0) q->w = (int)v;
      }
      else {
        RowInfo *q = row_info(s, i, 1);
        q->hidden = v == 0;
        if (v > 0) q->h = (int)v, q->fixed = 1;
      }
    rows_changed(s);
    changed();
    break;
  }
  case DL_FILTER:
    filter_ok();
    break;
  case DL_KEEP:
    break;
  case DL_FILES:
    if (g_files_save && *a) {
      char p[1600];
      snprintf(p, sizeof p, "%s/%s", g_dir, a);
      if (save_to(p)) after_save();
    }
    break;
  default:
    break;
  }
}

/* ── the commands ────────────────────────────────────────────────────── */
static void set_zoom(float z) {
  g_zoom = CLAMP(roundf(z * 20) / 20, 0.4f, 3);
  mark();
}
static void fn_menu(const char *k) {
  static const char *const l[][2] = {
    { "math", "SUM ROUND ROUNDUP ROUNDDOWN INT ABS MOD POWER SQRT PRODUCT SUMPRODUCT CEILING FLOOR RAND RANDBETWEEN PI LN EXP" }, { "logic", "IF IFS IFERROR IFNA AND OR NOT XOR SWITCH CHOOSE LET LAMBDA" },
    { "text", "TEXT CONCAT TEXTJOIN LEFT RIGHT MID LEN TRIM UPPER LOWER PROPER SUBSTITUTE REPLACE FIND SEARCH TEXTSPLIT TEXTBEFORE TEXTAFTER VALUE" }, { "lookup", "XLOOKUP VLOOKUP HLOOKUP INDEX MATCH XMATCH OFFSET INDIRECT ROW COLUMN ROWS COLUMNS" },
    { "date", "TODAY NOW DATE TIME YEAR MONTH DAY WEEKDAY WEEKNUM EDATE EOMONTH DATEDIF NETWORKDAYS WORKDAY" }, { "stats", "AVERAGE COUNT COUNTA COUNTIF COUNTIFS SUMIF SUMIFS AVERAGEIF MAX MIN MEDIAN STDEV.S LARGE SMALL RANK.EQ PERCENTILE.INC CORREL" },
    { "money", "PMT IPMT PPMT FV PV NPER RATE NPV IRR XNPV XIRR SLN DDB EFFECT" }, { "array", "FILTER SORT SORTBY UNIQUE SEQUENCE TRANSPOSE VSTACK HSTACK TAKE DROP CHOOSECOLS MAP REDUCE SCAN BYROW MAKEARRAY" }
  };
  menu_begin();
  for (int i = 0; i < COUNT(l); i++) if (!strcmp(l[i][0], k)) for (const char *p = l[i][1]; *p;) {
        int n = (int)strcspn(p, " ");
        char c[64], f[48];
        snprintf(f, sizeof f, "%.*s", n, p);
        snprintf(c, sizeof c, "=%s(", f);
        mi(c, f, 0);
        p += n;
        while (*p == ' ') p++;
      }
  char id[32];
  snprintf(id, sizeof id, "c-fn:%s", k);
  menu_at(id);
}
static void sheet_menu(int i, float x, float y) {
  char c[40];
  menu_begin();
#define SM(k, l) snprintf(c, sizeof c, k ":%d", i); mi(c, tr(l), 0)
  SM("srename", "Rename...");
  SM("scopy", "Duplicate");
  SM("sleft", "Move left");
  SM("sright", "Move right");
  SM("shide", "Hide");
  SM("sdel", "Delete");
  for (int k = 0; k < BK->nsheet; k++) if (BK->sheets[k]->hidden) {
      char l[120];
      snprintf(l, sizeof l, "%s: %s", tr("Unhide"), BK->sheets[k]->name);
      snprintf(c, sizeof c, "sshow:%d", k);
      mi(c, l, 0);
    }
  mi("", tr("Tab colour"), 0);
  swatches("stab");
  menu_show(x, y);
}
static void cell_menu(float x, float y) {
  Range g = sel();
  int rows = g.c0 == 0 && g.c1 == MAX_COLS - 1, cols = g.r0 == 0 && g.r1 == MAX_ROWS - 1;
  menu_begin();
  mi("cut", tr("Cut"), 0xf0c4);
  mi("copy", tr("Copy"), 0xf0c5);
  mi("copymd", tr("Copy as Markdown"), 0);
  mi("paste", tr("Paste"), 0xf0ea);
  mi("pastev", tr("Paste values"), 0);
  mi("", "", 0);
  if (!cols) mi("insrow", tr("Insert rows above"), 0);
  if (!rows) mi("inscol", tr("Insert columns left"), 0);
  if (!cols) mi("delrow", tr("Delete rows"), 0);
  if (!rows) mi("delcol", tr("Delete columns"), 0);
  mi("clearc", tr("Clear contents"), 0xf12d);
  mi("", "", 0);
  if (rows) {
    mi("rowh", tr("Row height..."), 0);
    mi("fitrow", tr("Autofit rows"), 0);
    mi("hiderow", tr("Hide rows"), 0);
    mi("showrow", tr("Unhide rows"), 0);
  }
  else if (cols) {
    mi("colw", tr("Column width..."), 0);
    mi("fitcol", tr("Autofit columns"), 0);
    mi("hidecol", tr("Hide columns"), 0);
    mi("showcol", tr("Unhide columns"), 0);
  }
  else {
    mi("sortaz", tr("Sort A to Z"), 0xf15d);
    mi("sortza", tr("Sort Z to A"), 0xf881);
    mi("filter", tr("Filter"), 0xf0b0);
    mi("custom", tr("Number format"), 0);
    mi("dname", tr("Define name..."), 0xf02b);
    Sheet *s = cur();
    int r = s->cur_r, c = s->cur_c;
    mi("", "", 0);
    mi("note", tr(note_at(s, r, c) ? "Edit comment..." : "Add comment..."), 0xf075);
    if (note_at(s, r, c)) mi("notex", tr("Delete comment"), 0);
    if (link_at(s, r, c)) mi("linkgo", tr("Open link"), 0xf35d);
    mi("link", tr("Link..."), 0xf0c1);
    mi("valid", tr("Data validation..."), 0xf0ae);
    if (table_at(s, r, c)) mi("tabled", tr("Table..."), 0xf0ce);
    if (pivot_at(s, r, c) >= 0) {
      mi("pivot", tr("Change pivot table..."), 0xf1b3);
      mi("refresh", tr("Refresh all"), 0xf021);
      mi("pivotx", tr("Delete pivot table"), 0);
    }
  }
  menu_show(x, y);
}
static void go_sheet(int i) {
  if (i < 0 || i >= BK->nsheet || BK->sheets[i]->hidden) return;
  if (E.on && !can_point() && !P.on) {
    if (!edit_commit()) return;
  }
  BK->active = i;
  g_chart = -1;
  g_nmore = 0;
  if (E.on) P.on = 0;
  mark();
}
/* May this command run on a protected sheet? */
static int permitted(const char *c, Range g) {
  static const struct {
    int what;
    const char *cmds;
  } k[] = {     /* -2: when the selected cells may be edited, -1: never */
    { -2, " cut paste pastev pastef filldown fillright sum today drop clearc " }, { -1, " pastet merge table tabled valid dedupe cleara locked " },
    { PR_CELLS, " bold italic underline strike left center right top middle bottom indentp indentm wrap bigger smaller size color fill borders fmt format custom currency percent comma decinc decdec painter clearf cond uncond uncondall pasteo " },
    { PR_ROWS, " rowh fitrow hiderow showrow " }, { PR_COLS, " colw fitcol hidecol showcol " }, { PR_INSROW, " insrow " }, { PR_INSCOL, " inscol " }, { PR_DELROW, " delrow " }, { PR_DELCOL, " delcol " },
    { PR_FILTER, " filter clearfilter " }, { PR_LINK, " link " }, { PR_PIVOT, " pivot pivotx " }, { PR_OBJECTS, " chart chartd chartx picture note notex " }
  };
  char q[40];
  if (!cur()->prot.on) return 1;
  snprintf(q, sizeof q, " %.36s ", c);
  if (is(c, "sortaz") || is(c, "sortza")) return allowed(PR_SORT) && (!cells_locked(cur(), table_range()) || allowed(-1));
  for (int i = 0; i < COUNT(k); i++) if (strstr(k[i].cmds, q)) {
      if (k[i].what != -2) return allowed(k[i].what);
      if (cells_locked(cur(), g)) return allowed(-1);
      for (int j = 0; j < g_nmore; j++) if (cells_locked(cur(), g_more[j])) return allowed(-1);
    }
  return 1;
}
static void run(const char *cmd) {
  char c[256], *arg;
  snprintf(c, sizeof c, "%.255s", cmd);
  if (*c == '=') {
    if (E.on) ed_insert(c + 1);
    else edit_begin(c, 0);
    return;
  }
  arg = strchr(c, ':');
  if (arg) *arg++ = 0;
  else arg = c + strlen(c);
  if (is(c, "edok")) {
    edit_commit();
    return;
  }
  if (is(c, "edno")) {
    edit_cancel();
    return;
  }
  if (is(c, "fn")) {
    fn_menu(arg);
    return;
  }
  if (is(c, "fx") || is(c, "fx2")) {
    if (!E.on) edit_begin("=", 0);
    else if (E.t[0] != '=') return;
    fn_menu("math");
    if (is(c, "fx2")) {
      Box b = el_box(luna_get_element_by_id("c-fx2"));
      menu_show(b.x, b.y + b.h);
    }
    return;
  }
  if (is(c, "dark")) {
    g_dark = !g_dark;
    theme_apply();
    mark();
    return;
  }
  if (E.on && !edit_commit()) return;
  Sheet *s = cur();
  Range g = sel();
  const Style *st = cell_style(s, s->cur_r, s->cur_c);
  int i = atoi(arg);
  if (g_nmore) {
    static const char *const one[] = { "copy", "copymd", "cut", "insrow", "delrow", "inscol", "delcol", "merge", "filldown", "fillright", "sortaz", "sortza", "filter", "dedupe", "table", "chart", "cond", "pivot", "valid", "link", "painter", "paste", "pastev", "pastef", "pasteo", "pastet", "rowh", "colw" };
    for (int q = 0; q < COUNT(one); q++) if (is(c, one[q])) {
        toast("%s", tr("This works on one selection only."));
        return;
      }
  }
  if (is(c, "clearc") && s->prot.on) g = used_part(g);
  if (!permitted(c, g)) return;
  /* file */
  if (is(c, "file")) {
    menu_begin();
    mi("new", tr("New"), 0xf15b);
    mi("open", tr("Open..."), 0xf07c);
    mi("save", tr("Save"), 0xf0c7);
    mi("saveas", tr("Save as..."), 0);
    mi("csv", tr("Export sheet as CSV..."), 0);
    mi("md", tr("Export as Markdown..."), 0);
    mi("marp", tr("Export as Marp slides..."), 0xf1c4);
    mi("pdf", tr("Export PDF..."), 0xf1c1);
    mi("pagesetup", tr("Page setup..."), 0);
    mi("print", tr("Print..."), 0xf02f);
    mi("", "", 0);
    mi("sample:sales", tr("Sample: sales dashboard"), 0xf080);
    mi("sample:budget", tr("Sample: budget"), 0xf0ce);
    mi("", "", 0);
    mi("keys", tr("Keyboard shortcuts"), 0xf11c);
#if !MOBILE && !defined(__EMSCRIPTEN__)
    mi("quit", tr("Quit"), 0);
#endif
    menu_at("c-file");
  } else if (is(c, "new")) guarded("new!");
  else if (is(c, "new!")) doc_replace(book_new(1), "");
  else if (is(c, "open")) {
    if (*arg) open_file(cmd + 5);
    else guarded("open!");
  }
  else if (is(c, "open!")) ask_open(0);
  else if (is(c, "sample")) {
    char t[40];
    snprintf(t, sizeof t, "sample!:%.20s", arg);
    guarded(t);
  }
  else if (is(c, "sample!")) doc_replace(sample_book(arg), "");
  else if (is(c, "save")) {
    if (!*g_path) {
      if (ask_save(BK->vba ? ".xlsm" : ".xlsx")) after_save();
    }
    else if (*BK->lost && (has_ext(g_path, ".xlsx") || has_ext(g_path, ".xlsm"))) {
      char t[500];
      snprintf(t, sizeof t, "%s%s. %s", tr("This file has parts this app cannot keep: "), BK->lost, tr("They will be missing from the saved file."));
      dlg_message(DL_LOST, "Save", t, NULL);
    }
    else if ((has_ext(g_path, ".xlsm") && !BK->vba) || !(has_ext(g_path, ".xlsx") || has_ext(g_path, ".xlsm") || has_ext(g_path, ".csv") || has_ext(g_path, ".tsv"))) {
      if (ask_save(".xlsx")) after_save();
    }
    else save_to(g_path);
  } else if (is(c, "saveas")) ask_save(BK->vba ? ".xlsm" : ".xlsx");
  else if (is(c, "csv")) ask_save(".csv");
  else if (is(c, "md") || is(c, "marp")) {
    const char *x = is(c, "md") ? ".md" : ".marp.md";
    if (*arg) {
      snprintf(g_ext, sizeof g_ext, "%s", x);
      save_to(strchr(cmd, ':') + 1);
    }
    else ask_save(x);
  }
  else if (is(c, "quit")) guarded("quit!");
  else if (is(c, "quit!")) {
    g_quit_ok = 1;
    luna_platform_request_close();
  }
  else if (is(c, "keys")) {
    const char *m = MAC ? "⌘" : "Ctrl+";
    static const char *const k[][2] = { { "S / O / N", "Save / Open / New" }, { "Z / Y", "Undo / Redo" }, { "X / C / V", "Cut / Copy / Paste" }, { "B / I / U", "Bold / Italic / Underline" }, { "F", "Find and replace" }, { "D / R", "Fill down / right" }, { "1", "Number format" }, { "; ", "Today's date" }, { "Shift+L", "Filter" }, { "PageUp / PageDown", "Other sheet" } };
    Buf o = { 0 };
    buf_fmt(&o, "<div class=\"dt\">%s</div><div class=\"list\">", tr("Keyboard shortcuts"));
    for (int q = 0; q < COUNT(k); q++) buf_fmt(&o, "<div class=\"mi\"><span class=\"ml\">%s%s: %s</span></div>", m, k[q][0], tr(k[q][1]));
    buf_fmt(&o, "<div class=\"mi\"><span class=\"ml\">F2: %s</span></div><div class=\"mi\"><span class=\"ml\">F4: $A$1</span></div><div class=\"mi\"><span class=\"ml\">Alt+=: %s</span></div></div><div class=\"dl\">" APP " " VERSION "</div><div class=\"dr\"><div class=\"btn pri\" id=\"d-ok\" onclick=\"cmd\">OK</div></div>", tr("Edit"), tr("AutoSum"));
    dlg_open(DL_INFO, &o, NULL);
  }
  /* editing */
  else if (is(c, "undo") || is(c, "redo")) {
    if (is(c, "undo") ? doc_undo(&D) : doc_redo(&D)) {
      g_rev++;
      g_chart = -1;
      g_nmore = 0;
      K.kind = 0;
      mark();
    }
  }
  else if (is(c, "cut")) clip_copy(1);
  else if (is(c, "copy")) clip_copy(0);
  else if (is(c, "copymd")) clip_markdown();
  else if (is(c, "paste")) clip_paste(PASTE_ALL, 0);
  else if (is(c, "pastev")) clip_paste(PASTE_VALUES, 0);
  else if (is(c, "pastef")) clip_paste(PASTE_FORMULAS, 0);
  else if (is(c, "pasteo")) clip_paste(PASTE_FORMATS, 0);
  else if (is(c, "pastet")) clip_paste(PASTE_ALL, 1);
  else if (is(c, "pastesp")) {
    menu_begin();
    mi("pastev", tr("Paste values"), 0);
    mi("pastef", tr("Paste formulas"), 0);
    mi("pasteo", tr("Paste formats"), 0);
    mi("pastet", tr("Paste transposed"), 0);
    menu_at("c-pastesp");
  }
  else if (is(c, "painter")) {
    g = used_part(g);
    if (cells_in(g) > 100000) return;
    g_paint_r = g.r1 - g.r0 + 1;
    g_paint_c = g.c1 - g.c0 + 1;
    g_paint_st = xrealloc(g_paint_st, sizeof(uint16_t) * (size_t)(g_paint_r * g_paint_c));
    for (int q = 0; q < g_paint_r * g_paint_c; q++) g_paint_st[q] = (uint16_t)cell_style_id(s, g.r0 + q / g_paint_c, g.c0 + q % g_paint_c);
    g_painter = !g_painter;
    if (g_painter) toast("%s", tr("Pick the cells to format"));
    mark();
  }
  /* style */
  else if (is(c, "bold")) restyle((SArg) {
    .what = S_BOLD, .v = !st->bold
  });
  else if (is(c, "italic")) restyle((SArg) {
    .what = S_ITALIC, .v = !st->italic
  });
  else if (is(c, "underline")) restyle((SArg) {
    .what = S_UNDER, .v = !st->underline
  });
  else if (is(c, "strike")) restyle((SArg) {
    .what = S_STRIKE, .v = !st->strike
  });
  else if (is(c, "left")) restyle((SArg) {
    .what = S_HA, .v = st->halign == HA_LEFT ? 0 : HA_LEFT
  });
  else if (is(c, "center")) restyle((SArg) {
    .what = S_HA, .v = st->halign == HA_CENTER ? 0 : HA_CENTER
  });
  else if (is(c, "right")) restyle((SArg) {
    .what = S_HA, .v = st->halign == HA_RIGHT ? 0 : HA_RIGHT
  });
  else if (is(c, "top")) restyle((SArg) {
    .what = S_VA, .v = VA_TOP
  });
  else if (is(c, "middle")) restyle((SArg) {
    .what = S_VA, .v = VA_MIDDLE
  });
  else if (is(c, "bottom")) restyle((SArg) {
    .what = S_VA, .v = VA_BOTTOM
  });
  else if (is(c, "indentp")) restyle((SArg) {
    .what = S_INDENT, .v = 1
  });
  else if (is(c, "indentm")) restyle((SArg) {
    .what = S_INDENT, .v = -1
  });
  else if (is(c, "wrap")) resize_style((SArg) {
    .what = S_WRAP, .v = !st->wrap
  });
  else if (is(c, "bigger")) resize_style((SArg) {
    .what = S_GROW, .v = st->size >= 20 ? 4 : st->size >= 12 ? 2 : 1
  });
  else if (is(c, "smaller")) resize_style((SArg) {
    .what = S_GROW, .v = st->size > 20 ? -4 : st->size > 12 ? -2 : -1
  });
  else if (is(c, "size")) {
    static const int z[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72 };
    if (*arg) {
      resize_style((SArg) {
        .what = S_SIZE, .v = i
      });
      return;
    }
    menu_begin();
    for (int q = 0; q < COUNT(z); q++) {
      char a[16], l[8];
      snprintf(a, sizeof a, "size:%d", z[q]);
      snprintf(l, sizeof l, "%d", z[q]);
      mi(a, l, 0);
      g_menu[g_nmenu - 1].on = (int)st->size == z[q];
    }
    menu_at("c-size");
  } else if (is(c, "color") || is(c, "fill")) {
    int fl = is(c, "fill");
    if (*arg) {
      restyle((SArg) {
        .what = fl ? S_FILL : S_COLOR, .c = is(arg, "-") ? NO_COLOR : (uint32_t)strtoul(arg, NULL, 16)
      });
      return;
    }
    menu_begin();
    mi(fl ? "fill:-" : "color:-", tr(fl ? "No fill" : "Automatic"), 0);
    swatches(c);
    menu_at(fl ? "c-fill" : "c-color");
  } else if (is(c, "borders")) {
    if (*arg) {
      borders(arg);
      return;
    }
    menu_begin();
    mi("borders:all", tr("All borders"), 0);
    mi("borders:out", tr("Outside borders"), 0);
    mi("borders:thick", tr("Thick outside borders"), 0);
    mi("borders:bottom", tr("Bottom border"), 0);
    mi("borders:top", tr("Top border"), 0);
    mi("borders:double", tr("Double bottom border"), 0);
    mi("", "", 0);
    mi("borders:none", tr("No border"), 0);
    menu_at("c-borders");
  } else if (is(c, "merge")) {
    change(1);
    if (!range_unmerge(s, g) && !one_cell(g)) range_merge(s, g);
    changed();
  }
  else if (is(c, "format")) {
    const char *cu = lang_is_ja() ? "\"¥\"#,##0" : "\"$\"#,##0.00";
    const char *const f[][2] = { { "General", "" }, { "Number", "#,##0.00" }, { "Currency", cu }, { "Accounting", "#,##0;(#,##0);\"-\"" }, { "Short date", "yyyy/m/d" }, { "Long date", lang_is_ja() ? "yyyy\"年\"m\"月\"d\"日\"" : "mmmm d, yyyy" }, { "Time", "h:mm:ss" }, { "Percent", "0.00%" }, { "Fraction", "# ?/?" }, { "Scientific", "0.00E+00" }, { "Text", "@" } };
    menu_begin();
    for (int q = 0; q < COUNT(f); q++) {
      char a[96];
      snprintf(a, sizeof a, "fmt:%s", f[q][1]);
      mi(a, tr(f[q][0]), 0);
      g_menu[g_nmenu - 1].on = is(st->fmt, f[q][1]);
    }
    mi("", "", 0);
    mi("custom", tr("Custom..."), 0);
    menu_at("c-format");
  } else if (is(c, "fmt")) restyle((SArg) {
    .what = S_FMT, .s = arg
  });
  else if (is(c, "custom")) dlg_simple(DL_FORMAT, "Number format", NULL, st->fmt);
  else if (is(c, "currency")) restyle((SArg) {
    .what = S_FMT, .s = lang_is_ja() ? "\"¥\"#,##0" : "\"$\"#,##0.00"
  });
  else if (is(c, "percent")) restyle((SArg) {
    .what = S_FMT, .s = "0%"
  });
  else if (is(c, "comma")) restyle((SArg) {
    .what = S_FMT, .s = "#,##0"
  });
  else if (is(c, "decinc")) restyle((SArg) {
    .what = S_DEC, .v = 1
  });
  else if (is(c, "decdec")) restyle((SArg) {
    .what = S_DEC, .v = -1
  });
  else if (is(c, "cond")) {
    if (*arg) {
      if (i <= CR_CONTAINS || i == CR_FORMULA) cond_dialog(i);
      else add_cond_rule(i, "", "", i == CR_BAR ? 0x7CC495 : i >= CR_BAR ? NO_COLOR : i == CR_UNIQUE || i == CR_ABOVE || i == CR_TOP ? 0xC6EFCE : 0xFFC7CE, i >= CR_BAR ? NO_COLOR : i == CR_UNIQUE || i == CR_ABOVE || i == CR_TOP ? 0x006100 : 0x9C0006, strstr(arg, "r") != NULL);
      return;
    }
    menu_begin();
    mi("cond:0", tr("Greater than..."), 0);
    mi("cond:1", tr("Less than..."), 0);
    mi("cond:6", tr("Between..."), 0);
    mi("cond:4", tr("Equal to..."), 0);
    mi("cond:7", tr("Text contains..."), 0);
    mi("cond:8", tr("Duplicate values"), 0);
    mi("cond:9", tr("Unique values"), 0);
    mi("cond:10", tr("Top 10"), 0);
    mi("cond:11", tr("Bottom 10"), 0);
    mi("cond:12", tr("Above average"), 0);
    mi("cond:13", tr("Below average"), 0);
    mi("cond:14", tr("Formula..."), 0);
    mi("", "", 0);
    mi("cond:15", tr("Data bars"), 0xf828);
    mi("cond:16", tr("Colour scale: green"), 0xf53f);
    mi("cond:16r", tr("Colour scale: red to green"), 0xf53f);
    mi("cond:17", tr("Icons"), 0xf062);
    mi("", "", 0);
    mi("uncond", tr("Clear rules from selection"), 0);
    mi("uncondall", tr("Clear rules from sheet"), 0);
    menu_at("c-cond");
  } else if (is(c, "uncond") || is(c, "uncondall")) {
    change(1);
    int w = 0;
    for (int q = 0; q < s->ncond; q++) {
      Range h = s->conds[q].g;
      if (is(c, "uncond") && (h.r1 < g.r0 || h.r0 > g.r1 || h.c1 < g.c0 || h.c0 > g.c1)) s->conds[w++] = s->conds[q];
    }
    s->ncond = w;
    changed();
  }
  else if (is(c, "table")) {
    if (*arg) {
      as_table((uint32_t)strtoul(arg, NULL, 16));
      return;
    }
    menu_begin();
    mi("", tr("Format as table"), 0);
    for (int q = 0; q < 8; q++) {
      char a[24];
      snprintf(a, sizeof a, "table:%06X", g_pal[q]);
      mi(a, "", 0);
      g_menu[g_nmenu - 1].color = g_pal[q];
    }
    menu_at(g_tab == 1 ? "p-ins" : "c-table");
  }
  /* cells */
  else if (is(c, "insert")) {
    menu_begin();
    mi("insrow", tr("Insert rows above"), 0);
    mi("inscol", tr("Insert columns left"), 0);
    mi("newsheet", tr("Insert sheet"), 0);
    menu_at("c-insert");
  }
  else if (is(c, "delete")) {
    menu_begin();
    mi("delrow", tr("Delete rows"), 0);
    mi("delcol", tr("Delete columns"), 0);
    snprintf(c, sizeof c, "sdel:%d", BK->active);
    mi(c, tr("Delete sheet"), 0);
    menu_at("c-delete");
  }
  else if (is(c, "layout")) {
    menu_begin();
    mi("rowh", tr("Row height..."), 0);
    mi("colw", tr("Column width..."), 0);
    mi("fitrow", tr("Autofit rows"), 0);
    mi("fitcol", tr("Autofit columns"), 0);
    mi("", "", 0);
    mi("hiderow", tr("Hide rows"), 0);
    mi("showrow", tr("Unhide rows"), 0);
    mi("hidecol", tr("Hide columns"), 0);
    mi("showcol", tr("Unhide columns"), 0);
    mi("", "", 0);
    mi("locked", tr("Locked when protected"), 0xf023);
    g_menu[g_nmenu - 1].on = !st->unlocked;
    mi("protect", tr(s->prot.on ? "Unprotect sheet..." : "Protect sheet..."), 0);
    menu_at("c-layout");
  }
  else if (is(c, "insrow") || is(c, "delrow")) {
    if (g.r1 - g.r0 > 100000) return;
    change(1);
    if (is(c, "insrow")) insert_cells(BK, s, 1, g.r0, g.r1 - g.r0 + 1);
    else delete_cells(BK, s, 1, g.r0, g.r1 - g.r0 + 1);
    K.kind = 0;
    changed();
  }
  else if (is(c, "inscol") || is(c, "delcol")) {
    if (g.c1 - g.c0 > 10000) return;
    change(1);
    if (is(c, "inscol")) insert_cells(BK, s, 0, g.c0, g.c1 - g.c0 + 1);
    else delete_cells(BK, s, 0, g.c0, g.c1 - g.c0 + 1);
    K.kind = 0;
    changed();
  }
  else if (is(c, "rowh") || is(c, "colw")) {
    char t[16];
    int ro = is(c, "rowh");
    snprintf(t, sizeof t, "%d", ro ? row_height(s, g.r0) : col_width(s, g.c0));
    dlg_simple(ro ? DL_ROWH : DL_COLW, ro ? "Row height..." : "Column width...", NULL, t);
  }
  else if (is(c, "fitrow")) {
    change(1);
    fit_rows(g);
    changed();
  }
  else if (is(c, "fitcol")) {
    change(1);
    for (int q = g.c0; q <= g.c1 && q <= s->maxc; q++) autofit_col(q);
    changed();
  }
  else if (is(c, "hiderow") || is(c, "showrow")) {
    change(1);
    EACH_SEL(h) for (int q = h.r0, e = used_part(h).r1; q <= e; q++) row_info(s, q, 1)->hidden = is(c, "hiderow");
    rows_changed(s);
    changed();
  }
  else if (is(c, "hidecol") || is(c, "showcol")) {
    change(1);
    EACH_SEL(h) for (int q = h.c0; q <= h.c1; q++) col_info(s, q, 1)->hidden = is(c, "hidecol");
    changed();
  }
  else if (is(c, "clear")) {
    menu_begin();
    mi("clearc", tr("Clear contents"), 0);
    mi("clearf", tr("Clear formats"), 0);
    mi("cleara", tr("Clear all"), 0);
    menu_at("c-clear");
  }
  else if (is(c, "clearc") || is(c, "clearf") || is(c, "cleara")) {
    change(is(c, "cleara") || many_cells());
    EACH_SEL(q) range_clear(s, q, is(c, "clearc") ? CLR_CONTENT : is(c, "clearf") ? CLR_FORMAT : CLR_ALL);
    changed();
  }
  else if (is(c, "filldown") || is(c, "fillright")) {
    int down = is(c, "filldown");
    if (needs_full(g)) return;
    if (down ? g.r0 == g.r1 : g.c0 == g.c1) {
      if (down ? !g.r0 : !g.c0) return;
      if (down) g.r0--;
      else g.c0--;
    }
    change(0);
    for (int q = down ? g.r0 + 1 : g.c0 + 1; q <= (down ? g.r1 : g.c1); q++) range_copy(s, down ? mk_range(g.r0, g.c0, g.r0, g.c1) : mk_range(g.r0, g.c0, g.r1, g.c0), s, down ? q : g.r0, down ? g.c0 : q, PASTE_ALL, 0, 0);
    changed();
  } else if (is(c, "sum")) {
    if (*arg) auto_sum(arg);
    else auto_sum("SUM");
  }
  else if (is(c, "today")) {
    time_t t = time(NULL);
    struct tm *l = localtime(&t);
    char d[32];
    snprintf(d, sizeof d, "%d/%d/%d", l->tm_year + 1900, l->tm_mon + 1, l->tm_mday);
    change(0);
    cell_set_input(s, s->cur_r, s->cur_c, d);
    changed();
  }
  /* data */
  else if (is(c, "sort")) {
    menu_begin();
    mi("sortaz", tr("Sort A to Z"), 0xf15d);
    mi("sortza", tr("Sort Z to A"), 0xf881);
    mi("filter", tr("Filter"), 0xf0b0);
    mi("clearfilter", tr("Clear filter"), 0);
    menu_at("c-sort");
  }
  else if (is(c, "sortaz") || is(c, "sortza")) do_sort(is(c, "sortza"));
  else if (is(c, "filter")) {
    Range t = table_range();
    change(1);
    if (s->has_filter) {
      filter_clear(s);
      s->has_filter = 0;
      for (int q = 0; q < s->nrows; q++) s->rows[q].filtered = 0;
      rows_changed(s);
    }
    else filter_set(s, t);
    changed();
  }
  else if (is(c, "clearfilter")) {
    if (s->has_filter) {
      Range t = s->filter;
      change(1);
      filter_set(s, t);
      filter_apply(s);
      changed();
    }
  }
  else if (is(c, "dedupe")) dedupe();
  else if (is(c, "find")) find_open();
  else if (is(c, "recalc")) {
    book_dirty_all(BK);
    book_recalc(BK);
    g_rev++;
    mark();
  }
  else if (is(c, "names") || is(c, "names2")) {
    menu_begin();
    for (int q = 0; q < BK->nname && q < 60; q++) {
      char a[90];
      snprintf(a, sizeof a, "goto:%s", BK->names[q].name);
      mi(a, BK->names[q].name, 0xf02b);
    }
    for (int q = 0; q < BK->nsheet; q++) for (int k = 0; k < BK->sheets[q]->ntable; k++) {
        char a[90];
        snprintf(a, sizeof a, "goto:%s", BK->sheets[q]->tables[k].name);
        mi(a, BK->sheets[q]->tables[k].name, 0xf0ce);
      }
    mi("dname", tr("Define name..."), 0);
    menu_at(is(c, "names") ? "c-names" : "namebox");
  }
  else if (is(c, "goto")) go_to(arg);
  else if (is(c, "dname")) {
    Buf o = { 0 };
    char t[300];
    qref(s, g, t, sizeof t);
    buf_fmt(&o, "<div class=\"dt\">%s</div>", tr("Define name"));
    dlg_input(&o, "Name", "d-a", "");
    dlg_input(&o, "Refers to", "d-b", t);
    dlg_buttons(&o, NULL);
    dlg_open(DL_NAME, &o, "d-a");
  }
  /* objects, tables, validation, pages */
  else if (is(c, "picture")) {
    if (*arg) insert_picture(cmd + 8);
    else ask_open(1);
  }
  else if (is(c, "note")) note_dialog();
  else if (is(c, "notex")) {
    change(1);
    note_set(s, s->cur_r, s->cur_c, "", "");
    changed();
  }
  else if (is(c, "link")) link_dialog();
  else if (is(c, "linkgo")) {
    const Link *l = link_at(s, s->cur_r, s->cur_c);
    if (l) {
      char u[2100];
      snprintf(u, sizeof u, "%s", l->url);
      open_link(u);
    }
  }
  else if (is(c, "tabled")) table_dialog();
  else if (is(c, "valid")) valid_dialog();
  else if (is(c, "protect")) protect_dialog();
  else if (is(c, "locked")) restyle((SArg) {
    .what = S_LOCK, .v = !st->unlocked
  });
  else if (is(c, "drop")) {
    Box b;
    if (*arg) {
      const Valid *v = valid_at(s, s->cur_r, s->cur_c);
      char *l = v ? valid_list(s, v, s->cur_r, s->cur_c) : NULL, *p = l;
      for (int q = 0; p && q < i; q++) {
        p = strchr(p, '\n');
        if (p) p++;
      }
      if (p && *p) {
        p[strcspn(p, "\n")] = 0;
        change(0);
        cell_set_input(s, s->cur_r, s->cur_c, p);
        changed();
      }
      free(l);
    }
    else if (drop_box(&b)) {
      char *l = valid_list(s, valid_at(s, s->cur_r, s->cur_c), s->cur_r, s->cur_c), a[16];
      int q = 0;
      menu_begin();
      for (char *p = l; p && *p && q < COUNT(g_menu); q++) {
        size_t n = strcspn(p, "\n");
        char t[96];
        snprintf(t, sizeof t, "%.*s", (int)(n < 90 ? n : 90), p);
        snprintf(a, sizeof a, "drop:%d", q);
        mi(a, t, 0);
        p += n + (p[n] == '\n');
      }
      free(l);
      if (g_nmenu) menu_show(range_box(s, sel()).x, b.y + b.h + 2);
    }
  }
  else if (is(c, "pivot")) pivot_dialog();
  else if (is(c, "refresh")) pivot_refresh_all();
  else if (is(c, "pivotx")) {
    int q = pivot_at(s, s->cur_r, s->cur_c);
    if (q >= 0) {
      change(1);
      pivot_remove(s, q, 0);
      changed();
    }
  }
  else if (is(c, "pagesetup")) page_dialog();
  else if (is(c, "print")) print_sheet();
  else if (is(c, "pdf")) {
    if (*arg) save_to(cmd + 4);
    else ask_save(".pdf");
  }
  else if (is(c, "areaset")) {
    change(1);
    s->page.area = g;
    s->page.has_area = 1;
    changed();
    toast("%s", tr("Print area set"));
  }
  else if (is(c, "areaclear")) {
    change(1);
    s->page.has_area = 0;
    changed();
  }
  /* charts */
  else if (is(c, "chart")) insert_chart(i);
  else if (is(c, "chartd")) chart_dialog();
  else if (is(c, "chartx") && g_chart >= PIC) {
    int q = g_chart - PIC;
    if (q < s->npic) {
      change(1);
      blob_unref(s->pics[q].b);
      memmove(s->pics + q, s->pics + q + 1, sizeof(Pic) * (size_t)(s->npic - q - 1));
      s->npic--;
      g_chart = -1;
      changed();
    }
  }
  else if (is(c, "chartx")) {
    if (g_chart >= 0 && g_chart < s->nchart) {
      change(1);
      memmove(s->charts + g_chart, s->charts + g_chart + 1, sizeof(Chart) * (size_t)(s->nchart - g_chart - 1));
      s->nchart--;
      g_chart = -1;
      changed();
    }
  }
  /* view */
  else if (is(c, "freeze")) {
    menu_begin();
    mi("freeze1", tr("Freeze at selection"), 0);
    mi("freezer", tr("Freeze top row"), 0);
    mi("freezec", tr("Freeze first column"), 0);
    mi("freeze0", tr("Unfreeze"), 0);
    menu_at("c-freeze");
  }
  else if (is(c, "freeze1")) freeze(s->cur_r, s->cur_c);
  else if (is(c, "freezer")) freeze(1, 0);
  else if (is(c, "freezec")) freeze(0, 1);
  else if (is(c, "freeze0")) freeze(0, 0);
  else if (is(c, "gridlines")) {
    change(1);
    s->gridlines = !s->gridlines;
    changed();
  }
  else if (is(c, "zoomin") || is(c, "zoomin2")) set_zoom(g_zoom + 0.1f);
  else if (is(c, "zoomout") || is(c, "zoomout2")) set_zoom(g_zoom - 0.1f);
  else if (is(c, "zoom100")) set_zoom(1);
  /* sheets */
  else if (is(c, "newsheet")) {
    char n[32];
    for (int q = BK->nsheet + 1;; q++) {
      snprintf(n, sizeof n, "Sheet%d", q);
      if (!book_sheet_named(BK, n, strlen(n))) break;
    }
    change(1);
    book_add_sheet(BK, n, BK->active + 1);
    BK->active++;
    changed();
  }
  else if (i >= 0 && i < BK->nsheet && c[0] == 's') {
    int vis = 0;
    for (int q = 0; q < BK->nsheet; q++) vis += !BK->sheets[q]->hidden;
    if (is(c, "srename")) {
      g_dlg_arg = i;
      dlg_simple(DL_RENAME, "Rename sheet", NULL, BK->sheets[i]->name);
    }
    else if (is(c, "scopy")) {
      change(1);
      book_copy_sheet(BK, i);
      BK->active = i + 1;
      changed();
    }
    else if (is(c, "sleft") && i > 0) {
      change(1);
      book_move_sheet(BK, i, i - 1);
      BK->active = i - 1;
      changed();
    }
    else if (is(c, "sright") && i + 1 < BK->nsheet) {
      change(1);
      book_move_sheet(BK, i, i + 1);
      BK->active = i + 1;
      changed();
    }
    else if (is(c, "shide") || is(c, "sdel")) {
      if (vis < 2) toast("%s", tr("A workbook needs one visible sheet."));
      else if (is(c, "sdel")) {
        g_dlg_arg = i;
        dlg_message(DL_DELSHEET, "Delete this sheet?", BK->sheets[i]->name, NULL);
      }
      else {
        change(1);
        BK->sheets[i]->hidden = 1;
        for (int q = 0; q < BK->nsheet; q++) if (!BK->sheets[(i + q) % BK->nsheet]->hidden) {
            BK->active = (i + q) % BK->nsheet;
            break;
          }
        changed();
      }
    } else if (is(c, "sshow")) {
      change(1);
      BK->sheets[i]->hidden = 0;
      BK->active = i;
      changed();
    }
    else if (is(c, "stab")) {
      change(1);
      s->tab = (uint32_t)strtoul(arg, NULL, 16);
      changed();
    }
  } else if (is(c, "stab")) {
    change(1);
    s->tab = (uint32_t)strtoul(arg, NULL, 16);
    changed();
  }
}
static void clicked(const char *id) {                              /* the id of what was pressed */
  if (!strncmp(id, "c-", 2)) {
    int same = is(g_menu_from, id);
    menu_close();
    if (!same) run(id + 2);
    return;
  }
  if (!strncmp(id, "m-", 2)) {
    int i = atoi(id + 2);
    char c[96];
    if (i >= g_nmenu) return;
    strcpy(c, g_menu[i].cmd);
    menu_close();
    run(c);
    return;
  }
  if (!strncmp(id, "r-", 2)) {
    char q[32];
    menu_close();
    for (int i = 0; i < COUNT(g_tabs); i++) {
      int on = is(g_tabs[i][0], id + 2);
      if (on) g_tab = i;
      snprintf(q, sizeof q, "p-%s", g_tabs[i][0]);
      int p = luna_get_element_by_id(q);
      snprintf(q, sizeof q, "r-%s", g_tabs[i][0]);
      int t = luna_get_element_by_id(q);
      if (on) {
        luna_remove_class(p, "off");
        luna_add_class(t, "on");
      }
      else {
        luna_add_class(p, "off");
        luna_remove_class(t, "on");
      }
    }
    g_ui_dirty = 1;
    return;
  }
  if (is(id, "d-ok")) {
    if (g_dlg == DL_INFO) dlg_close();
    else dlg_done(0);
  }
  else if (is(id, "d-mid")) dlg_done(1);
  else if (is(id, "d-no")) {
    int k = g_dlg;
    *g_after = 0;
    dlg_close();
    if (k == DL_FILTER && g_fpivot) {
      g_fpivot = 0;
      pivot_draw();
    }
    else if (k == DL_KEEP) {
      doc_drop(&D);
      g_rev++;
      mark();
    }
  }
  else if (!strncmp(id, "lk-", 3)) {
    char q[8];
    g_look = atoi(id + 3);
    for (int i = 0; i < COUNT(g_looks); i++) {
      snprintf(q, sizeof q, "lk-%d", i);
      int e = luna_get_element_by_id(q);
      if (i == g_look) luna_add_class(e, "on");
      else luna_remove_class(e, "on");
    }
  }
  else if (!strncmp(id, "ct-", 3) && g_chart >= 0 && g_chart < cur()->nchart) {
    int k = g_chart;
    change(1);
    Chart *c = &cur()->charts[k];
    if (is(id + 3, "legend")) c->legend = !c->legend;
    else c->type = atoi(id + 3);
    changed();
    g_chart = k;
    chart_dialog();
  }
  else if (!strncmp(id, "fv-", 3)) {
    int i = atoi(id + 3);
    if (is(id + 3, "all")) {
      int all = 1;
      for (int k = 0; k < g_nfv; k++) all &= g_fon[k];
      memset(g_fon, !all, (size_t)g_nfv);
    }
    else if (i < g_nfv) g_fon[i] = !g_fon[i];
    filter_draw();
  }
  else if (!strncmp(id, "tb-", 3)) {
    int i;
    if (table_here(&i)) {
      Sheet *s = cur();
      change(1);
      if (id[3] == 't') table_totals(s, i);
      else s->tables[i].banded = !s->tables[i].banded;
      changed();
      table_dialog();
    }
  }
  else if (!strncmp(id, "dt-", 3) || !strncmp(id, "dp-", 3) || !strncmp(id, "dv-", 3)) {
    int i = atoi(id + 3);
    valid_pull();
    if (id[1] == 't') VD.v.type = (uint8_t)i;
    else if (id[1] == 'p') VD.v.op = (uint8_t)i;
    else VD.v.level = (uint8_t)i;
    valid_draw();
  }
  else if (!strncmp(id, "pp-", 3)) {
    page_pull();
    PS.paper = atoi(id + 3);
    page_draw();
  }
  else if (!strncmp(id, "pg-", 3)) page_click(id + 3);
  else if (!strncmp(id, "pt-", 3)) {
    unsigned q = g_prot[CLAMP(atoi(id + 3), 0, COUNT(g_prot) - 1)].bits;
    g_deny = g_deny & q ? g_deny & ~q : g_deny | q;
    snprintf(g_prot_pw[0], 128, "%.127s", dlg_val("d-a"));
    snprintf(g_prot_pw[1], 128, "%.127s", dlg_val("d-b"));
    protect_draw();
  }
  else if (!strncmp(id, "pv-", 3)) pivot_click(id + 3);
  else if (!strncmp(id, "fs-", 3)) {
    dlg_close();
    cur()->cur_c = cur()->anc_c = g_fcol;
    cur()->cur_r = cur()->anc_r = cur()->filter.r0 + 1;
    if (permitted("sortaz", sel())) do_sort(is(id + 3, "za"));
  }
  else if (!strncmp(id, "q-", 2)) find_cmd(id + 2);
  else if (!strncmp(id, "a-", 2)) {
    g_ac_sel = atoi(id + 2);
    if (g_ac_sel < g_ac_n) ac_accept();
  }
  else if (!strncmp(id, "t-", 2)) go_sheet(atoi(id + 2));
  else if (is(id, "zoomv")) set_zoom(1);
#if !MAC && !defined(_WIN32) && !defined(__EMSCRIPTEN__)
  else if (!strncmp(id, "f-", 2)) {
    int i = atoi(id + 2);
    if (is(id + 2, "up")) {
      char *q = strrchr(g_dir, '/');
      if (q && q != g_dir) *q = 0;
      else strcpy(g_dir, "/");
      char nm[LUNA_UI_TEXT_CAP];
      snprintf(nm, sizeof nm, "%s", dlg_val("d-a"));
      files_dialog(nm);
    }
    else if (i < g_nfiles) {
      char p[1400], nm[LUNA_UI_TEXT_CAP];
      snprintf(p, sizeof p, "%s/%s", is(g_dir, "/") ? "" : g_dir, g_files[i]);
      size_t n = strlen(p);
      if (p[n - 1] == '/') {
        p[n - 1] = 0;
        snprintf(nm, sizeof nm, "%s", dlg_val("d-a"));
        snprintf(g_dir, sizeof g_dir, "%.1000s", p);
        files_dialog(nm);
      }
      else if (g_files_save) luna_set_value(luna_get_element_by_id("d-a"), g_files[i]);
      else {
        dlg_close();
        if (g_files_pic) insert_picture(p);
        else open_file(p);
      }
    }
  }
#endif
}

/* ── mouse ───────────────────────────────────────────────────────────── */
static double g_mx, g_my, g_last_click;
static int g_last_r, g_last_c;
static int over_ui(double x, double y) {
  return g_dlg || (g_nmenu && inside(el_box(g_el[D_MENU]), x, y)) || (shown(D_FIND) && inside(el_box(g_el[D_FIND]), x, y)) || (shown(D_AC) && inside(el_box(g_el[D_AC]), x, y));
}
static int edge_at(double x, double y, int *col) {                 /* the header border under the pointer: 1 column, 2 row */
  Box a = cells_box();
  float t = MOBILE ? 10 : 4;
  if (y >= g_grid.y && y < a.y && x > a.x) {
    for (int i = g_nc - 1; i >= 0; i--) if (fabs(x - (g_cols[i].p + g_cols[i].s)) <= t) {
        *col = g_cols[i].i;
        return 1;
      }
  }
  else if (x >= g_grid.x && x < a.x && y > a.y) for (int i = g_nr - 1; i >= 0; i--) if (fabs(y - (g_rows[i].p + g_rows[i].s)) <= t) {
        *col = g_rows[i].i;
        return 2;
      }
  return 0;
}
static int chart_at(double x, double y) {
  Sheet *s = cur();
  for (int k = s->nchart + s->npic - 1; k >= 0; k--) {
    int i = k < s->nchart ? k : PIC + k - s->nchart;
    Box b = obj_box(s, obj_pos(s, i));
    if (inside(box(b.x - 3, b.y - 3, b.w + 9, b.h + 9), x, y)) return i;
  }
  return -1;
}
static void grid_press(int button, int mods, double x, double y) {
  Sheet *s = cur();
  Box a = cells_box(), tr_, th;
  int shift = mods & LUNA_MOD_SHIFT, r, c, k;
  memset(&M, 0, sizeof M);
  M.x = M.x0 = x;
  M.y = M.y0 = y;
  for (k = 0; k < 2 && button == 0; k++) {
    vbar(&tr_, &th, k);
    if (!inside(tr_, x, y)) continue;
    M.base = k ? s->top : s->left;
    if (inside(th, x, y)) {
      M.kind = k ? M_VBAR : M_HBAR;
      return;
    }
    double page = (k ? a.h : a.w) / g_zoom * 0.9 * ((k ? y < th.y : x < th.x) ? -1 : 1);
    if (k) s->top += page;
    else s->left += page;
    clamp_scroll(s);
    mark();
    return;
  }
  if (x > a.x + a.w || y > a.y + a.h) return;
  int point = can_point();
  if (E.on && !point && !(E.sid == s->id && inside(edit_box(), x, y))) {
    if (!edit_commit()) return;
  }
  if (E.on && !point) {
    Box b = edit_box();
    float px = 11 * 4 / 3.0f * g_zoom, lh = px * 1.36f;
    E.bar = 0;
    E.arrows = 1;
    E.cur = edit_hit(b.x + 3 * g_zoom, b.y + (strchr(E.t, '\n') ? 1 : (b.h - lh) / 2), lh, px, 1, x, y);
    if (!shift) E.anc = E.cur;
    P.on = 0;
    M.kind = M_EDIT;
    g_blink = g_now;
    mark();
    return;
  }
  int dbl = g_now - g_last_click < 0.4 && fabs(x - g_mx) < 5 && fabs(y - g_my) < 5;
  g_last_click = g_now;
  g_mx = x;
  g_my = y;
  hit_cell(x, y, &r, &c);
  if (y < a.y || x < a.x) {                                      /* headers */
    int e, kind = edge_at(x, y, &e);
    if (kind && !point && button == 0) {
      if (!allowed(kind == 1 ? PR_COLS : PR_ROWS)) return;
      if (dbl) {
        change(1);
        Range g = sel();
        if (kind == 1) {
          if (e >= g.c0 && e <= g.c1 && g.r1 == MAX_ROWS - 1 && !g.r0) {
            for (int q = g.c0; q <= g.c1 && q <= s->maxc; q++) autofit_col(q);
          }
          else autofit_col(e);
        }
        else autofit_row(e);
        changed();
        return;
      }
      M.kind = kind == 1 ? M_COLW : M_ROWH;
      M.i = e;
      M.base = kind == 1 ? col_width(s, e) : row_height(s, e);
      return;
    }
    int all = y < a.y && x < a.x, cols = y < a.y;
    if (point) {
      if (all) return;
      M.kind = M_POINT;
      M.r = cols ? -1 : r;
      M.c = cols ? c : -1;
      if (cols) point_at(0, c, MAX_ROWS - 1, c);
      else point_at(r, 0, r, MAX_COLS - 1);
      return;
    }
    Range g = sel();
    if (button == 1 && ((cols && g.r1 - g.r0 == MAX_ROWS - 1 && c >= g.c0 && c <= g.c1) || (!cols && g.c1 - g.c0 == MAX_COLS - 1 && r >= g.r0 && r <= g.r1))) {
      cell_menu((float)x, (float)y);
      return;
    }
    double t = s->top, l = s->left;
    int more = button == 0 && !all && !shift && g_chart < 0 && g_nmore < COUNT(g_more) && (MAC ? mods & LUNA_MOD_SUPER : mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) ? g_nmore + 1 : 0;
    if (more) g_more[more - 1] = sel();
    if (all) select_range(mk_range(0, 0, MAX_ROWS - 1, MAX_COLS - 1));
    else if (cols) {
      if (shift) {
        s->cur_r = 0;
        s->anc_r = MAX_ROWS - 1;
        s->anc_c = c;
        mark();
      }
      else select_range(mk_range(0, c, MAX_ROWS - 1, c));
      M.kind = M_COLS;
    }
    else {
      if (shift) {
        s->cur_c = 0;
        s->anc_c = MAX_COLS - 1;
        s->anc_r = r;
        mark();
      }
      else select_range(mk_range(r, 0, r, MAX_COLS - 1));
      M.kind = M_ROWS;
    }
    s->top = t;
    s->left = l;
    if (more) g_nmore = more;
    if (button == 1) {
      M.kind = M_NONE;
      cell_menu((float)x, (float)y);
    }
    return;
  }
  int add = button == 0 && (MAC ? mods & LUNA_MOD_SUPER : mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER));
  if (point) {
    M.kind = M_POINT;
    M.r = r;
    M.c = c;
    if (add && P.on) {
      P.on = 0;
      ed_insert(",");
    }
    if (shift && P.on) point_at(P.r, P.c, r, c);
    else {
      if (P.on && !shift) P.on = P.on;
      point_at(r, c, r, c);
    }
    return;
  }
  Box dd;
  if (button == 0 && drop_box(&dd) && inside(dd, x, y)) {
    post("c-drop");
    M.kind = M_BAR + 100;
    return;
  }
  int ch = chart_at(x, y);
  if (ch >= 0) {
    Box b = obj_box(s, obj_pos(s, ch));
    int size = g_chart == ch && x > b.x + b.w - 12 && y > b.y + b.h - 12;
    g_chart = ch;
    mark();
    if (button == 1) {
      menu_begin();
      if (ch >= PIC) mi("chartx", tr("Delete picture"), 0xf1f8);
      else {
        mi("chartd", tr("Chart..."), 0xf080);
        mi("chartx", tr("Delete chart"), 0xf1f8);
      }
      menu_show((float)x, (float)y);
      return;
    }
    if (dbl && ch < PIC) {
      post("c-chartd");
      return;
    }
    if (s->prot.on && s->prot.deny >> PR_OBJECTS & 1) return;
    M.kind = size ? M_CHART_SIZE : M_CHART;
    M.i = ch;
    memcpy(M.o, obj_pos(s, ch), sizeof M.o);
    return;
  }
  if (button == 0 && s->has_filter && r == s->filter.r0 && c >= s->filter.c0 && c <= s->filter.c1) {
    Box b = range_box(s, mk_range(r, c, r, c));
    if (x > b.x + b.w - 19) {
      select_cell(r, c, 0);
      if (allowed(PR_FILTER)) {
        filter_dialog(c);
        filter_draw();
      }
      return;
    }
  }
  Box h = fill_handle();
  float m = MOBILE ? 14 : 3;
  if (button == 0 && g_chart < 0 && !g_nmore && !add && inside(box(h.x - m, h.y - m, h.w + 2 * m, h.h + 2 * m), x, y) && !needs_full(sel())) {
    Range g = sel();
    if (dbl && g.c0 > 0) {                                     /* fill down along the column to the left */
      int e = g.r1;
      while (e + 1 < MAX_ROWS && filled(s, e + 1, g.c0 - 1)) e++;
      if (e > g.r1) {
        Range d = g;
        d.r1 = e;
        if (cells_locked(s, d) && !allowed(-1)) return;
        change(needs_full(d));
        range_fill(s, g, d);
        changed();
        select_range(d);
      }
      return;
    }
    M.kind = MOBILE ? M_SEL : M_FILL;
    M.g = g;
    return;
  }
  if (button == 1) {
    int in = 0;
    EACH_SEL(v) in |= in_range(v, r, c);
    if (!in) select_cell(r, c, 0);
    cell_menu((float)x, (float)y);
    return;
  }
  if (button != 0) return;
  if (dbl && r == g_last_r && c == g_last_c) {
    select_cell(r, c, 0);
    edit_begin(NULL, 1);
    return;
  }
  g_last_r = r;
  g_last_c = c;
  int more = add && g_chart < 0 && g_nmore < COUNT(g_more) ? g_nmore + 1 : 0;
  if (more) g_more[more - 1] = sel();
  select_cell(r, c, shift && !more);
  g_nmore = more ? more : shift ? g_nmore : 0;
  M.plain = !add && !shift;
  M.kind = M_SEL;
}
static void grid_drag(double x, double y) {
  Sheet *s = cur();
  int r, c;
  Box a = cells_box();
  M.x = x;
  M.y = y;
  if (fabs(x - M.x0) + fabs(y - M.y0) > 3) M.moved = 1;
  double qx = CLAMP(x, a.x, a.x + a.w - 2), qy = CLAMP(y, a.y, a.y + a.h - 2);
  hit_cell(qx, qy, &r, &c);
  switch (M.kind) {
  case M_SEL:
    if (r != s->anc_r || c != s->anc_c) {
      s->anc_r = r;
      s->anc_c = c;
      mark();
    }
    break;
  case M_COLS:
    if (c != s->anc_c) {
      s->anc_c = c;
      mark();
    }
    break;
  case M_ROWS:
    if (r != s->anc_r) {
      s->anc_r = r;
      mark();
    }
    break;
  case M_POINT:
    if (M.r < 0) point_at(0, M.c, MAX_ROWS - 1, c);
    else if (M.c < 0) point_at(M.r, 0, r, MAX_COLS - 1);
    else if (r != P.r2 || c != P.c2) point_at(M.r, M.c, r, c);
    break;
  case M_VBAR: {
    Box t, h;
    double b = M.base;
    vbar(&t, &h, 1);
    s->top = b + (y - M.y0) * M.base2;
    clamp_scroll(s);
    mark();
    break;
  }
  case M_HBAR: {
    Box t, h;
    double b = M.base;
    vbar(&t, &h, 0);
    s->left = b + (x - M.x0) * M.base2;
    clamp_scroll(s);
    mark();
    break;
  }
  case M_FILL: {
    Range g = sel(), d = g;
    int dr = r > g.r1 ? r - g.r1 : r < g.r0 ? g.r0 - r : 0, dc = c > g.c1 ? c - g.c1 : c < g.c0 ? g.c0 - c : 0;
    if (dr >= dc) {
      if (r > g.r1) d.r1 = r;
      else if (r < g.r0) d.r0 = r;
    }
    else {
      if (c > g.c1) d.c1 = c;
      else if (c < g.c0) d.c0 = c;
    }
    M.g = d;
    mark();
    break;
  }
  case M_COLW:
  case M_ROWH:
  case M_CHART:
  case M_CHART_SIZE: {
    if (!M.moved) break;
    if (!BK->jr) {
      change(1);
      s = cur();
    }
    double dx = (x - M.x0) / g_zoom, dy = (y - M.y0) / g_zoom;
    if (M.kind == M_COLW) {
      ColInfo *q = col_info(s, M.i, 1);
      q->w = (int)CLAMP(M.base + dx, 6, 1000);
      q->hidden = 0;
    }
    else if (M.kind == M_ROWH) {
      RowInfo *q = row_info(s, M.i, 1);
      q->h = (int)CLAMP(M.base + dy, 6, 400);
      q->fixed = 1;
      q->hidden = 0;
      rows_changed(s);
    }
    else if (obj_pos(s, M.i)) {
      double *q = obj_pos(s, M.i);
      if (M.kind == M_CHART) {
        q[0] = fmax(M.o[0] + dx, 0);
        q[1] = fmax(M.o[1] + dy, 0);
      }
      else if (M.i >= PIC) {
        double k = fmax(fmax(1 + dx / M.o[2], 1 + dy / M.o[3]), 8 / fmin(M.o[2], M.o[3]));
        if (g_mods & LUNA_MOD_SHIFT) {
          q[2] = fmax(M.o[2] + dx, 8);
          q[3] = fmax(M.o[3] + dy, 8);
        }
        else {
          q[2] = M.o[2] * k;
          q[3] = M.o[3] * k;
        }
      }
      else {
        q[2] = fmax(M.o[2] + dx, 160);
        q[3] = fmax(M.o[3] + dy, 120);
      }
    }
    mark();
    break;
  }
  case M_EDIT: {
    Box b = edit_box();
    float px = 11 * 4 / 3.0f * g_zoom, lh = px * 1.36f;
    E.cur = edit_hit(b.x + 3 * g_zoom, b.y + (strchr(E.t, '\n') ? 1 : (b.h - lh) / 2), lh, px, 1, x, y);
    mark();
    break;
  }
  case M_BAR:
    E.cur = edit_hit(g_bar.x + 6 - E.scroll, g_bar.y, 19, 13.5f, 0, x, y);
    mark();
    break;
  default:
    break;
  }
}
static void grid_release(void) {
  Sheet *s = cur();
  int k = M.kind, moved = M.moved;
  Range d = M.g;
  M.kind = M_NONE;
  if (k == M_COLW || k == M_ROWH) {
    Range g = sel();
    if (moved && BK->jr) {                                     /* all selected columns / rows get the same size */
      if (k == M_COLW && !g.r0 && g.r1 == MAX_ROWS - 1 && M.i >= g.c0 && M.i <= g.c1 && g.c1 - g.c0 < 1000) for (int i = g.c0; i <= g.c1; i++) {
          int w = s->cols[M.i].w;
          col_info(s, i, 1)->w = w;
        }
      if (k == M_ROWH && !g.c0 && g.c1 == MAX_COLS - 1 && M.i >= g.r0 && M.i <= g.r1 && g.r1 - g.r0 < 10000) for (int i = g.r0; i <= g.r1; i++) {
          int h = s->rows[M.i].h;
          row_info(s, i, 1)->h = h;
          s->rows[i].fixed = 1;
          rows_changed(s);
        }
    }
  }
  if (BK->jr) {
    int ch = g_chart;
    changed();
    g_chart = ch;
  }
  if (k == M_FILL && moved) {
    Range g = sel();
    if (memcmp(&g, &d, sizeof g) && (!cells_locked(s, d) || allowed(-1))) {
      change(needs_full(d));
      range_fill(s, g, d);
      changed();
      select_range(d);
    }
  }
  if (k == M_SEL && !moved && M.plain && !g_painter && !E.on && link_at(s, s->cur_r, s->cur_c)) post("c-linkgo");
  if (g_painter && (k == M_SEL || k == M_COLS || k == M_ROWS)) {
    Range g = sel();
    if (one_cell(g)) {
      g.r1 = g.r0 + g_paint_r - 1;
      g.c1 = g.c0 + g_paint_c - 1;
    }
    g_painter = 0;
    if (!allowed(PR_CELLS)) return;
    change(1);
    if (g_paint_r * g_paint_c == 1) {
      Style st = BK->styles[g_paint_st[0]];
      range_style(s, g, style_fn, &(SArg) {
        .what = S_COPY, .st = &st
      });
    }
    else {
      g = used_part(g);
      for (int r = g.r0; r <= g.r1 && r < MAX_ROWS; r++) for (int c = g.c0; c <= g.c1 && c < MAX_COLS; c++) {
          Style st = BK->styles[g_paint_st[(r - g.r0) % g_paint_r * g_paint_c + (c - g.c0) % g_paint_c]];
          cell_set_style(s, r, c, &st);
        }
    }
    changed();
  }
  mark();
}
static int on_button(int button, int action, int mods, double x, double y, void *ud) {
  (void)ud;
  g_event = luna_platform_time();
  g_mods = mods;
  if (action == LUNA_RELEASE) {
    if (M.kind == M_UI || M.kind == M_NONE) {
      M.kind = M_NONE;
      return 0;
    }
    grid_release();
    return 1;
  }
  show(D_TIP, 0);
  int ui = over_ui(x, y);
  if (g_nmenu && !ui) {
    int e = luna_element_at_point(x, y), own = 0;
    for (int i = e; i >= 0 && !own; i = luna_element_parent(i)) own = is(luna_element_at(i)->id, g_menu_from) && *g_menu_from;
    if (!own) menu_close();                                    /* the opener toggles it itself */
    if (inside(g_grid, x, y) && button == 0) {
      memset(&M, 0, sizeof M);
      M.kind = M_BAR + 100;
      return 1;
    }
  }
  if (ui) {
    M.kind = M_UI;
    return 0;
  }
  if (inside(g_grid, x, y)) {
    if (luna_focused_element() >= 0) luna_focus_element(-1);
    grid_press(button, mods, x, y);
    return 1;
  }
  if (inside(g_bar, x, y) && button == 0) {
    if (luna_focused_element() >= 0) luna_focus_element(-1);
    if (!E.on) edit_begin(NULL, 1);
    if (!E.on) return 1;
    E.bar = E.arrows = 1;
    P.on = 0;
    E.cur = edit_hit(g_bar.x + 6 - E.scroll, g_bar.y, 19, 13.5f, 0, x, y);
    if (!(mods & LUNA_MOD_SHIFT)) E.anc = E.cur;
    memset(&M, 0, sizeof M);
    M.kind = M_BAR;
    g_blink = g_now;
    mark();
    return 1;
  }
  /* sheet tabs: right click and double click */
  static int tab_last;
  static double tab_time;
  for (int i = luna_element_at_point(x, y); i >= 0; i = luna_element_parent(i)) {
    const char *id = luna_element_at(i)->id;
    if (strncmp(id, "t-", 2)) continue;
    int t = atoi(id + 2);
    if (button == 1) {
      if (edit_commit()) {
        go_sheet(t);
        sheet_menu(t, (float)x, (float)y);
      }
      memset(&M, 0, sizeof M);
      M.kind = M_BAR + 100;
      return 1;
    }
    if (tab_last == t && g_now - tab_time < 0.4) {
      char c[24];
      snprintf(c, sizeof c, "c-srename:%d", t);
      post(c);
    }
    tab_last = t;
    tab_time = g_now;
    break;
  }
  M.kind = M_UI;
  return 0;
}
static double g_hover_t;
static int g_hover_e = -1;
static int on_move(double x, double y, void *ud) {
  (void)ud;
  g_event = luna_platform_time();
  if (M.kind != M_NONE && M.kind != M_UI) {
    grid_drag(x, y);
    return 1;
  }
  g_mx = x;
  g_my = y;
  int cu = 0, e;
  if (inside(g_grid, x, y) && !over_ui(x, y)) {
    int k = edge_at(x, y, &e);
    cu = k == 1 ? 4 : k == 2 ? 5 : 0;
    if (!k) {
      Box h = fill_handle();
      if (inside(box(h.x - 3, h.y - 3, h.w + 6, h.h + 6), x, y) && g_chart < 0 && !E.on) cu = 3;
    }
  }
  {
    int r = -1, c = -1;
    if (inside(cells_box(), x, y) && !over_ui(x, y)) {
      hit_cell(x, y, &r, &c);
      if (!cu && !E.on && link_at(cur(), r, c)) cu = 1;
    }
    if (r != H.r || c != H.c) {
      H.r = r;
      H.c = c;
      H.t = g_now;
    }
  }
  LunaElement *g = luna_element_at(g_el[D_GRID]);
  if (g) {
    g->cursor_type = cu;
    g->cursor_pointer = 0;
  }
  int h = luna_element_at_point(x, y);
  while (h >= 0 && strncmp(luna_element_at(h)->id, "c-", 2)) h = luna_element_parent(h);
  if (h != g_hover_e) {
    g_hover_e = h;
    g_hover_t = g_now;
    show(D_TIP, 0);
  }
  return 0;
}
static int on_scroll(double dx, double dy, void *ud) {
  (void)ud;
  g_event = luna_platform_time();
  if (g_nmenu || g_dlg || !inside(g_grid, g_mx, g_my) || over_ui(g_mx, g_my)) return 0;
  if (g_mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER)) {
    static double acc;
    acc += dy;
    if (fabs(acc) >= 1) {
      set_zoom(g_zoom + (acc > 0 ? 0.1f : -0.1f));
      acc = 0;
    }
    return 1;
  }
  Sheet *s = cur();
  if (g_mods & LUNA_MOD_SHIFT && !dx) {
    dx = dy;
    dy = 0;
  }
  double k = MAC ? 10 : 60;                                      /* trackpads report points / 10 */
  s->left -= dx * k / g_zoom;
  s->top -= dy * k / g_zoom;
  clamp_scroll(s);
  mark();
  return 1;
}
/* Fingers: drag scrolls, tap selects, two taps edit, a long press opens the
 * menu, the round handle extends the selection, two fingers zoom. */
static struct {
  int64_t id;
  int n, on, drag, fired;
  double x, y, x0, y0, t, d;
  float z;
  int64_t id2;
  double x2, y2;
} T;
static int on_touch(const LunaTouchEvent *e, void *ud) {
  (void)ud;
  g_event = luna_platform_time();
  g_touched = 1;
  int down = e->phase == LUNA_TOUCH_DOWN, up = e->phase == LUNA_TOUCH_UP || e->phase == LUNA_TOUCH_CANCEL;
  Sheet *s = cur();
  if (down && !T.on) {
    int bar = !inside(g_grid, e->x, e->y) || over_ui(e->x, e->y) || g_nmenu;
    if (bar && !on_button(0, LUNA_PRESS, 0, e->x, e->y, NULL)) return 0;
    memset(&T, 0, sizeof T);
    T.on = 1;
    T.id = e->id;
    if (bar) {                                                    /* the formula bar, or a tap that closes a menu */
      T.drag = 3;
      return 1;
    }
    T.x = T.x0 = e->x;
    T.y = T.y0 = e->y;
    T.t = g_now;
    Box h = fill_handle(), a = cells_box();
    int q;
    if (inside(box(h.x - 14, h.y - 14, 35, 35), e->x, e->y) || edge_at(e->x, e->y, &q) || e->x > a.x + a.w || e->y > a.y + a.h || (g_chart >= 0 && chart_at(e->x, e->y) == g_chart)) {
      T.drag = 2;
      grid_press(0, 0, e->x, e->y);
    }
    return 1;
  }
  if (!T.on) {
    if (up && M.kind == M_UI) M.kind = M_NONE;
    return 0;
  }
  if (T.drag == 3) {
    if (e->id != T.id) return 1;
    if (up) {
      on_button(0, LUNA_RELEASE, 0, e->x, e->y, NULL);
      T.on = 0;
    }
    else on_move(e->x, e->y, NULL);
    return 1;
  }
  if (down) {
    T.id2 = e->id;
    T.x2 = e->x;
    T.y2 = e->y;
    T.n = 2;
    T.z = g_zoom;
    T.d = hypot(T.x - T.x2, T.y - T.y2);
    T.fired = 1;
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
      if (e->id == T.id) T.on = 0;
      T.n = 1;
      return 1;
    }
    double d = hypot(T.x - T.x2, T.y - T.y2);
    if (T.d > 20) set_zoom(T.z * (float)(d / T.d));
    return 1;
  }
  if (e->id != T.id) return 1;
  if (T.drag == 2) {
    if (up) {
      grid_release();
      T.on = 0;
    }
    else grid_drag(e->x, e->y);
    return 1;
  }
  if (up) {
    T.on = 0;
    if (!T.drag && !T.fired && e->phase == LUNA_TOUCH_UP) {
      if (luna_focused_element() >= 0) luna_focus_element(-1);
      grid_press(0, 0, e->x, e->y);
      if (M.kind != M_NONE) grid_release();
    }
    return 1;
  }
  if (!T.drag && hypot(e->x - T.x0, e->y - T.y0) > 9) T.drag = 1;
  if (T.drag) {
    s->left -= (e->x - T.x) / g_zoom;
    s->top -= (e->y - T.y) / g_zoom;
    clamp_scroll(s);
    mark();
  }
  T.x = e->x;
  T.y = e->y;
  return 1;
}

/* ── keyboard ────────────────────────────────────────────────────────── */
static void cycle_abs(void) {                                      /* F4: A1 -> $A$1 -> A$1 -> $A1 */
  edit_refs();
  for (int i = 0; i < g_neref; i++) if (E.cur >= g_eref[i].at && E.cur <= g_eref[i].end) {
      Tok t;
      char o[80];
      for (int at = 0; (at = lex(E.t + 1, at, &t)), t.k != TK_END && t.k != TK_BAD;) if (t.pos + 1 == g_eref[i].at) break;
      if (t.k != TK_REF) return;
      int r = t.abs[0], c = t.abs[1], nr = c && r ? 1 : r ? 0 : c ? 0 : 1, nc = c && r ? 0 : r ? 1 : c ? 0 : 1;
      uint8_t ab[4] = { (uint8_t)nr, (uint8_t)nc, (uint8_t)nr, (uint8_t)nc };
      ref_text(o, sizeof o, t.g, ab, t.kind);
      int from = g_eref[i].at + t.sheet_len, to = g_eref[i].end - (t.hash ? 1 : 0);
      P.on = 0;
      ed_delete(from, to);
      ed_insert(o);
      return;
    }
}
static int edit_key(int key, int mods) {
  int shift = mods & LUNA_MOD_SHIFT, cmd = mods & LUNA_MOD_ALT ? 0 : mods & (MAC ? LUNA_MOD_SUPER : LUNA_MOD_CONTROL | LUNA_MOD_SUPER), alt = mods & LUNA_MOD_ALT;
  int a = E.cur < E.anc ? E.cur : E.anc, b = E.cur > E.anc ? E.cur : E.anc, to = -1;
  if (g_ac_n && !cmd && !shift) {
    if (key == LUNA_KEY_DOWN || key == LUNA_KEY_UP) {
      g_ac_sel = (g_ac_sel + (key == LUNA_KEY_DOWN ? 1 : g_ac_n - 1)) % g_ac_n;
      g_ui_dirty = 1;
      return 1;
    }
    if (key == LUNA_KEY_TAB) {
      ac_accept();
      return 1;
    }
  }
  if (key == LUNA_KEY_ESCAPE) {
    edit_cancel();
    return 1;
  }
  if ((key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) && (alt || (mods & LUNA_MOD_CONTROL))) {
    ed_insert("\n");
    return 1;
  }
  if (key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER) {
    if (edit_commit()) move_sel(shift ? -1 : 1, 0, 0, 0);
    return 1;
  }
  if (key == LUNA_KEY_TAB) {
    if (edit_commit()) move_sel(0, shift ? -1 : 1, 0, 0);
    return 1;
  }
  if (key == LUNA_KEY_F2) {
    E.arrows = !E.arrows;
    P.on = 0;
    g_ui_dirty = 1;
    return 1;
  }
  if (key == LUNA_KEY_F4) {
    cycle_abs();
    return 1;
  }
  if (cmd) {
    if (key == LUNA_KEY_A) {
      E.anc = 0;
      E.cur = E.n;
      mark();
      return 1;
    }
    if (key == LUNA_KEY_C || key == LUNA_KEY_X) {
      if (b > a) {
        char *t = xstrndup(E.t + a, (size_t)(b - a));
        luna_clipboard_set(t);
        free(t);
        if (key == LUNA_KEY_X) {
          ed_delete(a, b);
          ed_changed();
        }
      }
      return 1;
    }
    if (key == LUNA_KEY_V) {
      char *t = luna_clipboard_get();
      if (t) {
        size_t n = strlen(t);
        while (n && (t[n - 1] == '\n' || t[n - 1] == '\r')) t[--n] = 0;
        P.on = 0;
        ed_insert(t);
        free(t);
      }
      return 1;
    }
  }
  if (key == LUNA_KEY_BACKSPACE || key == LUNA_KEY_DELETE) {
    P.on = 0;
    if (a == b) {
      if (key == LUNA_KEY_BACKSPACE) a = ed_prev(a);
      else b = ed_next(b);
    }
    if (b > a) ed_delete(a, b);
    ed_changed();
    return 1;
  }
  int dr = (key == LUNA_KEY_DOWN) - (key == LUNA_KEY_UP), dc = (key == LUNA_KEY_RIGHT) - (key == LUNA_KEY_LEFT);
  if ((dr || dc) && !E.arrows) {
    if (can_point()) {
      int r = P.on ? P.r2 : E.r, c = P.on ? P.c2 : E.c;
      r = CLAMP(r + dr, 0, MAX_ROWS - 1);
      c = CLAMP(c + dc, 0, MAX_COLS - 1);
      if (shift && P.on) point_at(P.r, P.c, r, c);
      else point_at(r, c, r, c);
    } else if (edit_commit()) move_sel(dr, dc, 0, 0);
    return 1;
  }
  if (dc) {
    to = cmd ? (dc < 0 ? 0 : E.n) : dc < 0 ? (a != b && !shift ? a : ed_prev(E.cur)) : (a != b && !shift ? b : ed_next(E.cur));
    if (alt) {
      while (dc < 0 ? to > 0 && E.t[to - 1] != ' ' : to < E.n && E.t[to] != ' ') to = dc < 0 ? ed_prev(to) : ed_next(to);
    }
  }
  else if (key == LUNA_KEY_HOME || (dr < 0 && !strchr(E.t, '\n'))) to = 0;
  else if (key == LUNA_KEY_END || (dr > 0 && !strchr(E.t, '\n'))) to = E.n;
  else if (dr) {                                                 /* between lines */
    int ls = E.cur;
    while (ls > 0 && E.t[ls - 1] != '\n') ls--;
    int col = E.cur - ls, nl;
    if (dr < 0) {
      if (!ls) to = 0;
      else {
        nl = ls - 1;
        while (nl > 0 && E.t[nl - 1] != '\n') nl--;
        to = nl + col < ls - 1 ? nl + col : ls - 1;
      }
    }
    else {
      char *q = strchr(E.t + E.cur, '\n');
      if (!q) to = E.n;
      else {
        nl = (int)(q - E.t) + 1;
        int e = nl;
        while (e < E.n && E.t[e] != '\n') e++;
        to = nl + col < e ? nl + col : e;
      }
    }
    while (to > 0 && (E.t[to] & 0xC0) == 0x80) to--;
  }
  if (to >= 0) {
    P.on = 0;
    E.cur = to;
    if (!shift) E.anc = to;
    ed_changed();
    return 1;
  }
  return cmd ? key < 256 && !strchr("SQ", key) : 0;
}
static int on_key(int key, int scan, int action, int mods, void *ud) {
  (void)scan;
  (void)ud;
  g_event = luna_platform_time();
  g_mods = mods;
  if (action == LUNA_RELEASE || luna_ime_composing()) return 0;
  int ctl = mods & LUNA_MOD_ALT ? 0 : mods & (LUNA_MOD_CONTROL | LUNA_MOD_SUPER), shift = mods & LUNA_MOD_SHIFT, f = luna_focused_element();
  int enter = key == LUNA_KEY_ENTER || key == LUNA_KEY_KP_ENTER;
  show(D_TIP, 0);
  if (g_nmenu && key == LUNA_KEY_ESCAPE) {
    menu_close();
    return 1;
  }
  if (g_dlg) {
    if (enter && f >= 0 && luna_element_at(f)->input_multiline && !ctl) return 0;
    if (enter) {
      post("d-ok");
      return 1;
    }
    if (key == LUNA_KEY_ESCAPE) {
      post(g_dlg == DL_INFO ? "d-ok" : "d-no");
      return 1;
    }
    return f < 0;
  }
  if (f >= 0) {                                                  /* Name Box, find panel */
    const char *id = luna_element_at(f)->id;
    if (is(id, "namebox")) {
      if (enter) {
        char t[300];
        snprintf(t, sizeof t, "c-goto:%.280s", luna_get_value(f));
        luna_focus_element(-1);
        post(t);
        return 1;
      }
      if (key == LUNA_KEY_ESCAPE) {
        luna_focus_element(-1);
        g_ui_dirty = 1;
        return 1;
      }
    }
    else {
      if (enter) {
        post("q-next");
        return 1;
      }
      if (key == LUNA_KEY_ESCAPE) {
        post("q-close");
        return 1;
      }
    }
    return 0;
  }
  if (E.on) {
    if (edit_key(key, mods)) return 1;
    if (!ctl) return 0;
  }
  Sheet *s = cur();
  int dr = (key == LUNA_KEY_DOWN) - (key == LUNA_KEY_UP), dc = (key == LUNA_KEY_RIGHT) - (key == LUNA_KEY_LEFT);
  if (dr > 0 && mods & LUNA_MOD_ALT) {
    post("c-drop");
    return 1;
  }
  if (dr || dc) {
    move_sel(dr, dc, shift, ctl);
    return 1;
  }
  if (ctl) {
    const char *c = NULL;
    if (shift && key == LUNA_KEY_L) c = "filter";
    else if (shift && key == LUNA_KEY_Z) c = "redo";
    else if (shift && key == LUNA_KEY_S) c = "saveas";
    else if (shift && key == LUNA_KEY_V) c = "pastev";
    else if (shift && key == LUNA_KEY_7) c = "borders:out";
    else if (shift && key == LUNA_KEY_5) c = "strike";
    else switch (key) {
      case LUNA_KEY_S:
        c = "save";
        break;
      case LUNA_KEY_O:
        c = "open";
        break;
      case LUNA_KEY_N:
        c = "new";
        break;
      case LUNA_KEY_Q:
        c = "quit";
        break;
      case LUNA_KEY_W:
        c = MAC ? "quit" : NULL;
        break;
      case LUNA_KEY_Z:
        c = "undo";
        break;
      case LUNA_KEY_Y:
        c = "redo";
        break;
      case LUNA_KEY_X:
        c = "cut";
        break;
      case LUNA_KEY_C:
        c = "copy";
        break;
      case LUNA_KEY_V:
        c = "paste";
        break;
      case LUNA_KEY_B:
        c = "bold";
        break;
      case LUNA_KEY_I:
        c = "italic";
        break;
      case LUNA_KEY_U:
        c = "underline";
        break;
      case LUNA_KEY_5:
        c = "strike";
        break;
      case LUNA_KEY_F:
      case LUNA_KEY_H:
        c = "find";
        break;
      case LUNA_KEY_D:
        c = "filldown";
        break;
      case LUNA_KEY_R:
        c = "fillright";
        break;
      case LUNA_KEY_1:
        c = "custom";
        break;
      case LUNA_KEY_SEMICOLON:
        c = "today";
        break;
      case LUNA_KEY_K:
        c = "link";
        break;
      case LUNA_KEY_P:
        c = "print";
        break;
      case LUNA_KEY_EQUAL:
      case LUNA_KEY_KP_ADD:
        c = "zoomin";
        break;
      case LUNA_KEY_MINUS:
      case LUNA_KEY_KP_SUBTRACT:
        c = "zoomout";
        break;
      case LUNA_KEY_0:
        c = "zoom100";
        break;
      case LUNA_KEY_G:
        luna_focus_element(g_el[D_NAME]);
        return 1;
      case LUNA_KEY_A:
        select_range(mk_range(0, 0, MAX_ROWS - 1, MAX_COLS - 1));
        return 1;
      case LUNA_KEY_HOME:
        select_cell(s->frozen_r, s->frozen_c, shift);
        return 1;
      case LUNA_KEY_END: {
        Range u = used_range(s);
        select_cell(u.r1, u.c1, shift);
        return 1;
      }
      case LUNA_KEY_PAGE_UP:
      case LUNA_KEY_PAGE_DOWN: {
        int d = key == LUNA_KEY_PAGE_UP ? -1 : 1;
        int i = BK->active + d;
        while (i >= 0 && i < BK->nsheet && BK->sheets[i]->hidden) i += d;
        go_sheet(i);
        return 1;
      }
      default:
        break;
      }
    if (c) {
      char t[40];
      snprintf(t, sizeof t, "c-%s", c);
      post(t);
      return 1;
    }
    return 0;
  }
  if (mods & LUNA_MOD_ALT && key == LUNA_KEY_EQUAL) {
    post("c-sum");
    return 1;
  }
  int page = g_nr > 2 ? g_nr - 1 : 1;
  switch (key) {
  case LUNA_KEY_ENTER:
  case LUNA_KEY_KP_ENTER:
    if (K.kind) {
      clip_paste(PASTE_ALL, 0);
      K.kind = 0;
      return 1;
    }
    if (MOBILE) {
      edit_begin(NULL, 1);
      return 1;
    }
    move_sel(shift ? -1 : 1, 0, 0, 0);
    return 1;
  case LUNA_KEY_TAB:
    move_sel(0, shift ? -1 : 1, 0, 0);
    return 1;
  case LUNA_KEY_HOME:
    select_cell(shift ? s->anc_r : s->cur_r, 0, shift);
    return 1;
  case LUNA_KEY_PAGE_UP:
    s->top -= rowy(s, page + 1) - rowy(s, 1);
    clamp_scroll(s);
    select_cell(shift ? s->anc_r - page : s->cur_r - page, shift ? s->anc_c : s->cur_c, shift);
    return 1;
  case LUNA_KEY_PAGE_DOWN:
    s->top += rowy(s, page + 1) - rowy(s, 1);
    clamp_scroll(s);
    select_cell(shift ? s->anc_r + page : s->cur_r + page, shift ? s->anc_c : s->cur_c, shift);
    return 1;
  case LUNA_KEY_F2:
    if (shift) post("c-note");
    else edit_begin(NULL, 1);
    return 1;
  case LUNA_KEY_F9:
    post("c-recalc");
    return 1;
  case LUNA_KEY_DELETE:
  case LUNA_KEY_BACKSPACE:
    post(g_chart >= 0 ? "c-chartx" : "c-clearc");
    return 1;
  case LUNA_KEY_ESCAPE:
    K.kind = 0;
    g_nmore = 0;
    g_chart = -1;
    g_painter = 0;
    mark();
    return 1;
  default:
    return 0;
  }
}
static int on_char(unsigned int cp, void *ud) {
  (void)ud;
  g_event = luna_platform_time();
  char u[8];
  if (g_dlg || luna_focused_element() >= 0) return 0;
  if (cp < 32 || cp == 127 || (cp >= 0xF700 && cp < 0xF900) || cp > 0x10FFFF) return 1;   /* function keys on macOS */
  if ((g_mods & LUNA_MOD_SUPER) || ((g_mods & LUNA_MOD_CONTROL) && !(g_mods & LUNA_MOD_ALT))) return 1;
  u[utf8_put((int)cp, u)] = 0;
  if (!E.on) {
    edit_begin("", 0);
    if (!E.on) return 1;
  }
  if (cp == 0xFF1D && !E.n) strcpy(u, "=");                      /* full-width equals sign */
  P.on = 0;
  ed_insert(u);
  return 1;
}

/* ── keeping the page up to date ─────────────────────────────────────── */
static void set_text_if(int el, const char *t, char *was, size_t cap) {
  if (strcmp(t, was)) {
    snprintf(was, cap, "%s", t);
    luna_set_text(el, t);
  }
}
static void toggle(const char *id, int on) {
  char q[32];
  snprintf(q, sizeof q, "c-%s", id);
  int e = luna_get_element_by_id(q);
  if (e >= 0) luna_update_classes(e, on ? "" : "on", on ? "on" : "");
}
static void tabs_sync(void) {
  static char *was;
  Buf o = { 0 };
  buf_str(&o, "");
  for (int i = 0; i < BK->nsheet; i++) {
    Sheet *s = BK->sheets[i];
    if (s->hidden) continue;
    buf_fmt(&o, "<div class=\"st%s\" id=\"t-%d\" onclick=\"cmd\"", i == BK->active ? " on" : "", i);
    if (s->tab != NO_COLOR) buf_fmt(&o, " style=\"border-bottom:3px solid #%06X\"", s->tab);
    buf_str(&o, ">");
    hesc(&o, s->name);
    buf_str(&o, "</div>");
  }
  if (was && !strcmp(was, o.p)) {
    free(o.p);
    return;
  }
  free(was);
  was = o.p;
  html(D_TABS, was);
}
static void stats_sync(void) {
  static int rev, sid, more;
  static Range last;
  static char was[400];
  Sheet *s = cur();
  Range g = sel();
  char t[400], a[64];
  if (E.on) {
    set_text_if(g_el[D_STAT], tr(P.on ? "Point" : "Edit"), was, sizeof was);
    rev = 0;
    return;
  }
  if (rev == g_rev && sid == s->id && more == g_nmore && !memcmp(&g, &last, sizeof g)) return;
  rev = g_rev;
  sid = s->id;
  last = g;
  more = g_nmore;
  double sum = 0, mn = 0, mx = 0;
  int n = 0, cnt = 0;
  if (!one_cell(g) || g_nmore) EACH_SEL(q) {
    CellIt it = { 0 };
    Range u = { q.r0, q.c0, q.r1 < s->maxr ? q.r1 : s->maxr, q.c1 < s->maxc ? q.c1 : s->maxc };
    int all = cells_in(u) > 4.0 * s->count, r = u.r0, c = u.c0;      /* mostly empty: go through the cells instead */
    for (;;) {
      Cell *x;
      if (all) {
        if (!(x = cell_each(s, &it))) break;
        if (!in_range(q, x->r, x->c)) continue;
      }
      else {
        if (r > u.r1) {
          r = u.r0;
          c++;
        }
        if (c > u.c1 || r > u.r1) break;
        x = cell_get(s, r++, c);
        if (!x) continue;
      }
      if (x->v.t == T_EMPTY || !row_height(s, x->r)) continue;
      cnt++;
      if (x->v.t != T_NUM) continue;
      if (!n || x->v.u.n < mn) mn = x->v.u.n;
      if (!n || x->v.u.n > mx) mx = x->v.u.n;
      sum += x->v.u.n;
      n++;
    }
  }
  if (!cnt) snprintf(t, sizeof t, "%s", tr("Ready"));
  else if (!n) snprintf(t, sizeof t, "%s: %d", tr("Count"), cnt);
  else {
    const char *f = cell_style(s, s->cur_r, s->cur_c)->fmt;
    int k = 0;
    const char *const l[] = { "Average", "Min", "Max", "Sum" };
    double v[4] = { sum / n, mn, mx, sum };
    k = snprintf(t, sizeof t, "%s: %d", tr("Count"), cnt);
    for (int i = 0; i < 4; i++) {
      fmt_value(f, v_num(v[i]), a, sizeof a, NULL);
      k += snprintf(t + k, sizeof t - (size_t)k, "    %s: %s", tr(l[i]), a);
    }
  }
  set_text_if(g_el[D_STAT], t, was, sizeof was);
}
static void ac_sync(void) {
  static char was[2000];
  Buf o = { 0 };
  ac_find();
  if (g_ac_sel >= g_ac_n) g_ac_sel = 0;
  buf_str(&o, "");
  if (E.on && g_ac_n && !g_nmenu) for (int i = 0; i < g_ac_n; i++) {
      buf_fmt(&o, "<div class=\"ai%s\" id=\"a-%d\" onclick=\"cmd\"><span>", i == g_ac_sel ? " on" : "", i);
      size_t n = strlen(g_ac[i]);
      int fn = g_ac[i][n - 1] == '(';
      buf_add(&o, g_ac[i], n - (size_t)fn);
      buf_str(&o, "</span>");
      if (fn && i == g_ac_sel) {
        buf_str(&o, "<span class=\"ah\">");
        hesc(&o, func_help(func_find(g_ac[i], n - 1)));
        buf_str(&o, "</span>");
      }
      buf_str(&o, "</div>");
    }
  else if (E.on && E.t[0] == '=' && !g_nmenu) {                  /* the function around the caret */
    int depth = 0, q = 0, st[64], nst = 0;
    for (int i = 1; i < E.cur; i++) {
      if (E.t[i] == '"') q = !q;
      if (q) continue;
      if (E.t[i] == '(' && nst < 64) st[nst++] = i;
      else if (E.t[i] == ')' && nst) nst--;
    }
    (void)depth;
    if (nst) {
      int e = st[nst - 1], b = e;
      while (b > 0 && (isalnum((unsigned char)E.t[b - 1]) || E.t[b - 1] == '.')) b--;
      int f = e > b ? func_find(E.t + b, (size_t)(e - b)) : -1;
      if (f >= 0) {
        buf_fmt(&o, "<div class=\"ai\"><span>%s(", func_name(f));
        hesc(&o, func_help(f));
        buf_str(&o, ")</span></div>");
      }
    }
  }
  if (strcmp(was, o.p)) {
    snprintf(was, sizeof was, "%s", o.p);
    if (*o.p) html(D_AC, o.p);
    show(D_AC, *o.p != 0);
  }
  if (*o.p) {
    Box b = E.bar || E.sid != cur()->id ? g_bar : edit_box();
    float h = (float)(g_ac_n ? g_ac_n : 1) * 24 + 10, y = b.y + b.h + 4;
    if (y + h > luna_window_height - 34) y = b.y - h - 4;
    luna_set_position(g_el[D_AC], CLAMP(b.x, 4, fmaxf(luna_window_width - 336, 4)), y);
  }
  free(o.p);
}
static void ui_sync(void) {
  static char title[400], win[440], name[80], zoom[16], fmt[80], size[16];
  Sheet *s = cur();
  char t[440];
  Range g = sel();
  static const uint8_t rel[4] = { 0 };
  const Style *st = cell_style(s, s->cur_r, s->cur_c);
  snprintf(t, sizeof t, "%.300s%s", *g_path ? base_name(g_path) : tr("Untitled"), modified() ? " •" : "");
  set_text_if(g_el[D_TITLE], t, title, sizeof title);
  snprintf(t, sizeof t, "%.300s%s - " APP, *g_path ? base_name(g_path) : tr("Untitled"), modified() ? " •" : "");
  if (strcmp(t, win)) {
    strcpy(win, t);
    luna_platform_set_title(win);
  }
  if (luna_focused_element() != g_el[D_NAME]) {
    if (g_chart >= 0) snprintf(t, sizeof t, "%s %d", tr(g_chart >= PIC ? "Picture" : "Chart"), g_chart % PIC + 1);
    else if (M.kind == M_SEL && !one_cell(g)) snprintf(t, sizeof t, "%d x %d", g.r1 - g.r0 + 1, g.c1 - g.c0 + 1);
    else {
      char q[300];
      qref(s, g, q, sizeof q);
      ref_text(t, sizeof t, mk_range(s->cur_r, s->cur_c, s->cur_r, s->cur_c), rel, 1);
      for (int i = 0; i < BK->nname; i++) if (!strcmp(BK->names[i].f, q)) snprintf(t, sizeof t, "%s", BK->names[i].name);
    }
    t[79] = 0;
    if (strcmp(t, name) || strcmp(luna_get_value(g_el[D_NAME]), t)) {
      snprintf(name, sizeof name, "%.79s", t);
      luna_set_value(g_el[D_NAME], name);
    }
  } else name[0] = 0;
  snprintf(t, sizeof t, "%.0f%%", g_zoom * 100);
  set_text_if(g_el[D_ZOOM], t, zoom, sizeof zoom);
  snprintf(t, sizeof t, "%g", st->size);
  set_text_if(luna_get_element_by_id("v-size"), t, size, sizeof size);
  const char *f = !*st->fmt ? "General" : is(st->fmt, "@") ? "Text" : fmt_is_date(st->fmt) ? (strpbrk(st->fmt, "yd") ? "Date" : "Time") : strchr(st->fmt, '%') ? "Percent" : strstr(st->fmt, "E+") ? "Scientific" : strpbrk(st->fmt, "$") || strstr(st->fmt, "¥") ? "Currency" : strchr(st->fmt, '?') ? "Fraction" : "Number";
  set_text_if(luna_get_element_by_id("v-format"), tr(f), fmt, sizeof fmt);
  toggle("bold", st->bold);
  toggle("italic", st->italic);
  toggle("underline", st->underline);
  toggle("strike", st->strike);
  toggle("wrap", st->wrap);
  toggle("left", st->halign == HA_LEFT);
  toggle("center", st->halign == HA_CENTER);
  toggle("right", st->halign == HA_RIGHT);
  toggle("top", st->valign == VA_TOP);
  toggle("middle", st->valign == VA_MIDDLE);
  toggle("bottom", st->valign == VA_BOTTOM);
  toggle("merge", merge_at(s, s->cur_r, s->cur_c) != NULL);
  toggle("painter", g_painter);
  toggle("filter", s->has_filter);
  toggle("gridlines", s->gridlines);
  toggle("dark", g_dark);
  toggle("freeze", s->frozen_r || s->frozen_c);
  tabs_sync();
  stats_sync();
  ac_sync();
}

/* ── the frame ───────────────────────────────────────────────────────── */
static void ui_script(void);
static int toast_on_;
static void on_frame(double dt, void *ud) {
  (void)dt;
  (void)ud;
  g_now = luna_platform_time();
  if (*g_shot) ui_script();
  if (g_ncmd || g_ui_dirty) g_event = g_now;
  for (int i = 0; i < g_ncmd; i++) {
    char c[256];
    strcpy(c, g_cmds[i]);
    clicked(c);
  }
  g_ncmd = 0;
  if (luna_ime_composing() && !E.on && !g_dlg && luna_focused_element() < 0) edit_begin("", 0);
  if ((M.kind == M_SEL || M.kind == M_COLS || M.kind == M_ROWS || M.kind == M_FILL || M.kind == M_POINT) && M.moved) {   /* scroll while dragging past the edge */
    Sheet *s = cur();
    Box a = cells_box();
    double l = s->left, t = s->top;
    if (M.x > a.x + a.w && M.kind != M_ROWS) s->left += (M.x - a.x - a.w) / 3;
    else if (M.x < a.x && M.x0 >= a.x && M.kind != M_ROWS) s->left -= (a.x - M.x) / 3;
    if (M.y > a.y + a.h && M.kind != M_COLS) s->top += (M.y - a.y - a.h) / 3;
    else if (M.y < a.y && M.y0 >= a.y && M.kind != M_COLS) s->top -= (a.y - M.y) / 3;
    clamp_scroll(s);
    if (l != s->left || t != s->top) {
      mark();
      grid_drag(M.x, M.y);
    }
  }
  if (T.on && !T.drag && !T.fired && g_now - T.t > 0.5) {
    T.fired = 1;
    grid_press(1, 0, T.x, T.y);
    M.kind = M_NONE;
  }
  if (g_hover_e >= 0 && g_now - g_hover_t > 0.6 && !shown(D_TIP) && !g_nmenu && M.kind == M_NONE && !MOBILE) {
    const Cmd *c = cmd_of(luna_element_at(g_hover_e)->id + 2);
    g_hover_t = 1e18;
    if (c) {
      char t[160];
      Box b = el_box(g_hover_e);
      snprintf(t, sizeof t, *c->key ? "%s (%s%s)" : "%s", tr(c->label), MAC ? "⌘" : "Ctrl+", c->key);
      luna_set_text(g_el[D_TIP], t);
      float w = text_w(t, 12, 0) + 20;
      show(D_TIP, 1);
      luna_set_position(g_el[D_TIP], CLAMP(b.x, 4, fmaxf(luna_window_width - w - 4, 4)), b.y + b.h + 6);
    }
  }
  if (g_toast_until > g_now && !toast_on_) {
    Buf o = { 0 };
    buf_str(&o, "<div class=\"tt\">");
    hesc(&o, g_toast);
    buf_str(&o, "</div>");
    html(D_TOAST, o.p);
    free(o.p);
    show(D_TOAST, 1);
    toast_on_ = 1;
  }
  else if (toast_on_ && (g_toast_until <= g_now)) {
    show(D_TOAST, 0);
    toast_on_ = 0;
  }
  else if (toast_on_) {
    static char was[256];
    if (strcmp(was, g_toast)) {
      strcpy(was, g_toast);
      toast_on_ = 0;
    }
  }
  if (g_ui_dirty) {
    g_ui_dirty = 0;
    ui_sync();
  }
  if (toast_on_ != (g_toast_until > g_now)) g_event = g_now;
  if (E.on || K.kind || g_toast_until > g_now) luna_platform_request_redraw();
}
static void on_render(int fbw, int fbh, void *ud) {
  (void)ud;
  static float lw, lh, lz;
  static int ls = -1;
  if (!g_prog) gl_setup();
  g_fbw = fbw;
  g_fbh = fbh;
  g_px = fmaxf((float)fbw / fmaxf(luna_window_width, 1), 0.5f);
  /* Nothing happened for a while: show the last picture again. The caret and
   * the dashes around copied cells need a new one a few times a second. */
  static GLuint keep;
  static int kw, kh, have, phase = -1, no;
  int live = no || *g_shot || g_frames < 30 || g_now - g_event < 0.6 || g_dirty || g_ui_dirty || luna_focused_element() >= 0 || luna_ime_composing() || M.kind != M_NONE || T.on || (toast_on_ != 0) != (g_toast_until > g_now);
  int tick = E.on ? fmod(g_now - g_blink, 1.06) < 0.56 : K.kind ? 2 + (int)fmod(g_now * 14, 9) : -1;
  if (!live && have && kw == fbw && kh == fbh && tick == phase) {
    g_nv = 0;
    g_clip_on = 0;
    glViewport(0, 0, fbw, fbh);
    glDisable(GL_SCISSOR_TEST);
    draw_tex(keep, box(0, 0, luna_window_width, luna_window_height), 1);
    return;
  }
  phase = tick;
  have = 0;
  Box g = el_box(g_el[D_GRID]), f = el_box(g_el[D_FTEXT]);
  if (memcmp(&g, &g_grid, sizeof g) || lw != luna_window_width || lh != luna_window_height || lz != g_zoom || ls != cur()->id) g_dirty = 1;
  g_grid = g;
  g_bar = f;
  lw = luna_window_width;
  lh = luna_window_height;
  lz = g_zoom;
  ls = cur()->id;
  glViewport(0, 0, fbw, fbh);
  luna_invalidate_gl_state();
  glClearColor((float)((TH->bg >> 16) & 255) / 255, (float)((TH->bg >> 8) & 255) / 255, (float)(TH->bg & 255) / 255, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  g_nv = 0;
  g_clip_on = 0;
  if (g_grid.w > 60 && g_grid.h > 60) {
    if (g_dirty) {
      g_dirty = 0;
      build_items(cur());
    }
    edit_refs();
    draw_cells(cur());
    draw_overlay(cur());
  }
  if (g_bar.w > 20) draw_editors();
  luna_set_preserve_backdrop(1);
  luna_render(fbw, fbh);
  luna_invalidate_gl_state();
  ime_place();
  if (!live) {
    while (glGetError()) {}
    if (!keep) glGenTextures(1, &keep);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, keep);
    if (kw != fbw || kh != fbh) {
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, fbw, fbh, 0);
    } else glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, fbw, fbh);
    if (glGetError()) no = 1;
    else {
      have = 1;
      kw = fbw;
      kh = fbh;
    }
    luna_invalidate_gl_state();
  }
  if (g_frames < 1 << 30) g_frames++;
  if (g_frames < 4 || *g_shot) mark();          /* the fonts settle in the first frames */
  if (*g_shot && g_script_end && g_frames == g_script_end + 24) luna_request_screenshot(g_shot);
  if (*g_shot && g_script_end && g_frames == g_script_end + 28) {
    g_quit_ok = 1;
    D.saved = D.serial;
    exit(0);
  }
  luna_flush_pending_screenshot();
}
static int on_close(void *ud) {
  (void)ud;
  if (g_quit_ok || (!modified() && !E.on)) return 1;
#ifndef __EMSCRIPTEN__                    /* the browser asks by itself */
  post("c-quit");
#endif
  return 0;
}
static void on_init(void *ud) {
  (void)ud;
  luna_register_js_handler("cmd", on_cmd);
  for (int i = 0; i < D_COUNT; i++) {
    g_el[i] = luna_get_element_by_id(g_ids[i]);
    luna_dom_track(&g_el[i]);
  }
  theme_apply();
  luna_platform_set_close_handler(on_close, NULL);
  luna_platform_set_size_limits(480, 360, LUNA_DONT_CARE, LUNA_DONT_CARE);
  if (*g_open_arg) open_file(g_open_arg);
}
/* For --shot: BSHEET_UI holds steps separated by ";" -
 * r-data = click on the element, @B9:F12 = go there, ~text = type,
 * #257,1 = key and modifiers, %x,y,button,x2,y2,modifiers = press, drag, release */
static void ui_script(void) {
  static char *p;
  char t[300];
  float m[6] = { 0, 0, 0, -1, -1, 0 };
  if (!p) p = g_ui_script;
  if (g_frames < 6 || g_frames % 4) return;
  if (!*p) {
    if (!g_script_end) g_script_end = g_frames;
    return;
  }
  int n = (int)strcspn(p, ";");
  snprintf(t, sizeof t, "%.*s", n, p);
  p += n + (p[n] == ';');
  if (*t == '@') {
    memmove(t + 7, t + 1, strlen(t));
    memcpy(t, "c-goto:", 7);
    post(t);
  }
  else if (*t == '=') {
    char q[310];
    snprintf(q, sizeof q, "c-%s", t);
    post(q);
  }
  else if (*t == '~' && luna_focused_element() >= 0) {
    int f = luna_focused_element();
    char q[LUNA_UI_TEXT_CAP];
    snprintf(q, sizeof q, "%s%s", luna_get_value(f), t + 1);
    luna_set_value(f, q);
  }
  else if (*t == '~') {
    for (const char *q = t + 1; *q;) on_char((unsigned)utf8_next(&q), NULL);
  }
  else if (*t == '#') {
    sscanf(t + 1, "%f,%f", &m[0], &m[1]);
    on_key((int)m[0], 0, LUNA_PRESS, (int)m[1], NULL);
    g_mods = 0;
  }
  else if (*t == '%') {
    sscanf(t + 1, "%f,%f,%f,%f,%f,%f", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]);
    on_move(m[0], m[1], NULL);
    on_button((int)m[2], LUNA_PRESS, (int)m[5], m[0], m[1], NULL);
    if (m[3] >= 0) {
      on_move((m[0] + m[3]) / 2, (m[1] + m[4]) / 2, NULL);
      on_move(m[3], m[4], NULL);
      m[0] = m[3];
      m[1] = m[4];
    }
    on_button((int)m[2], LUNA_RELEASE, 0, m[0], m[1], NULL);
  } else post(t);
}
LunaAppConfig luna_app_config(void) {
  static char *page;
  LunaAppConfig c;
  if (!D.b) {
    lang_start(NULL);
    sheet_ja = lang_is_ja();
    doc_init(&D, *g_sample ? sample_book(g_sample) : book_new(1));
    D.saved = D.serial;
    book_recalc(BK);
  }
  if (!page) page = page_html();
  memset(&c, 0, sizeof c);
  c.title = APP;
  c.width = 1280;
  c.height = 780;
  c.resizable = 1;
  c.vsync = 1;
  c.html = page;
  c.css = g_css;
  c.custom_render = 1;
  c.on_init = on_init;
  c.on_frame = on_frame;
  c.on_render = on_render;
  c.on_mouse_button = on_button;
  c.on_mouse_move = on_move;
  c.on_scroll = on_scroll;
  c.on_key = on_key;
  c.on_char = on_char;
  c.on_touch = on_touch;
  c.frame_interval = 1.0 / 60;
  return c;
}

#ifndef __ANDROID__
/* ── command line ────────────────────────────────────────────────────── */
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
static void to_exe_dir(const char *argv0) {                        /* the fonts are next to the program */
  char p[1100] = "";
#if MAC
  uint32_t n = sizeof p;
  if (_NSGetExecutablePath(p, &n)) return;
#elif defined(_WIN32)
  wchar_t w[1024];
  if (!GetModuleFileNameW(NULL, w, 1024)) return;
  wchar_t *q = wcsrchr(w, L'\\');
  if (q) {
    *q = 0;
    SetCurrentDirectoryW(w);
  }
  return;
#elif defined(__linux__)
  ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
  if (n <= 0) snprintf(p, sizeof p, "%s", argv0);
  else p[n] = 0;
#endif
  (void)argv0;
  char *s = strrchr(p, '/'), f[1200];
  struct stat st;
  if (!s) return;
  *s = 0;
  snprintf(f, sizeof f, "%s/fonts", p);
  if (!stat(f, &st) && chdir(p)) return;
}
static int usage(void) {
  puts(APP " " VERSION "\n\n"
           "  bsheet [FILE]                     open the app\n"
           "  bsheet --sample sales|budget      open a sample workbook\n"
           "  bsheet --eval FORMULA [FILE]      calculate and print\n"
           "  bsheet --cat FILE [SHEET]         print a sheet as tab-separated text\n"
           "  bsheet --convert IN OUT           xlsx, csv, tsv, pdf, md, marp.md (slides)\n"
           "  --dark  --lang en|ja  --shot OUT.png");
  return 0;
}
static int cli_eval(const char *f, const char *file) {
  char err[400], t[4096];
  Book *b = file ? load_book(file, err, sizeof err) : book_new(1);
  if (!b) {
    fprintf(stderr, "%s\n", err);
    return 1;
  }
  const char *e = formula_check(*f == '=' ? f + 1 : f);
  if (e) {
    fprintf(stderr, "%s\n", e);
    return 1;
  }
  Val v = book_eval(b, b->sheets[b->active], MAX_ROWS - 1, MAX_COLS - 1, *f == '=' ? f + 1 : f);
  int R = v.t == T_ARR ? v.u.a->rows : 1, C = v.t == T_ARR ? v.u.a->cols : 1;
  for (int r = 0; r < R; r++) for (int c = 0; c < C; c++) {
      fmt_value("", v.t == T_ARR ? v.u.a->v[r * C + c] : v, t, sizeof t, NULL);
      printf("%s%c", t, c + 1 < C ? '\t' : '\n');
    }
  return 0;
}
static int app_main(int argc, char **argv) {
  char err[400];
  const char *lang = NULL;
#ifdef _WIN32
  if (argc > 1 && AttachConsole(ATTACH_PARENT_PROCESS)) {
    if (!_isatty(_fileno(stdout)) && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_CHAR) {} else {
      freopen("CONOUT$", "w", stdout);
      freopen("CONOUT$", "w", stderr);
    }
    SetConsoleOutputCP(CP_UTF8);
  }
#endif
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *n = i + 1 < argc ? argv[i + 1] : NULL;
    if (is(a, "--help") || is(a, "-h")) return usage();
    if (is(a, "--version")) {
      puts(APP " " VERSION);
      return 0;
    }
    if (is(a, "--eval") && n) return cli_eval(n, i + 2 < argc ? argv[i + 2] : NULL);
    if (is(a, "--cat") && n) {
      Book *b = load_book(n, err, sizeof err);
      if (!b) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      Sheet *s = i + 2 < argc ? book_sheet_named(b, argv[i + 2], strlen(argv[i + 2])) : b->sheets[b->active];
      if (!s) {
        fputs("No such sheet\n", stderr);
        return 1;
      }
      char *t = csv_write(s, '\t', NULL);
      fputs(t, stdout);
      return 0;
    }
    if (is(a, "--convert") && i + 2 < argc) {
      Book *b = load_book(n, err, sizeof err);
      if (b && has_ext(argv[i + 2], ".pdf")) {                            /* every sheet as it prints */
        const char *e = "";
        char out[1100];
        full_path(argv[i + 2], out, sizeof out);
        to_exe_dir(argv[0]);
        luna_prepare_font_metrics();
        doc_init(&D, b);
        book_recalc(b);
        if (pdf_sheet(NULL, out, &e)) return 0;
        fprintf(stderr, "%s\n", e);
        return 1;
      }
      if (!b || !book_save(b, b->active, argv[i + 2], err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        return 1;
      }
      if (*b->lost) fprintf(stderr, "Not converted: %s\n", b->lost);
      return 0;
    }
    if (is(a, "--sample") && n) {
      snprintf(g_sample, sizeof g_sample, "%s", n);
      i++;
    }
    else if (is(a, "--shot") && n) {
      full_path(n, g_shot, sizeof g_shot);
      i++;
    }
    else if (is(a, "--lang") && n) {
      lang = n;
      i++;
    }
    else if (is(a, "--dark")) g_dark = 1;
    else if (!strncmp(a, "-psn_", 5) || !strncmp(a, "-NS", 3)) continue;
    else if (*a == '-') {
      fprintf(stderr, "Unknown option %s\n", a);
      return 2;
    }
    else full_path(a, g_open_arg, sizeof g_open_arg);
  }
  const char *ui = getenv("BSHEET_UI");
  if (ui) snprintf(g_ui_script, sizeof g_ui_script, "%s", ui);
  to_exe_dir(argv[0]);
  lang_start(lang);
  sheet_ja = lang_is_ja();
  doc_init(&D, *g_sample ? sample_book(g_sample) : book_new(1));
  D.saved = D.serial;
  book_recalc(BK);
  LunaAppConfig cfg = luna_app_config();
  return luna_app_run(&cfg);
}
int main(int argc, char **argv) {
#ifdef _WIN32
  int n = 0;
  wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
  if (w) {
    argv = xcalloc((size_t)n + 1, sizeof(char *));
    for (int i = 0; i < n; i++) {
      int k = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
      argv[i] = xcalloc((size_t)k + 1, 1);
      WideCharToMultiByte(CP_UTF8, 0, w[i], -1, argv[i], k, NULL, NULL);
    }
    argc = n;
  }
#endif
  return app_main(argc, argv);
}
#endif
